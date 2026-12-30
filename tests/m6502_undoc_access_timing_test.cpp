// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// m6502_undoc_access_timing — an undocumented NMOS opcode touches the bus at
// the same in-flight cycle as the documented opcode with the same addressing
// mode. Devices stamp an access with `cycleCounter +
// getCurrentInstructionCycles()` (Disk II latch, 6522 timers, speaker,
// floating bus), and the undocumented handlers used to add their whole cost
// first: `LAX $C0C0` read one cycle after `LDA $C0C0`, `SLO $C0C0` three
// after `ASL $C0C0`. Cycle totals were right, so Tom Harte could not see it.

#include "M6502.h"
#include "Memory.h"
#include "MemoryWatchSink.h"
#include "SlotPeripheral.h"

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace {

constexpr int kSlot = 4;   // $C0C0-$C0CF

struct Recorder : SlotPeripheral {
    M6502* cpu = nullptr;
    std::vector<int> stamps;
    uint8_t bytes[16]{};
    std::vector<int> readOffsets;
    std::string_view name() const override { return "recorder"; }
    uint8_t deviceSelectRead(uint8_t offset) override
    {
        readOffsets.push_back(offset);
        stamps.push_back(cpu->getCurrentInstructionCycles());
        return bytes[offset];
    }
    void deviceSelectWrite(uint8_t, uint8_t) override
    { stamps.push_back(cpu->getCurrentInstructionCycles()); }
};

int failures = 0;

// Run one instruction at $0300 with X = Y = 0 and the zero-page pointers at
// $10/$11 aimed at $C0C0; return the in-flight cycle of each $C0Cx access.
std::vector<int> stampsOf(const std::vector<uint8_t>& insn,
                          M6502::CpuMode mode = M6502::CpuMode::NMOS)
{
    Memory mem;
    M6502 cpu(&mem);
    cpu.setCpuMode(mode);
    cpu.hardReset();
    auto rec = std::make_unique<Recorder>();
    rec->cpu = &cpu;
    Recorder* r = rec.get();
    mem.slotBus().plug(kSlot, std::move(rec));
    mem.memWrite(0x10, 0xC0);
    mem.memWrite(0x11, 0xC0);
    for (std::size_t i = 0; i < insn.size(); ++i)
        mem.memWrite(static_cast<uint16_t>(0x0300 + i), insn[i]);
    cpu.setXRegister(0);
    cpu.setYRegister(0);
    cpu.setProgramCounter(0x0300);
    cpu.step();
    return r->stamps;
}

void same(const char* what, const std::vector<uint8_t>& doc,
          const std::vector<uint8_t>& undoc)
{
    const auto a = stampsOf(doc), b = stampsOf(undoc);
    // A documented RMW stamps its three accesses at its read; so must the
    // undocumented one. Compare the first access (the data read or write).
    const bool ok = !a.empty() && !b.empty() && a.front() == b.front();
    std::printf("  %s %s: documented at %d, undocumented at %d\n",
                ok ? "OK  " : "FAIL", what, a.empty() ? -1 : a.front(),
                b.empty() ? -1 : b.front());
    if (!ok) ++failures;
}

} // namespace

