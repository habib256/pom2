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
//     the list the converter matches against;
//   * the Text tool's rules: the accented letters a NATIONAL character set
//     draws and the codes they are typed at, the cursor (which stops past
//     the page's last cell: nothing scrolls), where a first key with no
//     cursor goes, and the page on the screen against the page edited.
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
#include <cstddef>
#include <cstdint>
#include <string>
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

inline ScreenChar decodeScreenCode(uint8_t code, bool altChar, bool lowercase, bool mouseText = true)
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
        s.attr = mouseText ? Attr::MouseText : Attr::Inverse;
    } else if (altChar) {
        s.ascii = static_cast<char>(code);         // inverse lower case
        s.attr = Attr::Inverse;
    } else {
        s.ascii = upper6(code & 0x3F);
        s.attr = Attr::Flash;
    }
    return s;
}

// ── National character sets: what a typed accented letter becomes ─────────
//
// The export //e character generators redraw up to nine ASCII positions
// with the letters of a national alphabet (French nine, German eight, UK
// one). The positions and the letters, as POM2's catalogued dumps draw them:
//
//   [C] Read off the dumps' glyphs on 2026-12-05 (CharRomCatalog.cpp's
//       files; the normal code's 8 rows inverted, dot 0 on the left), and
//       the inverse $00-$3F twins and the ALTCHARSET inverse lower case
//       $60-$7F checked to draw the same letter as the normal code:
//         FR — apple2e_char_fr.rom (= apple2e_char_frca_unenh.rom, byte for
//              byte), apple2e_char_frca.rom, 342-0274-a.e9 bank 0:
//              # £   @ à   [ °   \ ç   ] §   { é   | ù   } è   ~ ¨
//              (` stays the grave accent)
//         DE — apple2e_char_de.rom, apple2e_char_de_improved.rom:
//              @ §   [ Ä   \ Ö   ] Ü   { ä   | ö   } ü   ~ ß
//              The two files differ at glyphs $40-$5F (the improved one has
//              MouseText there, the other the inverse capitals: an
//              unenhanced part) and at the four lower-case letters ä ö ü ß
//              (normal $FB-$FE, ALTCHARSET inverse $7B-$7E): the same
//              letters, drawn differently — the dots of ä ö ü a row higher
//              with a blank row under them, ß without its descender.
//         UK — apple2e_char_uk.rom, apple2e_char_uk_unenh.rom:  # £
//              (a £ of its own, not the French part's)
//       342-0274-a.e9 bank 1 draws the US set at these codes.
//   [B] The ISO 646 national versions they follow, from the ISO-IR register
//       (ITSCJ, itscj.ipsj.or.jp/ir/NNN.pdf; the page images read
//       2026-12-05):
//         ISO-IR 21 (p. 3.89), German, DIN 66003 (June 1974): @ § [ Ä \ Ö
//           ] Ü { ä | ö } ü ~ ß — the DE dumps' eight.
//         ISO-IR 25 (p. 3.94), French, NF Z 62-010 (1973): # £ @ à [ °
//           \ ç ] § { é | ù } è ~ ¨, ` the grave accent — the FR dumps'
//           nine. Withdrawn in 1985 for ISO-IR 69 (p. 3.228), NF Z 62-010
//           (1982), which also puts µ at 6/0 (`): the dumps follow 1973.
//         ISO-IR 4 (p. 3.9), UK, BS 4730: # £, and 7/14 (~) an overline —
//           which the UK dumps do NOT redraw: they keep the tilde.
//
// Which set the machine runs is read off the glyphs it draws
// (nationalSetFromGlyphs below): an unknown shape gives None, and an
// accented letter is then refused by name.

enum class NationalSet : uint8_t { None = 0, French, German, UK };

namespace detail {
struct NationalPair { unsigned latin1; char ascii; };
// Latin-1 code point -> the ASCII position the set draws it at (table above).
inline constexpr NationalPair kFrench[] = {
    {0xA3, '#'}, {0xE0, '@'}, {0xB0, '['}, {0xE7, '\\'}, {0xA7, ']'},
    {0xE9, '{'}, {0xF9, '|'}, {0xE8, '}'}, {0xA8, '~'} };
inline constexpr NationalPair kGerman[] = {
    {0xA7, '@'}, {0xC4, '['}, {0xD6, '\\'}, {0xDC, ']'},
    {0xE4, '{'}, {0xF6, '|'}, {0xFC, '}'}, {0xDF, '~'} };
inline constexpr NationalPair kUK[] = { {0xA3, '#'} };

template <std::size_t N>
inline int findLatin1(const NationalPair (&t)[N], unsigned ch)
{
    for (const NationalPair& p : t) if (p.latin1 == ch) return static_cast<unsigned char>(p.ascii);
    return -1;
}
template <std::size_t N>
inline unsigned findAscii(const NationalPair (&t)[N], unsigned ascii)
{
    for (const NationalPair& p : t) if (static_cast<unsigned char>(p.ascii) == ascii) return p.latin1;
    return ascii;
}
} // namespace detail

