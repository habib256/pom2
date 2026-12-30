// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// m6502_nmi_timing — which instruction an /NMI interrupts, clock by clock, and
// what it does to a BRK or an IRQ it falls in (M6502::setNMI).
//
// [A] The expected tables are those of blargg's cpu_interrupts_v2, tests
// 2-nmi_and_brk and 3-nmi_and_irq (nes-test-roms @ 97720008): a real NES's
// results, whose 2A03 is the NMOS 6502 core. Their programs, moved to
// $0300 and shortened: the flags the NMI pushed, then those the IRQ / BRK
// pushed, one row per clock the NMI comes later.
// [A] The 65C02 tables: gfoot's bus logs of a WDC part (6502.org forum, f=8
// t=1797, 2023-12-06): the sequence in progress ends, the NMI's follows at
// once, and a pulse in the cycle before a SYNC is too late for it. [B]
// W65C02S data sheet Table 7-1 p. 30 says the first half.

#include "M6502.h"
#include "Memory.h"
#include "SlotPeripheral.h"

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

namespace {

// Pulls /NMI low during the `at`-th CPU cycle it is told of, the first being 1.
struct Puller : SlotPeripheral {
    long long now = 0, at = 0;
    std::string_view name() const override { return "puller"; }
    void advanceCycles(int cycles) override
    {
        const long long before = now;
        now += cycles;
        if (before < at && at <= now) assertNmi(true, static_cast<int>(now - at));
    }
};

// The P each handler found on the stack, 0 = not run; the PC the NMI pushed
// (0 in an expected row = not said).
struct Row { int nmi = 0, irq = 0, from = 0; };

enum class Debugged { No, Yes };

// `irqAfter`: the /IRQ line goes low once that many program steps have run; 0 =
// never. The undebugged run saves and restores the CPU's latch at each step.
Row runWith(const std::vector<uint8_t>& program, uint8_t p, int nmiCycle, int irqAfter,
            M6502::CpuMode mode, Debugged debugged)
{
    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    cpu.setCpuMode(mode);
    cpu.hardReset();
    auto card = std::make_unique<Puller>();
    card->at = nmiCycle;
    mem.slotBus().plug(4, std::move(card));
    mem.setTestMode(true);
    const auto put = [&](uint16_t at, const std::vector<uint8_t>& bytes) {
        for (std::size_t i = 0; i < bytes.size(); ++i) mem.memWrite(static_cast<uint16_t>(at + i), bytes[i]);
    };
    put(0x0300, program);
    put(0x0400, {0x85, 0x10, 0x68, 0x48, 0x85, 0x11, 0xA5, 0x10, 0x40});         // NMI: $11 = P
    put(0x0500, {0x38, 0x85, 0x12, 0x68, 0x48, 0x85, 0x13, 0xA5, 0x12, 0x40});   // SEC; IRQ: $13 = P
    put(0x0011, {0, 0, 0});
    put(0xFFFA, {0x00, 0x04, 0x00, 0x03, 0x00, 0x05});
    cpu.setProgramCounter(0x0300);
    cpu.setStatusRegister(p);
    cpu.setStackPointer(0xF0);
    int from = 0;
    for (int i = 0; i < 40; ++i) {
        // The test's NMI handler acknowledges the interrupt that was waiting.
        if (irqAfter > 0 && i == irqAfter) cpu.setIRQ(1);
        if (cpu.getProgramCounter() >= 0x0400 && cpu.getProgramCounter() < 0x0600) cpu.setIRQ(0);
        if (debugged == Debugged::Yes) (void)cpu.stepDebugged();
        else                           cpu.step();
        const uint16_t pc = cpu.getProgramCounter(), sp = cpu.getStackPointer();
        if (from == 0 && pc >= 0x0400 && pc <= 0x0402)            // on its first instruction, or just past it
            from = mem.memRead(uint16_t(0x0102 + sp)) | mem.memRead(uint16_t(0x0103 + sp)) << 8;
        if (debugged == Debugged::No) cpu.setNmiPending(cpu.nmiPending(), cpu.nmiHeld());   // a snapshot here
    }
    return {mem.memRead(0x0011), mem.memRead(0x0013), from};
}

int failures = 0;

void table(const char* what, const std::vector<uint8_t>& program, uint8_t p, int irqAfter,
           M6502::CpuMode mode, const std::vector<Row>& want)
{
    for (const Debugged d : {Debugged::No, Debugged::Yes})
        for (std::size_t i = 0; i < want.size(); ++i) {
            const Row got = runWith(program, p, static_cast<int>(i) + 1, irqAfter, mode, d);
            if (got.nmi == want[i].nmi && got.irq == want[i].irq &&
                (want[i].from == 0 || got.from == want[i].from)) continue;
            ++failures;
            std::printf("FAIL %s%s, NMI in cycle %zu: pushed %02X %02X from %04X, the real part %02X %02X from %04X\n", what,
                        d == Debugged::Yes ? " (debugged)" : "", i + 1, got.nmi, got.irq, got.from,
                        want[i].nmi, want[i].irq, want[i].from);
        }
    std::printf("%s: %zu clocks checked\n", what, want.size());
}

// Two /NMI edges around an IRQ's entry, wherever they fall: the machine must be
// the same with the debugger's path as without it. What each entry pushed stays
// in page 1. The second edge used to wait one instruction too many when it fell
// in the first one's own entry (2026-12-14).
void twoEdges()
{
    struct Pair : SlotPeripheral {
        long long now = 0, at[2] = {};
        std::string_view name() const override { return "pair"; }
        void advanceCycles(int cycles) override
        {
            const long long before = now;
            now += cycles;
            for (const long long edge : at)
                if (before < edge && edge <= now) {
                    assertNmi(false);
                    assertNmi(true, static_cast<int>(now - edge));
                }
        }
    };
    const auto after = [](long long first, long long second, M6502::CpuMode mode, bool debugged) {
        Memory mem;
        M6502 cpu(&mem);
        mem.setCpu(&cpu);
        cpu.setCpuMode(mode);
        cpu.hardReset();
        auto card = std::make_unique<Pair>();
        card->at[0] = first; card->at[1] = second;
        mem.slotBus().plug(4, std::move(card));
        mem.setTestMode(true);
        const auto put = [&](uint16_t at, const std::vector<uint8_t>& bytes) {
            for (std::size_t i = 0; i < bytes.size(); ++i) mem.memWrite(static_cast<uint16_t>(at + i), bytes[i]);
        };
        put(0x0300, {0xEA, 0xEA, 0xEA, 0xEA, 0xEA, 0x4C, 0x05, 0x03});
        put(0x0400, {0xE6, 0x10, 0xEA, 0xEA, 0x40});               // NMI
        put(0x0500, {0xE6, 0x11, 0xEA, 0xEA, 0xEA, 0x40});         // IRQ
        put(0x0010, {0, 0});
        put(0xFFFA, {0x00, 0x04, 0x00, 0x03, 0x00, 0x05});
        for (int a = 0x0100; a < 0x0200; ++a) mem.memWrite(static_cast<uint16_t>(a), 0);
        cpu.setProgramCounter(0x0300);
        cpu.setStatusRegister(0x20);
        cpu.setStackPointer(0xF0);
        struct Hook : M6502DebugHook { bool onInstruction(uint16_t) override { return false; } } hook;
        if (debugged) cpu.setDebugHook(&hook);
        cpu.setIRQ(1);
        for (int i = 0; i < 80; ++i) {
            if (mem.memRead(0x0011)) cpu.setIRQ(0);                // the IRQ handler took it
            if (debugged) cpu.stepDebugged(); else cpu.step();
        }
        cpu.setDebugHook(nullptr);
        std::vector<uint8_t> seen(mem.data(), mem.data() + 0x0200);
        return seen;
    };
    for (const auto mode : {M6502::CpuMode::NMOS, M6502::CpuMode::CMOS})
        for (long long first = 1; first < 24; ++first)
            for (long long second = first + 1; second < first + 20; ++second)
                if (after(first, second, mode, false) != after(first, second, mode, true)) {
                    ++failures;
                    std::printf("FAIL two edges at %lld and %lld, %s: the debugged machine differs\n", first, second,
                                mode == M6502::CpuMode::CMOS ? "65C02" : "NMOS");
                }
}

}  // namespace

