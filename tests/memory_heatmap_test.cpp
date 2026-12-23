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

// Credit: the memory heatmap is fenarinarsa's (Cyril Lambin) — the tool he
// wrote into French Touch's AppleWin, https://github.com/Fr3nchT0uch/AppleWin
// (branch `extended_debugger`, read at commit 52ddd021; GPL, as AppleWin).
// POM2's is a REWRITE made from reading that source, not a copy of it: what
// is kept as he draws it, and where POM2 differs, is tabled in DEV.md
// § Memory heatmap and in MemoryHeatmap.h.

// memory_heatmap — UI-022: the recording (MemoryHeatmap), the diversion that
// feeds it (Memory::setHeatSink) and the view that paints it
// (MemoryHeatmapView).
//
//  1. The acceptance criterion: a program that clears HGR page 1 lights
//     exactly $2000-$3FFF as written, in the bank RAMWRT selects — MAIN
//     without it, AUX with it — and the program's own bytes as executed,
//     not read.
//  2. Every bank apart, in its physical layout: the language card's $D000
//     bank 1 in the $C0 rows, bank 2 in the $D0 rows, ALTZP's in AUX, the
//     ROM and I/O space in its own plane, RamWorks banks in theirs (and
//     their bytes readable without paging them in).
//  3. Who: the debugger's own pokes are not recorded; a card's processor
//     holding the bus is DMA; counts and the interrupt load. Executed means
//     it ran: not an instruction stopped at a breakpoint, nor one an IRQ
//     pre-empted. Clear releases the RamWorks planes; Freeze copies the
//     planes drawn.
//  4. Locate / cpuAddress are inverses (what a range breakpoint relies on).
//  5. Detached, nothing is left; a time jump back clears; shared with the
//     watchpoints; a frozen copy does not follow the live one.
//  6. The view: FT's background and colours (its exact palette and POM2's),
//     the fade, the rails for the pages on screen, the regions, the layout's
//     hit test and zoom.
//  7. French Touch's monitoring marks ($C067/$C066 a section, $C069/$C068
//     an IRQ span): a 6502 program times itself to the exact cycle; a READ
//     of $C066 does nothing; FT's bars and their scales.
//  8. Max-pooling: an isolated access survives any downscale, per kind.
//  9. Where a byte is on the screen: the inverse of Memory's text and
//     hi-res row offsets, holes included.
// 10. Ages under an accelerator count video frames.
// 11. The magnified I/O / zero page / stack grids in the ROM column's empty
//     box: stacked, flush with the column, inside the box, how many fit,
//     each cell its own byte at the fit, zoomed and panned.
// 12. The toolbar's rows: wrapped by groups, Go to shrinking first.
// 13. The six choices of what is shown, and where the pages go.
// 14. A Step Back / Run Back replay records nothing (HeatReplayMute) and
//     clears nothing; a landing even one instruction back restarts the map,
//     the interrupt load and the marks, under an accelerator too; so does a
//     restore that moves the clock forward; the Premium SoftCard //e's A15 flip
//     files an aux access at the physical cell it reaches, and its Z80's
//     own accesses are DMA there.
// 15. The code/data CSV records each touched physical byte in the selected
//     plane with its four counters and corresponding flags.

#include "M6502.h"
#include "Memory.h"
#include "MemoryHeatmap.h"
#include "memoryheatmap/MemoryHeatmapView.h"

#include <cassert>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

using pom2::HeatData;
using pom2::MemoryHeatmap;
namespace hv = pom2::heatview;

// A program at $0300: clear $2000-$3FFF (LDA #0, a 32-page STA ($06),Y
// loop), then park on itself.
//   0300 A9 00     LDA #$00
//   0302 85 06     STA $06
//   0304 A9 20     LDA #$20
//   0306 85 07     STA $07
//   0308 A2 20     LDX #$20
//   030A A0 00     LDY #$00
//   030C A9 00     LDA #$00
//   030E 91 06     STA ($06),Y
//   0310 C8        INY
//   0311 D0 FB     BNE $030E
//   0313 E6 07     INC $07
//   0315 CA        DEX
//   0316 D0 F6     BNE $030E
//   0318 4C 18 03  JMP $0318
const uint8_t kProgram[] = {
    0xA9, 0x00, 0x85, 0x06, 0xA9, 0x20, 0x85, 0x07, 0xA2, 0x20, 0xA0, 0x00,
    0xA9, 0x00, 0x91, 0x06, 0xC8, 0xD0, 0xFB, 0xE6, 0x07, 0xCA, 0xD0, 0xF6,
    0x4C, 0x18, 0x03,
};
constexpr uint16_t kOrg = 0x0300, kEnd = 0x0318;

void load(Memory& mem)
{
    for (unsigned i = 0; i < sizeof kProgram; ++i)
        mem.memWrite(static_cast<uint16_t>(kOrg + i), kProgram[i]);
    for (uint32_t a = 0x2000; a < 0x4000; ++a) mem.memWrite(static_cast<uint16_t>(a), 0xFF);
}

// Runs the program with the heatmap attached, feeding it each instruction
// the way the Debugger's hook does: offered, then retired.
void run(const Memory& mem, M6502& cpu, MemoryHeatmap& heat)
{
    cpu.setProgramCounter(kOrg);
    for (int guard = 0; guard < 200000; ++guard) {
        const uint16_t pc = cpu.getProgramCounter();
        if (pc == kEnd) break;
        heat.noteHeatExec(pc, mem.debugBank(pc));
        cpu.step();
        heat.noteHeatRetired(cpu.getStackPointer(), cpu.getCurrentInstructionCycles(), 0);
    }
    assert(cpu.getProgramCounter() == kEnd && "the clear loop must finish");
}

uint32_t stampOf(const HeatData& h, int plane, int kind, uint16_t phys)
{
    return h.byteInfo(plane, phys).stamp[static_cast<std::size_t>(kind)];
}

uint32_t countOf(const HeatData& h, int plane, int kind, uint16_t phys)
{
    return h.byteInfo(plane, phys).count[static_cast<std::size_t>(kind)];
}

void checkCleared(MemoryHeatmap& heat, int plane, const char* what)
{
    HeatData::PlaneCopy p, other;
    heat.copyPlane(plane, false, 0, 0xFFFF, p);
    heat.copyPlane(plane == HeatData::kMain ? HeatData::kAux0 : HeatData::kMain, false, 0, 0xFFFF, other);
    const auto& w = p.v[HeatData::Write];
    const auto& wo = other.v[HeatData::Write];
    for (uint32_t a = 0x2000; a < 0x4000; ++a) {
        if (!w[a] || wo[a]) {
            std::printf("FAIL %s: $%04X write stamp %u (other plane %u)\n", what, a, w[a], wo[a]);
            assert(false);
        }
    }
    // Nothing else was written but the two pointer bytes $06/$07.
    for (uint32_t a = 0; a < 0x10000; ++a) {
        if (a >= 0x2000 && a < 0x4000) continue;
        const bool expected = plane == HeatData::kMain && (a == 0x06 || a == 0x07);
        if ((w[a] != 0) != expected && !(a >= kOrg && a < kOrg + sizeof kProgram)) {
            std::printf("FAIL %s: $%04X write stamp %u\n", what, a, w[a]);
            assert(false);
        }
    }
    // The program's bytes are execution, not data reads (main plane: RAMRD off).
    for (uint16_t a = kOrg; a < kEnd; ++a) {     // the parking JMP never runs
        assert(stampOf(heat, HeatData::kMain, HeatData::Exec, a) != 0 && "every program byte is executed");
        assert(stampOf(heat, HeatData::kMain, HeatData::Read, a) == 0 && "an instruction's own fetch is not a data read");
    }
    // The pointer is read by STA ($06),Y — data, with the instruction named.
    const auto b = heat.byteInfo(HeatData::kMain, 0x06);
    assert(b.stamp[HeatData::Read] != 0 && b.readPc == 0x030E);
    assert(b.readPcBank.kind == pom2::DebugBank::Main);
    // The last write to $3FFF was made by STA ($06),Y; 32 pages x 256 = the
    // loop wrote each byte once, so each count is 1.
    assert(heat.byteInfo(plane, 0x3FFF).writePc == 0x030E);
    assert(countOf(heat, plane, HeatData::Write, 0x2345) == 1);
    // The loop body ran 8192 times: its STA's bytes were executed as often.
    assert(countOf(heat, HeatData::kMain, HeatData::Exec, 0x030E) == 8192);
}

void acceptance()
{
    // The third turn is an NMOS //e: the code bytes a 6502 fetches and drops
    // (after INY, a taken BNE) are not reads of the program.
    for (int turn = 0; turn < 3; ++turn) {
        const bool ramwrt = turn == 1;
        Memory mem;
        mem.setIIEMode(true);
        M6502 cpu(&mem);
        if (turn == 2) cpu.setCpuMode(M6502::CpuMode::NMOS);
        load(mem);
        if (ramwrt) mem.memWrite(0xC005, 0);   // RAMWRT on: $0200-$BFFF writes to aux
        MemoryHeatmap heat(mem, cpu);
        mem.setHeatSink(&heat);
        assert(mem.heatArmed());
        run(mem, cpu, heat);
        if (ramwrt) {
            // Zero page ($06/$07) follows ALTZP, not RAMWRT: it stays MAIN.
            checkCleared(heat, HeatData::kAux0, "RAMWRT: aux");
            assert(mem.auxData()[0x2000] == 0 && mem.data()[0x2000] == 0xFF);
        } else {
            checkCleared(heat, HeatData::kMain, "main");
            assert(mem.data()[0x2000] == 0);
        }
        mem.setHeatSink(nullptr);
        std::printf("  clear HGR1 lights $2000-$3FFF in %s OK\n", ramwrt ? "AUX" : "MAIN");
    }
}

// ── 2. Every bank apart ────────────────────────────────────────────────────

