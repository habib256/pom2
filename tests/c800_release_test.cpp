// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which accesses make a card let go of $C800-$CFFF, card by card.
//
// The Apple II convention is one address, $CFFF, and no word about RESET:
// [B] Apple II Reference Manual (1979) p. 85, Fig. 8 — a latch with
//     S = I/O SELECT and R = $CFFF. Fig. 9 on the same page lets a card
//     decode less ("$CFXX Decoding"), and cards did, each its own way:
//
//         card                 lets go on        RESET clears   source
//         (the convention)     $CFFF             no             Fig. 8
//         Super Serial Card    $CF00-$CFFF       yes            its manual p. 46
//         Grappler (1981)      $CFF0-$CFFF       no             its schematic
//         Grappler+            $CFF0-$CFFF       no             its schematic
//         Liron                $CFFE-$CFFF       yes            board schematic
//         CFFA 2.0             $CFEF, $CFFF      no             its CPLD source
//         Videoterm            $CE00-$CFFF       no             schematic V8010
//         ThunderClock Plus    $CC00-$CFFF       yes            traced board
//         UltraTerm            $CFE0-$CFFF       no [F]         manual App. S, § Y.2
//
// The overrides carry the citations (SlotPeripheral.h has the table). This
// test pins the table, runs two of the cards through the bus, and — when the
// firmware dumps are present — checks the ROMs agree: every card leaves the
// bytes it cannot serve unused.

#include "CffaCard.h"
#include "ClockCard.h"
#include "GrapplerCard.h"
#include "GrapplerClassicCard.h"
#include "LironCard.h"
#include "Memory.h"
#include "SlotBus.h"
#include "SlotPeripheral.h"
#include "SuperSerialCard.h"
#include "VidexUltratermCard.h"
#include "VidexVideotermCard.h"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace {

int failures = 0;

void expect(bool ok, const std::string& what)
{
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++failures;
}

struct PlainRomCard final : SlotPeripheral {
    std::string_view name() const override { return "plain"; }
    uint8_t deviceSelectRead(uint8_t) override { return 0xFF; }
    void    deviceSelectWrite(uint8_t, uint8_t) override {}
    uint8_t slotRomRead(uint8_t) override { return 0x11; }
    uint8_t expansionRomRead(uint16_t) override { return 0x22; }
    bool    takesC800() const override { return true; }
};

// Every one of the 2048 offsets, against the set the schematic gives.
void expectDecode(const SlotPeripheral& card, const char* label,
                  const std::function<bool(uint16_t)>& releases, bool onReset)
{
    int wrong = 0;
    uint16_t first = 0;
    for (uint16_t off = 0; off < 0x800; ++off) {
        if (card.releasesC800At(off) != releases(off)) {
            if (!wrong) first = off;
            ++wrong;
        }
    }
    char msg[160];
    std::snprintf(msg, sizeof msg, "%s: the release decode matches its schematic "
                  "(%d of 2048 addresses wrong, first $%04X)", label, wrong,
                  wrong ? 0xC800 + first : 0);
    expect(wrong == 0, msg);
    expect(card.releasesC800OnReset() == onReset,
           std::string(label) + (onReset ? ": RESET clears the latch"
                                         : ": RESET leaves the latch alone"));
}

std::vector<uint8_t> readRom(const char* path)
{
    std::ifstream in(path, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), {});
}

