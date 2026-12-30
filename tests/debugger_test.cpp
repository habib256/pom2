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

// Run-control debugger — pins src/Debugger.{h,cpp} and the M6502 hook.
//
// The contract these cases exist to hold, in order of how badly a regression
// would hurt:
//
//   1. A breakpoint stops BEFORE its instruction runs. That is the whole
//      point of a breakpoint: the registers the user reads are the state
//      going in, and resuming re-tries the instruction rather than skipping
//      it. A hook called after the instruction would look almost right and be
//      useless.
//   2. Resuming actually moves. The PC still points at the breakpoint when
//      you press Run, so without one instruction of amnesty the machine
//      re-triggers the same stop forever and the button appears dead.
//   3. An un-armed debugger leaves the CPU on its ordinary loop. This is the
//      performance contract: measured on pom2_bench, the hook costs nothing
//      when detached, and it only stays nothing while `armed()` gates it.
//   4. Transients are one-shot. Step-over installs a breakpoint at the return
//      address; leaving it behind would turn every step-over into a permanent
//      breakpoint the user never asked for.
//   5. A write watchpoint stops the machine, names the instruction that wrote,
//      and the write still LANDS. Watchpoints are implemented by diverting the
//      address off memWrite's fast path (clearing its `writable[]` byte), so
//      the danger specific to this design is that arming a watch silently
//      write-protects the address — which would corrupt the machine being
//      debugged rather than merely failing to stop it.

#include "CassetteDevice.h"
#include "Debugger.h"
#include "DebuggerSymbols.h"
#include "DebuggerInstruction.h"
#include "Disassembler6502.h"
#include "EmulationController.h"
#include "M6502.h"
#include "Memory.h"
#include "SlotPeripheral.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {

// A tiny program at $0300:
//   $0300  LDA #$11     A9 11
//   $0302  LDA #$22     A9 22
//   $0304  LDA #$33     A9 33
//   $0306  JMP $0306    4C 06 03
constexpr uint16_t kStart = 0x0300;
const uint8_t kProgram[] = {
    0xA9, 0x11,
    0xA9, 0x22,
    0xA9, 0x33,
    0x4C, 0x06, 0x03,
};

void loadProgram(Memory& mem)
{
    for (std::size_t i = 0; i < sizeof(kProgram); ++i)
        mem.writeRamUnchecked(static_cast<uint16_t>(kStart + i), kProgram[i]);
}

// A program that STORES, at $0310:
//   $0310  LDA #$5A     A9 5A
//   $0312  STA $0350    8D 50 03
//   $0315  LDA #$77     A9 77
//   $0317  JMP $0317    4C 17 03
constexpr uint16_t kStoreStart = 0x0310;
constexpr uint16_t kStorePc    = 0x0312;   // the STA itself
constexpr uint16_t kStoreNext  = 0x0315;   // where the machine resumes
constexpr uint16_t kStoreAddr  = 0x0350;
const uint8_t kStoreProgram[] = {
    0xA9, 0x5A,
    0x8D, 0x50, 0x03,
    0xA9, 0x77,
    0x4C, 0x17, 0x03,
};

void loadStoreProgram(Memory& mem)
{
    for (std::size_t i = 0; i < sizeof(kStoreProgram); ++i)
        mem.writeRamUnchecked(static_cast<uint16_t>(kStoreStart + i), kStoreProgram[i]);
}

// Arm a write watchpoint the way EmulationController::syncDebugHook() does:
// the Debugger owns the user-facing set, Memory owns the diversion. A test
// that armed only one of the two would pass while the shipped path was broken.
void armWriteWatch(Memory& mem, pom2::Debugger& dbg, uint16_t addr)
{
    dbg.setWatchpoint(addr, pom2::Debugger::Write);
    mem.setWatchSink(&dbg);
    mem.setWriteWatch(addr, true);
}

void disarmWriteWatch(Memory& mem, pom2::Debugger& dbg, uint16_t addr)
{
    dbg.setWatchpoint(addr, pom2::Debugger::None);
    mem.setWriteWatch(addr, false);
}

// ── 1. Bookkeeping ───────────────────────────────────────────────────────
void testBreakpointBookkeeping()
{
    pom2::Debugger dbg;
    assert(!dbg.armed() && "a fresh debugger must be un-armed");
    assert(dbg.breakpointCount() == 0);

    dbg.addBreakpoint(0x0302);
    assert(dbg.armed());
    assert(dbg.hasBreakpoint(0x0302));
    assert(!dbg.hasBreakpoint(0x0303));
    assert(dbg.breakpointCount() == 1);

    // Adding twice must not double-count, or removing once would leave a
    // phantom that keeps the CPU on its slow loop forever.
    dbg.addBreakpoint(0x0302);
    assert(dbg.breakpointCount() == 1);

    dbg.addBreakpoint(0xFFFF);          // top of the address space
    dbg.addBreakpoint(0x0000);          // and the bottom
    assert(dbg.breakpointCount() == 3);
    const std::vector<uint16_t> list = dbg.breakpoints();
    assert(list.size() == 3);
    assert(list[0] == 0x0000 && list[1] == 0x0302 && list[2] == 0xFFFF &&
           "breakpoints() must come back sorted for the UI list");

    dbg.toggleBreakpoint(0x0302);
    assert(!dbg.hasBreakpoint(0x0302) && dbg.breakpointCount() == 2);
    dbg.toggleBreakpoint(0x0302);
    assert(dbg.hasBreakpoint(0x0302) && dbg.breakpointCount() == 3);

    // Removing one that is not there must not underflow the count.
    dbg.removeBreakpoint(0x1234);
    assert(dbg.breakpointCount() == 3);

    dbg.clearBreakpoints();
    assert(!dbg.armed() && dbg.breakpointCount() == 0);
    assert(!dbg.hasBreakpoint(0x0302));

    // Watchpoint bookkeeping: the access is stored as asked, because both
    // halves can fire (cases 7 and 10), and re-arming with a different access
    // REPLACES rather than accumulates — one address, one entry.
    dbg.setWatchpoint(0x0300, pom2::Debugger::Read);
    assert(dbg.watchpointAt(0x0300) == pom2::Debugger::Read);
    assert(dbg.watchpointCount() == 1 && dbg.armed());
    dbg.setWatchpoint(0x0300, pom2::Debugger::Write);
    assert(dbg.watchpointAt(0x0300) == pom2::Debugger::Write);
    assert(dbg.watchpointCount() == 1);
    dbg.setWatchpoint(0x0300, pom2::Debugger::None);
    assert(dbg.watchpointAt(0x0300) == pom2::Debugger::None);
    assert(dbg.watchpointCount() == 0 && !dbg.armed());

    std::printf("[ OK ] breakpoint bookkeeping\n");
}

// ── 2. THE case: a breakpoint stops before its instruction ───────────────
void testBreakStopsBeforeTheInstruction()
{
    Memory mem;
    M6502  cpu(&mem);
    pom2::Debugger dbg;
    loadProgram(mem);

    // Break on the SECOND LDA. When it fires, A must still hold $11 from the
    // first one — proof the instruction at the breakpoint has not run.
    dbg.addBreakpoint(0x0302);
    cpu.setDebugHook(&dbg);
    cpu.setProgramCounter(kStart);

    const int spent = cpu.run(1000);
    assert(dbg.stopRequested() && "the breakpoint did not fire");

    const pom2::Debugger::Hit hit = dbg.lastHit();
    assert(hit.reason == pom2::Debugger::Reason::Breakpoint);
    assert(hit.pc == 0x0302);
    assert(cpu.getProgramCounter() == 0x0302 &&
           "the PC must still be ON the breakpoint");
    assert(cpu.getAccumulator() == 0x11 &&
           "the breakpoint's own instruction was executed — it must not be");
    assert(spent > 0 && spent < 1000 && "the run must end early, not run out");

    // The case that actually DISCRIMINATES, and the reason this one is
    // written out separately: "check before the instruction at PC" and
    // "check after the previous instruction" put the machine in the same
    // state everywhere except the very first instruction of a run. Break on
    // the ENTRY point and the difference is total — checking before stops
    // immediately with nothing executed, checking after runs the instruction
    // first and then never matches, so the breakpoint is simply missed.
    //
    // That is not a corner case: it is run-to-cursor on the current line, and
    // it is a loop re-entering its own head.
    {
        Memory mem2;
        M6502  cpu2(&mem2);
        pom2::Debugger dbg2;
        loadProgram(mem2);

        dbg2.addBreakpoint(kStart);
        cpu2.setDebugHook(&dbg2);
        cpu2.setProgramCounter(kStart);
        cpu2.setAccumulator(0x99);          // a sentinel the program overwrites

        const int spent2 = cpu2.run(1000);
        assert(dbg2.stopRequested() &&
               "a breakpoint on the entry PC was missed entirely");
        assert(cpu2.getProgramCounter() == kStart);
        assert(cpu2.getAccumulator() == 0x99 &&
               "the entry instruction ran — the check is happening too late");
        assert(spent2 == 0 && "nothing should have been executed at all");
    }

    std::printf("[ OK ] a breakpoint stops before its instruction\n");
}

// ── 3. Resuming moves ────────────────────────────────────────────────────
void testResumeMakesProgress()
{
    Memory mem;
    M6502  cpu(&mem);
    pom2::Debugger dbg;
    loadProgram(mem);

    dbg.addBreakpoint(0x0302);
    cpu.setDebugHook(&dbg);
    cpu.setProgramCounter(kStart);
    cpu.run(1000);
    assert(cpu.getProgramCounter() == 0x0302);

    // Resume the way EmulationController::debugResume does.
    dbg.armResumeFrom(cpu.getProgramCounter());
    dbg.clearHit();
    assert(!dbg.stopRequested());

    cpu.run(1000);
    // The amnesty is ONE instruction: $0302 ran (A = $22), the program went
    // on, and — since it loops at $0306 and never returns to $0302 — nothing
    // stops it again. Without the amnesty this run would halt at $0302 again
    // having executed nothing, which is the "Run button does nothing" bug.
    assert(cpu.getAccumulator() == 0x33 &&
           "the resumed run did not get past the breakpoint");
    assert(cpu.getProgramCounter() == 0x0306);

    std::printf("[ OK ] resuming past a breakpoint makes progress\n");
}

// ── 4. The performance contract ──────────────────────────────────────────
void testUnarmedIsDetached()
{
    Memory mem;
    M6502  cpu(&mem);
    pom2::Debugger dbg;
    loadProgram(mem);

    // What EmulationController::syncDebugHook does: attach only while armed.
    auto sync = [&] { cpu.setDebugHook(dbg.armed() ? &dbg : nullptr); };

    sync();
    assert(cpu.getDebugHook() == nullptr &&
           "an un-armed debugger must leave the CPU's fast loop alone");

    dbg.addBreakpoint(0x0302);
    sync();
    assert(cpu.getDebugHook() == &dbg);

    dbg.clearBreakpoints();
    sync();
    assert(cpu.getDebugHook() == nullptr &&
           "clearing the last breakpoint must detach the hook again");

    // And with no hook the CPU runs the program to completion, untouched.
    cpu.setProgramCounter(kStart);
    cpu.run(1000);
    assert(cpu.getAccumulator() == 0x33);
    assert(cpu.getProgramCounter() == 0x0306);

    std::printf("[ OK ] an un-armed debugger is detached from the CPU\n");
}

// ── 5. Transients are one-shot ───────────────────────────────────────────
void testTransientFiresOnce()
{
    Memory mem;
    M6502  cpu(&mem);
    pom2::Debugger dbg;

    // $0300 LDA #$11 / $0302 JMP $0300 — comes back round to $0302 forever,
    // so a transient that failed to clear itself would fire a second time.
    mem.writeRamUnchecked(0x0300, 0xA9);
    mem.writeRamUnchecked(0x0301, 0x11);
    mem.writeRamUnchecked(0x0302, 0x4C);
    mem.writeRamUnchecked(0x0303, 0x00);
    mem.writeRamUnchecked(0x0304, 0x03);

    dbg.setTransient(0x0302, pom2::Debugger::Reason::StepOver);
    assert(dbg.armed() && dbg.hasTransient());
    cpu.setDebugHook(&dbg);
    cpu.setProgramCounter(0x0300);

    cpu.run(1000);
    assert(dbg.lastHit().reason == pom2::Debugger::Reason::StepOver);
    assert(cpu.getProgramCounter() == 0x0302);
    assert(!dbg.hasTransient() && "a transient must clear itself when it fires");
    assert(!dbg.armed() && "a spent transient must leave the debugger un-armed");

    // Round the loop again: nothing should stop it now.
    dbg.armResumeFrom(cpu.getProgramCounter());
    dbg.clearHit();
    cpu.run(1000);
    assert(!dbg.stopRequested() && "the spent transient fired a second time");

    std::printf("[ OK ] a transient breakpoint fires exactly once\n");
}

