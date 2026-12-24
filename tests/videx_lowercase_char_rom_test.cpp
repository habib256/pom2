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

// The Videx LOWER CASE CHIP (1980) — a character generator that replaced the
// one on a II/II+ motherboard so the machine could display lowercase at all.
//
// POM2 used to decide "has lowercase" from the ROM's SIZE: 2 KB meant no
// lowercase, and a-z was folded to A-Z at render time. That is right for the
// stock generator and exactly wrong for this chip, which is also 2 KB. This
// pins the two things that had to change:
//
//   1. The dump's convention. AppleWin's 2 KB `Apple2_Video.rom` uses bit 7
//      of each byte as the inverse/flash range marker; the catalogued Videx dump
//      also carries it. Only unmarked input uses the offset fallback. Getting this
//      wrong inverts the whole $00-$7F range and is invisible in normal text.
//   2. The lowercase test itself, which comes from the Videx manual (§
//      Discussion of character display): on a stock generator "Characters
//      80 - BF are identical to characters C0 - FF". A chip that adds
//      lowercase breaks that equality.
//
// ROM-gated on both files; SKIPs cleanly without either.

#include "Apple2Display.h"
#include "Memory.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>
#include <fstream>
#include <string>

namespace {

bool exists(const char* p) { std::ifstream f(p, std::ios::binary); return f.good(); }

std::string find(const char* leaf)
{
    const std::string bases[] = { "", "../", "../../" };
    for (const auto& b : bases) {
        const std::string p = b + "roms/" + leaf;
        if (exists(p.c_str())) return p;
    }
    return {};
}

/// The 8 rows of one glyph, as the renderer sees them after normalisation:
/// bit 0 = leftmost, 1 = lit.
void glyph(const Memory& mem, int idx, uint8_t out[8])
{
    const auto& rom = mem.charRom();
    for (int r = 0; r < 8; ++r)
        out[r] = static_cast<uint8_t>(rom[static_cast<std::size_t>(idx) * 8 + r] & 0x7F);
}

bool sameGlyph(const uint8_t a[8], const uint8_t b[8])
{
    for (int i = 0; i < 8; ++i) if (a[i] != b[i]) return false;
    return true;
}

} // namespace

