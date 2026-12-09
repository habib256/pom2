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

// PaintFont.cpp — the built-in, sheet and BDF fonts, and the one-bit cut of a
// TrueType glyph (the file reader is TrueTypeFace.cpp). See PaintFont.h.

#include "PaintFont.h"

#include "HgrFont.h"
#include "TrueTypeFace.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace hgrpaint {
namespace {

// CP437 $80-$FF as Unicode (IBM code page 437; Microsoft cp437.txt, [B]).
constexpr std::uint16_t kCp437High[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7,
    0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,
    0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA,
    0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,
    0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F,
    0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B,
    0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4,
    0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248,
    0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0};

constexpr int kMaxCells = 4096;
constexpr int kMaxBdfGlyphs = 65536;
constexpr int kMaxBdfSide = 128;
constexpr std::size_t kMaxBdfPoints = 16u * 1024u * 1024u;   // all glyphs together

} // namespace

std::uint32_t nextCodePoint(const std::string& s, std::size_t& i)
{
    constexpr std::uint32_t kBad = 0xFFFD;
    const auto at = [&](std::size_t k) { return static_cast<std::uint8_t>(s[k]); };
    const std::uint8_t b = at(i++);
    if (b < 0x80) return b;
    int more = 0;
    std::uint32_t cp = 0, least = 0;
    if      ((b & 0xE0) == 0xC0) { more = 1; cp = b & 0x1Fu; least = 0x80; }
    else if ((b & 0xF0) == 0xE0) { more = 2; cp = b & 0x0Fu; least = 0x800; }
    else if ((b & 0xF8) == 0xF0) { more = 3; cp = b & 0x07u; least = 0x10000; }
    else return kBad;
    for (int k = 0; k < more; ++k) {
        if (i >= s.size() || (at(i) & 0xC0) != 0x80) return kBad;
        cp = (cp << 6) | (at(i++) & 0x3Fu);
    }
    if (cp < least || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) return kBad;
    return cp;
}

PaintFont PaintFont::builtin()
{
    PaintFont f;
    f.lineHeight_ = kBBFontGlyphH;
    f.missingAdvance_ = kBBFontAdvance;
    for (unsigned ch = 0; ch < 256; ++ch) {
        FontGlyph g;
        g.w = kBBFontGlyphW; g.h = kBBFontGlyphH; g.advance = kBBFontAdvance;
        g.px.resize(static_cast<std::size_t>(g.w * g.h));
        for (int y = 0; y < g.h; ++y)
            for (int x = 0; x < g.w; ++x)
                g.px[static_cast<std::size_t>(y * g.w + x)] =
                    bbFontPixel(static_cast<unsigned char>(ch), x, y) ? 1 : 0;
        f.glyphs_[ch < 128 ? ch : kCp437High[ch - 128]] = std::move(g);
    }
    return f;
}

SheetLayout guessSheetLayout(int w, int h)
{
    struct Grid { int cols, rows, first; };
    static constexpr Grid kGrids[] = {
        {16, 16, 0}, {16, 8, 0}, {16, 6, 32}, {32, 8, 0}, {32, 4, 0},
        {32, 3, 32}, {96, 1, 32}, {95, 1, 32}, {10, 10, 32},
    };
    SheetLayout out;
    int best = 0;                                    // squareness, in 1/256
    for (const Grid& g : kGrids) {
        if (w <= 0 || h <= 0 || w % g.cols != 0 || h % g.rows != 0) continue;
        const int cw = w / g.cols, ch = h / g.rows;
        // A character cell is neither a sliver nor a wide box.
        if (cw < 4 || cw > 96 || ch < 5 || ch > 96 || ch * 4 < cw * 3 || ch * 2 > cw * 5)
            continue;
        const int square = 256 * std::min(cw, ch) / std::max(cw, ch);
        if (square <= best) continue;
        best = square;
        out.cellW = cw; out.cellH = ch; out.firstCode = g.first;
        // A whole PC character set: its upper half is CP437, like the
        // built-in font's (issue #28 review — it was read as Latin-1).
        out.codePage = g.first == 0 && g.cols * g.rows >= 256 ? SheetCodePage::Cp437
                                                               : SheetCodePage::Latin1;
    }
    return out;
}

std::uint32_t sheetCodePoint(int code, SheetCodePage page)
{
    if (code < 0) return 0;
    if (page == SheetCodePage::Cp437 && code >= 128 && code < 256) return kCp437High[code - 128];
    return static_cast<std::uint32_t>(code);
}