// ── 6. A real breakpoint outlives a transient at the same address ────────
void testTransientDoesNotEatARealBreakpoint()
{
    pom2::Debugger dbg;
    dbg.addBreakpoint(0x0400);
    dbg.setTransient(0x0400, pom2::Debugger::Reason::RunToCursor);

    // The transient wins the stop (it is checked first) but must not take the
    // user's breakpoint with it when it clears.
    assert(dbg.onInstruction(0x0400));
    assert(dbg.lastHit().reason == pom2::Debugger::Reason::RunToCursor);
    assert(!dbg.hasTransient());
    assert(dbg.hasBreakpoint(0x0400) &&
           "run-to-cursor deleted the user's breakpoint at the same address");
    assert(dbg.armed());

    std::printf("[ OK ] a transient does not consume a real breakpoint\n");
}

// ── 6b. An NMOS read-modify-write reports the value that stays ──────────
// The NMOS RMW writes the original byte back before the result (the dummy
// cycle). With "first stop wins" the hit said `INC $10` wrote $05 while
// memory held $06.
void testRmwWriteWatchReportsTheFinalValue()
{
    Memory mem;
    M6502  cpu(&mem);
    cpu.setCpuMode(M6502::CpuMode::NMOS);
    pom2::Debugger dbg;
    mem.memWrite(0x0010, 0x05);
    mem.memWrite(0x0300, 0xE6);   // INC $10
    mem.memWrite(0x0301, 0x10);
    mem.memWrite(0x0302, 0xEA);   // NOP
    armWriteWatch(mem, dbg, 0x0010);
    cpu.setDebugHook(&dbg);
    cpu.setProgramCounter(0x0300);
    (void)cpu.run(20);
    assert(dbg.stopRequested());
    const pom2::Debugger::Hit hit = dbg.lastHit();
    assert(hit.reason == pom2::Debugger::Reason::WatchWrite && hit.addr == 0x0010);
    assert(hit.pc == 0x0300);
    assert(mem.memRead(0x0010) == 0x06);
    assert(hit.value == 0x06 && "the hit reported the RMW's dummy write");
    cpu.setDebugHook(nullptr);
    disarmWriteWatch(mem, dbg, 0x0010);
    std::printf("[ OK ] an NMOS RMW write watch reports the value that stays\n");
}

// ── 7. THE watchpoint case ───────────────────────────────────────────────
void testWriteWatchStopsAndTheWriteLands()
{
    Memory mem;
    M6502  cpu(&mem);
    pom2::Debugger dbg;
    loadStoreProgram(mem);

    armWriteWatch(mem, dbg, kStoreAddr);
    assert(dbg.armed() && dbg.watchArmed());
    assert(mem.hasWriteWatch(kStoreAddr));
    assert(mem.writeWatchCount() == 1);

    cpu.setDebugHook(&dbg);
    cpu.setProgramCounter(kStoreStart);
    const int spent = cpu.run(1000);

    assert(dbg.stopRequested() && "the write watchpoint did not fire");
    const pom2::Debugger::Hit hit = dbg.lastHit();
    assert(hit.reason == pom2::Debugger::Reason::WatchWrite);
    assert(hit.addr  == kStoreAddr);
    assert(hit.value == 0x5A);
    // The instruction that WROTE, not the one the machine is now on. The CPU's
    // programCounter has already walked past the opcode and its operands by
    // the time Memory reports, so this can only be right if the debugger
    // latched the instruction PC in onInstruction().
    assert(hit.pc == kStorePc && "the hit must name the instruction that wrote");

    // The stop lands at the NEXT instruction: the access is in flight and
    // cannot be un-done, so stopping "on" the store would mean re-running it.
    assert(cpu.getProgramCounter() == kStoreNext);
    assert(cpu.getAccumulator() == 0x5A && "the LDA after the store must not have run");
    assert(spent > 0 && spent < 1000 && "the run must end early, not run out");

    // THE thing that would make this feature worse than useless: the write is
    // diverted off the fast path by clearing writable[], so a bug here
    // silently write-protects the address and corrupts the machine under the
    // debugger's nose.
    assert(mem.peekMainRam(kStoreAddr) == 0x5A && "the watched write was swallowed");

    // Disarming restores the address to an ordinary writable cell — including
    // its place on memWrite's FAST path, which is only observable by writing.
    disarmWriteWatch(mem, dbg, kStoreAddr);
    assert(!dbg.armed() && "the last watchpoint must un-arm the debugger");
    assert(mem.writeWatchCount() == 0 && !mem.hasWriteWatch(kStoreAddr));
    mem.memWrite(kStoreAddr, 0x31);
    assert(mem.peekMainRam(kStoreAddr) == 0x31 &&
           "disarming left the address write-protected");

    std::printf("[ OK ] a write watchpoint stops, names the writer, and the write lands\n");
}

// ── 8. The diversion must not invent write permission ────────────────────
void testWatchDoesNotUnprotectRom()
{
    Memory mem;
    pom2::Debugger dbg;
    mem.setWatchSink(&dbg);

    // $8000-$8FFF marked ROM BEFORE the watch: the shadowed permission has to
    // record "not writable", or arming a watch would hand the machine a
    // writable ROM.
    mem.markRomRange(0x8000, 0x8FFF);
    armWriteWatch(mem, dbg, 0x8100);
    const uint8_t was = mem.peekMainRam(0x8100);
    mem.memWrite(0x8100, static_cast<uint8_t>(was ^ 0xFF));
    assert(dbg.lastHit().reason == pom2::Debugger::Reason::WatchWrite &&
           "a watch must fire on the access even when the write is dropped");
    assert(mem.peekMainRam(0x8100) == was && "a watched ROM address became writable");
    dbg.clearHit();

    // …and marked ROM AFTER the watch is armed, which is what a profile
    // switch reloading ROMs does. The shadow has to follow.
    armWriteWatch(mem, dbg, 0x9100);
    mem.markRomRange(0x9000, 0x9FFF);
    const uint8_t was2 = mem.peekMainRam(0x9100);
    mem.memWrite(0x9100, static_cast<uint8_t>(was2 ^ 0xFF));
    assert(mem.peekMainRam(0x9100) == was2 &&
           "markRomRegion did not reach the watchpoint's shadowed permission");
    dbg.clearHit();

    // Disarming both leaves ROM as ROM.
    disarmWriteWatch(mem, dbg, 0x8100);
    disarmWriteWatch(mem, dbg, 0x9100);
    mem.memWrite(0x8100, 0x5C);
    mem.memWrite(0x9100, 0x5C);
    assert(mem.peekMainRam(0x8100) == was && mem.peekMainRam(0x9100) == was2 &&
           "disarming a watch on ROM left it writable");

    std::printf("[ OK ] the watch diversion never grants write permission\n");
}

// ── 9. A snapshot/rewind restore still restores a watched address ────────
void testRestoreIgnoresTheDiversion()
{
    Memory mem;
    pom2::Debugger dbg;
    mem.setWatchSink(&dbg);
    armWriteWatch(mem, dbg, 0x0350);

    // restoreMainRam skips non-writable cells so a snapshot cannot clobber the
    // ROM mirror. A diverted address reads as non-writable, so without the
    // shadow this byte — and only this byte — would silently survive every
    // rewind and every snapshot load for as long as the watch stayed armed.
    std::vector<uint8_t> blob(0x10000, 0);
    blob[0x0350] = 0xC7;
    blob[0x0351] = 0xC8;
    mem.restoreMainRam(blob.data(), blob.size());
    assert(mem.peekMainRam(0x0350) == 0xC7 &&
           "a watched address was skipped by a state restore");
    assert(mem.peekMainRam(0x0351) == 0xC8);

    std::printf("[ OK ] a state restore ignores the watchpoint diversion\n");
}

// A program that LOADS, at $0320:
//   $0320  LDA $0360    AD 60 03
//   $0323  LDA #$77     A9 77
//   $0325  JMP $0325    4C 25 03
constexpr uint16_t kLoadStart = 0x0320;
constexpr uint16_t kLoadNext  = 0x0323;
constexpr uint16_t kLoadAddr  = 0x0360;
const uint8_t kLoadProgram[] = {
    0xAD, 0x60, 0x03,
    0xA9, 0x77,
    0x4C, 0x25, 0x03,
};

void loadLoadProgram(Memory& mem)
{
    for (std::size_t i = 0; i < sizeof(kLoadProgram); ++i)
        mem.writeRamUnchecked(static_cast<uint16_t>(kLoadStart + i), kLoadProgram[i]);
    mem.writeRamUnchecked(kLoadAddr, 0x5A);
}

// Arm a read watch the way syncDebugHook() does — both tables, or the test
// passes while the shipped wiring is broken (same rule as armWriteWatch).
void armReadWatch(Memory& mem, pom2::Debugger& dbg, uint16_t addr)
{
    dbg.setWatchpoint(addr, pom2::Debugger::Read);
    mem.setWatchSink(&dbg);
    mem.setReadWatch(addr, true);
}

void disarmReadWatch(Memory& mem, pom2::Debugger& dbg, uint16_t addr)
{
    dbg.setWatchpoint(addr, pom2::Debugger::None);
    mem.setReadWatch(addr, false);
}

// ── 10. THE read watchpoint case ─────────────────────────────────────────
void testReadWatchStopsAndTheReadHappened()
{
    Memory mem;
    M6502  cpu(&mem);
    pom2::Debugger dbg;
    loadLoadProgram(mem);

    // Un-armed, the address is an ordinary fast-path read: nothing to see.
    assert(mem.readWatchCount() == 0 && !mem.hasReadWatch(kLoadAddr));

    armReadWatch(mem, dbg, kLoadAddr);
    assert(dbg.armed() && mem.hasReadWatch(kLoadAddr) && mem.readWatchCount() == 1);

    cpu.setDebugHook(&dbg);
    cpu.setProgramCounter(kLoadStart);
    const int spent = cpu.run(1000);

    assert(dbg.stopRequested() && "the read watchpoint did not fire");
    const pom2::Debugger::Hit hit = dbg.lastHit();
    assert(hit.reason == pom2::Debugger::Reason::WatchRead);
    assert(hit.addr  == kLoadAddr);
    assert(hit.value == 0x5A && "the hit must carry the value the bus read");
    assert(hit.pc == kLoadStart && "the hit must name the instruction that read");
    // Same stop discipline as a write: the read is done, the machine halts at
    // the next boundary, and the load itself must have landed in A.
    assert(cpu.getProgramCounter() == kLoadNext);
    assert(cpu.getAccumulator() == 0x5A && "the watched read was not performed");
    assert(spent > 0 && spent < 1000);
    dbg.clearHit();

    // A read watch on the instruction's OWN address fires on the opcode
    // fetch — that is how "who checks the ROM ID byte at $FBB3" is answered.
    disarmReadWatch(mem, dbg, kLoadAddr);
    armReadWatch(mem, dbg, kLoadStart);
    cpu.setProgramCounter(kLoadStart);
    cpu.run(1000);
    assert(dbg.stopRequested());
    assert(dbg.lastHit().reason == pom2::Debugger::Reason::WatchRead);
    assert(dbg.lastHit().addr == kLoadStart && dbg.lastHit().value == 0xAD);
    dbg.clearHit();

    // A soft-switch read ($C000+) fires too — it was already on the slow path.
    disarmReadWatch(mem, dbg, kLoadStart);
    armReadWatch(mem, dbg, 0xC000);
    mem.writeRamUnchecked(kLoadStart + 1, 0x00);   // LDA $C000
    mem.writeRamUnchecked(kLoadStart + 2, 0xC0);
    cpu.setProgramCounter(kLoadStart);
    cpu.run(1000);
    assert(dbg.stopRequested() && dbg.lastHit().addr == 0xC000);
    dbg.clearHit();

    // Disarming the last read watch drops the diversion: the table is gone
    // and a run no longer stops.
    disarmReadWatch(mem, dbg, 0xC000);
    assert(!dbg.armed() && mem.readWatchCount() == 0 && !mem.hasReadWatch(0xC000));
    cpu.setDebugHook(nullptr);
    cpu.setProgramCounter(kLoadStart);
    const int full = cpu.run(1000);
    assert(full >= 1000 && !dbg.stopRequested());

    std::printf("[ OK ] a read watchpoint stops, names the reader, and the read happened\n");
}

// ── 11. The read diversion is precise: an unwatched read does not stop ───
void testUnwatchedReadDoesNotStop()
{
    Memory mem;
    M6502  cpu(&mem);
    pom2::Debugger dbg;
    loadLoadProgram(mem);

    // Armed on the byte NEXT to the one the program reads. Every read is now
    // diverted through memReadSlow, which is exactly where a sloppy report
    // ("something was read while a watch is armed") would show up.
    armReadWatch(mem, dbg, static_cast<uint16_t>(kLoadAddr + 1));
    cpu.setDebugHook(&dbg);
    cpu.setProgramCounter(kLoadStart);
    const int spent = cpu.run(1000);
    assert(!dbg.stopRequested() && "an unwatched read fired the watchpoint");
    assert(spent >= 1000 && cpu.getAccumulator() == 0x77);
    // …and the diverted read returned the right byte.
    assert(mem.memRead(kLoadAddr) == 0x5A);

    std::printf("[ OK ] an unwatched read under an armed read watch does not stop\n");
}