void banksApart()
{
    Memory mem;
    mem.setIIEMode(true);
    M6502 cpu(&mem);
    MemoryHeatmap heat(mem, cpu);
    mem.setHeatSink(&heat);
    // The language card: $C08B twice = bank 1, read and write RAM.
    (void)mem.memRead(0xC08B);
    (void)mem.memRead(0xC08B);
    assert(stampOf(heat, HeatData::kRom, HeatData::Read, 0xC08B) != 0 && "a soft switch is in the I/O plane");
    mem.memWrite(0xD123, 0x11);
    assert(stampOf(heat, HeatData::kMain, HeatData::Write, 0xC123) != 0 && "bank 1 of $D000 in the $C0 rows");
    assert(stampOf(heat, HeatData::kMain, HeatData::Write, 0xD123) == 0);
    assert(mem.lcPhysicalPeek(0xC123) == 0x11);
    // $C083 twice = bank 2.
    (void)mem.memRead(0xC083);
    (void)mem.memRead(0xC083);
    mem.memWrite(0xD123, 0x22);
    assert(stampOf(heat, HeatData::kMain, HeatData::Write, 0xD123) != 0 && "bank 2 of $D000 in the $D0 rows");
    assert(mem.lcPhysicalPeek(0xD123) == 0x22 && mem.lcPhysicalPeek(0xC123) == 0x11);
    mem.memWrite(0xE456, 0x33);
    assert(stampOf(heat, HeatData::kMain, HeatData::Write, 0xE456) != 0);
    // ALTZP: the language card of AUX.
    mem.memWrite(0xC009, 0);
    mem.memWrite(0xD123, 0x44);
    assert(stampOf(heat, HeatData::kAux0, HeatData::Write, 0xD123) != 0 && "ALTZP: the aux language card");
    assert(mem.auxPhysicalPeek(0, 0xD123) == 0x44);
    mem.memWrite(0xC008, 0);
    // ROM: the language card reading ROM ($C082).
    (void)mem.memRead(0xC082);
    (void)mem.memRead(0xF800);
    assert(stampOf(heat, HeatData::kRom, HeatData::Read, 0xF800) != 0 && "ROM in the ROM plane");
    assert(stampOf(heat, HeatData::kMain, HeatData::Read, 0xF800) == 0);
    std::printf("  LC banks 1 / 2, aux LC, ROM and I/O each in their place OK\n");

    // RamWorks: bank 2 of 4, by $C073, in its own plane; its bytes are
    // read back from the backing store once another bank is selected.
    Memory rw;
    rw.setIIEMode(true);
    rw.setRamWorksBanks(4);
    M6502 cpu2(&rw);
    MemoryHeatmap heat2(rw, cpu2);
    rw.setHeatSink(&heat2);
    rw.memWrite(0xC073, 2);
    rw.memWrite(0xC005, 0);              // RAMWRT
    rw.memWrite(0x1234, 0x5A);
    assert(heat2.hasPlane(HeatData::auxPlane(2)) && "a RamWorks plane is made on its first access");
    assert(stampOf(heat2, HeatData::auxPlane(2), HeatData::Write, 0x1234) != 0);
    assert(stampOf(heat2, HeatData::kAux0, HeatData::Write, 0x1234) == 0);
    assert(rw.auxPhysicalPeek(2, 0x1234) == 0x5A);
    rw.memWrite(0xC073, 0);
    assert(rw.auxPhysicalPeek(2, 0x1234) == 0x5A && "bank 2 read from the backing store");
    assert(rw.auxPhysicalPeek(0, 0x1234) == 0 && "bank 0 never written");
    // Clear releases a RamWorks plane instead of filling it (with 8 MB all
    // touched that was ~357 MiB written under the lock); it comes back on
    // the next access. MAIN, ROM and AUX 0 stay, zeroed.
    heat2.clear();
    assert(!heat2.hasPlane(HeatData::auxPlane(2)) && "Clear releases a RamWorks plane");
    assert(heat2.hasPlane(HeatData::kMain) && heat2.hasPlane(HeatData::kRom) &&
           heat2.hasPlane(HeatData::kAux0));
    rw.memWrite(0xC073, 2);
    rw.memWrite(0x1235, 0x5B);
    assert(heat2.hasPlane(HeatData::auxPlane(2)) && "...and it comes back on the next access");
    assert(stampOf(heat2, HeatData::auxPlane(2), HeatData::Write, 0x1235) != 0);
    assert(stampOf(heat2, HeatData::auxPlane(2), HeatData::Write, 0x1234) == 0);
    // Freeze copies the planes drawn, and only those.
    HeatData picture;
    picture.planeForWrite(HeatData::kMain);
    picture.planeForWrite(HeatData::auxPlane(3));   // drawn, never touched
    heat2.copyPlanesInto(picture, {HeatData::kMain, HeatData::auxPlane(2), HeatData::auxPlane(3)});
    assert(stampOf(picture, HeatData::auxPlane(2), HeatData::Write, 0x1235) != 0);
    assert(picture.hasPlane(HeatData::kMain) && stampOf(picture, HeatData::kMain, HeatData::Write, 0x1235) == 0);
    assert(!picture.hasPlane(HeatData::kRom) && "a plane not drawn is not copied");
    assert(!picture.hasPlane(HeatData::auxPlane(3)) && "an untouched plane stays absent");
    rw.memWrite(0x1236, 1);
    assert(stampOf(picture, HeatData::auxPlane(2), HeatData::Write, 0x1236) == 0 && "the copy stays put");
    rw.setHeatSink(nullptr);
    std::printf("  RamWorks bank 2 in its own plane; Clear releases it; Freeze copies the planes drawn OK\n");
    mem.setHeatSink(nullptr);
}

// ── 3. Who ─────────────────────────────────────────────────────────────────

void who()
{
    Memory mem;
    mem.setIIEMode(true);
    M6502 cpu(&mem);
    MemoryHeatmap heat(mem, cpu);
    mem.setHeatSink(&heat);
    // The debugger's own pokes (Debugger::patchMemory) are not the program's.
    mem.setUnattributedAccess(true);
    mem.memWrite(0x3000, 1);
    (void)mem.memRead(0x3001);
    mem.setUnattributedAccess(false);
    assert(stampOf(heat, HeatData::kMain, HeatData::Write, 0x3000) == 0);
    assert(stampOf(heat, HeatData::kMain, HeatData::Read, 0x3001) == 0);
    // A card's processor holding the bus: DMA, not the parked 6502.
    heat.noteHeatBusMaster(true);
    (void)mem.memRead(0x4000);
    mem.memWrite(0x4001, 7);
    heat.noteHeatBusMaster(false);
    assert(stampOf(heat, HeatData::kMain, HeatData::Dma, 0x4000) != 0);
    assert(stampOf(heat, HeatData::kMain, HeatData::Dma, 0x4001) != 0);
    assert(stampOf(heat, HeatData::kMain, HeatData::Read, 0x4000) == 0);
    assert(stampOf(heat, HeatData::kMain, HeatData::Write, 0x4001) == 0);
    // Counts.
    for (int i = 0; i < 3; ++i) mem.memWrite(0x5000, static_cast<uint8_t>(i));
    assert(countOf(heat, HeatData::kMain, HeatData::Write, 0x5000) == 3);
    std::printf("  debugger pokes left out, DMA apart, counts OK\n");

    // The interrupt load: frame 0 = 100 cycles of which 30 in a handler.
    heat.noteHeatRetired(0xFF, 70, 0);
    heat.noteHeatInterrupt(0xFC, 7, 0);
    heat.noteHeatRetired(0xFC, 20, 0);
    heat.noteHeatRetired(0xFF, 3, 0);     // the RTI: SP back, the handler closes
    heat.noteHeatRetired(0xFF, 10, 1);    // frame 1 begins: frame 0 is complete
    const auto frames = heat.interruptLoad().frames();
    assert(frames.size() == 1 && frames[0].cycles == 100 && frames[0].interruptCycles == 30);
    std::printf("  interrupt load per frame OK\n");
    mem.setHeatSink(nullptr);
}

void codeDataCsv()
{
    HeatData heat;
    auto& main = heat.planeForWrite(HeatData::kMain);
    auto& aux = heat.planeForWrite(HeatData::auxPlane(1));
    auto note = [](HeatData::PlaneData& plane, uint16_t address, HeatData::Kind kind, uint32_t count) {
        plane.stamp[kind][address] = 1;
        plane.count[kind][address] = count;
    };
    note(main, 0xFFFE, HeatData::Dma, 12);
    note(main, 0x2000, HeatData::Read, 2);
    note(main, 0x2000, HeatData::Write, 1);
    note(main, 0x2000, HeatData::Exec, 3);
    note(main, 0x00AF, HeatData::Write, 1);
    note(aux, 0x2000, HeatData::Dma, 7);

    const std::string header = "address,reads,writes,exec,dma,flags\n";
    assert(heat.codeDataCsv(HeatData::kMain) ==
           header + "$00AF,0,1,0,0,W\n$2000,2,1,3,0,RWX\n$FFFE,0,0,0,12,D\n");
    assert(heat.codeDataCsv(HeatData::auxPlane(1)) == header + "$2000,0,0,0,7,D\n");
    assert(heat.codeDataCsv(HeatData::kAux0) == header);
}

// ── 3b. Executed means it ran ──────────────────────────────────────────────
// The Debugger offers an instruction to the heatmap only after its stop
// decision, reports its retirement, and reports an interrupt taken in its
// place (Debugger::onInstruction / onStepCompleted / onInterruptEntered).
// This hook keeps that order on the real debugged loop (M6502::run): an
// instruction stopped at a PC breakpoint and resumed counts once, and an
// IRQ taken at a boundary counts nothing for the instruction it pre-empted
// until that instruction really runs.
//   0300 58        CLI
//   0301 EA        NOP
//   0302 EA        NOP          the IRQ is taken here
//   0303 EA        NOP          the breakpoint
//   0304 4C 04 03  JMP $0304
//   0400 40        RTI          the handler
void executedMeansRan()
{
    struct Hook final : M6502DebugHook {
        MemoryHeatmap* heat = nullptr;
        const Memory* mem = nullptr;
        M6502* cpu = nullptr;
        uint16_t breakAt = 0x0303;
        bool stopped = false;                 // the resume amnesty, once
        bool onInstruction(uint16_t pc) override
        {
            if (pc == breakAt && !stopped) { stopped = true; return true; }
            heat->noteHeatExec(pc, mem->debugBank(pc));
            return false;
        }
        void onStepCompleted(const M6502& c, uint16_t, int cycles) override
        {
            if (cycles > 0) heat->noteHeatRetired(c.getStackPointer(), cycles, 0);
        }
        void onInterruptEntered(const M6502& c, uint16_t, int cycles) override
        {
            cpu->setIrqLine(M6502::IRQ_SRC_LEGACY, false);   // acknowledged
            if (cycles > 0) heat->noteHeatInterrupt(c.getStackPointer(), cycles, 0);
        }
    } hook;
    Memory mem;
    mem.setIIEMode(true);
    M6502 cpu(&mem);
    const uint8_t prog[] = {0x58, 0xEA, 0xEA, 0xEA, 0x4C, 0x04, 0x03};
    for (unsigned i = 0; i < sizeof prog; ++i) mem.memWrite(static_cast<uint16_t>(0x0300 + i), prog[i]);
    mem.memWrite(0x0400, 0x40);
    (void)mem.memRead(0xC08B);              // the language card's RAM, read + write,
    (void)mem.memRead(0xC08B);              // for the IRQ vector
    mem.memWrite(0xFFFE, 0x00);
    mem.memWrite(0xFFFF, 0x04);
    MemoryHeatmap heat(mem, cpu);
    mem.setHeatSink(&heat);
    hook.heat = &heat;
    hook.mem = &mem;
    hook.cpu = &cpu;
    cpu.setDebugHook(&hook);
    cpu.setProgramCounter(0x0300);
    auto execs = [&](uint16_t a) { return countOf(heat, HeatData::kMain, HeatData::Exec, a); };
    (void)cpu.run(1);                       // CLI
    (void)cpu.run(1);                       // NOP $0301
    assert(cpu.getProgramCounter() == 0x0302 && execs(0x0300) == 1 && execs(0x0301) == 1);
    cpu.setIrqLine(M6502::IRQ_SRC_LEGACY, true);
    (void)cpu.run(1);                       // the IRQ, in place of $0302
    assert(cpu.getProgramCounter() == 0x0400 && "the IRQ was taken");
    assert(execs(0x0302) == 0 && stampOf(heat, HeatData::kMain, HeatData::Exec, 0x0302) == 0 &&
           "an instruction an IRQ pre-empted has not run");
    (void)cpu.run(1);                       // RTI
    assert(cpu.getProgramCounter() == 0x0302 && execs(0x0400) == 1);
    (void)cpu.run(1);                       // $0302 runs now
    assert(execs(0x0302) == 1 && "...and counts once it has");
    const int spent = cpu.run(1);           // the breakpoint
    assert(spent == 0 && cpu.getProgramCounter() == 0x0303 && "the breakpoint stops");
    (void)spent;
    assert(execs(0x0303) == 0 && "an instruction stopped at its breakpoint has not run");
    (void)cpu.run(1);                       // resumed
    assert(cpu.getProgramCounter() == 0x0304 && execs(0x0303) == 1 && "resumed, it counts once");
    // Its fetch was execution, not a data read.
    assert(countOf(heat, HeatData::kMain, HeatData::Read, 0x0303) == 0);
    cpu.setDebugHook(nullptr);
    mem.setHeatSink(nullptr);
    std::printf("  executed = ran: not at a breakpoint stop, not under an IRQ taken OK\n");
}

// ── 4. Locate and cpuAddress ───────────────────────────────────────────────

void inverses()
{
    for (int plane : {int{HeatData::kMain}, int{HeatData::kAux0}, HeatData::auxPlane(5)}) {
        for (uint32_t phys = 0; phys < 0x10000; phys += 0x37) {
            const pom2::DebugAddress at = HeatData::cpuAddress(plane, static_cast<uint16_t>(phys));
            const HeatData::Cell c = HeatData::locate(at.addr, at.bank);
            if (c.plane != plane || c.phys != phys) {
                std::printf("FAIL plane %d phys $%04X -> %s -> plane %d $%04X\n", plane, phys,
                            at.text().c_str(), c.plane, c.phys);
                assert(false);
            }
        }
    }
    const pom2::DebugAddress lc1 = HeatData::cpuAddress(HeatData::kMain, 0xC123);
    assert(lc1.addr == 0xD123 && lc1.bank.kind == pom2::DebugBank::Language && lc1.bank.segment == 1);
    const pom2::DebugAddress rom = HeatData::cpuAddress(HeatData::kRom, 0xF800);
    assert(rom.addr == 0xF800 && rom.bank.kind == pom2::DebugBank::Any);
    pom2::DebugBank slot6;
    slot6.kind = pom2::DebugBank::Slot;
    slot6.index = 6;
    assert(HeatData::locate(0xC600, slot6).plane == HeatData::kRom);
    pom2::DebugBank ignored;
    ignored.kind = pom2::DebugBank::Ignored;
    // A write the machine drops (LC write-protected) is still shown, where
    // the CPU aimed it — the stray write the map is for; nothing below $C000
    // is ever "ignored", so that stays unfiled.
    assert(HeatData::locate(0xD000, ignored).plane == HeatData::kRom);
    assert(HeatData::locate(0xD000, ignored).phys == 0xD000);
    assert(HeatData::locate(0x2000, ignored).plane < 0);
    std::printf("  locate / cpuAddress inverses OK\n");
}

