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

// TextToolPolicy — the Paint editor's Text tool rules that a test can reach:
// where a key goes while the tool has a caret, where a stamped point lands
// in an HGR colour, and where the caret goes when the page changes width.
// Pure: no ImGui, no file access (tests/paint_font_test.cpp). The editor
// (HgrPaintEditor_Text.cpp) maps ImGui's keys onto TextKey and carries out
// the route.

#ifndef HGRPAINT_TEXT_TOOL_POLICY_H
#define HGRPAINT_TEXT_TOOL_POLICY_H

#include "HgrPaintModel.h"   // HgrColor, snapColumn

#include <algorithm>
#include <cstdint>
#include <string>

namespace hgrpaint {
namespace texttool {

/// A key as the Text tool sees it. Character = anything that types (a
/// letter, a digit, punctuation, the space bar), whatever its tool letter.
enum class TextKey : std::uint8_t { Character, Enter, Escape, Backspace, Undo, Redo, Other };

/// What happens to it.
enum class TextRoute : std::uint8_t {
    Shortcut,   ///< the editor's shortcuts (tool letters, colours, zoom)
    Box,        ///< the focused text box handles it itself
    Type,       ///< into the text, and the box takes the focus back
    Stamp,      ///< draw the text at the caret
    NewLine,    ///< the caret one line down, the box keeps the focus
    ClearText,  ///< empty the text, keep the caret
    Unplace,    ///< lift the caret: keys are shortcuts again
    EraseLast,  ///< remove the last character
    Undo, Redo  ///< the editor's history (a stamp), not the box's
};

struct TextKeyState {
    bool caret = false;      ///< the Text tool is selected, on a page that takes text, with a caret
    bool boxFocused = false; ///< the text box has the keyboard
    bool boxEmpty = true;
};

/// THE RULE (issue #28 review, 2026-12-05). With a caret placed, every key
/// that types goes to the text — focused box or not — so a click on Stamp,
/// a colour, a slider or the font list never turns the next letters into
/// tool picks (L = Line, O = Ellipse, E = Eraser). Enter stamps, or on an
/// empty box moves the caret one line down. Esc empties the text, a second
/// Esc lifts the caret. Ctrl+Z / Ctrl+Y undo and redo the STAMPS while the
/// box is empty (with text in it, the box undoes its own typing). With no
/// caret the tool letters work as for every other tool.
inline TextRoute routeTextKey(TextKey k, const TextKeyState& s)
{
    if (!s.caret) {
        if (s.boxFocused) {
            if ((k == TextKey::Undo || k == TextKey::Redo) && s.boxEmpty)
                return k == TextKey::Undo ? TextRoute::Undo : TextRoute::Redo;
            return TextRoute::Box;
        }
        return TextRoute::Shortcut;
    }
    switch (k) {
    case TextKey::Character: return s.boxFocused ? TextRoute::Box : TextRoute::Type;
    case TextKey::Enter:
        if (s.boxFocused) return TextRoute::Box;        // the box reports Enter itself
        return s.boxEmpty ? TextRoute::NewLine : TextRoute::Stamp;
    case TextKey::Escape:
        // A focused box with text clears itself (EscapeClearsAll).
        if (s.boxEmpty) return TextRoute::Unplace;
        return s.boxFocused ? TextRoute::Box : TextRoute::ClearText;
    case TextKey::Backspace: return s.boxFocused ? TextRoute::Box : TextRoute::EraseLast;
    case TextKey::Undo:
        return s.boxFocused && !s.boxEmpty ? TextRoute::Box : TextRoute::Undo;
    case TextKey::Redo:
        return s.boxFocused && !s.boxEmpty ? TextRoute::Box : TextRoute::Redo;
    case TextKey::Other: break;
    }
    return s.boxFocused ? TextRoute::Box : TextRoute::Shortcut;
}

/// What Enter does in the box (it reports Enter, the box being focused).
inline TextRoute enterInBox(bool boxEmpty)
{
    return boxEmpty ? TextRoute::NewLine : TextRoute::Stamp;
}

/// The column a lit point of a glyph is drawn on. HGR: a chromatic colour
/// lives on one column parity (Violet / Blue even, Green / Orange odd) and
/// the model's snapColumn moves a point to it — every lit point is drawn
/// there, so a stroke one point wide on the other parity moves by one
/// instead of vanishing. DHGR and White / Black: the point's own column.
inline int textStampColumn(int x, HgrColor c, bool dhgr)
{
    return dhgr || c == HgrColor::Black || c == HgrColor::White ? x : snapColumn(x | 1, c);
}

/// The caret's column on a page `toW` wide, from one `fromW` wide (HGR 280,
/// DHGR 140, DLGR 560): the same place on the screen, inside the page.
inline int rescaleColumn(int x, int fromW, int toW)
{
    if (fromW <= 0 || toW <= 0) return 0;
    const long long scaled = static_cast<long long>(x) * toW / fromW;
    return static_cast<int>(std::clamp<long long>(scaled, 0, toW - 1));
}

/// Append code point `cp` to `out` as UTF-8 if it types (no control code,
/// no surrogate) and fits under `limit` bytes; false when it was not added.
inline bool appendTypedUtf8(std::string& out, std::uint32_t cp, std::size_t limit)
{
    if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp < 0xA0) ||
        (cp >= 0xD800 && cp < 0xE000) || cp > 0x10FFFF)
        return false;
    char b[4];
    std::size_t n = 0;
    if (cp < 0x80) { b[n++] = static_cast<char>(cp); }
    else if (cp < 0x800) {
        b[n++] = static_cast<char>(0xC0 | (cp >> 6));
        b[n++] = static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        b[n++] = static_cast<char>(0xE0 | (cp >> 12));
        b[n++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        b[n++] = static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        b[n++] = static_cast<char>(0xF0 | (cp >> 18));
        b[n++] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        b[n++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        b[n++] = static_cast<char>(0x80 | (cp & 0x3F));
    }
    if (out.size() + n > limit) return false;
    out.append(b, n);
    return true;
}

/// `s` without its last UTF-8 character.
inline void eraseLastUtf8(std::string& s)
{
    if (s.empty()) return;
    std::size_t i = s.size() - 1;
    while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) --i;
    s.erase(i);
}

/// The panel's line about the characters the font lacks; empty when none.
inline std::string missingCharactersNote(int missing)
{
    if (missing <= 0) return {};
    return missing == 1 ? std::string("1 character not in this font")
                        : std::to_string(missing) + " characters not in this font";
}

} // namespace texttool
} // namespace hgrpaint

#endif // HGRPAINT_TEXT_TOOL_POLICY_H
