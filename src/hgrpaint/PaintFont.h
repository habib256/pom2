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

// PaintFont — the fonts of the Paint editor's Text tool: the built-in 8x8, a
// TrueType file, a BDF bitmap font, or a picture holding a grid of characters.
// One concern: turning any of those into one-bit glyphs, and a string into
// the points they light. Pure: no ImGui, no GL, no file access, so it is
// tested headless (tests/paint_font_test.cpp).
//
// The TrueType reader is POM2's own rather than stb_truetype, which says of
// itself "No security guarantee -- do not use on untrusted font files": it
// follows the file's offsets unchecked, and a damaged download would take the
// running machine down with it. Here every read is bounded, composites have a
// depth and a budget, and a bad file is a message. Format: [B] Apple TrueType
// Reference Manual / OpenType 1.9, tables head, maxp, hhea, hmtx, loca, glyf,
// cmap (formats 0, 4, 6, 12). No hinting and no kerning: glyphs are rendered
// by coverage and cut to one bit at a threshold the user sets.

#ifndef HGRPAINT_PAINT_FONT_H
#define HGRPAINT_PAINT_FONT_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hgrpaint {

/// One glyph as lit points. (x, y) is the box's corner from the pen column
/// and the top of the line; `px` holds w*h bytes, 1 = lit.
struct FontGlyph {
    int w = 0, h = 0, x = 0, y = 0, advance = 0;
    std::vector<std::uint8_t> px;
    bool lit(int gx, int gy) const
    {
        return px[static_cast<std::size_t>(gy) * static_cast<std::size_t>(w) +
                  static_cast<std::size_t>(gx)] != 0;
    }
};

/// What the codes of a picture's cells mean above 127: Latin-1 (the code
/// is the Unicode code point) or the IBM PC's code page 437 (the built-in
/// font's, and most 256-character sheets drawn from a PC font).
enum class SheetCodePage : std::uint8_t { Latin1 = 0, Cp437 = 1 };

/// How a picture of characters is cut up.
struct SheetLayout {
    int  cellW = 8, cellH = 8;
    int  firstCode = 32;        ///< character of the top-left cell
    bool invert = false;        ///< swap ink and paper
    bool proportional = false;  ///< trim each cell to its ink
    SheetCodePage codePage = SheetCodePage::Latin1;
    bool operator==(const SheetLayout& o) const
    {
        return cellW == o.cellW && cellH == o.cellH && firstCode == o.firstCode &&
               invert == o.invert && proportional == o.proportional && codePage == o.codePage;
    }
};

/// The cell grid a sheet of this size most likely has (16x16, 16x6, 32x3 …
/// characters); 8x8 cells from the space when nothing fits. A sheet of 256
/// cells from code 0 is read as CP437.
SheetLayout guessSheetLayout(int w, int h);

/// The Unicode code point of byte `code` in `page` (CP437: the built-in
/// font's mapping — below 128 the code itself).
std::uint32_t sheetCodePoint(int code, SheetCodePage page);

/// A TrueType file, checked and ready to draw glyphs. Opaque.
class TrueTypeFace;

class PaintFont {
public:
    static constexpr int kMinPx = 5, kMaxPx = 16384;          ///< em size, pixels
    static constexpr int kCoverage = 64;                   ///< full pixel coverage
    static constexpr int kDefaultThreshold = 28;
    static constexpr std::size_t kMaxFileBytes = 32u * 1024u * 1024u;

    /// The built-in 8x8 (CP437), reached by Unicode code point.
    static PaintFont builtin();
    /// `rgba` = w*h*4 bytes. Ink is what is not the corner's colour, or what
    /// is opaque when the picture has transparency.
    static bool fromSheet(const std::vector<std::uint8_t>& rgba, int w, int h,
                          const SheetLayout& layout, PaintFont& out, std::string& err);
    /// `note`, when given, says how many of the characters the file declares
    /// were read, if some are missing (a file cut short); empty otherwise.
    static bool fromBdf(const std::string& text, PaintFont& out, std::string& err,
                        std::string* note = nullptr);
    /// Checks and indexes the file once; fromTrueType then sizes it.
    static std::shared_ptr<const TrueTypeFace>
    parseTrueType(std::vector<std::uint8_t> bytes, std::string& err);
    /// `px` pixels to the em; a pixel is lit from `threshold` / kCoverage.
    static PaintFont fromTrueType(std::shared_ptr<const TrueTypeFace> face,
                                  int px, int threshold);
    /// A machine's character generator: `rows[code][row]`, dot c in bit c
    /// (IHgrPaintHost::CharSetGlyphs). ASCII 32-126 from the normal codes
    /// $A0-$FE, 7 x 8; the lower case only when the set has one.
    static PaintFont fromAppleCharset(const std::array<std::array<std::uint8_t, 8>, 256>& rows,
                                      bool lowercase);

