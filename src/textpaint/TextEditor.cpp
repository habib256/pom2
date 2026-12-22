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

// TextEditor — the editing core: the page, the edits and their history, the
// tools, the keys and the canvas. The window around it is
// TextEditor_Layout.cpp, the picture import TextEditor_Import.cpp.

#include "TextEditor.h"

#include "hgrpaint/HgrPaintModel.h"  // scannedVideoPage: the page on screen
#include "hgrpaint/PaintLayout.h"   // layout::holdKeyboard: the editors' key rule

#include "imgui.h"

#include <string>
#include <map>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <vector>

namespace textpaint {

namespace {
constexpr int kTexH = kRows * kCellH;    // 192
constexpr std::size_t kMaxUndo = 64;
} // namespace

TextEditor::TextEditor(hgrpaint::IHgrPaintHost* host_)
    : host(host_),
      shadow(kPageBytes, kBlank),
      rgba(static_cast<std::size_t>(2 * kCols * kCellW) * kTexH, 0xFF000000u)
{
}

TextEditor::~TextEditor()
{
    releaseGL();
}

void TextEditor::releaseGL()
{
    if (host) {
        if (tex)            host->destroyTexture(tex);
        if (pickerTex)      host->destroyTexture(pickerTex);
        if (imp.srcTex)     host->destroyTexture(imp.srcTex);
        if (imp.previewTex) host->destroyTexture(imp.previewTex);
    }
    tex = pickerTex = imp.srcTex = imp.previewTex = nullptr;
    imp.srcDirty = !imp.shown.px.empty();
}

TextEditor::Session TextEditor::session() const
{
    Session s;
    s.page2 = page2Wanted;              // the preferences: not the page opened on,
    s.col80 = col80Wanted;              // nor what this machine allows now
    s.zoomIdx = zoomIdx;
    s.fit = fitToWindow;
    s.attr = attr;
    s.current = current;
    s.browserDir = browserDir;
    return s;
}

void TextEditor::restoreSession(const Session& s)
{
    // 80 columns need the aux bank: the preference is kept, the live view
    // clamped (render() widens it again on a machine that has one — the
    // settings are restored before the profile is applied, r5 textedit 6).
    // An unknown attribute is normal.
    col80Wanted = s.col80;
    page2Wanted = s.page2;
    openedOn = false;
    switchPage(s.page2, s.col80 && host && host->supportsDhgr());
    zoomIdx = std::clamp(s.zoomIdx, 0, kZoomLadderCount - 1);
    fitToWindow = s.fit;
    attr = (s.attr >= 0 && s.attr <= 2) ? s.attr : 0;
    current = static_cast<uint8_t>(s.current & 0xFF);
    browserDir = s.browserDir;
}

// ── The page ────────────────────────────────────────────────────────────────

void TextEditor::switchPage(bool toPage2, bool toCol80)
{
    if (page2 == toPage2 && col80 == toCol80 &&
        shadow.size() == static_cast<std::size_t>(toCol80 ? 2 * kPageBytes : kPageBytes)) return;
    // The history holds ABSOLUTE addresses of the old page: close and drop it.
    if (editOpen) endEdit();
    painting = erasingRmb = selecting = false;
    pasting = hasSel = false;
    cursorOn = typingRun = false;
    pastEnd = false;
    undo.clear();
    redo.clear();
    refusedReplay_ = 0;   // a refusal on the old page forces nothing on this one
    page2 = toPage2;
    col80 = toCol80;
    shadow.assign(static_cast<std::size_t>(col80 ? 2 * kPageBytes : kPageBytes), kBlank);
    curX = std::min(curX, cols() - 1);
    homeX = std::min(homeX, cols() - 1);
}

uint8_t TextEditor::cellAt(int x, int y) const
{
    const int off = cellBufferOffset(x, y, cols());
    return off < 0 ? kBlank : shadow[static_cast<std::size_t>(off)];
}

uint16_t TextEditor::cellAddress(int x, int y, bool* aux) const
{
    const int off = cellBufferOffset(x, y, cols());
    if (aux) *aux = col80 && off >= 0 && off < kPageBytes;
    return static_cast<uint16_t>(base() + (off < 0 ? 0 : (off & 0x3FF)));
}

int TextEditor::shadowOffset(uint32_t addr) const
{
    if (addr & kAltCharSwitch) return -1;   // a switch, not a byte of the page
    const int rel = static_cast<int>(addr & 0xFFFF) - base();
    if (rel < 0 || rel >= kPageBytes) return -1;
    if (!col80) return rel;
    return (addr & kAuxFlag) ? rel : rel + kPageBytes;
}

void TextEditor::poke(uint32_t addr, uint8_t v)
{
    if (!host) return;
    if (addr & kAltCharSwitch) {             // undo / redo of an import's ALTCHARSET
        host->setAltCharSet(v != 0);
        altChar = v != 0;
        return;
    }
    // The hole rule, once more at the last step: nothing here may reach one.
    if (isScreenHole(static_cast<int>(addr & 0x3FF))) return;
    if (addr & kAuxFlag) host->pokeAuxByte(static_cast<uint16_t>(addr), v);
    else                 host->pokeByte(static_cast<uint16_t>(addr), v);
}

void TextEditor::setCell(int x, int y, uint8_t code)
{
    const int off = cellBufferOffset(x, y, cols());
    if (off < 0 || isScreenHole(off)) return;
    const uint8_t old = shadow[static_cast<std::size_t>(off)];
    if (old == code) return;
    shadow[static_cast<std::size_t>(off)] = code;
    bool aux = false;
    const uint32_t addr = cellAddress(x, y, &aux) | (aux ? kAuxFlag : 0u);
    pending.push_back({addr, old, code});
    poke(addr, code);
}

// ── Edits and history ───────────────────────────────────────────────────────

void TextEditor::beginEdit(bool batch)
{
    if (editOpen) return;
    editOpen = true;
    pending.clear();
    editBatched = batch && host;
    if (editBatched) host->beginBatch();
}

void TextEditor::endEdit(bool mergeWithLast)
{
    if (!editOpen) return;
    editOpen = false;
    if (editBatched && host) host->endBatch();
    editBatched = false;
    if (pending.empty()) return;
    // An edit in between starts the count over: a refused Ctrl+Z, then a
    // word typed, then Ctrl+Z again must ask again (HgrPaintEditor::commitStroke).
    refusedReplay_ = 0;
    if (mergeWithLast && !undo.empty()) {
        undo.back().insert(undo.back().end(), pending.begin(), pending.end());
    } else {
        undo.push_back(std::move(pending));
        if (undo.size() > kMaxUndo) undo.erase(undo.begin());
    }
    pending.clear();
    redo.clear();
}

// The Paint editor's rule (HgrPaintEditor::applyOps): the page is the
// machine's, and TEXT2 is $0800 where a BASIC program starts, TEXT1 is GR
// page 1. A step is replayed only where the page still holds what the edit
// left. Something else wrote there since (the guest, the Paint editor): the
// first Ctrl+Z is refused with a word, the second undoes the cells nothing
// has touched and leaves the others. Until the bug hunt of 2026-12-20 the
// recorded bytes went back whatever the page held now. "The second" is a
// fresh press: the key's auto-repeat is off while a refusal is pending
// (handleKeys), and a new edit, a page switch or a machine restart clears
// the pending refusal (endEdit, switchPage, render) — 2026-12-22.
bool TextEditor::replayHistory(const std::vector<Edit>& ops, bool forward, bool force)
{
    // What each cell held before the edit, and what the edit left there.
    std::map<uint32_t, std::pair<uint8_t, uint8_t>> cells;
    for (const Edit& e : ops) {
        const auto it = cells.emplace(e.addr, std::make_pair(e.oldVal, e.newVal)).first;
        it->second.second = e.newVal;
    }
    const auto untouched = [&](uint32_t addr, const std::pair<uint8_t, uint8_t>& v) {
        const int off = shadowOffset(addr);
        return off < 0 ||   // a switch, not a byte of the page
               shadow[static_cast<std::size_t>(off)] == (forward ? v.first : v.second);
    };
    int changed = 0;
    for (const auto& [addr, v] : cells) changed += untouched(addr, v) ? 0 : 1;
    if (changed && !force) {
        status = forward ? "Page changed since this edit. Redo again to redo the rest of it."
                         : "Page changed since this edit. Undo again to undo the rest of it.";
        return false;
    }
    if (host) host->beginBatch();
    for (const auto& [addr, v] : cells) {
        if (!untouched(addr, v)) continue;
        const uint8_t value = forward ? v.second : v.first;
        const int off = shadowOffset(addr);
        if (off >= 0) shadow[static_cast<std::size_t>(off)] = value;
        poke(addr, value);
    }
    if (host) host->endBatch();
    if (changed)
        status = std::string(forward ? "Redone; " : "Undone; ") + std::to_string(changed) +
                 (changed == 1 ? " cell changed since was left as it is."
                               : " cells changed since were left as they are.");
    return true;
}

void TextEditor::doUndo()
{
    if (editOpen) endEdit();
    painting = erasingRmb = false;
    typingRun = false;
    if (undo.empty()) return;
    const bool again = std::exchange(refusedReplay_, 0) == -1;
    if (!replayHistory(undo.back(), false, again)) { refusedReplay_ = -1; return; }
    std::vector<Edit> ops = std::move(undo.back());
    undo.pop_back();
    redo.push_back(std::move(ops));
    if (redo.size() > kMaxUndo) redo.erase(redo.begin());
}

void TextEditor::doRedo()
{
    if (editOpen) endEdit();
    painting = erasingRmb = false;
    typingRun = false;
    if (redo.empty()) return;
    const bool again = std::exchange(refusedReplay_, 0) == 1;
    if (!replayHistory(redo.back(), true, again)) { refusedReplay_ = 1; return; }
    std::vector<Edit> ops = std::move(redo.back());
    redo.pop_back();
    undo.push_back(std::move(ops));
    if (undo.size() > kMaxUndo) undo.erase(undo.begin());
}

void TextEditor::clearPage()
{
    if (editOpen) endEdit();
    typingRun = false;
    beginEdit(true);
    for (int y = 0; y < kRows; ++y)
        for (int x = 0; x < cols(); ++x) setCell(x, y, kBlank);
    endEdit();
    status = "Page cleared to spaces (Undo brings it back)";
}

// ── Tools ───────────────────────────────────────────────────────────────────

void TextEditor::pickTool(Tool t)
{
    if (t == tool) return;
    if (editOpen) endEdit();
    painting = erasingRmb = false;
    if (t != Tool::Type) { cursorOn = false; typingRun = false; }
    else status.clear();   // "Text tool left: …" is no longer true
    if (t != Tool::Type && t != Tool::Eyedropper) otherTool = t;
    if (t != Tool::Eyedropper) prevTool = t;
    else prevTool = tool;
    tool = t;
}

Attr TextEditor::typedAttr() const
{
    if (attr == 1) return Attr::Inverse;
    if (attr == 2) return altChar ? Attr::MouseText : Attr::Flash;
    return Attr::Normal;
}

void TextEditor::fillRun(int x, int y, uint8_t code)
{
    const int w = cols();
    if (x < 0 || x >= w || y < 0 || y >= kRows) return;
    const uint8_t seed = cellAt(x, y);
    if (seed == code) return;
    std::vector<uint8_t> seen(static_cast<std::size_t>(w) * kRows, 0);
    std::vector<std::pair<int, int>> stack{{x, y}};
    seen[static_cast<std::size_t>(y * w + x)] = 1;
    while (!stack.empty()) {
        const auto [cx, cy] = stack.back();
        stack.pop_back();
        setCell(cx, cy, code);
        const int nb[4][2] = {{cx - 1, cy}, {cx + 1, cy}, {cx, cy - 1}, {cx, cy + 1}};
        for (const auto& n : nb) {
            if (n[0] < 0 || n[0] >= w || n[1] < 0 || n[1] >= kRows) continue;
            const std::size_t i = static_cast<std::size_t>(n[1] * w + n[0]);
            if (seen[i] || cellAt(n[0], n[1]) != seed) continue;
            seen[i] = 1;
            stack.emplace_back(n[0], n[1]);
        }
    }
}

namespace {
const char* const kPageFull = "The page is full: its last cell is written (the page does not scroll)";
const char* const kLastRow  = "The last row: Return has no row to go to (the page does not scroll)";
} // namespace

void TextEditor::placeCursor(int x, int y)
{
    cursorOn = true;
    typingRun = false;
    curX = homeX = std::clamp(x, 0, cols() - 1);
    curY = std::clamp(y, 0, kRows - 1);
    pastEnd = false;
    status.clear();     // a refusal or "page full" said before the click is stale
}

// One key's edit at the cursor, in the typing run's undo step. A key that
// wrote nothing (a space over a space) pushes no step and does NOT start a
// run: the next key's merge would otherwise land in whatever step came
// before — a Pencil stroke, a Clear page (review, 2026-12-05;
// TextPageModel.h typingRunAfterKey).
void TextEditor::writeAtCursor(uint8_t code)
{
    beginEdit(true);
    setCell(curX, curY, code);
    const bool wrote = !pending.empty();
    endEdit(typingRun);
    typingRun = typingRunAfterKey(typingRun, wrote);
}

void TextEditor::blankAtCursor() { writeAtCursor(kBlank); }

void TextEditor::typeChar(unsigned ch)
{
    const Attr a = typedAttr();
    const TypedCode t = typedScreenCode(ch, a, altChar, lowercase(), national);
    if (t.code < 0) {
        // A key that does nothing reads as a broken editor: say why, and
        // name the character (an accented letter included).
        const std::string c = utf8Char(ch);
        switch (t.why) {
        case TypeRefusal::Redrawn:
            status = "This character set draws '" + utf8Char(t.shownInstead) + "' where '" + c +
                     "' would be: '" + c + "' cannot be typed";
            break;
        case TypeRefusal::NoGlyphInAttr:
            status = std::string("No ") + attrName(a) + " glyph for '" + c + "'" +
                     (a == Attr::MouseText ? " (MouseText: @ A-Z [ \\ ] ^ _)" : "");
            break;
        default:
            status = "This character set has no '" + c + "': not typed";
            break;
        }
        return;
    }
    typeCode(static_cast<uint8_t>(t.code));
}

void TextEditor::typeCode(uint8_t code)
{
    // Past the last cell nothing fits: the page does not scroll.
    if (pastEnd) { status = kPageFull; return; }
    writeAtCursor(code);
    // On to the next cell; the end of a row wraps to the next one, and the
    // last cell of the page leaves the cursor past it. A key that went in
    // ends whatever the line said before (a refusal, "page full").
    setCursor(cursorAfterType(cursor(), cols()));
    if (pastEnd) status = kPageFull;
    else status.clear();
}

void TextEditor::copySelection(bool cut)
{
    if (!hasSel) return;
    const int x0 = std::min(selX0, selX1), x1 = std::max(selX0, selX1);
    const int y0 = std::min(selY0, selY1), y1 = std::max(selY0, selY1);
    clip.w = x1 - x0 + 1;
    clip.h = y1 - y0 + 1;
    clip.codes.assign(static_cast<std::size_t>(clip.w) * static_cast<std::size_t>(clip.h), kBlank);
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x)
            clip.codes[static_cast<std::size_t>((y - y0) * clip.w + (x - x0))] = cellAt(x, y);
    if (cut) fillSelection(kBlank);
    status = std::string(cut ? "Cut " : "Copied ") + std::to_string(clip.w) + " x " +
             std::to_string(clip.h) + " cells";
}

