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

// Drives the M6502 + Memory in a worker thread so the UI can render at
// 60 Hz without stalling the simulation. One CPU worker thread and one state mutex
// (`stateMtx`; the leaf locks `pacingMtx_` / `rebuildMtx_` and the 3.5"
// write-back queue's own thread are the others); the
// UI thread takes the mutex briefly each frame to render the screen.

#ifndef POM2_EMULATION_CONTROLLER_H
#define POM2_EMULATION_CONTROLLER_H

#include "AudioDevice.h"
#include "CassetteDevice.h"
#include "Debugger.h"
#include "Disk35Image.h"
#include "FloppySoundDevice.h"
#include "IIcExternalSmartPort.h"
#include "IWMDevice.h"
#include "M6502.h"
#include "MediaFileLock.h"
#include "Memory.h"
#include "NoSlotClock.h"
#include "FastChip.h"
#include "ZipChip.h"
#include "RewindBuffer.h"
#include "SmartPortHub.h"
#include "Sony35Drive.h"
#include "StateMutex.h"
#include "SpeakerDevice.h"

#include <atomic>
#include <map>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace pom2 { class StateAccess; class SessionLoadQueue; struct MemoryHeatSink; class MachineTimeDevice; }

class EmulationController
{
public:
    enum class Mode { Stopped, Running, Step };

    // Configure before starting host requests; clear only after closing the queue.
    void setSessionLoadQueue(std::shared_ptr<pom2::SessionLoadQueue> queue);
    std::shared_ptr<pom2::SessionLoadQueue> sessionLoadQueue();
    EmulationController();
    explicit EmulationController(AudioDevice::OutputMode audioMode);
    ~EmulationController();

    /// Unchecked access to the emulated state. Correct ONLY on the worker
    /// thread, during construction before the worker starts, or for the
    /// handful of Memory entry points that carry their own finer-grained
    /// lock (the keyboard latch / paste queue guard `Keyboard::mtx_`).
    /// Every other caller wants `lockState()` — see the note there.
    Memory&         memory()   { return mem; }
    M6502&          cpu()      { return processor; }

    /// Continuous state-recording ring buffer behind the rewind feature.
    /// Disabled by default (zero overhead); enable via
    /// rewind().setEnabled(true). The worker thread captures one frame at
    /// the end of each tick — a video-frame boundary (50.08 Hz PAL /
    /// 60.05 Hz NTSC at x1) — while enabled; see workerLoop().
    pom2::RewindBuffer& rewind() { return rewind_; }

    /// Run-control debugger — breakpoints and the stop reason. Always
    /// constructed; it costs nothing until something is armed, at which point
    /// `syncDebugHook()` attaches it to the CPU and the CPU switches to its
    /// debugged loop. Every mutating call must be made under `stateMutex`
    /// (see Debugger.h § Threading).
    pom2::Debugger& debugger() { return *debugger_; }
    const pom2::Debugger& debugger() const { return *debugger_; }

    /// Attach or detach the CPU hook to match the debugger's armed state.
    /// Call after ANY breakpoint mutation — this is what keeps an un-armed
    /// debugger off the CPU's hot loop entirely. Caller holds `stateMutex`.
    void syncDebugHook();
    /// The memory heatmap (UI-022): attach its recording to Memory (every
    /// read and write) and to the debugger (every instruction), or detach it
    /// with nullptr — then nothing of it is left on either path. Takes the
    /// state lock itself.
    void setHeatSink(pom2::MemoryHeatSink* sink);

    /// Switch the OS-call traces (OsCallTrace.h): the 6502's (MLI, SmartPort,
    /// Pascal, Monitor, Applecorn, CP/M-65), the card Z80s' BDOS and the
    /// cards' own lines (Disk II) — `debugger().osCalls()` holds the lines.
    /// Caller holds `stateMutex`.
    void setOsCallTrace(const pom2::OsTraceKinds& k)
    {
        pom2::OsCallTrace& t = debugger_->osCalls();
        t.bind(&processor, &mem);
        t.setMli(k.mli);
        t.setBdos(k.bdos);
        t.setSmartPort(k.smartPort);
        t.setPascal(k.pascalBios);
        t.setMonitor(k.monitor);
        t.setApplecorn(k.applecorn);
        t.setCpm65(k.cpm65);
        t.setDisk(k.disk);
        mem.slotBus().setZ80Observer(k.bdos ? &t : nullptr);
        mem.slotBus().setCardTrace(k.disk ? &t : nullptr);
        syncDebugHook();
    }

    /// Resume from a debugger stop: clears the hit and grants the current PC
    /// one instruction of amnesty, so Run does not re-trigger the breakpoint
    /// it is standing on. Caller holds `stateMutex`.
    void debugResume();

    /// Published when a breakpoint or reverse execution stops the machine.
    uint64_t debuggerStops() const { return debuggerStops_.load(); }
    /// A stop the Debugger must come forward for that no breakpoint made:
    /// the CLI's `--stop` (CliRunner). Counted like a breakpoint stop, so
    /// the open Debugger is brought to the front on the PC (Debugger_ImGui
    /// watches debuggerStops()); the mode is left to the caller. Until
    /// 2026-12-17 `--stop` only opened the panel, which stayed behind the
    /// Disk Library tab of its dock (bug hunt pass 5).
    void announceDebuggerStop() { ++debuggerStops_; }

    /// Step one instruction even when stopped at a breakpoint: the same
    /// amnesty as debugResume(), then one queued step. Takes `stateMutex`
    /// itself, so the caller must NOT hold it.
    void debugStepInstruction();

    /// Run until control returns past the current instruction — a step OVER.
    /// For a JSR follow its outer RTS (including inline data); otherwise an
    /// ordinary single step, because there is nothing to step over. Takes
    /// `stateMutex` itself.
    void debugStepOver();
    void debugStepOut();

    /// Run until the PC reaches `addr`, then stop. Takes `stateMutex` itself.
    void debugRunToCursor(uint16_t addr, pom2::DebugBank bank = {});
    /// Run until the beam reaches line `line` (V), cycle `h` (H) of the
    /// frame — the next time it does, so a position already passed is
    /// reached in the next frame. Stops at the first instruction boundary
    /// at or after it. Takes `stateMutex` itself.
    void debugRunToBeam(int line, int h);

    // ── Backwards, through the rewind ring (EmulationController_TimeTravel.cpp)
    /// Can the machine go back from where it stands: it is stopped, the
    /// rewind ring is recording, it holds a frame older than now, and no
    /// write a rewind cannot undo has landed since. Caller holds `stateMutex`.
    /// `why`, when given and the answer is no, says which of those it is.
    bool debugCanStepBack(const char** why = nullptr) const;
    /// One instruction back: restore the newest rewind frame before now and
    /// re-execute up to the instruction before this one. The frames after
    /// that one are dropped (the future is re-made by running). Takes
    /// `stateMutex` itself; false when debugCanStepBack() is.
    bool debugStepBack();
    /// Backwards to the latest point where a breakpoint — on the PC or on
    /// memory, with its conditions but not its "ignore N" — would have
    /// stopped; the oldest point of the history when there is none. It runs
    /// on the calling thread, under the state lock, so it works for
    /// runBackBudget() at most, then lands where it has got to with
    /// Reason::RunBackPaused: calling it again goes on from there.
    bool debugRunBack();
    /// The user changed the machine by hand while it stood still — a byte
    /// in the Memory viewer, the PC. Re-executing history cannot reproduce
    /// that, and a Step Back from a frame before it would silently undo it:
    /// the way back closes here. Caller holds `stateMutex`.
    void noteChangedByHand() { markReplayBarrier(); endInputJournalLocked("the machine was changed by hand", /*machineAlreadyChanged=*/true); }

