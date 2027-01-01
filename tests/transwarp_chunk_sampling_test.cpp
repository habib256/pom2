// The TransWarp's multiplier is sampled per chunk, not per frame — 2026-09-09.
//
// A slow window that opens mid-frame (a program that starts hammering a
// stock-speed slot) used to leave the whole frame at 3.3× because the
// frame's cycle budget had been fixed from the multiplier read at its
// start. The frame is budgeted in base cycles now and the multiplier is
// re-read per 4096-cycle chunk. Three frames through the single-threaded
// tickFrame() path: no window (full 3.3×), a window open from the first
// cycle (1× throughout), and a window opening a third of the way in — the
// case per-frame sampling got wrong by a factor of ~2.7.

#include "EmulationController.h"
#include "M6502.h"
#include "Memory.h"
#include "SlotBus.h"
#include "TranswarpCard.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>

namespace {

constexpr int kBase = POM2_TIMING_NTSC.cyclesPerFrame;   // one NTSC video frame, base cycles

// $0800: a NOP run of `nops` bytes (2 cycles each), then a loop that reads
// slot 6's device select ($C0E0 — stock speed on the shipped DIP block) and
// jumps back to itself: window permanently open from there on.
void load(EmulationController& ctrl, int nops)
{
    auto st = ctrl.lockState();
    uint16_t a = 0x0800;
    for (int i = 0; i < nops; ++i) st.memory().memWrite(a++, 0xEA);
    const uint16_t loop = a;
    st.memory().memWrite(a++, 0xAD); st.memory().memWrite(a++, 0xE0); st.memory().memWrite(a++, 0xC0);  // LDA $C0E0
    st.memory().memWrite(a++, 0x4C); st.memory().memWrite(a++, static_cast<uint8_t>(loop)); st.memory().memWrite(a++, static_cast<uint8_t>(loop >> 8));
    st.cpu().setProgramCounter(0x0800);
}

// A pure NOP loop: never touches a slot, so the card never slows.
void loadPureNops(EmulationController& ctrl)
{
    auto st = ctrl.lockState();
    for (uint16_t a = 0x0800; a < 0x0900; ++a) st.memory().memWrite(a, 0xEA);
    st.memory().memWrite(0x0900, 0x4C); st.memory().memWrite(0x0901, 0x00); st.memory().memWrite(0x0902, 0x08);
    st.cpu().setProgramCounter(0x0800);
    st.cpu().clearInFlightCycles();   // the host's writes above are no instruction
}

long frameCycles(EmulationController& ctrl)
{
    long before, after;
    { auto st = ctrl.lockState(); before = static_cast<long>(st.memory().getCycleCounter()); }
    ctrl.tickFrame();
    { auto st = ctrl.lockState(); after = static_cast<long>(st.memory().getCycleCounter()); }
    return after - before;
}

EmulationController* make(std::unique_ptr<EmulationController>& holder)
{
    holder = std::make_unique<EmulationController>();
    EmulationController& ctrl = *holder;
    ctrl.setCyclesPerFrame(kBase);
    {
        auto st = ctrl.lockState();
        auto card = std::make_unique<pom2::TranswarpCard>(4);
        card->setMemory(&st.memory());
        st.memory().slotBus().plug(4, std::move(card));
    }
    ctrl.setMode(EmulationController::Mode::Running);   // tickFrame runs a frame in Running
    return holder.get();
}

}  // namespace