void TextEditor::pasteAt(int x, int y)
{
    if (clip.w <= 0) return;
    if (editOpen) endEdit();
    typingRun = false;   // its own undo step: the next key must not merge into it (r5 textedit 4)
    beginEdit(true);
    for (int cy = 0; cy < clip.h; ++cy)
        for (int cx = 0; cx < clip.w; ++cx)
            setCell(x + cx, y + cy, clip.codes[static_cast<std::size_t>(cy * clip.w + cx)]);
    endEdit();
}

void TextEditor::fillSelection(uint8_t code)
{
    if (!hasSel) return;
    if (editOpen) endEdit();
    typingRun = false;   // its own undo step (cut and fill come here)
    beginEdit(true);
    for (int y = std::min(selY0, selY1); y <= std::max(selY0, selY1); ++y)
        for (int x = std::min(selX0, selX1); x <= std::max(selX0, selX1); ++x)
            setCell(x, y, code);
    endEdit();
}

// ── Keys ────────────────────────────────────────────────────────────────────

// The keyboard is the editor's from this frame on (layout::holdKeyboard,
// PaintLayout.h: why it takes two writes).
void TextEditor::holdKeyboard() { hgrpaint::layout::holdKeyboard(); }

void TextEditor::handleKeys()
{
    // Two focus tests. `ownFocus`: the window itself, not one of its pop-ups
    // (the file browser, the import dialog, "Replace?"); only then is a key
    // the PAGE's. The wider one, pop-ups included, only holds the keyboard:
    // a key typed into one of those dialogs must reach neither the guest nor
    // the page (a review found 'a' 'b' typed in Import picture poked two
    // bytes, and Esc there turned the Text tool into Pencil).
    const bool ownFocus = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows |
                                                 ImGuiFocusedFlags_NoPopupHierarchy);
    if (cursorOn && !ownFocus) {
        cursorOn = false;
        typingRun = false;
    }
    if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) return;
    // THE RULE (both editors, DEV.md): a focused editor window owns its own
    // keys — the ones it handles (typed text, Ctrl+Z/Y/C/X/V, Del, the tool
    // letters) never also reach the guest, where Ctrl+C would break a BASIC
    // program and Ctrl+V paste the host clipboard (r5 textedit 1). POM2's
    // GLFW callbacks give a key or a character to the guest only while
    // ImGui does not capture the keyboard (main.cpp glfw_char_callback,
    // keychord::routeHostKey) and still pass the global chords — F11/F12,
    // Ctrl+Alt+F/G, the quick slots (which stop only for WantTextInput,
    // left false here). To type to the Apple II, click its screen.
    holdKeyboard();
    // A pop-up of the editor has the focus: the keyboard is held (above),
    // and no key reaches the page, the tools or the history.
    if (!ownFocus) return;
    // With the Text tool the keys are TEXT this frame (PaintLayout.h
    // keysAreText): the host's Alt keys then do not press the guest's Apple
    // keys — on a Mac AZERTY layout Option types [ ] { } |. Only for the
    // window itself: a pop-up's own fields say so through WantTextInput.
    if (tool == Tool::Type) hgrpaint::layout::keysAreText();
    // A drag in progress (a Pencil / Eraser stroke, a right-drag erase) owns
    // the open undo step: a key that closed it would leave the rest of the
    // drag written to RAM with no step to undo it (review, 2026-12-05). The
    // keys wait for the release.
    if (painting || erasingRmb) return;
    ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) return;   // one of the editor's own fields has them
    auto pressed = [](ImGuiKey k, bool repeat = false) { return ImGui::IsKeyPressed(k, repeat); };

    // Ctrl chords — not Ctrl+Alt: that is Windows' AltGr, which TYPES (an
    // '@' on AZERTY), as ImGui's own InputText tells them apart. On a Mac
    // ImGui maps Cmd to KeyCtrl (ConfigMacOSXBehaviors), so Cmd+Z is undo.
    if (io.KeyCtrl && !io.KeyAlt) {
        // Held, the key repeats, except while a refusal is pending: the
        // repeat would be the "second" press that forces the refused step,
        // ~50 ms later and over the message saying why (as the Paint editor).
        const bool repeat = refusedReplay_ == 0;
        if (pressed(ImGuiKey_Z, repeat)) { if (io.KeyShift) doRedo(); else doUndo(); }
        if (pressed(ImGuiKey_Y, repeat)) doRedo();
        if (pressed(ImGuiKey_C)) copySelection(false);
        if (pressed(ImGuiKey_X)) copySelection(true);
        if (pressed(ImGuiKey_V) && clip.w > 0) {
            // The floating paste takes the arrows, Return and Esc: typing
            // ends, or the keys would move the text cursor and type under it.
            cursorOn = false;
            typingRun = false;
            pasting = true;
            pasteX = hasSel ? std::min(selX0, selX1) : 0;
            pasteY = hasSel ? std::min(selY0, selY1) : 0;
        }
        return;
    }

    auto printable = [](ImWchar c) { return c >= 0x20 && c != 0x7F; };
    // The Text tool with no cursor on: a printable key TYPES — it places the
    // cursor (under the mouse when the mouse is over the page, else where it
    // last was, else the top-left cell) and goes on below. Not a tool
    // shortcut: "PRESS" typed before a click used to pick Pencil, Eraser and
    // Select, and the next click erased.
    if (tool == Tool::Type && !cursorOn && !pasting) {
        bool key = false;
        for (const ImWchar c : io.InputQueueCharacters) key = key || printable(c);
        if (key) {
            const TypingCursor at = cursorForFirstKey(canvasHovered, hoverX, hoverY, cursor(), cols());
            if (canvasHovered) {
                placeCursor(at.x, at.y);        // as a click there would
            } else {                            // where it was: its Return column kept
                cursorOn = true;
                typingRun = false;
                setCursor(at);
                homeX = std::clamp(homeX, 0, cols() - 1);
            }
            hasSel = false;
            holdKeyboard();
        }
    }

    if (typing()) {
        // TEXT: every printable key goes to the page; none is a shortcut.
        for (const ImWchar c : io.InputQueueCharacters)
            if (printable(c)) typeChar(c);
        auto step = [&](int dx, int dy) { typingRun = false; setCursor(cursorAfterArrow(cursor(), dx, dy, cols())); };
        if (pressed(ImGuiKey_LeftArrow, true))  step(-1, 0);
        if (pressed(ImGuiKey_RightArrow, true)) step(+1, 0);
        if (pressed(ImGuiKey_UpArrow, true))    step(0, -1);
        if (pressed(ImGuiKey_DownArrow, true))  step(0, +1);
        if (pressed(ImGuiKey_Home))             { typingRun = false; curX = 0; pastEnd = false; }
        if (pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter)) {
            TypingCursor c = cursor();
            if (cursorAfterReturn(c, homeX)) setCursor(c);
            else status = kLastRow;       // the last row: nowhere to go
        }
        if (pressed(ImGuiKey_Backspace, true)) {
            TypingCursor c = cursor();
            if (cursorAfterBackspace(c, cols())) {
                setCursor(c);
                blankAtCursor();
            }
        }
        if (pressed(ImGuiKey_Delete, true) && !pastEnd) blankAtCursor();
        if (pressed(ImGuiKey_Escape)) { cursorOn = false; typingRun = false; }
        // Room again (Backspace, an arrow off the end): the "full" line goes.
        if (!pastEnd && status == kPageFull) status.clear();
        return;
    }

    // The tool keys are plain keys: a Ctrl+Alt (AltGr) or Super chord is
    // not one of them.
    if (io.KeyCtrl || io.KeyAlt || io.KeySuper) return;
    if (pressed(ImGuiKey_Escape)) {
        if (pasting || hasSel) { pasting = false; hasSel = false; }
        else if (tool == Tool::Type) {
            // The second Esc (the first ended the typing): out of the Text
            // tool, so the letters are tool shortcuts again.
            pickTool(otherTool);
            status = "Text tool left: T P E F I S G are shortcuts again (T to type)";
        }
    }
    if (pasting) {
        if (pressed(ImGuiKey_LeftArrow, true))  pasteX = std::max(pasteX - 1, 1 - clip.w);
        if (pressed(ImGuiKey_RightArrow, true)) pasteX = std::min(pasteX + 1, cols() - 1);
        if (pressed(ImGuiKey_UpArrow, true))    pasteY = std::max(pasteY - 1, 1 - clip.h);
        if (pressed(ImGuiKey_DownArrow, true))  pasteY = std::min(pasteY + 1, kRows - 1);
        if (pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter)) {
            pasteAt(pasteX, pasteY);
            pasting = false;
        }
    }
    if (hasSel && !pasting && (pressed(ImGuiKey_Delete) || pressed(ImGuiKey_Backspace)))
        fillSelection(kBlank);
    // With the Text tool selected every letter types (above): no shortcut.
    if (tool == Tool::Type) return;
    if (pressed(ImGuiKey_T)) pickTool(Tool::Type);
    if (pressed(ImGuiKey_P)) pickTool(Tool::Pencil);
    if (pressed(ImGuiKey_E)) pickTool(Tool::Eraser);
    if (pressed(ImGuiKey_F)) pickTool(Tool::Fill);
    if (pressed(ImGuiKey_I)) pickTool(Tool::Eyedropper);
    if (pressed(ImGuiKey_S)) pickTool(Tool::Select);
    if (pressed(ImGuiKey_G)) showGrid = !showGrid;
    if (pressed(ImGuiKey_Equal) || pressed(ImGuiKey_KeypadAdd)) zoomStep(+1);
    if (pressed(ImGuiKey_Minus) || pressed(ImGuiKey_KeypadSubtract)) zoomStep(-1);
}

