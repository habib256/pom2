// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Block512Backing.h"
#include "SlotPeripheral.h"
#include <array>

namespace pom2 {
class ProFileCard final : public SlotPeripheral {
public:
    explicit ProFileCard(const std::array<uint8_t, 2048>& rom) : rom_(rom) {}
    ~ProFileCard() override { ProFileCard::rescueUnsavedMedia(); }
    void rescueUnsavedMedia() override { if (!disk_.saveDirty()) disk_.rescueUnsaved("ProFile"); }
    // [B] ProFile Communication Protocol (Apple, n.d.) p. 1 (page image): at
    // power-on the drive's processor "waits 18 seconds for the disk to come
    // up to speed", then reads every block, "about 55 seconds", more with
    // errors, "without the CMD - BSY handshakes"; only then is it ready.
    // POM2 starts ready unless a delay is set here.
    void setReadyDelay(uint64_t cycles) { readyDelay_ = cycles; }
    void onPowerCycle() override { poweredAt_ = busCycleCounter() ? *busCycleCounter() : 0; onReset(); }
    bool mount(const std::string& path, size_t blocks);
    std::string_view name() const override { return "Apple ProFile"; }
    void onReset() override;
    uint8_t deviceSelectRead(uint8_t reg) override;
    void deviceSelectWrite(uint8_t reg, uint8_t value) override;
    uint8_t slotRomRead(uint8_t offset) override;
    void slotRomWrite(uint8_t offset, uint8_t) override { selectLine(offset); }
    bool takesC800() const override { return true; }
    uint8_t expansionRomRead(uint16_t offset) override {
        return offset < 0x700 ? rom_[offset] : openBus();
    }
private:
    // [B] ProFile Communication Protocol (Apple, n.d.) p. 2, "PROFILE's Next
    // Action" table, page image read: $01 get a command, $02 read a block,
    // $03 receive write data, $04 receive write/verify data, $06 do the
    // write. [C] 341-0080-B: $05 receive the data of a forced-spare write.
    // A reply other than $55 drops the drive back to $01 (selectLine).
    enum State : uint8_t { Command = 1, Read = 2, Write = 3, WriteVerify = 4, WriteSpare = 5, Written = 6 };
    enum Phase { Idle, CommandBytes, Receiving, Sending };
    static constexpr unsigned kCommandLine = 0, kReset = 4;   // 9334 outputs
    void selectLine(uint8_t offset);
    void resetDrive();
    void command();
    void acknowledge();
    void takeResetBit();
    std::array<uint8_t, 2048> rom_;
    Block512Backing disk_;
    std::array<uint8_t, 536> buffer_{}; // four status bytes, data, tags
    size_t cursor_ = 0, length_ = 0;
    uint32_t block_ = 0;
    uint64_t poweredAt_ = 0, readyDelay_ = 0;
    uint8_t latch_ = 0;
    bool linesOn_ = false;       // the 9334, by $C0n3 (selectLine)
    Phase phase_ = Idle;
    State state_ = Command;
    bool presenting_ = false, verifyWrite_ = false;
    bool overrun_ = false;       // more than 532 data bytes were sent
    bool wasReset_ = false;      // not told in a status yet
};
}
