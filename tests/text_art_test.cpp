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

// text_art — the Text editor's model, with no ImGui, no host and no ROM
// (textpaint/TextPageModel.h, textpaint/TextArt.{h,cpp}):
//
//   §1  the page: cell -> offset on the row table, 80 columns aux-left, and
//       the SCREEN HOLES — 960 cells + 64 holes = the 1 KB page, no cell on
//       a hole (the editor never writes one);
//   §2  ASCII -> screen code per attribute ([B] Apple IIe Technical
//       Reference, display character sets) and back;
//   §3  the flash rule (which codes blink, the second phase = the first
//       inverted) and the codes the converter may use: a ][+ list has no
//       lower case, a flashing code is never offered (it adds no shape),
//       MouseText only under ALTCHARSET and only on request, normal first;
//   §4  SHAPE matching recovers every allowed glyph from a picture of
//       itself (ported from POM1's ascii_art_smoke §2); on a 64-glyph ][+
//       part the $E0-$FF glyphs (repeats of $A0-$BF) come back as the
//       canonical $A0-$BF codes; and a flashing code's first phase, drawn,
//       comes back as its steady twin;
//   §5  black is a blank page, white the densest glyph (an inverse space:
//       the Apple II draws dark on lit), invert swaps them, empty inputs
//       give a blank page;
//   §6  framing (POM1 §6/§7): zoom, pan, wheel about a point, whole
//       picture, panel fit, shrunk copy;
//   §7  the page bytes: 40 columns, 80 columns aux first, holes untouched;
//       and "copy as text";
//   §8  the file names (textpaint/TextPageFiles.h): a save re-tags with the
//       page's address, an 80-column pair is NAME + NAME.AUX, and a load
//       reads the half BESIDE the one picked — under ITS tag, not the
//       current page's (a page-1 pair picked on page 2 used to load the
//       page-2 pair of the same stem, or fail on a name nobody picked).
//   §9  the Text tool's rules: a national character set's accented letters
//       go to the positions its dump draws them at ([C], TextPageModel.h),
//       an ASCII character a national set redrew is refused, a letter at a
//       lower-case position is never folded onto another letter; the cursor
//       stops PAST the last cell (the page is full, nothing is overwritten),
//       Return on the last row stays, a first key with no cursor lands under
//       the mouse, else where the cursor was; and the page on the screen
//       (open on it, say when it is not the one edited, a card's picture
//       included); which national set a generator is, from its glyphs at
//       the nine positions; a key that wrote nothing starts no typing run.
//
// The glyphs are SYNTHETIC — a stand-in generator built here with the
// //e's layout (inverse codes the complement of their normal twin) and a
// ][+-style first flash phase (the normal look; a //e's is the inverse
// one — either way the flash rule is the same XOR), because a ctest may not need
// a ROM dump.

#include "textpaint/TextArt.h"
#include "textpaint/TextPageModel.h"
#include "textpaint/TextPageFiles.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

namespace tp = textpaint;
namespace ta = textpaint::art;

namespace {

int failures = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

/// A random-looking 7 x 7 shape for `seed`, its 8th row blank like a real
/// glyph's; seed 0x20 (space) is blank.
std::array<uint8_t, tp::kCellH> shape(unsigned seed)
{
    std::array<uint8_t, tp::kCellH> r{};
    if (seed == 0x20) return r;
    uint32_t s = seed * 2654435761u + 12345u;
    for (int i = 0; i < 7; ++i) {
        s = s * 1103515245u + 12345u;
        r[static_cast<std::size_t>(i)] = static_cast<uint8_t>((s >> 16) & 0x7F);
    }
    return r;
}

std::array<uint8_t, tp::kCellH> inverted(std::array<uint8_t, tp::kCellH> r)
{
    for (uint8_t& b : r) b = static_cast<uint8_t>(~b & 0x7F);
    return r;
}

/// A generator laid out like a //e's (primary or alternate set).
tp::GlyphRows makeGlyphs(bool alt, bool lowercase, bool mouseText)
{
    tp::GlyphRows g{};
    auto upper6 = [](unsigned v) { return v < 0x20 ? v + 0x40 : v; };
    for (unsigned code = 0; code < 256; ++code) {
        std::array<uint8_t, tp::kCellH> rows;
        if (code >= 0x80) {
            unsigned v = code & 0x7F;
            if (v < 0x20) v += 0x40;
            if (v >= 0x60 && !lowercase) v -= 0x40;
            rows = shape(v);
        } else if (code < 0x40) {
            rows = inverted(shape(upper6(code)));
        } else if (alt && code < 0x60) {
            rows = mouseText ? shape(code + 0x100) : inverted(shape(code));
        } else if (alt) {
            rows = inverted(shape(lowercase ? code : code - 0x40));
        } else {
            rows = shape(upper6(code & 0x3F));   // flashing, first phase
        }
        g[code] = rows;
    }
    return g;
}

/// A 280 x 192 (or 560 x 192) picture that IS the dot grid: `codes`'s
/// glyphs drawn cell after cell, the rest black.
ta::Grey pictureOf(const tp::GlyphRows& g, const std::vector<uint8_t>& codes, int cols)
{
    ta::Grey pic;
    pic.w = cols * tp::kCellW;
    pic.h = tp::kRows * tp::kCellH;
    pic.px.assign(static_cast<std::size_t>(pic.w) * static_cast<std::size_t>(pic.h), 0.0f);
    for (std::size_t i = 0; i < codes.size(); ++i) {
        const int col = static_cast<int>(i) % cols, row = static_cast<int>(i) / cols;
        for (int y = 0; y < tp::kCellH; ++y)
            for (int x = 0; x < tp::kCellW; ++x)
                if ((g[codes[i]][static_cast<std::size_t>(y)] >> x) & 1)
                    pic.px[static_cast<std::size_t>((row * tp::kCellH + y) * pic.w + col * tp::kCellW + x)] = 1.0f;
    }
    return pic;
}

ta::Grey flat(float v, int w = 280, int h = 192)
{
    ta::Grey g;
    g.w = w; g.h = h;
    g.px.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), v);
    return g;
}

