// Bank-aware debugger integration cases, included by debugger_test.cpp.
#pragma once
#include "TestTempPath.h"
#include "DebuggerSourceMap.h"
#include "DebuggerPatch.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>

static void testPhysicalBankRouting()
{
    using B=pom2::DebugBank;
    Memory m;
    m.setIIEMode(true); m.setRamWorksBanks(4);
    assert(m.debugBank(0x0800)==B{B::Main});
    m.memWrite(0xC005,0); // RAMWRT: write aux, read main
    assert(m.debugBank(0x0800)==B{B::Main});
    assert((m.debugBank(0x0800,true)==B{B::Aux,0}));
    m.memWrite(0xC003,0); m.memWrite(0xC073,3);
    assert((m.debugBank(0x0800)==B{B::Aux,3}));
    assert(m.debugBank(0x0040)==B{B::Main});
    m.memWrite(0xC009,0); // ALTZP includes aux LC
    assert((m.debugBank(0x0040)==B{B::Aux,3}));
    (void)m.memRead(0xC083); (void)m.memRead(0xC083);
    assert((m.debugBank(0xD000)==B{B::AuxLanguage,3,2}));
    assert((m.debugBank(0xE000)==B{B::AuxLanguage,3,0}));
    (void)m.memRead(0xC08B);
    assert((m.debugBank(0xD000)==B{B::AuxLanguage,3,1}));
    assert((m.debugBank(0xE000)==B{B::AuxLanguage,3,0})); // shared high RAM
    m.memWrite(0xC008,0);
    assert((m.debugBank(0xD000)==B{B::Language,0,1}));
    (void)m.memRead(0xC082);
    assert((m.debugBank(0xD000)==B{B::Rom,0}));
    assert(m.debugBank(0xD000,true)==B{B::Ignored});
    (void)m.memRead(0xC081); (void)m.memRead(0xC081);
    assert((m.debugBank(0xD000)==B{B::Rom,0}));
    assert((m.debugBank(0xD000,true)==B{B::Language,0,2}));
    // 80STORE routes text/HGR independently of RAMRD.
    m.memWrite(0xC001,0); m.memWrite(0xC054,0);
    assert(m.debugBank(0x0400)==B{B::Main});
    m.memWrite(0xC055,0);
    assert((m.debugBank(0x0400)==B{B::Aux,3}));
    m.memWrite(0xC007,0);
    assert((m.debugBank(0xC600)==B{B::Rom,0}));
    m.memWrite(0xC006,0);
    assert((m.debugBank(0xC600)==B{B::Slot,6}));
    assert(m.debugBank(0xC083)==B{B::Io});
    std::vector<uint8_t> before,after;
    m.appendSnapshotState(before);
    for (unsigned a=0;a<65536;++a) { m.debugBank(a); m.debugBank(a,true); }
    m.appendSnapshotState(after);
    assert(before==after);
}

// The Premium SoftCard //e's aux-slot port, as PremiumSoftCard.h answers it:
// A15 inverted on the 6502's aux accesses, nothing else.
struct A15FlipPort final : Memory::AuxSlotPort {
    bool flip = true;
    void c07eWrite(uint8_t) override {}
    bool flipsA15() const override { return flip; }
    bool answersStatus(uint8_t&) const override { return false; }
    bool divertsAux() const override { return flip; }
};

