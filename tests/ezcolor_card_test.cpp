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

// ezcolor_card — the E-Z Color Graphics Interface (EzColorCard.h) in slot 3
// of a ][+, driven through the real bus (Memory::memRead / memWrite at
// $C0B0 / $C0B1 and their mirrors — BYTE Fig. 4 decodes A0 only):
//
//  1. registers and VRAM through the two ports, the read-ahead, every
//     even / odd $C0BX a mirror of them (MAME reads $FF there; the schematic
//     says otherwise)
//  2. a Graphics I screen: one pattern, one colour, the R7 border — rendered
//     by the VDP's raster into the card's 288 × 216 picture
//  3. the frame interrupt: /NMI (JP2's default) or slot IRQ with R1 IE,
//     dropped by the status read
//  4. bus reset, snapshot round trip, never the Apple's screen by itself
//  5. the access window (silicon-strict, the card's default): a burst with
//     no time between the bytes loses them and counts them; spaced, it lands;
//     the gap each mode needs
//  6. an NMOS indexed store's phantom read, through the real CPU
//  7. jumper JP2: /INT on IRQ, NMI (edge, wire-OR, snapshot) or nothing
//  8. the access window judged at the access's own cycle, not the
//     instruction's first (TMS9918 in-flight argument)
//
// 1-4 drive the ports with no CPU time between accesses, so they switch the
// window off; 5 puts it back.

#include "EzColorCard.h"
#include "CardVideoSource.h"
#include "M6502.h"
#include "Memory.h"

#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <vector>

namespace {

int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    ++g_fail; } } while (0)

constexpr uint16_t kData = 0xC0B0, kCtrl = 0xC0B1;   // slot 3

void reg(Memory& m, int r, uint8_t v) { m.memWrite(kCtrl, v); m.memWrite(kCtrl, uint8_t(0x80 | r)); }
void writeAddr(Memory& m, uint16_t a) { m.memWrite(kCtrl, uint8_t(a)); m.memWrite(kCtrl, uint8_t(0x40 | (a >> 8))); }
void readAddr(Memory& m, uint16_t a)  { m.memWrite(kCtrl, uint8_t(a)); m.memWrite(kCtrl, uint8_t(a >> 8)); }

} // namespace

// The VDP alone (no bus, no access window): set a register / fill VRAM.
void vreg(TMS9918& v, int r, uint8_t val) { v.writeControl(val); v.writeControl(uint8_t(0x80 | r)); }
void vpoke(TMS9918& v, uint16_t a, uint8_t val)
{
    v.writeControl(uint8_t(a & 0xFF));
    v.writeControl(uint8_t(0x40 | ((a >> 8) & 0x3F)));
    v.writeData(val);
}
// Both renderers: the snapshot one and the live raster (one whole frame).
uint32_t snapPixel(TMS9918& v, int x, int y)
{
    static TMS9918::Snapshot snap;
    static std::vector<uint32_t> buf(std::size_t(TMS9918::kScreenWidth) * TMS9918::kScreenHeight);
    v.copySnapshot(snap);
    TMS9918::renderToBuffer(buf.data(), snap);
    return buf[std::size_t(y) * TMS9918::kScreenWidth + x];
}
uint32_t livePixel(TMS9918& v, int x, int y)
{
    v.advanceCycles(60000);                       // past a whole frame
    std::vector<uint32_t> buf(std::size_t(TMS9918::kScreenWidth) * TMS9918::kScreenHeight);
    v.copyActiveFramebuffer(buf.data());
    return buf[std::size_t(y) * TMS9918::kScreenWidth + x];
}

// 6. Two table-addressing rules the bus tests above do not reach (bug hunt
//    2026-11-28; sources at TMS9918::gfxIIPatternMask / hybridLineR4).
void testTableMasks()
{
    const uint32_t white = TMS9918::kPalette[15], blue = TMS9918::kPalette[4];
    {
        // Graphics II, R3 = $80 (colour at $2000, its five mask bits 0):
        // on a TMS9918A those bits mask the PATTERN table too, so char $10
        // on line 0 reads its pattern at $0000, not $0080.
        TMS9918 v;
        vreg(v, 0, 0x02); vreg(v, 1, 0xC0); vreg(v, 2, 0x0E);
        vreg(v, 3, 0x80); vreg(v, 4, 0x03); vreg(v, 7, 0x01);
        vpoke(v, 0x3800, 0x10);                   // name (0,0) = char $10
        vpoke(v, 0x0000, 0xFF);                   // the masked pattern: lit
        vpoke(v, 0x0080, 0x00);                   // the unmasked one: dark
        vpoke(v, 0x2000, 0xF4);                   // colour: white on dark blue
        CHECK(snapPixel(v, 0, 0) == white && "Graphics II: R3 masks the pattern table (snapshot)");
        CHECK(livePixel(v, 0, 0) == white && "Graphics II: R3 masks the pattern table (raster)");
        v.setChipType(TMS9918::ChipType::TMS9118);   // the 91xx have no such leak
        CHECK(snapPixel(v, 0, 0) == blue && "TMS9118: R4 alone");
    }
    {
        // M1 + M3 (text) keeps Graphics II's per-third pattern table: with
        // R4 = $03, line 0 reads its patterns at $0000 and line 64 at $0800.
        TMS9918 v;
        vreg(v, 0, 0x02); vreg(v, 1, 0xD0); vreg(v, 2, 0x0E);
        vreg(v, 4, 0x03); vreg(v, 7, 0xF4);
        for (uint16_t a = 0x3800; a < 0x3800 + 960; ++a) vpoke(v, a, 0x00);
        for (uint16_t a = 0x0000; a < 0x2000; ++a) vpoke(v, a, 0x00);
        vpoke(v, 0x0000, 0xFC);                   // third 0, char 0, row 0
        vpoke(v, 0x0800, 0xFC);                   // third 1, char 0, row 0
        CHECK(snapPixel(v, 6, 0) == white && "text + M3: line 0 reads the first third's table");
        CHECK(snapPixel(v, 6, 64) == white && "…line 64 the second's");
        CHECK(livePixel(v, 6, 0) == white && livePixel(v, 6, 64) == white && "the raster agrees");
        vpoke(v, 0x0800, 0x00);
        CHECK(snapPixel(v, 6, 64) == blue);
    }
}

// 8. The access window at the access's own cycle (bug hunt 2026-12-17).
//    The VDP advances at instruction boundaries; an access `k` cycles into
//    an instruction passes `k` (EzColorCard::inFlight). Two data writes
//    `gap` cycles apart must fare the same whether placed by hand at their
//    cycles (no CPU, k = 0) or the second arriving k cycles into an
//    instruction that started at gap - k. Before, the second was judged at
//    the instruction's first cycle.
void testAccessAtItsCycle()
{
    struct Out { uint64_t drops; uint8_t b0, b1; };
    // One prepared chip, copied for every run. Its first 60 drops (the
    // stderr trace's cap) are spent here, far from $0400, so the thousands
    // of runs below print nothing.
    TMS9918 tmpl;
    tmpl.setSiliconStrictMode(true);
    vreg(tmpl, 0, 0x00); vreg(tmpl, 1, 0xC0);           // Graphics I, display on
    tmpl.advanceCycles(65 * 10);                         // an active line
    tmpl.writeControl(0x00); tmpl.writeControl(0x7F);   // write address $3F00
    for (int i = 0; i < 61; ++i) tmpl.writeData(0x00);  // back to back: 60 drops
    tmpl.advanceCycles(65 * 10 - 40);
    auto run = [&tmpl](int phase, int startOfSecond, int k) {
        TMS9918 v = tmpl;
        v.advanceCycles(phase);
        v.writeControl(0x00); v.writeControl(0x44);       // write address $0400
        v.advanceCycles(40);
        const uint64_t before = v.droppedWriteCount();
        v.writeData(0x11);
        v.advanceCycles(startOfSecond);
        v.writeData(0x22, k);
        v.advanceCycles(k + 1 + 40);                      // the rest of that instruction, then idle
        return Out{ v.droppedWriteCount() - before, v.vramData()[0x0400], v.vramData()[0x0401] };
    };
    auto same = [](const Out& a, const Out& b) { return a.drops == b.drops && a.b0 == b.b0 && a.b1 == b.b1; };
    int mismatches = 0, oldWouldDiffer = 0;
    for (int phase = 0; phase < 65; ++phase)
        for (int gap = 2; gap <= 12; ++gap)
            for (int k = 1; k <= 5 && k < gap; ++k) {
                const Out byHand  = run(phase, gap, 0);       // at its cycle, no CPU
                const Out inFlite = run(phase, gap - k, k);   // k cycles into an instruction
                const Out atStart = run(phase, gap - k, 0);   // the old reading
                if (!same(byHand, inFlite)) ++mismatches;
                if (!same(byHand, atStart)) ++oldWouldDiffer;
            }
    CHECK(mismatches == 0 && "an in-flight access is judged at its own cycle");
    CHECK(oldWouldDiffer > 0 && "the instruction's first cycle gives other drops (the test discriminates)");
}