int main()
{
    for (const auto mode : {M6502::CpuMode::NMOS, M6502::CpuMode::CMOS})
    for (bool nmi : {false, true}) {
        Memory mem;
        M6502 cpu(&mem);
        cpu.setCpuMode(mode);
        auto recorder = std::make_unique<Recorder>();
        recorder->cpu = &cpu;
        auto* bus = recorder.get();
        mem.slotBus().plug(kSlot, std::move(recorder));
        const uint16_t vector = nmi ? 0xFFFA : 0xFFFE;
        mem.setTestMode(true);
        mem.memWrite(vector, 0x00);
        mem.memWrite(vector + 1, 0x03);
        mem.setTestMode(false);
        mem.memWrite(0x0300, 0xEA);
        cpu.setProgramCounter(0xC0C0);
        cpu.setStatusRegister(0x20);
        if (nmi) cpu.setNMI(); else cpu.setIRQ(1);
        const int elapsed = cpu.run(1);
        if (bus->stamps != std::vector<int>{0, 1} || elapsed != 9 || cpu.getProgramCounter() != 0x0301) {
            std::fprintf(stderr, "%s entry bus or cycle mismatch\n", nmi ? "NMI" : "IRQ");
            ++failures;
        }
    }

    {
        Memory mem;
        M6502 cpu(&mem);
        cpu.setCpuMode(M6502::CpuMode::NMOS);
        auto recorder = std::make_unique<Recorder>();
        recorder->cpu = &cpu;
        auto* bus = recorder.get();
        mem.slotBus().plug(kSlot, std::move(recorder));
        auto check = [&](const char* name, uint16_t pc, uint16_t target, int duration,
                         std::vector<int> offsets, std::vector<int> times) {
            bus->stamps.clear();
            bus->readOffsets.clear();
            cpu.setProgramCounter(pc);
            const int elapsed = cpu.run(1);
            if (bus->readOffsets != offsets || bus->stamps != times ||
                cpu.getProgramCounter() != target || elapsed != duration) {
                std::fprintf(stderr, "%s bus, target or duration mismatch\n", name);
                ++failures;
            }
        };
        bus->bytes[0] = 0xEA;
        check("NOP", 0xC0C0, 0xC0C1, 2, {0, 1}, {0, 1});
        bus->bytes[0] = 0x1A;   // the undocumented ones drop the same read
        check("NOP $1A", 0xC0C0, 0xC0C1, 2, {0, 1}, {0, 1});
        bus->bytes[0] = 0x80;
        check("NOP #imm", 0xC0C0, 0xC0C2, 2, {0, 1}, {0, 1});
        bus->bytes[0] = 0xD0; // BNE +3
        bus->bytes[1] = 3;
        cpu.setStatusRegister(0x20);
        check("taken BNE", 0xC0C0, 0xC0C5, 3, {0, 1, 2}, {0, 1, 2});
        cpu.setStatusRegister(0x22);
        check("untaken BNE", 0xC0C0, 0xC0C2, 2, {0, 1}, {0, 1});
        mem.memWrite(0xBFFE, 0xF0); // BEQ -64 from $C000 to $BFC0
        mem.memWrite(0xBFFF, 0xC0);
        check("cross-page BEQ", 0xBFFE, 0xBFC0, 4, {0}, {3});
        cpu.setStackPointer(0xFD);
        mem.memWrite(0x01FE, 0xC0);
        mem.memWrite(0x01FF, 0xC0);
        mem.memWrite(0x0300, 0x60);
        check("RTS", 0x0300, 0xC0C1, 6, {0}, {5});

        // The 65C02 drops the same reads (bug hunt 2026-12-30).
        cpu.setCpuMode(M6502::CpuMode::CMOS);
        cpu.setStackPointer(0xFD);
        check("CMOS RTS", 0x0300, 0xC0C1, 6, {0}, {5});
        cpu.setStatusRegister(0x20);
        check("CMOS taken BNE", 0xC0C0, 0xC0C5, 3, {0, 1, 2}, {0, 1, 2});
        bus->bytes[0] = 0x80;   // BRA is a taken branch (Table 4.4 rows 9-10)
        check("BRA", 0xC0C0, 0xC0C5, 3, {0, 1, 2}, {0, 1, 2});
        bus->bytes[1] = 0x7F;   // to $C141: the fall-through PC twice
        check("cross-page BRA", 0xC0C0, 0xC141, 4, {0, 1, 2, 2}, {0, 1, 2, 3});
        // The extra decimal cycle reads the PC (Table 4.3, "D" cycles).
        for (const uint8_t op : {0x69, 0xE9}) {
            cpu.setStatusRegister(0x28);
            bus->bytes[0] = op;
            check("decimal ADC / SBC #", 0xC0C0, 0xC0C2, 3, {0, 1, 2}, {0, 1, 2});
        }
        bus->bytes[0] = 0xEA;
        // A crossing branch reads the fall-through PC twice (rows 34-35), a Rockwell
        // BBS as well: BBS0 $70 at $C0C0, to $C142.
        cpu.setStatusRegister(0x22);
        bus->bytes[0] = 0xF0;
        check("CMOS cross-page BEQ", 0xC0C0, 0xC141, 4, {0, 1, 2, 2}, {0, 1, 2, 3});
        cpu.setNcr65C02(false);
        mem.memWrite(0x70, 1);
        bus->bytes[0] = 0x8F;
        bus->bytes[1] = 0x70;
        bus->bytes[2] = 0x7F;
        check("CMOS cross-page BBS", 0xC0C0, 0xC142, 7, {0, 1, 2, 3, 3}, {0, 1, 4, 5, 6});
        mem.memWrite(0x70, 0);
        bus->bytes[0] = 0x0F;
        check("CMOS cross-page BBR", 0xC0C0, 0xC142, 7, {0, 1, 2, 3, 3}, {0, 1, 4, 5, 6});
        // Indexed zero page re-reads its operand (LDA $00,X at $C0C0).
        bus->bytes[0] = 0xB5;
        bus->bytes[1] = 0x00;
        check("CMOS LDA zp,X", 0xC0C0, 0xC0C2, 4, {0, 1, 1}, {0, 1, 2});
        // Table 4.3 rows 21 and 24: a page crossing re-reads the last operand byte,
        // on the cycle before the access. X = 1: $30FF,X is $3100.
        cpu.setXRegister(1);
        cpu.setYRegister(1);
        bus->bytes[1] = 0xFF;
        bus->bytes[2] = 0x30;
        for (uint8_t opcode : {0xBD, 0xB9, 0x9D, 0x99}) {   // LDA, STA abs,X / abs,Y
            bus->bytes[0] = opcode;
            check("CMOS crossing abs,X", 0xC0C0, 0xC0C3, 5, {0, 1, 2, 2}, {0, 1, 2, 3});
        }
        bus->bytes[0] = 0x1E;                               // ASL abs,X
        check("CMOS crossing ASL", 0xC0C0, 0xC0C3, 7, {0, 1, 2, 2}, {0, 1, 2, 3});
        bus->bytes[1] = 0x00;
        bus->bytes[0] = 0xBD;
        check("CMOS LDA abs,X, no crossing", 0xC0C0, 0xC0C3, 4, {0, 1, 2}, {0, 1, 2});
    }

    {
        Memory mem;
        M6502 cpu(&mem);
        cpu.setCpuMode(M6502::CpuMode::NMOS);
        struct Trace : pom2::MemoryWatchSink {
            M6502& cpu;
            explicit Trace(M6502& c) : cpu(c) {}
            std::vector<std::pair<uint16_t, int>> reads;
            void noteAccess(uint16_t addr, uint8_t, bool write) override {
                if (!write) reads.emplace_back(addr, cpu.getCurrentInstructionCycles());
            }
        } trace(cpu);
        mem.setWatchSink(&trace);
        for (uint16_t addr : {0x0300, 0x0301, 0x0302, 0x00FE, 0x00FF, 0x0000,
                              0x01FD, 0x3400, 0x3401, 0x3402})
            mem.setReadWatch(addr, true);
        auto check = [&](const char* name, int duration,
                         std::vector<std::pair<uint16_t, int>> expected) {
            trace.reads.clear();
            cpu.setProgramCounter(0x0300);
            const int elapsed = cpu.run(1);
            if (trace.reads != expected || elapsed != duration) {
                std::fprintf(stderr, "%s read sequence or duration mismatch\n", name);
                ++failures;
            }
        };
        mem.memWrite(0x0301, 0xFE);
        cpu.setXRegister(2);
        cpu.setYRegister(2);
        for (uint8_t opcode : {0xB5, 0xB6, 0xB7}) { // LDA zp,X, LDX zp,Y, LAX zp,Y
            mem.memWrite(0x0300, opcode);
            check("indexed zero page", 4, {{0x0300,0},{0x0301,1},{0xFE,2},{0,3}});
        }
        mem.memWrite(0xFF, 0x02);
        mem.memWrite(0, 0x34);
        for (uint8_t opcode : {0xA1, 0xA3}) { // LDA and LAX ($FE,X) via $FF/$00
            cpu.setXRegister(1);
            mem.memWrite(0x0300, opcode);
            check("indexed indirect", 6, {{0x0300,0},{0x0301,1},{0xFE,2},
                                          {0xFF,3},{0,4},{0x3402,5}});
        }
        cpu.setXRegister(1);
        mem.memWrite(0x0300, 0x20); // JSR $34FF
        mem.memWrite(0x0301, 0xFF);
        mem.memWrite(0x0302, 0x34);
        cpu.setStackPointer(0xFD);
        check("JSR stack read", 6, {{0x0300,0},{0x0301,1},{0x01FD,2},{0x0302,5}});
        const int jsrPc = cpu.getProgramCounter();
        // The pointer bytes of (zp),Y on their own cycles, documented or not,
        // loads and stores; the operand bytes of the store forms too.
        cpu.setYRegister(0);
        mem.memWrite(0x0301, 0xFF);
        for (uint8_t opcode : {0xB1, 0xB3}) {   // LDA, LAX ($FF),Y
            mem.memWrite(0x0300, opcode);
            check("indirect indexed", 5, {{0x0300,0},{0x0301,1},{0xFF,2},{0,3},{0x3402,4}});
        }
        mem.memWrite(0x0301, 0x00);
        mem.memWrite(0x0302, 0x60);
        cpu.setXRegister(0);
        for (uint8_t opcode : {0x9D, 0x99, 0x8F, 0x0C}) {   // STA abs,X / abs,Y, SAX abs, NOP abs
            mem.memWrite(0x0300, opcode);
            check("absolute operand", opcode == 0x9D || opcode == 0x99 ? 5 : 4,
                  {{0x0300,0},{0x0301,1},{0x0302,2}});
        }
        mem.memWrite(0x0301, 0xFF);
        mem.memWrite(0x0302, 0x34);
        cpu.setXRegister(1);
        if (jsrPc != 0x34FF || mem.memRead(0x01FD) != 0x03 ||
            mem.memRead(0x01FC) != 0x02) ++failures;

        // T2 reads the old stack slot, including at the page wrap.
        for (auto addr : {0x01FF, 0x0100, 0x0101, 0x0102}) mem.setReadWatch(addr, true);
        for (const auto mode : {M6502::CpuMode::NMOS, M6502::CpuMode::CMOS}) {
            cpu.setCpuMode(mode);
            for (uint8_t op : {0x68, 0x28, 0xFA, 0x7A}) {   // PLA, PLP, and the 65C02's PLX, PLY
                if (mode == M6502::CpuMode::NMOS && op != 0x68 && op != 0x28) continue;
                cpu.setStackPointer(0xFF);
                mem.memWrite(0x0300, op);
                check("pull", 4, {{0x0300,0},{0x0301,1},{0x01FF,2},{0x0100,3}});
            }
            cpu.setStackPointer(0xFF);
            mem.memWrite(0x0300, 0x40);
            check("RTI", 6, {{0x0300,0},{0x0301,1},{0x01FF,2},{0x0100,3},{0x0101,4},{0x0102,5}});
            cpu.setStackPointer(0xFF);
            mem.memWrite(0x0300, 0x20);
            check("JSR", 6, {{0x0300,0},{0x0301,1},{0x01FF,2},{0x0302,5}});
            cpu.setStackPointer(0xFF);
            mem.memWrite(0x0300, 0x60);
            check("RTS stack read", 6, {{0x0300,0},{0x0301,1},{0x01FF,2},{0x0100,3},{0x0101,4}});
        }
        cpu.setXRegister(1);

        cpu.setCpuMode(M6502::CpuMode::CMOS);
        mem.memWrite(0x0300, 0x7C); // JMP ($33FF,X) via $3400/$3401
        mem.memWrite(0x0302, 0x33);
        mem.memWrite(0x3400, 0x78);
        mem.memWrite(0x3401, 0x56);
        // [A] R65C02P2 and 65C12 captures: the HIGH operand byte twice (IndAbsX).
        check("CMOS indexed JMP", 6, {{0x0300,0},{0x0301,1},{0x0302,2},
                                      {0x0302,3},{0x3400,4},{0x3401,5}});
        if (cpu.getProgramCounter() != 0x5678) ++failures;
        // [B] The same on the NCR part: Sather, Understanding the Apple IIe,
        // Table 4.3 rows 32 and 29, p. 4-27. JMP (abs) is [A] on the captures.
        for (const bool ncr : {true, false}) {
            cpu.setNcr65C02(ncr);
            mem.memWrite(0x0300, 0x7C);
            mem.memWrite(0x0301, 0xFF);
            check("CMOS indexed JMP, both parts", 6, {{0x0300,0},{0x0301,1},{0x0302,2},
                                                       {0x0302,3},{0x3400,4},{0x3401,5}});
            mem.memWrite(0x0300, 0x6C);
            mem.memWrite(0x0301, 0x00);
            mem.memWrite(0x0302, 0x34);
            check("CMOS indirect JMP", 6, {{0x0300,0},{0x0301,1},{0x0302,2},
                                           {0x0302,3},{0x3400,4},{0x3401,5}});
            if (cpu.getProgramCounter() != 0x5678) ++failures;
            mem.memWrite(0x0302, 0x33);
        }

        // Sorbus CPU detection, 65C02 and 65SC02 bus captures.
        mem.memWrite(0x0300, 0x5C);
        mem.memWrite(0x0301, 0x15);
        mem.memWrite(0x0302, 0);
        mem.setReadWatch(0xFF15, true);
        mem.setReadWatch(0xFFFF, true);
        cpu.setXRegister(0);
        check("CMOS $5C", 8, {{0x0300,0},{0x0301,1},{0x0302,2},{0xFF15,3},
                               {0xFFFF,4},{0xFFFF,5},{0xFFFF,6},{0xFFFF,7}});
        if (cpu.getProgramCounter() != 0x0303) ++failures;
        cpu.setNcr65C02(true);
        cpu.setXRegister(7);
        mem.memWrite(0x0301, 0x30);
        mem.memWrite(0x0302, 0xC0);
        mem.setReadWatch(0xFF30, true);
        const auto clicks = mem.getSpeakerToggleCount();
        check("NCR $5C model", 8, {{0x0300,0},{0x0301,1},{0x0302,2},{0xFF30,3},
                                    {0xFFFF,4},{0xFFFF,5},{0xFFFF,6},{0xFFFF,7}});
        if (mem.getSpeakerToggleCount() != clicks) ++failures;
        mem.setWatchSink(nullptr);
    }

    // Reads: LDA vs LAX.
    same("abs read    LDA/LAX $C0C0",   {0xAD, 0xC0, 0xC0}, {0xAF, 0xC0, 0xC0});
    same("abs,Y read  LDA/LAX $C0C0,Y", {0xB9, 0xC0, 0xC0}, {0xBF, 0xC0, 0xC0});
    same("(zp,X) read LDA/LAX ($10,X)", {0xA1, 0x10},       {0xA3, 0x10});
    same("(zp),Y read LDA/LAX ($10),Y", {0xB1, 0x10},       {0xB3, 0x10});
    // Stores: STA vs SAX / SHA.
    same("abs store   STA/SAX $C0C0",   {0x8D, 0xC0, 0xC0}, {0x8F, 0xC0, 0xC0});
    same("abs,Y store STA/SHA $C0C0,Y", {0x99, 0xC0, 0xC0}, {0x9F, 0xC0, 0xC0});
    same("(zp,X) st.  STA/SAX ($10,X)", {0x81, 0x10},       {0x83, 0x10});
    same("(zp),Y st.  STA/SHA ($10),Y", {0x91, 0x10},       {0x93, 0x10});
    // Read-modify-write: ASL vs SLO, DEC vs DCP.
    same("abs RMW     ASL/SLO $C0C0",   {0x0E, 0xC0, 0xC0}, {0x0F, 0xC0, 0xC0});
    same("abs,X RMW   ASL/SLO $C0C0,X", {0x1E, 0xC0, 0xC0}, {0x1F, 0xC0, 0xC0});
    same("abs RMW     DEC/DCP $C0C0",   {0xCE, 0xC0, 0xC0}, {0xCF, 0xC0, 0xC0});

    // Documented instructions, against MAME's om6502.lst bus order (the
    // device stamps the access on the cycle it is issued, opcode = 0).
    auto exact = [&](const char* what, const std::vector<uint8_t>& insn,
                     const std::vector<int>& want) {
        const auto got = stampsOf(insn);
        const bool ok = got == want;
        std::printf("  %s %s:", ok ? "OK  " : "FAIL", what);
        for (int c : got) std::printf(" %d", c);
        std::printf("\n");
        if (!ok) ++failures;
    };
    // asl_aba: read @3, the old value written back @4, the new one @5. Both
    // writes used to be stamped on the read's cycle.
    exact("ASL $C0C0 read/write/write", {0x0E, 0xC0, 0xC0}, {3, 4, 5});
    // sta_abx: the NMOS always reads base-page+low before the store, on the
    // cycle before it (it shared the store's cycle).
    exact("STA $C0C0,X dummy read, store", {0x9D, 0xC0, 0xC0}, {3, 4});

    // The Apple //e enhanced and //c carry an NCR (or GTE/CMD) 65C02, not a
    // Rockwell: $x7/$xF and $CB/$DB are one-byte, one-cycle NOPs on it
    // (IIe/IIc Technical Reference, Appendix A). They used to run as
    // RMB/BBR/WAI/STP — STP halted the machine.
    {
        Memory mem;
        M6502 cpu(&mem);
        cpu.setCpuMode(M6502::CpuMode::CMOS);
        cpu.setNcr65C02(true);
        cpu.hardReset();
        for (uint8_t op : { uint8_t{0x07}, uint8_t{0x0F}, uint8_t{0xCB}, uint8_t{0xDB} }) {
            mem.memWrite(0x0300, op);
            mem.memWrite(0x0301, 0xEA);
            cpu.setProgramCounter(0x0300);
            const uint64_t before = mem.getCycleCounter();
            cpu.step();
            const bool ok = cpu.getProgramCounter() == 0x0301 &&
                            mem.getCycleCounter() - before == 1;
            std::printf("  %s NCR $%02X: 1 byte, 1 cycle\n", ok ? "OK  " : "FAIL", op);
            if (!ok) ++failures;
        }
    }

    std::printf("m6502_undoc_access_timing: %d failure(s)\n", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
