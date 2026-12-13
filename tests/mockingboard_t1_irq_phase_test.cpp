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

// The Mockingboard MMIO access-cycle sync — the fix OLDSKOOL FORT ET VERT
// (French Touch, SHADOW 2021) depends on.
//
// A stable-raster T1-IRQ demo reads the FREE-RUNNING VIA T1 counter ($C404)
// inside its handler to phase-measure the beam and dispatch. That read must
// reflect the counter as of the access's DATA cycle — the last cycle of the
// instruction that performs it — because a real 6522 has already decremented
// T1 on that φ2. POM2's lazy sync uses `getCycleCountNow() = cycleCounter +
// cpu.cycles`, and cpu.cycles does NOT yet count the in-flight data cycle, so
// without the +1 in `MockingboardCard::syncToCpuCycle()` the counter reads one
// too high. In OLDSKOOL that one count wrapped a `mem[$03] - T1CL - $19` phase
// from $00 to $FF, jumping a self-modified BVC into a slice that RTS'd off the
// 3-byte IRQ frame -> SP=0 -> crash ~10 s in.
//
// This pins the mechanism WITHOUT the disk: arm T1 free-running, peek the raw
// counter just before an executed `LDA $C404`, run the instruction, and
// require the value the CPU read to reflect the data cycle (4-cycle LDA abs ->
// counter advanced to cycleCounter+4, then the -1 read-back). Reverting the +1
// yields one-too-high and fails here.
//
// Distinct from via_t1_rearm_chain (direct VIA read-back, no MMIO sync — the
// -1 bias TRIBU's closed-loop re-arm needs, which this fix leaves untouched)
// and mockingboard_sync_smoke (MMIO/batch convergence over a window).

#include "M6502.h"
#include "Memory.h"
#include "Mockingboard.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <memory>
#include <utility>

// MockingboardCard lives in the global namespace.

// A debug hook that is ATTACHED but never stops anything — the shape the CPU
// is left in after a step-over fires and the transient that armed it is
// dropped. `M6502::step` gates its interrupt-entry split on the hook POINTER
// (see the comment there: testing an "armed" flag on that path costs 7.2 %),
// so an idle hook left attached still splits an IRQ entry into two
// `advanceCycles` calls and moves the sub-instruction phase this test pins.
// `EmulationController::runCpuSlice` therefore detaches it as soon as nothing
// is armed — pinned by `debugger` case "idle hook detaches". Here we pin the
// other half: with a hook attached and nothing armed, the phase read is
// IDENTICAL, so a debugging session that has gone quiet cannot drift OLDSKOOL.
class IdleHook : public M6502DebugHook
{
public:
    bool onInstruction(uint16_t) override { calls++; return false; }
    int  calls = 0;
};

// The probe: arm T1 free-running, peek the raw counter just before an
// executed `LDA $C404`, run it, and return { value read, expected }.
static std::pair<uint8_t, uint8_t> phaseProbe(M6502DebugHook* hook)
{
    Memory mem;
    M6502  cpu(&mem);
    auto cardp = std::make_unique<MockingboardCard>(4);
    cardp->setCpu(&cpu);
    MockingboardCard* card = cardp.get();
    mem.slotBus().plug(4, std::move(cardp));
    cpu.hardReset();
    cpu.setDebugHook(hook);
    mem.slotBus().reset();

    // Program at $0300: arm T1 continuous (latch $2000, no underflow in
    // window) via executed stores, a few NOPs to settle, then `LDA $C404`.
    uint16_t p = 0x0300;
    auto emit = [&](std::initializer_list<uint8_t> bytes) {
        for (uint8_t b : bytes) mem.memWrite(p++, b);
    };
    emit({0xA9, 0x00, 0x8D, 0x06, 0xC4});   // LDA #$00 ; STA $C406 (T1LL)
    emit({0xA9, 0x20, 0x8D, 0x07, 0xC4});   // LDA #$20 ; STA $C407 (T1LH)
    emit({0xA9, 0x40, 0x8D, 0x0B, 0xC4});   // LDA #$40 ; STA $C40B (ACR continuous)
    emit({0xA9, 0x20, 0x8D, 0x05, 0xC4});   // LDA #$20 ; STA $C405 (T1CH arms)
    for (int i = 0; i < 4; ++i) emit({0xEA});                // settle
    const uint16_t ldaPc = p;
    emit({0xAD, 0x04, 0xC4});               // LDA $C404 (the phase read)
    emit({0xEA});

    cpu.setProgramCounter(0x0300);
    // `run(1)` rather than `step()`: the per-instruction hook is consulted by
    // `M6502::run`'s debugged loop, not by `step()`. One instruction either
    // way (run returns as soon as the budget is met), and the same driver is
    // used with and without a hook so the two probes are comparable.
    while (cpu.getProgramCounter() != ldaPc) cpu.run(1);

    // Peek T1 as of the pre-instruction cycle — no sync. Since 2026-09-12
    // the peek answers what a GUEST read would (`counterReadback`, the -1
    // bias), so the gap below is the cycle count alone.
    const uint16_t peekBefore =
        static_cast<uint16_t>(card->peekViaRegister(0, 0x04)) |
        static_cast<uint16_t>(card->peekViaRegister(0, 0x05) << 8);

    cpu.run(1);                                  // execute LDA $C404
    const uint8_t got = cpu.getAccumulator();    // value the CPU read

    // LDA abs = 4 cycles; the data-cycle sync lands on cycleCounter+4, and
    // both sides now carry the same -1 read-back: got == (peekBefore - 4).
    const uint8_t expected = static_cast<uint8_t>((peekBefore - 4) & 0xFF);
    return { got, expected };
}

