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

// Applied Engineering TransWarp — port of MAME `a2bus/transwarp.cpp`.
//
// The card has no readable register, so nothing here can be checked by
// asking it what it is. Everything is checked through what it DOES: the
// multiplier it publishes, the accesses it swallows, and the 4 KB it swaps
// under $F000. The last group drives the card through a real Memory + a
// real SlotBus, because the snoop hooks live in those two files and a test
// that called the card directly would pin the card and not the wiring.

#include "TestTempPath.h"
#include "M6502.h"
#include "Memory.h"
#include "SlotBus.h"
#include "TranswarpCard.h"
#include "ResourcePaths.h"

#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>

using pom2::TranswarpCard;

namespace {

bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

/// A card on its own, powered up (plug() runs onPlug → powerUp).
TranswarpCard* plug(Memory& mem, int slot)
{
    auto card = std::make_unique<TranswarpCard>(slot);
    card->setMemory(&mem);
    TranswarpCard* raw = card.get();
    mem.slotBus().plug(slot, std::move(card));
    return raw;
}

void testSpeedsAreExactRatios()
{
    // [B] AAL 6:6: 53 of the card's cycles in 16 of the Apple's, the 16th
    // being the refresh of its RAM: floor(15 x 14/4) + 1. Half speed is the
    // same count at 14/8 ([F], TranswarpCard.h).
    assert(near(TranswarpCard::kFullSpeed, (std::floor(15 * 14.0 / 4.0) + 1) / 16));
    assert(near(TranswarpCard::kHalfSpeed, (std::floor(15 * 14.0 / 8.0) + 1) / 16));

    Memory mem;
    TranswarpCard* tw = plug(mem, 4);
    assert(near(tw->cpuSpeedMultiplier(), TranswarpCard::kFullSpeed) && "defaults are full acceleration");

    tw->setFullAcceleration(false);
    assert(near(tw->cpuSpeedMultiplier(), TranswarpCard::kHalfSpeed));
    tw->setFullAcceleration(true);
    assert(near(tw->cpuSpeedMultiplier(), TranswarpCard::kFullSpeed));

    // DSW2 bit 7 is the master switch and outranks everything.
    tw->setAccelerationEnabled(false);
    assert(near(tw->cpuSpeedMultiplier(), 1.0));
    tw->setAccelerationEnabled(true);
    assert(near(tw->cpuSpeedMultiplier(), TranswarpCard::kFullSpeed));
    std::printf("  ok: 53/16 and 27/16, and the master DIP outranks both\n");
}

void testDipDefaultsMatchTheShippedSwitchBlock()
{
    // MAME `transwarp.cpp` INPUT_PORTS defaults. The one that matters is
    // DSW2 bit 5 = 0: slot 6 ships at STOCK SPEED, because that is the
    // Disk II and AE did not trust it at 3.5x.
    assert(TranswarpCard::kDsw1Default == 0x7F);
    assert(TranswarpCard::kDsw2Default == 0x5F);

    Memory mem;
    TranswarpCard* tw = plug(mem, 4);
    for (int s = 1; s <= 7; ++s)
        assert(tw->slotAccelerated(s) == (s != 6));
    std::printf("  ok: DIP defaults ship slot 6 at stock speed\n");
}

void testC074SpeedRegisterThroughMemory()
{
    Memory mem;
    TranswarpCard* tw = plug(mem, 4);

    // 1 = drop to 1 MHz.
    mem.memWrite(0xC074, 1);
    assert(tw->inOneMhzMode());
    assert(near(tw->cpuSpeedMultiplier(), 1.0));

    // 0 = back to the DIP-selected speed.
    mem.memWrite(0xC074, 0);
    assert(!tw->inOneMhzMode());
    assert(near(tw->cpuSpeedMultiplier(), TranswarpCard::kFullSpeed));

    // 3 = halt the card's CPU. Sticky until a POWER-UP — unlike mode 1,
    // there is no register write that undoes it, and a RESET does not either
    // ([B] AE TransWarp User's Manual v1.1 pp. 6-7; Apple Assembly Line 6:6).
    mem.memWrite(0xC074, 3);
    assert(tw->cpuHalted());
    assert(near(tw->cpuSpeedMultiplier(), 1.0));
    mem.memWrite(0xC074, 0);
    assert(tw->cpuHalted() && "$C074=0 must not revive a halted card");
    assert(near(tw->cpuSpeedMultiplier(), 1.0));

    mem.slotBus().reset();
    assert(tw->cpuHalted() && near(tw->cpuSpeedMultiplier(), 1.0) &&
           "a RESET revived a card $C074 = 3 had switched off");
    mem.slotBus().reset(/*powerCycle=*/true);
    assert(!tw->cpuHalted() && near(tw->cpuSpeedMultiplier(), TranswarpCard::kFullSpeed));
    std::printf("  ok: $C074 0/1/3, and only a power-up revives a halted card\n");
}

void testC074IsConsumedButC072IsNot()
{
    // MAME's dma_w RETURNS on $C074 and falls through on $C072. The
    // difference is observable on the Apple side: every $C07x access rearms
    // the paddle timer, so an access the card swallows leaves the paddles
    // alone. $C064 reads negative (bit 7 set) while the RC is discharging.
    Memory mem;
    TranswarpCard* tw = plug(mem, 4);
    (void)tw;

    auto paddleIsCounting = [&] { return (mem.memRead(0xC064) & 0x80) != 0; };

    // Let any power-on charge expire, then confirm the quiescent state.
    mem.advanceCycles(20000);
    assert(!paddleIsCounting());

    mem.memWrite(0xC074, 0);
    assert(!paddleIsCounting() && "$C074 must never reach the paddle latch");

    mem.memWrite(0xC072, 0);
    assert(paddleIsCounting() && "$C072 is snooped AND passed through");
    std::printf("  ok: $C074 is taken off the bus, $C072 is only watched\n");
}

void testSlotSlowdownWindows()
{
    Memory mem;
    TranswarpCard* tw = plug(mem, 4);

    // Slot 6 is stock speed by default, so touching its device-select
    // window ($C0E0-$C0EF — the Disk II) drops the machine to 1 MHz.
    (void)mem.memRead(0xC0EC);
    assert(near(tw->cpuSpeedMultiplier(), 1.0));
    assert(tw->slowCyclesRemaining() > 0);

    // [B] AAL 6:6 "about 1/2 second"; [A]+[B] 150 kohm x 10 uF on a 74LS123,
    // 0.42 to 0.50 s. It expires on its own as cycles are consumed.
    const int window = tw->slowCyclesRemaining();
    assert(window >= 420000 && window <= 515000);
    mem.advanceCycles(window - 1);
    assert(near(tw->cpuSpeedMultiplier(), 1.0));
    mem.advanceCycles(1);
    assert(tw->slowCyclesRemaining() == 0);
    assert(near(tw->cpuSpeedMultiplier(), TranswarpCard::kFullSpeed));

    // Slot 5 ships accelerated, so its window costs nothing.
    (void)mem.memRead(0xC0D0);
    assert(near(tw->cpuSpeedMultiplier(), TranswarpCard::kFullSpeed));

    // ...until the user flips its DIP.
    tw->setSlotAccelerated(5, false);
    (void)mem.memRead(0xC0D0);
    assert(near(tw->cpuSpeedMultiplier(), 1.0));
    mem.advanceCycles(window);
    assert(near(tw->cpuSpeedMultiplier(), TranswarpCard::kFullSpeed));

    // The slot ROM window slows down too — that is where RWTS runs.
    (void)mem.memRead(0xC600);
    assert(near(tw->cpuSpeedMultiplier(), 1.0) && "slot 6 ROM is stock speed");

    // A 74LS123 is retriggerable: the window runs from the last access, and a
    // paddle read inside it does not cut it short.
    mem.advanceCycles(window - 1000);
    (void)mem.memRead(0xC0EC);
    assert(tw->slowCyclesRemaining() == window);
    (void)mem.memRead(0xC070);
    assert(tw->slowCyclesRemaining() == window);
    mem.advanceCycles(window);
    (void)mem.memRead(0xC400);
    assert(near(tw->cpuSpeedMultiplier(), TranswarpCard::kFullSpeed) && "slot 4 ROM is accelerated");
    std::printf("  ok: per-slot half-second windows, on both $C0nX and $CnXX\n");
}

void testJoystickWindowIsAWholePread()
{
    // MAME: 11*257 µs, long enough to cover a full PREAD sweep. No per-slot
    // gate — the paddles are on the motherboard.
    Memory mem;
    TranswarpCard* tw = plug(mem, 4);

    (void)mem.memRead(0xC070);
    const int window = tw->slowCyclesRemaining();
    assert(window > 2800 && window < 3000);
    assert(near(tw->cpuSpeedMultiplier(), 1.0));

    // A paddle read cannot be allowed to finish early.
    mem.advanceCycles(30);
    assert(tw->slowCyclesRemaining() > 2700);

    // 2026-12-01: the window is real time at the machine's standard clock.
    // It was sized with the NTSC constant whatever the machine: 2891
    // cycles of 1.015625 MHz on a PAL one, 0.7 % past 11 x 257 µs.
    assert(window == 2891);                           // 2827 µs x 1 022 727 Hz
    mem.advanceCycles(3000);
    tw->setStandardClock(1015625.0);
    (void)mem.memRead(0xC070);
    assert(tw->slowCyclesRemaining() == 2871);        // 2827 µs x 1 015 625 Hz
    std::printf("  ok: $C070 buys a whole PREAD at 1 MHz, NTSC and PAL\n");
}

void testRomShadow()
{
    Memory mem;
    // Something recognisable in the Apple's F8 ROM so the swap-back is
    // checkable. loadRomBytes is how the real loader gets bytes in there.
    std::vector<uint8_t> apple(0x1000, 0xA5);
    mem.loadRomBytes(apple.data(), apple.size(), 0xF000);
    assert(mem.memRead(0xF000) == 0xA5);

    TranswarpCard* tw = plug(mem, 4);
    assert(!tw->hasRom() && !tw->shadowActive() &&
           "no dump plugged yet — the card still accelerates");
    // The card probes through findResource, like the ROM Status panel: a
    // dump the panel calls present must be one the card loads (it used to
    // walk a private cwd ladder and miss the per-user data dir entirely).
    {
        const bool panelSees = !pom2::findFirstResource(
            { TranswarpCard::kRomPath, "roms/ae transwarp rom v1.4.bin" }).empty();
        const std::string err = tw->loadRomFromDisk();
        assert((err.empty() == panelSees) && "ROM Status and the card must agree");
        if (panelSees) assert(tw->hasRom());
        else           assert(!tw->hasRom());
    }
    // A dump that LOADS covers $F000-$FFFF there and then — the card comes
    // up reading AE's boot firmware (MAME: m_bReadA2ROM clear out
    // of reset), so the Apple byte is only still visible when nothing
    // resolved. This used to be an unconditional `== 0xA5` and it held only
    // because roms/ shipped no TransWarp dump; adding the real one
    // (2026-09-16) made the test assert the absence of the feature.
    if (tw->hasRom()) {
        assert(tw->shadowActive());
        assert(mem.memRead(0xF000) != 0xA5 &&
               "the real AE ROM opens with LDX #$FE, not the Apple's bytes");
    } else {
        assert(!tw->shadowActive());
        assert(mem.memRead(0xF000) == 0xA5);
    }

    // Now a synthesised dump, so the bytes are recognisable. When the real
    // one above already engaged the shadow this is also the regression for
    // setRom-while-shadowing: engageShadow() early-returns on `shadowing_`,
    // so the card kept the PREVIOUS image mapped until setRom learned to
    // swap it in itself (without re-capturing `displaced_`, checked below
    // by the $C072 handback still giving the Apple's 0xA5).
    std::vector<uint8_t> warp(TranswarpCard::kRomSize, 0x5A);
    warp[0x000] = 0xAE;
    warp[0xFFF] = 0xEA;
    assert(tw->setRom(warp));
    assert(tw->shadowActive());
    assert(mem.memRead(0xF000) == 0xAE);
    assert(mem.memRead(0xFFFF) == 0xEA);
    assert(mem.memRead(0xEFFF) != 0xAE && "the shadow stops below $F000");

    // $C072 hands $F000-$FFFF back to the Apple.
    mem.memWrite(0xC072, 0);
    assert(tw->readsAppleRom() && !tw->shadowActive());
    assert(mem.memRead(0xF000) == 0xA5);
    assert(mem.memRead(0xFFFF) == 0xA5);

    // A RESET leaves it released: the firmware runs at power-up only
    // ([B] Manual v1.1 p. 6; [C] it zeroes $03F4 and overwrites $1000-$1FFF).
    mem.slotBus().reset();
    assert(tw->readsAppleRom() && !tw->shadowActive() &&
           "a RESET re-covered the Apple ROM with the card's firmware");
    assert(mem.memRead(0xF000) == 0xA5);
    // A power-up re-covers it (MAME reset_from_bus clears m_bReadA2ROM).
    mem.slotBus().reset(/*powerCycle=*/true);
    assert(!tw->readsAppleRom() && tw->shadowActive());
    assert(mem.memRead(0xF000) == 0xAE);

    // $C074 = 3 is the OTHER release. MAME `transwarp.cpp:317-323` asserts
    // HALT on the card's CPU *and* calls `lower_slot_dma()` — the Apple gets
    // its bus back and reads its own ROM again (`dma_r:273` is the only path
    // that ever served the card's $F000 bytes). POM2 used to leave the
    // shadow up, so a self-disabling accelerator left the machine running
    // Applied Engineering's Monitor for good.
    assert(tw->shadowActive());
    mem.memWrite(0xC074, 3);
    assert(tw->cpuHalted());
    assert(!tw->shadowActive() && "$C074 = 3 must lower the DMA / ROM shadow");
    assert(mem.memRead(0xF000) == 0xA5);
    assert(mem.memRead(0xFFFF) == 0xA5);
    assert(!tw->readsAppleRom() &&
           "$C074 = 3 is not $C072 — the passthrough flag stays clear");
    // A ROM arriving while halted (the ROM Status fetch) must not take the
    // bus back: the card is off until a reset.
    assert(tw->setRom(warp));
    assert(!tw->shadowActive() && "setRom re-covered the ROM of a halted card");
    assert(mem.memRead(0xF000) == 0xA5);
    // A RESET keeps it off; a power-up re-covers it, because
    // `reset_from_bus` (`:214-218 @ mame0289`) clears the halt and raises
    // DMA again — which POM2 runs at power-up only.
    mem.slotBus().reset();
    assert(tw->cpuHalted() && !tw->shadowActive());
    mem.slotBus().reset(/*powerCycle=*/true);
    assert(!tw->cpuHalted() && tw->shadowActive());
    assert(mem.memRead(0xF000) == 0xAE);

    // ...and unplugging must never leave the machine running AE's Monitor.
    mem.slotBus().unplug(4);
    assert(mem.memRead(0xF000) == 0xA5);
    std::printf("  ok: $F000 shadow engages, releases on $C072 and $C074=3, "
                "and unplugs clean\n");
}

// ── The 1 MHz cycles (TranswarpCard.h): $C000-$CFFF, and screen writes ────
/// How many times faster than a stock Apple 1600 runs of `code` (3 bytes) go.
double speedOf(Memory& mem, M6502& cpu, const TranswarpCard& tw, std::array<uint8_t, 3> code)
{
    for (int i = 0; i < 16; ++i)
        for (int b = 0; b < 3; ++b) mem.memWrite(static_cast<uint16_t>(0x0C00 + i * 3 + b), code[b]);
    long stock = 0;
    double apple = 0;
    for (int i = 0; i < 1600; ++i) {
        if (i % 16 == 0) cpu.setProgramCounter(0x0C00);
        const double speed = tw.cpuSpeedMultiplier();
        const uint64_t before = mem.getCycleCounter();
        cpu.step();
        apple += static_cast<double>(mem.getCycleCounter() - before) / speed;
        stock += 4;   // every instruction used here is absolute: 4 cycles
    }
    return static_cast<double>(stock) / apple;
}

void testOneMegahertzCycles()
{
    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    TranswarpCard* tw = plug(mem, 4);
    auto is = [](double got, double want) { return std::fabs(got - want) < 0.005; };
    const double full = TranswarpCard::kFullSpeed;
    const double oneSlow = 4.0 / (3.0 / full + 1.0);   // 2.10

    assert(is(speedOf(mem, cpu, *tw, {0x8D, 0x00, 0x60}), full) && "STA $6000 is all card");
    assert(is(speedOf(mem, cpu, *tw, {0xAD, 0x00, 0x20}), full) && "a screen READ is the card's RAM");
    for (const uint8_t page : {0x04, 0x0B, 0x20, 0x5F})
        assert(is(speedOf(mem, cpu, *tw, {0x8D, 0x80, page}), oneSlow) && "a screen write goes through at 1 MHz");
    for (const uint8_t page : {0x03, 0x1F, 0x60})
        assert(is(speedOf(mem, cpu, *tw, {0x8D, 0xF0, page}), full) && "the page beside the screen does not");
    assert(mem.memRead(0x2080) == mem.data()[0x2080] && mem.ramWritable(0x2080));
    assert(is(speedOf(mem, cpu, *tw, {0xAD, 0x00, 0xC0}), oneSlow) && "$C000 is a 1 MHz cycle");
    assert(is(speedOf(mem, cpu, *tw, {0x8D, 0x10, 0xC0}), oneSlow) && "so is a write there");

    // Half speed: the same Apple cycle, fewer of the card's.
    tw->setFullAcceleration(false);
    assert(is(speedOf(mem, cpu, *tw, {0x8D, 0x00, 0x20}), 4.0 / (3.0 / TranswarpCard::kHalfSpeed + 1.0)));
    tw->setFullAcceleration(true);

    // At 1 MHz every cycle already is one: nothing more to pay.
    mem.memWrite(0xC074, 1);
    assert(is(speedOf(mem, cpu, *tw, {0x8D, 0x00, 0x20}), 1.0) && "charged at 1 MHz");
    mem.memWrite(0xC074, 0);

    // The diversions live together, and RAM stays RAM whoever lets go first.
    mem.setWriteWatch(0x2080, true);
    mem.setVideoWriteLog(true);
    mem.setAuxShadow(false, true, 0);
    mem.setAuxShadow(false, false, 0);
    mem.setVideoWriteLog(false);
    mem.setWriteWatch(0x2080, false);
    assert(is(speedOf(mem, cpu, *tw, {0x8D, 0x80, 0x20}), oneSlow) && "another diversion dropped ours");
    mem.setVideoWriteLog(true);
    mem.memWrite(0xC074, 3);                 // the card lets go of the bus
    mem.setVideoWriteLog(false);
    mem.memWrite(0x2080, 0x5A);
    assert(mem.memRead(0x2080) == 0x5A && mem.ramWritable(0x2080) && mem.ramWritable(0x0480));
    assert(is(speedOf(mem, cpu, *tw, {0x8D, 0x00, 0x20}), 1.0) && "a halted card charged a cycle");
    mem.slotBus().unplug(4);
    mem.memWrite(0x0480, 0xA5);
    assert(mem.memRead(0x0480) == 0xA5);
    std::printf("  ok: $C000-$CFFF and screen writes cost one Apple cycle (%.2fx on STA $2000)\n", oneSlow);
}

// A //e answers $C100-$C7FF from its own ROM under INTCXROM: the card drives
// that address too ([D] MAME transwarp.cpp:259-279 @ mame0289, dma_r).
void testInternalRomOpensTheSlotWindow()
{
    Memory mem;
    mem.setIIEMode(true);
    TranswarpCard* tw = plug(mem, 4);
    mem.memWrite(0xC007, 0);                 // INTCXROM on
    (void)mem.memRead(0xC500);
    assert(tw->slowCyclesRemaining() == 0 && "slot 5 ships accelerated");
    (void)mem.memRead(0xC600);
    assert(tw->slowCyclesRemaining() > 0 && "the internal ROM hid the access from the card");
    tw->onPowerCycle();
    mem.memWrite(0xC006, 0);                 // INTCXROM off, SLOTC3ROM off
    tw->setSlotAccelerated(3, false);
    (void)mem.memRead(0xC300);
    assert(tw->slowCyclesRemaining() > 0 && "$C3xx from the 80-column firmware too");
    std::printf("  ok: internal-ROM accesses to $C100-$C7FF open the window\n");
}

// The fraction of a cycle still owed survives a save, and a state that owes
// nothing keeps the layout 1.3.5 reads.
void testStallFractionSnapshot()
{
    Memory mem, mem2;
    TranswarpCard* tw = plug(mem, 4);
    std::vector<uint8_t> blob;
    tw->appendSnapshotState(blob);
    assert(blob[4] == 2 && "a state that owes nothing is version 2");
    (void)tw->slowBusCycle();                // 2 cycles, 20/64 left
    blob.clear();
    tw->appendSnapshotState(blob);
    assert(blob[4] == 3);
    TranswarpCard* tw2 = plug(mem2, 4);
    tw2->loadSnapshotState(blob.data(), blob.size());
    for (int i = 0; i < 64; ++i) assert(tw->slowBusCycle() == tw2->slowBusCycle());
    TranswarpCard* tw3 = plug(mem2, 5);
    tw3->setDsw1(0x12);
    blob.pop_back();
    tw3->loadSnapshotState(blob.data(), blob.size());
    assert(tw3->dsw1() == 0x12 && "a short version 3 blob is refused whole");
    std::printf("  ok: the owed fraction round-trips\n");
}

void testBusAggregationAndAbsence()
{
    // The multiplier is a property of the BUS, and an ordinary machine must
    // report exactly 1.0 — that is the value EmulationController checks to
    // skip the whole scaling path.
    Memory mem;
    assert(near(mem.slotBus().cpuSpeedMultiplier(), 1.0));
    assert(mem.slotBus().busSnooper() == nullptr);

    TranswarpCard* tw = plug(mem, 4);
    assert(near(mem.slotBus().cpuSpeedMultiplier(), TranswarpCard::kFullSpeed));
    assert(mem.slotBus().busSnooper() == tw);

    mem.slotBus().unplug(4);
    assert(near(mem.slotBus().cpuSpeedMultiplier(), 1.0));
    assert(mem.slotBus().busSnooper() == nullptr &&
           "a freed card must not stay cached as the snooper");
    std::printf("  ok: the bus aggregates, and forgets on unplug\n");
}

void testSnapshotRoundTrip()
{
    Memory mem;
    TranswarpCard* tw = plug(mem, 4);
    tw->setFullAcceleration(false);
    tw->setSlotAccelerated(3, false);
    mem.memWrite(0xC074, 1);
    (void)mem.memRead(0xC070);

    std::vector<uint8_t> blob;
    tw->appendSnapshotState(blob);
    assert(!blob.empty());

    Memory mem2;
    TranswarpCard* tw2 = plug(mem2, 4);
    tw2->loadSnapshotState(blob.data(), blob.size());
    assert(tw2->dsw1() == tw->dsw1() && tw2->dsw2() == tw->dsw2());
    assert(tw2->inOneMhzMode());
    assert(tw2->slowCyclesRemaining() == tw->slowCyclesRemaining());
    assert(near(tw2->cpuSpeedMultiplier(), 1.0));

    // A blob from a different card in the same slot must be ignored, not
    // half-applied — the slot a snapshot lands in may hold anything.
    const uint8_t foreign[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };
    TranswarpCard* tw3 = plug(mem2, 5);
    const uint8_t before = tw3->dsw2();
    tw3->loadSnapshotState(foreign, sizeof foreign);
    assert(tw3->dsw2() == before);
    std::printf("  ok: snapshot round-trips, and rejects a foreign blob\n");
}

// ── A restore reconciles the $F000 window with what the blob says ────────
// (bug hunt #9.) `Memory::restoreMainRam` skips every byte `writable[]` says
// is ROM, so $F000-$FFFF is NOT part of a snapshot or rewind restore: it
// still holds whichever ROM the last engage/release left there. Deriving
// `shadowing_` from a flag desynced the card from the machine — a rewind
// across a `$C072` came back with the CARD's ROM live and the card believing
// it was the Apple's, and the next engage then captured the card's own ROM
// as the "displaced" Apple ROM: Applesoft + the Monitor gone for the
// session, `$C072` unable to bring them back.
void testRestoreReconcilesTheShadowWindow()
{
    Memory mem;
    std::vector<uint8_t> apple(0x1000, 0xA1);
    mem.loadRomBytes(apple.data(), apple.size(), 0xF000);
    TranswarpCard* tw = plug(mem, 4);
    std::vector<uint8_t> warp(TranswarpCard::kRomSize, 0x7C);
    assert(tw->setRom(warp));
    assert(tw->shadowActive() && mem.memRead(0xF000) == 0x7C);

    std::vector<uint8_t> blobShadow;
    tw->appendSnapshotState(blobShadow);            // taken while shadowing

    mem.memWrite(0xC072, 0);                         // release: Apple ROM live
    assert(!tw->shadowActive() && mem.memRead(0xF000) == 0xA1);
    std::vector<uint8_t> blobReleased;
    tw->appendSnapshotState(blobReleased);           // taken while released

    // Re-engage (a power-up does), then rewind to the released state: the
    // Apple's ROM must be live again, not merely believed to be.
    tw->onPowerCycle();
    assert(tw->shadowActive() && mem.memRead(0xF000) == 0x7C);
    tw->loadSnapshotState(blobReleased.data(), blobReleased.size());
    assert(!tw->shadowActive());
    assert(mem.memRead(0xF000) == 0xA1 &&
           "restore left the card's ROM live while the card believes it released");
    // And the Apple ROM survives the next engage/release pair — the old
    // code captured the card's ROM as the displaced copy here.
    tw->onPowerCycle();
    mem.memWrite(0xC072, 0);
    assert(mem.memRead(0xF000) == 0xA1 &&
           "the Apple's $F000-$FFFF ROM was destroyed by the desync");

    // The reverse: released now, rewind to the shadowing state.
    assert(!tw->shadowActive());
    tw->loadSnapshotState(blobShadow.data(), blobShadow.size());
    assert(tw->shadowActive() && mem.memRead(0xF000) == 0x7C &&
           "restore left the Apple's ROM live while the card believes it shadows");
    mem.memWrite(0xC072, 0);
    assert(mem.memRead(0xF000) == 0xA1);
    std::printf("  ok: a restore reconciles the $F000 window with the blob\n");
}

void testTruncatedSnapshotIsIgnored()
{
    Memory mem;
    TranswarpCard* tw = plug(mem, 4);
    std::vector<uint8_t> warp(TranswarpCard::kRomSize, 0x7C);
    assert(tw->setRom(warp));
    tw->setFullAcceleration(false);
    (void)mem.memRead(0xC070);                 // arm the joystick slow window
    std::vector<uint8_t> source;
    tw->appendSnapshotState(source);
    assert(source.size() == 17 + TranswarpCard::kRomSize);

    tw->onPowerCycle();
    tw->setFullAcceleration(true);
    std::vector<uint8_t> before;
    tw->appendSnapshotState(before);
    assert(before != source);
    for (const size_t length : {size_t{16}, size_t{17}, source.size() - 1}) {
        tw->loadSnapshotState(source.data(), length);
        std::vector<uint8_t> after;
        tw->appendSnapshotState(after);
        assert(after == before && "a truncated snapshot changed the live card");
    }
    tw->loadSnapshotState(source.data(), source.size());
    std::vector<uint8_t> restored;
    tw->appendSnapshotState(restored);
    assert(restored == source);
    auto legacy = source;
    legacy[4] = 1;                           // v1 has no shadow section
    legacy.resize(16);
    tw->onPowerCycle();
    tw->setFullAcceleration(true);
    tw->loadSnapshotState(legacy.data(), legacy.size());
    restored.clear();
    tw->appendSnapshotState(restored);
    assert(restored == source && "the fixed-length v1 format must still load");
    std::printf("  ok: truncated snapshots leave the card untouched\n");
}


// Whoever holds the bus runs the program. The card brings its own 65C02, so
// on an NMOS machine (][, ][+, unenhanced //e) the program runs on CMOS
// silicon until $C074=3 hands the bus back. POM2 used to run the AE firmware
// on the Apple's NMOS table, where `STZ $C072` ($9C) is a 3-byte NOP: $C072
// was never written, the shadow never dropped and the ][+ never booted.
void testCardCpuIsA65C02()
{
    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    cpu.setCpuMode(M6502::CpuMode::NMOS);
    using Mode = M6502::CpuMode;

    // `STZ $0810`: a 65C02 clears it; POM2's NMOS table runs $9C as a
    // 3-byte NOP (SHY abs,X on silicon, which would hit $0811 with X=1),
    // so $0810 keeps its $55 either way.
    auto stzRuns = [&]() {
        mem.memWrite(0x0800, 0x9C);
        mem.memWrite(0x0801, 0x10);
        mem.memWrite(0x0802, 0x08);
        mem.memWrite(0x0810, 0x55);
        mem.memWrite(0x0811, 0x55);
        cpu.setProgramCounter(0x0800);
        cpu.setXRegister(0x01);
        cpu.setYRegister(0xFF);
        cpu.step();
        return mem.memRead(0x0810) == 0x00 && mem.memRead(0x0811) == 0x55;
    };
    assert(!stzRuns() && "an NMOS machine with no card has no STZ");

    TranswarpCard* tw = plug(mem, 4);
    assert(cpu.effectiveCpuMode() == Mode::CMOS && "the card's 65C02 holds the bus");
    assert(cpu.getCpuMode() == Mode::NMOS && "the machine's own chip is unchanged");
    assert(stzRuns());

    // [A] It is a Rockwell R65C02 (board photo, M6502::ncrDispatch): RMB0 and
    // BBS1 run, $CB and $DB are one-byte NOPs. The program was read as the NCR
    // subset until 2026-12-25, where $07 $10 is a NOP and then BPL.
    assert(cpu.instructionSet() == pom2::Cpu6502Set::Rockwell65C02);
    mem.memWrite(0x0010, 0xFF);
    const uint8_t bitOps[] = {0x07, 0x10, 0x9F, 0x10, 0x02};   // RMB0 $10 / BBS1 $10,$0807
    for (int i = 0; i < 5; ++i) mem.memWrite(uint16_t(0x0800 + i), bitOps[i]);
    cpu.setProgramCounter(0x0800);
    cpu.step();
    assert(mem.memRead(0x0010) == 0xFE && cpu.getProgramCounter() == 0x0802);
    cpu.step();
    assert(cpu.getProgramCounter() == 0x0807);
    for (uint8_t nop : {uint8_t{0xCB}, uint8_t{0xDB}}) {
        mem.memWrite(0x0800, nop);
        cpu.setProgramCounter(0x0800);
        cpu.step();
        assert(cpu.getProgramCounter() == 0x0801 && !cpu.isHalted());
    }

    // The CPU menu or a profile re-apply must not take the bus back.
    cpu.setCpuMode(Mode::NMOS);
    assert(cpu.effectiveCpuMode() == Mode::CMOS);

    // A snapshot taken while the card runs...
    std::vector<uint8_t> running;
    tw->appendSnapshotState(running);

    // $C074=3 halts the card: the Apple's own 6502 runs again.
    mem.memWrite(0xC074, 3);
    assert(tw->cpuHalted());
    assert(cpu.effectiveCpuMode() == Mode::NMOS);
    assert(!stzRuns());
    std::vector<uint8_t> halted;
    tw->appendSnapshotState(halted);

    // ...a RESET leaves it there, and a power-up gives the bus back to the card.
    mem.slotBus().reset();
    assert(cpu.effectiveCpuMode() == Mode::NMOS);
    mem.slotBus().reset(/*powerCycle=*/true);
    assert(cpu.effectiveCpuMode() == Mode::CMOS);

    // A restore follows the halt state it carries, in both directions.
    tw->loadSnapshotState(halted.data(), halted.size());
    assert(cpu.effectiveCpuMode() == Mode::NMOS);
    tw->loadSnapshotState(running.data(), running.size());
    assert(cpu.effectiveCpuMode() == Mode::CMOS);

    // Unplugging leaves the machine on its own chip.
    mem.slotBus().plug(4, nullptr);
    assert(cpu.effectiveCpuMode() == Mode::NMOS);
    assert(!stzRuns());

    // A 65C02 machine stays a 65C02 whatever the card does.
    cpu.setCpuMode(Mode::CMOS);
    tw = plug(mem, 4);
    mem.memWrite(0xC074, 3);
    assert(cpu.effectiveCpuMode() == Mode::CMOS);
    mem.slotBus().plug(4, nullptr);
    assert(cpu.effectiveCpuMode() == Mode::CMOS);
    std::printf("  ok: the card's 65C02 runs the program until $C074=3\n");
}

// The end-to-end version: the real AE firmware on a real ][+ ROM, NMOS
// machine. Before the fix this sat in 1 MHz mode in $FCxx with a blank
// screen; a 65C02 host reached the prompt. Needs both dumps (tracked in
// roms/), skips otherwise.
void testIIPlusBootsThroughTheFirmware()
{
    const std::string appleRom = pom2::findResource("roms/apple2p.rom");
    const std::string warpRom  = pom2::findFirstResource(
        { TranswarpCard::kRomPath, "roms/ae transwarp rom v1.4.bin" });
    if (appleRom.empty() || warpRom.empty()) {
        std::printf("  skip: ][+ boot through the firmware (needs roms/apple2p.rom "
                    "and %s)\n", TranswarpCard::kRomPath);
        return;
    }
    Memory mem;
    assert(mem.loadAppleIIRom(appleRom.c_str()));
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    cpu.setCpuMode(M6502::CpuMode::NMOS);
    TranswarpCard* tw = plug(mem, 4);
    assert(tw->loadRomFromDisk().empty() && tw->shadowActive());

    mem.clearRam();
    mem.resetSoftSwitches();
    mem.slotBus().reset(/*powerCycle=*/true);
    cpu.hardReset();
    assert(cpu.getProgramCounter() == 0xF000 && "reset vectors through the card's ROM");

    // The firmware's self-test beeps and waits; the banner lands after
    // roughly 5 M cycles. Stop as soon as it is there.
    auto bannerUp = [&]() {
        static constexpr char kBanner[] = "APPLE ][";
        for (int c = 0; c + 8 <= 40; ++c) {
            bool hit = true;
            for (int i = 0; i < 8 && hit; ++i)
                hit = (mem.data()[0x400 + c + i] & 0x7F) == kBanner[i];
            if (hit) return true;
        }
        return false;
    };
    long cycles = 0;
    while (cycles < 30'000'000 && !bannerUp()) cycles += cpu.run(4096);
    assert(bannerUp() && "the ][+ never got past the TransWarp firmware");
    assert(tw->readsAppleRom() && !tw->shadowActive());
    assert(!tw->inOneMhzMode() && "the firmware fell into its error path");
    assert(cpu.getCpuMode() == M6502::CpuMode::NMOS);
    std::printf("  ok: a ][+ boots through the AE firmware (%ld cycles)\n", cycles);

    // Ctrl-Reset. The firmware is power-up only ([B] Manual v1.1 p. 6;
    // [C] it tests $1000-$14FF, copies itself over $1000-$1FFF and zeroes
    // $03F4): the RESET vector must be the Apple's, and RAM must survive.
    // Until 2026-12-22 a RESET re-engaged the shadow and re-ran it.
    for (int a = 0x1000; a < 0x2000; ++a) mem.memWrite(uint16_t(a), uint8_t(a * 7));
    mem.slotBus().reset();
    cpu.softReset();
    assert(cpu.getProgramCounter() != 0xF000 && !tw->shadowActive() &&
           "a RESET ran the TransWarp's power-up firmware again");
    for (int i = 0; i < 50; ++i) (void)cpu.run(4096);   // the firmware hits $1000 at once
    bool kept = true;
    for (int a = 0x1000; a < 0x2000 && kept; ++a) kept = mem.data()[a] == uint8_t(a * 7);
    assert(kept && "a RESET overwrote $1000-$1FFF");
    std::printf("  ok: Ctrl-Reset keeps the Apple running and RAM intact\n");
}

} // namespace

