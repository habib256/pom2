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

// EmulationController_TimeTravel — the debugger's two backward verbs, Step
// Back and Run Back (2026-11-27), built on the rewind ring.
//
// A 6502 cannot run backwards, and POM2 does not log what every instruction
// overwrote. What it has is the rewind ring: the whole machine once per video
// frame. So "one instruction back" is: restore the newest frame before now,
// then re-execute forward to the instruction before this one. The replay is
// counted, not timed — run to the present counting instructions, restore
// again, run one fewer — so it lands on an instruction boundary whatever the
// instruction lengths are. "Reaching the present" is the cycle counter AND,
// inside that cycle, the bus masters' phase (dmaPhaseNow): a card Z80 can
// retire several instructions in one cycle (the ALS card at 6 MHz on its own
// RAM), each a Step of its own since 2026-12-04. The landing's run-up (the
// frames re-executed to rebuild the video log) ends on its frame's position
// the same way, cycle and phase (landAfterReplay).
//
// THE REPLAY IS CHECKED. Before anything, the present is witnessed (the
// processor, the cycle, the 64 KiB the CPU sees, the RAM behind that view,
// and the cards' own processors: ReplayWitness); the replay,
// run from the frame to the present, must stand on that exactly. If it does
// not — a rewind frame does not hold everything that steers the machine —
// the verb is given up and the machine put back, from the frame captured on
// the way in. So what follows is why a replay is USUALLY exact; the check is
// why a wrong one is never landed on.
//
// What that rests on, and where it stops being exact:
//   * The replay is the machine's own code, so it reproduces a frame only
//     as far as the frame was DETERMINISTIC from its snapshot. Host input
//     is what breaks that — a key, a paddle, a mouse movement arriving
//     while the machine ran — so it is a replay barrier too (HostIoEpoch.h,
//     and hostIoSeen_ in the header for the rule): no replay is made across
//     one. And a frame is restored with the input it was captured with,
//     the keyboard included (keyboardAtFrame_), and the three mice's host
//     side (the pointer, the button, motion banked and not yet polled:
//     SlotPeripheral::appendReplayInput) — so a pointer moved over the
//     screen while the machine stood still is not polled by the replay,
//     and motion banked at a frame drains into the next one as it did.
//     What is left unreproduced is input no device reports: the 4play,
//     SNES MAX and joyport contacts. [F] Settled by: those devices counting
//     their changes as the others do.
//   * A card's own processor (a Z80 card, the Workstation Card's 65C02)
//     runs on with what it owes the 6502's time between two slices; the
//     frame records that beside the card's blob (PACEn, MachineSnapshot.h),
//     so a replay runs it as the original run did and not up to an
//     instruction ahead.
//   * No frame, no way back: the ring must be recording (Rewind panel) and
//     hold a frame older than now. A write a rewind cannot undo — block
//     device, 3.5", WOZ, printed output — empties the ring (CLAUDE.md), so a
//     step back never crosses one.
//   * The frames after the one replayed from are dropped, as a rewind "resume
//     here" drops them: the future is made again by running.
//
//   * A replay EXECUTES the guest's code again. Inside the machine that is
//     harmless — the landing restores the frame and replays only up to the
//     landing point. A byte the guest exchanged with the OUTSIDE is not: a
//     serial peer, a network or a MIDI port cannot be rewound. The cards
//     with a host side count their exchanges (HostIoEpoch.h) and no replay
//     crosses one: it is a replay barrier like a reset, and an exchange
//     made since the last captured frame closes the way back until the
//     machine has run on. A replay that reaches the outside all the same
//     (it left the original's path) is abandoned — and a medium it would
//     have written is left as it was (pom2::replayWithholdsMediaWrite,
//     Block512Backing.h): the abandon restores the machine, never a medium.
//
//   * An accelerator's speed (Zip Chip, TransWarp, FASTChip, the //c+) is
//     read by the worker at every slice start and not at all by a replay,
//     which keeps the ratio its frame was captured with. A replay ACROSS a
//     change of speed would put the beam elsewhere than the original run
//     did, so none is made (owner's ruling, 2026-11-27): the cycle of the
//     change is a barrier (`replayBarriers_`), the history ends there for
//     both verbs, and their buttons grey out saying so. At a
//     constant speed, accelerated or not, the replay is exact.
//
// The debugger is told it is reading the past (`Debugger::setReplaying`): no
// pass is counted, and none of its hook's methods is called — the CPU is
// stepped directly — so a trace file, the profile and the 6502 OS-call
// traces see nothing of the replay; the cards' own trace lines (Disk II
// head, a card Z80's BDOS calls) are muted for its length
// (`OsCallTrace::setMuted`). The hook stays ATTACHED all the same, because
// `M6502::step` reads its presence: with a hook an interrupt entry is a step
// of its own, ending on the handler's first instruction; without one the
// entry and that instruction are a single step, and a breakpoint on a
// handler's first instruction — the usual place for one — would sit inside
// a step where no replay could see it or land on it.
//
// The memory heatmap records nothing of a replay either (HeatReplayMute,
// MemoryHeatmap.h), for the whole verb: the counting replays, the landing
// run-up, the landing and the abandon path. Memory would have fed it every
// replayed access as a live one — opcode fetches filed as data reads under a
// stale PC (the hook that marks execution is not called), the older frame's
// clock clearing the map, replayed $C066-$C069 marks reaching its
// CycleMonitor. Landed, the clock is earlier than the map's newest stamp:
// it restarts at the next access, as after any rewind. Abandoned, the
// machine is back at the present and the map is as it was. A Mockingboard
// music capture keeps the replay out too (HostReplayMute), and records the
// registers where the verb left the machine once it is over (noteReplayEnded).

#include "EmulationController.h"

#include "Debugger.h"
#include "Block512Backing.h"
#include "HostIoEpoch.h"
#include "Logger.h"
#include "HeatReplayMute.h"
#include "SlotPeripheral.h"

#include <chrono>
#include <cstring>
#include <mutex>