// ── 12. A breakpoint on an interrupt handler's first instruction ─────────
// M6502::step() used to VECTOR and then execute the handler's first
// instruction in the same call, so `run`'s debugged loop only ever offered
// the PRE-interrupt PC to onInstruction: a breakpoint on $FFFE's target could
// not fire at all (the handler was already one instruction in by the time the
// loop came round), and a watchpoint tripped by that first instruction was
// attributed to the interrupted instruction's PC. Both are pinned here.
void testBreakpointOnInterruptHandlerEntry()
{
    // Guest: the $0300 loop from loadProgram(). Handler at $0400:
    //   $0400  LDA #$EE   A9 EE      ← the breakpoint / the watched STA
    //   $0402  STA $0350  8D 50 03
    //   $0405  RTI        40
    constexpr uint16_t kHandler = 0x0400;
    auto buildMachine = [](Memory& mem) {
        loadProgram(mem);
        mem.writeRamUnchecked(0x0400, 0xA9); mem.writeRamUnchecked(0x0401, 0xEE);
        mem.writeRamUnchecked(0x0402, 0x8D); mem.writeRamUnchecked(0x0403, 0x50);
        mem.writeRamUnchecked(0x0404, 0x03);
        mem.writeRamUnchecked(0x0405, 0x40);
        // The IRQ/BRK vector lives in ROM space, where writeRamUnchecked
        // refuses to go — so page in Language-Card RAM (two odd $C08B reads
        // arm the sticky write-enable) and write $FFFE/$FFFF through it. The
        // CPU's vector fetch reads the same overlay.
        (void)mem.memRead(0xC08B);
        (void)mem.memRead(0xC08B);
        mem.memWrite(0xFFFE, 0x00);            // IRQ/BRK vector → $0400
        mem.memWrite(0xFFFF, 0x04);
    };

    {
        Memory mem;
        M6502  cpu(&mem);
        pom2::Debugger dbg;
        buildMachine(mem);

        dbg.addBreakpoint(kHandler);
        cpu.setDebugHook(&dbg);
        cpu.setProgramCounter(kStart);
        cpu.setStatusRegister(0x20);           // I clear — the IRQ is takeable
        cpu.setAccumulator(0x99);              // sentinel the handler overwrites
        cpu.setIrqLine(M6502::IRQ_SRC_SLOT1, true);

        const int spent = cpu.run(1000);
        assert(dbg.stopRequested() &&
               "a breakpoint on the IRQ handler's first instruction never fired");
        const pom2::Debugger::Hit hit = dbg.lastHit();
        assert(hit.reason == pom2::Debugger::Reason::Breakpoint);
        assert(hit.pc == kHandler);
        assert(cpu.getProgramCounter() == kHandler &&
               "the PC must be ON the handler's first instruction");
        assert(cpu.getAccumulator() == 0x99 &&
               "the handler's first instruction ran — the stop is one late");
        // The 7 entry cycles were still charged: the interrupt happened, it
        // is only the handler that has not started.
        assert(spent >= 7 && spent < 1000);
    }

    // …and the watchpoint attribution that rides on the same fix: the STA
    // inside the handler must report the HANDLER's PC, not the PC of the
    // instruction the interrupt suspended.
    {
        Memory mem;
        M6502  cpu(&mem);
        pom2::Debugger dbg;
        buildMachine(mem);

        armWriteWatch(mem, dbg, kStoreAddr);
        cpu.setDebugHook(&dbg);
        cpu.setProgramCounter(kStart);
        cpu.setStatusRegister(0x20);
        cpu.setIrqLine(M6502::IRQ_SRC_SLOT1, true);

        cpu.run(1000);
        assert(dbg.stopRequested());
        const pom2::Debugger::Hit hit = dbg.lastHit();
        assert(hit.reason == pom2::Debugger::Reason::WatchWrite);
        assert(hit.addr == kStoreAddr && hit.value == 0xEE);
        assert(hit.pc == 0x0402 &&
               "the write was blamed on the interrupted instruction");
        disarmWriteWatch(mem, dbg, kStoreAddr);
    }

    std::printf("[ OK ] a breakpoint on an interrupt handler's entry fires\n");
}

// ── 12b. Run from a breakpoint survives an interrupt taken first (DBG-1) ──
// Resuming arms one instruction of amnesty for the breakpoint the PC sits
// on. It was spent on the OFFER, so when an IRQ was taken at that boundary
// the handler ran, the RTI came back, the instruction was offered again with
// no amnesty left, and Run re-stopped at the same breakpoint having executed
// nothing — for ever, with a level-triggered IRQ still asserted (bug hunt
// 2026-11-01 round 2). It is spent when the instruction executes now.
void testResumeAmnestySurvivesAnInterrupt()
{
    //   $0300  INC $10    E6 10      ← the breakpoint
    //   $0302  JMP $0300  4C 00 03
    //   $0400  RTI        40         (the IRQ handler)
    Memory mem;
    M6502  cpu(&mem);
    pom2::Debugger dbg;
    const uint8_t prog[] = {0xE6, 0x10, 0x4C, 0x00, 0x03};
    for (uint16_t i = 0; i < sizeof prog; ++i) mem.writeRamUnchecked(0x0300 + i, prog[i]);
    mem.writeRamUnchecked(0x0400, 0x40);
    mem.writeRamUnchecked(0x0010, 0x00);
    (void)mem.memRead(0xC08B);             // LC RAM in, for the vector
    (void)mem.memRead(0xC08B);
    mem.memWrite(0xFFFE, 0x00);
    mem.memWrite(0xFFFF, 0x04);

    dbg.addBreakpoint(0x0300);
    cpu.setDebugHook(&dbg);
    cpu.setProgramCounter(0x0300);
    cpu.setStatusRegister(0x20);           // I clear
    cpu.run(100);
    assert(dbg.stopRequested() && cpu.getProgramCounter() == 0x0300);

    // Run, as the controller does it: amnesty, clear the hit, go — with an
    // IRQ pending, so the boundary at $0300 takes it before the INC.
    dbg.armResumeFrom(0x0300);
    dbg.clearHit();
    cpu.setIrqLine(M6502::IRQ_SRC_SLOT1, true);
    cpu.run(1);                            // the IRQ entry, nothing at $0300
    assert(cpu.getProgramCounter() == 0x0400 && "the IRQ was taken first");
    cpu.setIrqLine(M6502::IRQ_SRC_SLOT1, false);   // the handler's acknowledge
    cpu.run(1000);
    if (mem.memRead(0x0010) != 0x01) {
        std::printf("FAIL: Run re-stopped at the breakpoint without executing it "
                    "($10 = %02X) — the amnesty went to the interrupt\n",
                    mem.memRead(0x0010));
        std::exit(1);
    }
    assert(dbg.stopRequested() && cpu.getProgramCounter() == 0x0300 &&
           "one turn of the loop, then the breakpoint again");
    std::printf("[ OK ] Run from a breakpoint survives an interrupt taken first\n");
}

// ── 13. An un-hooked CPU is not perturbed by the interrupt-entry split ───
// The § 12 fix is gated on `debugHook_`; a machine nobody is watching must
// still retire the handler's first instruction in the SAME step() that took
// the interrupt, because every lazily-synced peripheral clock derives its
// phase from how `Memory::advanceCycles` is called (see M6502.cpp).
void testInterruptEntryUnchangedWithoutAHook()
{
    Memory mem;
    M6502  cpu(&mem);
    loadProgram(mem);
    mem.writeRamUnchecked(0x0400, 0xA9); mem.writeRamUnchecked(0x0401, 0xEE);
    mem.writeRamUnchecked(0x0402, 0x40);   // RTI
    (void)mem.memRead(0xC08B);             // LC RAM in, for the vector
    (void)mem.memRead(0xC08B);
    mem.memWrite(0xFFFE, 0x00);
    mem.memWrite(0xFFFF, 0x04);

    cpu.setDebugHook(nullptr);
    cpu.setProgramCounter(kStart);
    cpu.setStatusRegister(0x20);
    cpu.setAccumulator(0x99);
    cpu.setIrqLine(M6502::IRQ_SRC_SLOT1, true);

    cpu.step();
    assert(cpu.getAccumulator() == 0xEE &&
           "the un-hooked step must vector AND run the handler's first "
           "instruction, as it always has");
    assert(cpu.getProgramCounter() == 0x0402);

    std::printf("[ OK ] the un-hooked interrupt entry is byte-for-byte what it was\n");
}

// ── 14. A transient does not outlive Stop, a reset or a profile switch ───
// Step-over and run-to-cursor arm a one-shot breakpoint at an address in the
// code that was running. If the user presses Stop instead of letting it
// arrive — or resets, or switches profile, which is `applyProfile` step 11
// calling hardReset() — that address means nothing any more, but the
// transient stayed armed and halted the machine the first time the PC
// happened past it, minutes later and with no visible cause.
void testTransientIsDisarmedByStopAndReset()
{
    EmulationController ctrl;

    auto armTransient = [&](uint16_t at) {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        ctrl.debugger().setTransient(at, pom2::Debugger::Reason::RunToCursor);
        ctrl.syncDebugHook();
        assert(ctrl.debugger().hasTransient());
        assert(ctrl.cpu().getDebugHook() != nullptr);
    };

    // Stop. Reached without `stateMutex` on purpose — that is the constraint
    // the fix is shaped around (setMode is also called by holders of the lock
    // and by the worker itself, and the lock is not recursive).
    armTransient(0x0300);
    ctrl.setMode(EmulationController::Mode::Stopped);
    assert(!ctrl.debugger().hasTransient() &&
           "Stop left a step-over breakpoint armed");
    assert(!ctrl.debugger().armed());

    // Soft reset (F11 / Ctrl-Reset). It was the one reset verb that did NOT
    // disarm the transient (bug hunt #4, item #16): hardReset, coldBoot and
    // bootFromSlot all did, so a step-over abandoned by a Ctrl-Reset stayed
    // armed at an address in code that no longer runs — and kept the CPU on
    // its debugged loop, because `armed()` counts the transient.
    armTransient(0x0300);
    ctrl.softReset();
    assert(!ctrl.debugger().hasTransient() &&
           "a soft reset left a step-over breakpoint armed");
    assert(ctrl.cpu().getDebugHook() == nullptr &&
           "nothing is armed any more — the hook must be detached again");

    // Hard reset (F12 — and the profile switch that runs through it).
    armTransient(0x0301);
    ctrl.hardReset();
    assert(!ctrl.debugger().hasTransient() &&
           "a hard reset left a step-over breakpoint armed");
    assert(ctrl.cpu().getDebugHook() == nullptr &&
           "nothing is armed any more — the hook must be detached again");

    // Cold boot: the RAM the transient pointed into has literally been wiped.
    armTransient(0x0302);
    ctrl.coldBoot();
    assert(!ctrl.debugger().hasTransient() &&
           "a cold boot left a step-over breakpoint armed");
    assert(ctrl.cpu().getDebugHook() == nullptr);

    // A real breakpoint is NOT collateral damage: only the transient goes.
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        ctrl.debugger().addBreakpoint(0x0310);
        ctrl.debugger().setTransient(0x0311, pom2::Debugger::Reason::StepOver);
        ctrl.syncDebugHook();
    }
    ctrl.hardReset();
    assert(!ctrl.debugger().hasTransient());
    assert(ctrl.debugger().hasBreakpoint(0x0310) &&
           "the reset ate a breakpoint the user placed");
    assert(ctrl.cpu().getDebugHook() != nullptr);
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        ctrl.debugger().clearBreakpoints();
        ctrl.syncDebugHook();
    }

    std::printf("[ OK ] a transient is disarmed by Stop, hard reset and cold boot\n");
}

