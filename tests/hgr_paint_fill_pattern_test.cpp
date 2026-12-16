// Paint editor model pins — bug hunt #11.
//
//  1. fillRegion honours the MacPaint fill pattern. The tool panel offers the
//     pattern strip for the Fill tool in every mode and the three 16-colour
//     fills sample it; the 280-HGR fill was the one tool that filled solid.
//  2. rotateClipCW is block-aware for lo-res clips. A GR/DLGR clip is stored
//     at canvas-pixel resolution but one sample is a 7x4 block; the sample-
//     space transpose turned a 3x3-block selection into a 2x6 smear with a
//     whole source column dropped.
//  3. Two-colour patterns (2026-12-16): fillRegion's old output is
//     fillRegionMix's with a black secondary, byte for byte (against the old
//     recolour loop, kept here as the oracle); every pattern x every pair of
//     colours writes exactly its two colours' bits, one bit 7 per byte (the
//     byte cells of two hue groups), decoding to only those two hues where
//     both are hues, never lighting two neighbouring dots (white); the white
//     25 % comes in both column phases; "none" leaves the page.
//  4. Four-ink shades (testFourInkShades): the rule's own table.

#include "hgrpaint/HgrConvert.h"
#include "hgrpaint/HgrPaintModel.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

using namespace hgrpaint;

