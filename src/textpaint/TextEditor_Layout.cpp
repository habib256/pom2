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

// TextEditor_Layout.cpp — the Text editor's window and its files:
//
//   ┌─ TEXT TEXT2 · 40 80 · Load Save Import · undo redo clear · zoom · grid ┐
//   ├───────┬───────────────────────────────────────────────────────────────┤
//   │ tools │                 the text page                                 │
//   │ tool's│                                                               │
//   │options│                                                               │
//   │ chars │                                                               │
//   ├───────┴───────────────────────────────────────────────────────────────┤
//   │ Normal Inverse Flash|MouseText · current character · status line      │
//   └───────────────────────────────────────────────────────────────────────┘
//
// Every row wraps with the window (hgrpaint/PaintLayout.h, the Paint
// editor's rules) and every size is in font units.

#include "TextEditor.h"

#include "AtomicFileReplace.h"
#include "hgrpaint/PaintLayout.h"
#include "TextPageFiles.h"

#include "imgui.h"
#include "IconsFontAwesome6.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

using hgrpaint::layout::Flow;
using hgrpaint::layout::buttonWidth;

namespace textpaint {

namespace {

const ImU32 kSelTint   = IM_COL32(58, 96, 150, 255);
const ImU32 kSelBorder = IM_COL32(255, 220, 60, 255);

bool flowButton(Flow& row, const char* label, const char* tip, bool selected = false)
{
    row.next(buttonWidth(label));
    if (selected) ImGui::PushStyleColor(ImGuiCol_Button, kSelTint);
    const bool clicked = ImGui::Button(label);
    if (selected) ImGui::PopStyleColor();
    if (tip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tip);
    return clicked;
}

float groupWidth(std::initializer_list<float> widths)
{
    float w = 0.0f;
    for (float x : widths) w += x;
    return w + ImGui::GetStyle().ItemSpacing.x * static_cast<float>(widths.size() - 1);
}

const char* const kToolIcons[] = {
    ICON_FA_I_CURSOR, ICON_FA_PENCIL, ICON_FA_ERASER, ICON_FA_FILL_DRIP,
    ICON_FA_EYE_DROPPER, ICON_FA_VECTOR_SQUARE };
const char* const kToolTips[] = {
    "Text (T): click a cell, then type; a full row goes on to the next.\n"
    "While it is selected every key types (no shortcuts); a key with no\n"
    "cursor starts typing under the mouse. Esc ends the typing, a second\n"
    "Esc leaves the Text tool.", "Pencil (P): stamp the current character",
    "Eraser (E): blank to spaces", "Fill (F): the run of equal characters",
    "Eyedropper (I): pick the character under the mouse", "Select (S): copy / cut / paste cells" };
const char* const kToolNames[] = { "Text", "Pencil", "Eraser", "Fill", "Eyedropper", "Select" };

const char* const kHelp =
    "Text tool\n"
    "  Click a cell, then type: the keys fill the page's memory cell after\n"
    "  cell; at the end of a row the cursor goes on to the start of the\n"
    "  next one. Once the last cell is written the page is full: further\n"
    "  keys write nothing (the page does not scroll).\n"
    "  While the Text tool is selected every key types, none is a tool\n"
    "  shortcut: a key with no cursor on places one (under the mouse, else\n"
    "  where it last was) and types there.\n"
    "  Arrows move, Return = next row at the column clicked,\n"
    "  Backspace = step back and blank, Delete = blank.\n"
    "  Esc ends the typing; a second Esc leaves the Text tool.\n"
    "  A click in the character grid types that code at the cursor\n"
    "  (inverse, flashing, MouseText). On a French, German or UK character\n"
    "  set the accented letters it draws can be typed.\n"
    "  While this window has the focus its keys are its own (none reaches\n"
    "  the Apple II, the Alt keys included); click the Apple II screen to\n"
    "  type to it.\n"
    "\n"
    "The page\n"
    "  The window opens on the page the Apple II shows; a line in the top\n"
    "  bar says when the page edited is not the one on screen.\n"
    "\n"
    "Mouse\n"
    "  Left       the current tool        Right drag  blank to spaces\n"
    "  Alt+Left   eyedropper              Wheel/pinch zoom\n"
    "\n"
    "Keys (another tool than Text)\n"
    "  T P E F I S   text pencil eraser fill eyedropper select\n"
    "  G grid   +/- zoom   Del blank the selection\n"
    "  Ctrl+Z / Ctrl+Y undo/redo   Ctrl+C/X/V copy/cut/paste\n"
    "\n"
    "Every write goes to the Apple II's memory at once; screen holes\n"
    "($x78-$x7F) are never touched.";

// The file names (TextPageFiles.h: the tag, the ".AUX" half, which pair a
// save writes and which pair a load reads), joined here to a folder.
using files::pageTag;
using files::untagged;
using files::endsWithAux;
using files::PagePair;
// The two halves a SAVE writes, from the name picked: re-tagged with the
// page's address. An 80-column page is TWO 1 KB BIN files (NAME#06AAAA main,
// NAME.AUX#06AAAA aux): one 2 KB file under a BIN tag would have BLOADed
// over $0800-$0BFF (bug hunt r5 textedit 5).
PagePair pairOf(const std::string& path, uint16_t base)
{
    const std::filesystem::path p(pom2::fsPath(path));
    const PagePair n = files::savePair(pom2::utf8(p.filename()), base);
    return { pom2::utf8(p.parent_path() / pom2::fsPath(n.main)),
             pom2::utf8(p.parent_path() / pom2::fsPath(n.aux)) };
}
// The two halves a LOAD reads: the one picked and the one beside it, under
// the picked file's own tag — not the current page's, which loaded another
// pair of the same stem, or none (bug hunt round 6).
PagePair loadPairOf(const std::string& path)
{
    const std::filesystem::path p(pom2::fsPath(path));
    const auto name = pom2::utf8(p.filename());
    PagePair n = files::loadPair(name);
    if (!endsWithAux(untagged(name))) {
        n.aux = files::findAuxSibling(n.aux, [&](const std::string& candidate) {
            std::error_code ec;
            return std::filesystem::exists(std::filesystem::symlink_status(p.parent_path() / pom2::fsPath(candidate), ec));
        });
    }
    return { pom2::utf8(p.parent_path() / pom2::fsPath(n.main)),
             pom2::utf8(p.parent_path() / pom2::fsPath(n.aux)) };
}

struct StagedPagePair {
    std::filesystem::path main, aux, previousMain;