    // ── Host input recording and playback (EmulationController_Input.cpp) ──
    /// A recording keeps every input that reaches the machine from outside —
    /// keys, pastes, game port, mouse, resets, speed changes — stamped with
    /// the CPU cycle it was APPLIED at: while recording, inputs wait for the
    /// next slice boundary (Memory::setInputTap), so the cycle is exact, and
    /// a playback started from the same session lands each one on the same
    /// instruction boundary. Every 15 frames the machine's fingerprint is
    /// recorded too, and a playback checks it: a replay that leaves the
    /// recorded path says where. Files, sessions: InputRecording.h.
    enum class InputJournalMode { Off, Recording, Playing };
    struct InputJournalState;   // EmulationController_Input.cpp
    static std::shared_ptr<InputJournalState> makeInputJournalState();
    InputJournalMode inputJournalMode() const;
    /// Why a recording cannot start now; nullptr when it can. Caller holds `stateMutex`.
    const char* inputRecordingRefusalLocked() const;
    /// Start recording at this cycle (the session is captured by the caller
    /// in the same lock hold). Caller holds `stateMutex`.
    bool beginInputRecordingLocked(std::string& error);
    /// End a recording, or a playback, at this cycle, saying why (shown to
    /// the user). Caller holds `stateMutex`. No-op when nothing runs.
    /// `machineAlreadyChanged`: the caller has ALREADY changed the machine
    /// in a way the recording cannot replay — a time jump (noteTimeJump,
    /// called after the restore) or a change by hand (noteChangedByHand,
    /// after the edit). The recording then ends where it last stood on its
    /// own path, with no closing fingerprint: the machine now is not the
    /// recorded one, and its cycle may even be earlier than the last entry.
    void endInputJournalLocked(const char* why, bool machineAlreadyChanged = false);
    /// The recorded entries, the recording having ended (by
    /// endInputJournalLocked or by itself: inputRecordingEndedWaiting()).
    /// Takes `stateMutex`; leaves the controller ready for another. With
    /// `session`, the encoded session the recording started from goes with
    /// them, moved out in the same lock hold.
    std::vector<pom2::TimedInput> takeInputRecording(std::string& why,
                                                     std::vector<uint8_t>* session = nullptr);
    /// True when a recording stopped by itself (an outside change) and its
    /// entries wait for takeInputRecording.
    bool inputRecordingEndedWaiting() const { return inputRecordingWaiting_.load(); }
    /// A save that failed hands its entries back (saveInputRecording): they
    /// wait again, HELD — saved when the user asks or at quit, not retried
    /// every frame. False when another recording took the place meanwhile:
    /// nothing is touched then, that recording's session included.
    bool putBackInputRecording(std::vector<pom2::TimedInput> entries, std::string why,
                               std::vector<uint8_t> session);
    bool inputRecordingHeld() const { return inputRecordingHeld_.load(); }
    /// A wiring the guest reads (a Shift-key mod, the game port plugged, the
    /// //c 40/80 key, the joyport mode) is about to be changed by hand: a
    /// recording or a playback cannot keep that, and ends here. Caller holds
    /// `stateMutex`.
    void noteWiringChangedLocked() { endInputJournalLocked("a game-port or keyboard wiring was changed by hand"); }
    /// Play `entries` from this cycle: the session must already be loaded,
    /// and the machine must stand on the recording's first checkpoint.
    /// Caller holds `stateMutex`.
    bool beginInputPlaybackLocked(std::vector<pom2::TimedInput> entries, std::string& error);
    /// Validate the starting inputs before loading their session. Caller holds `stateMutex`.
    bool validateInputPlaybackStartLocked(const std::vector<pom2::TimedInput>& entries, std::string& error);
    /// The last outcome, for the status line ("playback finished: 42 inputs,
    /// 12 checks", "playback left the recording at cycle …").
    std::string inputJournalStatus() const;
    bool inputPlaybackDiverged() const { return inputPlaybackDiverged_.load(); }
    /// The machine's fingerprint: cycle, registers and the 64 KiB the CPU
    /// sees. Caller holds `stateMutex`.
    uint64_t machineFingerprintLocked() const;
    /// The host pointer, to every mouse device on the bus (MouseCoordinator,
    /// the AI server). Caller holds `stateMutex`. Returns how many took it.
    int routeHostMouseLocked(uint8_t x, uint8_t y, bool button);
    bool hostMousePending() const;   ///< a push queued by a recording, not in the card yet
    /// The last LIVE host pointer routed (counters + button), whether a mouse
    /// took it, a recording deferred it or a playback dropped it: what a
    /// session load and the end of a playback seed the mice with. Caller
    /// holds `stateMutex`.
    struct HostMouseInput { uint8_t x = 0, y = 0; bool button = false; };
    HostMouseInput lastHostMouseLocked() const { return lastHostMouse_; }
    /// Every mouse on the bus takes `in` as its host baseline, no motion
    /// (SlotPeripheral::seedHostMouse). Returns how many took it. Also how a
    /// recording pins the baseline its Mouse entries are relative to, and how
    /// its playback puts it back. Caller holds `stateMutex`.
    int seedHostMiceLocked(const HostMouseInput& in);
    /// Held keys AND the four modifier wires (Open/Solid-Apple, Shift, Ctrl)
    /// back up where a playback's end or a Step Back landing left them as the
    /// past had them: the UI publishes a wire only on a change, so a stuck one
    /// stayed down until pressed and released again (bug hunt 2026-12-09).
    /// Counted: the UI re-publishes what the host really holds when the
    /// count moves (hostLevelsReleased), or a modifier still held read as
    /// released until pressed again.
    void releaseHostLevels(Memory& target);
    uint64_t hostLevelsReleased() const { return hostLevelsReleased_.load(std::memory_order_acquire); }
    /// The session a recording started from, encoded — kept here between
    /// startInputRecording and saveInputRecording (InputRecording.cpp).
    /// Caller holds `stateMutex`: the CPU worker reads its size at every
    /// slice while a recording runs (inputSliceLocked's file-size limit).
    std::vector<uint8_t>& inputRecordingSessionLocked() { return inputRecordingSession_; }
    /// How long one debugRunBack() may hold the machine and the interface
    /// (0.8 s). Settable so that a test neither depends on the wall clock
    /// nor has to wait to see the pause.
    void setRunBackBudget(std::chrono::milliseconds budget) { runBackBudget_ = budget; }
    CassetteDevice&    cassette()    { return *tape; }
    SpeakerDevice&     speaker()     { return *spk; }
    /// 5.25" Disk II mechanical sounds (head step / motor / click).
    /// DiskIICard plug routes here.
    FloppySoundDevice& floppySound525() { return *floppy525; }
    /// 3.5" Sony / SmartPort mechanical sounds. Sony35Drive (//c+ on-
    /// board) and SmartPortCard (Liron-class slot card) route here.
    FloppySoundDevice& floppySound35()  { return *floppy35; }
    /// Legacy single-instance accessor — alias for the 5.25" device, kept
    /// only for any out-of-tree caller. Internal call sites should pick
    /// floppySound525()/floppySound35() explicitly.
    FloppySoundDevice& floppySound() { return *floppy525; }
    /// Explicit 5.25" insertion/ejection: Virtual ][ lid or optional MAME
    /// door recording. Startup path restore and resets do not call this.
    void noteFloppyLatch(bool inserting);
    /// The 3.5" insert/eject click for a SLOT-CARD bay (Liron, SmartPort
    /// 3.5" unit). The on-board Sony drives click from `Sony35Drive::
    /// emitInsertClick`; card bays had no sound path at all. Unlike the 5.25"
    /// lid it plays on every bank — the 3.5" mechanism always clicks.
    void noteFloppy35Latch(bool inserting);
    AudioDevice&       audio()       { return *audioDev; }
    pom2::IWMDevice&   iwm()         { return *iwmDev; }
    pom2::SmartPortHub& smartPortHub() { return *hub; }
    pom2::IIcExternalSmartPort& externalSmartPort() { return *extSmartPort_; }
    /// Dallas DS1216E "SmartWatch" — lives at controller scope so its
    /// (battery-backed on real hardware) state machine survives profile
    /// switches and CPU resets.
    pom2::NoSlotClock&  noSlotClock() { return *noSlotClock_; }
    /// Zip Chip in the 6502 socket (ZipChip.h). Installed or not is a host
    /// setting (`zip_chip`); Memory consults it on a ][, a ][+, a //e and a
    /// plain //c (Memory::activeAccel; the //c Plus has its own). setZipChipInstalled takes
    /// stateMutex and resets the chip.
    pom2::ZipChip& zipChip() { return zipChip_; }
    void setZipChipInstalled(bool on);
    void setZipChipInstalled(const pom2::StateAccess& state, bool on);
    bool zipChipInstalled() const { return zipInstalled_.load(); }
    /// a2heaven's FASTChip //e (FastChip.h), the other socket accelerator —
    /// setting `fast_chip`, decoded on a //e only. One socket: installing it
    /// takes the Zip Chip out, and installing the Zip Chip takes it out.
    pom2::FastChip& fastChip() { return fastChip_; }
    void setFastChipInstalled(bool on);
    void setFastChipInstalled(const pom2::StateAccess& state, bool on);
    bool fastChipInstalled() const { return fastInstalled_.load(); }
    /// The //c Plus's built-in accelerator (the CGGA, Zip-licensed and Zip-
    /// compatible — [D] MAME apple2e.cpp:98-100,117-127 @ mame0289): always present on that
    /// profile, never the user's `zip_chip` option. Its ROM drives it at
    /// reset (unlock, fast, slot mask, lock — then Esc held → normal speed).
    pom2::ZipChip& iicPlusAccelerator() { return iicPlusZip_; }
    /// Point Memory at the socket accelerator this machine has: the //c
    /// Plus's own, the user's Zip Chip, or none. Caller holds stateMutex;
    /// the profile switch calls it once the new ROM (and so the //c Plus
    /// identity) is in place.
    void installSocketAccelerator();
    static constexpr int kSony35Drives = 3;
    /// Physical external mechanisms persist when their media is ejected.
    /// Caller holds stateMutex (or is restoring before the worker starts).
    void connectExternalSony35(int idx, bool connected);
    bool externalSony35Connected(int idx) const;
    pom2::Sony35Drive& sony35(int idx) { return idx == 0 ? *drive35Int : idx == 1 ? *drive35Ext : *drive35Ext2; }
    pom2::Disk35Image& disk35(int idx) { return idx == 0 ? *image35Int : idx == 1 ? *image35Ext : *image35Ext2; }
    pom2::Sony35Drive&  sony35Internal() { return *drive35Int; }
    pom2::Sony35Drive&  sony35External() { return *drive35Ext; }
    pom2::Disk35Image&  disk35Internal()  { return *image35Int; }
    pom2::Disk35Image&  disk35External()  { return *image35Ext; }

