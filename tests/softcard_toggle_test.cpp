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

// POM2 — Microsoft SoftCard (Z80) smoke test.
//
// Pins the MAME a2softcard.cpp port (see SoftCardZ80.h for line refs):
//  1. dma_r/dma_w window arithmetic — all six Z80→6502 windows incl.
//     boundaries (LC remap, I/O window, zero-page wrap).
//  2. write_cnxx toggle protocol: $CnXX WRITE grants/releases the bus,
//     reads don't; first grant after reset resets the Z80 (FirstZ80Boot),
//     later grants resume in place (WAIT semantics); the granting 6502
//     yields its run() chunk at the instruction boundary.
//  3. Z80 code executing out of translated Apple RAM, writing Apple RAM,
//     and releasing the bus itself through the $E000 I/O window.
//  4. Snapshot blob round-trip (SLOTn payload).
//  5. EmulationController integration: a tickFrame() slice hands the
//     budget 6502 → Z80 → 6502 within one frame (runCpuSlice DMA path).
//
// Gate for SoftCardZ80.cpp, the SlotPeripheral DMA hook and
// EmulationController::runCpuSlice.

#include "EmulationController.h"
#include "M6502.h"
#include "Memory.h"
#include "SlotPeripheral.h"
#include "SoftCardZ80.h"

#include <cassert>
#include <cstdio>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace {

void testXlate()
{
    // MAME a2softcard.cpp:109-176 @ mame0289 — six windows, both directions checked
    // at the edges.
    assert(SoftCardZ80::xlate(0x0000) == 0x1000);
    assert(SoftCardZ80::xlate(0xAFFF) == 0xBFFF);
    assert(SoftCardZ80::xlate(0xB000) == 0xD000);   // LC bank
    assert(SoftCardZ80::xlate(0xBFFF) == 0xDFFF);
    assert(SoftCardZ80::xlate(0xC000) == 0xE000);
    assert(SoftCardZ80::xlate(0xCFFF) == 0xEFFF);
    assert(SoftCardZ80::xlate(0xD000) == 0xF000);
    assert(SoftCardZ80::xlate(0xDFFF) == 0xFFFF);
    assert(SoftCardZ80::xlate(0xE000) == 0xC000);   // I/O space
    assert(SoftCardZ80::xlate(0xE400) == 0xC400);   // slot 4 ROM window
    assert(SoftCardZ80::xlate(0xEFFF) == 0xCFFF);
    assert(SoftCardZ80::xlate(0xF000) == 0x0000);   // zero page
    assert(SoftCardZ80::xlate(0xFFFF) == 0x0FFF);
    // Every address against MAME's six-window chain (a2softcard.cpp:109-176 @ mame0289),
    // which the page table replaced (ARCH-007).
    for (uint32_t a = 0; a <= 0xFFFF; ++a) {
        uint16_t ref;
        if      (a <= 0xAFFF) ref = uint16_t(a + 0x1000);
        else if (a <= 0xBFFF) ref = uint16_t((a & 0x0FFF) + 0xD000);
        else if (a <= 0xCFFF) ref = uint16_t((a & 0x0FFF) + 0xE000);
        else if (a <= 0xDFFF) ref = uint16_t((a & 0x0FFF) + 0xF000);
        else if (a <= 0xEFFF) ref = uint16_t((a & 0x0FFF) + 0xC000);
        else                  ref = uint16_t(a & 0x0FFF);
        assert(SoftCardZ80::xlate(uint16_t(a)) == ref);
    }
}

// The Z80 is clocked from the Apple bus, not by a 6502 accelerator: under a
// 4x Zip its 33 T-states (16.5 bus cycles) cost ~66 cycles of the
// accelerated budget. It used to cost 16 — the Z80 ran 4x fast.
void testAcceleratorDoesNotSpeedTheZ80()
{
    Memory mem;
    M6502 cpu(&mem);
    auto owned = std::make_unique<SoftCardZ80>();
    SoftCardZ80* card = owned.get();
    card->setMemory(&mem);
    card->setCpu(&cpu);
    mem.slotBus().plug(4, std::move(owned));
    card->setStandardClock(1022727.0);
    card->setCpuClock(4.0 * 1022727.0);
    const uint8_t z80Seg1[] = { 0x3E, 0x5A, 0x32, 0x00, 0x70, 0x32, 0x00, 0xE4 };
    uint16_t a = 0x1000;
    for (uint8_t b : z80Seg1) mem.memWrite(a++, b);
    mem.memWrite(0x0300, 0xA9); mem.memWrite(0x0301, 0x00);
    mem.memWrite(0x0302, 0x8D); mem.memWrite(0x0303, 0x00); mem.memWrite(0x0304, 0xC4);
    cpu.setProgramCounter(0x0300);
    (void)cpu.run(4096);
    assert(card->dmaActive());
    const int z1 = card->dmaRun(4096);
    std::printf("  4x accelerator: 33 T-states cost %d CPU cycles\n", z1);
    assert(z1 >= 64 && z1 <= 68);
}