bool has(const std::vector<uint8_t>& v, int code)
{
    return std::find(v.begin(), v.end(), static_cast<uint8_t>(code)) != v.end();
}

bool anyIn(const std::vector<uint8_t>& v, int from, int to)
{
    for (uint8_t c : v) if (c >= from && c < to) return true;
    return false;
}

void testPage()
{
    CHECK(tp::cellOffset(0, 0) == 0x000);
    CHECK(tp::cellOffset(0, 1) == 0x080);
    CHECK(tp::cellOffset(0, 8) == 0x028);
    CHECK(tp::cellOffset(0, 16) == 0x050);
    CHECK(tp::cellOffset(39, 23) == 0x3F7);          // the last visible byte
    CHECK(tp::cellOffset(40, 0) == -1 && tp::cellOffset(0, 24) == -1 && tp::cellOffset(-1, 0) == -1);
    CHECK(tp::isScreenHole(0x078) && tp::isScreenHole(0x07F) && tp::isScreenHole(0x0F8));
    CHECK(tp::isScreenHole(0x3F8) && tp::isScreenHole(0x3FF));
    CHECK(!tp::isScreenHole(0x077) && !tp::isScreenHole(0x080) && !tp::isScreenHole(0x3F7));
    CHECK(tp::everyByteIsACellOrAHole());
    int holes = 0;
    for (int off = 0; off < tp::kPageBytes; ++off) holes += tp::isScreenHole(off);
    CHECK(holes == 64);
    // 80 columns: even cells in the aux half (first), odd ones in main.
    CHECK(tp::cellBufferOffset(0, 0, 80) == 0x000);
    CHECK(tp::cellBufferOffset(1, 0, 80) == 0x400);
    CHECK(tp::cellBufferOffset(78, 23, 80) == 0x3F7);
    CHECK(tp::cellBufferOffset(79, 23, 80) == 0x400 + 0x3F7);
    CHECK(tp::cellBufferOffset(80, 0, 80) == -1);
    CHECK(tp::cellBufferOffset(5, 3, 40) == tp::cellOffset(5, 3));
    // No 80-column cell is a hole either, in either half.
    for (int r = 0; r < tp::kRows; ++r)
        for (int x = 0; x < 80; ++x)
            CHECK(!tp::isScreenHole(tp::cellBufferOffset(x, r, 80) & 0x3FF));
    CHECK(tp::pageBase(false) == 0x0400 && tp::pageBase(true) == 0x0800);
}

void testScreenCodes()
{
    using tp::Attr;
    // Normal: ASCII | $80; lower case only where the set has it.
    CHECK(tp::screenCode('A', Attr::Normal, false, true) == 0xC1);
    CHECK(tp::screenCode(' ', Attr::Normal, false, false) == 0xA0);
    CHECK(tp::screenCode('1', Attr::Normal, false, false) == 0xB1);
    CHECK(tp::screenCode('a', Attr::Normal, false, true) == 0xE1);
    CHECK(tp::screenCode('a', Attr::Normal, false, false) == 0xC1);
    // Inverse: $00-$3F; inverse lower case only in the alternate set.
    CHECK(tp::screenCode('A', Attr::Inverse, false, true) == 0x01);
    CHECK(tp::screenCode('@', Attr::Inverse, false, true) == 0x00);
    CHECK(tp::screenCode('1', Attr::Inverse, false, true) == 0x31);
    CHECK(tp::screenCode('a', Attr::Inverse, true, true) == 0x61);
    CHECK(tp::screenCode('a', Attr::Inverse, false, true) == 0x01);
    // Flash: $40-$7F, primary set only.
    CHECK(tp::screenCode('A', Attr::Flash, false, true) == 0x41);
    CHECK(tp::screenCode(' ', Attr::Flash, false, true) == 0x60);
    CHECK(tp::screenCode('A', Attr::Flash, true, true) == -1);
    // MouseText: $40-$5F under ALTCHARSET, indexed by the capital.
    CHECK(tp::screenCode('A', Attr::MouseText, true, true) == 0x41);
    CHECK(tp::screenCode('_', Attr::MouseText, true, true) == 0x5F);
    CHECK(tp::screenCode('A', Attr::MouseText, false, true) == -1);
    CHECK(tp::screenCode('1', Attr::MouseText, true, true) == -1);
    CHECK(tp::screenCode(0x1F, Attr::Normal, false, true) == -1);
    CHECK(tp::screenCode(0x7F, Attr::Normal, false, true) == -1);
    // And back: every printable character in every attribute it has.
    for (int alt = 0; alt < 2; ++alt)
        for (unsigned ch = 0x20; ch <= 0x7E; ++ch)
            for (Attr a : {Attr::Normal, Attr::Inverse, Attr::Flash, Attr::MouseText}) {
                const int code = tp::screenCode(ch, a, alt != 0, true);
                if (code < 0) continue;
                const tp::ScreenChar s = tp::decodeScreenCode(static_cast<uint8_t>(code), alt != 0, true);
                CHECK(s.attr == a);
                const bool lowerFolded = ch >= 0x60 && (a == Attr::Flash || a == Attr::MouseText ||
                                                        (a == Attr::Inverse && !alt));
                CHECK(static_cast<unsigned char>(s.ascii) == (lowerFolded ? ch - 0x20 : ch));
            }
    // A 64-glyph part shows $E1 as '!' (the code's low six bits).
    CHECK(tp::decodeScreenCode(0xE1, false, false).ascii == '!');
    CHECK(tp::decodeScreenCode(0x81, false, true).ascii == 'A');
    CHECK(tp::decodeScreenCode(0x61, false, true).attr == Attr::Flash);
    CHECK(tp::decodeScreenCode(0x61, false, true).ascii == '!');
}

