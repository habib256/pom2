// POM2 — GPL-3.0-or-later
#include "EmulationController.h"
#include "PremiumSoftCard.h"
#include "SessionMachine.h"
#include "SessionSettings.h"
#include "Settings.h"
#include "SuperSerialCard.h"
#include "SuperSerialTcpTransport.h"
#include "SuperSerialTransport.h"
#include "SessionSnapshot.h"
#include "SessionLoadQueue.h"
#include "SessionFiles.h"
#include "ByteIO.h"
#include "CffaCard.h"
#include "TranswarpCard.h"
#include "PhasorCard.h"
#include "EchoPlusCard.h"
#include "EchoPlusTMS5220Card.h"
#include "SamCard.h"
#include "FourPlayCard.h"
#include "ProDOSHardDiskCard.h"
#include "AtaBlockDevice.h"
#include "AiControlServer.h"
#include "AtomicFileReplace.h"
#include "CliDispatcher.h"
#include "HostFileTag.h"
#include "ProgramLoad.h"
#include "QuickSlots.h"
#include "SessionDebugger.h"
#include "SessionMedia.h"
#include "SessionMediaBudget.h"
#include "SnapshotIO.h"
#include "SmartPortCard.h"
#include "SmartPortHdvUnit.h"
#include <algorithm>
#include <array>
#include "DiskIICard.h"
#include "Mockingboard.h"
#include "IIcMouse.h"
#include "Dan2Card.h"
#include "SessionMediaBudget.h"
#include "SlinkyCard.h"
#include "SnesMaxCard.h"
#include "TestTempPath.h"
#include "Utf8Path.h"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <ctime>
#include <future>
#include <stdexcept>
#include <thread>
#include <mutex>
#include <fstream>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <vector>
#ifdef _WIN32
#  include <cstring>
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <winioctl.h>     // FSCTL_SET_REPARSE_POINT
#endif

using namespace pom2;
namespace {
SessionArchive capture(EmulationController& c) {
    SessionArchive s; std::string e; auto state = c.lockState();
    assert(captureSession(s, state.cpu(), state.memory(), c.machineId(), e)); return s;
}
void requireLoad(EmulationController& c, const SessionArchive& s, const SessionMachineHooks& h = {}) {
    std::string e;
    if (!reconstructSession(c, s, e, h)) { std::fprintf(stderr, "%s\n", e.c_str()); assert(false); }
}
}
namespace {
void profiles()
{
    auto target = std::make_unique<EmulationController>();
    for (auto profile : allProfiles()) {
        auto source = std::make_unique<EmulationController>();
        const auto& cfg = profileConfig(profile);
        source->setMachineId(snapshotMachineId(profile));
        source->setVideoStandard(cfg.videoStandard);
        source->cpu().setCpuMode(cfg.defaultCpu);
        source->memory().setIIEMode(cfg.iieMode);
        Memory::AppleIIRomImage rom;
        rom.bytes.assign(cfg.noPhysicalSlots ? 0x8000 : 0x4000, 0xEA);
        if (cfg.noPhysicalSlots) { rom.bytes[0x3BC0] = 0; rom.bytes[0x3BBF] = profile == SystemProfile::AppleIIcPlus ? 5 : 3; }
        assert(source->memory().loadAppleIIRom(rom, cfg.noPhysicalSlots));
        {
            // As the profile switch does: a //c Plus seats its accelerator.
            std::lock_guard<pom2::StateMutex> lk(source->stateMutex());
            source->installSocketAccelerator();
        }
        source->cpu().setProgramCounter(0x4567);
        source->memory().writeRamUnchecked(0x1234, uint8_t(profile));
        source->memory().setJoyportMode(SiriusJoyport::Right);
        source->memory().setJoyportContacts(1, SiriusJoyport::Fire);
        const auto archive = capture(*source);
        requireLoad(*target, archive);
        assert(target->machineId() == archive.machineId);
        assert(target->cpu().getCpuMode() == cfg.defaultCpu);
        assert(target->memory().isIIcClass() == cfg.noPhysicalSlots);
        assert(target->memory().joyportMode() == SiriusJoyport::Right);
        assert(target->memory().joyportActive() == !cfg.noPhysicalSlots);
        if (!cfg.noPhysicalSlots) assert(!(target->memory().memRead(0xC061) & 0x80));
        assert(capture(*target).core == archive.core);
        if (profile == SystemProfile::AppleIIcPlus) {
            // Written before the //c Plus accelerator was modelled: the v1
            // configuration, no accelerator bytes (bug hunt 2026-10-23).
            auto old = archive; old.configuration.resize(4); old.configuration[0] = 1;
            for (uint32_t version : {6u, 7u}) { old.version = version; requireLoad(*target, old); }
            assert(capture(*target).core == archive.core);
        }
        source->memory().setGamePortConnected(false);
        requireLoad(*target, capture(*source));
        assert(target->memory().joyportMode() == SiriusJoyport::Right);
        assert(!target->memory().gamePortConnected() && !target->memory().joyportActive());
    }
}
void legacyBundles()
{
    auto source = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    source->setMachineId(snapshotMachineId(SystemProfile::AppleIIPlus));
    auto archive = capture(*source);
    for (uint32_t version = 1; version <= 6; ++version) {
        archive.version = version;
        std::vector<uint8_t> bytes; SessionArchive decoded; std::string error;
        assert(encodeSessionArchive(archive, bytes, error) && decodeSessionArchive(bytes, decoded, error));
        auto target = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
        requireLoad(*target, decoded);
        assert(target->machineId() == source->machineId() && capture(*target).core == archive.core);
    }
}

void zipAndExpansions()
{
    auto source = std::make_unique<EmulationController>();
    source->setMachineId(snapshotMachineId(SystemProfile::AppleIIe)); source->memory().setIIEMode(true);
    source->setZipChipInstalled(true); source->zipChip().setBootFast(false);
    for (int i = 0; i < 4; ++i) source->memory().memWrite(0xC05A, 0x5A);
    source->memory().memWrite(0xC05C, 0x28);
    source->memory().slotBus().plug(1, std::make_unique<PhasorCard>(1));
    source->memory().slotBus().plug(2, std::make_unique<EchoPlusCard>(2));
    source->memory().slotBus().plug(3, std::make_unique<SamCard>(3));
    source->memory().slotBus().plug(4, std::make_unique<FourPlayCard>(4));
    auto tms = std::make_unique<EchoPlusTMS5220Card>(5);
    tms->setSampleRate(source->audio().getActualSampleRate());
    source->memory().slotBus().plug(5, std::move(tms));
    const auto session = capture(*source);
    auto target = std::make_unique<EmulationController>(); requireLoad(*target, session);
    assert(target->zipChipInstalled()); assert(capture(*target).core == session.core);
    for (int i = 1; i <= 5; ++i) {
        assert(target->memory().slotBus().peripheral(i));
        assert(capture(*target).slots[i].state == session.slots[i].state);
    }
    // Reconstructing a stock machine removes the socket accelerator as well.
    source->setZipChipInstalled(false); const auto stock = capture(*source);
    requireLoad(*target, stock); assert(!target->zipChipInstalled());
    for (int offset : {18, 6 + 21}) {  // invalid T1 count or T2 reload in default mode
        auto bad = session; bad.slots[1].state[offset] = offset == 18 ? 0x7F : 2;
        std::string error; assert(!reconstructSession(*target, bad, error) && !target->zipChipInstalled());
    }
}
// A ][+ with a Zip Chip (ZipChip.h § Machines): the rebuilt machine runs it,
// fast, on the chip's 65C02, its own CPU still NMOS. No format change: the
// configuration byte and the chip's blob were saved for a ][+ already.
void zipOnAppleIIPlus()
{
    auto source = std::make_unique<EmulationController>();
    source->setMachineId(snapshotMachineId(SystemProfile::AppleIIPlus));
    source->cpu().setCpuMode(M6502::CpuMode::NMOS);
    Memory::AppleIIRomImage rom; rom.bytes.assign(0x3000, 0xEA); assert(source->memory().loadAppleIIRom(rom));
    source->setZipChipInstalled(true);
    assert(source->memory().cpuSpeedMultiplier() > 3.5);
    assert(source->cpu().effectiveCpuMode() == M6502::CpuMode::CMOS);
    const auto session = capture(*source);
    auto target = std::make_unique<EmulationController>(); requireLoad(*target, session);
    assert(target->zipChipInstalled() && target->memory().cpuSpeedMultiplier() > 3.5);
    assert(target->cpu().effectiveCpuMode() == M6502::CpuMode::CMOS);
    assert(target->cpu().getCpuMode() == M6502::CpuMode::NMOS);
    target->setZipChipInstalled(false);
    assert(target->cpu().effectiveCpuMode() == M6502::CpuMode::NMOS);
}
void transwarp()
{
    auto source = std::make_unique<EmulationController>();
    source->setMachineId(snapshotMachineId(SystemProfile::AppleIIPlus));
    source->cpu().setCpuMode(M6502::CpuMode::NMOS);
    Memory::AppleIIRomImage rom; rom.bytes.assign(0x3000, 0xEA); assert(source->memory().loadAppleIIRom(rom));
    auto card = std::make_unique<TranswarpCard>(3); auto* tw = card.get();
    assert(card->setRom(std::vector<uint8_t>(4096, 0xAB))); card->setMemory(&source->memory());
    source->memory().slotBus().plug(3, std::move(card));
    assert(tw->shadowActive() && source->cpu().effectiveCpuMode() == M6502::CpuMode::CMOS);
    const auto session = capture(*source);
    auto target = std::make_unique<EmulationController>(); requireLoad(*target, session);
    assert(target->cpu().effectiveCpuMode() == M6502::CpuMode::CMOS);
    assert(target->memory().memRead(0xF800) == 0xAB);
    auto* restored = dynamic_cast<TranswarpCard*>(target->memory().slotBus().peripheral(3)); assert(restored);
    assert(capture(*target).slots[3].state == session.slots[3].state);
    target->memory().memWrite(0xC072, 0);
    assert(!restored->shadowActive() && target->memory().memRead(0xF800) == 0xEA);
}
void cffaAndFolder()
{
    auto source = std::make_unique<EmulationController>();
    source->setMachineId(snapshotMachineId(SystemProfile::AppleIIPlus));
    auto card = std::make_unique<CffaCard>(7); auto* cffa = card.get();
    std::vector<uint8_t> rom(4097, 0xEA); rom[0] = 1; assert(card->installSessionIdentity(rom));
    std::vector<uint8_t> disk(8 * 512); for (size_t i = 0; i < disk.size(); ++i) disk[i] = uint8_t(i * 7);
    assert(cffa->blockBacking()->loadFromBytes(disk, "private CFFA test", ""));
    cffa->setWriteBackEnabled(true);
    source->memory().slotBus().plug(7, std::move(card));
    auto lba = [&] (uint8_t block) {
        cffa->deviceSelectWrite(0xA, 1); cffa->deviceSelectWrite(0xB, block);
        cffa->deviceSelectWrite(0xC, 0); cffa->deviceSelectWrite(0xD, 0); cffa->deviceSelectWrite(0xE, 0xE0);
    };
    lba(2); cffa->deviceSelectWrite(0xF, AtaBlockDevice::kCmdRead);
    for (int i = 0; i < 23; ++i) { cffa->deviceSelectRead(8); cffa->deviceSelectRead(0); }
    cffa->deviceSelectRead(1); // Run 6 CS_MASK must survive the CFA1 session.
    auto target = std::make_unique<EmulationController>(); requireLoad(*target, capture(*source));
    auto* restored = dynamic_cast<CffaCard*>(target->memory().slotBus().peripheral(7)); assert(restored);
    restored->deviceSelectRead(8); // masked, must not consume word 23
    restored->deviceSelectRead(2);
    cffa->deviceSelectRead(2);
    for (int i = 23; i < 256; ++i) {
        assert(restored->deviceSelectRead(8) == cffa->deviceSelectRead(8));
        assert(restored->deviceSelectRead(0) == cffa->deviceSelectRead(0));
    }
    // IDENTIFY must finish without advancing the ATA taskfile.
    lba(4); cffa->deviceSelectWrite(0xF, AtaBlockDevice::kCmdIdentify);
    for (int i = 0; i < 11; ++i) { cffa->deviceSelectRead(8); cffa->deviceSelectRead(0); }
    requireLoad(*target, capture(*source)); restored = dynamic_cast<CffaCard*>(target->memory().slotBus().peripheral(7));
    for (int i = 11; i < 256; ++i) {
        assert(restored->deviceSelectRead(8) == cffa->deviceSelectRead(8));
        assert(restored->deviceSelectRead(0) == cffa->deviceSelectRead(0));
    }
    assert(restored->deviceSelectRead(0xB) == 4 && cffa->deviceSelectRead(0xB) == 4);
    // Continue a split WRITE after the source machine has gone away.
    lba(3); cffa->deviceSelectWrite(0xF, AtaBlockDevice::kCmdWrite);
    for (int i = 0; i < 37; ++i) { cffa->deviceSelectWrite(0, 0x42); cffa->deviceSelectWrite(8, uint8_t(i)); }
    auto partial = capture(*source); cffa->setWriteBackEnabled(false); source.reset();
    requireLoad(*target, partial); restored = dynamic_cast<CffaCard*>(target->memory().slotBus().peripheral(7));
    for (int i = 37; i < 256; ++i) { restored->deviceSelectWrite(0, 0x42); restored->deviceSelectWrite(8, uint8_t(i)); }
    std::array<uint8_t, 512> bytes{}; assert(restored->blockBacking()->readBlock(3, bytes.data()));
    for (int i = 0; i < 256; ++i) { assert(bytes[i * 2] == uint8_t(i)); assert(bytes[i * 2 + 1] == 0x42); }
    assert(std::string(restored->blockBacking()->persistenceState()) == "session");
    // A synthesized host-folder volume is embedded as detached blocks.
    auto folderSource = std::make_unique<EmulationController>();
    folderSource->setMachineId(snapshotMachineId(SystemProfile::AppleIIPlus));
    auto hdv = std::make_unique<ProDOSHardDiskCard>(5);
    assert(hdv->backing(0).loadFromBytes(disk, "folder volume", "/nonexistent/session-host-folder"));
    folderSource->memory().slotBus().plug(5, std::move(hdv));
    const auto folderSession = capture(*folderSource); folderSource.reset();
    requireLoad(*target, folderSession);
    auto* volume = dynamic_cast<ProDOSHardDiskCard*>(target->memory().slotBus().peripheral(5)); assert(volume);
    assert(!volume->backing(0).isSynthVolume()); assert(volume->backing(0).readBlock(1, bytes.data()));
    assert(std::equal(bytes.begin(), bytes.end(), disk.begin() + 512));
}
void outgoingDurability()
{
    auto saved = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    saved->setMachineId(snapshotMachineId(SystemProfile::AppleIIPlus));
    const auto archive = capture(*saved);
    auto live = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    live->setMachineId(snapshotMachineId(SystemProfile::AppleIIe)); live->memory().setIIEMode(true);
    auto hdv = std::make_unique<ProDOSHardDiskCard>(5); auto* card = hdv.get();
    const auto path = pom2test::tempPath("session-outgoing-dirty.hdv");
    { std::ofstream f(path, std::ios::binary); std::vector<uint8_t> bytes(1024, 0x5A);
      f.write(reinterpret_cast<char*>(bytes.data()), bytes.size()); }
    assert(card->backing(0).loadImage(path));
    card->backing(0).setWriteBackEnabled(true);
    live->memory().slotBus().plug(5, std::move(hdv));
    std::array<uint8_t, 512> dirty{}; dirty.fill(0xA6); assert(card->backing(0).writeBlock(1, dirty.data()));
    int detached = 0; SessionMachineHooks hooks;
    hooks.detach = [&](const StateAccess&) { ++detached; };
    std::string error; assert(!reconstructSession(*live, archive, error, hooks));
    assert(!detached && live->memory().slotBus().peripheral(5) == card);
    assert(card->backing(0).readBlock(1, dirty.data()) && dirty[511] == 0xA6);
    // Captured host writes remain outstanding even after dirty flags retire.
    auto pending = card->backing(0).takeWriteBack(); assert(pending.valid);
    assert(!reconstructSession(*live, archive, error, hooks)); assert(!detached);
    pending = {}; card->backing(0).setWriteBackEnabled(false); std::filesystem::remove(path);
}
// A session saved while DOS writes a sector (motor on, Q7 high), loaded on a
// machine it has to rebuild: the second restore, onto cards already carrying
// the session, found the SAVED write and refused — after the running machine
// had been taken apart, half replaced and never published. A disk mounted
// into the drive being written, or another session loaded over it, ends the
// write, as a person's hands would find it ended; only a disk with unsaved
// changes under the write holds the load back, saying why, before anything
// is touched.
void sessionSavedMidWrite()
{
    auto source = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    source->setMachineId(snapshotMachineId(SystemProfile::AppleIIPlus));
    auto disk = std::make_unique<DiskIICard>(6); disk->setIwmHost(false); auto* writing = disk.get();
    source->memory().slotBus().plug(6, std::move(disk));
    (void)writing->deviceSelectRead(0x9);   // motor on
    (void)writing->deviceSelectRead(0xF);   // Q7 high: write mode
    assert(writing->writeSessionOpen(0));
    const auto session = capture(*source);
    auto target = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    target->setMachineId(snapshotMachineId(SystemProfile::AppleIIe)); target->memory().setIIEMode(true);
    target->memory().slotBus().plug(4, std::make_unique<SnesMaxCard>(4));
    int published = 0; SessionMachineHooks hooks;
    hooks.publish = [&](const StateAccess&, SystemProfile) { ++published; };
    requireLoad(*target, session, hooks);
    assert(published == 1 && target->machineId() == session.machineId);
    assert(!target->memory().slotBus().peripheral(4));
    auto* restored = dynamic_cast<DiskIICard*>(target->memory().slotBus().peripheral(6));
    assert(restored && restored->writeSessionOpen(0));
    std::string error;
    // A disk swapped into the drive being written takes the change: the
    // write ends there, so the file never receives the rest of the sector,
    // and --mount, /program/load's "mount" and the reopen of the recorded
    // disks all go through (they used to be refused for as long as the
    // session held the machine still). A mount in the other drive leaves
    // the write alone.
    const std::string file = pom2test::tempPath("pom2-midwrite-mount.dsk");
    const std::vector<uint8_t> bytes(DiskImage::kBytesPerImage, 0x5C);
    { std::ofstream o(file, std::ios::binary);
      o.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size())); }
    assert(mountSessionDrive(*target, 6, 1, file, error) && restored->isDiskLoaded(1));
    assert(restored->writeSessionOpen(0));
    { auto state = target->lockState(); assert(restored->ejectDisk(1)); }
    std::vector<std::string> kept, opened;
    assert(reopenSessionDisks(*target, {SessionHostPath{6, 0, file}}, {}, kept,
                              /*screened=*/true, &opened) == 1);
    assert(kept.empty() && restored->isDiskLoaded(0) && !restored->writeSessionOpen(0));
    // Every reopened file is named before the machine runs on it.
    assert(opened.size() == 1 && opened[0].find("s6d1 reopened " + file) == 0);
    // A block record is budgeted from its header, before its loader
    // allocates: 14 bytes may claim 32 MiB (SessionMediaBudget.h).
    {
        std::vector<uint8_t> claim{'B', 'M', 'S', 1, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0};   // 65536 blocks, no record
        assert(sessionBlockMediaBytes(claim) == 32u * 1024u * 1024u);
        claim[9] = 0xFF;                                                               // a crafted count
        assert(sessionBlockMediaBytes(claim) == uint64_t(0xFF010000u) * 512u && "no wrap on 32-bit");
        assert(sessionBlockMediaBytes({}) == 0 && sessionBlockMediaBytes({'X', 'M', 'S', 1, 0, 1, 0, 0, 1, 0}) == 0);
    }
    {
        // The program's loop runs on to the end of its sector, then drops Q7.
        auto state = target->lockState();
        for (int i = 0; i < 200; ++i) {
            restored->deviceSelectWrite(0xC, 0x96);
            restored->advanceCycles(32);
        }
        (void)restored->deviceSelectRead(0xE);
        assert(!restored->driveImage(0).hasUnsavedChanges() && restored->flushPendingWrites());
    }
    { std::ifstream in(file, std::ios::binary);
      assert(std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {}) == bytes); }
    // Another session over a drive being written, its disk holding a finished
    // track and part of a sector, neither saved (the timed autosave waits for
    // the write to end): the load saves that disk first, as it leaves it — the
    // finished track, the unfinished sector as before the write — and goes
    // through. A save that fails refuses the load, saying why, untouched.
    namespace fs = std::filesystem;
    const fs::path folder = pom2::fsPath(pom2test::tempPath("pom2-midwrite-load"));
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder);
    const auto writeDisk = [&](const char* leaf, uint8_t fill) {
        const std::vector<uint8_t> b(DiskImage::kBytesPerImage, fill);
        std::ofstream(folder / leaf, std::ios::binary).write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
        return pom2::utf8(folder / leaf);
    };
    const std::string held = writeDisk("held.dsk", 0x5C);
    auto finished = std::make_unique<DiskImage>();
    assert(finished->loadFile(writeDisk("finished.dsk", 0xA7)));
    assert(mountSessionDrive(*target, 6, 0, held, error) && restored->isDiskLoaded(0));
    std::filesystem::remove(file);
    auto plain = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    plain->setMachineId(snapshotMachineId(SystemProfile::AppleIIPlus));
    const auto other = capture(*plain);
    {
        auto state = target->lockState();
        restored->setWriteBackEnabled(true);
        for (int i = 0; i < DiskImage::kNibblesPerTrack; ++i)   // track 2: a write the program finished
            restored->driveImage(0).writeNibbleAt(2, i, finished->nibbleAt(2, i));
        (void)restored->deviceSelectRead(0x9);
        (void)restored->deviceSelectRead(0xF);
        for (int i = 0; i < 100; ++i) { restored->deviceSelectWrite(0xC, 0x96); restored->advanceCycles(32); }
        assert(restored->writeSessionOpen(0) && !restored->driveImage(0).trackHoldsEverySector(0));
    }