void testToggleAndResume()
{
    Memory mem;
    M6502 cpu(&mem);

    auto owned = std::make_unique<SoftCardZ80>();
    SoftCardZ80* card = owned.get();
    card->setMemory(&mem);
    card->setCpu(&cpu);
    mem.slotBus().plug(4, std::move(owned));

    // Z80 program, segment 1 (Z80 $0000 = 6502 $1000):
    //   LD A,$5A ; LD ($7000),A  → 6502 $8000
    //   LD ($E400),A             → 6502 $C400 = release the bus
    const uint8_t z80Seg1[] = { 0x3E, 0x5A, 0x32, 0x00, 0x70,
                                0x32, 0x00, 0xE4 };
    // Segment 2 (Z80 $0008 — resume point after seg 1's release):
    //   LD A,$77 ; LD ($7001),A  → 6502 $8001
    //   LD ($F050),A             → 6502 $0050 (zero-page window)
    //   LD ($E400),A             → release again
    const uint8_t z80Seg2[] = { 0x3E, 0x77, 0x32, 0x01, 0x70,
                                0x32, 0x50, 0xF0, 0x32, 0x00, 0xE4 };
    uint16_t a = 0x1000;
    for (uint8_t b : z80Seg1) mem.memWrite(a++, b);
    for (uint8_t b : z80Seg2) mem.memWrite(a++, b);

    // A $CnXX READ must NOT toggle (MAME implements write_cnxx only).
    (void)mem.memRead(0xC400);
    assert(!card->dmaActive());
    assert(card->firstBootPending());

    // 6502 grants the bus: STA $C400 at $0300. The card halts the CPU at
    // that instruction boundary, so run(4096) returns after ~10 cycles
    // (LDA #$00 + STA abs) instead of burning the chunk.
    mem.memWrite(0x0300, 0xA9); mem.memWrite(0x0301, 0x00);   // LDA #$00
    mem.memWrite(0x0302, 0x8D); mem.memWrite(0x0303, 0x00);   // STA $C400
    mem.memWrite(0x0304, 0xC4);
    cpu.setProgramCounter(0x0300);
    const int spent6502 = cpu.run(4096);
    assert(card->dmaActive());
    assert(!card->firstBootPending());     // first grant reset the Z80
    assert(spent6502 < 4096);              // yielded mid-chunk
    assert(cpu.getProgramCounter() == 0x0305);

    // Z80 runs segment 1 out of translated RAM and releases the bus.
    // The parked 6502 still holds the granting STA's in-flight count (4),
    // which every bus timestamp adds; during the Z80's tenure it must be 0.
    assert(cpu.getCurrentInstructionCycles() > 0);
    const int z1 = card->dmaRun(4096);
    assert(cpu.getCurrentInstructionCycles() == 0);
    assert(!card->dmaActive());
    assert(mem.memRead(0x8000) == 0x5A);
    // seg 1 = 7+13+13 = 33 T-states = 16.5 → 16 cycles + carry.
    assert(z1 >= 16 && z1 <= 17);
    assert(card->z80().getPC() == 0x0008);

    // Second grant: NO reset — the Z80 resumes at $0008 (WAIT released).
    cpu.setProgramCounter(0x0300);
    cpu.run(4096);
    assert(card->dmaActive());
    (void)card->dmaRun(4096);
    assert(!card->dmaActive());
    assert(mem.memRead(0x8001) == 0x77);
    assert(mem.memRead(0x0050) == 0x77);   // zero-page window write

    // Snapshot round-trip: capture, corrupt live state, restore.
    std::vector<uint8_t> blob;
    card->appendSnapshotState(blob);
    assert(!blob.empty());
    cpu.setProgramCounter(0x0300);
    cpu.run(4096);                          // re-grant (mutates card state)
    assert(card->dmaActive());
    card->loadSnapshotState(blob.data(), blob.size());
    assert(!card->dmaActive());             // restored to released state
    assert(card->z80().getPC() == 0x0013);  // end of segment 2

    // Foreign blob must be ignored.
    const uint8_t junk[8] = { 'X', 'Y', 'Z', 'W', 0, 1, 2, 3 };
    card->loadSnapshotState(junk, sizeof(junk));
    assert(card->z80().getPC() == 0x0013);

    // The accelerated-cycle carry the blob leaves out: a rewind frame
    // records it beside the blob and puts it back after it. Another card's
    // pacing is ignored.
    card->setSessionBusCarry(0.75);
    std::vector<uint8_t> pacing;
    card->appendReplayPacing(pacing);
    card->loadSnapshotState(blob.data(), blob.size());
    assert(card->sessionBusCarry() == 0.0);
    card->loadReplayPacing(pacing.data(), pacing.size());
    assert(card->sessionBusCarry() == 0.75);
    card->loadReplayPacing(junk, sizeof(junk));
    assert(card->sessionBusCarry() == 0.75);
    card->setSessionBusCarry(0.0);

    // Bus RESET: disarm + re-latch first boot (MAME reset_from_bus).
    mem.slotBus().reset();
    assert(!card->dmaActive());
    assert(card->firstBootPending());
    assert(card->z80().getPC() == 0x0000);
}