    /// Mount an 800K Sony 3.5" image into drive `idx` (0 = internal,
    /// 1/2 = first/second external). Takes the state mutex while swapping the
    /// `Disk35Image` payload and notifying the Sony35Drive's disk-
    /// change flip-flop. Returns true on success; on failure the
    /// drive is left empty and the image's `lastError()` carries the
    /// reason.
    /// `click` false for a RESTORE (startup, CLI preload): the insert click
    /// belongs to a user's insert, and the restore clicked on every launch.
    bool mount35(int idx, const std::string& path, bool click = true);

    /// Unmount whatever is in 3.5" drive `idx` (0/1/2). No-op when empty.
    ///
    /// Two-phase like `mount35`: the 800 KB write-back is lifted out under
    /// `stateMtx` (a memcpy) and committed with the lock RELEASED, then the
    /// medium is dropped under the lock again. A failed commit puts the dirty
    /// flag back and refuses the eject, so the user can fix the cause and
    /// retry instead of losing the session's writes. The drive is reserved
    /// meanwhile (Sony35Drive::reserveHostEject): a guest EjectOn strobed
    /// during the unlocked commit is held until it is known to have landed.
    bool eject35(int idx);
private:
    /// eject35's body. `round` bounds the restarts made when the guest wrote
    /// again during the unlocked commit; a restarted round ejects only the
    /// mount it was started for (`expectMount`).
    bool eject35Round(int idx, int round, uint64_t expectMount);
    void releaseJournalClock();   ///< ~EmulationController: drop the host-time override
    void runAfterBoot();   ///< bootFromSlot's start, respecting a rebuild and a MachineHold
    void rescueOnboardDisk35();   ///< the destructor's last save of the //c+ 3.5" disks
public:
    /// Test seam: called by eject35 at the start of its unlocked phase 2,
    /// with no lock held — where a concurrent guest strobe would land.
    void setEject35CommitHook(std::function<void()> hook) { eject35CommitHook_ = std::move(hook); }

    /// Block until every deferred 3.5" write-back has been committed.
    /// Shutdown / test hook — the queue drains on its own thread otherwise.
    ///
    /// Call it with `stateMutex` NOT held: the queue takes that lock to
    /// deliver each completion, so draining from inside it deadlocks. The
    /// quit path calls it before the settings are written, which is the one
    /// place a user can tell the difference (the destructor's own drain runs
    /// after that).
    void drainDeferredWriteBacks() { writeBackQueue_.drain(); }
    /// The destructors' rescue (MediaRescue.h) with nothing destroyed: every
    /// card's media and the //c+ drives. After the last flush, the CPU worker
    /// stopped, `stateMutex` not held by the caller; it is held here across
    /// file I/O, as by the quit's own flush, with no worker to stall.
    void rescueUnsavedMedia();

    struct BlockPersistence {
        int slot = 0, bay = 0;
        std::string path, state, error;
        bool pending = false;
    };
    // These host entry points acquire stateMutex themselves. Synchronization
    // waits for captured writes outside it; the CPU continues to run.
    void pollBlockWriteBacks();
    bool syncBlockMedia(std::string& error);
    std::vector<BlockPersistence> blockPersistence();

    /// The floppy half (MediaAutosave.h): every mounted 5.25" and 3.5" image
    /// — Disk II drives, SmartPort / Liron 3.5" units, and the //c+ on-board
    /// Sony drives, reported as slot 0 bays 0 (internal), 1 and 2 (the two external).
    /// `pollMediaWriteBacks` is what the worker runs: blocks, then floppies,
    /// the latter held back while a rewind scrub owns the machine (a capture
    /// would write a historical frame to the file and cost the ring).
    void pollMediaWriteBacks();
    bool syncFloppyMedia(std::string& error);
    std::vector<BlockPersistence> floppyPersistence();

    // ─── Cassette transport (forwarded to CassetteDevice under stateMtx) ──
    /// Load / save a tape file. Both do their file work with `stateMtx`
    /// RELEASED (a compressed tape is decoded in full) and touch the deck
    /// only under it: a load decodes into a detached tape and commits it
    /// under the lock, a save copies the recording under the lock and writes
    /// the copy. Neither takes the deck off the bus. Callers must not hold
    /// `stateMutex`.
    bool loadTape (const std::string& path);
    bool saveTape (const std::string& path);
    void playTape();
    void stopTape();
    void pauseTape(bool paused);
    void rewindTape();
    void ejectTape();
    void clearTapeCapture();
    void armRecording();   // takes stateMutex — safe to call off the CPU thread
    void seekTapeRelative(double deltaSeconds);
    void setCassetteVolume(float v);
    void setCassetteMuted(bool muted);

    /// Run the machine (spawning the worker on the first call). While a
    /// MachineHold is engaged (holdMachine) the worker stays parked and the
    /// run is owed to the hold, which gives it at its release.
    void start();

    /// Single-threaded tick path — execute ONE frame's worth of work
    /// (cyclesPerFrame for Running, drain stepsPending for Step,
    /// no-op for Stopped) and return. Designed for hosts that can't
    /// run a CPU worker thread (browser WASM without SharedArrayBuffer
    /// / pthreads); call once per render frame. Threaded hosts ignore
    /// this entirely — the `workerLoop` spawned by `start()` covers
    /// the same logic.
    void tickFrame();

    /// Park the worker: sets Mode::Stopped, wakes it, then blocks UNTIL the
    /// worker has actually parked at the Stopped idle wait — a hard
    /// guarantee (unbounded wait with a periodic warn log), because after
    /// stop() returns callers (pom2::switchProfile /
    /// restartEmulationFromSettings / shutdown) rebuild ROMs and the SlotBus
    /// over several separate stateMutex() scopes; a worker running between
    /// two of them would execute on a half-built machine. The worker
    /// re-checks the mode between its 4096-cycle chunks and the per-frame
    /// budget is capped (CLI/AI clamp at 2 M cycles), so parking is prompt
    /// in practice.
    ///
    /// MUST NOT be called while holding stateMutex(): the worker needs that
    /// lock to finish its current chunk before it can park — a violation
    /// now DEADLOCKS (loudly, with the warn log) instead of silently
    /// degrading to a race.
    void stop();
    /// The rebuild owner's own stop, right after it raised the gate: stop(),
    /// except that a run deferred by the gate in between (a MachineHold
    /// resuming just then) stays recorded for endMachineRebuild. A plain
    /// stop() there erased it, and a refused rebuild then left the machine
    /// parked although the hold that owned it had asked for a run.
    void stopForRebuild();

    // Reset API — POM2 exposes 4 verbs. The MAME equivalents are only 2
    // (per Agent F audit, gap F-1-4): `machine_start` runs once at
    // power-on (RAM init pattern, region select) and `machine_reset`
    // (II/II+) / `reset_w` (IIe/IIc/IIc+) handle every subsequent reset.
    // POM2's split is:
    //
    //   softReset()    → MAME `reset_w(true)→reset_w(false)` sequence.
    //                    On IIe-class wipes the MMU/IOU/LC list (TEXT,
    //                    MIXED and the key latch survive); on II/II+
    //                    only an in-flight paste is dropped — LC, display,
    //                    the key strobe and byte all survive, and the
    //                    $C800 owner too unless its card releases on
    //                    RESET (per `resetSoftSwitchesWarm`, SlotBus::reset). A/X/Y/RAM/zp
    //                    all survive. SP decremented by 3 (Theme 7).
    //
    //   hardReset()    → Same MAME path as softReset but the CPU also
    //                    zeros A/X/Y. POM2-only convention to give the
    //                    user a "deterministic CPU state" without a
    //                    full RAM wipe. RAM contents preserved.
    //
    //   coldBoot()     → MAME `machine_start` + `machine_reset` combo:
    //                    wipes user RAM ($0000-$BFFF + LC + aux) with
    //                    the 00/FF pattern, then runs the full soft-
    //                    switch reset. The only reset verb that wipes RAM (bootFromSlot, its
    //                    inlined twin, and a profile switch or slot rebuild wipe it too).
    //
    //   bootFromSlot() → Synthetic shortcut: coldBoot + force PC=$Cn00
    //                    after validating the slot has the autostart
    //                    dispatch trio ($Cn01=$20, $Cn03=$00, $Cn05=$03).
    //                    The //c+ external SmartPort uses the reset scan.
    //                    This selects a slot, not a particular medium. On
    //                    signature mismatch, falls back to coldBoot
    //                    so the F8 autostart firmware can scan slots
    //                    naturally (Theme 8).
    void hardReset();   // EmulationController_Reset.cpp
    void softReset();
    void coldBoot();
    /// coldBoot() for a caller that already holds the state lock (the handle
    /// proves it): the session rebuild's way out of a replacement that
    /// failed after the outgoing machine was gone (SessionMachine.cpp).
    void coldBootHeld(const pom2::StateAccess&) { coldBootLocked(); }
    /// Returns true when launched into the slot ROM, or through the //c+
    /// reset scan required to initialise its external SmartPort. That scan
    /// retains native boot priority. Use bootMountedMedia for a named image.
    /// False means the card carried no Apple-II JSR-dispatch signature,
    /// so this degraded to a plain cold boot: the emulator is running, but
    /// off the F8 ROM's own slot scan, not off this card. Callers that
    /// report "booted <image>" to the user MUST honour it — the drop / CLI /
    /// Library paths used to claim success on that fallback.
    bool bootFromSlot(int slot);
    /// The slot the last bootFromSlot() launched, 0 since a cold boot or a session: how the
    /// user started the machine, to restart it the same way.
    int lastBootSlot() const { return lastBootSlot_.load(); }
    void recordBootSlotForTest(int slot) { lastBootSlot_.store(slot); }
    /// Run the machine after a boot the caller made itself (coldBoot): the
    /// start bootFromSlot gives its own, which a MachineHold or a rebuild in
    /// progress defers. A bare setMode(Running) ignores holds by design.
    void resumeAfterBoot() { runAfterBoot(); }
    /// Queue n single-instruction steps. False — the steps dropped, nothing
    /// queued — while a machine rebuild is under way (beginMachineRebuild),
    /// so a caller that reports the steps can say they were not taken.
    bool requestStep(int n = 1);
    /// Run until the CPU cycle counter reaches `target` — the first
    /// instruction boundary at or after it — through the chunk funnel a
    /// worker tick uses (the same accelerator grid, the same machine-time
    /// devices), ignoring the host's pacing. The machine must be Running;
    /// returns at a debugger stop. For tests and tools that compare two runs
    /// of one program at the same emulated instant (`pacing_invisible`).
    void runToCycle(uint64_t target);
    /// A host-side peripheral that lives in the machine's time
    /// (MachineTimeDevice.h: the printer's mechanism); null removes it. It
    /// is advanced from every CPU slice and from the printer cards' strobes
    /// (SlotBus::syncPrinter). Takes stateMutex: the caller must not hold it.
    void setMachineTimeDevice(pom2::MachineTimeDevice* device);