    ~StagedPagePair()
    {
        std::error_code ignored;
        std::filesystem::remove(main, ignored);
        std::filesystem::remove(aux, ignored);
        if (!previousMain.empty()) std::filesystem::remove(previousMain, ignored);
    }
};

bool writePagePair(hgrpaint::IHgrPaintHost& host, const PagePair& pair,
                   const std::vector<uint8_t>& page, std::string& err)
{
    namespace fs = std::filesystem;
    const auto main = pom2::resolveReplaceTarget(pom2::fsPath(pair.main));
    const auto aux = pom2::resolveReplaceTarget(pom2::fsPath(pair.aux));
    if (main == aux) {
        err = "the main and aux halves have the same destination";
        return false;
    }
    std::error_code ec;
    const auto check = [&](const fs::path& target, bool& exists) {
        exists = fs::exists(target, ec);
        if (!ec && (!exists || fs::is_regular_file(target, ec))) return true;
        err = "cannot replace " + pom2::utf8(target) +
              (ec ? ": " + ec.message() : ": not a regular file");
        return false;
    };
    bool hadMain = false, hadAux = false;
    if (!check(main, hadMain) || !check(aux, hadAux)) return false;

    StagedPagePair stage{pom2::tempSiblingPath(main), pom2::tempSiblingPath(aux), {}};
    if (!host.saveBytes(pom2::utf8(stage.main), page.data() + kPageBytes, kPageBytes, err) ||
        !host.saveBytes(pom2::utf8(stage.aux), page.data(), kPageBytes, err))
        return false;

    if (hadMain) {
        stage.previousMain = pom2::tempSiblingPath(main);
        if (!fs::copy_file(main, stage.previousMain, ec)) {
            err = "cannot back up " + pom2::utf8(main) + ": " + ec.message();
            return false;
        }
    }
    const auto publish = [&](const fs::path& from, const fs::path& to, bool exists) {
        if (exists ? pom2::replaceMediaFileAtomic(from, to, ec)
                   : pom2::publishNewFileAtomic(from, to, ec)) return true;
        err = "cannot replace " + pom2::utf8(to) + ": " + ec.message();
        return false;
    };
    if (!publish(stage.main, main, hadMain)) return false;
    if (publish(stage.aux, aux, hadAux)) return true;

    if (hadMain) {
        if (!pom2::replaceFileAtomic(stage.previousMain, main, ec)) {
            err += "; previous main half kept at " + pom2::utf8(stage.previousMain);
            stage.previousMain.clear();
        }
    } else {
        fs::remove(main, ec);
        if (ec) err += "; could not remove " + pom2::utf8(main) + ": " + ec.message();
        else pom2::syncParentDirectory(main);
    }
    return false;
}

bool readExactly(const std::string& path, std::size_t want, std::vector<uint8_t>& out)
{
    std::ifstream in(pom2::fsPath(path), std::ios::binary);
    if (!in) return false;
    out.assign(want + 1, 0);
    in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
    out.resize(static_cast<std::size_t>(in.gcount()));
    return out.size() == want;
}

// Why a file is not a 1 KB page, by its real size: readExactly stops one
// byte past the page, so its count said "1025 bytes" of any longer file.
std::string notAPage(const std::string& path)
{
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(pom2::fsPath(path), ec);
    if (ec) return " cannot be read";
    return " is " + std::to_string(size) + " bytes, not a 1 KB text page";
}

} // namespace

// ── Top bar ─────────────────────────────────────────────────────────────────

void TextEditor::renderTopBar()
{
    Flow row;
    const bool dbl = host && host->supportsDhgr();
    {   // The page and the width, one group.
        const char* pages[2] = { "TEXT", "TEXT2" };
        const char* tips[2] = { "Edit text page 1 ($0400) (clears undo). The Apple II screen\n"
                                "stays the program's: Keep on screen shows this page",
                                "Edit text page 2 ($0800) (clears undo). The Apple II screen\n"
                                "stays the program's: Keep on screen shows this page" };
        row.keep(groupWidth({buttonWidth("TEXT"), buttonWidth("TEXT2"), buttonWidth("40 col"),
                             buttonWidth("80 col"), hgrpaint::layout::checkboxWidth("Keep on screen")}));
        // A pick edits that page and width; the screen stays the program's
        // (pickPage).
        for (int i = 0; i < 2; ++i)
            if (flowButton(row, pages[i], tips[i], page2 == (i == 1))) pickPage(i == 1, col80);
        if (flowButton(row, "40 col", "Edit in 40 columns: the 1 KB main page", !col80))
            pickPage(page2, false);
        ImGui::BeginDisabled(!dbl);
        if (flowButton(row, "80 col", dbl ? "Edit in 80 columns: aux + main, the aux byte on the left"
                                          : "80 columns need an aux bank (a //e or //c)", col80))
            pickPage(page2, true);
        ImGui::EndDisabled();
        bool keep = hold.armed;
        row.next(hgrpaint::layout::checkboxWidth("Keep on screen"));
        if (ImGui::Checkbox("Keep on screen", &keep)) {
            pickedByHand = true;
            if (openedOn) {             // the page opened on becomes the pick
                page2Wanted = page2;
                col80Wanted = openedCol80;
                openedOn = false;
            }
            setKeepOnScreen(keep);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", hgrpaint::kKeepOnScreenTip);
    }
    {   // Files.
        const char* kLoad = ICON_FA_FOLDER_OPEN " Load";
        const char* kSave = ICON_FA_FLOPPY_DISK " Save";
        const char* kImport = ICON_FA_IMAGE " Import";
        row.keep(groupWidth({buttonWidth(kLoad), buttonWidth(kSave), buttonWidth(kImport)}));
        if (flowButton(row, kLoad, col80 ? "Load an 80-column page: pick NAME#06AAAA or NAME.AUX#06AAAA,\n"
                                           "the other half is read beside it (1 KB each)"
                                         : "Load a 1 KB text page"))
            openFile(FileKind::LoadPage);
        if (flowButton(row, kSave, col80
                ? "Save the page as two 1 KB BIN files, each BLOAD-able at the page:\n"
                  "NAME#06AAAA = main (the odd columns), NAME.AUX#06AAAA = aux (the even\n"
                  "columns; on page 1, BLOAD it with 80STORE and PAGE2 on so it lands in aux\n"
                  "memory: 80STORE does not switch page 2, $0800-$0BFF)"
                : "Save the page as NAME#06AAAA (BLOAD-able at its address)"))
            openFile(FileKind::SavePage);
        if (flowButton(row, kImport, "Convert a picture to characters of a chosen character set"))
            openFile(FileKind::ImportPicture);
    }
    const float ib = buttonWidth(ICON_FA_TRASH_CAN);
    row.keep(groupWidth({ib, ib, ib}));
    if (flowButton(row, ICON_FA_ROTATE_LEFT, "Undo (Ctrl+Z)")) doUndo();
    if (flowButton(row, ICON_FA_ROTATE_RIGHT, "Redo (Ctrl+Y, Ctrl+Shift+Z)")) doRedo();
    if (flowButton(row, ICON_FA_TRASH_CAN, "Clear the page to spaces (Undo brings it back)")) clearPage();

    char rung[8];
    if (fitToWindow) std::snprintf(rung, sizeof rung, "Fit");
    else std::snprintf(rung, sizeof rung, "%dx", kZoomLadder[zoomIdx]);
    const float rungW = ImGui::CalcTextSize("16x").x;
    row.keep(groupWidth({ib, rungW, ib, ib}));
    // With the Text tool selected - + and G are typed into the page: the
    // tooltips name those keys only when another tool is selected.
    const bool keysType = tool == Tool::Type;
    if (flowButton(row, ICON_FA_MAGNIFYING_GLASS_MINUS,
                   keysType ? "Zoom out (wheel, pinch; - with another tool than Text)"
                            : "Zoom out (-, wheel, pinch)")) zoomStep(-1);
    row.next(rungW);
    ImGui::AlignTextToFramePadding();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (rungW - ImGui::CalcTextSize(rung).x) * 0.5f);
    ImGui::TextUnformatted(rung);
    if (flowButton(row, ICON_FA_MAGNIFYING_GLASS_PLUS,
                   keysType ? "Zoom in (wheel, pinch; + with another tool than Text)"
                            : "Zoom in (+, wheel, pinch)")) zoomStep(+1);
    if (flowButton(row, ICON_FA_EXPAND, "Fit the page to the window (it then follows the window)"))
        wantFit = true;

    const float helpW = ImGui::CalcTextSize("(?)").x;
    row.keep(groupWidth({hgrpaint::layout::checkboxWidth("Grid"), helpW}));
    row.next(hgrpaint::layout::checkboxWidth("Grid"));
    ImGui::Checkbox("Grid", &showGrid);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", keysType ? "Cell grid over the page (G with another tool than Text)"
                                         : "Cell grid over the page (G)");
    row.next(helpW);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kHelp);

    renderHoldStatus(row);

    if (!status.empty()) {
        if (row.room() < ImGui::GetFontSize() * 14.0f) row.breakLine();
        const float w = std::min(row.room(), ImGui::CalcTextSize(status.c_str()).x);
        row.next(w);
        ImGui::AlignTextToFramePadding();
        hgrpaint::layout::textFitted(status, w);
    }
}