namespace {

void renderPage(const uint8_t* page8k, uint32_t* out)
{
    for (int y = 0; y < kHiresHeight; ++y)
        hgrDecodeScanlineRgb(page8k + hgrByteOffset(0, y), out + static_cast<size_t>(y) * kHiresWidth);
}

int litInside(const uint8_t* page, int x0, int y0, int x1, int y1)
{
    int n = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            if (pixelOn(page, x, y)) ++n;
    return n;
}


// The editor's eight patterns (HgrPaintEditorTables.h, which needs ImGui).
const uint8_t kRows[8][8] = {
    {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF}, {0xAA,0x55,0xAA,0x55,0xAA,0x55,0xAA,0x55},
    {0x88,0x00,0x22,0x00,0x88,0x00,0x22,0x00}, {0x77,0xFF,0xDD,0xFF,0x77,0xFF,0xDD,0xFF},
    {0xFF,0x00,0x00,0x00,0xFF,0x00,0x00,0x00}, {0x11,0x11,0x11,0x11,0x11,0x11,0x11,0x11},
    {0x11,0x22,0x44,0x88,0x11,0x22,0x44,0x88}, {0xFF,0x08,0x08,0x08,0xFF,0x80,0x80,0x80}};
std::function<bool(int, int)> patternFn(int i)
{
    return [i](int x, int y) { return ((kRows[i][y & 7] >> (x & 7)) & 1) != 0; };
}
const HgrColor kAll[6] = {HgrColor::Black, HgrColor::White, HgrColor::Violet,
                          HgrColor::Green, HgrColor::Blue, HgrColor::Orange};
const char* nameOf(HgrColor c)
{
    static const char* n[6] = {"black", "white", "violet", "green", "blue", "orange"};
    return n[static_cast<int>(c)];
}

// A page with something on it: stripes of solid colours, white bars, a
// diagonal, both bit 7 values.
std::vector<uint8_t> scene()
{
    std::vector<uint8_t> page(kHiresSize, 0);
    for (int y = 0; y < kHiresHeight; ++y)
        for (int b = 0; b < 40; ++b) {
            uint8_t v = 0;
            switch ((b / 5 + y / 24) % 5) {
            case 0: v = 0x00; break;
            case 1: v = 0xAA; break;     // orange
            case 2: v = 0x55; break;     // violet
            case 3: v = 0x7F; break;     // white
            default: v = static_cast<uint8_t>(((b + y) & 1) ? 0xD5 : 0x2A); break;
            }
            page[hgrByteOffset(0, y) + b] = v;
        }
    return page;
}

int g_mixFailures = 0;
void mixFail(const std::string& s)
{
    if (g_mixFailures++ < 20) std::printf("FAIL: %s\n", s.c_str());
}

// 3a. The old recolour, verbatim (fillRegion until 2026-12-16): clear the
// region, then stamp c's parity, the pattern read per dot (black, white) or
// per pair (a hue), its gaps left black.
void legacyRecolour(uint8_t* page, const std::vector<std::pair<int, int>>& region, HgrColor c,
                    const std::function<bool(int, int)>& pattern)
{
    for (auto& p : region) plotPage(page, p.first, p.second, HgrColor::Black);
    if (c == HgrColor::Black) return;
    const int parity = (c == HgrColor::Violet || c == HgrColor::Blue)  ? 0
                     : (c == HgrColor::Green  || c == HgrColor::Orange) ? 1 : -1;
    for (auto& p : region) {
        if (pattern && !pattern(parity < 0 ? p.first : p.first >> 1, p.second)) continue;
        if (parity < 0)                   plotPage(page, p.first, p.second, c);
        else if ((p.first & 1) == parity) plotPage(page, p.first, p.second, c);
    }
}

void testLegacyIdentity()
{
    const std::vector<uint8_t> base = scene();
    const int seeds[][2] = {{3, 3}, {40, 30}, {140, 96}, {277, 150}, {100, 190}};
    int cases = 0;
    for (const auto& sd : seeds) {
        // The region, found without the mix code: the dots a solid white
        // fill and a solid black one leave different.
        std::vector<uint8_t> w = base, k = base;
        fillRegion(w.data(), sd[0], sd[1], HgrColor::White, renderPage);
        fillRegion(k.data(), sd[0], sd[1], HgrColor::Black, renderPage);
        std::vector<std::pair<int, int>> region;
        for (int y = 0; y < kHiresHeight; ++y)
            for (int x = 0; x < kHiresWidth; ++x)
                if (pixelOn(w.data(), x, y) != pixelOn(k.data(), x, y)) region.emplace_back(x, y);
        if (region.empty()) { mixFail("empty region"); continue; }
        for (int i = 0; i < 8; ++i)
            for (HgrColor c : kAll) {
                std::vector<uint8_t> now = base, old = base;
                fillRegion(now.data(), sd[0], sd[1], c, renderPage, patternFn(i));
                legacyRecolour(old.data(), region, c, patternFn(i));
                ++cases;
                if (now != old)
                    mixFail("fill " + std::string(nameOf(c)) + " pattern " + std::to_string(i) +
                            " at (" + std::to_string(sd[0]) + "," + std::to_string(sd[1]) +
                            ") differs from the old fill");
                // And the mix spelled out, black secondary: the same bytes.
                std::vector<uint8_t> mix = base;
                HgrMix m;
                m.primary = c;
                fillRegionMix(mix.data(), sd[0], sd[1], m, renderPage, patternFn(i));
                if (mix != now) mixFail("fillRegionMix {c, Black} != fillRegion(c)");
            }
    }
    std::printf("  the old fill, byte for byte (%d cases): %s\n", cases, g_mixFailures ? "FAIL" : "OK");
}

// 3b. Every pattern x primary x secondary (or none): the bits are the two
// colours' own, one bit 7 per byte, and two hues decode to those two only.
void testTwoColours()
{
    int cases = 0;
    const int before = g_mixFailures;
    for (int i = 0; i < 8; ++i)
        for (HgrColor p : kAll)
            for (int si = 0; si <= 6; ++si)
                for (int shift = 0; shift <= 1; ++shift) {
                    HgrMix m;
                    m.primary = p;
                    m.secondaryNone = si == 6;
                    m.secondary = si == 6 ? HgrColor::Black : kAll[si];
                    m.shift = shift;
                    const std::vector<uint8_t> base = scene();
                    std::vector<uint8_t> page(kHiresSize, 0);
                    // A cleared page: the flood takes it all.
                    fillRegionMix(page.data(), 140, 96, m, renderPage, patternFn(i));
                    std::vector<uint8_t> over = base;   // and over a picture (none: it shows)
                    for (int y = 0; y < kHiresHeight; ++y)
                        for (int x = 0; x < kHiresWidth; ++x) {
                            HgrColor col;
                            if (!hgrMixAt(m, patternFn(i), x, y, col)) continue;
                            if (hgrMixYields(m, patternFn(i), x, y)) col = HgrColor::Black;
                            hgrSetDot(over.data(), x, y, col, hgrMixWhiteGroup(m));
                        }
                    ++cases;
                    const std::string what = std::string(nameOf(p)) + "/" +
                        (m.secondaryNone ? "none" : nameOf(m.secondary)) + " pattern " +
                        std::to_string(i) + " shift " + std::to_string(shift);
                    const int wg = hgrMixWhiteGroup(m);
                    for (const auto* pg : {&page, &over})
                        for (int y = 0; y < kHiresHeight; ++y)
                            for (int b = 0; b < 40; ++b) {
                                const uint8_t byte = (*pg)[hgrByteOffset(0, y) + b];
                                int group = -1;   // the hue group this byte's lit hue dots need
                                bool clash = false;
                                for (int k = 0; k < 7; ++k) {
                                    const int x = b * 7 + k;
                                    HgrColor col;
                                    const bool lit = (byte >> k) & 1;
                                    if (!hgrMixAt(m, patternFn(i), x, y, col)) {
                                        const bool was = pg == &page ? false
                                                       : ((base[hgrByteOffset(x, y)] >> k) & 1);
                                        if (lit != was) mixFail(what + ": a none dot changed");
                                        continue;
                                    }
                                    const int par = (col == HgrColor::Violet || col == HgrColor::Blue) ? 0 : 1;
                                    // A secondary hue dot touching a primary one stays dark.
                                    const bool want = col == HgrColor::White ||
                                                      (isPairHue(col) && (x & 1) == par &&
                                                       !hgrMixYields(m, patternFn(i), x, y));
                                    if (lit != want) { mixFail(what + ": dot " + std::to_string(x) + " row " + std::to_string(y) + " is not its colour's"); continue; }
                                    int need = isPairHue(col) && lit ? hueGroup(col)
                                             : (col == HgrColor::White ? wg : -1);
                                    if (need >= 0) {
                                        if (group >= 0 && group != need) clash = true;
                                        group = need;
                                    }
                                }
                                if (clash) mixFail(what + ": two hue groups in one byte");
                                else if (group >= 0 && ((byte >> 7) & 1) != group)
                                    mixFail(what + ": bit 7 is not its colours' group");
                            }
                    // Two hues (or a hue over black): every lit dot reads as
                    // one of the two (colorAt, which wants three lit in a row
                    // for white — two cells of hues never light three).
                    // Two hues never light neighbouring dots (white sliver).
                    if (isPairHue(p) && !m.secondaryNone && isPairHue(m.secondary))
                        for (int y = 0; y < kHiresHeight; ++y)
                            for (int x = 0; x + 1 < kHiresWidth; ++x)
                                if (pixelOn(page.data(), x, y) && pixelOn(page.data(), x + 1, y)) {
                                    mixFail(what + ": dots " + std::to_string(x) + "," +
                                            std::to_string(x + 1) + " row " + std::to_string(y) +
                                            " both lit (white)");
                                    y = kHiresHeight;
                                    break;
                                }
                    if (isPairHue(p) && (m.secondaryNone || isPairHue(m.secondary) ||
                                         m.secondary == HgrColor::Black))
                        for (int y = 0; y < kHiresHeight; ++y)
                            for (int x = 0; x < kHiresWidth; ++x) {
                                if (!pixelOn(page.data(), x, y)) continue;
                                const HgrColor got = colorAt(page.data(), x, y);
                                if (got != p && (m.secondaryNone || got != m.secondary))
                                    mixFail(what + ": dot " + std::to_string(x) + " row " +
                                            std::to_string(y) + " reads " + nameOf(got));
                            }
                }
    std::printf("  two colours, %d mixes, bits and bit 7 true: %s\n", cases,
                g_mixFailures == before ? "OK" : "FAIL");
}

// 3c. The cell table, and the 25 % white in both column phases.
void testCellsAndPhases()
{
    const int before = g_mixFailures;
    HgrMix m;
    if (hgrMixCell(m) != MixCell::Dot) mixFail("white/black is not read per dot");
    m.secondary = HgrColor::Orange;
    if (hgrMixCell(m) != MixCell::Pair) mixFail("white/orange is not read per pair");
    m.primary = HgrColor::Green;
    if (hgrMixCell(m) != MixCell::Byte) mixFail("green/orange is not read per byte");
    m.primary = HgrColor::Blue;
    if (hgrMixCell(m) != MixCell::Pair) mixFail("blue/orange is not read per pair");
    m.primary = HgrColor::Violet; m.secondaryNone = true;
    if (hgrMixCell(m) != MixCell::Pair) mixFail("violet/none is not read per pair");

    for (int bit7 = 0; bit7 <= 1; ++bit7)
        for (int shift = 0; shift <= 1; ++shift) {
            std::vector<uint8_t> page(kHiresSize, static_cast<uint8_t>(bit7 ? 0x80 : 0x00));
            HgrMix w;
            w.shift = shift;
            fillRegionMix(page.data(), 140, 96, w, renderPage, patternFn(2));   // 25 %
            const HgrColor want = shift ? (bit7 ? HgrColor::Blue : HgrColor::Violet)
                                        : (bit7 ? HgrColor::Orange : HgrColor::Green);
            int lit = 0;
            for (int y = 0; y < kHiresHeight; ++y)
                for (int x = 0; x < kHiresWidth; ++x)
                    if (pixelOn(page.data(), x, y)) {
                        ++lit;
                        if (colorAt(page.data(), x, y) != want)
                            mixFail(std::string("white 25 % shift ") + std::to_string(shift) +
                                    " bit 7 " + std::to_string(bit7) + " has a " +
                                    nameOf(colorAt(page.data(), x, y)) + " dot");
                    }
            if (lit != kHiresWidth * kHiresHeight / 8) mixFail("white 25 % lit " + std::to_string(lit));
        }
    std::printf("  cells, and white 25 %% orange/blue (green/violet) by the shift: %s\n",
                g_mixFailures == before ? "OK" : "FAIL");
}
// 4. Rows — POM2's rule, inspired by Blazing Paddles' MIX (seen running it,
// 2026-12-16): the primary on every EVEN line, the secondary on every odd
// one, each line written whole as Fill writes that colour (hgrSetDot, the
// mix's white group). So a line holds ONE colour: a hue lights all 140 dots
// of its parity, never a dot of the other column, with its own bit 7 in
// every byte of the line — opposite groups mix with no clash, either order.
// With "none" the odd lines keep what they had.
std::function<bool(int, int)> rowsFn()
{
    return [](int, int y) { return (y & 1) == 0; };
}

void testRows()
{
    const int before = g_mixFailures;
    int cases = 0;
    for (HgrColor p : kAll)
        for (int si = 0; si <= 6; ++si) {
            const bool none = si == 6;
            const HgrColor sc = none ? HgrColor::Black : kAll[si];
            for (int bit7 = 0; bit7 <= 1; ++bit7) {
                const std::vector<uint8_t> start(kHiresSize, static_cast<uint8_t>(bit7 ? 0x80 : 0x00));
                std::vector<uint8_t> page = start;
                HgrMix m;
                m.primary = p; m.secondary = sc; m.secondaryNone = none;
                fillRegionMix(page.data(), 140, 96, m, renderPage, rowsFn());
                ++cases;
                const std::string tag = std::string(nameOf(p)) + "/" + (none ? "none" : nameOf(sc)) +
                                        " bit 7 " + std::to_string(bit7);
                for (int y = 0; y < kHiresHeight; ++y) {
                    const uint8_t* row = &page[hgrByteOffset(0, y)];
                    const uint8_t* old = &start[hgrByteOffset(0, y)];
                    if ((y & 1) && none) {
                        if (!std::equal(row, row + 40, old)) mixFail("rows " + tag + ": a 'none' line changed");
                        continue;
                    }
                    const HgrColor c = (y & 1) ? sc : p;
                    // The line as that colour written alone over the whole line.
                    std::vector<uint8_t> want = start;
                    for (int x = 0; x < kHiresWidth; ++x) hgrSetDot(want.data(), x, y, c, hgrMixWhiteGroup(m));
                    if (!std::equal(row, row + 40, &want[hgrByteOffset(0, y)])) {
                        mixFail("rows " + tag + ": line " + std::to_string(y) + " is not solid " + nameOf(c));
                        break;
                    }
                    const int g = hueGroup(c);
                    if (g < 0) continue;
                    int lit = 0;
                    for (int x = 0; x < kHiresWidth; ++x) {
                        if (!pixelOn(page.data(), x, y)) continue;
                        ++lit;
                        if (colorAt(page.data(), x, y) != c) {
                            mixFail("rows " + tag + ": a " + nameOf(colorAt(page.data(), x, y)) + " dot");
                            break;
                        }
                    }
                    for (int b = 0; b < 40; ++b)
                        if ((row[b] >> 7) != g) { mixFail("rows " + tag + ": a byte of the wrong group"); break; }
                    if (lit != kHiresWidth / 2) mixFail("rows " + tag + ": " + std::to_string(lit) + " dots lit");
                }
            }
        }
    std::printf("  Rows: one colour a line, primary on even lines, %d cases: %s\n", cases,
                g_mixFailures == before ? "OK" : "FAIL");
}

// 5. Greys — POM2's rule: a black/white mix with `pairCells` reads the
// pattern once a dot PAIR, so its dots come in lit or dark pairs ("##.."):
// never a lone lit dot (which the screen shows as a colour). Without it the
// mix is read per dot, as before. A mix with a hue is read per pair anyway:
// the flag changes nothing there, byte for byte.
void testGreys()
{
    const int before = g_mixFailures;
    HgrMix g;
    g.pairCells = true;
    if (hgrMixCell(g) != MixCell::Pair) mixFail("greys: white/black is not read per pair");
    for (int pat = 1; pat < 8; ++pat)
        for (int bit7 = 0; bit7 <= 1; ++bit7)
            for (int swap = 0; swap <= 1; ++swap) {
                std::vector<uint8_t> page(kHiresSize, static_cast<uint8_t>(bit7 ? 0x80 : 0x00));
                HgrMix m;
                m.primary = swap ? HgrColor::Black : HgrColor::White;
                m.secondary = swap ? HgrColor::White : HgrColor::Black;
                m.pairCells = true;
                fillRegionMix(page.data(), 140, 96, m, renderPage, patternFn(pat));
                for (int y = 0; y < kHiresHeight; ++y)
                    for (int x = 0; x < kHiresWidth; x += 2)
                        if (pixelOn(page.data(), x, y) != pixelOn(page.data(), x + 1, y)) {
                            mixFail("greys pattern " + std::to_string(pat) + ": a lone dot at " +
                                    std::to_string(x) + "," + std::to_string(y));
                            y = kHiresHeight;
                            break;
                        }
                for (int b = 0; b < kHiresSize; ++b)
                    if ((page[b] & 0x80) != (bit7 ? 0x80 : 0x00)) { mixFail("greys changed a bit 7"); break; }
            }
    // The 50 % grey: each line two dark dots, two lit, its phase two dots
    // over on the next line.
    {
        std::vector<uint8_t> page(kHiresSize, 0);
        HgrMix m;
        m.pairCells = true;
        fillRegionMix(page.data(), 140, 96, m, renderPage, patternFn(1));
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 8; ++x) {
                const bool want = (((x >> 1) + y) & 1) != 0;   // $AA: pair 1 lit
                if (pixelOn(page.data(), x, y) != want) { mixFail("greys 50 %: not ..## / ##.."); break; }
            }
    }
    for (HgrColor p : kAll)
        for (HgrColor sc : kAll) {
            if (!isPairHue(p) && !isPairHue(sc)) continue;
            std::vector<uint8_t> a = scene(), b = scene();
            HgrMix m;
            m.primary = p; m.secondary = sc;
            fillRegionMix(a.data(), 0, 0, m, renderPage, patternFn(1));
            m.pairCells = true;
            fillRegionMix(b.data(), 0, 0, m, renderPage, patternFn(1));
            if (a != b) mixFail(std::string("greys changed the hue mix ") + nameOf(p) + "/" + nameOf(sc));
        }
    std::printf("  greys: dot pairs for black/white, no change with a hue: %s\n",
                g_mixFailures == before ? "OK" : "FAIL");
}