#ifndef _WIN32
    fs::permissions(folder, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write,
                    fs::perm_options::remove, ec);
    if (!std::ofstream(folder / "probe")) {   // as root the folder takes it anyway: nothing to refuse
        assert(!reconstructSession(*target, other, error, hooks));
        assert(error.find("could not be saved before the load") != std::string::npos);
        assert(published == 1 && target->memory().slotBus().peripheral(6) == restored);
        assert(restored->writeSessionOpen(0) && restored->driveImage(0).hasPendingWriteBack());
    }
    fs::permissions(folder, fs::perms::owner_write, fs::perm_options::add, ec);
#endif
    requireLoad(*target, other, hooks);
    assert(published == 2 && !target->memory().slotBus().peripheral(6));
    std::ifstream in(folder / "held.dsk", std::ios::binary);
    const std::vector<uint8_t> saved{std::istreambuf_iterator<char>(in), {}};
    assert(saved.size() == DiskImage::kBytesPerImage && !fs::exists(held + ".recovered.woz"));
    for (std::size_t i = 0; i < saved.size(); ++i)
        assert(saved[i] == (i / 4096 == 2 ? 0xA7 : 0x5C));   // track 2 saved, track 0 as before
    in.close();
    fs::remove_all(folder, ec);
    // The session's own write, restored (Q7 high over an empty drive): the
    // next load ends it. It used to be refused for as long as the machine
    // was held still.
    auto again = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    again->setMachineId(snapshotMachineId(SystemProfile::AppleIIe)); again->memory().setIIEMode(true);
    requireLoad(*again, session);
    auto* stillWriting = dynamic_cast<DiskIICard*>(again->memory().slotBus().peripheral(6));
    assert(stillWriting && stillWriting->writeSessionOpen(0));
    requireLoad(*again, other);
    assert(!again->memory().slotBus().peripheral(6));
}

void tapes()
{
    const auto tapePath = pom2test::tempPath("session-program-tape.aci");
    std::vector<uint8_t> tape{'P','O','M','1','A','C','I','1',1,0,0,0};
    byteio::putU32(tape, 100); for (int i = 0; i < 100; ++i) byteio::putU32(tape, 100 + i);
    { std::ofstream f(tapePath, std::ios::binary); f.write(reinterpret_cast<char*>(tape.data()), tape.size()); }
    auto source = std::make_unique<EmulationController>(); source->setMachineId(snapshotMachineId(SystemProfile::AppleIIPlus));
    assert(source->cassette().loadTape(tapePath)); source->cassette().playTape();
    source->cassette().advanceCycles(357); source->cassette().armRecording();
    source->cassette().toggleOutput(); source->cassette().advanceCycles(91); source->cassette().toggleOutput();
    auto session = capture(*source); std::string error;
    assert(source->cassette().appendSessionState(session.cassette, error));
    const auto bundle = pom2test::tempPath("session-machine-tape.pom2session");
    assert(saveSessionFile(*source, bundle, error));
    std::filesystem::remove(tapePath);
    auto fileTarget = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    assert(loadSessionFile(*fileTarget, bundle, error)); std::filesystem::remove(bundle);
    assert(fileTarget->cassette().hasLoadedTape() && fileTarget->cassette().isRecordingArmed());
    auto target = std::make_unique<EmulationController>(); requireLoad(*target, session);
    assert(target->cassette().hasLoadedTape() && target->cassette().isRecordingArmed());
    std::vector<uint8_t> recaptured; assert(target->cassette().appendSessionState(recaptured, error));
    assert(recaptured == session.cassette);
    for (int i = 0; i < 100; ++i) {
        source->cassette().advanceCycles(13); target->cassette().advanceCycles(13);
        assert(source->cassette().readTapeInput() == target->cassette().readTapeInput());
        assert(source->cassette().toggleOutput() == target->cassette().toggleOutput());
    }
    std::vector<uint8_t> expected, actual;
    assert(source->cassette().appendSessionState(expected, error)); assert(target->cassette().appendSessionState(actual, error));
    assert(actual == expected);
    for (size_t cut = 1; cut < session.cassette.size(); ++cut) {
        auto truncated = session.cassette; truncated.resize(cut);
        assert(!target->cassette().loadSessionState(truncated, error, false));
    }
    auto bad = session; bad.cassette.pop_back();
    const auto before = capture(*target).core;
    assert(!reconstructSession(*target, bad, error)); assert(capture(*target).core == before);
    // Host recordings cannot be discarded by opening another machine.
    assert(!reconstructSession(*source, session, error));
    // Detached recordings may be rolled back to an explicit checkpoint.
    requireLoad(*target, session);
}

// REW pressed mid-segment: the forward countdown stayed set while the head
// moved back, so a session saved during the rewind failed its own reader's
// check and the whole session was refused (bug hunt 2026-10-23).
void tapeRewindSession()
{
    const auto tapePath = pom2test::tempPath("session-rewind-tape.aci");
    std::vector<uint8_t> tape{'P','O','M','1','A','C','I','1',1,0,0,0};
    byteio::putU32(tape, 40);
    for (int i = 0; i < 40; ++i) byteio::putU32(tape, (i & 1) ? 600 : 200);
    { std::ofstream f(tapePath, std::ios::binary); f.write(reinterpret_cast<char*>(tape.data()), tape.size()); }
    auto c = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    c->setMachineId(snapshotMachineId(SystemProfile::AppleIIPlus));
    assert(c->cassette().loadTape(tapePath)); c->cassette().playTape();
    for (int i = 0; i < 30; ++i) {             // the program reads $C060: the
        c->cassette().advanceCycles(10);       // tape runs, into the 600-cycle
        (void)c->cassette().readTapeInput();   // segment after the first 200
    }
    c->cassette().rewindTape();
    c->cassette().advanceCycles(31);           // 620 rewind cycles: one segment back
    std::vector<uint8_t> state; std::string error;
    assert(c->cassette().appendSessionState(state, error));
    if (!c->cassette().loadSessionState(state, error, false))
        std::fprintf(stderr, "rewind session: %s\n", error.c_str());
    assert(c->cassette().loadSessionState(state, error, false) &&
           "a session saved mid-rewind was refused");
    std::filesystem::remove(tapePath);
}
}

// A session load must REFUSE a live card in slot 0 it cannot carry, not
// destroy it.
//
// `SlotBus::clear()` empties slot 0 — the //e auxiliary slot — along with the
// rest, and `restoreSession`'s own slot-0 guard runs AFTER that clear. So it
// found an empty slot, passed, and the card was gone with the UI reporting
// "Session loaded". The outgoing check refuses first, which is what
// docs/session-format.md promises: "No unsupported device is silently
// omitted", and the refusal names it. The Premium SoftCard //e is a session
// card since 2026-11-29 (kind 37): it is replaced as the session says, like
// any card.
struct AuxSlotStranger final : SlotPeripheral {
    std::string_view name() const override { return "aux-slot stranger"; }
};
void premiumSoftCardSurvivesARefusedLoad()
{
    auto source = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    source->setMachineId(snapshotMachineId(SystemProfile::AppleIIePAL));
    source->setVideoStandard(VideoStandard::PAL);
    source->memory().setIIEMode(true);
    const SessionArchive session = capture(*source);

    auto target = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    target->setMachineId(snapshotMachineId(SystemProfile::AppleIIePAL));
    target->setVideoStandard(VideoStandard::PAL);
    target->memory().setIIEMode(true);
    target->memory().slotBus().plug(PremiumSoftCard::kAuxSlot, std::make_unique<AuxSlotStranger>());
    assert(target->memory().slotBus().peripheral(PremiumSoftCard::kAuxSlot));

    std::string error;
    assert(!reconstructSession(*target, session, error));
    // The refusal NAMES the card — not "slot 0", which no Slot Config row
    // shows and which would send the user looking for a slot the //e has not
    // got.
    assert(error.find("aux-slot stranger") != std::string::npos);
    assert(error.find("Devices") != std::string::npos);
    // And the card is still there: a refused load leaves the machine intact.
    assert(target->memory().slotBus().peripheral(PremiumSoftCard::kAuxSlot));
    std::printf("  ok: a session load refuses an unknown aux-slot card and keeps it\n");

    // A Premium SoftCard there is a card the session replaces: this session
    // has an empty aux slot, so the machine comes back without one.
    auto psc = std::make_unique<PremiumSoftCard>();
    psc->setMemory(&target->memory());
    target->memory().slotBus().plug(PremiumSoftCard::kAuxSlot, std::move(psc));
    error.clear();
    if (!reconstructSession(*target, session, error)) { std::fprintf(stderr, "load: %s\n", error.c_str()); assert(false); }
    assert(!target->memory().slotBus().peripheral(PremiumSoftCard::kAuxSlot));
    assert(!target->memory().auxSlotPort());
    std::printf("  ok: a session load replaces a Premium SoftCard like any card\n");
}