// Under the flip a CPU address reaches another aux cell than it names: a
// qualified breakpoint is that physical cell (DebugAddress.h physicalCell),
// whichever CPU address reaches it, and the cell the CPU address names
// plainly does not stop.
static void testA15FlipCells()
{
    using B=pom2::DebugBank; using D=pom2::Debugger; using A=pom2::DebugAddress;
    // The two rules agree, every way round: each access a CPU address can
    // make reaches a cell whose alias is that address, and each aux cell is
    // reached from its alias.
    for (unsigned a=0; a<0x10000; ++a)
        for (int seg : {0, 1, 2}) {
            const A cell=pom2::physicalCell({static_cast<uint16_t>(a),{B::AuxA15,0,static_cast<uint8_t>(seg)}});
            if (cell.bank.kind==B::AuxA15) {
                assert(a>=0xC000 && a<0xE000);
                assert(!pom2::namesCell({static_cast<uint16_t>(a),{B::AuxA15,0,static_cast<uint8_t>(seg)}}));
                continue;
            }
            assert(pom2::namesCell(cell));
            uint16_t back=0;
            assert(pom2::a15Alias(cell,back) && back==a);
        }
    for (unsigned p=0; p<0xC000; ++p) {
        uint16_t cpu=0;
        assert(pom2::a15Alias({static_cast<uint16_t>(p),{B::Aux,0}},cpu));
        const uint8_t seg = cpu>=0xD000 && cpu<0xE000 ? (p<0x5000 ? 1 : 2) : 0;
        assert((pom2::physicalCell({cpu,{B::AuxA15,0,seg}})==A{static_cast<uint16_t>(p),{B::Aux,0}}));
    }
    uint16_t none=0;
    assert(!pom2::a15Alias({0x0123,{B::Main}},none) && !pom2::a15Alias({0xD123,{B::AuxLanguage,0,0}},none));
    B parsed;
    assert((B{B::AuxA15,0,0}.text()=="aux0a15" && B{B::AuxA15,0,2}.text()=="aux0a15lc2"));
    assert(B::parse("aux0a15lc1",parsed) && (parsed==B{B::AuxA15,0,1}));
    assert(!B::parse("aux0a15lc0",parsed) && !B::parse("aux0a15x",parsed));

    A15FlipPort port;                                   // outlives the machine
    EmulationController ctrl;
    auto st=ctrl.lockState(); auto& m=st.memory(); auto& d=ctrl.debugger();
    m.setIIEMode(true);
    m.setAuxSlotPort(&port);
    m.memWrite(0xC009,0);                               // ALTZP: zero page, stack, LC in aux
    (void)m.memRead(0xC08B); (void)m.memRead(0xC08B);   // $D000 bank 1, RAM read + write
    // BPMW on aux $4123 stops a flipped write to $D123; the language card's
    // own $D123, which that write never touches, does not.
    d.setWatchpoint(0x4123,D::Write,{B::Aux,0});
    d.setWatchpoint(0xD123,D::Write,{B::AuxLanguage,0,1});
    ctrl.syncDebugHook();
    assert(m.hasWriteWatch(0xD123) && m.hasWriteWatch(0x4123));
    m.memWrite(0xD123,0x5A);
    assert(m.auxPhysical(0x4123)==0x5A);
    assert(d.lastHit().reason==D::Reason::WatchWrite && d.lastHit().addr==0xD123);
    assert((d.lastHit().bank==B{B::AuxA15,0,1})); d.clearHit();
    d.setWatchpoint(0x4123,D::None,{B::Aux,0}); ctrl.syncDebugHook();
    m.memWrite(0xD123,0x5B); assert(!d.stopRequested() && "aux0lc1 is not the cell reached");
    port.flip=false; m.refreshAuxSlotPort();
    m.memWrite(0xD123,0x5C); assert(d.lastHit().reason==D::Reason::WatchWrite);
    assert((d.lastHit().bank==B{B::AuxLanguage,0,1})); d.clearHit();
    port.flip=true; m.refreshAuxSlotPort();
    d.clearWatchpoints();
    // BPMR on aux $8110: the flipped stack read at $0110 reaches it; the
    // CPU view's form is filed under that cell.
    d.setWatchpoint(0x0110,D::Read,{B::AuxA15,0});
    assert(d.watchpoints().size()==1 && d.watchpoints()[0].addr==0x8110 &&
           (d.watchpoints()[0].bank==B{B::Aux,0}));
    d.setWatchpoint(0x0110,D::Read,{B::Aux,0});         // the plain cell: not reached
    ctrl.syncDebugHook();
    (void)m.memRead(0x0110);
    assert(d.lastHit().reason==D::Reason::WatchRead && d.lastHit().addr==0x0110); d.clearHit();
    d.setWatchpoint(0x8110,D::None,{B::Aux,0}); ctrl.syncDebugHook();
    (void)m.memRead(0x0110); assert(!d.stopRequested());
    d.clearWatchpoints(); ctrl.syncDebugHook();
    // A PC breakpoint: code fetched flipped at $0300 (RAMRD) is aux $8300.
    m.memWrite(0xC003,0);
    d.addBreakpoint(0x8300,{B::Aux,0});
    d.addBreakpoint(0x0300,{B::Aux,0});
    assert(d.hasBreakpoint(0x0300,{B::AuxA15,0}));
    assert(d.onInstruction(0x0300) && (d.lastHit().pcBank==B{B::AuxA15,0})); d.clearHit();
    d.removeBreakpoint(0x0300,{B::AuxA15,0});           // = aux0:$8300
    assert(d.breakpointCount()==1 && !d.onInstruction(0x0300) && "aux0:$0300 is not fetched");
    d.clearBreakpoints();
    // Run To Cursor on a line named by its cell stops where the CPU fetches
    // that cell, as the breakpoint does; the plain aux0:$0300 is not it.
    d.setTransient(0x8300,D::Reason::RunToCursor,{B::Aux,0});
    assert(d.onInstruction(0x0300) && d.lastHit().reason==D::Reason::RunToCursor);
    assert(d.lastHit().pc==0x0300 && (d.lastHit().pcBank==B{B::AuxA15,0})); d.clearHit();
    d.setTransient(0x0300,D::Reason::RunToCursor,{B::Aux,0});
    assert(!d.onInstruction(0x0300) && "aux0:$0300 is not fetched"); d.clearTransient();
    // The listing goes to where the CPU reaches a cell now (cpuSpot): a
    // physical key under the flip to its alias, the flipped spelling to the
    // plain address once the flip is off, a cell mapped nowhere stays put.
    std::vector<B> banks(0x10000);
    const auto readBanks=[&] { for (unsigned a=0;a<0x10000;++a) banks[a]=m.debugBank(static_cast<uint16_t>(a)); };
    readBanks();
    assert((pom2::cpuSpot({0x8300,{B::Aux,0}},banks.data())==A{0x0300,{B::AuxA15,0}}));
    assert((pom2::cpuSpot({0x0300,{B::AuxA15,0}},banks.data())==A{0x0300,{B::AuxA15,0}}));
    assert((pom2::cpuSpot({0x0300,{}},banks.data())==A{0x0300,{B::AuxA15,0}}));
    assert((pom2::cpuSpot({0xD123,{B::AuxLanguage,0,1}},banks.data())==A{0x4123,{B::AuxA15,0}}));
    assert((pom2::cpuSpot({0x0300,{B::Main}},banks.data())==A{0x0300,{B::Main}}));
    port.flip=false; m.refreshAuxSlotPort(); readBanks();
    assert((pom2::cpuSpot({0x0300,{B::AuxA15,0}},banks.data())==A{0x8300,{B::Aux,0}}));
    assert((pom2::cpuSpot({0x8300,{B::Aux,0}},banks.data())==A{0x8300,{B::Aux,0}}));
    port.flip=true; m.refreshAuxSlotPort();
    // An inverted address no access has ($C000-$CFFF, $D000-$DFFF without
    // its bank) names no cell: refused, nothing kept — the session record
    // has no place for such a key (SessionDebugger.cpp).
    D::Condition never; never.value=5;
    assert(!d.addBreakpoint(0xD123,{B::AuxA15,0}) && !d.addBreakpoint(0xC080,{B::AuxA15,0,1}));
    // Nor a qualifier at an address its bank does not hold (bug hunt 2026-12-19).
    assert(!d.addBreakpoint(0xE000,{B::Main}) && !d.addBreakpoint(0x0800,{B::Language,0,1}) &&
           !d.addBreakpoint(0xD000,{B::Language,0,0}) && !d.addBreakpoint(0xC800,{B::Aux,0}));
    assert(!d.addConditionalBreakpoint(0xD123,never,st.cpu(),{B::AuxA15,0}));
    assert(!d.setWatchpoint(0xD123,D::Write,{B::AuxA15,0}) && !d.setWatchpoint(0xC800,D::Read,{B::AuxA15,0,2}));
    assert(d.breakpointCount()==0 && d.watchpointCount()==0 && d.bankConditions().empty());
    assert(d.addBreakpoint(0xD123,{B::AuxA15,0,2}) && d.setWatchpoint(0x0110,D::Read,{B::AuxA15,0}));
    assert((d.bankBreakpoints()==std::vector<A>{A{0x5123,{B::Aux,0}}}));
    d.clearBreakpoints(); d.clearWatchpoints(); ctrl.syncDebugHook();
    m.memWrite(0xC002,0); m.memWrite(0xC008,0);
    m.setAuxSlotPort(nullptr);
}