int main()
{
    std::unique_ptr<EmulationController> h;
    // 1. No window: the frame is 3.3× the base budget.
    {
        EmulationController& c = *make(h);
        loadPureNops(c);
        const long n = frameCycles(c);
        std::printf("  no window:           %ld CPU cycles in a frame (expect ~%d)\n", n, static_cast<int>(kBase * 53 / 16));
        assert(n > kBase * 3.3 && n < kBase * 3.33 && "acceleration lost");
    }
    // 2. Window open from the first cycle: the frame is the base budget.
    {
        EmulationController& c = *make(h);
        load(c, 0);
        const long n = frameCycles(c);
        // The first chunk runs at 3.3× (the multiplier is read before the
        // loop's first access), so up to one chunk of slack sits on top.
        std::printf("  window from cycle 0: %ld CPU cycles (expect %d..%d)\n", n, kBase, kBase + 4096);
        assert(n >= kBase * 0.98 && n <= kBase + 4096 + 256);
    }
    // 3. Window opening a third of the way in: 7000 CPU cycles of NOPs at
    //    3.3× (2000 base), then 1× for the remaining ~15045 base cycles.
    //    Per-frame sampling answered ~56 470; per-chunk lands near 22 000
    //    (the chunk in which the window opens finishes at 3.3×, up to ~4096
    //    CPU cycles of slack).
    {
        EmulationController& c = *make(h);
        load(c, 3500);
        const long n = frameCycles(c);
        std::printf("  window at 1/3 frame: %ld CPU cycles (expect ~22 000, per-frame gave ~56 470)\n", n);
        assert(n > 18000 && n < 30000 && "the multiplier is still sampled once per frame");
    }
    // 4. A paddle times out once: the $C070 that starts it also opens the
    //    card's 1 MHz window, and the axis used to charge again at its end.
    {
        EmulationController& c = *make(h);
        loadPureNops(c);
        c.setCyclesPerFrame(37);
        uint64_t strobed = 0;
        {
            auto st = c.lockState();
            st.memory().setPaddle(0, 127);
            (void)st.memory().memRead(0xC070);
            strobed = st.memory().videoNow();
        }
        bool low = false;
        uint64_t fell = 0;
        for (int i = 0; i < 400; ++i) {
            c.tickFrame();
            auto st = c.lockState();
            const bool high = (st.memory().memRead(0xC064) & 0x80) != 0;
            if (!high && !low) { low = true; fell = st.memory().videoNow() - strobed; }
            assert((!low || !high) && "a timer that ran out stays out");
        }
        std::printf("  paddle 127 under the card: out after %llu cycles (1399 + a read)\n",
                    static_cast<unsigned long long>(fell));
        assert(low && fell >= 1399 && fell < 1399 + 60);
    }
    // 5. The beam loses nothing at a change of speed: a window opened every
    //    few instructions, against the sum of cycles over the speed of each.
    {
        EmulationController& c = *make(h);
        {
            auto st = c.lockState();
            uint16_t a = 0x0800;
            for (uint8_t b : {0xAD, 0xE0, 0xC0}) st.memory().memWrite(a++, b);
            for (int i = 0; i < 20; ++i) st.memory().memWrite(a++, 0xEA);
            for (uint8_t b : {0x4C, 0x00, 0x08}) st.memory().memWrite(a++, b);
            st.cpu().setProgramCounter(0x0800);
        }
        c.setCyclesPerFrame(1);                   // one instruction a tick
        double expectBeam = 0.0;
        uint64_t from = 0, cycles = 0;
        { auto st = c.lockState(); from = st.memory().videoNow(); cycles = st.memory().getCycleCounter(); }
        for (int i = 0; i < 20000; ++i) {
            double speed = 1.0;
            { auto st = c.lockState(); speed = st.memory().cpuSpeedMultiplier(); }
            c.tickFrame();
            auto st = c.lockState();
            expectBeam += static_cast<double>(st.memory().getCycleCounter() - cycles) / speed;
            cycles = st.memory().getCycleCounter();
        }
        auto st = c.lockState();
        const double beam = static_cast<double>(st.memory().videoNow() - from);
        std::printf("  beam over 20 000 instructions: %.0f, expected %.0f\n", beam, expectBeam);
        assert(std::abs(beam - expectBeam) < expectBeam * 0.001);
    }
    std::puts("transwarp_chunk_sampling OK");
    return 0;
}
