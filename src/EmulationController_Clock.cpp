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

// EmulationController_Clock — the clock the machine runs at and the budget of
// each worker tick: the accelerator fan-out, the scaled budget the browser's
// RAF driver uses, and the tick cut to end on a video-frame boundary.
// Moved out of EmulationController.cpp (2026-11-08) when the last of these
// pushed it past the 2000-line cap; nothing in them changed but that one.

#include "EmulationController.h"

#include "CpuClock.h"
#include "Debugger.h"
#include "HostIoEpoch.h"
#include "HostPacing.h"
#include "MachineTimeDevice.h"

#include <algorithm>
#include <mutex>

void EmulationController::setCyclesPerFrame(int n)
{
    std::lock_guard<std::mutex> lk(pacingMtx_);
    setBaseBudgetLocked(n, pom2VideoTiming(getVideoStandard()).cyclesPerFrame);
}

void EmulationController::toggleNormalSpeed()
{
    std::lock_guard<std::mutex> lk(pacingMtx_);
    const int frame = pom2VideoTiming(getVideoStandard()).cyclesPerFrame;
    const int restored = pom2::rescalePacingBudget(lastNonNormalBudget_, lastNonNormalFrame_, frame,
                                                     POM2_MAX_CYCLES_PER_FRAME);
    const int next = baseCyclesPerFrame_.load() == frame ? restored : frame;
    setBaseBudgetLocked(next, frame);
}

void EmulationController::setBaseBudgetLocked(int budget, int frame)
{
    const int previous = baseCyclesPerFrame_.load();
    if (previous != budget && previous > 0 && previous != frame) {
        lastNonNormalBudget_ = previous;
        lastNonNormalFrame_ = frame;
    }
    baseCyclesPerFrame_.store(budget);
    muteUnpacedSound(frame);
    if (!turboActive_.load()) cyclesPerFrame.store(budget);
}

// No sound at MAX, nor past the ceiling that is handled as MAX (HostPacing.h):
// the sources cannot follow and each would play torn pieces (a user's request
// and the owner's decision, 2026-12-28). The guest cannot tell.
void EmulationController::muteUnpacedSound(int frame)
{
    if (audioDev) audioDev->setMachineMuted(pom2::budgetIsUnpaced(baseCyclesPerFrame_.load(), frame));
}