static void testBankBreakpointsAndWatches()
{
    testA15FlipCells();
    using B=pom2::DebugBank; using D=pom2::Debugger;
    EmulationController ctrl;
    auto st=ctrl.lockState(); auto& m=st.memory(); auto& cpu=st.cpu(); auto& d=ctrl.debugger();
    m.setIIEMode(true); m.setRamWorksBanks(4);
    d.addBreakpoint(0x0800,{B::Aux,1});
    d.addBreakpoint(0x0800,{B::Aux,2});
    assert(d.breakpointCount()==2 && d.armed());
    assert(!d.onInstruction(0x0800));
    m.memWrite(0xC003,0); m.memWrite(0xC073,1);
    assert(d.onInstruction(0x0800));
    assert((d.lastHit().pcBank==B{B::Aux,1}));
    d.clearHit(); d.armResumeFrom(0x0800);
    m.memWrite(0xC073,2);
    assert(d.onInstruction(0x0800)); // amnesty never leaks to a different bank
    d.clearHit(); d.armResumeFrom(0x0800);
    assert(!d.onInstruction(0x0800));
    // DBG-1: the amnesty is spent when the instruction EXECUTES. An IRQ taken
    // at this boundary runs its handler (other addresses) and offers $0800
    // again after the RTI: still amnestied, or Run re-stops having done nothing.
    d.onInterruptEntered(cpu, 0x0800, 7);
    assert(!d.onInstruction(0xFA62));       // the handler's first instruction
    d.onStepCompleted(cpu, 0xFA62, 2);
    assert(!d.onInstruction(0x0800) && "the amnesty survives an interrupt");
    d.onStepCompleted(cpu, 0x0800, 3);      // $0800 executed: amnesty spent
    assert(d.onInstruction(0x0800));
    d.clearForTimeJump();
    assert(d.breakpointCount()==2);
    d.clearBreakpoints(); assert(!d.armed());
    D::Condition c; c.value=0x42;
    d.addConditionalBreakpoint(0x0800,c,cpu,{B::Aux,2});
    cpu.setAccumulator(0x41); assert(!d.onInstruction(0x0800));
    cpu.setAccumulator(0x42); assert(d.onInstruction(0x0800));
    d.clearHit(); d.clearBreakpoints();
    d.setTransient(0x0800,D::Reason::RunToCursor,{B::Main});
    assert(!d.onInstruction(0x0800));
    m.memWrite(0xC002,0); assert(d.onInstruction(0x0800));
    d.clearHit();
    // Same address, different access routes and permissions.
    d.setWatchpoint(0x40,D::Read,{B::Main});
    d.setWatchpoint(0x40,D::Write,{B::Aux,2});
    d.setWatchpoint(0x0900,D::Write,{B::Aux,2});
    ctrl.syncDebugHook();
    m.memWrite(0x40,0x11); assert(!d.stopRequested());
    (void)m.memRead(0x40); assert(d.lastHit().reason==D::Reason::WatchRead);
    assert(d.lastHit().bank==B{B::Main}); d.clearHit();
    m.memWrite(0xC009,0); // aux zero page
    (void)m.memRead(0x40); assert(!d.stopRequested());
    m.memWrite(0x40,0x22); assert(d.lastHit().reason==D::Reason::WatchWrite);
    assert((d.lastHit().bank==B{B::Aux,2})); d.clearHit();
    m.memWrite(0xC005,0); m.memWrite(0x0900,0x33);
    assert((d.lastHit().bank==B{B::Aux,2}));
    assert(m.peekCpuWriteTarget(0x0900)==0x33); d.clearHit();
    m.memWrite(0xC073,1); m.memWrite(0x0900,0x44); assert(!d.stopRequested());
    d.setWatchpoint(0x0900,D::None,{B::Aux,2});
    assert(d.watchpointCount()==2);
    d.clearWatchpoints(); ctrl.syncDebugHook(); assert(!d.armed());
    assert(!m.hasReadWatch(0x40) && !m.hasWriteWatch(0x40));
}

