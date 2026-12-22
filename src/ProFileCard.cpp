// SPDX-License-Identifier: GPL-3.0-or-later
// [D] Casso c57c591, ProFileCard and ProFileDrive (MIT, src/scsi/LICENSE).
#include "ProFileCard.h"
#include <algorithm>
#include <cstring>

namespace pom2 {
bool ProFileCard::mount(const std::string& path, size_t blocks)
{
    if (disk_.isLoaded() || (blocks != 9728 && blocks != 19456)) return false;
    if (!disk_.loadImage(path)) return false;
    if (disk_.blockCount() == blocks) return true;
    disk_.eject();
    return false;
}

void ProFileCard::onReset()
{
    phase_ = Idle;
    state_ = Command;
    presenting_ = nak_ = false;
    cursor_ = length_ = lines_ = latch_ = 0;
}

void ProFileCard::selectLine(uint8_t offset)
{
    if (offset >= 8) return;
    const uint8_t mask = 1u << (offset >> 1);
    const auto previous = lines_;
    if (offset & 1) lines_ |= mask;
    else lines_ &= ~mask;
    if (!disk_.isLoaded()) return;
    if (offset == 4 && (previous & 12) == 12) {
        if (phase_ == Sending) { state_ = Command; phase_ = Idle; }
        if (phase_ == Receiving && cursor_ >= 512) { state_ = Written; phase_ = Idle; }
        presenting_ = true;
    } else if (offset == 0 && presenting_) {
        presenting_ = false;
        if (latch_ == 0x55) { nak_ = false; acknowledge(); return; }
        // A reply other than $55. Two readings; POM2 follows the first.
        // [B] ProFile Communication Protocol p. 2 (page image read): "If the
        // response from the host is not a '55', Profile sets the NAK received
        // status bit, resets itself to the idle state and waits for CMD to go
        // high again"; p. 4: that bit is status byte 1 bit 7. [C] The card's
        // own firmware expects that: 341-0299-B $CCA2-$CCBC answers $AA to a
        // state it did not expect and starts over from the $01 handshake. [C]
        // A disassembly of the drive's Z8 firmware agrees (hackaday.io project
        // 206886, log 6, read 2026-12-22): it sets a "bad $55" status bit and
        // goes back to listening.
        // [D] Casso c57c591 ProFileDrive::EndHandshake keeps the state and
        // offers it again, and POM2 did the same until 2026-12-22.
        // The bit tells of the LAST response only ([B] p. 4, "received <> 55
        // to its last response"): a $55 clears it. [C] 341-0299-B needs that:
        // after a transfer it sends command $FF ($CC36-$CC46) and closes that
        // exchange with no $55, then treats any bit of status byte 1 as an
        // error ($CE7D-$CEA4). Kept until the next status, every write after
        // it failed (BSAVE: I/O ERROR, profile5_prodos_roundtrip).
        // [F] Whether a real drive clears it so, or at the next command, is
        // not known. Settled by: a non-$55 reply to a real drive, then the
        // status bytes of the next read.
        nak_ = true;
        state_ = Command;
        phase_ = Idle;
    }
}

uint8_t ProFileCard::slotRomRead(uint8_t offset)
{
    selectLine(offset);
    return rom_[0x700 + offset];
}

void ProFileCard::acknowledge()
{
    cursor_ = 0;
    switch (state_) {
    case Command: phase_ = CommandBytes; break;
    case Read: phase_ = Sending; break;
    case Write: case WriteVerify: phase_ = Receiving; break;
    case Written: {
        // The image file is written when the card goes (~ProFileCard saves,
        // or rescues): no file I/O inside a slot access, which runs under
        // stateMutex (CLAUDE.md). A per-block saveDirty() was here.
        const bool inRange = block_ < disk_.blockCount();
        bool ok = inRange && disk_.writeBlock(block_, buffer_.data());
        if (ok && verifyWrite_) {
            std::array<uint8_t, 512> read{};
            ok = disk_.readBlock(block_, read.data()) && std::equal(read.begin(), read.end(), buffer_.begin());
        }
        buffer_.fill(0);
        buffer_[0] = ok ? 0 : 1;
        if (!inRange) buffer_[2] = 0x40;
        reportNak();
        length_ = 4;
        phase_ = Sending;
        break;
    }
    }
}

void ProFileCard::command()
{
    const auto op = buffer_[0];
    block_ = (uint32_t(buffer_[1]) << 16) | (uint32_t(buffer_[2]) << 8) | buffer_[3];
    phase_ = Idle;
    state_ = Command;
    if (op == 0xff) return;
    // [B] ProFile Communication Protocol p. 2 (page image read): a write
    // ($01) is answered $03, a write/verify ($02) $04. [C] Hackaday project
    // 206886 log 6, the drive's Z8 firmware disassembled: "the command plus
    // 2". [C] 341-0299-B $CCB5 sends $02 and expects $04: the card's own
    // firmware never sends $01. [D] Casso c57c591 RunCommand answers $04 to
    // both, and POM2 did the same until 2026-12-22.
    if (op == 1 || op == 2) {
        state_ = op == 1 ? Write : WriteVerify;
        verifyWrite_ = op == 2;
        return;
    }
    state_ = Read;
    buffer_.fill(0);
    length_ = 4;
    if (op != 0) { buffer_[0] = 1; reportNak(); return; }
    length_ = buffer_.size();
    auto* data = buffer_.data() + 4;
    if ((block_ >> 16) == 0xff) {
        // [B] ProFile Communication Protocol p. 5 (page image read), the
        // spare table: the name (13 bytes), the device number 00 00 00, the
        // firmware revision (2), the user blocks (3, high first), the bytes
        // a block takes on the bus, 532 = $0214 (2), the spare sectors, $20,
        // the spares allocated and the bad blocks (one byte each, none
        // here), then the two lists, each closed by FF FF FF.
        // Revision: [D] Casso c57c591 BuildIdBlock sends 03 98; [B] the
        // document says "currently 03 90". POM2 keeps 03 98. [F] Which
        // revision a real 5 MB or 10 MB drive reports is not known. Settled
        // by: block $FFFFFF read off a real drive of each size.
        std::memcpy(data, "PROFILE      ", 13);
        data[16] = 3; data[17] = 0x98;
        data[18] = uint8_t(disk_.blockCount() >> 16);
        data[19] = uint8_t(disk_.blockCount() >> 8);
        data[20] = uint8_t(disk_.blockCount());
        data[21] = 2; data[22] = 0x14;
        data[23] = 0x20;
        std::memset(data + 26, 0xff, 6);
    } else if (block_ >= disk_.blockCount()) {
        // [B] ProFile Communication Protocol p. 4: status byte 3 bit 6,
        // "block number invalid"; bit 0 of byte 1, the operation failed.
        buffer_[0] = 1;
        buffer_[2] = 0x40;
    } else if (!disk_.readBlock(block_, data)) buffer_[0] = 1;
    reportNak();
}

void ProFileCard::reportNak()
{
    // [B] ProFile Communication Protocol p. 4: status byte 1 bit 7, "Profile
    // received <> 55 to its last response". See selectLine for when it clears.
    if (nak_) buffer_[0] |= 0x80;
}

uint8_t ProFileCard::deviceSelectRead(uint8_t reg)
{
    if (reg == 2) {
        const auto* clock = busCycleCounter();
        const bool ready = !readyDelay_ || (clock && *clock >= poweredAt_ && *clock - poweredAt_ >= readyDelay_);
        return (presenting_ && ready ? 0 : 0x80) | (disk_.isLoaded() ? 0 : 1);
    }
    if (reg != 1) return openBus();
    if (presenting_) return state_;
    if (phase_ != Sending || cursor_ >= length_) return 0;
    const uint8_t value = buffer_[cursor_++];
    if (cursor_ == length_) { state_ = Command; phase_ = Idle; }
    return value;
}

void ProFileCard::deviceSelectWrite(uint8_t reg, uint8_t value)
{
    if (reg != 0) return;
    latch_ = value;
    if (presenting_) return;
    if (phase_ == CommandBytes) {
        buffer_[cursor_++] = value;
        if (cursor_ == 6) command();
    } else if (phase_ == Receiving) {
        buffer_[cursor_++] = value;
        if (cursor_ == 532) { state_ = Written; phase_ = Idle; }
    }
}
}
