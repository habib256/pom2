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

// The debugger's view of a Mockingboard page (2026-12-16).
//
// The Watch, the Memory Viewer and the read-breakpoint value column all ask
// `Memory::peekCpuView`, which hands a slot page to the card's
// `peekSlotRom`. The Mockingboard did not answer it, so $C404 showed the
// flat mirror — a byte that has nothing to do with T1 — instead of the
// 6522's registers. This pins:
//
//   1. every address of the page, mirrors included, shows the register the
//      CPU would read there, for each variant's decode (A/C: two 6522s at
//      $Cs00 / $Cs80; Sound II and Sound/Speech I: the same read decode;
//      MEGA Audio: its 6522's read quirks; Mockingboard 4c: one 6522 behind
//      both halves), and that a //c's dormant 4c leaves the page to the
//      //c's own firmware (when the //c ROM is installed);
//   2. a peek has no side effect: a pending IFR survives peeks of T1CL, T2CL
//      and ORA, the three registers whose READ acknowledges a flag;
//   3. peeking EVERY address of the page after every instruction of a
//      T1-IRQ program leaves the machine byte-identical (RAM, registers,
//      cycle count, the card's snapshot) to the same run without peeks.

#include "M6502.h"
#include "Memory.h"
#include "Mockingboard.h"
#include "ResourcePaths.h"
#include "Via6522.h"

#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
void fail(const std::string& what) { std::printf("FAIL: %s\n", what.c_str()); ++g_failures; }

using Variant = MockingboardCard::Variant;

struct Rig {
    Memory mem;
    M6502  cpu{&mem};
    MockingboardCard* card = nullptr;

    explicit Rig(Variant v, bool mb4c = false)
    {
        mem.setCpu(&cpu);   // installs the slot IRQ router
        auto c = std::make_unique<MockingboardCard>(4, v);
        c->setCpu(&cpu);
        if (mb4c) c->setMockingboard4c(true);
        card = c.get();
        mem.slotBus().plug(4, std::move(c));
        cpu.hardReset();
        mem.slotBus().reset();
    }

    // A T1-IRQ program: both 6522s free-running (VIA1 T1 with its IRQ
    // enabled, VIA2 T1 and T2 polled), a handler that acknowledges through
    // T1CL and counts, a main loop that counts too.
    void load()
    {
        uint16_t p = 0x0300;
        auto emit = [&](std::initializer_list<uint8_t> bytes) {
            for (uint8_t b : bytes) mem.memWrite(p++, b);
        };
        for (uint16_t z = 0x10; z <= 0x12; ++z) mem.memWrite(z, 0);   // the counters
        emit({0x78});                                   // SEI
        emit({0xA9, 0xFF, 0x8D, 0x03, 0xC4});           // DDRA = $FF
        emit({0xA9, 0x5A, 0x8D, 0x01, 0xC4});           // ORA  = $5A
        emit({0xA9, 0x40, 0x8D, 0x0B, 0xC4});           // ACR  = T1 continuous
        emit({0xA9, 0xC0, 0x8D, 0x0E, 0xC4});           // IER  = T1
        emit({0xA9, 0x00, 0x8D, 0x04, 0xC4});           // T1LL = $00
        emit({0xA9, 0x04, 0x8D, 0x05, 0xC4});           // T1CH = $04: armed, $0402
        emit({0xA9, 0x40, 0x8D, 0x8B, 0xC4});           // VIA2 ACR continuous
        emit({0xA9, 0x37, 0x8D, 0x84, 0xC4});           // VIA2 T1LL
        emit({0xA9, 0x09, 0x8D, 0x85, 0xC4});           // VIA2 T1CH: armed
        emit({0xA9, 0x00, 0x8D, 0x88, 0xC4});           // VIA2 T2CL
        emit({0xA9, 0x30, 0x8D, 0x89, 0xC4});           // VIA2 T2CH: one-shot
        emit({0x58});                                   // CLI
        const uint16_t loop = p;
        emit({0xE6, 0x10});                             // INC $10
        emit({0xAD, 0x8D, 0xC4});                       // LDA $C48D (poll VIA2 IFR)
        emit({0x85, 0x12});                             // STA $12
        emit({0x4C, static_cast<uint8_t>(loop & 0xFF), static_cast<uint8_t>(loop >> 8)});
        // Handler at $0400: PHA ; LDA $C404 ; INC $11 ; PLA ; RTI
        p = 0x0400;
        emit({0x48, 0xAD, 0x04, 0xC4, 0xE6, 0x11, 0x68, 0x40});
        // The IRQ vector lives in ROM space: page in Language-Card RAM (two
        // odd $C08B accesses arm write-enable) so it can be written.
        (void)mem.memRead(0xC08B);
        (void)mem.memRead(0xC08B);
        mem.memWrite(0xFFFE, 0x00);
        mem.memWrite(0xFFFF, 0x04);
        cpu.setProgramCounter(0x0300);
    }
};

