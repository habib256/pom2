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

// A profile switch, step by step (TODO G5-6).
//
// `system_profile_smoke` replayed five of the fourteen steps by hand because
// it could not reach MainWindow::applyProfile. The machine half now lives in
// pom2::switchProfile, driven here with the window's hooks replaced by
// recorders and a composer that plugs a Disk II. Per switch — //e → //c,
// //c → //c PAL (NTSC → PAL), //c PAL → //e — it checks the steps that can
// lose something: the hook ORDER, the media snapshot around the rebuild, the
// rewind clear, the ROM, paging mode and CPU, the video standard and pacing,
// the snapshot machine id, the persisted key, a running machine afterwards.
// Then the CPU override policy, and a refused switch (a flush that fails)
// that must leave everything as it was.

#include "TestTempPath.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "Memory.h"
#include "ProfileSwitch.h"
#include "ProgramLoad.h"
#include "ResourcePaths.h"
#include "RewindBuffer.h"
#include "Settings.h"
#include "SlotBus.h"
#include "StorageCoordinator.h"
#include "SystemProfile.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {

int failures = 0;
void expect(bool ok, const std::string& what)
{
    if (!ok) { std::printf("FAIL: %s\n", what.c_str()); ++failures; }
    else       std::printf("  ok: %s\n", what.c_str());
}

struct Recorder {
    std::vector<std::string> calls;
    bool refuseFlush = false;
    bool plugSawIIe  = false;

    pom2::ProfileSwitchHooks hooks()
    {
        pom2::ProfileSwitchHooks h;
        h.flushMedia = [this](std::string& err) {
            calls.push_back("flush");
            if (refuseFlush) { err = "disk full (test)"; return false; }
            return true;
        };
        h.afterFlush  = [this] { calls.push_back("afterFlush"); };
        h.beginLocked = [this](pom2::StateAccess& st) {
            calls.push_back("beginLocked");
            // What the window's rebuild coordinator does: empty the bus.
            for (int s = 1; s < SlotBus::kSlotCount; ++s)
                (void)st.memory().slotBus().unplug(s);
        };
        h.plugSlots = [this](pom2::StateAccess& st, bool iieMode) {
            calls.push_back("plugSlots");
            plugSawIIe = iieMode;
            st.memory().slotBus().plug(6, std::make_unique<DiskIICard>(6));
        };
        h.afterPlug     = [this] { calls.push_back("afterPlug"); };
        h.publishLocked = [this](pom2::StateAccess&) { calls.push_back("publish"); };
        return h;
    }
};

DiskIICard* diskAt6(EmulationController& c)
{
    auto st = c.lockState();
    return dynamic_cast<DiskIICard*>(st.memory().slotBus().peripheral(6));
}

std::string joined(const std::vector<std::string>& v)
{
    std::string out;
    for (const auto& s : v) out += (out.empty() ? "" : ",") + s;
    return out;
}