void testAllowedCodes()
{
    const tp::CharSet iiPlus{false, false, false};
    const tp::CharSet iie{true, true, false};
    const tp::CharSet iieEnh{true, true, true};
    const tp::CodeFilter def;

    auto plus = tp::allowedCodes(iiPlus, false, def);
    CHECK(!anyIn(plus, 0xE0, 0x100));          // no lower case on a ][+
    CHECK(!anyIn(plus, 0x40, 0x80));           // no flashing code, ever
    CHECK(has(plus, 0xC1) && has(plus, 0x01) && has(plus, 0xA0));
    CHECK(!anyIn(plus, 0x80, 0xA0));           // $80-$9F repeat $C0-$DF
    CHECK(plus.front() == 0xA0);               // normal codes first
    // ALTCHARSET means nothing to a part without an alternate set.
    CHECK(tp::allowedCodes(iiPlus, true, def) == plus);
    // Every list: no flashing code, whatever the set and the options —
    // a flashing code adds no shape (its first phase is a steady twin).
    for (const tp::CharSet& cs : {iiPlus, iie, iieEnh})
        for (int alt = 0; alt < 2; ++alt)
            for (int inv = 0; inv < 2; ++inv) {
                tp::CodeFilter f = def;
                f.inverse = inv != 0;
                f.mouseText = true;
                for (uint8_t c : tp::allowedCodes(cs, alt != 0, f))
                    CHECK(!tp::codeFlashes(c, alt != 0, cs.altSet));
            }

    auto e = tp::allowedCodes(iie, false, def);
    CHECK(has(e, 0xE1) && !anyIn(e, 0x40, 0x80));
    auto eAlt = tp::allowedCodes(iie, true, def);
    CHECK(has(eAlt, 0x61) && !anyIn(eAlt, 0x40, 0x60));   // no MouseText on the 1983 part
    tp::CodeFilter mt = def;
    mt.mouseText = true;
    CHECK(!anyIn(tp::allowedCodes(iieEnh, true, def), 0x40, 0x60));   // only on request
    CHECK(has(tp::allowedCodes(iieEnh, true, mt), 0x40));
    CHECK(!anyIn(tp::allowedCodes(iieEnh, false, mt), 0x40, 0x80));   // MouseText needs ALTCHARSET
    tp::CodeFilter upper = def;
    upper.upperOnly = true;
    auto up = tp::allowedCodes(iie, true, upper);
    CHECK(!anyIn(up, 0xE0, 0x100) && !anyIn(up, 0x60, 0x80));
    tp::CodeFilter noInv = def;
    noInv.inverse = false;
    CHECK(!anyIn(tp::allowedCodes(iie, true, noInv), 0x00, 0x80));

    // The flash rule: $40-$7F of the primary set (or of a part with no
    // alternate set) show their first phase, then the glyph at $80-$BF on a
    // //e part, the same dots inverted on a ][+ one.
    const tp::GlyphRows prim = makeGlyphs(false, true, false);
    CHECK(tp::codeFlashes(0x41, false, true) && tp::codeFlashes(0x7F, false, true));
    CHECK(!tp::codeFlashes(0x41, true, true));          // MouseText under ALTCHARSET
    CHECK(tp::codeFlashes(0x41, true, false));          // a ][+: no alternate set
    CHECK(!tp::codeFlashes(0x3F, false, true) && !tp::codeFlashes(0x80, false, true));
    CHECK(tp::shownGlyph(prim, 0x41, false, true, false) == prim[0x41]);
    CHECK(tp::shownGlyph(prim, 0x41, false, true, true) == prim[0x81]);
    const auto second = tp::shownGlyph(prim, 0x41, false, false, true);   // a ][+ part
    for (int r = 0; r < tp::kCellH; ++r)
        CHECK(second[static_cast<std::size_t>(r)] == ((prim[0x41][static_cast<std::size_t>(r)] ^ 0x7F) & 0x7F));
    CHECK(tp::shownGlyph(prim, 0xC1, false, true, true) == prim[0xC1]);   // normal: steady
    CHECK(tp::shownGlyph(prim, 0x01, false, true, true) == prim[0x01]);   // inverse: steady
    // Its second phase is the inverse twin: flashing 'A' = inverse 'A'.
    CHECK(second == prim[0x01]);

    // MouseText is read off the alternate set.
    CHECK(tp::hasMouseText(makeGlyphs(true, true, true)));
    CHECK(!tp::hasMouseText(makeGlyphs(true, true, false)));
}

void testShapes()
{
    const tp::GlyphRows alt = makeGlyphs(true, true, true);
    tp::CodeFilter all;
    all.mouseText = true;
    const auto codes = tp::allowedCodes({true, true, true}, true, all);
    ta::Params p;
    p.mode = ta::Mode::Shape;
    p.dither = false;
    p.framing.aspect = 0.0f;   // the picture IS the dot grid: no 4:3 crop
    for (int cols : {40, 80}) {
        p.cols = cols;
        const ta::Art art = ta::convert(pictureOf(alt, codes, cols), alt, codes, p);
        CHECK(art.cols == cols && art.codes.size() == static_cast<std::size_t>(cols) * tp::kRows);
        int wrong = 0;
        for (std::size_t i = 0; i < codes.size(); ++i)
            if (art.codes[i] != codes[i]) {
                if (wrong < 5) std::printf("  cols %d: code $%02X came back as $%02X\n", cols, codes[i], art.codes[i]);
                ++wrong;
            }
        CHECK(wrong == 0);
    }

    // A 64-glyph ][+ part: its $E0-$FF draw the $A0-$BF glyphs again. A
    // picture of them converts to the CANONICAL codes $A0-$BF, code for code
    // — fails if the list offered $E0-$FF, or put a repeat before its twin.
    const tp::GlyphRows plusGlyphs = makeGlyphs(false, false, false);
    std::vector<uint8_t> repeats;
    for (int c = 0xE0; c < 0x100; ++c) repeats.push_back(static_cast<uint8_t>(c));
    const auto plus = tp::allowedCodes({false, false, false}, false, tp::CodeFilter{});
    p.cols = 40;
    const ta::Art art = ta::convert(pictureOf(plusGlyphs, repeats, 40), plusGlyphs, plus, p);
    for (std::size_t i = 0; i < repeats.size(); ++i)
        CHECK(art.codes[i] == static_cast<uint8_t>(repeats[i] - 0x40));
    // A flashing code's first phase, drawn, comes back as its steady twin
    // (the //e's inverse, here the ][+-style normal one), never as itself.
    const tp::GlyphRows prim = makeGlyphs(false, true, false);
    const auto iieList = tp::allowedCodes({true, true, false}, false, tp::CodeFilter{});
    const ta::Art twins = ta::convert(pictureOf(prim, {0x41, 0x61}, 40), prim, iieList, p);
    CHECK(twins.codes[0] == 0xC1 && twins.codes[1] == 0xA1);
    std::vector<uint8_t> lower;
    for (int c = 0xE0; c < 0x100; ++c) lower.push_back(static_cast<uint8_t>(c));
    // The same picture with a //e list finds them.
    const auto iie = tp::allowedCodes({true, true, false}, false, tp::CodeFilter{});
    const ta::Art back = ta::convert(pictureOf(prim, lower, 40), prim, iie, p);
    CHECK(back.codes[1] == 0xE1);
    // Dithered and density runs stay inside the list too.
    p.dither = true;
    for (ta::Mode m : {ta::Mode::Shape, ta::Mode::Density}) {
        p.mode = m;
        const ta::Art d = ta::convert(pictureOf(prim, lower, 40), prim, plus, p);
        for (uint8_t c : d.codes) CHECK(has(plus, c));
    }
}

