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

// [F] That RESET resets the drive too. [B] Apple's PROM listing of 16 Feb 1984,
// p. 39 (page image), says only that "ProFile is reset during Apple power up".
// On the sibling Apple /// card (schematic 050-5007-A) RESET clears the latch,
// which leaves CRES released. Settled by: the Apple II card's schematic, or
// status byte 3 bit 7 read after a Ctrl-Reset.
void ProFileCard::onReset()
{
    linesOn_ = false;
    latch_ = 0;
    resetDrive();
}

void ProFileCard::resetDrive()
{
    phase_ = Idle;
    state_ = Command;
    presenting_ = false;
    overrun_ = false;
    wasReset_ = true;
    cursor_ = length_ = 0;
}

// [B] ProFile Communication Protocol p. 4 (page image read): status byte 3 bit 7
// is "1 if Profile has been reset". [C] The drive's Z8 firmware (341-0080-B)
// sets it at $57 and clears it at $151, once sent.
void ProFileCard::takeResetBit()
{
    if (wasReset_) buffer_[2] |= 0x80;
    wasReset_ = false;
}

// The card's 9334 (a 74LS259 on the one card traced), an addressable latch: address bits 3, 1 and 0 of the slot
// page pick one of its outputs, bit 2 is the level it takes. $0/$4 is CMD,
// $1/$5 CRW, $2/$6 the interrupt, $3/$7 the data direction, $C/$8 the drive's
// reset. A write to $C0n3 turns the latch on, a read turns it off.
// [B] Apple, "Apple II ProFile driver PROM code", listing of 16 Feb 1984
// (bitsavers AII_Profile_Boot_Prom_198402.pdf): the names, and the comments
// "turn on 9334" and "turn off card's 9334" ($CD44, $CEA4-$CEAA). [C] All
// three dumps (same directory) turn it off before they run code of the slot
// page, whose fetches would move the lines, and leave it off when they return.
// [C] It is off after RESET too: a boot fetches $Cn00-$Cn0F first, which would
// raise CMD. [F] Whether address bits 4-7 matter while it is on: the PROM only
// uses $00-$0C. Leads that they do not: Apple's schematic of the sibling Apple ///
// card (050-5007-A, 8/81, apple3.org, image read) feeds its 9334 A0, A1, A3 and
// A2 with /IOSEL as the enable, no line above A3, and the same five outputs; a
// continuity trace of a card 820-5006-B (Hackaday project 206886 log 2) shows
// none of A4-A7 at the latch, in a drawing its author had an AI tool make.
// Settled by: the Apple II card's own schematic, or a second trace. Not 050-5006-E
// on bitsavers: that is the drive's own controller. Photographs of both sides of a
// 7/12/82 prototype are there: appleII_interface/proto_15_t.JPG and _b.JPG.
void ProFileCard::selectLine(uint8_t offset)
{
    if (!linesOn_ || offset >= 16) return;
    const unsigned line = (offset & 3u) | ((offset >> 1) & 4u);
    const bool high = offset & 4;
    if (line == kReset && high) { resetDrive(); return; }
    if (line != kCommandLine || !disk_.isLoaded()) return;
    if (high && !presenting_) {
        // CMD ends a transfer, not a count of bytes: [B] ProFile Communication
        // Protocol (page images read) p. 1, a write command has four bytes, a
        // read six; p. 2, "Any extra bytes sent are ignored"; p. 5, "Profile
        // doesn't care how many bytes the host reads, nor how many bytes the
        // host sends as long as it's not more than 532".
        if (phase_ == Sending) { state_ = Command; phase_ = Idle; }
        if (phase_ == CommandBytes) command();
        if (phase_ == Receiving) { state_ = Written; phase_ = Idle; }
        presenting_ = true;
    } else if (!high && presenting_) {
        presenting_ = false;
        if (latch_ == 0x55) { acknowledge(); return; }
        // A reply other than $55. Two sources, which agree on the state:
        // [B] ProFile Communication Protocol p. 2 (page image read): "If the
        // response from the host is not a '55', Profile sets the NAK received
        // status bit, resets itself to the idle state and waits for CMD to go
        // high again"; p. 4: that bit is status byte 1 bit 7.
        // [C] The drive's own Z8 firmware (341-0080-B, 5 MB; the 10 MB 3.99
        // and 4.04 do the same; commented listings read 2026-12-23),
        // DoHandshake at $221: sets the bit, then goes through SendState,
        // so the four status bytes are offered AT ONCE, and waits at $01.
        // The next command clears the bit when its own handshake is
        // acknowledged ($F1), so no later status shows it.
        // [C] The card's firmware expects $01: 341-0299-B $CCA2-$CCBC answers
        // $AA to a state it did not expect and starts over from there; and
        // after a transfer it sends command $FF ($CC36-$CC46), closes that
        // exchange with no $55, and takes any bit of the next status byte 1
        // as an error ($CE7D-$CEA4).
        // Bits 0-6 of the four bytes are what the last operation left on a
        // real drive; POM2 offers them clear.
        // History: until 2026-12-22 POM2 kept the state and offered it again
        // ([D] Casso c57c591 ProFileDrive::EndHandshake); until 2026-12-23 it
        // went back to $01 without the status bytes.
        std::fill_n(buffer_.begin(), 4, uint8_t{0});
        buffer_[0] = 0x80;
        takeResetBit();
        cursor_ = 0;
        length_ = 4;
        state_ = Command;
        phase_ = Sending;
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
    // Bytes the host does not send read zero. [F] The drive's RAM keeps older
    // ones there. Settled by: a short write read back from a drive.
    case Command: phase_ = CommandBytes; buffer_.fill(0); break;
    case Read: phase_ = Sending; break;
    case Write: case WriteVerify: case WriteSpare:
        phase_ = Receiving;
        overrun_ = false;
        buffer_.fill(0);
        break;
    case Written: {
        // The image file is written when the card goes (~ProFileCard saves,
        // or rescues): no file I/O inside a slot access, which runs under
        // stateMutex (CLAUDE.md). A per-block saveDirty() was here.
        const bool inRange = block_ < disk_.blockCount();
        // [B] p. 4: status byte 1 bit 6, "aborted because >532 bytes of data were
        // sent"; bit 0, the operation failed.
        bool ok = inRange && !overrun_ && disk_.writeBlock(block_, buffer_.data());
        if (ok && verifyWrite_) {
            std::array<uint8_t, 512> read{};
            ok = disk_.readBlock(block_, read.data()) && std::equal(read.begin(), read.end(), buffer_.begin());
        }
        buffer_.fill(0);
        buffer_[0] = overrun_ ? 0x41 : ok ? 0 : 1;
        if (!inRange) buffer_[2] = 0x40;
        takeResetBit();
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
    // [C] 341-0080-B $E5 and the 10 MB 3.99 $203: a command above 3 is
    // dropped with no answer, back to $01. The card's ROM relies on it for
    // its $FF (selectLine). Until 2026-12-23 only $FF was.
    if (op > 3) return;
    // [B] ProFile Communication Protocol p. 2 (page image read): a write
    // ($01) is answered $03, a write/verify ($02) $04. [C] Hackaday project
    // 206886 log 6, the drive's Z8 firmware disassembled: "the command plus
    // 2". [C] 341-0299-B $CCB5 sends $02 and expects $04: the card's own
    // firmware never sends $01. [D] Casso c57c591 RunCommand answers $04 to
    // both, and POM2 did the same until 2026-12-22. [C] 341-0080-B $EC, $2B4:
    // command $03, answered $05, is a write that also moves the block to a
    // spare. An image has no spares: it is a write/verify here.
    if (op != 0) {
        state_ = op == 1 ? Write : op == 2 ? WriteVerify : WriteSpare;
        verifyWrite_ = op != 1;
        return;
    }
    state_ = Read;
    buffer_.fill(0);
    length_ = buffer_.size();
    auto* data = buffer_.data() + 4;
    if (block_ == 0xffffff) {
        // [B] ProFile Communication Protocol p. 5 (page image read), the
        // spare table: the name (13 bytes), the device number, the firmware
        // revision (2), the user blocks (3, high first), the bytes a block
        // takes on the bus, 532 = $0214 (2), the spare sectors, $20, the
        // spares allocated and the bad blocks (one byte each, none here),
        // then the two lists, each closed by FF FF FF.
        // [C] Name and device number: the ID block the drive's low-level
        // format firmware writes (5 MB $4E3: spaces after the name, 00 00 00;
        // 10 MB 4.0 $A67: "PROFILE 10M" and two zeros, 00 00 10).
        // [C] Revision: the read/write firmware stamps its own, 03 98 in
        // 341-0080-B ($A2), 03 99 in the dumped 10 MB one ($1B4; a later
        // 10 MB firmware writes 04 04). [B] The document says "currently
        // 03 90". Until 2026-12-23 both sizes named themselves a 5 MB drive.
        const bool tenMeg = disk_.blockCount() == 19456;
        std::memcpy(data, tenMeg ? "PROFILE 10M\0\0" : "PROFILE      ", 13);
        data[15] = tenMeg ? 0x10 : 0;
        data[16] = 3; data[17] = tenMeg ? 0x99 : 0x98;
        data[18] = uint8_t(disk_.blockCount() >> 16);
        data[19] = uint8_t(disk_.blockCount() >> 8);
        data[20] = uint8_t(disk_.blockCount());
        data[21] = 2; data[22] = 0x14;
        data[23] = 0x20;
        std::memset(data + 26, 0xff, 6);
    } else if (block_ >= disk_.blockCount()) {
        // [B] ProFile Communication Protocol p. 4: status byte 3 bit 6,
        // "block number invalid"; bit 0 of byte 1, the operation failed.
        // [B] p. 2 and [C] 341-0080-B $1B1: $FFFFFE is the drive's RAM
        // buffer, any other $FFxxxx an invalid block. The buffer is not
        // modelled: $FFFFFE is answered as invalid too.
        buffer_[0] = 1;
        buffer_[2] = 0x40;
    } else if (!disk_.readBlock(block_, data)) buffer_[0] = 1;
    takeResetBit();
}

uint8_t ProFileCard::deviceSelectRead(uint8_t reg)
{
    if (reg == 2) {
        const auto* clock = busCycleCounter();
        const bool ready = !readyDelay_ || (clock && *clock >= poweredAt_ && *clock - poweredAt_ >= readyDelay_);
        return (presenting_ && ready ? 0 : 0x80) | (disk_.isLoaded() ? 0 : 1);
    }
    if (reg == 3) linesOn_ = false;
    if (reg != 1) return openBus();
    if (presenting_) return state_;
    if (phase_ != Sending || cursor_ >= length_) return 0;
    const uint8_t value = buffer_[cursor_++];
    if (cursor_ == length_) { state_ = Command; phase_ = Idle; }
    return value;
}

void ProFileCard::deviceSelectWrite(uint8_t reg, uint8_t value)
{
    if (reg == 3) linesOn_ = true;
    if (reg != 0) return;
    latch_ = value;
    if (presenting_) return;
    if (phase_ == CommandBytes) {
        if (cursor_ < 6) buffer_[cursor_++] = value;
    } else if (phase_ == Receiving) {
        if (cursor_ < 532) buffer_[cursor_++] = value;
        else overrun_ = true;
    }
}
}