// A page or width button: edit that page, and open on it from now on. It
// writes no soft switch — the screen, and the switches the program reads
// back, stay the program's; the top bar says when the page edited is not the
// one shown. Until 2026-12-22 every pick wrote TEXT, MIXED, PAGE2 (80STORE off
// for page 2) and 80COL on the live machine, and a program that sets its
// mode once kept the editor's (Grouik, 2026-12-22). Keep on screen is the
// one way to show it; armed, its next step shows the new pick.
void TextEditor::pickPage(bool p2, bool c80)
{
    pickedByHand = true;        // the window opens on this pick from now on
    col80Wanted = c80;          // the preferences (saved), no longer
    page2Wanted = p2;           // a page opened on
    openedOn = false;
    switchPage(p2, c80);
}

// Keep on screen: the hold puts the page on screen, redoes that when the
// program takes it off, and a steady line says it is on — in this same
// frame (renderHoldStatus ends the top bar). Letting go puts back the
// display the program last set (releasePageHold).
void TextEditor::setKeepOnScreen(bool on)
{
    if (!on) { hgrpaint::releasePageHold(host, hold, this); return; }
    hgrpaint::armPageHold(host, hold, this);               // ONE hold per host
}

void TextEditor::noteWindowHidden()
{
    if (!hold.armed) return;
    hgrpaint::releasePageHold(host, hold, this);
    status = "Keep on screen released: the window was hidden or closed";
}