// ── The canvas ──────────────────────────────────────────────────────────────

void TextEditor::zoomStep(int dir)
{
    // Out of Fit, a step down lands on the rung at or below the fitted scale.
    const bool between = fitToWindow && fitScale > 0.0f &&
                         static_cast<float>(kZoomLadder[zoomIdx]) < fitScale;
    fitToWindow = false;
    if (dir < 0 && between) return;
    zoomIdx = std::clamp(zoomIdx + dir, 0, kZoomLadderCount - 1);
}

void TextEditor::renderCanvas()
{
    // What the canvas shows: the page, plus a floating paste where it would land.
    std::vector<uint8_t> view = shadow;
    if (pasting && clip.w > 0)
        for (int cy = 0; cy < clip.h; ++cy)
            for (int cx = 0; cx < clip.w; ++cx) {
                const int off = cellBufferOffset(pasteX + cx, pasteY + cy, cols());
                if (off >= 0) view[static_cast<std::size_t>(off)] =
                    clip.codes[static_cast<std::size_t>(cy * clip.w + cx)];
            }
    const int texW = cols() * kCellW;
    std::fill(rgba.begin(), rgba.end(), 0xFF000000u);
    if (host) {
        host->renderTextPage(col80 ? view.data() + kPageBytes : view.data(),
                             col80 ? view.data() : nullptr, col80, altChar, rgba.data(), false);
        tex = host->uploadTexture(tex, rgba.data(), texW, kTexH, /*linear=*/false);
    }

    ImGui::BeginChild("txcanvas", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    const float pageW = static_cast<float>(kCols * kCellW);   // the 280-dot footprint
    float scale = static_cast<float>(kZoomLadder[zoomIdx]);

    int pinchSteps = 0;
    ImVec2 pinchAt(0.0f, 0.0f);
    bool pinchFit = false;
    if (hgrpaint::pinchLadder(host, pinchAcc, pinchSteps, pinchAt, pinchFit) && pinchFit) wantFit = true;
    if (wantFit) { wantFit = false; fitToWindow = true; }
    // Fit: the page fills the window and follows it (as in the Paint editor).
    if (fitToWindow) {
        const ImVec2 win = ImGui::GetWindowSize();
        scale = std::max(1.0f, std::min((win.x - 1.0f) / pageW, (win.y - 1.0f) / static_cast<float>(kTexH)));
        for (int i = 0; i < kZoomLadderCount; ++i)
            if (static_cast<float>(kZoomLadder[i]) <= scale) zoomIdx = i;
    }
    fitScale = fitToWindow ? scale : 0.0f;
    {   // The wheel (or a pinch) steps the ladder about the pointer.
        ImGuiIO& io = ImGui::GetIO();
        int step = pinchSteps;
        ImVec2 anchor = pinchAt;
        if (step == 0 && ImGui::IsWindowHovered() && io.MouseWheel != 0.0f) {
            step = io.MouseWheel > 0 ? 1 : -1;
            anchor = io.MousePos;
        }
        if (step != 0) {
            int ni = std::clamp(zoomIdx + step, 0, kZoomLadderCount - 1);
            if (fitToWindow && step < 0 && static_cast<float>(kZoomLadder[zoomIdx]) < scale) ni = zoomIdx;
            if (ni != zoomIdx || fitToWindow) {
                const ImVec2 cur = ImGui::GetCursorScreenPos();
                fitToWindow = false;
                zoomIdx = ni;
                const float ns = static_cast<float>(kZoomLadder[zoomIdx]);
                // The dot under the anchor stays under it (the Paint
                // editor's rule, one function: zoomAnchorScroll).
                ImGui::SetScrollX(hgrpaint::zoomAnchorScroll(ImGui::GetScrollX(), anchor.x - cur.x, scale, ns));
                ImGui::SetScrollY(hgrpaint::zoomAnchorScroll(ImGui::GetScrollY(), anchor.y - cur.y, scale, ns));
                scale = ns;
            }
        }
    }

    const ImVec2 size(pageW * scale, static_cast<float>(kTexH) * scale);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##txcanvasimg", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (host && tex)
        dl->AddImage(host->textureToImTexture(tex), origin, ImVec2(origin.x + size.x, origin.y + size.y));

    const float cw = size.x / static_cast<float>(cols());
    const float ch = static_cast<float>(kCellH) * scale;
    auto cellMin = [&](int x, int y) { return ImVec2(origin.x + x * cw, origin.y + y * ch); };

    if (showGrid && ch >= 12.0f) {
        const ImU32 g = IM_COL32(90, 90, 90, 110);
        for (int x = 0; x <= cols(); ++x)
            dl->AddLine(cellMin(x, 0), cellMin(x, kRows), g);
        for (int y = 0; y <= kRows; ++y)
            dl->AddLine(cellMin(0, y), cellMin(cols(), y), g);
    }

    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const int cx = std::clamp(static_cast<int>((mouse.x - origin.x) / cw), 0, cols() - 1);
    const int cy = std::clamp(static_cast<int>((mouse.y - origin.y) / ch), 0, kRows - 1);
    if (hovered) { hoverX = cx; hoverY = cy; }
    else if (!ImGui::IsWindowHovered()) { hoverX = hoverY = -1; }
    canvasHovered = hovered;

    const bool phase = (static_cast<int>(ImGui::GetTime() * 3.0) & 1) != 0;
    if (hovered && !pasting && tool != Tool::Select) {
        const ImVec2 a = cellMin(cx, cy);
        dl->AddRect(a, ImVec2(a.x + cw, a.y + ch), IM_COL32(120, 180, 255, 160));
    }
    if (hasSel && !pasting) {
        const ImVec2 a = cellMin(std::min(selX0, selX1), std::min(selY0, selY1));
        const ImVec2 b = cellMin(std::max(selX0, selX1) + 1, std::max(selY0, selY1) + 1);
        dl->AddRect(a, b, phase ? IM_COL32(255, 255, 255, 255) : IM_COL32(0, 0, 0, 255));
        dl->AddRect(ImVec2(a.x - 1, a.y - 1), ImVec2(b.x + 1, b.y + 1),
                    phase ? IM_COL32(0, 0, 0, 255) : IM_COL32(255, 255, 255, 255));
    }
    if (pasting)
        dl->AddRect(cellMin(pasteX, pasteY), cellMin(pasteX + clip.w, pasteY + clip.h),
                    IM_COL32(255, 220, 60, 235), 0, 0, 2.0f);
    if (typing()) {
        const ImVec2 a = cellMin(curX, curY);
        if (pastEnd)   // past the last cell: a bar after it, the page is full
            dl->AddLine(ImVec2(a.x + cw, a.y), ImVec2(a.x + cw, a.y + ch),
                        phase ? IM_COL32(255, 90, 60, 255) : IM_COL32(255, 90, 60, 110), 3.0f);
        else
            dl->AddRect(a, ImVec2(a.x + cw, a.y + ch),
                        phase ? IM_COL32(255, 220, 60, 255) : IM_COL32(255, 220, 60, 90), 0, 0, 2.0f);
    }

    // ── The mouse, by tool ────────────────────────────────────────────────
    auto stampLine = [&](int x0, int y0, int x1, int y1, uint8_t code) {
        int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0);
        const int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
        int err = dx + dy;
        for (;;) {
            setCell(x0, y0, code);
            if (x0 == x1 && y0 == y1) break;
            const int e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
    };
    const bool eyedrop = tool == Tool::Eyedropper || ImGui::GetIO().KeyAlt;
    if (pasting) {
        if (hovered) { pasteX = cx; pasteY = cy; }
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { pasteAt(pasteX, pasteY); pasting = false; }
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) pasting = false;
    } else {
        // Right drag: quick erase to spaces, whatever the tool but Select.
        if (!painting && tool != Tool::Select && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            if (editOpen) endEdit();
            typingRun = false;
            erasingRmb = true;
            beginEdit(false);
            setCell(cx, cy, kBlank);
            lastX = cx; lastY = cy;
        } else if (erasingRmb && ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
            if (cx != lastX || cy != lastY) { stampLine(lastX, lastY, cx, cy, kBlank); lastX = cx; lastY = cy; }
        }
        if (erasingRmb && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) { endEdit(); erasingRmb = false; }

        if (!erasingRmb && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (eyedrop) {
                current = cellAt(cx, cy);
                char msg[48];
                std::snprintf(msg, sizeof msg, "Picked $%02X", current);
                status = msg;
                if (tool == Tool::Eyedropper)
                    pickTool(prevTool == Tool::Eyedropper ? Tool::Pencil : prevTool);
            } else if (tool == Tool::Type) {
                placeCursor(cx, cy);
                // From this frame: handleKeys ran before the canvas (and
                // may not have had the focus yet), so without this the first
                // key after the click would reach the Apple II.
                holdKeyboard();
                hgrpaint::layout::keysAreText();
            } else if (tool == Tool::Select) {
                selecting = hasSel = true;
                selX0 = selX1 = cx;
                selY0 = selY1 = cy;
            } else if (tool == Tool::Fill) {
                if (editOpen) endEdit();
                beginEdit(true);
                fillRun(cx, cy, current);
                endEdit();
            } else {   // Pencil / Eraser: a drag is one undo step, written live
                if (editOpen) endEdit();
                painting = true;
                beginEdit(false);
                setCell(cx, cy, tool == Tool::Eraser ? kBlank : current);
                lastX = cx; lastY = cy;
            }
        }
        if (painting && ImGui::IsMouseDown(ImGuiMouseButton_Left) && (cx != lastX || cy != lastY)) {
            stampLine(lastX, lastY, cx, cy, tool == Tool::Eraser ? kBlank : current);
            lastX = cx; lastY = cy;
        }
        if (selecting && ImGui::IsMouseDown(ImGuiMouseButton_Left)) { selX1 = cx; selY1 = cy; }
        // The release — or a release that never came (focus lost mid-drag):
        // either way the drag ends here, its edits committed.
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (painting) { endEdit(); painting = false; }
            selecting = false;
        }
    }
    ImGui::EndChild();
}

