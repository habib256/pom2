// POM2 — GPL-3.0-or-later
// Included by debugger_test.cpp. Debugger cases: a user pause that brings an
// OPEN Debugger forward (and never opens it), the Memory row, Break on BRK,
// the PC line's note naming the cell a store WRITES, symbol files read by
// their assembler's number syntax and tolerant of the lines they cannot
// read, and writes into a physical bank chosen by name.

#include "debugger/Debugger_ImGui.h"     // FocusIfOpen (inline; the window itself is not linked)
#include "DebuggerPatch.h"
#include "DisasmListing.h"      // writeCellNote (inline)

namespace {

// A user pause focuses an OPEN Debugger; a closed one stays closed.
void testPauseFocusesOnlyAnOpenDebugger()
{
    pom2::FocusIfOpen focus;
    bool open = false;
    focus.request();
    assert(!focus.take(&open) && !open && "a pause never opens the Debugger");
    assert(!focus.pending && "the request is spent, not kept for a later opening");
    open = true;
    assert(!focus.take(&open) && "no pause, no focus");
    focus.request();
    assert(focus.take(&open) && open && "an open Debugger comes forward");
    assert(!focus.take(&open) && "once");
    std::printf("[ OK ] a user pause focuses an open Debugger only\n");
}

// Break on BRK: stops BEFORE opcode $00 runs, Run and Step go through it,
// and off it arms nothing (the CPU keeps its own loop).
void testBreakOnBrk()
{
    using D = pom2::Debugger;
    EmulationController ctrl(AudioDevice::OutputMode::Offline);
    const auto start = [&] {
        auto st = ctrl.lockState();
        st.cpu().setProgramCounter(0x0800);
        st.cpu().setXRegister(0);
        st.cpu().setYRegister(0);
        st.cpu().setStackPointer(0xFF);
    };
    {
        auto st = ctrl.lockState();
        Memory& mem = st.memory();
        const uint8_t code[] = {0xE8, 0x00, 0xEA};           // INX ; BRK ; (signature)
        const uint8_t handler[] = {0xC8, 0x4C, 0x01, 0x09};  // INY ; JMP $0901
        for (unsigned i = 0; i < sizeof code; ++i) mem.writeRamUnchecked(uint16_t(0x0800 + i), code[i]);
        for (unsigned i = 0; i < sizeof handler; ++i) mem.writeRamUnchecked(uint16_t(0x0900 + i), handler[i]);
        (void)mem.memRead(0xC08B);                           // LC RAM read + write
        (void)mem.memRead(0xC08B);
        mem.memWrite(0xFFFE, 0x00);                          // IRQ/BRK vector → $0900
        mem.memWrite(0xFFFF, 0x09);
    }
    ctrl.setCyclesPerFrame(4096);

    // Off: nothing armed, no hook: the BRK runs on the CPU's own loop.
    start();
    assert(!ctrl.debugger().armed() && !ctrl.cpu().getDebugHook());
    ctrl.setMode(EmulationController::Mode::Running);
    ctrl.tickFrame();
    assert(ctrl.getMode() == EmulationController::Mode::Running);
    assert(ctrl.cpu().getYRegister() == 1 && ctrl.cpu().getStackPointer() == 0xFC);
    ctrl.setMode(EmulationController::Mode::Stopped);

    // On: stopped before the BRK, which has not run.
    {
        auto st = ctrl.lockState();
        ctrl.debugger().setBreakOnBrk(true);
        ctrl.syncDebugHook();
    }
    assert(ctrl.debugger().armed() && ctrl.cpu().getDebugHook());
    start();
    ctrl.setMode(EmulationController::Mode::Running);
    ctrl.tickFrame();
    assert(ctrl.getMode() == EmulationController::Mode::Stopped);
    assert(ctrl.debugger().lastHit().reason == D::Reason::Brk);
    assert(ctrl.debugger().lastHit().pc == 0x0801 && ctrl.cpu().getProgramCounter() == 0x0801);
    assert(ctrl.cpu().getXRegister() == 1 && "the INX before it ran");
    assert(ctrl.cpu().getStackPointer() == 0xFF && ctrl.cpu().getYRegister() == 0 &&
           "the BRK has not executed");

    // Run (the toolbar's: a bare setMode) goes through it, into the handler.
    ctrl.setMode(EmulationController::Mode::Running);
    ctrl.tickFrame();
    assert(ctrl.getMode() == EmulationController::Mode::Running && "Run is not re-stopped on the BRK");
    assert(ctrl.cpu().getStackPointer() == 0xFC && ctrl.cpu().getYRegister() == 1);
    ctrl.setMode(EmulationController::Mode::Stopped);

    // Step: one instruction, the BRK itself.
    start();
    ctrl.setMode(EmulationController::Mode::Running);
    ctrl.tickFrame();
    assert(ctrl.debugger().lastHit().reason == D::Reason::Brk);
    ctrl.debugStepInstruction();
    ctrl.tickFrame();
    assert(ctrl.cpu().getProgramCounter() == 0x0900 && ctrl.cpu().getStackPointer() == 0xFC &&
           ctrl.cpu().getYRegister() == 0 && "Step executes the BRK, and only it");

    // Off again: the hook goes with it.
    {
        auto st = ctrl.lockState();
        ctrl.debugger().setBreakOnBrk(false);
        ctrl.syncDebugHook();
    }
    assert(!ctrl.debugger().armed() && !ctrl.cpu().getDebugHook());
    std::printf("[ OK ] Break on BRK stops before it, Run and Step go through\n");
}

// The `aaaa:vv` note of a store on the PC line: the cell WRITTEN, with its
// bank when the write does not land where the CPU reads.
void testWriteNoteNamesTheWrittenCell()
{
    using B = pom2::DebugBank;
    Memory mem;
    mem.setIIEMode(true);
    mem.writeRamUnchecked(0x0300, 0x11);
    mem.auxDataMutable()[0x0300] = 0x22;
    const auto note = [&](uint16_t a) {
        return pom2::writeCellNote(a, mem.debugBank(a), mem.peekCpuView(a),
                                   mem.debugBank(a, true), mem.peekCpuWriteTarget(a));
    };
    assert(note(0x0300) == "0300:11" && "reads and writes main: as before");
    mem.memWrite(0xC005, 0);                                 // RAMWRT on, RAMRD off
    assert((mem.debugBank(0x0300) == B{B::Main}) && (mem.debugBank(0x0300, true) == B{B::Aux, 0}));
    assert(note(0x0300) == "aux0:0300:22" && "the aux cell the store replaces, not main's $11");
    mem.memWrite(0xC004, 0);
    // $C081 twice: read ROM, write language card RAM (bank 2).
    mem.lcPhysical(0xD000) = 0x33;
    (void)mem.memRead(0xC081);
    (void)mem.memRead(0xC081);
    assert(mem.debugBank(0xD000).kind == B::Rom);
    assert(note(0xD000) == "lc2:D000:33");
    // Write-protected ($C080: read RAM, no write): nothing is written.
    (void)mem.memRead(0xC080);
    assert(mem.debugBank(0xD000, true).kind == B::Ignored);
    assert(note(0xD000) == "D000:33 no write");
    std::printf("[ OK ] the PC line's store names the cell it writes\n");
}

// Symbol files: equates in their assembler's number syntax, unreadable lines
// skipped and counted, `!addr` before a plain constant at the same address.
void testSymbolFilesAsAssemblersWriteThem()
{
    std::string error;
    {
        pom2::DebuggerSymbols s;
        assert(s.load("0800 start\r0900 end\r\nbad\n", error));
        assert(s.size() == 2 && s.label(0x900) == "end" && s.firstUnreadableLine() == 3);
        for (const char* empty : {"", " ; rebuilding\n", "BIG = $10000\n"}) {
            assert(!s.load(empty, error) && !error.empty());
            assert(s.label(0x800) == "start" && s.firstUnreadableLine() == 3);
        }
        assert(s.load("first = $10 ; not unused\nsecond = $10", error));
        assert(s.label(0x10) == "first");
        assert(s.load("first = $10 ;\tunused  \nsecond = $10", error));
        assert(s.label(0x10) == "second");
    }
    {
        pom2::DebuggerSymbols layer, combined;
        assert(layer.load("first = aux0:$8123\nsecond = aux0a15:$0123", error));
        assert(combined.merge(layer) == 0);
        const pom2::DebugBank aux{pom2::DebugBank::Aux};
        assert(combined.label(0x8123, aux) == "first");
        assert(combined.aliases(0x8123, aux) == std::vector<std::string>{"second"});
        assert(combined.labels().size() == 2);
    }
    {
        pom2::DebuggerSymbols layer, combined;
        assert(combined.load("0800 start", error));
        assert(layer.load("0900 start\n0900 fallback\n0900 third", error));
        assert(combined.merge(layer) == 1);
        assert(combined.label(0x800) == "start" && combined.label(0x900) == "fallback");
        assert(combined.aliases(0x900) == std::vector<std::string>{"third"});
        assert(combined.labels().at({0x900, {}}) == "fallback");
    }
    {
        pom2::DebuggerSymbols s;
        assert(s.load("ptr = 128\nmask = %1010\nhexa = $10\nx = 0x20\nvice EQU 2048\n", error));
        uint16_t a = 0;
        assert(s.resolveName("ptr", a) && a == 0x80 && "a bare equate is decimal");
        assert(s.resolveName("mask", a) && a == 0x0A);
        assert(s.resolveName("hexa", a) && a == 0x10);
        assert(s.resolveName("x", a) && a == 0x20);
        assert(s.resolveName("vice", a) && a == 0x0800);
    }
    {
        // Files written for POM2's older contract (EVERY bare equate hex,
        // `BUF EQU 0300`) must not load silently as decimal $012C: a
        // zero-padded run of three or more digits is read as hex, counted,
        // and named in the summary; `0`, `00` and an unpadded `128` are decimal.
        pom2::DebuggerSymbols s;
        assert(s.load("ptr = 128\nBUF EQU 0300\nzero = 0\nzz = 00\nPAGE = 0800\nCOUT = $FDED\n", error));
        uint16_t a = 0;
        assert(s.resolveName("BUF", a) && a == 0x0300 && "zero-padded: the old hex reading");
        assert(s.resolveName("PAGE", a) && a == 0x0800);
        assert(s.resolveName("ptr", a) && a == 0x80 && "unpadded stays decimal");
        assert(s.resolveName("zero", a) && a == 0 && s.resolveName("zz", a) && a == 0);
        assert(s.legacyHexEquates() == 2 && s.firstLegacyHexLine() == 2);
        assert(s.loadSummary().find("2 zero-padded equates read as hexadecimal (first: line 2)") !=
               std::string::npos);
        assert(s.load("ptr = 128\n", error) && s.legacyHexEquates() == 0 &&
               s.loadSummary().find("zero-padded") == std::string::npos && "a reload resets the count");
        assert(s.load("BIG EQU 012345\nok = $10\n", error) && s.skippedConstants() == 1 &&
               s.legacyHexEquates() == 0 && "a padded number past 16 bits is a constant, not counted");
    }
    {
        // The label-list formats write bare HEX: unchanged.
        pom2::DebuggerSymbols s;
        assert(s.load("80 PTR\nal 000900 .callee\nzp = aux0:0080\n", error));
        assert(s.label(0x80) == "PTR" && s.label(0x900) == ".callee");
        uint16_t a = 0;
        assert(s.resolveName("zp", a) && a == 0x80 && "after a bank qualifier, POM2's hex");
    }
    {
        // ACME 0.97's `-l` list under -Wtype-mismatch, in its own order.
        pom2::DebuggerSymbols s;
        assert(s.load("\tHEIGHT\t= $10\t; unused\n!addr\tptr\t= $10\n!addr\twide+2\t= $20\n"
                      "ptr2 = ptr + 1\n]LOOP EQU $80\n\tfl\t= 3.500000\t; unused\n", error) &&
               "one unreadable line no longer refuses the file");
        assert(s.label(0x10) == "ptr" && "!addr wins over a constant at the same address");
        const auto others = s.aliases(0x10);
        assert(others.size() == 1 && others[0] == "HEIGHT" && "the other name stays visible");
        uint16_t a = 0;
        assert(s.resolveName("wide", a) && a == 0x20 && "ACME's +2 is no part of the name");
        assert(s.unreadableLines() == 2 && s.firstUnreadableLine() == 4 && s.skippedConstants() == 1);
        assert(s.loadSummary().find("2 unreadable lines skipped (first: line 4)") != std::string::npos);
    }
    {
        pom2::DebuggerSymbols s;
        assert(s.load("HEIGHT = $10\nptr = $10\n", error));
        assert(s.label(0x10) == "HEIGHT" && s.aliases(0x10) == std::vector<std::string>{"ptr"} &&
               "no hint: the first, the others listed");
        assert(s.load("HEIGHT = $10 ; unused\nptr = $10\n", error) && s.label(0x10) == "ptr" &&
               "an equate the assembler marked unused is the last choice");
    }
    {
        pom2::DebuggerSymbols s;
        assert(s.load("start = $0800\n", error));
        assert(!s.load("ptr2 = ptr + 1\nLAST EQU 0B00\n", error) && !error.empty() &&
               "a file with nothing readable is still refused");
        assert(s.label(0x0800) == "start" && "and the table loaded before it stays");
        assert(!s.load("A = $0800\nA = $0801\n", error) && "a name given two addresses is refused");
    }
    {
        // ld65 -Ln (ld65 V2.18, run 2026-12-16) flattens a scoped label to
        // its own name: two .procs with a `loop:` each list `.loop` twice.
        // That must not refuse the file: a label list keeps the first address
        // and counts the others.
        pom2::DebuggerSymbols s;
        assert(s.load("al 00080B .loop\nal 000807 .loop\nal 00080B .two\nal 000807 .one\n"
                      "al 000800 .start\n0900 DUP\n0901 DUP\n", error) && error.empty());
        uint16_t a = 0;
        assert(s.resolveName(".loop", a) && a == 0x080B && "the first address is kept");
        assert(s.resolveName("DUP", a) && a == 0x0900);
        assert(s.label(0x0807) == ".one" && s.label(0x080B) == ".loop");
        assert(s.repeatedNames() == 2 && s.firstRepeatedLine() == 2);
        assert(s.loadSummary().find("2 names repeated at another address skipped (first: line 2)") !=
               std::string::npos);
    }
    std::printf("[ OK ] symbol files read as their assemblers write them\n");
}

// A physical bank chosen by name: the cell is written whatever is mapped.
void testWritePhysicalBank()
{
    using B = pom2::DebugBank;
    Memory mem;
    const uint8_t bytes[] = {0xA9, 0x01};
    (void)mem.memRead(0xC082);                               // read ROM, write-protected
    const uint8_t rom = mem.memRead(0xD000);
    assert(pom2::writePhysicalRam(mem, {0xD000, {B::Language, 0, 2}}, bytes, 2));
    assert(mem.lcPhysical(0xD000) == 0xA9 && mem.lcPhysical(0xD001) == 0x01 && "lc2 written");
    assert(mem.lcPhysical(0xC000) != 0xA9 && "bank 1 untouched");
    assert(mem.memRead(0xD000) == rom && "the ROM the CPU reads is untouched");
    assert(pom2::writePhysicalRam(mem, {0xD000, {B::Language, 0, 1}}, bytes, 1) &&
           mem.lcPhysical(0xC000) == 0xA9);
    assert(pom2::writePhysicalRam(mem, {0xE000, {B::Language, 0, 2}}, bytes, 1) &&
           mem.lcPhysical(0xE000) == 0xA9 && "$E000 up is the shared 8 KB");
    assert(!pom2::writePhysicalRam(mem, {0xD000, {B::Language, 0, 0}}, bytes, 1) &&
           "lc0 names no $D000 cell");
    assert(!pom2::writePhysicalRam(mem, {0x0300, {B::Aux, 0}}, bytes, 1) && "no aux on a ][+");
    assert(!pom2::writePhysicalRam(mem, {0xBFFF, {B::Main}}, bytes, 2) && "main stops at $BFFF");
    assert(!pom2::writePhysicalRam(mem, {0xD000, {B::Rom, 0}}, bytes, 1) && "ROM is no RAM bank");
    mem.setIIEMode(true);
    assert(pom2::writePhysicalRam(mem, {0x0300, {B::Aux, 0}}, bytes, 1));
    assert(mem.auxDataMutable()[0x0300] == 0xA9 && mem.peekMainRam(0x0300) != 0xA9);
    assert(!pom2::writePhysicalRam(mem, {0x0300, {B::Aux, 1}}, bytes, 1) && "no second aux bank");
    std::printf("[ OK ] a physical bank chosen by name is written whatever is mapped\n");
}

// `lc1`/`lc2` at $E000-$FFFF name the card's shared
// 8 KB (docs/debugger-banks.md; writePhysicalRam writes it), so a
// breakpoint, a watch or a range watch given that way must stop there.
void testLanguageCardHighRamUnderABankName()
{
    using B = pom2::DebugBank;
    using D = pom2::Debugger;
    EmulationController ctrl(AudioDevice::OutputMode::Offline);
    auto st = ctrl.lockState();
    Memory& m = st.memory();
    D& d = ctrl.debugger();
    (void)m.memRead(0xC083); (void)m.memRead(0xC083);    // bank 2, RAM read + write
    assert((m.debugBank(0xE100, true) == B{B::Language, 0, 0}));
    assert(d.setWatchRange(0xD000, 0xFFFF, D::Write, {B::Language, 0, 2}));
    ctrl.syncDebugHook();
    m.memWrite(0xD100, 0x11);
    assert(d.lastHit().reason == D::Reason::WatchWrite && "lc2:$D100 stops");
    d.clearHit();
    m.memWrite(0xE100, 0x22);
    assert(d.lastHit().reason == D::Reason::WatchWrite && "lc2:$E100 is the shared lc0 cell");
    d.clearHit();
    d.clearWatchpoints();
    assert(d.addBreakpoint(0xE000, {B::Language, 0, 1}));
    const std::vector<pom2::DebugAddress> bps = d.bankBreakpoints();
    assert(bps.size() == 1 && (bps[0] == pom2::DebugAddress{0xE000, {B::Language, 0, 0}}) &&
           "kept under the cell it names");
    d.removeBreakpoint(0xE000, {B::Language, 0, 1});
    // A source map row spelt in a $D000 bank that runs on past $E000.
    pom2::DebuggerSourceMap map;
    std::string error;
    assert(map.load("lc2:$DFF0-$E00F \"lc.s\" 7\naux0lc1:$F000 \"lc.s\" 9\n", error));
    assert(map.lookup({0xDFF0, {B::Language, 0, 2}}) && !map.lookup({0xDFF0, {B::Language, 0, 1}}));
    assert(map.lookup({0xE008, {B::Language, 0, 0}}) &&
           map.lookup({0xE008, {B::Language, 0, 0}})->line == 7 && "its $E000 part is lc0's");
    assert(map.lookup({0xF000, {B::AuxLanguage, 0, 0}}) &&
           map.lookup({0xF000, {B::AuxLanguage, 0, 0}})->line == 9);
    std::printf("[ OK ] lc1/lc2 at $E000 up name the shared language card RAM\n");
}

}  // namespace