namespace {
/// A replay is bounded twice. It stops when the machine no longer advances
/// (a halted CPU), and at this many instructions — a hundred emulated
/// seconds of them — so that a replay that lost its way cannot spin for ever
/// under the state lock. Either is a failure, reported as one.
constexpr long kReplayInstructionCap = 50'000'000;
}

// Everything a replay must not touch, as one number: the media-write epoch
// (a rewind may not cross a write to a file) and the host-I/O epoch (bytes
// to or from a peer). Either moving during a replay means it left the path
// the original run took.
uint64_t EmulationController::outsideEpoch() const
{
    return pom2::mediaWriteEpoch().load(std::memory_order_acquire) +
           pom2::hostIoEpoch().load(std::memory_order_relaxed);
}

void EmulationController::replayOne()
{
    if (SlotPeripheral* dma = mem.slotBus().dmaClaimant()) {
        debugger_->runAsBusMaster([&] { return dma->dmaStepOne(); });
    } else {
        (void)processor.stepDebugged();   // the same NMI hold as the recorded run
    }
}

double EmulationController::dmaPhaseNow() const
{
    // Every card, not only the one holding the bus: a card's phase stays
    // where it was while the 6502 runs, so the sum only grows within a cycle
    // and a hand-over moves no position backwards.
    double phase = 0.0;
    for (int s = 0; s < SlotBus::kSlotCount; ++s)
        if (const SlotPeripheral* card = mem.slotBus().peripheral(s)) phase += card->dmaPhase();
    return phase;
}

bool EmulationController::cardHoldsHostConnection() const
{
    for (int s = 0; s < SlotBus::kSlotCount; ++s)
        if (const SlotPeripheral* card = mem.slotBus().peripheral(s))
            if (card->holdsHostConnection()) return true;
    return false;
}

void EmulationController::applyPendingRewindCutLocked()
{
    const uint64_t cycle = rewindCutCycle_.exchange(kNoScrubCycle);
    if (cycle == kNoScrubCycle) return;
    // A scrub left by Play or Step (setMode) resumes like the panel's
    // rewindEndAndResume: on the frame's state but the LIVE keyboard and
    // pointer (rewindSeek restores neither), so no replay may start on that
    // frame, and the abandoned future's barriers go with it. Without this a
    // Step Back after a toolbar Play replayed from the frame with the input
    // it recorded, and was given up blaming "host time or a timer's phase"
    // (bug hunt 2026-12-22). Applied whether or not the ring still holds a
    // future to cut: the frame left on is the same.
    rebaseReplayBarriers(cycle);
    if (rewind_.empty() || rewind_.newestCycle() <= cycle) return;
    if (cycle < rewind_.oldestCycle()) rewind_.clear();
    else rewind_.truncateAfter(rewind_.indexForCycle(cycle));
}

bool EmulationController::restoreFrameLocked(size_t index)
{
    if (index >= rewind_.size()) return false;
    // The accelerator's multiplier is the controller's, in no blob, and the
    // cards take their records against it (rates, the bus tick, an edge
    // still to come). A frame from before a speed change used to be restored
    // under the speed of now; the next slice then rescaled what had just
    // been put back (bug hunt 2026-12-23). A session does the same
    // (SessionSnapshot.h, SessionClock). No replay barrier and nothing in an
    // input recording: this is no change of speed, it is the frame's own.
    const double mul = rewind_.infoAt(index).clockMultiplier;
    if (mul > 0.0 && (mem.slotBus().cardClockMultiplier() != mul || mem.videoClockRatio() != 1.0 / mul)) {
        const double stock = stockClockHz();
        applyClockLocked(stock * mul, stock, machineClockHzAt(mul), mul);
    }
    return rewind_.restore(index, processor, mem);
}

void EmulationController::rewindTapeTo(size_t index)
{
    // After flushAudioForRewind: its resetForTimeJump re-bases the deck's
    // clock, which rewindRecordingTo then places relative to the frame.
    if (tape) tape->rewindRecordingTo(rewind_.infoAt(index).sideMark);
}

void EmulationController::rebaseReplayBarriers(uint64_t cycle)
{
    // The machine was set back to a frame at `cycle` and its future dropped
    // (Rewind panel ▸ Play, or a scrub left by any other Play or a Step:
    // applyPendingRewindCutLocked): the barriers of that future are gone with it —
    // left in, addReplayBarrier (which only appends) swallowed every new one
    // until the cycle counter caught up. And this frame resumes with the
    // LIVE keyboard and pointer, not the ones it recorded: no replay starts
    // on it.
    while (!replayBarriers_.empty() && replayBarriers_.back() > cycle) replayBarriers_.pop_back();
    addReplayBarrier(cycle + 1);
}

void EmulationController::addReplayBarrier(uint64_t cycle)
{
    // Ascending, no duplicates. An event behind the newest barrier cannot
    // be recorded later than it happened: the list only grows at its end.
    // With no frame to bind (Rec off — the default — or an empty ring) only
    // the newest barrier can ever matter: every frame captured later stands
    // after it, and re-enabling drops the old frames. Without this the list
    // grew by one entry per reset, speed change or resume after input, for
    // as long as the session ran with Rec off.
    if (rewind_.empty() || !rewind_.enabled()) replayBarriers_.clear();
    if (replayBarriers_.empty() || replayBarriers_.back() < cycle) replayBarriers_.push_back(cycle);
}

uint64_t EmulationController::replayBarrierFor(uint64_t present) const
{
    for (size_t i = replayBarriers_.size(); i-- > 0;)
        if (replayBarriers_[i] <= present + 1) return replayBarriers_[i];
    return 0;
}

void EmulationController::noteCaptureForReplay()
{
    const uint64_t now = mem.getCycleCounter();
    bool onThisFrame = false;
    // Barriers the machine is not past: time went back (a scrub resumed, a
    // counter restarted), or an event on this very cycle — the frame about
    // to be captured comes AFTER it and replaces the one captured before.
    while (!replayBarriers_.empty() && replayBarriers_.back() > now) {
        replayBarriers_.pop_back();
        onThisFrame = true;
    }
    // Bytes exchanged with a peer, or input, during the frame just run.
    if (const uint64_t io = pom2::hostIoEpoch().load(std::memory_order_relaxed); io != hostIoSeen_) {
        hostIoSeen_ = io;
        onThisFrame = true;
    }
    if (onThisFrame) addReplayBarrier(now);
    // Nothing older than the ring can bind a frame of it.
    if (!rewind_.empty()) {
        const uint64_t oldest = rewind_.oldestCycle();
        size_t drop = 0;
        while (drop < replayBarriers_.size() && replayBarriers_[drop] <= oldest) ++drop;
        replayBarriers_.erase(replayBarriers_.begin(), replayBarriers_.begin() + static_cast<std::ptrdiff_t>(drop));
    }
}

