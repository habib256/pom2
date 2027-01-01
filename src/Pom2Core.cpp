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

#include "Pom2CoreImpl.h"

#include "Apple2Display.h"
#include "AudioMix.h"
#include "CassetteDevice.h"
#include "CassetteRecords.h"
#include "CpuClock.h"
#include "DiskIICard.h"
#include "EzColorCard.h"
#include "FloppySoundDevice.h"
#include "M6502.h"
#include "Memory.h"
#include "AudioSource.h"   // AudioSource + RateAware, named in setAudioSampleRate
#include "Disk35Image.h"
#include "IIcExternalSmartPort.h"
#include "IIcMouse.h"
#include "IWMDevice.h"
#include "LeChatMauveCard.h"
#include "MediaNotch.h"
#include "MediaWritePolicy.h"
#include "Mockingboard.h"
#include "NoSlotClock.h"   // Core::Impl owns one: its destructor needs the type
#include "PhasorCard.h"
#include "PassportMidiCard.h"
#include "ProfileBurstBoard.h"
#include "ReadWholeFile.h"
#include "Sha256.h"
#include "Version.h"
#include "MountableMediaCard.h"
#include "MouseCard.h"
#include "MouseCardAppleWin.h"
#include "ProDOSHardDiskCard.h"
#include "SlotBus.h"
#include "SmartPort35Unit.h"
#include "SmartPortCard.h"
#include "SmartPortHdvUnit.h"
#include "SmartPortHub.h"
#include "Sony35Drive.h"
#include "SpeakerDevice.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <cstring>
#include <iterator>
#include <limits>
#include <utility>
#include <vector>

// The commit this archive was built from. cmake/Pom2CoreBuildId.cmake writes it
// on every build, so it cannot go stale the way a configure-time value does.
#include "Utf8Path.h"
#if __has_include("Pom2CoreBuildId.h")
#include "Pom2CoreBuildId.h"
#else
#define POM2_CORE_COMMIT "unknown"
#endif

