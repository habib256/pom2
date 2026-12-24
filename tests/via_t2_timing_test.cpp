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

// 6522 timer + interrupt-flag timing (Via6522 unit level).
//
// Two edges per timer shot, pinned separately:
//
//  - the IFR flag, readable at N+2 after the CxH write — the cycle the
//    counter shows $FFFF. mb-audit (tomcw, the AppleWin author's suite, run
//    on real WDC / Rockwell 65C22 Mockingboards and Phasors) polls IFR on
//    the 5th cycle of `LDA (zp),Y` exactly there: T6522_F (T1), T6522_10/11
//    (T1 and T2 data tables).
//  - the /IRQ pin as the CPU acts on it, at N+3 — MAME's `TIMERn_VALUE +
//    IFR_DELAY` (`6522via.cpp:941`, :957-960). The real 6502 samples IRQ on
//    an instruction's penultimate cycle, POM2's core at its boundary, so a
//    flag raised on the last cycle is held off the pin for one more
//    (`Via6522::irqOut`). A Timer-2-synced beam-racer (French Touch DIX:
//    `T2 = 7512 − latency`, the latency folding this delay + the IRQ
//    sequence) lands its mid-scanline effect on the intended byte only with
//    the interrupt at N+3 — POM2 once fired at N+1, two bytes early.
//
// Before 2026-10-31 both edges were N+3, which kept the interrupts right and
// read IFR one cycle late; mb-audit stopped at 11:0F:00.
//
// ORA / IFR.CA1: MAME's `CLR_PA_INT()` (`6522via.cpp:99`) runs on ANY access
// to register 1 (ORA) — read (:676) or write (:875) — clearing IFR.CA1 and,
// unless CA2 is in independent-interrupt mode (`CA2_IND_IRQ`, :51), IFR.CA2.
// [B] W65C22 data sheet, interrupt flag table p. 26 (text), the same: IFR0 and
// IFR1 are cleared by "Read or write ORA", IFR0 not when CA2 is an
// "independent" input; register $F is 'Same as Reg 1 except no "Handshake"'.
// Register $F (ORANH) is side-effect-free (:690-700, :888-896). Since
// setCa1NegativeEdge() can latch IFR.CA1 (Sound II SSI263 wiring), a driver
// acking via the standard ORA access must not see a stuck IRQ.

#include "Via6522.h"

#include <cassert>
#include <cstdio>
#include <vector>

using pom2::Via6522;