// ── 15. bootFromSlot is coldBoot-equivalent, cassette included ───────────
// CLAUDE.md § Reset architecture calls bootFromSlot "coldBoot-equivalent
// (inlined)". The inlining dropped `tape->resetCpuSide()`, so a boot from the
// Disk II Library left the cassette's output flip-flop set and its cycle
// timebase un-rebased — `lastOutputToggleCycle` then sat in the future of a
// zeroed `currentCycle` and the next $C020 toggle recorded a wrapped pulse.
void testBootFromSlotResetsTheCassetteCpuSide()
{
    // The observable: resetCpuSide() clears `outputLevel`, and toggleOutput()
    // returns the NEW level. Toggle once (level → true, returns $80); after a
    // reset of the CPU side the next toggle must return $80 again, not $00.
    auto levelAfterBootFrom = [](void (*boot)(EmulationController&)) {
        EmulationController ctrl;
        assert(ctrl.cassette().toggleOutput() == 0x80);
        boot(ctrl);
        return ctrl.cassette().toggleOutput();
    };

    const uint8_t afterCold = levelAfterBootFrom(
        [](EmulationController& c) { c.coldBoot(); });
    const uint8_t afterBoot = levelAfterBootFrom(
        [](EmulationController& c) { (void)c.bootFromSlot(6); });
    const uint8_t afterNothing = levelAfterBootFrom(
        [](EmulationController&) {});
    // RESET is not power-on: the output keeps its level, on the //e and the ][+.
    assert(levelAfterBootFrom([](EmulationController& c) { c.hardReset(); }) == 0x00);

    assert(afterNothing == 0x00 && afterCold == 0x80);
    assert(afterBoot == 0x80 &&
           "bootFromSlot skipped the cassette CPU-side reset coldBoot does");

    std::printf("[ OK ] bootFromSlot resets the cassette CPU side like coldBoot\n");
}

// ── 15b. bootFromSlot's own zero-page writes are not a watch hit ─────────
// bootFromSlot cleared the debugger, THEN primed text page 1 and the F8
// zero page ($20-$39, CSWL/KSWL) through memWrite. A write watch on CSWL —
// the obvious way to find who hooks COUT — latched POM2's own $F0 as a hit
// "by the instruction at $0000" and the machine stopped at $Cn00 at once.
namespace {
struct BootableStub : SlotPeripheral {
    std::string_view name() const override { return "bootable stub"; }
    uint8_t slotRomRead(uint8_t low8) override
    {   // the JSR-dispatch trio bootFromSlot validates, then NOPs
        switch (low8) { case 1: return 0x20; case 3: return 0x00; case 5: return 0x03; }
        return 0xEA;
    }
};
} // namespace

void testBootFromSlotIsNotAWatchHit()
{
    EmulationController ctrl;
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        ctrl.memory().slotBus().plug(5, std::make_unique<BootableStub>());
        ctrl.debugger().setWatchpoint(0x0036, pom2::Debugger::Write);
        ctrl.debugger().setWatchpoint(0x0400, pom2::Debugger::Write);
        ctrl.syncDebugHook();
    }
    assert(ctrl.bootFromSlot(5) && "the stub must pass the dispatch check");
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        assert(!ctrl.debugger().lastHit().valid() &&
               "bootFromSlot's own priming writes latched a watchpoint hit");
        ctrl.debugger().setWatchpoint(0x0036, pom2::Debugger::None);
        ctrl.debugger().setWatchpoint(0x0400, pom2::Debugger::None);
        ctrl.syncDebugHook();
    }
    std::printf("[ OK ] bootFromSlot's priming writes do not trip a watchpoint\n");
}

// ── 16. An idle hook is detached at the next run slice (R3) ─────────────
// `M6502::step` gates its interrupt-entry split on `debugHook_ != nullptr`
// and NOT on "is anything armed", because testing a flag on that path costs
// 7.2 % (PERFORMANCE § 8.5). The split changes how an IRQ entry's 7 cycles
// reach `memory->advanceCycles` — two small advances instead of one sum —
// which moves the sub-instruction phase every lazily-synced peripheral clock
// derives from (Mockingboard/Phasor T1, the Disk II LSS, the video beam).
//
// A step-over attaches the hook; `setMode(Mode::Stopped)` drops the transient
// that armed it but deliberately does NOT re-sync (it must not take the
// lock). So after ONE step-over plus Run the machine kept a debugged CPU for
// the rest of the session. `runCpuSlice` now reconciles the two.
void testIdleHookIsDetachedOnResume()
{
    EmulationController ctrl;
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        Memory& mem = ctrl.memory();
        mem.memWrite(0x0800, 0xEA);          // NOP
        mem.memWrite(0x0801, 0x4C);          // JMP $0800
        mem.memWrite(0x0802, 0x00);
        mem.memWrite(0x0803, 0x08);
        ctrl.cpu().setProgramCounter(0x0800);
        ctrl.debugger().setTransient(0x0801, pom2::Debugger::Reason::StepOver);
        ctrl.syncDebugHook();
    }
    assert(ctrl.cpu().getDebugHook() != nullptr);

    // Stop drops the transient without re-syncing — the state the fix targets.
    ctrl.setMode(EmulationController::Mode::Stopped);
    assert(!ctrl.debugger().armed());
    assert(ctrl.cpu().getDebugHook() != nullptr &&
           "setMode is not supposed to re-sync; the case would prove nothing");

    // Resuming through the one funnel both CPU drivers use must reconcile it.
    ctrl.setMode(EmulationController::Mode::Running);
    ctrl.tickFrame();
    assert(ctrl.cpu().getDebugHook() == nullptr &&
           "an idle debug hook survived a run slice — every IRQ entry in this "
           "session is still charged as a separate advanceCycles");

    // A hook that IS armed stays attached.
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        ctrl.debugger().addBreakpoint(0x0900);
        ctrl.syncDebugHook();
    }
    ctrl.tickFrame();
    assert(ctrl.cpu().getDebugHook() != nullptr &&
           "a live breakpoint lost its hook");

    std::printf("[ OK ] an idle debug hook is detached at the next run slice\n");
}

// ── 17. A time jump drops the debugger's per-timeline transients (S15) ───
// A rewind scrub or a snapshot load restores RAM and the PC. The armed resume
// amnesty, the latched hit and the current-PC shadow all name addresses in
// the timeline that was abandoned: the amnesty silently skips the first
// breakpoint at that pc on the restored machine, and the latched hit still
// reads `stopRequested()`, so the worker parks again the instant it resumes,
// blaming a breakpoint nothing hit.
void testTimeJumpClearsDebuggerTransients()
{
    EmulationController ctrl;
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        Memory& mem = ctrl.memory();
        mem.memWrite(0x0800, 0x4C);
        mem.memWrite(0x0801, 0x00);
        mem.memWrite(0x0802, 0x08);
        ctrl.cpu().setProgramCounter(0x0800);
        ctrl.debugger().addBreakpoint(0x0800);
        ctrl.syncDebugHook();
    }

    // Run until the breakpoint latches a hit.
    ctrl.setMode(EmulationController::Mode::Running);
    ctrl.tickFrame();
    assert(ctrl.debugger().stopRequested() && "no hit to clear");

    ctrl.noteTimeJump();

    assert(!ctrl.debugger().stopRequested() &&
           "a latched hit survived the time jump — the restored machine would "
           "park again on a breakpoint it never reached");
    assert(ctrl.debugger().hasBreakpoint(0x0800) &&
           "the time jump ate a breakpoint the user placed");

    std::printf("[ OK ] a time jump clears the debugger's transients, keeps "
                "the user's breakpoints\n");
}

// ── 18. A latched hit does not wedge the machine for ever (bug hunt #4) ──
// `Debugger::onInstruction` returns true on its FIRST call while `hit_` is
// still valid — that is what makes a stop survive the chunk boundary. The
// hit was consumed by exactly two callers: `debugResume()` (the Debugger
// panel's own Run button) and `clearForTimeJump()`. Every other way the user
// resumes the machine — the toolbar Play button, Machine ▸ Run, the command
// palette, the kiosk toggle, the Rewind panel's Play, `bootFromSlot`, the CLI
// runner — calls a bare `setMode(Running)`, and no reset cleared it either.
// The result: `M6502::run` broke out with ZERO cycles spent, `runCpuSlice`
// re-parked, and the machine stayed frozen for the rest of the session with
// the toolbar showing Running.
//
// The discriminator is the CYCLE COUNTER, not the PC: the old code was not
// wrong about where it stood, it simply never moved.
void testLatchedHitDoesNotWedgeAResume()
{
    EmulationController ctrl;
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        Memory& mem = ctrl.memory();
        mem.memWrite(0x0800, 0xEA);   // NOP
        mem.memWrite(0x0801, 0x4C);   // JMP $0800
        mem.memWrite(0x0802, 0x00);
        mem.memWrite(0x0803, 0x08);
        ctrl.cpu().setProgramCounter(0x0800);
        ctrl.debugger().addBreakpoint(0x0800);
        // A SECOND breakpoint the loop never reaches. Without it the debugger
        // would be un-armed once the first is removed, `runCpuSlice` would
        // detach the hook and the stale hit could not be observed at all —
        // the case would pass on the broken code and prove nothing.
        ctrl.debugger().addBreakpoint(0x0F00);
        ctrl.syncDebugHook();
    }

    // Run into the breakpoint.
    ctrl.setMode(EmulationController::Mode::Running);
    ctrl.tickFrame();
    assert(ctrl.debugger().stopRequested() && "the breakpoint never fired");
    assert(ctrl.getMode() == EmulationController::Mode::Stopped);

    // The user deletes the breakpoint they stopped on and presses the toolbar
    // Play button — a bare setMode(Running), NOT debugResume().
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        ctrl.debugger().removeBreakpoint(0x0800);
        ctrl.syncDebugHook();
        assert(ctrl.debugger().armed() && "the $0F00 breakpoint must survive");
    }
    const uint64_t before = [&] {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        return ctrl.memory().getCycleCounter();
    }();

    ctrl.setMode(EmulationController::Mode::Running);
    ctrl.tickFrame();

    const uint64_t after = [&] {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        return ctrl.memory().getCycleCounter();
    }();
    assert(after > before + 1000 &&
           "a stale debugger hit swallowed the whole frame — Play, Run, the "
           "palette, the kiosk toggle and every reset are dead buttons");
    assert(ctrl.getMode() == EmulationController::Mode::Running &&
           "the machine re-parked on a breakpoint nothing hit");
    assert(!ctrl.debugger().stopRequested());

    // The surviving breakpoint is still a breakpoint: no amnesty leaked.
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        assert(ctrl.debugger().hasBreakpoint(0x0F00));
        ctrl.cpu().setProgramCounter(0x0F00);
        ctrl.memory().memWrite(0x0F00, 0xEA);
        ctrl.memory().memWrite(0x0F01, 0x4C);
        ctrl.memory().memWrite(0x0F02, 0x00);
        ctrl.memory().memWrite(0x0F03, 0x0F);
    }
    ctrl.tickFrame();
    assert(ctrl.debugger().stopRequested() &&
           "the fix ate a live breakpoint instead of a stale hit");
    assert(ctrl.getMode() == EmulationController::Mode::Stopped);

    std::printf("[ OK ] a latched hit does not wedge a bare resume\n");
}

}  // namespace

// ── Step Over decodes the CPU's own view, not the main-bank mirror ───────
// (bug hunt #9.) `debugStepOver` decided "is this a JSR" from peekMainRam —
// the flat main-bank mirror — while the CPU is very often fetching from
// Language-Card RAM, aux under RAMRD or a RamWorks bank. It failed both ways:
// a real JSR in LC RAM stepped INTO the call, and a $20 that only exists in
// the ROM mirror armed a transient at an address the machine never reaches,
// so Step Over became an unbounded Run.
void testStepOverDecodesTheCpuView()
{
    // A. JSR in LC RAM, LDA # in the ROM mirror: must be stepped OVER.
    {
        EmulationController ctrl;
        {
            std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
            Memory& mem = ctrl.memory();
            const uint8_t rom[] = { 0xA9, 0x00, 0xEA };
            mem.loadRomBytes(rom, 3, 0xD000);
            (void)mem.memRead(0xC083); (void)mem.memRead(0xC083);   // LC RAM, write-enabled
            mem.memWrite(0xD000, 0x20); mem.memWrite(0xD001, 0x00); mem.memWrite(0xD002, 0xD1);
            mem.memWrite(0xD003, 0xEA);
            mem.memWrite(0xD100, 0x60);
            ctrl.cpu().setProgramCounter(0xD000);
            assert(mem.peekCpuView(0xD000) == 0x20 && mem.peekMainRam(0xD000) == 0xA9);
        }
        ctrl.debugStepOver();
        assert(ctrl.debugger().hasTransient() &&
               "a JSR the CPU fetches from LC RAM was stepped INTO");
        assert(ctrl.getMode() == EmulationController::Mode::Running);
        ctrl.setMode(EmulationController::Mode::Stopped);
    }
    // B. JMP self-loop in LC RAM, JSR in the ROM mirror: a single step, and
    //    the machine must be stopped again after it.
    {
        EmulationController ctrl;
        {
            std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
            Memory& mem = ctrl.memory();
            const uint8_t rom[] = { 0x20, 0x00, 0xD1 };
            mem.loadRomBytes(rom, 3, 0xD000);
            (void)mem.memRead(0xC083); (void)mem.memRead(0xC083);
            mem.memWrite(0xD000, 0x4C); mem.memWrite(0xD001, 0x00); mem.memWrite(0xD002, 0xD0);
            ctrl.cpu().setProgramCounter(0xD000);
            assert(mem.peekCpuView(0xD000) == 0x4C && mem.peekMainRam(0xD000) == 0x20);
        }
        ctrl.debugStepOver();
        assert(!ctrl.debugger().hasTransient() &&
               "a $20 that exists only in the ROM mirror armed a transient");
        ctrl.tickFrame();
        assert(ctrl.getMode() == EmulationController::Mode::Stopped &&
               "Step Over on a non-JSR ran the machine away");
    }
    // C. JSR in AUX under RAMRD.
    {
        EmulationController ctrl;
        {
            std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
            Memory& mem = ctrl.memory();
            mem.setIIEMode(true);
            mem.memWrite(0xC005, 0);      // RAMWRT
            mem.memWrite(0xC003, 0);      // RAMRD
            mem.memWrite(0x3000, 0x20); mem.memWrite(0x3001, 0x00); mem.memWrite(0x3002, 0x31);
            mem.memWrite(0x3100, 0x60);
            ctrl.cpu().setProgramCounter(0x3000);
            assert(mem.peekCpuView(0x3000) == 0x20 && mem.peekMainRam(0x3000) != 0x20);
        }
        ctrl.debugStepOver();
        assert(ctrl.debugger().hasTransient() && "a JSR in aux was stepped INTO");
        ctrl.setMode(EmulationController::Mode::Stopped);
    }
    std::printf("  ok: Step Over decodes the CPU view (LC RAM, aux)\n");
}