// And, not held, a line whenever the page edited is not the one on the
// Apple II's screen (another page, the other width, graphics): typing there
// changes nothing visible, which read as a broken editor. From the live
// switches every frame — not only after a pick from this window — but shown
// only once the page has been off the screen for kOffScreenNoteFrames UI
// frames (half a second at a 60 Hz UI, longer at a lower rate): a program
// that flips pages every frame shows it half the time, and a note that
// blinked with every flip was removed on 2026-12-03.
void TextEditor::renderHoldStatus(Flow& row)
{
    if (!liveKnown) { offScreenFrames = 0; return; }
    const hgrpaint::ShownPageLoss why = hgrpaint::shownPageLoss(
        4, page2, col80, live.text, live.hires, live.page2, live.col80, live.an3Off, live.store80, live.iie);
    std::string released;
    const std::string held = hgrpaint::stepPageHold(host, hold, this, why, 4, page2, col80, released);
    if (!released.empty()) status = released;
    if (!held.empty()) { hgrpaint::layout::holdNote(row, held, hgrpaint::kKeepOnScreenTip); return; }
    const ScreenText s = screenText();
    const PageOnScreen where = pageOnScreen(s, page2, col80);
    offScreenFrames = where == PageOnScreen::Same ? 0 : std::min(offScreenFrames + 1, 1000);
    const std::string note = pageOnScreenNote(where, s);
    if (!note.empty() && offScreenFrames >= kOffScreenNoteFrames)
        hgrpaint::layout::holdNote(row, note,
            "What is typed goes to this page's memory, which the screen does not show now.\n"
            "Pick the page on screen with the page and width buttons, or show this one\n"
            "with Keep on screen (the program's display comes back when it is unticked).");
}

// ── The side panel: tools, the tool's options, the character grid ───────────

float TextEditor::toolPanelWidth() const
{
    const ImGuiStyle& st = ImGui::GetStyle();
    const float btn = std::round(ImGui::GetFrameHeight() * 1.45f);
    const float inner = std::max(3.0f * btn + 2.0f * st.ItemSpacing.x,
                                 groupWidth({buttonWidth("Copy"), buttonWidth("Cut"), buttonWidth("Paste")}));
    return inner + 2.0f * st.WindowPadding.x + st.ScrollbarSize;
}