// Reload ROM with the shadow engaged. `Memory::loadAppleIIRom` rewrites
// $F000-$FFFF; it used to land UNDER the card's image, the card went on
// believing it was mapped, and a later $C072 handed back the Apple ROM that
// had been REPLACED — old Monitor over new firmware (bug hunt 2026-09-16,
// reachable by default once roms/ae_transwarp_1.4.bin shipped). The card now
// steps aside for the reload and re-captures the NEW bytes.
void testRomReloadUnderShadow()
{
    Memory mem;
    std::vector<uint8_t> apple(0x1000, 0xA5);
    mem.loadRomBytes(apple.data(), apple.size(), 0xF000);
    TranswarpCard* tw = plug(mem, 4);
    std::vector<uint8_t> warp(TranswarpCard::kRomSize, 0x5A);
    warp[0x000] = 0xAE;
    assert(tw->setRom(warp) && tw->shadowActive());
    assert(mem.memRead(0xF000) == 0xAE);

    // A 12 KB image ($D000-$FFFF) whose every byte is $3E.
    const std::filesystem::path rom =
        pom2test::tempDir() / "pom2_transwarp_reload.rom";
    {
        std::ofstream f(rom, std::ios::binary | std::ios::trunc);
        const std::vector<char> body(12288, 0x3E);
        f.write(body.data(), static_cast<std::streamsize>(body.size()));
    }
    assert(mem.loadAppleIIRom(rom.string().c_str()));
    assert(tw->shadowActive() && "the reload dropped the card's shadow");
    assert(mem.memRead(0xF000) == 0xAE && "the reload landed on top of the card's ROM");
    assert(mem.memRead(0xE000) == 0x3E && "the reload did not happen below $F000");

    // $C072 hands $F000-$FFFF to the Apple — the NEW Apple ROM.
    mem.memWrite(0xC072, 0);
    assert(!tw->shadowActive());
    assert(mem.memRead(0xF000) == 0x3E && "$C072 restored the REPLACED Apple ROM");
    assert(mem.memRead(0xFFFF) == 0x3E);
    std::printf("  ok: Reload ROM under the shadow re-captures the new firmware\n");
}

int main()
{
    testSpeedsAreExactRatios();
    testDipDefaultsMatchTheShippedSwitchBlock();
    testC074SpeedRegisterThroughMemory();
    testC074IsConsumedButC072IsNot();
    testSlotSlowdownWindows();
    testJoystickWindowIsAWholePread();
    testRomShadow();
    testRomReloadUnderShadow();
    testOneMegahertzCycles();
    testInternalRomOpensTheSlotWindow();
    testStallFractionSnapshot();
    testBusAggregationAndAbsence();
    testSnapshotRoundTrip();
    testTruncatedSnapshotIsIgnored();
    testRestoreReconcilesTheShadowWindow();
    testCardCpuIsA65C02();
    testIIPlusBootsThroughTheFirmware();
    std::printf("OK transwarp_card\n");
    return 0;
}