size_t EmulationController::rewindFrameBefore(uint64_t cycle) const
{
    const uint64_t barrier = replayBarrierFor(cycle);
    for (size_t i = rewind_.size(); i-- > 0;) {
        const uint64_t stamp = rewind_.infoAt(i).cycle;
        if (stamp >= cycle) continue;
        // The newest frame before `cycle` — a start only on this side of
        // the barrier that binds it (older frames are further still).
        return stamp >= barrier ? i : pom2::RewindBuffer::kNoFrame;
    }
    return pom2::RewindBuffer::kNoFrame;
}

bool EmulationController::debugCanStepBack(const char** why) const
{
    const char* reason = nullptr;
    if (mode.load() != Mode::Stopped)
        reason = "The machine is running: stop it first.";
    else if (inputJournalMode() != InputJournalMode::Off)
        reason = "Host input is being recorded or played back: going back would\n"
                 "leave the recording. Stop it first.";
    else if (!rewind_.enabled())
        reason = "The rewind is not recording: tick Rec here (or Record in the\n"
                 "Rewind panel), then run - going back needs its history.";
    else if (rewindScrubbing())
        // The Rewind panel's cursor stands on a frame of the past, with the
        // frames after it still in the ring: a replay from here would land
        // in that future. Resuming (Play) makes this frame the present.
        reason = "The Rewind panel is scrubbing: press Play there (or leave the\n"
                 "scrub) first - Step Back goes back from the present.";
    else if (rewind_.empty())
        reason = "No history yet: the rewind has just started recording. Run on.";
    else if (pom2::mediaWriteEpoch().load(std::memory_order_acquire) != rewindMediaEpoch_)
        reason = "Something a rewind cannot undo happened (a disk image was written\n"
                 "or saved, or something was printed): the history ends here.";
    else if (hostIoAtStop_.load(std::memory_order_relaxed) > hostIoSeen_)
        reason = "Something reached the machine from outside while it ran, after the\n"
                 "last recorded frame - a key, a mouse or joystick movement, or bytes\n"
                 "exchanged with a serial peer, the network or a MIDI port.\n"
                 "Re-executing cannot reproduce it. Run on: the way back reopens.";
    else if (cardHoldsHostConnection())
        reason = "A card holds something of the host's that is not in the machine's\n"
                 "state - an open connection (Uthernet II), frames or bytes received\n"
                 "and not yet read (Uthernet I, Super Serial Card): going back would\n"
                 "drop it or read it early.";
    else if (mem.pendingPasteSize() != 0)
        reason = "A paste is being typed into the machine: going back would\n"
                 "swallow part of it. Wait for it to finish, or cancel it.";
    else if (tape && tape->isPlaybackActive())
        reason = "A cassette is playing: going back would leave the tape ahead\n"
                 "of the machine. Stop the deck first.";
    else if (rewindFrameBefore(mem.getCycleCounter()) == pom2::RewindBuffer::kNoFrame &&
             abandonedAt_ == mem.getCycleCounter())
        // The barrier is the one abandonReplay raised, here: say what really
        // happened (it used to read as a reset or a key, which it was not).
        reason = abandonedReachedOutside_
            ? "The last attempt to go back was given up: re-executing the history\n"
              "reached the outside (a disk write, or bytes for the host). The\n"
              "machine is as it was. Run on: the way back reopens."
            : "The last attempt to go back was given up: re-executing the history\n"
              "did not lead back exactly here - something the rewind does not\n"
              "record steered the machine (host time read by a clock card, a\n"
              "timer's phase...). The machine is as it was. Run on: the way back\n"
              "reopens.";
    else if (rewindFrameBefore(mem.getCycleCounter()) == pom2::RewindBuffer::kNoFrame)
        reason = replayBarrierFor(mem.getCycleCounter()) != 0 &&
                 rewind_.oldestCycle() < mem.getCycleCounter()
            ? "Something happened here that re-executing the frame before it would\n"
              "not reproduce: a reset, a change of an accelerator's speed, a key or\n"
              "a mouse / joystick movement, bytes exchanged with the outside (serial,\n"
              "network, MIDI), or a change you made by hand (a byte in the Memory\n"
              "viewer, the PC). No way back across it: run on, and the history\n"
              "starts again."
            : "No history before this point: this is as far back as the rewind\n"
              "goes (it keeps the length set in the Rewind panel, 30 s by\n"
              "default - less with a large RamWorks - and restarts at a cold\n"
              "boot or a media write).";
    if (why) *why = reason;
    return reason == nullptr;
}

void EmulationController::beginReplay()
{
    replayStarted_ = true;                      // noteReplayEnded tells the cards
    processor.setDebugHook(debugger_.get());    // attached, never called: see the header
    debugger_->setReplaying(true);
    suspendDriveSounds(true);                   // no click burst from re-executed history
}

void EmulationController::noteReplayEnded()
{
    // A card that kept host-side output out of the replay (the Mockingboard's
    // music capture, HostReplayMute) records the machine as it now stands.
    if (!replayStarted_) return;
    replayStarted_ = false;
    for (int s = 0; s < SlotBus::kSlotCount; ++s)
        if (SlotPeripheral* p = mem.slotBus().peripheral(s)) p->onReplayEnded();
}

void EmulationController::suspendDriveSounds(bool on)
{
    if (floppy525) floppy525->setSuspended(on);
    if (floppy35)  floppy35->setSuspended(on);
}