// Same derivation as setVideoStandard, times what the ACCELERATOR CARD
// adds. Without it a plugged TransWarp multiplied the frame's cycle budget
// but every emuCycles consumer kept the stock clock: the speaker read a 3.5x
// cycle stamp as 3.5x the time it is, so a 1 kHz tone came out at 298 Hz
// (bug hunt #7's //c+ defect, arriving through a slot). The caller passes
// the multiplier it sampled under the lock.
//
// The frame's cycle BUDGET has been chunk-granular since 2026-09-09 (the
// multiplier was re-read every 4096 cycles; at every slice start since
// 2026-11-30), while this fan-out stayed
// frame-granular — sampled once, before the frame's first chunk. The two
// then disagree for the whole of any frame in which a slow window opens or
// closes: measured on the `transwarp_chunk_sampling` fixture, a window
// opening a third of the way in burns 22 901 CPU cycles while every
// emuCycles consumer was told 3 579 544 Hz (the cycles are worth 1 374 096
// Hz — 2.61x out), and the frame in which a window CLOSES burns 49 417
// cycles while they were told 1 022 727 Hz (2.9x the other way). That is a
// frame of stamps the SpeakerDevice queue and the Mockingboard/Phasor
// replay cursor read as 2.6-2.9x the time they represent: the cursor
// starves or runs up onto the producer, trips its re-anchor and drops the
// backlog — a click per DOS disk read, which is exactly the shape of the
// //c+ and bug-hunt-#10 defects this function was written to remove.
//
// Sampling it where the chunk loop already samples the multiplier costs one
// double compare per slice and nothing at all on
// a machine with no accelerator, since `mul` is then permanently 1.0.
void EmulationController::applyAcceleratorClock(double mul)
{
    const VideoTiming& vt = pom2VideoTiming(videoStandard_.load());
    // The UI/CLI/API MAX bucket is the 1,000,000-cycle work budget. It
    // fast-forwards emulated time; interpreting it as a 60 MHz oscillator
    // makes the Disk II boot ROM miss every nibble on its fixed bus clock.
    // Every other budget (x2, x4, slow motion, --speed) is host pacing too:
    // it scales the paced clock below and never the machine's.
    const int requestedBase = baseCyclesPerFrame_.load();
    const int base = pom2::budgetIsUnpaced(requestedBase, vt.cyclesPerFrame) ? vt.cyclesPerFrame : requestedBase;
    const double stockHz = static_cast<double>(vt.cpuClockHz) *
        (base > 0 ? static_cast<double>(base) / vt.cyclesPerFrame : 1.0);
    const double hz = stockHz * mul;
    const double machineHz = machineCpuHz(vt, requestedBase, hz, mul);
    // `base` is the speed menu's, never the disk turbo's override: the turbo
    // is neither host pacing the cards hear nor an accelerator (DEV § Clock
    // & threading). The base's pacing k reaches the cards only as the ratio
    // of the two clocks below (HostPacing.h); the guest's time is the
    // machine clock, which it leaves alone.
    // Fast path only when the BEAM agrees too: setVideoStandard and a stock
    // snapshot restore the clock, not the ratio (a //c+ → //e switch kept the
    // beam at ~1/4 speed; bug hunt 2026-11-07).
    if (hz == cpuClockHz_.load() && mem.videoClockRatio() == 1.0 / mul) return;
    // A playback of recorded input applies the speed changes it recorded,
    // at their cycles, and only those: sampled here, a change would land on
    // this slice's boundary, which is not the recording's. What it does not
    // own is the host's pacing (applyJournalInputLocked, Kind::Clock): a
    // speed-menu change made DURING the playback still reaches the sound
    // sources, on the machine clock and the multiplier the recording put in
    // force — never the ones sampled here.
    if (inputJournalMode() == InputJournalMode::Playing) {
        const double appliedMul = mem.slotBus().cardClockMultiplier();
        const double machine = machineCpuClockHz_.load();
        const double k = pom2::hostPacing(stockClockHz() * appliedMul, machineClockHzAt(appliedMul));
        if (k == pom2::hostPacing(cpuClockHz_.load(), machine)) return;
        const double paced = machine * k;
        if (paced == cpuClockHz_.load() || !(appliedMul > 0.0)) return;
        applyClockLocked(paced, paced / appliedMul, machine, appliedMul);
        return;
    }
    // The accelerator changed speed: no Step Back / Run Back replay may
    // cross this cycle (EmulationController.h, replayBarriers_).
    if (mem.videoClockRatio() != 1.0 / mul) markReplayBarrier();
    noteClockForInputJournalLocked(hz, stockHz, machineHz, mul);
    applyClockLocked(hz, stockHz, machineHz, mul);
}

double EmulationController::machineClockHzAt(double mul) const
{
    // applyAcceleratorClock's own arithmetic, without applying anything: the
    // machine clock a card would be handed at `mul` under the host's pacing.
    const VideoTiming& vt = pom2VideoTiming(videoStandard_.load());
    return machineCpuHz(vt, baseCyclesPerFrame_.load(), stockClockHz() * mul, mul);
}

double EmulationController::stockClockHz() const
{
    // The clock with no accelerator, at the speed menu's base: what
    // applyAcceleratorClock multiplies (a recording's first entry states it).
    const VideoTiming& vt = pom2VideoTiming(videoStandard_.load());
    const int requestedBase = baseCyclesPerFrame_.load();
    const int base = pom2::budgetIsUnpaced(requestedBase, vt.cyclesPerFrame) ? vt.cyclesPerFrame : requestedBase;
    return static_cast<double>(vt.cpuClockHz) *
        (base > 0 ? static_cast<double>(base) / vt.cyclesPerFrame : 1.0);
}