// Quitting with a loaded session's machine must not write its serial ports
// and No-Slot Clock over the user's own settings: the session's //c ports
// have no listener and the default port, its clock may be off, and the next
// normal launch came back with the user's telnet listener and clock gone.
void sessionMachineKeepsUserSerialAndClockSettings()
{
    auto c = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    c->memory().slotBus().plug(2, std::make_unique<SuperSerialCard>(2));
    c->noSlotClock().setEnabled(false);
    c->noSlotClock().setSlot(-1);
    Settings settings;
    settings.setBool("ssc_listening_slot2", true);
    settings.setInt ("ssc_port_slot2", 6800);
    settings.setBool("ssc_listening", true);
    settings.setInt ("ssc_port", 6800);
    settings.setBool("nsclock_enable", true);
    settings.setInt ("nsclock_slot", 3);
    persistSerialAndClockSettings(settings, c->memory().slotBus(), c->noSlotClock(), true);
    assert(settings.getBool("ssc_listening_slot2") && settings.getInt("ssc_port_slot2") == 6800);
    assert(settings.getBool("ssc_listening") && settings.getInt("ssc_port") == 6800);
    assert(settings.getBool("nsclock_enable") && settings.getInt("nsclock_slot") == 3);
    assert(!settings.has("ssc_cable_slot2") && !settings.has("ssc_raw_mode_slot2"));
    // The user's own machine still persists them.
    dynamic_cast<SuperSerialCard*>(c->memory().slotBus().peripheral(2))->setPort(7777);   // listener off
    persistSerialAndClockSettings(settings, c->memory().slotBus(), c->noSlotClock(), false);
    assert(!settings.getBool("ssc_listening_slot2", true));
    assert(settings.getInt("ssc_port_slot2") == 7777 && settings.has("ssc_cable_slot2"));
    assert(!settings.getBool("nsclock_enable", true) && settings.getInt("nsclock_slot") == -1);
    // A Hayes modem's port is the BBS it DIALS, not a listener: written as
    // one, the next launch started a telnet listener on the BBS's port, and
    // the dial fence (OwnListenerPorts.h) then refused that BBS on loopback
    // (bug hunt 2026-12-16, pass 4). The listener's own keys stay as they were.
    auto* ssc = dynamic_cast<SuperSerialCard*>(c->memory().slotBus().peripheral(2));
    ssc->setTransport(makeSuperSerialTcpTransport(*ssc, 2, true, "127.0.0.1"));
    assert(ssc->startListening(2323) && ssc->hayesActive());
    settings.setInt("ssc_port", 7777);
    persistSerialAndClockSettings(settings, c->memory().slotBus(), c->noSlotClock(), false);
    assert(!settings.getBool("ssc_listening_slot2", true) && !settings.getBool("ssc_listening", true));
    assert(settings.getInt("ssc_port_slot2") == 7777 && settings.getInt("ssc_port") == 7777);
    ssc->stopListening();
    // A listener the host refused — its port held by another program, a
    // second POM2 of this version or another — is still the user's: written
    // as off, every later launch came up without it (bug hunt 2026-12-17,
    // pass 7: v1.3.2 and v1.3.3 run on one $HOME).
    {
        SuperSerialCard holder(4);
        holder.setTransport(makeSuperSerialTcpTransport(holder, 4));
        uint16_t taken = 0;
        for (uint16_t p = 47231; p < 47331 && !taken; ++p)
            if (holder.startListening(p)) taken = p;
        assert(taken != 0);
        ssc->setTransport(makeSuperSerialTcpTransport(*ssc, 2));
        assert(!ssc->startListening(taken) && !ssc->isListening() && ssc->listenWanted());
        persistSerialAndClockSettings(settings, c->memory().slotBus(), c->noSlotClock(), false);
        assert(settings.getBool("ssc_listening_slot2", false) && settings.getBool("ssc_listening", false));
        ssc->stopListening();   // the user's Stop: off for good
        assert(!ssc->listenWanted());
        persistSerialAndClockSettings(settings, c->memory().slotBus(), c->noSlotClock(), false);
        assert(!settings.getBool("ssc_listening_slot2", true) && !settings.getBool("ssc_listening", true));
        holder.stopListening();
    }
    // Only a telnet LISTENER is wanted when refused: a Hayes modem whose
    // start failed (port 0, a host it cannot dial) is not one, and keeping
    // it "wanted" wrote ssc_listening on and the BBS's port as the
    // listener's, the pass-4 bug again (bug hunt 2026-12-17, pass 9).
    {
        ssc->setTransport(makeSuperSerialTcpTransport(*ssc, 2, true, "no host"));
        settings.setInt("ssc_port_slot2", 7777);
        settings.setInt("ssc_port", 7777);
        assert(!ssc->startListening(2323) && !ssc->hayesActive() && !ssc->listenWanted());
        persistSerialAndClockSettings(settings, c->memory().slotBus(), c->noSlotClock(), false);
        assert(!settings.getBool("ssc_listening_slot2", true) && !settings.getBool("ssc_listening", true));
        ssc->setTransport(makeSuperSerialTcpTransport(*ssc, 2));
    }
    std::printf("  ok: a session's machine leaves the serial and clock settings alone\n");
}

namespace {
// ── A swap while a block transfer is in flight ─────────────────────────────
// A session restored mid-call (a READ BLOCK half streamed), then the drive's
// disk swapped (`--session-load s --mount s5d1:x`): the call begun on the old
// disk FAILS — the bytes still to come read $FF, a write still streaming goes
// nowhere, the card's error is raised — and the next call reads the new disk.
// Never the new disk's bytes spliced into a block begun on the old one.
std::string writeHdv(const std::string& leaf, uint8_t seed)
{
    // Over 800 KB: classifyDiskForSlot calls it a hard disk.
    const std::string path = pom2test::tempPath(leaf);
    std::vector<uint8_t> bytes(2048 * 512);
    for (std::size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<uint8_t>(i * 7 + seed);
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()),
                                                static_cast<std::streamsize>(bytes.size()));
    return path;
}

uint8_t hdvByte(uint8_t seed, std::size_t block, std::size_t offset)
{
    return static_cast<uint8_t>((block * 512 + offset) * 7 + seed);
}

void swapFailsTheTransferInFlight()
{
    std::puts("a swap mid-transfer fails the call, never splices");
    const std::string oldDisk = writeHdv("pom2-inflight-old.hdv", 1);
    const std::string newDisk = writeHdv("pom2-inflight-new.hdv", 99);
    EmulationController ctrl;
    auto port = std::make_unique<SmartPortCard>(5);
    auto unit = std::make_unique<SmartPortHdvUnit>();
    assert(unit->loadImage(oldDisk));
    port->setUnit(0, std::move(unit));
    SmartPortCard* sp = port.get();
    auto hdv = std::make_unique<ProDOSHardDiskCard>(7);
    assert(hdv->loadImage(oldDisk));
    ProDOSHardDiskCard* hd = hdv.get();
    { auto st = ctrl.lockState();
      st.memory().slotBus().plug(5, std::move(port)); st.memory().slotBus().plug(7, std::move(hdv)); }

    // SmartPort card: READ BLOCK 3, 100 bytes in.
    sp->deviceSelectWrite(0, 0); sp->deviceSelectWrite(1, 3); sp->deviceSelectWrite(2, 0);
    for (int i = 0; i < 100; ++i) assert(sp->deviceSelectRead(3) == hdvByte(1, 3, size_t(i)));
    assert(sp->transferInFlight(0) == 100);
    std::string error;
    assert(mountSessionDrive(ctrl, 5, 0, newDisk, error));
    for (int i = 100; i < 512; ++i) assert(sp->deviceSelectRead(3) == 0xFF);
    assert((sp->deviceSelectRead(4) & 0x01) && "the I/O error the ROM driver tests");
    sp->deviceSelectWrite(0, 0); sp->deviceSelectWrite(1, 3); sp->deviceSelectWrite(2, 0);
    for (int i = 0; i < 512; ++i) assert(sp->deviceSelectRead(3) == hdvByte(99, 3, size_t(i)));
    assert((sp->deviceSelectRead(4) & 0x01) == 0);
    // A WRITE streaming when the disk changes: nothing reaches the new disk.
    sp->deviceSelectWrite(0, 0); sp->deviceSelectWrite(1, 4); sp->deviceSelectWrite(2, 0);
    for (int i = 0; i < 200; ++i) sp->deviceSelectWrite(3, 0x5A);
    assert(mountSessionDrive(ctrl, 5, 0, oldDisk, error));
    for (int i = 200; i < 512; ++i) sp->deviceSelectWrite(3, 0x5A);
    assert(sp->deviceSelectRead(4) & 0x01);
    uint8_t block[512];
    assert(sp->unit(0)->readBlock(4, block) && block[0] == hdvByte(1, 4, 0) && block[300] == hdvByte(1, 4, 300));

    // HDV card: READ block 3, 100 bytes in, then the swap.
    hd->deviceSelectWrite(0x6, 0x00); hd->deviceSelectWrite(0x0, 3); hd->deviceSelectWrite(0x1, 0);
    for (int i = 0; i < 100; ++i) assert(hd->deviceSelectRead(0x2) == hdvByte(1, 3, size_t(i)));
    assert(hd->transferInFlight(0) == 100);
    assert(mountSessionDrive(ctrl, 7, 0, newDisk, error));
    for (int i = 100; i < 512; ++i) assert(hd->deviceSelectRead(0x2) == 0xFF);
    assert((hd->deviceSelectRead(0x3) & 0x20) && "status bit 5: this block is not on the medium");
    hd->deviceSelectWrite(0x0, 3); hd->deviceSelectWrite(0x1, 0);
    assert((hd->deviceSelectRead(0x3) & 0x20) == 0);
    for (int i = 0; i < 512; ++i) assert(hd->deviceSelectRead(0x2) == hdvByte(99, 3, size_t(i)));

    // The CFFA's ATA device: a READ SECTOR in its DRQ phase ends ABORTED.
    AtaBlockDevice ata;
    std::vector<uint8_t> sectors(16 * 512, 0x42);
    assert(ata.backing().loadFromBytes(sectors, "ata.hdv", ""));
    ata.cs0_w(6, 0xE0); ata.cs0_w(2, 1); ata.cs0_w(3, 2); ata.cs0_w(4, 0); ata.cs0_w(5, 0);
    ata.cs0_w(7, AtaBlockDevice::kCmdRead);
    assert(ata.transferInFlight());
    (void)ata.cs0_r(0);
    ata.failForMediaChange();
    assert(!ata.transferInFlight());
    assert(ata.cs0_r(0) == 0xFFFF);
    assert((ata.cs0_r(7) & AtaBlockDevice::kStERR) && ata.cs0_r(1) == AtaBlockDevice::kErrABRT);

    std::filesystem::remove(oldDisk); std::filesystem::remove(newDisk);
}
#include "session_debugger_cases.h"

// ── Running or stopped (RUNSTATE, SessionDebugger.h) ──────────────────────
// Grouik, 2026-11-30: a session saved while the debugger had the machine
// stopped at a PC comes back stopped at that PC; one saved running comes
// back running. A caller that asks for the state applies it itself (a
// scripted sequence); the others get the rule from the load.
void runStateTravelsWithTheSession()
{
    std::puts("a session's run state: saved stopped comes back stopped");
    const auto id = snapshotMachineId(SystemProfile::AppleIIPlus);
    const std::string bundle = pom2test::tempPath("pom2-runstate.pom2session");
    std::string error;
    auto stateOf = [&](const std::string& path) {
        std::vector<uint8_t> bytes; SessionArchive archive;
        assert(readSnapshotFileBytes(path, bytes, error) && decodeSessionArchive(bytes, archive, error));
        SessionRunState st = SessionRunState::NotRecorded;
        assert(readSessionRunState(archive.core, st, error));
        return st;
    };
    auto source = std::make_unique<EmulationController>();
    source->setMachineId(id);
    { auto state = source->lockState(); state.cpu().setProgramCounter(0x6000); }
    SessionSaveOptions save; save.debugger = true;
    assert(saveSessionFile(*source, bundle, error, save));
    assert(stateOf(bundle) == SessionRunState::Stopped && "a stopped controller is recorded stopped");
    source->setMode(EmulationController::Mode::Running);       // no worker: the mode alone
    assert(saveSessionFile(*source, bundle, error, save));
    assert(stateOf(bundle) == SessionRunState::Running);
    save.stopped = true;                                         // a held sequence says what it gives back
    assert(saveSessionFile(*source, bundle, error, save));
    assert(stateOf(bundle) == SessionRunState::Stopped);
    SessionSaveOptions plain;                                    // recordings, tests: byte-stable
    assert(saveSessionFile(*source, bundle, error, plain));
    assert(stateOf(bundle) == SessionRunState::NotRecorded);

    // Saved stopped, loaded on a running machine: stopped, at the saved PC.
    assert(saveSessionFile(*source, bundle, error, save));
    {
        auto target = std::make_unique<EmulationController>();
        target->setMachineId(id);
        target->setMode(EmulationController::Mode::Running);
        assert(loadSessionFile(*target, bundle, error));
        assert(target->getMode() == EmulationController::Mode::Stopped);
        auto state = target->lockState();
        assert(state.cpu().getProgramCounter() == 0x6000);
    }
    // Saved running, loaded on a stopped machine: running. Asked for the
    // state, the load reports it and leaves the mode to the caller.
    save.stopped = false;
    assert(saveSessionFile(*source, bundle, error, save));
    {
        auto target = std::make_unique<EmulationController>();
        target->setMachineId(id);
        assert(loadSessionFile(*target, bundle, error));
        assert(target->getMode() == EmulationController::Mode::Running);
        target->setMode(EmulationController::Mode::Stopped);
        SessionRunState reported = SessionRunState::NotRecorded;
        SessionLoadOptions load; load.runState = &reported;
        assert(loadSessionFile(*target, bundle, error, load));
        assert(reported == SessionRunState::Running);
        assert(target->getMode() == EmulationController::Mode::Stopped && "the caller decides");
    }
    // An older session (no section) leaves the machine as it was; a later
    // version of the section is not guessed at; a malformed one refuses the
    // whole session before anything is replaced.
    {
        auto target = std::make_unique<EmulationController>();
        target->setMachineId(id);
        assert(saveSessionFile(*source, bundle, error, plain));
        target->setMode(EmulationController::Mode::Running);
        assert(loadSessionFile(*target, bundle, error));
        assert(target->getMode() == EmulationController::Mode::Running);
        auto write = [&](const SessionArchive& a) {
            std::vector<uint8_t> encoded;
            assert(encodeSessionArchive(a, encoded, error));
            std::ofstream(bundle, std::ios::binary | std::ios::trunc)
                .write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
        };
        SessionArchive later = capture(*source);
        appendSessionCoreSection(later.core, kSessionRunStateSection, {2, 1, 9});
        write(later);
        assert(stateOf(bundle) == SessionRunState::NotRecorded);
        SessionArchive forged = capture(*source);
        appendSessionCoreSection(forged.core, kSessionRunStateSection, {1, 7});
        write(forged);
        { auto state = target->lockState(); state.cpu().setProgramCounter(0x4321); }
        assert(!loadSessionFile(*target, bundle, error) && error.find("run state") != std::string::npos);
        assert(target->getMode() == EmulationController::Mode::Running && "refused: nothing changed");
        auto state = target->lockState();
        assert(state.cpu().getProgramCounter() == 0x4321);
    }
    std::filesystem::remove(bundle);
}