void TextEditor::renderToolPanel()
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float btn = std::round(ImGui::GetFrameHeight() * 1.45f);
    {
        Flow tools;
        for (int i = 0; i < kToolCount; ++i) {
            tools.next(btn);
            const bool sel = static_cast<int>(tool) == i;
            ImGui::PushID(i);
            if (sel) ImGui::PushStyleColor(ImGuiCol_Button, kSelTint);
            if (ImGui::Button(kToolIcons[i], ImVec2(btn, btn))) pickTool(static_cast<Tool>(i));
            if (sel) ImGui::PopStyleColor();
            if (sel) dl->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), kSelBorder, 0, 0, 2.0f);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kToolTips[i]);
            ImGui::PopID();
        }
    }
    ImGui::Separator();

    switch (tool) {
    case Tool::Type:
        ImGui::TextWrapped("%s", typing()
            ? "Typing: the keys go to the page, a full row goes on to the next. Esc ends; click the Apple II screen to type to it."
            : "Click a cell, or just type: the text fills the page and wraps at the end of a row. Esc leaves the Text tool; to type to the Apple II, click its screen.");
        break;
    case Tool::Pencil:
        ImGui::TextWrapped("Stamps the current character (pick it below).");
        break;
    case Tool::Eraser:
        ImGui::TextWrapped("Blanks cells to spaces ($A0).");
        break;
    case Tool::Fill:
        ImGui::TextWrapped("Fills the run of equal characters with the current one.");
        break;
    case Tool::Eyedropper:
        ImGui::TextWrapped("Click a cell: its code becomes the current character.");
        break;
    case Tool::Select: {
        Flow sel;
        if (flowButton(sel, "Copy", "Copy the selection (Ctrl+C)")) copySelection(false);
        if (flowButton(sel, "Cut", "Cut the selection to spaces (Ctrl+X)")) copySelection(true);
        ImGui::BeginDisabled(clip.w <= 0);
        if (flowButton(sel, "Paste", "Paste the cells, then place them (Ctrl+V)")) {
            pasting = true;
            pasteX = hasSel ? std::min(selX0, selX1) : 0;
            pasteY = hasSel ? std::min(selY0, selY1) : 0;
        }
        ImGui::EndDisabled();
        ImGui::BeginDisabled(!hasSel);
        if (flowButton(sel, "Fill", "Fill the selection with the current character")) fillSelection(current);
        if (flowButton(sel, "Blank", "Blank the selection to spaces (Del)")) fillSelection(kBlank);
        ImGui::EndDisabled();
        break;
    }
    }

    ImGui::Separator();
    renderPicker();
}

void TextEditor::renderPicker()
{
    ImGui::TextDisabled("Characters");
    if (!glyphsOk || !pickerTex) {
        ImGui::TextWrapped("(this host does not draw its character set)");
        return;
    }
    const float w = std::max(ImGui::GetContentRegionAvail().x, 32.0f);
    const float h = w * static_cast<float>(16 * kCellH) / static_cast<float>(16 * kCellW);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##txpicker", ImVec2(w, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddImage(host->textureToImTexture(pickerTex), p0, ImVec2(p0.x + w, p0.y + h));
    const float cw = w / 16.0f, ch = h / 16.0f;
    auto box = [&](int code, ImU32 col, float th) {
        const ImVec2 a(p0.x + (code % 16) * cw, p0.y + (code / 16) * ch);
        dl->AddRect(a, ImVec2(a.x + cw, a.y + ch), col, 0, 0, th);
    };
    box(current, kSelBorder, 2.0f);
    if (ImGui::IsItemHovered()) {
        const ImVec2 m = ImGui::GetIO().MousePos;
        const int code = std::clamp(static_cast<int>((m.y - p0.y) / ch), 0, 15) * 16 +
                         std::clamp(static_cast<int>((m.x - p0.x) / cw), 0, 15);
        box(code, IM_COL32(120, 180, 255, 255), 1.0f);
        const ScreenChar s = decodeScreenCode(static_cast<uint8_t>(code), altChar, lowercase(), mouseTextGlyphs());
        ImGui::SetTooltip("$%02X  '%s'  %s%s", code,
                          shownChar(s).c_str(),
                          attrName(s.attr), typing() ? "\nClick: type it at the cursor" : "");
        if (ImGui::IsItemClicked()) {
            current = static_cast<uint8_t>(code);
            // Typing: the code goes in at the cursor, the Text tool stays —
            // the way to enter what no key types (inverse, flashing,
            // MouseText). Otherwise it becomes the Pencil's character.
            if (typing()) typeCode(static_cast<uint8_t>(code));
            else if (tool == Tool::Type || tool == Tool::Select || tool == Tool::Eyedropper)
                pickTool(Tool::Pencil);
        }
    }
    ImGui::TextDisabled("%s", altChar ? "ALTCHARSET on" : "Primary set");
}

// ── Bottom: the attribute, the current character, the status line ──────────

// The character a decoded code shows, as UTF-8: a national set's letter where
// it redrew the position (MouseText is glyphs by index, never a letter).
std::string TextEditor::shownChar(const ScreenChar& s) const
{
    const unsigned c = static_cast<unsigned char>(s.ascii);
    return utf8Char(s.attr == Attr::MouseText ? c : nationalGlyphAt(c, national));
}