// ── A reset drops the latched stop, so a breakpoint on the entry fires ───
// (bug hunt #9.) `Debugger::hit_` survived every reset verb, so the next Run
// consumed it through debugResume() — a one-instruction amnesty at the
// POST-RESET pc. "Break at the entry, then hit Reset" skipped that
// breakpoint, and missed it outright when the entry runs once.
void testResetClearsTheLatchedStop()
{
    auto arm = [](EmulationController& ctrl) {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        Memory& mem = ctrl.memory();
        const uint8_t vec[2] = { 0x00, 0x09 };
        mem.loadRomBytes(vec, 2, 0xFFFC);
        for (int i = 0; i < 8; ++i) mem.memWrite(0x0900 + i, 0xEA);
        mem.memWrite(0x0908, 0x4C); mem.memWrite(0x0909, 0x00); mem.memWrite(0x090A, 0x0A);
        mem.memWrite(0x0A00, 0x4C); mem.memWrite(0x0A01, 0x00); mem.memWrite(0x0A02, 0x0A);
        mem.memWrite(0x0800, 0xEA);
        mem.memWrite(0x0801, 0x4C); mem.memWrite(0x0802, 0x00); mem.memWrite(0x0803, 0x08);
        ctrl.cpu().setProgramCounter(0x0800);
        ctrl.debugger().addBreakpoint(0x0800);
        ctrl.debugger().addBreakpoint(0x0900);
        ctrl.syncDebugHook();
    };
    struct Verb { const char* name; void (*fn)(EmulationController&); };
    const Verb verbs[] = {
        { "hardReset",    [](EmulationController& c) { c.hardReset(); } },
        { "softReset",    [](EmulationController& c) { c.softReset(); } },
        { "coldBoot",     [](EmulationController& c) { c.coldBoot(); } },
        { "bootFromSlot", [](EmulationController& c) { (void)c.bootFromSlot(6); } },
    };
    for (const Verb& v : verbs) {
        EmulationController ctrl;
        arm(ctrl);
        ctrl.setMode(EmulationController::Mode::Running);
        ctrl.tickFrame();
        assert(ctrl.debugger().stopRequested() && ctrl.debugger().lastHit().pc == 0x0800);
        v.fn(ctrl);
        if (ctrl.debugger().stopRequested()) {
            std::printf("  %s left the previous stop latched\n", v.name);
            assert(false && "a reset must drop the latched hit");
        }
        arm(ctrl);
        ctrl.cpu().setProgramCounter(0x0900);   // where the reset vector points
        ctrl.setMode(EmulationController::Mode::Running);
        ctrl.tickFrame();
        if (ctrl.getMode() != EmulationController::Mode::Stopped ||
            ctrl.debugger().lastHit().pc != 0x0900 ||
            ctrl.debugger().lastHit().reason != pom2::Debugger::Reason::Breakpoint) {
            std::printf("  %s: the breakpoint on the reset entry was skipped (pc=$%04X)\n",
                        v.name, ctrl.cpu().getProgramCounter());
            assert(false && "the post-reset amnesty ate the entry breakpoint");
        }
    }
    std::printf("  ok: every reset verb drops the latched stop\n");
}

// Inline parameters deliberately move the return address, and the callee
// temporarily empties the stack while doing so. Neither PC+3 nor SP equality
// alone is a valid step-over implementation.
void testStepOverInlineParameters()
{
    for (const uint8_t stack : { uint8_t{0xFF}, uint8_t{0x01} }) {
        EmulationController ctrl;
        {
            auto st = ctrl.lockState();
            const uint8_t caller[] = {0x20, 0x00, 0x09, 0x00, 0x00, 0x00, 0xA9, 0xEE};
            // PLA/TAX/PLA/TAY temporarily restore SP. Add 3 to the return
            // address with carry, then push it back and call a nested RTS.
            const uint8_t callee[] = {
                0x68, 0x18, 0x69, 0x03, 0xAA, 0x68, 0x69, 0x00,
                0x48, 0x8A, 0x48, 0x20, 0x20, 0x09, 0x60
            };
            for (size_t i = 0; i < sizeof(caller); ++i) st.memory().memWrite(0x0800 + i, caller[i]);
            for (size_t i = 0; i < sizeof(callee); ++i) st.memory().memWrite(0x0900 + i, callee[i]);
            st.memory().memWrite(0x0920, 0xE6); // INC $40
            st.memory().memWrite(0x0921, 0x40);
            st.memory().memWrite(0x0922, 0x60);
            st.memory().memWrite(0x0040, 0);
            st.cpu().setProgramCounter(0x0800);
            st.cpu().setStackPointer(stack);
        }
        ctrl.debugStepOver();
        ctrl.tickFrame();
        auto st = ctrl.lockState();
        assert(ctrl.getMode() == EmulationController::Mode::Stopped);
        if (st.cpu().getProgramCounter() != 0x0806)
            std::fprintf(stderr, "inline step: initial SP=%02X PC=%04X SP=%02X hit=%d\n",
                         stack, st.cpu().getProgramCounter(), st.cpu().getStackPointer(),
                         static_cast<int>(ctrl.debugger().lastHit().reason));
        assert(st.cpu().getProgramCounter() == 0x0806);
        assert(st.cpu().getStackPointer() == stack);
        assert(st.memory().peekCpuView(0x40) == 1);
        assert(ctrl.debugger().lastHit().reason == pom2::Debugger::Reason::StepOver);
    }
}

// Bug hunt 2026-10-23: three ways a step landed in the wrong place.
void testStepEndsAtTheOuterReturn()
{
    // 1. The inline-string idiom: the callee pops its return address
    //    (SP back at the caller's level), CALLS a subroutine, then pushes the
    //    adjusted address and returns. The nested RTS looked like the outer
    //    one, and F8 stopped inside the callee.
    {
        EmulationController ctrl;
        {
            auto st = ctrl.lockState();
            const uint8_t caller[] = {0x20, 0x00, 0x09, 0x00, 0xA9, 0xEE};   // JSR; .byte 0; LDA
            const uint8_t callee[] = {0x68, 0xAA, 0x68, 0xA8,                 // PLA TAX PLA TAY
                                      0x20, 0x20, 0x09,                       // JSR $0920
                                      0x98, 0x48, 0x8A, 0x18, 0x69, 0x01, 0x48, 0x60};
            for (size_t i = 0; i < sizeof caller; ++i) st.memory().memWrite(0x0800 + i, caller[i]);
            for (size_t i = 0; i < sizeof callee; ++i) st.memory().memWrite(0x0900 + i, callee[i]);
            st.memory().memWrite(0x0920, 0xE6); st.memory().memWrite(0x0921, 0x40);
            st.memory().memWrite(0x0922, 0x60);
            st.memory().memWrite(0x0040, 0);
            st.cpu().setProgramCounter(0x0800);
            st.cpu().setStackPointer(0xFF);
        }
        ctrl.debugStepOver();
        ctrl.tickFrame();
        auto st = ctrl.lockState();
        assert(st.cpu().getProgramCounter() == 0x0804 && "step over stopped inside the callee");
        assert(st.cpu().getStackPointer() == 0xFF);
        assert(st.memory().peekCpuView(0x40) == 1);
    }
    // 2. Step Out from inside a routine that saved a register (PHA): its RTS
    //    pops from one byte higher than SP+2, was never matched, and the
    //    machine ran on.
    {
        EmulationController ctrl;
        {
            auto st = ctrl.lockState();
            const uint8_t prog[] = {0x20, 0x00, 0x09, 0xEA, 0x4C, 0x04, 0x08};  // JSR; NOP; JMP *
            for (size_t i = 0; i < sizeof prog; ++i) st.memory().memWrite(0x0800 + i, prog[i]);
            const uint8_t routine[] = {0x48, 0xEA, 0x68, 0x60};                 // PHA NOP PLA RTS
            for (size_t i = 0; i < sizeof routine; ++i) st.memory().memWrite(0x0900 + i, routine[i]);
            st.memory().memWrite(0x01FF, 0x08); st.memory().memWrite(0x01FE, 0x02);  // return $0802
            st.memory().memWrite(0x01FD, 0x55);                                     // the saved A
            st.cpu().setProgramCounter(0x0901);                                     // after the PHA
            st.cpu().setStackPointer(0xFC);
        }
        ctrl.debugStepOut();
        ctrl.tickFrame();
        auto st = ctrl.lockState();
        assert(ctrl.getMode() == EmulationController::Mode::Stopped && "step out ran on");
        assert(st.cpu().getProgramCounter() == 0x0803);
        assert(ctrl.debugger().lastHit().reason == pom2::Debugger::Reason::StepOut);
    }
    // 3. A step-over that stops on an address which also has a breakpoint:
    //    the next Run must run, not stop there again having executed nothing.
    {
        EmulationController ctrl;
        {
            auto st = ctrl.lockState();
            const uint8_t prog[] = {0x20, 0x00, 0x09, 0xE6, 0x41, 0x4C, 0x05, 0x08};  // JSR; INC $41; JMP *
            for (size_t i = 0; i < sizeof prog; ++i) st.memory().memWrite(0x0800 + i, prog[i]);
            st.memory().memWrite(0x0900, 0x60);
            st.memory().memWrite(0x0041, 0);
            st.cpu().setProgramCounter(0x0800);
            st.cpu().setStackPointer(0xFF);
            ctrl.debugger().addBreakpoint(0x0803);
            ctrl.syncDebugHook();
        }
        ctrl.debugStepOver();
        ctrl.tickFrame();
        assert(ctrl.debugger().lastHit().pc == 0x0803);
        { auto st = ctrl.lockState(); ctrl.debugResume(); }
        ctrl.setMode(EmulationController::Mode::Running);
        ctrl.tickFrame();
        auto st = ctrl.lockState();
        assert(st.memory().peekCpuView(0x41) == 1 && "Run after a step stopped at once");
    }
}

void testStepOverReturnInterrupt()
{
    Memory mem;
    M6502 cpu(&mem);
    pom2::Debugger dbg;
    mem.memWrite(0x0800, 0x20); mem.memWrite(0x0801, 0x00); mem.memWrite(0x0802, 0x09);
    mem.memWrite(0x0900, 0x60);
    mem.memWrite(0x0A00, 0x40); // NMI handler: RTI
    const uint8_t vector[] = {0x00, 0x0A};
    mem.loadRomBytes(vector, 2, 0xFFFA);
    cpu.setProgramCounter(0x0800);
    cpu.setStackPointer(0xFF);
    dbg.setStepOver(cpu, mem);
    cpu.setDebugHook(&dbg);
    cpu.run(6); // JSR
    cpu.setNMI(); // Interrupt before the outer RTS really executes.
    cpu.run(100);
    assert(dbg.stopRequested());
    assert(cpu.getProgramCounter() == 0x0803);
    assert(cpu.getStackPointer() == 0xFF);
}