// [A] @retro-mike's II+, MAME #15619, INTC8ROM_2p (mem-15619-7.jpg).
// Pin the actual bytes from the matrix rather than deriving expected
// values from the same emulated ROMs that feed the two drivers.
void testSerialLironConflict()
{
    auto serial = std::make_unique<SuperSerialCard>(1);
    auto liron = std::make_unique<pom2::LironCard>(5);
    if (!liron->romLoaded() || !serial->loadFirmware(readRom("roms/ssc_341-0065-a.bin"))) {
        std::printf("  [SKIP] SSC / Liron conflict requires both ROMs\n");
        return;
    }
    Memory mem;
    auto& bus = mem.slotBus();
    bus.plug(1, std::move(serial));
    bus.plug(5, std::move(liron));
    const auto reads = [&](uint8_t second) {
        return mem.memRead(0xC800) == 0x20 && mem.memRead(0xC801) == second;
    };
    mem.memRead(0xC100);
    expect(reads(0x9B), "SSC alone drives 20 9B");
    std::vector<uint8_t> single;
    mem.appendSnapshotState(single);
    mem.memRead(0xCFFF);
    mem.memRead(0xC500);
    expect(reads(0xEE), "Liron alone drives 20 EE");

    for (bool serialFirst : {true, false}) {
        mem.memWrite(0xCFFF, 0);
        mem.memRead(serialFirst ? 0xC100 : 0xC500);
        mem.memRead(serialFirst ? 0xC500 : 0xC100);
        expect(mem.peekCpuView(0xC801) == 0x8A && reads(0x8A),
               "both orders give 20 8A to the debugger and CPU");
        const uint8_t patch = 0xAA;
        expect(!mem.patchDebugRom(0xC801, &patch, 1, mem.debugBank(0xC801)),
               "a mixed byte cannot be patched as one card's ROM");
        std::vector<uint8_t> both;
        mem.appendSnapshotState(both);
        uint32_t banks = 0;
        expect(mem.loadSnapshotState(single.data(), single.size(), &banks) && reads(0x9B),
               "an older one-owner record clears the second latch");
        expect(mem.loadSnapshotState(both.data(), both.size(), &banks) && reads(0x8A),
               "restore preserves both enables");
        (void)mem.peekCpuView(0xCF00);
        expect(reads(0x8A), "a debugger peek leaves both enables alone");
        if (serialFirst) mem.memRead(0xCF00);
        else             mem.memWrite(0xCF00, 0);
        expect(bus.getActiveExpansionSlot() == 5 && reads(0xEE),
               "$CF00 releases just the SSC in either position");
        mem.memWrite(0xC100, 0);
        expect(reads(0x8A), "a slot-page write reselects the SSC");
        mem.memRead(0xCFFE);
        expect(bus.getActiveExpansionSlot() == -1 && bus.otherExpansionSlot() == -1,
               "$CFFE releases both cards");
    }
    mem.memRead(0xC500);
    mem.memRead(0xC100);
    bus.reset(false);
    expect(bus.getActiveExpansionSlot() == -1 && bus.otherExpansionSlot() == -1,
           "slot RESET clears both enables");
    bus.slotRomRead(0xC100);
    bus.slotRomRead(0xC500);
    bus.unplug(1);
    expect(bus.getActiveExpansionSlot() == 5 && reads(0xEE),
           "unplugging the first card leaves the second selected");
}

// The same photo's other pairs: one card's two bytes, in either order.
void testMeasuredRank()
{
    const auto make = [](int which) -> std::unique_ptr<SlotPeripheral> {
        if (which == 0) {
            auto c = std::make_unique<SuperSerialCard>(1);
            if (c->loadFirmware(readRom("roms/ssc_341-0065-a.bin"))) return c;
        } else if (which == 1) {
            auto c = std::make_unique<pom2::LironCard>(2);
            if (c->romLoaded()) return c;
        } else if (which == 2) {
            auto c = std::make_unique<GrapplerCard>(3);
            if (c->loadRom("roms/grappler_plus.bin")) return c;
        } else if (which == 3) {
            auto c = std::make_unique<GrapplerClassicCard>(4);
            if (c->loadRom(readRom("roms/grappler_eps-1.bin"))) return c;
        } else {
            auto c = std::make_unique<VidexVideotermCard>(5);
            if (c->loadFirmware(readRom("roms/videx_videoterm_v24_60hz.bin"))) return c;
        }
        return nullptr;
    };
    const uint8_t bytes[4][2] = { {0x20, 0x9B}, {0x20, 0xEE}, {0x18, 0xB0}, {0x8E, 0xF8} };
    for (int win = 0; win < 4; ++win)
        for (int lose = win == 0 ? 2 : win + 1; lose < 5; ++lose) {
            auto a = make(win), b = make(lose);
            if (!a || !b) { std::printf("  [SKIP] $C800 pair %d / %d requires both ROMs\n", win, lose); continue; }
            Memory mem;
            mem.slotBus().plug(win + 1, std::move(a));
            mem.slotBus().plug(lose + 1, std::move(b));
            for (const bool winFirst : {true, false}) {
                mem.memRead(0xCFFF);
                mem.memRead(static_cast<uint16_t>(0xC100 + 0x100 * (winFirst ? win : lose)));
                mem.memRead(static_cast<uint16_t>(0xC100 + 0x100 * (winFirst ? lose : win)));
                expect(mem.peekCpuView(0xC801) == bytes[win][1] && mem.memRead(0xC800) == bytes[win][0] &&
                       mem.memRead(0xC801) == bytes[win][1],
                       "$C800 pair " + std::to_string(win) + " / " + std::to_string(lose) + ": the measured card answers");
            }
        }
}

}  // namespace

