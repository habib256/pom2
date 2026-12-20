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

// TrueTypeFace — a bounded TrueType reader for PaintFont (why not
// stb_truetype: PaintFont.h). One concern: code point -> outline -> one-bit
// glyph. parse() checks the table directory; every later read goes through
// the bounded accessors, so no byte of the file can lead outside it.

#ifndef HGRPAINT_TRUE_TYPE_FACE_H
#define HGRPAINT_TRUE_TYPE_FACE_H

#include "PaintFont.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace hgrpaint {

class TrueTypeFace {
public:
    bool parse(std::vector<std::uint8_t> bytes, std::string& err);
    int  lineHeight(int px) const;
    /// The character map gives this code point a glyph of its own.
    bool hasGlyph(std::uint32_t codePoint) const { return glyphIndex(codePoint) != 0; }
    FontGlyph render(std::uint32_t codePoint, int px, int threshold,
                     int maxWidth = 0, int maxHeight = 0) const;

private:
    struct Table { std::size_t off = 0, len = 0; };
    struct Point { double x, y; bool on; };
    using Contour = std::vector<Point>;
    struct Outline { std::vector<Contour> contours; std::size_t points = 0; int parts = 0; };

    // Out of range reads are zero.
    std::uint8_t  u8 (std::size_t o) const { return o < data_.size() ? data_[o] : 0; }
    std::uint16_t u16(std::size_t o) const
    { return static_cast<std::uint16_t>((u8(o) << 8) | u8(o + 1)); }
    std::int16_t  s16(std::size_t o) const { return static_cast<std::int16_t>(u16(o)); }
    std::uint32_t u32(std::size_t o) const
    { return (static_cast<std::uint32_t>(u16(o)) << 16) | u16(o + 2); }

    bool findTable(std::size_t dir, unsigned count, const char* tag, Table& out) const;
    unsigned glyphIndex(std::uint32_t codePoint) const;
    unsigned cmapLookup(std::uint32_t codePoint) const;
    bool glyphData(unsigned glyph, std::size_t& off, std::size_t& len) const;
    void outline(unsigned glyph, Outline& out, int depth) const;
    void simpleOutline(std::size_t off, std::size_t end, int contours, Outline& out) const;
    void compositeOutline(std::size_t off, std::size_t end, Outline& out, int depth) const;

    std::vector<std::uint8_t> data_;
    Table head_, maxp_, hhea_, hmtx_, loca_, glyf_, cmap_;
    std::size_t sub_ = 0;        ///< chosen cmap subtable
    bool symbol_ = false;        ///< (3,0): characters sit at $F000
    bool longLoca_ = false;
    unsigned numGlyphs_ = 0, numHMetrics_ = 0;
    int unitsPerEm_ = 1000, ascent_ = 0, descent_ = 0, lineGap_ = 0;
};

} // namespace hgrpaint

#endif // HGRPAINT_TRUE_TYPE_FACE_H
