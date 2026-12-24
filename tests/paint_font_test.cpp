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

// paint_font — the Paint editor's fonts (PaintFont.h): the built-in one lays
// out exactly as the 8x8 loop it replaced, sheets and BDF files give the
// points they hold, and the TrueType reader draws a known square, follows
// composites, and never reads outside a damaged file (every truncation and a
// byte sweep of a font built here; the CI sanitizer legs watch them).
// Then the Text tool's rules (TextToolPolicy.h) and where its fonts come from
// (FontLibrary.h): the key routing table, the stamp's column snap, the one
// fallback chain for a missing character, CP437 sheets, the machine's
// characters, the settings strings old and new, the recent list, the system
// font folders and the search over their file names (issue #28 review).

#include "TestTempPath.h"
#include "FontLibrary.h"
#include "HgrFont.h"
#include "HgrPaintModel.h"
#include "PaintFont.h"
#include "TextToolPolicy.h"
#include "Utf8Path.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using namespace hgrpaint;
using Points = std::set<std::pair<int, int>>;

namespace {

Points lay(const PaintFont& f, const std::string& t, int x, int y, int w, int h,
           int* next = nullptr)
{
    Points pts;
    const int n = layoutText(f, t, x, y, x, w, h,
                             [&](int px, int py) { pts.insert({px, py}); });
    if (next) *next = n;
    return pts;
}

// The loop HgrPaintEditor::stampText ran before PaintFont, on ASCII.
Points oldLoop(const std::string& t, int x, int y, int w, int h, int& next)
{
    Points pts;
    int cx = x, cy = y;
    for (char c : t) {
        const unsigned char ch = static_cast<unsigned char>(c);
        if (ch == '\n') { cx = x; cy += 8; continue; }
        if (cx + 7 > w) { cx = x; cy += 8; }
        if (cy >= h) break;
        for (int gy = 0; gy < 8; ++gy)
            for (int gx = 0; gx < 7; ++gx)
                if (bbFontPixel(ch, gx, gy) && cx + gx < w && cy + gy < h)
                    pts.insert({cx + gx, cy + gy});
        cx += 8;
    }
    next = cy + 8;
    return pts;
}

void testBuiltin()
{
    const PaintFont f = PaintFont::builtin();
    const std::string samples[] = {"HELLO", "a longer line that has to wrap at the edge of the page, twice",
                                   "two\nlines", "~!@#{}|"};
    for (const auto& s : samples)
        for (int x : {0, 3, 200, 270, 276})
            for (int y : {0, 100, 186, 191}) {
                int a = 0, b = 0;
                assert(lay(f, s, x, y, 280, 192, &a) == oldLoop(s, x, y, 280, 192, b));
                assert(a == b);
            }
    // UTF-8 reaches the CP437 half: e acute is CP437 $82.
    const FontGlyph* e = f.glyph(0xE9);
    assert(e);
    for (int gy = 0; gy < 8; ++gy)
        for (int gx = 0; gx < 7; ++gx) assert(e->lit(gx, gy) == bbFontPixel(0x82, gx, gy));
    assert(f.glyph(0x4E2D) == f.glyph('?'));      // not in the font
}

void testUtf8()
{
    const auto all = [](const std::string& s) {
        std::vector<std::uint32_t> v;
        for (std::size_t i = 0; i < s.size();) v.push_back(nextCodePoint(s, i));
        return v;
    };
    assert((all("A\xC3\xA9\xE2\x82\xAC") == std::vector<std::uint32_t>{'A', 0xE9, 0x20AC}));
    assert(all("\xF0\x9F\x8D\x8E") == std::vector<std::uint32_t>{0x1F34E});
    assert((all("\xC3") == std::vector<std::uint32_t>{0xFFFD}));            // cut short
    assert((all("\xC0\x80").front() == 0xFFFD));                            // overlong
    assert((all("\xFFz") == std::vector<std::uint32_t>{0xFFFD, 'z'}));
}

void testSheet()
{
    assert(guessSheetLayout(128, 128).cellW == 8 && guessSheetLayout(128, 128).firstCode == 0);
    assert(guessSheetLayout(128, 48).cellH == 8 && guessSheetLayout(128, 48).firstCode == 32);
    assert(guessSheetLayout(256, 24).cellW == 8 && guessSheetLayout(256, 24).firstCode == 32);
    assert(guessSheetLayout(768, 8).cellW == 8);

    // Two 4x4 cells, black on white: '0' holds a full column 1, '1' is blank.
    const int w = 8, h = 4;
    std::vector<std::uint8_t> img(static_cast<std::size_t>(w * h * 4), 255);
    for (int y = 0; y < 4; ++y)
        for (int c = 0; c < 3; ++c) img[static_cast<std::size_t>((y * w + 1) * 4 + c)] = 0;
    SheetLayout l; l.cellW = 4; l.cellH = 4; l.firstCode = '0';
    PaintFont f; std::string err;
    assert(PaintFont::fromSheet(img, w, h, l, f, err));
    assert((lay(f, "0", 10, 10, 280, 192) == Points{{11, 10}, {11, 11}, {11, 12}, {11, 13}}));
    assert(f.glyph('0')->advance == 4 && f.lineHeight() == 4 && !f.glyph('2'));
    l.proportional = true;
    assert(PaintFont::fromSheet(img, w, h, l, f, err));
    assert((lay(f, "00", 0, 0, 280, 1) == Points{{0, 0}, {2, 0}}));
    assert(f.glyph('1')->advance == 2);
    l.proportional = false; l.invert = true;
    assert(PaintFont::fromSheet(img, w, h, l, f, err));
    assert(lay(f, "0", 0, 0, 280, 192).size() == 12);
    // Transparent paper: the opaque points are the ink, whatever their colour.
    std::vector<std::uint8_t> alpha(static_cast<std::size_t>(w * h * 4), 0);
    alpha[3] = 255;
    l.invert = false;
    assert(PaintFont::fromSheet(alpha, w, h, l, f, err));
    assert((lay(f, "0", 0, 0, 280, 192) == Points{{0, 0}}));
    // Refusals leave a reason.
    l.cellW = 99; err.clear();
    assert(!PaintFont::fromSheet(img, w, h, l, f, err) && !err.empty());
    std::vector<std::uint8_t> blank(static_cast<std::size_t>(w * h * 4), 255);
    l.cellW = 4; err.clear();
    assert(!PaintFont::fromSheet(blank, w, h, l, f, err) && !err.empty());
    err.clear();
    assert(!PaintFont::fromSheet({}, 8, 8, l, f, err) && !err.empty());
}

void testBdf()
{
    const std::string bdf =
        "STARTFONT 2.1\nFONTBOUNDINGBOX 5 7 0 -1\nSTARTPROPERTIES 2\nFONT_ASCENT 6\n"
        "FONT_DESCENT 2\nENDPROPERTIES\nCHARS 2\n"
        "STARTCHAR A\r\nENCODING 65\r\nDWIDTH 5 0\r\nBBX 3 2 1 0\r\nBITMAP\r\nA0\r\n40\r\nENDCHAR\r\n"
        "STARTCHAR gap\nENCODING 32\nDWIDTH 3 0\nBBX 0 0 0 0\nBITMAP\nENDCHAR\nENDFONT\n";
    PaintFont f; std::string err;
    assert(PaintFont::fromBdf(bdf, f, err));
    assert(f.lineHeight() == 8);
    // Baseline at 6: two rows, on 4 and 5, one column in.
    assert((lay(f, "A", 0, 0, 280, 192) == Points{{1, 4}, {3, 4}, {2, 5}}));
    assert((lay(f, " A", 0, 0, 280, 192) == Points{{4, 4}, {6, 4}, {5, 5}}));
    assert(!PaintFont::fromBdf("hello", f, err));
    assert(!PaintFont::fromBdf("STARTFONT 2.1\nENDFONT\n", f, err));
    assert(!PaintFont::fromBdf("STARTFONT 2.1\nSTARTCHAR x\nENCODING 1\nBBX 9999 2 0 0\n", f, err));
    // Offsets past int's range: std::abs(INT_MIN) and sscanf's %d were
    // undefined behaviour, and whether the file loaded depended on the
    // build (bug hunt 2026-12-09). Refused, whatever the build.
    assert(!PaintFont::fromBdf("STARTFONT 2.1\nSTARTCHAR x\nENCODING 65\n"
                               "BBX 8 8 -2147483648 -2147483648\nBITMAP\nFF\nENDCHAR\n", f, err));
    assert(!PaintFont::fromBdf("STARTFONT 2.1\nSTARTCHAR x\nENCODING 65\n"
                               "BBX 8 8 0 99999999999999999999\nBITMAP\nFF\nENDCHAR\n", f, err));
    for (std::size_t n = 0; n < bdf.size(); ++n)
        (void)PaintFont::fromBdf(bdf.substr(0, n), f, err);

    // A file cut short loads what it has and says so.
    std::string note = "old";
    assert(PaintFont::fromBdf(bdf, f, err, &note) && note.empty());
    assert(PaintFont::fromBdf(bdf.substr(0, bdf.find("STARTCHAR gap") + 20), f, err, &note));
    assert(note.rfind("1 of 2 characters read", 0) == 0);
    // A width given for the whole font (BDF 2.2), and a glyph that has its own.
    const std::string wide =
        "STARTFONT 2.2\nFONTBOUNDINGBOX 5 7 0 -1\nDWIDTH 9 0\nCHARS 2\n"
        "STARTCHAR A\nENCODING 65\nBBX 3 1 0 0\nBITMAP\nE0\nENDCHAR\n"
        "STARTCHAR B\nENCODING 66\nDWIDTH 4 0\nBBX 3 1 0 0\nBITMAP\nE0\nENDCHAR\nENDFONT\n";
    assert(PaintFont::fromBdf(wide, f, err, &note) && note.empty());
    assert(f.glyph('A')->advance == 9 && f.glyph('B')->advance == 4);
}

// ── a TrueType font written here: 1000 units, ascent 1000, descent 0 ───────
struct Bytes {
    std::vector<std::uint8_t> v;
    void b(int x)  { v.push_back(static_cast<std::uint8_t>(x)); }
    void w(int x)  { b(x >> 8); b(x); }
    void l(std::uint32_t x) { w(static_cast<int>(x >> 16)); w(static_cast<int>(x & 0xFFFF)); }
    void pad()     { while (v.size() % 4) b(0); }
};

// Glyph 1: the square (0,0)-(500,500), or `glyph1` when given. Glyph 2: the
// square, twice, the second moved 500 right and up. Glyph 3: a composite of
// itself.
std::vector<std::uint8_t> makeFont(const Bytes* glyph1 = nullptr)
{
    Bytes square;
    square.w(1); square.w(0); square.w(0); square.w(500); square.w(500);
    square.w(3); square.w(0);
    for (int i = 0; i < 4; ++i) square.b(1);
    for (int d : {0, 0, 500, 0}) square.w(d);      // x: 0, 0, 500, 500
    for (int d : {0, 500, 0, -500}) square.w(d);   // y: 0, 500, 500, 0
    square.pad();
    const Bytes& first = glyph1 ? *glyph1 : square;
    Bytes two;
    two.w(-1); two.w(0); two.w(0); two.w(1000); two.w(1000);
    two.w(0x23); two.w(1); two.w(0); two.w(0);
    two.w(0x03); two.w(1); two.w(500); two.w(500);
    two.pad();
    Bytes loop;
    loop.w(-1); loop.w(0); loop.w(0); loop.w(0); loop.w(0);
    loop.w(0x23); loop.w(3); loop.w(0); loop.w(0);
    loop.w(0x03); loop.w(3); loop.w(0); loop.w(0);
    loop.pad();

    Bytes glyf, loca;
    loca.l(0); loca.l(0);                                   // 0 is empty
    for (const Bytes* g : {&first, static_cast<const Bytes*>(&two), static_cast<const Bytes*>(&loop)}) {
        glyf.v.insert(glyf.v.end(), g->v.begin(), g->v.end());
        loca.l(static_cast<std::uint32_t>(glyf.v.size()));
    }
    Bytes head;
    for (int i = 0; i < 18; ++i) head.b(0);
    head.w(1000);
    for (int i = 0; i < 30; ++i) head.b(0);
    head.w(1); head.w(0);
    Bytes maxp; maxp.l(0x00010000); maxp.w(4);
    Bytes hhea; hhea.l(0x00010000); hhea.w(1000); hhea.w(0); hhea.w(0);
    for (int i = 0; i < 24; ++i) hhea.b(0);
    hhea.w(1);
    Bytes hmtx; hmtx.w(600); hmtx.w(0);
    Bytes cmap;                                              // format 4: A-C -> 1-3
    cmap.w(0); cmap.w(1); cmap.w(3); cmap.w(1); cmap.l(12);
    cmap.w(4); cmap.w(32); cmap.w(0); cmap.w(4); cmap.w(0); cmap.w(0); cmap.w(0);
    cmap.w('C'); cmap.w(0xFFFF); cmap.w(0); cmap.w('A'); cmap.w(0xFFFF);
    cmap.w(1 - 'A'); cmap.w(1); cmap.w(0); cmap.w(0);

    Bytes out;
    const std::pair<const char*, Bytes*> tables[] = {
        {"cmap", &cmap}, {"glyf", &glyf}, {"head", &head}, {"hhea", &hhea},
        {"hmtx", &hmtx}, {"loca", &loca}, {"maxp", &maxp}};
    out.l(0x00010000); out.w(7); out.w(0); out.w(0); out.w(0);
    std::uint32_t off = 12 + 7 * 16;
    for (const auto& t : tables) {
        for (int i = 0; i < 4; ++i) out.b(t.first[i]);
        out.l(0); out.l(off); out.l(static_cast<std::uint32_t>(t.second->v.size()));
        t.second->pad();
        off += static_cast<std::uint32_t>(t.second->v.size());
    }
    for (const auto& t : tables) out.v.insert(out.v.end(), t.second->v.begin(), t.second->v.end());
    return out.v;
}

void draw(const std::vector<std::uint8_t>& bytes)
{
    std::string err;
    const auto face = PaintFont::parseTrueType(bytes, err);
    if (!face) { assert(!err.empty()); return; }
    (void)lay(PaintFont::fromTrueType(face, 12, 32), "ABCz", 0, 0, 280, 192);
}

void testTrueType()
{
    const auto bytes = makeFont();
    std::string err;
    const auto face = PaintFont::parseTrueType(bytes, err);
    assert(face);
    const PaintFont f = PaintFont::fromTrueType(face, 10, 32);
    assert(f.lineHeight() == 10 && f.glyph('A')->advance == 6);
    // A single oversized glyph clips in place on the 140-column DHGR canvas.
    const PaintFont large = PaintFont::fromTrueType(face, 320, 32);
    assert(lay(large, "A", 0, 0, 140, 192).size() == 140 * 32);
    Points square;
    for (int y = 5; y < 10; ++y) for (int x = 0; x < 5; ++x) square.insert({x, y});
    assert(lay(f, "A", 0, 0, 280, 192) == square);           // on the baseline
    Points two = square;
    for (int y = 0; y < 5; ++y) for (int x = 5; x < 10; ++x) two.insert({x, y});
    assert(lay(f, "B", 0, 0, 280, 192) == two);              // the composite
    assert(lay(f, "C", 0, 0, 280, 192).empty());             // a loop ends
    assert(lay(f, "z", 0, 0, 280, 192).empty());             // glyph 0, empty
    assert(lay(f, "AA", 0, 0, 280, 192).count({6, 5}) == 1);
    // At 7 px the square is 3.5 wide: its last column is half covered.
    assert(lay(PaintFont::fromTrueType(face, 7, 32), "A", 0, 0, 280, 192).size() >
           lay(PaintFont::fromTrueType(face, 7, 64), "A", 0, 0, 280, 192).size());

    // Nothing outside the file is read: every truncation, every byte changed.
    for (std::size_t n = 0; n < bytes.size(); ++n)
        draw({bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(n)});
    for (std::size_t i = 0; i < bytes.size(); ++i)
        for (int v : {0x00, 0x01, 0x7F, 0x80, 0xFF}) {
            auto bad = bytes;
            bad[i] = static_cast<std::uint8_t>(v);
            draw(bad);
        }
    err.clear();
    auto otto = bytes;
    otto[0] = 'O'; otto[1] = 'T'; otto[2] = 'T'; otto[3] = 'O';
    assert(!PaintFont::parseTrueType(otto, err) && err.find("PostScript") != std::string::npos);
    assert(!PaintFont::parseTrueType({}, err));
}

// A crafted glyph: 5998 on-curve points zig-zagging far past the em. Every
// segment spans the whole (clamped) box, so a scan that visits each segment
// on each subsample row did ~36 M visits a glyph — a quarter of a second, on
// the UI thread, per character drawn (bug hunt 2026-12-09). The work bound
// leaves it blank, its advance kept.
void testTrueTypeWorkBound()
{
    constexpr int n = 5998;
    Bytes zig;
    zig.w(1); zig.w(0); zig.w(-3000); zig.w(n); zig.w(4000);
    zig.w(n - 1); zig.w(0);
    for (int i = 0; i < n; ++i) zig.b(1);
    zig.w(0);
    for (int i = 1; i < n; ++i) zig.w(1);                                  // x: one unit a point
    zig.w(-3000);
    for (int i = 1; i < n; ++i) zig.w(i % 2 ? 7000 : -7000);              // y: -3000, 4000, ...
    zig.pad();
    std::string err;
    const auto face = PaintFont::parseTrueType(makeFont(&zig), err);
    assert(face);
    const auto t0 = std::chrono::steady_clock::now();
    const PaintFont f = PaintFont::fromTrueType(face, 96, 32);
    const FontGlyph* g = f.glyph('A');
    const double ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    assert(g && g->w == 0 && g->h == 0 && g->advance == 58);   // 600 units at 96 px
    // Generous: the bound is the work, not the clock. Unbounded it took
    // 180-230 ms optimised; bounded it is a few.
    assert(ms < 100.0);
}

// A composite whose components all name itself, 400 000 of them (3.2 MB).
// The part budget did not count a component past the depth limit, so each
// visit at the last depth walked the whole list for free, ~250 times: 0.4 s
// a character optimised, 4.5 s for a 30 MB font (bug hunt 2026-12-17). Now
// every component met counts, the walk ends after 256, the glyph is blank.
void testTrueTypeCompositeBudget()
{
    constexpr int n = 400000;
    Bytes self;
    self.w(-1); self.w(0); self.w(0); self.w(0); self.w(0);
    for (int i = 0; i < n; ++i) {
        self.w(i + 1 < n ? 0x23 : 0x03);                    // XY words, MORE but the last
        self.w(1); self.w(0); self.w(0);                    // glyph 1: itself
    }
    std::string err;
    const auto face = PaintFont::parseTrueType(makeFont(&self), err);
    assert(face);
    const auto t0 = std::chrono::steady_clock::now();
    const PaintFont f = PaintFont::fromTrueType(face, 96, 32);
    const FontGlyph* g = f.glyph('A');
    const double ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    assert(g && g->w == 0 && g->h == 0 && g->advance == 58);
    assert(ms < 100.0);                                      // unbounded: 360 ms optimised
}

// A square of two crossing edges around the whole clamped box (8 x 8 em):
// under the edge bound, but its fill visited every sample of the box, 2.3 s
// a glyph at 512 px (bug hunt 2026-12-17). The box bound leaves it blank;
// the shipped font's widest glyphs still draw at the slider's top size.
void testTrueTypeBoxBound()
{
    Bytes big;
    big.w(1); big.w(-16000); big.w(-16000); big.w(16000); big.w(16000);
    big.w(3); big.w(0);
    for (int i = 0; i < 4; ++i) big.b(1);
    for (int d : {-16000, 0, 32000, 0}) big.w(d);           // x: -16000, -16000, 16000, 16000
    for (int d : {-16000, 32000, 0, -32000}) big.w(d);      // y: -16000, 16000, 16000, -16000
    big.pad();
    std::string err;
    const auto face = PaintFont::parseTrueType(makeFont(&big), err);
    assert(face);
    const PaintFont f = PaintFont::fromTrueType(face, 512, 32);
    const FontGlyph* g = f.glyph('A');
    assert(g && g->w == 0 && g->h == 0 && g->advance == 307);   // 600 units at 512 px

    std::ifstream in(POM2_TEST_FONT, std::ios::binary);
    assert(in);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
    const auto dejavu = PaintFont::parseTrueType(bytes, err);
    assert(dejavu);
    const PaintFont large = PaintFont::fromTrueType(dejavu, 512, PaintFont::kDefaultThreshold);
    const PaintFont tinyMark = PaintFont::fromTrueType(dejavu, 1200, PaintFont::kDefaultThreshold);
    const auto* dot = tinyMark.glyph('.');
    assert(dot && dot->h > 100 && dot->h < 192);
    int dots = 0;
    layoutText(tinyMark, ".", -dot->x, -dot->y, -dot->x, 280, 192, [&](int, int){ ++dots; });
    assert(dots > 10000);
    const auto huge = PaintFont::fromTrueType(dejavu, PaintFont::kMaxPx, 32);
    assert(huge.glyph('M')->px.empty());
    // 'M', 'W', the full block and U+0489 (the largest box in DejaVu Sans,
    // 1.74 em² — combining millions sign).
    for (std::uint32_t cp : {0x4Du, 0x57u, 0x2588u, 0x489u}) {
        const FontGlyph* d = large.glyph(cp);
        assert(d && d->w > 200 && d->h > 200);
    }
}

// The UI font the packages ship is a real file with curves and composites.
void testDejaVu()
{
    std::ifstream in(POM2_TEST_FONT, std::ios::binary);
    assert(in);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
    std::string err;
    const auto face = PaintFont::parseTrueType(bytes, err);
    assert(face);
    const PaintFont f = PaintFont::fromTrueType(face, 16, PaintFont::kDefaultThreshold);
    const FontGlyph* o = f.glyph('O');
    assert(o && o->w >= 9 && o->w <= 14 && o->h >= 10 && o->h <= 14);
    assert(!o->lit(o->w / 2, o->h / 2));                     // a counter
    assert(o->lit(o->w / 2, 0) || o->lit(o->w / 2, 1));
    const FontGlyph* e = f.glyph('e');
    const int eRows = e->h;
    assert(f.glyph(0xE9)->h > eRows);                        // e with its accent
    assert(f.glyph(' ')->px.empty() && f.glyph(' ')->advance > 2);
    assert(f.glyph('i')->advance < f.glyph('W')->advance);
    assert(lay(f, "Hello", 0, 0, 280, 192).size() > 60);
}


// ── The Text tool's keys (TextToolPolicy.h) ──────────────────────────────
void testKeyRouting()
{
    using texttool::TextKey;
    using texttool::TextRoute;
    using texttool::routeTextKey;
    const texttool::TextKeyState noCaret{false, false, true};
    const texttool::TextKeyState unfocusedEmpty{true, false, true};
    const texttool::TextKeyState unfocusedText{true, false, false};
    const texttool::TextKeyState focusedEmpty{true, true, true};
    const texttool::TextKeyState focusedText{true, true, false};
    // No caret: the letters are the tools'.
    for (TextKey k : {TextKey::Character, TextKey::Enter, TextKey::Escape, TextKey::Other})
        assert(routeTextKey(k, noCaret) == TextRoute::Shortcut);
    // A caret, the box having lost the focus (a click on Stamp, a colour, a
    // slider, the font list): letters TYPE, they never pick a tool (D1).
    assert(routeTextKey(TextKey::Character, unfocusedEmpty) == TextRoute::Type);
    assert(routeTextKey(TextKey::Character, unfocusedText) == TextRoute::Type);
    assert(routeTextKey(TextKey::Character, focusedText) == TextRoute::Box);
    // Enter: stamp, or on an empty box a new line, keeping the focus.
    assert(routeTextKey(TextKey::Enter, unfocusedText) == TextRoute::Stamp);
    assert(routeTextKey(TextKey::Enter, unfocusedEmpty) == TextRoute::NewLine);
    assert(routeTextKey(TextKey::Enter, focusedEmpty) == TextRoute::Box);
    assert(texttool::enterInBox(true) == TextRoute::NewLine);
    assert(texttool::enterInBox(false) == TextRoute::Stamp);
    // Esc clears, then lifts the caret.
    assert(routeTextKey(TextKey::Escape, unfocusedText) == TextRoute::ClearText);
    assert(routeTextKey(TextKey::Escape, focusedText) == TextRoute::Box);   // EscapeClearsAll
    assert(routeTextKey(TextKey::Escape, unfocusedEmpty) == TextRoute::Unplace);
    assert(routeTextKey(TextKey::Escape, focusedEmpty) == TextRoute::Unplace);
    assert(routeTextKey(TextKey::Backspace, unfocusedText) == TextRoute::EraseLast);
    assert(routeTextKey(TextKey::Backspace, focusedText) == TextRoute::Box);
    // Undo / redo a STAMP from the keyboard with the (empty) box focused (D2);
    // with text in the box, its own typing is undone.
    assert(routeTextKey(TextKey::Undo, focusedEmpty) == TextRoute::Undo);
    assert(routeTextKey(TextKey::Redo, focusedEmpty) == TextRoute::Redo);
    assert(routeTextKey(TextKey::Undo, focusedText) == TextRoute::Box);
    assert(routeTextKey(TextKey::Redo, focusedText) == TextRoute::Box);
    assert(routeTextKey(TextKey::Undo, unfocusedText) == TextRoute::Undo);
    assert(routeTextKey(TextKey::Undo, texttool::TextKeyState{false, true, true}) == TextRoute::Undo);
    assert(routeTextKey(TextKey::Other, unfocusedEmpty) == TextRoute::Shortcut);
    assert(routeTextKey(TextKey::Other, focusedEmpty) == TextRoute::Box);

    std::string t;
    assert(texttool::appendTypedUtf8(t, 'A', 8) && texttool::appendTypedUtf8(t, 0xE9, 8));
    assert(t == "A\xC3\xA9");
    assert(!texttool::appendTypedUtf8(t, 0x0D, 8) && !texttool::appendTypedUtf8(t, 0xD800, 8));
    assert(!texttool::appendTypedUtf8(t, 0x20AC, 4));       // would not fit
    texttool::eraseLastUtf8(t);
    assert(t == "A");
    texttool::eraseLastUtf8(t); texttool::eraseLastUtf8(t);
    assert(t.empty());
    assert(texttool::missingCharactersNote(0).empty());
    assert(texttool::missingCharactersNote(1) == "1 character not in this font");
    assert(texttool::missingCharactersNote(3) == "3 characters not in this font");
}

// The caret keeps its place on the screen across a page change (D6).
void testCaretRescale()
{
    assert(texttool::rescaleColumn(200, 280, 140) == 100);   // HGR -> DHGR: it showed nothing
    assert(texttool::rescaleColumn(279, 280, 140) == 139);
    assert(texttool::rescaleColumn(100, 140, 280) == 200);
    assert(texttool::rescaleColumn(139, 140, 560) == 556);
    assert(texttool::rescaleColumn(600, 280, 140) == 139);   // clamped into the page
    assert(texttool::rescaleColumn(-5, 280, 140) == 0);
    assert(texttool::rescaleColumn(50, 280, 280) == 50);
}

// D3: in an HGR colour every lit point is drawn, snapped to the colour's
// column — a stroke one point wide on the other parity used to vanish. The
// new points are a superset of the old, and every row of a glyph that lit a
// point still lights one.
void testStampColumns()
{
    // Stems one point wide, as a thin font draws them at a small size (the
    // built-in 8x8's are two wide): "l" a column, "i" and "!" with a gap.
    const std::string bdf =
        "STARTFONT 2.1\nFONTBOUNDINGBOX 3 7 0 0\nSTARTPROPERTIES 2\nFONT_ASCENT 7\nFONT_DESCENT 0\n"
        "ENDPROPERTIES\n"
        "STARTCHAR l\nENCODING 108\nDWIDTH 2 0\nBBX 1 7 0 0\nBITMAP\n80\n80\n80\n80\n80\n80\n80\nENDCHAR\n"
        "STARTCHAR i\nENCODING 105\nDWIDTH 2 0\nBBX 1 7 0 0\nBITMAP\n80\n00\n80\n80\n80\n80\n80\nENDCHAR\n"
        "STARTCHAR !\nENCODING 33\nDWIDTH 3 0\nBBX 1 7 1 0\nBITMAP\n80\n80\n80\n80\n80\n00\n80\nENDCHAR\n"
        "ENDFONT\n";
    PaintFont thin; std::string err;
    assert(PaintFont::fromBdf(bdf, thin, err));
    const HgrColor colours[] = {HgrColor::Violet, HgrColor::Green, HgrColor::Blue, HgrColor::Orange};
    bool someRowWasLost = false;
    for (const PaintFont& f : {PaintFont::builtin(), thin})
    for (const std::string text : {"l", "i", "!", "Hello |", "il!1"})
        for (int x0 : {0, 1, 7, 100, 101})
            for (HgrColor c : colours) {
                const int parity = (c == HgrColor::Violet || c == HgrColor::Blue) ? 0 : 1;
                std::map<int, std::set<int>> lit, before, after;
                layoutText(f, text, x0, 10, x0, 280, 192, [&](int px, int py) {
                    lit[py].insert(px);
                    if ((px & 1) == parity) before[py].insert(px);            // the old rule
                    after[py].insert(texttool::textStampColumn(px, c, false));
                });
                for (const auto& [y, xs] : lit) {
                    assert(!after[y].empty());                              // nothing vanishes
                    for (int x : before[y]) assert(after[y].count(x));     // only adds
                    for (int x : after[y]) assert((x & 1) == parity && x >= 0 && x < 280);
                    if (before[y].empty()) someRowWasLost = true;
                }
            }
    assert(someRowWasLost);                                  // the defect was real
    // White, Black and DHGR draw every point where it is.
    assert(texttool::textStampColumn(5, HgrColor::White, false) == 5);
    assert(texttool::textStampColumn(5, HgrColor::Violet, true) == 5);
    assert(texttool::textStampColumn(5, HgrColor::Violet, false) == 4);
    assert(texttool::textStampColumn(0, HgrColor::Green, false) == 1);
    assert(texttool::textStampColumn(6, HgrColor::Orange, false) == 7);
}

// D8: one fallback chain whatever the font — exact, the other case, the
// font's default character, "?", a blank — and the count the panel shows.
void testFallback()
{
    // A sheet holding the capitals and "?" only (cells 63..90: '?' .. 'Z').
    const int cells = 'Z' - '?' + 1, w = cells * 4, h = 4;
    std::vector<std::uint8_t> img(static_cast<std::size_t>(w * h * 4), 255);
    for (int c = 0; c < cells; ++c)
        for (int y = 0; y < 4; ++y)
            for (int k = 0; k < 3; ++k)
                img[static_cast<std::size_t>((y * w + c * 4 + (c % 3)) * 4 + k)] = 0;
    SheetLayout l; l.cellW = 4; l.cellH = 4; l.firstCode = '?';
    PaintFont f; std::string err;
    assert(PaintFont::fromSheet(img, w, h, l, f, err));
    assert(f.glyph('a') == f.glyph('A') && f.has('A') && !f.has('a'));
    assert(f.glyph('~') == f.glyph('?'));
    assert(f.glyph(' ') == nullptr);                         // a space is a blank, never "?"
    assert(f.missingCount("Abc ~\nA") == 3);                 // b, c, ~ ; spaces and breaks aside
    assert(f.missingCount("ABC") == 0);
    // Latin-1 letters swap case too.
    const PaintFont b = PaintFont::builtin();
    assert(b.has(0xE9) && b.glyph(0x4E2D) == b.glyph('?'));
    // BDF: its DEFAULT_CHAR before "?".
    const std::string bdf =
        "STARTFONT 2.1\nFONTBOUNDINGBOX 2 2 0 0\nSTARTPROPERTIES 1\nDEFAULT_CHAR 42\nENDPROPERTIES\n"
        "STARTCHAR star\nENCODING 42\nDWIDTH 3 0\nBBX 1 1 0 0\nBITMAP\n80\nENDCHAR\n"
        "STARTCHAR q\nENCODING 63\nDWIDTH 3 0\nBBX 2 1 0 0\nBITMAP\nC0\nENDCHAR\nENDFONT\n";
    PaintFont d;
    assert(PaintFont::fromBdf(bdf, d, err));
    assert(d.glyph('x') == d.glyph('*') && d.glyph('x') != d.glyph('?'));
    // TrueType: a character the map lacks is no longer the .notdef box.
    std::string terr;
    const auto face = PaintFont::parseTrueType(makeFont(), terr);
    assert(face);
    const PaintFont t = PaintFont::fromTrueType(face, 10, 32);
    assert(t.has('A') && !t.has('a') && t.glyph('a') == t.glyph('A'));
    assert(t.resolvedCodePoint('a') == 'A' && t.resolvedCodePoint('z') == -1);
    assert(d.resolvedCodePoint('x') == '*' && f.resolvedCodePoint('~') == '?');
    assert(t.glyph('z') == nullptr);                         // no Z, no "?": a blank
    assert(t.missingCount("abz") == 3);
    assert((t.codePoints() == std::vector<std::uint32_t>{'A', 'B', 'C'}));
}

// D7: a 256-cell sheet from code 0 is CP437, like the built-in font.
void testCp437Sheet()
{
    const SheetLayout g = guessSheetLayout(128, 128);
    assert(g.firstCode == 0 && g.codePage == SheetCodePage::Cp437);
    assert(guessSheetLayout(128, 48).codePage == SheetCodePage::Latin1);   // 96 cells from 32
    assert(guessSheetLayout(128, 64).codePage == SheetCodePage::Latin1);   // 128 cells: no upper half
    assert(sheetCodePoint(0x82, SheetCodePage::Cp437) == 0xE9);
    assert(sheetCodePoint(0x82, SheetCodePage::Latin1) == 0x82);
    assert(sheetCodePoint('A', SheetCodePage::Cp437) == 'A');
    // A 16x16 sheet of 8x8 cells: ink in cell $82 only.
    std::vector<std::uint8_t> img(128u * 128u * 4u, 255);
    const int cx = (0x82 % 16) * 8, cy = (0x82 / 16) * 8;
    for (int y = 0; y < 8; ++y)
        for (int k = 0; k < 3; ++k) img[static_cast<std::size_t>(((cy + y) * 128 + cx + 2) * 4 + k)] = 0;
    PaintFont f; std::string err;
    assert(PaintFont::fromSheet(img, 128, 128, g, f, err));
    assert(lay(f, "\xC3\xA9", 0, 0, 280, 192).size() == 8);   // e acute is the cell $82
    SheetLayout latin = g; latin.codePage = SheetCodePage::Latin1;
    assert(PaintFont::fromSheet(img, 128, 128, latin, f, err));
    assert(lay(f, "\xC3\xA9", 0, 0, 280, 192).empty());       // Latin-1: cell $E9, blank
}

// U6: the machine's own characters, from the host's glyph table.
void testAppleCharset()
{
    std::array<std::array<std::uint8_t, 8>, 256> rows{};
    rows[0xC1] = {0x08, 0x14, 0x22, 0x22, 0x3E, 0x22, 0x22, 0x00};   // 'A', dot c in bit c
    rows[0xE1] = {0x00, 0x00, 0x1C, 0x20, 0x3C, 0x22, 0x3C, 0x00};   // 'a'
    rows[0xBF] = {0x1C, 0x22, 0x04, 0x08, 0x08, 0x00, 0x08, 0x00};   // '?'
    const PaintFont up = PaintFont::fromAppleCharset(rows, false);
    assert(up.lineHeight() == 8 && up.glyph('A')->advance == 7 && up.glyph('A')->w == 7);
    assert(up.glyph('A')->lit(3, 0) && !up.glyph('A')->lit(0, 0));    // bit 3 of $08
    assert(!up.has('a') && up.glyph('a') == up.glyph('A'));          // no lower case: capitals
    assert(lay(up, "A", 0, 0, 280, 192).size() == 16);
    const PaintFont lo = PaintFont::fromAppleCharset(rows, true);
    assert(lo.has('a') && lo.glyph('a') != lo.glyph('A'));
    assert(lo.glyph('a')->lit(2, 2) && lo.glyph('a')->lit(5, 3));
    assert(!lo.has(0x7F) && !lo.has(0x1F));
}

// The settings strings: the 2026-12-03 one still parses, the v2 one round-trips.
void testSettingsStrings()
{
    FontSettings f;
    assert(parseFontSettings("24 20 8 8 32 0 1 0 /Users/me/My Fonts/Some Font.ttf", f));
    assert(f.source == FontSource::File && f.px == 24 && f.threshold == 20 && f.sheet.proportional);
    assert(f.path == "/Users/me/My Fonts/Some Font.ttf");
    assert(f.sheet.codePage == SheetCodePage::Latin1);       // what the old sheets were read as
    assert(parseFontSettings("16 28 8 8 0 1 0 1 C:\\fonts\\sheet.png", f));
    assert(f.source == FontSource::Builtin && f.path == "C:\\fonts\\sheet.png" && f.sheet.invert);
    assert(parseFontSettings("99999 0 900 0 -4 0 0 0 x.ttf", f));                   // clamped
    assert(f.px == PaintFont::kMaxPx && f.threshold == 1 && f.sheet.cellW == 128 &&
           f.sheet.cellH == 1 && f.sheet.firstCode == 0);
    FontSettings untouched;
    untouched.px = 33;
    for (const char* bad : {"", "hello", "16 28 8 8 32 0 0 0", "16 28 8 8 32 0 0 0 ",
                            "v2 1 16 28 8 8 32 0 0 0 ", "v2 7 16 28 8 8 32 0 0 0 x",
                            "v2 1 16 28 8 8 32 0 0 5 x"})
        assert(!parseFontSettings(bad, untouched) && untouched.px == 33);

    FontSettings w;
    w.source = FontSource::File; w.px = 40; w.threshold = 16; w.path = "/a b/c.png";
    w.sheet.cellW = 6; w.sheet.cellH = 9; w.sheet.firstCode = 0; w.sheet.invert = true;
    w.sheet.codePage = SheetCodePage::Cp437;
    FontSettings r;
    assert(parseFontSettings(formatFontSettings(w), r) && r == w);
    FontSettings apple;
    apple.source = FontSource::AppleII; apple.px = 12;
    assert(parseFontSettings(formatFontSettings(apple), r) && r.source == FontSource::AppleII &&
           r.path.empty() && r.px == 12);
    assert(formatFontSettings(FontSettings{}).empty());     // the built-in: nothing to keep
}

// U2: the recent fonts — most recent first, one a path, eight at most.
void testRecents()
{
    std::vector<FontSettings> list;
    const auto font = [](const std::string& path, int px) {
        FontSettings f; f.source = FontSource::File; f.path = path; f.px = px; return f;
    };
    for (int i = 0; i < 10; ++i) pushRecentFont(list, font("/f" + std::to_string(i) + ".ttf", 10 + i));
    assert(list.size() == kMaxRecentFonts && list.front().path == "/f9.ttf" && list.back().path == "/f2.ttf");
    pushRecentFont(list, font("/f5.ttf", 50));                // again: to the front, its new settings
    assert(list.size() == kMaxRecentFonts && list.front().path == "/f5.ttf" && list.front().px == 50);
    assert(std::count_if(list.begin(), list.end(), [](const FontSettings& e) { return e.path == "/f5.ttf"; }) == 1);
    FontSettings builtin;
    pushRecentFont(list, builtin);                            // not a file: not remembered
    assert(list.front().path == "/f5.ttf");
    dropRecentFont(list, "/f9.ttf");
    assert(list.size() == kMaxRecentFonts - 1);
    const std::vector<FontSettings> back = parseRecentFonts(formatRecentFonts(list));
    assert(back == list);
    assert(parseRecentFonts("garbage\nv2 1 16 28 8 8 32 0 0 0 /x.ttf\nv2 1 20 28 8 8 32 0 0 0 /x.ttf").size() == 1);
}

// U3: the folders a system keeps its fonts in.
void testFontFolders()
{
    const auto mac = fontFolderCandidates(FontPlatform::MacOS, "/Users/me", "", "");
    assert((mac == std::vector<FontFolder>{{"/Users/me/Library/Fonts", true, false},
                                           {"/Library/Fonts", false, false},
                                           {"/System/Library/Fonts", false, false},
                                           {"/System/Library/Fonts/Supplemental", false, false}}));
    assert(fontFolderCandidates(FontPlatform::MacOS, "", "", "").size() == 3);   // no home: none of yours
    const auto win = fontFolderCandidates(FontPlatform::Windows, "C:\\Users\\me",
                                          "C:\\Users\\me\\AppData\\Local", "C:\\Windows\\");
    assert((win == std::vector<FontFolder>{
        {"C:\\Users\\me\\AppData\\Local\\Microsoft\\Windows\\Fonts", true, false},
        {"C:\\Windows\\Fonts", false, false}}));
    const auto lin = fontFolderCandidates(FontPlatform::Linux, "/home/me/", "", "");
    assert((lin == std::vector<FontFolder>{{"/home/me/.local/share/fonts", true, true},
                                           {"/home/me/.fonts", true, true},
                                           {"/usr/local/share/fonts", false, true},
                                           {"/usr/share/fonts", false, true}}));
    assert(fontFolderCandidates(FontPlatform::None, "/home/me", "x", "y").empty());   // the browser
}

// U3 / U4: names.
void testNames()
{
    for (const char* yes : {"a.ttf", "B.TTF", "c.Ttc", "d.otf", "e.bdf", "/x/y/Some Font.OTF"})
        assert(isFontFileName(yes));
    for (const char* no : {"ttf", "a.ttf.zip", "a.png", "/fonts.ttf/readme", "a.woff", "a."})
        assert(!isFontFileName(no));
    assert(isFontPictureName("sheet.PNG") && isFontPictureName("a.bmp") && isFontPictureName("a.gif"));
    assert(!isFontPictureName("a.jpg") && !isFontPictureName("a.ttf"));
    assert(fontDisplayName("/Library/Fonts/Courier_New-Bold.ttf") == "Courier New Bold");
    assert(fontDisplayName("C:\\Windows\\Fonts\\arial.ttf") == "arial");
    assert(fontDisplayName(".hidden") == ".hidden");
}

// U3: the search — every word, case ignored; sorted, one entry a file name.
void testSearch()
{
    assert(fontNameMatches("DejaVu Sans Mono Bold", "mono BOLD"));
    assert(fontNameMatches("DejaVu Sans Mono Bold", "  "));
    assert(!fontNameMatches("DejaVu Sans Mono Bold", "mono italic"));
    assert(fontNameMatches("Courier New", "ourier"));
    std::vector<FontFileEntry> e = {
        {"/u/zeta.ttf", "zeta", true}, {"/s/Alpha.ttf", "Alpha", false},
        {"/s/beta.otf", "beta", false}, {"/s2/ZETA.TTF", "ZETA", false},   // same name, later folder
        {"/s/alpha bold.ttf", "alpha bold", false}};
    sortFontEntries(e);
    assert(e.size() == 4);
    assert(e[0].display == "Alpha" && e[1].display == "alpha bold" && e[2].display == "beta");
    assert(e[3].path == "/u/zeta.ttf" && e[3].user);           // the first folder's copy
    assert((filterFontEntries(e, "ALPHA") == std::vector<int>{0, 1}));
    assert((filterFontEntries(e, "alpha bold") == std::vector<int>{1}));
    assert(filterFontEntries(e, "").size() == 4);
    assert(filterFontEntries(e, "gamma").empty());
}

// U3: the scan reads names only, bounded, and follows no folder link.
void testScan()
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path root = pom2test::tempDir() /
                          ("pom2_paint_font_scan_" + std::to_string(static_cast<long>(std::time(nullptr))));
    fs::remove_all(root, ec);
    fs::create_directories(root / "user" / "sub" / "deeper", ec);
    fs::create_directories(root / "system", ec);
    const auto put = [&](const fs::path& p, const std::string& bytes) {
        std::ofstream(p, std::ios::binary) << bytes;
    };
    put(root / "user" / "Mine-Regular.ttf", std::string("\0\1\0\0", 4) + std::string(12, '\0'));
    put(root / "user" / "sub" / "Cff.otf", "OTTO" + std::string(12, '\0'));
    put(root / "user" / "sub" / "deeper" / "Deep.bdf", "STARTFONT 2.1\n");
    put(root / "user" / "readme.txt", "not a font");
    put(root / "system" / "mine-regular.TTF", "dup");          // the same name: the user's wins
    put(root / "system" / "Sys.ttc", std::string("ttcf\0\1\0\0\0\0\0\1\0\0\0\x10", 16) + "OTTO");
    fs::create_directory_symlink(root / "user", root / "user" / "sub" / "loop", ec);   // a loop
    const bool linked = !ec;