void TextEditor::renderBottom()
{
    Flow row;
    {   // The attribute typed characters take.
        const char* third = altChar ? "MouseText" : "Flash";
        row.keep(groupWidth({buttonWidth("Normal"), buttonWidth("Inverse"), buttonWidth("MouseText")}));
        if (flowButton(row, "Normal", "Lit on dark: $80-$FF", attr == 0)) attr = 0;
        if (flowButton(row, "Inverse", altChar
                ? "Dark on lit: $00-$3F, lower case $60-$7F (ALTCHARSET)"
                : "Dark on lit: $00-$3F (upper case and punctuation)", attr == 1)) attr = 1;
        if (flowButton(row, third, altChar
                ? "ALTCHARSET is on: $40-$5F are MouseText (enhanced //e, //c; a 1983 //e\n"
                  "shows inverse capitals there), and nothing flashes. Type @ A-Z [ \\ ] ^ _."
                : liveIie ? "Flashing: $40-$7F (upper case and punctuation). With ALTCHARSET on\n"
                            "these codes are MouseText instead, and this button follows."
                          : "Flashing: $40-$7F (upper case and punctuation)", attr == 2)) attr = 2;
        // The machine's ALTCHARSET, shown and switchable: it decides whether
        // the third attribute is Flash or MouseText.
        bool alt = altChar;
        row.next(hgrpaint::layout::checkboxWidth("ALTCHARSET"));
        ImGui::BeginDisabled(!liveIie);
        if (ImGui::Checkbox("ALTCHARSET", &alt) && host && host->setAltCharSet(alt)) altChar = alt;
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", liveIie
                ? "The machine's ALTCHARSET switch ($C00F on / $C00E off), as it is now.\n"
                  "On: $40-$5F are MouseText and $60-$7F inverse lower case, nothing\n"
                  "flashes. A switch of the machine, not an edit: Undo leaves it alone."
                : "A ][ / ][+ has one character set: no ALTCHARSET.");
    }
    {   // The current character: its glyph and its code.
        const float sw = ImGui::GetFrameHeight();
        const float hexW = ImGui::CalcTextSize("$FF").x + ImGui::GetStyle().FramePadding.x * 2.0f;
        row.keep(groupWidth({sw * 0.875f, hexW}));
        row.next(sw * 0.875f);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(sw * 0.875f, sw));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p, ImVec2(p.x + sw * 0.875f, p.y + sw), IM_COL32(20, 20, 20, 255));
        if (glyphsOk && pickerTex) {
            const float u = static_cast<float>(current % 16) / 16.0f, v = static_cast<float>(current / 16) / 16.0f;
            dl->AddImage(host->textureToImTexture(pickerTex), p, ImVec2(p.x + sw * 0.875f, p.y + sw),
                         ImVec2(u, v), ImVec2(u + 1.0f / 16.0f, v + 1.0f / 16.0f));
        }
        dl->AddRect(p, ImVec2(p.x + sw * 0.875f, p.y + sw), IM_COL32(160, 160, 160, 255));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The current character (Pencil, Fill)");
        row.next(hexW);
        ImGui::SetNextItemWidth(hexW);
        ImGui::InputScalar("##txcode", ImGuiDataType_U8, &current, nullptr, nullptr, "%02X",
                           ImGuiInputTextFlags_CharsHexadecimal);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Its screen code, in hex");
    }

    char where[96];
    if (hoverX >= 0 && hoverY >= 0) {
        bool aux = false;
        const uint16_t a = cellAddress(hoverX, hoverY, &aux);
        const uint8_t code = cellAt(hoverX, hoverY);
        const ScreenChar s = decodeScreenCode(code, altChar, lowercase(), mouseTextGlyphs());
        std::snprintf(where, sizeof where, "x=%2d y=%2d  byte=$%04X%s  $%02X '%s' %s", hoverX, hoverY, a,
                      col80 ? (aux ? " aux" : " main") : "", code, shownChar(s).c_str(), attrName(s.attr));
    } else {
        std::snprintf(where, sizeof where, "x=-- y=--  byte=$----");
    }
    char page[48], zoom[24], hist[32], typed[96];
    std::snprintf(page, sizeof page, "Page %d ($%04X) %d col", page2 ? 2 : 1, base(), cols());
    if (fitToWindow) std::snprintf(zoom, sizeof zoom, "Zoom fit %.1fx", fitScale);
    else std::snprintf(zoom, sizeof zoom, "Zoom %dx", kZoomLadder[zoomIdx]);
    std::snprintf(hist, sizeof hist, "Undo:%zu Redo:%zu", undo.size(), redo.size());
    // Where the keys go, said plainly (the editors' rule, DEV.md).
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (typing())
        std::snprintf(typed, sizeof typed, "Typing %s \xE2\x80\x94 Esc ends; click the Apple II screen to type to it",
                      attrName(typedAttr()));
    else if (focused && tool == Tool::Type)
        std::snprintf(typed, sizeof typed, "Keys: a key starts typing here \xE2\x80\x94 Esc leaves the Text tool");
    else if (focused)
        std::snprintf(typed, sizeof typed, "Keys: this editor (click the Apple II screen to type to it)");
    else
        std::snprintf(typed, sizeof typed, "Keys: the Apple II");

    const float barW = ImGui::CalcTextSize("|").x + ImGui::GetStyle().ItemSpacing.x;
    bool first = true;
    auto seg = [&](const char* s) {
        const float w = ImGui::CalcTextSize(s).x;
        if (first) { first = false; row.keep(w); row.next(w); }
        else if (row.next(w + barW)) { ImGui::TextDisabled("|"); ImGui::SameLine(); }
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(s);
    };
    seg(where);
    seg(kToolNames[static_cast<int>(tool)]);
    seg(typed);
    seg(page);
    seg(zoom);
    seg(hist);
}

// ── Files ───────────────────────────────────────────────────────────────────