static void testExpressionBreakpointAcrossBanks()
{
    using B = pom2::DebugBank;
    using D = pom2::Debugger;
    constexpr uint16_t entry = 0x0800;
    constexpr uint16_t table = 0x2000;
    EmulationController ctrl;
    auto st = ctrl.lockState();
    auto& mem = st.memory();
    auto& cpu = st.cpu();
    auto& dbg = ctrl.debugger();
    mem.setIIEMode(true);
    mem.setRamWorksBanks(4);
    mem.writeRamUnchecked(table + 3, 0x21);
    mem.memWrite(0xC073, 2);
    mem.memWrite(0xC005, 0); // RAMWRT aux
    mem.memWrite(table + 3, 0x2a);
    mem.memWrite(0xC004, 0);
    mem.memWrite(0xC002, 0); // RAMRD main

    cpu.setProgramCounter(entry);
    cpu.setAccumulator(0x40);
    cpu.setXRegister(4);
    cpu.setYRegister(5);
    cpu.setStatusRegister(0x25);
    cpu.setStackPointer(0xfa);
    mem.queueKey('A');
    (void)mem.memRead(0xC000);
    const uint8_t key = mem.keyLatchPeek();
    assert(key & 0x80);

    pom2::DebuggerSymbols symbols;
    std::string error;
    assert(symbols.load("entry = $0800\ntable = $2000\n", error));
    D::Condition condition;
    const std::string expression =
        "PC == entry && [table + X - 1] == 0x2a && ((A | 4) ^ 1) == 69 && "
        "(~Y & $ff) == 250 && (P & 1) != 0 && SP >= $f0 && !(Y == 4) && [0xC010] == " +
        std::to_string(mem.peekCpuView(0xc010)) + " || X == 0";
    assert(condition.compile(expression, error, &symbols) && error.empty());
    for (const char* invalid : {"A &&", "A = 1", "[table)", "A == 0x", "unknown_label == 1"}) {
        D::Condition malformed;
        assert(!malformed.compile(invalid, error, &symbols) && !error.empty());
    }

    dbg.addConditionalBreakpoint(entry, condition, cpu);
    assert(!dbg.onInstruction(entry)); // Main holds a different byte at the same address.
    mem.memWrite(0xC003, 0);            // RAMRD aux 2
    assert(dbg.onInstruction(entry));
    assert((dbg.lastHit().pcBank == B{B::Aux, 2}));
    assert(mem.keyLatchPeek() == key && "an expression must peek at soft switches");
    dbg.clearHit();
    cpu.setAccumulator(0x41);
    assert(!dbg.onInstruction(entry)); // The memory operand still matches.
    cpu.setAccumulator(0x40);
    mem.memWrite(0xC073, 1);
    assert(!dbg.onInstruction(entry)); // The auxiliary bank also matters.

    dbg.clearBreakpoints();
    cpu.setXRegister(0); // The OR branch now matches regardless of the memory operand.
    assert(dbg.addConditionalBreakpoint(entry, condition, cpu, {B::Aux, 2}));
    assert(!dbg.onInstruction(entry));
    mem.memWrite(0xC073, 2);
    assert(dbg.onInstruction(entry) && (dbg.lastHit().pcBank == B{B::Aux, 2}));
}

static void testRecordedCallBanks()
{
    using B = pom2::DebugBank;
    EmulationController ctrl;
    auto st = ctrl.lockState();
    auto& mem = st.memory();
    auto& cpu = st.cpu();
    auto& dbg = ctrl.debugger();
    mem.setIIEMode(true);
    mem.resetSoftSwitches();
    mem.writeRamUnchecked(0x800,0x20);  // JSR $0900 in main
    mem.writeRamUnchecked(0x801,0);
    mem.writeRamUnchecked(0x802,9);
    mem.memWrite(0xc005,0);
    mem.memWrite(0x900,0x20);           // JSR $0a00 in aux
    mem.memWrite(0x901,0);
    mem.memWrite(0x902,10);
    mem.memWrite(0x903,0x60);
    mem.memWrite(0xa00,0x60);
    mem.memWrite(0xc004,0);
    cpu.setProgramCounter(0x800);
    cpu.setStackPointer(0);             // first JSR crosses $0100
    dbg.trackCalls(true);
    ctrl.syncDebugHook();
    cpu.start();
    assert(cpu.run(1)==6);
    mem.writeRamUnchecked(0x800,0xea);   // self-modification cannot erase history
    mem.memWrite(0xc003,0);             // RAMRD aux, stack stays in main
    assert(cpu.run(1)==6);
    const auto& calls=dbg.callers();
    assert(calls.size()==2);
    assert(calls[0].slot==255 && calls[0].site.addr==0x800 && calls[0].site.bank.kind==B::Main);
    assert(calls[1].slot==253 && calls[1].site.addr==0x900 && calls[1].site.bank.kind==B::Aux);
    assert(cpu.run(1)==6 && calls.size()==1);
    assert(cpu.run(1)==6 && calls.empty());
    cpu.setProgramCounter(0x900);
    assert(cpu.run(1)==6 && calls.size()==1);
    dbg.clearForTimeJump();
    assert(calls.empty());
    dbg.trackCalls(false);
    ctrl.syncDebugHook();
    assert(!cpu.getDebugHook());
}