// ── The same read, but as the IRQ handler's FIRST instruction ────────────
//
// A 6502 spends 7 bus cycles vectoring (push PCH/PCL/P + the two vector
// fetches) BEFORE it fetches the handler's first opcode, so a real 6522 has
// already been clocked 7 times by the time that instruction reads T1. POM2's
// `M6502::step` used to fold those 7 into the single epilogue
// `Memory::advanceCycles`, i.e. AFTER the handler's first instruction had
// already run — so `syncToCpuCycle` saw a bus 7 cycles behind and the read
// came out 7 too high. The `debugHook_` path (which ends the step at the
// vector target) published them separately and was right all along.
//
// Delta the hardware gives for `LDA $C404` as handler[0]:
//   7 (entry) + 4 (LDA abs, synced to its data cycle) + 1 (6522 read-back)
//   = 12
// The old un-hooked path gave 5. Both probes must now say 12.
//
// Returns { raw 16-bit T1 counter peeked just before the entry, A }.
static std::pair<uint16_t, uint8_t> irqPhaseProbe(M6502DebugHook* hook)
{
    Memory mem;
    M6502  cpu(&mem);
    auto cardp = std::make_unique<MockingboardCard>(4);
    cardp->setCpu(&cpu);
    MockingboardCard* card = cardp.get();
    mem.slotBus().plug(4, std::move(cardp));
    cpu.hardReset();
    cpu.setDebugHook(hook);
    mem.slotBus().reset();

    uint16_t p = 0x0300;
    auto emit = [&](std::initializer_list<uint8_t> bytes) {
        for (uint8_t b : bytes) mem.memWrite(p++, b);
    };
    emit({0xA9, 0x00, 0x8D, 0x06, 0xC4});   // LDA #$00 ; STA $C406 (T1LL)
    emit({0xA9, 0x20, 0x8D, 0x07, 0xC4});   // LDA #$20 ; STA $C407 (T1LH)
    emit({0xA9, 0x40, 0x8D, 0x0B, 0xC4});   // LDA #$40 ; STA $C40B (ACR continuous)
    emit({0xA9, 0x20, 0x8D, 0x05, 0xC4});   // LDA #$20 ; STA $C405 (T1CH arms)
    for (int i = 0; i < 4; ++i) emit({0xEA});                // settle
    const uint16_t irqPc = p;               // the instruction the IRQ preempts
    for (int i = 0; i < 4; ++i) emit({0xEA});

    // Handler at $0400: `LDA $C404` ; RTI.
    mem.memWrite(0x0400, 0xAD);
    mem.memWrite(0x0401, 0x04);
    mem.memWrite(0x0402, 0xC4);
    mem.memWrite(0x0403, 0x40);
    // The IRQ vector lives in ROM space; page in Language-Card RAM (two odd
    // $C08B accesses arm the sticky write-enable) so it can be written.
    (void)mem.memRead(0xC08B);
    (void)mem.memRead(0xC08B);
    mem.memWrite(0xFFFE, 0x00);
    mem.memWrite(0xFFFF, 0x04);

    cpu.setProgramCounter(0x0300);
    while (cpu.getProgramCounter() != irqPc) cpu.run(1);

    // Clear I and raise the line: the next step vectors.
    cpu.setStatusRegister(0x20);
    cpu.setIrqLine(M6502::IRQ_SRC_LEGACY, true);

    const uint16_t peekBefore =
        static_cast<uint16_t>(card->peekViaRegister(0, 0x04)) |
        static_cast<uint16_t>(card->peekViaRegister(0, 0x05) << 8);

    // Un-hooked: one step vectors AND runs handler[0]. Hooked: two steps.
    // Driving both to the same PC keeps the two probes comparable.
    while (cpu.getProgramCounter() != 0x0403) cpu.run(1);
    return { peekBefore, cpu.getAccumulator() };
}