bool EmulationController::replayTo(uint64_t cycle, long& count, double phase)
{
    while (mem.getCycleCounter() < cycle ||
           (mem.getCycleCounter() == cycle && dmaPhaseNow() < phase)) {
        const uint64_t before = mem.getCycleCounter();
        const double phaseBefore = dmaPhaseNow();
        replayOne();
        ++count;
        if ((mem.getCycleCounter() == before && dmaPhaseNow() == phaseBefore) ||
            count >= kReplayInstructionCap) return false;
    }
    return true;
}

bool EmulationController::landAfterReplay(size_t frame, long instructions, double framePhase)
{
    // The frame itself first, handled as a rewind "resume here" handles it:
    // audio and the debugger's per-timeline state follow the jump, the
    // cassette recording is cut to the frame, the abandoned future leaves
    // the ring and a scrub that was open is over. THEN the instructions up
    // to the landing point, so that what they toggle and record is kept —
    // done the other way round, the cut took the tape recorded between the
    // frame and the landing point with it, and whatever the replays before
    // this one had queued on the audio devices stayed queued.
    // FIRST, for the eye: a restore empties the video soft-switch log and
    // the published frame, so the Screen Inspector (and the screen itself,
    // for a program that flips pages mid-frame) would show the landing
    // point with no page flip above or below the beam. Re-executing the
    // two frames that lead to `frame` rebuilds that log; it is kept across
    // the restore below only if the run-up ends ON `frame`'s own position:
    // its cycle and, in that cycle, the bus masters' phase it was captured
    // at (`framePhase`). A card Z80 can retire several instructions in one
    // cycle (the ALS card's 6 MHz on its own RAM), so the cycle alone names
    // the first of them, and a frame standing on a later one would have been
    // reached early. (No frame a run-up can reach is such a frame today: a
    // tick's capture follows a slice, which ends on the first boundary at or
    // past its target, and the captures made between two Steps — input that
    // arrived while stopped, a Step that exchanged bytes with a peer — put a
    // replay barrier on their own cycle, which no run-up crosses. And with
    // the bus at its stock speed or faster, an instruction that touches the
    // Apple advances the cycle, so those that share one touch only the
    // card's RAM, never the log. The target makes the landing exact by
    // itself instead of resting on both.)
    // The machine's STATE still comes from `frame` itself.
    bool logRebuilt = false;
    {
        const uint64_t target = rewind_.infoAt(frame).cycle;
        const uint64_t barrier = replayBarrierFor(target);
        const uint64_t twoFrames = 2 * static_cast<uint64_t>(
            pom2VideoTiming(mem.videoStandard()).cyclesPerFrame);
        size_t from = frame;
        for (size_t i = frame; i-- > 0;) {
            if (rewind_.infoAt(i).cycle < barrier) break;       // no run-up across a barrier
            from = i;
            if (target - rewind_.infoAt(i).cycle >= twoFrames) break;
        }
        if (from != frame && restoreFrameForReplay(from)) {
            long count = 0;
            const uint64_t epoch = outsideEpoch();
            logRebuilt = replayTo(target, count, framePhase) && mem.getCycleCounter() == target &&
                         dmaPhaseNow() == framePhase;
            // A run-up that reached the outside took another path than the
            // original (a deterministic one cannot: what it would repeat is
            // fenced by a barrier, and it never starts before one) — and,
            // unlike the replay to the present, nothing checked it against a
            // recorded state. If it WROTE something a rewind cannot undo,
            // landing in the past would roll RAM back behind a write the
            // medium keeps: the one thing a rewind may never do (CLAUDE.md).
            // So nothing is landed: the caller sees outsideEpoch() moved and
            // takes the abandon path, which puts the present back and shows
            // the ring the write (abandonReplay). Nothing below has run yet —
            // the ring still holds the present, the debugger is still
            // replaying.
            if (outsideEpoch() != epoch) return false;
        }
    }
    mem.setKeepVideoLogOnRestore(logRebuilt);
    const bool ok = restoreFrameForReplay(frame);
    mem.setKeepVideoLogOnRestore(false);
    // A frame that does not restore (a corrupt ring — the encoder cannot
    // produce one, so this is defensive) may have been applied in part. Do
    // not land on it and do not cut the ring: the caller abandons, which
    // puts the present back. Until the bug hunt of 2026-12-03 the ring was
    // truncated and the verb returned on whatever state the failure left.
    if (!ok) return false;
    noteTimeJump(/*keepDebuggerMeasurements=*/true);   // the caller trims the history
    rewindTapeTo(frame);
    rewind_.truncateAfter(frame);
    scrubCycle_.store(kNoScrubCycle);
    rewindCutCycle_.store(kNoScrubCycle);
    processor.setDebugHook(debugger_.get());  // noteTimeJump re-synced it
    for (long i = 0; ok && i < instructions; ++i) replayOne();
    (void)processor.takeInterruptEntered();
    debugger_->setReplaying(false);
    suspendDriveSounds(false);                // the spindle as it stands at the landing
    debugger_->clearHit();                    // what the replay latched
    syncDebugHook();
    // The frame's keyboard said which keys were HELD then; the host holds
    // none of them now, and no release event is coming for them.
    // (That release counts as input, like anything arriving while the
    // machine stands still: it closes nothing until the machine executes
    // with it — reconcileOutsideBeforeExecuting.)
    // Input that arrived while stopped, BEFORE this verb, did not survive
    // it: the landing restored the frame's keyboard and game port. It is
    // not in this timeline, so it fences nothing (left counted, the next
    // Step put a barrier at the landing and a later Step Back was refused
    // for a key that never reached the machine). The release just below is
    // real, and counts.
    hostIoSeen_ = pom2::hostIoEpoch().load(std::memory_order_relaxed);
    // The keys, and the four modifier wires the frame restored (a held
    // Open-Apple released while stopped stayed down on Run: bug hunt
    // 2026-12-09).
    releaseHostLevels(mem);
    // The mice: the frame's host pointer and button were put back for the
    // replay (appendReplayInput); the host's are elsewhere now, and the GUI
    // sends nothing until the pointer moves or clicks again — a button
    // released while stopped stayed held, a drag went on. Same rule as the
    // keys just above.
    reseatHostMice(mem.slotBus(), lastHostMouse_.x, lastHostMouse_.y, lastHostMouse_.button);
    // Nor is a paste pending now (the verb is refused while one is): one the
    // frame held, cancelled or finished since, must not start typing again.
    // Applied, not offered to a recording: the jump ends that.
    pom2::InputEvent cancel;
    cancel.kind = pom2::InputEvent::Kind::CancelPaste;
    mem.applyInput(cancel);
    return ok;
}