static void testBankWatchRanges()
{
    using B = pom2::DebugBank;
    using D = pom2::Debugger;
    constexpr uint16_t first = 0x2350, last = 0x2352;
    const B main{B::Main}, aux{B::Aux, 2};
    EmulationController ctrl;
    auto st = ctrl.lockState();
    auto& mem = st.memory();
    auto& dbg = ctrl.debugger();
    mem.setIIEMode(true);
    mem.setRamWorksBanks(4);
    assert(dbg.setWatchRange(first, last, D::Read, main));
    assert(dbg.setWatchRange(first, last, D::Write, aux));
    assert(!dbg.setWatchRange(last, first, D::ReadWrite));
    // The first A15 location names a cell, but the next lies in I/O.
    assert(!dbg.setWatchRange(0xbfff, 0xc001, D::Read, {B::AuxA15, 2}));
    assert(dbg.watchpointCount() == 6 && "an invalid range changed the installed watches");
    ctrl.syncDebugHook();
    for (uint16_t addr = first; addr <= last; ++addr)
        assert(mem.hasReadWatch(addr) && mem.hasWriteWatch(addr));
    assert(!mem.hasReadWatch(first - 1) && !mem.hasWriteWatch(last + 1));

    (void)mem.memRead(first - 1);
    mem.memWrite(first, 0x12);
    assert(!dbg.stopRequested());
    (void)mem.memRead(first);
    assert(dbg.lastHit().reason == D::Reason::WatchRead && dbg.lastHit().addr == first);
    assert(dbg.lastHit().bank == main && dbg.lastHit().value == 0x12);
    dbg.clearHit();

    mem.memWrite(0xC003, 0);
    mem.memWrite(0xC005, 0);
    mem.memWrite(0xC073, 1);
    mem.memWrite(first, 0x34);
    assert(!dbg.stopRequested());
    mem.memWrite(0xC073, 2);
    (void)mem.memRead(last);
    mem.memWrite(last + 1, 0x56);
    assert(!dbg.stopRequested());
    mem.memWrite(first, 0x78);
    assert(dbg.lastHit().reason == D::Reason::WatchWrite && dbg.lastHit().addr == first);
    assert(dbg.lastHit().bank == aux && dbg.lastHit().value == 0x78);
    assert(mem.peekCpuView(first) == 0x78 && mem.peekMainRam(first) == 0x12);
    assert(dbg.watchGates().at({first, main}).passes == 1);
    assert(dbg.watchGates().at({first, aux}).passes == 1);
    dbg.clearHit();
    mem.memWrite(last, 0x9a);
    assert(dbg.lastHit().reason == D::Reason::WatchWrite && dbg.lastHit().addr == last);
    assert(dbg.lastHit().bank == aux && dbg.lastHit().value == 0x9a);
    dbg.clearHit();

    assert(dbg.setWatchRange(first, last, D::None, aux));
    assert(dbg.setWatchRange(0xfffe, 0xffff, D::Read));
    ctrl.syncDebugHook();
    assert(!mem.hasWriteWatch(first) && mem.hasReadWatch(first));
    assert(mem.hasReadWatch(0xfffe) && mem.hasReadWatch(0xffff) && !mem.hasReadWatch(0x0000));
    dbg.clearWatchpoints();
    ctrl.syncDebugHook();
    assert(!dbg.armed() && mem.readWatchCount() == 0 && mem.writeWatchCount() == 0);
}

static void testBankProfileAcrossSwitchingInstruction()
{
    using B=pom2::DebugBank;
    EmulationController ctrl; auto st=ctrl.lockState();
    auto& m=st.memory(); auto& cpu=st.cpu(); auto& d=ctrl.debugger();
    m.setIIEMode(true); m.setRamWorksBanks(4);
    // Bank 0 runs STA $C073: it switches its own code bank to 1.
    m.memWrite(0xC005,0); m.memWrite(0xC003,0);
    m.memWrite(0x0800,0x8D); m.memWrite(0x0801,0x73); m.memWrite(0x0802,0xC0);
    cpu.setAccumulator(1); cpu.setProgramCounter(0x0800);
    d.setProfiling(true); d.setHistoryEnabled(true); ctrl.syncDebugHook();
    cpu.run(4); assert(m.ramWorksBank()==1);
    assert((d.profile()[0].bank==B{B::Aux,0}));
    assert((d.history()[0].bank==B{B::Aux,0}));
    m.memWrite(0x0800,0xEA); cpu.setProgramCounter(0x0800); cpu.run(2);
    const auto profile=d.profile(); assert(profile.size()==2);
    assert(profile[0].cycles==4 && profile[1].cycles==2);
    assert((profile[1].bank==B{B::Aux,1}));
    assert(d.history().size()==2);
    d.clearForTimeJump(); assert(d.profile().empty() && d.history().empty());
    d.setProfiling(false); d.setHistoryEnabled(false); ctrl.syncDebugHook();
    assert(!cpu.getDebugHook());
}