// 6. The pens as a value: the recent list and its settings string.
void testPenMixes()
{
    const int before = g_mixFailures;
    std::vector<PenMix> list;
    PenMix a; a.primary = 2; a.secondary = 5; a.pattern = 8;
    PenMix b; b.sixteen = true; b.primary = 13; b.secondary = 6; b.pattern = 1; b.shift = 1; b.none = true;
    PenMix c; c.primary = 1; c.secondary = 0; c.pattern = 1; c.greys = true;
    rememberPenMix(list, a, 3);
    rememberPenMix(list, b, 3);
    rememberPenMix(list, c, 3);
    rememberPenMix(list, a, 3);   // again: back to the front, not twice
    if (list.size() != 3 || list[0] != a || list[1] != c || list[2] != b) mixFail("recent order");
    PenMix d; d.primary = 3; d.pattern = 2;
    rememberPenMix(list, d, 3);
    if (list.size() != 3 || list[0] != d || list[2] != c) mixFail("recent cap");
    const std::string text = formatPenMixes(list);
    if (parsePenMixes(text, 9, 8) != list) mixFail("recent round trip: " + text);
    // Malformed entries are skipped, values clamped, the count capped.
    const auto parsed = parsePenMixes("0,9,1,99,3,1,1;junk;;1,20,-1,2,0,0,1;1,4,2,1,0,0,0;0,1,2", 9, 8);
    if (parsed.size() != 2) mixFail("recent parse kept " + std::to_string(parsed.size()) + " entries");
    else {
        if (parsed[0].primary != 5 || parsed[0].pattern != 8 || parsed[0].shift != 1 || !parsed[0].greys)
            mixFail("recent parse: clamping");
        if (!parsed[1].sixteen || parsed[1].primary != 4 || parsed[1].greys) mixFail("recent parse: 16 colours");
    }
    if (!parsePenMixes("", 9, 8).empty()) mixFail("recent parse of nothing");
    if (parsePenMixes(text + ";" + text, 9, 2).size() != 2) mixFail("recent parse cap");
    std::printf("  recent mixes: order, cap, settings string: %s\n", g_mixFailures == before ? "OK" : "FAIL");
}
// 3f. Four-ink shades (2026-12-16), the rule's own table: every ordered pair
// of the six colours x the six levels x both phases (Shift). Each line of a
// hue shows only its hue, white and black; a black line beside a hue only
// that hue's dots; every byte a line lights carries that line's bit 7; at
// most four tints in a cell; Shift moves the texture two dots; six
// different levels; a few rows spelled out from the rule in words (DEV.md
// "Four-ink shades"), and the settings string with a shade.
char pixelLetter(const uint8_t* row, int X)
{
    const int x = 2 * X;
    const bool e = (row[x / 7] >> (x % 7)) & 1, o = (row[(x + 1) / 7] >> ((x + 1) % 7)) & 1;
    return e ? (o ? 'W' : 'V') : (o ? 'G' : 'K');
}
std::string dotString(HgrColor a, HgrColor b, int level, int y)
{
    std::string s;
    for (int x = 0; x < 8; ++x) s += hgrShadeDot(a, b, level, x, y) ? '#' : '.';
    return s;
}
void testFourInkShades()
{
    const int before = g_mixFailures;
    int cases = 0;
    for (HgrColor a : kAll)
        for (HgrColor b : kAll) {
            std::vector<std::vector<uint8_t>> levels;
            for (int level = 1; level <= kShadeLevels; ++level)
                for (int shift = 0; shift <= 1; ++shift) {
                    ++cases;
                    HgrMix m;
                    m.primary = a; m.secondary = b; m.shade = level; m.shift = shift;
                    std::vector<uint8_t> bytes;
                    hgrMixStrip(m, {}, 0, 8, bytes);
                    const std::string tag = std::string(nameOf(a)) + "/" + nameOf(b) + " shade " +
                                            std::to_string(level) + (shift ? " shifted" : "");
                    std::string tints;
                    for (int y = 0; y < 8; ++y) {
                        const uint8_t* row = &bytes[static_cast<size_t>(y) * 40];
                        const HgrColor own = (y & 1) ? b : a, other = (y & 1) ? a : b;
                        const int group = hgrShadeGroup(a, b, y);
                        for (int c = 0; c < 40; ++c)
                            if ((row[c] & 0x7F) && group >= 0 && (row[c] >> 7) != group) {
                                mixFail(tag + ": line " + std::to_string(y) + " byte " + std::to_string(c) +
                                        " has the wrong bit 7");
                                break;
                            }
                        const char ownL = isPairHue(own) ? ((own == HgrColor::Violet || own == HgrColor::Blue) ? 'V' : 'G') : 0;
                        const char othL = isPairHue(other) ? ((other == HgrColor::Violet || other == HgrColor::Blue) ? 'V' : 'G') : 0;
                        for (int X = 8; X < 132; ++X) {      // past the screen edge, eight-dot periods
                            const char L = pixelLetter(row, X);
                            bool ok = true;
                            if (ownL) ok = L == ownL || L == 'W' || L == 'K';
                            else if (own == HgrColor::Black && othL) ok = L == othL || L == 'K';
                            if (!ok) {
                                mixFail(tag + ": line " + std::to_string(y) + " shows a colour of neither ink");
                                break;
                            }
                            // Tint: a hue letter with the line's bit 7 (green and orange differ).
                            const std::string t = (L == 'G' || L == 'V') ? std::string(1, L) + char('0' + (row[(2 * X) / 7] >> 7))
                                                                          : std::string(1, L);
                            if (tints.find("|" + t + "|") == std::string::npos) tints += "|" + t + "|";
                        }
                    }
                    if (std::count(tints.begin(), tints.end(), '|') / 2 > 4) mixFail(tag + ": more than four tints " + tints);
                    if (shift == 0) levels.push_back(bytes);
                    // The strip lights exactly the rule's dots, Shift taking the texture two dots right.
                    for (int y = 0; y < 8; ++y)
                        for (int x = 0; x < kHiresWidth; ++x) {
                            const bool lit = (bytes[static_cast<size_t>(y) * 40 + x / 7] >> (x % 7)) & 1;
                            if (lit != hgrShadeDot(a, b, level, x - 2 * shift, y)) {
                                mixFail(tag + ": the strip is not the rule at " + std::to_string(x) + "," + std::to_string(y));
                                y = 8;
                                break;
                            }
                        }
                }
            for (size_t i = 0; i < levels.size(); ++i)
                for (size_t j = i + 1; j < levels.size(); ++j)
                    if (levels[i] == levels[j])
                        mixFail(std::string(nameOf(a)) + "/" + nameOf(b) + ": shades " + std::to_string(i + 1) +
                                " and " + std::to_string(j + 1) + " are the same");
        }
    // Rows spelled out from the rule (x = 0..7, lines 0..3).
    struct Row { HgrColor a, b; int level, y; const char* dots; };
    const Row rows[] = {
        // Two hues, level 3: green lightened (white on every other colour
        // pixel), orange darkened (black on every other), the pixels moving
        // one place every two lines.
        {HgrColor::Green, HgrColor::Orange, 3, 0, ".###.###"}, {HgrColor::Green, HgrColor::Orange, 3, 1, ".#...#.."},
        {HgrColor::Green, HgrColor::Orange, 3, 2, "##.###.#"}, {HgrColor::Green, HgrColor::Orange, 3, 3, "...#...#"},
        // Level 1 between hues of opposite dots: the white pixels a checkerboard.
        {HgrColor::Green, HgrColor::Violet, 1, 0, ".###.###"}, {HgrColor::Green, HgrColor::Violet, 1, 1, "###.###."},
        // A colour with itself, level 6: black odd lines.
        {HgrColor::Blue, HgrColor::Blue, 6, 0, "#...#..."}, {HgrColor::Blue, HgrColor::Blue, 6, 1, "........"},
        // Black with violet, level 1: three of the four violet dots, on both lines.
        {HgrColor::Black, HgrColor::Violet, 1, 0, "#...#.#."}, {HgrColor::Black, HgrColor::Violet, 1, 1, "#.#.#..."},
        // White alone, level 2: two dots of eight dark, moving four dots a line.
        {HgrColor::White, HgrColor::White, 2, 0, "######.."}, {HgrColor::White, HgrColor::White, 2, 1, "##..####"},
        // Black alone, level 4: the grey bars one dot right of level 1's.
        {HgrColor::Black, HgrColor::Black, 4, 0, ".##..##."}, {HgrColor::Black, HgrColor::Black, 1, 0, "##..##.."},
    };
    for (const Row& r : rows)
        if (dotString(r.a, r.b, r.level, r.y) != r.dots)
            mixFail(std::string(nameOf(r.a)) + "/" + nameOf(r.b) + " shade " + std::to_string(r.level) + " line " +
                    std::to_string(r.y) + ": " + dotString(r.a, r.b, r.level, r.y) + ", want " + r.dots);
    // "none": the odd lines are left alone, the even ones get the primary's own shade.
    {
        HgrMix m; m.primary = HgrColor::Green; m.secondary = HgrColor::Orange; m.secondaryNone = true; m.shade = 3;
        std::vector<uint8_t> bytes, none;
        hgrMixStrip(m, {}, 0, 4, bytes, &none);
        for (int x = 0; x < kHiresWidth; ++x)
            if (!none[kHiresWidth + x] || none[x] ||
                (((bytes[x / 7] >> (x % 7)) & 1) != hgrShadeDot(HgrColor::Green, HgrColor::Green, 3, x, 0))) {
                mixFail("a shade over \"none\"");
                break;
            }
    }
    // The settings string: a shade adds an eighth field; seven still read.
    {
        PenMix a; a.primary = 3; a.secondary = 5; a.pattern = 8; a.shade = 4;
        PenMix b; b.primary = 2; b.secondary = 0; b.pattern = 8;
        const std::string text = formatPenMixes({a, b});
        if (text != "0,3,5,8,0,0,0,4;0,2,0,8,0,0,0") mixFail("shade settings string: " + text);
        if (parsePenMixes(text, 9, 8) != std::vector<PenMix>{a, b}) mixFail("shade round trip");
        const auto old = parsePenMixes("0,3,5,8,0,0,0", 9, 8);
        if (old.size() != 1 || old[0].shade != 0) mixFail("an old seven-field entry");
        const auto bad = parsePenMixes("0,3,5,8,0,0,0,9;1,3,5,8,0,0,0,2;0,3,5,8,0,0,0,1,1", 9, 8);
        if (bad.size() != 2 || bad[0].shade != kShadeLevels || bad[1].shade != 0)
            mixFail("shade parse: clamping, 16 colours, nine fields");
    }
    std::printf("  four-ink shades, %d cases (inks, bit 7, tints, Shift, levels, rows, none, string): %s\n",
                cases, g_mixFailures == before ? "OK" : "FAIL");
}
}  // namespace

