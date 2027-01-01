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

// Rewind transport test (Phase 3 — controller integration).
//
// Exercises EmulationController's rewind transport against a REAL worker
// thread, pinning the pieces the UI relies on:
//   1. begin-scrub parks the worker (so a UI restore can't be overrun by an
//      in-flight Running frame);
//   2. while parked, no new frames are captured (the timeline is frozen);
//   3. seek restores exact historical state (cycle counter == frame stamp);
//   4. seekToCycle lands on the right frame;
//   5. resume truncates the abandoned future and runs again;
//   6. a resume that did NOT come through rewindEndAndResume (the toolbar
//      Play button, Machine > Run, the `machine.run` palette command, the
//      kiosk menu all call setMode(Running) directly) still ends the scrub
//      and still leaves the ring strictly increasing.
//
// The guest is a 3-byte `JMP $0800` self-loop so the CPU advances
// deterministically forever (no jam, distinct cycle stamp per frame).

#include "Block512Backing.h"
#include "EmulationController.h"
#include "M6502.h"
#include "Memory.h"
#include "MemoryHeatmap.h"
#include "PassportMidiCard.h"
#include "RewindBuffer.h"
#include "MachineSnapshot.h"
#include "SnapshotIO.h"
#include "TestTimeScale.h"

#include <array>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>

