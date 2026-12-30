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

// EmulationController_Reset — the three reset verbs (soft, hard, cold),
// moved out of EmulationController.cpp on 2026-11-27. Each has a Locked
// body, so a playback of recorded host input can apply a reset at the cycle
// it was made at from inside the CPU slice, which already holds the lock.
// Also the worker thread's start and revival (ensureWorkerThread), which a
// run after a boot shares with start() and every resume — here rather than in
// a file of its own because every link line that builds the controller
// already names this one.

#include "EmulationController.h"

#include "Logger.h"
#include "MachineRestartEpoch.h"
#include "ThreadGuard.h"
#include "ThreadPriority.h"

#include <mutex>
#include <thread>

bool EmulationController::workerThreadStarted()
{
    std::lock_guard<std::mutex> lk(workerThreadMtx_);
    return worker.joinable();
}

void EmulationController::ensureWorkerThread(bool spawnFirst)
{
#ifdef __EMSCRIPTEN__
    (void)spawnFirst;   // the browser's RAF drives tickFrame(); no thread
#else
    // A live worker (the common case, and the only one in which the worker
    // itself gets here) needs nothing — and must not take the lock below,
    // which the destructor holds while it joins.
    if (workerAlive_.load() || exitRequested.load()) return;
    std::lock_guard<std::mutex> lk(workerThreadMtx_);
    if (workerAlive_.load() || exitRequested.load()) return;
    // A worker that DIED — the exception barrier below caught a throw out of
    // workerLoop (a rewind capture's bad_alloc is the documented live case) —
    // is still `joinable()`. Treated as running, the next stop() — quit,
    // profile switch, Slot-Config Apply — spun on `workerParked_` FOR EVER on
    // the UI thread: the window wedged with no way out but killing the
    // process, which loses every unflushed disk write. Reap the corpse and
    // spawn a replacement. The barrier unwinds out of the chunk loop with
    // `stateMtx` released and the CPU at an instruction boundary, so the
    // machine state is coherent and the user's Play means Play. Until the
    // bug hunt of 2026-12-22 only start() did this, and no UI resume calls
    // start(): Play after a death stored Running for a thread that no longer
    // existed.
    if (worker.joinable()) {
        worker.join();   // it has returned: workerAlive_ is its last store
        pom2::log().warn("Emul",
            "CPU worker had died (see the barrier's error above) — restarting it");
    } else if (!spawnFirst) {
        return;   // never started (a headless test drives the CPU itself)
    }
    workerAlive_.store(true);
    // Guarded: an exception escaping workerLoop() would call std::terminate()
    // and take the process with it, silently. workerLoop() captures rewind
    // frames — multi-MB vector growth against a 256 MiB budget — so bad_alloc
    // is a live possibility, not a theoretical one. On the way out (clean or
    // not) publish a coherent state: Stopped and parked, so waitUntilParked()
    // returns at once instead of burning its 200-step poll on a dead thread.
    worker = std::thread([this] {
        // The audio is made on this thread: ask the OS to run it ahead of
        // ordinary work, as far as the user may (ThreadPriority.h).
        pom2::runGuarded("Emulation", [this] {
            pom2::log().debug("Emulation", "thread " + pom2::raiseCurrentThreadPriority());
            workerLoop();
        });
        if (audioDev) audioDev->setSuspended(true);   // a dead worker: silence, as setMode
        mode.store(Mode::Stopped);
        workerParked_.store(true);
        // Published LAST: ensureWorkerThread reads it to tell a live worker
        // from a dead but still-joinable one, and must not reap a thread
        // whose exit bookkeeping has not landed yet.
        workerAlive_.store(false);
        wakeCv.notify_all();
    });
#endif
}

void EmulationController::hardReset()
{
    std::lock_guard<pom2::StateMutex> lk(stateMtx);
    // A recording keeps it, at this cycle; a playback drives the machine
    // and a reset by hand ends it (EmulationController_Input.cpp).
    noteResetForInputJournalLocked(pom2::InputEvent::Kind::HardReset);
    hardResetLocked();
}

