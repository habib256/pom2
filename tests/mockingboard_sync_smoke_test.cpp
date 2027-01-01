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

// Pins the Mockingboard's lazy timer-sync against the Nox Archaist / Skyfox /
// Broadside "no Mockingboard" detection failure.
//
// A 6522's T1/T2 tick once per Φ2 cycle, but the host loop advances slot cards
// in batches at the end of each CPU run-slice (~17 045 cycles by default). A
// detection routine that writes T1 and reads IFR a few cycles later would see
// IFR.T1 = 0, so `MockingboardCard::syncToCpuCycle()` brings both VIAs up to
// `cpu_->getCycleCountNow()` before every `slotRomRead/Write`.
//
// The control: with cpu_ == nullptr the batched `advanceCycles()` still ticks
// (what `mockingboard_smoke` relies on).

#include "Mockingboard.h"
#include "Memory.h"
#include "M6502.h"
#include "SlotBus.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <memory>
#include <utility>

namespace {

void writeVia(MockingboardCard& card, int chip, uint8_t reg, uint8_t v)
{
    const uint8_t base = (chip == 0) ? 0x00 : 0x80;
    card.slotRomWrite(static_cast<uint8_t>(base | (reg & 0x0F)), v);
}

uint8_t readVia(MockingboardCard& card, int chip, uint8_t reg)
{
    const uint8_t base = (chip == 0) ? 0x00 : 0x80;
    return card.slotRomRead(static_cast<uint8_t>(base | (reg & 0x0F)));
}

void armT1(MockingboardCard& card, uint16_t latch)
{
    writeVia(card, 0, 0x06, static_cast<uint8_t>(latch & 0xFF));      // T1LL
    writeVia(card, 0, 0x07, static_cast<uint8_t>((latch >> 8) & 0xFF)); // T1LH
    writeVia(card, 0, 0x0B, 0x40);                                    // ACR continuous
    // The T1CH write transfers latch → counter and arms the timer.
    writeVia(card, 0, 0x05, static_cast<uint8_t>((latch >> 8) & 0xFF));
    writeVia(card, 0, 0x0E, 0xC0);                                    // IER enable T1
}

// ─── Test 1: with CPU back-pointer, lazy sync sees the underflow ──────
bool testLazySyncOnReadIfr()
{
    Memory mem;
    M6502  cpu(&mem);
    MockingboardCard card(4);
    card.setCpu(&cpu);     // for lazy-sync getCycleCountNow back-channel
    card.onReset();   // re-anchors lastSyncCycle_ to current cycle

    // Small latch: the pattern detection routines use.
    armT1(card, 50);

    // The card is not plugged into mem.slotBus(), so this moves
    // `Memory::cycleCounter` without dispatching to it.
    mem.advanceCycles(200);

    const uint8_t ifr = readVia(card, 0, 0x0D);
    if ((ifr & 0x40) == 0) {
        std::fprintf(stderr,
            "lazy-sync: IFR.T1 not set after 200-cycle gap "
            "(got 0x%02X) — detection routines will mis-conclude "
            "'no Mockingboard'\n", ifr);
        return false;
    }
    if (!card.isIrqAsserted()) {
        std::fprintf(stderr,
            "lazy-sync: slot IRQ line not asserted after T1 fire\n");
        return false;
    }
    return true;
}

// ─── Test 2: without CPU back-pointer, legacy batched advance still ticks ─
bool testFallbackBatchedAdvance()
{
    MockingboardCard card(4);
    // Deliberately no setCpu: the `cpu_ == nullptr` branch.
    card.onReset();
    armT1(card, 50);

    assert(!card.isIrqAsserted());

    card.advanceCycles(80);   // walk past the underflow

    if (!card.isIrqAsserted()) {
        std::fprintf(stderr,
            "fallback: legacy batched advance broke T1 IRQ "
            "(no CPU back-pointer path)\n");
        return false;
    }
    if ((card.peekViaRegister(0, 0x0D) & 0x40) == 0) {
        std::fprintf(stderr,
            "fallback: IFR.T1 not visible after batched advance\n");
        return false;
    }
    return true;
}

// ─── Test 3: sync stays correct across mixed access patterns ──────────
bool testSyncAcrossMultipleAccesses()
{
    Memory mem;
    M6502  cpu(&mem);
    MockingboardCard card(4);
    card.setCpu(&cpu);
    card.onReset();

    armT1(card, 100);
    // The T1CL read clears IFR.T1 if set; the underflow comes after it.
    mem.advanceCycles(30);
    (void)readVia(card, 0, 0x04);   // T1CL read at delta=30 — counter ~70
    mem.advanceCycles(100);
    const uint8_t ifr = readVia(card, 0, 0x0D);
    if ((ifr & 0x40) == 0) {
        std::fprintf(stderr,
            "mixed: IFR.T1 not set after second 100-cycle gap "
            "(got 0x%02X)\n", ifr);
        return false;
    }
    return true;
}

// ─── Test 4: over any window the VIA advances exactly as the CPU clock ────
// Two traps: (1) Memory::advanceCycles folds the slice into cycleCounter
// BEFORE dispatching to the card while M6502::step() still holds cpu->cycles ==
// that slice, so a naive batch getCycleCountNow() overshoots "now" by one
// instruction (corrected in MockingboardCard::advanceCycles); (2) a lazy MMIO
// sync lands on the access's DATA cycle (syncToCpuCycle() =
// getCycleCountNow()+1), because cpu->cycles does not yet count it.
// Both hold only when the access rides a REAL instruction, so everything goes
// through cpu.step(): a direct slotRomWrite at cpu->cycles == 0 is one cycle
// off, an artifact of the synthetic arm.
bool testNoEndOfStepOvershoot()
{
    auto t1Counter = [](MockingboardCard& c) -> uint16_t {
        return static_cast<uint16_t>(c.peekViaRegister(0, 0x04)) |
               static_cast<uint16_t>(c.peekViaRegister(0, 0x05) << 8);
    };

    Memory mem;
    M6502  cpu(&mem);
    auto cardp = std::make_unique<MockingboardCard>(4);
    cardp->setCpu(&cpu);
    MockingboardCard* card = cardp.get();
    mem.slotBus().plug(4, std::move(cardp));
    cpu.hardReset();
    mem.slotBus().reset();

    // Program at $0300: arm T1 continuous (latch 1000 = $03E8, no underflow
    // in-window) via executed stores, then NOPs, an executed T1CL read, NOPs.
    uint16_t p = 0x0300;
    auto emit = [&](std::initializer_list<uint8_t> bytes) {
        for (uint8_t b : bytes) mem.memWrite(p++, b);
    };
    emit({0xA9, 0xE8, 0x8D, 0x06, 0xC4});   // LDA #$E8 ; STA $C406 (T1LL)
    emit({0xA9, 0x03, 0x8D, 0x07, 0xC4});   // LDA #$03 ; STA $C407 (T1LH)
    emit({0xA9, 0x40, 0x8D, 0x0B, 0xC4});   // LDA #$40 ; STA $C40B (ACR continuous)
    emit({0xA9, 0x03, 0x8D, 0x05, 0xC4});   // LDA #$03 ; STA $C405 (T1CH arms)
    const uint16_t armEnd = p;
    for (int i = 0; i < 8; ++i) emit({0xEA});
    emit({0xAD, 0x04, 0xC4});               // LDA $C404 (executed MMIO T1CL read)
    for (int i = 0; i < 8; ++i) emit({0xEA});
    const uint16_t progEnd = p;

    cpu.setProgramCounter(0x0300);
    while (cpu.getProgramCounter() < armEnd) cpu.step();   // arm complete
    const uint16_t c0 = t1Counter(*card);
    const uint64_t t0 = mem.getCycleCounter();
    while (cpu.getProgramCounter() < progEnd) cpu.step();  // NOPs + the MMIO read
    const uint16_t c1 = t1Counter(*card);
    const uint64_t elapsed = mem.getCycleCounter() - t0;

    const uint16_t advanced = static_cast<uint16_t>(c0 - c1);
    if (advanced != elapsed) {
        std::fprintf(stderr, "end-of-step overshoot: VIA advanced %u over %llu "
                     "elapsed CPU cycles (MMIO access-cycle sync / batch "
                     "diverged)\n", static_cast<unsigned>(advanced),
                     (unsigned long long)elapsed);
        return false;
    }
    return true;
}

}  // namespace