void EmulationController::reseatHostMice(SlotBus& bus, uint8_t x, uint8_t y, bool button)
{
    // seedHostMouse, not routeHostMouse: the live counters become the
    // baseline WITHOUT the difference turning into motion. The motion routed
    // since the frame was the abandoned future's; the GUI's absolute cursor
    // sync moves the guest's pointer from where the landing put it, and
    // motion banked here as well would make it overshoot once. The button
    // is applied as the host holds it. A change counts as input arriving
    // while the machine stands still, like the key release: it closes
    // nothing until the machine executes with it (hostIoSeen_ in the header).
    bool changed = false;
    for (int s = 0; s < SlotBus::kSlotCount; ++s)
        if (SlotPeripheral* p = bus.peripheral(s); p && p->takesHostMouse() &&
                                                   !p->hostMouseStandsAt(x, y, button)) {
            p->seedHostMouse(x, y, button);
            changed = true;
        }
    if (changed) pom2::noteHostIo();
}

size_t EmulationController::capturePresent()
{
    const uint64_t now = mem.getCycleCounter();
    for (size_t i = rewind_.size(); i-- > 0;) {
        const uint64_t stamp = rewind_.infoAt(i).cycle;
        // A bus master inside a cycle (dmaPhaseNow) may stand past the frame
        // stamped on it, a Step or more later: capture the present instead,
        // which replaces that frame (RewindBuffer::capture drops the stamps
        // it reaches).
        if (stamp == now && dmaPhaseNow() == 0.0) {   // a tick's end, or a scrub's frame
            // The frame stands on this cycle, but input may have arrived
            // since it was captured (a key, the pointer, while stopped): an
            // abandoned replay puts the machine back from it, and must put
            // that input back too, not the input of the frame's capture.
            if (i + 1 == rewind_.size()) rememberKeyboardForFrame();
            return i;
        }
        if (stamp < now) break;
    }
    rewind_.capture(processor, mem, tape ? tape->recordMark() : 0);
    rememberKeyboardForFrame();
    return rewind_.size() - 1;
}

void EmulationController::rememberKeyboardForFrame()
{
    if (rewind_.empty()) { keyboardAtFrame_.clear(); return; }
    // Six bytes of game port, the keyboard's state behind its length (u32),
    // then each card's own host input — a mouse's pointer, button and
    // banked motion, which its snapshot leaves out (SlotPeripheral::
    // appendReplayInput) — as slot, length (u32), bytes. In memory only.
    std::vector<uint8_t>& state = keyboardAtFrame_[rewind_.newestCycle()];
    const auto gamePort = mem.sdkPaddleState();
    state.assign(gamePort.begin(), gamePort.end());
    const auto putLength = [&state](std::size_t at) {
        const uint32_t len = static_cast<uint32_t>(state.size() - at - 4);
        std::memcpy(state.data() + at, &len, sizeof len);
    };
    std::size_t at = state.size();
    state.resize(at + 4);
    mem.appendSdkKeyboard(state);
    putLength(at);
    for (int s = 0; s < SlotBus::kSlotCount; ++s) {
        const SlotPeripheral* card = mem.slotBus().peripheral(s);
        if (!card) continue;
        at = state.size();
        state.push_back(static_cast<uint8_t>(s));
        state.resize(at + 1 + 4);
        card->appendReplayInput(state);
        if (state.size() == at + 1 + 4) { state.resize(at); continue; }   // nothing of its own
        putLength(at + 1);
    }
    // Follow the ring: nothing older than its oldest frame, nothing newer
    // than its newest (a future the machine abandoned).
    keyboardAtFrame_.erase(keyboardAtFrame_.begin(), keyboardAtFrame_.lower_bound(rewind_.oldestCycle()));
    keyboardAtFrame_.erase(keyboardAtFrame_.upper_bound(rewind_.newestCycle()), keyboardAtFrame_.end());
}

bool EmulationController::restoreFrameForReplay(size_t frame)
{
    if (!restoreFrameLocked(frame)) return false;
    const auto found = keyboardAtFrame_.find(rewind_.infoAt(frame).cycle);
    if (found == keyboardAtFrame_.end()) return true;
    // The layout rememberKeyboardForFrame writes.
    const std::vector<uint8_t>& state = found->second;
    const auto lengthAt = [&state](std::size_t at, std::size_t& len) {
        if (at + 4 > state.size()) return false;
        uint32_t v = 0;
        std::memcpy(&v, state.data() + at, sizeof v);
        len = v;
        return at + 4 + len <= state.size();
    };
    constexpr std::size_t kGamePort = 6;
    std::size_t len = 0;
    if (!lengthAt(kGamePort, len)) return true;
    if (len > 0) {
        (void)mem.loadSdkPaddles(state.data(), kGamePort, /*apply=*/true);
        (void)mem.loadSdkKeyboard(state.data() + kGamePort + 4, len, /*apply=*/true);
    }
    // Each card's own host input, after its blob (restoreFrameLocked above):
    // a mouse polls, during the replay, what it polled during the frame.
    for (std::size_t at = kGamePort + 4 + len; at < state.size(); at += 1 + 4 + len) {
        const int slot = state[at];
        if (slot >= SlotBus::kSlotCount || !lengthAt(at + 1, len)) break;
        if (SlotPeripheral* card = mem.slotBus().peripheral(slot))
            card->loadReplayInput(state.data() + at + 1 + 4, len);
    }
    return true;
}

EmulationController::ReplayWitness EmulationController::witnessNow() const
{
    ReplayWitness w;
    w.cycle = mem.getCycleCounter();
    w.phase = dmaPhaseNow();
    w.pc = processor.getProgramCounter();
    w.a = processor.getAccumulator();
    w.x = processor.getXRegister();
    w.y = processor.getYRegister();
    w.p = processor.getStatusRegister();
    w.sp = processor.getStackPointer();
    w.irqPoll = processor.irqPoll();
    w.memory.assign(0x10000, 0);
    mem.snapshotCpuView(w.memory.data());
    witnessRam(w.ram);
    witnessProcessors(w.processors);
    return w;
}

