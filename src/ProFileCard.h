// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Block512Backing.h"
#include "SlotPeripheral.h"
#include <array>

namespace pom2 {
class ProFileCard final : public SlotPeripheral {
public:
    explicit ProFileCard(const std::array<uint8_t, 2048>& rom) : rom_(rom) {}
    ~ProFileCard() override { if (!disk_.saveDirty()) disk_.rescueUnsaved("ProFile"); }
    // [D] Casso c57c591 ProFileDrive::IsBusy. The disk is present during
    // spin-up, but the drive cannot assert its handshake until it is ready.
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
    // The offered state is repeated until the initiator acknowledges with $55.
    enum State : uint8_t { Command = 1, Read = 2, Write = 4, Written = 6 };
    enum Phase { Idle, CommandBytes, Receiving, Sending };
    void selectLine(uint8_t offset);
    void command();
    void acknowledge();
    std::array<uint8_t, 2048> rom_;
    Block512Backing disk_;
    std::array<uint8_t, 536> buffer_{}; // four status bytes, data, tags
    size_t cursor_ = 0, length_ = 0;
    uint32_t block_ = 0;
    uint64_t poweredAt_ = 0, readyDelay_ = 0;
    uint8_t lines_ = 0, latch_ = 0;
    Phase phase_ = Idle;
    State state_ = Command;
    bool presenting_ = false, verifyWrite_ = false;
};
}