namespace pom2 {

Core::Impl::Impl(const CoreConfig& requested)
    : cpu(&memory)
{
    cpu.setNcr65C02(true);   // the Apple's 65C02 is NCR's (M6502.h)
    const CoreConfig config = resolve(requested);
    machine = config.machine;
    iieMemory = config.iieMemory;
    busWatchSink.owner = this;
    memory.setCpu(&cpu);
    memory.setIIEMode(config.iieMemory);
    videoStandard = config.timing == VideoTiming::PAL
        ? ::VideoStandard::PAL
        : ::VideoStandard::NTSC;
    memory.setVideoStandard(videoStandard);
    cpu.setCpuMode(config.cpu == CpuModel::CMOS65C02
        ? M6502::CpuMode::CMOS
        : M6502::CpuMode::NMOS);
    display.setAuxMemory(memory.auxData());
    // The board's colour-burst gate (ProfileBurstBoard.h): the one the config
    // names, else the machine's — the 1977 ][ has the window before
    // Revision 7, every other machine (Custom included) the //e's.
    // [B] Sather, Understanding the Apple II pp. 8-5, 8-11 (OCR text); [F] a
    // machine names a model, not a board revision (ColourBurst.h, settled by
    // a board-revision setting).
    bool appleIIBoard = machine == Machine::AppleII;   // FromMachine, or past the last
    if (config.burstBoard == ColourBurstBoard::AppleIIBeforeRevision7) appleIIBoard = true;
    else if (config.burstBoard == ColourBurstBoard::AppleIIe) appleIIBoard = false;
    display.setBurstBoard(burstBoardOf(appleIIBoard));
    cpuClockHz = static_cast<double>(pom2VideoTiming(
        config.timing == VideoTiming::PAL
            ? ::VideoStandard::PAL
            : ::VideoStandard::NTSC).cpuClockHz);
    speaker.setCpuClock(cpuClockHz);
    cassette.setCpuClock(cpuClockHz);
    cassette.setStandardClock(cpuClockHz);   // the standard's crystal (CassetteDevice.h)
    cassette.setAudioAvailable(true);
    cassette.setAudioOutputSampleRate(audioSampleRate);
    memory.setSpeakerDevice(&speaker);
    memory.setCassetteDevice(&cassette);
    if (machine == Machine::AppleIIcPlus) wireIIcPlus();
    if (iicClass()) {
        // The //c's IOU mouse: no card, no ROM of its own — port 4 only
        // owns its lifecycle, IRQ and snapshot (SlotCardFactory
        // "iicmouse"). Its firmware page is $C400, $C700 on the //c+.
        auto mouse = std::make_unique<IIcMouse>(
            machine == Machine::AppleIIcPlus ? 7 : 4);
        mouseIic = mouse.get();
        // Its quadrature steps per beam line: stock clock in, so the //c+'s 4x (applySpeed) keeps it on the beam.
        mouse->setCpuClock(cpuClockHz); mouse->setStandardClock(cpuClockHz);
        // The firmware's screen holes follow its page: port 7 on the
        // //c+ ([C] apple2cp.rom bank 1 reads $047F/$04FF), port 4 on the
        // //c. setMouse read port 4's on a //c+ and never saw the cursor
        // move (bug hunt 2026-11-07).
        mouseSlot = machine == Machine::AppleIIcPlus ? 7 : 4;
        plug(4, std::move(mouse));
    }
}

bool Core::Impl::iicClass() const
{
    return machine == Machine::AppleIIc || machine == Machine::AppleIIcPlus;
}

// The //c+'s disk hardware, wired as tests/iicplus_boot35 and
// EmulationController wire it, before the ROM is loaded (the //c-class
// profile takes the IWM and the hub when it is built). The MIG drives
// the internal 3.5" Sony through the IWM; the external one joins the
// chain when a disk is first put in it. A Disk II card sits in slot 6
// from the start, sharing the IWM: the firmware reads the 5.25" port
// through it even with no 5.25" disk, and the floating bus there sends
// it down a branch the machine never takes.
void Core::Impl::wireIIcPlus()
{
    plus = std::make_unique<IIcPlusDisks>();
    for (int d = 0; d < 2; ++d) {
        plus->drive35[d].setImage(&plus->image35[d]);
        plus->drive35[d].setStandardClock(cpuClockHz);
    }
    plus->hub.attach(&plus->iwm);
    plus->hub.setSony35(&plus->drive35[0], nullptr, nullptr);
    memory.setIWM(&plus->iwm);
    memory.setSmartPortHub(&plus->hub);
    auto card = std::make_unique<DiskIICard>(DiskIICard::kDefaultSlot);
    card->setCpu(&cpu);
    card->setIWM(&plus->iwm);
    diskII = card.get();
    plug(DiskIICard::kDefaultSlot, std::move(card));
}

// The IWM's drive-disable timer runs on its own clock; the application
// pulses it on the machine's 4096-cycle grid (EmulationController.cpp,
// AdvanceDevice), and run() here after every slice of at most 4096 cycles,
// step() once 4096 cycles have passed.
void Core::Impl::tickIwm()
{
    if (!plus) return;
    plus->iwm.tick(memory.getCycleCounter());
    plus->lastIwmTick = memory.getCycleCounter();
}

CoreConfig Core::Impl::resolve(CoreConfig c)
{
    switch (c.machine) {
    case Machine::Custom:           break;
    case Machine::AppleII:          // the ][+'s board; its burst gate differs (Impl())
    case Machine::AppleIIPlus:      c.cpu = CpuModel::NMOS6502;  c.iieMemory = false; break;
    case Machine::AppleIIe:         c.cpu = CpuModel::NMOS6502;  c.iieMemory = true;  break;
    case Machine::AppleIIeEnhanced: c.cpu = CpuModel::CMOS65C02; c.iieMemory = true;  break;
    case Machine::AppleIIc:         c.cpu = CpuModel::CMOS65C02; c.iieMemory = true;  break;
    case Machine::AppleIIcPlus:     c.cpu = CpuModel::CMOS65C02; c.iieMemory = true;  break;
    }
    return c;
}

Core::Impl::~Impl()
{
    // ProDOSHardDiskCard has no save-on-destruction of its own: the
    // application flushes it before unplugging. The SmartPort HDV unit
    // does save, so this is what makes the two machines keep one promise.
    if (hardDisk) {
        for (int unit = 0; unit < 2; ++unit) {
            std::string ignored;
            (void)hardDisk->flushBay(unit, ignored);
        }
    }
    memory.setExternalSmartPort(nullptr);
    // The 3.5" disks' writes, as the application's eject would land them.
    if (plus) {
        for (auto& image : plus->image35)   // …and what fails goes to a rescue copy (MediaRescue.h)
            if (image.isLoaded() && image.hasUnsavedChanges() && !image.saveDirty()) (void)image.rescueUnsaved("SDK");
        memory.setIWM(nullptr);
        memory.setSmartPortHub(nullptr);
    }
    memory.setWatchSink(nullptr);
    memory.setCassetteDevice(nullptr);
    memory.setSpeakerDevice(nullptr);
}

Core::Core(CoreConfig config)
    : impl_(std::make_unique<Impl>(config))
{
}

Core::~Core() = default;
Core::Core(Core&&) noexcept = default;
Core& Core::operator=(Core&&) noexcept = default;

bool Core::loadRom(std::string_view path, bool lowerBankFor32K)
{
    const std::string ownedPath(path);
    // A //c's 32 KiB dump boots from its lower bank (IIcClassProfile).
    const bool loaded = impl_->memory.loadAppleIIRom(
        ownedPath.c_str(),
        lowerBankFor32K || impl_->iicClass()) != 0;
    impl_->error = loaded ? std::string{} : impl_->memory.getLastError();
    return loaded;
}

bool Core::loadCharacterRom(std::string_view path, int bank)
{
    const std::string ownedPath(path);
    const bool loaded = impl_->memory.loadCharRom(ownedPath.c_str(), bank) != 0;
    impl_->error = loaded ? std::string{} : impl_->memory.getLastError();
    return loaded;
}

std::string Core::lastError() const
{
    return impl_->error;
}

namespace {

// The ProDOS block-device signature, the check the emulator's own
// bootFromSlot makes. [B] ProDOS 8 Technical Note #20, "Mirrored Devices and
// SmartPort": ProDOS "checks each interface card ... for the ProDOS
// block-device signature bytes ($Cn01 = $20, $Cn03 = $00, and $Cn05 = $03)".
// (Cited to the 1979 Apple II Reference Manual before 2026-11-07, which
// predates ProDOS by four years.) $Cn07 is not checked: a SmartPort reads
// $00 there and the //c-class block stub $01.
template <typename Read>
bool hasBootSignature(Read read)
{
    return read(0x01) == 0x20 && read(0x03) == 0x00 && read(0x05) == 0x03;
}

} // namespace

bool Core::attachDiskII(std::string_view bootRom,
                        std::string_view sequencerRom,
                        int slot)
{
    if (slot < 1 || slot > 7) {
        impl_->error = "Disk II slot must be between 1 and 7";
        return false;
    }
    // A //c has no slots: its Disk II is the IWM behind $C0E0-$C0EF, and its
    // firmware's disk page is $C600.
    if (impl_->iicClass() && slot != DiskIICard::kDefaultSlot) {
        impl_->error = "The //c's disk port is slot 6";
        return false;
    }
    SlotPeripheral* existing = impl_->memory.slotBus().peripheral(slot);
    if (existing && existing != impl_->diskII) {
        impl_->error = "Slot " + std::to_string(slot) + " is already occupied";
        return false;
    }
    auto card = std::make_unique<DiskIICard>(slot);
    card->setCpu(&impl_->cpu);
    // The IWM hooks belong to a //c-class machine, as SlotCardFactory sets
    // them; the card's own default (on) is for hand-built test rigs.
    card->setIwmHost(impl_->iicClass());
    if (impl_->plus) card->setIWM(&impl_->plus->iwm);

    // Optional: without it the card boots with POM2's own PROM
    // (DiskIIBootRom.h), and a //c's $C600 is its system ROM anyway — which
    // is how a //c+ caller gives its built-in controller a sequencer.
    if (!bootRom.empty() && !card->loadBootRom(std::string(bootRom))) {
        impl_->error = "Cannot load Disk II boot ROM: " + std::string(bootRom);
        return false;
    }
    if (!sequencerRom.empty()
        && !card->loadLssRom(std::string(sequencerRom))) {
        impl_->error = "Cannot load Disk II sequencer ROM: "
                     + std::string(sequencerRom);
        return false;
    }

    // One controller per core: moving it retires the old one, whose
    // destructor writes its drives back.
    if (impl_->diskII && impl_->diskII->getSlot() != slot)
        impl_->memory.slotBus().unplug(impl_->diskII->getSlot());
    impl_->diskII = card.get();
    if (impl_->driveSound525) impl_->diskII->setFloppySound(impl_->driveSound525.get());
    impl_->plug(slot, std::move(card));
    impl_->error.clear();
    return true;
}

bool Core::setDiskII13SectorRoms(std::string_view bootRom13,
                                 std::string_view sequencerRom13)
{
    if (!impl_->diskII) {
        impl_->error = "Disk II controller is not attached";
        return false;
    }
    if (!bootRom13.empty() && !impl_->diskII->loadBootRom13(std::string(bootRom13))) {
        impl_->error = "Cannot load Disk II 13-sector boot ROM: " + std::string(bootRom13);
        return false;
    }
    if (!sequencerRom13.empty() && !impl_->diskII->loadLssRom13(std::string(sequencerRom13))) {
        impl_->error = "Cannot load Disk II 13-sector sequencer ROM: " + std::string(sequencerRom13);
        return false;
    }
    impl_->error.clear();
    return true;
}

bool Core::insertDisk(int drive, std::string_view path)
{
    if (!impl_->diskII) {
        impl_->error = "Disk II controller is not attached";
        return false;
    }
    if (!DiskIICard::validDrive(drive)) {
        impl_->error = "Disk II drive index must be 0 or 1";
        return false;
    }
    const bool inserted = impl_->diskII->insertDisk(drive, std::string(path));
    impl_->error = inserted ? std::string{}
                            : impl_->diskII->getLastError(drive);
    return inserted;
}

bool Core::ejectDisk(int drive)
{
    if (!impl_->diskII) {
        impl_->error = "Disk II controller is not attached";
        return false;
    }
    if (!DiskIICard::validDrive(drive)) {
        impl_->error = "Disk II drive index must be 0 or 1";
        return false;
    }
    const bool ejected = impl_->diskII->ejectDisk(drive);
    impl_->error = ejected ? std::string{}
                           : impl_->diskII->getLastError(drive);
    return ejected;
}

bool Core::diskInserted(int drive) const
{
    return impl_->diskII && impl_->diskII->isDiskLoaded(drive);
}

bool Core::diskReadRecently(std::uint64_t maxBusCycles) const
{
    return impl_->diskII && impl_->diskII->readRecently(maxBusCycles);
}

bool Core::diskBeingWritten(int drive) const
{ return impl_->diskII && impl_->diskII->writeSessionOpen(drive); }

bool Core::flushDisk(int drive)
{
    if (!impl_->diskII) {
        impl_->error = "Disk II controller is not attached";
        return false;
    }
    if (!DiskIICard::validDrive(drive)) {
        impl_->error = "Disk II drive index must be 0 or 1";
        return false;
    }
    const bool flushed = impl_->diskII->flushDrive(drive);
    impl_->error = flushed ? std::string{}
                           : impl_->diskII->getLastError(drive);
    if (!flushed && impl_->error.empty())
        impl_->error = "the image could not be saved";
    return flushed;
}

bool Core::setDiskWriteProtected(int drive, bool protectedOn)
{
    if (!impl_->diskII) {
        impl_->error = "Disk II controller is not attached";
        return false;
    }
    if (!DiskIICard::validDrive(drive)) {
        impl_->error = "Disk II drive index must be 0 or 1";
        return false;
    }
    if (!impl_->diskII->isDiskLoaded(drive)) {
        impl_->error = "No disk in that drive";
        return false;
    }
    // A protected image never saves (DiskImage::saveDirty), so writes the
    // guest already made go to the file first; a failed save refuses.
    if (protectedOn && !flushDisk(drive)) return false;
    // The write-back gate is what DiskImage::isWriteProtected() — the
    // guest's write-protect line — reads. Lifting it goes back to the
    // process policy, never above it.
    impl_->diskII->driveImage(drive).setWriteBackEnabled(
        !protectedOn && pom2::mediaWritableByDefault());
    impl_->error.clear();
    return true;
}

bool Core::diskWriteProtected(int drive) const
{
    return impl_->diskII && impl_->diskII->isDiskLoaded(drive)
        && impl_->diskII->driveImage(drive).isWriteProtected();
}

bool Core::bootDisk()
{
    // A //c's $C600 is its own system ROM: there the card's PROM is not read.
    if (!impl_->diskII || (!impl_->iicClass() && !impl_->diskII->hasBootRom())) {
        impl_->error = "Disk II boot requires a controller and its boot ROM";
        return false;
    }
    // The P5 PROM reads drive 1 and nothing else: with drive 0 empty it
    // waits for a sector that never comes, so the boot is refused here.
    if (!impl_->diskII->isDiskLoaded(0)) {
        impl_->error = "Disk II boots from drive 0, which is empty";
        return false;
    }
    coldBoot();
    impl_->diskII->seekTrack0();
    // The bus, not the card, after the reset — see bootSlot(): a //e maps its
    // 80-column firmware at $C300 out of reset ([B] Sather IIe pp. 5-23, 5-28, OCR).
    const int slot = impl_->diskII->getSlot();
    const auto cnxx = static_cast<std::uint16_t>(0xC000 | (slot << 8));
    if (!hasBootSignature([this, cnxx](std::uint8_t off) {
            return impl_->memory.memRead(static_cast<std::uint16_t>(cnxx + off));
        })) {
        impl_->error = "Slot " + std::to_string(slot)
                     + " boot PROM is not visible at $C" + std::to_string(slot)
                     + "00 on this machine; it was cold-booted";
        return false;
    }
    impl_->cpu.setProgramCounter(cnxx);
    impl_->error.clear();
    return true;
}

bool Core::attachSmartPort(int slot)
{
    if (impl_->machine == Machine::AppleIIcPlus) {
        impl_->error = "The //c+ has its 3.5\" drives built in; insertSmartPortDisk() mounts them";
        return false;
    }
    if (slot < 1 || slot > 7) {
        impl_->error = "SmartPort slot must be between 1 and 7";
        return false;
    }
    if (impl_->memory.slotBus().isPlugged(slot)) {
        impl_->error = "Requested SmartPort slot is already occupied";
        return false;
    }
    if (impl_->smartPort) {
        impl_->error = "A SmartPort controller is already attached";
        return false;
    }
    // Synthetic ROM only: SlotCardFactory loads roms/liron.rom on a //e, but
    // the facade reads no file it was not handed, and the HLE service entries
    // are the same either way. Two units — ProDOS drive 1 / drive 2 of the
    // slot; with eight, ProDOS 2.4 would remap the empty six onto free slots.
    auto card = std::make_unique<SmartPortCard>(slot);
    card->setSmartPortClass(!impl_->iicClass());
    card->setUnitCount(2);
    for (std::size_t unit = 0; unit < 2; ++unit)
        card->setUnit(unit, std::make_unique<SmartPort35Unit>());
    impl_->smartPort = card.get();
    impl_->plug(slot, std::move(card));
    impl_->error.clear();
    return true;
}

namespace {

SmartPortUnit* smartPortUnit(SmartPortCard* card, int unit, std::string& error)
{
    if (!card) {
        error = "SmartPort controller is not attached";
        return nullptr;
    }
    if (unit < 0 || unit > 1) {
        error = "SmartPort unit index must be 0 or 1";
        return nullptr;
    }
    return card->unit(static_cast<std::size_t>(unit));
}

} // namespace

namespace {

// The //c+'s 3.5" drives behind the SmartPort calls: unit 0 is the internal
// drive, unit 1 the external one.
bool validDrive35(int unit, std::string& error)
{
    if (unit < 0 || unit > 1) {
        error = "3.5\" drive index must be 0 (internal) or 1 (external)";
        return false;
    }
    return true;
}

} // namespace

bool Core::insertSmartPortDisk(int unit, std::string_view path)
{
    if (impl_->plus) {
        if (!validDrive35(unit, impl_->error)) return false;
        pom2::Disk35Image& image = impl_->plus->image35[unit];
        // The outgoing disk's writes first, as EmulationController::mount35:
        // a failed save keeps it mounted.
        if (image.isLoaded() && image.hasUnsavedChanges() && !image.saveDirty()) {
            impl_->error = image.lastError();
            return false;
        }
        pom2::Disk35Image staged;
        if (!staged.loadFile(std::string(path))) {
            impl_->error = staged.lastError();
            return false;
        }
        image = std::move(staged);
        if (unit == 1 && !impl_->plus->external35) {
            impl_->plus->hub.setSony35(&impl_->plus->drive35[0],
                                       &impl_->plus->drive35[1], nullptr);
            impl_->plus->external35 = true;
        }
        impl_->plus->drive35[unit].notifyMediaChange();
        impl_->error.clear();
        return true;
    }
    SmartPortUnit* target = smartPortUnit(impl_->smartPort, unit, impl_->error);
    if (!target) return false;
    // SmartPort35Unit::loadImage saves the outgoing disk's dirty blocks first
    // and leaves it mounted if that save fails.
    const bool inserted = target->loadImage(std::string(path));
    // A disk's protection is its own: the one before it took its tab with it.
    if (inserted) target->setWriteBackEnabled(pom2::mediaWritableByDefault());
    impl_->error = inserted ? std::string{} : target->lastError();
    return inserted;
}

bool Core::ejectSmartPortDisk(int unit)
{
    if (impl_->plus) {
        if (!validDrive35(unit, impl_->error)) return false;
        pom2::Disk35Image& image = impl_->plus->image35[unit];
        if (image.isLoaded() && image.hasUnsavedChanges() && !image.saveDirty()) {
            impl_->error = image.lastError();
            return false;
        }
        image.eject();
        impl_->plus->drive35[unit].notifyMediaChange();
        impl_->error.clear();
        return true;
    }
    SmartPortUnit* target = smartPortUnit(impl_->smartPort, unit, impl_->error);
    if (!target) return false;
    // Save-on-eject: a failed save keeps the disk mounted and dirty.
    const bool ejected = target->eject();
    impl_->error = ejected ? std::string{} : target->lastError();
    return ejected;
}

bool Core::smartPortDiskInserted(int unit) const
{
    if (impl_->plus)
        return unit >= 0 && unit <= 1 && impl_->plus->image35[unit].isLoaded();
    if (!impl_->smartPort || unit < 0 || unit > 1) return false;
    const SmartPortUnit* target =
        impl_->smartPort->unit(static_cast<std::size_t>(unit));
    return target && target->isLoaded();
}

bool Core::flushSmartPortDisk(int unit)
{
    if (impl_->plus) {
        if (!validDrive35(unit, impl_->error)) return false;
        pom2::Disk35Image& image = impl_->plus->image35[unit];
        const bool saved = !image.hasUnsavedChanges() || image.saveDirty();
        impl_->error = saved ? std::string{} : image.lastError();
        if (!saved && impl_->error.empty())
            impl_->error = "the image could not be saved";
        return saved;
    }
    SmartPortUnit* target = smartPortUnit(impl_->smartPort, unit, impl_->error);
    if (!target) return false;
    if (!target->hasUnsavedChanges()) {
        impl_->error.clear();
        return true;
    }
    const bool saved = target->saveDirty();
    impl_->error = saved ? std::string{} : target->lastError();
    if (!saved && impl_->error.empty())
        impl_->error = "the image could not be saved";
    return saved;
}

bool Core::setSmartPortDiskWriteProtected(int unit, bool protectedOn)
{
    if (!smartPortDiskInserted(unit)) {
        impl_->error = "No SmartPort disk in that unit";
        return false;
    }
    if (protectedOn && !flushSmartPortDisk(unit)) return false;
    const bool writeBack = !protectedOn && pom2::mediaWritableByDefault();
    if (impl_->plus)
        impl_->plus->image35[unit].setWriteBackEnabled(writeBack);
    else
        impl_->smartPort->unit(static_cast<std::size_t>(unit))->setWriteBackEnabled(writeBack);
    impl_->error.clear();
    return true;
}

bool Core::smartPortDiskWriteProtected(int unit) const
{
    if (!smartPortDiskInserted(unit)) return false;
    if (impl_->plus) return impl_->plus->image35[unit].isWriteProtected();
    return impl_->smartPort->unit(static_cast<std::size_t>(unit))->isWriteProtected();
}

bool Core::attachHardDisk(int slot)
{
    if (impl_->hardDisk) {
        impl_->error = "A hard disk device is already attached";
        return false;
    }
    // [C] //c ROM $C500 — the firmware serves the port as slot 5, and no
    // other number reaches it (the same page bootSlot(5) enters).
    const bool rearPort = impl_->iicClass();
    if (rearPort) slot = pom2::IIcExternalSmartPort::kDefaultSlot;
    if (slot < 1 || slot > 7) {
        impl_->error = "Hard disk slot must be between 1 and 7";
        return false;
    }
    if (impl_->memory.slotBus().isPlugged(slot)) {
        impl_->error = "Requested hard disk slot is already occupied";
        return false;
    }
    if (rearPort) {
        // The rear port is decoded off the Disk II's soft switches: without a
        // card in slot 6 the firmware's bus probe never gets its answer.
        if (!impl_->diskII && !attachDiskII({})) return false;
        auto card = std::make_unique<SmartPortCard>(slot);
        card->setUnitCount(2);
        for (std::size_t unit = 0; unit < 2; ++unit)
            card->setUnit(unit, std::make_unique<pom2::SmartPortHdvUnit>());
        impl_->hardDisk = card.get();
        impl_->plug(slot, std::move(card));
        impl_->iicRearPort = std::make_unique<pom2::IIcExternalSmartPort>(
            &impl_->memory.slotBus(), slot);
        impl_->memory.setExternalSmartPort(impl_->iicRearPort.get());
    } else {
        auto card = std::make_unique<ProDOSHardDiskCard>(slot);
        impl_->hardDisk = card.get();
        impl_->plug(slot, std::move(card));
    }
    impl_->hardDiskSlot = slot;
    impl_->error.clear();
    return true;
}

int Core::hardDiskSlot() const
{
    return impl_->hardDiskSlot;
}

namespace {

pom2::MountableMediaCard* hardDiskBay(pom2::MountableMediaCard* card, int unit,
                                      std::string& error)
{
    if (!card) {
        error = "Hard disk device is not attached";
        return nullptr;
    }
    if (unit < 0 || unit > 1) {
        error = "Hard disk unit index must be 0 or 1";
        return nullptr;
    }
    return card;
}

// What the block store's own 2IMG parse lets through, because the application
// must keep opening images the wild wrote that way. A 2IMG shorter than its
// header reads there as a raw file, and the block count goes unread.
bool hardDiskHeaderAcceptable(const std::string& path, std::string& error)
{
    std::ifstream file(pom2::fsPath(path), std::ios::binary);
    if (!file) return true;                  // the mount names this failure
    std::uint8_t header[64] = {};
    file.read(reinterpret_cast<char*>(header), sizeof(header));
    const auto got = static_cast<std::size_t>(file.gcount());
    if (got < 4 || std::string_view(reinterpret_cast<const char*>(header), 4) != "2IMG")
        return true;
    if (got < sizeof(header)) {
        error = "2IMG header is cut short: " + std::to_string(got) + " bytes";
        return false;
    }
    const auto le32 = [&header](std::size_t at) {
        return static_cast<std::uint32_t>(header[at])
             | static_cast<std::uint32_t>(header[at + 1]) << 8
             | static_cast<std::uint32_t>(header[at + 2]) << 16
             | static_cast<std::uint32_t>(header[at + 3]) << 24;
    };
    // [B] 2IMG format spec, bytes 20-23 — the block count of a ProDOS-order
    // image. Any value but 0 is a second statement of the capacity, and two
    // statements that disagree leave nothing to report as the volume's size.
    // A zero length is left to the store, which repairs Sweet-16's images
    // from this field (TwoImgHeader.h).
    const std::uint64_t blocks = le32(20);
    const std::uint64_t length = le32(28);
    if (le32(12) == 1 && blocks != 0 && length != 0 && blocks * 512u != length) {
        error = "2IMG header declares " + std::to_string(blocks) + " blocks but "
              + std::to_string(length) + " bytes of data";
        return false;
    }
    return true;
}

} // namespace

bool Core::insertHardDisk(int unit, std::string_view path)
{
    pom2::MountableMediaCard* card = hardDiskBay(impl_->hardDisk, unit, impl_->error);
    if (!card) return false;
    const std::string ownedPath(path);
    if (!hardDiskHeaderAcceptable(ownedPath, impl_->error)) return false;
    if (!card->mountBay(unit, ownedPath, impl_->error)) return false;
    // A process protected by default has the write-back off, and the card
    // would take the guest's writes into memory and drop them at the eject.
    // The rule here is the Disk II's and the 3.5"'s: the guest sees protection.
    if (!pom2::mediaWritableByDefault()) card->setBayHostWriteProtected(unit, true);
    impl_->error.clear();
    return true;
}

pom2::Block512Backing* Core::Impl::hardDiskTracked() const
{
    auto* card = dynamic_cast<ProDOSHardDiskCard*>(hardDisk);
    if (!card || iicClass()) return nullptr;
    auto& backing = card->backing(0);
    return backing.isLoaded() && backing.tracksChanges() && !hardDiskBasePath.empty() ? &backing : nullptr;
}

bool Core::setHardDiskStateBase(std::string_view basePath)
{
    auto* card = dynamic_cast<ProDOSHardDiskCard*>(impl_->hardDisk);
    if (!card || impl_->iicClass() || !card->backing(0).isLoaded()) {
        impl_->error = "Hard disk states need a slot card with a disk in unit 0";
        return false;
    }
    auto& backing = card->backing(0);
    std::ifstream base{pom2::fsPath(std::string(basePath)), std::ios::binary};
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(base)), {});
    const std::size_t offset = backing.imageDataOffset();
    const std::size_t blocks = backing.blockCount();
    if (!base.good() && !base.eof()) {
        impl_->error = "Cannot read the hard disk's base image";
        return false;
    }
    if (bytes.size() < offset + blocks * 512) {
        impl_->error = "The base image is smaller than the mounted hard disk";
        return false;
    }
    std::vector<std::uint8_t> differs(blocks);
    std::uint8_t block[512];
    for (std::size_t b = 0; b < blocks; ++b) {
        backing.readBlock(static_cast<std::uint32_t>(b), block);
        differs[b] = std::memcmp(block, bytes.data() + offset + b * 512, 512) != 0;
    }
    backing.trackChanges(std::move(differs));
    impl_->hardDiskBasePath = std::string(basePath);
    impl_->hardDiskBaseDigest = pom2::sha256Hex(bytes.data() + offset, blocks * 512);
    impl_->error.clear();
    return true;
}

