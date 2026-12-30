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

#include "ProfileSwitch.h"
#include "CharRomCatalog.h"

#include "EmulationController.h"
#include "Logger.h"
#include "Memory.h"
#include "ResourcePaths.h"
#include "RewindBuffer.h"
#include "Settings.h"
#include "StorageCoordinator.h"
#include "SystemProfile.h"

#include <mutex>

namespace pom2 {

M6502::CpuMode resolveCpuModeSetting(const Settings& settings,
                                     M6502::CpuMode profileDefault)
{
    const std::string override = settings.getString("cpu_mode_override", "auto");
    // A 65C02 is a strict superset of the NMOS 6502, so forcing CMOS is
    // always physically plausible (it was a real socket-upgrade on II/II+).
    if (override == "65c02") return M6502::CpuMode::CMOS;
    // Forcing NMOS only makes sense on a machine that actually shipped an
    // NMOS 6502. The //c, //c+, enhanced //e and the PAL variants have a
    // 65C02 SOLDERED in, and their ROMs use 65C02-only opcodes (LDA (zp) =
    // $B2) that DECODE AS KIL on an NMOS core: a sticky `nmos` override set
    // once on a II+ froze the //c when the user switched to it.
    if (override == "nmos" && profileDefault == M6502::CpuMode::NMOS)
        return M6502::CpuMode::NMOS;
    return profileDefault;
}

bool applyCpuModeSetting(EmulationController& controller, const Settings& settings,
                         M6502::CpuMode profileDefault)
{
    const auto mode = resolveCpuModeSetting(settings, profileDefault);
    auto st = controller.lockState();
    if (st.cpu().getCpuMode() == mode) return false;
    // A recording holds the old processor and no such event.
    controller.endInputJournalLocked("the CPU was changed by hand");
    st.cpu().setCpuMode(mode);
    controller.rewind().clear();  // saved frames belong to the previous CPU
    // The CFFA's firmware build was chosen by the CPU kind at plug time
    // (step 6b of a profile switch exists for the same reason): a live
    // 65C02 → 6502 change left its 65C02 build — INC A, BRA, STZ on its boot
    // path — on an NMOS core (bug hunt 2026-12-22, round 3).
    for (int s = 0; s < SlotBus::kSlotCount; ++s)
        if (const SlotPeripheral* card = st.memory().slotBus().peripheral(s))
            if (card->firmwareDependsOnCpu()) return true;
    return false;
}

void applyProfileRamWorks(Memory& memory, const Settings& settings, SystemProfile profile)
{
    const auto& cfg = profileConfig(profile);
    if (!cfg.iieMode) return;
    // The //c family has one on-board bank. Memory also enforces a single
    // bank while a Premium SoftCard occupies the //e auxiliary slot.
    const int banks = cfg.noPhysicalSlots ? 1 : settings.getInt("ramworks_banks", 1);
    memory.setRamWorksBanks(static_cast<uint32_t>(banks > 0 ? banks : 1));
}

ProfileSwitchResult switchProfile(EmulationController& controller,
                                  StorageCoordinator& storage,
                                  Settings& settings,
                                  SystemProfile p,
                                  bool persist,
                                  const ProfileSwitchHooks& hooks)
{
    ProfileSwitchResult result;
    const auto& cfg = profileConfig(p);
    log().debug("Profile", std::string("Switching to ") + std::string(cfg.displayName));

    // A failed load leaves Memory's outgoing firmware intact. Validate the
    // candidate before afterFlush commits the frontend profile or tears down
    // its cards; otherwise "NO ROM" still executes the old ROM with a new
    // CPU, slot map and snapshot identity. Use the real loader's size/read
    // checks on an isolated memory so this cannot mutate the running machine.
    const bool pickLowerHalf = profileUsesLowerRomHalf(p);
    // The probe order is a list of fallbacks: take the first candidate that
    // LOADS, not the first that exists. A bad `apple2c-32Kv0.rom` used to
    // refuse the //c while `apple2c-16K.rom` sat valid behind it (bug hunt
    // 2026-11-18 round 2). No lock is held here — this is file I/O.
    Memory::AppleIIRomImage romImage;
    std::string romError;      // why the LAST candidate tried was refused
    bool anyCandidate = false;
    const std::string newRomPath = findFirstResourceThat(cfg.romProbeOrder,
        [&](const std::string& path) {
            anyCandidate = true;
            Memory probe;
            probe.setIIEMode(cfg.iieMode);
            std::string error;
            if (Memory::prepareAppleIIRom(path.c_str(), romImage, error) &&
                probe.loadAppleIIRom(romImage, pickLowerHalf))
                return true;
            romError = path + ": " + (error.empty() ? probe.getLastError() : error);
            log().warn("Profile", "Skipping ROM " + romError);
            return false;
        });
    if (newRomPath.empty()) {
        result.error = !anyCandidate
            ? "No ROM found for " + std::string(cfg.displayName)
            : "Cannot load ROM for " + std::string(cfg.displayName) + ": " + romError;
        log().warn("Profile", result.error);
        return result;
    }

    // From here to the reset of step 11 nothing else may restart the worker:
    // the steps below take the lock one scope at a time, and an AI
    // `/program/load` or a CLI `--run` setting the mode Running between two
    // of them ran the CPU on a half-built machine (EmulationController.h,
    // beginMachineRebuild). Raised BEFORE stop(), so no resume slips in
    // between; lowered on every exit, an exception included.
    MachineRebuildGate gate(controller);

    // Stop the CPU worker FIRST, so the flush below sees a quiescent machine
    // and nothing it writes can be undone by a guest still running.
    const bool wasRunning = controller.getMode() == EmulationController::Mode::Running;
    controller.stopForRebuild();   // a run deferred since the gate rose is kept
    // A card that cannot save its disk refuses the switch: the rebuild below
    // destroys the cards, and with them the only copy of unsaved writes.
    if (hooks.flushMedia && !hooks.flushMedia(result.error)) {
        // The old machine is intact: a run asked for while the gate was up
        // (a MachineHold resuming) is honoured as well as the one stopped.
        const bool runAsked = gate.lower();
        if (wasRunning || runAsked) controller.start();
        return result;
    }
    // 0. The window commits the new profile here — step 7 reads it.
    if (hooks.afterFlush) hooks.afterFlush();

    // 1. The rewind ring describes the outgoing machine; restoring one of its
    //    frames onto the new ROM and slot map would be nonsense.
    //    Under the lock: the AI server is only detached at step 3, so a
    //    /disk or /snapshot/load can clear the same ring meanwhile.
    {
        const auto st = controller.lockState();
        controller.rewind().clear();
    }

    // 2. What is mounted now comes back after the cards are rebuilt.
    StorageCoordinator::RebuildSnapshot mediaSnapshot;
    {
        const auto st = controller.lockState();
        mediaSnapshot = storage.captureRebuildSnapshot(st.memory().slotBus());
    }
    // The SmartPort and Liron units come back from their keys (step 7), not
    // from the snapshot: a unit saving to a sibling since another program
    // changed its image must come back as that sibling.
    if (!hooks.sessionMachine) storage.persistDivertedBayPaths(settings, mediaSnapshot);

    // 3-4. Tear down under the lock, set the paging mode, cold-reset RAM.
    {
        auto st = controller.lockState();
        controller.endInputJournalLocked("the machine was switched to another model");
        if (hooks.beginLocked) hooks.beginLocked(st);
        st.memory().setIIEMode(cfg.iieMode);
        applyProfileRamWorks(st.memory(), settings, p);
        st.memory().clearRam();
        st.memory().resetSoftSwitches();
    }

    // 5-7 under ONE lock, so the AI server never sees a half-built machine.
    // This is the documented exception to "no file I/O under stateMutex"
    // (CLAUDE.md): the worker is stopped, and atomicity outranks latency.
    {
        auto st = controller.lockState();

        // 5. Main ROM.
        if (!newRomPath.empty() &&
            st.memory().loadAppleIIRom(romImage, pickLowerHalf)) {
            result.romPath   = newRomPath;
            result.romLoaded = true;
            result.romStatus = std::string(cfg.iieMode ? "IIe/IIc: " : "loaded: ") + newRomPath;
            // The generic ][ dump, and the ENHANCED //e firmware standing in
            // for the Unenhanced one (the only //e dump a browser bundle has):
            // SystemProfile.cpp promises that one is logged, and it was not.
            const bool genericII  = newRomPath.find("apple2.rom") != std::string::npos;
            const bool enhForUnenh = newRomPath.find("apple2e.rom") != std::string::npos &&
                std::string(cfg.romProbeOrder.front()).find("apple2e.rom") == std::string::npos;
            if ((genericII || enhForUnenh) &&
                cfg.romProbeOrder.front() != newRomPath) {
                log().warn("Profile",
                    std::string("Loaded generic fallback ") + newRomPath + " for " +
                    std::string(cfg.displayName) + " — profile-specific ROM (" +
                    cfg.romProbeOrder.front() +
                    ") not found; ROM identity may not match the selected machine");
            }
        } else {
            result.romStatus = std::string("NO ROM (") + cfg.romProbeOrder.front() +
                               " not found) — $D000-$FFFF stub only";
            log().warn("Profile", result.romStatus);
        }

        // 6. Character ROM: the user's pick wins over the profile's order.
        //    With neither, the built-in font: it kept the glyphs of the
        //    machine before (bug hunt 2026-12-12, round three).
        Memory& mem = st.memory();
        const ProfileCharRom chosen = hooks.charRomOverride ? hooks.charRomOverride() : ProfileCharRom{};
        result.charRomPath = chosen.path;
        if (chosen.bytes.empty() ||
            !mem.loadCharRom(chosen.bytes, chosen.path.c_str(), hooks.charRomBank)) {
            const ProfileCharRom set = loadProfileCharRom(p);
            result.charRomPath = set.path;
            if (set.bytes.empty() || !mem.loadCharRom(set.bytes, set.path.c_str(), 0)) {
                result.charRomPath.clear();
                mem.clearCharRom();
                log().warn("Profile", "no character ROM for " + std::string(cfg.displayName) +
                                      ": POM2's built-in font (Help, ROM Status)");
            } else if (set.rebuilt) {
                log().info("Profile", "the 1983 character set, rebuilt from " + set.path +
                                      " (the same less MouseText)");
            }
        }

        // 6b. CPU mode BEFORE the rebuild: the slot factory picks firmware
        //     builds (the CFFA's) by the CPU it is told about.
        st.cpu().setCpuMode(resolveCpuModeSetting(settings, cfg.defaultCpu));

        // 7. The cards.
        if (hooks.plugSlots) hooks.plugSlots(st, cfg.iieMode);
    }

    // 7a. Host endpoints are opened with the lock released.
    if (hooks.afterPlug) hooks.afterPlug();

    // 8. The live media go back over what the settings restored. Their
    //    reads, and the claims they take on their files, are this switch's
    //    documented exception; the claims of the media they replace are
    //    released after the lock (MediaFileLock.h).
    if (!hooks.sessionMachine) {
        // lockState() defers those releases past its own unlock.
        const auto st = controller.lockState();
        storage.restoreRebuildSnapshot(st.memory().slotBus(), mediaSnapshot);
    }

    // 9. For the caller's log.
    {
        auto st = controller.lockState();
        result.cpuIsCmos = st.cpu().getCpuMode() == M6502::CpuMode::CMOS;
    }

    // 10. Pacing and the video standard; the snapshot identity follows the
    //     machine so a snapshot of the old one is refused.
    controller.setCyclesPerFrame(cfg.defaultCyclesPerFrame);
    {
        std::lock_guard<pom2::StateMutex> lk(controller.stateMutex());
        // Under the lock: it writes Memory's VBL event cycle (read on the
        // CPU's hot path), the slot bus's card clock multiplier, every
        // card's clocks and the accelerators' stock clocks. The worker is
        // parked and the gate keeps it so, but the AI server reads the same
        // state under this lock meanwhile. setVideoStandard takes no lock
        // itself (the session restore calls it with the lock held too).
        controller.setVideoStandard(cfg.videoStandard);
        // The //c Plus's own accelerator, or the user's Zip Chip, or none —
        // decided by the ROM just loaded, before the reset that seats it.
        controller.installSocketAccelerator();
    }
    controller.setMachineId(snapshotMachineId(p));

    // 11. The CPU fetches its reset vector from the new ROM. Only then may
    //     anything else restart the machine — a PC set before this reset
    //     would be reset away. A switch always runs the new machine, so a
    //     run deferred meanwhile changes nothing and a Stop asked meanwhile
    //     is not kept; what does keep it parked is a MachineHold engaged
    //     before or during the switch (an AI /program/load, a session-load
    //     sequence): start() then leaves the worker parked and owes the run
    //     to the hold (EmulationController::holdMachine), so its store and
    //     jump land on a machine that executes nothing in between.
    controller.hardReset();
    (void)gate.lower();
    controller.start();

    // 12. Remembered for the next launch.
    if (persist) {
        settings.setString("system_profile", std::string(cfg.key));
        settings.save();
    }

    {
        auto st = controller.lockState();
        if (hooks.publishLocked) hooks.publishLocked(st);
    }
    result.applied = true;
    return result;
}

}  // namespace pom2
