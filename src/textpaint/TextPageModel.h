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

// TextPageModel.h — the Apple II text page as data, for the Text editor
// (textpaint/TextEditor) and the picture -> text converter (TextArt):
//
//   * where a character cell lives in the 1 KB page, in 40 and 80 columns,
//     and which bytes of the page are SCREEN HOLES (never written);
//   * which screen code shows an ASCII character in a given attribute
//     (normal / inverse / flashing / MouseText), and back;
//   * which screen codes a character generator can show as a STABLE shape,
//     the list the converter matches against.
//
// Pure and header-only: no ImGui, no host, no ROM file. Pinned by
// text_art (tests/text_art_test.cpp).
//
// The screen-code facts, graded (CLAUDE.md):
//
//   [B] Apple IIe Technical Reference Manual (Addison-Wesley 1985), ch. 2,
//       "Display character sets" — the primary set:
//         $00-$1F inverse   @ A-Z [ \ ] ^ _      $20-$3F inverse   space - ?
//         $40-$5F flashing  @ A-Z [ \ ] ^ _      $60-$7F flashing  space - ?
//         $80-$9F normal    @ A-Z [ \ ] ^ _      $A0-$BF normal    space - ?
//         $C0-$DF normal    @ A-Z [ \ ] ^ _      $E0-$FF normal    ` a-z { | } ~ DEL
//       and the alternate set (ALTCHARSET, $C00F): the same except
//         $40-$5F MouseText (enhanced //e and //c; the 1983 //e shows inverse
//                 upper case there)          $60-$7F inverse lower case
//   [B] Apple II Reference Manual (1979), "The text mode": the ][ and ][+
//       have the primary set's inverse / flashing / normal split on a
//       64-glyph generator, so $E0-$FF repeat $A0-$BF (no lower case) and
//       there is no alternate set.
//   [B] Same //e manual, ch. 2 — 80 columns: each 40-column position holds
//       two characters, the AUX byte displayed LEFT of the main byte.
//   [B] Rows: byte ((row & 7) << 7) + (row >> 3) * 40 + column of the page
//       (the DRAM-refresh interleave; Sather, Understanding the Apple IIe,
//       ch. 5). The last 8 bytes of each 128-byte group ($x78-$x7F) are
//       never displayed — the SCREEN HOLES peripheral firmware keeps its
//       per-slot scratch in (IIe Technical Reference, "Peripheral-card RAM
//       space in the screen holes"). A visible cell never lands on one:
//       the largest row offset is 2 * 40 + 39 = $77.
//   [C] Whether a generator HAS MouseText, lower case or an alternate set
//       is read off the dump itself (CharRomDump.h; hasMouseText below
//       compares the alternate set's $40-$5F with the inverse capitals).

#ifndef TEXTPAINT_TEXT_PAGE_MODEL_H
#define TEXTPAINT_TEXT_PAGE_MODEL_H

#include <array>
#include <cstdint>
#include <vector>