// A routine that leaves by RTI (bug hunt 2026-11-18): ProDOS 8's MLI pulls
// the return address, pushes it back adjusted with a P byte and RTIs, so the
// outer return of `JSR $BF00` is no RTS and Step Over ran away on every MLI
// call.
void testStepOverRoutineLeavingByRti()
{
    Memory mem;
    M6502 cpu(&mem);
    pom2::Debugger dbg;
    mem.memWrite(0x0800, 0x20); mem.memWrite(0x0801, 0x00); mem.memWrite(0x0802, 0x09);
    mem.memWrite(0x0803, 0x4C); mem.memWrite(0x0804, 0x03); mem.memWrite(0x0805, 0x08);
    // PLA TAX PLA PHA TXA CLC ADC #1 PHA PHP RTI
    const uint8_t callee[] = {0x68, 0xAA, 0x68, 0x48, 0x8A, 0x18, 0x69, 0x01, 0x48, 0x08, 0x40};
    for (std::size_t i = 0; i < sizeof callee; ++i)
        mem.memWrite(static_cast<uint16_t>(0x0900 + i), callee[i]);
    cpu.setProgramCounter(0x0800);
    cpu.setStackPointer(0xFF);
    dbg.setStepOver(cpu, mem);
    cpu.setDebugHook(&dbg);
    cpu.run(1000);
    assert(dbg.stopRequested() && "Step Over ran away over a routine that leaves by RTI");
    assert(cpu.getProgramCounter() == 0x0803);
    assert(cpu.getStackPointer() == 0xFF);
}

// Step Out begun at the ENTRY of an inline-parameter routine: it pops its
// return address, pushes the adjusted one and leaves by RTS. That RTS pops
// bytes the routine itself pushed, from a level the stack already reached —
// exactly what an RTS used as a jump does after a pop, so a rule that
// refuses the second ("above the highest level seen") loses this return and
// the step runs on to the caller's caller. Pinned so the known hole on the
// other side (Debugger.cpp, onInstruction) is not closed at this one's cost.
void testStepOutOfAnInlineParameterRoutine()
{
    Memory mem;
    M6502 cpu(&mem);
    pom2::Debugger dbg;
    // $0800: JSR $0900 ; .byte 0 ; $0804: JMP $0804
    const uint8_t caller[] = {0x20, 0x00, 0x09, 0x00, 0x4C, 0x04, 0x08};
    // PLA TAX PLA TAY TYA PHA TXA CLC ADC #1 PHA RTS
    const uint8_t callee[] = {0x68, 0xAA, 0x68, 0xA8, 0x98, 0x48,
                              0x8A, 0x18, 0x69, 0x01, 0x48, 0x60};
    for (std::size_t i = 0; i < sizeof caller; ++i)
        mem.memWrite(static_cast<uint16_t>(0x0800 + i), caller[i]);
    for (std::size_t i = 0; i < sizeof callee; ++i)
        mem.memWrite(static_cast<uint16_t>(0x0900 + i), callee[i]);
    mem.memWrite(0x01FF, 0x08); mem.memWrite(0x01FE, 0x02);      // the JSR's push
    cpu.setProgramCounter(0x0900);
    cpu.setStackPointer(0xFD);
    dbg.setStepOut(cpu, mem);
    cpu.setDebugHook(&dbg);
    cpu.run(1000);
    assert(dbg.stopRequested() && dbg.lastHit().reason == pom2::Debugger::Reason::StepOut &&
           "Step Out ran away over an inline-parameter return");
    assert(cpu.getProgramCounter() == 0x0804);
    assert(cpu.getStackPointer() == 0xFF);
}

// The other reading of the same SP trace: the step begins BELOW the entry
// level (registers pushed), and the routine jumps through PHA PHA RTS. With
// one byte pushed the popped address lies partly below the start, with two
// it overwrites what were saved registers — neither is the return, and Step
// Out used to stop at the dispatch target, still inside the routine (bug
// hunt 2026-11-18, deferred then fixed by what the stack held at the start).
void testStepOutThroughADispatchAfterPushes()
{
    for (const int pushes : { 1, 2 }) {
        Memory mem;
        M6502 cpu(&mem);
        pom2::Debugger dbg;
        // $0800: JSR $0900 ; $0803: JMP $0803
        const uint8_t caller[] = {0x20, 0x00, 0x09, 0x4C, 0x03, 0x08};
        // (stopped here, registers already pushed) PLA [PLA]
        // LDA #$09 PHA LDA #$7F PHA RTS  → $0980: RTS (the real return)
        std::vector<uint8_t> callee;
        for (int i = 0; i < pushes; ++i) callee.push_back(0x68);
        for (const uint8_t b : {0xA9, 0x09, 0x48, 0xA9, 0x7F, 0x48, 0x60}) callee.push_back(b);
        for (std::size_t i = 0; i < sizeof caller; ++i)
            mem.memWrite(static_cast<uint16_t>(0x0800 + i), caller[i]);
        for (std::size_t i = 0; i < callee.size(); ++i)
            mem.memWrite(static_cast<uint16_t>(0x0900 + i), callee[i]);
        mem.memWrite(0x0980, 0x60);
        mem.memWrite(0x01FF, 0x08); mem.memWrite(0x01FE, 0x02);      // the JSR's push
        // The saved registers: values that do not follow a JSR.
        mem.memWrite(0x01FD, 0x12); mem.memWrite(0x01FC, 0x34);
        cpu.setProgramCounter(0x0900);
        cpu.setStackPointer(static_cast<uint8_t>(0xFD - pushes));
        dbg.setStepOut(cpu, mem);
        cpu.setDebugHook(&dbg);
        cpu.run(1000);
        assert(dbg.stopRequested() && dbg.lastHit().reason == pom2::Debugger::Reason::StepOut);
        assert(cpu.getProgramCounter() == 0x0803 && "Step Out stopped at the dispatch target");
        assert(cpu.getStackPointer() == 0xFF);
    }
}

// The interrupt taken AT the stepped JSR, before it runs (bug hunt
// 2026-11-01): onInstruction saw the JSR, the step entered the handler
// instead, and on the way back the JSR was counted as a NESTED call — its
// callee's RTS was then never the return, and Step Over ran away.
void testStepOverInterruptAtTheJsr()
{
    for (const bool nmi : { true, false }) {
        Memory mem;
        M6502 cpu(&mem);
        pom2::Debugger dbg;
        mem.memWrite(0x0800, 0x20); mem.memWrite(0x0801, 0x00); mem.memWrite(0x0802, 0x09);
        mem.memWrite(0x0803, 0x4C); mem.memWrite(0x0804, 0x03); mem.memWrite(0x0805, 0x08);
        mem.memWrite(0x0900, 0x60);
        mem.memWrite(0x0A00, 0x40); // handler: RTI
        const uint8_t vectors[] = {0x00, 0x0A, 0x00, 0x00, 0x00, 0x0A};
        mem.loadRomBytes(vectors, 6, 0xFFFA);
        cpu.setProgramCounter(0x0800);
        cpu.setStackPointer(0xFF);
        cpu.setStatusRegister(0x20);                 // I clear
        dbg.setStepOver(cpu, mem);
        cpu.setDebugHook(&dbg);
        if (nmi) cpu.setNMI();
        else     cpu.setIrqLine(M6502::IRQ_SRC_SLOT1, true);
        cpu.run(7);                                  // the entry, not the JSR
        if (!nmi) cpu.setIrqLine(M6502::IRQ_SRC_SLOT1, false);
        cpu.run(1000);
        assert(dbg.stopRequested() && "Step Over ran away after an interrupt at its JSR");
        assert(cpu.getProgramCounter() == 0x0803);
        assert(cpu.getStackPointer() == 0xFF);
    }
}

void testConditionalBreakpointsAndSymbols()
{
    Memory mem;
    M6502 cpu(&mem);
    pom2::Debugger dbg;
    mem.memWrite(0x0800, 0xE8); // INX; JMP $0800
    mem.memWrite(0x0801, 0x4C); mem.memWrite(0x0802, 0x00); mem.memWrite(0x0803, 0x08);
    cpu.setProgramCounter(0x0800);
    cpu.setXRegister(0);
    dbg.addConditionalBreakpoint(0x0800,
        {pom2::Debugger::Register::X, pom2::Debugger::Compare::Equal, 3}, cpu);
    cpu.setDebugHook(&dbg);
    cpu.run(1000);
    assert(dbg.stopRequested() && cpu.getXRegister() == 3);
    assert(cpu.getProgramCounter() == 0x0800);
    using D = pom2::Debugger;
    const D::Compare comparisons[] = {D::Compare::Equal, D::Compare::NotEqual,
        D::Compare::Less, D::Compare::LessEqual, D::Compare::Greater, D::Compare::GreaterEqual};
    for (const auto comparison : comparisons) {
        for (uint16_t value = 2; value <= 4; ++value) {
            dbg.clearForTimeJump();
            dbg.addConditionalBreakpoint(0x0800, {D::Register::X, comparison, value}, cpu);
            const bool expected = comparison == D::Compare::Equal ? 3 == value :
                comparison == D::Compare::NotEqual ? 3 != value :
                comparison == D::Compare::Less ? 3 < value :
                comparison == D::Compare::LessEqual ? 3 <= value :
                comparison == D::Compare::Greater ? 3 > value : 3 >= value;
            assert(dbg.onInstruction(0x0800) == expected);
        }
    }
    dbg.clearForTimeJump();
    dbg.addConditionalBreakpoint(0x0800, {D::Register::X, D::Compare::Equal, 1, 1}, cpu);
    assert(dbg.onInstruction(0x0800));
    dbg.addBreakpoint(0x0800);
    assert(dbg.conditions().empty());
    dbg.addConditionalBreakpoint(0x0800, {}, cpu);
    dbg.removeBreakpoint(0x0800);
    assert(dbg.conditions().empty() && !dbg.armed());
    pom2::DebuggerSymbols symbols;
    std::string error;
    assert(symbols.load("0800 START\nal 000900 .callee\nEND = $0A00\nLAST EQU 2816 ; comment\n", error));
    uint16_t address = 0;
    assert(symbols.size() == 4);
    assert(symbols.resolve("START", address) && address == 0x0800);
    assert(symbols.resolve(".callee", address) && address == 0x0900);
    assert(symbols.resolve("$1234", address) && address == 0x1234);
    assert(symbols.label(0x0A00) == "END");
    assert(!symbols.load("al 010000 .banked", error));
    {
        pom2::DebuggerSymbols first, second, combined;
        assert(first.load("start = $0800\nzp = $40\n", error));
        assert(second.load("start = $0900\nother = $40\nloop = $0903\n", error));
        assert(combined.merge(first) == 0 && combined.merge(second) == 2);
        assert(combined.label(0x40) == "zp" && combined.label(0x900).empty());
        assert(combined.label(0x903) == "loop" && combined.names().at("start").addr == 0x800);
        assert(combined.names().at("other").addr == 0x40);
    }
    { pom2::DebuggerSymbols vice; assert(vice.load("al C:09ae .vice\n", error) && vice.label(0x09AE) == ".vice"); }
    assert(symbols.size() == 4 && symbols.label(0x0800) == "START");
    assert(symbols.load("0800 START\n0801 START", error) && symbols.label(0x0801).empty()); // list: first kept
    assert(!symbols.load("START = $0800\nSTART = $0801", error) && "an assignment still refuses");
    assert(!symbols.resolve("10000", address));
    assert(!symbols.resolve("0800garbage", address));
}

void testStepOverRecursiveReturn()
{
    EmulationController ctrl;
    {
        auto st = ctrl.lockState();
        const uint8_t caller[] = {0x20, 0x00, 0x09, 0x60};
        const uint8_t callee[] = {0xCA, 0xF0, 0x04, 0x20, 0x00, 0x08, 0x60};
        for (size_t n = 0; n < sizeof(caller); ++n) st.memory().memWrite(0x0800 + n, caller[n]);
        for (size_t n = 0; n < sizeof(callee); ++n) st.memory().memWrite(0x0900 + n, callee[n]);
        st.memory().memWrite(0x0907, 0x60);
        st.cpu().setProgramCounter(0x0800);
        st.cpu().setStackPointer(0xFF);
        st.cpu().setXRegister(2);
    }
    ctrl.debugStepOver();
    ctrl.tickFrame();
    auto st = ctrl.lockState();
    assert(ctrl.getMode() == EmulationController::Mode::Stopped);
    assert(st.cpu().getProgramCounter() == 0x0803 && st.cpu().getStackPointer() == 0xFF);
    assert(st.cpu().getXRegister() == 0);
}

// An IRQ step runs nothing at the interrupted PC: the hook hears an
// interrupt entry, not a completed instruction (the profiler used to count a
// visit and 7 cycles to an instruction that had not run, and history logged
// it), and the instruction is reported once, after RTI, when it does run.
void testInterruptEntryIsNotAStep()
{
    struct Recorder final : M6502DebugHook {
        int steps = 0, entries = 0; uint16_t enteredFrom = 0, stepPc = 0; int entryCycles = 0;
        bool onInstruction(uint16_t) override { return false; }
        void onStepCompleted(const M6502&, uint16_t pc, int) override { ++steps; stepPc = pc; }
        void onInterruptEntered(const M6502&, uint16_t pc, int c) override
        { ++entries; enteredFrom = pc; entryCycles = c; }
    } rec;
    Memory mem;
    M6502 cpu(&mem);
    mem.memWrite(0x0800, 0xEA);
    cpu.setProgramCounter(0x0800);
    cpu.setStatusRegister(0x20);                 // I clear
    cpu.setDebugHook(&rec);
    cpu.setIrqLine(M6502::IRQ_SRC_LEGACY, true);
    cpu.run(1);                                  // one step: the IRQ entry
    assert(rec.entries == 1 && rec.enteredFrom == 0x0800 && rec.entryCycles == 7);
    assert(rec.steps == 0 && "the NOP at $0800 did not run");
    cpu.setDebugHook(nullptr);
    std::puts("  ok: an interrupt entry is reported as such, not as a step");
}

