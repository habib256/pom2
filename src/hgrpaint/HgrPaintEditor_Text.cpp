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

// HgrPaintEditor_Text.cpp — the Text tool: its keys, its options (the string
// and the caret), the ghost of what Stamp will draw, and the stamp itself.
// The font list and its settings are HgrPaintEditor_Font.cpp's; the fonts
// themselves PaintFont.h's; the key rule TextToolPolicy.h's.
//
// Portable (shared with POM1): ImGui and the host seam only.

#include "HgrPaintEditor.h"
#include "PaintFont.h"
#include "PaintLayout.h"
#include "TextToolPolicy.h"

#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using hgrpaint::HgrColor;
using hgrpaint::layout::Flow;
using hgrpaint::layout::buttonWidth;
namespace tt = hgrpaint::texttool;

namespace {

// A key that types a character: never a tool letter while the Text tool
// has a caret (its character may only arrive next frame — ImGui trickles a
// text event behind the key event of the same frame).
bool typingKeyPressed()
{
    const auto any = [](ImGuiKey from, ImGuiKey to) {
        for (int k = from; k <= to; ++k)
            if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(k), true)) return true;
        return false;
    };
    return ImGui::IsKeyPressed(ImGuiKey_Space, true) || any(ImGuiKey_0, ImGuiKey_Z) ||
           any(ImGuiKey_Apostrophe, ImGuiKey_GraveAccent) ||
           any(ImGuiKey_Keypad0, ImGuiKey_KeypadAdd) ||
           ImGui::IsKeyPressed(ImGuiKey_KeypadEqual, true) ||
           ImGui::IsKeyPressed(ImGuiKey_Oem102, true);
}

} // namespace

int hgrpaint::HgrPaintEditor::textBoxCallback(ImGuiInputTextCallbackData* d)
{
    // Refocused by a key or a click elsewhere: ImGui selects the whole text
    // of a field it focuses, and the next letter would replace it. The
    // cursor goes to the end instead, nothing selected.
    auto* self = static_cast<HgrPaintEditor*>(d->UserData);
    if (self && self->textCaretToEnd_) {
        d->CursorPos = d->SelectionStart = d->SelectionEnd = d->BufTextLen;
        self->textCaretToEnd_ = false;
    }
    return 0;
}

void hgrpaint::HgrPaintEditor::textNewLine()
{
    textY = std::min(textY + textFont.lineHeight(), kHiresHeight - 1);
    textX = textHomeX;
    focusTextBox();
}

void hgrpaint::HgrPaintEditor::appendToText(uint32_t codePoint)
{
    std::string t(textBuf);
    if (!tt::appendTypedUtf8(t, codePoint, sizeof(textBuf) - 1)) return;
    std::snprintf(textBuf, sizeof textBuf, "%s", t.c_str());
}