void EmulationController::witnessRam(std::vector<uint8_t>& out) const
{
    // The CPU's view shows one of two banks at most addresses. What the 6502
    // stored where it does not read now — aux RAM under RAMWRT, a language
    // card bank write-enabled under the ROM — and what the Premium SoftCard's
    // Z80 does in the aux RAM it runs in, steer the machine later all the
    // same: a replay that wrote other bytes there took another path. So the
    // RAM itself is witnessed, by physical address: main, then (on a //e)
    // the aux bank the CPU has selected, each with its language card. The
    // Premium's own DRAM under the text page is in its blob, not here.
    const bool aux = mem.isIIE();
    out.resize(aux ? 0x20000 : 0x10000);
    for (uint32_t p = 0; p < 0x10000; ++p)
        out[p] = mem.lcPhysicalPeek(static_cast<uint16_t>(p));
    if (!aux) return;
    const uint8_t bank = mem.ramWorksBank();
    for (uint32_t p = 0; p < 0x10000; ++p)
        out[0x10000 + p] = mem.auxPhysicalPeek(bank, static_cast<uint16_t>(p), /*cardCells=*/false);
    // A RamWorks card's other banks: the 6502 selects one, stores, selects
    // another, and reads the first back later. Up to 127 banks of 80 KiB,
    // too much to copy twice a frame, so they go in as one digest of their
    // backing store — read at about the speed of a memcpy, and the frame
    // restore has just copied the whole store anyway. The selected bank was
    // read above (from the aux arrays while it is live, from its backing
    // slot while the register names an absent bank), and its slot is
    // skipped: while live it holds a stale copy.
    const uint32_t banks = mem.ramWorksBanks();
    const std::vector<uint8_t>& backing = mem.ramWorksBacking();
    if (banks <= 1 || backing.size() % banks != 0) return;
    const std::size_t stride = backing.size() / banks;
    uint64_t digest = 0;
    for (uint32_t slot = 0; slot < banks; ++slot)
        if (slot != bank)
            digest = pom2::replayWitnessHash(backing.data() + slot * stride, stride, digest);
    uint8_t bytes[sizeof digest];
    std::memcpy(bytes, &digest, sizeof digest);
    out.insert(out.end(), bytes, bytes + sizeof bytes);
    // Which bank is selected, too: two banks holding the same bytes would
    // otherwise pass for each other, and the next store lands in one of them.
    out.push_back(bank);
    out.push_back(mem.ramWorksBankAbsent() ? 1 : 0);
}

void EmulationController::witnessProcessors(std::vector<uint8_t>& out) const
{
    // Per card with a processor: its slot, its pacing's length, the pacing,
    // then its blob. Only those cards: their blob is the processor and the
    // memory it runs in, the same in a replay as in the run it repeats once
    // the pacing comes back with the frame. Another card's blob may carry
    // host-side state a replay does not repeat (the Echo+'s carries its PSG
    // synthesis, EchoPlusTMS5220Snapshot.cpp), which steers nothing the
    // guest sees and would turn every Step Back into an abandon.
    // A card without a processor says what to compare instead
    // (appendReplayWitness): RAM it keeps for the 6502 (a Saturn's banks, a
    // Slinky's RAM disk, the VRAM of a Videoterm, an UltraTerm or an E-Z
    // Color), registers a program reads back later (a Mockingboard's or a
    // Phasor's 6522s and AYs, a NIC's, a mouse MCU's RAM), latches that
    // choose the picture or the sound — only what machine time and the
    // guest move, never what the host feeds: its slot, a zero where a
    // pacing's length goes (or the pacing itself, for a card without a
    // processor that carries one: SlotPeripheral.h lists them), the witness's
    // length on four bytes, then the witness.
    out.clear();
    std::vector<uint8_t> pacing, witness;
    for (int s = 0; s < SlotBus::kSlotCount; ++s) {
        const SlotPeripheral* card = mem.slotBus().peripheral(s);
        if (!card) continue;
        pacing.clear();
        witness.clear();
        card->appendReplayPacing(pacing);
        card->appendReplayWitness(witness);
        out.push_back(static_cast<uint8_t>(s));
        out.push_back(static_cast<uint8_t>(pacing.size()));
        out.insert(out.end(), pacing.begin(), pacing.end());
        if (!pacing.empty() && witness.empty()) {   // a processor: its whole blob
            card->appendSnapshotState(out);
            continue;
        }
        if (witness.empty() && pacing.empty()) { out.resize(out.size() - 2); continue; }
        const uint32_t len = static_cast<uint32_t>(witness.size());
        const uint8_t head[4] = { uint8_t(len), uint8_t(len >> 8), uint8_t(len >> 16), uint8_t(len >> 24) };
        out.insert(out.end(), head, head + sizeof head);
        out.insert(out.end(), witness.begin(), witness.end());
    }
}

bool EmulationController::standsOn(const ReplayWitness& w) const
{
    if (mem.getCycleCounter() != w.cycle || processor.getProgramCounter() != w.pc ||
        processor.getAccumulator() != w.a || processor.getXRegister() != w.x ||
        processor.getYRegister() != w.y || processor.getStatusRegister() != w.p ||
        processor.getStackPointer() != w.sp || processor.irqPoll() != w.irqPoll)
        return false;
    std::vector<uint8_t> seen(0x10000, 0);
    mem.snapshotCpuView(seen.data());
    if (seen != w.memory) return false;
    witnessRam(seen);
    if (seen != w.ram) return false;
    witnessProcessors(seen);
    return seen == w.processors;
}