bool PaintFont::fromSheet(const std::vector<std::uint8_t>& rgba, int w, int h,
                          const SheetLayout& layout, PaintFont& out, std::string& err)
{
    if (w <= 0 || h <= 0 ||
        rgba.size() < static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u) {
        err = "empty picture";
        return false;
    }
    const int cw = layout.cellW, ch = layout.cellH;
    if (cw < 1 || ch < 1 || cw > w || ch > h || cw > 256 || ch > 192) {
        err = "the cell does not fit the picture";
        return false;
    }
    const auto at = [&](int x, int y) {
        return rgba.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                              static_cast<std::size_t>(x)) * 4u;
    };
    bool hasAlpha = false;
    for (std::size_t i = 3; i < static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u; i += 4)
        if (rgba[i] < 128) { hasAlpha = true; break; }
    const std::uint8_t* paper = at(0, 0);
    const auto ink = [&](int x, int y) {
        const std::uint8_t* p = at(x, y);
        bool on;
        if (hasAlpha) {
            on = p[3] >= 128;
        } else {
            const int d = std::abs(p[0] - paper[0]) + std::abs(p[1] - paper[1]) +
                          std::abs(p[2] - paper[2]);
            on = d >= 3 * 64;
        }
        return on != layout.invert;
    };

    PaintFont f;
    f.lineHeight_ = ch;
    f.missingAdvance_ = cw;
    const int cols = w / cw, rows = h / ch;
    const int cells = std::min(cols * rows, kMaxCells);
    bool any = false;
    for (int i = 0; i < cells; ++i) {
        const int ox = (i % cols) * cw, oy = (i / cols) * ch;
        int left = 0, right = cw;
        if (layout.proportional) {
            const auto columnLit = [&](int x) {
                for (int y = 0; y < ch; ++y) if (ink(ox + x, oy + y)) return true;
                return false;
            };
            left = cw; right = 0;
            for (int x = 0; x < cw; ++x)
                if (columnLit(x)) { left = std::min(left, x); right = x + 1; }
        }
        FontGlyph g;
        g.h = ch;
        if (right <= left) {                         // a blank cell, trimmed
            g.advance = std::max(1, cw / 2);
        } else {
            g.w = right - left;
            g.advance = layout.proportional ? g.w + 1 : cw;
            g.px.resize(static_cast<std::size_t>(g.w) * static_cast<std::size_t>(ch));
            for (int y = 0; y < ch; ++y)
                for (int x = 0; x < g.w; ++x) {
                    const bool on = ink(ox + left + x, oy + y);
                    any = any || on;
                    g.px[static_cast<std::size_t>(y) * static_cast<std::size_t>(g.w) +
                         static_cast<std::size_t>(x)] = on ? 1 : 0;
                }
        }
        f.glyphs_[sheetCodePoint(std::max(0, layout.firstCode) + i, layout.codePage)] = std::move(g);
    }
    if (!any) {
        err = "no character found in the picture";
        return false;
    }
    out = std::move(f);
    return true;
}

