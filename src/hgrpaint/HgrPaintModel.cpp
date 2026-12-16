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

// Pom1 Apple 1 Emulator
// Copyright (C) 2000-2026 Verhille Arnaud
//
// HGR paint model — the emulator-agnostic bit-plotting logic behind
// HgrPaintEditor, split out so it can be unit-tested (hgr_paint_plot_smoke) with
// no GL/ImGui/emulator dependency. Carries its own copy of the Apple II row
// interleave (a hardware fact, identical on any host).

#include "HgrPaintModel.h"

#include <utility>
#include <algorithm>
#include <vector>

namespace hgrpaint {

uint16_t hgrRowAddress(int y)
{
    // Apple II HIRES non-linear memory layout: 192 lines split into 3 groups of
    // 64, each interleaved in blocks of 8 (Woz reused the row counter for DRAM
    // refresh). Page 1 base ($2000); the model works page-relative.
    const int group    = y / 64;          // 0, 1, 2
    const int subGroup = (y % 64) / 8;     // 0-7
    const int line     = y % 8;            // 0-7
    return static_cast<uint16_t>(kHiresBase)
         + static_cast<uint16_t>(group)    * 0x28
         + static_cast<uint16_t>(subGroup) * 0x80
         + static_cast<uint16_t>(line)     * 0x400;
}

int hgrByteOffset(int x, int y)
{
    // hgrRowAddress is $2000-based; subtract the base for a page-relative
    // offset (identical interleave for both pages).
    return (hgrRowAddress(y) - kHiresBase) + x / 7;
}

int hgrBit(int x) { return x % 7; }

int snapColumn(int x, HgrColor c)
{
    if (c == HgrColor::Black || c == HgrColor::White) return x;
    // Violet/Blue live on even columns, Green/Orange on odd.
    const int desiredParity = (c == HgrColor::Violet || c == HgrColor::Blue) ? 0 : 1;
    if ((x & 1) != desiredParity) x += (x > 0) ? -1 : +1;
    return x;
}

int targetOffset(int x, int y, HgrColor c)
{
    if (x < 0 || x > 279 || y < 0 || y > 191) return -1;
    const int sx = snapColumn(x, c);
    if (sx < 0 || sx > 279) return -1;
    return hgrByteOffset(sx, y);
}

int plotPage(uint8_t* page, int x, int y, HgrColor c)
{
    if (x < 0 || x > 279 || y < 0 || y > 191) return -1;
    const int sx = snapColumn(x, c);
    if (sx < 0 || sx > 279) return -1;
    const int off = hgrByteOffset(sx, y);
    const int bit = hgrBit(sx);
    const uint8_t b = page[off];
    uint8_t nb = b;
    switch (c) {
    case HgrColor::Black: nb &= static_cast<uint8_t>(~(1u << bit)); break;
    case HgrColor::White: nb |= static_cast<uint8_t>(1u << bit); break;   // palette untouched
    default:
        // Chromatic: set the byte's shared high bit to the colour's palette,
        // then light the pixel. Flipping the high bit recolours the byte's
        // other pixels — the real HGR/NTSC behaviour.
        if (c == HgrColor::Blue || c == HgrColor::Orange) nb |= 0x80u;
        else                                              nb &= 0x7Fu;
        nb |= static_cast<uint8_t>(1u << bit);
        break;
    }
    if (nb == b) return -1;
    page[off] = nb;
    return off;
}

bool pixelOn(const uint8_t* page, int x, int y)
{
    if (x < 0 || x > 279 || y < 0 || y > 191) return false;
    return (page[hgrByteOffset(x, y)] >> hgrBit(x)) & 1;
}

HgrColor colorAt(const uint8_t* page, int x, int y)
{
    if (x < 0 || x > 279 || y < 0 || y > 191) return HgrColor::Black;
    if (!pixelOn(page, x, y)) return HgrColor::Black;

    // White heuristic: a lit pixel reads white when both horizontal neighbours are
    // also lit (the dot pattern fills, so NTSC sees no isolated colour fringe).
    // pixelOn() reads the neighbour across the byte boundary and bounds-checks the
    // edges, so a white run crossing a byte boundary reads white on its bit-0/bit-6
    // edge columns too (the same-byte-only test used to mis-label those as Violet/
    // Green). For an interior bit this is identical to inspecting the two adjacent
    // bits of the same byte; an isolated lit pixel still has both neighbours off and
    // falls through to the chromatic classifier, so plotPage round-trips unchanged.
    if (pixelOn(page, x - 1, y) && pixelOn(page, x + 1, y))
        return HgrColor::White;

    // Chromatic classification: palette (byte high bit) + column parity.
    // Mirrors snapColumn: palette0 even=Violet, palette0 odd=Green,
    // palette1 even=Blue, palette1 odd=Orange.
    const bool palette1 = (page[hgrByteOffset(x, y)] & 0x80u) != 0;
    const bool even = (x & 1) == 0;
    if (palette1) return even ? HgrColor::Blue   : HgrColor::Orange;
    else          return even ? HgrColor::Violet : HgrColor::Green;
}

bool byteHasPaletteSeam(const uint8_t* page, int byteCol, int y)
{
    // A "palette seam" is the boundary at which artifact-colour bleed occurs:
    // two horizontally adjacent bytes that both have lit pixels but disagree on
    // the shared high bit (palette select). At that seam the NTSC renderer mixes
    // the two palettes' colours, which surprises users. We flag the LEFT byte of
    // any such adjacent pair (byteCol .. byteCol+1).
    //
    // Pure + simple by design so the overlay matches a property the test pins.
    if (byteCol < 0 || byteCol > 38 || y < 0 || y > 191) return false;
    const int base = hgrByteOffset(0, y);
    const uint8_t a = page[base + byteCol];
    const uint8_t b = page[base + byteCol + 1];
    const bool aLit = (a & 0x7Fu) != 0;
    const bool bLit = (b & 0x7Fu) != 0;
    if (!aLit || !bLit) return false;
    return (a & 0x80u) != (b & 0x80u);
}

int setBytePalette(uint8_t* page, int byteCol, int y, int msb)
{
    // Flip only the shared high bit (palette select) of one byte — recolours its
    // 7 pixels (orange<->green, blue<->violet) WITHOUT lighting/clearing any
    // pixel. msb: 0 = clear, 1 = set, anything else = toggle. Returns the changed
    // page offset, or -1 if out of range / no change. The HGR-unique "transparent"
    // palette-shift fadden exposes as HI_BIT_CLEAR/HI_BIT_SET patterns.
    if (byteCol < 0 || byteCol > 39 || y < 0 || y > 191) return -1;
    const int off = hgrByteOffset(0, y) + byteCol;
    const uint8_t b = page[off];
    uint8_t nb = b;
    if (msb == 0)      nb &= 0x7Fu;
    else if (msb == 1) nb |= 0x80u;
    else               nb ^= 0x80u;
    if (nb == b) return -1;
    page[off] = nb;
    return off;
}

int fillRegion(uint8_t* page, int x, int y, HgrColor c, const RenderPageFn& render,
               const std::function<bool(int, int)>& pattern)
{
    HgrMix m;
    m.primary = c;
    m.secondary = HgrColor::Black;
    return fillRegionMix(page, x, y, m, render, pattern);
}

// ── Four-ink shades (Blazing Paddles' "textured hues") ──────────────────
// [C] Blazing Paddles (Baudville, 1984) rev. 0, seen running in POM2
// (2026-12-16), black-box: 432 filled boxes — every colour choice, every
// shade — dumped from $2000; no code read, no table copied. What the
// program DOES (the manual, [B] p. 10, only says the six textured hues
// follow each colour picked). The rule predicts every dot of the dumps but
// those of a colour
// MIXED WITH ITSELF at levels 3 and 6 (POM2 has one pen for "green" and
// "green with green": it takes the program's single-colour shades) and the
// bit 7 of black and white (DEV.md "Four-ink shades").
namespace {

// The dots of a plain colour, as a line of it lights them.
enum class Ink : uint8_t { K, G, V, W };   // black, odd dots, even dots, white

Ink inkOf(HgrColor c)
{
    switch (c) {
    case HgrColor::Black:  return Ink::K;
    case HgrColor::White:  return Ink::W;
    case HgrColor::Violet:
    case HgrColor::Blue:   return Ink::V;
    default:               return Ink::G;
    }
}

// x is kept >= 0 by the caller; every period below divides 8.
bool inkDot(Ink c, int x)
{
    switch (c) {
    case Ink::K: return false;
    case Ink::W: return true;
    case Ink::G: return (x & 1) != 0;
    case Ink::V: return (x & 1) == 0;
    }
    return false;
}
// A "bar": two lit dots in four, starting at dot p — the grey of a black or
// white line (period four dots).
bool bar(int p, int x) { return ((x - p) & 3) < 2; }
// Two dots in eight, starting at dot s.
bool pair8(int s, int x) { return ((x - s) & 7) < 2; }
// The colour pixels (dot pairs 2X, 2X+1) of parity q keep c, the others
// take `other` — c lightened (other = white) or darkened (other = black).
bool checker(Ink c, int q, Ink other, int x)
{
    return (((x >> 1) & 1) == q) ? inkDot(c, x) : inkDot(other, x);
}
// Some of c's dots: c lights one dot per colour pixel, four in eight dots;
// bit j of `set` keeps the one in pixel j (j = (x & 7) >> 1).
bool someDots(Ink c, unsigned set, int x)
{
    return inkDot(c, x) && ((set >> ((x & 7) >> 1)) & 1u);
}
// White but for ONE colour pixel in four, which shows c: the pixel holding
// c's dot among dots w, w+1 (mod 8).
bool onePixel(Ink c, int w, int x)
{
    const int kept = inkDot(c, w) ? w : w + 1;
    return !(((x & 7) >> 1) == ((kept & 7) >> 1) && !inkDot(c, x));
}

} // namespace

bool hgrShadeDot(HgrColor first, HgrColor second, int level, int x, int y)
{
    if (level < 1 || level > kShadeLevels || y < 0) return false;
    x = ((x % 8) + 8) % 8;           // every texture repeats in eight dots
    const Ink a = inkOf(first), b = inkOf(second);
    const bool even = (y & 1) == 0;
    const Ink c = even ? a : b;      // the line's own colour
    const int h = (y >> 1) & 1;      // which line pair of the four-line cell
    const int y4 = y & 3;

    // Black alone, white alone (black and black, white and white): greys.
    // Levels 4-6 are 1-3 one dot to the right.
    if (a == b && (a == Ink::K || a == Ink::W)) {
        const int n = (level - 1) % 3 + 1;
        const int xs = x - (level > 3 ? 1 : 0);
        if (a == Ink::K) {
            if (n == 1) return bar(2 * (y & 1), xs);
            if (n == 2) return even && bar(2 * h, xs);
            return even && pair8(4 * h, xs);
        }
        if (n == 1) return even || bar(2 * h, xs);
        if (n == 2) return !pair8(6 + 4 * (y & 1), xs);
        return !even || !pair8(6 + 4 * h, xs);
    }
    // Black with white: bars on the white lines, and on the black ones at
    // levels 1, 2, 4, 5.
    if ((a == Ink::K && b == Ink::W) || (a == Ink::W && b == Ink::K)) {
        if ((level == 3 || level == 6) && c == Ink::K) return false;
        switch (level) {
        case 2:  return bar(y4, x);                // a staircase going right
        case 5:  return bar((4 - y4) & 3, x);      // going left
        case 4: case 6: return bar(1, x);
        default: return bar(0, x);
        }
    }
    // Black with a hue: a ramp from black to the hue, only the hue's dots,
    // on both lines (the black line takes the hue's dots too).
    if (a == Ink::K || b == Ink::K) {
        const Ink hue = a == Ink::K ? b : a;
        const bool onBlack = c == Ink::K;
        unsigned set = 0;
        switch (level) {
        case 1: set = onBlack ? 0xDu : 0x7u; break;                  // 3/4 of the dots
        case 2: set = onBlack ? 0u : (h ? 0xDu : 0x7u); break;
        case 3: set = 0x5u; break;                                    // 1/2
        case 4: set = onBlack ? 0x4u : 0x1u; break;                   // 1/4
        case 5: set = onBlack ? 0u : (h ? 0x4u : 0x1u); break;
        default: set = onBlack ? 0u : (h ? 0u : 0x1u); break;        // 1/16
        }
        return someDots(hue, set, x);
    }
    // White with a hue: the hue's line lightened or darkened, the white
    // line greyed (bars) — or, at levels 1 and 4, the hue on one colour
    // pixel in four.
    if (a == Ink::W || b == Ink::W) {
        const Ink hue = a == Ink::W ? b : a;
        const int v = hue == Ink::V ? 1 : 0;
        if (c != Ink::W) {
            switch (level) {
            case 1: return onePixel(hue, 1 + 4 * h, x);
            case 2: return checker(hue, (h + v) & 1, Ink::W, x);
            case 3: case 6: return checker(hue, h, Ink::K, x);
            case 4: return onePixel(hue, 1, x);
            default: return inkDot(hue, x);
            }
        }
        switch (level) {
        case 1: return true;
        case 2: return bar(2 * h + v, x);
        case 3: return bar(v ? 2 * h + 1 : 2 * (((y + 1) >> 1) & 1), x);
        case 4: return onePixel(hue, 5, x);
        default: return bar(2 * h + 1 - v, x);
        }
    }
    // Two hues: each line its own hue, lightened with white (L), plain (P)
    // or darkened with black (D), on alternate colour pixels.
    //   level  even line  odd line
    //     1        L          L      every line, the white pixels a checkerboard
    //     2        L          P
    //     3        L          D      (one colour alone: black odd lines)
    //     4        P          D
    //     5        D          D      a staircase between hues of opposite dots
    //     6        D          D      (one colour alone: black odd lines)
    const bool identical = first == second;
    const bool same = a == b;                      // both on the same dots
    const int va = a == Ink::V ? 1 : 0;
    switch (level) {
    case 1: return checker(c, (y + va) & 1, Ink::W, x);
    case 2: return even ? checker(c, (h + va) & 1, Ink::W, x) : inkDot(c, x);
    case 3:
        if (even) return checker(c, (h + va) & 1, Ink::W, x);
        return !identical && checker(c, h, Ink::K, x);
    case 4: return even ? inkDot(c, x) : checker(c, h, Ink::K, x);
    case 5:
        if (same) return checker(c, y & 1, Ink::K, x);
        return checker(c, c == Ink::G ? h : (((y + 1) >> 1) & 1), Ink::K, x);
    default:
        if (identical) return even && checker(c, h, Ink::K, x);
        return checker(c, same ? h : 0, Ink::K, x);
    }
}

int hgrShadeGroup(HgrColor first, HgrColor second, int y)
{
    const HgrColor line = (y & 1) ? second : first;
    const int g = hueGroup(line);
    if (g >= 0) return g;
    return hueGroup((y & 1) ? first : second);   // a black or white line takes its hue partner's
}

bool hgrShadeInk(const HgrMix& m, int x, int y, HgrColor& ink, int& whiteGroup)
{
    if (m.secondaryNone && (y & 1)) return false;            // the page shows
    const HgrColor second = m.secondaryNone ? m.primary : m.secondary;
    whiteGroup = hgrShadeGroup(m.primary, second, y);
    if (!hgrShadeDot(m.primary, second, m.shade, x - 2 * m.shift, y)) {
        ink = HgrColor::Black;
        return true;
    }
    // The hue whose bit 7 the line carries: its own, or its partner's.
    HgrColor hue = (y & 1) ? second : m.primary;
    if (!isPairHue(hue)) hue = (y & 1) ? m.primary : second;
    const bool onHueDot = isPairHue(hue) &&
        (x & 1) == ((hue == HgrColor::Violet || hue == HgrColor::Blue) ? 0 : 1);
    ink = onHueDot ? hue : HgrColor::White;
    return true;
}

MixCell hgrMixCell(const HgrMix& m)
{
    const bool pHue = isPairHue(m.primary);
    const bool sHue = !m.secondaryNone && isPairHue(m.secondary);
    if (pHue && sHue && hueGroup(m.primary) != hueGroup(m.secondary)) return MixCell::Byte;
    return (pHue || sHue || m.pairCells) ? MixCell::Pair : MixCell::Dot;
}

bool hgrMixAt(const HgrMix& m, const std::function<bool(int, int)>& pattern, int x, int y,
              HgrColor& out)
{
    if (m.shade > 0) {
        int group;
        return hgrShadeInk(m, x, y, out, group);
    }
    bool on = true;
    if (pattern) {
        const MixCell cell = hgrMixCell(m);
        // x / 7 truncates toward zero: a brush stamp left of the page (the
        // plot refuses it anyway) reads byte 0's bit, never a wrong row.
        const int cx = cell == MixCell::Dot ? x : cell == MixCell::Pair ? (x >> 1) : x / 7;
        on = pattern(cx + m.shift, y);
    }
    if (on) { out = m.primary; return true; }
    if (m.secondaryNone) return false;
    out = m.secondary;
    return true;
}

int hgrMixWhiteGroup(const HgrMix& m)
{
    const int g = hueGroup(m.primary);
    if (g >= 0) return g;
    return m.secondaryNone ? -1 : hueGroup(m.secondary);
}

bool hgrMixYields(const HgrMix& m, const std::function<bool(int, int)>& pattern, int x, int y)
{
    const auto litBy = [](HgrColor c, int dot) {
        return isPairHue(c) && (dot & 1) == ((c == HgrColor::Violet || c == HgrColor::Blue) ? 0 : 1);
    };
    if (!isPairHue(m.primary) || m.shade > 0) return false;   // a shade lights what its rule says
    HgrColor col;
    if (!hgrMixAt(m, pattern, x, y, col) || col == m.primary || !litBy(col, x)) return false;
    for (const int nx : {x - 1, x + 1}) {
        if (nx < 0 || nx >= kHiresWidth) continue;
        HgrColor nc;
        if (hgrMixAt(m, pattern, nx, y, nc) && nc == m.primary && litBy(nc, nx)) return true;
    }
    return false;
}

void hgrSetDot(uint8_t* page, int x, int y, HgrColor c, int whiteGroup)
{
    if (x < 0 || x >= kHiresWidth || y < 0 || y >= kHiresHeight) return;
    if (c == HgrColor::White) {
        plotPage(page, x, y, HgrColor::White);            // bit 7 untouched…
        if (whiteGroup >= 0) setBytePalette(page, x / 7, y, whiteGroup);   // …unless a hue's mix
        return;
    }
    if (isPairHue(c)) {
        const int parity = (c == HgrColor::Violet || c == HgrColor::Blue) ? 0 : 1;
        if ((x & 1) == parity) { plotPage(page, x, y, c); return; }
    }
    plotPage(page, x, y, HgrColor::Black);                // black, or a hue's other column
}

void hgrMixStrip(const HgrMix& m, const std::function<bool(int, int)>& pattern, uint8_t bit7,
                 int rows, std::vector<uint8_t>& bytes, std::vector<uint8_t>* none)
{
    rows = std::clamp(rows, 0, kHiresHeight);
    std::vector<uint8_t> page(kHiresSize, 0);
    bytes.assign(static_cast<size_t>(rows) * 40, 0);
    if (none) none->assign(static_cast<size_t>(rows) * kHiresWidth, 0);
    const int whiteGroup = hgrMixWhiteGroup(m);
    for (int y = 0; y < rows; ++y) {
        uint8_t* row = &page[hgrByteOffset(0, y)];
        std::fill(row, row + 40, static_cast<uint8_t>(bit7 & 0x80u));
        for (int x = 0; x < kHiresWidth; ++x) {
            HgrColor col;
            int group = whiteGroup;
            const bool ink = m.shade > 0 ? hgrShadeInk(m, x, y, col, group)
                                         : hgrMixAt(m, pattern, x, y, col);
            if (!ink) {
                if (none) (*none)[static_cast<size_t>(y) * kHiresWidth + x] = 1;
                continue;
            }
            if (hgrMixYields(m, pattern, x, y)) col = HgrColor::Black;
            hgrSetDot(page.data(), x, y, col, group);
        }
        std::copy(row, row + 40, &bytes[static_cast<size_t>(y) * 40]);
    }
}

void rememberPenMix(std::vector<PenMix>& list, const PenMix& p, size_t cap)
{
    list.erase(std::remove(list.begin(), list.end(), p), list.end());
    list.insert(list.begin(), p);
    if (list.size() > cap) list.resize(cap);
}

std::string formatPenMixes(const std::vector<PenMix>& list)
{
    std::string out;
    for (const PenMix& p : list) {
        if (!out.empty()) out += ';';
        out += std::to_string(p.sixteen ? 1 : 0) + ',' + std::to_string(p.primary) + ',' +
               std::to_string(p.secondary) + ',' + std::to_string(p.pattern) + ',' +
               std::to_string(p.shift) + ',' + std::to_string(p.none ? 1 : 0) + ',' +
               std::to_string(p.greys ? 1 : 0);
        if (p.shade > 0) out += ',' + std::to_string(p.shade);   // older entries: seven fields
    }
    return out;
}

std::vector<PenMix> parsePenMixes(const std::string& text, int patternCount, size_t cap)
{
    std::vector<PenMix> out;
    size_t pos = 0;
    while (pos <= text.size() && out.size() < cap) {
        size_t end = text.find(';', pos);
        if (end == std::string::npos) end = text.size();
        const std::string entry = text.substr(pos, end - pos);
        pos = end + 1;
        int v[8] = {};
        int n = 0;
        size_t i = 0;
        bool ok = !entry.empty();
        // Seven fields (before shades) or eight.
        while (ok && n < 8) {
            size_t j = i;
            while (j < entry.size() && entry[j] >= '0' && entry[j] <= '9') ++j;
            if (j == i || j - i > 4) { ok = false; break; }
            v[n++] = std::stoi(entry.substr(i, j - i));
            if (j == entry.size()) break;
            if (entry[j] != ',' || n == 8) ok = false;
            i = j + 1;
        }
        if (!ok || n < 7) continue;
        PenMix p;
        p.sixteen = v[0] != 0;
        const int top = p.sixteen ? 15 : 5;
        p.primary = std::clamp(v[1], 0, top);
        p.secondary = std::clamp(v[2], 0, top);
        p.pattern = std::clamp(v[3], 0, std::max(0, patternCount - 1));
        p.shift = v[4] ? 1 : 0;
        p.none = v[5] != 0;
        p.greys = !p.sixteen && v[6] != 0;
        p.shade = p.sixteen ? 0 : std::clamp(v[7], 0, kShadeLevels);
        if (std::find(out.begin(), out.end(), p) == out.end()) out.push_back(p);
    }
    return out;
}

int fillRegionMix(uint8_t* page, int x, int y, const HgrMix& m, const RenderPageFn& render,
                  const std::function<bool(int, int)>& pattern)
{
    if (x < 0 || x > 279 || y < 0 || y > 191 || !render) return 0;

    // Render the page through the host's real NTSC pipeline so connectivity
    // matches the displayed image (see header).
    constexpr int W = kHiresWidth, H = kHiresHeight;
    std::vector<uint32_t> col(static_cast<size_t>(W) * H, 0);
    render(page, col.data());
    auto rgb = [&](int px, int py) { return col[static_cast<size_t>(py) * W + px] & 0x00FFFFFFu; };

    // The two dot columns at each END of a line have no NTSC context: the
    // sliding window decodes x = 0/1 with a zero left word and x = W-1 with a
    // zero `wordNext`, so the renderer gives them a colour of their own
    // whatever the byte holds. Measured on solid fields (row 96, ColorNTSC):
    //   Violet  interior $FF28E6, x=279 $000000
    //   Green   interior $00D719, x=0   $000000
    //   Blue    interior $FF9019, x=0 and x=279 $7F480C
    //   Orange  interior $006FE6, x=0 $000000, x=1 $003773, x=279 $006993
    // A flood that only compares perceived colour therefore stops short of the
    // canvas edge and leaves the OLD picture behind there on every recolour: a
    // solid Violet page refilled Green came out 26688 green dots instead of
    // 26880, with column 279 dark (192 page bytes wrong out of 7680), and a
    // Green page refilled Violet lost column 0 the same way.
    //
    // In that boundary band decide membership from the HGR dither instead of
    // from the render: the artifact pattern has period 2, so an edge column
    // continues the field iff its lit state matches the column two positions
    // INWARD. A real feature drawn on the edge (a border line, a lone dot)
    // breaks that match, so it is still excluded and survives the fill. It has
    // then the colour of that inner column, not any colour: admitted whatever
    // it continued, an edge column led the flood past a full-width line.
    auto edgeContinuesField = [&](int px, int py) {
        if (px <= 1)      return pixelOn(page, px, py) == pixelOn(page, px + 2, py);
        if (px == W - 1)  return pixelOn(page, px, py) == pixelOn(page, px - 2, py);
        return false;
    };

    const auto colour = [&](int px, int py) {
        return edgeContinuesField(px, py) ? rgb(px <= 1 ? px + 2 : px - 2, py) : rgb(px, py);
    };
    const uint32_t field = colour(x, y);

    // 4-connected flood over equal perceived colour.
    std::vector<uint8_t> seen(static_cast<size_t>(W) * H, 0);
    std::vector<std::pair<int,int>> stack, region;
    stack.emplace_back(x, y);
    seen[static_cast<size_t>(y) * W + x] = 1;
    while (!stack.empty()) {
        const std::pair<int,int> p = stack.back(); stack.pop_back();
        const int px = p.first, py = p.second;
        region.emplace_back(px, py);
        const int nb[4][2] = {{px - 1, py}, {px + 1, py}, {px, py - 1}, {px, py + 1}};
        for (auto& n : nb) {
            const int nx = n[0], ny = n[1];
            if (nx < 0 || nx >= W || ny < 0 || ny >= H) continue;
            const size_t idx = static_cast<size_t>(ny) * W + nx;
            if (seen[idx]) continue;
            if (colour(nx, ny) != field) continue;
            seen[idx] = 1;
            stack.emplace_back(nx, ny);
        }
    }

    // Recolour, one dot at a time, each written whole (lit or cleared) in the
    // colour the mix gives it: an old colour's bits cannot survive to OR with
    // the new ones into white (green $2A | violet $55 = $7F), and a chromatic
    // colour lights only its own column parity — no snap-bleed past the
    // region edge. With the default {c, Black} this is the old "clear the
    // region, then stamp c's parity, a pattern gap left black" byte for byte:
    // a cleared dot never touched bit 7 and a lit hue dot set it, as here.
    // A hue reads the pattern once a PAIR (hgrMixCell): per dot, "V lines"
    // lit no dot at all in green.
    const int whiteGroup = hgrMixWhiteGroup(m);
    for (auto& p : region) {
        HgrColor ink;
        if (m.shade > 0) {               // a four-ink shade: its own bit 7 a line
            int group;
            if (hgrShadeInk(m, p.first, p.second, ink, group)) hgrSetDot(page, p.first, p.second, ink, group);
            continue;
        }
        if (!hgrMixAt(m, pattern, p.first, p.second, ink)) continue;   // "none": leave it
        if (hgrMixYields(m, pattern, p.first, p.second)) ink = HgrColor::Black;
        hgrSetDot(page, p.first, p.second, ink, whiteGroup);
    }
    return static_cast<int>(region.size());
}

// ── Apple II lo-res (GR) block model ─────────────────────────────────────────

// Page-relative text/lo-res row address: the same DRAM-refresh interleave the
// GraphicsCard text/lo-res renderer uses (base $0400/$0800 added at call site).
static uint16_t grTextRowAddr(int textRow)
{
    return static_cast<uint16_t>(0x80 * (textRow & 7) + 0x28 * (textRow >> 3));
}

int grBlockOffset(int bx, int by)
{
    if (bx < 0 || bx >= kGrCols || by < 0 || by >= kGrRows) return -1;
    return grTextRowAddr(by / 2) + bx;   // two block-rows share one text row
}

int plotGrBlock(uint8_t* page, int bx, int by, int colorIndex)
{
    const int off = grBlockOffset(bx, by);
    if (off < 0) return -1;
    colorIndex &= 0x0F;
    const uint8_t b = page[off];
    // Even block-row → low nibble (upper block); odd → high nibble (lower block).
    const uint8_t nb = (by & 1)
        ? static_cast<uint8_t>((b & 0x0F) | (colorIndex << 4))
        : static_cast<uint8_t>((b & 0xF0) | colorIndex);
    if (nb == b) return -1;
    page[off] = nb;
    return off;
}

int grBlockColorAt(const uint8_t* page, int bx, int by)
{
    const int off = grBlockOffset(bx, by);
    if (off < 0) return -1;
    return (by & 1) ? (page[off] >> 4) : (page[off] & 0x0F);
}

// ── Apple IIe DHGR (double hi-res) block model ───────────────────────────────

// Pair-buffer offset of dot d (0..559) at row y: even byte-columns are the AUX
// plane (offset 0..0x1FFF), odd ones MAIN (offset 0x2000..0x3FFF); both share
// the HIRES row interleave.
static inline int dhgrDotOffset(int d, int rowBase)
{
    const int byteCol = d / 7;
    return ((byteCol & 1) ? kHiresSize : 0) + rowBase + byteCol / 2;
}

int dhgrPixelOffsets(int x, int y, int outOff[2])
{
    if (x < 0 || x >= kDhgrWidth || y < 0 || y > 191) return 0;
    const int rowBase = hgrRowAddress(y) - kHiresBase;
    outOff[0] = dhgrDotOffset(4 * x, rowBase);
    outOff[1] = dhgrDotOffset(4 * x + 3, rowBase);
    return (outOff[1] == outOff[0]) ? 1 : 2;
}

int plotDhgrPixel(uint8_t* pagePair, int x, int y, int colorIndex)
{
    if (x < 0 || x >= kDhgrWidth || y < 0 || y > 191) return -1;
    const int rowBase = hgrRowAddress(y) - kHiresBase;
    const int v = dhgrColorToNibble(colorIndex & 0x0F);
    int changed = 0;
    for (int i = 0; i < 4; ++i) {
        const int d    = 4 * x + i;
        const int off  = dhgrDotOffset(d, rowBase);
        const int bit  = d % 7;
        const uint8_t old = pagePair[off];
        const uint8_t nb  = (v >> i) & 1
            ? static_cast<uint8_t>(old |  (1u << bit))
            : static_cast<uint8_t>(old & ~(1u << bit));
        if (nb != old) { pagePair[off] = nb; ++changed; }
    }
    return changed;
}

int dhgrColorAt(const uint8_t* pagePair, int x, int y)
{
    if (x < 0 || x >= kDhgrWidth || y < 0 || y > 191) return -1;
    const int rowBase = hgrRowAddress(y) - kHiresBase;
    int v = 0;
    for (int i = 0; i < 4; ++i) {
        const int d = 4 * x + i;
        if ((pagePair[dhgrDotOffset(d, rowBase)] >> (d % 7)) & 1) v |= 1 << i;
    }
    return dhgrNibbleToColor(v);
}

// ── Apple IIe double lo-res (DLGR) block model ───────────────────────────────

int dlgrBlockOffset(int bx, int by)
{
    if (bx < 0 || bx >= kDlgrCols || by < 0 || by >= kGrRows) return -1;
    const int textOff = grTextRowAddr(by / 2) + bx / 2;
    return ((bx & 1) ? 0x400 : 0) + textOff;   // even = aux plane (first)
}

int plotDlgrBlock(uint8_t* pair, int bx, int by, int colorIndex)
{
    const int off = dlgrBlockOffset(bx, by);
    if (off < 0) return -1;
    int v = colorIndex & 0x0F;
    // Aux nibbles display rotated left by 1 — pre-rotate right so the screen
    // shows colourIndex (renderLoResDouble: palette[rotl4(aNib)]).
    if (!(bx & 1)) v = ((v >> 1) | (v << 3)) & 0x0F;
    const uint8_t b = pair[off];
    const uint8_t nb = (by & 1)
        ? static_cast<uint8_t>((b & 0x0F) | (v << 4))
        : static_cast<uint8_t>((b & 0xF0) | v);
    if (nb == b) return -1;
    pair[off] = nb;
    return off;
}

int dlgrBlockColorAt(const uint8_t* pair, int bx, int by)
{
    const int off = dlgrBlockOffset(bx, by);
    if (off < 0) return -1;
    int v = (by & 1) ? (pair[off] >> 4) : (pair[off] & 0x0F);
    if (!(bx & 1)) v = ((v << 1) | (v >> 3)) & 0x0F;   // undo the aux rotation
    return v;
}

void rotateClipCW(int& w, int& h, bool sixteen, bool blockMode,
                  std::vector<HgrColor>& px, std::vector<int8_t>& idx)
{
    if (w <= 0 || h <= 0) return;
    auto at = [&](int x, int y) { return static_cast<size_t>(y) * w + x; };

    if (blockMode && sixteen) {
        // Rotate the BLOCK grid and re-expand it at the block pitch (see the
        // header): sample each block's centre, transpose the grid, expand.
        const int bw = (w + 6) / 7, bh = (h + 3) / 4;
        std::vector<int8_t> blk(static_cast<size_t>(bw) * bh, 0);
        for (int by = 0; by < bh; ++by)
            for (int bx = 0; bx < bw; ++bx)
                blk[static_cast<size_t>(by) * bw + bx] =
                    idx[at(std::min(bx * 7 + 3, w - 1), std::min(by * 4 + 1, h - 1))];
        const int rw = bh * 7, rh = bw * 4;
        std::vector<int8_t> out(static_cast<size_t>(rw) * rh, 0);
        for (int ry = 0; ry < bw; ++ry)          // rotated block row = old column
            for (int rx = 0; rx < bh; ++rx) {    // rotated block col = old row
                const int8_t v = blk[static_cast<size_t>(bh - 1 - rx) * bw + ry];
                for (int yy = 0; yy < 4; ++yy)
                    for (int xx = 0; xx < 7; ++xx)
                        out[static_cast<size_t>(ry * 4 + yy) * rw + rx * 7 + xx] = v;
            }
        w = rw; h = rh; idx = std::move(out);
        return;
    }

    // Per-pixel clip: (x,y) -> (h-1-y, x), dims swap.
    const int rw = h, rh = w;
    std::vector<int8_t>   oi;
    std::vector<HgrColor> op;
    if (sixteen) oi.assign(static_cast<size_t>(rw) * rh, 0);
    else         op.assign(static_cast<size_t>(rw) * rh, HgrColor::Black);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t d = static_cast<size_t>(x) * rw + (h - 1 - y);
            if (sixteen) oi[d] = idx[at(x, y)];
            else         op[d] = px[at(x, y)];
        }
    w = rw; h = rh;
    if (sixteen) idx = std::move(oi); else px = std::move(op);
}

VideoPage scannedVideoPage(bool text, bool hires, bool page2, bool col80,
                           bool an3Off, bool store80, bool iie)
{
    const bool dbl = iie && col80 && an3Off;
    VideoPage p;
    p.mode  = text ? 4 : hires ? (dbl ? 2 : 0) : (dbl ? 3 : 1);
    p.page2 = page2 && !(iie && store80);
    return p;
}

} // namespace hgrpaint
