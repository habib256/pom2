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
    presenting_ = false;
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
        if (latch_ == 0x55) acknowledge();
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
    case Write: phase_ = Receiving; break;
    case Written: {
        bool ok = disk_.writeBlock(block_, buffer_.data()) && disk_.saveDirty();
        if (ok && verifyWrite_) {
            std::array<uint8_t, 512> read{};
            ok = disk_.readBlock(block_, read.data()) && std::equal(read.begin(), read.end(), buffer_.begin());
        }
        buffer_.fill(0);
        buffer_[0] = ok ? 0 : 1;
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
    if (op == 1 || op == 2) {
        state_ = Write;
        verifyWrite_ = op == 2;
        return;
    }
    state_ = Read;
    buffer_.fill(0);
    length_ = 4;
    if (op != 0) { buffer_[0] = 1; return; }
    length_ = buffer_.size();
    auto* data = buffer_.data() + 4;
    if ((block_ >> 16) == 0xff) {
        std::memcpy(data, "PROFILE      ", 13);
        data[16] = 3; data[17] = 0x98;
        data[19] = uint8_t(disk_.blockCount() >> 8);
        data[20] = uint8_t(disk_.blockCount());
        data[21] = 2; data[22] = 20;
    } else if (!disk_.readBlock(block_, data)) buffer_[0] = 1;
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
