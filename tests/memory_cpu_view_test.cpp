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

// Pin for Memory::peekCpuView / snapshotCpuView / peekCpuWriteTarget — the
// side-effect-free paged view the Debugger panel and the Memory Viewer read.
//
// The bug it exists for (hunt #4, #11 + #12): both panels snapshotted
// `Memory::data()`, the flat MAIN-bank mirror. On a //e executing out of aux,
// out of a RamWorks bank or out of language-card RAM, the disassembly showed
// bytes the CPU never fetches — so the instruction boundaries were wrong and
// every breakpoint set by clicking that listing landed mid-instruction. The
// Memory Viewer had the matching write bug: it read the mirror but wrote
// through memWrite(), so under 80STORE/RAMWRT an Undo pushed a main-RAM byte
// into aux.
//
// Three properties are asserted, over the same paging matrix bus_fastpath_test
// walks:
//
//   1. VALUE: peekCpuView(a) == memRead(a) for all of $0000-$BFFF and
//      $D000-$FFFF (the ranges the view claims to resolve), plus the //e
//      internal-I/O-ROM window when the paging state maps it there.
//   2. NO SIDE EFFECTS: a full snapshotCpuView() over all 64 KiB — soft
//      switches included — leaves the machine's serialized state, the
//      INTC8ROM latch and the $C800 expansion owner bit-identical.
//   3. WRITE TARGET: peekCpuWriteTarget(a) is the byte memWrite(a, …) would
//      replace, which under RAMWRT≠RAMRD is NOT peekCpuView(a).

#include "DiskIICard.h"
#include "M6502.h"
#include "Memory.h"
#include "MouseCardAppleWin.h"

#include <cstdio>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

struct MemoryFastPathProbe {
    static bool    intC8Rom(const Memory& m)                   { return m.intC8Rom; }
    static void    setIntC8Rom(Memory& m, bool v)              { m.intC8Rom = v; }
    static void    seedMain(Memory& m, uint16_t a, uint8_t v)  { m.mem[a] = v; }
    static void    seedAux(Memory& m, uint16_t a, uint8_t v)   { m.aux[a] = v; }
    static uint8_t mainAt(const Memory& m, uint16_t a)         { return m.mem[a]; }
    static uint8_t auxAt(const Memory& m, uint16_t a)          { return m.aux[a]; }
    static void    writeSlow(Memory& m, uint16_t a, uint8_t v) { m.memWriteSlow(a, v); }
    static bool    lcReadRam(const Memory& m)                  { return m.lcReadRam; }
};

namespace {

int g_failures = 0;

void fail(const char* what, unsigned state, unsigned addr,
          unsigned a, unsigned b)
{
    if (++g_failures <= 20)
        std::fprintf(stderr,
                     "FAIL %s state=%u addr=$%04X view=%02X bus=%02X\n",
                     what, state, addr, a, b);
}

std::string findRom()
{
    for (const char* p : { "roms/apple2e.rom", "../roms/apple2e.rom",
                           "../../roms/apple2e.rom" }) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(p, ec)) return p;
    }
    return {};
}

enum : unsigned {
    S_INTCXROM = 1u << 0,
    S_SLOTC3   = 1u << 1,
    S_INTC8    = 1u << 2,
    S_LCRAM    = 1u << 3,
    S_RAMRD    = 1u << 4,
    S_RAMWRT   = 1u << 5,
    S_ALTZP    = 1u << 6,
    S_80STORE  = 1u << 7,
    S_PAGE2    = 1u << 8,
    S_HIRES    = 1u << 9,
    S_COUNT    = 1u << 10,
};

void applyState(Memory& m, unsigned s)
{
    m.resetSoftSwitches();
    m.memWrite((s & S_INTCXROM) ? 0xC007 : 0xC006, 0);
    m.memWrite((s & S_SLOTC3)   ? 0xC00B : 0xC00A, 0);
    m.memWrite((s & S_RAMRD)    ? 0xC003 : 0xC002, 0);
    m.memWrite((s & S_RAMWRT)   ? 0xC005 : 0xC004, 0);
    m.memWrite((s & S_ALTZP)    ? 0xC009 : 0xC008, 0);
    m.memWrite((s & S_80STORE)  ? 0xC001 : 0xC000, 0);
    (void)m.memRead((s & S_PAGE2) ? 0xC055 : 0xC054);
    (void)m.memRead((s & S_HIRES) ? 0xC057 : 0xC056);
    if (s & S_LCRAM) { (void)m.memRead(0xC083); (void)m.memRead(0xC083); }
    else             { (void)m.memRead(0xC082); }
    MemoryFastPathProbe::setIntC8Rom(m, (s & S_INTC8) != 0);
}