// What the CPU reads at $C4xx, by the variant's decode, from the register
// file the card exposes for its own diagnostics.
uint8_t expected(const Rig& r, uint8_t low8, bool mb4c)
{
    const int chip = mb4c ? 0 : ((low8 & 0x80) ? 1 : 0);
    return r.card->peekViaRegister(chip, low8 & 0x0F);
}

void checkPage(const char* what, Rig& r, bool mb4c)
{
    int bad = 0;
    for (int low = 0; low < 256; ++low) {
        const uint8_t got  = r.mem.peekCpuView(static_cast<uint16_t>(0xC400 + low));
        const uint8_t want = expected(r, static_cast<uint8_t>(low), mb4c);
        uint8_t direct = 0;
        const bool answered = r.card->peekSlotRom(static_cast<uint8_t>(low), direct);
        if (got != want || !answered || direct != want) {
            if (bad++ < 4)
                std::printf("  %s $C4%02X: view $%02X card %s$%02X, register $%02X\n",
                            what, low, got, answered ? "" : "(no answer) ", direct, want);
        }
    }
    if (bad) fail(std::string(what) + ": the debugger's view of $C400-$C4FF is not the 6522");
}

// Run `cycles` one instruction at a time; peek the page after each when asked.
void runFor(Rig& r, long cycles, bool peek)
{
    long done = 0;
    unsigned sink = 0;
    while (done < cycles) {
        done += r.cpu.run(1);
        if (peek)
            for (int pass = 0; pass < 2; ++pass)
                for (int low = 0; low < 256; ++low) {
                    sink += r.mem.peekCpuView(static_cast<uint16_t>(0xC400 + low));
                    uint8_t v = 0;
                    (void)r.card->peekSlotRom(static_cast<uint8_t>(low), v);
                    sink += v;
                }
    }
    if (sink == 0xFFFFFFFFu) std::printf(" ");   // keep the peeks
}

struct State {
    std::vector<uint8_t> ram, card;
    uint8_t a, x, y, p, sp;
    uint16_t pc;
    uint64_t cycles;
    bool operator==(const State& o) const {
        return ram == o.ram && card == o.card && a == o.a && x == o.x && y == o.y &&
               p == o.p && sp == o.sp && pc == o.pc && cycles == o.cycles;
    }
};

State capture(Rig& r)
{
    State s;
    s.ram.resize(0x10000);
    for (int a = 0; a < 0x10000; ++a) s.ram[a] = r.mem.peekCpuView(static_cast<uint16_t>(a));
    r.card->appendSnapshotState(s.card);
    s.a = r.cpu.getAccumulator(); s.x = r.cpu.getXRegister(); s.y = r.cpu.getYRegister();
    s.p = r.cpu.getStatusRegister(); s.sp = r.cpu.getStackPointer();
    s.pc = r.cpu.getProgramCounter(); s.cycles = r.cpu.getCycleCountNow();
    return s;
}

void testVariant(const char* what, Variant v, bool mb4c = false)
{
    // 1. The page shows the registers, while the program runs.
    {
        Rig r(v, mb4c);
        r.load();
        runFor(r, 20000, false);
        if (r.mem.peekMainRam(0x11) == 0) fail(std::string(what) + ": the T1 IRQ never ran");
        checkPage(what, r, mb4c);
        runFor(r, 777, false);
        checkPage(what, r, mb4c);
    }
    // 3. Peeking changes nothing.
    {
        Rig plain(v, mb4c), peeked(v, mb4c);
        plain.load();
        peeked.load();
        runFor(plain, 60000, false);
        runFor(peeked, 60000, true);
        const State a = capture(plain), b = capture(peeked);
        if (!(a == b))
            fail(std::string(what) + ": peeking the page changed the machine (IRQs " +
                 std::to_string(a.ram[0x11]) + " vs " + std::to_string(b.ram[0x11]) +
                 ", cycles " + std::to_string(a.cycles) + " vs " + std::to_string(b.cycles) + ")");
        else if (a.ram[0x11] < 10)
            fail(std::string(what) + ": too few T1 IRQs to prove anything");
    }
}