void testControllerArbitration()
{
    // Full loop through EmulationController::tickFrame — one frame's
    // budget must flow 6502 → Z80 → 6502 via runCpuSlice's DMA path.
    EmulationController ctl;
    Memory& mem = ctl.memory();

    auto owned = std::make_unique<SoftCardZ80>();
    SoftCardZ80* card = owned.get();
    card->setMemory(&mem);
    card->setCpu(&ctl.cpu());
    mem.slotBus().plug(4, std::move(owned));

    // Z80 (first boot → PC $0000 = 6502 $1000):
    //   LD A,$33 ; LD ($6000),A → 6502 $7000 ; LD ($E400),A → release
    const uint8_t z80Prog[] = { 0x3E, 0x33, 0x32, 0x00, 0x60,
                                0x32, 0x00, 0xE4 };
    uint16_t a = 0x1000;
    for (uint8_t b : z80Prog) mem.memWrite(a++, b);

    // 6502 at $0300:
    //   LDA #$11 ; STA $6000     (before hand-over)
    //   STA $C400                (grant)
    //   LDA #$22 ; STA $6001     (after hand-back)
    //   JMP *                    (burn the rest of the frame)
    const uint8_t prog6502[] = {
        0xA9, 0x11, 0x8D, 0x00, 0x60,
        0x8D, 0x00, 0xC4,
        0xA9, 0x22, 0x8D, 0x01, 0x60,
        0x4C, 0x0D, 0x03,
    };
    a = 0x0300;
    for (uint8_t b : prog6502) mem.memWrite(a++, b);

    ctl.cpu().setProgramCounter(0x0300);
    ctl.setMode(EmulationController::Mode::Running);
    ctl.tickFrame();                 // single-threaded frame (WASM path)
    ctl.setMode(EmulationController::Mode::Stopped);

    assert(mem.memRead(0x6000) == 0x11);   // 6502 pre-grant write
    assert(mem.memRead(0x7000) == 0x33);   // Z80 ran inside the frame
    assert(mem.memRead(0x6001) == 0x22);   // 6502 resumed after release
    assert(!card->dmaActive());
    assert(ctl.cpu().getProgramCounter() == 0x030D);   // parked on JMP *
}

} // namespace

// Every device stamps an access with Memory's counter + the 6502's in-flight
// cycles. During the Z80's tenure the counter stands at the start of the Z80
// instruction, so the in-flight part must be where the access falls in it
// (Zilog M-cycles, 2 T-states to a 6502 cycle). It was 0: every access of an
// instruction landed on its first cycle.
struct StampRecorder : SlotPeripheral {
    M6502* cpu = nullptr;
    std::vector<int> stamps;          // a write is recorded as its cycle + 100
    std::string_view name() const override { return "recorder"; }
    uint8_t deviceSelectRead(uint8_t) override
    { stamps.push_back(cpu->getCurrentInstructionCycles()); return uint8_t(stamps.size()); }
    void deviceSelectWrite(uint8_t, uint8_t) override
    { stamps.push_back(cpu->getCurrentInstructionCycles() + 100); }
};