bool hgrpaint::HgrPaintEditor::handleTextKeys()
{
    ImGuiIO& io = ImGui::GetIO();
    // Another field has the keys (a dialog's name, the font search): theirs.
    if (io.WantTextInput && !textBoxActive_) return false;
    const tt::TextKeyState s{textPlaced, textBoxActive_, textBuf[0] == '\0'};

    bool handled = false;
    const auto apply = [&](tt::TextRoute r) {
        if (r == tt::TextRoute::Shortcut) return;
        handled = true;
        switch (r) {
        case tt::TextRoute::Shortcut:
        case tt::TextRoute::Box:       break;
        case tt::TextRoute::Type:      focusTextBox(); break;
        case tt::TextRoute::Stamp:
            stampText(textBuf, color);
            textBuf[0] = '\0';
            focusTextBox();
            break;
        case tt::TextRoute::NewLine:   textNewLine(); break;
        case tt::TextRoute::ClearText: textBuf[0] = '\0'; focusTextBox(); break;
        case tt::TextRoute::Unplace:   textPlaced = false; focusTextInput = false; break;
        case tt::TextRoute::EraseLast: {
            std::string t(textBuf);
            tt::eraseLastUtf8(t);
            std::snprintf(textBuf, sizeof textBuf, "%s", t.c_str());
            focusTextBox();
            break;
        }
        case tt::TextRoute::Undo:      flushOpenStroke(); doUndo(); break;
        case tt::TextRoute::Redo:      flushOpenStroke(); doRedo(); break;
        }
    };

    // Ctrl chords (not Ctrl+Alt: Windows' AltGr types). Undo / redo by the
    // rule; any other chord is the box's when it has the keys (copy, paste
    // in the text), the editor's otherwise.
    if (io.KeyCtrl && !io.KeyAlt) {
        if (ImGui::IsKeyPressed(ImGuiKey_Z, refusedReplay_ == 0))
            apply(tt::routeTextKey(io.KeyShift ? tt::TextKey::Redo : tt::TextKey::Undo, s));
        else if (ImGui::IsKeyPressed(ImGuiKey_Y, refusedReplay_ == 0))
            apply(tt::routeTextKey(tt::TextKey::Redo, s));
        return handled || s.boxFocused;
    }
    if (io.KeySuper) return s.boxFocused;

    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        apply(tt::routeTextKey(tt::TextKey::Escape, s));
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))
        apply(tt::routeTextKey(tt::TextKey::Enter, s));
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace, true))
        apply(tt::routeTextKey(tt::TextKey::Backspace, s));
    if (typingKeyPressed())
        apply(tt::routeTextKey(tt::TextKey::Character, s));
    // The characters themselves, when the box does not have the keys: typed
    // here, and the box takes the focus back for the next ones. Consumed, so
    // the box does not type them a second time as it activates.
    if (!s.boxFocused && textPlaced && io.InputQueueCharacters.Size > 0) {
        for (const ImWchar c : io.InputQueueCharacters) appendToText(static_cast<uint32_t>(c));
        io.InputQueueCharacters.resize(0);
        focusTextBox();
        handled = true;
    }
    return handled || s.boxFocused;
}

void hgrpaint::HgrPaintEditor::stampText(const char* text, HgrColor c)
{
    if (!textToolUsable()) return;   // lo-res blocks are too coarse for glyphs
    if (!textPlaced || !text || !*text) return;
    // EVERY lit point of the glyphs is plotted; in a chromatic HGR colour the
    // model's column snap (plotPage) moves a point on the other parity to the
    // colour's column. Until 2026-12-05 the points on the other parity were
    // skipped instead — deliberately, to avoid double-stamping snapped
    // columns — and a stroke one point wide there vanished ("l", "i", "!"
    // in violet). Plotting them only adds points where strokes would vanish
    // (issue #28 review; pinned by paint_font). DHGR has no parity: glyphs
    // stamp as fat 140-px colour pixels. One undo step per stamp.
    beginStroke(true);
    const int nextY = layoutText(textFont, text, textX, textY, textHomeX,
                                 logicalW(), kHiresHeight, [&](int px, int py) {
        applyPlotRaw(px, py, c);   // region op: no mirror
    });
    commitStroke();
    // Drop the caret to the next line so repeated Enter presses stack text.
    textY = std::min(nextY, kHiresHeight - 1);
    textX = textHomeX;
}