    void setMode(Mode m);
    Mode getMode() const { return mode.load(); }

    // ─── Machine-rebuild gate ─────────────────────────────────────────────
    /// A profile switch stops the worker, then rebuilds the machine over
    /// several separate lock scopes (ROM, cards, video standard, reset).
    /// Nothing else may restart the worker in between: the AI server's
    /// `/program/load` (startProgramAt, MachineHold::resume) and the CLI's
    /// deferred `--run` used to set the mode Running mid-switch — the worker
    /// then ran on a half-built machine, and the switch's own hard reset
    /// threw away the program the caller had just reported as started.
    ///
    /// While the gate is up, `setMode(Running)` is DEFERRED (recorded;
    /// `endMachineRebuild` reports it so the rebuild's own restart can honour
    /// it), `setMode(Step)` is refused (its queued steps dropped), and
    /// `setMode(Stopped)` still parks and cancels a deferred run. It does
    /// NOT cancel the rebuild's own restart: a profile switch and a slot
    /// rebuild always end with start(), which runs the new machine. What
    /// keeps the machine parked across a rebuild is a MachineHold
    /// (holdMachine below), which start() respects whenever it is engaged —
    /// before the rebuild or during it. The program-load helpers
    /// (ProgramLoad.h) refuse with an error instead, because a PC set
    /// mid-rebuild is reset away. Not recursive: one rebuild at a time (the
    /// UI thread owns them). Raise the gate BEFORE stopping, so no resume
    /// slips in between, and stop with stopForRebuild(), which keeps a run
    /// deferred in between; use pom2::MachineRebuildGate.
    void beginMachineRebuild();
    /// Lower the gate; true when a run was asked for while it was up.
    bool endMachineRebuild();
    bool machineRebuilding() const { return machineRebuilding_.load(); }
    /// setMode(Running) unless the gate is up, decided under the gate's own
    /// lock: false — nothing recorded, nothing changed — when a rebuild has
    /// begun. A plain setMode(Running) would be deferred and reported as
    /// nothing, so a caller that must SAY whether it started uses this.
    bool trySetRunning();

    // ─── Machine holds (ProgramLoad.h, MachineHold) ───────────────────────
    /// A scripted sequence parks the worker and must find it parked until it
    /// is done. start() — the end of a profile switch or a slot rebuild —
    /// does not run the machine while any hold is engaged: it records the
    /// run instead, and the LAST hold released gets it back (true). Both
    /// under `rebuildMtx_`, the lock start()'s mode store takes, so a hold
    /// engaged just before or just after that store is seen either way: the
    /// store sees the hold, or the hold sees Running and stops it. setMode
    /// is not affected: the sequence's own start goes through it.
    ///
    /// A hold that leaves while ANOTHER is still engaged must not run the
    /// machine itself (it did until the bug hunt of 2026-12-03: the first of
    /// two overlapping sequences restarted the CPU under the second). It
    /// hands its wish over instead — `wantRun` joins the owed run — and
    /// `*wasLast` tells it so. Pinned by `profile_switch`.
    void holdMachine();
    /// `decidedStop`: this hold's sequence asked to END STOPPED (settle(false):
    /// `--stop`, `"stopped":true`). An explicit stop outranks every run owed
    /// to the holds, whichever hold is let go last — `*stopDecided` tells the
    /// last one. (Until 2026-12-03 it held only if released last.)
    bool releaseMachineHold(bool wantRun = false, bool* wasLast = nullptr,
                            bool decidedStop = false, bool* stopDecided = nullptr);

    // ─── Rewind transport (UI-facing) ────────────────────────────────────
    // Coordinate the rewind ring buffer with the worker thread. While
    // "scrubbing", the worker is parked (Stopped) so the UI can freely
    // restore historical frames without the in-flight frame overrunning
    // them. All of these take stateMutex internally — call from the UI
    // thread, not the worker.

    /// Park the worker so historical frames can be restored, then report
    /// whether there is anything to scrub (rewind enabled + ≥ 1 frame).
    bool   rewindBeginScrub();
    /// Restore frame `index` (clamped to the ring). Caller must have begun
    /// scrubbing. Returns the clamped index, or RewindBuffer::kNoFrame if
    /// the ring is empty.
    size_t rewindSeek(size_t index);
    /// Restore the newest frame whose cycle stamp is <= `cycle` (the oldest
    /// when every frame is newer). Caller must have begun scrubbing. Returns
    /// the restored index, or RewindBuffer::kNoFrame if the ring is empty or
    /// the restore failed.
    size_t rewindSeekToCycle(uint64_t cycle);
    /// Leave scrub: discard the abandoned future after `index` and resume
    /// live execution from there.
    void   rewindEndAndResume(size_t index);
    /// Media-write policy for the rewind ring.
    ///
    /// The ring never captures MEDIA of a block device (HDV / CFFA /
    /// SmartPort, up to 32 MiB), a 3.5" image (800 KB) or a writable WOZ
    /// (its bits live in `wozRaw`, a store the Disk II media snapshot does
    /// not cover). Rolling RAM back over a ProDOS SAVE while the volume
    /// stayed written is a real corruption path: the restored directory and
    /// bitmap disagree with the blocks on the disk and the next allocation
    /// cross-links them.
    ///
    /// Policy (the safe minimum, chosen over per-frame media capture): a
    /// rewind may never CROSS such a write. Every one of those write paths
    /// bumps `pom2::mediaWriteEpoch()`; this checks it at the ring's capture
    /// point and clears the history when it moved, so the timeline restarts
    /// after the write instead of spanning it. Cheap — one acquire atomic
    /// load per captured frame, pairing with the release in
    /// pom2::noteMediaWrite — and it also covers write paths that do not
    /// exist yet, because the epoch is bumped at the storage leaf.
    ///
    /// Non-WOZ Disk II nibble writes deliberately do NOT bump: those ARE
    /// captured (DiskIICard's v2 media snapshot) and a rewind is expected to
    /// undo them.
    void   noteMediaWrite();
    /// Put everything that is NOT in the snapshot back onto the restored
    /// timeline after a time jump (rewind scrub OR a snapshot load): the
    /// free-running audio devices, and the debugger's per-timeline
    /// transients. PUBLIC because
    /// the two file-driven load paths — the AI server's `/snapshot/load` and
    /// the CLI's `--snapshot-load` — used to hand-roll `speaker().reset()`
    /// and so silently missed every device added to this function since.
    /// Callers must hold `stateMutex`.
    void   noteTimeJump(bool keepDebuggerMeasurements = false);
    /// True while a scrub owns the machine — the worker is parked at a
    /// historical frame and the live state is that frame, not the newest.
    ///
    /// The controller owns this, not the panel: `setMode(Running)` from ANY
    /// path (toolbar Play, Machine > Run, the `machine.run` palette command,
    /// the kiosk menu) ends the scrub, and a UI that kept its own flag would
    /// go on believing it was still scrubbing — its next drag would seek a
    /// machine that is running, so the slider visibly does nothing.
    bool   rewindScrubbing() const {
        return scrubCycle_.load() != kNoScrubCycle;
    }
    /// True once the worker has parked at the Stopped idle wait (test hook).
    bool   rewindIsParked() const { return workerParked_.load(); }