void EmulationController::hardResetLocked()
{
    pom2::noteMachineRestart();   // a held editor page lets go (MachineRestartEpoch.h)
    mem.setIicSmartPortArmed(false);   // reboot → //c sees its real $C500 firmware
    // Same policy as softReset ([D] MAME apple2e.cpp:1404-1476, apple2.cpp:325-331 @ mame0289):
    // II/II+ preserve LC + display switches; IIe-class wipes MMU/IOU/LC.
    // Pre-fix hardReset called resetSoftSwitches() unconditionally, which
    // forced TEXT+no NTSC on every F12 even on II/II+.
    mem.resetSoftSwitchesWarm();
    mem.slotBus().hardReset();
    if (spk)    spk->reset();
    if (iwmDev) iwmDev->reset();
    // The Disk II keeps a shadow of the IWM's mode register; it goes with
    // the chip's (cold boot clears it through onPowerCycle). Unconditional:
    // a card's shadow does not depend on this controller owning an IWM.
    mem.slotBus().iwmReset();
    if (hub)    hub->reset(/*powerCycle=*/false);
    if (tape)   tape->resetForTimeJump();   // RESET leaves the output's level: resetCpuSide()
    // A step-over / run-to-cursor transient is armed at an address in the
    // code that WAS running. After a reset (F12, and applyProfile step 11,
    // which is a profile switch) that address means nothing, but the
    // transient stays armed and fires the first time the PC happens past it
    // — minutes later, with no visible cause. Disarm it and re-sync, because
    // `armed()` counts the transient: dropping it may be what detaches the
    // hook and puts the CPU back on its fast loop.
    //
    // clearForTimeJump, not clearTransient: a reset is a jump in the timeline
    // for run-control state, and the LATCHED HIT is the piece that bit. It
    // survived every reset, so the next Run consumed it in runCpuSlice via
    // debugResume() — which grants a one-instruction amnesty at the POST-RESET
    // pc. A breakpoint on the reset/boot entry point (break there, then hit
    // Reset — the commonest move there is) was therefore skipped, and missed
    // outright when that instruction is only reached once. Same set of state
    // a rewind drops, and for the same reason (Debugger.h; bug hunt #9).
    if (debugger_) { debugger_->clearForTimeJump(); syncDebugHook(); markReplayBarrier(); }
    processor.hardReset();
    pom2::log().debug("Emul", "Hard reset");
}

void EmulationController::softReset()
{
    std::lock_guard<pom2::StateMutex> lk(stateMtx);
    // A recording keeps it, at this cycle; a playback drives the machine
    // and a reset by hand ends it (EmulationController_Input.cpp).
    noteResetForInputJournalLocked(pom2::InputEvent::Kind::SoftReset);
    softResetLocked();
}

void EmulationController::softResetLocked()
{
    pom2::noteMachineRestart();
    // Real Apple II Ctrl-Reset: the reset line is asserted briefly. The
    // 6502 latches PC from $FFFC, sets the I flag, and decrements SP by 3
    // (the reset sequence simulates a BRK push of PC + P without storing).
    // RAM, A/X/Y, and the zero page survive. Slot cards see their reset
    // line too — Disk II spins down, Le Chat Mauve FIFO returns to its
    // power-on default, etc. Soft-switch policy depends on the profile:
    // II/II+ machine_reset preserves LC + display ([D] MAME
    // `apple2.cpp:325-331` @ mame0289); IIe/IIc/IIc+ reset_w wipes the
    // MMU/IOU/LC list ([D] MAME `apple2e.cpp:1453-1508` @ mame0287;
    // `reset_w` is 1404-1476 @ mame0289). resetSoftSwitchesWarm() applies the
    // right one based on iieMode.
    mem.setIicSmartPortArmed(false);   // reboot → //c sees its real $C500 firmware
    mem.resetSoftSwitchesWarm();
    mem.slotBus().reset();
    // The //c+ MIG has its own IWM reset. The plain //c already
    // cleared its 5.25" mode in resetSoftSwitchesWarm().
    if (hub) hub->warmReset();
    // Parity with hardReset() / coldBoot() / bootFromSlot(): a step-over or
    // run-to-cursor transient names an address in the code that was running,
    // and Ctrl-Reset restarts the machine from $FFFC. Leaving it armed made a
    // one-shot breakpoint fire minutes later with no visible cause — and
    // `armed()` counts the transient, so dropping it is also what lets
    // syncDebugHook put the CPU back on its undebugged loop. clearForTimeJump
    // drops the latched hit too — see hardReset().
    if (debugger_) { debugger_->clearForTimeJump(); syncDebugHook(); markReplayBarrier(); }
    processor.softReset();
    pom2::log().info("Emul", "Soft reset (Ctrl-Reset)");
}