void testTones()
{
    const tp::GlyphRows g = makeGlyphs(false, true, false);
    const auto codes = tp::allowedCodes({true, true, false}, false, tp::CodeFilter{});
    ta::Params p;
    p.dither = false;
    for (ta::Mode m : {ta::Mode::Shape, ta::Mode::Density}) {
        p.mode = m;
        p.invert = false;
        const ta::Art black = ta::convert(flat(0.0f), g, codes, p);
        const ta::Art white = ta::convert(flat(1.0f), g, codes, p);
        p.invert = true;
        const ta::Art inv = ta::convert(flat(0.0f), g, codes, p);
        CHECK(std::all_of(black.codes.begin(), black.codes.end(), [](uint8_t c) { return c == tp::kBlank; }));
        // White: the inverse space, every dot lit — dark-on-lit is allowed.
        CHECK(white.at(0, 0) == 0x20 && ta::litDots(g, 0x20) == tp::kCellW * tp::kCellH);
        CHECK(white.at(39, 23) == 0x20);      // all 40 columns of the last row
        CHECK(inv.at(5, 5) == white.at(5, 5));
    }
    // Without the inverse glyphs, white is the densest NORMAL glyph.
    tp::CodeFilter noInv;
    noInv.inverse = false;
    p = ta::Params{};
    p.dither = false;
    p.mode = ta::Mode::Density;
    const ta::Art white = ta::convert(flat(1.0f), g, tp::allowedCodes({true, true, false}, false, noInv), p);
    CHECK(white.at(0, 0) >= 0xA0);
    // Empty inputs: a blank page, not a crash.
    const ta::Art none = ta::convert(ta::Grey{}, g, codes, ta::Params{});
    CHECK(none.at(0, 0) == tp::kBlank && none.codes.size() == 960u);
    const ta::Art noCodes = ta::convert(flat(1.0f), g, {}, ta::Params{});
    CHECK(noCodes.at(0, 0) == tp::kBlank);
    // A gradient in density mode: darker glyphs on the left.
    ta::Grey ramp = flat(0.0f);
    for (int y = 0; y < ramp.h; ++y)
        for (int x = 0; x < ramp.w; ++x)
            ramp.px[static_cast<std::size_t>(y * ramp.w + x)] = static_cast<float>(x) / (ramp.w - 1);
    const ta::Art grad = ta::convert(ramp, g, codes, p);
    CHECK(ta::litDots(g, grad.at(0, 10)) < ta::litDots(g, grad.at(39, 10)));
    // greyFromRgba: luminance, transparency is black.
    const uint8_t px[8] = {255, 255, 255, 255, 255, 255, 255, 0};
    const ta::Grey two = ta::greyFromRgba(px, 2, 1);
    CHECK(two.w == 2 && two.px[0] > 0.99f && two.px[1] == 0.0f);
    CHECK(ta::greyFromRgba(nullptr, 2, 2).px.empty());

    // The sparsest glyph is a solid row. The next one has more lit dots,
    // spread over the cell, so it scores lower against black in shape mode.
    tp::GlyphRows custom{};
    custom[0xC1][0] = 0x7F;
    for (int row = 1; row < 8; row += 2) custom[0xC2][row] = 0x11;
    const auto empty = ta::convert({}, custom, {0xC2, 0xC1}, {});
    CHECK(std::all_of(empty.codes.begin(), empty.codes.end(), [](uint8_t code) { return code == 0xC1; }));
}

bool closeTo(double a, double b) { return a - b < 1e-3 && b - a < 1e-3; }
bool same(const ta::FrameRect& r, double x, double y, double w, double h)
{
    return closeTo(r.x, x) && closeTo(r.y, y) && closeTo(r.w, w) && closeTo(r.h, h);
}