void checkSwitch(EmulationController& c, pom2::StorageCoordinator& storage,
                 pom2::Settings& settings, pom2::SystemProfile to,
                 const std::string& mounted)
{
    const auto& cfg = pom2::profileConfig(to);
    std::printf("-> %s\n", std::string(cfg.displayName).c_str());

    // Something in the rewind ring, so the clear is observable.
    c.rewind().setEnabled(true);
    {
        // Captured, checked and paused under ONE lock. The worker is running:
        // it takes its CPU slices, the IWM tick and its own capture under
        // separate locks, so this capture can land between its last slice
        // and its capture, at the same cycle. Its capture then drops this
        // frame as "not older" (dropAbandonedFuture empties the ring) and
        // pushes its own — and `empty()`, read here after the unlock, raced
        // that: the nightly ASan leg, slow enough to land in it, failed on
        // 44e97d5a (issue #18).
        auto st = c.lockState();
        c.rewind().capture(st.cpu(), st.memory());
        expect(!c.rewind().empty(), "the rewind ring holds a frame before the switch");
        // Paused recording keeps its frames but takes no new ones. Left on,
        // the worker the switch restarts could capture a fresh frame before
        // the check below — it did, under a loaded full ctest run.
        c.rewind().setEnabled(false);
    }

    Recorder rec;
    const auto r = pom2::switchProfile(c, storage, settings, to, true, rec.hooks());
    expect(r.applied, "the switch is applied");
    expect(joined(rec.calls) ==
           "flush,afterFlush,beginLocked,plugSlots,afterPlug,publish",
           "hooks run in order (" + joined(rec.calls) + ")");
    expect(c.rewind().empty(), "the rewind ring is cleared");
    expect(r.romLoaded && r.romPath == pom2::findFirstResource(cfg.romProbeOrder),
           "the profile's own main ROM is loaded (" + r.romPath + ")");
    expect(!r.charRomPath.empty(), "a character ROM is loaded");
    {
        auto st = c.lockState();
        expect(st.memory().isIIE() == cfg.iieMode, "the paging mode follows the profile");
        const auto want = pom2::resolveCpuModeSetting(settings, cfg.defaultCpu);
        expect(st.cpu().getCpuMode() == want, "the CPU is the resolved one");
        expect((want == M6502::CpuMode::CMOS) == r.cpuIsCmos, "…and reported so");
    }
    expect(rec.plugSawIIe == cfg.iieMode, "the composer is told the paging mode");
    expect(c.getVideoStandard() == cfg.videoStandard, "the video standard follows");
    expect(c.getBaseCyclesPerFrame() == cfg.defaultCyclesPerFrame, "the pacing follows");
    expect(c.machineId() == pom2::snapshotMachineId(to), "the snapshot identity follows");
    expect(settings.getString("system_profile") == std::string(cfg.key),
           "system_profile is persisted");
    expect(c.getMode() == EmulationController::Mode::Running, "the machine runs afterwards");
    auto* d = diskAt6(c);
    expect(d && d->isDiskLoaded(0) && d->getDiskPath(0) == mounted,
           "the mounted disk survives the slot rebuild");
}

}  // namespace