int main()
{
    // First, on synthetic sets: it runs without the ROM files too.
    // Flash on a //e switches the ROM address between the glyphs $00-$3F and
    // $80-$BF, all eight bits ([B] Sather, Understanding the Apple IIe,
    // p. 8-13): it inverts nothing. A 2 KB part still inverts its own dots.
    {
        auto cellRow = [](std::size_t size, uint8_t inverse, uint8_t flashing, uint8_t normal, int phase) {
            Memory mem;
            mem.setIIEMode(true);
            std::vector<uint8_t> rom(size, 0xFF);        // a //e part is stored inverted
            rom[0x01 * 8] = inverse;
            rom[0x41 * 8] = flashing;
            rom[0x81 * 8] = normal;
            assert(mem.loadCharRom(rom, "flash", 0) == 1);
            mem.memWrite(0xC00E, 0);                     // ALTCHAR off
            mem.memRead(0xC051);
            mem.writeRamUnchecked(0x0400, 0x41);
            Apple2Display d;
            d.setAuxMemory(mem.auxData());
            d.setHiResMode(Apple2Display::HiResMode::MonoWhite);
            d.setFlashPhaseOverride(phase);
            mem.beginVideoEventFrame();
            d.render(mem);
            unsigned bits = 0;
            for (int x = 0; x < 7; ++x) if (d.pixels()[x] & 0xFFFFFF) bits |= 1u << x;
            return bits;
        };
        // Neither the first glyph nor its complement; never the $41 slot.
        const bool phase0 = cellRow(4096, 0xFE, 0x00, 0xF9, 0) == 0x01u;
        const bool phase1 = cellRow(4096, 0xFE, 0x00, 0xF9, 1) == 0x06u;
        const bool steady = cellRow(4096, 0xFE, 0x00, 0xFE, 1) == 0x01u;   // equal halves: no blink
        const bool twoK = (cellRow(2048, 0, 0x08, 0, 0) ^ cellRow(2048, 0, 0x08, 0, 1)) == 0x7Fu;
        if (!phase0 || !phase1 || !steady || !twoK) {
            std::printf("FAIL: flash phases %d %d, equal halves %d, 2 KB %d\n", phase0, phase1, steady, twoK);
            return 1;
        }
        std::printf("  ok: a //e's flash reads the other glyph, a 2 KB part inverts\n");
    }

    const std::string stock = find("apple2_char.rom");
    const std::string videx = find("Videx Lower Case Chip ROM.bin");
    if (stock.empty() || videx.empty()) {
        std::printf("videx_lowercase_char_rom: SKIP (needs roms/apple2_char.rom "
                    "and \"roms/Videx Lower Case Chip ROM.bin\")\n");
        return 77;   // ctest SKIP_RETURN_CODE
    }

    // ─── The stock generator: no lowercase ───────────────────────────────
    {
        Memory mem;
        assert(mem.loadCharRom(stock.c_str()) == 1);
        assert(mem.charRom().size() == 2048);
        assert(!mem.charRomHasLowercase() &&
               "the stock II/II+ generator has no lowercase glyphs");

        // The manual's invariant, checked directly: $80-$BF == $C0-$FF, so
        // the lowercase slot $E1 repeats whatever sits 0x40 below it — the
        // special-character slot $A1, not the 'A' at $C1. (Getting that pair
        // wrong is an easy mistake: $C1 and $E1 live in the SAME 64-glyph
        // block, so they were never each other's repeat.)
        uint8_t special[8], lower[8];
        glyph(mem, 0xA1, special);
        glyph(mem, 0xE1, lower);
        assert(sameGlyph(special, lower) &&
               "on a stock ROM the 'a' slot repeats the special char at $A1");
        std::printf("  ok: the stock 2 KB generator reports no lowercase\n");

        // And the RENDERER draws what the ROM holds (bug hunt #10): it used
        // to fold a-z onto A-Z, drawing 'A' at $E1 where the 2513 shows the
        // glyph at $21 — the rule this very test asserts one layer down.
        Apple2Display d;
        d.setAuxMemory(mem.auxData());
        d.setHiResMode(Apple2Display::HiResMode::MonoWhite);
        mem.writeRamUnchecked(0x0400, 0xA1);
        mem.writeRamUnchecked(0x0401, 0xC1);
        mem.writeRamUnchecked(0x0402, 0xE1);
        mem.memRead(0xC051); mem.memRead(0xC054); mem.memRead(0xC056);
        for (int i = 0; i < 2; ++i) { mem.setCycleCounter(0); mem.beginVideoEventFrame(); d.render(mem); }
        auto cell = [&](int col) {
            std::vector<uint32_t> px;
            for (int y = 0; y < 8; ++y)
                for (int x = col * 7; x < col * 7 + 7; ++x) px.push_back(d.pixels()[y * d.width() + x] & 0xFFFFFF);
            return px;
        };
        assert(cell(2) == cell(0) && "$E1 must render as the glyph the ROM holds at $A1");
        assert(cell(2) != cell(1) && "$E1 must not be folded onto the 'A' at $C1");
        std::printf("  ok: the renderer draws the ROM's own glyph at $E1\n");
    }

    // A programmable IIe generator can draw different shapes in alternate
    // slot $7F and normal slot $FF. Check both through the text painter.
    {
        Memory mem;
        mem.setIIEMode(true);
        std::vector<uint8_t> rom(4096, 0xFF);
        rom[0x7F * 8] = 0xFE;               // one lit dot on raster zero
        assert(mem.loadCharRom(rom, "alternate-glyph", 0) == 1);
        mem.memWrite(0xC00F, 0);
        mem.writeRamUnchecked(0x0400, 0x7F);
        mem.writeRamUnchecked(0x0401, 0xFF);
        Apple2Display d;
        d.setAuxMemory(mem.auxData());
        d.setHiResMode(Apple2Display::HiResMode::MonoWhite);
        mem.memRead(0xC051);
        mem.beginVideoEventFrame();
        d.render(mem);
        const auto* pixels = d.pixels();
        assert((pixels[0] & 0xFFFFFF) != 0);
        assert((pixels[1] & 0xFFFFFF) == 0 && (pixels[7] & 0xFFFFFF) == 0);
    }

    // ─── The Videx chip: 2 KB, and lowercase ─────────────────────────────
    {
        Memory mem;
        assert(mem.loadCharRom(videx.c_str()) == 1);
        assert(mem.charRom().size() == 2048);
        assert(mem.charRomHasLowercase() &&
               "the Videx chip is 2 KB AND has lowercase — the whole point");

        uint8_t special[8], a[8], A[8];
        glyph(mem, 0xA1, special);
        glyph(mem, 0xE1, a);
        glyph(mem, 0xC1, A);
        assert(!sameGlyph(special, a) &&
               "the 'a' slot must no longer repeat $A1 — that IS the chip");

        // And it really is an 'a': no ascender, where 'A' has an apex on the
        // top row. Checked structurally rather than against a golden bitmap,
        // which would only restate the ROM back to itself.
        assert(a[0] == 0 && a[1] == 0 && "lowercase 'a' has no ascender");
        assert(A[0] != 0 || A[1] != 0);
        std::printf("  ok: the Videx chip is 2 KB and reports lowercase\n");
    }

    // ─── The convention: bit ordering survived normalisation ─────────────
    // 'L' is the cheapest unambiguous asymmetry: a vertical stroke on the
    // LEFT and a foot along the bottom. If the low-7-bit reversal were wrong
    // for this dump every glyph would render mirrored — and 'A', 'B' and 'a'
    // are all too symmetric to notice.
    {
        Memory mem;
        assert(mem.loadCharRom(videx.c_str()) == 1);
        uint8_t L[8];
        glyph(mem, 0xCC, L);       // 'L' in the normal range
        int stem = 0, footWidth = 0;
        for (int r = 0; r < 6; ++r) if (L[r] & 0x02) stem++;
        for (int b = 0; b < 7; ++b) if (L[6] & (1 << b)) footWidth++;
        assert(stem == 6 && "'L' has a stem down the left, not the right");
        assert((L[0] & 0x40) == 0 && "...and it must not touch the right edge");
        assert(footWidth >= 4 && "'L' has a foot along the bottom row");
        std::printf("  ok: bit order survives normalisation ('L' is not mirrored)\n");
    }

    std::printf("OK videx_lowercase_char_rom\n");
    return 0;
}