// True when the //e paging state maps the motherboard internal I/O ROM at
// `addr` — the only part of $C100-$CFFF the view claims to resolve (a slot
// card's $Cn00 page can be MMIO, so it is deliberately left as the mirror).
bool mapsInternalIORom(unsigned s, unsigned addr)
{
    const bool c3     = (addr & 0xFF00u) == 0xC300u;
    const bool slotC3 = (s & S_SLOTC3) != 0;
    if (s & S_INTCXROM) return true;
    if (c3 && !slotC3)  return true;
    if ((s & S_INTC8) && addr >= 0xC800) return true;
    return false;
}

}  // namespace

// A //c forces INTCXROM, yet lets a card that exposesIicOnboardRom through
// at its $Cn page — the AppleWin-HLE mouse in slot 4 here. The view stopped
// at the //c's own ROM, so the debugger disassembled the IOU mouse firmware
// while the CPU ran the card's EPROM: 246 of 256 bytes differed (bug hunt
// 2026-10-16). memRead of $C4xx has no side effect for this card.
int testIicPunchedCardRom()
{
    namespace fs = std::filesystem;
    std::string rom, mouse;
    for (const char* base : {"", "../", "../../"}) {
        if (rom.empty() && fs::exists(std::string(base) + "roms/apple2c-32Kv0.rom"))
            rom = std::string(base) + "roms/apple2c-32Kv0.rom";
        if (mouse.empty() && fs::exists(std::string(base) + "roms/mouse_341-0270-c.bin"))
            mouse = std::string(base) + "roms/mouse_341-0270-c.bin";
    }
    if (rom.empty() || mouse.empty()) {
        std::fprintf(stderr, "memory_cpu_view: //c or mouse ROM missing — //c case skipped\n");
        return 0;
    }
    Memory m;
    M6502 cpu(&m);
    m.setCpu(&cpu);
    m.clearRam();
    m.setIIEMode(true);
    if (!m.loadAppleIIRom(rom.c_str(), /*pickLowerHalf=*/true)) return 1;
    m.resetSoftSwitches();
    auto card = std::make_unique<MouseCardAppleWin>(4);
    if (!card->loadRom(mouse)) return 1;
    m.slotBus().plug(4, std::move(card));
    int diffs = 0;
    for (unsigned a = 0xC400; a < 0xC500; ++a) {
        const uint8_t view = m.peekCpuView(static_cast<uint16_t>(a));
        const uint8_t bus  = m.memRead(static_cast<uint16_t>(a));
        if (view != bus && diffs++ < 4)
            std::fprintf(stderr, "  $%04X view=$%02X bus=$%02X\n", a, view, bus);
    }
    if (diffs) {
        std::fprintf(stderr, "FAIL: //c $C4xx view differs from the bus at %d bytes\n", diffs);
        return 1;
    }
    std::puts("[ OK ] //c: the view shows the punched-through card ROM");
    return 0;
}

// A //e with a card's firmware mapped (INTCXROM off): the view used to fall
// back to the flat mirror, never filled there, so card ROM read as $00 —
// BRKs in the disassembly, and Step Over never saw the card's RTS (bug hunt
// 2026-10-23). The card's side-effect-free peek is asked now.
struct RomCard final : SlotPeripheral {
    uint8_t slotRomRead(uint8_t low8) override { return static_cast<uint8_t>(low8 ^ 0x60); }
    bool peekSlotRom(uint8_t low8, uint8_t& out) const override {
        out = static_cast<uint8_t>(low8 ^ 0x60); return true;
    }
    std::string_view name() const override { return "rom card"; }
};
int testIieCardRomView()
{
    Memory m;
    m.clearRam();
    m.setIIEMode(true);
    m.resetSoftSwitches();                      // INTCXROM off: slots mapped
    m.slotBus().plug(5, std::make_unique<RomCard>());
    for (unsigned a = 0xC500; a < 0xC600; ++a) {
        if (m.peekCpuView(static_cast<uint16_t>(a)) != m.memRead(static_cast<uint16_t>(a))) {
            std::fprintf(stderr, "FAIL: //e $%04X view=$%02X bus=$%02X\n", a,
                         m.peekCpuView(static_cast<uint16_t>(a)),
                         m.memRead(static_cast<uint16_t>(a)));
            return 1;
        }
    }
    std::puts("[ OK ] //e: the view shows a slot card's ROM");
    return 0;
}