// A phoneme's countdown starts at the store that wrote it: the four cycles of
// STA $C440 before it are not taken off, as on the Phasor.
bool testSpeechCountsFromTheStore()
{
    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    auto owned = std::make_unique<MockingboardCard>(4, MockingboardCard::Variant::SoundII);
    MockingboardCard* card = owned.get();
    card->setCpu(&cpu);
    mem.slotBus().plug(4, std::move(owned));
    // CTL set, DURPHON $C2, rate $F, CTL clear; then the store that starts phoneme $05.
    const uint8_t prog[] = { 0xA9, 0x80, 0x8D, 0x43, 0xC4, 0xA9, 0xC2, 0x8D, 0x40, 0xC4, 0xA9, 0xF0,
                             0x8D, 0x42, 0xC4, 0xA9, 0x0F, 0x8D, 0x43, 0xC4, 0xA9, 0xC5, 0x8D, 0x40, 0xC4 };
    for (uint16_t i = 0; i < sizeof prog; ++i) mem.memWrite(uint16_t(0x300 + i), prog[i]);
    cpu.setProgramCounter(0x300);
    while (cpu.getProgramCounter() != 0x300 + sizeof prog) cpu.run(1);
    MockingboardCard::Ssi263Snap snap;
    if (!card->snapshotSsi263(&snap) || snap.phonemeRemainingCycles != 4096) {
        std::printf("FAIL: phoneme countdown %d just after the store, 4096 expected\n",
                    static_cast<int>(snap.phonemeRemainingCycles));
        return false;
    }
    return true;
}

int main()
{
    bool ok = true;
    ok &= testSpeechCountsFromTheStore();
    ok &= testLazySyncOnReadIfr();
    ok &= testFallbackBatchedAdvance();
    ok &= testSyncAcrossMultipleAccesses();
    ok &= testNoEndOfStepOvershoot();
    if (!ok) return 1;
    std::printf("mockingboard_sync_smoke OK: lazy timer-sync + legacy "
                "fallback both wired\n");
    return 0;
}
