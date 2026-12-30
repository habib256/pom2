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

#include "DiskIICard.h"
#include "IIcMouse.h"
#include "LeChatMauveCard.h"
#include "MachineSnapshot.h"
#include "MediaWritePolicy.h"
#include "Mockingboard.h"
#include "MouseCard.h"
#include "MouseCardAppleWin.h"
#include "HostClock.h"
#include "InputEvent.h"
#include "NoSlotClock.h"
#include "PhasorCard.h"
#include "PassportMidiCard.h"
#include "ProDOSHardDiskCard.h"
#include "SessionIIc.h"
#include "SessionSnapshot.h"
#include <fstream>
#include "SessionIO.h"
#include "SmartPort35Unit.h"
#include "SmartPortCard.h"
#include "SnapshotIO.h"
#include "Utf8Path.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <iterator>
#include <utility>

namespace pom2 {

bool Core::Impl::canSnapshot() const
{
    // The SSI263 of a Sound II rides in its card's registers (playback
    // cursor included); its event queue is drained by each audio pull.
    // The //c+'s IWM, MIG and Sony mechanisms ride in the machine snapshot;
    // its 3.5" media travel beside it (captureSessionSonyMedia).
    // A hard disk rides as its blocks that differ from a base image
    // (setHardDiskStateBase); unit 1 and the //c's rear port do not.
    const bool hardDiskReady = !hardDisk ||
        (hardDiskTracked() && !static_cast<ProDOSHardDiskCard*>(hardDisk)->backing(1).isLoaded());
    return hardDiskReady && !ezColor && !cassette.hasLoadedTape() &&
           !cassette.hasRecordedTape() && !cassette.isRecordingArmed();
}

namespace {
// Version 3 appends the No-Slot Clock, the socket accelerator, the //c+'s
// 3.5" media, a hard disk's changed blocks and the Phasors' registers;
// version 4 the fractional bus tick each slot card carries under an
// accelerator (SlotPeripheral::busClockFraction) and the Passport MIDI card. Versions 2 and 3 still
// load, keeping the live fractions as they always did.
constexpr uint8_t kSdkStateMagic[] = {'P', '2', 'S', 'D', 'K', 4};
constexpr std::size_t kSdkMagicPrefix = sizeof(kSdkStateMagic) - 1;
constexpr size_t kMaxSdkStateBytes = 40u << 20;
}

bool Core::supportsState() const
{
    return impl_->canSnapshot();
}

bool Core::saveState(std::vector<std::uint8_t>& out)
{
    auto& state = *impl_;
    if (!state.canSnapshot()) {
        state.error = "SDK snapshots do not cover this peripheral configuration";
        return false;
    }
    std::vector<uint8_t> machine, speaker, keyboard, video, disk, diskIdentity, diskTiming, smartPort, rgb, mb, mouse;
    SnapshotWriter writer(machine);
    captureMachineState(writer, state.cpu, state.memory);
    if (!writer.finish()) {
        state.error = "Cannot capture machine snapshot";
        return false;
    }
    // The copy of the sector a write is in the middle of, so a disk restored
    // there keeps it (SessionSnapshot.h): a section of the machine snapshot,
    // which a POM2 older than it skips — the state format stays version 4.
    appendDiskIIPreWriteSection(state.memory, machine);
    // Where a rate change left each SSI263's phoneme: the same, a section an
    // older POM2 skips.
    appendSpeechPacingSection(state.memory, machine);
    // The DiskCopy format byte each //c+ 3.5" medium declares, which its raw
    // block record drops (SessionIIc.h): the same optional section.
    if (state.plus) appendSessionSonyFormats(state.memory, machine);
    state.speaker.appendSdkState(speaker);
    state.memory.appendSdkKeyboard(keyboard);
    state.memory.appendSdkVideoState(video);
    if (state.diskII) {
        state.diskII->appendSessionIdentity(diskIdentity);
        state.diskII->appendSdkTiming(diskTiming);
        // The SDK state keeps the Disk II record as it always was: both
        // copies of a writable surface (a netplay peer may be older).
        if (!state.diskII->appendSessionState(disk, state.error, /*compactSurfaces=*/false)) return false;
    }
    if (state.smartPort) {
        smartPort.push_back(static_cast<uint8_t>(state.smartPort->getSlot()));
        std::vector<uint8_t> unit;
        for (size_t i = 0; i < 2; ++i) {
            unit.clear();
            const auto& image = static_cast<const SmartPort35Unit*>(state.smartPort->unit(i))->image();
            if (!image.appendSessionMedia(unit, state.error)) return false;
            sessionio::blob(smartPort, unit);
        }
        unit.clear();
        state.smartPort->appendSnapshotState(unit);
        // The runtime tail ends with each unit's medium identity, a hash of
        // its PATH: here the private copy, which sits in another directory
        // on every machine. A load rewrites it from the media it rebuilds
        // (below), so the state carries zeros: two netplay peers, or two runs
        // of the same session, then serialize the same bytes.
        constexpr auto identitySize = 8 * SmartPortCard::kMaxUnits;
        if (unit.size() >= identitySize)
            std::fill(unit.end() - identitySize, unit.end(), uint8_t{0});
        sessionio::blob(smartPort, unit);
    }
    if (state.rgbCard) {
        rgb.push_back(static_cast<uint8_t>(state.rgbCard->getSlot()));
        rgb.push_back(static_cast<uint8_t>(state.rgbCard->variant()));
        state.rgbCard->appendSnapshotState(rgb);
    }
    for (const auto* card : state.mockingboards) {
        mb.push_back(static_cast<uint8_t>(card->getSlot()));
        std::vector<uint8_t> payload;
        card->appendSnapshotState(payload);
        sessionio::blob(mb, payload);
        payload.clear();
        card->appendSdkAudio(payload);
        sessionio::blob(mb, payload);
    }
    if (state.mouseMcu || state.mouseHle || state.mouseIic) {
        mouse.insert(mouse.end(), {static_cast<uint8_t>(state.mouseMcu ? 1 : state.mouseHle ? 2 : 3),
            static_cast<uint8_t>(state.mouseSlot), state.mouseRawX, state.mouseRawY,
            static_cast<uint8_t>(state.mousePushOut)});
        byteio::putU32(mouse, static_cast<uint32_t>(state.mousePushHoleX));
        byteio::putU32(mouse, static_cast<uint32_t>(state.mousePushHoleY));
        byteio::putU32(mouse, static_cast<uint32_t>(state.mousePushWaits));
        const std::vector<uint8_t> rom(state.mouseRomIdentity.begin(), state.mouseRomIdentity.end());
        sessionio::blob(mouse, rom);
        std::vector<uint8_t> cardState, input;
        if (state.mouseMcu) {
            state.mouseMcu->appendSnapshotState(cardState);
            state.mouseMcu->appendSdkInput(input);
        } else if (state.mouseHle) {
            state.mouseHle->appendSnapshotState(cardState);
            state.mouseHle->appendSdkInput(input);
        } else {
            input.push_back(static_cast<uint8_t>(state.mouseIic->sdkHostButton()));
        }
        sessionio::blob(mouse, cardState);
        sessionio::blob(mouse, input);
    }
    std::vector<uint8_t> clock;
    if (state.noSlotClock) {
        byteio::putU64(clock, static_cast<uint64_t>(state.clockStartEpoch));
        state.noSlotClock->appendSnapshotState(clock);
        // After the chip's record, whose loader passes over what follows it: a
        // build without it reads the state all the same, in its own zone.
        byteio::putU64(clock, static_cast<uint64_t>(state.clockUtcOffset));
    }
    std::vector<uint8_t> sony;
    if (state.plus) {
        SessionArchive::Slot record;
        size_t mediaBytes = 0;
        if (!captureSessionSonyMedia(state.memory, record, mediaBytes, state.error)) return false;
        sessionio::blob(sony, record.identity);
        sessionio::blob(sony, record.state);
    }
    std::vector<uint8_t> hdv;
    if (auto* backing = state.hardDiskTracked()) {
        auto* card = static_cast<ProDOSHardDiskCard*>(state.hardDisk);
        hdv.push_back(static_cast<uint8_t>(card->getSlot()));
        sessionio::blob(hdv, std::vector<uint8_t>(state.hardDiskBaseDigest.begin(), state.hardDiskBaseDigest.end()));
        const auto& changed = backing->changedBlocks();
        byteio::putU32(hdv, static_cast<uint32_t>(backing->blockCount()));
        byteio::putU32(hdv, static_cast<uint32_t>(std::count(changed.begin(), changed.end(), 1)));
        uint8_t block[512];
        for (uint32_t b = 0; b < changed.size(); ++b) {
            if (!changed[b]) continue;
            backing->readBlock(b, block);
            byteio::putU32(hdv, b);
            hdv.insert(hdv.end(), block, block + 512);
        }
        std::vector<uint8_t> registers;
        card->appendSnapshotState(registers);
        sessionio::blob(hdv, registers);
    }
    std::vector<uint8_t> phasor;
    for (const auto* card : state.phasors) {
        phasor.push_back(static_cast<uint8_t>(card->getSlot()));
        std::vector<uint8_t> registers;
        card->appendSnapshotState(registers);
        sessionio::blob(phasor, registers);
    }
    std::vector<uint8_t> accel;
    if (state.acceleratorModel != Accelerator::None) {
        accel.push_back(static_cast<uint8_t>(state.acceleratorModel));
        if (state.acceleratorModel == Accelerator::ZipChip) state.zipChip.appendSnapshotState(accel);
        else state.fastChip.appendSnapshotState(accel);
    }
    out.assign(std::begin(kSdkStateMagic), std::end(kSdkStateMagic));
    out.push_back(static_cast<uint8_t>(state.machine));
    byteio::putU32(out, state.audioSampleRate);
    const auto paddles = state.memory.sdkPaddleState();
    out.insert(out.end(), paddles.begin(), paddles.end());
    std::vector<uint8_t> busFractions;
    for (int slot = 0; slot < SlotBus::kSlotCount; ++slot) {
        const SlotPeripheral* card = state.memory.slotBus().peripheral(slot);
        const double fraction = card ? card->busClockFraction() : 0.0;
        uint64_t bits;
        std::memcpy(&bits, &fraction, sizeof(bits));
        byteio::putU64(busFractions, bits);
    }
    std::vector<uint8_t> midi;
    if (state.passportMidi) {
        midi.push_back(static_cast<uint8_t>(state.passportMidiSlot));
        state.passportMidi->appendSnapshotState(midi);
    }
    for (const auto* blob : {&machine, &speaker, &keyboard, &video, &diskIdentity,
                             &disk, &diskTiming, &smartPort, &rgb, &mb, &mouse, &clock, &accel, &sony, &hdv, &phasor,
                             &busFractions, &midi})
        sessionio::blob(out, *blob);
    state.error.clear();
    return true;
}

bool Core::loadState(const void* data, std::size_t size, std::string_view diskBacking,
                     std::string_view smartPortBacking, const std::function<bool()>& beforeRestore)
{
    StateBackings backings;
    backings.disk[0] = diskBacking;
    backings.smartPort = smartPortBacking;
    return loadState(data, size, backings, beforeRestore);
}

bool Core::loadState(const void* data, std::size_t size, const StateBackings& backings,
                     const std::function<bool()>& beforeRestore)
{
    const std::string_view smartPortBacking = backings.smartPort;
    auto& state = *impl_;
    const auto fail = [&](std::string error) {
        state.error = std::move(error);
        return false;
    };
    if (!data || size < sizeof(kSdkStateMagic) || size > kMaxSdkStateBytes ||
        std::memcmp(data, kSdkStateMagic, kSdkMagicPrefix) != 0)
        return fail("Invalid SDK snapshot header");
    const uint8_t version = static_cast<const uint8_t*>(data)[kSdkMagicPrefix];
    if (version < 2 || version > 4) return fail("Unsupported SDK snapshot version");
    if (!state.canSnapshot())
        return fail("SDK snapshots do not cover this peripheral configuration");

    sessionio::Reader reader(static_cast<const uint8_t*>(data), size);
    reader.pos = sizeof(kSdkStateMagic);
    // Two names for one machine still load each other's states, one way:
    // - The 1977 ][ is the ][+'s board: a state its host saved as
    //   AppleIIPlus, before Machine::AppleII existed (the libretro core's ][),
    //   loads into an AppleII.
    // - A named machine without the //c's wiring (the ][, ][+, //e, //e
    //   Enhanced) is a Custom with its CPU and memory fixed (resolve()), so a
    //   state saved as Custom loads into it: libretro-v1.3.1 built a Custom
    //   whenever its Processor option was set, to the machine's own CPU too.
    // Neither lets another machine through: the machine section below still
    // refuses another CPU, another memory or another firmware. The //c and
    // //c+ plug hardware a Custom does not have, and take no Custom state.
    const uint8_t savedMachine = reader.u8();
    const bool customOfThisMachine = savedMachine == static_cast<uint8_t>(Machine::Custom) &&
        (state.machine == Machine::AppleII || state.machine == Machine::AppleIIPlus ||
         state.machine == Machine::AppleIIe || state.machine == Machine::AppleIIeEnhanced);
    const bool sameBoard = savedMachine == static_cast<uint8_t>(state.machine) || customOfThisMachine ||
        (state.machine == Machine::AppleII && savedMachine == static_cast<uint8_t>(Machine::AppleIIPlus));
    if (!sameBoard || reader.u32() != state.audioSampleRate)
        return fail("SDK snapshot machine or sample rate differs");
    if (!reader.need(6)) return fail("Invalid SDK game-port state");
    const auto* paddles = reader.data + reader.pos;
    reader.pos += 6;
    std::vector<uint8_t> machine, speaker, keyboard, video, diskIdentity, disk, diskTiming, smartPort, rgb, mb, mouse,
                         clock, accel, sony, hdv, phasor, busFractions, midi;
    // The machine section carries every RamWorks bank: 128 of them, 80 KiB
    // each with its language card, on top of the base 2 MiB budget.
    constexpr size_t kMaxMachineBytes = (2u << 20) + 128u * 0x14000u;
    if (!reader.blob(machine, kMaxMachineBytes) || !reader.blob(speaker, 256u << 10) ||
        !reader.blob(keyboard, 8u << 10) || !reader.blob(video, 4u << 20) ||
        !reader.blob(diskIdentity, 4096) ||
        !reader.blob(disk, 36u << 20) || !reader.blob(diskTiming, 64) ||
        !reader.blob(smartPort, 36u << 20) ||
        !reader.blob(rgb, 64) || !reader.blob(mb, 5u << 20) ||
        !reader.blob(mouse, 16u << 10) ||
        (version >= 3 && (!reader.blob(clock, 4096) || !reader.blob(accel, 4096) ||
                          !reader.blob(sony, 40u << 20) || !reader.blob(hdv, 36u << 20) ||
                          !reader.blob(phasor, 64u << 10))) ||
        (version >= 4 && (!reader.blob(busFractions, 8 * SlotBus::kSlotCount) ||
                          busFractions.size() != 8 * SlotBus::kSlotCount ||
                          !reader.blob(midi, 64u << 10))) ||
        !reader.done())
        return fail("Invalid SDK snapshot section lengths");
    if (!state.speaker.loadSdkState(speaker.data(), speaker.size(), false) ||
        !state.memory.loadSdkKeyboard(keyboard.data(), keyboard.size(), false) ||
        !state.memory.loadSdkPaddles(paddles, 6, false) ||
        !state.memory.loadSdkVideoState(video.data(), video.size(), false))
        return fail("Invalid SDK speaker, keyboard or video state");
    if (bool(state.diskII) != !disk.empty() || bool(state.smartPort) != !smartPort.empty() ||
        bool(state.rgbCard) != !rgb.empty())
        return fail("SDK snapshot slot topology differs");
    if (!state.diskII && (!backings.disk[0].empty() || !backings.disk[1].empty() ||
                          !diskIdentity.empty() || !diskTiming.empty()))
        return fail("SDK snapshot contains unexpected Disk II data");
    if (!state.smartPort && !state.plus && !smartPortBacking.empty())
        return fail("SDK snapshot contains unexpected SmartPort backing");

    std::array<std::vector<uint8_t>, 8> preWrite;
    int preWriteVersion = 2;
    {
        std::string why;
        if (!readDiskIIPreWriteSection(machine, preWrite, why, &preWriteVersion)) return fail(why);
    }
    for (int slot = 1; slot <= 7; ++slot)
        if (!preWrite[std::size_t(slot)].empty() && (!state.diskII || state.diskII->getSlot() != slot))
            return fail("SDK snapshot contains unexpected Disk II data");
    DiskIICard::SessionRestore prepared;
    if (state.diskII) {
        // The user's dumps byte for byte; POM2's own boot page may be an
        // earlier release's, and then the state's page comes back with it,
        // as a session's does (DiskIICard::sessionIdentityAccepts).
        if (!state.diskII->sessionIdentityAccepts(diskIdentity))
            return fail("SDK snapshot Disk II firmware differs");
        if (!state.diskII->loadSdkTiming(diskTiming.data(), diskTiming.size(), false))
            return fail("Invalid SDK Disk II timing state");
        // Prepare against a clean controller. The live drive can contain
        // pending writes from the future timeline we are about to abandon.
        DiskIICard validator(state.diskII->getSlot());
        validator.installSessionIdentity(diskIdentity);
        if (!validator.prepareSessionState(disk.data(), disk.size(), prepared, state.error,
                                           /*allowWoz=*/true, /*allowWritable=*/true,
                                           &preWrite[std::size_t(state.diskII->getSlot())],
                                           preWriteVersion))
            return false;
        for (int drive = 0; drive < 2; ++drive) {
            if (backings.disk[drive].empty()) continue;
            // The live drive holding the same copy, the same drive first: its
            // stamp and lineage carry over (DiskImage.h).
            const DiskImage* live = nullptr;
            for (int d : {drive, 1 - drive}) {
                const auto& current = state.diskII->driveImage(d);
                if (!live && current.isLoaded() && current.getPath() == backings.disk[drive]) live = &current;
            }
            if (!mediaWritableByDefault() ||
                !DiskIICard::bindSdkBacking(prepared, std::string(backings.disk[drive]), drive, live))
                return fail("Cannot bind restored Disk II medium to its working copy");
        }
    }
    std::unique_ptr<SmartPortCard> preparedSmartPort;
    std::vector<uint8_t> smartPortRuntime;
    if (state.smartPort) {
        sessionio::Reader units(smartPort.data(), smartPort.size());
        if (units.u8() != state.smartPort->getSlot())
            return fail("SDK snapshot SmartPort slot differs");
        preparedSmartPort = std::make_unique<SmartPortCard>(state.smartPort->getSlot());
        preparedSmartPort->setUnitCount(2);
        for (size_t i = 0; i < 2; ++i) {
            std::vector<uint8_t> payload;
            if (!units.blob(payload, (16u << 20) + 32)) return fail("Invalid SDK SmartPort disk length");
            auto unit = std::make_unique<SmartPort35Unit>();
            if (!unit->image().loadSessionMedia(payload.data(), payload.size(), state.error, true))
                return false;
            // The live unit's stamp, when it holds the same copy: the
            // baseline a restore keeps (DiskImage.h, bindSnapshotBacking).
            const pom2::Disk35Image* live = nullptr;
            if (i == 0 && state.smartPort->unit(0)) {
                const auto& current = static_cast<const SmartPort35Unit*>(state.smartPort->unit(0))->image();
                if (current.isLoaded() && current.path() == smartPortBacking) live = &current;
            }
            if (i == 0 && !smartPortBacking.empty() &&
                (!mediaWritableByDefault() ||
                 !unit->image().bindSnapshotBacking(std::string(smartPortBacking), live)))
                return fail("Cannot bind restored SmartPort medium to its working copy");
            preparedSmartPort->setUnit(i, std::move(unit));
        }
        if (!units.blob(smartPortRuntime, 96u << 10) || !units.done())
            return fail("Invalid SDK SmartPort controller length");
        // Each runtime tail holds the medium paths. These are the only
        // fields changed by reconstructing the paired, embedded media.
        constexpr auto identitySize = 8 * SmartPortCard::kMaxUnits;
        std::vector<uint8_t> canonical;
        preparedSmartPort->appendSnapshotState(canonical);
        if (smartPortRuntime.size() < canonical.size())
            return fail("Invalid SDK SmartPort controller state");
        std::copy(canonical.end() - identitySize, canonical.end(), smartPortRuntime.end() - identitySize);
        preparedSmartPort->loadSnapshotState(smartPortRuntime.data(), smartPortRuntime.size());
        canonical.clear();
        preparedSmartPort->appendSnapshotState(canonical);
        if (canonical != smartPortRuntime) return fail("Invalid SDK SmartPort controller state");
    }
    if (state.rgbCard) {
        std::vector<uint8_t> live;
        state.rgbCard->appendSnapshotState(live);
        if (rgb.size() != live.size() + 2 || rgb[0] != state.rgbCard->getSlot() ||
            rgb[1] != static_cast<uint8_t>(state.rgbCard->variant()) ||
            !std::equal(rgb.begin() + 2, rgb.begin() + 5, live.begin()))
            return fail("Invalid SDK RGB card state");
    }

    struct MockingboardState {
        std::vector<uint8_t> registers;
        std::vector<uint8_t> timeline;
    };
    std::vector<MockingboardState> boardStates(state.mockingboards.size());
    sessionio::Reader boardReader(mb.data(), mb.size());
    for (size_t i = 0; i < boardStates.size(); ++i) {
        auto& board = boardStates[i];
        auto* live = state.mockingboards[i];
        if (boardReader.u8() != live->getSlot() ||
            !boardReader.blob(board.registers, 1024) ||
            !boardReader.blob(board.timeline, 600u << 10) ||
            !live->loadSdkAudio(board.timeline.data(), board.timeline.size(), false))
            return fail("Invalid SDK Mockingboard state");
        MockingboardCard validator(live->getSlot(), live->getVariant());
        validator.loadSnapshotState(board.registers.data(), board.registers.size());
        std::vector<uint8_t> canonical;
        validator.appendSnapshotState(canonical);
        if (canonical != board.registers) return fail("Invalid SDK Mockingboard registers");
    }
    if (!boardReader.done()) return fail("SDK snapshot Mockingboard topology differs");
    std::array<std::vector<uint8_t>, 8> speechPacing;
    {
        std::string why;
        if (!readSpeechPacingSection(machine, state.memory, speechPacing, why)) return fail(why);
    }

    const uint8_t mouseModel = state.mouseMcu ? 1 : state.mouseHle ? 2 : state.mouseIic ? 3 : 0;
    if (bool(mouseModel) != !mouse.empty()) return fail("SDK snapshot mouse configuration differs");
    uint8_t rawX = 0, rawY = 0, pushActive = 0;
    int32_t pushX = 0, pushY = 0, pushWaits = 0;
    std::vector<uint8_t> mouseRegisters, mouseInput;
    if (mouseModel) {
        sessionio::Reader mouseReader(mouse.data(), mouse.size());
        if (mouseReader.u8() != mouseModel || mouseReader.u8() != state.mouseSlot)
            return fail("SDK snapshot mouse model or slot differs");
        rawX = mouseReader.u8(); rawY = mouseReader.u8(); pushActive = mouseReader.u8();
        pushX = static_cast<int32_t>(mouseReader.u32()); pushY = static_cast<int32_t>(mouseReader.u32());
        pushWaits = static_cast<int32_t>(mouseReader.u32());
        std::vector<uint8_t> rom;
        if (pushActive > 1 || pushWaits < 0 || pushWaits > 30 || !mouseReader.blob(rom, 128) ||
            std::string(rom.begin(), rom.end()) != state.mouseRomIdentity ||
            !mouseReader.blob(mouseRegisters, 8192) || !mouseReader.blob(mouseInput, 128) || !mouseReader.done())
            return fail("Invalid SDK mouse state");
        std::vector<uint8_t> canonical;
        if (state.mouseMcu) {
            MouseCard validator(state.mouseSlot);
            validator.loadSnapshotState(mouseRegisters.data(), mouseRegisters.size());
            validator.appendSnapshotState(canonical);
            if (!state.mouseMcu->loadSdkInput(mouseInput.data(), mouseInput.size(), false))
                return fail("Invalid SDK Mouse Card input");
        } else if (state.mouseHle) {
            MouseCardAppleWin validator(state.mouseSlot);
            validator.loadSnapshotState(mouseRegisters.data(), mouseRegisters.size());
            validator.appendSnapshotState(canonical);
            if (!state.mouseHle->loadSdkInput(mouseInput.data(), mouseInput.size(), false))
                return fail("Invalid SDK AppleWin Mouse Card input");
        } else if (mouseInput.size() != 1 || mouseInput[0] > 1) {
            return fail("Invalid SDK //c mouse input");
        }
        if (canonical != mouseRegisters) return fail("Invalid SDK mouse registers");
    }

    if (bool(state.noSlotClock) != !clock.empty())
        return fail("SDK snapshot No-Slot Clock configuration differs");
    // The clock's start date is the machine's, like its RAM: a state saved
    // in another session brings its own (a frontend that restarts the core
    // resumes from yesterday's state).
    int64_t clockStart = -1, clockOffset = 0;
    if (state.noSlotClock) {
        // Its start date (8 bytes) before anything is read: a hostile state
        // with a shorter section read past it (bug hunt 2026-11-25).
        if (clock.size() < 8) return fail("Invalid SDK No-Slot Clock state");
        byteio::Reader clockReader(clock.data(), clock.size());
        clockStart = static_cast<int64_t>(clockReader.u64());
        if (clockStart < -1 || clockStart >= kClockStartEnd ||
            !state.noSlotClock->loadSnapshotState(clock.data() + 8, clock.size() - 8, /*commit=*/false))
            return fail("Invalid SDK No-Slot Clock state");
        // A state with no offset of its own (1.3.2): this host's, at ITS date.
        if (clockStart >= 0) clockOffset = utcOffsetSeconds(static_cast<std::time_t>(clockStart));
        // The offset follows the chip's record, whose size is its version's.
        const size_t chip = pom2::NoSlotClock::snapshotSize(clock.data() + 8, clock.size() - 8);
        if (clock.size() == 8 + chip + 8) {
            byteio::Reader tail(clock.data() + 8 + chip, 8);
            clockOffset = static_cast<int64_t>(tail.u64());
            if (clockOffset < -86400 || clockOffset > 86400)
                return fail("Invalid SDK No-Slot Clock state");
        }
    }

    if ((state.acceleratorModel == Accelerator::None) != accel.empty() ||
        (!accel.empty() && accel[0] != static_cast<uint8_t>(state.acceleratorModel)))
        return fail("SDK snapshot accelerator differs");
    if (!accel.empty()) {
        const bool valid = state.acceleratorModel == Accelerator::ZipChip
            ? state.zipChip.validateSnapshotState(accel.data() + 1, accel.size() - 1)
            : state.fastChip.validateSnapshotState(accel.data() + 1, accel.size() - 1);
        if (!valid) return fail("Invalid SDK accelerator state");
    }

    if ((version >= 4 || state.passportMidi) &&
        (bool(state.passportMidi) != !midi.empty() ||
         (!midi.empty() && midi[0] != static_cast<uint8_t>(state.passportMidiSlot))))
        return fail("SDK snapshot MIDI card differs");
    if (bool(state.plus) != !sony.empty()) return fail("SDK snapshot //c+ drive configuration differs");
    SessionSonyMedia sonyMedia;
    if (state.plus) {
        SessionArchive::Slot record;
        record.kind = SessionArchive::Card::SonyMedia;
        sessionio::Reader sonyReader(sony.data(), sony.size());
        if (!sonyReader.blob(record.identity, 16) || !sonyReader.blob(record.state, 40u << 20) || !sonyReader.done())
            return fail("Invalid SDK //c+ drive state");
        size_t mediaBytes = 0;
        if (!prepareSessionSonyMedia(state.memory, record, sonyMedia, mediaBytes, state.error, /*allowWritable=*/true,
                                     /*replaceUnsaved=*/true))
            return false;
        if (!readSessionSonyFormats(machine, sonyMedia, state.error)) return false;
        if (!smartPortBacking.empty() &&
            (!sonyMedia[0] || !mediaWritableByDefault() ||
             !sonyMedia[0]->bindSnapshotBacking(std::string(smartPortBacking),
                                                pom2::liveSonyImage(state.memory, std::string(smartPortBacking)))))
            return fail("Cannot bind restored 3.5\" medium to its working copy");
    }

    // The hard disk: the state's blocks, and the base's for every block the
    // live disk changed that the state did not. Read here, before the commit.
    auto* trackedDisk = state.hardDiskTracked();
    if (bool(trackedDisk) != !hdv.empty()) return fail("SDK snapshot hard disk configuration differs");
    std::vector<std::pair<uint32_t, std::array<uint8_t, 512>>> diskBlocks;
    std::vector<uint8_t> diskRegisters, diskChanged;
    if (trackedDisk) {
        auto* card = static_cast<ProDOSHardDiskCard*>(state.hardDisk);
        sessionio::Reader hr(hdv.data(), hdv.size());
        std::vector<uint8_t> digest;
        if (hr.u8() != card->getSlot() || !hr.blob(digest, 128) ||
            std::string(digest.begin(), digest.end()) != state.hardDiskBaseDigest ||
            hr.u32() != trackedDisk->blockCount())
            return fail("SDK snapshot hard disk differs");
        const uint32_t count = hr.u32();
        if (count > trackedDisk->blockCount()) return fail("Invalid SDK hard disk state");
        diskChanged.assign(trackedDisk->blockCount(), 0);
        for (uint32_t i = 0; i < count; ++i) {
            std::pair<uint32_t, std::array<uint8_t, 512>> entry;
            entry.first = hr.u32();
            if (entry.first >= diskChanged.size() || diskChanged[entry.first] || !hr.need(512))
                return fail("Invalid SDK hard disk block");
            std::memcpy(entry.second.data(), hr.data + hr.pos, 512);
            hr.pos += 512;
            diskChanged[entry.first] = 1;
            diskBlocks.push_back(entry);
        }
        if (!hr.blob(diskRegisters, 64) || !hr.done()) return fail("Invalid SDK hard disk state");
        const auto& live = trackedDisk->changedBlocks();
        std::ifstream base(pom2::fsPath(state.hardDiskBasePath), std::ios::binary);
        for (uint32_t b = 0; b < live.size(); ++b) {
            if (!live[b] || diskChanged[b]) continue;
            std::pair<uint32_t, std::array<uint8_t, 512>> entry{b, {}};
            base.seekg(static_cast<std::streamoff>(trackedDisk->imageDataOffset() + std::size_t(b) * 512));
            if (!base.read(reinterpret_cast<char*>(entry.second.data()), 512))
                return fail("Cannot read the hard disk's base image");
            diskBlocks.push_back(entry);
        }
    }

    std::vector<std::vector<uint8_t>> phasorStates(state.phasors.size());
    {
        sessionio::Reader pr(phasor.data(), phasor.size());
        for (size_t i = 0; i < state.phasors.size(); ++i) {
            const auto* live = state.phasors[i];
            if (pr.u8() != live->getSlot() || !pr.blob(phasorStates[i], 16u << 10))
                return fail("SDK snapshot Phasor topology differs");
            PhasorCard validator(live->getSlot());
            validator.loadSnapshotState(phasorStates[i].data(), phasorStates[i].size());
            std::vector<uint8_t> canonical;
            validator.appendSnapshotState(canonical);
            if (canonical != phasorStates[i]) return fail("Invalid SDK Phasor registers");
        }
        if (!pr.done()) return fail("SDK snapshot Phasor topology differs");
    }

    SnapshotReader machineReader(machine.data(), machine.size());
    std::string section;
    uint32_t sectionSize = 0;
    if (!machineReader.nextSection(section, sectionSize) || section != "ENV")
        return fail("SDK snapshot must name its firmware");
    SnapshotReader machinePayload(machine.data(), machine.size());
    const auto restored = restoreMachineState(machinePayload, state.cpu, state.memory,
                                              /*transactional=*/true, /*logSuccess=*/false,
                                              beforeRestore);
    if (!restored.ok) return fail(restored.error);
    if (state.plus) applySessionSonyMedia(state.memory, sonyMedia);
    for (size_t i = 0; i < state.phasors.size(); ++i)
        state.phasors[i]->loadSnapshotState(phasorStates[i].data(), phasorStates[i].size());
    if (trackedDisk) {
        for (const auto& [block, bytes] : diskBlocks) trackedDisk->restoreBlock(block, bytes.data());
        trackedDisk->setChangedBlocks(std::move(diskChanged));
        static_cast<ProDOSHardDiskCard*>(state.hardDisk)->loadSnapshotState(diskRegisters.data(), diskRegisters.size());
    }
    if (state.diskII) {
        state.diskII->installSessionIdentity(diskIdentity);
        state.diskII->applySessionState(std::move(prepared));
        state.diskII->loadSdkTiming(diskTiming.data(), diskTiming.size(), true);
    }
    if (preparedSmartPort) {
        // The outgoing unit 0 holds the copy the restored one now binds: its
        // unsaved writes belong to the abandoned timeline, and its
        // destructor would commit them under the restored disk (bug hunt
        // 2026-11-25). Unit 1, or another copy, keeps its writes.
        if (!smartPortBacking.empty() && state.smartPort->unit(0)) {
            auto& outgoing = static_cast<SmartPort35Unit*>(state.smartPort->unit(0))->image();
            if (outgoing.isLoaded() && outgoing.path() == smartPortBacking) outgoing.discardDirty();
        }
        for (size_t i = 0; i < 2; ++i)
            state.smartPort->setUnit(i, preparedSmartPort->setUnit(i, nullptr));
        state.smartPort->loadSnapshotState(smartPortRuntime.data(), smartPortRuntime.size());
    }
    if (!accel.empty()) {
        const uint64_t restoredNow = state.memory.getCycleCounter();
        if (state.acceleratorModel == Accelerator::ZipChip) {
            state.zipChip.loadSnapshotState(accel.data() + 1, accel.size() - 1);
            state.zipChip.boundRestoredDeadline(restoredNow);
        } else {
            state.fastChip.loadSnapshotState(accel.data() + 1, accel.size() - 1);
            state.fastChip.boundRestoredDeadline(restoredNow);
        }
        // Tell the devices the restored speed NOW, before their own saved
        // state goes back over it. Deferred to the next slice, applySpeed
        // re-based the speaker's stamp clock at that cycle, which the
        // original timeline never did: the same state and inputs then gave
        // another state, and a netplay rollback or a joining client fell out
        // of step on every accelerated machine (the //c Plus at 4 MHz).
        state.appliedSpeed = -1.0;
        state.applySpeed(std::max(1e-3, state.memory.cpuSpeedMultiplier()));
    }
    if (state.rgbCard) state.rgbCard->loadSnapshotState(rgb.data() + 2, rgb.size() - 2);
    for (size_t i = 0; i < boardStates.size(); ++i) {
        const auto& board = boardStates[i];
        auto* card = state.mockingboards[i];
        card->loadSnapshotState(board.registers.data(), board.registers.size());
        card->loadSdkAudio(board.timeline.data(), board.timeline.size(), true);
    }
    applySpeechPacing(state.memory, speechPacing);
    if (state.noSlotClock) {
        state.clockStartEpoch = clockStart;
        state.clockUtcOffset = clockOffset;
        state.noSlotClock->loadSnapshotState(clock.data() + 8, clock.size() - 8, true);
    }
    state.memory.loadSdkKeyboard(keyboard.data(), keyboard.size(), true);
    state.memory.loadSdkPaddles(paddles, 6, true);
    state.memory.loadSdkVideoState(video.data(), video.size(), true);
    state.speaker.loadSdkState(speaker.data(), speaker.size(), true);
    state.display.invalidateTextFrameCache();
    state.mouseRawX = rawX;
    state.mouseRawY = rawY;
    state.mousePushOut = pushActive != 0;
    state.mousePushHoleX = pushX;
    state.mousePushHoleY = pushY;
    state.mousePushWaits = pushWaits;
    if (state.mouseMcu) {
        state.mouseMcu->loadSnapshotState(mouseRegisters.data(), mouseRegisters.size());
        state.mouseMcu->loadSdkInput(mouseInput.data(), mouseInput.size(), true);
    } else if (state.mouseHle) {
        state.mouseHle->loadSnapshotState(mouseRegisters.data(), mouseRegisters.size());
        state.mouseHle->loadSdkInput(mouseInput.data(), mouseInput.size(), true);
    } else if (state.mouseIic) {
        state.mouseIic->restoreSdkInput(rawX, rawY, mouseInput[0] != 0);
    }
    if (state.passportMidi && !midi.empty()) {
        state.passportMidi->loadSnapshotState(midi.data() + 1, midi.size() - 1);
        std::vector<MidiOutByte> dropped;   // sent on the timeline that was left
        state.passportMidi->drainMidiOut(dropped);
    }
    // Last, over whatever the cards' own restores and the speed reset left.
    if (!busFractions.empty()) {
        byteio::Reader fractions(busFractions.data(), busFractions.size());
        for (int slot = 0; slot < SlotBus::kSlotCount; ++slot) {
            const uint64_t bits = fractions.u64();
            double fraction;
            std::memcpy(&fraction, &bits, sizeof(fraction));
            if (SlotPeripheral* card = state.memory.slotBus().peripheral(slot))
                card->setBusClockFraction(fraction);
        }
    }
    state.error.clear();
    return true;
}

}  // namespace pom2