// ── The machine's glyphs ────────────────────────────────────────────────────

void TextEditor::refreshGlyphs()
{
    // Twice a second, or at once when ALTCHARSET flips: a character ROM
    // swapped from the toolbar shows up in the grid without a reopen.
    const int frame = ImGui::GetFrameCount();
    const bool stale = !glyphsOk || glyphsAlt != altChar || frame - glyphsFrame >= 30;
    if (!stale && pickerPhase == flashOn) return;
    if (stale) {
        glyphsFrame = frame;
        glyphsAlt = altChar;
        glyphsOk = host && host->characterSetGlyphs(0, altChar, glyphs);
        glyphsMouseText = glyphsOk && altChar && hasMouseText(glyphs.rows);
        // Its national variant (the accented letters a key may type), read
        // off the glyphs the machine draws NOW — not a catalogue name, which
        // a session load or a replaced dump leaves behind. Twice a second,
        // nine 8-byte compares (TextPageModel.h nationalSetFromGlyphs).
        national = glyphsOk ? nationalSetFromGlyphs(glyphs.rows) : NationalSet::None;
    }
    // The grid blinks with the screen: flashing codes in the machine's phase.
    pickerPhase = flashOn;
    // The character grid: 16 x 16 codes of 7 x 8 dots.
    constexpr int W = 16 * kCellW, H = 16 * kCellH;
    pickerRgba.assign(static_cast<std::size_t>(W) * H, 0xFF141414u);
    if (glyphsOk)
        for (int code = 0; code < 256; ++code) {
            const auto rows = shownGlyph(glyphs.rows, static_cast<uint8_t>(code), altChar,
                                         glyphs.altSet, flashOn);
            for (int r = 0; r < kCellH; ++r)
                for (int c = 0; c < kCellW; ++c)
                    if ((rows[static_cast<std::size_t>(r)] >> c) & 1)
                        pickerRgba[static_cast<std::size_t>(((code / 16) * kCellH + r) * W +
                                                            (code % 16) * kCellW + c)] = 0xFFE8E8E8u;
        }
    if (host) pickerTex = host->uploadTexture(pickerTex, pickerRgba.data(), W, H, false);
}

