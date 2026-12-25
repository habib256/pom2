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

// Le Chat Mauve dot rules — docs/chatmauve_plan.md P1.
//
// The oracle is AppleWin `RGBMonitor.cpp` (GPL): `UpdateHiResRGBCell` (the
// LCM HGR rule fenarinarsa verified against every bit combination on a real
// //c adapter) and `UpdateDHiResCellRGB` (the mixed-mode boundary rules of
// PR #837, validated on the same box). Both are re-implemented here as
// literally as C++ allows — same 28-bit windows, same static carry across
// cells — and POM2's per-line renderers are compared with them over every
// dot of random rows plus the hand-built boundary cases. What this pins:
//
//   1. HGR LCM rule: 2-bit cell aligned to the line, 3-bit window, bank from
//      the dot's own byte; guards of 0 at both ends. Every byte pair
//      (x, x+1) for 4096 random rows + all 16 bit-7 bank combinations.
//   2. Mixed DHGR: per-byte mux, free-running 4-dot cell, "cut" into a BW
//      byte, "repeat last BW dot" into a colour byte. Random rows, and the
//      three named cases with the expected dots written out.
//   3. COL140 stays the same picture whether the row is decoded through the
//      MAME 28-bit window (the previous code) or the per-cell path (the
//      new one) — the refactor did not move a nibble.
//   4. Variant fallbacks: Féline latch 160 → COL140 (AppleWin
//      RGB_Is140Mode), Eve latch mixed → COL140 (Manuel Arlequin).
//   5. The Eve's HR1 / HR2 / HR3, all eight values, against the product
//      terms of its own PLA ([B] fuse map; pin roles inferred).

#include "Apple2Display.h"
#include "LeChatMauveCard.h"
#include "Memory.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>    // strtoul
#include <cstring>
#include <iterator>   // std::size
#include <string>