// The Premium SoftCard //e sits in the aux slot (Memory::AuxSlotPort): while
// it inverts A15 the 6502's aux accesses land on the physical cell
// addr ^ $8000, and under RAMRD with the Z80 running a read of aux $2000 is
// the card's status byte. The CPU takes both (Memory.cpp iieMemRead /
// iieMemWrite); the view returned aux[addr], so the listing, the viewers and
// the Watch showed a byte the CPU was not reading, and the debug bank named
// the wrong RAM. This port answers as PremiumSoftCard.h does, own DRAM cell
// at $0400-$07FF included.
struct PremiumPort final : Memory::AuxSlotPort {
    bool flip = false, run = false;
    uint8_t status = 0x5A;
    uint8_t dram[0x400] = {};
    void c07eWrite(uint8_t) override {}
    bool flipsA15() const override { return flip; }
    bool answersStatus(uint8_t& value) const override {
        if (!run) return false;
        value = status;
        return true;
    }
    bool divertsAux() const override { return flip || run; }
    uint8_t* ownCell(uint16_t phys) override {
        return (phys >= 0x0400 && phys < 0x0800) ? &dram[phys - 0x0400] : nullptr;
    }
};
int testPremiumSoftCardView()
{
    using B = pom2::DebugBank;
    PremiumPort port;                      // outlives the Memory below
    Memory m;
    m.clearRam();
    m.setIIEMode(true);
    m.resetSoftSwitches();
    m.setAuxSlotPort(&port);
    // Distinct patterns: main, aux by physical cell (the aux LC above
    // $BFFF, the card's DRAM at $0400-$07FF), so the wrong cell shows.
    for (unsigned a = 0; a < 0xC000; ++a)
        MemoryFastPathProbe::seedMain(m, static_cast<uint16_t>(a), static_cast<uint8_t>(0x11 + a * 7));
    for (unsigned p = 0; p < 0x10000; ++p)
        m.auxPhysical(static_cast<uint16_t>(p)) = static_cast<uint8_t>(0x99 + p * 13 + (p >> 8));
    int failures = 0;
    const auto compare = [&](const char* what, unsigned state) {
        std::vector<uint8_t> bulk(0x10000, 0);
        m.snapshotCpuView(bulk.data());
        for (unsigned a = 0; a < 0xC000; ++a) {
            const uint8_t pv = m.peekCpuView(static_cast<uint16_t>(a));
            const uint8_t bv = m.memRead(static_cast<uint16_t>(a));
            if (pv != bv) { fail(what, state, a, pv, bv); ++failures; }
            if (bulk[a] != pv) { fail("premium bulk", state, a, bulk[a], pv); ++failures; }
        }
    };
    for (int mode = 0; mode < 3; ++mode) {
        port.flip = mode != 1;                 // 0: flip, 1: status only, 2: both
        port.run  = mode != 0;
        m.refreshAuxSlotPort();
        for (unsigned s : {unsigned{S_RAMRD}, unsigned{S_RAMRD | S_ALTZP},
                           unsigned{S_80STORE | S_PAGE2 | S_HIRES}, unsigned{0}}) {
            applyState(m, s);
            compare("premium value", s | (static_cast<unsigned>(mode) << 12));
        }
    }
    // Not degenerate: the flipped view is not aux[addr], the status is the
    // card's, and the debug bank names the RAM really reached.
    port.flip = true; port.run = true;
    m.refreshAuxSlotPort();
    applyState(m, S_RAMRD | S_RAMWRT);
    if (m.peekCpuView(0xA000) != m.auxPhysical(0x2000) ||
        m.peekCpuView(0xA000) == MemoryFastPathProbe::auxAt(m, 0xA000)) {
        std::fprintf(stderr, "FAIL premium: the flipped view is not aux $2000\n");
        ++failures;
    }
    if (m.peekCpuView(0x2000) != port.status) {
        std::fprintf(stderr, "FAIL premium: aux $2000 under RAMRD is not the card's status\n");
        ++failures;
    }
    // A flipped access is AuxA15, and physicalCell names the cell it reaches:
    // no bank at the CPU address could (aux $2000 is not aux0:$A000).
    using D = pom2::DebugAddress;
    const auto cell = [&](uint16_t a) { return pom2::physicalCell({a, m.debugBank(a)}); };
    if (m.debugBank(0x2000) != B{B::Io} || m.debugBank(0x2000, true) != B{B::AuxA15, 0} ||
        m.debugBank(0xA000) != B{B::AuxA15, 0} ||
        cell(0xA000) != D{0x2000, {B::Aux, 0}} ||
        cell(0x4000) != D{0xD000, {B::AuxLanguage, 0, 1}} ||
        cell(0x5000) != D{0xD000, {B::AuxLanguage, 0, 2}} ||
        cell(0x6000) != D{0xE000, {B::AuxLanguage, 0, 0}}) {
        std::fprintf(stderr, "FAIL premium: debugBank does not name the flipped cell's RAM\n");
        ++failures;
    }
    // The aux language card under ALTZP is flipped too: $D123 in bank 1 is
    // aux $4123, in bank 2 aux $5123, $E123 aux $6123 — not the language
    // card's own RAM, which aux0lc1/aux0lc2 would name.
    applyState(m, S_RAMRD | S_RAMWRT | S_ALTZP);
    (void)m.memRead(0xC08B); (void)m.memRead(0xC08B);           // bank 1, RAM read + write
    const bool bank1 = m.debugBank(0xD123) == B{B::AuxA15, 0, 1} && cell(0xD123) == D{0x4123, {B::Aux, 0}} &&
                       m.peekCpuView(0xD123) == m.auxPhysical(0x4123);
    (void)m.memRead(0xC083); (void)m.memRead(0xC083);           // bank 2
    const bool bank2 = m.debugBank(0xD123) == B{B::AuxA15, 0, 2} && cell(0xD123) == D{0x5123, {B::Aux, 0}} &&
                       cell(0xE123) == D{0x6123, {B::Aux, 0}} && m.peekCpuView(0xD123) == m.auxPhysical(0x5123);
    if (!bank1 || !bank2) {
        std::fprintf(stderr, "FAIL premium: the flipped aux language card is not named as the aux RAM it reaches\n");
        ++failures;
    }
    (void)m.memRead(0xC082);                                    // ROM again
    applyState(m, S_RAMRD | S_RAMWRT);
    // Write target = the byte memWrite replaces, the flipped cell.
    const uint8_t replaced = m.peekCpuWriteTarget(0x8500);   // → $0500, the card's DRAM
    if (replaced != port.dram[0x100]) {
        std::fprintf(stderr, "FAIL premium: write target is not the flipped cell\n");
        ++failures;
    }
    m.memWrite(0x8500, static_cast<uint8_t>(replaced ^ 0xFF));
    if (port.dram[0x100] != static_cast<uint8_t>(replaced ^ 0xFF)) {
        std::fprintf(stderr, "FAIL premium: memWrite did not land on the flipped cell\n");
        ++failures;
    }
    m.setAuxSlotPort(nullptr);
    if (failures) return 1;
    std::puts("[ OK ] //e + Premium SoftCard: the view follows the A15 flip and the status byte");
    return 0;
}