/// The ASCII position at which set `n` draws Latin-1 / Unicode `ch`, or -1.
inline int nationalAscii(unsigned ch, NationalSet n)
{
    switch (n) {
    case NationalSet::French: return detail::findLatin1(detail::kFrench, ch);
    case NationalSet::German: return detail::findLatin1(detail::kGerman, ch);
    case NationalSet::UK:     return detail::findLatin1(detail::kUK, ch);
    case NationalSet::None:   break;
    }
    return -1;
}

/// The character set `n` draws at ASCII position `ascii` — the national
/// letter where it redrew one, else `ascii` itself.
inline unsigned nationalGlyphAt(unsigned ascii, NationalSet n)
{
    switch (n) {
    case NationalSet::French: return detail::findAscii(detail::kFrench, ascii);
    case NationalSet::German: return detail::findAscii(detail::kGerman, ascii);
    case NationalSet::UK:     return detail::findAscii(detail::kUK, ascii);
    case NationalSet::None:   break;
    }
    return ascii;
}

/// Why a typed character was not written.
enum class TypeRefusal : uint8_t {
    None = 0,
    NotInSet,       ///< the machine's character set does not draw it at all
    Redrawn,        ///< an ASCII character whose position a national set redrew
    NoGlyphInAttr,  ///< the set draws it, but not in this attribute
};

struct TypedCode {
    int code = -1;                         ///< the screen code, or -1
    TypeRefusal why = TypeRefusal::None;
    unsigned shownInstead = 0;             ///< Redrawn: what that code shows
};

/// The screen code a typed character (a Unicode code point, as the host's
/// keyboard gives it) takes in attribute `a` on a set with national
/// variant `n` — screenCode, plus the national letters:
///   * a national letter goes to its ASCII position, in every attribute
///     that draws that position AS ITSELF: a letter at a lower-case
///     position ({ | } ~) has no inverse twin with ALTCHARSET off, no
///     flashing one, and folding it to the capitals would write another
///     letter (é -> [ = °): refused instead;
///   * an ASCII character whose position the set redrew is refused (the
///     page would show the national letter, not the key typed);
///   * MouseText is glyphs by index, never a national letter.
inline TypedCode typedScreenCode(unsigned ch, Attr a, bool altChar, bool lowercase, NationalSet n)
{
    TypedCode t;
    if (ch < 0x80) {
        const unsigned shown = nationalGlyphAt(ch, n);
        if (shown != ch && a != Attr::MouseText) {
            t.why = TypeRefusal::Redrawn;
            t.shownInstead = shown;
            return t;
        }
        t.code = screenCode(ch, a, altChar, lowercase);
        if (t.code < 0) {
            t.why = ch >= 0x20 && ch <= 0x7E ? TypeRefusal::NoGlyphInAttr : TypeRefusal::NotInSet;
            return t;
        }
        // A lower-case position folded to its capital (screenCode's rule)
        // lands on a redrawn position too: ` inverse is @, which a French
        // set draws as à.
        const bool folded = ch >= 0x60 && a != Attr::MouseText &&
                            !(lowercase && (a == Attr::Normal || (a == Attr::Inverse && altChar)));
        if (folded && nationalGlyphAt(ch - 0x20, n) != ch - 0x20) {
            t.code = -1;
            t.why = TypeRefusal::NoGlyphInAttr;
        }
        return t;
    }
    const int ascii = nationalAscii(ch, n);
    if (ascii < 0) { t.why = TypeRefusal::NotInSet; return t; }
    const bool lowerPos = ascii >= 0x60;
    const bool drawnAsItself = a == Attr::Normal ? (!lowerPos || lowercase)
                             : a == Attr::Inverse ? (!lowerPos || (lowercase && altChar))
                             : a == Attr::Flash ? !lowerPos
                             : false;   // MouseText
    t.code = drawnAsItself ? screenCode(static_cast<unsigned>(ascii), a, altChar, lowercase) : -1;
    if (t.code < 0) t.why = TypeRefusal::NoGlyphInAttr;
    return t;
}