void EmulationController::applyClockLocked(double hz, double stockHz, double machineHz, double mul)
{
    cpuClockHz_.store(hz); machineCpuClockHz_.store(machineHz); mem.setVideoClockRatio(1.0 / mul);   // the beam keeps the crystal's time
    mem.slotBus().setCardClockMultiplier(mul);   // what a session records (SessionSnapshot.h)
    // The speaker stamps in stock time from THIS cycle on (setCpuClockAt):
    // its backlog then plays at the speed it was made at. The cards' AY
    // replays do the same through their bus clock (busNow_).
    if (spk)       spk->setCpuClockAt(mem.getCycleCounter(), hz, stockHz);
    // The deck runs on the crystal (Memory::cassetteAdvanceCycles), so its
    // monitor converts at the clock without the accelerator: the stock one,
    // paced. The audio-file deck plays at the pacing k.
    if (tape)      tape->setCpuClock(stockHz);
    if (floppy525) floppy525->setCpuClock(stockHz);   // the Disk II stamps stock time
    if (floppy35)  floppy35->setCpuClock(hz);
    // The speed menu's pacing k (HostPacing.h): the drive noise follows the
    // universe's time like every other sound. The cards derive the same k
    // from the two clocks below.
    const double pacing = pom2::hostPacing(hz, machineHz);
    if (floppy525) floppy525->setHostPacing(pacing);
    if (floppy35)  floppy35->setHostPacing(pacing);
    if (tape)      tape->setHostPacing(pacing);
    if (timeDevice_) timeDevice_->setHostPacing(pacing);   // the printer's noise
    for (int slot = 0; slot < SlotBus::kSlotCount; ++slot)   // 0: the aux slot
        if (SlotPeripheral* card = mem.slotBus().peripheral(slot)) {
            card->setCpuClock(hz);
            // The machine's time, without the speed menu's pacing: the
            // Disk II's platter and sequencer (STORAGE-015).
            card->setMachineCpuClock(machineHz);
        }
}

double EmulationController::chunkMultiplierLocked()
{
    // The multiplier the next slice runs at, read at its start. Exact and
    // independent of the host's pacing because every change of speed ENDS a
    // slice where it happens (Memory::requestSliceEnd from the accelerator's
    // access, or a slice cut where a slow-down window runs out:
    // chunkCyclesLocked): a slice start that a tick boundary adds reads the
    // value already in force (2026-11-30, `pacing_invisible`; the grid
    // sampling tried first lagged an enable by up to a chunk, `zip_chip`).
    return std::max(1e-3, mem.cpuSpeedMultiplier());
}

int EmulationController::chunkCyclesLocked(double remainCpu) const
{
    // Up to kClockSampleCycles, ending ON that grid of the absolute counter
    // (the IWM's drive-disable pulse runs there: runCpuSlice), and at the
    // cycle where an accelerator's slow-down window runs out.
    const uint64_t k = static_cast<uint64_t>(kClockSampleCycles);
    const uint64_t toGrid = k - mem.getCycleCounter() % k;   // 1..k
    double chunk = std::max(1.0, remainCpu);
    chunk = std::min(chunk, static_cast<double>(toGrid));
    const uint64_t toChange = mem.cyclesToAcceleratorChange();
    if (toChange != pom2::CpuSocketAccelerator::kNoChange)
        chunk = std::min(chunk, static_cast<double>(std::max<uint64_t>(toChange, 1)));
    return static_cast<int>(chunk);
}

void EmulationController::runToCycle(uint64_t target)
{
    pom2::DeferMediaFileReleases deferredReleases;   // a guest eject's claim (MediaFileLock.h)
    std::lock_guard<pom2::StateMutex> lk(stateMtx);
    while (mem.getCycleCounter() < target && mode.load() == Mode::Running) {
        const double mul = chunkMultiplierLocked();
        applyAcceleratorClock(mul);
        const double remain = static_cast<double>(target - mem.getCycleCounter());
        const int ran = runCpuSlice(chunkCyclesLocked(remain));
        if (ran <= 0) break;
    }
}

void EmulationController::setMachineTimeDevice(pom2::MachineTimeDevice* device)
{
    std::lock_guard<pom2::StateMutex> lk(stateMtx);
    timeDevice_ = device;
    if (!device) { mem.slotBus().setPrinterSync({}); return; }
    device->setHostPacing(pom2::hostPacing(cpuClockHz_.load(), machineCpuClockHz_.load()));
    // From inside a card's bus access, with stateMtx held by the CPU thread
    // (or by whoever drives a card's line under the lock).
    // Not from a Step Back replay: the mechanism is the host's, and a replay
    // re-reading the cable must not walk its clock back (HostIoEpoch.h).
    mem.slotBus().setPrinterSync([this](int newBytes) {
        if (timeDevice_ && !pom2::HostReplayMute::active()) timeDevice_->onCardAccess(mem, newBytes);
    });
}