int main()
{
    std::printf("== $C800 release decode, card by card ==\n");
    testSerialLironConflict();
    testMeasuredRank();

    PlainRomCard        plain;
    SuperSerialCard     ssc(2);
    GrapplerClassicCard grappler(1);
    GrapplerCard        grapplerPlus(1);
    pom2::LironCard     liron(5);
    pom2::CffaCard      cffa(7);
    VidexVideotermCard  videoterm(3);

    expectDecode(plain, "the convention",
                 [](uint16_t o) { return o == 0x7FF; }, false);
    expectDecode(ssc, "Super Serial Card",
                 [](uint16_t o) { return o >= 0x700; }, true);
    expectDecode(grappler, "Grappler (1981)",
                 [](uint16_t o) { return o >= 0x7F0; }, false);
    expectDecode(grapplerPlus, "Grappler+",
                 [](uint16_t o) { return o >= 0x7F0; }, false);
    expectDecode(liron, "Liron",
                 [](uint16_t o) { return o >= 0x7FE; }, true);
    expectDecode(cffa, "CFFA 2.0",
                 [](uint16_t o) { return o == 0x7FF || o == 0x7EF; }, false);
    expectDecode(videoterm, "Videoterm",
                 [](uint16_t o) { return o >= 0x600; }, false);
    VidexUltratermCard  ultraterm(3);
    expectDecode(ultraterm, "UltraTerm",
                 [](uint16_t o) { return o >= 0x7E0; }, false);
    ClockCard           clock(4);
    expectDecode(clock, "ThunderClock Plus",
                 [](uint16_t o) { return o >= 0x400; }, true);

    // Through the bus: the hooks are what SlotBus asks.
    std::printf("\n-- on the bus --\n");
    {
        SlotBus bus;
        bus.plug(5, std::make_unique<pom2::LironCard>(5));
        bus.plug(7, std::make_unique<pom2::CffaCard>(7));

        auto claim = [&](uint16_t page) {
            (void)bus.expansionRomRead(0xCFFF);
            (void)bus.slotRomRead(page);
        };
        claim(0xC700);
        expect(bus.getActiveExpansionSlot() == 7, "CFFA takes the window from $C7xx");
        (void)bus.expansionRomRead(0xCFEE);
        (void)bus.expansionRomRead(0xCFDF);
        (void)bus.expansionRomRead(0xCFFE);
        expect(bus.getActiveExpansionSlot() == 7,
               "CFFA keeps it at $CFEE, $CFDF and $CFFE (its routine runs to $CFFE)");
        (void)bus.expansionRomRead(0xCFEF);
        expect(bus.getActiveExpansionSlot() == -1, "CFFA lets go at $CFEF");
        claim(0xC700);
        bus.expansionRomWrite(0xCFEF, 0x00);
        expect(bus.getActiveExpansionSlot() == -1, "…on a write as well");
        claim(0xC700);
        bus.reset(false);
        expect(bus.getActiveExpansionSlot() == 7, "CFFA keeps the window across RESET");

        claim(0xC500);
        expect(bus.getActiveExpansionSlot() == 5, "the Liron takes the window from $C5xx");
        (void)bus.expansionRomRead(0xCFFD);
        (void)bus.expansionRomRead(0xCFEF);
        expect(bus.getActiveExpansionSlot() == 5,
               "the Liron keeps it at $CFFD — and at the CFFA's $CFEF");
        (void)bus.expansionRomRead(0xCFFE);
        expect(bus.getActiveExpansionSlot() == -1, "the Liron lets go at $CFFE");
        claim(0xC500);
        bus.reset(false);
        expect(bus.getActiveExpansionSlot() == -1, "RESET clears the Liron's latch");
        bus.reset(true);
    }

    // What the releasing access itself reads ([A by report] one ][+,
    // SlotPeripheral::releasingRead), and the ThunderClock on the bus.
    std::printf("\n-- the releasing read --\n");
    {
        SlotBus bus;
        const uint8_t floating = 0x5C;
        bus.setFloatingBusSource([] { return uint8_t{0x5C}; });
        auto serial = std::make_unique<SuperSerialCard>(1);
        std::vector<uint8_t> fw(2048, 0x33);
        (void)serial->loadFirmware(fw);
        auto gplus = std::make_unique<GrapplerCard>(2);
        (void)gplus->loadRom("roms/grappler_plus.bin");
        auto classic = std::make_unique<GrapplerClassicCard>(3);
        (void)classic->loadRom(fw);
        auto thunder = std::make_unique<ClockCard>(4);
        const bool havePlus = gplus->takesC800(), haveClassic = classic->takesC800(),
                   haveClock = thunder->takesC800();
        bus.plug(1, std::move(serial));
        bus.plug(2, std::move(gplus));
        bus.plug(3, std::move(classic));
        bus.plug(4, std::move(thunder));
        bus.plug(5, std::make_unique<pom2::LironCard>(5));
        bus.plug(6, std::make_unique<PlainRomCard>());
        auto releasing = [&](int slot, uint16_t at) {
            (void)bus.expansionRomRead(0xCFFF);
            (void)bus.slotRomRead(static_cast<uint16_t>(0xC000 + slot * 0x100));
            const bool held = bus.getActiveExpansionSlot() == slot;
            const uint8_t v = bus.expansionRomRead(at);
            return held && bus.getActiveExpansionSlot() == -1 ? int(v) : -1;
        };
        expect(releasing(1, 0xCF00) == 0xFF, "Super Serial Card: $CF00 reads $FF, not its ROM");
        if (havePlus) expect(releasing(2, 0xCFF0) == 0xFF, "Grappler+: $CFF0 reads $FF, not its ROM");
        else std::printf("  [SKIP] no Grappler+ dump\n");
        if (haveClassic) expect(releasing(3, 0xCFF0) == floating, "Grappler: $CFF0 floats");
        else std::printf("  [SKIP] no Grappler dump\n");
        expect(releasing(5, 0xCFFE) == floating, "Liron: $CFFE floats");
        expect(releasing(6, 0xCFFF) == 0x22, "a card nobody measured keeps its own byte");
        if (haveClock) {
            expect(releasing(4, 0xCC00) == floating, "ThunderClock: $CC00 floats and releases");
            (void)bus.slotRomRead(0xC400);
            (void)bus.expansionRomRead(0xCBFF);
            expect(bus.getActiveExpansionSlot() == 4, "ThunderClock keeps the window at $CBFF");
            bus.reset(false);
            expect(bus.getActiveExpansionSlot() == -1, "RESET clears the ThunderClock's latch");
        } else std::printf("  [SKIP] no ThunderClock dump\n");
    }

    // The firmware never uses a byte its own decode takes away. Present only
    // where the dumps are (tools/fetch_test_media.py).
    std::printf("\n-- the ROMs agree --\n");
    {
        const auto gp = readRom("roms/grappler_plus.bin");
        if (gp.size() == 4096) {
            bool filler = true;
            for (size_t bank = 0; bank < 2; ++bank)
                for (size_t i = 0; i < 16; ++i) {
                    static const uint8_t pat[4] = {0x00, 0xFF, 0xFF, 0x00};
                    if (gp[bank * 0x800 + 0x7F0 + i] != pat[i & 3]) filler = false;
                }
            expect(filler, "Grappler+: $CFF0-$CFFF is filler in both banks");
        } else std::printf("  [SKIP] roms/grappler_plus.bin not present\n");

        const auto g1 = readRom("roms/grappler_eps-1.bin");
        if (g1.size() == 2048) {
            // "(C) SEC 08/16/81", high bit set: text, not code.
            const std::string want = "(C) SEC 08/16/81";
            bool text = true;
            for (size_t i = 0; i < 16; ++i)
                if (g1[0x7F0 + i] != (static_cast<uint8_t>(want[i]) | 0x80)) text = false;
            expect(text, "Grappler: $CFF0-$CFFF is the copyright string");
        } else std::printf("  [SKIP] roms/grappler_eps-1.bin not present\n");

        const auto lr = readRom("roms/liron.rom");
        if (lr.size() == 4096)
            expect(lr[0x800 + 0x7FE] == 0xFF && lr[0x800 + 0x7FF] == 0xFF &&
                   lr[0x800 + 0x7FD] != 0xFF,
                   "Liron: $CFFE and $CFFF are unused, $CFFD is not");
        else std::printf("  [SKIP] roms/liron.rom not present\n");

        for (const char* path : {"roms/cffa20ee02.bin", "roms/cffa20eec02.bin"}) {
            const auto cf = readRom(path);
            if (cf.size() == 4096)
                expect(cf[0x800 + 0x7EF] == 0xFF && cf[0x800 + 0x7F0] != 0xFF &&
                       cf[0x800 + 0x7FE] == 0x60,
                       std::string(path) + ": $CFEF is a hole, code runs "
                       "$CFF0-$CFFE and ends on RTS");
            else std::printf("  [SKIP] %s not present\n", path);
        }
    }

    if (failures) { std::printf("\nc800_release: %d failure(s)\n", failures); return 1; }
    std::printf("\nOK c800_release\n");
    return 0;
}