    // Base cycles per worker tick: the HOST's pacing of the whole machine
    // (the speed menu, --speed, slow motion, MAX's 1 000 000). One video
    // frame is x1: 17 030 NTSC / 20 280 PAL. Above it the whole universe —
    // CPU, cards, drives, printer, sound — runs faster in the host's time,
    // below it slower; the guest cannot tell (HostPacing.h).
    /// Set the machine's BASE budget (profile default, speed menu, CLI
    /// --speed, AI /speed). While a turbo override is engaged this records
    /// the new base without disturbing the override; the override's exit
    /// then restores what the user last asked for.
    void setCyclesPerFrame(int n);
    /// Toggle the base budget between 1× and the last non-normal budget.
    /// Stays at 1× until a non-normal speed has been selected.
    void toggleNormalSpeed();
    /// The budget the worker actually burns — the turbo value while turbo is
    /// engaged, the base otherwise. This is what the toolbar's speed label,
    /// the status bar and the AI `/speed` reply have always reported.
    int  getCyclesPerFrame() const { return cyclesPerFrame.load(); }
    /// The budget turbo will fall back to. Read by tests and diagnostics.
    int  getBaseCyclesPerFrame() const { return baseCyclesPerFrame_.load(); }
    /// The clock the machine ACTUALLY runs at. Every emuCycles consumer must
    /// be tuned to this and not to `pom2VideoTiming(...).cpuClockHz`: the
    /// //c+ has a 4× accelerator soldered on, and a card plugged outside a
    /// profile switch has to be handed the same number.
    double emulatedCpuClockHz() const { return cpuClockHz_.load(); }
    /// The machine's own CPU clock — emulatedCpuClockHz() without the speed
    /// menu's pacing (machineCpuHz, STORAGE-015). What a card plugged later
    /// is handed through setMachineCpuClock.
    double machineCpuClockHz() const { return machineCpuClockHz_.load(); }

    /// Re-derive `emulatedCpuClockHz()` from the plugged ACCELERATOR card and
    /// fan it back out — a TransWarp is plugged, unplugged and switched at
    /// $C074 at runtime, so its multiplier cannot be folded in once (bug
    /// hunt #10). Takes the multiplier the caller ALREADY sampled under
    /// `stateMtx`: the chunk loops read `cpuSpeedMultiplier()` at every slice start (chunkMultiplierLocked)
    /// under `stateMtx` to size the chunk; handing that same value here keeps
    /// the clock the devices are told and the speed the frame is actually run
    /// at on the SAME granularity. Returns immediately (one double compare)
    /// when nothing moved, which is every chunk on every machine without an
    /// accelerator and all but the slices that start after a change of speed with one.
    void applyAcceleratorClock(double mul);
    /// The machine clock (`setMachineCpuClock`) applyAcceleratorClock(mul)
    /// would hand the cards under the host's current pacing — computed, not
    /// applied. A session load checks clock-bound card records against it
    /// before anything is replaced.
    double machineClockHzAt(double mul) const;
    /// How the last session load that succeeded took the machine
    /// (SessionMachine.cpp): IN PLACE — the running machine, its cards' host
    /// side kept — or REBUILT around it. For the tests and the log.
    enum class SessionLoadPath : uint8_t { None, InPlace, Rebuilt };
    void noteSessionLoadPath(bool inPlace)
    {
        lastSessionLoad_.store(inPlace ? SessionLoadPath::InPlace : SessionLoadPath::Rebuilt);
        lastBootSlot_.store(0);   // the session's program was started elsewhere
    }
    SessionLoadPath lastSessionLoadPath() const { return lastSessionLoad_.load(); }
    /// The worker's next tick budget, cut to end on a video-frame boundary
    /// (EmulationController_Clock.cpp). Takes stateMtx briefly.
    int64_t alignedTickBudget();
    bool hangSample(uint16_t& pc);   ///< the hang detector's PC and DMA state, locked
    int hostWorkParkedTicks_ = 0;   ///< worker only: consecutive ticks parked for host work (alignedTickBudget)

    /// Disk turbo (~60× while a drive streams). The override COMPOSES with
    /// the base instead of replacing it: the UI used to stash
    /// `getCyclesPerFrame()` in a MainWindow member before writing 1 M, and
    /// anything that changed the speed during the burst — a profile switch,
    /// setVideoStandard, the speed menu, the AI server — was silently undone
    /// when the drive stopped (a PAL machine restored to the NTSC 1x, a
    /// //c+ dropped out of its 4× accelerator). Keeping both halves in the
    /// controller means the exit restores the CURRENT base, whoever set it.
    void setTurboOverride(int n)
    {
        std::lock_guard<std::mutex> lk(pacingMtx_);
        turboActive_.store(true);
        cyclesPerFrame.store(n);
    }
    void clearTurboOverride()
    {
        std::lock_guard<std::mutex> lk(pacingMtx_);
        turboActive_.store(false);
        cyclesPerFrame.store(baseCyclesPerFrame_.load());
    }
    bool turboOverrideActive() const { return turboActive_.load(); }

    /// `cyclesPerFrame` after any plugged accelerator's multiplier — the
    /// budget the frame loop actually burns. Public so the status bar and
    /// the tests can report the machine's real speed rather than the
    /// setting. Must be called with the SlotBus stable (CPU thread, or
    /// under stateMutex).
    int64_t scaledFrameBudget() const;

    // Machine video standard (NTSC 60 Hz / PAL 50 Hz). Sets the worker's
    // frame-pacing interval and propagates the 262/312-line geometry to
    // Memory (for beam-racing). The CPU budget per frame (cyclesPerFrame) is
    // set separately from the active profile's defaultCyclesPerFrame. At 1x
    // the budget is one video frame paced at pom2FrameIntervalNs (frame /
    // clock), so the effective clock is exactly the standard's cpuClockHz
    // (1 022 727 NTSC / 1 015 625 PAL); refreshHz is only a nominal label.
    void          setVideoStandard(VideoStandard s);
    VideoStandard getVideoStandard() const { return videoStandard_.load(); }

    // Identity of the machine currently configured, as
    // `pom2::snapshotMachineId(profile)`. Set by applyProfile alongside the
    // video standard; read by the snapshot FILE and AI-server paths so a
    // capture is stamped and a load can refuse a snapshot taken on a
    // different Apple. 0 means "no profile applied yet", which those paths
    // treat as "cannot verify" rather than as a mismatch.
    //
    // Atomic and not under `stateMutex` on purpose: it is configuration, not
    // emulated state, and the AI server reads it while answering a request.
    void          setMachineId(uint32_t id) { machineId_.store(id); }
    uint32_t      machineId() const { return machineId_.load(); }

    // Taking this lock pauses the CPU at a slice (instruction) boundary.
    // Cheap: the worker holds `stateMutex` only
    // while running a slice, releases it on every iteration.
    //
    // Two spellings, one mutex, and the choice is not stylistic:
    //   • `lockState()`  — "I need to read or write the emulated state."
    //                      Hands back Memory and the CPU *through* the lock,
    //                      so the access cannot be written without it.
    //   • `stateMutex()` — "I need mutual exclusion against the worker, but
    //                      I am not touching Memory or the CPU" (serialising
    //                      a card pointer against a profile switch, say).
    // Reaching `memory()` / `cpu()` below while holding a bare
    // `stateMutex()` is the old spelling of the first case; prefer
    // `lockState()` in new code so the lock and the access stay welded.
    pom2::StateMutex& stateMutex() { return stateMtx; }

    /// Take the state lock and the state together — see `pom2::StateAccess`
    /// below. `[[nodiscard]]` because discarding the handle locks and unlocks
    /// in the same expression, which is never what the caller meant.
    [[nodiscard]] pom2::StateAccess lockState();

private:
    friend class pom2::StateAccess;
    Memory                          mem;
    M6502                           processor;
    std::mutex sessionQueueMutex_;
    std::shared_ptr<pom2::SessionLoadQueue> sessionQueue_;
    std::unique_ptr<CassetteDevice>    tape;
    std::unique_ptr<SpeakerDevice>     spk;
    std::unique_ptr<FloppySoundDevice> floppy525;
    std::unique_ptr<FloppySoundDevice> floppy35;
    std::unique_ptr<AudioDevice>       audioDev;
    std::unique_ptr<pom2::IWMDevice>    iwmDev;
    /// Deferred 3.5" write-backs, and the thread that commits them.
    ///
    /// The firmware-issued eject (`Sony35Drive` register 7) fires from the
    /// IWM path — on the CPU worker, `stateMtx` held — and CLAUDE.md's rule
    /// is that the lock is never held across file I/O. The drive captures the
    /// payload (a memcpy) and submits it here; `submit` only takes this
    /// queue's own uncontended mutex, so it is safe under the machine lock.
    /// One thread, started on the first submission, does every write in
    /// order — which also keeps two ejects of the same file from racing.
    ///
    /// Declared BEFORE the drives that point at it: members are destroyed in
    /// reverse declaration order, so the sink outlives every `Sony35Drive`
    /// holding its address.
    class WriteBackQueue final : public pom2::Disk35WriteBackSink
    {
    public:
        explicit WriteBackQueue(EmulationController& owner) : owner_(owner) {}
        ~WriteBackQueue() override;
        /// After `shutdown()` began, the payload is committed inline, with
        /// no completion: that is a completion re-queuing the blocks the
        /// guest wrote while an eject's commit ran (queueEjectWriteBack),
        /// reported from inside shutdown's join. Dropped, as it used to be,
        /// those blocks were lost — their capture had retired the flag.
        void submit(pom2::Disk35Image::PendingWriteBack&& pending,
                    Completion onDone = {}) override;
        /// Block until the queue is empty and the in-flight commit is done.
        /// Never call it holding `stateMtx` — see drainDeferredWriteBacks().
        void drain();
        /// Stop the thread and commit whatever is left. Items the worker
        /// still takes before it exits are reported by the worker as usual;
        /// only what remains after the join (a thread that never started or
        /// left early) is committed here with no report — the drive that
        /// would take it is gone or going — and rescued (MediaRescue.h) when
        /// its commit fails. Idempotent, and called from
        /// `~EmulationController`'s body rather than left to the member
        /// destructor — `stateMtx` is declared after this queue, so it would
        /// already be gone when the worker tried to take it (see report()).
        void shutdown();
    private:
        struct Item {
            pom2::Disk35Image::PendingWriteBack pending;
            Completion                          done;
        };
        void run();
        /// Report one outcome to the submitter WITH `stateMtx` held and this
        /// queue's own mutex released — the callback touches drive/image
        /// state, and taking the two locks in the other order would invert
        /// `submit`'s (stateMtx → mtx_).
        void report(const Item& item, bool ok, const std::string& error);