static int checkIrqCase(const char* what, std::pair<uint16_t, uint8_t> r)
{
    const uint8_t expected = static_cast<uint8_t>((r.first - 11) & 0xFF);
    if (r.second != expected) {
        const int delta = static_cast<int>((r.first - r.second) & 0xFF);
        std::fprintf(stderr,
            "mockingboard_t1_irq_phase (%s): the handler's first `LDA $C404` "
            "read $%02X, expected $%02X — measured delta %d, hardware 11 "
            "(7 interrupt-entry cycles + 4 for the LDA; the 6522 read-back "
            "bias is on both sides since the peek applies it too). "
            "M6502::step is publishing the entry cycles AFTER the handler's "
            "first instruction instead of before it.\n",
            what, r.second, expected, delta);
        return 1;
    }
    return 0;
}

// ── Warm RESET keeps T1 in phase with the CPU (bug hunt 2026-11-17) ──────
// The 6522 keeps its counters through RES ([B] W65C22 data sheet § 3.9). The
// card re-anchored its lazy sync on getCycleCountNow(), which between two
// instructions still counts the last one: a free-running T1 fell behind the
// CPU by that instruction's length (3 here, a JMP) for good. Returns the
// drift in cycles (0 = in phase).
static long long warmResetT1Drift(bool resetMidway)
{
    Memory mem;
    M6502  cpu(&mem);
    auto cardp = std::make_unique<MockingboardCard>(4);
    cardp->setCpu(&cpu);
    MockingboardCard* card = cardp.get();
    mem.slotBus().plug(4, std::move(cardp));
    cpu.hardReset();
    mem.slotBus().reset();
    uint16_t p = 0x0300;
    auto emit = [&](std::initializer_list<uint8_t> b) { for (auto x : b) mem.memWrite(p++, x); };
    // T1 latch $4E1E, ACR = $40 (continuous), start with T1CH. No IER: no IRQ.
    emit({0xA9,0x1E,0x8D,0x06,0xC4, 0xA9,0x4E,0x8D,0x07,0xC4,
          0xA9,0x40,0x8D,0x0B,0xC4, 0xA9,0x4E,0x8D,0x05,0xC4});
    const uint16_t loop = p;
    emit({0x4C, static_cast<uint8_t>(loop & 0xFF), static_cast<uint8_t>(loop >> 8)});
    cpu.setProgramCounter(0x0300);
    while (cpu.getProgramCounter() != loop) cpu.run(1);
    auto counter = [&] {
        return static_cast<long long>(card->peekViaRegister(0, 4) |
                                      (card->peekViaRegister(0, 5) << 8));
    };
    const long long period = 0x4E1E + 2;
    const long long r0 = (counter() + 1) & 0xFFFF;
    const uint64_t c0 = mem.getCycleCounter();
    for (int i = 0; i < 4000; ++i) {
        if (resetMidway && i == 1000) mem.slotBus().reset();   // Ctrl-RESET's card side
        cpu.run(1);
    }
    const long long r1 = (counter() + 1) & 0xFFFF;
    const long long elapsed = static_cast<long long>(mem.getCycleCounter() - c0);
    const long long expected = ((r0 - elapsed) % period + period) % period;
    return r1 - expected;
}