// 2. A peek of a register whose READ acknowledges a flag leaves it pending.
void testNoAcknowledge()
{
    Rig r(Variant::AC);
    // T1 one-shot, IRQ disabled at the 6522: the flag rises and stays.
    uint16_t p = 0x0300;
    for (uint8_t b : {0x78, 0xA9, 0x10, 0x8D, 0x04, 0xC4,   // SEI ; T1LL = $10
                      0xA9, 0x00, 0x8D, 0x05, 0xC4,         // T1CH = $00: armed
                      0x4C, 0x0B, 0x03})                    // JMP * (at $030B)
        r.mem.memWrite(p++, b);
    r.cpu.setProgramCounter(0x0300);
    runFor(r, 200, false);
    const uint8_t before = r.mem.peekCpuView(0xC40D);
    if (!(before & 0x40)) { fail("IFR.T1 did not rise for the acknowledge test"); return; }
    for (int i = 0; i < 8; ++i) {
        (void)r.mem.peekCpuView(0xC404);   // T1CL: a READ clears IFR.T1
        (void)r.mem.peekCpuView(0xC408);   // T2CL: a READ clears IFR.T2
        (void)r.mem.peekCpuView(0xC401);   // ORA:  a READ clears IFR.CA1/CA2
    }
    if (r.mem.peekCpuView(0xC40D) != before)
        fail("a peek of T1CL acknowledged IFR.T1");
    // The live read does acknowledge it — the peek is not just blind.
    (void)r.mem.memRead(0xC404);
    if (r.mem.peekCpuView(0xC40D) & 0x40) fail("the live T1CL read did not acknowledge IFR.T1");
}

// 4. The debugger's ROM patch (Assemble with "Allow ROM writes") takes a
// slot page only where the card's peek is FIRMWARE. The 6522's page now
// answers a peek, but it is I/O: a patch there would make the CPU's own
// read of a register return the patched byte whenever the register held
// the value it had when patched (Memory::patchedRomByte) — T1CL at $C404
// would read $EA once per counter lap (bug hunt 2026-12-16).
void testRegistersAreNotPatchable()
{
    Rig r(Variant::AC);
    const uint8_t nop = 0xEA;
    const auto bank = r.mem.debugBank(0xC404);
    if (r.mem.patchDebugRom(0xC404, &nop, 1, bank))
        fail("the debugger patched the Mockingboard's 6522 (T1CL at $C404) as if it were ROM");
    if (r.mem.hasDebugRomPatches()) fail("a refused 6522 patch left a patch behind");
}

// The //c: a 4c sleeps until a write into $C400-$C4FF, and the page is the
// //c's own firmware until then — the view must not wake it either.
void testIicDormant()
{
    const std::string rom = pom2::findResource("roms/apple2c-32Kv0.rom");
    if (rom.empty()) { std::printf("  (//c ROM absent: the dormant-4c case is skipped)\n"); return; }
    Memory mem;
    M6502  cpu(&mem);
    mem.setCpu(&cpu);
    mem.clearRam();
    mem.resetSoftSwitches();
    mem.setIIEMode(true);
    if (!mem.loadAppleIIRom(rom.c_str(), /*pickLowerHalf=*/true)) { fail("cannot load the //c ROM"); return; }
    auto c = std::make_unique<MockingboardCard>(3);
    c->setMockingboard4c(true);
    c->setCpu(&cpu);
    MockingboardCard* card = c.get();
    mem.slotBus().plug(3, std::move(c));
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    cpu.hardReset();
    for (int low = 0; low < 256; ++low)
        if (mem.peekCpuView(static_cast<uint16_t>(0xC400 + low)) !=
            mem.internalIORomData()[0x400 + low]) {
            fail("a dormant 4c's page is not the //c firmware in the view");
            break;
        }
    if (mem.iicExpansionAwake()) fail("the view woke the 4c");
    mem.memWrite(0xC40B, 0x40);   // any write wakes it ([B] MB4c manual)
    if (!mem.iicExpansionAwake()) { fail("a write did not wake the 4c"); return; }
    for (int low = 0; low < 256; ++low)
        if (mem.peekCpuView(static_cast<uint16_t>(0xC400 + low)) !=
            card->peekViaRegister(0, low & 0x0F)) {
            fail("an awake 4c's page is not its 6522 in the view");
            break;
        }
}

} // namespace

int main()
{
    testVariant("A/C", Variant::AC);
    testVariant("Sound II", Variant::SoundII);
    testVariant("Sound/Speech I", Variant::SoundI);
    testVariant("MEGA Audio", Variant::MegaAudio);
    testVariant("Mockingboard 4c", Variant::AC, /*mb4c=*/true);
    testNoAcknowledge();
    testRegistersAreNotPatchable();
    testIicDormant();
    if (g_failures) {
        std::printf("mockingboard_debug_peek: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("mockingboard_debug_peek: OK\n");
    return 0;
}