void testZ80AccessStamps()
{
    Memory mem;
    M6502 cpu(&mem);
    auto owned = std::make_unique<SoftCardZ80>();
    SoftCardZ80* card = owned.get();
    card->setMemory(&mem);
    card->setCpu(&cpu);
    mem.slotBus().plug(4, std::move(owned));
    auto rec = std::make_unique<StampRecorder>();
    rec->cpu = &cpu;
    StampRecorder* r = rec.get();
    mem.slotBus().plug(5, std::move(rec));            // $C0D0 = Z80 $E0D0
    // [B] SoftCard manual p. 2-30 and rev E schematic (SoftCardZ80.h): the Z80
    // starts on an odd T-state, each odd T-state holds one Apple phase 2, and
    // the address stays up for the whole cycle. T = the cycle's first T-state,
    // the carry included; R / W at T-state t falls in Apple cycle t / 2.
    //   LD A,($E0D0)      read  T11-13: R 11, R 13          → 5, 6
    //   LD ($E0D0),A      write T10-12: W 11                → 5
    //   LD HL,$E0D0       (10 T, starts and ends odd)
    //   INC (HL)          read  T5-8:   R 5, R 7            → 2, 3
    //                     write T9-11:  R 9, W 11           → 4, 5
    //   LD ($E0D0),HL     low   T10-12: W 11                → 5
    //                     high  T13-15: R 13, W 15          → 6, 7
    //   LD ($E400),A      release
    const uint8_t prog[] = { 0x3A, 0xD0, 0xE0, 0x32, 0xD0, 0xE0,
                             0x21, 0xD0, 0xE0, 0x34, 0x22, 0xD0, 0xE0,
                             0x32, 0x00, 0xE4 };
    uint16_t a = 0x1000;
    for (uint8_t b : prog) mem.memWrite(a++, b);
    mem.memWrite(0x0300, 0xA9); mem.memWrite(0x0301, 0x00);
    mem.memWrite(0x0302, 0x8D); mem.memWrite(0x0303, 0x00); mem.memWrite(0x0304, 0xC4);
    cpu.setProgramCounter(0x0300);
    (void)cpu.run(4096);
    assert(card->dmaActive());
    (void)card->dmaRun(4096);
    std::printf("  Z80 access stamps:");
    for (int c : r->stamps) std::printf(" %d", c);
    std::printf("\n");
    const std::vector<int> want = { 5, 6, 105, 2, 3, 4, 105, 105, 6, 107 };
    assert(r->stamps == want);

    // IN and OUT, 4 T: always two Apple cycles. T = the port cycle's first
    // T-state, the carry included; the grant is odd.
    //   LD A,$E0 / IN A,($D0)   T7-10:  R 7, R 9 → 3, 4, the second byte kept
    //   LD D,A / LD A,$E0 / OUT ($D0),A   T7:  R 7, W 9        → 3, 4
    //   LD A,$E0 / LD B,0 / IN A,($D0)    T8:  R 9, R 11       → 4, 5, the first
    //   LD E,A / LD A,$E0 / OUT ($D0),A   T8:  W 9, W 11       → 4, 5
    const uint8_t prog2[] = { 0x3E, 0xE0, 0xDB, 0xD0, 0x57, 0x3E, 0xE0, 0xD3, 0xD0,
                              0x3E, 0xE0, 0x06, 0x00, 0xDB, 0xD0, 0x5F,
                              0x3E, 0xE0, 0xD3, 0xD0, 0x32, 0x00, 0xE4 };
    r->stamps.clear();
    a = uint16_t(0x1000 + card->z80().getPC());
    for (uint8_t b : prog2) mem.memWrite(a++, b);
    cpu.setProgramCounter(0x0300);
    (void)cpu.run(4096);
    (void)card->dmaRun(4096);
    std::printf("  IN / OUT stamps:");
    for (int c : r->stamps) std::printf(" %d", c);
    std::printf("\n");
    const std::vector<int> want2 = { 3, 4, 3, 104, 4, 5, 104, 105 };
    assert(r->stamps == want2);
    assert(card->z80().getState().d == 2);     // the second read's byte
    assert(card->z80().getState().e == 5);     // the first read's byte
}