// ── 5. Lifetime ────────────────────────────────────────────────────────────

void lifetime()
{
    {
        Memory mem;
        mem.setIIEMode(true);
        M6502 cpu(&mem);
        MemoryHeatmap heat(mem, cpu);
        mem.setHeatSink(&heat);
        mem.setHeatSink(nullptr);
        assert(!mem.heatArmed() && mem.readWatchCount() == 0);
        mem.memWrite(0x1234, 0x5A);
        assert(stampOf(heat, HeatData::kMain, HeatData::Write, 0x1234) == 0 && mem.data()[0x1234] == 0x5A);
        for (uint32_t a = 0; a < 0xC000; ++a)
            assert(mem.ramWritable(static_cast<uint16_t>(a)));
        std::printf("  detached: nothing recorded, RAM writable OK\n");
        // A time jump back (rewind, snapshot load) clears the map on the
        // next access rather than leaving stamps from the abandoned future.
        mem.setCycleCounter(1u << 20);
        mem.setHeatSink(&heat);
        mem.memWrite(0x1000, 1);
        const HeatData frozen = heat.freeze();
        mem.setCycleCounter(0);
        mem.memWrite(0x1001, 2);
        assert(stampOf(heat, HeatData::kMain, HeatData::Write, 0x1000) == 0);
        const uint32_t s = stampOf(heat, HeatData::kMain, HeatData::Write, 0x1001);
        assert(s != 0 && s <= heat.now());
        // The frozen copy kept its picture.
        assert(stampOf(frozen, HeatData::kMain, HeatData::Write, 0x1000) != 0);
        assert(stampOf(frozen, HeatData::kMain, HeatData::Write, 0x1001) == 0);
        mem.setHeatSink(nullptr);
        std::printf("  a time jump back clears the map, a frozen copy stays OK\n");
    }
    {
        struct Sink : pom2::MemoryWatchSink {
            int hits = 0;
            void noteAccess(uint16_t, uint8_t, bool) override { ++hits; }
        } sink;
        Memory mem;
        M6502 cpu(&mem);
        mem.setWatchSink(&sink);
        MemoryHeatmap heat(mem, cpu);
        mem.setHeatSink(&heat);
        mem.setWriteWatch(0x2000, true);
        mem.setReadWatch(0x3000, true);
        mem.setHeatSink(nullptr);
        assert(mem.hasWriteWatch(0x2000) && mem.ramWritable(0x2000));
        mem.memWrite(0x2000, 1);
        assert(sink.hits == 1 && mem.data()[0x2000] == 1);
        (void)mem.memRead(0x3000);
        assert(sink.hits == 2);
        mem.setHeatSink(&heat);
        mem.memWrite(0x2000, 2);
        assert(sink.hits == 3 && mem.data()[0x2000] == 2);
        mem.clearWriteWatches();
        mem.clearReadWatches();
        mem.memWrite(0x2000, 3);
        assert(stampOf(heat, HeatData::kMain, HeatData::Write, 0x2000) != 0 && sink.hits == 3 &&
               mem.data()[0x2000] == 3);
        mem.setHeatSink(nullptr);
        for (uint32_t a = 0; a < 0xC000; ++a)
            assert(mem.ramWritable(static_cast<uint16_t>(a)));
        std::printf("  shared with write / read watches OK\n");
    }
}

// ── 6. The view ────────────────────────────────────────────────────────────

uint8_t red(uint32_t c) { return static_cast<uint8_t>(c); }
uint8_t green(uint32_t c) { return static_cast<uint8_t>(c >> 8); }
uint8_t blue(uint32_t c) { return static_cast<uint8_t>(c >> 16); }

void view()
{
    // FT's background: (7 + bits) << 2, and 0 for $00.
    assert(hv::bitsLuma(0x00) == 0);
    assert(hv::bitsLuma(0x01) == 32);
    assert(hv::bitsLuma(0xFF) == 60);

    hv::Style style;
    style.frameCycles = 17030;
    style.fadeFrames = 10;
    style.trail = false;
    style.palette = hv::Palette::Ft;   // FT's own palette, exactly
    const uint32_t horizon = 10u * 17030u >> HeatData::kStampShift;
    const uint32_t now = 100000;
    uint32_t v[HeatData::kKinds] = {0, 0, 0, 0};
    // Untouched: the background only.
    uint32_t c = hv::cellColour(v, now, 0xFF, style, 0);
    assert(red(c) == 60 && green(c) == 60 && blue(c) == 60);
    // Just written: red at full, over a $00 byte.
    v[HeatData::Write] = now;
    c = hv::cellColour(v, now, 0x00, style, 0);
    assert(red(c) == 255 && green(c) < 80 && blue(c) < 80);
    // Halfway through the fade: dimmer, still there; past it: gone.
    v[HeatData::Write] = now - horizon / 2;
    const uint8_t half = red(hv::cellColour(v, now, 0x00, style, 0));
    assert(half > 100 && half < 200);
    v[HeatData::Write] = now - horizon - 1;
    assert(red(hv::cellColour(v, now, 0x00, style, 0)) == 0);
    // ...unless the trail keeps a tint of it.
    style.trail = true;
    assert(red(hv::cellColour(v, now, 0x00, style, 0)) > 0);
    // Read is blue, execute green; a hidden kind draws nothing.
    v[HeatData::Write] = 0;
    v[HeatData::Read] = now;
    c = hv::cellColour(v, now, 0x00, style, 0);
    assert(blue(c) > red(c) && blue(c) > 200);
    style.show[HeatData::Read] = false;
    assert(hv::cellColour(v, now, 0x00, style, 0) == 0xFF000000u);
    style.show[HeatData::Read] = true;
    // Cumulative: the most-hit byte at full, a byte hit once dimmer.
    style.cumulative = true;
    const float logMax = std::log2(1001.0f);
    assert(hv::intensity(1000, 0, style, logMax) > 0.99f);
    assert(hv::intensity(1, 0, style, logMax) < 0.5f && hv::intensity(1, 0, style, logMax) > 0.0f);
    assert(hv::intensity(0, 0, style, logMax) == 0.0f);
    // FT's formula, bit for bit: r = W | bg, g = X | (B >> 1) | bg, b = B | bg.
    style.cumulative = false;
    hv::HeatCell cell;
    cell.k[HeatData::Write] = 200;
    cell.bg = 32;
    c = hv::compose(cell, style);
    assert(red(c) == (200 | 32) && green(c) == 32 && blue(c) == 32);
    cell = {};
    cell.k[HeatData::Read] = 200;
    cell.k[HeatData::Exec] = 64;
    c = hv::compose(cell, style);
    assert(red(c) == 0 && green(c) == (64 | (200 >> 1)) && blue(c) == 200);
    // FT's fade is linear: half the horizon, half the level.
    assert(std::fabs(hv::intensity(now - horizon / 2, now, style, 0) - 0.5f) < 0.01f);
    // POM2's palette: the background dimmer than FT's, a fresh write red and
    // brighter than FT's (the flash), two kinds mixing.
    style.palette = hv::Palette::Pom2;
    v[HeatData::Read] = 0;
    c = hv::cellColour(v, now, 0xFF, style, 0);
    assert(red(c) < 60 && blue(c) > red(c) && "a dim, cool background");
    v[HeatData::Write] = now;
    c = hv::cellColour(v, now, 0x00, style, 0);
    assert(red(c) == 255 && green(c) > 80 && green(c) < 160 && "a fresh write flashes");
    v[HeatData::Read] = now;
    c = hv::cellColour(v, now, 0x00, style, 0);
    assert(red(c) > 200 && blue(c) > 200 && "write + read = magenta");
    // The table heatCells fades with gives the levels intensity() does.
    {
        HeatData::PlaneCopy pc;
        for (auto& k : pc.v) k.assign(0x10000, 0u);
        pc.v[HeatData::Write][0x1000] = now;
        pc.v[HeatData::Write][0x1001] = now - horizon / 2;
        pc.v[HeatData::Write][0x1002] = now - horizon - 5;
        pc.v[HeatData::Read][0x1003] = now - 7;
        std::vector<hv::HeatCell> cells;
        hv::heatCells(HeatData::kMain, pc, nullptr, now, style, 0, cells);
        for (uint16_t a = 0x1000; a <= 0x1003; ++a)
            for (int k : {HeatData::Write, HeatData::Read}) {
                const uint32_t st = pc.v[static_cast<std::size_t>(k)][a];
                const int want = st ? static_cast<int>(hv::intensity(st, now, style, 0) * 255.0f + 0.5f) : 0;
                assert(std::abs(cells[a].k[static_cast<std::size_t>(k)] - want) <= 1);
            }
    }
    assert(hv::glowColour(hv::HeatCell{}, style) == 0);
    cell = {};
    cell.k[HeatData::Exec] = 255;
    assert((hv::glowColour(cell, style) >> 24) == 255 && "a fresh access glows");
    cell.k[HeatData::Exec] = 150;
    assert(hv::glowColour(cell, style) == 0 && "an older one does not");
    std::printf("  FT background, colours, fade, trail, cumulative; POM2 palette OK\n");

    // The pages on screen (FT's white rail).
    auto shown = [](const hv::VideoSwitches& s, bool iie, int page, bool aux) {
        hv::Rails m, a;
        hv::markShown(s, iie, m, a);
        return (aux ? a : m).shown[static_cast<std::size_t>(page)];
    };
    hv::VideoSwitches s;                                  // TEXT, page 1
    assert(shown(s, true, 0x04, false) && shown(s, true, 0x07, false) && !shown(s, true, 0x08, false));
    assert(!shown(s, true, 0x04, true));
    s.page2 = true;                                       // page 2
    assert(shown(s, true, 0x08, false) && !shown(s, true, 0x04, false));
    s.store80 = true;                                     // 80STORE: page 1 whatever PAGE2
    assert(shown(s, true, 0x04, false) && !shown(s, true, 0x08, false));
    s = {};
    s.text = false; s.hires = true; s.page2 = true;       // HGR page 2
    assert(shown(s, true, 0x40, false) && shown(s, true, 0x5F, false) && !shown(s, true, 0x20, false));
    assert(!shown(s, true, 0x04, false));
    s.page2 = false; s.col80 = true; s.dhgr = true;       // DHGR page 1: aux too
    assert(shown(s, true, 0x20, true) && shown(s, true, 0x20, false));
    assert(!shown(s, false, 0x20, true) && "no aux on a ][");
    s = {};
    s.col80 = true;                                       // 80 columns
    assert(shown(s, true, 0x04, true));
    std::printf("  pages on screen OK\n");

    // Regions.
    assert(std::strcmp(hv::regionAt(HeatData::kMain, 0x2000)->tag, "HGR1") == 0);
    assert(std::strcmp(hv::regionAt(HeatData::kMain, 0xC123)->tag, "LC1") == 0);
    assert(std::strcmp(hv::regionAt(HeatData::kAux0, 0x0150)->tag, "STK") == 0);
    assert(std::strcmp(hv::regionAt(HeatData::kRom, 0xF800)->tag, "MON") == 0);
    assert(std::strcmp(hv::regionAt(HeatData::kRom, 0xC030)->tag, "I/O") == 0);
    for (int plane : {HeatData::kMain, HeatData::kRom}) {   // the regions tile their plane
        uint32_t next = static_cast<uint32_t>(hv::firstRow(plane)) << 8;
        for (const hv::Region& r : hv::regions(plane)) { assert(r.lo == next); next = r.hi + 1u; }
        assert(next == 0x10000);
    }
    assert(hv::planeTitle(HeatData::auxPlane(3), 8) == "AUX bank 3" && hv::planeTitle(HeatData::kAux0, 1) == "AUX");
    // Go to refuses a bank the machine does not have (a ][ has no AUX).
    assert(hv::planeFitted(HeatData::kMain, false, 1) && hv::planeFitted(HeatData::kRom, false, 1));
    assert(!hv::planeFitted(HeatData::kAux0, false, 1) && hv::planeFitted(HeatData::kAux0, true, 1));
    assert(!hv::planeFitted(HeatData::auxPlane(1), true, 1) && hv::planeFitted(HeatData::auxPlane(3), true, 4));
    assert(!hv::planeFitted(HeatData::auxPlane(4), true, 4) && !hv::planeFitted(-1, true, 4));
    std::printf("  regions OK\n");

    // Layout: $0000 at the bottom (FT), the ROM column only $C0-$FF.
    const hv::Layout l = hv::makeLayout({HeatData::kRom, HeatData::kMain, HeatData::kAux0}, true);
    assert(l.columns.size() == 3 && l.width > 3 * 256.0f);
    int col = -1;
    uint16_t phys = 0;
    const float mainX = l.columns[1].x;
    assert(hv::hit(l, mainX + 0.5f, 255.5f, col, phys) && col == 1 && phys == 0x0000);
    assert(hv::hit(l, mainX + 255.5f, 0.5f, col, phys) && phys == 0xFFFF);
    assert(hv::hit(l, mainX + 0x34 + 0.2f, 255.0f - 0x12 + 0.7f, col, phys) && phys == 0x1234);
    assert(!hv::hit(l, l.columns[0].x + 3.0f, 255.5f, col, phys) && "no ROM below $C000");
    assert(hv::hit(l, l.columns[0].x + 3.0f, 0.5f, col, phys) && col == 0 && phys == 0xFF03);
    assert(!hv::hit(l, mainX + 256.0f + 4.0f, 10.0f, col, phys) && "a rail is not a byte");
    float cx = 0, cy = 0;
    assert(hv::cellOrigin(l, HeatData::kAux0, 0x2A13, cx, cy));
    assert(hv::hit(l, cx + 0.5f, cy + 0.5f, col, phys) && col == 2 && phys == 0x2A13);
    const hv::Layout td = hv::makeLayout({HeatData::kMain}, false);
    assert(hv::hit(td, 0.5f, 0.5f, col, phys) && phys == 0x0000);

    // Transform: fit, zoom about a point, clamp.
    hv::Transform t = hv::fit(l, 900.0f, 300.0f);
    assert(t.scale > 0.0f && t.toScreenX(l.width) <= 900.5f && t.toScreenY(256.0f) <= 300.5f);
    const float sx = 400.0f, sy = 120.0f;
    const float before = t.toCanvasX(sx), beforeY = t.toCanvasY(sy);
    hv::zoomAt(t, l, 900.0f, 300.0f, sx, sy, 8.0f);
    assert(std::fabs(t.toCanvasX(sx) - before) < 0.01f && std::fabs(t.toCanvasY(sy) - beforeY) < 0.01f);
    hv::zoomAt(t, l, 900.0f, 300.0f, sx, sy, 1e-6f);   // never below the fit
    assert(std::fabs(t.scale - hv::fit(l, 900.0f, 300.0f).scale) < 1e-4f);
    hv::centreOn(t, l, 900.0f, 300.0f, cx, cy, 30.0f);
    assert(t.scale == 30.0f && std::fabs(t.toScreenX(cx) - 450.0f) < 0.5f);
    std::printf("  layout, hit test, zoom OK\n");
}