void testFraming()
{
    using ta::Framing;
    CHECK(same(ta::frameRect(800, 600, Framing{}), 0, 0, 800, 600));
    CHECK(same(ta::frameRect(1600, 600, Framing{}), 400, 0, 800, 600));
    CHECK(same(ta::frameRect(800, 600, Framing{2.0f, 0.25f, 0.25f}), 0, 0, 400, 300));
    CHECK(same(ta::frameRect(800, 600, Framing{0.5f, 0.5f, 0.5f}), -400, -300, 1600, 1200));
    CHECK(same(ta::frameRect(800, 600, Framing{100.0f, 9.0f, -3.0f}), 775, -18.75, 50, 37.5));
    CHECK(ta::frameRect(0, 10, Framing{}).w == 0);

    const Framing base;
    const Framing half = ta::framingFor(800, 600, base, 400, 300, 400);
    CHECK(same(ta::frameRect(800, 600, ta::panFrame(800, 600, half, 100, -50)), 300, 100, 400, 300));
    CHECK(same(ta::frameRect(800, 600, ta::panFrame(800, 600, half, 5000, 0)), 600, 150, 400, 300));
    const Framing z = ta::zoomFrameAbout(800, 600, base, 2.0, 200, 150);
    CHECK(same(ta::frameRect(800, 600, z), 100, 75, 400, 300));
    CHECK(same(ta::frameRect(800, 600, ta::centreFrameOn(800, 600, half, 600, 450)), 400, 300, 400, 300));
    CHECK(same(ta::frameRect(1600, 600, ta::fitWholePicture(1600, 600, base)), 0, -300, 1600, 1200));
    const ta::View v = ta::fitView(800, 600, ta::frameRect(800, 600, base), 420, 320, 10);
    CHECK(closeTo(v.scale, 0.5) && closeTo(v.originX, 10) && closeTo(v.originY, 10));
    CHECK(closeTo(v.toPictureX(v.toPanelX(123.0)), 123.0));

    // A white left half: zoomed on it -> ink; on the black half -> blank.
    ta::Grey halfPic = flat(0.0f, 400, 300);
    for (int y = 0; y < halfPic.h; ++y)
        for (int x = 0; x < halfPic.w / 2; ++x) halfPic.px[static_cast<std::size_t>(y * halfPic.w + x)] = 1.0f;
    const tp::GlyphRows g = makeGlyphs(false, true, false);
    const auto codes = tp::allowedCodes({true, true, false}, false, tp::CodeFilter{});
    ta::Params p;
    p.mode = ta::Mode::Density;
    p.dither = false;
    p.framing = Framing{2.0f, 0.25f, 0.5f};
    CHECK(ta::convert(halfPic, g, codes, p).at(20, 12) != tp::kBlank);
    p.framing = Framing{2.0f, 0.75f, 0.5f};
    CHECK(ta::convert(halfPic, g, codes, p).at(20, 12) == tp::kBlank);

    std::vector<uint8_t> img(4 * 4 * 4, 0);
    for (int i = 0; i < 16; ++i) {
        img[static_cast<std::size_t>(i) * 4] = static_cast<uint8_t>((i % 4) < 2 ? 0 : 200);
        img[static_cast<std::size_t>(i) * 4 + 3] = 255;
    }
    const ta::Rgba keep = ta::shrinkToFit(img.data(), 4, 4, 4);
    CHECK(keep.w == 4 && keep.h == 4 && keep.px == img);
    const ta::Rgba small = ta::shrinkToFit(img.data(), 4, 4, 2);
    CHECK(small.w == 2 && small.h == 2 && small.px[0] == 0 && small.px[4] == 200 && small.px[3] == 255);
    CHECK(ta::shrinkToFit(nullptr, 4, 4, 2).w == 0);

    const uint8_t transparentBlue[] = {255, 0, 0, 255, 0, 0, 255, 0};
    const auto noFringe = ta::shrinkToFit(transparentBlue, 2, 1, 1);
    CHECK(noFringe.px == std::vector<uint8_t>({255, 0, 0, 128}));
    const uint8_t middleWhite[] = {0, 0, 0, 255, 255, 255, 255, 255, 0, 0, 0, 255};
    const auto symmetric = ta::shrinkToFit(middleWhite, 3, 1, 2);
    CHECK(symmetric.px == std::vector<uint8_t>({85, 85, 85, 255, 85, 85, 85, 255}));
}

void testPageBytes()
{
    ta::Art a;
    a.cols = 40;
    a.codes.assign(960, tp::kBlank);
    a.codes[0] = 0xC1;                 // 'A' at (0, 0)
    a.codes[23 * 40 + 39] = 0x01;      // inverse 'A' at (39, 23)
    std::vector<uint8_t> page = ta::toPage(a, 0x55);
    CHECK(page.size() == 0x400u && page[0] == 0xC1 && page[0x3F7] == 0x01);
    CHECK(page[0x78] == 0x55 && page[0x3FF] == 0x55);   // holes keep their filler
    CHECK(ta::toText(a, false, true).substr(0, 2) == "A\n");
    a.codes[1] = 0xFF;                 // DEL: a checkerboard, never a raw $7F
    const std::string withDel = ta::toText(a, false, true);
    CHECK(withDel.find('\x7F') == std::string::npos && withDel.substr(0, 3) == "A#\n");

    ta::Art w;
    w.cols = 80;
    w.codes.assign(80 * 24, tp::kBlank);
    w.codes[0] = 0xC1;                 // x 0: aux
    w.codes[1] = 0xC2;                 // x 1: main
    page = ta::toPage(w);
    CHECK(page.size() == 0x800u && page[0] == 0xC1 && page[0x400] == 0xC2);
    CHECK(page[0x78] == 0 && page[0x478] == 0);
}

void testPictureBoundaries()
{
    const ta::Framing base;
    const auto panorama = ta::frameRect(1600, 100, ta::fitWholePicture(1600, 100, base));
    const auto portrait = ta::frameRect(100, 1600, ta::fitWholePicture(100, 1600, base));
    CHECK(panorama.w >= 1600 && closeTo(panorama.x, 0));
    CHECK(portrait.h >= 1600 && closeTo(portrait.y, 0));

    const double nan = std::numeric_limits<double>::quiet_NaN();
    for (const auto& moved : {ta::panFrame(800, 600, base, nan, 20),
                              ta::zoomFrameAbout(800, 600, base, 2, nan, 300)})
        CHECK(same(ta::frameRect(800, 600, moved), 0, 0, 800, 600));

    ta::Art national;
    national.codes.assign(960, tp::kBlank);
    national.codes[0] = 0xFB;
    CHECK(ta::toText(national, false, true, tp::NationalSet::French).substr(0, 3) == u8"é\n");
    CHECK(tp::decodeScreenCode(0x41, true, true, false).attr == tp::Attr::Inverse);
    national.codes[0] = 0x40;
    CHECK(ta::toText(national, true, true, tp::NationalSet::French, false).substr(0, 3) == u8"à\n");
    CHECK(ta::toText(national, true, true, tp::NationalSet::French).substr(0, 2) == "@\n");
}