namespace {
constexpr uint8_t ORA = 0x1, T1CL = 0x4, T1CH = 0x5, T1LL = 0x6;
constexpr uint8_t T2CL = 0x8, T2CH = 0x9, ACR = 0xB, PCR = 0xC, ORANH = 0xF;
constexpr uint8_t IFR_CA2 = 0x01;
constexpr uint8_t IFR_CA1 = 0x02;
constexpr uint8_t IFR_T1 = 0x40;
constexpr uint8_t IFR_T2 = 0x20;

// Cycles from the T2CH write until IFR.T2 latches, advancing one cycle at a
// time (so the test is independent of any chunk granularity).
// `pin` = when irqOut() first holds instead (IER.T2 enabled).
int t2FireCycle(int n, bool pin = false) {
    Via6522 via;
    if (pin) via.write(0xE, 0x80 | IFR_T2);   // IER: enable T2
    via.write(ACR, 0x00);                 // T2 timed phase-2 mode (ACR bit5 = 0)
    via.write(T2CL, n & 0xFF);            // low latch
    via.write(T2CH, (n >> 8) & 0xFF);     // high latch → load counter + arm
    for (int c = 1; c <= n + 16; ++c) {
        via.advance(1);
        if (pin ? via.irqOut() : (via.ifr & IFR_T2) != 0) return c;
    }
    return -1;
}

// Cycles from the T1CH write until IFR.T1 first latches (one-shot mode).
int t1FirstShotCycle(int n, bool pin = false) {
    Via6522 via;
    if (pin) via.write(0xE, 0x80 | IFR_T1);   // IER: enable T1
    via.write(ACR, 0x00);                 // T1 one-shot
    via.write(T1LL, n & 0xFF);            // latch low
    via.write(T1CH, (n >> 8) & 0xFF);     // latch high → load counter + arm
    for (int c = 1; c <= n + 16; ++c) {
        via.advance(1);
        if (pin ? via.irqOut() : (via.ifr & IFR_T1) != 0) return c;
    }
    return -1;
}

void testT1FirstShotTiming()
{
    // First shot: IFR.T1 at N+2 (mb-audit T6522_F), the pin at N+3 (MAME
    // `TIMER1_VALUE + IFR_DELAY`, `6522via.cpp:941`).
    for (int n : {0, 1, 10, 100, 1000, 7479, 0x3FFF}) {
        const int c = t1FirstShotCycle(n);
        const int p = t1FirstShotCycle(n, true);
        std::printf("  T1=%d → IFR.T1 at cycle %d, /IRQ at %d\n", n, c, p);
        assert(c == n + 2 && "T1 first-shot IFR != N+2 (mb-audit T6522_F)");
        assert(p == n + 3 && "T1 first-shot /IRQ != N+3 (MAME TIMER1_VALUE+IFR_DELAY)");
    }

    // Continuous mode: IFR at N+2, then every **N+2** — the hardware
    // free-run period (the pin trails each flag by the one cycle above).
    //
    // This assertion used to demand N+3 for the reload too, copying MAME's
    // `t1_tick` (:536-543), which adds IFR_DELAY on every reload. That is a
    // MAME divergence, not hardware: IFR_DELAY is the one-off underflow→IFR
    // latency, and folding it into the recurring period stretches every
    // interval by a cycle. Harmless for a music tick; fatal when T1 is used
    // as a frame clock, because the error accumulates.
    //
    // Ground truth is French Touch "MAD EFFECT", which arms T1 as its PAL
    // frame clock and states the arithmetic in `Sources/main.a` (GPLv3,
    // shipped in disks_5.4/demo/madef/):
    //     ; PAL delay = 65*(192+70+50) = 20280
    //     ; -2 (6522 takes 2 cycles to generate INT)
    //     ; = 20278 = $4F36
    // period == latch + 2. Under N+3 its 192-line beam-raced loop slid one
    // cycle per frame until scanlines fell into VBL and were dropped — and
    // MAME, which keeps N+3, renders the demo wrong for the same reason.
    // Detailed period coverage lives in `via_t1_continuous_period`.
    {
        constexpr int n = 100;
        Via6522 via;
        via.write(ACR, 0x40);             // T1 continuous
        via.write(T1LL, n);
        via.write(T1CH, 0);
        int fires = 0, last = 0;
        for (int c = 1; c <= 3 * (n + 3); ++c) {
            via.advance(1);
            if (via.ifr & IFR_T1) {
                ++fires;
                std::printf("  T1 continuous fire %d at cycle %d\n", fires, c);
                const int expect = fires * (n + 2);
                assert(c == expect &&
                       "T1 continuous: IFR at N+2, then period N+2");
                last = c;
                (void)via.read(T1CL);     // clear IFR.T1, keep counting
            }
        }
        (void)last;
        assert(fires == 3);
    }
    std::printf("OK t1 timing (IFR at N+2, pin at N+3, continuous period N+2)\n");
}

void testOraAccessClearsCa1()
{
    // PCR.0 = 0 (negative edge active — Sound II default). Latch CA1.
    Via6522 via;
    via.write(PCR, 0x00);
    via.ifr |= IFR_CA2;                   // pre-set CA2 too (no setter — POM2
                                          // never raises it; pin the clear)
    via.setCa1NegativeEdge();
    assert(via.ifr & IFR_CA1);

    // Reading ORANH ($F) must NOT clear (MAME 6522via.cpp:690-700).
    (void)via.read(ORANH);
    assert(via.ifr & IFR_CA1);
    assert(via.ifr & IFR_CA2);
    via.write(ORANH, 0x55);               // writes either (:888-896)
    assert(via.ifr & IFR_CA1);
    assert(via.ifr & IFR_CA2);

    // Reading ORA clears CA1 + CA2 (CA2 not independent, PCR=0) —
    // MAME CLR_PA_INT() at 6522via.cpp:676.
    (void)via.read(ORA);
    assert(!(via.ifr & IFR_CA1) && "ORA read must clear IFR.CA1");
    assert(!(via.ifr & IFR_CA2) && "ORA read must clear IFR.CA2 (dependent mode)");

    // Writing ORA clears too (MAME :875).
    via.setCa1NegativeEdge();
    via.ifr |= IFR_CA2;
    via.write(ORA, 0xAA);
    assert(!(via.ifr & IFR_CA1) && "ORA write must clear IFR.CA1");
    assert(!(via.ifr & IFR_CA2));

    // CA2 independent-interrupt mode: PCR[3:1] = 001 → (pcr & 0x0A) ==
    // 0x02 (MAME CA2_IND_IRQ, 6522via.cpp:51). ORA access still clears
    // CA1 but leaves CA2 latched.
    via.write(PCR, 0x02);
    via.setCa1NegativeEdge();
    via.ifr |= IFR_CA2;
    (void)via.read(ORA);
    assert(!(via.ifr & IFR_CA1));
    assert((via.ifr & IFR_CA2) && "independent CA2 must survive ORA access");

    std::printf("OK ora access clears CA1 (+CA2 unless independent)\n");
}
}  // namespace