int main()
{
    if (testIicPunchedCardRom() != 0) return 1;
    if (testIieCardRomView() != 0) return 1;
    if (testPremiumSoftCardView() != 0) return 1;
    const std::string rom = findRom();
    if (rom.empty()) {
        std::fprintf(stderr,
                     "memory_cpu_view: roms/apple2e.rom not found — skipped\n");
        return 77;   // ctest SKIP_RETURN_CODE
    }

    for (int iie = 0; iie < 2; ++iie) {
        Memory m;
        m.setIIEMode(iie != 0);
        if (!m.loadAppleIIRom(rom.c_str())) {
            std::fprintf(stderr, "loadAppleIIRom failed\n");
            return 1;
        }
        m.slotBus().plug(6, std::make_unique<DiskIICard>());

        // Distinct patterns per bank, so reading the WRONG bank shows.
        for (unsigned a = 0; a < 0xC000; ++a) {
            MemoryFastPathProbe::seedMain(m, static_cast<uint16_t>(a),
                                          static_cast<uint8_t>(0x11 + a * 7));
            MemoryFastPathProbe::seedAux(m, static_cast<uint16_t>(a),
                                         static_cast<uint8_t>(0x99 + a * 13));
        }
        for (unsigned bank = 0; bank < 2; ++bank) {
            const uint16_t sw = bank ? 0xC08B : 0xC083;
            (void)m.memRead(sw); (void)m.memRead(sw);
            for (unsigned a = 0xD000; a < 0x10000; ++a)
                MemoryFastPathProbe::writeSlow(
                    m, static_cast<uint16_t>(a),
                    static_cast<uint8_t>((bank ? 0x40 : 0xC0) + a * 3));
        }

        std::vector<uint8_t> view(0x10000, 0);

        for (unsigned s = 0; s < S_COUNT; ++s) {
            if (!iie && (s & ~S_LCRAM)) continue;   // ][+: only the LC bit
            applyState(m, s);

            // ── 1. value ────────────────────────────────────────────────
            for (unsigned a = 0; a < 0x10000; ++a) {
                const bool io = (a >= 0xC000 && a <= 0xC0FF);
                const bool slotWindow =
                    (a >= 0xC100 && a < 0xD000) &&
                    !(iie && mapsInternalIORom(s, a));
                if (io || slotWindow || a == 0xCFFF) continue;

                const uint8_t pv = m.peekCpuView(static_cast<uint16_t>(a));
                const uint8_t bv = m.memRead(static_cast<uint16_t>(a));
                if (pv != bv) fail("value", s, a, pv, bv);
                // memRead may have moved INTC8ROM; put the state back.
                MemoryFastPathProbe::setIntC8Rom(m, (s & S_INTC8) != 0);
            }

            // ── 2. no side effects, over the WHOLE 64 K ─────────────────
            applyState(m, s);
            std::vector<uint8_t> before;
            m.appendSnapshotState(before);
            const bool latchBefore = MemoryFastPathProbe::intC8Rom(m);
            const int  expBefore   = m.slotBus().getActiveExpansionSlot();

            m.snapshotCpuView(view.data());

            std::vector<uint8_t> after;
            m.appendSnapshotState(after);
            if (before != after) {
                std::fprintf(stderr,
                    "FAIL snapshotCpuView changed machine state (state=%u)\n", s);
                ++g_failures;
            }
            if (latchBefore != MemoryFastPathProbe::intC8Rom(m)) {
                std::fprintf(stderr,
                    "FAIL snapshotCpuView moved INTC8ROM (state=%u)\n", s);
                ++g_failures;
            }
            if (expBefore != m.slotBus().getActiveExpansionSlot()) {
                std::fprintf(stderr,
                    "FAIL snapshotCpuView claimed/released $C800 (state=%u)\n", s);
                ++g_failures;
            }
            // The bulk form must agree with the single-address one.
            for (unsigned a = 0; a < 0x10000; ++a) {
                const uint8_t pv = m.peekCpuView(static_cast<uint16_t>(a));
                if (view[a] != pv) fail("bulk", s, a, view[a], pv);
            }
        }

        if (!iie) continue;

        // ── 3. write target ────────────────────────────────────────────
        // RAMWRT on, RAMRD off: reads come from main, writes go to aux. A
        // view-derived undo record would capture the main byte here.
        applyState(m, S_RAMWRT);
        MemoryFastPathProbe::seedMain(m, 0x6000, 0x11);
        MemoryFastPathProbe::seedAux(m, 0x6000, 0x22);
        if (m.peekCpuView(0x6000) != 0x11) {
            std::fprintf(stderr, "FAIL read view is not main under RAMWRT\n");
            ++g_failures;
        }
        if (m.peekCpuWriteTarget(0x6000) != 0x22) {
            std::fprintf(stderr, "FAIL write target is not aux under RAMWRT\n");
            ++g_failures;
        }
        const uint8_t replaced = m.peekCpuWriteTarget(0x6000);
        m.memWrite(0x6000, 0x55);
        if (MemoryFastPathProbe::auxAt(m, 0x6000) != 0x55 ||
            MemoryFastPathProbe::mainAt(m, 0x6000) != 0x11) {
            std::fprintf(stderr, "FAIL memWrite did not land in aux\n");
            ++g_failures;
        }
        // Undo, the way the viewer replays it.
        m.memWrite(0x6000, replaced);
        if (MemoryFastPathProbe::auxAt(m, 0x6000) != 0x22) {
            std::fprintf(stderr, "FAIL undo did not restore the aux byte\n");
            ++g_failures;
        }

        // Language card, the #11 headline: LC RAM mapped in, and the flat
        // mirror still holds ROM.
        applyState(m, S_LCRAM);
        const uint8_t lcView   = m.peekCpuView(0xD000);
        const uint8_t lcBus    = m.memRead(0xD000);
        const uint8_t lcMirror = m.data()[0xD000];
        if (lcView != lcBus) {
            std::fprintf(stderr, "FAIL LC view %02X != bus %02X\n", lcView, lcBus);
            ++g_failures;
        }
        if (lcView == lcMirror) {
            std::fprintf(stderr,
                "FAIL LC view equals the flat mirror — test setup is degenerate\n");
            ++g_failures;
        }
    }

    if (g_failures) {
        std::fprintf(stderr, "memory_cpu_view: %d failures\n", g_failures);
        return 1;
    }
    std::printf("memory_cpu_view: ok\n");
    return 0;
}