void testFileNames()
{
    namespace tf = textpaint::files;
    CHECK(tf::pageTag(0x0400) == "#060400" && tf::pageTag(0x0800) == "#060800");
    CHECK(tf::untagged("PIC#060400") == "PIC" && tf::untagged("PIC") == "PIC");
    CHECK(tf::untagged("PIC#06040G") == "PIC#06040G");    // not six hex digits: no tag
    CHECK(tf::endsWithAux("PIC.AUX") && tf::endsWithAux("pic.aux") && !tf::endsWithAux("AUX"));

    // A save: the page's own tag, whatever name it came under.
    const tf::PagePair s = tf::savePair("PIC.AUX#060400", 0x0800);
    CHECK(s.main == "PIC#060800" && s.aux == "PIC.AUX#060800");
    CHECK(tf::savePair("PIC", 0x0400).main == "PIC#060400");
    CHECK(tf::savePair("PIC#060400.bin", 0x0800).main == "PIC#060800");   // nulib2 -ee
    const auto nested = tf::savePair("PIC.AUX.aux#060400", 0x0800);
    CHECK(tf::savePair(nested.main, 0x0800).main == nested.main);

    // A load: the picked file and the one beside it, under the PICKED tag.
    tf::PagePair l = tf::loadPair("PIC#060400");          // picked while on page 2
    CHECK(l.main == "PIC#060400" && l.aux == "PIC.AUX#060400");
    l = tf::loadPair("PIC.AUX#060400");                   // the aux half picked
    CHECK(l.main == "PIC#060400" && l.aux == "PIC.AUX#060400");
    l = tf::loadPair("pic.aux#060800");                   // its case kept
    CHECK(l.main == "pic#060800" && l.aux == "pic.aux#060800");
    l = tf::loadPair("PIC");                              // renamed without a tag
    CHECK(l.main == "PIC" && l.aux == "PIC.AUX");
    const auto matchesMixed = [](const std::string& name) { return name == "PIC.aUx#060400"; };
    CHECK(tf::findAuxSibling(tf::loadPair("PIC#060400").aux, matchesMixed) == "PIC.aUx#060400");
    CHECK(tf::findAuxSibling(tf::loadPair("PIC#060800").aux, matchesMixed) == "PIC.AUX#060800");
}