        EmulationController&    owner_;
        std::mutex              mtx_;
        std::condition_variable cv_;
        std::condition_variable idleCv_;
        std::vector<Item>       queue_;
        std::thread             worker_;
        bool                    stopping_ = false;
        bool                    busy_     = false;
    };
    WriteBackQueue writeBackQueue_;

    /// Every autosaved whole-image medium, `stateMtx` held by the caller.
    template <class Fn> void forEachFloppy(Memory& memory, Fn&& fn);

    std::unique_ptr<pom2::Disk35Image>  image35Int;
    std::unique_ptr<pom2::Disk35Image>  image35Ext, image35Ext2;
    std::atomic<uint64_t> hostLevelsReleased_{0};   ///< releaseHostLevels
    std::unique_ptr<pom2::Sony35Drive>  drive35Int;
    std::unique_ptr<pom2::Sony35Drive>  drive35Ext, drive35Ext2;
    std::unique_ptr<pom2::SmartPortHub> hub;
    std::unique_ptr<pom2::IIcExternalSmartPort> extSmartPort_;   // plain //c rear port
    std::unique_ptr<pom2::NoSlotClock>  noSlotClock_;
    pom2::ZipChip      zipChip_;
    std::atomic<bool>  zipInstalled_{false};
    pom2::FastChip     fastChip_;
    std::atomic<bool>  fastInstalled_{false};
    pom2::ZipChip      iicPlusZip_;     // the //c Plus CGGA (boots fast)

    pom2::RewindBuffer rewind_;
    /// One instruction of whichever processor holds the bus, with no
    /// debugger bookkeeping: the unit Step Back and Run Back replay in — a
    /// bus master's is SlotPeripheral::dmaStepOne, Step's own unit.
    void replayOne();
    /// The bus masters' place inside the current CPU cycle (the sum of every
    /// card's SlotPeripheral::dmaPhase). With the cycle counter it is the
    /// machine's position: a card Z80 can retire several instructions in one
    /// cycle, so the counter alone does not tell where a replay stands.
    double dmaPhaseNow() const;
    /// Newest rewind frame stamped strictly before `cycle` that a replay may
    /// start from (not stamped before the barrier that binds `cycle`,
    /// replayBarrierFor), or kNoFrame.
    size_t rewindFrameBefore(uint64_t cycle) const;
    /// REPLAY BARRIERS. Step Back and Run Back re-execute the machine's own
    /// code from a rewind frame; whatever reached the machine from OUTSIDE
    /// that code cannot be reproduced by re-executing. Each such event
    /// leaves a barrier — a cycle — and no replay runs across one:
    ///   * a RESET verb (the ring keeps its frames across a soft or hard
    ///     reset, and a replay from before one would run the old program
    ///     straight past it);
    ///   * a change of the ACCELERATOR's speed (read at every slice start, a
    ///     change ending the slice where it happens; a replay keeps the ratio its frame was captured with,
    ///     so the beam would end up elsewhere);
    ///   * a change made BY HAND (a byte in the Memory viewer, the PC, the
    ///     paint editor, the AI control server);
    ///   * a byte exchanged with a peer, or host INPUT (HostIoEpoch.h).
    /// The list is ascending and pruned to the ring. A barrier at cycle b
    /// means: a frame stamped before b is not a start for a present at or
    /// past b - 1 (`replayBarrierFor`). An event that happens ON a cycle
    /// where a frame was already captured is recorded one cycle later
    /// (`markReplayBarrier`), which is what puts that frame — captured
    /// before the event — on the wrong side of it.
    std::vector<uint64_t> replayBarriers_;
    void addReplayBarrier(uint64_t cycle);
    void rebaseReplayBarriers(uint64_t cycle);   // a rewind resumed at `cycle`
    void markReplayBarrier() { addReplayBarrier(mem.getCycleCounter() + 1); }
    /// The barrier that binds a present: the newest one at or below
    /// `present + 1` (0: none). A frame is a start only if stamped at or
    /// after it.
    uint64_t replayBarrierFor(uint64_t present) const;
    /// At a rewind capture: barriers the machine is no longer past (time
    /// went back; or an event on this very cycle, which the frame being
    /// captured comes after) collapse onto this frame, and a host exchange
    /// made since the last reconciliation puts a barrier on it.
    void noteCaptureForReplay();
    /// pom2::hostIoEpoch() as last RECONCILED with the barriers
    /// (HostIoEpoch.h: bytes exchanged with a peer, and host input). The
    /// rule has three parts.
    ///   * WHILE THE MACHINE RUNS, the capture at the end of each frame
    ///     reconciles: an exchange made during the frame puts a barrier on
    ///     that capture.
    ///   * WHEN IT STOPS inside a frame, nothing has captured yet: an epoch
    ///     that moved between the last reconciliation and the stop
    ///     (hostIoAtStop_, written by setMode without the lock — hence an
    ///     atomic) means something arrived in a span no frame covers, and
    ///     the way back is closed until the machine has run on.
    ///   * WHAT ARRIVES WHILE IT STANDS STILL has changed no past, and
    ///     closes nothing: the pointer crossing the Apple II screen on its
    ///     way to the Debugger must not grey Step Back out. It counts from
    ///     the moment the machine EXECUTES with it: right before a step, and
    ///     before the first slice of a run, reconcileOutsideBeforeExecuting
    ///     captures a frame of the machine as it stands — new input
    ///     included — and puts the barrier on it. So the way back stays
    ///     open down to that point, and not across it. A step that itself
    ///     exchanges a byte is reconciled the same way when it ends
    ///     (reconcileOutsideAfterStep).
    /// Every frame restores the input it was captured with: the mouse
    /// cards' machine side in the snapshot, their host side (pointer,
    /// button, banked motion), the keyboard's and the game port's in
    /// keyboardAtFrame_.
    uint64_t hostIoSeen_ = 0;
    std::atomic<uint64_t> hostIoAtStop_{0};
    std::atomic<bool> resumedFromStop_{false};   ///< setMode: Stopped -> Running
    void reconcileOutsideBeforeExecuting();
    void reconcileOutsideAfterStep(uint64_t epochBeforeStep);
    /// Cycle a Run Back paused on (its budget ran out): the next one must
    /// still test the boundary it stands on, which no replay has probed.
    uint64_t runBackPausedAt_ = ~uint64_t(0);
    /// The keyboard and the game port as each rewind frame found them,
    /// keyed by the frame's cycle stamp. The latch, its strobe and the held
    /// keys, the paddle values, the buttons and the Apple keys are NOT in
    /// the machine snapshot, and a replay that reads `$C000` or `$C061`
    /// must see what the original run saw. Six bytes of game port, then the
    /// keyboard's own state, then each card's own host input (a mouse's
    /// pointer, button and banked motion: SlotPeripheral::appendReplayInput).
    /// Layout at rememberKeyboardForFrame. Pruned to the ring.
    std::map<uint64_t, std::vector<uint8_t>> keyboardAtFrame_;
    void rememberKeyboardForFrame();
    /// restoreFrameLocked, plus the keyboard, the game port and the cards' own
    /// host input (a mouse's pointer) that frame had.
    bool restoreFrameForReplay(size_t frame);
    /// After a landing or an abandon: every mouse whose host side is not
    /// at `x`/`y`/`button` (the live pointer, lastHostMouse_) is seeded with
    /// it, no motion; a change counts as input (noteHostIo).
    static void reseatHostMice(SlotBus& bus, uint8_t x, uint8_t y, bool button);
    /// What a replay must arrive on, to be believed: the processor and the
    /// 64 KiB it sees, as they stood when the verb was asked. A rewind
    /// frame does not hold everything that steers the machine — the host's
    /// time read by a clock card, a timer's phase, a sub-tick of an
    /// accelerated bus clock — and no list of barriers can promise to have
    /// fenced them all. So the replay is CHECKED: run from the frame to the
    /// present, it must stand on this exactly, or it took another path and
    /// the verb is given up.
    /// A card with its own processor (one that has a replay pacing,
    /// SlotPeripheral::appendReplayPacing) is witnessed too: its pacing and
    /// its whole blob. Its Z80 or 65C02 can stray where the 6502 sees
    /// nothing — registers, its own RAM — and the next calls to it would
    /// then not be the original's.
    /// And the RAM behind the CPU's view (witnessRam): the main 64 KiB with
    /// the language card's banks, and on a //e the aux 64 KiB with its own —
    /// what the 6502 wrote where it does not read now (RAMWRT, a language
    /// card write-enabled under ROM), and the Premium SoftCard's Z80, which
    /// runs in the aux RAM. Its card's own DRAM is in the card's blob.
    /// A RamWorks card's other banks go in as one digest of their backing
    /// store, and a RAM card without a processor (Saturn, Slinky) as what
    /// it gives SlotPeripheral::appendReplayWitness: its switches and a
    /// digest of its RAM. Copying megabytes twice a frame is what Run Back
    /// could not afford; a digest reads them at memcpy speed. Every other
    /// card with state a program reads back later, or that chooses what the
    /// machine shows or plays, gives the same hook the part of its blob
    /// that only machine time and the guest move (a 6522's timers, a NIC's
    /// registers, a mouse MCU's RAM) — never what the host feeds it.
    struct ReplayWitness {
        uint64_t cycle = 0;
        double phase = 0.0;                ///< dmaPhaseNow
        uint16_t pc = 0;
        uint8_t a = 0, x = 0, y = 0, p = 0, sp = 0;
        std::vector<uint8_t> memory;
        M6502::IrqPoll irqPoll = M6502::IrqPoll::Live;
        std::vector<uint8_t> ram;          ///< witnessRam
        std::vector<uint8_t> processors;   ///< witnessProcessors
    };
    void witnessRam(std::vector<uint8_t>& out) const;
    void witnessProcessors(std::vector<uint8_t>& out) const;
    ReplayWitness witnessNow() const;
    bool standsOn(const ReplayWitness& witness) const;
    /// Put the machine `instructions` instructions after rewind frame
    /// `frame`, as the live state. `framePhase` is dmaPhaseNow() as that
    /// frame restores (the caller has just restored it): the video log's
    /// run-up must end on the frame's cycle AND that phase. False when the
    /// frame did not restore.
    bool landAfterReplay(size_t frame, long instructions, double framePhase);
    void beginReplay();
    /// The verb's mutes are gone: each card's onReplayEnded, once per replay.
    void noteReplayEnded();
    bool replayStarted_ = false;
    // Host input recording (EmulationController_Input.cpp).
    std::shared_ptr<InputJournalState> inputJournal_ = makeInputJournalState();   // kept for life: Memory's tap points at it
    std::atomic<bool> inputRecordingWaiting_{false};
    std::atomic<bool> inputRecordingHeld_{false};   ///< putBackInputRecording
    std::vector<uint8_t> inputRecordingSession_;   // under stateMutex
    std::atomic<bool> inputPlaybackDiverged_{false};
    HostMouseInput lastHostMouse_;   // under stateMutex: lastHostMouseLocked
    /// At the start of every CPU slice and step: a recording applies the
    /// inputs that waited and stamps them; a playback applies what falls on
    /// this cycle, checks the fingerprints and returns the slice cut to the
    /// next entry. One pointer test when neither runs.
    int inputSliceLocked(int chunk);
    void applyJournalInputLocked(const pom2::InputEvent& e);
    void noteResetForInputJournalLocked(pom2::InputEvent::Kind kind);
    void noteClockForInputJournalLocked(double hz, double stockHz, double machineHz, double ratio);
    void applyClockLocked(double hz, double stockHz, double machineHz, double mul);
    double stockClockHz() const;   // EmulationController_Clock.cpp
    void hardResetLocked();   // EmulationController_Reset.cpp
    void softResetLocked();
    void coldBootLocked();
    void suspendDriveSounds(bool on);   // FloppySoundDevice::setSuspended, both form factors
    uint64_t abandonedAt_ = ~uint64_t(0);   // cycle of the last abandoned replay (its reason)
    bool abandonedReachedOutside_ = false;
    uint64_t outsideEpoch() const;
    std::chrono::milliseconds runBackBudget_{800};
    bool cardHoldsHostConnection() const;
    /// The rewind frame holding the machine as it stands NOW — captured if
    /// the ring has none stamped at this cycle — so that a replay given up
    /// goes back to exactly this state. May evict the oldest frame: take
    /// every other index afterwards.
    size_t capturePresent();
    /// Replay until the machine reaches `cycle` and, in that cycle, the
    /// bus masters' `phase` (dmaPhaseNow), adding to `count`. False when the
    /// machine stopped advancing or the replay ran away.
    bool replayTo(uint64_t cycle, long& count, double phase = 0.0);
    /// Give a replay up: the machine exactly as `presentFrame` holds it,
    /// and the ring emptied if the replay wrote to a medium. Always false
    /// (the verb's result).
    bool abandonReplay(size_t presentFrame, uint64_t epochBefore,
                       const pom2::Debugger::Hit& stopBefore);
    /// Last `pom2::mediaWriteEpoch()` value the ring was reconciled against
    /// — see noteMediaWrite().
    uint64_t rewindMediaEpoch_ = 0;
    std::atomic<uint64_t> debuggerStops_{0};
    std::unique_ptr<pom2::Debugger> debugger_;