// The file a Save writes: the name typed, re-tagged with THIS page's address
// (a name kept from page 1 must not carry #060400 to page 2); in 80 columns
// the main half's file (its .AUX sibling goes beside it).
std::string TextEditor::saveTarget(const std::string& picked) const
{
    namespace fs = std::filesystem;
    if (col80) return pairOf(picked, base()).main;
    const fs::path p(pom2::fsPath(picked));
    return pom2::utf8(p.parent_path() / pom2::fsPath(untagged(pom2::utf8(p.filename())) + pageTag(base())));
}

void TextEditor::openFile(FileKind kind)
{
    cursorOn = typingRun = false;   // a picker or a dialog takes the keys: typing ends
    browserKind = kind;
    if (browserDir.empty()) {
        if (host) browserDir = host->browseDir();
        if (browserDir.empty()) {
            std::error_code ec;
            browserDir = pom2::utf8(std::filesystem::current_path(ec));
            if (ec || browserDir.empty()) browserDir = ".";
        }
    }
    const bool save = kind == FileKind::SavePage;
    std::string defName;
    if (save) {
        defName = pom2::utf8(pom2::fsPath(saveTarget(filePath)).filename());
        if (defName == pageTag(base())) defName.insert(0, "TEXT");
        std::snprintf(browserName, sizeof browserName, "%s", defName.c_str());
    }
    if (host) {
        const char* title = kind == FileKind::ImportPicture ? "Import picture"
                          : save ? "Save text page" : "Load text page";
        const char* desc = kind == FileKind::ImportPicture ? "Images (PNG, JPG, BMP)"
                                                           : "Raw text page (NAME#06xxxx)";
        // No filter for a page: tagged names carry no extension.
        const char* ext = kind == FileKind::ImportPicture ? "png,jpg,jpeg,bmp,gif,tga" : "";
        std::string picked;
        if (host->pickFilePath(save, title, desc, ext, browserDir, defName, picked)) {
            const std::string dir = pom2::utf8(pom2::fsPath(picked).parent_path());
            if (!dir.empty()) browserDir = dir;
            std::error_code ec;
            // The OS asked "replace?" about the name typed; the tag may
            // retarget it to a file nobody confirmed.
            const PagePair pair = pairOf(picked, base());
            if (save && (saveTarget(picked) != picked || col80) &&
                (std::filesystem::exists(pom2::fsPath(saveTarget(picked)), ec) ||
                 (col80 && std::filesystem::exists(pom2::fsPath(pair.aux), ec)))) {
                overwritePath = saveTarget(picked);
                overwriteOpen = true;
                return;
            }
            fileAction(kind, save ? saveTarget(picked) : picked);
            return;
        }
        if (host->nativeFilePickerAvailable()) return;   // cancelled
    }
    browserOpen = true;
}

void TextEditor::fileAction(FileKind kind, const std::string& path)
{
    switch (kind) {
    case FileKind::LoadPage:      loadPage(path); break;
    case FileKind::SavePage:      savePage(path); break;
    case FileKind::ImportPicture: openImport(path); break;
    }
}

bool TextEditor::loadPage(const std::string& path)
{
    const std::string name = pom2::utf8(pom2::fsPath(path).filename());
    std::string loadedPath = path;
    // The bytes in the editor's buffer order: 1 KB, or [aux 1 KB][main 1 KB].
    std::vector<uint8_t> bytes;
    std::string err;
    if (!col80) {
        if (!readExactly(path, kPageBytes, bytes))
            err = name + notAPage(path);
    } else {
        const PagePair pair = loadPairOf(path);
        loadedPath = pair.main;
        const auto& sibling = endsWithAux(untagged(name)) ? pair.main : pair.aux;
        std::error_code ec;
        const bool standalone = std::filesystem::symlink_status(pom2::fsPath(sibling), ec).type() ==
                                std::filesystem::file_type::not_found;
        std::vector<uint8_t> mainHalf, auxHalf;
        if (standalone && readExactly(path, 2 * kPageBytes, bytes)) {
            // Earlier POM2 saves stored both banks in one file ([aux][main]).
        } else if (!readExactly(pair.main, kPageBytes, mainHalf))
            err = pom2::utf8(pom2::fsPath(pair.main).filename()) + " (the main half) is missing or not 1 KB";
        else if (!readExactly(pair.aux, kPageBytes, auxHalf))
            err = pom2::utf8(pom2::fsPath(pair.aux).filename()) + " (the aux half) is missing or not 1 KB";
        else {
            bytes = auxHalf;
            bytes.insert(bytes.end(), mainHalf.begin(), mainHalf.end());
        }
    }
    if (!err.empty()) {
        status = "Load failed: " + err;
        return false;
    }
    // One undoable step; the holes in the file are not written.
    if (editOpen) endEdit();
    typingRun = false;
    beginEdit(true);
    for (int y = 0; y < kRows; ++y)
        for (int x = 0; x < cols(); ++x)
            setCell(x, y, bytes[static_cast<std::size_t>(cellBufferOffset(x, y, cols()))]);
    endEdit();
    filePath = std::move(loadedPath);
    char at[8];
    std::snprintf(at, sizeof at, "%04X", base());
    status = "Loaded " + name + (col80 ? " (both halves)" : "") + " into $" + at;
    return true;
}