// §9 — the Text tool.
void testNational()
{
    using tp::Attr;
    using tp::NationalSet;
    using tp::TypeRefusal;
    const NationalSet FR = NationalSet::French, DE = NationalSet::German, UK = NationalSet::UK;

    // Which set a generator is, from the glyphs it draws at the nine
    // positions (TextPageModel.h nationalSetFromGlyphs; the shapes [C] read
    // off the dumps). A generator built from one set's table is that set.
    auto drawn = [](const uint64_t (&shapes)[9]) {
        tp::GlyphRows g{};
        for (int i = 0; i < 9; ++i) {
            const uint64_t v = shapes[i];
            for (int r = 0; r < tp::kCellH; ++r)
                g[tp::detail::kNationalCodes[i]][static_cast<std::size_t>(r)] =
                    static_cast<uint8_t>(v >> (56 - 8 * r));
        }
        return g;
    };
    namespace d = tp::detail;
    const uint64_t us[9] = { d::kUsA3, d::kUsC0, d::kUsDB, d::kUsDC, d::kUsDD,
                             d::kUsFB, d::kUsFC, d::kUsFD, d::kUsFE };
    uint64_t frShapes[9], deShapes[9], deImproved[9], ukShapes[9];
    for (int i = 0; i < 9; ++i) {
        frShapes[i] = d::kNationalShapes[0].shape[i][0];
        deShapes[i] = d::kNationalShapes[1].shape[i][0];
        deImproved[i] = d::kNationalShapes[1].shape[i][1] ? d::kNationalShapes[1].shape[i][1]
                                                           : d::kNationalShapes[1].shape[i][0];
        ukShapes[i] = d::kNationalShapes[2].shape[i][0];
    }
    CHECK(d::kNationalShapes[0].set == FR && d::kNationalShapes[1].set == DE &&
          d::kNationalShapes[2].set == UK);
    CHECK(tp::nationalSetFromGlyphs(drawn(us)) == NationalSet::None);       // the US set
    CHECK(tp::nationalSetFromGlyphs(drawn(frShapes)) == FR);
    CHECK(tp::nationalSetFromGlyphs(drawn(deShapes)) == DE);
    CHECK(tp::nationalSetFromGlyphs(drawn(deImproved)) == DE);              // the other ä ö ü ß
    CHECK(tp::nationalSetFromGlyphs(drawn(ukShapes)) == UK);
    CHECK(tp::nationalSetFromGlyphs(tp::GlyphRows{}) == NationalSet::None);   // a blank generator
    {   // The UK's £ and the French one are different drawings.
        CHECK(ukShapes[0] != frShapes[0]);
        // One unknown shape and the set is no longer recognised: a French
        // generator with a custom @, a UK one whose [ is not the US [.
        uint64_t odd[9];
        std::copy(std::begin(frShapes), std::end(frShapes), odd);
        odd[1] = 0x3C4359555539023Cull;   // ReActive's @
        CHECK(tp::nationalSetFromGlyphs(drawn(odd)) == NationalSet::None);
        std::copy(std::begin(ukShapes), std::end(ukShapes), odd);
        odd[2] = frShapes[2];             // a £ set that also redrew [ : not the UK
        CHECK(tp::nationalSetFromGlyphs(drawn(odd)) == NationalSet::None);
        // Bit 7 of a row is not a dot: masked.
        tp::GlyphRows g = drawn(deShapes);
        for (auto& row : g[0xFB]) row = static_cast<uint8_t>(row | 0x80);
        CHECK(tp::nationalSetFromGlyphs(g) == DE);
    }

    // The nine French positions ([C] the dumps' glyphs, TextPageModel.h).
    struct P { unsigned latin1; int code; };
    const P fr[] = { {0xA3, 0xA3}, {0xE0, 0xC0}, {0xB0, 0xDB}, {0xE7, 0xDC}, {0xA7, 0xDD},
                     {0xE9, 0xFB}, {0xF9, 0xFC}, {0xE8, 0xFD}, {0xA8, 0xFE} };
    for (const P& p : fr) {
        const tp::TypedCode t = tp::typedScreenCode(p.latin1, Attr::Normal, false, true, FR);
        CHECK(t.code == p.code);
        CHECK(tp::nationalGlyphAt(static_cast<unsigned>(p.code & 0x7F), FR) == p.latin1);
    }
    const P de[] = { {0xA7, 0xC0}, {0xC4, 0xDB}, {0xD6, 0xDC}, {0xDC, 0xDD},
                     {0xE4, 0xFB}, {0xF6, 0xFC}, {0xFC, 0xFD}, {0xDF, 0xFE} };
    for (const P& p : de) CHECK(tp::typedScreenCode(p.latin1, Attr::Normal, false, true, DE).code == p.code);
    CHECK(tp::typedScreenCode(0xA3, Attr::Normal, false, true, UK).code == 0xA3);
    CHECK(tp::typedScreenCode(0xE9, Attr::Normal, false, true, UK).why == TypeRefusal::NotInSet);

    // No national set: refused as "not in this set" — the message names it.
    CHECK(tp::typedScreenCode(0xE9, Attr::Normal, false, true, NationalSet::None).code == -1);
    CHECK(tp::typedScreenCode(0xE9, Attr::Normal, false, true, NationalSet::None).why == TypeRefusal::NotInSet);
    CHECK(tp::typedScreenCode(0x20AC, Attr::Normal, false, true, FR).why == TypeRefusal::NotInSet);   // €
    CHECK(tp::utf8Char(0xE9) == "\xC3\xA9");
    CHECK(tp::utf8Char(0x20AC) == "\xE2\x82\xAC");
    CHECK(tp::utf8Char('A') == "A");

    // The US set: ASCII as screenCode has it.
    CHECK(tp::typedScreenCode('[', Attr::Normal, false, true, NationalSet::None).code == 0xDB);
    CHECK(tp::typedScreenCode('A', Attr::Inverse, false, true, NationalSet::None).code == 0x01);
    // A national set redrew '[' (°): '[' is refused, saying what shows there.
    const tp::TypedCode br = tp::typedScreenCode('[', Attr::Normal, false, true, FR);
    CHECK(br.code == -1 && br.why == TypeRefusal::Redrawn && br.shownInstead == 0xB0);
    CHECK(tp::typedScreenCode('#', Attr::Normal, false, true, UK).why == TypeRefusal::Redrawn);
    CHECK(tp::typedScreenCode('A', Attr::Normal, false, true, FR).code == 0xC1);
    CHECK(tp::typedScreenCode('`', Attr::Normal, false, true, FR).code == 0xE0);   // ` kept
    // ...but ` inverse folds to @, which FR draws as à: refused, not à.
    CHECK(tp::typedScreenCode('`', Attr::Inverse, false, true, FR).why == TypeRefusal::NoGlyphInAttr);
    CHECK(tp::typedScreenCode('`', Attr::Inverse, false, true, NationalSet::None).code == 0x00);
    // MouseText is glyphs by index: '[' there is the MouseText code, any set.
    CHECK(tp::typedScreenCode('[', Attr::MouseText, true, true, FR).code == 0x5B);

    // The attributes: an upper-position letter in all three; a lower-position
    // one only where it is drawn as itself — never folded onto another letter.
    CHECK(tp::typedScreenCode(0xE0, Attr::Inverse, false, true, FR).code == 0x00);   // à
    CHECK(tp::typedScreenCode(0xE0, Attr::Flash, false, true, FR).code == 0x40);
    CHECK(tp::typedScreenCode(0xC4, Attr::Inverse, false, true, DE).code == 0x1B);   // Ä
    CHECK(tp::typedScreenCode(0xE9, Attr::Inverse, true, true, FR).code == 0x7B);    // é, ALTCHARSET
    CHECK(tp::typedScreenCode(0xE9, Attr::Inverse, false, true, FR).why == TypeRefusal::NoGlyphInAttr);
    CHECK(tp::typedScreenCode(0xE9, Attr::Flash, false, true, FR).why == TypeRefusal::NoGlyphInAttr);
    CHECK(tp::typedScreenCode(0xE9, Attr::MouseText, true, true, FR).why == TypeRefusal::NoGlyphInAttr);
    CHECK(tp::typedScreenCode(0xE9, Attr::Normal, false, /*lowercase=*/false, FR).code == -1);
    CHECK(tp::typedScreenCode(0xE0, Attr::MouseText, true, true, FR).code == -1);
    // Every code a letter is typed at shows that letter back.
    for (NationalSet n : {FR, DE, UK})
        for (unsigned cp = 0xA0; cp <= 0xFF; ++cp)
            for (int alt = 0; alt < 2; ++alt)
                for (Attr a : {Attr::Normal, Attr::Inverse, Attr::Flash}) {
                    const tp::TypedCode t = tp::typedScreenCode(cp, a, alt != 0, true, n);
                    if (t.code < 0) continue;
                    const tp::ScreenChar sc = tp::decodeScreenCode(static_cast<uint8_t>(t.code), alt != 0, true);
                    CHECK(sc.attr == a);
                    CHECK(tp::nationalGlyphAt(static_cast<unsigned char>(sc.ascii), n) == cp);
                }
}