// Read by the tests only today (device_clock_fanout): tickFrame and the
// worker burn base cycles and apply the multiplier per slice
// (chunkMultiplierLocked). Kept outside the __EMSCRIPTEN__ guard, where the
// browser's tickFrame once called it.
int64_t EmulationController::scaledFrameBudget() const
{
    const int64_t base = cyclesPerFrame.load();
    const double  mul  = mem.cpuSpeedMultiplier();
    if (mul == 1.0) return base;
    // Guard the arithmetic, not the caller: the multiplier comes from a
    // card and the base from --speed / the AI /speed endpoint, and their
    // product is the only place in the loop where either could overflow.
    const double scaled = static_cast<double>(base) * mul;
    constexpr double kCeil = 1.0e9;
    if (scaled <= 1.0)   return 1;
    if (scaled >= kCeil) return static_cast<int64_t>(kCeil);
    return static_cast<int64_t>(scaled);
}

// The hang detector's sample (POM2_TRACE_HANG=1): the PC, and whether a DMA
// claimant owns the bus — both under the lock. Read bare from the worker
// loop, the virtual call ran on a bus the UI may be replugging (bug hunt
// 2026-12-19, closed 12-20).
bool EmulationController::hangSample(uint16_t& pc)
{
    std::lock_guard<pom2::StateMutex> lk(stateMtx);
    pc = processor.getProgramCounter();
    return mem.slotBus().dmaClaimant() != nullptr;
}

// The worker's budget for the tick about to start: a whole number of video
// frames is cut to end ON a frame boundary (pom2AlignedTickBudget, CpuClock.h
// § cyclesPerFrame). Base cycles ARE video cycles — an accelerator changes CPU
// cycles per base cycle, never the beam's clock — so the beam position is
// the right origin whatever card is plugged.
int64_t EmulationController::alignedTickBudget()
{
    const int64_t budget = cyclesPerFrame.load();
    const VideoTiming& vt = pom2VideoTiming(videoStandard_.load());
    const int64_t frame = int64_t(vt.scanlinesPerFrame) * vt.cyclesPerScanline;
    uint64_t vnow;
    bool hostWork = false;
    {
        std::lock_guard<pom2::StateMutex> lk(stateMtx);
        vnow = mem.videoNow();
        for (int s = 0; s < SlotBus::kSlotCount && !hostWork; ++s)
            if (const SlotPeripheral* card = mem.slotBus().peripheral(s))
                hostWork = card->awaitsHostWork();
    }
    // A peripheral that is part of the machine is waiting for HOST work whose
    // answer the guest is timing (POM2's ADTPro server reading a file for the
    // Apple inside POM2): the universe stands still for this tick instead of
    // running on. The work is outside the machine, the wait is the guest's —
    // and its timeouts are in emulated time ([C] ADTPro v_2_1_0 client:
    // 2 033 664 cycles a byte on serial, three tries of about 0.8 s on
    // Ethernet), about 41 ms of host time under MAX, which a cold cache
    // tripped. Parked, the answer arrives after the same emulated time at
    // any pacing (the host-pacing law). Bounded: a worker that never
    // answers costs two seconds, then the machine runs on and the client
    // reports its own timeout.
    constexpr int kMaxParkedTicks = 100;
    if (hostWork && hostWorkParkedTicks_ < kMaxParkedTicks) { ++hostWorkParkedTicks_; return 0; }
    if (!hostWork) hostWorkParkedTicks_ = 0;
    return pom2AlignedTickBudget(budget, frame, vnow);
}

// The Screen Inspector's "run to this point of the picture". The target is an
// absolute cycle of the beam's clock, so an accelerator changes nothing.
void EmulationController::debugRunToBeam(int line, int h)
{
    {
        std::lock_guard<pom2::StateMutex> lk(stateMtx);
        const VideoTiming& t = pom2VideoTiming(mem.videoStandard());
        const uint64_t perLine  = static_cast<uint64_t>(t.cyclesPerScanline);
        const uint64_t perFrame = perLine * static_cast<uint64_t>(t.scanlinesPerFrame);
        const uint64_t now  = mem.videoNow();
        const uint64_t want = (static_cast<uint64_t>(line < 0 ? 0 : line) * perLine +
                               static_cast<uint64_t>(h < 0 ? 0 : h)) % perFrame;
        uint64_t ahead = (want + perFrame - now % perFrame) % perFrame;
        if (ahead == 0) ahead = perFrame;        // standing on it: the next frame's
        debugger_->setRunToBeam(now + ahead);
        debugResume();
        syncDebugHook();
    }
    setMode(Mode::Running);
}