namespace {

using Mode    = LeChatMauveCard::RenderMode;
using Variant = LeChatMauveCard::Variant;

constexpr uint32_t kWhite = 0xFFFFFFFFu;
constexpr uint32_t kBlack = 0xFF000000u;

// The two palettes, in lo-res order. The Féline's (and the RVB Graph's) is its
// seven resistors, computed again below; the Eve, the //c adapter and the
// Video-7 keep [D] AppleWin's capture (PaletteRGB_Feline, entries 12..27).
const uint32_t kDac[16] = {
    0xFF000000u, 0xFF4E0091u, 0xFF7D0000u, 0xFFCB0091u,
    0xFF349800u, 0xFF829891u, 0xFFB19800u, 0xFFFF9891u,
    0xFF00676Eu, 0xFF4E67FFu, 0xFF7D676Eu, 0xFFCB67FFu,
    0xFF34FF6Eu, 0xFF82FFFFu, 0xFFB1FF6Eu, 0xFFFFFFFFu,
};
const uint32_t kCapture[16] = {
    0xFF000000u, 0xFF4C12ACu, 0xFF830700u, 0xFFD11AAAu,
    0xFF2F8300u, 0xFF7E979Fu, 0xFFB58A00u, 0xFFFF9E9Fu,
    0xFF005F7Au, 0xFF4772FFu, 0xFF7F6878u, 0xFFCF7AFFu,
    0xFF2CE66Fu, 0xFF7BF6FFu, 0xFFB2EE6Cu, 0xFFFFFFFFu,
};
// The palette of the card under test: set by Rig.
const uint32_t* g_pal = kDac;
// AppleWin's g_pPaletteRGB[0..5] order (RGBMonitor.cpp): BLACK, WHITE, BLUE,
// ORANGE, GREEN, MAGENTA — with the card's colours.
constexpr int kAwHgr[6] = { 0, 15, 6, 9, 12, 3 };

uint32_t lcg(uint32_t& s) { s = s * 1664525u + 1013904223u; return s; }

uint16_t hgrAddr(int y)
{
    return static_cast<uint16_t>(0x2000 + 0x400 * (y & 7) + 0x80 * ((y >> 3) & 7)
                                 + 0x28 * (y >> 6));
}

// ── Oracle 1: AppleWin UpdateHiResRGBCell, one byte column x → 14 dots ────
void awHiResRGBCell(int x, const uint8_t main[40], uint32_t out[14])
{
    int xoffset = x & 1;
    const int addr = x - xoffset;
    const uint8_t byteval1 = (x < 2 ? 0 : main[addr - 1]);
    const uint8_t byteval2 = main[addr];
    const uint8_t byteval3 = main[addr + 1];
    const uint8_t byteval4 = (x >= 38 ? 0 : main[addr + 2]);
    uint32_t dwordval = (byteval1 & 0x7F) | ((byteval2 & 0x7F) << 7)
                      | ((byteval3 & 0x7F) << 14) | ((byteval4 & 0x7F) << 21);

    uint32_t colors[14];
    uint32_t dwordval_tmp = dwordval >> 7;
    bool offset = (byteval2 & 0x80) != 0;
    for (int i = 0; i < 14; i++) {
        if (i == 7) offset = (byteval3 & 0x80) != 0;
        const int color = dwordval_tmp & 0x3;
        // AppleWin indexes g_pPaletteRGB, its FULL 16-entry palette, so
        // `6 - color` at color == 0 lands on a real (if meaningless) entry
        // there. kAwHgr is only the 6-entry slice this oracle needs, so the
        // same expression runs one past the end — which is what the nightly
        // UBSan leg reported ("index 6 out of bounds for type 'unsigned
        // int [6]'"). The value is dead either way: the loop below reads
        // colors[i] ONLY when the 3-dot window is 010 or 101, i.e. exactly
        // when color is 1 or 2. Keep AppleWin's arithmetic verbatim — it is
        // the point of the oracle — and give the entries nothing reads a
        // defined value instead of a read off the end.
        const int idx = offset ? 1 + color : 6 - color;
        colors[i] = (idx < static_cast<int>(std::size(kAwHgr)))
                        ? g_pal[kAwHgr[idx]] : kBlack;
        if (i % 2) dwordval_tmp >>= 2;
    }
    const uint32_t mask = 0x01C0, chck1 = 0x0140, chck2 = 0x0080;
    if (xoffset) { dwordval >>= 7; xoffset = 7; }
    int o = 0;
    for (int i = xoffset; i < xoffset + 7; i++) {
        uint32_t c;
        if (((dwordval & mask) == chck1) || ((dwordval & mask) == chck2)) c = colors[i];
        else c = (dwordval & chck2) ? kWhite : kBlack;
        out[o++] = c; out[o++] = c;
        dwordval >>= 1;
    }
}

// ── Oracle 2: AppleWin UpdateDHiResCellRGB, one byte column x → 14 dots ───
// The two statics carry across cells exactly as in AppleWin (they are reset
// per row here; AppleWin lets them run across rows, which only matters for
// a partial cell at column 0 — there is none, 0 % 4 == 0).
bool g_dhgrLastCellIsColor = true;
int  g_dhgrLastBit = 0;

void awDHiResCellRGB(int x, const uint8_t aux[40], const uint8_t main[40],
                     uint32_t out[14], bool isMixMode, bool isBit7Inversed)
{
    const int xoffset = x & 1;
    const int addr = x - xoffset;
    uint8_t byteval1 = aux[addr], byteval2 = main[addr];
    uint8_t byteval3 = aux[addr + 1], byteval4 = main[addr + 1];
    uint32_t dwordval = (byteval1 & 0x7F) | ((byteval2 & 0x7F) << 7)
                      | ((byteval3 & 0x7F) << 14) | ((byteval4 & 0x7F) << 21);
    uint32_t colors[7];
    uint32_t dwordval_tmp = dwordval;
    for (int i = 0; i < 7; i++) {
        const int bits = dwordval_tmp & 0xF;
        const int color = ((bits & 7) << 1) | ((bits & 8) >> 3);
        colors[i] = g_pal[color];
        dwordval_tmp >>= 4;
    }
    const uint32_t bw[2] = { g_pal[0], g_pal[15] };
    if (isBit7Inversed) {
        byteval1 = static_cast<uint8_t>(~byteval1); byteval2 = static_cast<uint8_t>(~byteval2);
        byteval3 = static_cast<uint8_t>(~byteval3); byteval4 = static_cast<uint8_t>(~byteval4);
    }
    uint32_t* pDst = out;
    auto bwRun = [&]() {
        for (int i = 0; i < 7; i++) { g_dhgrLastBit = dwordval & 1; *(pDst++) = bw[g_dhgrLastBit]; dwordval >>= 1; }
        g_dhgrLastCellIsColor = false;
    };
    if (xoffset == 0) {
        if ((byteval1 & 0x80) || !isMixMode) {
            for (int k = 0; k < 4; ++k) *(pDst++) = colors[0];
            for (int k = 0; k < 3; ++k) *(pDst++) = colors[1];
            dwordval >>= 7; g_dhgrLastCellIsColor = true;
        } else bwRun();
        if ((byteval2 & 0x80) || !isMixMode) {
            *(pDst++) = g_dhgrLastCellIsColor ? colors[1] : bw[g_dhgrLastBit];
            for (int k = 0; k < 4; ++k) *(pDst++) = colors[2];
            for (int k = 0; k < 2; ++k) *(pDst++) = colors[3];
            g_dhgrLastCellIsColor = true;
        } else bwRun();
    } else {
        dwordval >>= 14;
        if ((byteval3 & 0x80) || !isMixMode) {
            for (int k = 0; k < 2; ++k) *(pDst++) = g_dhgrLastCellIsColor ? colors[3] : bw[g_dhgrLastBit];
            for (int k = 0; k < 4; ++k) *(pDst++) = colors[4];
            *(pDst++) = colors[5];
            dwordval >>= 7; g_dhgrLastCellIsColor = true;
        } else bwRun();
        if ((byteval4 & 0x80) || !isMixMode) {
            for (int k = 0; k < 3; ++k) *(pDst++) = g_dhgrLastCellIsColor ? colors[5] : bw[g_dhgrLastBit];
            for (int k = 0; k < 4; ++k) *(pDst++) = colors[6];
            g_dhgrLastCellIsColor = true;
        } else bwRun();
    }
}

void awDhgrRow(const uint8_t aux[40], const uint8_t main[40], uint32_t out[560],
               bool mix, bool inv)
{
    g_dhgrLastCellIsColor = true; g_dhgrLastBit = 0;
    for (int x = 0; x < 40; ++x) awDHiResCellRGB(x, aux, main, out + x * 14, mix, inv);
}

// ── Oracle 3: MAME dhgr_update rgbmode 3 (COL140) — the previous POM2 code ─
void mameCol140Row(const uint8_t aux[40], const uint8_t main[40], uint32_t out[560])
{
    for (int c = 0; c < 40; c += 2) {
        const unsigned w = (aux[c] & 0x7Fu) | ((main[c] & 0x7Fu) << 7)
                         | ((aux[c + 1] & 0x7Fu) << 14) | ((main[c + 1] & 0x7Fu) << 21);
        for (int b = 0; b < 28; ++b) {
            const unsigned nib = (w >> (b & ~3u)) & 0x0Fu;
            out[c * 14 + b] = g_pal[((nib << 1) | (nib >> 3)) & 0x0Fu];
        }
    }
}

struct Rig {
    Memory mem;
    Apple2Display disp;
    LeChatMauveCard card;
    explicit Rig(Variant v) : card(7, v) {
        g_pal = v == Variant::Feline || v == Variant::RvbGraph ? kDac : kCapture;
        mem.setIIEMode(true);
        disp.setAuxMemory(mem.auxData());
        disp.setChatMauveCard(&card);
        disp.setHiResMode(Apple2Display::HiResMode::ChatMauveRGB);
        mem.memRead(0xC050); mem.memRead(0xC057); mem.memRead(0xC054);
    }
    void dhgrOn()  { mem.memWrite(0xC00D, 0); mem.memRead(0xC05E); }
    void putRow(int y, const uint8_t* aux, const uint8_t* main) {
        const uint16_t a = hgrAddr(y);
        for (int c = 0; c < 40; ++c) {
            if (aux) mem.auxDataMutable()[a + c] = aux[c];
            mem.memWrite(static_cast<uint16_t>(a + c), main[c]);
        }
    }
    const uint32_t* row(int y) { return disp.pixels() + static_cast<size_t>(y) * 560; }
};

int compareRow(const uint32_t* got, const uint32_t* want, const char* what, int y)
{
    for (int x = 0; x < 560; ++x) {
        if (got[x] != want[x]) {
            std::printf("MISMATCH %s row %d x %d: pom2=%08X oracle=%08X\n",
                        what, y, x, got[x], want[x]);
            return 1;
        }
    }
    return 0;
}

// ── 1. HGR LCM rule vs UpdateHiResRGBCell ─────────────────────────────────
void testHgrLcm()
{
    Rig rig(Variant::Feline);
    uint32_t seed = 0x5EED1234u;
    int bad = 0;
    for (int round = 0; round < 64; ++round) {
        uint8_t rows[192][40];
        for (int y = 0; y < 192; ++y) {
            for (int c = 0; c < 40; ++c) rows[y][c] = static_cast<uint8_t>(lcg(seed) >> 24);
            // Sprinkle the sparse patterns the rule is about (lone dots,
            // lone holes) so random noise does not drown them.
            if (y % 3 == 0) for (int c = 0; c < 40; ++c) rows[y][c] &= static_cast<uint8_t>(lcg(seed) >> 24);
            if (y % 5 == 0) for (int c = 0; c < 40; ++c) rows[y][c] |= static_cast<uint8_t>(lcg(seed) >> 24) & 0x7F;
            rig.putRow(y, nullptr, rows[y]);
        }
        rig.disp.render(rig.mem);
        assert(rig.disp.width() == 560);
        for (int y = 0; y < 192; ++y) {
            uint32_t want[560];
            for (int x = 0; x < 40; ++x) awHiResRGBCell(x, rows[y], want + x * 14);
            bad += compareRow(rig.row(y), want, "hgr-lcm", y);
            if (bad > 5) { assert(false && "HGR LCM diverges from UpdateHiResRGBCell"); }
        }
    }
    assert(bad == 0);
    std::printf("  HGR LCM rule: 64 x 192 rows == AppleWin UpdateHiResRGBCell\n");
}

// ── 2. Mixed DHGR vs UpdateDHiResCellRGB ──────────────────────────────────
void testMixedRandom(Variant v, bool inv)
{
    Rig rig(v);
    rig.dhgrOn();
    rig.card.overrideMode(Mode::Mixed);
    rig.card.setInvertBit7(inv);
    assert(rig.card.dhgrMode() == LeChatMauveCard::DhgrMode::Mixed);
    uint32_t seed = 0xC0FFEEu ^ (inv ? 0x77u : 0u);
    int bad = 0;
    for (int round = 0; round < 32; ++round) {
        uint8_t aux[192][40], main[192][40];
        for (int y = 0; y < 192; ++y) {
            for (int c = 0; c < 40; ++c) {
                aux[y][c]  = static_cast<uint8_t>(lcg(seed) >> 24);
                main[y][c] = static_cast<uint8_t>(lcg(seed) >> 24);
            }
            rig.putRow(y, aux[y], main[y]);
        }
        rig.disp.render(rig.mem);
        for (int y = 0; y < 192; ++y) {
            uint32_t want[560];
            awDhgrRow(aux[y], main[y], want, /*mix=*/true, inv);
            bad += compareRow(rig.row(y), want, inv ? "mixed-inv" : "mixed", y);
            if (bad > 5) { assert(false && "mixed DHGR diverges from UpdateDHiResCellRGB"); }
        }
    }
    assert(bad == 0);
    std::printf("  Mixed DHGR (%s%s): 32 x 192 rows == AppleWin UpdateDHiResCellRGB\n",
                LeChatMauveCard::variantKey(v), inv ? ", bit7 inverted" : "");
}

// The three boundary cases, with the dots written out by hand from the
// rules (plan § 3.3), so the test says what the picture IS, not only that it
// matches somebody else's code.
void testMixedBoundaries()
{
    Rig rig(Variant::Feline);
    rig.dhgrOn();
    rig.card.overrideMode(Mode::Mixed);

    uint8_t aux[40] = {0}, main[40] = {0};

    // Row 0 — ALIGNED: aux col 0 colour with bits 0-3 = $A (nibble 1010 →
    // dots 0,2 lit) → cell 0 = code rotl(1010)= 0101 = 5 (grey 1); bits 4-6
    // = 000 start cell 1 whose 4th bit is main col 0's bit 0 (0) → cell 1 =
    // colour 0 (black). main col 0 also colour, bits 1-6 all 1 → cell 2
    // (dots 8-11 = main bits 1-4 → 1111 → white), cell 3 (dots 12,13 = main
    // bits 5,6 = 11, + aux col 1 bits 0,1 = 00 → nibble 0011 → rotl → 0110
    // = 6, medium blue).
    aux[0] = 0x8A; main[0] = 0xFE; aux[1] = 0x80; main[1] = 0x80;
    rig.putRow(0, aux, main);

    // Row 1 — COLOUR → BW CUT: aux col 0 colour, all seven bits 1 (cells 0
    // and the first 3 dots of cell 1 = white? cell 1's nibble = aux bits
    // 4,5,6 + main bit 0 = 1,1,1,0 → 0111 → rotl → 1110 = 14 aqua). main
    // col 0 BW with bits 0110000 → dot 7 (=main bit 0) black, dots 8,9
    // white, rest black. The colour cell 1 is CUT at dot 7: dots 4,5,6
    // aqua, dot 7 black (its own bit).
    std::memset(aux, 0, 40); std::memset(main, 0, 40);
    aux[0] = 0xFF; main[0] = 0x06;
    rig.putRow(1, aux, main);

    // Row 2 — BW → COLOUR REPEAT: aux col 0 BW with bit 6 = 1 (dot 6 white,
    // dots 0-5 black); main col 0 colour with bits = 1111111 → dot 7 is the
    // tail of cell 1, which began in the BW byte → REPEATS the last BW dot
    // (white). Then cells 2 (dots 8-11) and 3 (dots 12,13 + aux col 1 bits
    // 0,1 = 00 → nibble 0011 → 6 medium blue).
    std::memset(aux, 0, 40); std::memset(main, 0, 40);
    aux[0] = 0x40; main[0] = 0xFF; aux[1] = 0x80; main[1] = 0x80;
    rig.putRow(2, aux, main);

    // Row 3 — same as row 2 but the last BW dot is 0 → the repeated dot is
    // black, not the cell's colour (the cell's nibble 0111 would be aqua).
    std::memset(aux, 0, 40); std::memset(main, 0, 40);
    aux[0] = 0x3F; main[0] = 0xFF; aux[1] = 0x80; main[1] = 0x80;
    rig.putRow(3, aux, main);

    rig.disp.render(rig.mem);

    const uint32_t grey1 = g_pal[5], white = g_pal[15], black = g_pal[0];
    const uint32_t mblue = g_pal[6], aqua = g_pal[14];

    { const uint32_t* r = rig.row(0);
      for (int d = 0; d < 4; ++d)   assert(r[d] == grey1);
      for (int d = 4; d < 8; ++d)   assert(r[d] == black);
      for (int d = 8; d < 12; ++d)  assert(r[d] == white);
      for (int d = 12; d < 16; ++d) assert(r[d] == mblue); }
    { const uint32_t* r = rig.row(1);
      for (int d = 0; d < 4; ++d)   assert(r[d] == white);
      for (int d = 4; d < 7; ++d)   assert(r[d] == aqua);
      assert(r[7] == black);                               // the cut
      assert(r[8] == white && r[9] == white);
      for (int d = 10; d < 14; ++d) assert(r[d] == black); }
    { const uint32_t* r = rig.row(2);
      for (int d = 0; d < 6; ++d)   assert(r[d] == black);
      assert(r[6] == white);
      assert(r[7] == white);                               // repeat of dot 6
      for (int d = 8; d < 12; ++d)  assert(r[d] == white);
      for (int d = 12; d < 16; ++d) assert(r[d] == mblue); }
    { const uint32_t* r = rig.row(3);
      for (int d = 0; d < 6; ++d)   assert(r[d] == white);
      assert(r[6] == black);
      assert(r[7] == black);                               // repeat of dot 6 (0)
      for (int d = 8; d < 12; ++d)  assert(r[d] == white); }
    std::printf("  Mixed DHGR boundaries: aligned / colour->BW cut / BW->colour repeat (1 and 0)\n");
}

// ── 3. COL140: per-cell path == the MAME 28-bit window it replaced ────────
void testCol140Unchanged()
{
    Rig rig(Variant::Feline);
    rig.dhgrOn();
    assert(rig.card.currentMode() == Mode::COL140);
    uint32_t seed = 0x140140u;
    uint8_t aux[192][40], main[192][40];
    for (int y = 0; y < 192; ++y) {
        for (int c = 0; c < 40; ++c) {
            aux[y][c]  = static_cast<uint8_t>(lcg(seed) >> 24);
            main[y][c] = static_cast<uint8_t>(lcg(seed) >> 24);
        }
        rig.putRow(y, aux[y], main[y]);
    }
    rig.disp.render(rig.mem);
    for (int y = 0; y < 192; ++y) {
        uint32_t want[560], want2[560];
        mameCol140Row(aux[y], main[y], want);
        awDhgrRow(aux[y], main[y], want2, /*mix=*/false, false);
        assert(compareRow(rig.row(y), want, "col140-mame", y) == 0);
        assert(compareRow(rig.row(y), want2, "col140-applewin", y) == 0);
    }
    std::printf("  COL140: 192 rows == MAME dhgr_update == AppleWin (no-mix)\n");
}

// ── 4. Variant fallbacks ──────────────────────────────────────────────────
void testFallbacks()
{
    using D = LeChatMauveCard::DhgrMode;
    LeChatMauveCard feline(7, Variant::Feline), iic(7, Variant::IIcAdapter);
    LeChatMauveCard eve(7, Variant::Eve), v7(7, Variant::Video7);
    for (auto* c : { &feline, &iic, &eve, &v7 }) c->overrideMode(Mode::Chunky160);
    assert(feline.dhgrMode() == D::COL140 && iic.dhgrMode() == D::COL140);
    assert(eve.dhgrMode() == D::COL140);
    assert(v7.dhgrMode() == D::Chunky160);
    for (auto* c : { &feline, &iic, &eve, &v7 }) c->overrideMode(Mode::Mixed);
    assert(feline.dhgrMode() == D::Mixed && iic.dhgrMode() == D::Mixed);
    assert(eve.dhgrMode() == D::COL140);           // "la carte Eve n'est pas compatible"
    assert(v7.dhgrMode() == D::Mixed);
    for (auto* c : { &feline, &iic, &eve, &v7 }) c->overrideMode(Mode::BW560);
    for (auto* c : { &feline, &iic, &v7 }) assert(c->dhgrMode() == D::BW560);
    // The Eve follows the latch at HR 000 only while ENHRCPREG is off ([A]
    // AppleWin #764 with the AppleColor demo, switches at power-on); with it
    // on — Purplesoft's AN3-off modes — table IX-1 rules ([C] `& GR 6`).
    assert(eve.dhgrMode() == D::BW560);
    eve.setEveSwitch(LeChatMauveCard::ENHRCPREG, true);
    assert(eve.dhgrMode() == D::COL140);

    // The picture agrees: a Féline with the latch at 160 renders COL140.
    Rig rig(Variant::Feline);
    rig.dhgrOn();
    uint8_t aux[40], main[40];
    uint32_t seed = 0x160u;
    for (int c = 0; c < 40; ++c) { aux[c] = static_cast<uint8_t>(lcg(seed) >> 24); main[c] = static_cast<uint8_t>(lcg(seed) >> 24); }
    rig.putRow(0, aux, main);
    rig.card.overrideMode(Mode::Chunky160);
    rig.disp.render(rig.mem);
    uint32_t want[560];
    mameCol140Row(aux, main, want);
    assert(compareRow(rig.row(0), want, "feline-160-fallback", 0) == 0);
    std::printf("  Fallbacks: Feline/IIc 160->140, Eve mixed->140 and 160->140, Video-7 keeps all four\n");
}

// ── 5. The Eve's three HR switches vs its PLA ─────────────────────────────
// [B] docs/Chat_Mauve_eve_PLA.jed, terms as tools/decode_eve_pla.py prints
// them. Pin roles inferred, wiring partly traced on the board photos
// (docs/chatmauve_plan.md § 3.5.1): I6 / I7 = the dot's two 14 MHz samples a
// and b, I1 / I2 = b of the previous / next dot, I10 / I11 = b two dots away,
// I9 = the 7 MHz phase, I15 = HR1, I0 = HR2, I5 = /HR3; F2 F4 F5 F1 = bits
// 0-3 of the colour number, F0 = gated by the serial dot.
struct PlaTerm { const char* in; const char* out; };
const PlaTerm kEveGraphicsTerms[] = {
    // T10-T29: I12·/I14, single hi-res
    { "/I1 /I2 /I4 I6 I7 /I9 I12 /I14", "F2 F4" },
    { "/I1 /I2 /I4 I6 I7 I9 I12 /I14", "F1 F5" },
    { "/I2 /I4 /I6 I7 /I9 I12 /I14", "F4 F5" },
    { "/I2 /I4 /I6 I7 I9 I12 /I14", "F1 F2" },
    { "I2 /I4 I7 I12 /I14", "F1 F2 F4 F5" },
    { "I1 /I4 I7 I12 /I14", "F1 F2 F4 F5" },
    { "I1 I2 /I4 I5 /I6 /I7 I9 /I11 I12 /I14", "F2 F4" },
    { "I1 I2 /I4 I5 /I6 /I7 I9 /I10 I12 /I14", "F2 F4" },
    { "I1 I2 /I4 I5 /I6 /I7 /I9 /I11 I12 /I14", "F1 F5" },
    { "I1 I2 /I4 I5 /I6 /I7 /I9 /I10 I12 /I14", "F1 F5" },
    { "I2 /I4 I5 I6 /I7 I9 /I11 I12 /I14", "F4 F5" },
    { "I2 /I4 I5 I6 /I7 I9 /I10 I12 /I14", "F4 F5" },
    { "I2 /I4 I5 I6 /I7 /I9 /I11 I12 /I14", "F1 F2" },
    { "I2 /I4 I5 I6 /I7 /I9 /I10 I12 /I14", "F1 F2" },
    { "I1 I2 /I4 I5 /I6 /I7 I9 I12 /I14 /I15", "F2 F4" },
    { "I1 I2 /I4 I5 /I6 /I7 /I9 I12 /I14 /I15", "F1 F5" },
    { "I2 /I4 I5 I6 /I7 I9 I12 /I14 /I15", "F4 F5" },
    { "I2 /I4 I5 I6 /I7 /I9 I12 /I14 /I15", "F1 F2" },
    { "I0 /I1 /I2 I7 /I10 /I11 I12 /I14", "F1 F2 F4 F5" },
    { "I0 /I4 /I5 I12 /I14 /I15", "F0 F1 F2 F4 F5" },
    // T30-T43: I12·I14, double hi-res
    { "/I0 I1 /I4 I5 I12 I14 /I15", "F4 F6" },
    { "/I0 /I4 I5 I6 I12 I14 /I15", "F5 F6" },
    { "/I0 /I4 I5 I7 I12 I14 /I15", "F1 F6" },
    { "/I0 I3 /I4 I5 I12 I14 /I15", "F2 F6" },
    { "/I0 /I4 I5 /I9 I12 I14 /I15", "F3 F6" },
    { "/I0 I1 /I4 I5 /I6 I12 I14 I15", "F1 F2 F6" },
    { "/I0 /I1 /I4 I5 I6 I12 I14 I15", "F1 F5 F6" },
    { "/I0 I1 /I4 I5 I6 I12 I14 I15", "F1 F2 F4 F5 F6" },
    { "I0 I1 /I4 I5 /I6 I12 I14 /I15", "F2 F4 F5 F6" },
    { "I0 /I1 /I4 I5 I6 I12 I14 /I15", "F1 F2 F4 F6" },
    { "I0 I1 /I4 I5 I6 I12 I14 /I15", "F1 F2 F5 F6" },
    { "/I4 I5 I12 I14", "F6" },
    { "I0 /I4 /I5 I12 I14 /I15", "F0 F1 F2 F4 F5 F6" },
    { "I0 /I4 /I5 I12 I14 I15", "F0 F7" },
};

// The OR of the outputs of every true term, bit n = Fn driven.
unsigned plaOutputs(unsigned in)
{
    struct Term { unsigned care, value, out; };
    static const auto terms = [] {
        std::array<Term, std::size(kEveGraphicsTerms)> t{};
        for (size_t i = 0; i < t.size(); ++i) {
            for (const char* p = kEveGraphicsTerms[i].in; *p;) {
                const bool complement = (*p == '/');
                if (complement) ++p;
                const unsigned bit = 1u << std::strtoul(p + 1, const_cast<char**>(&p), 10);
                t[i].care |= bit;
                if (!complement) t[i].value |= bit;
                while (*p == ' ') ++p;
            }
            for (const char* p = kEveGraphicsTerms[i].out; *p;) {
                t[i].out |= 1u << std::strtoul(p + 1, const_cast<char**>(&p), 10);
                while (*p == ' ') ++p;
            }
        }
        return t;
    }();
    unsigned out = 0;
    for (const Term& t : terms)
        if ((in & t.care) == t.value) out |= t.out;
    return out;
}

unsigned plaColour(unsigned out)
{
    return ((out >> 2) & 1u) | (((out >> 4) & 1u) << 1)
         | (((out >> 5) & 1u) << 2) | (((out >> 1) & 1u) << 3);
}

// HR1 → I15, HR2 → I0, HR3 → /I5 for hr = HR1 | HR2 << 1 | HR3 << 2.
unsigned plaSwitches(int hr)
{
    return ((hr & 1) ? 1u << 15 : 0u) | ((hr & 2) ? 1u : 0u) | ((hr & 4) ? 0u : 1u << 5);
}

void plaHgrRow(const uint8_t main[40], int hr, uint32_t out[560])
{
    // The serial stream at 14 MHz: two samples a dot, a byte with bit 7 set
    // one sample late, its first sample holding the previous byte's last.
    uint8_t s[8 + 560 + 8] = {0};
    int prev = 0;
    for (int c = 0; c < 40; ++c) {
        const int late = main[c] >> 7;
        for (int k = 0; k < 14; ++k) {
            const int src = k - late;
            s[8 + c * 14 + k] = static_cast<uint8_t>(src < 0 ? prev : (main[c] >> (src / 2)) & 1);
        }
        prev = (main[c] >> 6) & 1;
    }
    for (int i = 0; i < 280; ++i) {
        const uint8_t* a = s + 8 + 2 * i;
        const uint8_t* b = a + 1;
        const unsigned in = plaSwitches(hr) | (1u << 12) | ((i & 1) ? 1u << 9 : 0u)
            | (unsigned{a[0]} << 6) | (unsigned{b[0]} << 7) | (unsigned{b[-2]} << 1)
            | (unsigned{b[2]} << 2) | (unsigned{b[-4]} << 10) | (unsigned{b[4]} << 11);
        const unsigned f = plaOutputs(in);
        const unsigned code = ((f & 1u) && !b[0]) ? 0u : plaColour(f);
        out[2 * i] = out[2 * i + 1] = g_pal[code];
    }
}

void testEveSwitchesAgainstPla()
{
    using Sw = LeChatMauveCard::EveSwitch;
    auto setHr = [](LeChatMauveCard& c, int hr) {
        c.setEveSwitch(Sw::HR1, (hr & 1) != 0);
        c.setEveSwitch(Sw::HR2, (hr & 2) != 0);
        c.setEveSwitch(Sw::HR3, (hr & 4) != 0);
    };
    uint32_t seed = 0xE7Eu;
    int bad = 0;
    for (int hr = 0; hr < 8; ++hr) {
        // Single hi-res (AN3 on): every dot of 192 random rows.
        Rig rig(Variant::Eve);
        setHr(rig.card, hr);
        uint8_t rows[192][40], aux[40];
        for (int y = 0; y < 192; ++y) {
            for (int c = 0; c < 40; ++c) {
                rows[y][c] = static_cast<uint8_t>(lcg(seed) >> 24);
                if (y % 3 == 0) rows[y][c] &= static_cast<uint8_t>(lcg(seed) >> 24);
                if (y % 5 == 0) rows[y][c] |= static_cast<uint8_t>(lcg(seed) >> 24) & 0x7F;
            }
            rig.putRow(y, nullptr, rows[y]);
        }
        rig.disp.render(rig.mem);
        const std::string what = "eve-hgr HR1/2/3 bits " + std::to_string(hr);
        for (int y = 0; y < 192; ++y) {
            uint32_t want[560];
            plaHgrRow(rows[y], hr, want);
            if (compareRow(rig.row(y), want, what.c_str(), y)) { ++bad; break; }
        }

        // Double hi-res: the PLA drives no colour and no attribute byte
        // (F7) for any window exactly when the card blanks the screen.
        bool drives = false;
        for (unsigned w = 0; w < 32; ++w) {
            const unsigned in = plaSwitches(hr) | (1u << 12) | (1u << 14)
                | ((w & 1) << 1) | ((w >> 1 & 1) << 3) | ((w >> 2 & 1) << 6)
                | ((w >> 3 & 1) << 7) | ((w >> 4 & 1) << 9);
            const unsigned f = plaOutputs(in);
            drives = drives || plaColour(f) != 0 || (f & (1u << 7));
        }
        Rig d(Variant::Eve);
        d.dhgrOn();
        setHr(d.card, hr);
        if ((d.card.dhgrMode() == LeChatMauveCard::DhgrMode::Blank) == drives) {
            std::printf("MISMATCH eve-dhgr HR1/2/3 bits %d: PLA %s\n", hr, drives ? "draws" : "black");
            ++bad;
        }
        if (!drives) {
            for (int c = 0; c < 40; ++c) aux[c] = rows[0][c] = 0x7F;
            d.putRow(0, aux, rows[0]);
            d.disp.render(d.mem);
            for (int x = 0; x < 560; ++x) assert(d.row(0)[x] == kBlack);
        }
    }
    assert(bad == 0);

    // HRDASH as the manual words it (p. 118): a violet line, 1010101 / 0101010,
    // is dotted — its lit dots violet, every gap black.
    Rig rig(Variant::Eve);
    setHr(rig.card, 4);
    uint8_t line[40];
    for (int c = 0; c < 40; ++c) line[c] = (c & 1) ? 0x2A : 0x55;
    rig.putRow(0, nullptr, line);
    rig.disp.render(rig.mem);
    for (int i = 0; i < 280; ++i)
        assert(rig.row(0)[2 * i] == ((i & 1) ? kBlack : g_pal[3]));
    std::printf("  Eve HR1/HR2/HR3: eight values == the PLA's terms, HGR and DHGR\n");
}

} // namespace