bool Core::ejectHardDisk(int unit)
{
    pom2::MountableMediaCard* card = hardDiskBay(impl_->hardDisk, unit, impl_->error);
    if (!card) return false;
    // Save-on-eject: flushing here names the failure, on either device.
    if (!card->flushBay(unit, impl_->error)) return false;
    if (!card->ejectBay(unit)) {
        impl_->error = card->bayInfo(unit).lastError;
        if (impl_->error.empty()) impl_->error = "the image could not be saved";
        return false;
    }
    impl_->error.clear();
    return true;
}

bool Core::hardDiskInserted(int unit) const
{
    std::string ignored;
    const pom2::MountableMediaCard* card = hardDiskBay(impl_->hardDisk, unit, ignored);
    return card && card->bayInfo(unit).loaded;
}

bool Core::flushHardDisk(int unit)
{
    pom2::MountableMediaCard* card = hardDiskBay(impl_->hardDisk, unit, impl_->error);
    if (!card) return false;
    return card->flushBay(unit, impl_->error);
}

std::uint32_t Core::hardDiskUnsavedBlocks(int unit) const
{
    std::string ignored;
    const pom2::MountableMediaCard* card = hardDiskBay(impl_->hardDisk, unit, ignored);
    return card ? card->bayInfo(unit).unsavedBlocks : 0;
}