void hgrpaint::HgrPaintEditor::drawTextPreview(ImDrawList* dl, const ImVec2& origin,
                                               float xs, float ys) const
{
    // The typed text, as Stamp would draw it: the same layout, the same
    // column snap (textStampColumn), each point once. Runs of points become
    // one rectangle; the cap keeps a page of text inside one draw list
    // (16-bit indices), and only the ghost is cut short there, never the stamp.
    if (textBuf[0] && textToolUsable()) {
        constexpr int kMaxRuns = 6000;
        const int W = logicalW();
        std::vector<uint8_t> lit(static_cast<size_t>(W) * kHiresHeight, 0);
        layoutText(textFont, textBuf, textX, textY, textHomeX, W, kHiresHeight,
                   [&](int px, int py) {
            const int x = tt::textStampColumn(px, color, dhgrMode);
            if (x >= 0 && x < W) lit[static_cast<size_t>(py) * W + static_cast<size_t>(x)] = 1;
        });
        int runs = 0;
        for (int y = 0; y < kHiresHeight && runs < kMaxRuns; ++y) {
            const uint8_t* row = &lit[static_cast<size_t>(y) * W];
            for (int x = 0; x < W && runs < kMaxRuns;) {
                if (!row[x]) { ++x; continue; }
                int e = x;
                while (e < W && row[e]) ++e;
                dl->AddRectFilled(ImVec2(origin.x + static_cast<float>(x) * xs,
                                         origin.y + static_cast<float>(y) * ys),
                                  ImVec2(origin.x + static_cast<float>(e) * xs,
                                         origin.y + static_cast<float>(y + 1) * ys),
                                  IM_COL32(255, 220, 60, 120));
                ++runs;
                x = e;
            }
        }
    }
    // The caret: one line high at the stamp origin.
    const bool phase = (static_cast<int>(ImGui::GetTime() * 2.0) & 1) != 0;
    const FontGlyph* m = textFont.glyph('M');
    const int caretW = m && m->w > 0 ? m->w : textFont.missingAdvance();
    const ImVec2 a(origin.x + static_cast<float>(textX) * xs,
                   origin.y + static_cast<float>(textY) * ys);
    dl->AddRect(a, ImVec2(a.x + static_cast<float>(caretW) * xs,
                          a.y + static_cast<float>(textFont.lineHeight()) * ys),
                phase ? IM_COL32(255, 220, 60, 235) : IM_COL32(255, 220, 60, 110));
}

void hgrpaint::HgrPaintEditor::renderTextOptions()
{
    const bool usable = textToolUsable();
    if (!usable) {
        // The canvas click is ignored on a lo-res page: say so, and grey out
        // what would act on nothing (issue #28 review).
        ImGui::TextWrapped("Text needs an HGR or DHGR page.");
        ImGui::BeginDisabled();
    } else {
        ImGui::TextWrapped("%s", textPlaced
            ? "Type, Enter to stamp. Esc clears, Esc again lifts the caret."
            : "Click the canvas to place the text caret.");
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    // A placed caret (or a key typed while the box had lost the focus) pulls
    // the focus here so keystrokes go to this box (making WantTextInput true)
    // rather than to the emulated keyboard or to the tool letters.
    if (focusTextInput && usable) { ImGui::SetKeyboardFocusHere(); focusTextInput = false; }
    const bool enter = ImGui::InputText("##textbuf", textBuf, sizeof(textBuf),
                                        ImGuiInputTextFlags_EnterReturnsTrue |
                                        ImGuiInputTextFlags_EscapeClearsAll |
                                        ImGuiInputTextFlags_CallbackAlways,
                                        &HgrPaintEditor::textBoxCallback, this);
    textBoxActive_ = usable && ImGui::IsItemActive();
    Flow row;
    row.next(buttonWidth("Stamp"));
    const bool stampClicked = ImGui::Button("Stamp");
    if (usable && textPlaced) {
        // Enter deactivates the InputText (EnterReturnsTrue); the focus comes
        // back for the next line. A mouse Stamp leaves the focus where it is:
        // the keys still reach the text (handleTextKeys).
        if (enter) {
            if (tt::enterInBox(textBuf[0] == '\0') == tt::TextRoute::NewLine) {
                textNewLine();
            } else {
                stampText(textBuf, color); textBuf[0] = '\0';
                focusTextBox();
            }
        } else if (stampClicked && textBuf[0]) {
            stampText(textBuf, color); textBuf[0] = '\0';
        }
    }
    char at[32];
    if (textPlaced) std::snprintf(at, sizeof at, "@ %d,%d", textX, textY);
    else            std::snprintf(at, sizeof at, "(no caret)");
    row.next(ImGui::CalcTextSize(at).x);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", at);
    // What of the text the font cannot draw (drawn as the other case, the
    // font's default character, "?" or a blank: PaintFont::glyph).
    const std::string missing = tt::missingCharactersNote(textFont.missingCount(textBuf));
    if (!missing.empty()) {
        ImGui::TextDisabled("%s", missing.c_str());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Drawn as the other case of the letter, the font's\n"
                              "default character, \"?\", or a blank.");
    }
    renderFontOptions();
    if (!usable) ImGui::EndDisabled();
}