// The lines scanned before a store see the registers of before it. Two sprites meet
// on one line only; a STA that blanks the display starts around that line's end,
// and C is set exactly when the store itself comes after it. The last cycle of
// line 191 is still that line, for a status read too.
void testScanBeforeAStore()
{
    auto prepare = [](TMS9918& v, int line) {
        v.setSiliconStrictMode(true);
        v.reset();
        const uint8_t r[8] = { 0, 0xC0, 0, 0x80, 1, 8, 3, 4 };
        for (int i = 0; i < 8; ++i) v.editorSetRegister(i, r[i]);
        for (int i = 0; i < 16384; ++i) v.editorPokeVram(i, 0);
        v.editorPokeVram(0x1800, 0xFF);
        for (int s = 0; s < 2; ++s) {
            v.editorPokeVram(0x400 + 4 * s, uint8_t(line - 1));
            v.editorPokeVram(0x401 + 4 * s, 50);
            v.editorPokeVram(0x403 + 4 * s, 15);
        }
        v.editorPokeVram(0x408, 0xD0);
        v.advanceCycles(TMS9918::kCyclesPerFrame);
        v.readControl();
    };
    constexpr int kEnd = (TMS9918::kCyclesPerFrame * 101 + 261) / 262;   // of line 100
    int lost = 0, kept = 0;
    for (int start = kEnd - 8; start <= kEnd + 4; ++start) {
        Memory mem;
        M6502 cpu{ &mem };
        mem.setCpu(&cpu);
        auto owned = std::make_unique<EzColorCard>();
        EzColorCard* card = owned.get();
        mem.slotBus().plug(3, std::move(owned));
        card->setCpu(&cpu);
        const uint8_t prog[] = { 0xA9, 0x81, 0x8D, 0xB1, 0xC0 };
        for (uint16_t i = 0; i < sizeof prog; ++i) mem.memWrite(uint16_t(0x300 + i), prog[i]);
        cpu.setProgramCounter(0x300);
        cpu.run(1);
        prepare(card->vdp(), 100);
        card->vdp().advanceCycles(start);
        card->vdp().writeControl(0x80);
        cpu.run(1);                                        // STA $C0B1: R1 = $80
        const bool c = (card->vdp().readControl() & 0x20) != 0;
        if (start + 3 > kEnd) { kept += c; lost += !c; }
        if (start + 3 < kEnd - 1) CHECK(!c && "blanked before the line's end");
    }
    CHECK(lost == 0 && kept > 0 && "a line that ends inside the store keeps its collision");
    for (const int late : { 0, 1 }) {
        TMS9918 v;
        prepare(v, 191);
        v.advanceCycles(TMS9918::kActiveDisplayCycles + late);
        v.syncSpriteScanToBeam(3);
        CHECK((v.readControl() & 0x20) != 0 && "line 191's collision, read as it ends");
    }
}

// 9. Streams faster than the window, against araubi's runs on real chips in
//    Graphics II with the display on ([A] second-hand; dates and links at
//    TMS9918::owedIncrements). Wrong bytes in 1024: writes 108 / 97 at 24
//    T-states, 89 / 78 at 25 (TMS9928A); reads 26-32 at 25 T (TMS9918A), every
//    failure leaving the stream in step; nearly all wrong at 18 T. One cycle
//    is 3.5 T, so 7 cycles = 24.5 T and 8 = 28 T. The CPU's phase against the
//    slots was not measured: bounds over nine phases, not one count.
void testTooFastStreams()
{
    struct Out { int wrong; int shift; };
    auto run = [](int gap, bool write, int phase) {
        auto set = [](TMS9918& v, int r, uint8_t x) { vreg(v, r, x); v.advanceCycles(20); };
        auto at0 = [](TMS9918& v, bool w) { v.writeControl(0x00); v.writeControl(w ? 0x40 : 0x00); v.advanceCycles(20); };
        TMS9918 v;
        v.setSiliconStrictMode(true);
        set(v, 1, 0x80); set(v, 0, 0x02);                 // Graphics II, display off
        at0(v, true);
        for (int i = 0; i < 1100; ++i) { v.writeData(write ? 0xEE : uint8_t(i)); v.advanceCycles(20); }
        set(v, 1, 0xC0);                                  // display on
        v.advanceCycles(TMS9918::kCyclesPerFrame - TMS9918::kFrameFlagCycles - v.cyclesSinceFrameFlag()
                        + 2500 + phase);                  // about line 38
        at0(v, write);
        std::vector<uint8_t> got;
        for (int i = 0; i < 1024; ++i) {
            if (write) v.writeData(uint8_t(i)); else got.push_back(v.readData());
            v.advanceCycles(gap);
        }
        v.advanceCycles(100);
        int wrong = 0;
        for (int i = 0; i < 1024; ++i) wrong += (write ? v.vramData()[i] : got[std::size_t(i)]) != uint8_t(i);
        return Out{ wrong, v.vramAddress() - 1024 - (write ? 0 : 1) };
    };
    for (int phase = 0; phase < 65; phase += 8) {
        const Out w7 = run(7, true, phase), r7 = run(7, false, phase);
        CHECK(w7.shift == 0 && w7.wrong >= 50 && w7.wrong <= 130 && "writes at 24.5 T: some lost, the rest in place");
        CHECK(r7.shift == 0 && r7.wrong >= 15 && r7.wrong <= 60 && "reads at 24.5 T: the same");
        const Out r5 = run(5, false, phase);
        CHECK(r5.shift < 0 && r5.wrong > 900 && "reads at 17.5 T: out of step");
        const Out w8 = run(8, true, phase), r8 = run(8, false, phase);
        CHECK(w8.wrong == 0 && w8.shift == 0 && r8.wrong == 0 && r8.shift == 0 && "28 T: every byte");
    }

    // VBlank's last line fetches line 0's sprites: the display's window, except
    // in Text (TMS9918::kSpritePickCycles). 4 cycles is the closest two STA
    // $C0n0 can come; the free window itself needs up to 3 (28 ticks, then a
    // slot every 16 at most, 21 ticks a cycle), so 2 may lose a byte anywhere.
    using Zone = TMS9918::TransmissionZone;
    auto zone = [](uint8_t r1, int line) {
        TMS9918 v;
        vreg(v, 1, r1);
        v.advanceCycles(line * TMS9918::kCyclesPerFrame / TMS9918::kTotalScanlines + 2);
        return v.transmissionZone();
    };
    auto burst = [](uint8_t r1, int line) {
        TMS9918 v;
        v.setSiliconStrictMode(true);
        vreg(v, 1, r1);
        v.advanceCycles(line * TMS9918::kCyclesPerFrame / TMS9918::kTotalScanlines + 2);
        for (int i = 0; i < 14; ++i) { v.writeData(uint8_t(i)); v.advanceCycles(4); }
        return v.droppedWriteCount();
    };
    CHECK(burst(0xC0, 260) == 0 && "4 cycles apart on line 260: free");
    CHECK(burst(0xC0, 261) > 0 && "on line 261: the display's window");
    CHECK(burst(0xD0, 261) == 0 && burst(0x80, 261) == 0 && "but not in Text, nor blanked");
    CHECK(zone(0xD0, 261) == Zone::VBlank && zone(0x80, 261) == Zone::Blanked && zone(0xD0, 1) == Zone::ActiveText);
    CHECK(zone(0xC0, 260) == Zone::VBlank && zone(0xC0, 261) == Zone::ActiveGfx12 && zone(0xC8, 261) == Zone::ActiveMulti);

    // A session or a rewind between the overtaking write and its slot.
    EzColorCard c;
    TMS9918& v = c.vdp();
    vreg(v, 1, 0xC0); c.advanceCycles(650);
    v.writeControl(0x00); v.writeControl(0x44); c.advanceCycles(40);
    v.writeData(0x11);
    std::vector<uint8_t> one, two, w1, w2, again;
    c.appendSnapshotState(one); c.appendReplayWitness(w1);
    v.writeData(0x22);
    c.appendSnapshotState(two); c.appendReplayWitness(w2);
    const std::size_t pendingByte = 4 + TMS9918::kStateBytes - 3;
    CHECK(one[pendingByte] == 0x05 && "no overtaken access: the 1.3.3 form");
    CHECK(two[pendingByte] == (0x05 | 1 << 3) && w1 != w2);
    EzColorCard r;
    r.loadSnapshotState(two.data(), two.size());
    r.appendSnapshotState(again);
    CHECK(again == two && "canonical");
    r.advanceCycles(40); c.advanceCycles(40);
    CHECK(r.vdp().vramAddress() == 0x0402 && v.vramAddress() == 0x0402 && r.vdp().vramData()[0x0400] == 0x22);
    r.loadSnapshotState(two.data(), two.size());
    r.onReset();                                          // /RESET forgets it
    r.vdp().writeData(0x33); r.advanceCycles(40);
    CHECK(r.vdp().vramAddress() == 0x0001);
}