    /// The glyph drawn for a code point — ONE rule for every font (issue
    /// #28 review): the character itself; else the other case of a letter
    /// (a -> A, A -> a); else the font's default character (a BDF
    /// DEFAULT_CHAR); else its "?"; else null, a blank of missingAdvance().
    /// A space is never replaced by "?". Valid until the font is changed.
    const FontGlyph* glyph(std::uint32_t codePoint) const;
    /// Resolve the same substitutions as glyph() without allocating a bitmap.
    /// Returns -1 for a blank with no glyph.
    std::int64_t resolvedCodePoint(std::uint32_t codePoint) const;
    /// The font has this character itself.
    bool has(std::uint32_t codePoint) const;
    /// Code points of `text` (UTF-8; line breaks and spaces aside) the font
    /// does not have.
    int missingCount(const std::string& text) const;
    /// The characters a bitmap font holds, ascending; for a TrueType font
    /// the ones it has in 32-126 and 160-255 (the rest would mean reading
    /// its whole character map).
    std::vector<std::uint32_t> codePoints() const;
    int lineHeight() const { return lineHeight_; }
    int missingAdvance() const { return missingAdvance_; }

private:
    const FontGlyph* exact(std::uint32_t codePoint) const;
    int lineHeight_ = 8;
    int missingAdvance_ = 8;
    std::int64_t defaultChar_ = -1;     ///< BDF DEFAULT_CHAR, -1 when none
    std::shared_ptr<const TrueTypeFace> face_;
    int px_ = 16, threshold_ = kDefaultThreshold;
    // Filled whole by the bitmap fonts, on demand by a TrueType one.
    mutable std::unordered_map<std::uint32_t, FontGlyph> glyphs_;
};

/// The next code point of UTF-8 `s` from `i` (advanced); U+FFFD for a byte
/// that is not UTF-8.
std::uint32_t nextCodePoint(const std::string& s, std::size_t& i);

/// Lays `text` out from (x, y), wrapping at `pageW` to column `homeX`, and
/// calls plot(px, py) for every lit point inside the page. Returns the top of
/// the line after the last.
template <typename Plot>
int layoutText(const PaintFont& font, const std::string& text, int x, int y,
               int homeX, int pageW, int pageH, Plot&& plot)
{
    int cx = x, cy = y;
    const int line = font.lineHeight();
    for (std::size_t i = 0; i < text.size();) {
        const std::uint32_t cp = nextCodePoint(text, i);
        if (cp == '\n') { cx = homeX; cy += line; continue; }
        const FontGlyph* g = font.glyph(cp);
        const int extent = g ? g->x + g->w : 0;
        // A glyph wider than the page cannot fit on the next line either.
        if (cx + extent > pageW && (cx != homeX || extent <= pageW)) { cx = homeX; cy += line; }
        // A fitted glyph can start above its line (negative bearing).
        if (cy >= pageH && (!g || cy + g->y >= pageH)) break;
        if (!g) { cx += font.missingAdvance(); continue; }
        for (int gy = 0; gy < g->h; ++gy) {
            const int py = cy + g->y + gy;
            if (py < 0 || py >= pageH) continue;
            for (int gx = 0; gx < g->w; ++gx) {
                const int px = cx + g->x + gx;
                if (px >= 0 && px < pageW && g->lit(gx, gy)) plot(px, py);
            }
        }
        cx += g->advance;
    }
    return cy + line;
}

} // namespace hgrpaint

#endif // HGRPAINT_PAINT_FONT_H