std::uint32_t Core::hardDiskBlockCount(int unit) const
{
    std::string ignored;
    const pom2::MountableMediaCard* card = hardDiskBay(impl_->hardDisk, unit, ignored);
    if (!card) return 0;
    const pom2::MediaBayInfo info = card->bayInfo(unit);
    return info.loaded ? info.blockCount : 0;
}

bool Core::setHardDiskWriteProtected(int unit, bool protectedOn)
{
    pom2::MountableMediaCard* card = hardDiskBay(impl_->hardDisk, unit, impl_->error);
    if (!card) return false;
    const pom2::MediaBayInfo info = card->bayInfo(unit);
    if (!info.loaded) {
        impl_->error = "No volume in that unit";
        return false;
    }
    // Writes the guest already made go to the file first, as setDiskWriteProtected.
    if (protectedOn && !card->flushBay(unit, impl_->error)) return false;
    // Lifting goes back to what the file and the process allow, never above.
    card->setBayHostWriteProtected(unit, protectedOn
        || pom2::mediaFileIsReadOnly(info.path)
        || !pom2::mediaWritableByDefault());
    impl_->error.clear();
    return true;
}

bool Core::hardDiskWriteProtected(int unit) const
{
    std::string ignored;
    const pom2::MountableMediaCard* card = hardDiskBay(impl_->hardDisk, unit, ignored);
    if (!card) return false;
    const pom2::MediaBayInfo info = card->bayInfo(unit);
    return info.loaded && info.writeProtected;
}

bool Core::attachRgbCard(int slot, RgbCardModel model)
{
    const bool iic = impl_->iicClass();
    if (impl_->rgbCard) {
        impl_->error = "An RGB card is already attached";
        return false;
    }
    // The model is hardware, as in the application (MainWindow_SlotConfig's
    // plugChatMauve): the //c's DB-15 takes the adapter and nothing else,
    // and the Féline sits in a //e's aux slot.
    if (model == RgbCardModel::LeChatMauveFeline && (iic || !impl_->iieMemory)) {
        impl_->error = iic ? "A //c takes the Adaptateur IIc, not the Feline"
                           : "The Feline needs a //e (iieMemory)";
        return false;
    }
    if (model == RgbCardModel::LeChatMauveIIcAdapter && !iic) {
        impl_->error = "The Adaptateur IIc needs Machine::AppleIIc or AppleIIcPlus";
        return false;
    }
    if (iic) slot = LeChatMauveCard::kDefaultSlot;
    if (slot < 1 || slot > 7) {
        impl_->error = "RGB card slot must be between 1 and 7";
        return false;
    }
    if (impl_->memory.slotBus().isPlugged(slot)) {
        impl_->error = "Requested RGB card slot is already occupied";
        return false;
    }
    auto card = std::make_unique<LeChatMauveCard>(slot,
        model == RgbCardModel::LeChatMauveIIcAdapter
            ? LeChatMauveCard::Variant::IIcAdapter
            : LeChatMauveCard::Variant::Feline);
    card->setMemory(&impl_->memory);
    impl_->rgbCard = card.get();
    impl_->plug(slot, std::move(card));
    impl_->display.setChatMauveCard(impl_->rgbCard);
    impl_->error.clear();
    return true;
}

bool Core::attachDriveSounds(std::string_view sampleDirectory)
{
    auto sound525 = std::make_unique<FloppySoundDevice>();
    if (!sound525->loadSamples(std::string(sampleDirectory), FloppySoundDevice::FormFactor::FF525)) {
        impl_->error = "No floppy drive samples in " + std::string(sampleDirectory);
        return false;
    }
    std::unique_ptr<FloppySoundDevice> sound35;
    if (impl_->plus) {
        sound35 = std::make_unique<FloppySoundDevice>();
        if (!sound35->loadSamples(std::string(sampleDirectory), FloppySoundDevice::FormFactor::FF35))
            sound35.reset();
    }
    for (auto* drive : {sound525.get(), sound35.get()}) {
        if (!drive) continue;
        // As applySpeed: the Disk II stamps stock time, the Sony drives the CPU's.
        drive->setCpuClock(impl_->cpuClockHz * (drive == sound35.get() ? impl_->appliedSpeed : 1.0));
        drive->setSampleRate(impl_->audioSampleRate);
    }
    // [F] An ear setting for the //c family, over samples of a Chinon FZ502:
    // the application raises their pitch the same way.
    if (impl_->iicClass()) sound525->setMotorPitch(1.4f);
    // Retire the old devices only after the drives point at the new ones.
    if (impl_->diskII) impl_->diskII->setFloppySound(sound525.get());
    if (impl_->plus)
        for (auto& drive : impl_->plus->drive35) drive.setFloppySound(sound35.get());
    impl_->driveSound525 = std::move(sound525);
    impl_->driveSound35 = std::move(sound35);
    impl_->error.clear();
    return true;
}

bool Core::driveSoundsAttached() const
{
    return impl_->driveSound525 != nullptr;
}

void Core::setDriveSoundEventsEnabled(bool enabled)
{
    auto* sound525 = enabled ? impl_->driveSound525.get() : nullptr;
    auto* sound35 = enabled ? impl_->driveSound35.get() : nullptr;
    if (impl_->diskII) impl_->diskII->setFloppySound(sound525);
    if (impl_->plus)
        for (auto& drive : impl_->plus->drive35) drive.setFloppySound(sound35);
}

void Core::resyncDriveSounds()
{
    if (!impl_->driveSound525) return;
    impl_->driveSound525->reset();
    if (impl_->diskII && impl_->diskII->isMotorOn())
        impl_->driveSound525->motor(true, impl_->diskII->isDiskLoaded(impl_->diskII->getActiveDrive()));
    if (impl_->driveSound35) impl_->driveSound35->reset();
}

void Core::setDriveSoundVolume(float volume)
{
    const float gain = std::clamp(volume, 0.0f, 2.0f);
    for (auto* drive : {impl_->driveSound525.get(), impl_->driveSound35.get()})
        if (drive) drive->setVolume(gain);
}

bool Core::rgbCardAttached() const
{
    return impl_->rgbCard != nullptr;
}

bool Core::setRgbMonitor(bool enabled)
{
    if (enabled && !impl_->rgbCard) return false;
    impl_->display.setHiResMode(enabled ? Apple2Display::HiResMode::ChatMauveRGB
                                        : Apple2Display::HiResMode::ColorNTSC);
    return true;
}

static_assert(static_cast<int>(pom2::EzColorInterrupt::Irq)  == static_cast<int>(EzColorCard::InterruptWiring::Irq)
           && static_cast<int>(pom2::EzColorInterrupt::Nmi)  == static_cast<int>(EzColorCard::InterruptWiring::Nmi)
           && static_cast<int>(pom2::EzColorInterrupt::Open) == static_cast<int>(EzColorCard::InterruptWiring::Open),
              "the SDK's EzColorInterrupt mirrors EzColorCard::InterruptWiring");