// [B] TI TMS9918A Data Manual (Nov 1982), §§2.1.2–7, 2.3 and Fig. 2-21.
void testTiPorts()
{
    for (bool strict : {false, true}) {
        TMS9918 v;
        v.setSiliconStrictMode(strict);
        v.setIrqStrapped(true);
        vreg(v, 1, 0x80);
        // A status read between control bytes starts a fresh pair.
        v.writeControl(0x55);
        (void)v.readControl();
        vreg(v, 7, 0x4F);
        CHECK(v.regsData()[7] == 0x4F);
        // Spaced transfers, across the carry into the high six address bits.
        v.writeControl(0xFE); v.writeControl(0x52);
        for (auto value : {0xCA, 0xFE, 0x31}) {
            v.writeData(uint8_t(value));
            v.advanceCycles(64);
        }
        CHECK(v.vramAddress() == 0x1301 && v.vramData()[0x1300] == 0x31);
        v.writeControl(0xFE); v.writeControl(0x12);
        for (auto value : {0xCA, 0xFE, 0x31}) {
            v.advanceCycles(64);
            CHECK(v.readData() == value); // no dummy byte
        }
        v.advanceCycles(64);
        CHECK(v.vramAddress() == 0x1302); // one byte ahead
        v.advanceCycles(TMS9918::kCyclesPerFrame);
        CHECK((v.statusRegister() & 0x80) && !v.irqAsserted());
        vreg(v, 1, 0xA0);
        CHECK(v.irqAsserted());
        vreg(v, 1, 0x80);
        CHECK(!v.irqAsserted() && (v.statusRegister() & 0x80));
        vreg(v, 1, 0xA0);
        CHECK((v.readControl() & 0x80) && !v.irqAsserted());
        CHECK(!(v.readControl() & 0x80));
        vreg(v, 0, 2);
        v.resetPin();
        CHECK(v.regsData()[0] == 0 && v.regsData()[1] == 0);
        CHECK(!(v.statusRegister() & 0xE0) && !v.irqAsserted());
    }
}

void testTiSpriteFields()
{
    // Pattern base $1800, attribute base $1B00. Put one bit in each
    // quadrant, including the last bit of the last byte ($1F).
    for (int scale : {1, 2}) {
        TMS9918 v;
        v.setSiliconStrictMode(false);
        vreg(v, 1, 0x80);
        vreg(v, 5, 0x36); vreg(v, 6, 3); vreg(v, 7, 1);
        // Keep the Graphics I background black even with noisy power-up VRAM.
        for (int i = 0; i < 0x4000; ++i) v.editorPokeVram(uint16_t(i), 0);
        v.editorPokeVram(0x1800, 0x80); // A (0,0)
        v.editorPokeVram(0x1809, 0x40); // B (1,9)
        v.editorPokeVram(0x1812, 0x20); // C (10,2)
        v.editorPokeVram(0x181F, 0x01); // D (15,15)
        v.editorPokeVram(0x183F, 0x01); // second sprite, D only
        auto sprite = [&](int i, int x, int name, int tag) {
            const uint16_t a = uint16_t(0x1B00 + 4 * i);
            v.editorPokeVram(a, 39);
            v.editorPokeVram(a + 1, uint8_t(x));
            v.editorPokeVram(a + 2, uint8_t(name));
            v.editorPokeVram(a + 3, uint8_t(tag));
        };
        sprite(0, 72, 0, 0x8F); // EC shifts X to 40
        sprite(1, 40, 4, 0);    // transparent, still contributes to C
        v.editorPokeVram(0x1B04, 0xD0);
        v.editorPokeVram(0x1B08, 0xD0);
        vreg(v, 1, uint8_t(0xC2 | (scale - 1)));
        v.advanceCycles(TMS9918::kCyclesPerFrame);
        CHECK(!(v.readControl() & 0x20)); // terminator excludes sprite 1
        v.editorPokeVram(0x1B04, 39);
        v.advanceCycles(TMS9918::kCyclesPerFrame);
        CHECK(v.readControl() & 0x20);
        CHECK(!(v.readControl() & 0x20));
        TMS9918::Snapshot snapshot;
        v.copySnapshot(snapshot);
        std::vector<uint32_t> still(256 * 192), live(256 * 192);
        TMS9918::renderToBuffer(still.data(), snapshot);
        v.copyActiveFramebuffer(live.data());
        for (int y = 0; y < 16 * scale; ++y)
        for (int x = 0; x < 16 * scale; ++x) {
            const int col = x / scale, row = y / scale;
            const bool dot = (col == 0 && row == 0) || (col == 1 && row == 9) ||
                             (col == 10 && row == 2) || (col == 15 && row == 15);
            const int offset = (40 + y) * 256 + 40 + x;
            CHECK((still[offset] == TMS9918::kPalette[15]) == dot);
            CHECK((live[offset] == TMS9918::kPalette[15]) == dot);
        }
        v.editorPokeVram(0x181F, 0);
        v.advanceCycles(TMS9918::kCyclesPerFrame);
        CHECK(!(v.readControl() & 0x20)); // no other overlap
    }
}

void testTiFifthSprite()
{
    TMS9918 v;
    v.setSiliconStrictMode(false);
    v.setIrqStrapped(true);
    vreg(v, 1, 0x80);
    vreg(v, 5, 0x36); vreg(v, 6, 3);
    for (int i = 0; i < 6; ++i) {
        const uint16_t a = uint16_t(0x1B00 + 4 * i);
        v.editorPokeVram(a, i == 1 ? 120 : 39);
        v.editorPokeVram(a + 1, uint8_t(24 * i));
        v.editorPokeVram(a + 2, 0);
        v.editorPokeVram(a + 3, 15);
    }
    v.editorPokeVram(0x1B18, 0xD0);
    vreg(v, 1, 0xE0);
    v.advanceCycles(TMS9918::kActiveDisplayCycles / 2);
    CHECK(v.statusRegister() == 0x45); // indices 0, 2, 3, 4, 5
    CHECK(!v.irqAsserted()); // 5S alone cannot drive /INT
    CHECK(v.readControl() == 0x45);
    v.advanceCycles(TMS9918::kCyclesPerFrame);
    CHECK(v.irqAsserted());
    CHECK((v.readControl() & 0xC0) == 0x80); // pending F inhibited 5S
    v.advanceCycles(TMS9918::kCyclesPerFrame / 2);
    (void)v.readControl();
    // The next advance crosses the frame boundary and reaches line 40.
    // Compare with a split exactly at the boundary, before any port sync.
    const int toWrap = TMS9918::kCyclesPerFrame - TMS9918::kFrameFlagCycles
                       - v.cyclesSinceFrameFlag();
    const int duration = TMS9918::kActiveDisplayCycles / 2;
    CHECK(toWrap > 0 && toWrap < duration);
    auto split = std::make_unique<TMS9918>(v);
    split->advanceCycles(toWrap);
    split->advanceCycles(duration - toWrap);
    v.advanceCycles(duration);
    CHECK(split->statusRegister() == 0x45);
    CHECK(v.readControl() == split->readControl());
    // Oversized advances must still process a complete frame in between.
    constexpr int frames = 7;
    const int partial = TMS9918::kCyclesPerFrame / 4;
    for (int i = 0; i < frames; ++i) split->advanceCycles(TMS9918::kCyclesPerFrame);
    split->advanceCycles(partial);
    v.advanceCycles(frames * TMS9918::kCyclesPerFrame + partial);
    CHECK(v.statusRegister() == split->statusRegister());
    CHECK(v.cyclesSinceFrameFlag() == split->cyclesSinceFrameFlag());
    CHECK(v.irqAsserted() && split->irqAsserted());
}

