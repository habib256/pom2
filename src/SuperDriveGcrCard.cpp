// SPDX-License-Identifier: GPL-3.0-or-later
#include "SuperDriveGcrCard.h"

namespace pom2 {

// [D] MAME mame0288 a2superdrive.cpp, C16M and hdsel_w: 15.6672 MHz / 2
// in GCR mode. The card CPU instead runs at twice the motherboard rate.
static constexpr double kGcrTickHz = 15667200.0 / (2 * POM2_IWM_TICKS_PER_CPU_CYCLE);

SuperDriveGcrCard::~SuperDriveGcrCard() { SuperDriveGcrCard::rescueUnsavedMedia(); }

void SuperDriveGcrCard::rescueUnsavedMedia()
{
    for (auto& image : images_)
        if (!image.saveDirty()) image.rescueUnsaved("SuperDrive");
}

SuperDriveGcrCard::SuperDriveGcrCard(const std::array<uint8_t, 32768>& firmware)
    : rom_(firmware)
{
    memory_.setForeignBus(this);
    cpu_.setDiagnostics(false);
    cpu_.setCpuMode(M6502::CpuMode::CMOS);
    for (unsigned i = 0; i < drives_.size(); ++i) {
        drives_[i].setStandardClock(kGcrTickHz);
        drives_[i].setImage(&images_[i]);
    }
    iwm_.setPhasesCallback([this](uint8_t phases) {
        if (auto* drive = iwm_.getSony35()) drive->seekPhaseW(phases, iwm_.emuCycles());
    });
    iwm_.setDevselCallback([this](uint8_t selected) {
        iwm_.setSony35(selected == 1 || selected == 2 ? &drives_[selected - 1] : nullptr);
    });
    onReset();
}

bool SuperDriveGcrCard::mount(unsigned drive, const std::string& path)
{
    if (drive >= images_.size() || !images_[drive].loadFile(path)) return false;
    drives_[drive].notifyMediaChange();
    return true;
}

void SuperDriveGcrCard::onReset()
{
    bank_ = modeHistory_ = ismMode_ = parameterIndex_ = 0;
    cycleDebt_ = 0;
    iwm_.reset();
    cpu_.hardReset();
}

void SuperDriveGcrCard::setStandardClock(double hz)
{
    clock_.setBusClock(hz);
    if (hz > 0) cardCpuHz_ = 2 * hz;
}

void SuperDriveGcrCard::advanceCycles(int cycles)
{
    // [D] MAME mame0288 a2superdrive.cpp: slot clock x2.
    cycleDebt_ += int(clock_.busTicks(cycles)) * 2;
    if (cycleDebt_ > 0) cycleDebt_ -= cpu_.run(cycleDebt_);
}

uint8_t SuperDriveGcrCard::deviceSelectRead(uint8_t bank)
{
    bank_ = bank & 15;
    return openBus();
}

// [D] MAME mame0288 a2superdrive.cpp read_c800, Casso c57c591:
// banked 1 KiB followed by fixed RAM at $7C00.
size_t SuperDriveGcrCard::window(uint16_t offset) const
{
    return offset < 1024 ? bank_ * 1024 + offset : 0x7800 + (offset & 2047);
}

uint8_t SuperDriveGcrCard::expansionRomRead(uint16_t offset) { return ram_[window(offset)]; }
void SuperDriveGcrCard::expansionRomWrite(uint16_t offset, uint8_t data) { ram_[window(offset)] = data; }

uint8_t SuperDriveGcrCard::read(uint16_t address)
{
    if ((address >> 8) == 0x0a) return accessIo(address, false, 0);
    return address < 0x8000 ? ram_[address] : rom_[address - 0x8000];
}

void SuperDriveGcrCard::write(uint16_t address, uint8_t data)
{
    if ((address >> 8) == 0x0a) accessIo(address, true, data);
    else if (address < 0x8000) ram_[address] = data;
}

uint8_t SuperDriveGcrCard::accessIo(uint16_t address, bool writing, uint8_t data)
{
    const uint64_t now = memory_.getCycleCounter();
    const uint64_t elapsed = now >= lastCardCycle_ ? now - lastCardCycle_ : 0;
    lastCardCycle_ = now;
    const double ticks = swimFraction_ + elapsed * kGcrTickHz / cardCpuHz_;
    swimTicks_ += static_cast<uint64_t>(ticks);
    swimFraction_ = ticks - static_cast<uint64_t>(ticks);
    iwm_.tick(swimTicks_);
    if (address >= 0x0a10) {
        if (address == 0x0a40 || address == 0x0a41)
            for (auto& drive : drives_) drive.ssW(address & 1);
        return 0;
    }

    const uint8_t reg = address & 15;
    if (ismMode_ & 64) return accessIsm(reg, writing, data);
    if (!writing) return iwm_.read(reg);
    // [C] 341-0438-A $96E9..$9708 switches personalities by writing
    // mode bit 6 high, low, high, high, then checks the phase register.
    // [B] SWIM Chip User's Reference (Jan. 1988) p. 12 (text): the same sequence.
    if (reg == 15 && (iwm_.control() & 0x50) == 0x40) {
        modeHistory_ = uint8_t(((modeHistory_ << 1) | ((data >> 6) & 1)) & 15);
        if (modeHistory_ == 11) {
            modeHistory_ = parameterIndex_ = 0;
            ismMode_ = 0x40;
            phase_ = 0xf0;
        }
    }
    iwm_.write(reg, data);
    return 0;
}

uint8_t SuperDriveGcrCard::accessIsm(uint8_t reg, bool writing, uint8_t data)
{
    // [C] 341-0438-A $9703..$9748: phase, mode, sixteen parameter
    // bytes and clear-mode exit. GCR disk transfers use IWM mode.
    if (writing && reg == 3) parameters_[parameterIndex_++ & 15] = data;
    if (!writing && reg == 11) return parameters_[parameterIndex_++ & 15];
    if (writing && reg == 4) phase_ = data;
    if (!writing && reg == 12) return phase_;
    if (!writing && reg == 14) return ismMode_;
    if (writing && (reg == 6 || reg == 7))
        ismMode_ = reg == 6 ? uint8_t(ismMode_ & ~data) : uint8_t(ismMode_ | data);
    // [B] SWIM Chip User's Reference (Jan. 1988) p. 21: "The counter is set to zero
    // after any access is made to the Mode 0 register (register 6)", not 7.
    if (reg == 6) parameterIndex_ = 0;
    return 0;
}

} // namespace pom2