void options()
{
    // The window's choices survive a session as one settings value.
    hv::Options o;
    o.style.cumulative = true;
    o.style.fadeFrames = 333;
    o.style.background = hv::Background::Value;
    o.style.trail = false;
    o.style.show[HeatData::Dma] = false;
    o.showRom = false;
    o.auxChoice = 5;
    o.bottomUp = false;
    o.fill = false;
    o.loupe = false;
    o.style.palette = hv::Palette::Ft;
    o.minimap = false;
    o.glow = false;
    const hv::Options back = hv::parseOptions(hv::optionsText(o));
    assert(hv::optionsText(back) == hv::optionsText(o));
    assert(back.style.cumulative && back.style.fadeFrames == 333 && !back.style.trail);
    assert(back.style.background == hv::Background::Value && !back.style.show[HeatData::Dma]);
    assert(back.style.show[HeatData::Read] && !back.showRom && back.showMain && back.auxChoice == 5);
    assert(!back.bottomUp && !back.fill && !back.loupe && back.rails);
    assert(back.style.palette == hv::Palette::Ft && !back.minimap && !back.glow && back.labels);
    // A string saved before the palette, minimap, labels and glow existed
    // (2026-11-27) still loads, and the new choices take their defaults.
    const hv::Options old = hv::parseOptions(
        "mode=recent fade=40 bg=bits trail=1 show=1101 rom=1 main=1 aux=0 auxbank=-1 "
        "bottomup=1 fill=1 regions=1 rails=1 loupe=1 inspector=0");
    assert(old.style.fadeFrames == 40 && !old.showAux && !old.inspector && !old.style.show[HeatData::Exec]);
    assert(old.style.palette == hv::Palette::Pom2 && old.minimap && old.labels && old.glow);
    // The loupe and the inspector are off by default (owner, 2026-11-28);
    // a string that names them still turns them on.
    assert(!hv::Options{}.loupe && !hv::Options{}.inspector);
    assert(old.loupe);
    // Empty, unknown or out-of-range words keep the defaults.
    const hv::Options d = hv::parseOptions("bogus fade=99999 auxbank=x future=1");
    assert(d.style.fadeFrames == 1500 && d.auxChoice == -1 && d.bottomUp && !d.style.cumulative);
    assert(hv::optionsText(hv::parseOptions("")) == hv::optionsText(hv::Options{}));
    std::printf("  options round-trip OK\n");
}

void hotSpots()
{
    Memory mem;
    M6502 cpu(&mem);
    MemoryHeatmap heat(mem, cpu);
    mem.setHeatSink(&heat);
    for (int i = 0; i < 5; ++i) mem.memWrite(0x0800, 1);
    for (int i = 0; i < 9; ++i) mem.memWrite(0x0900, 1);
    mem.memWrite(0x0A00, 1);
    const auto top = hv::hottest(heat, HeatData::kMain, HeatData::Write, 2);
    assert(top.size() == 2 && top[0].phys == 0x0900 && top[0].count == 9 && top[1].phys == 0x0800);
    mem.setHeatSink(nullptr);
    std::printf("  hottest bytes OK\n");
}

// ── 7. French Touch's monitoring marks ─────────────────────────────────────

// $0300: time a 10-turn DEX loop between $C067 and $C066, then a 3-NOP
// "handler" between $C069 and $C068, then READ $C066, then park.
//   0300 8D 67 C0  STA $C067     start the section
//   0303 A2 0A     LDX #10       2
//   0305 CA        DEX           2 x 10
//   0306 D0 FD     BNE $0305     3 x 9 + 2
//   0308 8D 66 C0  STA $C066     stop: 4 + 2 + 49 = 55 cycles after the start
//   030B 8D 69 C0  STA $C069     start the IRQ span
//   030E EA EA EA  NOP x 3       6
//   0311 8D 68 C0  STA $C068     stop: 4 + 6 = 10
//   0314 AD 66 C0  LDA $C066     a READ: the paddle, no mark
//   0317 4C 17 03  JMP $0317
const uint8_t kMonitorProgram[] = {
    0x8D, 0x67, 0xC0, 0xA2, 0x0A, 0xCA, 0xD0, 0xFD, 0x8D, 0x66, 0xC0, 0x8D,
    0x69, 0xC0, 0xEA, 0xEA, 0xEA, 0x8D, 0x68, 0xC0, 0xAD, 0x66, 0xC0, 0x4C,
    0x17, 0x03,
};

void monitor()
{
    using pom2::CycleMonitor;
    Memory mem;
    mem.setIIEMode(true);
    M6502 cpu(&mem);
    for (unsigned i = 0; i < sizeof kMonitorProgram; ++i)
        mem.memWrite(static_cast<uint16_t>(0x0300 + i), kMonitorProgram[i]);
    const uint8_t paddleBefore = static_cast<uint8_t>(mem.memRead(0xC066) & 0x80);
    MemoryHeatmap heat(mem, cpu);
    mem.setHeatSink(&heat);
    cpu.setProgramCounter(0x0300);
    for (int guard = 0; guard < 1000 && cpu.getProgramCounter() != 0x0317; ++guard) {
        heat.noteHeatExec(cpu.getProgramCounter(), mem.debugBank(cpu.getProgramCounter()));
        cpu.step();
    }
    assert(cpu.getProgramCounter() == 0x0317);
    const CycleMonitor& m = heat.cycleMonitor();
    if (m.section().last != 55 || m.irq().last != 10) {
        std::printf("FAIL section %llu (want 55), irq %llu (want 10)\n",
                    static_cast<unsigned long long>(m.section().last),
                    static_cast<unsigned long long>(m.irq().last));
        assert(false);
    }
    assert(m.section().lastVideo == 55 && m.irq().lastVideo == 10 && "no accelerator: video = CPU");
    assert(m.marks() == 4 && m.section().count == 1 && m.irq().count == 1 && "the READ of $C066 is no mark");
    assert(!m.sectionOpen() && !m.irqOpen() && m.orphanStops() == 0);
    assert(m.irqInLastSection() == 0 && "the IRQ span came after the section");
    // The marks change nothing on the machine: the paddle reads as before,
    // and the write is on the map like any other (the I/O plane).
    assert(static_cast<uint8_t>(mem.memRead(0xC066) & 0x80) == paddleBefore);
    assert(stampOf(heat, HeatData::kRom, HeatData::Write, 0xC067) != 0);
    // A frozen copy keeps the figures; Clear forgets them.
    const HeatData frozen = heat.freeze();
    heat.clear();
    assert(frozen.cycleMonitor().section().last == 55 && heat.cycleMonitor().marks() == 0);
    mem.setHeatSink(nullptr);
    // Detached, the marks are not seen.
    mem.memWrite(0xC067, 0);
    assert(heat.cycleMonitor().marks() == 0);
    std::printf("  $C067/$C066 and $C069/$C068 time a program to the cycle; reads ignored OK\n");

    // The figures, fed directly: min / max / average, an IRQ inside the
    // section, a stop with no start.
    CycleMonitor c;
    c.mark(CycleMonitor::kSectionStart, 1000, 1000);
    c.mark(CycleMonitor::kIrqStart, 1100, 1100);
    c.mark(CycleMonitor::kIrqStop, 1150, 1150);
    c.mark(CycleMonitor::kSectionStop, 1300, 1300);
    c.mark(CycleMonitor::kSectionStart, 2000, 2000);
    c.mark(CycleMonitor::kSectionStop, 2100, 2100);
    assert(c.section().count == 2 && c.section().min == 100 && c.section().max == 300);
    assert(std::fabs(c.section().average() - 200.0) < 1e-9 && c.section().last == 100);
    c.mark(CycleMonitor::kSectionStart, 3000, 3000);
    c.mark(CycleMonitor::kIrqStart, 3010, 3010);
    c.mark(CycleMonitor::kIrqStop, 3040, 3040);
    c.mark(CycleMonitor::kSectionStop, 3500, 3500);
    assert(c.irqInLastSection() == 30 && c.irq().count == 2 && c.irq().max == 50);
    c.mark(CycleMonitor::kIrqStop, 4000, 4000);
    assert(c.orphanStops() == 1 && c.irq().count == 2 && "a stop with no start is not a span");
    assert(c.sectionHistory().size == 3 && c.sectionHistory().at(0) == 300 && c.sectionHistory().at(2) == 500);
    assert(!CycleMonitor::isMark(0xC065) && CycleMonitor::isMark(0xC066) &&
           CycleMonitor::isMark(0xC069) && !CycleMonitor::isMark(0xC06A));

    // FT's bars: green within a frame, orange to 4 frames, red beyond; the
    // frame is the machine's (PAL here), the bar clamped at 255 of 256.
    const int pal = 20280;
    CycleMonitor::Bar b = CycleMonitor::sectionBar(pal / 2, pal);
    assert(b.frames == 1 && b.g == 0xDD && b.r == 0 && std::fabs(b.fill - 0.5f) < 1e-3f);
    b = CycleMonitor::sectionBar(3u * pal, pal);
    assert(b.frames == 4 && b.r == 0xFF && b.g == 0x77 && std::fabs(b.fill - 0.75f) < 1e-3f);
    b = CycleMonitor::sectionBar(6u * pal, pal);
    assert(b.frames == 8 && b.r == 0xFF && b.g == 0 && std::fabs(b.fill - 0.75f) < 1e-3f);
    assert(CycleMonitor::sectionBar(100u * pal, pal).fill == 255.0f / 256.0f);
    b = CycleMonitor::irqBar(pal / 4, pal);
    assert(b.b == 0xFF && b.g == 0x70 && std::fabs(b.fill - 0.25f) < 1e-3f);
    assert(std::fabs(CycleMonitor::lines(650) - 10.0) < 1e-9);
    std::printf("  monitor figures and FT's bars OK\n");
}