// ── The window ──────────────────────────────────────────────────────────────

ScreenText TextEditor::screenText() const
{
    ScreenText s;
    if (!liveKnown) return s;
    const hgrpaint::VideoPage on = hgrpaint::scannedVideoPage(
        live.text, live.hires, live.page2, live.col80, live.an3Off, live.store80, live.iie);
    s.text = on.mode == 4;
    s.mixed = !s.text && live.mixed;
    s.page2 = on.page2;
    s.col80 = live.iie && live.col80;
    s.cardPicture = live.cardPicture;
    return s;
}

void TextEditor::render(const std::vector<uint8_t>& memory, const std::vector<uint8_t>* aux)
{
    // A window closed or hidden (not drawn last frame: a tab behind another,
    // collapsed, kiosk) ended the typing, and the hold, which lives with the
    // visible window (POM2 lets it go on the frame itself; this catches a
    // host that does not).
    const int frame = ImGui::GetFrameCount();
    const bool opening = frame - lastFrame > 1;
    if (opening) {
        cursorOn = false;
        typingRun = false;
        noteWindowHidden();     // POM2 says so on the frame itself (MainWindow_TextEditor.cpp)
    }
    lastFrame = frame;
    // The machine restarted (a reset, a profile switch, a session or
    // snapshot load, a rewind, Step Back): the history's bytes and the page
    // watch describe the machine that was — Undo would poke them into the
    // new one, over a program at $0801 say (r5 textedit 2).
    if (host) {
        const uint64_t r = host->machineRestarts();
        if (seenRestarts != ~uint64_t(0) && r != seenRestarts) {
            if (editOpen) endEdit();
            painting = erasingRmb = false;
            if (!undo.empty() || !redo.empty())
                status = "Undo history cleared: the machine was reset or jumped in time";
            undo.clear();
            redo.clear();
            refusedReplay_ = 0;
            cursorOn = typingRun = false;
            if (hold.armed) {   // the host writes nothing for it: the restart's display stands
                hgrpaint::releasePageHold(host, hold, this);
                status = "Keep on screen released: the machine was reset or jumped in time";
            }
        }
        seenRestarts = r;
    }
    liveKnown = host && host->liveVideo(live);
    if (liveKnown) { liveIie = live.iie; altChar = live.iie && live.altChar; }
    flashOn = host && host->textFlashPhase();
    const bool has80 = host && host->supportsDhgr();
    // The window opens on the page the Apple II shows — page and width —
    // unless a page button was pressed since POM2 started: typing into
    // $0400 in 40 columns while the screen showed page 2, or 80 columns,
    // changed nothing visible (or every other character). Only on a TRUE
    // open (noteWindowOpen: the open flag false -> true), never when a tab
    // comes back to the front, and never over an undo history (a switch
    // clears it). The page opened on is a transient (`openedOn`), not the
    // saved preference (page2Wanted / col80Wanted).
    if (justOpened && liveKnown) {
        justOpened = false;
        if (!pickedByHand && undo.empty() && redo.empty()) {
            bool p2 = page2Wanted, c80 = col80Wanted;
            pageToOpenOn(screenText(), has80, p2, c80);
            openedOn = p2 != page2Wanted || c80 != col80Wanted;
            openedCol80 = c80;
            if (p2 != page2 || (c80 && has80) != col80) {
                switchPage(p2, c80 && has80);
                status = std::string("Opened on the page on screen: page ") + (p2 ? "2" : "1") +
                         (col80 ? " in 80 columns" : " in 40 columns");
            }
        }
    }
    // 80 columns as preferred (or as opened on), when this machine has the
    // aux bank for them.
    {
        const bool c80 = (openedOn ? openedCol80 : col80Wanted) && has80;
        if (c80 != col80) switchPage(page2, c80);
    }

    // The page from live RAM, every frame: what a running program writes
    // shows, and an edit starts from the bytes as they are.
    const std::size_t b = base();
    if (memory.size() >= b + kPageBytes)
        std::copy(memory.begin() + static_cast<std::ptrdiff_t>(b),
                  memory.begin() + static_cast<std::ptrdiff_t>(b + kPageBytes),
                  shadow.begin() + (col80 ? kPageBytes : 0));
    if (col80) {
        if (aux && aux->size() >= b + kPageBytes)
            std::copy(aux->begin() + static_cast<std::ptrdiff_t>(b),
                      aux->begin() + static_cast<std::ptrdiff_t>(b + kPageBytes), shadow.begin());
        else
            std::fill(shadow.begin(), shadow.begin() + kPageBytes, kBlank);
    }

    refreshGlyphs();
    handleKeys();
    renderTopBar();
    ImGui::Separator();

    const ImGuiStyle& st = ImGui::GetStyle();
    const float bottomH = bottomStripH > 0.0f
        ? bottomStripH
        : ImGui::GetFrameHeightWithSpacing() + ImGui::GetTextLineHeightWithSpacing() + st.ItemSpacing.y * 2.0f;
    ImGui::BeginChild("txbody", ImVec2(0.0f, -bottomH), ImGuiChildFlags_None);
    {
        ImGui::BeginChild("txtools", ImVec2(toolPanelWidth(), 0.0f), ImGuiChildFlags_Borders);
        renderToolPanel();
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("txcanvasside", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
        renderCanvas();
        ImGui::EndChild();
    }
    ImGui::EndChild();
    const float bodyBottom = ImGui::GetItemRectMax().y;
    ImGui::Separator();
    renderBottom();
    bottomStripH = std::ceil(ImGui::GetCursorScreenPos().y - st.ItemSpacing.y - bodyBottom);

    renderFileBrowser();
    renderImport();
}

} // namespace textpaint