// The Memory row: the banks read AND written, the display pages only when
// 80STORE sends them elsewhere.
void testMemoryRow()
{
    const auto text = [](const Memory& mem) {
        std::string all;
        for (const auto& t : pom2::memoryRowTokens(pom2::readMemoryRow(mem))) all += t.text;
        return all;
    };
    const auto has = [](const std::string& s, const char* what) { return s.find(what) != std::string::npos; };
    Memory mem;
    mem.setIIEMode(true);
    std::string row = text(mem);
    assert(has(row, "RAM R main W main") && has(row, "ZP main") && !has(row, "$0400") && !has(row, "$2000"));
    mem.memWrite(0xC005, 0);                             // RAMWRT alone
    row = text(mem);
    assert(has(row, "RAM R main W aux0") && !has(row, "$0400"));
    mem.memWrite(0xC003, 0);                             // RAMRD
    mem.memWrite(0xC004, 0);
    assert(has(text(mem), "RAM R aux0 W main"));
    mem.memWrite(0xC002, 0);
    mem.memWrite(0xC001, 0);                             // 80STORE, PAGE2, LORES
    (void)mem.memRead(0xC056);
    (void)mem.memRead(0xC055);
    row = text(mem);
    assert(has(row, "RAM R main W main") && has(row, "$0400 R aux0 W aux0") && !has(row, "$2000"));
    (void)mem.memRead(0xC057);                           // HIRES
    assert(has(text(mem), "$2000 R aux0 W aux0"));
    (void)mem.memRead(0xC054);                           // PAGE1: only the stores differ
    mem.memWrite(0xC005, 0);
    row = text(mem);
    assert(has(row, "RAM R main W aux0") && has(row, "$0400 R main W main") && has(row, "$2000 R main W main"));
    mem.memWrite(0xC004, 0);
    mem.memWrite(0xC003, 0);
    assert(has(text(mem), "RAM R aux0 W main") && has(text(mem), "$0400 R main W main"));
    mem.memWrite(0xC002, 0);
    mem.memWrite(0xC009, 0);                             // ALTZP
    assert(has(text(mem), "ZP aux0"));
    (void)mem.memRead(0xC08A);                           // read ROM, writes dropped
    assert(has(text(mem), "$D000 R rom0 W --"));
    // What stands out: a bank paged in, a read of no memory at all; not a
    // write-protected language card under the ROM.
    using B = pom2::DebugBank;
    const auto paged = [](B read, B write) {
        pom2::MemoryRow r{};
        r.ram = r.text = r.hires = {read, write};
        return pom2::memoryRowTokens(r).front().paged;
    };
    assert(!paged({B::Main}, {B::Main}) && !paged({B::Rom}, {B::Ignored}));
    assert(paged({B::Main}, {B::Aux}) && paged({B::Aux}, {B::Main}) && paged({B::Ignored}, {B::Ignored}));
    std::printf("[ OK ] Memory row: read and write banks, display pages under 80STORE\n");
}

static void runAuditCases()
{
    testMemoryRow();
    testPauseFocusesOnlyAnOpenDebugger();
    testBreakOnBrk();
    testWriteNoteNamesTheWrittenCell();
    testSymbolFilesAsAssemblersWriteThem();
    testWritePhysicalBank();
    testLanguageCardHighRamUnderABankName();
}