namespace textpaint {

inline constexpr int kCols      = 40;     ///< character positions a row (80 in 80 columns)
inline constexpr int kRows      = 24;
inline constexpr int kPageBytes = 0x400;  ///< one text page ($0400 or $0800)
inline constexpr int kCellW     = 7;      ///< dots a character cell
inline constexpr int kCellH     = 8;
inline constexpr uint8_t kBlank = 0xA0;   ///< a normal space
/// The two text pages' bases.
inline constexpr uint16_t pageBase(bool page2) { return page2 ? 0x0800 : 0x0400; }

/// Page-relative offset (0..$3F7) of 40-column cell (col, row), or -1.
inline int cellOffset(int col, int row)
{
    if (col < 0 || col >= kCols || row < 0 || row >= kRows) return -1;
    return ((row & 7) << 7) + (row >> 3) * 40 + col;
}

/// A screen hole: the last 8 bytes of every 128-byte group of the page.
inline bool isScreenHole(int off) { return ((off & 0x3FF) & 0x7F) >= 0x78; }

/// The editor keeps a page as ONE buffer: the 1 KB main page in 40 columns,
/// [aux 1 KB][main 1 KB] in 80 (the A2FC / DLGR plane order). Offset of cell
/// x (0..cols-1) on `row` in that buffer, or -1.
inline int cellBufferOffset(int x, int row, int cols)
{
    if (cols == 80) {
        const int off = cellOffset(x >> 1, row);
        if (x < 0 || x >= 80 || off < 0) return -1;
        return (x & 1) ? kPageBytes + off : off;   // even x = aux, left of main
    }
    return cellOffset(x, row);
}

/// What a typed character is drawn as.
enum class Attr : uint8_t { Normal = 0, Inverse = 1, Flash = 2, MouseText = 3 };

inline const char* attrName(Attr a)
{
    switch (a) {
    case Attr::Normal:    return "normal";
    case Attr::Inverse:   return "inverse";
    case Attr::Flash:     return "flashing";
    case Attr::MouseText: return "MouseText";
    }
    return "?";
}

/// The screen code that shows printable ASCII `ch` ($20-$7E) in attribute
/// `a`, or -1 when this generator has none:
///   * `altChar` — ALTCHARSET is on (only meaningful with an alternate set);
///   * `lowercase` — the generator draws lower case ($E0-$FF normal). Without
///     it a-z fold to A-Z, as the machine's own firmware does.
/// Flash does not exist under ALTCHARSET ($40-$7F are MouseText and inverse
/// lower case there), and MouseText exists only there: both give -1 off
/// their set, the caller says why. MouseText takes the character whose
/// capital is the glyph's index: '@' 'A'-'Z' '[' '\' ']' '^' '_' -> $40-$5F.
inline int screenCode(unsigned ch, Attr a, bool altChar, bool lowercase)
{
    if (ch < 0x20 || ch > 0x7E) return -1;
    const bool lower = ch >= 0x60;                  // ` a-z { | } ~
    const unsigned folded = lower ? ch - 0x20 : ch;   // its capital / punctuation
    switch (a) {
    case Attr::Normal:
        return static_cast<int>((lower && lowercase ? ch : folded) | 0x80);
    case Attr::Inverse:
        if (lower && lowercase && altChar) return static_cast<int>(ch);   // $60-$7F alt set
        return static_cast<int>(folded >= 0x40 ? folded - 0x40 : folded);
    case Attr::Flash:
        if (altChar) return -1;
        return static_cast<int>(folded >= 0x40 ? folded : folded + 0x40);
    case Attr::MouseText:
        if (!altChar || folded < 0x40) return -1;
        return static_cast<int>(folded);
    }
    return -1;
}

/// A screen code read back: the character it shows and how. MouseText
/// codes report the ASCII capital of their index.
struct ScreenChar {
    char ascii = ' ';
    Attr attr = Attr::Normal;
};

inline ScreenChar decodeScreenCode(uint8_t code, bool altChar, bool lowercase)
{
    ScreenChar s;
    auto upper6 = [](unsigned v) { return static_cast<char>(v < 0x20 ? v + 0x40 : v); };
    if (code >= 0x80) {
        unsigned v = code & 0x7F;
        if (v < 0x20) v += 0x40;                    // $80-$9F: the capitals again
        if (v >= 0x60 && !lowercase) v -= 0x40;     // 64-glyph part: $E0-$FF = $A0-$BF
        s.ascii = static_cast<char>(v);
        s.attr = Attr::Normal;
    } else if (code < 0x40) {
        s.ascii = upper6(code);
        s.attr = Attr::Inverse;
    } else if (altChar && code < 0x60) {
        s.ascii = static_cast<char>(code);
        s.attr = Attr::MouseText;
    } else if (altChar) {
        s.ascii = static_cast<char>(code);         // inverse lower case
        s.attr = Attr::Inverse;
    } else {
        s.ascii = upper6(code & 0x3F);
        s.attr = Attr::Flash;
    }
    return s;
}

/// What a character generator offers.
struct CharSet {
    bool altSet    = false;   ///< it has an alternate set (a //e-class 4 KB part)
    bool lowercase = false;   ///< it draws lower case
    bool mouseText = false;   ///< MouseText at the alternate set's $40-$5F
};

/// A generator's 256 glyphs as the screen shows them: 8 rows a code, dot c
/// (0 = left) in bit c, 1 = lit — inverse codes already dark-on-lit,
/// flashing codes in their FIRST phase — the one a never-clocked display
/// draws: on a //e generator that is the inverse look (the renderer reads
/// the code & $3F, the inverse range), on a ][ / ][+ part the dump's own
/// $40-$7F glyphs, the normal look (POM2's Apple2Display, measured on the
/// catalogued ROMs 2026-12-02).
using GlyphRows = std::array<std::array<uint8_t, kCellH>, 256>;

/// [C] MouseText is there when the alternate set's $40-$5F are not the
/// inverse capitals of $00-$1F (the 1983 //e's alternate set repeats them).
inline bool hasMouseText(const GlyphRows& alt)
{
    for (int i = 0; i < 0x20; ++i)
        for (int r = 0; r < kCellH; ++r)
            if ((alt[0x40 + i][r] & 0x7F) != (alt[i][r] & 0x7F)) return true;
    return false;
}

/// Whether `code` flashes: $40-$7F of the primary set — and of a part with
/// no alternate set whatever ALTCHARSET says ([B] IIe Technical Reference /
/// Apple II Reference Manual; POM2's renderer takes the alternate set only
/// with a 4 KB generator, Apple2Display.cpp lookupCsbitsGlyph).
inline bool codeFlashes(uint8_t code, bool altChar, bool altSet)
{
    return code >= 0x40 && code < 0x80 && !(altChar && altSet);
}

/// The glyph the screen shows for `code` at FLASH phase `phase`: the table
/// holds a flashing code in its first phase (see GlyphRows), and the second phase is the
/// same dots inverted — every row XOR $7F, as Apple2Display's text painters
/// do (`if (g.flash && flashPhase) bits ^= 0x7F`). [B] IIe Technical
/// Reference: a flashing character alternates between normal and inverse.
inline std::array<uint8_t, kCellH> shownGlyph(const GlyphRows& g, uint8_t code,
                                              bool altChar, bool altSet, bool phase)
{
    std::array<uint8_t, kCellH> rows = g[code];
    if (phase && codeFlashes(code, altChar, altSet))
        for (uint8_t& r : rows) r = static_cast<uint8_t>((r ^ 0x7F) & 0x7F);
    return rows;
}

/// Which codes the converter may pick.
struct CodeFilter {
    bool inverse   = true;    ///< the dark-on-lit glyphs
    bool upperOnly = false;   ///< no lower case even where the set has it
    bool mouseText = false;   ///< MouseText (alternate set only)
    // No "flashing" choice, on purpose (bug hunt r5 textart 1): a flashing
    // code's first phase IS its inverse twin on a //e (normal on a ][+), so
    // it never adds a shape — with the inverse glyphs on it could only tie
    // and lose, and with them off it put a blinking cell where an inverse
    // one was asked NOT to be. The matcher never picks a flashing code.
};

/// The screen codes that show a distinct glyph on `cs` with ALTCHARSET
/// `altChar`, narrowed by `f`. Duplicates are left out ($80-$9F repeat
/// $C0-$DF; a 64-glyph part's $E0-$FF repeat $A0-$BF), and so are the
/// flashing codes $40-$7F of the primary set, which never add a shape (see
/// CodeFilter). ORDER MATTERS: a matcher keeps the first of equal scores, so
/// the normal codes come first, then inverse, then MouseText.
inline std::vector<uint8_t> allowedCodes(const CharSet& cs, bool altChar, const CodeFilter& f)
{
    const bool alt = altChar && cs.altSet;
    const bool lower = cs.lowercase && !f.upperOnly;
    std::vector<uint8_t> out;
    auto range = [&out](int from, int to) {
        for (int c = from; c < to; ++c) out.push_back(static_cast<uint8_t>(c));
    };
    range(0xA0, 0xE0);                                   // normal: space - ? @ A-Z [ \ ] ^ _
    if (lower) range(0xE0, 0x100);                       // normal lower case
    if (f.inverse) range(0x00, 0x40);                    // inverse capitals and punctuation
    if (alt && lower && f.inverse) range(0x60, 0x80);    // inverse lower case (alternate set)
    if (alt && cs.mouseText && f.mouseText) range(0x40, 0x60);
    return out;
}

/// The hole rule checked against the row table: the 960 visible cells map
/// to 960 distinct offsets, none a hole, and every other byte of the page
/// is a hole — 960 + 64 = 1024.
inline bool everyByteIsACellOrAHole()
{
    std::array<int, kPageBytes> seen{};
    for (int r = 0; r < kRows; ++r)
        for (int c = 0; c < kCols; ++c) {
            const int off = cellOffset(c, r);
            if (off < 0 || isScreenHole(off) || seen[static_cast<std::size_t>(off)]++) return false;
        }
    for (int off = 0; off < kPageBytes; ++off)
        if (!seen[static_cast<std::size_t>(off)] && !isScreenHole(off)) return false;
    return true;
}

} // namespace textpaint

#endif // TEXTPAINT_TEXT_PAGE_MODEL_H