// [A] The Féline's board photos, [B] FR 2 509 560 Fig. 5: seven resistors from
// the four colour-number lines to the three guns (ohms). Lo-res blocks of the
// sixteen codes, on each card.
void testPalettes()
{
    const double ohms[3][4] = {   // [gun][code bit], 0 = no resistor
        { 470, 0, 0, 620 },       // R
        { 0, 0, 560, 820 },       // G
        { 1000, 620, 1500, 0 },   // B
    };
    for (int code = 0; code < 16; ++code) {
        uint32_t want = 0xFF000000u;
        for (int gun = 0; gun < 3; ++gun) {
            double on = 0, all = 0;
            for (int bit = 0; bit < 4; ++bit) {
                if (ohms[gun][bit] == 0) continue;
                all += 1 / ohms[gun][bit];
                if (code >> bit & 1) on += 1 / ohms[gun][bit];
            }
            want |= static_cast<uint32_t>(255 * on / all + 0.5) << (8 * gun);
        }
        assert(kDac[code] == want);
    }
    for (int v = 0; v < LeChatMauveCard::kVariantCount; ++v) {
        Rig rig(static_cast<Variant>(v));
        rig.mem.memRead(0xC056);   // lo-res
        for (int c = 0; c < 16; ++c) rig.mem.memWrite(static_cast<uint16_t>(0x400 + c), static_cast<uint8_t>(c * 0x11));
        rig.disp.render(rig.mem);
        const bool wide = rig.disp.width() == 560;
        for (int c = 0; c < 16; ++c)
            assert(rig.disp.pixels()[c * (wide ? 14 : 7) + 3] == g_pal[c]);
    }
    std::printf("  palettes: the Féline and the RVB Graph from their resistors, the capture elsewhere\n");
}

int main()
{
    std::printf("Le Chat Mauve dot rules:\n");
    testPalettes();
    testHgrLcm();
    testMixedRandom(Variant::Feline, false);
    testMixedRandom(Variant::IIcAdapter, true);
    testMixedRandom(Variant::Video7, false);
    testMixedBoundaries();
    testCol140Unchanged();
    testFallbacks();
    testEveSwitchesAgainstPla();
    std::printf("Le Chat Mauve dot rules: OK\n");
    return 0;
}