bool Core::attachEzColor(int slot, bool siliconStrict)
{
    if (impl_->iicClass()) {
        impl_->error = "The E-Z Color is a slot card; a //c has no slots";
        return false;
    }
    if (slot < 1 || slot > 7) {
        impl_->error = "E-Z Color slot must be between 1 and 7";
        return false;
    }
    if (impl_->memory.slotBus().isPlugged(slot)) {
        impl_->error = "Requested E-Z Color slot is already occupied";
        return false;
    }
    if (impl_->ezColor) {
        impl_->error = "An E-Z Color card is already attached";
        return false;
    }
    auto card = std::make_unique<EzColorCard>();
    card->setCpu(&impl_->cpu);
    // The card converts the Apple's cycles to its VDP's own crystal time, so
    // it must know the clock the CPU runs at NOW: applySpeed only fans out
    // when the multiplier changes, and without this a PAL core's VDP ran at
    // 59.51 Hz and an already-fast accelerator multiplied its frame rate
    // (bug hunt 2026-12-08; the desktop's fix of 2026-10-31, EzColorCard.h).
    {
        const double hz = impl_->cpuClockHz * impl_->appliedSpeed;
        card->setCpuClock(hz);
        card->setMachineCpuClock(hz);
    }
    card->vdp().setSiliconStrictMode(siliconStrict);
    impl_->ezColor = card.get();
    impl_->plug(slot, std::move(card));
    impl_->error.clear();
    return true;
}

bool Core::setEzColorInterrupt(EzColorInterrupt wiring)
{
    if (!impl_->ezColor) {
        impl_->error = "No E-Z Color card is attached";
        return false;
    }
    impl_->ezColor->setInterruptWiring(static_cast<EzColorCard::InterruptWiring>(wiring));
    impl_->error.clear();
    return true;
}

bool Core::ezColorAttached() const
{
    return impl_->ezColor != nullptr;
}

EzColorState Core::ezColorState() const
{
    EzColorState s;
    const EzColorCard* card = impl_->ezColor;
    if (!card) return s;
    const TMS9918& vdp = card->vdp();
    std::copy_n(vdp.regsData(), s.registers.size(), s.registers.begin());
    s.status = vdp.statusRegister();
    s.address = vdp.vramAddress();
    s.irqAsserted = vdp.irqAsserted();
    s.interrupt = static_cast<EzColorInterrupt>(card->interruptWiring());
    s.siliconStrict = vdp.isSiliconStrictMode();
    s.droppedAccesses = vdp.droppedWriteCount();
    return s;
}

std::size_t Core::ezColorVram(std::uint8_t* out, std::size_t len, std::uint16_t from) const
{
    if (!impl_->ezColor || !out) return 0;
    const std::uint8_t* vram = impl_->ezColor->vdp().vramData();
    constexpr std::size_t kSize = 0x4000;
    const std::size_t n = std::min(len, kSize);
    for (std::size_t i = 0; i < n; ++i) out[i] = vram[(from + i) & (kSize - 1)];
    return n;
}

void Core::resetEzColorDropCount()
{
    if (impl_->ezColor) impl_->ezColor->vdp().resetDroppedWriteCount();
}

FramebufferView Core::renderEzColorFrame()
{
    EzColorCard* card = impl_->ezColor;
    if (!card) return {};
    const int w = card->pictureWidth(), h = card->pictureHeight();
    impl_->ezFrame.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
    card->paintPicture(impl_->ezFrame.data(), 0, 0, 0, 0);
    return { impl_->ezFrame.data(), w, h };
}

RgbDhgrMode Core::rgbDhgrMode() const
{
    if (!impl_->rgbCard) return RgbDhgrMode::Color140;
    switch (impl_->rgbCard->dhgrMode()) {
        case LeChatMauveCard::DhgrMode::BW560: return RgbDhgrMode::Mono560;
        case LeChatMauveCard::DhgrMode::Mixed: return RgbDhgrMode::Mixed;
        default:                               return RgbDhgrMode::Color140;
    }
}

bool Core::bootSlot(int slot)
{
    if (impl_->diskII && slot == impl_->diskII->getSlot()) return bootDisk();
    // The //c+'s $C500 finds the 3.5" drives only from the ROM's own reset
    // scan (Memory::iicPlusBootsSlot5ByReset), which boots the internal
    // drive first and the external one when the internal bay is empty.
    if (impl_->machine == Machine::AppleIIcPlus && slot == 5) {
        if (!impl_->plus->image35[0].isLoaded() && !impl_->plus->image35[1].isLoaded()
            && !hardDiskInserted(0) && !hardDiskInserted(1)) {
            impl_->error = "No disk in the 3.5\" drives or on the rear port";
            return false;
        }
        coldBoot();
        impl_->error.clear();
        return true;
    }
    SlotPeripheral* card = (slot >= 1 && slot <= 7)
        ? impl_->memory.slotBus().peripheral(slot) : nullptr;
    if (!card) {
        impl_->error = "No card in the requested boot slot";
        return false;
    }
    // The boot signature (hasBootSignature) is asked of the card first, so
    // a slot with nothing bootable is refused with RAM untouched…
    if (!hasBootSignature([card](std::uint8_t off) { return card->slotRomRead(off); })) {
        impl_->error = "Slot " + std::to_string(slot)
                     + " ROM carries no boot signature";
        return false;
    }
    // …then of the BUS, after the reset, because the CPU runs what the bus
    // maps at $Cn00, not what the card holds. A //e comes out of reset with
    // SLOTC3ROM off ($C300 = the internal 80-column firmware; [B] Sather IIe
    // pp. 5-23, 5-28, OCR); a //c forces INTCXROM ([D] MAME apple2e.cpp:1424-1427
    // @ mame0289) and shows a slot-5 card only while armed — the arm every reset
    // clears and EmulationController::bootFromSlot re-applies. Checking the card
    // alone returned true there and jumped into the machine's own firmware.
    coldBoot();
    impl_->memory.setIicSmartPortArmed(slot == 5);
    const auto cnxx = static_cast<std::uint16_t>(0xC000 | (slot << 8));
    if (!hasBootSignature([this, cnxx](std::uint8_t off) {
            return impl_->memory.memRead(static_cast<std::uint16_t>(cnxx + off));
        })) {
        impl_->memory.setIicSmartPortArmed(false);
        impl_->error = "Slot " + std::to_string(slot)
                     + " ROM is not visible at $C" + std::to_string(slot)
                     + "00 on this machine; it was cold-booted";
        return false;
    }
    impl_->cpu.setProgramCounter(cnxx);
    impl_->error.clear();
    return true;
}

bool Core::loadCassette(std::string_view path)
{
    const bool loaded = impl_->cassette.loadTape(std::string(path));
    impl_->error = loaded ? std::string{} : impl_->cassette.getLastError();
    return loaded;
}

bool Core::saveCassette(std::string_view path)
{
    const bool saved = impl_->cassette.saveTape(std::string(path));
    impl_->error = saved ? std::string{} : impl_->cassette.getLastError();
    return saved;
}

bool Core::readCassetteRecords(std::string_view path, std::vector<CassetteRecord>& records,
                               std::string& error)
{
    records.clear();
    CassetteDevice deck;
    if (!deck.loadTape(std::string(path))) {
        error = deck.getLastError();
        return false;
    }
    records = pom2::cassette::decodeRecords(deck.getLoadedDurations(),
                                          CassetteDevice::tapeFileTimebaseHz());
    error.clear();
    return true;
}

std::vector<CassetteRecord> Core::cassetteRecords() const
{
    return pom2::cassette::decodeRecords(impl_->cassette.getLoadedDurations(),
                                        CassetteDevice::tapeFileTimebaseHz());
}

void Core::playCassette()
{
    impl_->cassette.finishRewind();   // REW then PLAY with no run() between: the start
    impl_->cassette.playTape();
}

void Core::stopCassette()
{
    impl_->cassette.stopTape();
}

void Core::pauseCassette(bool paused)
{
    impl_->cassette.setPlaybackPaused(paused);
}

void Core::rewindCassette()
{
    impl_->cassette.setPlaybackPaused(false);   // a held tape would never wind back
    impl_->cassette.rewindTape();
}

void Core::ejectCassette()
{
    impl_->cassette.ejectTape();
}

void Core::armCassetteRecording()
{
    impl_->cassette.armRecording();
}

void Core::clearCassetteRecording()
{
    // Nothing to clear: leave the deck's live audio alone (the libretro
    // core called this every frame; it now turns the capture off once, setCassetteCaptureEnabled).
    if (!impl_->cassette.hasRecordedTape() && !impl_->cassette.isRecordingArmed()) return;
    impl_->cassette.clearRecordedTape();
}

void Core::setCassetteCaptureEnabled(bool on)
{
    impl_->cassette.setCaptureEnabled(on);
}

CassetteState Core::cassetteState() const
{
    return {
        impl_->cassette.hasLoadedTape(),
        impl_->cassette.isPlaybackActive()
            || impl_->cassette.isPlaybackArmed(),
        impl_->cassette.isPlaybackPaused(),
        impl_->cassette.isRewinding(),
        impl_->cassette.hasRecordedTape(),
        impl_->cassette.isAudioStreamMode(),
    };
}

void Core::setCassetteVolume(float volume)
{
    impl_->cassette.setVolume(volume);
}

bool Core::attachMockingboard(int slot, MockingboardModel model)
{
    // The //c has no slots: its Mockingboard is the 4c (the 4c+ on a //c
    // Plus) on the internal expansion connector, which POM2 hosts on virtual
    // slot 3 and Memory maps at $C400-$C4FF once a write there wakes it
    // (iicExpansionAwake). That connector takes that board and nothing else
    // — no speech chip, no MEGA Audio (a slot card) — so the model is
    // ignored there as the slot is: Slot Config offers the //c header only
    // "mockingboard" (SlotConnectors.h), and a session restore seats the 4c
    // by the same rule (pom2::isIicExpansionConnector).
    if (impl_->iicClass()) { slot = 3; model = MockingboardModel::AC; }
    if (slot < 1 || slot > 7) {
        impl_->error = "Mockingboard slot must be between 1 and 7";
        return false;
    }
    if (impl_->memory.slotBus().isPlugged(slot)) {
        impl_->error = "Requested Mockingboard slot is already occupied";
        return false;
    }
    auto card = std::make_unique<MockingboardCard>(
        slot, model == MockingboardModel::SoundII   ? MockingboardCard::Variant::SoundII
            : model == MockingboardModel::MegaAudio ? MockingboardCard::Variant::MegaAudio
                                                    : MockingboardCard::Variant::AC);
    // On the //c it is the 4c: one 6522 for both AYs (setMockingboard4c).
    if (impl_->iicClass()) card->setMockingboard4c(true);
    card->setCpu(&impl_->cpu);
    card->setSampleRate(impl_->audioSampleRate);
    impl_->mockingboards.push_back(card.get());
    impl_->plug(slot, std::move(card));
    impl_->error.clear();
    return true;
}