// ── 8. Max-pooling ─────────────────────────────────────────────────────────

void pooling()
{
    std::vector<hv::HeatCell> src(4u * 256u);
    src[2u * 256u + 137u].k[HeatData::Write] = 255;   // one isolated write
    src[2u * 256u + 138u].k[HeatData::Read] = 90;     // a read beside it
    for (auto& cl : src) cl.bg = 40;
    src[0].bg = 0;
    std::vector<hv::HeatCell> dst;
    for (int outW = 1; outW <= 256; ++outW) {
        for (int outH : {1, 2, 3, 4}) {
            hv::maxPool(src, 4, outW, outH, dst);
            int hot = 0;
            for (const auto& cl : dst) hot += cl.k[HeatData::Write] == 255;
            if (hot != 1) {
                std::printf("FAIL pool %dx%d: the write is in %d pixels\n", outW, outH, hot);
                assert(false);
            }
        }
    }
    // Per kind: at 128 px a pixel holds bytes 136-137 or 138-139; at 64 px,
    // 136-139 — the write AND the read survive in one pixel.
    hv::maxPool(src, 4, 64, 4, dst);
    const hv::HeatCell& px = dst[2u * 64u + 34u];
    assert(px.k[HeatData::Write] == 255 && px.k[HeatData::Read] == 90);
    // The background is box-filtered (texture, not heat).
    hv::maxPool(src, 4, 128, 2, dst);
    assert(dst[0].bg == (0 + 40 + 40 + 40) / 4 && dst[1].bg == 40);
    // ...by the area each byte covers: a $00 / $FF fill (POM2's power-on
    // RAM) pooled to 230 px is one even grey, not stripes.
    std::vector<hv::HeatCell> fill(256u);
    for (std::size_t x = 0; x < fill.size(); ++x) fill[x].bg = (x & 1) ? 60 : 0;
    hv::maxPool(fill, 1, 230, 1, dst);
    int lo = 255, hi = 0;
    for (const auto& cl : dst) { lo = std::min<int>(lo, cl.bg); hi = std::max<int>(hi, cl.bg); }
    assert(hi - lo <= 7 && lo >= 25 && hi <= 36);
    // ...and at 1-3 px a byte, drawn native, the same fill low-passed:
    // one grey, ends included; the heat untouched.
    fill[100].k[HeatData::Write] = 255;
    hv::smoothBackground(fill, 1);
    for (const auto& cl : fill) assert(cl.bg == 30);
    assert(fill[100].k[HeatData::Write] == 255 && fill[101].k[HeatData::Write] == 0);
    std::printf("  max-pooling keeps an isolated access at every size, per kind OK\n");
}

// ── 9. Where a byte is on the screen ───────────────────────────────────────

void screenSpots()
{
    for (int page = 1; page <= 2; ++page) {
        int holes = 0;
        for (uint32_t a = 0; a < 0x400; ++a) {
            const auto phys = static_cast<uint16_t>((page == 1 ? 0x0400 : 0x0800) + a);
            holes += hv::screenSpot(HeatData::kMain, phys).hole;
        }
        assert(holes == 64);
        for (int row = 0; row < 24; ++row)
            for (int col = 0; col < 40; ++col) {
                const auto phys = static_cast<uint16_t>((page == 1 ? 0x0400 : 0x0800) +
                                                        Memory::textRowOffset(row) + col);
                const hv::ScreenSpot sp = hv::screenSpot(HeatData::kAux0, phys);
                assert(sp.kind == hv::ScreenSpot::Text && sp.page == page && !sp.hole && sp.aux);
                assert(sp.row == row && sp.col == col);
            }
        holes = 0;
        for (uint32_t a = 0; a < 0x2000; ++a) {
            const auto phys = static_cast<uint16_t>((page == 1 ? 0x2000 : 0x4000) + a);
            holes += hv::screenSpot(HeatData::kMain, phys).hole;
        }
        assert(holes == 512);
        for (int y = 0; y < 192; ++y)
            for (int col = 0; col < 40; ++col) {
                const auto phys = static_cast<uint16_t>((page == 1 ? 0x2000 : 0x4000) +
                                                        Memory::hiResLineOffset(y) + col);
                const hv::ScreenSpot sp = hv::screenSpot(HeatData::kMain, phys);
                assert(sp.kind == hv::ScreenSpot::Hires && sp.page == page && !sp.hole && !sp.aux);
                if (sp.row != y || sp.col != col) {
                    std::printf("FAIL $%04X -> line %d byte %d, want %d %d\n", phys, sp.row, sp.col, y, col);
                    assert(false);
                }
            }
    }
    assert(hv::screenSpot(HeatData::kMain, 0x0C00).kind == hv::ScreenSpot::None);
    assert(hv::screenSpot(HeatData::kRom, 0x2000).kind == hv::ScreenSpot::None);
    const std::string d = hv::describeSpot(hv::screenSpot(HeatData::kMain, 0x2000 + 0x0400 * 5 + 0x80 * 4 + 12));
    assert(d.find("line 37") != std::string::npos && d.find("byte 12") != std::string::npos &&
           d.find("dots 84-90") != std::string::npos && "y = 4*8 + 5");
    std::printf("  screen rows / lines / columns from an address, holes included OK\n");
}

// ── 10. Ages under an accelerator ──────────────────────────────────────────
// The fade and every "N frames ago" count VIDEO frames (Style::frameCycles is
// one video frame, as the debugger's interrupt-load strip counts them,
// Debugger::frameOfRetired). Under an accelerator the 6502 burns more cycles
// per frame — the //c+'s built-in Zip runs four — so a stamp taken off the
// CPU counter aged four frames a frame, and the fade ran out in a quarter of
// the frames the View popup says (bug hunt 2026-11-29).
void acceleratedAges()
{
    Memory mem;
    M6502 cpu(&mem);
    MemoryHeatmap heat(mem, cpu);
    mem.setVideoClockRatio(0.25);   // x4, as EmulationController_Clock sets it
    const uint32_t before = heat.now();
    constexpr int kFrame = 17030;   // one NTSC video frame
    for (int i = 0; i < 4; ++i) mem.advanceCycles(kFrame);   // four CPU frames' worth
    const uint32_t aged = heat.now() - before;
    const uint32_t oneFrame = kFrame >> HeatData::kStampShift;
    if (aged > oneFrame + 1) {
        std::printf("FAIL one video frame at x4 aged %u stamps (one frame = %u)\n", aged, oneFrame);
        assert(false);
    }
    assert(aged + 1 >= oneFrame);
    std::printf("  ages and fade in video frames under an accelerator OK\n");
}

// ── 11. The magnified grids in the ROM column's empty box ──────────────────
// At the overview the I/O page, the zero page and the stack are one row of
// pixels each; the map draws them 16 x 16 in the box the ROM column leaves
// empty below $C000. ONE arrangement: stacked, I/O, zero page, stack, each
// exactly the column's width (the tick gutter inside it), never past its
// right edge or the box's bottom; cells whole pixels, never taller than
// wide; short of height the stack goes first, then the zero page; every
// cell hit-testing back to its own byte.
void checkGrids(const std::vector<hv::MagGrid>& g, float x0, float y0, float x1, float y1, float fs,
                const char* what)
{
    const hv::MagMetrics m = hv::magMetrics(fs);
    for (std::size_t i = 0; i < g.size(); ++i) {
        const hv::MagGrid& a = g[i];
        if (a.kind != static_cast<hv::MagGrid::Kind>(i) || a.x0 < x0 - 0.001f || a.y0 < y0 - 0.001f ||
            std::fabs(a.x1 - x1) > 0.001f || a.y1 > y1 + 0.001f ||
            std::fabs(a.cellX + 16.0f * a.cellW - x1) > 0.001f) {
            std::printf("FAIL %s: grid %zu kind %d [%g,%g]-[%g,%g], cells to %g, box [%g,%g]-[%g,%g]\n", what, i,
                        a.kind, a.x0, a.y0, a.x1, a.y1, a.cellX + 16.0f * a.cellW, x0, y0, x1, y1);
            assert(false);
        }
        assert(a.cellX - a.x0 >= m.tickW - 0.001f && "the $x0 gutter is inside the width, on the left");
        assert(a.cellW >= static_cast<float>(m.minCell) && a.cellW == std::floor(a.cellW));
        assert(a.cellH >= static_cast<float>(m.minCell) && a.cellH == std::floor(a.cellH) && a.cellH <= a.cellW);
        assert(a.cellH == g[0].cellH && a.cellW == g[0].cellW && "one share for every grid");
        assert(a.cellY >= a.y0 + m.caption + (a.topTicks ? m.tickH : 0.0f) - 0.001f);
        assert(std::fabs(a.cellY + 16.0f * a.cellH - a.y1) < 0.001f);
        if (i > 0) assert(a.y0 >= g[i - 1].y1 && "stacked, apart, in order");
        // Every cell, at its centre and just inside its corners, is its byte.
        for (int k = 0; k < 256; ++k) {
            float ax = 0, ay = 0, bx = 0, by = 0;
            hv::magCellRect(a, k, ax, ay, bx, by);
            assert(bx <= x1 + 0.001f && by <= y1 + 0.001f);
            const float pts[][2] = {{(ax + bx) * 0.5f, (ay + by) * 0.5f}, {ax + 0.01f, ay + 0.01f},
                                    {bx - 0.01f, by - 0.01f}};
            for (const auto& p : pts) {
                std::size_t which = 99;
                int index = -1;
                if (!hv::magGridHit(g, p[0], p[1], which, index) || which != i || index != k) {
                    std::printf("FAIL %s: grid %zu cell %d hit back as %zu / %d\n", what, i, k, which, index);
                    assert(false);
                }
            }
        }
        // The caption and the gutter are not cells.
        std::size_t which = 0;
        int index = 0;
        assert(!hv::magGridHit(g, a.cellX + 1.0f, a.y0 + 1.0f, which, index));
        assert(!hv::magGridHit(g, a.x0 + 1.0f, a.cellY + 1.0f, which, index));
    }
}