static void testBankSourceMap()
{
    using B=pom2::DebugBank;
    pom2::DebuggerSymbols symbols; std::string error;
    assert(symbols.load("entry = $0800\nnamespace:name = $0900\n",error));
    pom2::DebugAddress address;
    assert(symbols.resolveLocation("aux127:entry",address));
    assert((address.bank==B{B::Aux,127}) && address.addr==0x0800);
    assert(symbols.load("entry = aux2:$0800\nother = main:$0800\nnamespace:name = $0900\n",error));
    assert(symbols.resolveLocation("entry",address) && (address.bank==B{B::Aux,2}));
    assert(symbols.label(0x0800,{B::Aux,2})=="entry");
    assert(symbols.label(0x0800,{B::Main})=="other");
    assert(symbols.label(0x0800,{B::Aux,3}).empty());
    assert(symbols.resolveLocation("namespace:name",address) && address.addr==0x0900);
    for (const auto* bad:{"aux128:0800","aux-1:0800","lc3:D000","main:10000","unknown:0800"})
        assert(!symbols.resolveLocation(bad,address));
    pom2::DebuggerSourceMap map;
    assert(map.load("# source map\n*:$0800-$0805 \"main code.s\" 8\naux1:$0800-$0802 \"aux.s\" 42\naux2:$0800 \"other.s\" 7\n",error));
    assert(map.size()==3);
    auto* entry=map.lookup({0x0801,{B::Aux,1}});
    assert(entry && entry->line==42 && entry->file=="aux.s");
    entry=map.lookup({0x0803,{B::Aux,1}}); assert(entry && entry->line==8);
    assert(!map.lookup({0x0806,{B::Main}}));
    for (const auto* bad:{"main:0800-07FF file.s 1", "main:0800 file.s 0", "main:0800 file.s 2 junk",
        "aux128:0800 file.s 2", "main:0800 file.s -1", "main:0800 file.s 2\nmain:0800 file.s 3"}) {
        assert(!map.load(bad,error)); assert(!error.empty()); assert(map.size()==3);
        assert(map.lookup({0x0801,{B::Aux,1}})->line==42);
    }
    assert(!map.load(std::string(4*1024*1024+1,'x'),error));
    // Under the A15 flip a label or a map row is found by the cell it names,
    // whichever way it is spelt (DebugAddress.h physicalCell); the exporter
    // still reads the labels as their file spells them.
    assert(symbols.load("flip = aux0:$8300\nback = aux0a15:$0400\n",error));
    assert(symbols.label(0x0300,{B::AuxA15,0})=="flip" && symbols.label(0x8400,{B::Aux,0})=="back");
    assert(symbols.label(0x0400,{B::AuxA15,0})=="back" && symbols.label(0x0300,{B::Aux,0}).empty());
    assert(symbols.labels().count({0x0400,{B::AuxA15,0}})==1);
    pom2::DebuggerSourceMap flip;
    // Cut at $4000, where the flipped cells leave aux RAM for the aux
    // language card: aux0:$BF00-$BFFF and aux0lc1:$D000-$DFFF.
    assert(flip.load("aux0a15:$3F00-$4FFF \"flip.s\" 5\naux0:$0100 \"plain.s\" 9\n",error));
    assert(flip.size()==3);
    assert(flip.lookup({0x3F80,{B::AuxA15,0}})->line==5 && flip.lookup({0xBF80,{B::Aux,0}})->line==5);
    assert(flip.lookup({0x4010,{B::AuxA15,0}})->line==5);
    assert(flip.lookup({0xD010,{B::AuxLanguage,0,1}})->line==5);
    assert(flip.lookup({0x8100,{B::AuxA15,0}})->line==9);   // aux0:$0100, fetched flipped
    assert(!flip.lookup({0x3F80,{B::Aux,0}}) && !flip.lookup({0xD010,{B::AuxLanguage,0,2}}));
    // The same cells spelt two ways are two lines for one byte.
    assert(!flip.load("aux0:$8100 \"a.s\" 1\naux0a15:$0100 \"b.s\" 2\n",error) && flip.size()==3);
}

