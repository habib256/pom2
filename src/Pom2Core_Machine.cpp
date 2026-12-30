// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// The SDK's machine options beside the motherboard: a socket accelerator and
// the beam-paced run that goes with it, the No-Slot Clock, and a RamWorks
// III. Split from Pom2Core.cpp (file-size rule R0, docs/decisions/
// project-scope.md); same Core::Impl (Pom2CoreImpl.h).

#include "Pom2CoreImpl.h"
#include "ProDOSHardDiskCard.h"
#include "Block512Backing.h"
#include "SmartPortCard.h"
#include "SmartPort35Unit.h"
#include "DiskIICard.h"

#include "FloppySoundDevice.h"
#include "HostClock.h"
#include "InputEvent.h"
#include "NoSlotClock.h"
#include "SlotBus.h"
#include "SlotPeripheral.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <memory>
#include <utility>

namespace pom2 {

bool Core::attachNoSlotClock(std::int64_t startEpoch)
{
    if (impl_->noSlotClock) {
        impl_->error = "A No-Slot Clock is already attached";
        return false;
    }
    if (startEpoch >= kClockStartEnd) {
        impl_->error = "The No-Slot Clock's start date is out of range";
        return false;
    }
    auto* impl = impl_.get();
    // The start lives in the machine, not in the callable: a restore sets it
    // from the snapshot, and a start < 0 is the host's clock.
    pom2::NoSlotClock::TimeFn source = [impl]() {
        if (impl->clockStartEpoch < 0) return localTimeOf(std::time(nullptr));
        // Beam time: an accelerator speeds the CPU, not the clock chip. The
        // machine's own zone: two hosts replaying one state in two time zones
        // must read one date.
        const auto elapsed = static_cast<std::int64_t>(
            static_cast<double>(impl->memory.videoNow()) / impl->cpuClockHz);
        std::tm tm = utcTime(static_cast<std::time_t>(
            impl->clockStartEpoch + elapsed + impl->clockUtcOffset));
        return tm;
    };
    impl_->clockStartEpoch = startEpoch;
    impl_->clockUtcOffset = startEpoch >= 0 ? utcOffsetSeconds(static_cast<std::time_t>(startEpoch)) : 0;
    impl_->noSlotClock = std::make_unique<pom2::NoSlotClock>(
        std::move(source), [impl]() { return impl->clockStartEpoch >= 0; },
        [impl]() {
            if (impl->clockStartEpoch < 0) return hostCentisecondsNow();
            const double elapsed = static_cast<double>(impl->memory.videoNow()) / impl->cpuClockHz;
            return static_cast<int>((elapsed - std::floor(elapsed)) * 100.0);
        });
    impl_->memory.setNoSlotClock(impl_->noSlotClock.get());
    impl_->error.clear();
    return true;
}

bool Core::noSlotClockAttached() const
{
    return impl_->noSlotClock != nullptr;
}

bool Core::setRamWorksBanks(int banks)
{
    if (!impl_->iieMemory || impl_->iicClass() || banks < 1 || banks > 128) {
        impl_->error = "RamWorks III needs a //e and 1 to 128 banks";
        return false;
    }
    // The aux slot may be taken (a Premium SoftCard //e, whose Z80 lives in
    // that RAM): refused BEFORE Memory is touched — setRamWorksBanks wipes
    // the auxiliary memory, and a refusal must leave the running CP/M alone.
    if (impl_->memory.auxSlotPort() && banks != 1) {
        impl_->error = "the auxiliary slot is taken: no RamWorks III beside that card";
        return false;
    }
    impl_->memory.setRamWorksBanks(static_cast<std::uint32_t>(banks));
    impl_->error.clear();
    return true;
}

int Core::ramWorksBanks() const
{
    return static_cast<int>(impl_->memory.ramWorksBanks());
}

void Core::Impl::plug(int slot, std::unique_ptr<SlotPeripheral> card)
{
    card->setStandardClock(cpuClockHz);
    card->setCpuClock(cpuClockHz * appliedSpeed);
    card->setMachineCpuClock(cpuClockHz * appliedSpeed);
    memory.slotBus().plug(slot, std::move(card));
}

void Core::Impl::applySpeed(double multiplier)
{
    if (multiplier == appliedSpeed) return;
    appliedSpeed = multiplier;
    const double stockHz = cpuClockHz;
    const double hz = stockHz * multiplier;
    // As EmulationController::applyAcceleratorClock: the beam keeps the
    // crystal's time, the speaker stamps stock time from this cycle on, and
    // the cards are told the CPU's clock (their AYs keep the bus clock).
    memory.setVideoClockRatio(1.0 / multiplier);
    speaker.setCpuClockAt(memory.getCycleCounter(), hz, stockHz);
    cassette.setCpuClock(stockHz);   // the deck runs on the crystal (Memory::cassetteAdvanceCycles)
    if (driveSound525) driveSound525->setCpuClock(stockHz);   // the Disk II stamps stock time
    if (driveSound35) driveSound35->setCpuClock(hz);
    for (int slot = 0; slot < SlotBus::kSlotCount; ++slot)
        if (SlotPeripheral* card = memory.slotBus().peripheral(slot)) {
            card->setCpuClock(hz);
            card->setMachineCpuClock(hz);
        }
}

bool Core::setAccelerator(Accelerator model)
{
    const bool plusMachine = impl_->machine == Machine::AppleIIcPlus;
    // The Zip Chip fits a ][ / ][+ and a plain //c (ZipChip.h § Machines);
    // the FASTChip is a //e part ([B] its User's Guide v0.06 p. 26,
    // FastChip.h). Any machine without //e memory is a ][ / ][+ here, a
    // Custom one included (the libretro core's ][+ with a 65C02):
    // Memory::activeAccel would seat the FASTChip there and never decode it.
    const bool apple2 = !impl_->iieMemory;
    if ((plusMachine || apple2 || impl_->machine == Machine::AppleIIc) &&
        model == Accelerator::FastChip) {
        impl_->error = "This machine cannot take that accelerator";
        return false;
    }
    pom2::CpuSocketAccelerator* part = nullptr;
    const double stock = impl_->cpuClockHz;
    if (model == Accelerator::ZipChip) {
        impl_->zipChip = pom2::ZipChip{};
        impl_->zipChip.setStockClockHz(stock);
        // [D] MAME apple2e.cpp:1505 (accel_reset) @ mame0289: the //c+ comes up fast.
        impl_->zipChip.setBootFast(true);
        impl_->zipChip.setSoldered(plusMachine);
        impl_->zipChip.onReset(impl_->memory.getCycleCounter());
        part = &impl_->zipChip;
    } else if (model == Accelerator::FastChip) {
        impl_->fastChip = pom2::FastChip{};
        impl_->fastChip.setStockClockHz(stock);
        impl_->fastChip.onReset(impl_->memory.getCycleCounter());
        part = &impl_->fastChip;
    }
    impl_->memory.setCpuSocketAccelerator(part);
    impl_->acceleratorModel = model;
    impl_->applySpeed(std::max(1e-3, impl_->memory.cpuSpeedMultiplier()));
    impl_->error.clear();
    return true;
}

Accelerator Core::accelerator() const
{
    return impl_->acceleratorModel;
}

double Core::cpuSpeedMultiplier() const
{
    return impl_->memory.cpuSpeedMultiplier();
}

int Core::runVideo(int videoCycles)
{
    if (videoCycles <= 0) return 0;
    if (impl_->acceleratorModel == Accelerator::None && impl_->appliedSpeed == 1.0)
        return run(videoCycles);
    // The application's chunk loop (EmulationController::runFor): each
    // slice is sized from the speed the guest has selected now.
    constexpr int kSlice = 4096;
    double done = 0.0;
    while (done < videoCycles) {
        const double speed = std::max(1e-3, impl_->memory.cpuSpeedMultiplier());
        impl_->applySpeed(speed);
        const double remaining = std::ceil((videoCycles - done) * speed);
        const int slice = static_cast<int>(std::min<double>(kSlice, std::max(1.0, remaining)));
        const int ran = run(slice);
        done += static_cast<double>(ran > 0 ? ran : slice) / speed;
    }
    return static_cast<int>(std::lround(done));
}

// ---- Media detached from their files (core.hpp) ----------------------------

bool Core::detachDisk(int drive)
{
    if (!impl_->diskII || !DiskIICard::validDrive(drive) || !impl_->diskII->isDiskLoaded(drive)) {
        impl_->error = "No disk in that drive";
        return false;
    }
    impl_->diskII->driveImage(drive).detachFromHost();
    impl_->error.clear();
    return true;
}

bool Core::detachSmartPortDisk(int unit)
{
    if (!smartPortDiskInserted(unit)) {
        impl_->error = "No SmartPort disk in that unit";
        return false;
    }
    if (impl_->plus)
        impl_->plus->image35[unit].detachFromHost();
    else
        static_cast<SmartPort35Unit*>(impl_->smartPort->unit(static_cast<std::size_t>(unit)))->image().detachFromHost();
    impl_->error.clear();
    return true;
}

bool Core::detachHardDisk()
{
    auto* card = dynamic_cast<SlotPeripheral*>(impl_->hardDisk);   // a SmartPort on a //c
    if (!card) {
        impl_->error = "No hard disk card";
        return false;
    }
    const auto backings = card->blockBackings();     // unit 0: drive 1
    if (!backings.empty() && backings[0] && backings[0]->isLoaded()) {
        backings[0]->detachFromHost();
        impl_->error.clear();
        return true;
    }
    impl_->error = "No volume in that unit";
    return false;
}

}  // namespace pom2