void magnifiedGrids()
{
    // The two boxes the owner measured: the quarter-window layout's ROM box
    // (185 x 150 pt) holds the I/O page alone; the overview of a 1500 x 860
    // window with the inspector (330 x 510) holds all three.
    const auto quarter = hv::layoutMagGrids(0, 0, 185, 150, 13);
    assert(quarter.size() == 1 && quarter[0].kind == hv::MagGrid::Io);
    const auto big = hv::layoutMagGrids(0, 0, 330, 510, 13);
    assert(big.size() == 3);
    checkGrids(quarter, 0, 0, 185, 150, 13, "185x150");
    checkGrids(big, 0, 0, 330, 510, 13, "330x510");
    // Every box from 120 to 600 wide, 80 to 900 tall, at 100 % and 150 %:
    // inside, flush right, in order, apart; a taller box never shows fewer.
    for (const float fs : {13.0f, 19.5f}) {
        for (float w = 120.0f; w <= 600.0f; w += 15.0f) {
            std::size_t last = 0;
            for (float h = 80.0f; h <= 900.0f; h += 10.0f) {
                const float x0 = 1000.5f, y0 = 40.25f;   // not on whole pixels
                const auto g = hv::layoutMagGrids(x0, y0, x0 + w, y0 + h, fs);
                char what[64];
                std::snprintf(what, sizeof what, "%gx%g at %g px", w, h, fs);
                checkGrids(g, x0, y0, x0 + w, y0 + h, fs, what);
                if (g.size() < last) {
                    std::printf("FAIL %s: %zu grids, %zu in a shorter box\n", what, g.size(), last);
                    assert(false);
                }
                last = g.size();
            }
            // Tall enough, every column that holds a cell holds the three.
            const hv::MagMetrics m = hv::magMetrics(fs);
            if (std::floor((w - m.tickW) / 16.0f) >= static_cast<float>(m.minCell)) assert(last == 3);
        }
    }
    // Short of height: the top ticks go before a grid does.
    const hv::MagMetrics m = hv::magMetrics(13);
    const float tight = 3.0f * (m.caption + 16.0f * 5.0f) + 2.0f * m.gap;   // three, 5 px, no top ticks
    const auto noTicks = hv::layoutMagGrids(0, 0, 330, tight, 13);
    assert(noTicks.size() == 3 && !noTicks[0].topTicks && noTicks[0].cellH == 5.0f);
    assert(hv::layoutMagGrids(0, 0, 330, tight + 3.0f * m.tickH + 1.0f, 13)[0].topTicks);
    // Too narrow, or told to draw only the I/O page.
    assert(hv::layoutMagGrids(0, 0, 90, 900, 13).empty());
    const auto one = hv::layoutMagGrids(0, 0, 330, 510, 13, 1);
    assert(one.size() == 1 && one[0].kind == hv::MagGrid::Io && one[0].cellH >= big[0].cellH);
    // The cells answer at the CPU address the window selects.
    hv::MagGrid io, zp, stack;
    io.kind = hv::MagGrid::Io;
    zp.kind = hv::MagGrid::ZeroPage;
    stack.kind = hv::MagGrid::Stack;
    assert(io.address(0x66) == 0xC066 && zp.address(0x10) == 0x0010 && stack.address(0xFF) == 0x01FF);
    // The grids' cells: a never-touched byte on a base lighter than the
    // canvas, an access lifted, 0 kept at 0 and the order of levels kept.
    hv::Style style;
    hv::HeatCell none;
    const uint32_t base = hv::compose(hv::liftForGrid(none), style);
    assert((base & 0xFF) >= 30 && ((base >> 16) & 0xFF) >= 40 && "a visible base, not the canvas");
    for (int l = 0; l < 256; ++l) {
        hv::HeatCell c, d;
        c.k[HeatData::Write] = static_cast<uint8_t>(l);
        d.k[HeatData::Write] = static_cast<uint8_t>(std::min(255, l + 1));
        const hv::HeatCell lc = hv::liftForGrid(c), ld = hv::liftForGrid(d);
        assert((l == 0) == (lc.k[HeatData::Write] == 0));
        assert(l == 0 || lc.k[HeatData::Write] >= 96);
        assert(lc.k[HeatData::Write] <= ld.k[HeatData::Write]);
        assert(lc.k[HeatData::Read] == 0 && "a hidden or untouched kind stays dark");
    }
    assert(hv::liftForGrid(hv::HeatCell{{{255, 0, 0, 0}}, 60}).k[0] == 255);
    std::printf("  magnified I/O / zero page / stack grids: stacked, flush, in the box, hit test OK\n");
}

/// Every cell of `world` through `t`: its screen rectangle hit-tests back to
/// it on the screen grids, and its centre taken back to map units hits it
/// on the map grids. Returns how many cell centres fall inside the w x h view.
int checkThrough(const std::vector<hv::MagGrid>& world, const hv::Transform& t, float ox, float oy, float w,
                 float h, const char* what)
{
    std::vector<hv::MagGrid> screen;
    for (const hv::MagGrid& g : world) screen.push_back(hv::magGridToScreen(g, t, ox, oy));
    int inView = 0;
    for (std::size_t i = 0; i < screen.size(); ++i)
        for (int k = 0; k < 256; ++k) {
            float ax = 0, ay = 0, bx = 0, by = 0;
            hv::magCellRect(screen[i], k, ax, ay, bx, by);
            const float sx = (ax + bx) * 0.5f, sy = (ay + by) * 0.5f;
            std::size_t which = 99;
            int index = -1;
            const bool onScreen = hv::magGridHit(screen, sx, sy, which, index) && which == i && index == k;
            const bool onMap = hv::magGridHit(world, t.toCanvasX(sx - ox), t.toCanvasY(sy - oy), which, index) &&
                               which == i && index == k;
            if (!onScreen || !onMap) {
                std::printf("FAIL %s: grid %zu cell %d (screen %d, map %d)\n", what, i, k, onScreen, onMap);
                assert(false);
            }
            if (sx >= ox && sx < ox + w && sy >= oy && sy < oy + h) ++inView;
        }
    return inView;
}

// The grids are part of the map: laid out once in map units, in the ROM
// column's empty box, and drawn through the view's transform — they zoom,
// pan and clip with it.
void gridsOnTheMap()
{
    const hv::Layout l = hv::makeLayout({HeatData::kMain, HeatData::auxPlane(0), HeatData::kRom}, true);
    const float ox = 61.0f, oy = 97.0f, w = 1068.0f, h = 680.0f, fs = 14.0f;
    const hv::Transform fit = hv::fit(l, w, h, true);
    const auto world = hv::layoutMagGridsOnMap(l, fit, ox, oy, fs);
    assert(world.size() == 3 && "a 1500 x 860 window with the inspector holds all three");
    // In the ROM column, inside rows $00-$BF, clear of the ROM's own rows.
    float rx = 0, ry = 0;
    assert(hv::cellOrigin(l, HeatData::kRom, 0x0000, rx, ry));
    const float boxTop = std::min(hv::rowY(l, 0), hv::rowY(l, 0xBF)), boxBottom = boxTop + 0xC0;
    for (const hv::MagGrid& g : world) {
        assert(g.x0 >= rx - 0.01f && g.x1 <= rx + hv::Layout::kPlane + 0.01f);
        assert(g.y0 >= boxTop - 0.01f && g.y1 <= boxBottom + 0.01f);
        int col = -1;
        uint16_t phys = 0;
        assert(!hv::hit(l, (g.cellX + g.x1) * 0.5f, (g.cellY + g.y1) * 0.5f, col, phys) &&
               "no byte of the map under a grid");
    }
    // At the fit they are where layoutMagGrids put them on screen: whole
    // pixel cells, never taller than wide, ending on the column's right edge.
    const hv::MagGrid s0 = hv::magGridToScreen(world[0], fit, ox, oy);
    assert(std::fabs(s0.cellW - std::round(s0.cellW)) < 0.01f && std::fabs(s0.cellH - std::round(s0.cellH)) < 0.01f);
    assert(s0.cellH <= s0.cellW + 0.01f && s0.cellH >= static_cast<float>(hv::magMetrics(fs).minCell));
    for (const hv::MagGrid& g : world)
        assert(std::fabs(g.x1 - (rx + hv::Layout::kPlane)) < 0.01f &&
               std::fabs(g.cellX + 16.0f * g.cellW - (rx + hv::Layout::kPlane)) < 0.01f);
    // The layout does not depend on the zoom: the same fit, the same grids.
    const auto again = hv::layoutMagGridsOnMap(l, fit, ox, oy, fs);
    assert(again.size() == world.size() && again[1].cellX == world[1].cellX && again[2].cellH == world[2].cellH);

    // At the fit, every cell is on screen and its own byte.
    assert(checkThrough(world, fit, ox, oy, w, h, "fit") == 3 * 256);
    // Zoomed x4 on the I/O grid: its cells four times as wide, still each
    // its own byte, the grid's centre where the zoom held it.
    hv::Transform z = fit;
    const float gx = (world[0].cellX + 8.0f * world[0].cellW), gy = (world[0].cellY + 8.0f * world[0].cellH);
    hv::zoomAt(z, l, w, h, fit.toScreenX(gx), fit.toScreenY(gy), 4.0f);
    const hv::MagGrid sz = hv::magGridToScreen(world[0], z, ox, oy);
    assert(std::fabs(sz.cellW - 4.0f * s0.cellW) < 0.05f && sz.cellH >= s0.cellH - 0.01f);
    assert(std::fabs(ox + z.toScreenX(gx) - (ox + fit.toScreenX(gx))) < 0.5f);
    const int zoomed = checkThrough(world, z, ox, oy, w, h, "zoomed x4");
    assert(zoomed > 0 && zoomed < 3 * 256);
    // Panned so the I/O grid's centre is on the view's left edge: half of it
    // out of the view (clipped), the other half still its own bytes.
    hv::Transform p = z;
    p.panX = gx;
    const int half = checkThrough(world, p, ox, oy, w, h, "panned half out");
    int ioIn = 0;
    const hv::MagGrid sp = hv::magGridToScreen(world[0], p, ox, oy);
    for (int k = 0; k < 256; ++k) {
        float ax = 0, ay = 0, bx = 0, by = 0;
        hv::magCellRect(sp, k, ax, ay, bx, by);
        if ((ax + bx) * 0.5f >= ox) ++ioIn;
    }
    assert(ioIn == 128 && "the right half of the I/O grid, columns 8-F");
    assert(half > 0);
    // A view too small for a readable cell lays out nothing; no ROM column,
    // nothing.
    assert(hv::layoutMagGridsOnMap(l, hv::fit(l, 200, 120, true), 0, 0, fs).empty());
    const hv::Layout noRom = hv::makeLayout({HeatData::kMain}, true);
    assert(hv::layoutMagGridsOnMap(noRom, hv::fit(noRom, w, h, true), 0, 0, fs).empty());
    // The grids' own 16 x 16 pool (the minimap): an access survives.
    std::vector<hv::HeatCell> cells(256), pooled;
    cells[0x9F].k[HeatData::Write] = 200;
    hv::maxPool(cells, 16, 5, 3, pooled, true, 16);
    assert(pooled.size() == 15);
    int lit = 0;
    for (const hv::HeatCell& c : pooled) lit += c.k[HeatData::Write] == 200;
    assert(lit == 1);
    std::printf("  the grids on the map: laid out in map units, through fit / zoom / pan OK\n");
}

// ── 12. The toolbar wraps ──────────────────────────────────────────────────
// One row when wide; in a side column, groups move to the next row whole,
// the Go to field shrinks first, a group wider than a row splits; nothing
// ever leaves the row; Go to and Fit stay at the right edge.
std::vector<hv::ToolItem> toolbarItems(float k)   // the window's, at k x the 13 px UI
{
    std::vector<hv::ToolItem> v;
    auto add = [&](float w, float gap, int group, float minW = 0.0f, bool right = false) {
        v.push_back({w * k, gap, group, minW * k, right});
    };
    add(153, 0, 0);                                                       // Recent | Cumulative
    add(63, 14, 1); add(58, 4, 1); add(58, 4, 1); add(59, 4, 1);          // the kind chips
    add(59, 12, 6); add(53, 4, 6); add(56, 4, 6);                         // MAIN AUX ROM
    add(45, 10, 6); add(43, 4, 6); add(60, 4, 6);                         // | I/O ZP Stack
    add(130, 12, 2);                                                      // fade
    add(32, 12, 3); add(32, 4, 3); add(32, 4, 3); add(70, 4, 3);          // Clear Freeze PNG View
    add(190, 12, 4, 110, true); add(32, 4, 4, 0, true); add(32, 4, 4, 0, true);   // Go to < >
    add(32, 4, 5, 0, true);                                               // Fit
    return v;
}

int checkToolbar(const std::vector<hv::ToolItem>& items, float avail, const char* what)
{
    int rows = 0;
    const auto p = hv::wrapToolbar(items, avail, rows);
    assert(p.size() == items.size());
    for (std::size_t i = 0; i < p.size(); ++i) {
        if (p[i].x < -0.001f || p[i].x + p[i].width > avail + 0.001f || p[i].row < 0 || p[i].row >= rows) {
            std::printf("FAIL %s: item %zu row %d at %g + %g in %g\n", what, i, p[i].row, p[i].x, p[i].width, avail);
            assert(false);
        }
        assert(p[i].width <= items[i].width + 0.001f);
        assert(p[i].width >= (items[i].minWidth > 0.0f ? std::min(items[i].minWidth, items[i].width) : items[i].width) - 0.001f);
        if (i > 0) {
            assert(p[i].row >= p[i - 1].row && "in order");
            if (p[i].row == p[i - 1].row) assert(p[i].x >= p[i - 1].x + p[i - 1].width + items[i].gap - 0.001f);
        }
    }
    // A group stays on one row unless it is wider than a whole row.
    for (std::size_t i = 1; i < p.size(); ++i) {
        if (items[i].group != items[i - 1].group || p[i].row == p[i - 1].row) continue;
        float gw = 0.0f, gmin = 0.0f;
        for (std::size_t j = 0; j < items.size(); ++j)
            if (items[j].group == items[i].group) {
                gw += items[j].width + items[j].gap;
                gmin += (items[j].minWidth > 0.0f ? items[j].minWidth : items[j].width) + items[j].gap;
            }
        if (gmin <= avail) {
            std::printf("FAIL %s: group %d split though %g fits in %g\n", what, items[i].group, gmin, avail);
            assert(false);
        }
        (void)gw;
    }
    return rows;
}