    bool truncated = true;
    const auto all = scanFontFolders({{pom2::utf8(root / "user"), true, true},
                                      {pom2::utf8(root / "system"), false, false},
                                      {pom2::utf8(root / "absent"), false, true}}, &truncated);
    assert(!truncated);
    std::vector<std::string> names;
    for (const FontFileEntry& f : all) names.push_back(f.display);
    assert((names == std::vector<std::string>{"Cff", "Deep", "Mine Regular", "Sys"}));
    assert(all[2].user && !all[3].user);
    (void)linked;                                             // with or without the link: 4 files

    // Not recursive: the sub-folders stay unread.
    const auto flat = scanFontFolders({{pom2::utf8(root / "user"), true, false}});
    assert(flat.size() == 1 && flat[0].display == "Mine Regular");

    assert(peekFontOutline(all[0].path) == FontOutline::PostScript);   // OTTO
    assert(peekFontOutline(all[3].path) == FontOutline::PostScript);   // a collection of CFF
    assert(peekFontOutline(all[2].path) == FontOutline::TrueType);
    assert(peekFontOutline(pom2::utf8(root / "nothing.ttf")) == FontOutline::Unknown);
    fs::remove_all(root, ec);
}

} // namespace

int main()
{
    testBuiltin();
    testUtf8();
    testSheet();
    testBdf();
    testTrueType();
    testTrueTypeWorkBound();
    testTrueTypeCompositeBudget();
    testTrueTypeBoxBound();
    testDejaVu();
    testKeyRouting();
    testCaretRescale();
    testStampColumns();
    testFallback();
    testCp437Sheet();
    testAppleCharset();
    testSettingsStrings();
    testRecents();
    testFontFolders();
    testNames();
    testSearch();
    testScan();
    std::printf("paint_font: OK\n");
    return 0;
}
