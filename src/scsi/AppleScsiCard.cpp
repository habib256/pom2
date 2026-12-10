// SPDX-License-Identifier: GPL-3.0-or-later
#include "AppleScsiCard.h"
#include <algorithm>
#include <cstring>

namespace pom2::scsi {

AppleScsiCard::~AppleScsiCard()
{
    // A notch flipped after a successful WRITE blocks new guest writes.
    // saveDirty() still owes the accepted data to the backing file.
    for (auto& target : targets_)
        if (!target.disk.saveDirty())
            target.disk.rescueUnsaved("SCSI");
}

AppleScsiCard::AppleScsiCard(const std::array<uint8_t, 16384>& firmware) : rom_(firmware)
{
    for (auto& target : targets_) bus_.AttachTarget(&target);
    onReset();
}

void AppleScsiCard::onReset()
{
    bank_ = 0;
    controller_.Reset();
}

uint8_t AppleScsiCard::deviceSelectRead(uint8_t reg)
{
    if (reg < 8) return controller_.ReadRegister(reg);
    switch (reg) {
    case 8: return controller_.ReadDma();
    case 9: return 0x80;
    case 14: return controller_.IsDrq() ? 0x80 : 0;
    default: return 0xff;
    }
}

void AppleScsiCard::deviceSelectWrite(uint8_t reg, uint8_t value)
{
    if (reg < 8) controller_.WriteRegister(reg, value);
    else if (reg == 8) controller_.WriteDma(value);
    else if (reg == 10) bank_ = value;
    else if (reg == 11) controller_.Reset();
}

uint8_t AppleScsiCard::expansionRomRead(uint16_t offset)
{
    if (offset < 1024) return ram_[((bank_ >> 4) & 7) * 1024 + offset];
    return rom_[(bank_ & 15) * 1024 + (offset & 1023)];
}

void AppleScsiCard::expansionRomWrite(uint16_t offset, uint8_t value)
{
    if (offset < 1024) ram_[((bank_ >> 4) & 7) * 1024 + offset] = value;
}

void AppleScsiCard::DiskTarget::ResetTarget()
{
    writeMedia = 0;
    writeCount = 0;
    sense = asc = 0;
}

void AppleScsiCard::DiskTarget::BeginCommand(const std::vector<uint8_t>& cdb, uint64_t,
                                             ScsiCommandResult& result)
{
    writeCount = 0;
    auto fail = [&](uint8_t key, uint8_t additional) {
        result.status = ScsiStatus::CheckCondition;
        result.dataIn.clear();
        sense = key;
        asc = additional;
    };
    const uint8_t cmd = cdb[0];
    const uint32_t blocks = static_cast<uint32_t>(disk.blockCount());
    switch (cmd) {
    case 0x00: case 0x01: case 0x1b: case 0x1e: return;
    case 0x03:
        result.dataIn.resize(18);
        result.dataIn[0] = 0x70;
        result.dataIn[2] = sense;
        result.dataIn[7] = 10;
        result.dataIn[12] = asc;
        result.dataIn.resize(cdb[4] ? std::min<int>(18, cdb[4]) : 4);
        sense = asc = 0;
        return;
    case 0x12:
        result.dataIn.resize(36);
        result.dataIn[2] = 1;
        result.dataIn[4] = 31;
        std::memcpy(result.dataIn.data() + 8, "POM2    SCSI DISK       0001", 28);
        result.dataIn.resize(std::min<int>(36, cdb[4]));
        return;
    case 0x1a:
        result.dataIn = {3, 0, uint8_t((disk.isWriteProtected() || !disk.isWriteBackEnabled()) ? 128 : 0), 0};
        result.dataIn.resize(std::min<int>(4, cdb[4]));
        return;
    case 0x25: {
        const uint32_t last = blocks ? blocks - 1 : 0;
        result.dataIn = {uint8_t(last >> 24), uint8_t(last >> 16), uint8_t(last >> 8),
                         uint8_t(last), 0, 0, 2, 0};
        return;
    }
    default: break;
    }
    const bool ten = cmd == 0x28 || cmd == 0x2a;
    if (!ten && cmd != 8 && cmd != 10) { fail(5, 0x20); return; }
    const uint32_t block = ten ? (uint32_t(cdb[2]) << 24 | uint32_t(cdb[3]) << 16 |
                                  uint32_t(cdb[4]) << 8 | cdb[5])
                               : ((cdb[1] & 31u) << 16 | unsigned(cdb[2]) << 8 | cdb[3]);
    const unsigned count = ten ? (unsigned(cdb[7]) << 8 | cdb[8]) : cdb[4] ? cdb[4] : 256u;
    if (block > blocks || count > blocks - block) { fail(5, 0x21); return; }
    if (cmd == 10 || cmd == 0x2a) {
        if (disk.isWriteProtected() || !disk.isWriteBackEnabled()) { fail(7, 0x27); return; }
        writeBlock = block;
        writeCount = count;
        writeMedia = disk.mountId();
        result.dataOutLength = size_t(count) * 512;
        return;
    }
    result.dataIn.resize(size_t(count) * 512);
    for (unsigned i = 0; i < count; ++i)
        if (!disk.readBlock(block + i, result.dataIn.data() + i * 512)) {
            fail(3, 0x11);
            return;
        }
}

ScsiStatus AppleScsiCard::DiskTarget::FinishDataOut(const std::vector<uint8_t>& bytes,
                                                    uint64_t, uint64_t&)
{
    const unsigned count = writeCount;
    writeCount = 0;
    if (disk.mountId() != writeMedia || !disk.isLoaded()) {
        sense = 6; asc = 0x28;
        return ScsiStatus::CheckCondition;
    }
    if (bytes.size() != size_t(count) * 512) {
        sense = 5; asc = 0x24;
        return ScsiStatus::CheckCondition;
    }
    for (unsigned i = 0; i < count; ++i) {
        if (!disk.writeBlock(writeBlock + i, bytes.data() + i * 512)) {
            sense = disk.isWriteProtected() ? 7 : 3;
            asc = disk.isWriteProtected() ? 0x27 : 0x0c;
            return ScsiStatus::CheckCondition;
        }
    }
    return ScsiStatus::Good;
}

} // namespace pom2::scsi