int main()
{
    twoEdges();
    using Mode = M6502::CpuMode;
    const std::vector<uint8_t> brk{0xEA, 0x18, 0x00, 0xE8, 0x38, 0xEA, 0xEA, 0x4C, 0x05, 0x03};
    table("NMOS, NMI and BRK", brk, 0x27, 0, Mode::NMOS,
          {{0x27, 0x36},                                                       // before CLC
           {0x26, 0x36}, {0x26, 0x36},                                         // after CLC
           {0x36, 0}, {0x36, 0}, {0x36, 0}, {0x36, 0}, {0x36, 0},              // the BRK taken, B set
           {0x27, 0x36}, {0x27, 0x36}});                                       // after SEC, in its handler

    // NOP; LDA #1; CLC; then the IRQ's entry.
    const std::vector<uint8_t> irq{0xEA, 0xA9, 0x01, 0x18, 0xEA, 0xEA, 0x4C, 0x05, 0x03};
    table("NMOS, NMI and IRQ", irq, 0x23, 3, Mode::NMOS,
          {{0x23, 0},                                                          // before LDA #1
           {0x21, 0}, {0x21, 0},                                               // after LDA #1
           {0x20, 0}, {0x20, 0}, {0x20, 0}, {0x20, 0}, {0x20, 0}, {0x20, 0}, {0x20, 0},
           {0x25, 0x20}, {0x25, 0x20}});                                       // after SEC, in its handler

    const std::vector<Row> cmosBrk{
        {0x27, 0x36, 0x0301}, {0x26, 0x36, 0x0302}, {0x26, 0x36, 0x0302},       // before and after CLC
        {0x26, 0x36, 0x0500}, {0x26, 0x36, 0x0500}, {0x26, 0x36, 0x0500},       // the BRK, then the NMI:
        {0x26, 0x36, 0x0500}, {0x26, 0x36, 0x0500}, {0x26, 0x36, 0x0500},       // nothing of the handler
        {0x26, 0x36, 0x0500},                                                   // between the two
        {0x27, 0x36, 0x0501}, {0x27, 0x36, 0x0501}};                            // its last cycle: after SEC
    table("65C02, NMI and BRK", brk, 0x27, 0, Mode::CMOS, cmosBrk);
    const std::vector<Row> cmosIrq{
        {0x23, 0, 0x0301}, {0x21, 0, 0x0303}, {0x21, 0, 0x0303},                // before and after LDA #1
        {0x20, 0, 0x0304}, {0x20, 0, 0x0304},                                   // after CLC, before the IRQ
        {0x24, 0x20, 0x0500}, {0x24, 0x20, 0x0500}, {0x24, 0x20, 0x0500},       // CLC's last cycle, the entry:
        {0x24, 0x20, 0x0500}, {0x24, 0x20, 0x0500}, {0x24, 0x20, 0x0500},       // both sequences, back to back
        {0x24, 0x20, 0x0500},
        {0x25, 0x20, 0x0501}, {0x25, 0x20, 0x0501}};
    table("65C02, NMI and IRQ", irq, 0x23, 3, Mode::CMOS, cmosIrq);

    // [A] No interrupt begins right after a 65C02's one-cycle NOP, nor in a
    // string of them (M6502_Undoc.cpp); one may begin before the string. The
    // PC pushed, for an interrupt that waits from a given step on.
    struct NopCase { const char* what; std::vector<uint8_t> program; bool ncr; int from; uint16_t pushed; };
    const std::vector<NopCase> nops{
        {"one, then INX", {0xEA, 0x03, 0xE8, 0xEA}, false, 2, 0x0303},
        {"a string, then INX", {0xEA, 0x03, 0x1B, 0xF3, 0xE8, 0xEA}, false, 2, 0x0305},
        {"in the string", {0xEA, 0x03, 0x1B, 0xF3, 0xE8, 0xEA}, false, 3, 0x0305},
        {"before it", {0xEA, 0x03, 0xE8, 0xEA}, false, 1, 0x0301},
        {"a two-cycle NOP holds nothing", {0xEA, 0x02, 0x00, 0xE8, 0xEA}, false, 2, 0x0303},
        {"NCR: $07 and $CB are such NOPs", {0xEA, 0x07, 0xCB, 0xE8, 0xEA}, true, 2, 0x0304}};
    for (const NopCase& c : nops)
        for (const bool nmi : {false, true}) {
            Memory mem;
            M6502 cpu(&mem);
            mem.setCpu(&cpu);
            cpu.setNcr65C02(c.ncr);
            cpu.setCpuMode(Mode::CMOS);
            cpu.hardReset();
            mem.setTestMode(true);
            for (std::size_t i = 0; i < c.program.size(); ++i)
                mem.memWrite(static_cast<uint16_t>(0x0300 + i), c.program[i]);
            for (const uint16_t v : {0xFFFA, 0xFFFE}) { mem.memWrite(v, 0x00); mem.memWrite(v + 1, 0x04); }
            mem.memWrite(0x0400, 0xEA);
            cpu.setProgramCounter(0x0300);
            cpu.setStatusRegister(0x20);
            cpu.setStackPointer(0xF0);
            for (int i = 0; i < 8 && (cpu.getProgramCounter() >> 8) == 0x03; ++i) {
                if (i == c.from) { if (nmi) cpu.setNMI(); else cpu.setIRQ(1); }
                cpu.step();
            }
            const int pushed = mem.memRead(0x01EF) | mem.memRead(0x01F0) << 8;
            if (pushed == c.pushed) continue;
            ++failures;
            std::printf("FAIL %s, %s: pushed PC %04X, expected %04X\n", c.what, nmi ? "NMI" : "IRQ", pushed, c.pushed);
        }

    // An edge in WAI's last idle cycle: its handler follows, not the next instruction.
    {
        Memory mem;
        M6502 cpu(&mem);
        mem.setCpu(&cpu);
        cpu.setNcr65C02(false);
        cpu.setCpuMode(Mode::CMOS);
        cpu.hardReset();
        mem.setTestMode(true);
        mem.memWrite(0x0300, 0xCB); mem.memWrite(0x0301, 0xE8);   // WAI / INX
        mem.memWrite(0xFFFA, 0x00); mem.memWrite(0xFFFB, 0x04);
        mem.memWrite(0x0400, 0xEA);
        cpu.setProgramCounter(0x0300);
        cpu.setXRegister(0);
        cpu.step();
        cpu.step();
        cpu.setNMI(0);
        cpu.step();
        if (cpu.getXRegister() != 0 || (cpu.getProgramCounter() >> 8) != 0x04) {
            ++failures;
            std::printf("FAIL WAI, edge in its last cycle: X %02X PC %04X\n", cpu.getXRegister(), cpu.getProgramCounter());
        }
    }

    std::printf("m6502_nmi_timing: %d failure(s)\n", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