bool Core::attachPhasor(int slot)
{
    if (impl_->iicClass()) {
        impl_->error = "The Phasor is a slot card; a //c has no slots";
        return false;
    }
    if (slot < 1 || slot > 7 || impl_->memory.slotBus().isPlugged(slot)) {
        impl_->error = "The Phasor needs an empty slot between 1 and 7";
        return false;
    }
    auto card = std::make_unique<PhasorCard>(slot);
    card->setCpu(&impl_->cpu);
    card->setCpuClock(impl_->cpuClockHz * impl_->appliedSpeed);
    card->setStandardClock(impl_->cpuClockHz);   // its AYs keep the bus clock
    card->setSampleRate(impl_->audioSampleRate);
    impl_->phasors.push_back(card.get());
    impl_->plug(slot, std::move(card));
    impl_->error.clear();
    return true;
}

bool Core::phasorAttached() const
{
    return !impl_->phasors.empty();
}

bool Core::attachPassportMidi(int slot)
{
    if (impl_->iicClass()) {
        impl_->error = "The Passport MIDI Interface is a slot card; a //c has no slots";
        return false;
    }
    if (impl_->passportMidi || slot < 1 || slot > 7 || impl_->memory.slotBus().isPlugged(slot)) {
        impl_->error = "The Passport MIDI Interface needs an empty slot between 1 and 7, once";
        return false;
    }
    auto card = std::make_unique<PassportMidiCard>(slot);
    card->setCpuClock(impl_->cpuClockHz * impl_->appliedSpeed);
    card->setStandardClock(impl_->cpuClockHz);   // the ACIA's crystal is the card's own
    impl_->passportMidi = card.get();
    impl_->passportMidiSlot = slot;
    impl_->plug(slot, std::move(card));
    impl_->error.clear();
    return true;
}

bool Core::passportMidiAttached() const
{
    return impl_->passportMidi != nullptr;
}

void Core::drainMidi(std::vector<MidiByte>& out)
{
    out.clear();
    if (!impl_->passportMidi) return;
    std::vector<MidiOutByte> bytes;
    impl_->passportMidi->drainMidiOut(bytes);
    out.reserve(bytes.size());
    for (const auto& b : bytes) out.push_back({b.cycle, b.byte, b.busTick});
}

double Core::midiBusHz() const
{
    return impl_->passportMidi ? impl_->passportMidi->busHz() : 0.0;
}

bool Core::mockingboardAttached() const
{
    return !impl_->mockingboards.empty();
}

void Core::setMockingboardVolume(float volume)
{
    // Every attached card, not just the last one: they are all mixed.
    for (MockingboardCard* card : impl_->mockingboards)
        if (card) card->setVolume(volume);
    for (PhasorCard* card : impl_->phasors)
        if (card) card->setVolume(volume);
}

bool Core::attachMouse(int slot, MouseModel model, std::string_view romDirectory)
{
    if (slot < 1 || slot > 7) {
        impl_->error = "Mouse slot must be between 1 and 7";
        return false;
    }
    if (impl_->memory.slotBus().isPlugged(slot)) {
        impl_->error = "Requested mouse slot is already occupied";
        return false;
    }
    if (impl_->mouseIic) {
        impl_->error = "The //c has its mouse built in; moveMouse()/setMouse() drive it";
        return false;
    }
    if (impl_->mouseMcu || impl_->mouseHle) {
        impl_->error = "A mouse card is already attached";
        return false;
    }
    const std::string dir(romDirectory);
    const std::string slotRom = dir + "/mouse_341-0270-c.bin";
    if (model == MouseModel::AppleMouseAppleWin) {
        auto card = std::make_unique<MouseCardAppleWin>(slot);
        if (!card->loadRom(slotRom)) {
            impl_->error = "Cannot load " + slotRom + " (2048 bytes expected)";
            return false;
        }
        // VBL on the beam: line 192 of a 262- or 312-line frame (SlotCardFactory).
        const auto& timing = pom2VideoTiming(impl_->videoStandard);
        card->setVblCycles(timing.scanlinesPerFrame * timing.cyclesPerScanline);
        card->setCpuClock(impl_->cpuClockHz * impl_->appliedSpeed); card->setStandardClock(impl_->cpuClockHz);
        impl_->mouseHle = card.get();
        impl_->plug(slot, std::move(card));
        impl_->mouseRomIdentity = sha256File(slotRom);
    } else {
        const std::string mcuRom = dir + "/mouse_341-0269.bin";
        auto card = std::make_unique<MouseCard>(slot);
        if (!card->loadRoms(slotRom, mcuRom)) {
            impl_->error = "Cannot load " + slotRom + " and " + mcuRom +
                           " (2048 bytes each expected)";
            return false;
        }
        card->setCpuClock(impl_->cpuClockHz * impl_->appliedSpeed); card->setStandardClock(impl_->cpuClockHz);
        impl_->mouseMcu = card.get();
        impl_->plug(slot, std::move(card));
        impl_->mouseRomIdentity = sha256File(slotRom) + sha256File(mcuRom);
    }
    impl_->mouseSlot = slot;
    impl_->mouseRawX = impl_->mouseRawY = 0;
    impl_->mousePushOut = false;
    impl_->error.clear();
    return true;
}

bool Core::mouseAttached() const
{
    return impl_->mouseMcu || impl_->mouseHle || impl_->mouseIic;
}

void Core::moveMouse(int dx, int dy, bool button)
{
    if (!mouseAttached()) return;
    // In steps of at most ±127: the AppleWin model banks each call's signed
    // 8-bit delta, so a large move arrives whole; the MCU reads the counter
    // difference at its next poll (see the header).
    do {
        const int sx = std::clamp(dx, -127, 127), sy = std::clamp(dy, -127, 127);
        impl_->mouseRawX = static_cast<std::uint8_t>(impl_->mouseRawX + sx);
        impl_->mouseRawY = static_cast<std::uint8_t>(impl_->mouseRawY + sy);
        if (impl_->mouseHle)      impl_->mouseHle->setHostMouse(impl_->mouseRawX, impl_->mouseRawY, button);
        else if (impl_->mouseIic) impl_->mouseIic->setHostMouse(impl_->mouseRawX, impl_->mouseRawY, button);
        else                      impl_->mouseMcu->setHostMouse(impl_->mouseRawX, impl_->mouseRawY, button);
        dx -= sx; dy -= sy;
    } while (dx != 0 || dy != 0);
}

bool Core::setMouse(int x, int y, bool button)
{
    if (!mouseAttached()) return false;
    int curX = 0, curY = 0;
    if (impl_->mouseHle) {
        // The application's closed-loop rule (MouseSync.h): a correction is
        // computed only once the previous one has been consumed.
        const auto s = impl_->mouseHle->debugSnapshot();
        if (!s.hostDrained) { moveMouse(0, 0, button); return false; }
        curX = s.iX; curY = s.iY;
        x = std::clamp(x, s.iMinX, std::max(s.iMinX, s.iMaxX));
        y = std::clamp(y, s.iMinY, std::max(s.iMinY, s.iMaxY));
    } else {
        // The MCU keeps its position to itself; the firmware publishes it in the
        // slot's screen holes when the guest reads the mouse ([C] mouse_341-0270-c.bin:
        // STA $03B8,X with X = $Cn, offset $6DB). The MCU replays a push as quadrature
        // edges over several frames, so a correction computed before it has been
        // replayed — and published — stacks on the previous one and overshoots (the
        // A2FILECMD jump, MouseSync.h). Wait for both.
        // The //c's IOU: settled() = every edge emitted and serviced by the
        // ROM's IRQ handler, so the screen holes are final (MouseCoordinator).
        const bool pending = impl_->mouseIic ? !impl_->mouseIic->settled()
                                             : impl_->mouseMcu->hostMotionPending();
        if (pending) { moveMouse(0, 0, button); return false; }
        const int n = impl_->mouseSlot;
        Memory& m = impl_->memory;
        curX = m.peekCpuView(static_cast<std::uint16_t>(0x0478 + n)) |
               (m.peekCpuView(static_cast<std::uint16_t>(0x0578 + n)) << 8);
        curY = m.peekCpuView(static_cast<std::uint16_t>(0x04F8 + n)) |
               (m.peekCpuView(static_cast<std::uint16_t>(0x05F8 + n)) << 8);
        curX = static_cast<std::int16_t>(curX);
        curY = static_cast<std::int16_t>(curY);
        // Replayed, not yet read back — for a while. Past kMaxPushWaits
        // calls the push moved nothing (an edge, the mouse off): drop it and
        // aim again, so a reachable target still converges (bug hunt
        // 2026-11-07).
        constexpr int kMaxPushWaits = 30;   // [F] ~0.5 s of 60 Hz calls
        if (impl_->mousePushOut && curX == impl_->mousePushHoleX &&
            curY == impl_->mousePushHoleY && ++impl_->mousePushWaits < kMaxPushWaits) {
            moveMouse(0, 0, button);
            return false;
        }
    }
    const int dx = std::clamp(x - curX, -127, 127);
    const int dy = std::clamp(y - curY, -127, 127);
    moveMouse(dx, dy, button);
    impl_->mousePushOut = dx != 0 || dy != 0;
    impl_->mousePushWaits = 0;
    impl_->mousePushHoleX = curX;
    impl_->mousePushHoleY = curY;
    return dx == 0 && dy == 0;
}