void testTypingCursor()
{
    using tp::TypingCursor;
    // A row wraps; the last cell leaves the cursor PAST it, and stays there.
    TypingCursor c{39, 0, false};
    c = tp::cursorAfterType(c, 40);
    CHECK(c.x == 0 && c.y == 1 && !c.pastEnd);
    c = tp::cursorAfterType(TypingCursor{39, 23, false}, 40);
    CHECK(c.x == 39 && c.y == 23 && c.pastEnd);
    CHECK(tp::cursorAfterType(c, 40).pastEnd);
    c = tp::cursorAfterType(TypingCursor{79, 23, false}, 80);
    CHECK(c.x == 79 && c.pastEnd);
    // Return: the next row at the column clicked; on the last row it stays.
    TypingCursor r{12, 5, false};
    CHECK(tp::cursorAfterReturn(r, 4) && r.x == 4 && r.y == 6);
    TypingCursor last{12, 23, false};
    CHECK(!tp::cursorAfterReturn(last, 4) && last.x == 12 && last.y == 23);
    TypingCursor full{39, 23, true};
    CHECK(!tp::cursorAfterReturn(full, 0) && full.pastEnd);
    // Backspace past the end blanks the last cell itself, then steps back.
    CHECK(tp::cursorAfterBackspace(full, 40) && full.x == 39 && full.y == 23 && !full.pastEnd);
    CHECK(tp::cursorAfterBackspace(full, 40) && full.x == 38);
    TypingCursor home{0, 1, false};
    CHECK(tp::cursorAfterBackspace(home, 40) && home.x == 39 && home.y == 0);
    TypingCursor first{0, 0, false};
    CHECK(!tp::cursorAfterBackspace(first, 40));
    // Arrows: left from past the end lands on the last cell, right stays.
    CHECK(tp::cursorAfterArrow(TypingCursor{39, 23, true}, +1, 0, 40).pastEnd);
    CHECK(tp::cursorAfterArrow(TypingCursor{39, 23, true}, 0, +1, 40).pastEnd);
    TypingCursor l = tp::cursorAfterArrow(TypingCursor{39, 23, true}, -1, 0, 40);
    CHECK(l.x == 39 && l.y == 23 && !l.pastEnd);
    TypingCursor u = tp::cursorAfterArrow(TypingCursor{39, 23, true}, 0, -1, 40);
    CHECK(u.x == 39 && u.y == 22 && !u.pastEnd);
    TypingCursor w = tp::cursorAfterArrow(TypingCursor{0, 3, false}, -1, 0, 40);
    CHECK(w.x == 39 && w.y == 2);
    CHECK(tp::cursorAfterArrow(TypingCursor{5, 0, false}, 0, -1, 40).y == 0);
    // The first key with no cursor: under the mouse, else where it was.
    TypingCursor k = tp::cursorForFirstKey(true, 7, 9, TypingCursor{20, 20, true}, 40);
    CHECK(k.x == 7 && k.y == 9 && !k.pastEnd);
    k = tp::cursorForFirstKey(false, 7, 9, TypingCursor{20, 20, false}, 40);
    CHECK(k.x == 20 && k.y == 20);
    k = tp::cursorForFirstKey(false, -1, -1, TypingCursor{}, 40);
    CHECK(k.x == 0 && k.y == 0);
    k = tp::cursorForFirstKey(false, -1, -1, TypingCursor{70, 3, false}, 40);   // was 80 columns
    CHECK(k.x == 39 && k.y == 3);
    k = tp::cursorForFirstKey(true, -1, -1, TypingCursor{5, 6, false}, 40);     // no cell under it
    CHECK(k.x == 5 && k.y == 6);
}

void testPageOnScreen()
{
    using tp::PageOnScreen;
    tp::ScreenText s;
    s.text = true; s.page2 = true; s.col80 = true;
    // Opening: the screen's page and width (80 only with an aux bank).
    bool p2 = false, c80 = false;
    tp::pageToOpenOn(s, true, p2, c80);
    CHECK(p2 && c80);
    p2 = false; c80 = false;
    tp::pageToOpenOn(s, /*has80=*/false, p2, c80);
    CHECK(p2 && !c80);
    // Graphics with no text: the saved pick stays.
    tp::ScreenText g;
    p2 = true; c80 = true;
    tp::pageToOpenOn(g, true, p2, c80);
    CHECK(p2 && c80);
    CHECK(tp::pageOnScreen(g, false, false) == PageOnScreen::Graphics);
    // Mixed: the page's last rows show.
    tp::ScreenText m; m.mixed = true;
    p2 = true; c80 = true;
    tp::pageToOpenOn(m, true, p2, c80);
    CHECK(!p2 && !c80);
    CHECK(tp::pageOnScreen(m, false, false) == PageOnScreen::MixedRows);
    CHECK(tp::pageOnScreen(m, true, false) == PageOnScreen::OtherPage);
    // The differences, and the note.
    CHECK(tp::pageOnScreen(s, true, true) == PageOnScreen::Same);
    CHECK(tp::pageOnScreenNote(PageOnScreen::Same, s).empty());
    CHECK(tp::pageOnScreen(s, false, true) == PageOnScreen::OtherPage);
    CHECK(tp::pageOnScreen(s, true, false) == PageOnScreen::OtherWidth);
    CHECK(tp::pageOnScreen(s, false, false) == PageOnScreen::OtherPageAndWidth);
    CHECK(tp::pageOnScreenNote(PageOnScreen::OtherPageAndWidth, s).find("page 2 in 80 columns") !=
          std::string::npos);
    CHECK(!tp::pageOnScreenNote(PageOnScreen::Graphics, g).empty());
    // A card's picture on the monitor (a Videoterm under TEXT + AN0): the
    // Apple's text page is not shown whatever the switches say, and opening
    // keeps the saved pick.
    tp::ScreenText card; card.text = true; card.cardPicture = true;
    CHECK(tp::pageOnScreen(card, false, false) == PageOnScreen::CardPicture);
    CHECK(!tp::pageOnScreenNote(PageOnScreen::CardPicture, card).empty());
    p2 = true; c80 = true;
    tp::pageToOpenOn(card, true, p2, c80);
    CHECK(p2 && c80);
}

// The typing run's undo rule: a key that wrote nothing does not start a run
// (the next key would merge into the step before it), and does not end one.
void testTypingRun()
{
    CHECK(!tp::typingRunAfterKey(false, false));   // space over a space: no run yet
    CHECK(tp::typingRunAfterKey(false, true));     // the first key that wrote
    CHECK(tp::typingRunAfterKey(true, false));     // a no-op key inside a run
    CHECK(tp::typingRunAfterKey(true, true));
}

} // namespace

int main()
{
    testPage();
    testScreenCodes();
    testAllowedCodes();
    testShapes();
    testTones();
    testFraming();
    testPageBytes();
    testPictureBoundaries();
    testFileNames();
    testNational();
    testTypingCursor();
    testPageOnScreen();
    testTypingRun();
    if (failures) {
        std::printf("text_art: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("text_art: OK\n");
    return 0;
}