int main()
{
    namespace fs = std::filesystem;
    {
        const fs::path home = pom2test::tempDir() / "pom2_profile_switch_home";
        std::error_code rec;
        fs::remove_all(home, rec);
        fs::create_directories(home, rec);
        // POM2_CONFIG_DIR comes before HOME: exported, it names the developer's own settings.
        unsetenv("POM2_CONFIG_DIR");
        setenv("HOME", home.string().c_str(), 1);
        setenv("XDG_DATA_HOME", home.string().c_str(), 1);
        setenv("XDG_CONFIG_HOME", home.string().c_str(), 1);
    }
    const std::string master = pom2::findResource("disks_5.4/dsk/dos33_master.dsk");
    const fs::path disk = pom2test::tempDir() / "pom2_profile_switch.dsk";
    std::error_code ec;
    fs::copy_file(master, disk, fs::copy_options::overwrite_existing, ec);
    if (master.empty() || ec) {
        std::printf("FAIL: cannot stage the DOS 3.3 master (%s)\n", master.c_str());
        return 1;
    }

    EmulationController controller;
    pom2::StorageCoordinator storage;
    pom2::Settings settings;
    settings.setReadOnly(true);        // setters work, save() writes nothing

    // Start on a //e with a disk in slot 6.
    {
        Recorder rec;
        const auto r = pom2::switchProfile(controller, storage, settings,
                                           pom2::SystemProfile::AppleIIe, true, rec.hooks());
        expect(r.applied, "bootstrap: //e");
    }
    {
        auto* d = diskAt6(controller);
        auto st = controller.lockState();
        expect(d && d->insertDisk(0, disk.string()), "bootstrap: a disk in slot 6");
    }

    settings.setInt("ramworks_banks", 4);
    checkSwitch(controller, storage, settings, pom2::SystemProfile::AppleIIc, disk.string());
    checkSwitch(controller, storage, settings, pom2::SystemProfile::AppleIIcPAL, disk.string());
    expect(controller.getVideoStandard() == VideoStandard::PAL, "NTSC → PAL really is PAL");
    {
        auto st = controller.lockState();
        expect(st.memory().ramWorksBanks() == 1, "a //c ignores the saved //e RamWorks size");
    }
    checkSwitch(controller, storage, settings, pom2::SystemProfile::AppleIIe, disk.string());
    {
        auto st = controller.lockState();
        expect(st.memory().ramWorksBanks() == 4, "a //e takes the saved RamWorks size");
    }

    // The CPU override: honoured where the machine shipped NMOS, not on a
    // soldered 65C02.
    settings.setString("cpu_mode_override", "nmos");
    expect(pom2::resolveCpuModeSetting(settings, M6502::CpuMode::CMOS) == M6502::CpuMode::CMOS,
           "an nmos override is refused on a 65C02 machine");
    expect(pom2::resolveCpuModeSetting(settings, M6502::CpuMode::NMOS) == M6502::CpuMode::NMOS,
           "…and honoured on an NMOS one");
    checkSwitch(controller, storage, settings, pom2::SystemProfile::AppleIIeUnenhanced, disk.string());
    // Auto and explicit NMOS select the same CPU here. Switching the menu
    // preference must keep the rewind history until the actual CPU changes.
    {
        auto st = controller.lockState();
        controller.rewind().setEnabled(true);
        controller.rewind().capture(st.cpu(), st.memory());
        controller.rewind().setEnabled(false);
        expect(!controller.rewind().empty(), "CPU menu starts with rewind history");
    }
    settings.setString("cpu_mode_override", "auto");
    pom2::applyCpuModeSetting(controller, settings, M6502::CpuMode::NMOS);
    {
        auto st = controller.lockState();
        expect(st.cpu().getCpuMode() == M6502::CpuMode::NMOS && !controller.rewind().empty(),
               "an equivalent CPU choice preserves rewind history");
    }
    settings.setString("cpu_mode_override", "65c02");
    expect(pom2::resolveCpuModeSetting(settings, M6502::CpuMode::NMOS) == M6502::CpuMode::CMOS,
           "a 65c02 override is honoured anywhere");
    pom2::applyCpuModeSetting(controller, settings, M6502::CpuMode::NMOS);
    {
        auto st = controller.lockState();
        expect(st.cpu().getCpuMode() == M6502::CpuMode::CMOS && controller.rewind().empty(),
               "switching to CMOS invalidates the NMOS rewind frames");
    }
    // A card whose firmware build was chosen by the CPU (the CFFA) asks for a
    // slot rebuild when the CPU kind changes live, and only then — it used to
    // keep its 65C02 build on a 6502 (bug hunt 2026-12-22, round 3).
    {
        struct CpuFirmwareCard final : SlotPeripheral {
            std::string_view name() const override { return "cpu-firmware"; }
            bool firmwareDependsOnCpu() const override { return true; }
        };
        std::unique_ptr<SlotPeripheral> previous;
        {
            auto st = controller.lockState();
            previous = st.memory().slotBus().unplug(2);
            st.memory().slotBus().plug(2, std::make_unique<CpuFirmwareCard>());
        }
        settings.setString("cpu_mode_override", "auto");
        expect(pom2::applyCpuModeSetting(controller, settings, M6502::CpuMode::NMOS),
               "a live 65C02 -> 6502 change with a CPU-dependent firmware asks for a rebuild");
        expect(!pom2::applyCpuModeSetting(controller, settings, M6502::CpuMode::NMOS),
               "no change of CPU, no rebuild");
        auto st = controller.lockState();
        (void)st.memory().slotBus().unplug(2);
        if (previous) st.memory().slotBus().plug(2, std::move(previous));
    }
    settings.setString("cpu_mode_override", "auto");

    // Every machine, not just the //e -> //c transition, must resolve its
    // own ROM, CPU, timing, paging and snapshot identity after a switch.
    for (auto profile : pom2::allProfiles())
        checkSwitch(controller, storage, settings, profile, disk.string());

    // Leaving a loaded session's machine: its disk stays with it, and the key
    // that names the user's startup disk is not touched by it.
    {
        std::printf("-> out of a session\n");
        settings.setString("disk_path_slot6", disk.string());
        {
            auto* d = diskAt6(controller);
            auto st = controller.lockState();
            expect(d && d->ejectDisk(0), "the session's drive is empty");
        }
        Recorder rec;
        auto hooks = rec.hooks();
        hooks.sessionMachine = true;
        const auto r = pom2::switchProfile(controller, storage, settings, pom2::SystemProfile::AppleIIe, true, hooks);
        expect(r.applied, "the switch is applied");
        expect(settings.getString("disk_path_slot6") == disk.string(), "the user's startup disk is still named");
        auto* d = diskAt6(controller);
        auto st = controller.lockState();
        expect(d && d->insertDisk(0, disk.string()), "put back for what follows");
    }

    // A refused switch changes nothing.
    {
        std::printf("-> refused\n");
        const auto before = settings.getString("system_profile");
        const auto standard = controller.getVideoStandard();
        const auto id = controller.machineId();
        Recorder rec;
        rec.refuseFlush = true;
        const auto r = pom2::switchProfile(controller, storage, settings,
                                           pom2::SystemProfile::AppleIIcPAL, true, rec.hooks());
        expect(!r.applied && r.error == "disk full (test)", "a failed flush refuses the switch");
        expect(joined(rec.calls) == "flush", "…before any other step (" + joined(rec.calls) + ")");
        expect(settings.getString("system_profile") == before, "…the persisted profile is unchanged");
        expect(controller.getVideoStandard() == standard && controller.machineId() == id,
               "…the machine is unchanged");
        expect(controller.getMode() == EmulationController::Mode::Running,
               "…and a machine that was running runs again");
        auto* d = diskAt6(controller);
        expect(d && d->isDiskLoaded(0), "…with its disk still in");
    }

    // Nothing restarts the worker mid-switch. The AI's `/program/load`
    // (storeProgramImage, startProgramAt, MachineHold::resume) and the CLI's
    // `--run` used to set the mode Running between two of the switch's lock
    // scopes: the CPU ran on a half-built machine, and step 11's reset threw
    // the started program away. Driven from inside a hook, where the other
    // thread's request would land.
    {
        std::printf("-> requests during the rebuild\n");
        Recorder rec;
        auto hooks = rec.hooks();
        const auto afterPlug = hooks.afterPlug;
        bool gated = false, runHeld = false, stepHeld = false, holdAskedRun = false;
        bool storeRefused = false, startRefused = false, pointRefused = false;
        hooks.afterPlug = [&] {
            afterPlug();
            gated = controller.machineRebuilding();
            controller.setMode(EmulationController::Mode::Running);
            runHeld = controller.getMode() == EmulationController::Mode::Stopped;
            // Refused, and SAID: the CLI's --step reported steps never taken.
            stepHeld = !controller.requestStep(5) &&
                       controller.getMode() == EmulationController::Mode::Stopped;
            pom2::ProgramImage image;
            image.address = 0x0300;
            image.bytes   = { 0x60 };
            std::string err;
            storeRefused = !pom2::storeProgramImage(controller, image, err) &&
                           err == pom2::kRebuildingRefusal;
            startRefused = !pom2::startProgramAt(controller, 0x0300);
            pointRefused = !pom2::pointProgramAt(controller, 0x0300);
            // A hold engaged and resumed meanwhile: its restart is deferred.
            // The hold reports the run it asked for, which a reply must say,
            // although the mode read now still says stopped.
            pom2::MachineHold hold(controller);
            hold.settle(true);
            holdAskedRun = hold.resume();
            runHeld = runHeld && controller.getMode() == EmulationController::Mode::Stopped;
        };
        const auto r = pom2::switchProfile(controller, storage, settings,
                                           pom2::SystemProfile::AppleIIe, true, hooks);
        expect(r.applied, "the switch with requests landing mid-way is applied");
        expect(gated, "the rebuild gate is up during the switch");
        expect(runHeld, "a run request mid-switch does not restart the worker");
        expect(stepHeld, "a step request mid-switch is refused, and says so");
        expect(holdAskedRun, "a hold resumed mid-switch reports the run it asked for");
        expect(storeRefused, "a program store mid-switch is refused, with the reason");
        expect(startRefused && pointRefused, "a program start mid-switch is refused");
        expect(!controller.machineRebuilding() &&
               controller.getMode() == EmulationController::Mode::Running,
               "the gate is down after the switch, which runs the machine");
    }
    // A refused switch on a STOPPED machine honours a run asked for while the
    // gate was up: the old machine is intact, and the hold that resumed it
    // must not be left parked.
    {
        controller.stop();
        Recorder rec;
        rec.refuseFlush = true;
        auto hooks = rec.hooks();
        const auto flush = hooks.flushMedia;
        hooks.flushMedia = [&](std::string& err) {
            controller.setMode(EmulationController::Mode::Running);
            return flush(err);
        };
        const auto r = pom2::switchProfile(controller, storage, settings,
                                           pom2::SystemProfile::AppleIIcPAL, true, hooks);
        expect(!r.applied && !controller.machineRebuilding(),
               "a refused switch lowers the gate");
        expect(controller.getMode() == EmulationController::Mode::Running,
               "…and runs the machine a deferred request asked to run");
    }
    // A Library Boot pressed mid-switch (bootFromSlot, from the UI thread
    // while the AI server's switch runs): it stored Running directly, and the
    // CPU ran on the half-built machine until step 11's reset. Now its run
    // is deferred to the rebuild like setMode's: the worker stays parked
    // inside the switch, and the switch's end runs the machine.
    {
        std::printf("-> a slot boot during the rebuild\n");
        Recorder rec;
        auto hooks = rec.hooks();
        const auto afterPlug = hooks.afterPlug;
        bool bootHeld = false;
        hooks.afterPlug = [&] {
            afterPlug();
            (void)controller.bootFromSlot(6);
            bootHeld = controller.getMode() == EmulationController::Mode::Stopped;
        };
        const auto r = pom2::switchProfile(controller, storage, settings,
                                           pom2::SystemProfile::AppleIIe, true, hooks);
        expect(r.applied, "the switch with a slot boot mid-way is applied");
        expect(bootHeld, "a slot boot mid-switch leaves the worker parked");
        expect(controller.getMode() == EmulationController::Mode::Running,
               "…and the switch's end runs the machine");
    }
    // …and on a STOPPED machine whose switch is refused, the boot's run is
    // deferred, not lost: the old machine is intact and runs.
    {
        controller.stop();
        Recorder rec;
        rec.refuseFlush = true;
        auto hooks = rec.hooks();
        const auto flush = hooks.flushMedia;
        bool bootHeld = false;
        hooks.flushMedia = [&](std::string& err) {
            (void)controller.bootFromSlot(6);
            bootHeld = controller.getMode() == EmulationController::Mode::Stopped;
            return flush(err);
        };
        const auto r = pom2::switchProfile(controller, storage, settings,
                                           pom2::SystemProfile::AppleIIcPAL, true, hooks);
        expect(!r.applied && bootHeld, "a slot boot during a refused switch waits for it");
        expect(controller.getMode() == EmulationController::Mode::Running,
               "…and the boot's run is honoured on the intact machine");
    }
    // A start asked for once the gate is up is REFUSED, not deferred: the
    // check and the store are one step (trySetRunning), so startProgramAt
    // cannot report "started" for a run the rebuild then resets away.
    {
        pom2::MachineRebuildGate gate(controller);
        expect(!controller.trySetRunning(), "a run asked for during a rebuild is refused");
        expect(!gate.lower(), "…and not recorded as a deferred run");
    }
    // A run deferred between the gate going up and the rebuild's own stop
    // (a hold resuming just then) survives that stop: the owner's stop
    // decides nothing about the end, and a refused rebuild of a parked
    // machine used to leave it parked although the hold had asked for a run.
    // Another thread's Stop still cancels it.
    {
        controller.stop();
        {
            pom2::MachineRebuildGate gate(controller);
            controller.setMode(EmulationController::Mode::Running);
            controller.stopForRebuild();
            expect(gate.lower(), "the rebuild's own stop keeps a run deferred before it");
        }
        {
            pom2::MachineRebuildGate gate(controller);
            controller.setMode(EmulationController::Mode::Running);
            controller.stopForRebuild();
            controller.setMode(EmulationController::Mode::Stopped);
            expect(!gate.lower(), "…and a later Stop request still cancels it");
        }
        controller.start();
    }
    // A MachineHold engaged DURING the switch (an AI /program/load landing
    // mid-way): the switch's own start() ran the worker under it, and the
    // sequence's store then landed on a running machine. Now the worker
    // stays parked until the hold lets go, which gives the run back.
    {
        std::printf("-> a hold engaged during the rebuild\n");
        pom2::MachineHold hold(controller);
        Recorder rec;
        auto hooks = rec.hooks();
        const auto afterPlug = hooks.afterPlug;
        hooks.afterPlug = [&] { afterPlug(); hold.engage(); };
        const auto r = pom2::switchProfile(controller, storage, settings,
                                           pom2::SystemProfile::AppleIIe, true, hooks);
        expect(r.applied && !controller.machineRebuilding(), "the switch is applied");
        expect(controller.getMode() == EmulationController::Mode::Stopped,
               "…and leaves the worker parked for the hold engaged mid-way");
        pom2::ProgramImage image;
        image.address = 0x0300;
        image.bytes   = { 0x60 };
        std::string err;
        expect(pom2::storeProgramImage(controller, image, err),
               "the held sequence's store lands after the switch (" + err + ")");
        hold.resume();
        expect(controller.getMode() == EmulationController::Mode::Running,
               "the hold, let go, gives back the run the switch owed it");
    }
    // A hold engaged BEFORE the switch, whose sequence decides to end
    // stopped (`--stop`, a session saved stopped): it ends stopped.
    {
        pom2::MachineHold hold(controller);
        hold.engage();
        Recorder rec;
        const auto r = pom2::switchProfile(controller, storage, settings,
                                           pom2::SystemProfile::AppleIIe, true, rec.hooks());
        expect(r.applied && controller.getMode() == EmulationController::Mode::Stopped,
               "a hold engaged before the switch keeps the worker parked through it");
        hold.settle(false);
        hold.resume();
        expect(controller.getMode() == EmulationController::Mode::Stopped,
               "…and a sequence that settles stopped ends stopped");
        controller.start();
    }

    // Two sequences holding the machine at once (an AI /program/load while
    // a CLI sequence runs): the first to let go must not restart the CPU
    // under the other. It did until 2026-12-03 — resume() ran the machine
    // whenever ITS hold had found it running, whatever else was engaged.
    {
        std::printf("-> two overlapping holds\n");
        expect(controller.getMode() == EmulationController::Mode::Running,
               "the machine runs before the two holds");
        pom2::MachineHold first(controller);
        first.engage();                      // found Running, parked it
        pom2::MachineHold second(controller);
        second.engage();                     // found Stopped
        expect(!first.resume(), "the first hold let go starts nothing…");
        expect(controller.getMode() == EmulationController::Mode::Stopped,
               "…the worker stays parked for the hold still engaged");
        expect(second.resume(), "the last hold gets the run the first one owed");
        expect(controller.getMode() == EmulationController::Mode::Running,
               "…and the machine runs again");
    }

    // ...and an explicit "end stopped" wins whichever hold is let go last:
    // one sequence settles stopped and is let go first; the other found the
    // machine RUNNING and decides nothing — the machine ends stopped. (It
    // ended stopped only when the settling hold was released last.)
    {
        // `second` is engaged FIRST: it is the one that finds the machine
        // running, so it is the one that would run it again when let go
        // last. `first` settles stopped and is let go before it.
        pom2::MachineHold second(controller);
        second.engage();                     // found Running
        pom2::MachineHold first(controller);
        first.engage();                      // found Stopped
        first.settle(false);
        (void)first.resume();
        (void)second.resume();
        expect(controller.getMode() == EmulationController::Mode::Stopped,
               "an explicit stop outranks the run, whichever hold is last");
        controller.start();
    }

    // A switch that must not persist (a kiosk session).
    {
        Recorder rec;
        const auto before = settings.getString("system_profile");
        (void)pom2::switchProfile(controller, storage, settings,
                                  pom2::SystemProfile::AppleIIPlus, false, rec.hooks());
        expect(settings.getString("system_profile") == before,
               "persist=false leaves system_profile alone");
        auto st = controller.lockState();
        // setIIEMode(false) drops the backing; pinned so a //e's saved size
        // never rides along into a ][+ session's rewind frames.
        expect(st.memory().ramWorksBanks() == 1,
               "a ][+ does not keep the //e's RamWorks banks");
    }

    // A broken per-user ROM override must not advertise the new machine
    // while continuing to execute the outgoing ROM with a new card map.
    controller.stop();
    controller.setMode(EmulationController::Mode::Stopped);
    {
        // EVERY name the //c+ probes, not just the first: the probe order is
        // a list of fallbacks and a bad first candidate is skipped (below).
        std::vector<fs::path> overrides;
        for (const auto& cand :
             pom2::profileConfig(pom2::SystemProfile::AppleIIcPlus).romProbeOrder) {
            overrides.push_back(pom2::userDataDir() / cand);
            fs::create_directories(overrides.back().parent_path());
            std::ofstream badRom(overrides.back(), std::ios::binary);
            badRom.put(0);
        }
        const auto before = settings.getString("system_profile");
        const auto id = controller.machineId();
        const auto standard = controller.getVideoStandard();
        controller.memory().memWrite(0x0300, 0x77);
        const auto pc = controller.cpu().getProgramCounter();
        const auto romByte = controller.memory().memRead(0xF800);
        Recorder rec;
        const auto r = pom2::switchProfile(controller, storage, settings,
            pom2::SystemProfile::AppleIIcPlus, true, rec.hooks());
        controller.stop();
        expect(!r.applied && !r.error.empty(), "an unreadable ROM refuses the profile switch");
        expect(rec.calls.empty(), "ROM validation precedes teardown and frontend profile commit");
        expect(settings.getString("system_profile") == before && controller.machineId() == id &&
               controller.getVideoStandard() == standard, "a refused ROM preserves the profile");
        expect(controller.getMode() == EmulationController::Mode::Stopped &&
               controller.cpu().getProgramCounter() == pc &&
               controller.memory().peekMainRam(0x0300) == 0x77 &&
               controller.memory().memRead(0xF800) == romByte,
               "a refused ROM preserves the paused machine, RAM, PC and firmware");
        for (const auto& o : overrides) fs::remove(o);
    }
    // The probe order is a list of FALLBACKS: the first candidate that
    // loads, not the first that exists. A bad apple2c-32Kv0.rom used to
    // refuse the //c while a valid dump sat behind it (bug hunt 2026-11-18
    // round 2).
    {
        const auto& order = pom2::profileConfig(pom2::SystemProfile::AppleIIc).romProbeOrder;
        const auto overrideRom = pom2::userDataDir() / order.front();
        fs::create_directories(overrideRom.parent_path());
        { std::ofstream badRom(overrideRom, std::ios::binary); badRom.put(0); }
        std::error_code eq;
        expect(fs::equivalent(pom2::findFirstResource(order), overrideRom, eq),
               "the bad override is the first //c candidate that exists");
        const std::string next = pom2::findFirstResourceThat(order,
            [](const std::string& path) {
                Memory::AppleIIRomImage image;
                std::string error;
                return Memory::prepareAppleIIRom(path.c_str(), image, error);
            });
        Recorder rec;
        const auto r = pom2::switchProfile(controller, storage, settings,
            pom2::SystemProfile::AppleIIc, true, rec.hooks());
        controller.stop();
        if (next.empty()) {
            std::printf("  (no second //c dump in this tree: fallback skipped)\n");
            expect(!r.applied, "no loadable //c candidate refuses the switch");
        } else {
            expect(r.applied && r.romLoaded && r.romPath == next &&
                   !fs::equivalent(r.romPath, overrideRom, eq),
                   "an unloadable first candidate falls back to the next that loads (" +
                   r.romPath + ")");
        }
        fs::remove(overrideRom);
    }
    // A profile switch can spend time flushing media. The validated ROM
    // must remain the one installed, even if its file disappears meanwhile.
    {
        const auto source = pom2::findResource("roms/apple2cp.rom");
        const auto overrideRom = pom2::userDataDir() / "roms" / "apple2cp.rom";
        fs::copy_file(source, overrideRom, fs::copy_options::overwrite_existing);
        Recorder rec;
        auto hooks = rec.hooks();
        const auto afterFlush = hooks.afterFlush;
        hooks.afterFlush = [&] { afterFlush(); fs::remove(overrideRom); };
        const auto r = pom2::switchProfile(controller, storage, settings,
            pom2::SystemProfile::AppleIIcPlus, true, hooks);
        controller.stop();
        expect(r.applied && r.romLoaded && controller.memory().isIIcPlus(),
               "the validated ROM survives file removal during the switch");
    }
    {
        auto* d = diskAt6(controller);
        auto st = controller.lockState();
        if (d) d->ejectDisk(0);
    }
    fs::remove(disk, ec);
    if (failures) { std::printf("profile_switch: %d failure(s)\n", failures); return 1; }
    std::printf("profile_switch OK\n");
    return 0;
}
