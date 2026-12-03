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

#include "HgrFont.h"
#include "PaintFont.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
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
    for (std::size_t n = 0; n < bdf.size(); ++n)
        (void)PaintFont::fromBdf(bdf.substr(0, n), f, err);
}

// ── a TrueType font written here: 1000 units, ascent 1000, descent 0 ───────
struct Bytes {
    std::vector<std::uint8_t> v;
    void b(int x)  { v.push_back(static_cast<std::uint8_t>(x)); }
    void w(int x)  { b(x >> 8); b(x); }
    void l(std::uint32_t x) { w(static_cast<int>(x >> 16)); w(static_cast<int>(x & 0xFFFF)); }
    void pad()     { while (v.size() % 4) b(0); }
};

// Glyph 1: the square (0,0)-(500,500). Glyph 2: it, twice, the second moved
// 500 right and up. Glyph 3: a composite of itself.
std::vector<std::uint8_t> makeFont()
{
    Bytes square;
    square.w(1); square.w(0); square.w(0); square.w(500); square.w(500);
    square.w(3); square.w(0);
    for (int i = 0; i < 4; ++i) square.b(1);
    for (int d : {0, 0, 500, 0}) square.w(d);      // x: 0, 0, 500, 500
    for (int d : {0, 500, 0, -500}) square.w(d);   // y: 0, 500, 500, 0
    square.pad();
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
    for (const Bytes* g : {&square, &two, &loop}) {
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

} // namespace

int main()
{
    testBuiltin();
    testUtf8();
    testSheet();
    testBdf();
    testTrueType();
    testDejaVu();
    std::printf("paint_font: OK\n");
    return 0;
}