// ── Quick save / quick load (QuickSlots.h) ──────────────────────────────────
void quickSlots()
{
    std::puts("quick save slots, an empty slot, the undo of a load");
    const auto dir = std::filesystem::u8path(pom2test::tempPath("pom2-quickslots"));
    std::filesystem::remove_all(dir);
    QuickSlots slots;
    slots.setDefaultDirectory(dir);
    auto ctrl = std::make_unique<EmulationController>();
    ctrl->setMachineId(snapshotMachineId(SystemProfile::AppleIIPlus));
    { auto state = ctrl->lockState(); state.cpu().setProgramCounter(0x1111); }
    auto saved = slots.run(*ctrl, QuickSlots::Action::Save, 1, false);
    assert(saved.ok && std::filesystem::exists(dir / "slot1.pom2session"));
    assert(saved.message.find("slot 1") != std::string::npos);
    auto empty = slots.run(*ctrl, QuickSlots::Action::Load, 2, false);
    assert(!empty.ok && empty.message.find("empty") != std::string::npos && "an empty slot does nothing");
    { auto state = ctrl->lockState(); state.cpu().setProgramCounter(0x2222); }
    auto loaded = slots.run(*ctrl, QuickSlots::Action::Load, 1, false);
    assert(loaded.ok);
    { auto state = ctrl->lockState(); assert(state.cpu().getProgramCounter() == 0x1111); }
    assert(std::filesystem::exists(slots.undoPath()) && "the state before the load is kept");
    auto undone = slots.run(*ctrl, QuickSlots::Action::UndoLoad, 0, false);
    assert(undone.ok);
    { auto state = ctrl->lockState(); assert(state.cpu().getProgramCounter() == 0x2222); }
    auto redone = slots.run(*ctrl, QuickSlots::Action::UndoLoad, 0, false);
    assert(redone.ok && "a second undo redoes");
    { auto state = ctrl->lockState(); assert(state.cpu().getProgramCounter() == 0x1111); }
    // Two windows share the numbered saves. Each has its own live machine
    // and must undo its own quick load.
    std::filesystem::path otherCheckpoint;
    {
        QuickSlots otherSlots;
        otherSlots.setDefaultDirectory(dir);
        auto other = std::make_unique<EmulationController>();
        other->setMachineId(snapshotMachineId(SystemProfile::AppleIIPlus));
        { auto state = other->lockState(); state.cpu().setProgramCounter(0x5555); }
        assert(!otherSlots.run(*other, QuickSlots::Action::UndoLoad, 0, false).ok);
        assert(otherSlots.run(*other, QuickSlots::Action::Load, 1, false).ok);
        assert(slots.run(*ctrl, QuickSlots::Action::UndoLoad, 0, false).ok);
        {
            auto state = ctrl->lockState();
            assert(state.cpu().getProgramCounter() == 0x2222 &&
                   "undo restored another window's machine");
        }
        assert(otherSlots.run(*other, QuickSlots::Action::UndoLoad, 0, false).ok);
        { auto state = other->lockState(); assert(state.cpu().getProgramCounter() == 0x5555); }
        assert(slots.run(*ctrl, QuickSlots::Action::UndoLoad, 0, false).ok);
        otherCheckpoint = otherSlots.undoPath();
        assert(std::filesystem::exists(otherCheckpoint));
    }
    assert(!std::filesystem::exists(otherCheckpoint));
    assert(std::filesystem::exists(slots.undoPath()));
    assert(!slots.run(*ctrl, QuickSlots::Action::Save, 10, false).ok);
    // A slot this build cannot load: refused, and the undo of the previous
    // load is still the one it was (it used to be overwritten first).
    {
        const auto readAll = [](const std::filesystem::path& f) {
            std::ifstream in(f, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        };
        const std::string undoBefore = readAll(slots.undoPath());
        assert(!undoBefore.empty());
        { std::ofstream(slots.slotPath(2), std::ios::binary) << "not a session"; }
        { auto state = ctrl->lockState(); state.cpu().setProgramCounter(0x3333); }
        auto refused = slots.run(*ctrl, QuickSlots::Action::Load, 2, false);
        assert(!refused.ok && refused.message.find("not loaded") != std::string::npos);
        assert(readAll(slots.undoPath()) == undoBefore && "a refused load keeps the undo file");
        for (const auto& entry : std::filesystem::directory_iterator(dir)) {
            if (entry.path().filename().u8string().rfind("undo-last-load", 0) == 0)
                assert(std::filesystem::equivalent(entry.path(), slots.undoPath()) &&
                       "no extra checkpoint left behind");
        }
        auto undoAfterRefusal = slots.run(*ctrl, QuickSlots::Action::UndoLoad, 0, false);
        assert(undoAfterRefusal.ok);
        { auto state = ctrl->lockState(); assert(state.cpu().getProgramCounter() == 0x2222); }
        std::filesystem::remove(slots.slotPath(2));
    }
#ifndef _WIN32
    // An undo file that can be neither replaced nor removed (Windows: another
    // process holds it; here: a read-only folder) is the undo of an EARLIER
    // load: Ctrl+Alt+0 must not load it. Skipped where the folder stays
    // writable anyway (running as root).
    {
        namespace fs = std::filesystem;
        const auto stalePath = slots.undoPath();
        assert(fs::exists(stalePath));
        fs::permissions(dir, fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace);
        bool writable = false;
        { std::ofstream probe(dir / "probe.tmp"); writable = probe.good(); }
        if (writable) {
            fs::remove(dir / "probe.tmp");
            std::puts("  stale undo: skipped (the folder stays writable here)");
        } else {
            { auto state = ctrl->lockState(); state.cpu().setProgramCounter(0x4444); }
            auto loadedNoUndo = slots.run(*ctrl, QuickSlots::Action::Load, 1, false);
            assert(loadedNoUndo.ok && loadedNoUndo.message.find("no undo") != std::string::npos);
            { auto state = ctrl->lockState(); assert(state.cpu().getProgramCounter() == 0x1111); }
            assert(fs::exists(stalePath) && "the stale file could not be removed");
            auto staleUndo = slots.run(*ctrl, QuickSlots::Action::UndoLoad, 0, false);
            assert(!staleUndo.ok && staleUndo.message.find("No load to undo") != std::string::npos);
            { auto state = ctrl->lockState(); assert(state.cpu().getProgramCounter() == 0x1111 &&
                                                     "the stale undo was not loaded"); }
        }
        fs::permissions(dir, fs::perms::owner_all, fs::perm_options::replace);
        if (!writable) {
            // Removable again: the next undo clears it, and still loads nothing.
            assert(!slots.run(*ctrl, QuickSlots::Action::UndoLoad, 0, false).ok);
            assert(!fs::exists(stalePath));
            { auto state = ctrl->lockState(); assert(state.cpu().getProgramCounter() == 0x1111); }
        }
    }
#endif
    // Next to the session loaded by name: per project, plain files.
    QuickSlots::anchorOn((dir / "part4.pom2session").u8string());
    assert(slots.slotPath(3) == std::filesystem::absolute(dir / "part4-slot3.pom2session").lexically_normal());
    auto fresh = slots.run(*ctrl, QuickSlots::Action::SaveNew, 0, false);
    assert(fresh.ok);
    bool found = false;
    for (const auto& entry : std::filesystem::directory_iterator(dir))
        found = found || entry.path().filename().u8string().rfind("part4-", 0) == 0;
    assert(found && "the timestamped file, named after the session");

    // Fill the original suffix range across the clock boundary around this
    // save. A busy timestamp must still produce a new archive.
    QuickSlots::anchorOn((dir / "busy.pom2session").u8string());
    const auto now = std::time(nullptr);
    std::vector<std::filesystem::path> occupied;
    for (int seconds = -1; seconds <= 8; ++seconds) {
        const std::time_t when = now + seconds;
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &when);
#else
        localtime_r(&when, &local);
#endif
        char stamp[32];
        std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &local);
        const std::string base = std::string("busy-") + stamp;
        for (int n = 1; n <= 99; ++n) {
            const auto path = dir / (base + (n == 1 ? "" : "-" + std::to_string(n)) + ".pom2session");
            std::ofstream(path, std::ios::binary) << "previous save";
            occupied.push_back(path);
        }
    }
    const auto crowded = slots.run(*ctrl, QuickSlots::Action::SaveNew, 0, false);
    assert(crowded.ok);
    for (const auto& path : occupied) {
        std::ifstream in(path, std::ios::binary);
        const std::string contents{std::istreambuf_iterator<char>(in), {}};
        if (contents != "previous save")
            std::fprintf(stderr, "Timestamped quick save changed %s\n", path.filename().u8string().c_str());
        assert(contents == "previous save");
    }
    std::filesystem::path created;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        const auto name = entry.path().filename().u8string();
        if (name.rfind("busy-", 0) != 0 ||
            std::find(occupied.begin(), occupied.end(), entry.path()) != occupied.end()) continue;
        assert(created.empty());
        created = entry.path();
    }
    assert(!created.empty());
    std::string error;
    assert(loadSessionFile(*ctrl, created.u8string(), error));
    std::filesystem::remove_all(dir);
}

// ── Windows-shaped paths, on every platform ─────────────────────────────────
// This suite runs in the Windows CI job (tests/cmake/Pom2PortableTests.cmake):
// the pure-logic cases below are proven there AND here, the file cases each
// on its own system.
std::optional<CliPlan> parseLine(std::vector<std::string> words)
{
    words.insert(words.begin(), "POM2");
    std::vector<char*> argv;
    for (auto& w : words) argv.push_back(w.data());
    bool help = false;
    return parseCli(static_cast<int>(argv.size()), argv.data(), help);
}

#ifdef _WIN32
// A junction at `link` (a mount point reparse point) naming `substitute`, an
// NT name ("\??\C:\…", "\??\Volume{…}\…"): made with no privilege,
// as mklink /J makes one. [B] MS-FSCC § 2.1.2.5: tag, data length, two
// reserved bytes, then substitute offset/length and print offset/length (in
// bytes from the path buffer), then the path buffer.
bool makeJunction(const std::filesystem::path& link, const std::wstring& substitute)
{
    if (!::CreateDirectoryW(link.c_str(), nullptr)) return false;
    const HANDLE h = ::CreateFileW(link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                   FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) { ::RemoveDirectoryW(link.c_str()); return false; }
    const std::wstring print = substitute.compare(0, 4, L"\\??\\") == 0 ? substitute.substr(4) : substitute;
    const std::size_t sub = substitute.size() * 2, shown = print.size() * 2;
    const std::size_t dataLength = 8 + sub + 2 + shown + 2;      // both names NUL-terminated
    std::vector<unsigned char> data(8 + dataLength, 0);
    const auto put = [&](std::size_t at, std::size_t value, std::size_t bytes) {
        for (std::size_t i = 0; i < bytes; ++i) data[at + i] = static_cast<unsigned char>(value >> (8 * i));
    };
    put(0, IO_REPARSE_TAG_MOUNT_POINT, 4);
    put(4, dataLength, 2);
    put(8, 0, 2);
    put(10, sub, 2);
    put(12, sub + 2, 2);
    put(14, shown, 2);
    std::memcpy(data.data() + 16, substitute.data(), sub);
    std::memcpy(data.data() + 16 + sub + 2, print.data(), shown);
    DWORD got = 0;
    const BOOL ok = ::DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, data.data(), static_cast<DWORD>(data.size()),
                                      nullptr, 0, &got, nullptr);
    ::CloseHandle(h);
    if (!ok) ::RemoveDirectoryW(link.c_str());
    return ok != FALSE;
}
#endif