bool PaintFont::fromBdf(const std::string& text, PaintFont& out, std::string& err)
{
    // [B] Adobe Glyph Bitmap Distribution Format 2.1 (1987).
    if (text.compare(0, 9, "STARTFONT") != 0) { err = "not a BDF font"; return false; }
    struct Raw { int code = -1, dw = 0, w = 0, h = 0, xo = 0, yo = 0;
                 std::vector<std::uint8_t> px; };
    std::vector<Raw> raws;
    int ascent = 0, descent = 0, boxH = 0, boxY = 0, boxW = 8, defaultChar = -1;
    bool haveAscent = false, haveDescent = false, inChar = false, haveDw = false;
    int bitmapRow = -1;
    std::size_t total = 0;
    Raw cur;
    // Reads up to `n` decimal fields after the keyword. Never sscanf's %d: a
    // number outside int's range is undefined behaviour there (bug hunt
    // 2026-12-09, `BBX 8 8 -2147483648 0`). Each field is clamped to ±2^24,
    // far past every bound below, so the arithmetic after it cannot overflow.
    const auto fields = [](const char* line, std::size_t keyLen, int* dst, int n) {
        const char* p = line + keyLen;
        int got = 0;
        for (; got < n; ++got) {
            char* e = nullptr;
            const long long v = std::strtoll(p, &e, 10);
            if (e == p) break;
            dst[got] = static_cast<int>(std::clamp<long long>(v, -(1LL << 24), 1LL << 24));
            p = e;
        }
        return got;
    };
    const auto hex = [](char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return 0;
    };
    for (std::size_t pos = 0; pos < text.size();) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, std::min<std::size_t>(end - pos, 512));
        pos = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        const auto is = [&](const char* key) {
            const std::size_t n = std::strlen(key);
            return line.compare(0, n, key) == 0 && (line.size() == n || line[n] == ' ');
        };
        const char* s = line.c_str();
        if (is("ENDCHAR")) {
            if (inChar && cur.code >= 0) {
                if (raws.size() >= static_cast<std::size_t>(kMaxBdfGlyphs)) break;
                if (!haveDw) cur.dw = cur.w;
                raws.push_back(std::move(cur));
            }
            cur = Raw{}; inChar = false; bitmapRow = -1;
        } else if (bitmapRow >= 0) {
            if (bitmapRow < cur.h) {
                for (int x = 0; x < cur.w; ++x) {
                    const std::size_t d = static_cast<std::size_t>(x / 4);
                    if (d >= line.size()) break;
                    if ((hex(line[d]) >> (3 - x % 4)) & 1)
                        cur.px[static_cast<std::size_t>(bitmapRow * cur.w + x)] = 1;
                }
                ++bitmapRow;
            }
        } else if (is("FONTBOUNDINGBOX")) {
            int v[4] = {boxW, boxH, 0, boxY};
            const int got = fields(s, 15, v, 4);
            if (got > 0) boxW = v[0];
            if (got > 1) boxH = v[1];
            if (got > 3) boxY = v[3];
        } else if (is("FONT_ASCENT")) {
            haveAscent = fields(s, 11, &ascent, 1) == 1;
        } else if (is("FONT_DESCENT")) {
            haveDescent = fields(s, 12, &descent, 1) == 1;
        } else if (is("DEFAULT_CHAR")) {
            if (fields(s, 12, &defaultChar, 1) != 1) defaultChar = -1;
        } else if (is("STARTCHAR")) {
            cur = Raw{}; inChar = true; haveDw = false;
        } else if (inChar && is("ENCODING")) {
            fields(s, 8, &cur.code, 1);
        } else if (inChar && is("DWIDTH")) {
            haveDw = fields(s, 6, &cur.dw, 1) == 1;
            cur.dw = std::clamp(cur.dw, 0, kMaxBdfSide);
        } else if (inChar && is("BBX")) {
            int v[4] = {0, 0, 0, 0};
            const bool four = fields(s, 3, v, 4) == 4;
            cur.w = v[0]; cur.h = v[1]; cur.xo = v[2]; cur.yo = v[3];
            if (!four ||
                cur.w < 0 || cur.h < 0 || cur.w > kMaxBdfSide || cur.h > kMaxBdfSide ||
                cur.xo < -kMaxBdfSide || cur.xo > kMaxBdfSide ||
                cur.yo < -kMaxBdfSide || cur.yo > kMaxBdfSide) {
                err = "a BDF glyph larger than 128 points";
                return false;
            }
        } else if (inChar && is("BITMAP")) {
            total += static_cast<std::size_t>(cur.w * cur.h);
            if (total > kMaxBdfPoints) { err = "the BDF font is too large"; return false; }
            cur.px.assign(static_cast<std::size_t>(cur.w * cur.h), 0);
            bitmapRow = 0;
        }
    }
    if (raws.empty()) { err = "the BDF font has no character"; return false; }
    boxH = std::clamp(boxH, 1, kMaxBdfSide);
    boxY = std::clamp(boxY, -kMaxBdfSide, kMaxBdfSide);
    if (!haveAscent)  ascent  = boxH + boxY;
    if (!haveDescent) descent = -boxY;
    ascent  = std::clamp(ascent, 0, kMaxBdfSide);
    descent = std::clamp(descent, 0, kMaxBdfSide);

    PaintFont f;
    f.lineHeight_ = std::max(1, ascent + descent);
    f.missingAdvance_ = std::clamp(boxW, 1, kMaxBdfSide);
    f.defaultChar_ = defaultChar;
    for (Raw& r : raws) {
        FontGlyph g;
        if (r.px.empty()) { r.w = 0; r.h = 0; }
        g.w = r.w; g.h = r.h; g.x = r.xo; g.y = ascent - (r.yo + r.h);
        g.advance = r.dw;
        g.px = std::move(r.px);
        f.glyphs_[static_cast<std::uint32_t>(r.code)] = std::move(g);
    }
    out = std::move(f);
    return true;
}