void Core::softReset()
{
    impl_->memory.setIicSmartPortArmed(false);
    impl_->memory.resetSoftSwitchesWarm();
    impl_->memory.slotBus().reset();
    if (impl_->plus) impl_->plus->hub.warmReset();
    impl_->mousePushOut = false;          // the guest re-inits its holes
    impl_->cpu.softReset();
}

void Core::hardReset()
{
    impl_->memory.setIicSmartPortArmed(false);
    impl_->memory.resetSoftSwitchesWarm();
    impl_->memory.slotBus().hardReset();
    if (impl_->plus) {
        impl_->plus->iwm.reset();
        impl_->plus->hub.reset();
    }
    // The Disk II keeps a shadow of the IWM's mode register (iwmMode); it
    // goes with the chip's, as in EmulationController::hardResetLocked —
    // left set, the card's motor coast stayed disabled until a cold boot
    // (which clears it through onPowerCycle). Unconditional there too: the
    // card's shadow does not depend on this core owning an IWM.
    impl_->memory.slotBus().iwmReset();
    impl_->speaker.reset();
    impl_->cassette.resetForTimeJump();     // the output keeps its level (resetCpuSide())
    impl_->mousePushOut = false;
    impl_->cpu.hardReset();
}

void Core::coldBoot()
{
    impl_->memory.setIicSmartPortArmed(false);
    impl_->memory.clearRam();
    impl_->memory.resetSoftSwitches();
    // A POWER cycle, as EmulationController::coldBoot sends: every card's
    // onPowerCycle() runs (the E-Z Color's VRAM, a 6522's $FFFF timer latches,
    // the Sound II's SSI263, which a bus RESET never reaches) and the $C800
    // owner is released. A plain reset() here kept all of that alive across
    // the SDK's cold boot (bug hunt 2026-11-01).
    impl_->memory.slotBus().reset(/*powerCycle=*/true);
    if (impl_->plus) {
        impl_->plus->iwm.reset();
        impl_->plus->hub.reset();
    }
    impl_->speaker.reset();
    impl_->cassette.resetCpuSide();
    impl_->mousePushOut = false;
    impl_->cpu.hardReset();
}

namespace {

// Raises Impl::cpuRunning for the CPU's own accesses (see BusWatchSink).
struct CpuRunningScope {
    explicit CpuRunningScope(bool& flag) : flag_(flag) { flag_ = true; }
    ~CpuRunningScope() { flag_ = false; }
    bool& flag_;
};

} // namespace

int Core::run(int minCycles)
{
    if (minCycles <= 0) return 0;
    CpuRunningScope running(impl_->cpuRunning);
    if (!impl_->plus)
        return impl_->cpu.run(minCycles);
    // The //c+ IWM is ticked between slices, as the application does.
    constexpr int kIwmSlice = 4096;
    int done = 0;
    while (done < minCycles) {
        done += impl_->cpu.run(std::min(kIwmSlice, minCycles - done));
        impl_->tickIwm();
    }
    return done;
}

void Core::step()
{
    CpuRunningScope running(impl_->cpuRunning);
    impl_->cpu.step();
    if (impl_->plus &&
        impl_->memory.getCycleCounter() - impl_->plus->lastIwmTick >= 4096)
        impl_->tickIwm();
}

DisplayState Core::displayState() const
{
    const Memory::DisplayState d = impl_->memory.getDisplayState();
    DisplayState out;
    out.text         = d.textMode;
    out.mixed        = d.mixedMode;
    out.page2        = d.page2;
    out.hiRes        = d.hiRes;
    out.eightyColumn = d.eightyCol;
    out.doubleHiRes  = d.dhgr;
    out.an3          = d.an3;
    out.altCharSet   = d.altChar;
    out.eightyStore  = d.eightyStore;
    return out;
}

std::uint64_t Core::speakerToggleCount() const
{
    return impl_->memory.getSpeakerToggleCount();
}

void Core::setBusWatch(BusWatch watch)
{
    impl_->busWatch = std::move(watch);
    // A null sink is the zero-cost state Memory checks for.
    impl_->memory.setWatchSink(impl_->busWatch ? &impl_->busWatchSink : nullptr);
}

bool Core::watchAddresses(std::uint16_t first, std::uint16_t last,
                          bool reads, bool writes)
{
    if (first > last) {
        impl_->error = "Watched range is empty: first > last";
        return false;
    }
    for (std::uint32_t a = first; a <= last; ++a) {
        const auto addr = static_cast<std::uint16_t>(a);
        if (reads)  impl_->memory.setReadWatch(addr, true);
        if (writes) impl_->memory.setWriteWatch(addr, true);
    }
    impl_->error.clear();
    return true;
}

void Core::clearWatchedAddresses()
{
    impl_->memory.clearReadWatches();
    impl_->memory.clearWriteWatches();
}

// The host's accesses, not an instruction's (Memory::setUnattributedAccess).
std::uint8_t Core::read(std::uint16_t address)
{
    Memory& m = impl_->memory; m.setUnattributedAccess(true);
    const std::uint8_t v = m.memRead(address); m.setUnattributedAccess(false); return v;
}

void Core::write(std::uint16_t address, std::uint8_t value)
{
    Memory& m = impl_->memory; m.setUnattributedAccess(true);
    m.memWrite(address, value); m.setUnattributedAccess(false);
}

void Core::setKeyHeld(std::uint16_t token, bool down)
{
    impl_->memory.setKeyHeld(token, down);
}

bool Core::keyHeld(std::uint16_t token) const
{
    return impl_->memory.keyHeld(token);
}

void Core::releaseHeldKeys()
{
    impl_->memory.releaseHeldKeys();
}

namespace {

// Where a bank's cells are, or null for a range that leaves the bank.
std::uint8_t* ramCell(Memory& memory, RamBank bank, std::uint32_t at, bool iieMemory)
{
    switch (bank) {
    case RamBank::Main: return nullptr;   // peekMainRam / writeRamUnchecked: no cell
    case RamBank::Aux:
        return iieMemory && at < 0xC000 ? &memory.auxPhysical(static_cast<std::uint16_t>(at)) : nullptr;
    // The physical layouts keep each $D000 bank apart at $C000 and $D000.
    case RamBank::LanguageCard1:
        return at >= 0xD000 && at < 0xE000 ? &memory.lcPhysical(static_cast<std::uint16_t>(at - 0x1000)) : nullptr;
    case RamBank::LanguageCard2:
        return at >= 0xD000 && at < 0xE000 ? &memory.lcPhysical(static_cast<std::uint16_t>(at)) : nullptr;
    case RamBank::LanguageCardHigh:
        return at >= 0xE000 && at <= 0xFFFF ? &memory.lcPhysical(static_cast<std::uint16_t>(at)) : nullptr;
    case RamBank::AuxLanguageCard1:
        return iieMemory && at >= 0xD000 && at < 0xE000 ? &memory.auxPhysical(static_cast<std::uint16_t>(at - 0x1000)) : nullptr;
    case RamBank::AuxLanguageCard2:
        return iieMemory && at >= 0xD000 && at < 0xE000 ? &memory.auxPhysical(static_cast<std::uint16_t>(at)) : nullptr;
    case RamBank::AuxLanguageCardHigh:
        return iieMemory && at >= 0xE000 && at <= 0xFFFF ? &memory.auxPhysical(static_cast<std::uint16_t>(at)) : nullptr;
    }
    return nullptr;
}

// The first and last byte decide: every bank is one contiguous address range.
bool ramRangeValid(Memory& memory, RamBank bank, std::uint16_t address, std::size_t length,
                   bool iieMemory, std::string& error)
{
    // `length` bounded FIRST: a size_t underflow (end - start, end < start)
    // wrapped `last` back inside the bank and the copy ran off the caller's
    // buffer (bug hunt 2026-12-10). No bank is larger than 48 KiB.
    const bool sized = length != 0 && length <= 0x10000u - address;
    const std::uint64_t last = static_cast<std::uint64_t>(address) + (sized ? length : 1) - 1;
    const bool inside = sized && last <= 0xFFFF
        && (bank == RamBank::Main
                ? last < 0xC000
                : ramCell(memory, bank, address, iieMemory) != nullptr
                  && ramCell(memory, bank, static_cast<std::uint32_t>(last), iieMemory) != nullptr);
    if (!inside) {
        const bool aux = bank != RamBank::Main && bank != RamBank::LanguageCard1
            && bank != RamBank::LanguageCard2 && bank != RamBank::LanguageCardHigh;
        error = aux && !iieMemory ? "Auxiliary RAM needs //e memory"
                                  : "RAM range is empty or leaves the bank";
    }
    return inside;
}

} // namespace

bool Core::readRam(RamBank bank, std::uint16_t address, std::uint8_t* out, std::size_t length)
{
    if (!out || !ramRangeValid(impl_->memory, bank, address, length, impl_->iieMemory, impl_->error)) {
        if (!out) impl_->error = "No buffer to read into";
        return false;
    }
    for (std::size_t i = 0; i < length; ++i) {
        const auto at = static_cast<std::uint32_t>(address + i);
        out[i] = bank == RamBank::Main ? impl_->memory.peekMainRam(static_cast<std::uint16_t>(at))
                                       : *ramCell(impl_->memory, bank, at, impl_->iieMemory);
    }
    impl_->error.clear();
    return true;
}

bool Core::writeRam(RamBank bank, std::uint16_t address, const std::uint8_t* data, std::size_t length)
{
    if (!data || !ramRangeValid(impl_->memory, bank, address, length, impl_->iieMemory, impl_->error)) {
        if (!data) impl_->error = "No data to write";
        return false;
    }
    for (std::size_t i = 0; i < length; ++i) {
        const auto at = static_cast<std::uint32_t>(address + i);
        if (bank == RamBank::Main) impl_->memory.writeRamUnchecked(static_cast<std::uint16_t>(at), data[i]);
        else *ramCell(impl_->memory, bank, at, impl_->iieMemory) = data[i];
    }
    impl_->error.clear();
    return true;
}