// Optional real-card comparison, assembled from ezcolor-probe.s.
// Run exactly the same bytes via the 6502 and slot bus in both timings.
int checkCardProbe(const char* path)
{
    std::ifstream input(path, std::ios::binary);
    char program[1024];
    input.read(program, sizeof program);
    const auto n = input.gcount();
    if (n <= 0 || !input.eof()) return 2;
    for (bool strict : {false, true}) {
        Memory mem;
        M6502 cpu{&mem};
        mem.setCpu(&cpu);
        cpu.setCpuMode(M6502::CpuMode::NMOS);
        auto card = std::make_unique<EzColorCard>();
        card->vdp().setSiliconStrictMode(strict);
        mem.slotBus().plug(3, std::move(card));
        for (int i = 0; i < n; ++i) mem.memWrite(uint16_t(0x2000 + i), uint8_t(program[i]));
        mem.memWrite(0x0800, 0x20); // JSR $2000
        mem.memWrite(0x0801, 0);
        mem.memWrite(0x0802, 0x20);
        cpu.setProgramCounter(0x0800);
        for (int i = 0; i < 200000 && cpu.getProgramCounter() != 0x0803; ++i) cpu.run(1);
        CHECK(cpu.getProgramCounter() == 0x0803);
        constexpr uint8_t expected[] = {0, 0x20, 0, 0, 0, 0xA5, 0xA5, 0xA5, 0xA5, 0, 0, 0, 0x5A};
        std::printf("%s $0300:", strict ? "strict" : "tolerant");
        for (unsigned i = 0; i < sizeof expected; ++i) {
            const uint8_t actual = mem.memRead(uint16_t(0x0300 + i));
            std::printf(" %02X", unsigned(actual));
            CHECK(actual == expected[i]);
        }
        std::puts("");
    }
    return g_fail ? 1 : 0;
}