void EmulationController::reconcileOutsideBeforeExecuting()
{
    applyPendingRewindCutLocked();
    // Something arrived from outside while the machine stood still, and it
    // is about to execute with it. A frame of the machine as it stands now
    // — new input included — is captured and the barrier put on it: the
    // way back stays open down to this point, and no replay crosses it.
    const uint64_t io = pom2::hostIoEpoch().load(std::memory_order_relaxed);
    if (io == hostIoSeen_) return;
    captureRewindLocked();                  // -> noteCaptureForReplay: barrier on this frame
    if (hostIoSeen_ != io) {                // the capture was skipped (a scrub owns the ring)
        hostIoSeen_ = io;
        markReplayBarrier();
    }
}

void EmulationController::reconcileOutsideAfterStep(uint64_t epochBeforeStep)
{
    // The step itself exchanged a byte with a peer (`STA $C0A8` on a serial
    // card): replaying it would send the byte again. Same remedy, after it.
    if (pom2::hostIoEpoch().load(std::memory_order_relaxed) == epochBeforeStep) return;
    captureRewindLocked();
    hostIoSeen_ = pom2::hostIoEpoch().load(std::memory_order_relaxed);
    addReplayBarrier(mem.getCycleCounter());
}

bool EmulationController::abandonReplay(size_t presentFrame, uint64_t epochBefore,
                                        const pom2::Debugger::Hit& stopBefore)
{
    // The replay could not be trusted — it stalled, or it WROTE something a
    // rewind cannot undo (it took another path than the original: a key or a
    // mouse move during the frame, and that path saved a file). Landing in
    // the past would roll RAM back behind a write the medium keeps, which is
    // the one thing a rewind may never do (CLAUDE.md). So the machine goes
    // back to the present — the frame captured on the way in, not a second
    // replay, which would only fail the same way — and the ring, left as it
    // was, is then shown the write, which empties it.
    // "As it was" includes the debugger: the stop it was showing (a Run
    // from here must still get its amnesty, or it re-stops on the same
    // breakpoint having executed nothing and counts a second pass), the
    // profile and the history.
    const bool ok = restoreFrameForReplay(presentFrame);
    noteTimeJump(/*keepDebuggerMeasurements=*/true);
    if (ok) rewindTapeTo(presentFrame);
    (void)processor.takeInterruptEntered();
    debugger_->setReplaying(false);
    suspendDriveSounds(false);                // the spindle as it stood at the present
    debugger_->setHit(stopBefore);
    syncDebugHook();
    abandonedAt_ = mem.getCycleCounter();       // debugCanStepBack names the reason
    abandonedReachedOutside_ = outsideEpoch() != epochBefore;
    if (outsideEpoch() != epochBefore) {
        noteMediaWrite();                       // empties the ring if a medium was written
        hostIoSeen_ = pom2::hostIoEpoch().load(std::memory_order_relaxed);
        pom2::log().warn("Debugger", "going back was abandoned: replaying the history reached "
                                     "the outside (a media write, or bytes exchanged with the "
                                     "host). The machine is as it was.");
    } else {
        pom2::log().warn("Debugger", "going back was abandoned: re-executing the history did not "
                                     "lead back to the present (something the rewind does not "
                                     "record steered the machine: host time read by a clock, a "
                                     "timer's phase...). The machine is as it was.");
    }
    // Either way the history behind this point cannot be trusted again:
    // without this, every further click would repeat the same replay.
    hostIoAtStop_.store(hostIoSeen_, std::memory_order_relaxed);
    markReplayBarrier();
    // The present frame came back with the input recorded at the verb's start
    // (capturePresent); the pointer is the host's again, as after a landing.
    reseatHostMice(mem.slotBus(), lastHostMouse_.x, lastHostMouse_.y, lastHostMouse_.button);
    return false;
}

bool EmulationController::debugStepBack()
{
    if (mode.load() != Mode::Stopped) return false;
    waitUntilParked();
    // The replay runs the guest: a clean 3.5" disk it ejects drops its claim
    // here, released after the lock (MediaFileLock.h).
    pom2::DeferMediaFileReleases deferredReleases;
    std::lock_guard<pom2::StateMutex> lk(stateMtx);
    // Before the mutes, so it runs after them: the cards hear the verb ended.
    struct AfterReplay { EmulationController& c; ~AfterReplay() { c.noteReplayEnded(); } } afterReplay{*this};
    const pom2::HeatReplayMute heatMute;   // to the end of the verb, every exit (header)
    const pom2::HostReplayMute hostMute;   // no card touches the host meanwhile (HostIoEpoch.h)
    noteMediaWrite();               // a pending irreversible write empties the ring
    applyPendingRewindCutLocked();
    if (!debugCanStepBack()) return false;
    const uint64_t now = mem.getCycleCounter();
    const uint64_t epoch = outsideEpoch();
    const pom2::Debugger::Hit stopBefore = debugger_->lastHit();
    const ReplayWitness witness = witnessNow();
    const size_t present = capturePresent();
    const size_t frame = rewindFrameBefore(now);
    if (frame == pom2::RewindBuffer::kNoFrame) return false;    // evicted by the capture
    beginReplay();
    // Count the instructions from the frame to the present...
    long count = 0;
    bool reached = restoreFrameForReplay(frame);
    const double framePhase = dmaPhaseNow();   // where in its cycle the frame stands
    reached = reached && replayTo(now, count, witness.phase);
    // ON the present — the same cycle, the same registers, the same 64 KiB.
    // A replay that arrives anywhere else took another path than the
    // original run, and one instruction before its end is a state the
    // machine never had.
    if (!reached || !standsOn(witness) || outsideEpoch() != epoch)
        return abandonReplay(present, epoch, stopBefore);
    // ...and run one fewer. (count is at least 1: the frame is before now.)
    if (!landAfterReplay(frame, count - 1, framePhase))
        // The landing's run-up reached the outside, or the frame did not
        // restore: either way the present goes back.
        return abandonReplay(present, epoch, stopBefore);
    debugger_->dropHistoryOf(processor.getProgramCounter());   // the step just un-done
    pom2::Debugger::Hit hit;
    hit.reason = pom2::Debugger::Reason::StepBack;
    hit.pc = processor.getProgramCounter();
    hit.pcBank = hit.bank = mem.debugBank(hit.pc);
    hit.videoCycle = mem.videoNow();
    debugger_->setHit(hit);
    ++debuggerStops_;
    return true;
}