// AppleWin #1303 reports A=1 on an Enhanced //e with the VIA T1 IRQ
// left asserted. Run the same case through the slot IRQ router.
static void heldTimerIrq(M6502DebugHook* hook)
{
    Memory mem;
    mem.setIIEMode(true);
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    cpu.setNcr65C02(true);
    cpu.setDebugHook(hook);
    auto card = std::make_unique<MockingboardCard>(4);
    card->setCpu(&cpu);
    mem.slotBus().plug(4, std::move(card));
    mem.slotBus().reset();
    cpu.hardReset();
    (void)mem.memRead(0xC08B);
    (void)mem.memRead(0xC08B);
    mem.memWrite(0xFFFE, 0);
    mem.memWrite(0xFFFF, 4);
    const uint8_t main[] = {0x58, 0x78, 0xA5, 0x40}; // CLI; SEI; LDA $40
    const uint8_t irq[] = {0xE6, 0x40, 0x40}; // INC $40; RTI
    for (unsigned i = 0; i < sizeof(main); ++i) mem.memWrite(0x0300 + i, main[i]);
    for (unsigned i = 0; i < sizeof(irq); ++i) mem.memWrite(0x0400 + i, irq[i]);
    mem.memWrite(0x0040, 0);
    mem.memWrite(0xC404, 1);
    mem.memWrite(0xC405, 0);
    mem.memWrite(0xC40E, 0xC0);
    mem.memWrite(0x0320, 0x4C); // JMP $0320 with I still set
    mem.memWrite(0x0321, 0x20);
    mem.memWrite(0x0322, 0x03);
    cpu.setProgramCounter(0x0320);
    cpu.run(32);
    assert(cpu.getIrqSourceMask() != 0);

    cpu.setProgramCounter(0x0300);
    for (int step = 0; step < 24 && cpu.getProgramCounter() != 0x0304; ++step) cpu.run(1);
    assert(cpu.getProgramCounter() == 0x0304 && cpu.getAccumulator() == 1);
    assert(cpu.getIrqSourceMask() != 0 && "the IRQ handler must leave T1 asserted");
}

int main()
{
    heldTimerIrq(nullptr);
    IdleHook timerHook;
    heldTimerIrq(&timerHook);
    const auto bare = phaseProbe(nullptr);
    const uint8_t got = bare.first, expected = bare.second;

    if (got != expected) {
        std::fprintf(stderr,
            "mockingboard_t1_irq_phase: LDA $C404 read $%02X, expected $%02X "
            "The MMIO access-cycle +1 sync is missing — OLDSKOOL's "
            "stable-raster phase would be one too high.\n",
            got, expected);
        return 1;
    }
    // Same probe with a debug hook attached that arms nothing.
    IdleHook idle;
    const auto hooked = phaseProbe(&idle);
    if (idle.calls == 0) {
        std::fprintf(stderr, "mockingboard_t1_irq_phase: the idle hook was "
                             "never called — the case proves nothing.\n");
        return 1;
    }
    if (hooked.first != hooked.second || hooked.first != got) {
        std::fprintf(stderr,
            "mockingboard_t1_irq_phase: with an idle debug hook attached the "
            "$C404 phase read $%02X, expected $%02X (bare run read $%02X). An "
            "attached-but-idle hook must not move the MMIO sync phase.\n",
            hooked.first, hooked.second, got);
        return 1;
    }

    {
        const long long control = warmResetT1Drift(false);
        const long long drift   = warmResetT1Drift(true);
        if (control != 0 || drift != 0) {
            std::fprintf(stderr,
                "mockingboard_t1_irq_phase: free-running T1 drifted %lld cycle(s) "
                "across a warm RESET (%lld without one). RES keeps the 6522's "
                "counters; the card must re-anchor on the TRUE now.\n",
                drift, control);
            return 1;
        }
    }

    // ── The interrupt-entry case ─────────────────────────────────────────
    const auto irqBare = irqPhaseProbe(nullptr);
    if (checkIrqCase("no hook", irqBare) != 0) return 1;
    IdleHook irqIdle;
    const auto irqHooked = irqPhaseProbe(&irqIdle);
    if (irqIdle.calls == 0) {
        std::fprintf(stderr, "mockingboard_t1_irq_phase: the idle hook was "
                             "never called in the IRQ case — it proves nothing.\n");
        return 1;
    }
    if (checkIrqCase("idle hook", irqHooked) != 0) return 1;
    if (irqHooked.second != irqBare.second) {
        std::fprintf(stderr,
            "mockingboard_t1_irq_phase: the handler's `LDA $C404` read $%02X "
            "with an idle debug hook attached and $%02X without. The hooked "
            "and un-hooked interrupt entries must publish the same phase.\n",
            irqHooked.second, irqBare.second);
        return 1;
    }

    std::printf("mockingboard_t1_irq_phase OK: $C404 read reflects the "
                "access data cycle (got $%02X), and an attached-but-idle "
                "debug hook (%d instructions seen) does not move it; the "
                "handler's first `LDA $C404` reads 12 cycles after the "
                "interrupt entry with and without a hook (got $%02X)\n",
                got, idle.calls, irqBare.second);
    return 0;
}