void windowsShapedPaths()
{
    std::puts("Windows-shaped paths: parsing, recorded paths, the fence");
    using K = CliAction::Kind;
    // --load: a drive letter is a path, ADDR: before it still splits.
    struct LoadCase { const char* arg; int addr; const char* path; };
    const LoadCase loads[] = {
        {"C:\\dev\\demo\\PART5#066000",       -1,     "C:\\dev\\demo\\PART5#066000"},
        {"c:\\dev\\demo\\part5#066000",       -1,     "c:\\dev\\demo\\part5#066000"},
        {"C:/dev/x.bin",                      -1,     "C:/dev/x.bin"},
        {"6000:C:\\dev\\part5.bin",           0x6000, "C:\\dev\\part5.bin"},
        {"6000:c:/dev/part5.bin",             0x6000, "c:/dev/part5.bin"},
        {"\\\\server\\share\\x.bin",          -1,     "\\\\server\\share\\x.bin"},
        {"..\\build\\x.bin",                  -1,     "..\\build\\x.bin"},
        {"C0\\x.bin",                         -1,     "C0\\x.bin"},
        {"BEEF:file",                         0xBEEF, "file"},
        // One letter, a colon and no separator: ADDR:PATH — $000C, "x".
        // (Write .\x or C:\…\x for a file.)
        {"C:x",                               0x000C, "x"},
        {"C:\\Users\\J\xC3\xA9r\xC3\xB4me\\demo\\PART5 final#066000", -1,
         "C:\\Users\\J\xC3\xA9r\xC3\xB4me\\demo\\PART5 final#066000"},
    };
    for (const auto& c : loads) {
        const auto plan = parseLine({"--load", c.arg});
        assert(plan && plan->deferredActions.size() == 1 && plan->deferredActions[0].kind == K::Load);
        if (plan->deferredActions[0].addressI != c.addr || plan->deferredActions[0].pathS != c.path) {
            std::fprintf(stderr, "--load %s -> %d %s\n", c.arg, plan->deferredActions[0].addressI,
                         plan->deferredActions[0].pathS.c_str());
            assert(false);
        }
    }
    auto plan = parseLine({"--session-load", "C:\\dev\\part4.pom2session", "--session-reopen-disks",
                           "--mount", "s6d1:C:\\dev\\megademo.dsk", "--35-disk2", "D:\\disks\\data.po",
                           "--session-save-no-paths", "C:\\dev\\shared.pom2session",
                           "--symbols", "C:\\dev\\part5.lbl", "--source-map", "C:\\dev\\part5.rep"});
    assert(plan && plan->deferredActions.size() == 4);
    assert(plan->deferredActions[0].pathS == "C:\\dev\\part4.pom2session" && plan->deferredActions[0].reopenDisks);
    assert(plan->deferredActions[1].kind == K::Mount && plan->deferredActions[1].slotI == 6 &&
           plan->deferredActions[1].pathS == "C:\\dev\\megademo.dsk");
    assert(plan->deferredActions[2].kind == K::Mount && plan->deferredActions[2].slotI == 0 &&
           plan->deferredActions[2].driveI == 2 && plan->deferredActions[2].pathS == "D:\\disks\\data.po");
    assert(plan->deferredActions[3].kind == K::SessionSave && !plan->deferredActions[3].recordPaths &&
           plan->deferredActions[3].pathS == "C:\\dev\\shared.pom2session");
    assert(plan->symbolsPath == "C:\\dev\\part5.lbl" && plan->sourceMapPath == "C:\\dev\\part5.rep");
    // The #TTAAAA tag ends the NAME, backslashes before it or not.
    {
        std::string name = "C:\\dev\\PART5#066000";
        std::uint8_t type = 0; std::uint16_t aux = 0;
        assert(stripHostFileTag(name, type, aux) && type == 0x06 && aux == 0x6000);
    }
    // A recorded path, from its text alone: native, foreign, relative or
    // on another machine.
    assert(hostPathShape("C:\\dev\\x.dsk", true) == HostPathShape::Native);
    assert(hostPathShape("c:/dev/x.dsk", true) == HostPathShape::Native);
    // A path on ANOTHER machine, on every host: never followed (an SMB probe
    // carries the user's NTLM credentials; /net makes the automounter dial).
    assert(hostPathShape("\\\\server\\share\\x.dsk", true) == HostPathShape::Network);
    assert(hostPathShape("//server/share/x.dsk", true) == HostPathShape::Network);
    assert(hostPathShape("\\\\?\\C:\\dev\\x.dsk", true) == HostPathShape::Network);
    assert(hostPathShape("\\\\?\\UNC\\server\\share\\x.dsk", true) == HostPathShape::Network);
    assert(hostPathShape("/\\server\\share\\x.dsk", true) == HostPathShape::Network);
    assert(hostPathShape("//server/share/x.dsk", false) == HostPathShape::Network);
    assert(hostPathShape("/net/server/x.dsk", false) == HostPathShape::Network);
    assert(hostPathShape("/net", false) == HostPathShape::Network);
    assert(hostPathShape("/./net/server/x.dsk", false) == HostPathShape::Network);
    assert(hostPathShape("/Users/../net/server/x.dsk", false) == HostPathShape::Network);
    assert(hostPathShape("/network/x.dsk", false) == HostPathShape::Native);
    assert(hostPathShape("/home/net/x.dsk", false) == HostPathShape::Native);
    assert(hostPathShape("/net/server/x.dsk", true) == HostPathShape::Foreign);
#ifdef __APPLE__
    // A case-insensitive volume: "/NET" is the automounter's /net.
    assert(hostPathShape("/NET/server/x.dsk", false) == HostPathShape::Network);
    assert(hostPathShape("/Net/server/x.dsk", false) == HostPathShape::Network);
    // ...and its physical spelling on the data volume (macOS 10.15+), which
    // a working directory or a canonical path comes back in.
    assert(hostPathShape("/System/Volumes/Data/net/server/x.dsk", false) == HostPathShape::Network);
    assert(hostPathShape("/system/volumes/data/NET/server/x.dsk", false) == HostPathShape::Network);
    assert(hostPathShape("/System/Volumes/Data/./x/../net/server", false) == HostPathShape::Network);
    assert(hostPathShape("/System/Volumes/Data/network/x.dsk", false) == HostPathShape::Native);
    assert(hostPathShape("/System/Volumes/Data/Users/u/net/x.dsk", false) == HostPathShape::Native);
    assert(reachesNetworkFrom("../../other/x.lbl", "/System/Volumes/Data/net/host/u") && "another host");
    assert(!reachesNetworkFrom("x.lbl", "/System/Volumes/Data/net/host/u"));
    // Refused before the lookup that would dial: "/System/Volumes/Data/net"
    // itself is the last thing stat'ed.
    assert(physicallyReachesAutomount("/System/Volumes/Data/net/pom2-no-host/x.dsk"));
    assert(physicallyReachesAutomount("/System/Volumes/Data/net/pom2-other/x.dsk",
                                      "/System/Volumes/Data/net/pom2-no-host") && "another host");
    assert(physicallyReachesAutomount("/System/Volumes/Data/net/pom2-other/x.dsk",
                                      "/net/pom2-no-host") && "another host, the other spelling");
    assert(unfollowedHostPathReason("/System/Volumes/Data/net/pom2-no-host/x.dsk").find("network path") !=
           std::string::npos);
    // A map loaded from one spelling of /net whose rows name the other stays
    // on its host.
    assert(!reachesNetworkFrom("/System/Volumes/Data/net/host/u/x.s", "/net/host/u"));
    assert(!reachesNetworkFrom("/net/host/u/sub/x.s", "/System/Volumes/Data/net/host/u"));
    assert(reachesNetworkFrom("/net/other/u/x.s", "/System/Volumes/Data/net/host/u") && "another host");
    // Spellings the text screen does not know: namei's own prefixes
    // ("/.nofollow/", "/.resolve/<n>/") and a long s (U+017F) that a
    // case-insensitive volume folds to "s". The walk goes from descriptors,
    // where the prefixes are empty folders, and refuses what it cannot look
    // up — or, with /net turned on, stops in the -hosts mount itself.
    for (const char* spelt : {"/.nofollow/System/Volumes/Data/net/pom2-no-host/x.dsk",
                              "/.nofollow/net/pom2-no-host/x.dsk",
                              "/.nofollow/.nofollow/net/pom2-no-host/x.dsk",
                              "/.resolve/1/net/pom2-no-host/x.dsk",
                              "/.resolve/1/System/Volumes/Data/net/pom2-no-host/x.dsk",
                              "/\xC5\xBFystem/Volumes/Data/net/pom2-no-host/x.dsk",
                              "/System/Volume\xC5\xBF/Data/net/pom2-no-host/x.dsk"}) {
        assert(hostPathShape(spelt, false) == HostPathShape::Native);
        assert(physicallyReachesAutomount(spelt));
        assert(!unfollowedHostPathReason(spelt).empty());
    }
#else
    assert(hostPathShape("/System/Volumes/Data/net/server/x.dsk", false) == HostPathShape::Native);
#endif
    // A RELATIVE spelling that climbs to another machine reads as Relative
    // from its text; the lexical resolution against the working directory
    // catches it, with no file call. A working directory that is itself on
    // a share is the user's: a path staying inside it is not refused.
#ifdef _WIN32
    assert(reachesNetworkFrom("..\\..\\..\\..\\x.lbl", "\\\\server\\share\\dir") &&
           "climbs out of the share it started in");
    assert(!reachesNetworkFrom("x.lbl", "\\\\server\\share\\dir"));
    assert(!reachesNetworkFrom("..\\..\\x.lbl", "C:\\dev\\proj"));
    assert(reachesNetworkFrom("\\\\attacker\\share\\x.lbl", "C:\\dev\\proj"));
    // Windows names are case-insensitive: one share, one folder, whatever
    // the case or the separator; another share stays another.
    assert(!reachesNetworkFrom("\\\\SERVER\\Share\\dir\\x.lbl", "\\\\server\\share\\DIR"));
    assert(!reachesNetworkFrom("//server/SHARE/Dir/sub/x.lbl", "\\\\Server\\share\\dir"));
    assert(reachesNetworkFrom("\\\\server\\other\\x.lbl", "\\\\SERVER\\share") && "another share");
#else
    assert(reachesNetworkFrom("../../../../net/evil/x.lbl", "/Users/u/proj"));
    assert(reachesNetworkFrom("net/evil/x.lbl", "/") && "a Finder launch runs from /");
    assert(reachesNetworkFrom("../../other/x.lbl", "/net/host/u") && "another host");
    assert(!reachesNetworkFrom("x.lbl", "/net/host/u") && "inside a working directory on a share");
    assert(!reachesNetworkFrom("sub/../x.lbl", "/Users/u/proj"));
    assert(!reachesNetworkFrom("../network/x.lbl", "/Users/u"));
#endif
    assert(hostPathShape("/home/u/x.dsk", true) == HostPathShape::Foreign);
    assert(hostPathShape("C:x.dsk", true) == HostPathShape::Relative);
    assert(hostPathShape("x.dsk", true) == HostPathShape::Relative);
    assert(hostPathShape("/home/u/x.dsk", false) == HostPathShape::Native);
    assert(hostPathShape("C:\\dev\\x.dsk", false) == HostPathShape::Foreign);
    assert(hostPathShape("\\\\server\\share\\x.dsk", false) == HostPathShape::Network);
    assert(hostPathShape("..\\x.dsk", false) == HostPathShape::Relative);
#ifdef _WIN32
    const char* foreign = "/home/u/demo/megademo.dsk";
#else
    const char* foreign = "C:\\Users\\u\\demo\\megademo.dsk";
#endif
    // A path saved on the other system: the drive keeps its copy, and no
    // file call is made on it (the note says why).
    {
        auto ctrl = std::make_unique<EmulationController>();
        std::vector<std::string> kept;
        const std::vector<SessionHostPath> recorded{{6, 0, foreign}};
        assert(reopenSessionDisks(*ctrl, recorded, {}, kept) == 0);
        assert(kept.size() == 1 && kept[0].find("not a path on this computer") != std::string::npos);
    }
    // A share recorded by a hand-made session: refused from its text, on
    // every host, before any file call.
    for (const char* share : {"\\\\attacker\\share\\megademo.dsk", "//attacker/share/megademo.dsk"}) {
        auto ctrl = std::make_unique<EmulationController>();
        std::vector<std::string> kept;
        const std::vector<SessionHostPath> recorded{{6, 0, share}};
        assert(reopenSessionDisks(*ctrl, recorded, {}, kept) == 0);
        assert(kept.size() == 1 && kept[0].find("network path") != std::string::npos);
    }
#ifndef _WIN32
    // ...but a path the CALLER screened as recorded and then replaced with
    // its fence's canonical form is not judged again: under a working
    // directory on a share that form reads as a share, and the disk the
    // fence approved was reported "a network path". ("//x" is "/x" to a
    // POSIX kernel: no network call here, the drive is simply missing.)
    {
        auto ctrl = std::make_unique<EmulationController>();
        std::vector<std::string> kept;
        const std::vector<SessionHostPath> canonical{{6, 0, "//pom2-no-such-dir/megademo.dsk"}};
        assert(reopenSessionDisks(*ctrl, canonical, {}, kept, /*screened=*/true) == 0);
        assert(kept.size() == 1 && kept[0].find("network path") == std::string::npos &&
               kept[0].find("missing") != std::string::npos);
    }
    // A path whose TEXT is local but whose symlinks reach /net: "up" is a
    // link to "/", so <dir>/up/../net/h/x folds LEXICALLY to <dir>/net/h/x
    // (native) while the kernel walks it to /net/h/x. Refused before any
    // lookup under /net, so this test dials no one even where autofs runs.
    {
        namespace fs = std::filesystem;
        const fs::path dir = fs::u8path(pom2test::tempPath("pom2-automount-walk"));
        std::error_code ec;
        fs::remove(dir / "up", ec);          // the link itself, never "/"
        fs::remove_all(dir, ec);
        fs::create_directories(dir / "sub", ec);
        ec.clear();
        fs::create_symlink("/", dir / "up", ec);
        assert(!ec);
        const std::string climbs = pom2::utf8(dir / "up" / ".." / "net" / "pom2-no-host" / "x.dsk");
        const std::string through = pom2::utf8(dir / "up" / "net" / "pom2-no-host" / "x.dsk");
        for (const std::string& p : {climbs, through}) {
            assert(hostPathShape(p, false) == HostPathShape::Native);
            assert(physicallyReachesAutomount(p));
            assert(unfollowedHostPathReason(p).find("network path") != std::string::npos);
            auto ctrl = std::make_unique<EmulationController>();
            std::vector<std::string> kept;
            const std::vector<SessionHostPath> recorded{{6, 0, p}};
            assert(reopenSessionDisks(*ctrl, recorded, {}, kept) == 0);
            assert(kept.size() == 1 && kept[0].find("network path") != std::string::npos);
        }
        // A link that stays local, a missing file and a plain folder pass,
        // and so does a folder whose name is not ASCII.
        assert(!physicallyReachesAutomount(pom2::utf8(dir / "up" / pom2::utf8(dir).substr(1) / "sub")));
        assert(!physicallyReachesAutomount(pom2::utf8(dir / "sub" / "x.dsk")));
        assert(unfollowedHostPathReason(pom2::utf8(dir / "sub")).empty());
        fs::create_directories(dir / fs::u8path("J\xC3\xA9r\xC3\xB4me \xE2\x82\xAC"), ec);
        assert(!ec);
        assert(!physicallyReachesAutomount(pom2::utf8(dir / fs::u8path("J\xC3\xA9r\xC3\xB4me \xE2\x82\xAC") / "x.dsk")));
        assert(!physicallyReachesAutomount(pom2::utf8(dir / "up" / ".." / pom2::utf8(dir).substr(1) /
                                                      fs::u8path("J\xC3\xA9r\xC3\xB4me \xE2\x82\xAC") / "x.dsk")));
        // A missing FOLDER on the way is not looked past (the kernel may read
        // the text otherwise, "/.nofollow/…"); a recorded disk there is
        // reported missing, not on the network.
        assert(physicallyReachesAutomount(pom2::utf8(dir / "sub" / "missing" / "x.dsk")));
        assert(unfollowedHostPathReason(pom2::utf8(dir / "sub" / "missing" / "x.dsk")) == "is missing");
        {
            auto ctrl = std::make_unique<EmulationController>();
            std::vector<std::string> kept;
            const std::vector<SessionHostPath> recorded{{6, 0, pom2::utf8(dir / "sub" / "missing" / "x.dsk")}};
            assert(reopenSessionDisks(*ctrl, recorded, {}, kept) == 0);
            assert(kept.size() == 1 && kept[0].find("is missing") != std::string::npos &&
                   kept[0].find("network") == std::string::npos);
        }
        // /net itself names no host: a working directory there allows nothing.
        assert(physicallyReachesAutomount("/net/pom2-no-host/x.dsk", "/net"));
        assert(!physicallyReachesAutomount("x.dsk") && "relative: the caller resolves it first");
        fs::remove(dir / "up", ec);
        fs::remove_all(dir, ec);
    }
    // A fence hands back the caller's spelling when its canonical form reads
    // as a share and the spelling does not (a Windows mapped drive letter
    // canonicalises to UNC; "//x" stands in for it here, and is "/x" to a
    // POSIX kernel): recorded as UNC, the next session load refused it.
    assert(approvedHostPathSpelling("/pom2-no-such-dir/x.dsk", "//pom2-no-such-dir/x.dsk") ==
           "/pom2-no-such-dir/x.dsk");
    assert(approvedHostPathSpelling("/pom2-no-such-dir/y.dsk", "//pom2-no-such-dir/x.dsk") ==
           "//pom2-no-such-dir/x.dsk" && "another file: the canonical form stays");
    assert(approvedHostPathSpelling("/pom2-no-such-dir/../x.dsk", "/x.dsk") == "/x.dsk");
#endif
    // Linux's mount table (readMountinfoLine, /proc links) and the walk's
    // own edges are proven in utf8_paths (fenceEdges), which Windows CI runs too.
#ifdef _WIN32
    // A symbolic link inside a local folder that names a share: its text is
    // a drive path, and following it would open an SMB connection carrying
    // the user's credentials. The link is read, never followed (nothing here
    // dials "pom2-no-host"). Creating a symbolic link needs Developer Mode or
    // an elevated process: a desktop without either skips those cases, the
    // CI runner (elevated) never does. Junctions need no privilege: their
    // cases run everywhere.
    {
        namespace fs = std::filesystem;
        const fs::path dir = fs::u8path(pom2test::tempPath("pom2-share-link"));
        const bool onCi = !pom2::envUtf8("GITHUB_ACTIONS").empty();
        const char* const links[] = {"share", "local", "rel", "relshare", "jlocal", "jvolume", "jvolshare", "junc"};
        std::error_code ec;
        for (const char* link : links) fs::remove(dir / link, ec);   // the link, never what it names
        fs::remove_all(dir, ec);
        fs::create_directories(dir / "sub", ec);
        ec.clear();
        fs::create_directory_symlink(fs::u8path("\\\\pom2-no-host\\share"), dir / "share", ec);
        const bool shareLink = !ec;
        assert((shareLink || !onCi) && "the CI runner makes symbolic links: the share cases must run there");
        if (shareLink) {
            const std::string through = pom2::utf8(dir / "share" / "x.dsk");
            assert(hostPathShape(through, true) == HostPathShape::Native);
            assert(physicallyReachesAutomount(through));
            assert(unfollowedHostPathReason(through).find("network path") != std::string::npos);
            auto ctrl = std::make_unique<EmulationController>();
            std::vector<std::string> kept;
            const std::vector<SessionHostPath> recorded{{6, 0, through}};
            assert(reopenSessionDisks(*ctrl, recorded, {}, kept) == 0);
            assert(kept.size() == 1 && kept[0].find("network path") != std::string::npos);
            // ".." is folded from the text before any link is followed, as
            // Win32 does: this one never goes through the link.
            assert(!physicallyReachesAutomount(pom2::utf8(dir / "share" / ".." / "sub" / "x.dsk")));
            // A working directory reached through that link is the user's,
            // in its literal spelling too ("\\?\C:\…", a final path name).
            assert(!physicallyReachesAutomount(through, dir / "share"));
            assert(!physicallyReachesAutomount(through, fs::u8path("\\\\?\\" + pom2::utf8(dir / "share"))));
            assert(physicallyReachesAutomount(through, dir / "sub"));
            // ...and so is the share itself when the working directory comes
            // in its canonical spelling (the Debugger's map folder): a link
            // to that share, on the way or below; never another share.
            assert(!physicallyReachesAutomount(through, fs::u8path("\\\\pom2-no-host\\share")));
            assert(!physicallyReachesAutomount(through, fs::u8path("\\\\POM2-NO-HOST\\share\\sub")));
            assert(!physicallyReachesAutomount(through, fs::u8path("\\\\?\\UNC\\pom2-no-host\\share")));
            assert(physicallyReachesAutomount(through, fs::u8path("\\\\pom2-no-host\\other")));
            assert(physicallyReachesAutomount(through, fs::u8path("\\\\pom2-no-host")) && "a host is no share");
            // Win32 trims a segment's last period and the last segment's
            // trailing periods and spaces before it opens anything; the walk
            // looks up the trimmed name, the one the open reaches. Case is
            // folded by the file system, not by the walk: "SHARE" is "share".
            assert(physicallyReachesAutomount(pom2::utf8(dir) + "\\share.\\x.dsk"));
            assert(physicallyReachesAutomount(pom2::utf8(dir) + "\\share. ."));
            assert(physicallyReachesAutomount(pom2::utf8(dir) + "\\SHARE\\x.dsk"));
            assert(physicallyReachesAutomount(pom2::utf8(dir) + "/share/x.dsk") && "either separator");
            // A RELATIVE link is resolved from its own folder, and links
            // chain: "relshare" names "..\<dir>\share", which names the share.
            ec.clear();
            fs::create_directory_symlink(fs::path("..") / dir.filename() / "share", dir / "relshare", ec);
            assert(!ec);
            assert(physicallyReachesAutomount(pom2::utf8(dir / "relshare" / "x.dsk")));
        }
        ec.clear();
        fs::create_directory_symlink(dir / "sub", dir / "local", ec);
        if (!ec) {
            assert(!physicallyReachesAutomount(pom2::utf8(dir / "local" / "x.dsk")));
            assert(!physicallyReachesAutomount(pom2::utf8(dir / "local" / "missing" / "x.dsk")));
        }
        ec.clear();
        fs::create_directory_symlink(fs::path("sub"), dir / "rel", ec);
        if (!ec) assert(!physicallyReachesAutomount(pom2::utf8(dir / "rel" / "x.dsk")));
        // Junctions (mount points), the walk's other branch: to a folder by
        // its drive letter, and by its volume's own name ("\??\Volume{…}\",
        // the form a volume mounted in a folder takes), after which every
        // lookup is literal ("\\?\Volume{…}\…").
        const std::wstring sub = L"\\??\\" + (dir / "sub").wstring();
        assert(makeJunction(dir / "jlocal", sub));
        assert(!physicallyReachesAutomount(pom2::utf8(dir / "jlocal" / "x.dsk")));
        assert(!physicallyReachesAutomount(pom2::utf8(dir / "jlocal" / "missing" / "x.dsk")));
        wchar_t volume[64] = {};
        const std::wstring driveRoot = dir.root_name().wstring() + L"\\";
        const bool named = ::GetVolumeNameForVolumeMountPointW(driveRoot.c_str(), volume, 64) != FALSE &&
                           std::wstring(volume).compare(0, 4, L"\\\\?\\") == 0;
        assert((named || !onCi) && "the runner's temporary folder is on a volume with a name");
        if (named) {
            // "\\?\Volume{…}\" -> "\??\Volume{…}\" + the folder below the drive.
            const std::wstring onVolume = L"\\??\\" + std::wstring(volume + 4) + dir.relative_path().wstring();
            assert(makeJunction(dir / "jvolume", onVolume + L"\\sub"));
            assert(!physicallyReachesAutomount(pom2::utf8(dir / "jvolume" / "x.dsk")));
            assert(makeJunction(dir / "jvolshare", onVolume));
            assert(!physicallyReachesAutomount(pom2::utf8(dir / "jvolshare" / "sub" / "x.dsk")));
            if (shareLink)
                assert(physicallyReachesAutomount(pom2::utf8(dir / "jvolshare" / "share" / "x.dsk")) &&
                       "a link to a share, reached past a volume's own name");
        }
        // A junction naming a share: mklink /J refuses to make one, the file
        // system may accept it. If it does, the walk refuses it.
        if (makeJunction(dir / "junc", L"\\??\\UNC\\pom2-no-host\\share"))
            assert(physicallyReachesAutomount(pom2::utf8(dir / "junc" / "x.dsk")));
        for (const char* link : links) fs::remove(dir / link, ec);
        fs::remove_all(dir, ec);
    }
#endif
    // The debugger's files a session names: a share is never opened, on any
    // load; nor a RELATIVE spelling — "../../net/host/x" is not a share by
    // its text, and a gate that canonicalises it would stat its way onto the
    // automounter (a save records absolute paths, so the window refused it
    // anyway; HTTP loads used to accept it, through the fence). A caller's
    // gate (the HTTP fence) sees only native absolute paths.
    struct Refused { const char* symbols; const char* note; };
    for (const Refused& refused : {Refused{"\\\\attacker\\share\\part5.lbl", "network path"},
                                   Refused{"../../../../../../net/evil/part5.lbl", "not a path on this computer"}}) {
        const auto id = snapshotMachineId(SystemProfile::AppleIIPlus);
        auto source = std::make_unique<EmulationController>();
        source->setMachineId(id);
        SessionArchive archive = capture(*source);
        SessionDebuggerRecord record;
        record.ui.symbolsPath = refused.symbols;
        record.ui.extraSymbols.push_back({refused.symbols, false});
        record.ui.sourceMapPath = std::filesystem::absolute(
            std::filesystem::u8path(pom2test::tempPath("pom2-gated.rep"))).u8string();
        appendSessionDebugger(archive.core, record);
        std::vector<uint8_t> encoded; std::string error;
        assert(encodeSessionArchive(archive, encoded, error));
        const std::string bundle = pom2test::tempPath("pom2-debugger-paths.pom2session");
        std::ofstream(bundle, std::ios::binary | std::ios::trunc)
            .write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
        auto target = std::make_unique<EmulationController>();
        target->setMachineId(id);
        std::vector<std::string> notes;
        std::vector<std::string> gated;
        SessionLoadOptions load; load.notes = &notes;
        load.recordedPathGate = [&](std::string& path, std::string& why) {
            gated.push_back(path); why = "is outside the allowed folder"; return false;
        };
        assert(loadSessionFile(*target, bundle, error, load));
        const auto noted = [&](const char* a, const char* b) {
            for (const auto& n : notes)
                if (n.find(a) != std::string::npos && n.find(b) != std::string::npos) return true;
            return false;
        };
        assert(noted("symbols:", refused.note) && "refused from its text, before the gate");
        assert(noted("source map:", "outside the allowed folder") && "the gate's refusal is named");
        assert(gated.size() == 1 && gated[0] == record.ui.sourceMapPath &&
               "the refused spelling never reached the gate");
        std::filesystem::remove(bundle);
    }
#ifndef _WIN32
    // With a gate (the HTTP fence), a native path is screened from its TEXT
    // and the gate walks it: a path outside the fence is answered in the
    // fence's words whether its links reach the automounter or not. A walk
    // made first answered "a network path" for one and the fence's words
    // for the other, telling a client where the links outside it go.
    {
        namespace fs = std::filesystem;
        const fs::path dir = fs::u8path(pom2test::tempPath("pom2-gated-walk"));
        std::error_code ec;
        fs::remove(dir / "up", ec);
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
        ec.clear();
        fs::create_symlink("/", dir / "up", ec);
        assert(!ec);
        const std::string linked = pom2::utf8(dir / "up" / "net" / "pom2-no-host" / "part5.lbl");
        assert(unfollowedHostPathReason(linked).find("network path") != std::string::npos);
        assert(unfollowedHostPathTextReason(linked).empty());
        const auto id = snapshotMachineId(SystemProfile::AppleIIPlus);
        auto source = std::make_unique<EmulationController>();
        source->setMachineId(id);
        SessionArchive archive = capture(*source);
        SessionDebuggerRecord record;
        record.ui.symbolsPath = linked;
        appendSessionDebugger(archive.core, record);
        std::vector<uint8_t> encoded; std::string error;
        assert(encodeSessionArchive(archive, encoded, error));
        const std::string bundle = pom2test::tempPath("pom2-gated-walk.pom2session");
        std::ofstream(bundle, std::ios::binary | std::ios::trunc)
            .write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
        auto target = std::make_unique<EmulationController>();
        target->setMachineId(id);
        std::vector<std::string> notes;
        std::vector<std::string> gated;
        SessionLoadOptions load; load.notes = &notes;
        load.recordedPathGate = [&](std::string& path, std::string& why) {
            gated.push_back(path); why = "is outside the allowed folder"; return false;
        };
        assert(loadSessionFile(*target, bundle, error, load));
        bool fenceWords = false, networkWords = false;
        for (const auto& n : notes) {
            fenceWords |= n.find("outside the allowed folder") != std::string::npos;
            networkWords |= n.find("network path") != std::string::npos;
        }
        assert(fenceWords && !networkWords && gated.size() == 1 && gated[0] == linked);
        // With no gate, the walk is the screen.
        notes.clear();
        SessionLoadOptions ungated; ungated.notes = &notes;
        auto other = std::make_unique<EmulationController>();
        other->setMachineId(id);
        assert(loadSessionFile(*other, bundle, error, ungated));
        networkWords = false;
        for (const auto& n : notes) networkWords |= n.find("network path") != std::string::npos;
        assert(networkWords);
        fs::remove(bundle);
        fs::remove(dir / "up", ec);
        fs::remove_all(dir, ec);
    }
#endif
    // A real file whose name is not ASCII, has spaces and a '#': read through
    // u8path (the convention every file this weekend added opens with).
    {
        const auto dir = pom2test::tempDir() / "pom2-paths";
        std::filesystem::create_directories(dir);
        const auto file = dir / std::filesystem::u8path("J\xC3\xA9r\xC3\xB4me \xC3\xBC #066000");
        { std::ofstream out(file, std::ios::binary); out.put(char(0x60)); }
        ProgramImage image; std::string error;
        assert(readProgramImage(file.u8string(), -1, image, error) && image.address == 0x6000 &&
               image.bytes.size() == 1);
        // cc65's apple2 output carries its address, and is not stored wrapped.
        const auto wrapped = dir / "hello.as";
        {
            const std::uint8_t as[] = {
                0, 5, 0x16, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2,
                0, 0, 0, 1, 0, 0, 0, 58, 0, 0, 0, 2,          // data fork: 2 bytes at 58
                0, 0, 0, 11, 0, 0, 0, 50, 0, 0, 0, 8,         // ProDOS info at 50
                0, 0xC3, 0, 6, 0, 0, 8, 3,                    // BIN, aux $0803
                0xEA, 0x60};
            std::ofstream(wrapped, std::ios::binary).write(reinterpret_cast<const char*>(as), sizeof as);
        }
        assert(readProgramImage(wrapped.u8string(), -1, image, error) && image.address == 0x0803 &&
               image.bytes == std::vector<std::uint8_t>({0xEA, 0x60}));
        // The fence (AiControlServer, a security boundary): an escape is
        // refused however it is spelt; what it accepts stays inside.
        const auto previous = std::filesystem::current_path();
        const auto inside = dir / "project";
        std::filesystem::create_directories(inside / "sub");
        { std::ofstream(inside / "x.bin", std::ios::binary).put(1); }
        { std::ofstream(dir / "outside.bin", std::ios::binary).put(1); }
        std::filesystem::current_path(inside);
        const auto root = std::filesystem::weakly_canonical(inside);
        const auto within = [&](const std::optional<std::string>& got) {
            if (!got) return true;                                     // refused: fine
            const auto p = std::filesystem::u8path(*got);
            auto r = root.begin(), q = p.begin();
            for (; r != root.end(); ++r, ++q) if (q == p.end() || *r != *q) return false;
            return true;
        };
        assert(AiControlServer::fencedPath("x.bin", true) && "a file in the working directory");
        assert(!AiControlServer::fencedPath("../outside.bin", true));
        assert(!AiControlServer::fencedPath("sub/../../outside.bin", true));
        // Bytes that are not UTF-8 are refused, not thrown: on Windows u8path
        // throws on them and the request got no reply at all.
        assert(wellFormedUtf8("J\xC3\xA9r\xC3\xB4me.dsk") && wellFormedUtf8(""));
        for (const char* bad : {"\xC0\xAF.dsk", "x\xFF.dsk", "\xED\xA0\x80.dsk", "\xE2\x82.dsk"}) {
            assert(!wellFormedUtf8(bad));
            assert(!AiControlServer::fencedPath(bad, false) && !AiControlServer::fencedPath(bad, true));
        }
        // A share, however spelt, before any file call (an SMB probe on
        // Windows carries the user's credentials).
        for (const char* share : {"\\\\attacker\\share\\x.bin", "//attacker/share/x.bin",
                                  "\\\\?\\UNC\\attacker\\share\\x.bin"}) {
            assert(!AiControlServer::fencedPath(share, true) && !AiControlServer::fencedPath(share, false));
        }
        for (const char* spelt : {"..\\outside.bin", "sub\\..\\..\\outside.bin", "sub/..\\..\\outside.bin",
                                  "Z:\\outside.bin", "\\\\?\\C:\\Windows\\win.ini", "C:\\Windows\\win.ini",
                                  "/etc/hosts", "..\\..\\..\\..\\..\\..\\..\\Windows\\win.ini"}) {
            if (!within(AiControlServer::fencedPath(spelt, false)) ||
                !within(AiControlServer::fencedPath(spelt, true))) {
                std::fprintf(stderr, "the fence let %s out\n", spelt);
                assert(false);
            }
        }
#ifdef _WIN32
        // Windows: the case of a spelling and the separators do not matter.
        std::string upper = (inside / "x.bin").u8string();
        for (auto& ch : upper) if (ch >= 'a' && ch <= 'z') ch = char(ch - 'a' + 'A');
        assert(AiControlServer::fencedPath(upper, true) && "C:\\DEV vs c:\\dev: one folder");
        assert(AiControlServer::fencedPath("sub\\..\\x.bin", true));
        assert(!AiControlServer::fencedPath("..\\outside.bin", true));
#endif
        std::filesystem::current_path(previous);
        std::filesystem::remove_all(dir);
    }
    // The atomic replace with the target held open (an IDE, an assembler):
    // it lands, or it fails and leaves the old file whole — never half.
    {
        const auto dir = pom2test::tempDir() / "pom2-atomic-open";
        std::filesystem::create_directories(dir);
        const auto target = dir / "held.pom2session";
        { std::ofstream(target, std::ios::binary) << "old"; }
        std::ifstream held(target, std::ios::binary);
        std::error_code ec;
        const char fresh[] = "new contents";
        const bool landed = writeFileAtomic(target.u8string(), fresh, sizeof fresh - 1, ec);
        held.close();
        std::ifstream back(target, std::ios::binary);
        const std::string now((std::istreambuf_iterator<char>(back)), std::istreambuf_iterator<char>());
        assert(landed ? now == "new contents" : (now == "old" && ec));
        back.close();
        std::size_t files = 0;
        for (const auto& e : std::filesystem::directory_iterator(dir)) { (void)e; ++files; }
        assert(files == 1 && "no temporary sibling left behind");
        std::filesystem::remove_all(dir);
    }
}

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
// The fence against a REAL automounter. The Linux CI job ("Real automounter
// maps for the /net fence") mounts the -hosts map at $POM2_TEST_AUTOFS_HOSTS
// (/pom2net) and a program map at $POM2_TEST_AUTOFS_PROGRAM (/pom2prog) that
// logs each key it is asked for to $POM2_TEST_AUTOFS_PROGRAM_LOG and mounts
// nothing. A path below either is refused BEFORE the lookup: the map never
// hears of its key (a lookup made on purpose afterwards is heard), nothing is
// mounted, and no time is spent on the network. That job sets
// POM2_TEST_AUTOFS_REQUIRED, so the cases cannot vanish there.
void realAutomounter()
{
    namespace fs = std::filesystem;
    const std::string hosts = envUtf8("POM2_TEST_AUTOFS_HOSTS"), program = envUtf8("POM2_TEST_AUTOFS_PROGRAM"),
                      keyLog = envUtf8("POM2_TEST_AUTOFS_PROGRAM_LOG");
    if (hosts.empty() || program.empty() || keyLog.empty()) {
        assert(envUtf8("POM2_TEST_AUTOFS_REQUIRED").empty() && "the job that mounts the maps runs these cases");
        std::puts("real automounter: not run here (POM2_TEST_AUTOFS_HOSTS unset; the Linux CI job mounts one)");
        return;
    }
    std::puts("real automounter: the fence against a live -hosts map and a program map");
    const auto table = [] {                     // /proc/self/mountinfo: (mount point, line)
        std::vector<std::pair<std::string, std::string>> rows;
        std::ifstream in("/proc/self/mountinfo");
        for (std::string line; std::getline(in, line);) {
            std::size_t at = 0;
            for (int i = 0; i < 4 && at != std::string::npos; ++i) at = line.find(' ', at + 1);
            const std::size_t end = at == std::string::npos ? at : line.find(' ', at + 1);
            rows.emplace_back(at == std::string::npos ? "" : line.substr(at + 1, end - at - 1), line);
        }
        return rows;
    };
    const auto mountsBelow = [&] {
        std::size_t n = 0;
        for (const auto& row : table())
            for (const std::string& root : {hosts, program})
                if (row.first.compare(0, root.size() + 1, root + "/") == 0) ++n;
        return n;
    };
    // Mounted as maps that answer any name, read so by the walk's own parser
    // from the kernel's own line; their names alone say nothing.
    for (const std::string& point : {hosts, program}) {
        int found = 0;
        for (const auto& row : table()) {
            unsigned long devMajor = 0, devMinor = 0;
            LinuxMountKind kind = LinuxMountKind::Other;
            if (row.first != point) continue;
            std::printf("  %s\n", row.second.c_str());
            assert(readMountinfoLine(row.second, devMajor, devMinor, kind) && kind == LinuxMountKind::AnyHost);
            ++found;
        }
        assert(found >= 1 && hostPathShape(point + "/pom2-no-host.invalid/x.dsk", false) == HostPathShape::Native);
    }
    // A map named without a path ("/x auto.pom2prog") is looked for in the
    // map directory, as the automounter looks for it: the job's program map
    // is executable there, its auto.master a file of entries.
    assert(automountMapTakesAnyName("auto.pom2prog") && !automountMapTakesAnyName("auto.master"));
    const auto asked = [&](const std::string& key) {
        std::ifstream in(pom2::fsPath(keyLog));
        for (std::string line; std::getline(in, line);) if (line == key) return true;
        return false;
    };
    // Keys no earlier run asked for: the automounter caches a failed lookup.
    const std::string run = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const std::string refusedKey = "pom2-refused-" + run, controlKey = "pom2-control-" + run;
    const fs::path dir = fs::u8path(pom2test::tempPath("pom2-real-automount"));
    std::error_code ec;
    for (const char* link : {"up", "prog"}) fs::remove(dir / link, ec);   // the links, never what they name
    fs::remove_all(dir, ec);
    std::error_code made[3];
    fs::create_directories(dir, made[0]);
    fs::create_symlink("/", dir / "up", made[1]);
    fs::create_directory_symlink(pom2::fsPath(program), dir / "prog", made[2]);
    assert(!made[0] && !made[1] && !made[2]);
    const std::size_t mountsBefore = mountsBelow();
    const auto start = std::chrono::steady_clock::now();
    for (const std::string& p : {hosts + "/" + refusedKey + ".invalid/x.dsk",
                                 hosts + "/192.0.2.1/x.dsk",          // TEST-NET-1: a lookup would wait
                                 program + "/" + refusedKey + "/x.dsk",
                                 program + "/" + refusedKey,          // the key as the last component
                                 pom2::utf8(dir / "prog" / refusedKey / "x.dsk"),
                                 pom2::utf8(dir / "up" / program.substr(1) / refusedKey / "x.dsk")}) {
        const bool refused = physicallyReachesAutomount(p) &&
                             unfollowedHostPathReason(p).find("network path") != std::string::npos &&
                             !AiControlServer::fencedPath(p, true) && !AiControlServer::fencedPath(p, false);
        if (!refused) std::fprintf(stderr, "the fence let %s through\n", p.c_str());
        assert(refused && hostPathShape(p, false) == HostPathShape::Native);
    }
    assert(std::chrono::steady_clock::now() - start < std::chrono::seconds(2) && "no lookup, no network wait");
    {
        auto ctrl = std::make_unique<EmulationController>();
        std::vector<std::string> kept;
        const std::vector<SessionHostPath> recorded{{6, 0, program + "/" + refusedKey + "/megademo.dsk"}};
        assert(reopenSessionDisks(*ctrl, recorded, {}, kept) == 0);
        assert(kept.size() == 1 && kept[0].find("network path") != std::string::npos);
    }
    assert(mountsBelow() == mountsBefore && !asked(refusedKey) && "never looked up, nothing mounted");
    // Nothing is looked up IN a mount point itself; a local path passes.
    assert(!physicallyReachesAutomount(hosts) && !physicallyReachesAutomount(program));
    assert(unfollowedHostPathReason(pom2::utf8(dir / "x.dsk")).empty());
    // The witness: a lookup made on purpose does reach the map, and is logged.
    (void)fs::status(pom2::fsPath(program + "/" + controlKey + "/x"), ec);
    for (int i = 0; i < 50 && !asked(controlKey); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    assert(asked(controlKey) && !asked(refusedKey) && "the program map logs a real lookup");
    for (const char* link : {"up", "prog"}) fs::remove(dir / link, ec);
    fs::remove_all(dir, ec);
}
#elif defined(_WIN32)
// The fence against a REAL mapped drive. The Windows CI job ("Map a network
// drive for the /net fence") maps a free letter ($POM2_TEST_MAPPED_DRIVE,
// "Z:") to a share of its own over the loopback ($POM2_TEST_MAPPED_SHARE,
// "\\localhost\pom2share"). The letter is the host the user chose and passes,
// through the HTTP fence too, which hands back the letter's spelling though
// it canonicalises to UNC; the share's own spelling, or a link naming it, is
// refused. That job sets POM2_TEST_MAPPED_DRIVE_REQUIRED.
void realMappedDrive()
{
    namespace fs = std::filesystem;
    const std::string letter = envUtf8("POM2_TEST_MAPPED_DRIVE"), share = envUtf8("POM2_TEST_MAPPED_SHARE");
    if (letter.empty() || share.empty()) {
        assert(envUtf8("POM2_TEST_MAPPED_DRIVE_REQUIRED").empty() && "the job that maps the drive runs these cases");
        std::puts("mapped drive: not run here (POM2_TEST_MAPPED_DRIVE unset; the Windows CI job maps one)");
        return;
    }
    std::puts("mapped drive: the fence against a drive letter mapped to a share");
    assert(::GetDriveTypeW(pom2::fsPath(letter + "\\").wstring().c_str()) == DRIVE_REMOTE);
    const fs::path folder = pom2::fsPath(letter + "\\pom2-session-machine"), file = folder / "x.bin";
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    { std::ofstream(file, std::ios::binary).put(1); }
    const std::string onLetter = pom2::utf8(file), onShare = share + "\\pom2-session-machine\\x.bin";
    assert(fs::equivalent(file, pom2::fsPath(onShare), ec) && !ec && "the share is the letter's");
    assert(hostPathShape(onLetter, true) == HostPathShape::Native && unfollowedHostPathReason(onLetter).empty());
    assert(!physicallyReachesAutomount(onLetter) && !physicallyReachesAutomount(pom2::utf8(folder / "no" / "x")));
    assert(unfollowedHostPathReason(onShare).find("network path") != std::string::npos);
    // The letter canonicalises to UNC; the spelling given comes back, for a
    // file and for one about to be saved — unless it was the share's.
    const fs::path canonical = fs::weakly_canonical(file, ec), fresh = folder / "new.pom2session";
    std::printf("  %s canonicalises to %s\n", onLetter.c_str(), pom2::utf8(canonical).c_str());
    assert(!ec && hostPathShapeHere(pom2::utf8(canonical)) == HostPathShape::Network);
    assert(approvedHostPathSpelling(onLetter, canonical) == onLetter);
    assert(hostPathShapeHere(approvedHostPathSpelling(onShare, canonical)) == HostPathShape::Network);
    assert(approvedHostPathSpelling(pom2::utf8(fresh), fs::weakly_canonical(fresh)) == pom2::utf8(fresh));
    // End to end: the HTTP fence from a working directory on the letter.
    const fs::path previous = fs::current_path();
    fs::current_path(folder);
    const auto got = AiControlServer::fencedPath("x.bin", true);
    const bool shareRefused = !AiControlServer::fencedPath(onShare, true);
    fs::current_path(previous);
    std::printf("  the HTTP fence hands back %s\n", got ? got->c_str() : "(refused)");
    assert(got && unfollowedHostPathReason(*got).empty() && fs::equivalent(pom2::fsPath(*got), file) && shareRefused);
    // A link naming the share is refused, even from a working directory on
    // the letter: the walk does not ask which share a letter names. A link
    // naming the letter is the letter. (The CI runner makes symbolic links.)
    const fs::path dir = fs::u8path(pom2test::tempPath("pom2-mapped-link"));
    for (const char* link : {"share", "letter"}) fs::remove(dir / link, ec);   // the links only
    fs::remove_all(dir, ec);
    std::error_code made[3];
    fs::create_directories(dir, made[0]);
    fs::create_directory_symlink(pom2::fsPath(share), dir / "share", made[1]);
    fs::create_directory_symlink(pom2::fsPath(letter + "\\"), dir / "letter", made[2]);
    assert(!made[0] && !made[1] && !made[2]);
    const std::string throughShare = pom2::utf8(dir / "share" / "pom2-session-machine" / "x.bin");
    assert(physicallyReachesAutomount(throughShare) && physicallyReachesAutomount(throughShare, folder));
    assert(unfollowedHostPathReason(throughShare).find("network path") != std::string::npos);
    assert(!physicallyReachesAutomount(pom2::utf8(dir / "letter" / "pom2-session-machine" / "x.bin")));
    for (const char* link : {"share", "letter"}) fs::remove(dir / link, ec);
    fs::remove_all(dir, ec);
    fs::remove_all(folder, ec);
}
#endif
}  // namespace
namespace {
// Bug hunt 2026-12-22, round 3. Non-aborting: a run before the fix lists all.
int gChecks = 0;
void check(bool ok, const char* what) { if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); ++gChecks; } }
std::unique_ptr<EmulationController> iieWith(int slot, std::unique_ptr<SlotPeripheral> card)
{
    auto c = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    c->setMachineId(snapshotMachineId(SystemProfile::AppleIIe)); c->memory().setIIEMode(true);
    if (card) c->memory().slotBus().plug(slot, std::move(card));
    return c;
}
bool refusedUntouched(const SessionArchive& s)
{
    auto target = iieWith(4, std::make_unique<SnesMaxCard>(4));
    auto* before = target->memory().slotBus().peripheral(4);
    std::string e;
    const bool refused = !reconstructSession(*target, s, e) && !e.empty();
    return refused && target->memory().slotBus().peripheral(4) == before &&
           target->machineId() == snapshotMachineId(SystemProfile::AppleIIe);
}
// A crafted session named a card the profile cannot hold, and the rebuild built it.
void impossibleSlotPlansAreRefused()
{
    {   // the //c's IOU mouse in a //e's slot 3
        auto source = iieWith(3, std::make_unique<IIcMouse>(4));
        check(refusedUntouched(capture(*source)), "a //c IOU mouse in a //e is refused");
    }
    {   // a Phasor in the //c's modem port (built-in slot 2)
        auto source = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
        const auto& cfg = profileConfig(SystemProfile::AppleIIc);
        source->setMachineId(snapshotMachineId(SystemProfile::AppleIIc));
        source->setVideoStandard(cfg.videoStandard);
        source->cpu().setCpuMode(cfg.defaultCpu);
        source->memory().setIIEMode(true);
        Memory::AppleIIRomImage rom;
        rom.bytes.assign(0x8000, 0xEA); rom.bytes[0x3BC0] = 0; rom.bytes[0x3BBF] = 3;
        assert(source->memory().loadAppleIIRom(rom, true));
        source->memory().slotBus().plug(2, std::make_unique<PhasorCard>(2));
        check(refusedUntouched(capture(*source)), "a Phasor in a //c's modem port is refused");
        // The same //c with its 4c on the internal connector still loads.
        source->memory().slotBus().clear();
        auto mb = std::make_unique<MockingboardCard>(3); mb->setMockingboard4c(true);
        source->memory().slotBus().plug(3, std::move(mb));
        auto target = iieWith(0, nullptr);
        std::string e;
        check(reconstructSession(*target, capture(*source), e), "a //c with its Mockingboard 4c loads");
    }
    {   // A 14-byte block record naming 65 536 blocks is counted BEFORE its
        // 32 MiB are allocated (SessionMediaBudget.h): eight pass the cap.
        auto source = iieWith(0, nullptr);
        for (int s = 1; s <= 4; ++s) source->memory().slotBus().plug(s, std::make_unique<Dan2Card>(s));
        auto session = capture(*source);
        const std::vector<uint8_t> huge{'B', 'M', 'S', 1, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0};
        check(sessionBlockMediaBytes(huge) == (32u << 20), "a sparse record names 32 MiB");
        for (int s = 1; s <= 4; ++s) {
            auto& st = session.slots[s].state;
            st.resize(4 + (uint32_t(st[0]) | uint32_t(st[1]) << 8 | uint32_t(st[2]) << 16));
            for (int b = 0; b < 2; ++b) { byteio::putU32(st, uint32_t(huge.size())); st.insert(st.end(), huge.begin(), huge.end()); }
        }
        check(refusedUntouched(session), "eight 32 MiB block records pass the 128 MiB cap: refused");
    }
}
// The Sound/Speech I's phoneme lengths come from its SC-01A ROM: without one
// each phoneme ends a tick after its strobe. The ROM travels in the identity,
// `03` + 512 bytes (`03 00`: the card ran none); `03` alone, as v1.3.3 and
// older wrote it, still loads and takes the loading computer's roms/sc01a.bin.
void soundISpeechRomTravels()
{
    const char* romPath = std::getenv("POM2_TEST_SC01A");
    std::vector<uint8_t> romBytes;
    if (std::ifstream f(romPath ? romPath : "", std::ios::binary); f) romBytes.assign(std::istreambuf_iterator<char>(f), {});
    auto source = iieWith(4, std::make_unique<MockingboardCard>(4, MockingboardCard::Variant::SoundI));
    auto* card = static_cast<MockingboardCard*>(source->memory().slotBus().peripheral(4));
    if (romPath) check(card->loadSc01a(romPath) && romBytes.size() == 512, "POM2_TEST_SC01A loads");
    const auto session = capture(*source);
    const auto& id = session.slots[4].identity;
    if (romPath) {
        check(id.size() == 513 && id[0] == 3 && std::equal(romBytes.begin(), romBytes.end(), id.begin() + 1),
              "a Sound/Speech I with its ROM saves `03` + the 512-byte dump");
        auto target = iieWith(0, nullptr); std::string e;
        check(reconstructSession(*target, session, e), "the embedded ROM loads");
        auto* restored = dynamic_cast<MockingboardCard*>(target->memory().slotBus().peripheral(4));
        check(restored && restored->sc01aRom() == romBytes, "the restored card runs the session's ROM");
        check(capture(*target).slots[4].identity == id, "and saves it again byte for byte");
        // Guest-visible: the next phoneme's A/R edge comes on the same cycle,
        // at the ROM's length (one tick without it: Sc01a::advance).
        auto edgeAt = [](MockingboardCard* mb) {
            mb->slotRomWrite(2, 255); mb->slotRomWrite(12, 0xb0); mb->slotRomWrite(14, 0x90); mb->slotRomWrite(0, 0);
            int n = 0;
            while (n < 400000 && !(mb->slotRomRead(13) & 0x10)) { mb->advanceCycles(1); ++n; }
            return n;
        };
        if (restored) restored->setCpu(nullptr);   // both on the harness clock, as `card`
        const int was = edgeAt(card), now = restored ? edgeAt(restored) : -1;
        if (was != now) std::fprintf(stderr, "edge: saved machine %d cycles, restored %d\n", was, now);
        check(was > 1000 && now == was, "the next phoneme's edge on the same cycle, at the ROM's length");
    } else {
        check(id == std::vector<uint8_t>{3, 0}, "a Sound/Speech I without a dump saves `03 00`");
    }
    // `03` alone: a fresh rebuild, then in place over the machine it built.
    auto legacy = session; legacy.slots[4].identity = {3};
    auto target = iieWith(0, nullptr); std::string e;
    check(reconstructSession(*target, legacy, e) && reconstructSession(*target, legacy, e),
          "a v1.3.3 Sound/Speech I session (`03` alone) still loads");
    // v1.3.3 also filled the registers of an AY this card does not fit, and
    // wrote no clock remainder.
    const std::size_t ay0 = 6 + 2 * pom2::Via6522::kSnapshotBytes, base = ay0 + 2 * pom2::Ay3_8910::kSnapshotBytes + 6;
    legacy.slots[4].state.resize(base);
    legacy.slots[4].state[ay0 + 7] = 0x3E; legacy.slots[4].state[ay0 + 8] = 0x0F;
    check(reconstructSession(*target, legacy, e), "a v1.3.3 session with music on the first AY still loads");
    // A short dump, and one that is not the SC-01A (CRC), are refused.
    for (std::size_t n : {std::size_t(511), std::size_t(512)}) {
        auto bad = session; bad.slots[4].identity.assign(1 + n, 0); bad.slots[4].identity[0] = 3;
        check(refusedUntouched(bad), "a malformed SC-01A identity is refused");
    }
}
}  // namespace