// [B] Microsoft SoftCard rev E schematic (manual p. 2-36): the Z80's /IORQ
// and /MREQ are not connected, so IN and OUT are Apple bus cycles at the
// translated port address, every register form alike.
void testPortsAreBusCycles()
{
    Memory mem;
    M6502 cpu(&mem);
    auto owned = std::make_unique<SoftCardZ80>();
    SoftCardZ80* card = owned.get();
    card->setMemory(&mem);
    card->setCpu(&cpu);
    mem.slotBus().plug(4, std::move(owned));
    //   LD BC,$F400 / LD A,$C1 / OUT (C),A       → Apple $0400
    //   LD BC,$F401 / IN E,(C)                   ← Apple $0401
    //   LD A,E / LD ($7000),A                    → Apple $8000
    //   LD A,$70 / OUT ($02),A                   → Apple $8002 (A high)
    //   LD BC,$E400 / OUT (C),A                  release the bus
    const uint8_t prog[] = { 0x01, 0x00, 0xF4, 0x3E, 0xC1, 0xED, 0x79,
                             0x01, 0x01, 0xF4, 0xED, 0x58, 0x7B, 0x32, 0x00, 0x70,
                             0x3E, 0x70, 0xD3, 0x02, 0x01, 0x00, 0xE4, 0xED, 0x79 };
    uint16_t a = 0x1000;
    for (uint8_t b : prog) mem.memWrite(a++, b);
    mem.memWrite(0x0400, 0x00);
    mem.memWrite(0x0401, 0x5E);
    mem.memWrite(0x8002, 0x00);
    mem.memWrite(0xC400, 0x00);            // grant
    assert(card->dmaActive());
    (void)card->dmaRun(400);
    assert(mem.memRead(0x0400) == 0xC1);
    assert(mem.memRead(0x8000) == 0x5E);
    assert(mem.memRead(0x8002) == 0x70);
    assert(!card->dmaActive() && "OUT to $E400 toggles the bus like a store");
}

// Menu changes leave the same DMA budget and retired NOP count; the
// hardware accelerator remains in the CPU-to-slot-bus conversion — both ways:
// 0.2 is a FASTChip set to 0.20 MHz, where a bus cycle is a fifth of a CPU
// cycle (until 2026-12-04 the ratio was clamped at 1 and the Z80 slowed down
// with the 6502).
void testMachineClock()
{
    for (double stock : {1022727.0, 1015625.0})
        for (double accelerator : {1.0, 4.0, 0.2}) {
            Memory actualMemory, referenceMemory;
            SoftCardZ80 actual, reference;
            actual.setMemory(&actualMemory); reference.setMemory(&referenceMemory);
            for (auto* card : {&actual, &reference}) {
                card->setStandardClock(stock);
                card->slotRomWrite(0, 0);
                auto* mem = card == &actual ? &actualMemory : &referenceMemory;
                for (unsigned i = 0; i < 0x2000; ++i)
                    mem->memWrite(SoftCardZ80::xlate(uint16_t(i)), 0);
            }
            reference.setCpuClock(stock * accelerator);
            for (double pacing : {1.0, 2.0, 4.0, 1.0, 0.5}) {
                actual.setCpuClock(stock * accelerator * pacing);
                actual.setMachineCpuClock(stock * accelerator);
                const uint16_t before = actual.z80().getState().pc;
                const int spent = actual.dmaRun(256);
                const int referenceSpent = reference.dmaRun(256);
                assert(spent >= 256 && spent <= 256 + 8 * accelerator);
                assert(spent == referenceSpent);
                const int retired = uint16_t(actual.z80().getState().pc - before);
                const double expected = 256.0 / (2 * accelerator);
                assert(retired >= int(expected) - 2 && retired <= int(expected) + 4);
                assert(actual.z80().getState().pc == reference.z80().getState().pc);
            }
        }
}