// The entry's 7 cycles belong to the handler in the HANDLER's bank. Keyed by
// the interrupted instruction's bank (aux here), they went to a phantom
// zero-visit row and the ROM handler's row showed 2 cycles instead of 9.
void testInterruptEntryUsesTheHandlersBank()
{
    Memory mem;
    M6502 cpu(&mem);
    mem.setIIEMode(true);
    const uint8_t rom[] = { 0xEA, 0x4C, 0x01, 0xFA };   // $FA00: NOP / JMP $FA01
    mem.loadRomBytes(rom, sizeof rom, 0xFA00);
    const uint8_t vec[2] = { 0x00, 0xFA };
    mem.loadRomBytes(vec, 2, 0xFFFE);
    mem.memWrite(0xC005, 0);                             // RAMWRT
    mem.memWrite(0xC003, 0);                             // RAMRD
    mem.memWrite(0x3000, 0xEA);
    cpu.setProgramCounter(0x3000);
    cpu.setStatusRegister(0x20);                         // I clear
    pom2::Debugger dbg;
    dbg.setMemory(&mem);
    dbg.setProfiling(true);
    cpu.setDebugHook(&dbg);
    cpu.setIrqLine(M6502::IRQ_SRC_LEGACY, true);
    cpu.run(9);                       // cycles: the 7-cycle entry, then the NOP
    cpu.setDebugHook(nullptr);
    const auto profile = dbg.profile();
    bool found = false;
    for (const auto& e : profile)
        if (e.pc == 0xFA00) {
            found = true;
            assert(e.visits == 1 && e.cycles == 9 &&
                   "the IRQ entry's 7 cycles land on the handler's own row");
        }
    assert(found);
    std::puts("  ok: an interrupt entry is filed under the handler's bank");
}

void testProfilerHistoryAndStepOut()
{
    Memory mem;
    M6502 cpu(&mem);
    pom2::Debugger dbg;
    mem.memWrite(0x0800, 0xEA);
    mem.memWrite(0x0801, 0x4C); mem.memWrite(0x0802, 0x00); mem.memWrite(0x0803, 0x08);
    cpu.setProgramCounter(0x0800);
    dbg.setProfiling(true);
    dbg.setHistoryEnabled(true);
    assert(dbg.armed());
    cpu.setDebugHook(&dbg);
    assert(cpu.run(500) == 500);
    const auto profile = dbg.profile();
    assert(profile.size() == 2);
    assert(profile[0].pc == 0x0801 && profile[0].visits == 100 && profile[0].cycles == 300);
    assert(profile[1].pc == 0x0800 && profile[1].visits == 100 && profile[1].cycles == 200);
    assert(dbg.history().size() == 200);
    cpu.run(1000);
    auto history = dbg.history();
    assert(history.size() == 256 && history.back().pc == 0x0801 && history.back().nextPc == 0x0800);
    for (size_t i = 1; i < history.size(); ++i)
        assert(history[i - 1].nextPc == history[i].pc);
    dbg.addBreakpoint(0x0800);
    const auto before = dbg.profile();
    assert(cpu.run(100) == 0);
    assert(dbg.profile()[0].visits == before[0].visits); // stopped instructions are not counted
    dbg.clearForTimeJump();
    assert(dbg.history().empty() && dbg.profile().empty());
    dbg.clearBreakpoints();
    dbg.setProfiling(false); dbg.setHistoryEnabled(false);
    assert(!dbg.armed());

    EmulationController ctrl;
    {
        auto st = ctrl.lockState();
        const uint8_t code[] = {0x20, 0x00, 0x09, 0xEA};
        for (size_t n = 0; n < sizeof(code); ++n) st.memory().memWrite(0x0800 + n, code[n]);
        st.memory().memWrite(0x0900, 0xE8); st.memory().memWrite(0x0901, 0x60);
        st.cpu().setProgramCounter(0x0800);
        st.cpu().setStackPointer(0xFF);
        st.cpu().setXRegister(0);
        st.cpu().run(6);
        assert(st.cpu().getProgramCounter() == 0x0900);
    }
    ctrl.debugStepOut();
    ctrl.tickFrame();
    auto st = ctrl.lockState();
    assert(ctrl.getMode() == EmulationController::Mode::Stopped);
    assert(st.cpu().getProgramCounter() == 0x0803 && st.cpu().getXRegister() == 1);
    assert(ctrl.debugger().lastHit().reason == pom2::Debugger::Reason::StepOut);
}

#include "debugger_instruction_cases.h"

#include "debugger_banks_cases.h"
#include "debugger_cc65_cases.h"
#include "debugger_gates_cases.h"
#include "debugger_audit_cases.h"

static void testBreakpointAfterDmaRelease()
{
    struct ReleasingCard final : SlotPeripheral {
        bool active = true;
        std::string_view name() const override { return "DMA release test"; }
        bool dmaActive() const override { return active; }
        int dmaRun(int) override { active = false; return 1; }
    };
    EmulationController ctrl(AudioDevice::OutputMode::Offline);
    auto card = std::make_unique<ReleasingCard>();
    auto* dma = card.get();
    {
        auto state = ctrl.lockState();
        state.memory().writeRamUnchecked(0x0800, 0xE8); // INX must not execute.
        state.memory().writeRamUnchecked(0x0801, 0x4C); // JMP $0801
        state.memory().writeRamUnchecked(0x0802, 0x01);
        state.memory().writeRamUnchecked(0x0803, 0x08);
        state.cpu().setProgramCounter(0x0800);
        state.cpu().setXRegister(0);
        state.memory().slotBus().plug(4, std::move(card));
        ctrl.debugger().addBreakpoint(0x0800);
        ctrl.syncDebugHook();
    }
    ctrl.setCyclesPerFrame(4096);
    ctrl.setMode(EmulationController::Mode::Running);
    ctrl.tickFrame();
    assert(ctrl.getMode() == EmulationController::Mode::Stopped);
    assert(ctrl.cpu().getProgramCounter() == 0x0800);
    assert(ctrl.cpu().getXRegister() == 0);
    assert(ctrl.debugger().lastHit().reason == pom2::Debugger::Reason::Breakpoint);

    // Toolbar Run must consume the latched hit even when DMA hands back
    // the bus in the first slice of the resumed frame.
    dma->active = true;
    ctrl.setMode(EmulationController::Mode::Running);
    ctrl.tickFrame();
    assert(ctrl.getMode() == EmulationController::Mode::Running);
    assert(ctrl.cpu().getProgramCounter() == 0x0801);
    assert(ctrl.cpu().getXRegister() == 1);
    assert(!ctrl.debugger().stopRequested());

    // Cancelling the last transient must also detach the CPU hook on hand-back.
    {
        auto state = ctrl.lockState();
        ctrl.debugger().clearBreakpoints();
        ctrl.debugger().setTransient(0x0900, pom2::Debugger::Reason::RunToCursor);
        ctrl.syncDebugHook();
    }
    ctrl.setMode(EmulationController::Mode::Stopped);
    dma->active = true;
    ctrl.setMode(EmulationController::Mode::Running);
    ctrl.tickFrame();
    assert(!ctrl.cpu().getDebugHook());
}

// A watch hit the DMA card's processor makes (the SoftCard Z80 reads and
// writes through Memory::memRead/memWrite) stops the machine. It stayed
// latched while the card held the bus, and on the hand-back the stale-hit
// reconcile ate it as one from an earlier stop (bug hunt 2026-11-07). The
// hit names the bus master: the parked 6502's PC did not write.
static void testWatchHitByTheBusMaster()
{
    struct WritingCard final : SlotPeripheral {
        Memory* mem = nullptr;
        bool active = true, release = false;
        int runs = 0, executed = 0;   // a coprocessor's shape: an "instruction" a cycle, the watched write first
        std::string_view name() const override { return "DMA watch test"; }
        bool dmaActive() const override { return active; }
        int dmaRun(int cycles) override { ++runs; active = !release; const int n = release ? 1 : cycles;
          for (int i = 0; i < n; ++i, ++executed) mem->memWrite(executed ? uint16_t(0x2000 + (executed & 0xFF)) : 0x0040, 0x5A);
          return n; }
    };
    for (const bool release : { false, true }) {
        EmulationController ctrl(AudioDevice::OutputMode::Offline);
        auto card = std::make_unique<WritingCard>();
        auto* dma = card.get();
        {
            auto state = ctrl.lockState();
            dma->mem = &state.memory();
            dma->release = release;
            state.memory().writeRamUnchecked(0x0800, 0x4C);   // JMP *
            state.memory().writeRamUnchecked(0x0801, 0x00);
            state.memory().writeRamUnchecked(0x0802, 0x08);
            state.cpu().setProgramCounter(0x0800);
            state.memory().slotBus().plug(4, std::move(card));
            ctrl.debugger().setWatchpoint(0x0040, pom2::Debugger::Write);
            ctrl.syncDebugHook();
        }
        ctrl.setCyclesPerFrame(4 * 4096);
        ctrl.setMode(EmulationController::Mode::Running);
        ctrl.tickFrame();
        assert(ctrl.getMode() == EmulationController::Mode::Stopped &&
               "a watch hit by the bus master did not stop the machine");
        const auto hit = ctrl.debugger().lastHit();
        assert(hit.reason == pom2::Debugger::Reason::WatchWrite);
        assert(hit.addr == 0x0040 && hit.value == 0x5A && hit.busMaster);
        assert(dma->runs == 1 && dma->executed == 1 && "the bus master ran on past the instruction that hit");
    }
}

// Step Out from inside an interrupt handler (bug hunt 2026-11-07): only RTS
// was a return, so the handler's RTI was not, and over a top-level JMP loop
// Step Out became an unbounded Run.
static void testStepOutOfAnInterruptHandler()
{
    EmulationController ctrl;
    {
        auto st = ctrl.lockState();
        const uint8_t loop[] = {0x4C, 0x00, 0x08}, handler[] = {0xEA, 0xEA, 0x40};  // JMP * / NOP NOP RTI
        for (size_t i = 0; i < 3; ++i) { st.memory().memWrite(0x0800 + i, loop[i]); st.memory().memWrite(0x0A00 + i, handler[i]); }
        st.memory().memWrite(0x01FF, 0x08); st.memory().memWrite(0x01FE, 0x00);  // return $0800
        st.memory().memWrite(0x01FD, 0x24);                                     // P, I set
        st.cpu().setProgramCounter(0x0A01);                                     // stopped inside
        st.cpu().setStackPointer(0xFC);
    }
    ctrl.debugStepOut();
    ctrl.tickFrame();
    auto st = ctrl.lockState();
    assert(ctrl.getMode() == EmulationController::Mode::Stopped && "step out of a handler ran on");
    assert(st.cpu().getProgramCounter() == 0x0800 && st.cpu().getStackPointer() == 0xFF);
    assert(ctrl.debugger().lastHit().reason == pom2::Debugger::Reason::StepOut);
}

// The other side of that rule: an IRQ taken INSIDE the routine being stepped
// out of is a nested frame, and its RTI is not the return — here the routine
// has pulled above where the step began, so the RTI "returned above" it.
static void testStepOutIgnoresANestedHandlersRti()
{
    Memory mem;
    M6502 cpu(&mem);
    pom2::Debugger dbg;
    mem.memWrite(0x0800, 0x20); mem.memWrite(0x0801, 0x00); mem.memWrite(0x0802, 0x09);
    mem.memWrite(0x0803, 0x4C); mem.memWrite(0x0804, 0x03); mem.memWrite(0x0805, 0x08);
    const uint8_t routine[] = {0x48, 0xEA, 0x68, 0xEA, 0x60};   // PHA NOP PLA NOP RTS
    for (size_t i = 0; i < sizeof routine; ++i) mem.memWrite(0x0900 + i, routine[i]);
    mem.memWrite(0x0A00, 0x40);                                  // handler: RTI
    const uint8_t vectors[] = {0x00, 0x0A};
    mem.loadRomBytes(vectors, 2, 0xFFFE);
    mem.memWrite(0x01FF, 0x08); mem.memWrite(0x01FE, 0x02);      // return $0803
    mem.memWrite(0x01FD, 0x55);                                  // the saved A
    cpu.setProgramCounter(0x0901);                               // after the PHA
    cpu.setStackPointer(0xFC);
    cpu.setStatusRegister(0x20);                                 // I clear
    dbg.setStepOut(cpu, mem);
    cpu.setDebugHook(&dbg);
    cpu.run(2);                                                  // NOP
    cpu.run(4);                                                  // PLA: SP above the start
    assert(cpu.getProgramCounter() == 0x0903 && cpu.getStackPointer() == 0xFD);
    cpu.setIrqLine(M6502::IRQ_SRC_SLOT1, true);
    cpu.run(7);                                                  // the entry
    cpu.setIrqLine(M6502::IRQ_SRC_SLOT1, false);
    assert(cpu.getProgramCounter() == 0x0A00);
    cpu.run(1000);
    assert(dbg.stopRequested() && dbg.lastHit().reason == pom2::Debugger::Reason::StepOut);
    assert(cpu.getProgramCounter() == 0x0803 && "the handler's RTI ended the step");
    assert(cpu.getStackPointer() == 0xFF);
}