int main()
{
    soundISpeechRomTravels();
    impossibleSlotPlansAreRefused();
    if (gChecks) { std::fprintf(stderr, "%d round-3 check(s) failed\n", gChecks); return 1; }
    windowsShapedPaths();
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    realAutomounter();
#elif defined(_WIN32)
    realMappedDrive();
#endif
    debuggerTravelsWithTheSession();
    runStateTravelsWithTheSession();
    quickSlots();
    swapFailsTheTransferInFlight();
    sessionMachineKeepsUserSerialAndClockSettings();
    profiles(); legacyBundles(); zipAndExpansions(); zipOnAppleIIPlus(); transwarp(); cffaAndFolder(); outgoingDurability(); sessionSavedMidWrite(); tapes();
    tapeRewindSession();
    premiumSoftCardSurvivesARefusedLoad();
    auto source = std::make_unique<EmulationController>();
    source->setMachineId(snapshotMachineId(SystemProfile::AppleIIePAL));
    source->setVideoStandard(VideoStandard::PAL);
    source->memory().setIIEMode(true); source->memory().setRamWorksBanks(4);
    source->cpu().setCpuMode(M6502::CpuMode::CMOS);
    source->memory().writeRamUnchecked(0x2345, 0xA6); source->cpu().setProgramCounter(0x2345);
    source->memory().slotBus().plug(2, std::make_unique<MockingboardCard>(2));
    auto mega = std::make_unique<MockingboardCard>(5, MockingboardCard::Variant::MegaAudio);
    assert(mega->installPanelRom(std::vector<uint8_t>(2048, 0x60)));
    source->memory().slotBus().plug(5, std::move(mega));
    source->memory().slotBus().slotRomRead(0xC500);
    auto disk = std::make_unique<DiskIICard>(7); disk->setIwmHost(false);
    source->memory().slotBus().plug(7, std::move(disk));
    const auto session = capture(*source);
    auto target = std::make_unique<EmulationController>();
    target->setMachineId(snapshotMachineId(SystemProfile::AppleIIPlus));
    target->memory().slotBus().plug(4, std::make_unique<SnesMaxCard>(4));
    target->debugger().setWatchpoint(0x2345, Debugger::Read);
    target->debugger().setWatchpoint(0xE000, Debugger::Write); target->syncDebugHook();
    int detached = 0, published = 0;
    SessionMachineHooks hooks;
    hooks.detach = [&](const StateAccess& s) { ++detached; assert(s.memory().slotBus().peripheral(4)); };
    hooks.publish = [&](const StateAccess& s, SystemProfile p) {
        ++published; assert(p == SystemProfile::AppleIIePAL); assert(s.memory().slotBus().peripheral(7));
    };
    requireLoad(*target, session, hooks);
    assert(detached == 1 && published == 1);
    assert(target->memory().hasReadWatch(0x2345) && target->memory().hasWriteWatch(0xE000));
    assert(target->memory().ramWritable(0xE000) == source->memory().ramWritable(0xE000));
    assert(target->machineId() == source->machineId());
    assert(target->cpu().getProgramCounter() == 0x2345);
    assert(target->memory().memRead(0x2345) == 0xA6);
    assert(!target->memory().slotBus().peripheral(4));
    assert(dynamic_cast<MockingboardCard*>(target->memory().slotBus().peripheral(2)));
    assert(target->memory().slotBus().getActiveExpansionSlot() == 5);
    assert(target->memory().slotBus().expansionRomRead(0xC800) == 0x60);
    assert(target->memory().videoStandard() == VideoStandard::PAL);
    assert(capture(*target).core == session.core);
    // Broken firmware/card/core payloads never detach the current machine.
    auto oldCard = target->memory().slotBus().peripheral(7);
    for (int broken = 0; broken < 4; ++broken) {
        auto bad = session;
        if (broken == 3) bad.slots[5].identity.pop_back();
        if (broken == 0) bad.slots[7].identity.pop_back();
        if (broken == 1) bad.core.resize(100);
        if (broken == 2) bad.machineId = 0x12345678;
        std::string e; assert(!reconstructSession(*target, bad, e, hooks)); assert(!e.empty());
        assert(target->memory().slotBus().peripheral(7) == oldCard);
        assert(capture(*target).core == session.core); assert(detached == 1);
    }
    // A session that puts an NMOS core under a soldered 65C02 (enhanced //e
    // PAL here) is refused, not built: the ROM would hit KIL opcodes.
    {
        source->cpu().setCpuMode(M6502::CpuMode::NMOS);
        const auto nmos = capture(*source);
        source->cpu().setCpuMode(M6502::CpuMode::CMOS);
        std::string e; assert(!reconstructSession(*target, nmos, e, hooks)); assert(!e.empty());
        assert(target->cpu().getCpuMode() == M6502::CpuMode::CMOS && detached == 1);
    }
    // A UI queue runs background loads on the owner and closes pending waits.
    const auto owner = std::this_thread::get_id();
    auto queue = std::make_shared<SessionLoadQueue>([&](const SessionArchive&, std::string&) {
        assert(std::this_thread::get_id() == owner); return true;
    });
    auto task = std::async(std::launch::async, [&] { std::string e; return queue->load(session, e); });
    while (task.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready) queue->process();
    assert(task.get());
    // Stopping the AI server joins its worker from the owner thread: a load
    // that worker posted must fail, not wait for a frame that never comes,
    // and one posted during the stop must fail at once. The queue stays
    // open afterwards.
    {
        auto waiting = std::async(std::launch::async, [&] { std::string e; return queue->load(session, e); });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        queue->suspendRemote(true);
        assert(!waiting.get());
        auto late = std::async(std::launch::async, [&] { std::string e; return queue->load(session, e); });
        assert(!late.get());
        queue->suspendRemote(false);
        auto again = std::async(std::launch::async, [&] { std::string e; return queue->load(session, e); });
        while (again.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready) queue->process();
        assert(again.get());
    }
    // The owner's own load is behind the same exception barrier as process().
    {
        SessionLoadQueue throwing([](const SessionArchive&, std::string&) -> bool {
            throw std::runtime_error("out of memory");
        });
        std::string e;
        assert(!throwing.load(session, e) && e == "out of memory");
    }
    // A drive swap after a session load (`--session-load s --mount s6d1:x`)
    // goes through the same queue: posted from another thread, run on the
    // owner, in order. A queue given no mounter refuses one.
    {
        std::thread::id ranOn;
        SessionLoadQueue swaps([](const SessionArchive&, std::string&) { return true; },
            [&ranOn](int slot, int drive, const std::string& path, std::string&) {
                ranOn = std::this_thread::get_id();
                return slot == 6 && drive == 0 && path == "new.dsk";
            });
        auto posted = std::async(std::launch::async, [&] { std::string e; return swaps.mount(6, 0, "new.dsk", e); });
        while (posted.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready) swaps.process();
        assert(posted.get() && ranOn == owner);
        std::string e;
        assert(!queue->mount(6, 0, "new.dsk", e) && !e.empty());
    }
    auto blocked = std::async(std::launch::async, [&] { std::string e; return queue->load(session, e); });
    queue->close(); assert(!blocked.get());
}