// A debugger Step (`dmaStepOne`) is exactly ONE instruction, a DD/FD prefix
// with its opcode — even under a FASTChip at 0.20 MHz, where an instruction
// can advance no whole CPU cycle (dmaRun(1), the Step before 2026-12-04, ran
// on to the next one).
void testStepRetiresOneInstruction()
{
    for (double accelerator : {1.0, 0.2}) {
        Memory mem;
        SoftCardZ80 card;
        card.setMemory(&mem);
        card.setStandardClock(1022727.0);
        card.setCpuClock(1022727.0 * accelerator);
        card.setMachineCpuClock(1022727.0 * accelerator);
        // Z80 $0000 = Apple $1000: NOP NOP, DD 21 34 12 = LD IX,$1234, then
        // FD FD 21 78 56 (two prefixes, the last one counts: LD IY,$5678).
        const uint8_t code[] = { 0x00, 0x00, 0xDD, 0x21, 0x34, 0x12, 0xFD, 0xFD, 0x21, 0x78, 0x56 };
        card.slotRomWrite(0, 0);   // first grant: Z80 reset, PC $0000
        for (unsigned i = 0; i < sizeof code; ++i) mem.memWrite(uint16_t(0x1000 + i), code[i]);
        (void)card.dmaStepOne();
        assert(card.z80().getState().pc == 0x0001);
        (void)card.dmaStepOne();
        assert(card.z80().getState().pc == 0x0002);
        (void)card.dmaStepOne();
        assert(card.z80().getState().pendingPrefix == 0);
        assert(card.z80().getState().pc == 0x0006 && card.z80().getState().ix == 0x1234);
        (void)card.dmaStepOne();
        assert(card.z80().getState().pendingPrefix == 0);
        assert(card.z80().getState().pc == 0x000B && card.z80().getState().iy == 0x5678);
    }
}

// N single Steps advance the bus by exactly the cycles one run of the same N
// instructions does, the fractions carried; every Step moves the position
// (cycle, then dmaPhase) forward — what Step Back's replay stops on.
//   0000 00  NOP   0001 2A 00 30  LD HL,($3000)   0004 DD 21 34 12  LD IX,$1234
//   0008 18 F6  JR $0000
struct CountInstructions : pom2::Z80Observer {
    long n = 0;
    void onZ80Instruction(const pom2::Z80&) override { ++n; }
};
void testStepsAdvanceTheBusExactly()
{
    for (double accelerator : {1.0, 4.0, 0.2}) {
        const double stock = 1022727.0;
        Memory runMem, stepMem;
        SoftCardZ80 run, steps;
        run.setMemory(&runMem); steps.setMemory(&stepMem);
        const uint8_t code[] = { 0x00, 0x2A, 0x00, 0x30, 0xDD, 0x21, 0x34, 0x12, 0x18, 0xF6 };
        for (auto [card, mem] : {std::pair<SoftCardZ80*, Memory*>{&run, &runMem}, {&steps, &stepMem}}) {
            card->setStandardClock(stock);
            card->setCpuClock(stock * accelerator);
            card->setMachineCpuClock(stock * accelerator);
            card->slotRomWrite(0, 0);
            for (unsigned i = 0; i < sizeof code; ++i) mem->memWrite(uint16_t(0x1000 + i), code[i]);
        }
        CountInstructions counted;
        run.z80().setObserver(&counted);
        const uint64_t runStart = runMem.getCycleCounter();
        run.dmaRun(3000);
        const uint64_t stepStart = stepMem.getCycleCounter();
        int64_t sum = 0;
        uint64_t lastCycle = stepStart;
        double lastPhase = steps.dmaPhase();
        for (long i = 0; i < counted.n; ++i) {
            sum += steps.dmaStepOne();
            const uint64_t c = stepMem.getCycleCounter();
            const double ph = steps.dmaPhase();
            assert((c > lastCycle || (c == lastCycle && ph > lastPhase)) && "a Step did not move forward");
            lastCycle = c; lastPhase = ph;
        }
        assert(stepMem.getCycleCounter() - stepStart == runMem.getCycleCounter() - runStart);
        assert(uint64_t(sum) == stepMem.getCycleCounter() - stepStart);
        assert(steps.dmaPhase() == run.dmaPhase());
        assert(steps.z80().getState().pc == run.z80().getState().pc);
        assert(counted.n > 100);
    }
}

int main()
{
    testMachineClock();
    testStepRetiresOneInstruction();
    testStepsAdvanceTheBusExactly();
    testZ80AccessStamps();
    testPortsAreBusCycles();
    testAcceleratorDoesNotSpeedTheZ80();
    testXlate();
    testToggleAndResume();
    testControllerArbitration();
    printf("softcard_toggle_test: all assertions passed\n");
    return 0;
}