// Bug hunt #8: an ACR write in the two cycles before a T1 underflow used to
// throw the interrupt 65536 cycles into the future. The re-arm un-biased a
// RUNNING counter by 2 and masked to 16 bits, so counters 0 and 1 wrapped to
// $FFFE / $FFFF and the fire landed 64 ms late — once per ~period/2 ACR
// writes for any driver that re-writes ACR while T1 free-runs. Whatever cycle
// the ACR write lands on, and whether T1 started one-shot or continuous, the
// first IFR.T1 must still latch at N+2.
void testAcrWriteNeverMovesALiveT1()
{
    const int N = 100;
    for (const uint8_t start : {uint8_t{0x00}, uint8_t{0x40}}) {
        for (int k = 1; k <= N + 6; ++k) {
            Via6522 via;
            via.write(ACR, start);
            via.write(T1LL, N & 0xFF);
            via.write(T1CH, (N >> 8) & 0xFF);
            int fired = -1;
            for (int c = 1; c <= N + 8; ++c) {
                if (c == k) via.write(ACR, 0x40);
                via.advance(1);
                if (via.ifr & IFR_T1) { fired = c; break; }
            }
            if (fired != N + 2) {
                std::printf("  ACR<-$40 at cycle %d (start ACR=$%02X): IFR.T1 "
                            "at %d, want %d\n", k, start, fired, N + 2);
                assert(false && "an ACR write moved a live T1's underflow");
            }
        }
    }
    std::printf("OK acr write never moves a live T1\n");
}


// IFR bit 7 is the OR of the ENABLED flags — the same node that drives /IRQ
// on the chip, so it rises with the flag. Only the pin is held one cycle
// (irqOut(), the 6502's penultimate-cycle sampling); a register read at
// N + 2 sees $C0 / $A0 (bug hunt 2026-10-31: bit 7 followed the held pin).
void testIfrBit7RisesWithTheFlag()
{
    constexpr uint8_t IFR_REG = 0xD, IER_REG = 0xE;
    for (const bool t2 : {false, true}) {
        const uint8_t flag = t2 ? IFR_T2 : IFR_T1;
        for (int n : {0, 10, 1000}) {
            Via6522 via;
            via.write(IER_REG, 0x80 | flag);
            via.write(ACR, 0x00);
            via.write(t2 ? T2CL : T1LL, n & 0xFF);
            via.write(t2 ? T2CH : T1CH, (n >> 8) & 0xFF);
            for (int c = 1; c < n + 2; ++c) via.advance(1);
            assert(via.read(IFR_REG) == 0x00);
            via.advance(1);                                  // N + 2: the edge
            const uint8_t ifr = via.read(IFR_REG);
            std::printf("  %s=%d: IFR at N+2 = $%02X, pin %d\n", t2 ? "T2" : "T1", n, ifr,
                        via.irqOut() ? 1 : 0);
            assert(ifr == (0x80 | flag) && "IFR bit 7 lags the enabled flag it summarises");
            assert(!via.irqOut() && "the pin is still held on the flag's own cycle");
            via.advance(1);
            assert(via.irqOut() && "the pin follows one cycle later");
        }
    }
}