bool EmulationController::debugRunBack()
{
    if (mode.load() != Mode::Stopped) return false;
    waitUntilParked();
    // The replay runs the guest: a clean 3.5" disk it ejects drops its claim
    // here, released after the lock (MediaFileLock.h).
    pom2::DeferMediaFileReleases deferredReleases;
    std::lock_guard<pom2::StateMutex> lk(stateMtx);
    // Before the mutes, so it runs after them: the cards hear the verb ended.
    struct AfterReplay { EmulationController& c; ~AfterReplay() { c.noteReplayEnded(); } } afterReplay{*this};
    const pom2::HeatReplayMute heatMute;   // to the end of the verb, every exit (header)
    const pom2::HostReplayMute hostMute;   // no card touches the host meanwhile (HostIoEpoch.h)
    noteMediaWrite();
    applyPendingRewindCutLocked();
    if (!debugCanStepBack()) return false;
    const uint64_t now = mem.getCycleCounter();
    const uint64_t epoch = outsideEpoch();
    const pom2::Debugger::Hit stopBefore = debugger_->lastHit();
    const ReplayWitness witness = witnessNow();
    const size_t present = capturePresent();
    if (rewindFrameBefore(now) == pom2::RewindBuffer::kNoFrame) return false;

    beginReplay();
    // Frame by frame, newest first: replay each one up to where the next
    // begins (the present, for the newest) and keep the LAST boundary a
    // breakpoint would have stopped at. The first frame that has one holds
    // the answer. A stop is a boundary: `at` instructions after the frame —
    // before a PC breakpoint's instruction, after a memory breakpoint's.
    size_t frame = rewindFrameBefore(now);
    uint64_t limit = now;
    long at = -1;
    pom2::Debugger::Hit hit;
    // This runs on the caller's thread, under the state lock, and a frame of
    // a RamWorks machine is megabytes to restore: the whole history can take
    // many seconds. So it works for runBackBudget_ at most and then lands
    // where it has got to, saying so — Run Back again goes on from there.
    const auto started = std::chrono::steady_clock::now();
    bool paused = false;
    const bool boundaryOpen = now == runBackPausedAt_;
    const uint64_t barrier = replayBarrierFor(now);
    // The recorded state of the frame that starts at `limit` (when it is not
    // the present): the replay of the frame before it must arrive on it.
    ReplayWitness limitWitness;
    double framePhase = 0.0;   // the landing frame's place in its cycle (landAfterReplay)
    for (;;) {
        if (!restoreFrameForReplay(frame)) return abandonReplay(present, epoch, stopBefore);
        ReplayWitness thisFrame = witnessNow();
        framePhase = thisFrame.phase;
        debugger_->clearHit();
        long count = 0;
        const ReplayWitness& target = limit == now ? witness : limitWitness;
        for (;;) {
            const uint64_t cycle = mem.getCycleCounter();
            const double phase = dmaPhaseNow();
            // At the limit: its cycle, and in it the bus masters' phase (a
            // card Z80 can retire several instructions in one cycle).
            const bool atLimit = cycle == limit && phase >= target.phase;
            // The boundary AT the limit belongs to this frame's replay (the
            // next frame starts on it, its snapshot knowing nothing of an
            // access just made) — unless it is the present: where the
            // machine stood, which Run Back is leaving.
            // (...unless a Run Back paused HERE: the boundary it landed on
            // was never probed — it belongs to the frame before, which that
            // call did not replay.)
            // Every frame's replay is checked where it ends (see
            // ReplayWitness): the newest one on the present, an older one on
            // the next frame's own recorded state — a replay that strays in
            // an old frame would otherwise put a stop where none happened.
            if (atLimit && !standsOn(target))
                return abandonReplay(present, epoch, stopBefore);
            if (atLimit && limit == now && !boundaryOpen) break;
            // Past the next frame's stamp: the replay left the original's
            // path, and nothing it finds from here on is history.
            if (cycle > limit) return abandonReplay(present, epoch, stopBefore);
            // While a card's processor holds the bus the 6502 is parked: its
            // PC names no instruction about to run, and the live loop never
            // offers it. Only a memory breakpoint can stop there.
            const bool parked = mem.slotBus().dmaClaimant() != nullptr;
            if (parked ? debugger_->stopRequested()
                       : debugger_->probeInstruction(processor.getProgramCounter())) {
                at = count;
                hit = debugger_->lastHit();   // with its own beam cycle: the access's
                debugger_->clearHit();
            }
            if (atLimit) break;
            replayOne();
            ++count;
            if ((mem.getCycleCounter() == cycle && dmaPhaseNow() == phase) ||
                count >= kReplayInstructionCap)
                return abandonReplay(present, epoch, stopBefore);
        }
        if (outsideEpoch() != epoch) return abandonReplay(present, epoch, stopBefore);
        // The oldest frame a replay may start from: the ring's first, or the
        // first after the accelerator's last speed change.
        if (at >= 0 || frame == 0 || rewind_.infoAt(frame - 1).cycle < barrier) break;
        if (std::chrono::steady_clock::now() - started >= runBackBudget_) { paused = true; break; }
        limit = rewind_.infoAt(frame).cycle;
        limitWitness = std::move(thisFrame);
        --frame;
    }
    // Land: the frame again, then `at` instructions (none: its first cycle).
    if (!landAfterReplay(frame, at < 0 ? 0 : at, framePhase))
        // The landing's run-up reached the outside, or the frame did not
        // restore: either way the present goes back.
        return abandonReplay(present, epoch, stopBefore);
    runBackPausedAt_ = (paused && at < 0) ? mem.getCycleCounter() : ~uint64_t(0);
    debugger_->clearHistory();              // it described a future now gone
    if (at < 0) {
        hit = {};
        hit.reason = paused ? pom2::Debugger::Reason::RunBackPaused
                            : pom2::Debugger::Reason::RunBackStart;
        hit.pc = processor.getProgramCounter();
        hit.pcBank = hit.bank = mem.debugBank(hit.pc);
        hit.videoCycle = mem.videoNow();
    }
    debugger_->setHit(hit);
    ++debuggerStops_;
    return true;
}