// A ProDOS-shaped MLI at $BF00 (os_call_trace_test's stub): OPEN succeeds
// with ref 1, everything else fails with $46.
static void installMliStub(Memory& m)
{
    const uint8_t stub[] = {
        0x68, 0x85, 0xFA, 0x68, 0x85, 0xFB, 0xA0, 0x02, 0xB1, 0xFA, 0x85, 0xFC,
        0xC8, 0xB1, 0xFA, 0x85, 0xFD, 0x18, 0xA5, 0xFA, 0x69, 0x03, 0xAA,
        0xA5, 0xFB, 0x69, 0x00, 0x48, 0x8A, 0x48, 0xA0, 0x01, 0xB1, 0xFA, 0xC9, 0xC8,
        0xD0, 0x0A, 0xA0, 0x05, 0xA9, 0x01, 0x91, 0xFC, 0xA9, 0x00, 0x18, 0x60, 0xA9, 0x46, 0x38, 0x60,
    };
    for (size_t i = 0; i < sizeof stub; ++i) m.memWrite(uint16_t(0xBF00 + i), stub[i]);
}

// F7 / Step goes through stepBusMaster, which never offered the OS-call
// trace (bug hunt 2026-11-07): an MLI return stepped over left its call open,
// and the next call closed it "-> (no return)"; a stepped $BF00 was never
// decoded at all.
static void testExplicitStepsFeedTheOsCallTrace()
{
    for (const bool stopAtEntry : { true, false }) {
        EmulationController ctrl;
        {
            auto st = ctrl.lockState();
            pom2::OsTraceKinds k; k.mli = true;
            ctrl.setOsCallTrace(k);
            installMliStub(st.memory());
            auto put = [&](uint16_t at, std::initializer_list<int> bytes) {
                for (int b : bytes) st.memory().memWrite(at++, uint8_t(b));
            };
            put(0x0800, {0x20, 0x00, 0xBF, 0xC8, 0x00, 0x09,       // JSR MLI / OPEN / $0900
                         0x20, 0x00, 0xBF, 0xC4, 0x20, 0x09,       // JSR MLI / GET_FILE_INFO / $0920
                         0x4C, 0x0C, 0x08});                       // JMP *
            put(0x0900, {0x03, 0x10, 0x09, 0x00, 0x1C, 0x00});
            put(0x0910, {13, '/', 'P', 'R', 'O', 'D', 'O', 'S', '/', 'H', 'E', 'L', 'L', 'O'});
            put(0x0920, {0x0A, 0x10, 0x09});
            st.cpu().setStackPointer(0xFF);
            st.cpu().setProgramCounter(0x0800);
            // Stopped AT the entry (its offer and the first step's are one), or not.
            if (stopAtEntry) { ctrl.debugger().addBreakpoint(0xBF00); ctrl.syncDebugHook(); }
        }
        if (stopAtEntry) {
            ctrl.setMode(EmulationController::Mode::Running);
            ctrl.tickFrame();
            assert(ctrl.cpu().getProgramCounter() == 0xBF00 && ctrl.debugger().stopRequested());
        }
        // Step through the return AND the next JSR: the return is seen only
        // if the step at $0806 offers it.
        for (int i = 0; i < 100 && ctrl.cpu().getProgramCounter() != 0x0806; ++i) {
            ctrl.debugStepInstruction();
            ctrl.tickFrame();
        }
        ctrl.debugStepInstruction();
        ctrl.tickFrame();
        assert(ctrl.cpu().getProgramCounter() == 0xBF00);
        {
            auto st = ctrl.lockState();
            ctrl.debugger().clearBreakpoints();
            ctrl.syncDebugHook();
            ctrl.debugResume();
        }
        ctrl.setMode(EmulationController::Mode::Running);
        ctrl.tickFrame();
        const auto& t = ctrl.debugger().osCalls().lines();
        const std::vector<std::string> l(t.begin(), t.end());
        assert(l.size() == 2);
        assert(l[0] == "MLI  $0800 OPEN \"/PRODOS/HELLO\" buf=$1C00 -> ref=1");
        assert(l[1] == "MLI  $0806 GET_FILE_INFO \"/PRODOS/HELLO\" -> ERR $46 file not found");
    }
}

// The assembler patched through noteTimeJump(), which wiped the stop: the next
// Run had no amnesty and re-stopped on the same breakpoint having executed
// nothing (bug hunt 2026-11-07). Debugger::patchMemory keeps the stop.
static void testAssemblerPatchKeepsTheStop()
{
    EmulationController ctrl;
    {
        auto st = ctrl.lockState();
        const uint8_t prog[] = {0xE8, 0xEA, 0x4C, 0x02, 0x08};   // INX NOP(patched) JMP *
        for (size_t i = 0; i < sizeof prog; ++i) st.memory().memWrite(uint16_t(0x0800 + i), prog[i]);
        st.cpu().setProgramCounter(0x0800);
        st.cpu().setXRegister(0); st.cpu().setYRegister(0);
        ctrl.debugger().addBreakpoint(0x0800);
        ctrl.debugger().setWatchpoint(0x0801, pom2::Debugger::Write);
        ctrl.syncDebugHook();
    }
    ctrl.setMode(EmulationController::Mode::Running);
    ctrl.tickFrame();
    assert(ctrl.debugger().lastHit().reason == pom2::Debugger::Reason::Breakpoint);
    {
        auto st = ctrl.lockState();
        const uint8_t iny = 0xC8; ctrl.debugger().patchMemory(st.memory(), 0x0801, &iny, 1);
        assert(st.memory().peekCpuView(0x0801) == 0xC8);
        const auto hit = ctrl.debugger().lastHit();
        assert(hit.reason == pom2::Debugger::Reason::Breakpoint && hit.pc == 0x0800 &&
               "the patch wiped the stop, or latched its own watch hit");
        ctrl.debugResume();
    }
    ctrl.setMode(EmulationController::Mode::Running);
    ctrl.tickFrame();
    assert(ctrl.cpu().getXRegister() == 1 && "Run re-stopped on the breakpoint it resumed from");
    assert(ctrl.cpu().getYRegister() == 1);
}

// The debugger's listing decodes the instruction set the CORE dispatches,
// not one it assumes (audit parite-ow65c02-2026-11-01, MINEUR). The Apple's
// own CPU is an NCR65C02 — [B] Apple IIc Technical Reference Manual (1984),
// Appendix A, NCR65C02 data sheet: invalid op codes "are NOPs ... X3, X7,
// XB, XF 1 [byte] 1 [cycle]" — so for every one of the 34 Rockwell/WDC
// slots the listing's length must be the PC advance of a real step. A
// TransWarp's own 65C02 (setCmosSubstitute) is a Rockwell part ([A] board
// photo, M6502::ncrDispatch), and the listing follows it.
void testDisassemblerFollowsTheCoreInstructionSet()
{
    EmulationController ctrl;
    std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
    Memory& mem = ctrl.memory();
    M6502& cpu = ctrl.cpu();
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    assert(cpu.instructionSet() == pom2::Cpu6502Set::Ncr65C02 &&
           "the controller's CPU is the Apple's NCR65C02");
    std::vector<uint8_t> view(0x10000, 0);
    for (int op = 0; op < 256; ++op) {
        const bool rockwell = (op & 0x0F) == 0x07 || (op & 0x0F) == 0x0F ||
                              op == 0xCB || op == 0xDB;
        if (!rockwell) continue;
        mem.memWrite(0x0300, uint8_t(op));
        mem.memWrite(0x0301, 0x40);    // RTI if the CPU lands here
        mem.memWrite(0x0302, 0x05);
        for (uint16_t a = 0x0300; a < 0x0303; ++a) view[a] = mem.memRead(a);
        int len = 0;
        const std::string text =
            pom2::disassemble6502(view.data(), 0x0300, len, cpu.instructionSet());
        cpu.setProgramCounter(0x0300);
        cpu.step();
        const int advance = int(cpu.getProgramCounter()) - 0x0300;
        if (len != advance || text != "NOP") {
            std::printf("FAIL: NCR $%02X listed \"%s\" (%d B), core advanced %d\n",
                        op, text.c_str(), len, advance);
            assert(false);
        }
    }
    // A TransWarp's Rockwell part has the bit ops, but a stray $DB is a NOP,
    // not a halt — even on a machine whose own CPU would have the superset.
    // (`transwarp_card` runs the bit ops.)
    cpu.setNcr65C02(false);
    cpu.setCmosSubstitute(true);
    assert(cpu.instructionSet() == pom2::Cpu6502Set::Rockwell65C02);
    mem.memWrite(0x0300, 0xDB);
    cpu.setProgramCounter(0x0300);
    cpu.step();
    assert(cpu.getProgramCounter() == 0x0301 && !cpu.isHalted() &&
           "a stray $DB under a TransWarp halted the machine");
    cpu.setCmosSubstitute(false);
    cpu.setNcr65C02(true);
    cpu.setCpuMode(M6502::CpuMode::NMOS);
    assert(cpu.instructionSet() == pom2::Cpu6502Set::Nmos6502);
    cpu.setCpuMode(M6502::CpuMode::CMOS);
}

int main()
{
    testPatchVisibleLanguageCard();
    testAssemblerRomOverlay();
    testBreakpointAfterDmaRelease();
    testWatchHitByTheBusMaster();
    testStepOutOfAnInlineParameterRoutine();
    testStepOutThroughADispatchAfterPushes();
    testStepOutOfAnInterruptHandler();
    testStepOutIgnoresANestedHandlersRti();
    testExplicitStepsFeedTheOsCallTrace();
    testAssemblerPatchKeepsTheStop();
    testPhysicalBankRouting();
    testBankBreakpointsAndWatches();
    testExpressionBreakpointAcrossBanks();
    testRecordedCallBanks();
    testBankWatchRanges();
    testBankProfileAcrossSwitchingInstruction();
    testBankSourceMap();
    testCc65DebugInfoImport();
    testBankRomAndExplicitStep();
    testWatchBankBeforeExpansionRelease();
    testBreakpointBookkeeping();
    testBreakStopsBeforeTheInstruction();
    testResumeMakesProgress();
    testUnarmedIsDetached();
    testTransientFiresOnce();
    testTransientDoesNotEatARealBreakpoint();
    testRmwWriteWatchReportsTheFinalValue();
    testWriteWatchStopsAndTheWriteLands();
    testWatchDoesNotUnprotectRom();
    testRestoreIgnoresTheDiversion();
    testReadWatchStopsAndTheReadHappened();
    testUnwatchedReadDoesNotStop();
    testBreakpointOnInterruptHandlerEntry();
    testResumeAmnestySurvivesAnInterrupt();
    testInterruptEntryUnchangedWithoutAHook();
    testTransientIsDisarmedByStopAndReset();
    testIdleHookIsDetachedOnResume();
    testTimeJumpClearsDebuggerTransients();
    testLatchedHitDoesNotWedgeAResume();
    testBootFromSlotResetsTheCassetteCpuSide();
    testBootFromSlotIsNotAWatchHit();
    testResetClearsTheLatchedStop();
    testStepOverDecodesTheCpuView();
    testStepOverInlineParameters();
    testStepEndsAtTheOuterReturn();
    testStepOverReturnInterrupt();
    testStepOverInterruptAtTheJsr();
    testStepOverRoutineLeavingByRti();
    testStepOverRecursiveReturn();
    testConditionalBreakpointsAndSymbols();
    testProfilerHistoryAndStepOut();
    testInterruptEntryIsNotAStep();
    testInterruptEntryUsesTheHandlersBank();
    testInstructionPreview();
    testWatchpointResumeKeepsNextBreakpoint();
    runGateCases();
    testDisassemblerFollowsTheCoreInstructionSet();
    runAuditCases();
    std::printf("debugger: all assertions passed\n");
    return 0;
}