void toolbarRows()
{
    const auto items = toolbarItems(1.0f);
    int rows = 0;
    // Wide: one row, exactly as before — Go to, Back, Forward and Fit at the
    // right edge, the field at its full width.
    auto wide = hv::wrapToolbar(items, 1484.0f, rows);
    assert(rows == 1 && checkToolbar(items, 1484.0f, "1500 wide") == 1);
    assert(std::fabs(wide.back().x + wide.back().width - 1484.0f) < 0.01f && wide[16].width == 190.0f);
    assert(wide[15].x + wide[15].width < wide[16].x && "the actions stay left, Go to goes right");
    // The side column (490 pt, 474 inside): three rows, groups whole.
    const int r490 = checkToolbar(items, 474.0f, "490 wide");
    assert(r490 >= 2 && r490 <= 4);
    // From 360 pt up (to 2400 px, where even 150 % is one row), at 100 % and
    // 150 %: nothing leaves a row; a wider
    // toolbar never takes more rows.
    for (const float k : {1.0f, 1.5f}) {
        const auto v = toolbarItems(k);
        int last = 1000;
        for (float avail = 344.0f; avail <= 2400.0f; avail += 7.0f) {
            char what[48];
            std::snprintf(what, sizeof what, "%g wide at x%g", avail, k);
            const int r = checkToolbar(v, avail, what);
            if (r > last) {
                std::printf("FAIL %s: %d rows, %d when narrower\n", what, r, last);
                assert(false);
            }
            last = r;
        }
        assert(last == 1);
    }
    // The Go to field shrinks before its group wraps: a row with just the
    // room for the field at its minimum keeps it there, narrower.
    const float shrinkRoom = 153 + 14 + 250 + 12 + 342 + 12 + 130 + 12 + 178 + 12 + (110 + 4 + 32 + 4 + 32) + 4 + 32 + 1;
    const auto shrunk = hv::wrapToolbar(items, shrinkRoom, rows);
    assert(rows == 1 && shrunk[16].width < 190.0f && shrunk[16].width >= 110.0f);
    // At 150 % in 344 px the four chips are wider than a row: they split, and
    // still nothing leaves it.
    const auto big = toolbarItems(1.5f);
    const auto split = hv::wrapToolbar(big, 344.0f, rows);
    bool chipsSplit = false;
    for (std::size_t i = 2; i <= 4; ++i) chipsSplit = chipsSplit || split[i].row != split[1].row;
    assert(chipsSplit && rows >= 4);
    std::printf("  the toolbar wraps by groups, shrinks Go to first, never leaves its row OK\n");
}

// ── 13. What is shown fills the window ─────────────────────────────────────
// Six choices — MAIN, AUX, ROM & I/O, and the I/O page, zero page and stack
// magnified — in any combination; the pages under the ROM column, in a
// column of their own without it, over the whole canvas without any column.
void selections()
{
    // An options string saved before the pages existed loads them on.
    const hv::Options old = hv::parseOptions("mode=recent fade=25 rom=1 main=0 aux=1 auxbank=-1 fill=1");
    assert(old.showIo && old.showZp && old.showStack && !old.showMain && old.showAux && old.showRom);
    hv::Options zpOnly;
    zpOnly.showMain = zpOnly.showAux = zpOnly.showRom = zpOnly.showIo = zpOnly.showStack = false;
    const hv::Options back = hv::parseOptions(hv::optionsText(zpOnly));
    assert(back.showZp && !back.showIo && !back.showStack && !back.showMain && !back.showAux && !back.showRom);

    const float fs = 14.0f;
    const float views[][2] = {{1068, 680}, {414, 620}, {624, 220}};
    for (const auto& view : views) {
        const float w = view[0], h = view[1];
        for (int bits = 0; bits < 64; ++bits) {
            hv::Options o;
            o.showMain = bits & 1; o.showAux = bits & 2; o.showRom = bits & 4;
            o.showIo = bits & 8; o.showZp = bits & 16; o.showStack = bits & 32;
            const hv::Layout l = hv::layoutFor(o, true, HeatData::auxPlane(0), w, h);
            const std::vector<int> planes = hv::shownPlanes(o, true, HeatData::auxPlane(0));
            assert(l.columns.size() == planes.size());
            if (!bits) assert(planes.size() == 1 && planes[0] == HeatData::kMain && "nothing ticked shows MAIN");
            const unsigned pages = hv::shownPages(o);
            const hv::Transform t = hv::fit(l, w, h, true);
            const auto world = hv::layoutMagGridsOnMap(l, t, 0, 0, fs);
            char what[64];
            std::snprintf(what, sizeof what, "%gx%g choice %02X", w, h, bits);
            // Where the pages go.
            if (!pages) assert(world.empty() && l.pagesIn == hv::Layout::Pages::None);
            else if (o.showRom) assert(l.pagesIn == hv::Layout::Pages::RomColumn);
            else if (!l.columns.empty()) assert(l.pagesIn == hv::Layout::Pages::OwnColumn && l.pagesX > l.columns.back().x);
            else assert(l.pagesIn == hv::Layout::Pages::Canvas);
            std::vector<hv::MagGrid> screen;
            float bx0 = 1e9f, by0 = 1e9f, bx1 = -1e9f, by1 = -1e9f;
            for (const hv::MagGrid& g : world) {
                assert(pages & (1u << g.kind) && "only the pages ticked");
                const hv::MagGrid sg = hv::magGridToScreen(g, t, 0, 0);
                if (sg.x0 < -0.01f || sg.y0 < -0.01f || sg.x1 > w + 0.01f || sg.y1 > h + 0.01f) {
                    std::printf("FAIL %s: grid %d [%g,%g]-[%g,%g] leaves the canvas\n", what, g.kind, sg.x0, sg.y0,
                                sg.x1, sg.y1);
                    assert(false);
                }
                // Apart from the other grids and from every column's bytes.
                for (const hv::MagGrid& o2 : screen)
                    assert(sg.x1 <= o2.x0 || o2.x1 <= sg.x0 || sg.y1 <= o2.y0 || o2.y1 <= sg.y0);
                for (const auto& c : l.columns) {
                    const float cx0 = t.toScreenX(c.x), cx1 = t.toScreenX(c.x + hv::Layout::kPlane + hv::Layout::kRail);
                    const int r0 = hv::firstRow(c.plane);
                    const float ya = t.toScreenY(std::min(hv::rowY(l, r0), hv::rowY(l, 255)));
                    const float yb = ya + static_cast<float>(256 - r0) * t.scaleY;
                    assert(sg.x1 <= cx0 || cx1 <= sg.x0 || sg.y1 <= ya || yb <= sg.y0);
                }
                screen.push_back(sg);
                bx0 = std::min(bx0, sg.x0); by0 = std::min(by0, sg.y0);
                bx1 = std::max(bx1, sg.x1); by1 = std::max(by1, sg.y1);
            }
            if (l.pagesIn == hv::Layout::Pages::Canvas) {
                // Alone, the pages fill the window along its limiting side.
                assert(!world.empty());
                const float fill = std::max((bx1 - bx0) / w, (by1 - by0) / h);
                if (fill < 0.9f) {
                    std::printf("FAIL %s: the pages fill %.0f %% of the canvas\n", what, 100.0 * fill);
                    assert(false);
                }
                for (const hv::MagGrid& g : screen) assert(g.cellH <= g.cellW && g.cellW <= 2.0f * g.cellH + 0.01f);
            }
            if (!world.empty()) (void)checkThrough(world, t, 0, 0, w, h, what);
        }
    }
    // The zero page alone in a wide window: one grid, its cells large
    // enough for a value (two lines of the UI font).
    hv::Options only;
    only.showMain = only.showAux = only.showRom = only.showIo = only.showStack = false;
    const hv::Layout l = hv::layoutFor(only, true, HeatData::auxPlane(0), 1068, 680);
    const auto g = hv::layoutMagGridsOnMap(l, hv::fit(l, 1068, 680, true), 0, 0, fs);
    assert(g.size() == 1 && g[0].kind == hv::MagGrid::ZeroPage);
    const hv::MagGrid sg = hv::magGridToScreen(g[0], hv::fit(l, 1068, 680, true), 0, 0);
    assert(sg.cellH >= 2.0f * fs && sg.cellW >= 3.0f * fs);
    std::printf("  six choices: columns, a pages column, the pages alone filling the canvas OK\n");
}

// ── 14. Replays, and the aux-slot card's A15 flip ─────────────────────────

// The Premium SoftCard //e's aux-slot port as PremiumSoftCard.h answers it:
// A15 inverted on the 6502's aux accesses; nothing else needed here.
struct FlipPort final : Memory::AuxSlotPort {
    bool flip = false;
    void c07eWrite(uint8_t) override {}
    bool flipsA15() const override { return flip; }
    bool answersStatus(uint8_t&) const override { return false; }
    bool divertsAux() const override { return flip; }
};