std::shared_ptr<const TrueTypeFace>
PaintFont::parseTrueType(std::vector<std::uint8_t> bytes, std::string& err)
{
    auto face = std::make_shared<TrueTypeFace>();
    if (!face->parse(std::move(bytes), err)) return nullptr;
    return face;
}

PaintFont PaintFont::fromTrueType(std::shared_ptr<const TrueTypeFace> face,
                                  int px, int threshold)
{
    PaintFont f;
    f.px_ = std::clamp(px, kMinPx, kMaxPx);
    f.threshold_ = std::clamp(threshold, 1, kCoverage);
    f.lineHeight_ = face ? face->lineHeight(f.px_) : f.px_;
    f.missingAdvance_ = std::max(1, f.px_ / 2);
    f.face_ = std::move(face);
    return f;
}

PaintFont PaintFont::fromAppleCharset(const std::array<std::array<std::uint8_t, 8>, 256>& rows,
                                     bool lowercase)
{
    PaintFont f;
    f.lineHeight_ = 8;
    f.missingAdvance_ = 7;
    for (unsigned ch = 0x20; ch < 0x7F; ++ch) {
        // A set with no lower case repeats its punctuation at $E0-$FF: the
        // letters then fall back to the capitals (glyph()).
        if (!lowercase && ch >= 0x60) continue;
        const auto& r = rows[ch | 0x80u];                 // normal video
        FontGlyph g;
        g.w = 7; g.h = 8; g.advance = 7;
        g.px.resize(7u * 8u);
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 7; ++x)
                g.px[static_cast<std::size_t>(y * 7 + x)] = (r[static_cast<std::size_t>(y)] >> x) & 1u;
        f.glyphs_[ch] = std::move(g);
    }
    return f;
}

const FontGlyph* PaintFont::exact(std::uint32_t codePoint) const
{
    const auto it = glyphs_.find(codePoint);
    if (it != glyphs_.end()) return &it->second;
    // A TrueType glyph is drawn the first time it is asked for; one the
    // character map lacks is not drawn at all (it used to be the .notdef box).
    if (face_ && face_->hasGlyph(codePoint))
        return &glyphs_.emplace(codePoint, face_->render(codePoint, px_, threshold_))
                    .first->second;
    return nullptr;
}

bool PaintFont::has(std::uint32_t codePoint) const
{
    if (glyphs_.count(codePoint)) return true;
    return face_ && face_->hasGlyph(codePoint);
}

const FontGlyph* PaintFont::glyph(std::uint32_t codePoint) const
{
    if (const FontGlyph* g = exact(codePoint)) return g;
    if (codePoint == ' ' || codePoint == 0xA0) return nullptr;     // a blank, never "?"
    // The other case of a letter: ASCII, and Latin-1's (U+00D7 / U+00F7,
    // the multiplication and division signs, sit between them).
    std::uint32_t other = codePoint;
    if      (codePoint >= 'a' && codePoint <= 'z') other = codePoint - 32;
    else if (codePoint >= 'A' && codePoint <= 'Z') other = codePoint + 32;
    else if (codePoint >= 0xE0 && codePoint <= 0xFE && codePoint != 0xF7) other = codePoint - 32;
    else if (codePoint >= 0xC0 && codePoint <= 0xDE && codePoint != 0xD7) other = codePoint + 32;
    if (other != codePoint)
        if (const FontGlyph* g = exact(other)) return g;
    if (defaultChar_ >= 0)
        if (const FontGlyph* g = exact(static_cast<std::uint32_t>(defaultChar_))) return g;
    return exact('?');
}

int PaintFont::missingCount(const std::string& text) const
{
    int n = 0;
    for (std::size_t i = 0; i < text.size();) {
        const std::uint32_t cp = nextCodePoint(text, i);
        if (cp == '\n' || cp == ' ' || cp == 0xA0) continue;
        if (!has(cp)) ++n;
    }
    return n;
}

std::vector<std::uint32_t> PaintFont::codePoints() const
{
    std::vector<std::uint32_t> out;
    if (face_) {
        for (std::uint32_t cp = 0x20; cp < 0x100; ++cp)
            if ((cp < 0x7F || cp >= 0xA0) && face_->hasGlyph(cp)) out.push_back(cp);
        return out;
    }
    out.reserve(glyphs_.size());
    for (const auto& kv : glyphs_) out.push_back(kv.first);
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace hgrpaint