RamRegion Core::ramRegion(RamBank bank)
{
    auto& memory = impl_->memory;
    const bool aux = impl_->iieMemory;
    switch (bank) {
    case RamBank::Main:             return {memory.mainRamData(), 0xC000};
    case RamBank::LanguageCard1:    return {&memory.lcPhysical(0xC000), 0x1000};
    case RamBank::LanguageCard2:    return {&memory.lcPhysical(0xD000), 0x1000};
    case RamBank::LanguageCardHigh: return {&memory.lcPhysical(0xE000), 0x2000};
    case RamBank::Aux:              return aux ? RamRegion{&memory.auxPhysical(0x0000), 0xC000} : RamRegion{};
    case RamBank::AuxLanguageCard1: return aux ? RamRegion{&memory.auxPhysical(0xC000), 0x1000} : RamRegion{};
    case RamBank::AuxLanguageCard2: return aux ? RamRegion{&memory.auxPhysical(0xD000), 0x1000} : RamRegion{};
    case RamBank::AuxLanguageCardHigh:
        return aux ? RamRegion{&memory.auxPhysical(0xE000), 0x2000} : RamRegion{};
    }
    return {};
}

KeyboardState Core::keyboardState() const
{
    KeyboardState state;
    const std::uint8_t latch = impl_->memory.keyLatchPeek();
    state.key = latch & 0x7F;
    state.strobe = (latch & 0x80) != 0;
    state.queued = impl_->memory.pendingPasteSize();
    return state;
}

SdkInfo Core::sdkInfo()
{
    SdkInfo info;
    info.version = POM2_VERSION;
    info.commit = POM2_CORE_COMMIT;
    // Sorted, and a name is never reused: docs/SDK.md § Delivery.
    info.capabilities = {
        "accelerator",
        "cassette",
        "cassette.records",
        "disk2",
        "drive.sounds",
        "ezcolor",
        "harddisk",
        "harddisk.states",
        "keyboard.state",
        "machine.ii",
        "machine.iic",
        "machine.iicplus",
        "midi.passport",
        "mockingboard",
        "mouse",
        "noslotclock",
        "phasor",
        "provenance",
        "ram.banks",
        "ram.regions",
        "ramworks",
        "render.cpu-composite",
        "render.modes",
        "render.pal-monitor",
        "render.rgb-monitor",
        "rgbcard",
        "smartport35",
        "state.memory",
    };
    return info;
}

std::string Core::sha256(const std::uint8_t* data, std::size_t length)
{
    static const std::uint8_t none = 0;
    return pom2::sha256Hex(data ? data : &none, data ? length : 0);
}

std::string Core::sha256File(std::string_view path)
{
    std::vector<std::uint8_t> bytes;
    if (pom2::readWholeFile(pom2::fsPath(std::string(path)), bytes) != pom2::FileRead::Ok) return {};
    return pom2::sha256Hex(bytes.data(), bytes.size());
}

void Core::queueKey(std::uint8_t ascii)
{
    impl_->memory.queueKey(ascii);
}

std::size_t Core::pasteText(std::string_view text)
{
    return impl_->memory.pasteText(text.data(), text.size());
}

bool Core::setPaddle(int paddle, std::uint8_t value)
{
    if (paddle < 0 || paddle > 3) {
        impl_->error = "Paddle index must be between 0 and 3";
        return false;
    }
    impl_->memory.setPaddle(paddle, value);
    impl_->error.clear();
    return true;
}

bool Core::setPaddleButton(int button, bool pressed)
{
    if (button < 0 || button > 2) {
        impl_->error = "Paddle button index must be between 0 and 2";
        return false;
    }
    impl_->memory.setPaddleButton(button, pressed);
    impl_->error.clear();
    return true;
}

void Core::setJoystickAxes(float x, float y)
{
    const auto axisToPaddle = [](float axis) -> std::uint8_t {
        if (!std::isfinite(axis)) return 128;
        const float mapped = (std::clamp(axis, -1.0f, 1.0f) + 1.0f) * 127.5f;
        return static_cast<std::uint8_t>(mapped + 0.5f);
    };
    impl_->memory.setPaddle(0, axisToPaddle(x));
    impl_->memory.setPaddle(1, axisToPaddle(y));
}

FramebufferView Core::renderFrame()
{
    auto params = impl_->display.getOeDemodParams();   // the PAL delay line: a PAL //e's, per frame
    params.palMode = Apple2Display::palEncoderFor(impl_->memory);   // (a //c is one only after loadRom)
    impl_->display.setOeDemodParams(params);
    impl_->display.render(impl_->memory);
    return {
        impl_->display.pixels(),
        impl_->display.width(),
        impl_->display.height(),
    };
}

std::uint64_t Core::lastVideoFrameStart() const
{
    return impl_->memory.videoPublishedFrameStart();
}

void Core::setAudioSampleRate(std::uint32_t sampleRate)
{
    if (sampleRate == 0) return;
    impl_->audioSampleRate = sampleRate;
    impl_->speaker.setSampleRate(sampleRate);
    impl_->cassette.setAudioOutputSampleRate(sampleRate);
    for (MockingboardCard* card : impl_->mockingboards)
        if (card) card->setSampleRate(sampleRate);
    for (auto* drive : {impl_->driveSound525.get(), impl_->driveSound35.get()})
        if (drive) drive->setSampleRate(sampleRate);
    // …and every OTHER card the mixer walks. `pullAudio` sums each plugged
    // card's audioSource(), so anything rendering at a rate it was not told
    // about drifts against the producer: its cycles-per-sample is computed
    // from the stale rate, the cursor runs onto the producer and the card
    // re-anchors every buffer (the documented 40-46 ms dropout), with every
    // note sharp by the ratio. Same idiom as `AudioDevice::addSource`.
    for (int slot = 1; slot <= 7; ++slot) {
        SlotPeripheral* card = impl_->memory.slotBus().peripheral(slot);
        if (!card) continue;
        if (AudioSource* source = card->audioSource())
            if (auto* ra = dynamic_cast<RateAware*>(source))
                ra->setSampleRate(sampleRate);
    }
}

std::size_t Core::pullSpeakerAudio(float* monoOutput,
                                   std::size_t frameCount,
                                   std::uint32_t sampleRate)
{
    if (!monoOutput || frameCount == 0 || sampleRate == 0) return 0;

    setAudioSampleRate(sampleRate);
    std::size_t produced = 0;
    constexpr std::size_t kMaxChunk =
        static_cast<std::size_t>(std::numeric_limits<int>::max());
    while (produced < frameCount) {
        const std::size_t remaining = frameCount - produced;
        const int chunk = static_cast<int>(std::min(remaining, kMaxChunk));
        impl_->speaker.fillAudioBuffer(monoOutput + produced, chunk);
        produced += static_cast<std::size_t>(chunk);
    }
    return produced;
}

void Core::setSpeakerVolume(float volume)
{
    impl_->speaker.setVolume(volume);
}

std::size_t Core::pullAudio(float* interleavedStereo,
                            std::size_t frameCount,
                            std::uint32_t sampleRate)
{
    if (!interleavedStereo || frameCount == 0 || sampleRate == 0) return 0;

    setAudioSampleRate(sampleRate);

    // THE mixer — the same law `AudioDevice` plays through (`AudioMix.h`),
    // over this core's own bus state. This used to be a SECOND, divergent
    // mixer: speaker + cassette + one Mockingboard, summed and clamped, with
    // no pan, no master gain, no mute, no mono downmix, no suspend, no
    // meters and no second sound card. Every later fix to the real mixer
    // missed it, which is what makes divergence worth REMOVING rather than
    // patching.
    impl_->mixList.clear();
    impl_->mixList.push_back(&impl_->speaker);
    impl_->mixList.push_back(&impl_->cassette);
    if (impl_->driveSound525) impl_->mixList.push_back(impl_->driveSound525.get());
    if (impl_->driveSound35) impl_->mixList.push_back(impl_->driveSound35.get());
    for (int slot = 1; slot <= 7; ++slot) {
        if (SlotPeripheral* card = impl_->memory.slotBus().peripheral(slot)) {
            if (AudioSource* source = card->audioSource())
                impl_->mixList.push_back(source);
        }
    }

    // The core exposes no master controls, so: unity gain, unmuted, stereo —
    // the signal the GUI plays at its own defaults.
    pom2::MixParams params;
    params.sampleRate = sampleRate;

    constexpr std::size_t kMixChunk = 4096;
    std::size_t produced = 0;
    while (produced < frameCount) {
        const std::size_t count = std::min(frameCount - produced, kMixChunk);
        pom2::mixSourcesInto(interleavedStereo + 2 * produced,
                             static_cast<int>(count), impl_->mixList,
                             params, impl_->mixBus);
        produced += count;
    }
    return produced;
}

void Core::setCpuState(const CpuState& state)
{
    M6502& cpu = impl_->cpu;
    cpu.setAccumulator(state.accumulator);
    cpu.setXRegister(state.x);
    cpu.setYRegister(state.y);
    cpu.setStatusRegister(static_cast<std::uint8_t>(state.status | 0x20));
    cpu.setStackPointer(state.stackPointer);
    cpu.setProgramCounter(state.programCounter);
    // "The next step()/run() executes at programCounter": a CPU halted by
    // STP, KIL or WAI idled there instead (bug hunt 2026-12-09). Released,
    // as --run and /program/load release it (ProgramLoad.cpp).
    cpu.setHalted(false);
}

CpuState Core::cpuState() const
{
    return {
        impl_->cpu.getAccumulator(),
        impl_->cpu.getXRegister(),
        impl_->cpu.getYRegister(),
        impl_->cpu.getStatusRegister(),
        impl_->cpu.getStackPointer(),
        impl_->cpu.getProgramCounter(),
        impl_->memory.getCycleCounter(),
        impl_->cpu.isHalted(),
    };
}

} // namespace pom2