int main()
{
    // ── 1. fillRegion + pattern ──────────────────────────────────────────
    {
        auto box = [] {
            std::vector<uint8_t> page(kHiresSize, 0);
            // A white frame from (20,20) to (60,60); the interior is black.
            for (int x = 20; x <= 60; ++x) { plotPage(page.data(), x, 20, HgrColor::White); plotPage(page.data(), x, 60, HgrColor::White); }
            for (int y = 20; y <= 60; ++y) { plotPage(page.data(), 20, y, HgrColor::White); plotPage(page.data(), 60, y, HgrColor::White); }
            return page;
        };
        std::vector<uint8_t> solid = box(), patterned = box();
        const int nSolid = fillRegion(solid.data(), 40, 40, HgrColor::White, renderPage);
        auto checker = [](int x, int y) { return ((x + y) & 1) == 0; };
        const int nPat = fillRegion(patterned.data(), 40, 40, HgrColor::White, renderPage, checker);
        assert(nSolid == nPat && nSolid > 0 && "the region itself must not depend on the pattern");
        const int litSolid = litInside(solid.data(), 21, 21, 60, 60);
        const int litPat   = litInside(patterned.data(), 21, 21, 60, 60);
        assert(litSolid == 39 * 39 && "a solid fill lights the whole interior");
        int expect = 0;
        for (int y = 21; y < 60; ++y) for (int x = 21; x < 60; ++x) if (checker(x, y)) ++expect;
        if (litPat != expect)
            std::printf("FAIL: patterned fill lit %d interior pixels, want %d (solid=%d)\n", litPat, expect, litSolid);
        assert(litPat == expect && "the HGR fill ignored the fill pattern");
        for (int y = 21; y < 60; ++y)
            for (int x = 21; x < 60; ++x)
                assert(pixelOn(patterned.data(), x, y) == checker(x, y) && "wrong pixel lit");
        std::printf("  fillRegion honours the pattern: OK\n");
    }

    // ── 1b. A hue reads the pattern once a colour pair ───────────────────
    // Per dot, "V lines" lit nothing in green or orange (2026-12-14).
    {
        const auto lit = [](HgrColor c, bool (*pattern)(int, int)) {
            std::vector<uint8_t> page(kHiresSize, 0);
            fillRegion(page.data(), 40, 40, c, renderPage, pattern);
            return litInside(page.data(), 0, 0, kHiresWidth, kHiresHeight);
        };
        bool (*const patterns[])(int, int) = {
            [](int x, int) { return (x & 1) == 0; }, [](int x, int) { return (x & 1) != 0; },
            [](int x, int y) { return ((x + y) & 1) == 0; }, [](int x, int y) { return ((x + y) & 3) == 0; },
            [](int x, int y) { return (x & 1) != 0 && (y & 1) != 0; }, [](int, int y) { return (y & 1) == 0; }};
        for (const auto pattern : patterns) {
            const int violet = lit(HgrColor::Violet, pattern);
            assert(violet > 0);
            for (const HgrColor c : {HgrColor::Green, HgrColor::Blue, HgrColor::Orange})
                assert(lit(c, pattern) == violet && "a pattern's density depends on the hue");
        }
        std::printf("  a pattern is as dense in every hue: OK\n");
    }

    // ── 2. rotateClipCW, block-aware ─────────────────────────────────────
    {
        // 3x3 lo-res blocks holding 1..9, stored at canvas-pixel resolution.
        int w = 21, h = 12;
        std::vector<int8_t> idx(static_cast<size_t>(w) * h, 0);
        std::vector<HgrColor> px;
        for (int by = 0; by < 3; ++by)
            for (int bx = 0; bx < 3; ++bx)
                for (int yy = 0; yy < 4; ++yy)
                    for (int xx = 0; xx < 7; ++xx)
                        idx[static_cast<size_t>(by * 4 + yy) * w + bx * 7 + xx] = static_cast<int8_t>(by * 3 + bx + 1);
        rotateClipCW(w, h, /*sixteen=*/true, /*blockMode=*/true, px, idx);
        assert(w == 21 && h == 12 && "a 3x3-block clip stays 3x3 blocks after a rotation");
        const int want[3][3] = { {7, 4, 1}, {8, 5, 2}, {9, 6, 3} };
        for (int by = 0; by < 3; ++by)
            for (int bx = 0; bx < 3; ++bx) {
                const int got = idx[static_cast<size_t>(by * 4 + 1) * w + bx * 7 + 3];
                if (got != want[by][bx])
                    std::printf("FAIL: rotated block (%d,%d) = %d, want %d\n", bx, by, got, want[by][bx]);
                assert(got == want[by][bx]);
            }
        // Per-pixel clip: the plain transpose is unchanged.
        int pw = 3, ph = 2;
        std::vector<HgrColor> ppx = { HgrColor::White, HgrColor::Black, HgrColor::Violet,
                                      HgrColor::Green, HgrColor::Orange, HgrColor::Blue };
        std::vector<int8_t> pidx;
        rotateClipCW(pw, ph, false, false, ppx, pidx);
        assert(pw == 2 && ph == 3);
        // (x,y) -> (h-1-y, x): old (0,0)=White lands at (1,0); old (2,1)=Blue at (0,2).
        assert(ppx[0 * 2 + 1] == HgrColor::White);
        assert(ppx[2 * 2 + 0] == HgrColor::Blue);
        std::printf("  rotateClipCW keeps lo-res blocks and transposes pixels: OK\n");
    }
    // ── 3. Two-colour patterns ───────────────────────────────────────────
    testLegacyIdentity();
    testTwoColours();
    testCellsAndPhases();
    testRows();
    testGreys();
    testPenMixes();
    testFourInkShades();
    if (g_mixFailures) {
        std::printf("hgr_paint_fill_pattern: %d failure(s)\n", g_mixFailures);
        return 1;
    }
    std::printf("hgr_paint_fill_pattern OK\n");
    return 0;
}