void EmulationController::coldBoot()
{
    std::lock_guard<pom2::StateMutex> lk(stateMtx);
    // A recording keeps it, at this cycle; a playback drives the machine
    // and a reset by hand ends it (EmulationController_Input.cpp).
    noteResetForInputJournalLocked(pom2::InputEvent::Kind::ColdBoot);
    coldBootLocked();
}

void EmulationController::coldBootLocked()
{
    pom2::noteMachineRestart();
    lastBootSlot_.store(0);
    mem.setIicSmartPortArmed(false);   // reboot → //c sees its real $C500 firmware
    mem.clearRam();
    mem.resetSoftSwitches();
    mem.slotBus().reset(/*powerCycle=*/true);
    if (spk)    spk->reset();   // F-1-3: parity with hardReset
    if (iwmDev) iwmDev->reset();
    if (hub)    hub->reset();
    if (tape)   tape->resetCpuSide();
    // As in hardReset(): the transient names an address in a program that no
    // longer exists — here its RAM has literally been wiped. The latched hit
    // goes with it (clearForTimeJump) — see hardReset().
    if (debugger_) { debugger_->clearForTimeJump(); syncDebugHook(); markReplayBarrier(); }
    processor.hardReset();
    rewind_.clear();   // RAM wiped → the recorded timeline is a different machine
    scrubCycle_.store(kNoScrubCycle);
    rewindCutCycle_.store(kNoScrubCycle);
    // Virtual ][ power switch. No-op on the MAME bank. The first cold boot
    // of a process is PopOn; a later one (the toolbar) is PopOff then PopOn.
    if (floppy525) floppy525->powerSwitch();
    pom2::log().debug("Emul", "Cold boot (RAM wiped)");
}

// bootFromSlot's three ways out run the machine. The invariants are setMode's
// and start()'s — clear workerParked_ on the setter thread BEFORE the mode
// leaves Stopped; the bus is silenced whenever the machine is not Running
// (booting from a PAUSED machine used to run the whole session mute) — and
// so is the hold: a Boot pressed while a scripted sequence holds the machine
// (MachineHold) owes it the run instead of starting the worker under it.
// And so is the REBUILD gate (setModeGated's rule): a Boot pressed while a
// profile switch rebuilds the machine — between two of its lock scopes —
// defers the run to the rebuild's end (`runDeferredByRebuild_`), which
// starts the machine (or, refused, honours the run on the intact one).
// Until the bug hunt of 2026-12-03 these stored Running directly; the hold
// check came first, the rebuild check in its second pass.
void EmulationController::runAfterBoot()
{
    stepsPending.store(0);   // Running cancels queued steps, as setMode()
    {
        std::lock_guard<std::mutex> gate(rebuildMtx_);   // leaf lock, as in start()
        // The rebuild first, as setModeGated: its own start() then meets the hold.
        if (machineRebuilding_.load()) { runDeferredByRebuild_ = true; return; }
        if (machineHolds_ > 0) { runOwedToHolds_ = true; return; }
        workerParked_.store(false);
        if (audioDev) audioDev->setSuspended(false);
        mode.store(Mode::Running);
        wakeCv.notify_all();
    }
    ensureWorkerThread(/*spawnFirst=*/false);   // a worker that died: revived, as setModeGated
}