    std::atomic<Mode> mode{Mode::Stopped};
    /// EFFECTIVE budget the worker reads every frame.
    std::atomic<int>  cyclesPerFrame{POM2_TIMING_NTSC.cyclesPerFrame};
    std::atomic<double> cpuClockHz_{ static_cast<double>(POM2_CPU_CLOCK_HZ) };
    std::atomic<double> machineCpuClockHz_{ static_cast<double>(POM2_CPU_CLOCK_HZ) };
    /// The machine's own CPU clock for a requested budget (STORAGE-015):
    /// `pacedHz` with the speed menu's pacing taken out. MAX is already
    /// unpaced (1.2); every other budget — x1, x2, x4, slow motion, a
    /// --speed or AI budget, a headless run's last short slice — is host
    /// pacing, and the machine's CPU is the standard's crystal times the
    /// accelerator `mul`. At exactly one video frame that is `pacedHz` bit
    /// for bit (the budget ratio is 1.0), so k is exactly 1 there. Until
    /// 2026-12-02 a budget within 1 % of a frame also kept `pacedHz`, for
    /// the legacy 17045 / 20313 defaults gone since 2026-11-07: a budget of
    /// 17 100 then moved every card's machine clock 0.4 % off the beam, the
    /// 6522s and the platter included, which the guest could measure.
    static double machineCpuHz(const VideoTiming& vt, int requestedBase,
                               double pacedHz, double mul)
    {
        if (requestedBase <= 0 || requestedBase == 1'000'000) return pacedHz;
        return static_cast<double>(vt.cpuClockHz) * mul;
    }
    /// Budget to fall back to when the turbo override lifts. Kept in step
    /// with `cyclesPerFrame` by setCyclesPerFrame; see setTurboOverride.
    std::atomic<int>  baseCyclesPerFrame_{POM2_TIMING_NTSC.cyclesPerFrame};
    std::atomic<bool> turboActive_{false};
    // Budget and video-frame length when the last non-normal speed was left.
    int lastNonNormalBudget_ = 0;
    int lastNonNormalFrame_ = 0;
    void setBaseBudgetLocked(int budget, int frame);
    void muteUnpacedSound(int frame);   // MAX is silent; `frame`: the standard's cycles
    /// Serialises base and override changes and guards the remembered speed.
    /// A leaf lock, never held with
    /// another one taken inside, and not `stateMtx`: the worker reads the
    /// atomics without it. Separate stores raced: the UI's turbo exit loaded
    /// the old base, an AI `/speed` stored base = n and cyclesPerFrame = n,
    /// then the turbo exit stored the old base over it — the machine ran at
    /// the old speed while `/speed` had replied n.
    std::mutex pacingMtx_;
    /// The machine-rebuild gate (beginMachineRebuild). `rebuildMtx_` makes
    /// setMode's check-and-store atomic against the gate's raising, so a
    /// resume that read "no rebuild" cannot store Running after the
    /// rebuild's stop() has parked the worker. A leaf lock as well: setMode
    /// takes nothing under it but the audio device's suspend flag.
    std::function<void()> eject35CommitHook_;   ///< setEject35CommitHook
    std::mutex        rebuildMtx_;
    std::atomic<bool> machineRebuilding_{false};
    bool              runDeferredByRebuild_ = false;   ///< under rebuildMtx_
    bool              stopDecidedByHolds_ = false;     ///< under rebuildMtx_ (releaseMachineHold)
    int               machineHolds_ = 0;               ///< under rebuildMtx_ (holdMachine)
    bool              runOwedToHolds_ = false;         ///< under rebuildMtx_
    /// setMode's body; `refuseRun` makes a Running asked during a rebuild a
    /// refusal (false) instead of a deferral (trySetRunning).
    /// `keepDeferredRun`: a Stopped that leaves a deferred run standing
    /// (stopForRebuild).
    bool setModeGated(Mode m, bool refuseRun, bool keepDeferredRun = false);
    /// stop()'s wait: block until the worker has parked.
    void waitUntilParkedHard();
    std::atomic<SessionLoadPath> lastSessionLoad_{SessionLoadPath::None};
    // Worker tick interval (ns): one video frame at the standard's clock,
    // 19 968 000 PAL / 16 651 560 NTSC (pom2FrameIntervalNs, CpuClock.h).
    std::atomic<int64_t> frameIntervalNs{pom2FrameIntervalNs(POM2_TIMING_NTSC)};
    /// Wall-clock of the previous `tickFrame()` (single-threaded / WASM
    /// path only). Used to scale the per-call CPU budget by the time that
    /// actually elapsed, since the browser calls us once per DISPLAY
    /// refresh rather than once per emulated frame. Zero-initialised =
    /// "no previous tick", which runs one nominal budget.
    std::chrono::steady_clock::time_point lastTickWall_{};
    std::atomic<VideoStandard> videoStandard_{VideoStandard::NTSC};
    std::atomic<int>  stepsPending{0};   // queued single-step count (Step mode)
    /// The machine-time device (setMachineTimeDevice). stateMtx.
    pom2::MachineTimeDevice* timeDevice_ = nullptr;
    /// A chunk is at most this many CPU cycles and ends on that grid of the
    /// absolute counter (the IWM's drive-disable pulse, runCpuSlice). The
    /// accelerator's multiplier is read at every slice start, and every
    /// change of speed ends a slice where it happens (Memory::
    /// requestSliceEnd, cyclesToAcceleratorChange): until 2026-11-30 a slow
    /// window that opened mid-chunk took effect where the host's pacing had
    /// cut the tick, so the beam and bus clocks mapped the same CPU cycles
    /// differently at x1 and x2 (`pacing_invisible`). stateMtx.
    static constexpr int kClockSampleCycles = 4096;
    double   chunkMultiplierLocked();
    int      chunkCyclesLocked(double remainCpu) const;
    std::atomic<bool> exitRequested{false};
    // True while the worker is idling in the Stopped CV wait. The rewind
    // transport and stop() wait on this so a UI-thread restore / profile
    // rebuild can't be overrun by an in-flight Running frame. The Running
    // branch re-checks `mode` between 4096-cycle chunks, so the worker
    // parks within ~one chunk of a Stopped request.
    std::atomic<bool> workerParked_{false};
    // True between the moment start() spawns the worker and the moment its
    // body returns. A thread that DIED inside the exception barrier is still
    // `joinable()`, so `worker.joinable()` alone cannot tell "already running"
    // from "already dead" — see ensureWorkerThread().
    std::atomic<bool> workerAlive_{false};
    /// Guards the `worker` object itself (spawn, reap, join, joinable): a
    /// resume on the UI, AI or CLI thread may revive a dead worker. A leaf
    /// lock: the worker never takes it (it is alive, so ensureWorkerThread
    /// returns before locking), and nothing is taken under it.
    std::mutex workerThreadMtx_;
    /// Spawn the CPU worker when none was started (`spawnFirst`, start()),
    /// or reap one that DIED in the exception barrier and spawn its
    /// replacement (start() and every resume, setModeGated / runAfterBoot).
    /// No-op under Emscripten, while the worker is alive, and after the
    /// destructor began. EmulationController_Reset.cpp.
    void ensureWorkerThread(bool spawnFirst);
    /// A worker thread was started (alive or dead) — the park waits need one.
    bool workerThreadStarted();
    static constexpr uint64_t kNoScrubCycle = UINT64_MAX;
    std::atomic<uint64_t> scrubCycle_{kNoScrubCycle};
    std::atomic<int>      lastBootSlot_{0};
    // setMode queues a cut without taking stateMtx. A cycle stamp stays
    // valid if a cap change evicts frames and shifts their indices.
    std::atomic<uint64_t> rewindCutCycle_{kNoScrubCycle};
    void applyPendingRewindCutLocked();   // stateMtx held
    void captureRewindLocked();   // stateMtx held