static void testBankRomAndExplicitStep()
{
    using B=pom2::DebugBank; using D=pom2::Debugger;
    const auto path=pom2test::tempDir()/
        ("pom2-debug-rom-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".rom");
    std::vector<uint8_t> bytes(32768,0xEA);
    bytes[0x3BC0]=0; bytes[0x3BBF]=3; // plain //c
    bytes[0x1000]=0x8D; bytes[0x1001]=0x28; bytes[0x1002]=0xC0; // STA $C028
    { std::ofstream file(path,std::ios::binary); file.write(reinterpret_cast<const char*>(bytes.data()),bytes.size()); assert(file); }
    Memory m; m.setIIEMode(true); assert(m.loadAppleIIRom(path.u8string().c_str(),true));
    std::filesystem::remove(path);
    M6502 cpu(&m); D d; d.setMemory(&m); d.setProfiling(true); d.setHistoryEnabled(true);
    cpu.setDebugHook(&d); cpu.setProgramCounter(0xD000);
    assert((m.debugBank(0xD000)==B{B::Rom,0}));
    cpu.run(4);
    assert((m.debugBank(0xD000)==B{B::Rom,1}));
    assert((d.profile()[0].bank==B{B::Rom,0}));
    cpu.setProgramCounter(0xD000); cpu.run(2);
    assert(d.profile().size()==2 && (d.profile()[1].bank==B{B::Rom,1}));
    // An explicit step uses the same attribution but does not stop before its opcode.
    EmulationController ctrl;
    {
        auto st=ctrl.lockState(); auto& mem=st.memory();
        mem.setIIEMode(true); mem.memWrite(0xC005,0); mem.memWrite(0xC003,0);
        mem.memWrite(0x0800,0x85); mem.memWrite(0x0801,0x40);
        st.cpu().setProgramCounter(0x0800); st.cpu().setAccumulator(0x5A);
        ctrl.debugger().setWatchpoint(0x40,D::Write,{B::Main});
        ctrl.debugger().setProfiling(true); ctrl.syncDebugHook();
    }
    ctrl.debugStepInstruction(); ctrl.tickFrame();
    {
        auto st=ctrl.lockState(); const auto hit=ctrl.debugger().lastHit();
        assert(hit.reason==D::Reason::WatchWrite && hit.pc==0x0800);
        assert((hit.pcBank==B{B::Aux,0}) && hit.bank==B{B::Main});
        assert(st.memory().peekMainRam(0x40)==0x5A);
        assert(ctrl.debugger().profile().size()==1);
    }
    // Flat buses report their physical identity for both reads and writes.
    Memory flat; flat.setTestMode(true); D fd; fd.setMemory(&flat);
    fd.setWatchpoint(0x8000,D::ReadWrite,{B::Flat}); flat.setWatchSink(&fd);
    flat.setWriteWatch(0x8000,true); flat.setReadWatch(0x8000,true);
    flat.memWrite(0x8000,0x77); assert(fd.lastHit().bank==B{B::Flat});
    fd.clearHit(); assert(flat.memRead(0x8000)==0x77 && fd.lastHit().bank==B{B::Flat});
    fd.clearHit(); fd.setWatchpoint(0xD000,D::Read,{B::Flat}); flat.setReadWatch(0xD000,true);
    (void)flat.memRead(0xD000); assert(fd.lastHit().bank==B{B::Flat});
}

static void testWatchBankBeforeExpansionRelease()
{
    using B=pom2::DebugBank; using D=pom2::Debugger;
    struct Card final : SlotPeripheral {
        std::string_view name() const override { return "Debugger bank test"; }
        bool takesC800() const override { return true; }
    };
    Memory m; D d; d.setMemory(&m); m.setWatchSink(&d);
    m.slotBus().plug(5,std::make_unique<Card>());
    (void)m.memRead(0xC500);
    assert((m.debugBank(0xC800)==B{B::Slot,5}));
    d.setWatchpoint(0xCFFF,D::Read,{B::Slot,5}); m.setReadWatch(0xCFFF,true);
    (void)m.memRead(0xCFFF);
    assert(d.lastHit().reason==D::Reason::WatchRead);
    assert((d.lastHit().bank==B{B::Slot,5}));
    assert(m.debugBank(0xC800)==B{B::Io}); // access released its own mapping
    // Resuming a stop after changing the mapping must test the new bank.
    m.setIIEMode(true); d.clearWatchpoints(); d.clearHit();
    d.addBreakpoint(0x0800,{B::Main}); d.addBreakpoint(0x0800,{B::Aux,0});
    assert(d.onInstruction(0x0800));
    m.memWrite(0xC003,0); d.armResumeFrom(0x0800); d.clearHit();
    assert(d.onInstruction(0x0800));
    // A deliberate step consumes the amnesty even if a branch returns to itself.
    d.armResumeFrom(0x0800); d.clearHit(); d.beginStep(0x0800,true);
    assert(d.onInstruction(0x0800));
}

static void testPatchVisibleLanguageCard()
{
    EmulationController ctrl;
    auto st = ctrl.lockState();
    auto& m = st.memory();
    const uint8_t code[] = {0xA9, 0x42};
    m.memRead(0xC082);
    assert(!m.patchLanguageCard(0xD123, code, 2));
    m.memRead(0xC080);
    assert(m.patchLanguageCard(0xD123, code, 2));
    m.memWrite(0xD123, 0);
    assert(m.peekCpuView(0xD123) == 0xA9);
    m.memRead(0xC088);
    assert(m.patchLanguageCard(0xD123, code + 1, 1));
    assert(m.peekCpuView(0xD123) == 0x42);
    assert(m.patchLanguageCard(0xDFFF, code, 2));
    m.memRead(0xC080);
    assert(m.peekCpuView(0xD123) == 0xA9 && m.peekCpuView(0xE000) == 0x42);
    assert(!m.patchLanguageCard(0xCFFF, code, 2));
    assert(m.patchLanguageCard(0xFFFF, code, 1));
    assert(!m.patchLanguageCard(0xFFFF, code + 1, 2));
    assert(m.peekCpuView(0xFFFF) == 0xA9);
    m.setIIEMode(true);
    m.setRamWorksBanks(8);
    m.memWrite(0xC073, 3);
    m.memWrite(0xC009, 0); // ALTZP
    m.memRead(0xC088);
    assert(m.patchLanguageCard(0xD123, code, 2));
    m.memRead(0xC080);
    assert(m.patchLanguageCard(0xD123, code + 1, 1));
    m.memWrite(0xC073, 2);
    assert(m.patchLanguageCard(0xD123, code, 2));
    m.memWrite(0xC073, 3);
    assert(m.peekCpuView(0xD123) == 0x42);
    m.memRead(0xC088);
    assert(m.peekCpuView(0xD123) == 0xA9);
    m.memWrite(0xC008, 0);
    m.memWrite(0xC003, 0); // RAMRD aux, RAMWRT main
    m.memWrite(0x1234, 0x55);
    auto& dbg = ctrl.debugger();
    assert(pom2::patchAssembler(dbg, m, 0x1234, code, 2, nullptr));
    assert(m.peekCpuView(0x1234) == code[0] && m.peekCpuWriteTarget(0x1234) == 0x55);
    const auto oldBank = m.debugBank(0x1234);
    m.memWrite(0xC002, 0);
    m.memWrite(0xC005, 0); // RAMRD main, RAMWRT aux
    assert(!pom2::patchAssembler(dbg, m, 0x1234, code, 1, &oldBank));
    assert(pom2::patchAssembler(dbg, m, 0x1234, code + 1, 1, nullptr));
    assert(m.peekCpuView(0x1234) == 0x42 && m.peekCpuWriteTarget(0x1234) == 0xA9);
    assert(!pom2::patchAssembler(dbg, m, 0xBFFF, code, 2, nullptr));
    assert(!pom2::patchAssembler(dbg, m, 0xC050, code, 1, nullptr));
}

static void testAssemblerRomOverlay()
{
    using B = pom2::DebugBank;
    struct Card final : SlotPeripheral {
        std::string_view name() const override { return "Test firmware"; }
        bool takesC800() const override { return true; }
        uint8_t slotRomRead(uint8_t) override { return 0x11; }
        bool peekSlotRom(uint8_t off, uint8_t& v) const override {
            v = 0x11;
            return off < 0x80; // upper half emulates registers
        }
        uint8_t expansionRomRead(uint16_t) override { return 0x22; }
        bool peekExpansionRom(uint16_t, uint8_t& v) const override { v = 0x22; return true; }
    };
    Memory m;
    pom2::Debugger dbg;
    const uint8_t op[] = {0xA9, 0x42};
    auto patch = [&](uint16_t a, bool allow = true, size_t count = 2) {
        return pom2::patchAssembler(dbg, m, a, op, count, nullptr, allow);
    };
    m.setIIEMode(true);
    m.memRead(0xC082);
    const auto original = m.peekCpuView(0xF123);
    assert(!patch(0xF123, false) && !m.hasDebugRomPatches());
    assert(patch(0xF123) && m.memRead(0xF123) == op[0] && m.peekCpuView(0xF124) == op[1]);
    assert(m.romPeek(0xF123) == original);
    assert(!patch(0xFFFF) && patch(0xFFFF, true, 1));
    m.memRead(0xC080);
    assert(m.patchLanguageCard(0xF123, op + 1, 1) && m.memRead(0xF123) == 0x42);
    m.memRead(0xC082);
    assert(m.memRead(0xF123) == 0xA9);
    assert(!patch(0xC050) && !patch(0xC0FF) && !patch(0xCFFF) && !patch(0xC500));
    m.slotBus().plug(5, std::make_unique<Card>());
    assert(!patch(0xC500, false) && !patch(0xC57F) && m.peekCpuView(0xC57F) == 0x11);
    assert(patch(0xC500) && m.peekCpuView(0xC500) == op[0]);
    assert(!patch(0xC800)); // peeking and patching did not claim C800
    assert(m.memRead(0xC500) == op[0]);
    assert(patch(0xC800) && m.memRead(0xC801) == op[1]);
    assert(!patch(0xCFFE));
    m.memRead(0xCFFF);
    assert(m.debugBank(0xC800).kind == B::Io);
    m.memWrite(0xC007, 0); // internal Cx ROM hides the card
    assert(m.debugBank(0xC500).kind == B::Rom && patch(0xC500));
    assert(m.memRead(0xC500) == op[0]);
    m.memWrite(0xC006, 0);
    m.slotBus().plug(5, std::make_unique<Card>());
    assert(m.memRead(0xC500) == 0x11 && m.memRead(0xC800) == 0x22);
    m.clearDebugRomPatches();
    assert(!m.hasDebugRomPatches() && m.memRead(0xF123) == original);
    assert(patch(0xF123));
    Memory::AppleIIRomImage image{"test", std::vector<uint8_t>(16384, 0xEA)};
    assert(m.loadAppleIIRom(image) && !m.hasDebugRomPatches());
}