namespace {

size_t ringSize(EmulationController& ctrl)
{
    std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
    return ctrl.rewind().size();
}

uint64_t frameCycle(EmulationController& ctrl, size_t i)
{
    std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
    return ctrl.rewind().infoAt(i).cycle;
}

uint64_t liveCycle(EmulationController& ctrl)
{
    std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
    return ctrl.memory().getCycleCounter();
}

// Poll until the ring holds at least `target` frames, or timeout.
bool waitForFrames(EmulationController& ctrl, size_t target, int timeoutMs)
{
    for (int i = 0; i < timeoutMs; ++i) {
        if (ringSize(ctrl) >= target) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

void heatmapFollowsRewind()
{
    using pom2::HeatData;
    constexpr uint16_t kLoop = 0x0800, kStorePc = kLoop + 3;
    constexpr uint16_t kSelector = 0x0020, kTarget = 0x2000;
    const uint8_t program[] = {
        0xA5, 0x20,        // LDA $20
        0xAA,              // TAX
        0x9D, 0x00, 0x20,  // STA $2000,X
        0x4C, 0x00, 0x08,  // JMP $0800
    };

    EmulationController ctrl(AudioDevice::OutputMode::Offline);
    auto& mem = ctrl.memory();
    for (uint16_t i = 0; i < sizeof program; ++i) mem.memWrite(kLoop + i, program[i]);
    ctrl.cpu().setProgramCounter(kLoop);
    ctrl.rewind().setKeyframeInterval(3); // the middle heat checkpoint is a machine delta
    ctrl.rewind().setEnabled(true);
    ctrl.setMode(EmulationController::Mode::Running);
    ctrl.tickFrame(); // the machine can rewind farther back than the heatmap
    constexpr size_t kFirstHeatFrame = 1;
    pom2::MemoryHeatmap heat(mem, ctrl.cpu());
    ctrl.setHeatSink(&heat);

    auto runFrame = [&](uint8_t selector) {
        mem.setUnattributedAccess(true);
        mem.memWrite(kSelector, selector);
        mem.setUnattributedAccess(false);
        ctrl.cpu().setProgramCounter(kLoop); // the selector is read before the next store
        ctrl.tickFrame(); // run the guest and capture, with no worker thread
    };
    auto readMap = [&] {
        std::array<HeatData::ByteInfo, 4> map;
        map[0] = heat.byteInfo(HeatData::kMain, kStorePc);
        for (uint16_t i = 0; i < 3; ++i)
            map[i + 1] = heat.byteInfo(HeatData::kMain, kTarget + i);
        return map;
    };
    auto checkMap = [&](const std::array<HeatData::ByteInfo, 4>& expected) {
        const auto actual = readMap();
        for (size_t i = 0; i < actual.size(); ++i) {
            assert(actual[i].count == expected[i].count && "restore changed access counts");
            assert(actual[i].stamp == expected[i].stamp && "restore changed access ages");
            assert(actual[i].readPc == expected[i].readPc && "restore changed read attribution");
            assert(actual[i].writePc == expected[i].writePc && "restore changed write attribution");
            assert(actual[i].readPcBank == expected[i].readPcBank);
            assert(actual[i].writePcBank == expected[i].writePcBank);
            assert(actual[i].readBank == expected[i].readBank);
            assert(actual[i].writeBank == expected[i].writeBank);
        }
    };

    runFrame(0);
    const auto first = readMap();
    assert(first[0].count[HeatData::Exec] > 0);
    assert(first[1].count[HeatData::Write] > 0 && first[1].writePc == kStorePc);
    assert(first[2].count[HeatData::Write] == 0);
    runFrame(1);
    const auto middle = readMap();
    assert(middle[2].count[HeatData::Write] > 0 && middle[2].writePc == kStorePc);
    runFrame(1);
    const auto last = readMap();
    assert(last[2].count[HeatData::Write] > middle[2].count[HeatData::Write]);
    assert(ringSize(ctrl) == kFirstHeatFrame + 3);

    assert(ctrl.rewindBeginScrub());
    assert(ctrl.rewindSeek(kFirstHeatFrame) == kFirstHeatFrame);
    checkMap(first);
    assert(ctrl.rewindSeekToCycle(frameCycle(ctrl, kFirstHeatFrame + 1)) == kFirstHeatFrame + 1);
    checkMap(middle);
    assert(ctrl.rewindSeek(kFirstHeatFrame + 2) == kFirstHeatFrame + 2);
    checkMap(last);
    assert(ctrl.rewindSeek(0) == 0);
    assert(ctrl.rewindSeek(kFirstHeatFrame) == kFirstHeatFrame);
    checkMap(first);

    ctrl.rewindEndAndResume(kFirstHeatFrame);
    assert(ringSize(ctrl) == kFirstHeatFrame + 1);
    runFrame(2);
    const auto branch = readMap();
    assert(branch[0].count[HeatData::Exec] > first[0].count[HeatData::Exec]);
    assert(branch[1].count[HeatData::Write] == first[1].count[HeatData::Write]);
    assert(branch[2].count[HeatData::Write] == 0 && "the abandoned future returned");
    assert(branch[3].count[HeatData::Write] > 0 && branch[3].writePc == kStorePc);
    assert(ringSize(ctrl) == kFirstHeatFrame + 2);
    assert(ctrl.rewindBeginScrub());
    assert(ctrl.rewindSeek(kFirstHeatFrame) == kFirstHeatFrame);
    checkMap(first);
    assert(ctrl.rewindSeek(kFirstHeatFrame + 1) == kFirstHeatFrame + 1);
    checkMap(branch);
    ctrl.setHeatSink(nullptr);
}

}  // namespace

int main()
{
    heatmapFollowsRewind();

    EmulationController ctrl;

    // Install a deterministic JMP-self loop at $0800 and point the CPU at it.
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        Memory& mem = ctrl.memory();
        mem.memWrite(0x0800, 0x4C);   // JMP $0800
        mem.memWrite(0x0801, 0x00);
        mem.memWrite(0x0802, 0x08);
        ctrl.cpu().setProgramCounter(0x0800);
    }

    ctrl.rewind().setMaxFrames(120);
    ctrl.rewind().setKeyframeInterval(8);   // force a mix of keyframes + deltas
    ctrl.rewind().setEnabled(true);

    ctrl.start();   // spawns the worker, arms Running

    // (1) Frames accrue while running.
    assert(waitForFrames(ctrl, 12, 4000) && "worker never captured frames");

    // (1) begin-scrub parks the worker.
    assert(ctrl.rewindBeginScrub());
    assert(ctrl.rewindIsParked() && "worker did not park after beginScrub");

    // (2) parked → timeline frozen.
    const size_t frozen = ringSize(ctrl);
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    assert(ringSize(ctrl) == frozen && "ring grew while parked (capture not gated by run state)");
    assert(frozen >= 12);

    // (3) seek restores exact state: live cycle counter == the frame's stamp.
    for (size_t k : { size_t(0), frozen / 2, frozen - 1 }) {
        const size_t got = ctrl.rewindSeek(k);
        assert(got == k);
        assert(liveCycle(ctrl) == frameCycle(ctrl, k));
    }

    // (4) seekToCycle lands on the newest frame at-or-before the target.
    {
        const size_t mid = frozen / 2;
        const uint64_t target = frameCycle(ctrl, mid) + 1;   // just after frame `mid`
        const size_t got = ctrl.rewindSeekToCycle(target);
        assert(got == mid);
        assert(liveCycle(ctrl) == frameCycle(ctrl, mid));
    }

    // (5) resume from a mid point truncates the future and runs again.
    const size_t resumeAt = frozen / 2;
    const uint64_t resumeCycle = frameCycle(ctrl, resumeAt);
    ctrl.rewindEndAndResume(resumeAt);
    assert(ctrl.getMode() == EmulationController::Mode::Running);
    // The machine continues from the resumed cycle, so it must climb past it.
    bool advanced = false;
    for (int i = 0; i < 2000; ++i) {
        if (liveCycle(ctrl) > resumeCycle) { advanced = true; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    assert(advanced && "machine did not resume after rewindEndAndResume");
    // And it keeps recording the new timeline.
    const size_t afterResume = ringSize(ctrl);
    assert(waitForFrames(ctrl, afterResume + 3, 2000) && "capture did not resume");

    // (6) A BARE resume — setMode(Running), no rewindEndAndResume. Four UI
    //     paths do exactly this. It must end the scrub (else the panel's next
    //     drag seeks a running machine) and drop the abandoned future (else
    //     new frames are stamped EARLIER than the tail, and `indexForCycle`,
    //     which expects increasing stamps, lands far from the cycle asked for).
    assert(waitForFrames(ctrl, 24, 4000) && "ring did not refill");
    assert(ctrl.rewindBeginScrub());
    assert(ctrl.rewindScrubbing() && "begin-scrub did not flag the scrub");
    const size_t sizeBefore = ringSize(ctrl);
    const size_t bareAt     = sizeBefore / 3;
    assert(bareAt + 4 < sizeBefore && "need an abandoned future worth dropping");
    assert(ctrl.rewindSeek(bareAt) == bareAt);
    const uint64_t bareCycle = frameCycle(ctrl, bareAt);
    assert(liveCycle(ctrl) == bareCycle);
    // Longer frames: the new timeline's first stamp cannot be the abandoned
    // one's, so the proof of the cut stays in the ring however late this
    // thread looks. The larger ring keeps the bare frame at its index.
    const uint64_t abandonedCycle = frameCycle(ctrl, bareAt + 1);
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        ctrl.rewind().setMaxFrames(2000);
    }
    ctrl.setCyclesPerFrame(ctrl.getCyclesPerFrame() * 3);

    ctrl.setMode(EmulationController::Mode::Running);   // the toolbar Play path
    assert(!ctrl.rewindScrubbing() && "a bare resume left the scrub flagged live");

    // The first capture from the rewound point drops the future: the frame
    // after the bare one is then a new one. An old stamp still there is the bug.
    bool replaced = false;
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::seconds(10 * pom2test::timeScale());
    while (!replaced && std::chrono::steady_clock::now() < deadline) {
        {
            std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
            const pom2::RewindBuffer& rb = ctrl.rewind();
            replaced = rb.size() > bareAt + 1 && rb.infoAt(bareAt).cycle == bareCycle &&
                       rb.infoAt(bareAt + 1).cycle != abandonedCycle;
        }
        if (!replaced) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    assert(replaced && "the abandoned future was never dropped");

    // Let the new timeline record a few frames, then check the invariant the
    // seek helpers rely on: stamps strictly increasing, end to end.
    assert(waitForFrames(ctrl, bareAt + 6, 4000) && "new timeline did not record");
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        const pom2::RewindBuffer& rb = ctrl.rewind();
        for (size_t i = 1; i < rb.size(); ++i)
            assert(rb.infoAt(i).cycle > rb.infoAt(i - 1).cycle &&
                   "ring stamps went backwards after a bare resume");
        assert(rb.newestCycle() >= bareCycle);
    }

    // (7) The profile-switch shape: scrub, stop(), clear the ring, start().
    //     stop() is setMode(Stopped), which leaves a scrub standing; start()
    //     must end it, or the floppy autosave poll (which returns early
    //     during a scrub) never runs again.
    assert(waitForFrames(ctrl, 8, 4000) && "ring did not refill");
    assert(ctrl.rewindBeginScrub());
    assert(ctrl.rewindScrubbing());
    ctrl.stop();
    { std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex()); ctrl.rewind().clear(); }
    ctrl.start();
    assert(!ctrl.rewindScrubbing() && "start() left a scrub flagged live");
    assert(waitForFrames(ctrl, 3, 4000) && "capture did not resume after start()");

    ctrl.stop();   // dtor also joins, but be explicit

    // ── WASM path: tickFrame() captures too (no worker thread) ─────────────
    // The browser build drives the CPU via tickFrame() from the render loop
    // instead of the worker. Verify the same frame-boundary capture fires.
    {
        EmulationController wasm;
        {
            std::lock_guard<pom2::StateMutex> lk(wasm.stateMutex());
            Memory& mem = wasm.memory();
            mem.memWrite(0x0800, 0x4C);
            mem.memWrite(0x0801, 0x00);
            mem.memWrite(0x0802, 0x08);
            wasm.cpu().setProgramCounter(0x0800);
        }
        wasm.rewind().setEnabled(true);
        wasm.setMode(EmulationController::Mode::Running);
        for (int i = 0; i < 25; ++i) wasm.tickFrame();   // no start(); manual frames
        assert(ringSize(wasm) >= 20 && "tickFrame did not capture rewind frames");
        // And those frames restore.
        const size_t last = ringSize(wasm) - 1;
        const uint64_t c = frameCycle(wasm, last);
        assert(wasm.rewindSeek(last) == last);
        assert(liveCycle(wasm) == c);
    }

    // ── The cassette recording follows the rewind (CASSETTE-002) ──────────
    // A program that toggles the cassette output ($C020) without pause is
    // recording all the time. Seeking back cuts the tape to the frame's
    // length; seeking forward again inside the scrub puts it back; resuming
    // records from the frame on.
    {
        EmulationController m;
        {
            std::lock_guard<pom2::StateMutex> lk(m.stateMutex());
            Memory& mem = m.memory();
            const uint8_t loop[] = { 0xAD, 0x20, 0xC0,     // LDA $C020
                                     0x4C, 0x00, 0x08 };   // JMP $0800
            for (uint16_t i = 0; i < sizeof loop; ++i) mem.memWrite(0x0800 + i, loop[i]);
            m.cpu().setProgramCounter(0x0800);
        }
        m.rewind().setEnabled(true);
        m.setMode(EmulationController::Mode::Running);
        for (int i = 0; i < 20; ++i) m.tickFrame();
        m.setMode(EmulationController::Mode::Stopped);
        auto recorded = [&] {
            std::lock_guard<pom2::StateMutex> lk(m.stateMutex());
            return m.cassette().getRecordedTransitionCount();
        };
        auto markCount = [&](size_t i) {
            std::lock_guard<pom2::StateMutex> lk(m.stateMutex());
            return size_t(m.rewind().infoAt(i).sideMark & 0xFFFFFFFFu);
        };
        const size_t live = recorded();
        assert(live > 0 && "the loop records");
        assert(m.rewindBeginScrub());
        assert(m.rewindSeek(5) == 5);
        assert(recorded() == markCount(5) && recorded() < live && "seek back cuts the tape");
        const size_t last = ringSize(m) - 1;
        assert(m.rewindSeek(last) == last);
        assert(recorded() == markCount(last) && "seek forward puts it back");
        assert(m.rewindSeek(5) == 5);
        m.rewindEndAndResume(5);
        for (int i = 0; i < 3; ++i) m.tickFrame();
        m.setMode(EmulationController::Mode::Stopped);
        assert(recorded() > markCount(5) && "recording carries on from the frame");
    }

    // ── Resuming a scrub with Play cuts the ring at the frame left ─────────
    // `setMode(Running)` (toolbar Play, Machine > Run) is a resume too. The
    // frame left on is the cut, not the NEXT capture's cycle: old-timeline
    // frames stamped below that one would survive, and a seek onto one would
    // restore the timeline the user had left.
    {
        EmulationController m;
        {
            std::lock_guard<pom2::StateMutex> lk(m.stateMutex());
            Memory& mem = m.memory();
            mem.memWrite(0x0800, 0x4C);
            mem.memWrite(0x0801, 0x00);
            mem.memWrite(0x0802, 0x08);
            m.cpu().setProgramCounter(0x0800);
        }
        m.rewind().setEnabled(true);
        m.setMode(EmulationController::Mode::Running);
        for (int i = 0; i < 20; ++i) m.tickFrame();
        assert(ringSize(m) >= 15);
        m.setMode(EmulationController::Mode::Stopped);
        constexpr size_t kLeftOn = 5;
        assert(m.rewindSeek(kLeftOn) == kLeftOn);
        // A bigger budget (an accelerator, --speed) makes the next capture
        // land past frames 6-8's old stamps: a cut at that capture's cycle
        // would keep them, the cut at the frame left on keeps none.
        m.setCyclesPerFrame(m.getCyclesPerFrame() * 4);
        m.setMode(EmulationController::Mode::Running);
        m.tickFrame();
        assert(ringSize(m) == kLeftOn + 2 &&
               "the abandoned future survived a resume through Play");
    }

    // Play followed by Stop before the next capture must still commit the
    // branch. Shrinking history in that interval can shift the chosen frame
    // or evict it, so the cut must use the frame's cycle.
    for (const size_t cap : { size_t(20), size_t(16), size_t(1) }) {
        EmulationController m(AudioDevice::OutputMode::Offline);
        m.memory().memWrite(0x0800, 0x4C);   // JMP $0800
        m.memory().memWrite(0x0801, 0x00);
        m.memory().memWrite(0x0802, 0x08);
        m.cpu().setProgramCounter(0x0800);
        m.rewind().setEnabled(true);
        m.setMode(EmulationController::Mode::Running);
        for (int i = 0; i < 20; ++i) m.tickFrame();
        assert(ringSize(m) == 20);
        assert(m.rewindBeginScrub());
        constexpr size_t branchFrame = 8;
        assert(m.rewindSeek(branchFrame) == branchFrame);
        const uint64_t branchCycle = liveCycle(m);
        const uint64_t discardedCycle = frameCycle(m, branchFrame + 1);

        m.setMode(EmulationController::Mode::Running);
        m.setMode(EmulationController::Mode::Stopped);   // no frame captured
        m.rewind().setMaxFrames(cap);
        assert(m.rewindBeginScrub() == (cap > 1) &&
               "the old branch became the entire rewind history");
        if (cap > 1) {
            assert(ringSize(m) == cap - (19 - branchFrame) &&
                   "a second scrub exposed frames from the abandoned future");
            assert(m.rewindSeekToCycle(discardedCycle) == ringSize(m) - 1);
            assert(liveCycle(m) == branchCycle);

            const size_t previous = ringSize(m) - 2;
            assert(m.rewindSeek(previous) == previous);
            const uint64_t stepFrom = liveCycle(m);
            assert(m.requestStep());
            m.tickFrame();
            assert(liveCycle(m) == stepFrom + 3);   // one JMP
            assert(ringSize(m) == previous + 1);
            assert(frameCycle(m, previous) == stepFrom);
        } else {
            assert(ringSize(m) == 0);
            assert(m.rewindSeekToCycle(discardedCycle) == pom2::RewindBuffer::kNoFrame);
        }
    }

    // ── (8) A media write clears the ring ─────────────────────────────────
    // The ring never captures the MEDIA of a block device (up to 32 MiB), a
    // 3.5" image (800 KB) or a writable WOZ. Rolling RAM back over a ProDOS
    // SAVE while the volume stayed written cross-links blocks on the next
    // allocation. The policy is that a rewind may never CROSS such a write:
    // the storage leaf bumps `pom2::mediaWriteEpoch()` and the controller
    // drops the history at its next capture point.
    {
        EmulationController m;
        {
            std::lock_guard<pom2::StateMutex> lk(m.stateMutex());
            Memory& mem = m.memory();
            mem.memWrite(0x0800, 0x4C);
            mem.memWrite(0x0801, 0x00);
            mem.memWrite(0x0802, 0x08);
            m.cpu().setProgramCounter(0x0800);
        }
        m.rewind().setEnabled(true);
        m.setMode(EmulationController::Mode::Running);
        for (int i = 0; i < 25; ++i) m.tickFrame();
        const size_t before = ringSize(m);
        assert(before >= 20);

        // A guest block write, straight through the leaf that every HDV /
        // CFFA / SmartPort / 3.5" / WOZ write path funnels into.
        pom2::noteMediaWrite();

        m.tickFrame();
        const size_t after = ringSize(m);
        assert(after == 1 &&
               "the rewind ring was not cleared by a media write — a scrub "
               "could still cross it");

        // Steady state: no further clearing while nothing writes.
        for (int i = 0; i < 10; ++i) m.tickFrame();
        assert(ringSize(m) > after &&
               "the ring stopped growing after a media write");
    }

    // ── (9) begin-scrub on an EMPTY ring must not park the machine ────────
    // `rewindBeginScrub` must test the ring BEFORE it parks the worker. The
    // caller (Rewind_ImGui::beginScrubIfNeeded) sets `scrubbing_` only on a
    // true return, so a false one with the machine stopped leaves `releaseHold`
    // nothing to resume, and the ring fills only while Running: a permanent
    // freeze from ticking Record and holding F6 within one frame.
    {
        EmulationController e;
        e.rewind().setEnabled(true);
        e.setMode(EmulationController::Mode::Running);
        assert(ringSize(e) == 0 && "the case needs an empty ring");

        assert(!e.rewindBeginScrub() && "scrubbing an empty ring must fail");
        assert(e.getMode() == EmulationController::Mode::Running &&
               "a failed begin-scrub parked the machine with no scrub to "
               "release — the UI can never resume it");

        // The machine still runs, so the ring still fills, and a scrub then
        // works normally.
        for (int i = 0; i < 5; ++i) e.tickFrame();
        assert(ringSize(e) >= 3);
        assert(e.rewindBeginScrub());
        assert(e.getMode() == EmulationController::Mode::Stopped);
    }

    // ── (10) begin-scrub consults the media-write epoch ───────────────────
    // A printed page or a block flush that lands while the machine is STOPPED
    // never reaches `capture`'s epoch check, because nothing is capturing.
    // Entering a scrub is the moment that matters, so the check runs here too.
    {
        EmulationController e;
        {
            std::lock_guard<pom2::StateMutex> lk(e.stateMutex());
            Memory& mem = e.memory();
            mem.memWrite(0x0800, 0x4C);
            mem.memWrite(0x0801, 0x00);
            mem.memWrite(0x0802, 0x08);
            e.cpu().setProgramCounter(0x0800);
        }
        e.rewind().setEnabled(true);
        e.setMode(EmulationController::Mode::Running);
        for (int i = 0; i < 10; ++i) e.tickFrame();
        assert(ringSize(e) >= 5);

        // Stop first, THEN write: the ring has no capture point left to
        // notice the epoch bump.
        e.setMode(EmulationController::Mode::Stopped);
        pom2::noteMediaWrite();

        assert(!e.rewindBeginScrub() &&
               "a scrub was allowed to span an irreversible media write");
        assert(ringSize(e) == 0 && "the ring was not dropped at the scrub");
    }

    // ── (11) A media write DURING a scrub is caught at the seek ───────────
    // `rewindBeginScrub` checks the epoch on the way in and `capture` on the
    // way out, but while the worker is parked nothing captures. A UI-thread
    // eject or flush of a dirty HDV / 3.5" / WOZ, a printed page, or the
    // deferred 3.5" write-back thread can all bump the epoch between two drags
    // of the slider, so each seek checks it too: RAM must not roll back behind
    // a file that keeps the write.
    {
        EmulationController e;
        {
            std::lock_guard<pom2::StateMutex> lk(e.stateMutex());
            Memory& mem = e.memory();
            mem.memWrite(0x0800, 0x4C);
            mem.memWrite(0x0801, 0x00);
            mem.memWrite(0x0802, 0x08);
            e.cpu().setProgramCounter(0x0800);
        }
        e.rewind().setEnabled(true);
        e.setMode(EmulationController::Mode::Running);
        for (int i = 0; i < 20; ++i) e.tickFrame();
        assert(ringSize(e) >= 15);
        assert(e.rewindBeginScrub());
        const uint64_t live = liveCycle(e);

        pom2::noteMediaWrite();               // lands mid-scrub

        assert(e.rewindSeek(0) == pom2::RewindBuffer::kNoFrame &&
               "a seek rolled the machine back across a media write that "
               "landed during the scrub");
        assert(ringSize(e) == 0 && "the ring was not dropped at the seek");
        assert(liveCycle(e) == live && "the live machine moved");
        e.rewindEndAndResume(0);
        assert(liveCycle(e) >= live && "resume rolled the machine back");
        assert(e.getMode() == EmulationController::Mode::Running);
    }

    // ── (12) A scrub left by Play or Step: no replay starts on its frame ──
    // A seek restores the frame's state but not its keyboard or pointer, so
    // the machine resumes with the LIVE input, and a Step Back replaying from
    // the frame would use the input it had recorded. Both ways out of a scrub
    // — the panel's rewindEndAndResume, and toolbar Play or a Step (setMode,
    // the queued cut) — put a replay barrier on the frame; the way back
    // reopens once the machine has run on.
    for (const bool panel : {false, true}) {
        EmulationController e;
        {
            std::lock_guard<pom2::StateMutex> lk(e.stateMutex());
            Memory& mem = e.memory();
            mem.memWrite(0x0800, 0x4C);
            mem.memWrite(0x0801, 0x00);
            mem.memWrite(0x0802, 0x08);
            e.cpu().setProgramCounter(0x0800);
        }
        e.rewind().setEnabled(true);
        e.setMode(EmulationController::Mode::Running);
        for (int i = 0; i < 12; ++i) e.tickFrame();
        e.setMode(EmulationController::Mode::Stopped);
        assert(e.rewindBeginScrub());
        constexpr size_t kLeftOn = 5;
        assert(e.rewindSeek(kLeftOn) == kLeftOn);
        if (panel) {
            e.rewindEndAndResume(kLeftOn);
            e.setMode(EmulationController::Mode::Stopped);
        }
        for (int i = 0; i < 3; ++i) { e.requestStep(1); e.tickFrame(); }
        assert(!e.rewindScrubbing());
        const char* why = nullptr;
        bool canGoBack = false;
        {
            std::lock_guard<pom2::StateMutex> lk(e.stateMutex());
            canGoBack = e.debugCanStepBack(&why);
        }
        if (canGoBack) {
            std::fprintf(stderr, "a %s left a scrub and Step Back may still replay from "
                         "the frame it left on\n", panel ? "panel Play" : "Step");
            assert(false);
        }
        assert(why && std::strstr(why, "Something happened here") &&
               "refused for another reason than the frame's barrier");
        // Run on: the frames captured after the barrier open the way back.
        e.setMode(EmulationController::Mode::Running);
        for (int i = 0; i < 3; ++i) e.tickFrame();
        e.setMode(EmulationController::Mode::Stopped);
        for (int i = 0; i < 3; ++i) { e.requestStep(1); e.tickFrame(); }
        assert(e.debugStepBack() && "the way back did not reopen after running on");
    }

    // ── (13) A frame comes back at the accelerator speed it was made at ───
    // The multiplier is the controller's, in no blob. A frame restored under
    // the speed of now would have the next slice rescale the cards' clocks and
    // the beam over what was just put back. Every verb that restores a frame.
    for (const int verb : {0, 1, 2}) {
        EmulationController e;
        const auto capture = [&e] {
            std::vector<uint8_t> blob;
            pom2::SnapshotWriter w(blob);
            pom2::captureMachineState(w, e.cpu(), e.memory(), /*includeSlots=*/true);
            return blob;
        };
        e.setZipChipInstalled(true);
        {
            std::lock_guard<pom2::StateMutex> lk(e.stateMutex());
            Memory& mem = e.memory();
            mem.slotBus().plug(2, std::make_unique<pom2::PassportMidiCard>(2));
            mem.memWrite(0x0800, 0x4C);
            mem.memWrite(0x0801, 0x00);
            mem.memWrite(0x0802, 0x08);
            e.cpu().setProgramCounter(0x0800);
        }
        e.rewind().setEnabled(true);
        e.setMode(EmulationController::Mode::Running);
        std::vector<std::vector<uint8_t>> ran;
        std::vector<double> hz;
        const auto tick = [&] {
            e.tickFrame();
            std::lock_guard<pom2::StateMutex> lk(e.stateMutex());
            ran.push_back(capture());
            hz.push_back(e.emulatedCpuClockHz());
        };
        for (int i = 0; i < 4; ++i) tick();
        {
            std::lock_guard<pom2::StateMutex> lk(e.stateMutex());
            Memory& mem = e.memory();
            for (int i = 0; i < 4; ++i) mem.memWrite(0xC05A, 0x5A);   // unlock
            mem.memWrite(0xC05A, 0x00);                               // disabled: stock speed
        }
        for (int i = 0; i < 4; ++i) tick();
        assert(hz[1] > 2.0 * hz[7] && "the accelerator did not change speed");
        assert(ringSize(e) == ran.size());
        constexpr size_t kOn = 1;
        const auto live = [&] { std::lock_guard<pom2::StateMutex> lk(e.stateMutex()); return capture(); };
        assert(e.rewindBeginScrub());
        if (verb == 0)      assert(e.rewindSeek(kOn) == kOn);
        else if (verb == 1) assert(e.rewindSeekToCycle(frameCycle(e, kOn)) == kOn);
        if (verb < 2) {
            assert(e.emulatedCpuClockHz() == hz[kOn] && "the frame came back at another speed");
            assert(live() == ran[kOn] && "the machine is not on the frame");
            assert(e.rewindSeek(6) == 6);                             // and forward again
            assert(e.emulatedCpuClockHz() == hz[6] && live() == ran[6]);
        }
        e.rewindEndAndResume(kOn);
        assert(e.emulatedCpuClockHz() == hz[kOn] && live() == ran[kOn]);
        e.tickFrame();
        assert(live() == ran[kOn + 1] && "the resumed run is not the run it left");
        e.setMode(EmulationController::Mode::Stopped);
    }

    std::printf("Rewind transport: OK (park + frozen + seek + seekToCycle + "
                "resume + bare-resume + tickFrame + media-write clear + "
                "empty-ring scrub + scrub-time media epoch + mid-scrub "
                "media epoch)\n");
    return 0;
}