    pom2::StateMutex        stateMtx;   // fair to the UI: StateMutex.h
    std::condition_variable_any wakeCv;
    std::atomic<uint32_t>   machineId_{0};
    std::thread             worker;

    /// One CPU budget slice under stateMutex: normally M6502::run, but
    /// while a slot card claims DMA bus mastery (SoftCard Z80 — see
    /// SlotPeripheral::dmaActive) the slice is handed to the card's
    /// processor instead. The 6502 yields mid-chunk on the hand-over
    /// (the card calls M6502::stop() from its toggle write), so the
    /// swap takes effect at the next instruction boundary, not the next
    /// 4096-cycle chunk. Budget + return value stay in 6502 cycles in
    /// both branches (the card converts its own clock — emuCycles never
    /// leaves the 6502 domain).
    int  runCpuSlice(int chunk);
    /// Park the machine after a debugger stop. Called from runCpuSlice with
    /// `stateMutex` held.
    void noteDebuggerStop();
    /// One single-instruction step of the current bus master: the DMA
    /// claimant's processor when a card owns the bus (SoftCard Z80),
    /// else the 6502. All Step verbs (debugger, CLI --step, AI /step)
    /// route through this so stepping can't run parked-6502 code that a
    /// DMA-halted CPU would never execute.
    void stepBusMaster();
    void workerLoop();
    void waitUntilParked();      // block (bounded) until workerParked_ is set
    void flushAudioForRewind();  // → flushAudioForTimeJump (rewind callers)
    // The cassette recording follows the restored frame (CASSETTE-002).
    void rewindTapeTo(size_t index);   // stateMtx held, after flushAudioForRewind
    /// rewind_.restore with the accelerator clock the frame was captured at
    /// fanned out first, the one way any verb restores a frame. stateMtx held.
    bool restoreFrameLocked(size_t index);
    /// A transport verb about to change what the guest reads at $C060 ends
    /// a host input recording or playback (none can replay it). stateMtx held.
    void noteTapeOperatedLocked();
};

namespace pom2 {

/// RAII handle over `EmulationController::stateMtx` that also *carries* the
/// emulated state.
///
/// The invariant that mutex exists for — "never touch Memory or the CPU off
/// the worker thread without holding it" — was otherwise enforced by nothing
/// but care, across ~120 call sites in the UI, the AI control server and the
/// CLI runner, none of which run on the worker thread. Reaching the state
/// *through* the lock welds the two: there is no way to spell `st.memory()`
/// without having taken the lock to obtain `st`, and no way to keep the
/// reference past the unlock without deliberately storing it.
///
///     auto st = controller->lockState();
///     st.memory().memWrite(0x300, 0xEA);
///     st.cpu().setProgramCounter(0x300);
///
/// **Non-recursive.** `stateMtx` wraps a plain `std::mutex`, so a second
/// `lockState()` on a thread that already holds one deadlocks. A helper that
/// needs the state but runs from both locked and unlocked callers must NOT
/// lock for itself — it takes a `const StateAccess&` and lets the caller
/// prove ownership by passing its handle. `MainWindow::plugSlotsFromSettings`
/// is that shape, and the reason this class is a namespace-scope type rather
/// than a member of EmulationController: `MainWindow.h` deliberately stays
/// outside the EmulationController include cone (see the note on
/// `MainWindow::emul()`), and only a non-nested class can be forward-declared
/// there.
class StateAccess
{
public:
    Memory& memory() const { return ctl_->mem; }
    M6502&  cpu()    const { return ctl_->processor; }

    StateAccess(StateAccess&&) noexcept            = default;
    // Never reassigned: a member-wise move would end the old handle's media
    // deferral (below) before its lock.
    StateAccess& operator=(StateAccess&&)          = delete;
    StateAccess(const StateAccess&)                = delete;
    StateAccess& operator=(const StateAccess&)     = delete;

private:
    friend class ::EmulationController;
    explicit StateAccess(EmulationController* c)
        : ctl_(c), lk_(c->stateMtx) {}

    EmulationController*         ctl_;
    /// A mounted image's claim dropped under this lock (an eject, a swap, a
    /// card torn down) is released only once the lock is: declared BEFORE
    /// `lk_`, so it is destroyed after it (MediaFileLock.h).
    pom2::DeferMediaFileReleases mediaReleases_;
    std::unique_lock<pom2::StateMutex> lk_;
};

/// The controller's machine-rebuild gate (beginMachineRebuild), raised for
/// one rebuild — a profile switch, a slot rebuild — and lowered on every way
/// out of it, an exception from a hook included, or the gate would refuse
/// every later run request for good. Take it with no lock held; it takes
/// only the controller's leaf `rebuildMtx_`.
class MachineRebuildGate
{
public:
    explicit MachineRebuildGate(EmulationController& c) : c_(c) { c_.beginMachineRebuild(); }
    ~MachineRebuildGate() { if (up_) c_.endMachineRebuild(); }
    MachineRebuildGate(const MachineRebuildGate&) = delete;
    MachineRebuildGate& operator=(const MachineRebuildGate&) = delete;
    /// True when a run was asked for while the gate was up.
    bool lower() { up_ = false; return c_.endMachineRebuild(); }

private:
    EmulationController& c_;
    bool up_ = true;
};

} // namespace pom2

inline pom2::StateAccess EmulationController::lockState()
{
    return pom2::StateAccess(this);
}

#endif // POM2_EMULATION_CONTROLLER_H