int main()
{
    {
        Via6522 via;
        constexpr uint8_t ier = 0x0E;
        via.write(ier, 0xC2); // enable T1 and CA1
        via.write(ier, 0xA0); // also enable T2
        assert(via.read(ier) == 0xE2);
        via.write(ier, 0x42); // clear T1 and CA1
        assert(via.read(ier) == 0xA0);
    }
    testAcrWriteNeverMovesALiveT1();
    testIfrBit7RisesWithTheFlag();
    for (int n : {0, 1, 10, 100, 1000, 7479, 0x3FFF}) {
        const int c = t2FireCycle(n);
        const int p = t2FireCycle(n, true);
        std::printf("  T2=%d → IFR.T2 at cycle %d, /IRQ at %d\n", n, c, p);
        assert(c == n + 2 && "T2 IFR != N+2 (mb-audit T6522_11)");
        assert(p == n + 3 && "T2 /IRQ != N+3 (MAME TIMER2_VALUE+IFR_DELAY, DIX)");
    }

    // One-shot: only ONE interrupt per T2CH write — after firing, further
    // counting must NOT re-raise IFR.T2 (MAME `m_t2_active = 0` after fire).
    {
        Via6522 via;
        via.write(ACR, 0x00);
        via.write(T2CL, 5);
        via.write(T2CH, 0);
        for (int c = 0; c < 8; ++c) via.advance(1);   // IFR at cyc 7 (=5+2)
        assert(via.ifr & IFR_T2);
        via.read(T2CL);                                // T2CL read clears IFR.T2
        assert(!(via.ifr & IFR_T2));
        for (int c = 0; c < 0x20000; ++c) via.advance(1);  // counter wraps fully
        assert(!(via.ifr & IFR_T2) && "T2 one-shot re-fired (should arm once per T2CH)");
    }

    // ── T2 read-back: the hardware line `written + 1 - elapsed` ─────────
    // Same rule as T1 (commit c58528a, measured on real hardware via
    // TRIBU): the counter loads on the phi2 AFTER the CxH write, and T2 is
    // the identical silicon. MAME's -2 bias read one LOW — the drift class
    // that made DIX rasters crawl on T1. The line must also be continuous
    // through the one-shot underflow (free-running counter afterwards).
    {
        Via6522 via;
        via.write(ACR, 0x00);
        via.write(T2CL, 100);
        via.write(T2CH, 0);                    // N = 100
        int elapsed = 0;
        auto rb = [&]() {
            const int lo = via.read(T2CL);
            const int hi = via.read(T2CH);
            return (hi << 8) | lo;
        };
        for (int e : {1, 2, 50, 100, 101, 102}) {
            while (elapsed < e) { via.advance(1); ++elapsed; }
            const int expect = (100 + 1 - e) & 0xFFFF;
            const int got = rb();
            std::printf("  T2 rb at e=%d → %04X (want %04X)\n", e, got, expect);
            assert(got == expect && "T2 read-back != written+1-elapsed");
        }
        while (elapsed < 105) { via.advance(1); ++elapsed; }   // IFR at 102
        assert(rb() == ((100 + 1 - 105) & 0xFFFF) &&
               "T2 read-back line must be continuous through the underflow");
    }

    testT1FirstShotTiming();
    testOraAccessClearsCa1();

    // A restore re-derives the one-cycle hold from the restored state, not
    // from the live object (bug hunt 2026-12-09).
    {
        Via6522 src;
        src.write(0xE, 0x80 | IFR_T1);
        src.write(ACR, 0x00);
        src.write(0x4, 10);                    // T1CL
        src.write(0x5, 0);                     // T1CH: load + arm
        src.advance(12);                       // the underflow's own cycle
        assert(!src.irqOut() && "the fresh flag holds the line one cycle");
        std::vector<uint8_t> blob;
        src.appendSnapshot(blob);
        Via6522 dst;                           // holds no fresh flag
        dst.loadSnapshot(blob.data());
        assert(dst.irqOut() == src.irqOut() && "restored: same line as the source");
        src.advance(2);
        assert(src.irqOut());
        blob.clear(); src.appendSnapshot(blob);
        Via6522 holder;                        // holds a fresh flag of its own
        holder.write(0xE, 0x80 | IFR_T1); holder.write(0x4, 10); holder.write(0x5, 0);
        holder.advance(12);
        holder.loadSnapshot(blob.data());
        assert(holder.irqOut() && "an old flag is on the pin after a restore");
    }
    // Entering T2 pulse counting with the counter on 0 wraps it: the state
    // stays inside the snapshot bounds (bug hunt 2026-12-09).
    {
        Via6522 via;
        via.write(ACR, 0x00);
        via.write(T2CL, 0); via.write(T2CH, 0);
        via.advance(2);
        via.write(ACR, 0x20);
        std::vector<uint8_t> blob;
        via.appendSnapshot(blob);
        assert(Via6522::snapshotCountersInRange(blob.data(), 0) &&
               "pulse mode from 0 stays in range");
        assert(via.read(T2CL) == 0xFE && via.read(0x9) == 0xFF && "read-back $FFFE");
    }

    std::printf("OK via_t2_timing\n");
    return 0;
}