void replayAndFlip()
{
    Memory mem;
    mem.setIIEMode(true);
    M6502 cpu(&mem);
    MemoryHeatmap heat(mem, cpu);
    mem.setHeatSink(&heat);
    mem.memWrite(0x1000, 1);
    const uint32_t before = stampOf(heat, HeatData::kMain, HeatData::Write, 0x1000);
    assert(before != 0);
    {
        // Step Back re-executing history: the bus is fed as when live, the
        // Debugger's hook is not — none of it is the program running.
        const pom2::HeatReplayMute mute;
        mem.memWrite(0x1001, 2);
        (void)mem.memRead(0x1002);
        mem.memWrite(0xC067, 0);                          // a monitoring mark
        heat.noteHeatExec(0x1003, mem.debugBank(0x1003));
        heat.noteHeatRetired(0xFF, 2, 0);
    }
    assert(stampOf(heat, HeatData::kMain, HeatData::Write, 0x1001) == 0 && "a replayed write is not recorded");
    assert(stampOf(heat, HeatData::kMain, HeatData::Read, 0x1002) == 0 && "nor a replayed read");
    assert(stampOf(heat, HeatData::kMain, HeatData::Exec, 0x1003) == 0 && "nor a replayed instruction");
    assert(stampOf(heat, HeatData::kRom, HeatData::Write, 0xC067) == 0);
    assert(heat.cycleMonitor().marks() == 0 && "a replayed mark does not reach the CycleMonitor");
    assert(stampOf(heat, HeatData::kMain, HeatData::Write, 0x1000) == before && "nothing cleared");
    mem.memWrite(0x1001, 2);
    assert(stampOf(heat, HeatData::kMain, HeatData::Write, 0x1001) != 0 && "the mute ends with the verb");
    mem.setHeatSink(nullptr);
    std::printf("  a Step Back replay is muted: no access, no mark, nothing cleared OK\n");

    // The Premium SoftCard's flip: an aux access lands on addr ^ $8000
    // (Memory.cpp iieMemWrite). The map files it there, not at addr.
    FlipPort port;
    Memory aux;
    aux.setIIEMode(true);
    M6502 cpu2(&aux);
    MemoryHeatmap heat2(aux, cpu2);
    aux.setAuxSlotPort(&port);
    port.flip = true;
    aux.refreshAuxSlotPort();
    aux.setHeatSink(&heat2);
    aux.memWrite(0xC005, 0);                    // RAMWRT: writes go to aux
    aux.memWrite(0xA000, 0x77);                 // → aux $2000
    assert(aux.auxPhysicalPeek(0, 0x2000) == 0x77);
    assert(stampOf(heat2, HeatData::kAux0, HeatData::Write, 0x2000) != 0 && "the cell the flip reaches");
    assert(stampOf(heat2, HeatData::kAux0, HeatData::Write, 0xA000) == 0);
    aux.memWrite(0x4000, 0x66);                 // → $C000: the aux LC's $D000 bank 1
    assert(aux.auxPhysicalPeek(0, 0xC000) == 0x66);
    assert(stampOf(heat2, HeatData::kAux0, HeatData::Write, 0xC000) != 0 && "above $BFFF: the aux LC");
    assert(stampOf(heat2, HeatData::kAux0, HeatData::Write, 0x4000) == 0);
    // The aux language card under ALTZP is flipped too (MemoryLanguageCard.cpp):
    // $D010 in bank 1 is the physical $C010, reached at $4010 — not the
    // language card's own cell, which the access never touches.
    aux.memWrite(0xC004, 0);                    // RAMWRT off: ALTZP alone decides
    aux.memWrite(0xC009, 0);                    // ALTZP
    (void)aux.memRead(0xC08B);
    (void)aux.memRead(0xC08B);                  // $D000 bank 1, RAM read + write
    aux.memWrite(0xD010, 0x55);
    assert(aux.auxPhysicalPeek(0, 0x4010) == 0x55);
    assert(stampOf(heat2, HeatData::kAux0, HeatData::Write, 0x4010) != 0 && "the aux LC under the flip");
    assert(stampOf(heat2, HeatData::kAux0, HeatData::Write, 0xC010) == 0);
    {
        const HeatData::Cell now = MemoryHeatmap::cellNow(aux, 0xD010, true);
        assert(now.plane == HeatData::kAux0 && now.phys == 0x4010 && "the rails and Go to agree");
    }
    // ALTZP under the flip: the CPU's zero page and stack are aux $8000-$81FF,
    // and the magnified grids are aimed there, not at aux $0000-$01FF.
    aux.memWrite(0x0150, 0x42);                 // a push's cell
    assert(aux.auxPhysicalPeek(0, 0x8150) == 0x42);
    assert(stampOf(heat2, HeatData::kAux0, HeatData::Write, 0x8150) != 0 && "the stack the CPU uses");
    assert(stampOf(heat2, HeatData::kAux0, HeatData::Write, 0x0150) == 0);
    {
        const HeatData::Cell zp = MemoryHeatmap::cellNow(aux, 0x0000);
        const HeatData::Cell stack = MemoryHeatmap::cellNow(aux, 0x0100);
        assert(zp.plane == HeatData::kAux0 && zp.phys == 0x8000 && stack.phys == 0x8100);
        std::vector<hv::MagGrid> grids(3);
        grids[0].kind = hv::MagGrid::Io;
        grids[1].kind = hv::MagGrid::ZeroPage;
        grids[2].kind = hv::MagGrid::Stack;
        hv::aimMagGrids(grids, zp.phys, stack.phys);
        assert(grids[0].address(0x66) == 0xC066 && "the I/O page does not move");
        assert(grids[1].address(0x10) == 0x8010 && grids[2].address(0xFF) == 0x81FF && "the cells the CPU reaches");
        hv::aimMagGrids(grids, 0x0000, 0x0100);
        assert(grids[1].address(0x10) == 0x0010 && grids[2].address(0xFF) == 0x01FF);
    }
    aux.memWrite(0xC008, 0);
    aux.setHeatSink(nullptr);
    aux.setAuxSlotPort(nullptr);
    std::printf("  the Premium SoftCard's A15 flip is filed at the physical cell OK\n");

    // A landed Step Back: the clock goes back one instruction, a few cycles
    // inside one 256-cycle stamp. What the undone instruction did is gone —
    // re-run, it counts once — and the interrupt load and the monitoring
    // marks start over with the map, even for an instruction that makes no
    // data access.
    {
        Memory m;
        m.setIIEMode(true);
        M6502 c(&m);
        MemoryHeatmap h(m, c);
        m.memWrite(0x0300, 0xEA);                   // NOP: the stepped instruction
        m.setHeatSink(&h);
        m.setCycleCounter(1000);
        h.noteHeatExec(0x0300, m.debugBank(0x0300));
        m.memWrite(0x1234, 1);                      // what it did
        m.memWrite(0xC067, 0);                      // a section start
        m.advanceCycles(4);                         // 1004 (running, not a restore)
        h.noteHeatRetired(0xFF, 4, 0);
        h.noteHeatInterrupt(0xFC, 7, 0);            // then an IRQ is taken
        m.advanceCycles(7);                         // 1011
        assert(countOf(h, HeatData::kMain, HeatData::Write, 0x1234) == 1);
        assert(countOf(h, HeatData::kMain, HeatData::Exec, 0x0300) == 1);
        assert(h.cycleMonitor().sectionOpen() && h.interruptLoad().inInterrupt());
        {
            const pom2::HeatReplayMute mute;        // restore, replay, land
            m.setCycleCounter(1000);
        }
        static_assert((1000 >> HeatData::kStampShift) == (1011 >> HeatData::kStampShift),
                      "the landing must fall inside the stamp it left");
        // Stepped again, first a NOP with no data access, still in the
        // handler's stack range: the interrupt load forgets the entry the
        // landing undid.
        h.noteHeatExec(0x0300, m.debugBank(0x0300));
        m.advanceCycles(2);                         // 1002
        h.noteHeatRetired(0xFC, 2, 0);
        assert(!h.interruptLoad().inInterrupt() && "the undone interrupt entry is gone");
        assert(!h.cycleMonitor().sectionOpen() && h.cycleMonitor().marks() == 0 && "the undone mark too");
        assert(countOf(h, HeatData::kMain, HeatData::Exec, 0x0300) == 1 && "the re-run counts once");
        assert(countOf(h, HeatData::kMain, HeatData::Write, 0x1234) == 0 && "the undone write is gone");
        m.memWrite(0x1234, 1);
        assert(countOf(h, HeatData::kMain, HeatData::Write, 0x1234) == 1 && "re-run, it counts once");
        // Running on, nothing is cleared.
        m.advanceCycles(8);                         // 1010
        m.memWrite(0x1235, 1);
        assert(countOf(h, HeatData::kMain, HeatData::Write, 0x1234) == 1);
        m.setHeatSink(nullptr);
        std::printf("  a landed Step Back inside one stamp restarts the map OK\n");
    }

    // The same under an accelerator: at x4 the beam's clock advances one
    // cycle for four of the 6502's, so a NOP stepped from a cycle that is
    // 0 mod 4 ends on the beam cycle it started on. Undone, the beam stands
    // where it stood, and judged on it the re-run counted the NOP twice.
    // The landing is a real restore: the frame's anchors come back with it.
    {
        Memory m;
        m.setIIEMode(true);
        M6502 c(&m);
        MemoryHeatmap h(m, c);
        m.memWrite(0x0300, 0xEA);                   // NOP
        m.setVideoClockRatio(0.25);                 // x4, as EmulationController_Clock sets it
        m.advanceCycles(4000);
        std::vector<uint8_t> frame;
        m.appendSnapshotState(frame);               // the rewind frame at 4000
        m.setHeatSink(&h);
        h.noteHeatExec(0x0300, m.debugBank(0x0300));
        m.advanceCycles(2);                         // 4002
        h.noteHeatRetired(0xFF, 2, 0);
        const uint64_t beam = m.videoNow();
        assert(countOf(h, HeatData::kMain, HeatData::Exec, 0x0300) == 1);
        {
            const pom2::HeatReplayMute mute;        // restore, replay, land
            assert(m.loadSnapshotState(frame.data(), frame.size()));
        }
        assert(m.getCycleCounter() == 4000);
        assert(m.videoNow() == beam && "the beam did not move back: the case the CPU counter catches");
        h.noteHeatExec(0x0300, m.debugBank(0x0300));
        m.advanceCycles(2);
        h.noteHeatRetired(0xFF, 2, 0);
        if (countOf(h, HeatData::kMain, HeatData::Exec, 0x0300) != 1) {
            std::printf("FAIL a NOP undone at x4 and re-run counts %u\n",
                        countOf(h, HeatData::kMain, HeatData::Exec, 0x0300));
            assert(false);
        }
        m.setHeatSink(nullptr);
        std::printf("  a landed Step Back under an accelerator restarts the map OK\n");
    }

    // A restore that moves the clock FORWARD (a session or a quick slot
    // saved later in a run) starts another timeline too. Left alone, the
    // loaded program's first $C066 closed the old program's section, a span
    // of millions of cycles, and the old handler's open entry charged the
    // new main loop as interrupt time. The abandon path of a Step Back
    // restores the present under the mute: that one clears nothing.
    {
        Memory m;
        m.setIIEMode(true);
        M6502 c(&m);
        MemoryHeatmap h(m, c);
        m.setHeatSink(&h);
        m.setCycleCounter(1000);
        m.memWrite(0x1234, 1);
        m.memWrite(0xC067, 0);                      // a section opens
        h.noteHeatInterrupt(0xFC, 7, 0);            // inside a handler
        m.advanceCycles(7);
        assert(h.cycleMonitor().sectionOpen() && h.interruptLoad().inInterrupt());
        m.setCycleCounter(5000000);                 // the session load
        assert(countOf(h, HeatData::kMain, HeatData::Write, 0x1234) == 0 && "the old program's map is gone");
        assert(!h.cycleMonitor().sectionOpen() && h.cycleMonitor().marks() == 0);
        assert(!h.interruptLoad().inInterrupt() && "the old handler's entry is gone");
        m.memWrite(0xC066, 0);                      // the loaded program's first section end
        assert(h.cycleMonitor().section().count == 0 && "no section spans the two programs");
        // Its own run is recorded, and a muted restore of the present (the
        // abandon path) keeps it.
        m.memWrite(0x2345, 1);
        const uint64_t present = m.getCycleCounter();
        {
            const pom2::HeatReplayMute mute;
            m.setCycleCounter(present - 100);       // the frame the replay starts from
            m.setCycleCounter(present);             // the present, put back
        }
        m.memWrite(0x2346, 1);
        assert(countOf(h, HeatData::kMain, HeatData::Write, 0x2345) == 1 && "an abandoned replay clears nothing");
        assert(countOf(h, HeatData::kMain, HeatData::Write, 0x2346) == 1);
        m.setHeatSink(nullptr);
        std::printf("  a restore forward clears the map, the monitor and the interrupt load OK\n");
    }

    // The Premium SoftCard //e's Z80 works on the aux RAM without the
    // Apple's bus; the card reports each access (PremiumSoftCard.h), filed
    // as DMA at the physical cell, muted during a replay, nothing detached.
    {
        Memory m;
        m.setIIEMode(true);
        M6502 c(&m);
        MemoryHeatmap h(m, c);
        m.noteAuxCardAccess(0x0100);                // detached: nothing
        m.setHeatSink(&h);
        m.noteAuxCardAccess(0x0045);                // Z80 $0045: aux $0045
        m.noteAuxCardAccess(0xE300);                // Z80 $E300: the aux LC's $E300
        m.noteAuxCardAccess(0xC010);                // Z80 $C010: aux LC $D000 bank 1
        assert(countOf(h, HeatData::kAux0, HeatData::Dma, 0x0045) == 1);
        assert(countOf(h, HeatData::kAux0, HeatData::Dma, 0xE300) == 1);
        assert(countOf(h, HeatData::kAux0, HeatData::Dma, 0xC010) == 1);
        assert(countOf(h, HeatData::kAux0, HeatData::Dma, 0x0100) == 0 && "nothing while detached");
        assert(countOf(h, HeatData::kMain, HeatData::Dma, 0x0045) == 0 && "the aux plane, not main");
        assert(stampOf(h, HeatData::kAux0, HeatData::Read, 0x0045) == 0 &&
               stampOf(h, HeatData::kAux0, HeatData::Write, 0x0045) == 0 && "a card's, not the 6502's");
        {
            const pom2::HeatReplayMute mute;
            m.noteAuxCardAccess(0x0045);
        }
        assert(countOf(h, HeatData::kAux0, HeatData::Dma, 0x0045) == 1 && "a replayed Z80 access is muted");
        // The cell it names is the one a range breakpoint arms: aux bank 0.
        const pom2::DebugAddress a = HeatData::cpuAddress(HeatData::kAux0, 0xC010);
        assert(a.addr == 0xD010 && a.bank.kind == pom2::DebugBank::AuxLanguage && a.bank.segment == 1);
        m.setHeatSink(nullptr);
        std::printf("  the Premium SoftCard's Z80 is DMA on the aux plane OK\n");
    }
}

}  // namespace

int main()
{
    acceptance();
    banksApart();
    who();
    executedMeansRan();
    inverses();
    lifetime();
    view();
    hotSpots();
    options();
    monitor();
    pooling();
    screenSpots();
    acceleratedAges();
    magnifiedGrids();
    gridsOnTheMap();
    toolbarRows();
    selections();
    replayAndFlip();
    codeDataCsv();
    std::printf("memory_heatmap: OK\n");
    return 0;
}