bool TextEditor::savePage(const std::string& path)
{
    std::string err;
    bool ok = false;
    std::string shownName = pom2::utf8(pom2::fsPath(path).filename());
    if (!col80) {
        ok = host && host->saveImage(path, base(), kPageBytes, err);
    } else {
        // Both halves from the same frame's snapshot, as the editor shows it.
        const PagePair pair = pairOf(path, base());
        ok = host && writePagePair(*host, pair, shadow, err);
        shownName = pom2::utf8(pom2::fsPath(pair.main).filename()) + " + " +
                    pom2::utf8(pom2::fsPath(pair.aux).filename());
        if (ok) filePath = pair.main;
    }
    if (ok && !col80) filePath = path;
    status = ok ? (std::string(col80 ? "Saved the two 1 KB halves: " : "Saved 1 KB text page: ") + shownName)
                : "Save failed: " + (err.empty() ? std::string(host ? "(error)" : "no host") : err);
    return ok;
}

void TextEditor::renderFileBrowser()
{
    namespace fs = std::filesystem;
    // A save retargeted to an existing NAME#06xxxx: ask first.
    if (overwriteOpen) { ImGui::OpenPopup("Replace?##txtext"); overwriteOpen = false; }
    if (ImGui::BeginPopupModal("Replace?##txtext", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("%s%s already exists.", pom2::utf8(pom2::fsPath(overwritePath).filename()).c_str(),
                    col80 ? " (or its .AUX half)" : "");
        if (ImGui::Button("Replace")) { savePage(overwritePath); ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // The built-in picker, for a host with no native one (the browser build).
    if (browserOpen) { ImGui::OpenPopup("Text File##txbrowser"); browserOpen = false; }
    const ImVec2 c = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(c, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(hgrpaint::layout::dialogSize(40.0f, 30.0f), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Text File##txbrowser", nullptr, ImGuiWindowFlags_NoCollapse)) return;
    const bool save = browserKind == FileKind::SavePage;
    const bool picture = browserKind == FileKind::ImportPicture;
    ImGui::TextUnformatted(picture ? "Import a picture" : save ? "Save the text page" : "Load a text page");
    hgrpaint::layout::textFitted(browserDir, ImGui::GetContentRegionAvail().x);
    const float footer = ImGui::GetFrameHeightWithSpacing() * (save ? 2.0f : 1.0f);
    ImGui::BeginChild("##txfiles", ImVec2(0, -footer), ImGuiChildFlags_Borders);
    if (ImGui::Selectable("../")) {
        const fs::path up = pom2::fsPath(browserDir).parent_path();
        if (!up.empty()) browserDir = pom2::utf8(up);
    }
    std::vector<fs::directory_entry> dirs, files;
    std::error_code ec;
    for (fs::directory_iterator it(pom2::fsPath(browserDir), fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (it->is_directory(e2)) dirs.push_back(*it);
        else if (it->is_regular_file(e2)) files.push_back(*it);
    }
    auto byName = [](const fs::directory_entry& a, const fs::directory_entry& b) {
        return pom2::utf8(a.path().filename()) < pom2::utf8(b.path().filename());
    };
    std::sort(dirs.begin(), dirs.end(), byName);
    std::sort(files.begin(), files.end(), byName);
    std::string chosen;
    for (const auto& d : dirs)
        if (ImGui::Selectable((pom2::utf8(d.path().filename()) + "/").c_str())) browserDir = pom2::utf8(d.path());
    const std::uintmax_t pageSize = static_cast<std::uintmax_t>(kPageBytes);   // a half of an 80-column pair too
    for (const auto& f : files) {
        std::error_code e2;
        const std::uintmax_t sz = f.file_size(e2);
        std::string ext = pom2::utf8(f.path().extension());
        for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        const bool relevant = picture ? (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" ||
                                         ext == ".gif" || ext == ".tga")
                                      : (!e2 && (sz == pageSize || (col80 && sz == 2 * pageSize)));
        const std::string name = pom2::utf8(f.path().filename());
        if (!relevant) ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(150, 150, 150, 255));
        if (ImGui::Selectable(name.c_str())) {
            if (save) std::snprintf(browserName, sizeof browserName, "%s", name.c_str());
            else chosen = pom2::utf8(f.path());
        }
        if (!relevant) ImGui::PopStyleColor();
    }
    ImGui::EndChild();
    if (save) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputText("##txname", browserName, sizeof browserName);
    }
    if (save && ImGui::Button("Save") && browserName[0]) {
        const std::string target = saveTarget(pom2::utf8(pom2::fsPath(browserDir) / pom2::fsPath(browserName)));
        std::error_code e3;
        const bool taken = std::filesystem::exists(pom2::fsPath(target), e3) ||
                           (col80 && std::filesystem::exists(pom2::fsPath(pairOf(target, base()).aux), e3));
        if (taken) { overwritePath = target; overwriteOpen = true; }
        else savePage(target);
        ImGui::CloseCurrentPopup();
    }
    if (save) ImGui::SameLine();
    if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    if (!chosen.empty()) {
        ImGui::CloseCurrentPopup();
        fileAction(browserKind, chosen);
    }
    ImGui::EndPopup();
}

} // namespace textpaint
