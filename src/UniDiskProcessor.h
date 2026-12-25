// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "M6502.h"
#include "IWMDevice.h"
#include "Sony35Drive.h"
#include <array>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace pom2 {

// Drive-side execution for the CONTROL/STATUS services of the UniDisk 3.5.
// The host-facing packet transport remains SmartPortBusDevice.
class UniDiskProcessor final : private Memory::ForeignBus {
public:
    explicit UniDiskProcessor(Disk35Image& image);
    bool start();
    /// The SmartPort bus reset: the 65C02 restarts, the drive's RAM stays.
    bool busReset();
    uint8_t control(uint8_t code, size_t count, const std::vector<uint8_t>& wire,
                    uint8_t unit, uint32_t lastBlock);
    void status(uint8_t* result) const;
    /// Every call but STATUS clears the bytes STATUS $05 reports.
    void clearCallStatus();
    /// CONTROL $00: the ROM's own reset of its hook and mark tables.
    void resetHooks();
    // Levels at the addressed drive while the host submits a CONTROL packet.
    void setBusInputs(bool last, bool enabled, bool request) {
        lastOnChain_ = last;
        busEnabled_ = enabled;
        request_ = request;
    }
    bool passesEnable() const { return (gate0_ & 4) != 0; }
    void mediaChanged() { drive_.notifyMediaChange(); }
    /// An eject strobed by a downloaded routine (Sony35Drive::setEjectHandler).
    void setEjectHandler(std::function<void()> handler) { drive_.setEjectHandler(std::move(handler)); }

    void appendState(std::vector<uint8_t>& out) const;
    bool restoreState(const uint8_t* data, size_t size, const UniDiskProcessor* previous);

private:
    bool loadFirmware();
    uint8_t read(uint16_t address) override;
    void write(uint16_t address, uint8_t value) override;
    bool runUntil(uint16_t address);
    bool call(uint16_t entry, uint16_t stop = 0xdfff);
    void selectBlock(uint32_t block);
    void strobe(uint8_t reg);   // one command register of the mechanism

    Disk35Image& image_;
    Memory memory_;
    M6502 cpu_{&memory_};
    IWMDevice iwm_;
    Sony35Drive drive_;
    std::array<uint8_t, 8192> rom_{};
    std::array<uint8_t, 2048> ram_{};
    const std::vector<uint8_t>* incoming_ = nullptr; // borrowed only during control()
    size_t wireOffset_ = 0;
    bool ackSeen_ = false, receiving_ = false;
    bool lastOnChain_ = true, busEnabled_ = false, request_ = false;
    uint8_t gate0_ = 0, gate1_ = 0;
};
}