int main(int argc, char** argv)
{
    if (argc == 2) return checkCardProbe(argv[1]);
    testTiPorts();
    testTiSpriteFields();
    testTiFifthSprite();
    testTableMasks();
    testAccessAtItsCycle();
    testScanBeforeAStore();
    testTooFastStreams();
    Memory mem;
    auto owned = std::make_unique<EzColorCard>();
    EzColorCard* card = owned.get();
    mem.slotBus().plug(3, std::move(owned));
    CHECK(card->vdp().isSiliconStrictMode() && "the card enforces the window");
    card->vdp().setSiliconStrictMode(false);
    auto frames = [&](int n) {
        for (int i = 0; i < n * TMS9918::kCyclesPerFrame / 64 + 1; ++i) card->advanceCycles(64);
    };

    // 1. Ports.
    reg(mem, 1, 0x80);                                  // 16 KB, display off
    writeAddr(mem, 0x1234);
    for (uint8_t b : { 0x11, 0x22, 0x33 }) mem.memWrite(kData, b);
    CHECK(card->vdp().vramData()[0x1234] == 0x11 && card->vdp().vramData()[0x1236] == 0x33);
    readAddr(mem, 0x1234);
    CHECK(mem.memRead(kData) == 0x11 && mem.memRead(kData) == 0x22 && "read-ahead buffer");
    // A0 is the only address line on the card ([B] BYTE Aug. 1982 Fig. 4):
    // $C0B3 / $C0BD are the register port, $C0BE / $C0B2 the data port.
    mem.memWrite(0xC0B3, 0x00); mem.memWrite(0xC0BD, 0x40 | 0x15);   // write address $1500
    mem.memWrite(0xC0BE, 0x5A); mem.memWrite(0xC0B2, 0xA5);
    CHECK(card->vdp().vramData()[0x1500] == 0x5A && card->vdp().vramData()[0x1501] == 0xA5
          && "every even $C0BX is the data port, every odd one the register port");
    mem.memWrite(0xC0B7, 0x00); mem.memWrite(0xC0B9, 0x15);           // read address $1500
    CHECK(mem.memRead(0xC0BC) == 0x5A && mem.memRead(0xC0B4) == 0xA5 && "mirrored reads");
    CHECK((mem.memRead(0xC0BF) & 0x1F) == (mem.memRead(kCtrl) & 0x1F) && "odd = status");

    // 2. Graphics I: name table $0000, colours $2000, patterns $0800.
    reg(mem, 0, 0x00);
    reg(mem, 2, 0x00);
    reg(mem, 3, 0x80);                                  // colour table $2000
    reg(mem, 4, 0x01);                                  // patterns $0800
    reg(mem, 7, 0x04);                                  // border: dark blue
    writeAddr(mem, 0x0000);
    for (int i = 0; i < 768; ++i) mem.memWrite(kData, 0);   // every cell = pattern 0
    writeAddr(mem, 0x0800);
    for (int i = 0; i < 8; ++i) mem.memWrite(kData, 0xF0);  // left half lit
    writeAddr(mem, 0x2000);
    mem.memWrite(kData, 0x6A);                          // fg dark red, bg dark yellow ($A)
    reg(mem, 1, 0xC0);                                  // display on, no IRQ
    frames(2);
    std::vector<uint32_t> pic(std::size_t(card->pictureWidth()) * card->pictureHeight());
    card->paintPicture(pic.data(), 0, 0, 0, 0);
    auto px = [&](int x, int y) { return pic[std::size_t(y) * TMS9918::kFullWidth + x]; };
    const int ox = TMS9918::kBorderLeft, oy = TMS9918::kBorderTop;
    CHECK(card->pictureWidth() == 288 && card->pictureHeight() == 216);
    CHECK(px(ox + 0, oy + 0) == (TMS9918::kPalette[6] | 0xFF000000u) && "lit dot: fg");
    CHECK(px(ox + 4, oy + 0) == (TMS9918::kPalette[10] | 0xFF000000u) && "unlit dot: bg");
    CHECK(px(ox + 8, oy + 100) == (TMS9918::kPalette[6] | 0xFF000000u) && "every cell");
    CHECK(px(2, 2) == (TMS9918::kPalette[4] | 0xFF000000u) && "R7 border");

    // 3. Frame interrupt — on /NMI, JP2's default (§ 7 covers the edges),
    // then on /IRQ.
    CHECK(!card->slotIrqAsserted() && !card->slotNmiAsserted());
    reg(mem, 1, 0xE0);                                  // + IE
    frames(1);
    CHECK(card->slotNmiAsserted() && !card->slotIrqAsserted() && "frame flag + IE = /NMI");
    uint8_t st = mem.memRead(kCtrl);
    CHECK((st & 0x80) && "F set in the status");
    CHECK(!card->slotNmiAsserted() && "status read drops /INT");
    card->setInterruptWiring(EzColorCard::InterruptWiring::Irq);
    frames(1);
    CHECK(card->slotIrqAsserted() && !card->slotNmiAsserted() && "JP2 on IRQ: slot IRQ");
    st = mem.memRead(kCtrl);
    CHECK((st & 0x80) && !card->slotIrqAsserted() && "status read drops /INT");

    // 4. Snapshot, reset, the monitor.
    std::vector<uint8_t> blob;
    card->appendSnapshotState(blob);
    EzColorCard copy;
    copy.loadSnapshotState(blob.data(), blob.size());
    std::vector<uint8_t> again;
    copy.appendSnapshotState(again);
    CHECK(blob == again);
    std::vector<uint32_t> pic2(pic.size());
    copy.paintPicture(pic2.data(), 0, 0, 0, 0);
    CHECK(pic2[std::size_t(oy) * TMS9918::kFullWidth + ox] == pic[std::size_t(oy) * TMS9918::kFullWidth + ox]
          && "restored picture rebuilt from VRAM");
    CHECK(!card->ownsScreen(true, true) && !card->ownsScreen(false, false));
    reg(mem, 2, 0x06);                  // a name table and a backdrop of the program's own
    reg(mem, 7, 0x14);
    mem.slotBus().reset();
    CHECK(card->vdp().regsData()[1] == 0 && "bus reset resets the VDP");
    // [B] TI Data Manual § 2.1.7: /RESET «clears VDP registers 0 and 1» —
    // only those; R2-R7 keep the program's values (bug hunt 2026-11-28:
    // POM2 cleared all eight and whitened the backdrop).
    CHECK(card->vdp().regsData()[0] == 0);
    CHECK(card->vdp().regsData()[2] == 0x06 && card->vdp().regsData()[7] == 0x14
          && "bus RESET keeps R2-R7");
    // …its registers, not its DRAM: MAME tms9928a.cpp device_reset leaves
    // VRAM alone, and a Ctrl-Reset used to wipe it (bug hunt 2026-10-31).
    CHECK(card->vdp().vramData()[0x1234] == 0x11 && card->vdp().vramData()[0x1236] == 0x33
          && "bus RESET keeps VRAM");
    CHECK(card->vdp().vramData()[0x0800] == 0xF0 && "…the patterns too");
    mem.slotBus().reset(/*powerCycle=*/true);
    CHECK(card->vdp().vramData()[0x1235] == 0x00 && card->vdp().vramData()[0x1234] == 0xFF
          && "power cycle: the power-on pattern");
    CHECK(card->vdp().regsData()[2] == 0 && card->vdp().regsData()[7] == 0x0F
          && "power cycle: every register cleared, the white backdrop");

    // 5. The window. Display on, Graphics I, the beam on an active line.
    card->vdp().setSiliconStrictMode(true);
    reg(mem, 1, 0xC0);
    card->advanceCycles(64);
    writeAddr(mem, 0x0400);
    card->advanceCycles(40);
    const uint64_t before = card->vdp().droppedWriteCount();
    for (int i = 0; i < 4; ++i) mem.memWrite(kData, uint8_t(0xA0 + i));   // no time between
    CHECK(card->vdp().droppedWriteCount() > before && "back to back: dropped and counted");
    card->advanceCycles(40);                            // the one pending access lands…
    CHECK(card->vdp().vramData()[0x0400] == 0xA3 && "…and it is the newest");
    writeAddr(mem, 0x0500);
    card->advanceCycles(40);
    const uint64_t spaced = card->vdp().droppedWriteCount();
    for (int i = 0; i < 4; ++i) { mem.memWrite(kData, uint8_t(0xB0 + i)); card->advanceCycles(40); }
    CHECK(card->vdp().droppedWriteCount() == spaced && "40 cycles apart: every byte lands");
    CHECK(card->vdp().vramData()[0x0503] == 0xB3);

    // The zone is judged at the access too: a store that starts 2 cycles before the
    // vertical retrace and reaches the chip inside it finds a free slot.
    {
        TMS9918 v;
        v.setSiliconStrictMode(true);
        v.writeControl(0x40); v.writeControl(0x81);
        v.advanceCycles(TMS9918::kActiveDisplayCycles - 2);
        v.writeData(1, 3);
        v.advanceCycles(4);
        v.writeData(2, 3);
        CHECK(v.droppedWriteCount() == 0 && "the access falls in the retrace");
    }

    // The gap a stream of data writes needs during the display, three frames
    // of it in each mode (openMSX's slot tables): 8 cycles is always enough,
    // 7 is not in Graphics I / II (Multicolor needs 7, Text 3). What a
    // program keeping ≥ 18 cycles relies on.
    {
        struct M { const char* n; uint8_t r0, r1; } modes[] = {
            {"GfxI", 0x00, 0xC0}, {"GfxII", 0x02, 0xC0}, {"Text", 0x00, 0xD0}, {"Multi", 0x00, 0xC8} };
        auto drops = [&](const M& md, int gap) {
            reg(mem, 0, md.r0); card->advanceCycles(40);
            reg(mem, 1, md.r1); card->advanceCycles(40);
            writeAddr(mem, 0x0000); card->advanceCycles(40);
            card->vdp().resetDroppedWriteCount();
            const int n = 3 * TMS9918::kCyclesPerFrame / gap;
            for (int i = 0; i < n; ++i) { mem.memWrite(kData, uint8_t(i)); card->advanceCycles(gap); }
            return card->vdp().droppedWriteCount();
        };
        for (const auto& md : modes) {
            CHECK(drops(md, 8) == 0 && "8 cycles apart: never dropped");
            CHECK(drops(md, 18) == 0);
        }
        CHECK(drops(modes[0], 7) > 0 && drops(modes[1], 7) > 0 && "7 is too close in Graphics I / II");
        CHECK(drops(modes[3], 7) == 0 && drops(modes[2], 3) == 0);
    }

    // 5b. Bug hunt 2026-11-07, three VDP fixes, on fresh cards.
    auto vAddr = [](TMS9918& v, uint16_t a, bool write) {
        v.writeControl(uint8_t(a)); v.writeControl(uint8_t((write ? 0x40 : 0x00) | (a >> 8)));
    };
    auto vReg = [](TMS9918& v, int r, uint8_t x) { v.writeControl(x); v.writeControl(uint8_t(0x80 | r)); };
    {   // R1 bit 7 clear (4K DRAM mapping) still reaches all 16 KB — it used
        // to wrap at $0FFF, so $1234 landed on $0234 (the name table's page).
        EzColorCard c;
        TMS9918& v = c.vdp();
        CHECK(v.isSiliconStrictMode() && v.regsData()[1] == 0);
        const uint8_t below = v.vramData()[0x0234];
        vAddr(v, 0x1234, true);  v.writeData(0xAA); c.advanceCycles(40);
        CHECK(v.vramData()[0x1234] == 0xAA && v.vramData()[0x0234] == below && "4K mode: no 4 KB wrap");
        vAddr(v, 0x1234, false); c.advanceCycles(40);
        CHECK(v.readData() == 0xAA && "…and it reads back");
        // Flip to the 16K mapping: the byte is now at the address its DRAM
        // cell has there. 4K: column VA0-5 + VA12, row VA6-11 + VA13; 16K:
        // column VA0-6, row VA7-13 — so 4K $1234 is 16K P($1234) =
        // ($1234&$203F)|($1234&$1000)>>6|($1234&$0FC0)<<1 = $0474. [D] openMSX
        // VDPVRAM.cc:290-355 @ a0a4f24199 (called with true for 16K, VDP.cc:
        // 1507; tmp[addr4(addr8)] = data[addr8]) and meisei vdp.c:365-372 @
        // pipagerardo 1f0c777a46be (to 16K: buf[i] = ram[(i&0x203f)|(i>>1&0xfc0)
        // |(i<<6&0x1000)]). Until 2026-12-22 POM2 moved it to $0934.
        vReg(v, 1, 0x80); c.advanceCycles(40);
        CHECK(v.vramData()[0x0474] == 0xAA && "16K mapping: the same cell, rearranged");
        vReg(v, 1, 0x00); c.advanceCycles(40);
        CHECK(v.vramData()[0x1234] == 0xAA && "back to 4K: back where it was");
        // The other way: 16K $1000 is the cell 4K $0800 reaches (P($0800) =
        // ($0800&$0FC0)<<1 = $1000).
        vReg(v, 1, 0x80); c.advanceCycles(40);
        vAddr(v, 0x1000, true); v.writeData(0x5C); c.advanceCycles(40);
        CHECK(v.vramData()[0x1000] == 0x5C);
        vReg(v, 1, 0x00); c.advanceCycles(40);
        CHECK(v.vramData()[0x0800] == 0x5C && "to 4K: new[a] = old[P(a)]");
    }
    {   // A status read sees an F that rose earlier in the same instruction
        // (at its own cycle, kFrameFlagCycles, not at the instruction's end), and the read's clear
        // holds: the end of the instruction does not raise it again.
        EzColorCard c;
        TMS9918& v = c.vdp();
        v.setSiliconStrictMode(false);
        (void)v.readControl();
        const int f = TMS9918::kFrameFlagCycles;       // the F instant
        v.advanceCycles(f - 2);
        CHECK(!(v.statusRegister() & 0x80) && v.cyclesSinceFrameFlag() == -2);
        v.syncFrameFlagToBeam(1);                      // the access 1 cycle in: before F
        CHECK(!(v.statusRegister() & 0x80));
        v.syncFrameFlagToBeam(4);                      // 4 cycles in: past it
        CHECK((v.readControl() & 0x80) && "the read at its own cycle sees F");
        v.advanceCycles(4);
        CHECK(!(v.statusRegister() & 0x80) && "the read cleared it, not raised again");
        v.advanceCycles(TMS9918::kCyclesPerFrame);
        CHECK((v.statusRegister() & 0x80) && "the next frame's F rises as usual");
    }
    {   // F comes at the start of line 193, one line after the picture (hap,
        // dvik and Overflow on real MSX1s: kFrameFlagCycles), and 69 lines
        // before line 0 (120 on their PAL chips).
        TMS9918 v;
        v.setSiliconStrictMode(false);
        const int perFrame = TMS9918::kCyclesPerFrame, lines = TMS9918::kTotalScanlines;
        int f = 0;
        while (!(v.statusRegister() & 0x80)) { v.advanceCycles(1); ++f; }
        CHECK(f * lines / perFrame == 193 && (f - 1) * lines / perFrame == 192 && "F: as line 193 starts");
    }
    {   // Bug N°8 sprite cloning, as [D] meisei vdp.c:584-670 (pipagerardo
        // 1f0c777a46be): M3, R3 = $FF, R4 = $00, sprite 8 at Y = 10. Rows are
        // evaluated one line ahead (l = line - 1). Block 1 (l 64-127, R4 b0 =
        // 0): yc = (l & $3F) - 10 → l 74-81 = lines 75-82. Block 2 (l 128-191,
        // R4 b1 = 0, R3 b6 = 1): yc = l - (10 ^ $80) → lines 139-146. Its real
        // place: lines 11-18. Sprites 0-7 never clone.
        EzColorCard c;
        TMS9918& v = c.vdp();
        v.setSiliconStrictMode(false);
        vAddr(v, 0x0000, true);
        for (int i = 0; i < TMS9918::kVramSize; ++i) v.writeData(0);
        vReg(v, 0, 0x02); vReg(v, 3, 0xFF); vReg(v, 4, 0x00);
        vReg(v, 5, 0x7F); vReg(v, 6, 0x07); vReg(v, 7, 0x01);   // SAT $3F80, patterns $3800
        vAddr(v, 0x3808, true);
        for (int i = 0; i < 8; ++i) v.writeData(0xFF);         // pattern 1: solid
        auto sat = [&](int slot, uint8_t y, uint8_t x, uint8_t col) {
            vAddr(v, uint16_t(0x3F80 + slot * 4), true);
            v.writeData(y); v.writeData(x); v.writeData(1); v.writeData(col);
        };
        for (int s = 0; s < 8; ++s) sat(s, 0xC0, 0, 2);         // off the screen
        sat(8, 10, 100, 15);
        sat(9, 0xD0, 0, 0);                                     // end of the table
        vReg(v, 1, 0xC0);                                       // display on, 8x8
        const uint32_t white = TMS9918::kPalette[15];
        auto on = [&](int line) { return snapPixel(v, 100, line) == white; };
        bool clones = true, gaps = true;
        for (int l = 75; l <= 82; ++l) clones = clones && on(l);
        for (int l = 139; l <= 146; ++l) clones = clones && on(l);
        for (int l = 11; l <= 18; ++l) clones = clones && on(l);
        for (int l : {10, 19, 74, 83, 138, 147}) gaps = gaps && !on(l);
        CHECK(clones && "sprite 8: its own rows and the two clones");
        CHECK(gaps);
        // Four sprites on lines 75-82 (Y = 74): the clone is the fifth there,
        // so it is not drawn and it latches 5S with its own number, 8.
        for (int s = 0; s < 4; ++s) sat(s, 74, uint8_t(s * 16), 2);
        bool hidden = true;
        for (int l = 75; l <= 82; ++l) hidden = hidden && !on(l);
        CHECK(hidden && on(139) && "the fifth on a line is not drawn");
        (void)v.readControl();
        v.advanceCycles(TMS9918::kCyclesPerFrame / 2);        // past line 82, before F
        CHECK((v.statusRegister() & 0xDF) == 0x48 && "5S, sprite 8: clones count");
    }
    {   // 5S rises a line before the five sprites are drawn: the chip picks a
        // line's sprites during the line above ([B] US 4,243,984). Collision
        // comes with the pixels, once the line itself is done.
        auto enters = [&vReg](uint8_t y, int count, uint8_t bit) {
            TMS9918 v;
            v.setSiliconStrictMode(false);
            vReg(v, 5, 0x36); vReg(v, 6, 0x03);             // SAT $1B00, sprite patterns $1800
            for (int i = 0; i < 8; ++i) v.editorPokeVram(uint16_t(0x1808 + i), 0xFF);
            for (int s = 0; s < count; ++s) {
                const uint8_t a[4] = { y, uint8_t(bit == 0x20 ? 40 : s * 20), 1, 15 };
                for (int i = 0; i < 4; ++i) v.editorPokeVram(uint16_t(0x1B00 + 4 * s + i), a[i]);
            }
            v.editorPokeVram(uint16_t(0x1B00 + 4 * count), 0xD0);
            vReg(v, 1, 0xC0);
            v.advanceCycles(TMS9918::kFrameFlagCycles + 10);
            (void)v.readControl();                          // F, 5S, C clear
            v.advanceCycles(TMS9918::kCyclesPerFrame - TMS9918::kFrameFlagCycles - 11);
            CHECK((v.statusRegister() & 0xE0) == 0);
            for (int c = 0; c < TMS9918::kActiveDisplayCycles; ++c) {   // c: cycle of the new frame
                v.advanceCycles(1);
                if (v.statusRegister() & bit)
                    return c * TMS9918::kTotalScanlines / TMS9918::kCyclesPerFrame;
            }
            return -1;
        };
        CHECK(enters(99, 5, 0x40) == 100 && "5S as the beam enters the line displayed");
        CHECK(enters(0xFF, 5, 0x40) == 0 && "line 0: 5S by the start of the picture");
        CHECK(enters(99, 4, 0x40) == -1 && "four on a line: no 5S");
        CHECK(enters(99, 2, 0x20) == 101 && "collision: when line 100 is done");
    }
    {   // A snapshot taken while a data-port write waits for its VRAM slot
        // keeps it: the restored VDP lands the byte (it used to be dropped).
        EzColorCard c;
        TMS9918& v = c.vdp();
        vReg(v, 1, 0xC0); c.advanceCycles(64);         // Graphics I, display on
        vAddr(v, 0x0400, true); c.advanceCycles(40);
        v.writeData(0x5A);                              // pending: >= 1 cycle away
        CHECK(v.vramData()[0x0400] != 0x5A);
        std::vector<uint8_t> b;
        c.appendSnapshotState(b);
        EzColorCard r;
        r.loadSnapshotState(b.data(), b.size());
        r.advanceCycles(40);
        CHECK(r.vdp().vramData()[0x0400] == 0x5A && "restored pending write lands");
        // A blob from before the fix (bits 1-2 of the strict byte clear)
        // still loads, with no access pending.
        b[4 + TMS9918::kStateBytes - 3] &= 0x01;
        EzColorCard o;
        o.loadSnapshotState(b.data(), b.size());
        o.advanceCycles(40);
        CHECK(o.vdp().isSiliconStrictMode() && o.vdp().vramData()[0x0400] != 0x5A);
    }
    {   // Text mode has no sprite engine: a "SAT" over text bytes raises no
        // 5S / collision. Graphics I with the same VRAM does (the control).
        EzColorCard c;
        TMS9918& v = c.vdp();
        v.setSiliconStrictMode(false);
        vReg(v, 5, 0x00); vReg(v, 6, 0x00);             // SAT and sprite patterns at $0000
        vAddr(v, 0x0000, true);
        for (int i = 0; i < 0x100; ++i) v.writeData(0x20);   // 32 sprites at Y=$20, pattern $20
        vReg(v, 1, 0xD0);                               // Text, display on
        (void)v.readControl();
        for (int i = 0; i < 2 * TMS9918::kCyclesPerFrame / 64 + 1; ++i) c.advanceCycles(64);
        CHECK((v.readControl() & 0x60) == 0 && "Text: no 5S, no collision");
        vReg(v, 1, 0xC0);                               // Graphics I, same VRAM
        for (int i = 0; i < 2 * TMS9918::kCyclesPerFrame / 64 + 1; ++i) c.advanceCycles(64);
        CHECK((v.readControl() & 0x40) && "Graphics I: the 5th sprite is flagged");
        // Its number stays with the flag when the display is blanked before
        // the program reads it ([B] TI Data Manual § 2.3.3).
        while (!(v.statusRegister() & 0x40)) c.advanceCycles(64);
        const uint8_t flagged = v.statusRegister() & 0x5F;
        CHECK((flagged & 0x1F) != 0x1F);
        vReg(v, 1, 0x80);                               // blank
        for (int i = 0; i < TMS9918::kCyclesPerFrame / 128; ++i) c.advanceCycles(64);
        CHECK((v.statusRegister() & 0x5F) == flagged && "blanked: the latched number stays");
        (void)v.readControl();
        CHECK((v.readControl() & 0xE0) == 0 && "status flags clear on read");
    }

    // A BLANKED screen shows the backdrop, so a mid-line write shows there
    // too: R7 changes the colour from the beam on, and R1's unblank leaves the
    // lines above blank and shows the picture from the next line ([D] openMSX
    // VDP.cc:1385-1387 @ a0a4f24199). Until 2026-12-23 a blanked display had
    // no beam catch-up: both writes took the whole frame.
    for (const bool unblank : {false, true}) {
        EzColorCard c;
        TMS9918& v = c.vdp();
        v.setSiliconStrictMode(false);
        const auto reg = [&](int r, uint8_t x) { v.renderBeamCatchUp(0); vReg(v, r, x); };
        reg(0, 0x00); reg(1, 0x80); reg(2, 0x00); reg(3, 0x20);
        reg(4, 0x01); reg(5, 0x40); reg(6, 0x03);
        // Colour table $0800 = foreground 1 on 6: a picture unlike the backdrop.
        vAddr(v, 0x0800, true);
        for (int i = 0; i < 32; ++i) v.writeData(0x16);
        reg(7, 0x04);
        while (v.cyclesSinceFrameFlag() != 0) v.advanceCycles(1);
        for (int i = 0; i < 17067 - TMS9918::kFrameFlagCycles + 100 * 65 + 36; ++i) v.advanceCycles(1);
        if (unblank) reg(1, 0xC0); else reg(7, 0x08);
        for (int i = 0; i < 65 * 3; ++i) v.advanceCycles(1);
        const auto at = [&](int line, int x) {
            return v.framebufferData()[(TMS9918::kBorderTop + line) * TMS9918::kFullWidth + x];
        };
        const int mid = TMS9918::kFullWidth / 2, end = TMS9918::kFullWidth - 1;
        const uint32_t oldBackdrop = at(99, mid);
        CHECK(at(99, 0) == oldBackdrop && at(99, end) == oldBackdrop && "above: the old backdrop");
        CHECK(at(100, 0) == oldBackdrop && "left of the beam: the old backdrop");
        if (unblank) {
            CHECK(at(100, mid) == oldBackdrop && at(100, end) == oldBackdrop && "unblank waits for the next line");
            CHECK(at(101, mid) != oldBackdrop && "the picture from line 101");
        } else {
            CHECK(at(100, end) != oldBackdrop && "right of the beam: the new backdrop");
            CHECK(at(101, 0) == at(100, end) && at(101, end) == at(100, end));
        }
    }

    // 6. The VDP keeps its own crystal's time (bug hunt 2026-10-31). The card
    // is told the CPU clock (setCpuClock: an accelerator, a PAL machine); the
    // VDP's tables are in 1.022727 MHz cycles, so the card converts. Before,
    // a 4x accelerator fired the frame flag 4x as often.
    {
        auto firstF = [](double hz) {
            EzColorCard c;
            c.vdp().setSiliconStrictMode(false);
            c.setCpuClock(hz);
            for (long n = 1; n < 10L * TMS9918::kCyclesPerFrame; ++n) {
                c.advanceCycles(1);
                if (c.vdp().statusRegister() & 0x80) return n;
            }
            return -1L;
        };
        const long k = TMS9918::kFrameFlagCycles;
        CHECK(firstF(1022727.0) == k && "NTSC, no accelerator: unchanged");
        const long acc = firstF(4.0 * 1022727.0);
        CHECK(acc >= 4 * k - 4 && acc <= 4 * k + 4 && "a 4x CPU: the frame takes 4x the cycles");
        const long pal = firstF(1015625.0);
        const long palWant = long(double(k) * 1015625.0 / 1022727.0 + 0.999);
        CHECK(pal >= palWant - 1 && pal <= palWant + 1 && "PAL host: the VDP's own 59.92 Hz");
        // On an NTSC Apple a VDP frame is the Apple's 17030 cycles (912 periods of
        // 14.31818 MHz a line for both); on PAL the VDP keeps 59.92 Hz.
        auto tenFrames = [](double standard, double factor) {
            EzColorCard c;
            c.vdp().setSiliconStrictMode(false);
            c.setStandardClock(standard);
            c.setCpuClock(standard * factor);
            c.setMachineCpuClock(standard * factor);
            long first = 0;
            int seen = 0;
            for (long n = 1; n < 1000000; ++n) {
                c.advanceCycles(1);
                if (!(c.vdp().statusRegister() & 0x80)) continue;
                c.vdp().readControl();   // lowers the flag
                if (seen++ == 0) first = n;
                else if (seen == 11) return n - first;
            }
            return -1L;
        };
        const auto near = [](long got, double want) { return got >= want - 2 && got <= want + 2; };
        CHECK(near(tenFrames(1022727.0, 1.0), 170300) && "NTSC: ten frames are ten Apple frames");
        CHECK(near(tenFrames(1022727.0, 4.0), 681200) && "NTSC at 4x: four times the CPU cycles");
        CHECK(near(tenFrames(1015625.0, 1.0), 170670 * 1015625.0 / 1022727.0) && "PAL: 59.92 Hz");
        // The VDP's frame is its own 262 x 342 clocks, not the 59.94 Hz
        // broadcast field (17062) — POM1 989d019b, ported 2026-11-16.
        static_assert(TMS9918::kCyclesPerFrame == 17067, "342 x 262 x 4/21");
    }

    // ── An indexed store's phantom read REACHES the card (NMOS) ──────────
    // `STA $C080,X` with X = $40 reads $C0C0 one cycle before it writes it
    // (M6502::nmosIndexDummyRead). Report from pom2games: the byte lands at
    // the pointer and not one further, "so the read does not reach the card".
    // It does; what differs is the VDP.
    {
        struct Rig {
            Memory mem;
            M6502 cpu{ &mem };
            EzColorCard* card = nullptr;
            explicit Rig(bool window) {
                mem.setCpu(&cpu);
                cpu.setCpuMode(M6502::CpuMode::NMOS);
                auto c = std::make_unique<EzColorCard>();
                card = c.get();
                card->vdp().setSiliconStrictMode(window);
                mem.slotBus().plug(4, std::move(c));
                // R1: 16 KB, display off (the free zone: the chip's easiest).
                mem.memWrite(0xC0C1, 0x80); mem.memWrite(0xC0C1, 0x81);
                card->advanceCycles(64);
            }
            void run(std::initializer_list<uint8_t> code, int instrs) {
                uint16_t a = 0x0300;
                for (uint8_t b : code) mem.memWrite(a++, b);
                cpu.setProgramCounter(0x0300);
                for (int i = 0; i < instrs; ++i) cpu.run(1);
                card->advanceCycles(64);
            }
        };
        // LDX #$40 / LDA #$A5 / STA $C080,X
        const std::initializer_list<uint8_t> store = { 0xA2, 0x40, 0xA9, 0xA5, 0x9D, 0x80, 0xC0 };

        // Window off, each access served on the spot: the phantom read takes
        // the pointer forward and the byte lands one further.
        Rig lax(false);
        lax.mem.memWrite(0xC0C1, 0x00); lax.mem.memWrite(0xC0C1, 0x41);   // write $0100
        lax.run(store, 3);
        CHECK(lax.card->vdp().vramData()[0x0101] == 0xA5 && "phantom read advanced the pointer");
        CHECK(lax.card->vdp().vramAddress() == 0x0102);

        // Window on (the default). The store comes 1 cycle behind the read,
        // inside the access the read scheduled: the write retargets that one
        // pending access, the slot fires once, with the newer byte, at the
        // unmoved pointer. The read is not lost: it is the reason the store
        // counts as a too-fast access. [D] openMSX VDP.cc (via POM1's
        // TMS9918.cpp, see writeData). [F] No capture of a real TMS9918A
        // under a 1 us read→write pair is known; settled by a logic analyser
        // on the VRAM bus of a real card.
        Rig strict(true);
        const uint8_t untouched = strict.card->vdp().vramData()[0x0101];
        strict.mem.memWrite(0xC0C1, 0x00); strict.mem.memWrite(0xC0C1, 0x41);
        strict.card->vdp().resetDroppedWriteCount();
        strict.run(store, 3);
        CHECK(strict.card->vdp().vramData()[0x0100] == 0xA5 && "merged into the read's slot");
        CHECK(strict.card->vdp().vramData()[0x0101] == untouched);
        CHECK(strict.card->vdp().vramAddress() == 0x0101);
        CHECK(strict.card->vdp().droppedWriteCount() == 1 && "and the host can see it");

        // On $C0n1 the phantom read is a status read, in either mode: it
        // clears the byte flip-flop, so a register port written through
        // `STA $C081,X` never completes a pair. No VDP timing in this one.
        Rig flip(true);
        // LDX #$40 / LDA #$34 / STA $C081,X / LDA #$52 / STA $C081,X
        flip.run({ 0xA2, 0x40, 0xA9, 0x34, 0x9D, 0x81, 0xC0, 0xA9, 0x52, 0x9D, 0x81, 0xC0 }, 5);
        CHECK((flip.card->vdp().vramAddress() & 0xFF) == 0x52 && "second byte taken as a first");
        CHECK((flip.card->vdp().vramAddress() & 0x3F00) != 0x1200 && "no write-address command");
    }

    // ── Jumper JP2: /INT on /IRQ, /NMI or nothing (CARDS-016) ───────────
    // [B] BYTE Aug. 1982 Fig. 4: /INT → JP2 → bus pin 29, /NMI. The NMI is
    // taken on the line's FALLING EDGE: one per frame while the handler reads
    // the status, none while /INT stays low, and the bus is a wire-OR of every
    // slot (a second card pulling a line already low is not an edge).
    {
        Memory m;
        int nmis = 0;
        m.slotBus().setNmiRouter([&](int) { ++nmis; });
        auto mk = [&](int slot) {
            auto c = std::make_unique<EzColorCard>();
            EzColorCard* p = c.get();
            p->vdp().setSiliconStrictMode(false);
            m.slotBus().plug(slot, std::move(c));
            return p;
        };
        auto ctl = [&](int slot) { return uint16_t(0xC081 + slot * 16); };
        auto setR1 = [&](int slot, uint8_t v) { m.memWrite(ctl(slot), v); m.memWrite(ctl(slot), 0x81); };
        auto frame = [](EzColorCard* c) {
            for (int i = 0; i < TMS9918::kCyclesPerFrame / 64 + 1; ++i) c->advanceCycles(64);
        };

        EzColorCard* a = mk(3);
        CHECK(a->interruptWiring() == EzColorCard::InterruptWiring::Nmi && "NMI by default, as published");
        CHECK(EzColorCard::parseInterruptWiring("irq") == EzColorCard::InterruptWiring::Irq);
        CHECK(EzColorCard::parseInterruptWiring("open") == EzColorCard::InterruptWiring::Open);
        CHECK(EzColorCard::parseInterruptWiring("") == EzColorCard::InterruptWiring::Nmi);
        setR1(3, 0xE0);                                     // 16 KB, display on, IE
        frame(a);
        CHECK(nmis == 1 && a->slotNmiAsserted() && !a->slotIrqAsserted() && "NMI, not IRQ");
        frame(a);
        CHECK(nmis == 1 && "/INT still low: no second edge without a status read");
        (void)m.memRead(ctl(3));                            // the handler reads the status
        CHECK(!a->slotNmiAsserted() && !m.slotBus().nmiLineLow());
        frame(a);
        CHECK(nmis == 2 && "released, then the next frame is a new edge");

        // Wire-OR: a second card pulling a line already low is no edge.
        EzColorCard* b = mk(5);
        setR1(5, 0xE0);
        frame(b);
        CHECK(nmis == 2 && b->slotNmiAsserted() && "line already low (slot 3)");
        (void)m.memRead(ctl(3));
        CHECK(m.slotBus().nmiLineLow() && nmis == 2 && "slot 5 still holds it");
        (void)m.memRead(ctl(5));
        CHECK(!m.slotBus().nmiLineLow());
        m.slotBus().plug(5, nullptr);

        // Open: the frame flag rises, nothing leaves the card.
        a->setInterruptWiring(EzColorCard::InterruptWiring::Open);
        frame(a);
        CHECK(a->vdp().irqAsserted() && !a->slotNmiAsserted() && !a->slotIrqAsserted() && nmis == 2);
        // Moving the jumper with /INT low pulls the new line at once: an edge.
        a->setInterruptWiring(EzColorCard::InterruptWiring::Nmi);
        CHECK(nmis == 3 && a->slotNmiAsserted());
        a->setInterruptWiring(EzColorCard::InterruptWiring::Irq);
        CHECK(!a->slotNmiAsserted() && a->slotIrqAsserted() && "back on pin 30");

        // A snapshot restores the /NMI LEVEL with no edge: the saved machine
        // already took it. A spurious NMI here would run the guest's handler
        // twice after every rewind.
        a->setInterruptWiring(EzColorCard::InterruptWiring::Nmi);   // edge 4
        std::vector<uint8_t> nmiBlob;
        a->appendSnapshotState(nmiBlob);
        (void)m.memRead(ctl(3));                            // line high again
        const int nmisBefore = nmis;
        a->loadSnapshotState(nmiBlob.data(), nmiBlob.size());
        CHECK(a->slotNmiAsserted() && m.slotBus().nmiLineLow() && nmis == nmisBefore
              && "restored low, no edge");
        m.slotBus().plug(3, nullptr);
        CHECK(!m.slotBus().nmiLineLow() && "unplug releases the line");

        // Through the real CPU: Memory routes the edge to M6502::setNMI and
        // the next step vectors through $FFFA (3 bytes pushed, I set).
        Memory mc;
        M6502 cpu{ &mc };
        mc.setCpu(&cpu);
        auto c = std::make_unique<EzColorCard>();
        EzColorCard* e = c.get();
        e->vdp().setSiliconStrictMode(false);
        mc.slotBus().plug(3, std::move(c));
        mc.memWrite(0xC0B1, 0xE0); mc.memWrite(0xC0B1, 0x81);
        mc.memWrite(0x0300, 0xEA);                          // NOP
        cpu.setProgramCounter(0x0300);
        cpu.setStatusRegister(uint8_t(cpu.getStatusRegister() | 0x04));   // SEI: NMI ignores it
        const uint8_t sp = cpu.getStackPointer();
        frame(e);
        cpu.run(1);
        // The entry pushed the NOP's own address and P with B clear; read the
        // stack rather than PC, which depends on what $FFFA holds here.
        CHECK(mc.memRead(uint16_t(0x0100 + sp)) == 0x03 && mc.memRead(uint16_t(0x0100 + uint8_t(sp - 1))) == 0x00
              && "NMI entry pushed PC = $0300");
        CHECK((mc.memRead(uint16_t(0x0100 + uint8_t(sp - 2))) & 0x10) == 0 && "an NMI, not a BRK");
    }

    // ── The E-Z Color's picture never takes the Apple's screen ───────────
    // `preferScreenSource` is pinned in card_video_source, but nothing
    // asserted the ANSWER this card gives it. Revert the one-line override and
    // the whole suite stays green while a Videx Videoterm plugged beside an
    // E-Z Color loses its 80 columns — the card's picture belongs to its own
    // monitor (Display ▸ Card Monitor), not to the main screen.
    {
        EzColorCard ez;
        CHECK(!ez.takesMonitor());
        // The other side of the rule lives in videx_videoterm_bus, which is
        // the test that links that card: a Videoterm DOES take the screen.
        CHECK(pom2::preferScreenSource(nullptr, &ez) == &ez);   // alone: it is the source
        CHECK(pom2::preferPanelSource(nullptr, &ez) == &ez);
    }

    if (g_fail) {
        std::fprintf(stderr, "ezcolor_card: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("ezcolor_card: PASS\n");
    return 0;
}
