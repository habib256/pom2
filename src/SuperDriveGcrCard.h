// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "Disk35Image.h"
#include "IWMDevice.h"
#include "M6502.h"
#include "SlotBusClock.h"
#include "SlotPeripheral.h"
#include "Sony35Drive.h"

namespace pom2 {

// Apple II 3.5 Disk Controller, 341-0438-A, GCR operation.
class SuperDriveGcrCard : public SlotPeripheral, private Memory::ForeignBus {
public:
    ~SuperDriveGcrCard() override;
    void rescueUnsavedMedia() override;
    explicit SuperDriveGcrCard(const std::array<uint8_t, 32768>& firmware);
    bool mount(unsigned drive, const std::string& path);
    const Disk35Image& image(unsigned drive) const { return images_.at(drive); }
    std::string_view name() const override { return "SuperDrive (800K, Apple firmware)"; }
    void advanceCycles(int cycles) override;
    void setMachineCpuClock(double hz) override { clock_.setCpuClock(hz); }
    void setStandardClock(double hz) override;
    void onReset() override;
    uint8_t deviceSelectRead(uint8_t bank) override;
    void deviceSelectWrite(uint8_t bank, uint8_t) override { bank_ = bank & 15; }
    uint8_t slotRomRead(uint8_t offset) override { return ram_[0x7b00 + offset]; }
    bool takesC800() const override { return true; }
    uint8_t expansionRomRead(uint16_t offset) override;
    void expansionRomWrite(uint16_t offset, uint8_t data) override;

private:
    uint8_t read(uint16_t address) override;
    void write(uint16_t address, uint8_t data) override;
    uint8_t accessIo(uint16_t address, bool writing, uint8_t data);
    uint8_t accessIsm(uint8_t reg, bool writing, uint8_t data);
    size_t window(uint16_t offset) const;
    void connectDrive();

    Memory memory_;
    M6502 cpu_{&memory_};
    std::array<uint8_t, 32768> ram_{}, rom_;
    std::array<Disk35Image, 2> images_;
    std::array<Sony35Drive, 2> drives_;
    IWMDevice iwm_;
    SlotBusClock clock_;
    // The IWM backend accepts groups of seven controller clocks per tick.
    uint64_t lastCardCycle_ = 0, swimTicks_ = 0;
    double swimFraction_ = 0, cardCpuHz_ = 2.0 * POM2_CPU_CLOCK_HZ;
    int cycleDebt_ = 0;
    uint8_t bank_ = 0, modeHistory_ = 0, ismMode_ = 0, parameterIndex_ = 0, phase_ = 0,
            setup_ = 0, selected_ = 0;
    std::array<uint8_t, 16> parameters_{};
};

} // namespace pom2