/// A code point as UTF-8 (for the status line: "no 'é'").
inline std::string utf8Char(unsigned cp)
{
    std::string s;
    if (cp < 0x80) s += static_cast<char>(cp);
    else if (cp < 0x800) {
        s += static_cast<char>(0xC0 | (cp >> 6));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        s += static_cast<char>(0xE0 | (cp >> 12));
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        s += static_cast<char>(0xF0 | (cp >> 18));
        s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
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

// ── Which national set a generator is, from its glyphs ──────────────────────
//
// The generator the machine runs is identified by what it DRAWS at the nine
// positions a national set may redraw (the normal codes of # @ [ \ ] { | }
// ~), not by a name: a session load restores the session's character ROM
// whatever the toolbar says, and a user-replaced dump has no catalogue row.
//
//   [C] The reference shapes, read off the dumps on 2026-12-05 (normal
//       code, 8 rows, each byte XOR $FF & $7F, dot 0 in bit 0, row 0 the
//       most significant byte below): US = apple2e_char_us.rom (the same in
//       apple2e_char_us_unenh.rom, apple2e_char.rom and 342-0274-a.e9
//       bank 1); FR = apple2e_char_fr.rom (the same in apple2e_char_frca.rom,
//       apple2e_char_frca_unenh.rom, 342-0274-a.e9 bank 0); DE =
//       apple2e_char_de.rom, then apple2e_char_de_improved.rom where it
//       differs; UK = apple2e_char_uk.rom (the same in
//       apple2e_char_uk_unenh.rom). A set is recognised only when ALL nine
//       positions match its shapes — the UK's eight unredrawn ones included
//       — so a custom or unknown generator (ReActive's @, a French Touch
//       block font) is None.

namespace detail {
inline constexpr uint8_t kNationalCodes[9] = { 0xA3, 0xC0, 0xDB, 0xDC, 0xDD, 0xFB, 0xFC, 0xFD, 0xFE };
//                                             #     @     [     \     ]     {     |     }     ~
struct NationalShapes { NationalSet set; uint64_t shape[9][2]; };   // up to two drawings a position
inline constexpr uint64_t kUsA3 = 0x14143E143E141400ull, kUsC0 = 0x1C222A3A1A023C00ull,
                          kUsDB = 0x3E06060606063E00ull, kUsDC = 0x0002040810200000ull,
                          kUsDD = 0x3E30303030303E00ull, kUsFB = 0x380C0C060C0C3800ull,
                          kUsFC = 0x0808080808080808ull, kUsFD = 0x0E18183018180E00ull,
                          kUsFE = 0x2C1A000000000000ull;
inline constexpr NationalShapes kNationalShapes[] = {
    { NationalSet::French, {
        {0x1C02020702023D00ull, 0}, {0x10201C203C223C00ull, 0}, {0x0814080000000000ull, 0},
        {0x00003C02023C1008ull, 0}, {0x3C021C221C201E00ull, 0}, {0x20101C223E023C00ull, 0},
        {0x0408222222322C00ull, 0}, {0x10201C223E023C00ull, 0}, {0x2200000000000000ull, 0} } },
    { NationalSet::German, {
        {kUsA3, 0}, {0x3C021C221C201E00ull, 0}, {0x220814223E222200ull, 0},
        {0x221C222222221C00ull, 0}, {0x2200222222221C00ull, 0},
        {0x00221C203C223C00ull, 0x22001C203C223C00ull}, {0x00221C2222221C00ull, 0x22001C2222221C00ull},
        {0x0022002222322C00ull, 0x2200222222322C00ull}, {0x1E22221E22221A02ull, 0x1C22221222221200ull} } },
    { NationalSet::UK, {
        {0x3844040E04047A00ull, 0}, {kUsC0, 0}, {kUsDB, 0}, {kUsDC, 0}, {kUsDD, 0},
        {kUsFB, 0}, {kUsFC, 0}, {kUsFD, 0}, {kUsFE, 0} } },
};
inline uint64_t glyphShape(const std::array<uint8_t, kCellH>& rows)
{
    uint64_t v = 0;
    for (uint8_t r : rows) v = (v << 8) | (r & 0x7Fu);
    return v;
}
} // namespace detail

/// The national variant generator `g` draws (its normal codes as the screen
/// shows them), or None for the US set and for any shape it does not know.
inline NationalSet nationalSetFromGlyphs(const GlyphRows& g)
{
    for (const detail::NationalShapes& n : detail::kNationalShapes) {
        bool all = true;
        for (int i = 0; i < 9 && all; ++i) {
            const uint64_t v = detail::glyphShape(g[detail::kNationalCodes[i]]);
            all = v == n.shape[i][0] || (n.shape[i][1] != 0 && v == n.shape[i][1]);
        }
        if (all) return n.set;
    }
    return NationalSet::None;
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
/// holds a flashing code in its first phase (see GlyphRows). The second, as
/// Apple2Display's text painters draw it: with an alternate set (a //e part)
/// the glyph at $80 | (code & $3F) — [B] Sather, Understanding the Apple IIe,
/// p. 8-13 (page image): flash switches the ROM address, it inverts nothing —
/// and on a ][ / ][+ part the same dots inverted — [B] Gayler, The Apple II
/// Circuit Description, "Flashing Text" (OCR text): a gate "alternately inverts
/// or passes noninverted the serial bit stream", the whole 7 x 8 cell.
inline std::array<uint8_t, kCellH> shownGlyph(const GlyphRows& g, uint8_t code,
                                              bool altChar, bool altSet, bool phase)
{
    std::array<uint8_t, kCellH> rows = g[code];
    if (!phase || !codeFlashes(code, altChar, altSet)) return rows;
    if (altSet) rows = g[0x80u | (code & 0x3Fu)];
    else for (uint8_t& r : rows) r = static_cast<uint8_t>((r ^ 0x7F) & 0x7F);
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

// ── The Text tool's cursor ──────────────────────────────────────────────────
//
// A cell, or PAST the page's last cell: the page does not scroll, so once
// the last cell is written the next key has nowhere to go — it writes
// nothing and the editor says the page is full (it used to overwrite the
// last cell again, silently).

struct TypingCursor {
    int  x = 0, y = 0;
    bool pastEnd = false;   ///< the last cell is written; nothing more fits
};

/// After a character is written at `c`: the next cell, the end of a row
/// going on to the start of the next, the last cell to pastEnd.
inline TypingCursor cursorAfterType(TypingCursor c, int cols)
{
    if (c.pastEnd) return c;
    if (c.x + 1 < cols) ++c.x;
    else if (c.y + 1 < kRows) { c.x = 0; ++c.y; }
    else c.pastEnd = true;
    return c;
}

/// Successive keys make ONE undo step, a typing run — but a run starts only
/// with a key that wrote something. A key that changed nothing (a space typed
/// over a space) pushed no step; had it started the run, the next key would
/// merge into whatever step was last — a Pencil stroke, a Clear page — and
/// one Undo would take both (review, 2026-12-05).
inline bool typingRunAfterKey(bool runBefore, bool wrote) { return runBefore || wrote; }

/// Return: the next row at `homeX` (the column clicked). False on the last
/// row — the cursor stays where it is, the page is full.
inline bool cursorAfterReturn(TypingCursor& c, int homeX)
{
    if (c.y + 1 >= kRows) return false;
    c = TypingCursor{homeX, c.y + 1, false};
    return true;
}

/// Backspace: the cell it blanks, the cursor left on it. Past the end it is
/// the last cell itself; at the first cell there is none (false).
inline bool cursorAfterBackspace(TypingCursor& c, int cols)
{
    if (c.pastEnd) { c.pastEnd = false; return true; }
    if (c.x > 0) { --c.x; return true; }
    if (c.y > 0) { c.x = cols - 1; --c.y; return true; }
    return false;
}

/// The arrows. Left from past the end lands on the last cell; right and
/// down there stay past it; the end of a row wraps both ways.
inline TypingCursor cursorAfterArrow(TypingCursor c, int dx, int dy, int cols)
{
    if (c.pastEnd) {
        if (dx > 0 || dy > 0 || (dx == 0 && dy == 0)) return c;
        c.pastEnd = false;
        if (dx < 0) return c;
    }
    if (dx < 0) {
        if (c.x > 0) --c.x;
        else if (c.y > 0) { c.x = cols - 1; --c.y; }
    } else if (dx > 0) {
        if (c.x + 1 < cols) ++c.x;
        else if (c.y + 1 < kRows) { c.x = 0; ++c.y; }
    }
    c.y = c.y + dy < 0 ? 0 : c.y + dy >= kRows ? kRows - 1 : c.y + dy;
    return c;
}

/// Where a printable key puts the cursor when the Text tool is selected but
/// no cursor is on (the key then TYPES there, it is not a tool shortcut):
/// the cell under the mouse when the mouse is over the page, else where the
/// cursor last was (pastEnd kept), else the top-left cell — `last` starts
/// there.
inline TypingCursor cursorForFirstKey(bool overCanvas, int hoverX, int hoverY,
                                      TypingCursor last, int cols)
{
    auto clampTo = [](int v, int hi) { return v < 0 ? 0 : v > hi ? hi : v; };
    if (overCanvas && hoverX >= 0 && hoverY >= 0)
        return TypingCursor{clampTo(hoverX, cols - 1), clampTo(hoverY, kRows - 1), false};
    last.x = clampTo(last.x, cols - 1);
    last.y = clampTo(last.y, kRows - 1);
    return last;
}

// ── The page on the Apple II's screen ───────────────────────────────────────
//
// The editor writes one text page; the screen may show the other, the
// other width, or graphics. Typing then changes nothing visible, so the
// editor OPENS on the page the screen shows and says so whenever they
// differ. [B] the scanned page is hgrpaint::scannedVideoPage's (Sather,
// Understanding the Apple IIe, Table 8.7 (p. 8-21): PAGE2 selects the page
// only with 80STORE off), which the caller reduces to this. A card with its
// own picture on the monitor (a Videx Videoterm under TEXT + AN0 on a ][ /
// ][+, an UltraTerm, a VidHD in Super Hi-Res) hides the Apple's text page
// whatever the switches say: the host reports that frame's picture
// (`cardPicture`, POM2's own display state — Apple2Display::
// cardVideoOnScreen — not a hardware claim).

struct ScreenText {
    bool text  = false;   ///< TEXT mode: the whole page is on screen
    bool mixed = false;   ///< graphics with MIXED: the page's rows 20-23 are
    bool page2 = false;   ///< the text page those come from
    bool col80 = false;   ///< in 80 columns (80COL on a //e)
    bool cardPicture = false;   ///< a card's own picture is on the monitor
};

/// The page and width to open on: the screen's, when it shows text (or the
/// mixed rows); otherwise — graphics, or a card's picture — the ones given
/// (the saved pick) are kept. 80
/// columns only with an aux bank (`has80`).
inline void pageToOpenOn(const ScreenText& s, bool has80, bool& page2, bool& col80)
{
    if (s.cardPicture || (!s.text && !s.mixed)) return;
    page2 = s.page2;
    col80 = s.col80 && has80;
}

enum class PageOnScreen : uint8_t {
    Same = 0,        ///< what is edited is what is shown
    MixedRows,       ///< the same page, but only its last four rows show
    Graphics,        ///< no text on screen at all
    OtherPage,       ///< the screen shows the other text page
    OtherWidth,      ///< the same page in the other width
    OtherPageAndWidth,
    CardPicture,     ///< a card's picture is on the monitor, no Apple text page
};

inline PageOnScreen pageOnScreen(const ScreenText& s, bool page2, bool col80)
{
    if (s.cardPicture) return PageOnScreen::CardPicture;
    if (!s.text && !s.mixed) return PageOnScreen::Graphics;
    const bool p = s.page2 != page2, w = s.col80 != col80;
    if (p && w) return PageOnScreen::OtherPageAndWidth;
    if (p) return PageOnScreen::OtherPage;
    if (w) return PageOnScreen::OtherWidth;
    return s.text ? PageOnScreen::Same : PageOnScreen::MixedRows;
}

/// The note for it (empty when the page is the one shown).
inline std::string pageOnScreenNote(PageOnScreen m, const ScreenText& s)
{
    const std::string shown = std::string("page ") + (s.page2 ? "2" : "1") +
                              (s.col80 ? " in 80 columns" : " in 40 columns");
    switch (m) {
    case PageOnScreen::Same:      return {};
    case PageOnScreen::MixedRows: return "Mixed graphics: only rows 20-23 of this page are on screen";
    case PageOnScreen::Graphics:  return "The screen shows graphics: this page is in memory only";
    case PageOnScreen::CardPicture:
        return "The screen shows a card's own picture (an 80-column or video card): this page is in memory only";
    case PageOnScreen::OtherPage:
    case PageOnScreen::OtherPageAndWidth:
    case PageOnScreen::OtherWidth:
        return "Not the page on screen: the Apple II shows " + shown;
    }
    return {};
}

} // namespace textpaint

#endif // TEXTPAINT_TEXT_PAGE_MODEL_H
