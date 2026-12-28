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

// HgrPaintEditor_Layout.cpp — the Paint editor's window: what goes where.
//
//   ┌─ page row ─ HGR HGR2 GR GR2 DHGR DHGR2 DLGR DLGR2 ────────────────────┐
//   │  toolbar ── Load Import Save PNG · undo redo clear · zoom · View · ?  │
//   ├───────┬───────────────────────────────────────────────────────────────┤
//   │ tools │                 drawing canvas                                │
//   │ tool's│                                                               │
//   │options│                                                               │
//   │ nav.  │                                                               │
//   ├───────┴───────────────────────────────────────────────────────────────┤
//   │ colour palette                                                        │
//   │ status line: x y byte · tool · colour · page · zoom · undo / redo     │
//   └───────────────────────────────────────────────────────────────────────┘
//
// Every row WRAPS to the window's width (layout::Flow) and every size is in
// units of the font, so the window works from 800x560 at a 1.5 UI zoom up:
// tests/paint_ui_probe.cpp draws it at four sizes and two zooms and fails
// when anything is clipped. The display options (grid, palette seams,
// colour pipeline) live in the toolbar's View menu, as
// in the Memory Heatmap; the side panel keeps only the tools, the current
// tool's options and the navigator, so it rarely needs to scroll.
//
// Portable (shared with POM1): ImGui and the host seam only.

#include "HgrPaintEditor.h"
#include "HgrPaintEditorTables.h"
#include "PageMonitor.h"   // kVideoPages: the page list the Page Monitor shares
#include "PaintLayout.h"

#include "imgui.h"
#include "IconsFontAwesome6.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <string>
#include <tuple>
#include <utility>

using namespace hgrpaint::tables;
using hgrpaint::HgrColor;
using hgrpaint::layout::Flow;
using hgrpaint::layout::buttonWidth;
using hgrpaint::layout::checkboxWidth;

namespace {

const ImU32 kSelTint   = IM_COL32(58, 96, 150, 255);
const ImU32 kSelHover  = IM_COL32(78, 116, 170, 255);
const ImU32 kSelBorder = IM_COL32(255, 220, 60, 255);

// A button at its natural size in a wrapping row, with its tooltip.
bool flowButton(Flow& row, const char* label, const char* tip)
{
    row.next(buttonWidth(label));
    const bool clicked = ImGui::Button(label);
    if (tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
    return clicked;
}

bool flowCheckbox(Flow& row, const char* label, bool* v, const char* tip)
{
    row.next(checkboxWidth(label));
    const bool changed = ImGui::Checkbox(label, v);
    if (tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
    return changed;
}

float groupWidth(std::initializer_list<float> widths)
{
    float w = 0.0f;
    for (float x : widths) w += x;
    return w + ImGui::GetStyle().ItemSpacing.x * static_cast<float>(widths.size() - 1);
}

const char* const kHelp =
    "Mouse\n"
    "  Left drag    draw with the current tool / colour\n"
    "  Right drag   the secondary colour, solid (right-click a swatch to choose)\n"
    "  Middle drag  pan the canvas\n"
    "  Wheel        zoom, anchored on the cursor\n"
    "  Pinch        zoom with two fingers (touchpad / touch screen)\n"
    "  Alt + Left   eyedropper (pick colour)\n"
    "  Shift        constrain Line to 0/45/90 deg, Rect/Ellipse to a square / circle\n"
    "\n"
    "Keys\n"
    "  P E L R O F I S M T   pencil eraser line rect ellipse fill eyedrop select palette text\n"
    "  1-6 colours   [ ] thickness   +/- zoom   G grid   X toggle filled (rect/ellipse)\n"
    "  Ctrl+Z / Ctrl+Y undo/redo   Ctrl+C/X/V copy/cut/paste (black is pasted too)\n"
    "\n"
    "Text tool\n"
    "  Click the page for a caret, then type: the keys go to the text, not to the tools\n"
    "  Enter stamps (on an empty line: next line)   Esc clears, Esc again lifts the caret\n"
    "  Fonts: your own (TTF, BDF, a picture of characters), the system's (System fonts...),\n"
    "  the machine's characters - or drop a font file on the window";

} // namespace

// ── Top: the page row, then the toolbar, in ONE wrapping flow ─────────────

// The pages this editor paints: the shared list (PageMonitor.h) less TEXT,
// which the Page Monitor shows and nothing paints. Picking one edits it; the
// Apple II screen stays the program's (pickPage).
void hgrpaint::HgrPaintEditor::renderPageButtons(Flow& row)
{
    const bool dbl = host && host->supportsDhgr();
    // The pages are one group: together on a line when they fit.
    float w = 0.0f;
    int n = 0;
    for (const VideoPageEntry& b : kVideoPages)
        if (videoPageOffered(b, dbl, /*text=*/false)) { w += buttonWidth(b.label); ++n; }
    row.keep(w + ImGui::GetStyle().ItemSpacing.x * static_cast<float>(n - 1));
    const int curMode = pickedMode();
    for (const VideoPageEntry& b : kVideoPages) {
        if (!videoPageOffered(b, dbl, /*text=*/false)) continue;
        row.next(buttonWidth(b.label));
        const bool sel = (curMode == b.mode && page2 == b.page2);
        if (sel) ImGui::PushStyleColor(ImGuiCol_Button, kSelTint);
        if (ImGui::Button(b.label)) pickPage(b.mode, b.page2);
        if (sel) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s \xE2\x80\x94 edit this page (keeps separate undo histories).\n"
                              "The Apple II screen stays the program's: View \xE2\x96\xB8 Keep this "
                              "page on screen shows it.", b.tip);
    }
}

// A pick edits the page and writes no soft switch: the screen, and the
// switches the program reads back ($C01A-$C01F, $C018, $C07F), are the
// program's. Until 2026-12-22 every pick wrote TEXT/GRAPHICS, MIXED, PAGE2
// (80STORE off for page 2), LORES/HIRES, 80COL and AN3 on the live machine;
// a program that re-writes only some of them each frame took those back and
// kept the editor's others, so the mode "stuck" on the Apple II screen of a
// program that sets its mode once, and not on one that sets it every frame
// (Grouik, 2026-12-22). With the hold armed, its next step shows the new
// page (stepPageHold sees the loss).
void hgrpaint::HgrPaintEditor::pickPage(int mode, bool toPage2)
{
    switchPage(mode, toPage2);
}

bool hgrpaint::HgrPaintEditor::pickShowable() const
{
    return host && !(pickedMode() >= 2 && !host->supportsDhgr());
}

// Keep this page on screen (View menu): the hold puts the page on screen,
// redoes that when the program takes it off (shownPageLoss, HgrPaintModel.h)
// and a steady line says it is on — in this same frame (renderHoldStatus
// runs after the View popup). Without the hold nothing is shown: a program
// that flips its pages (HGR/HGR2, DHGR/DHGR2) made the "page is no longer on
// screen" notice blink at its frame rate (removed 2026-12-03, owner).
void hgrpaint::HgrPaintEditor::setKeepOnScreen(bool on)
{
    if (!on) { releasePageHold(host, hold_, this); return; }
    if (pickShowable()) armPageHold(host, hold_, this);    // ONE hold per host
}

void hgrpaint::HgrPaintEditor::releaseHold(const char* why)
{
    if (!hold_.armed) return;
    releasePageHold(host, hold_, this);
    status = why;
}

void hgrpaint::HgrPaintEditor::noteWindowHidden()
{
    releaseHold("Keep on screen released: the window was hidden or closed");
}

void hgrpaint::HgrPaintEditor::renderHoldStatus(layout::Flow& row)
{
    IHgrPaintHost::LiveVideo v;
    if (!hold_.armed || !pickShowable() || !host->liveVideo(v)) return;
    const int mode = pickedMode();
    const ShownPageLoss why = shownPageLoss(mode, page2, false, v.text, v.hires, v.page2, v.col80,
                                            v.an3Off, v.store80, v.iie);
    std::string released;
    const std::string held = stepPageHold(host, hold_, this, why, mode, page2, false, released);
    if (!released.empty()) status = released;
    if (!held.empty()) layout::holdNote(row, held, kKeepOnScreenTip);
}

void hgrpaint::HgrPaintEditor::renderTopBar()
{
    // One flow: on a wide window the pages and the toolbar share a line;
    // narrower, each group wraps as a whole.
    Flow row;
    renderPageButtons(row);
    renderFileRow(row);

    // Edit: undo, redo, clear page (undoable too).
    const float ib = buttonWidth(ICON_FA_TRASH_CAN);
    row.keep(groupWidth({ib, ib, ib}));
    if (flowButton(row, ICON_FA_ROTATE_LEFT, "Undo (Ctrl+Z)")) doUndo();
    if (flowButton(row, ICON_FA_ROTATE_RIGHT, "Redo (Ctrl+Y, Ctrl+Shift+Z)")) doRedo();
    if (flowButton(row, ICON_FA_TRASH_CAN, "Clear page (Undo brings it back)")) clearPage();

    // Zoom: out, the rung, in, fit.
    char rung[8];
    if (fitToWindow) std::snprintf(rung, sizeof rung, "Fit");
    else std::snprintf(rung, sizeof rung, "%dx", kZoomLadder[zoomIdx]);
    const float rungW = ImGui::CalcTextSize("16x").x;
    row.keep(groupWidth({ib, rungW, ib, ib}));
    if (flowButton(row, ICON_FA_MAGNIFYING_GLASS_MINUS, "Zoom out (-, wheel, pinch)"))
        zoomStep(-1);
    row.next(rungW);
    ImGui::AlignTextToFramePadding();
    {
        // Centred in the width of the widest rung, so the row does not jitter.
        const float pad = (rungW - ImGui::CalcTextSize(rung).x) * 0.5f;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + pad);
        ImGui::TextUnformatted(rung);
    }
    if (flowButton(row, ICON_FA_MAGNIFYING_GLASS_PLUS, "Zoom in (+, wheel, pinch)"))
        zoomStep(+1);
    if (flowButton(row, ICON_FA_EXPAND, "Fit the page to the window (it then follows the window)")) wantFit = true;
    {
        const char* label = ICON_FA_TABLE_COLUMNS " Magnifier";
        const bool on = magnifier_;    // the click changes it before the pop
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (flowButton(row, label,
                       "Two views: the page zoomed, where you draw, and the whole page beside it.\n"
                       "Click the whole page to move the zoomed view; drag the bar between them."))
            setMagnifier(!on);
        if (on) ImGui::PopStyleColor();
    }

    // View menu + help.
    const char* viewLabel = ICON_FA_SLIDERS " View";
    const float helpW = ImGui::CalcTextSize("(?)").x;
    row.keep(groupWidth({buttonWidth(viewLabel), helpW}));
    if (flowButton(row, viewLabel,
                   "Grid, palette seams, colour pipeline."))
        ImGui::OpenPopup("##paintview");
    renderViewPopup();
    row.next(helpW);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kHelp);

    renderHoldStatus(row);

    // The last file operation's message: the rest of the line, elided in the
    // middle (whole in its tooltip), or a line of its own when little is left.
    if (!status.empty()) {
        if (row.room() < ImGui::GetFontSize() * 14.0f) row.breakLine();
        const float w = std::min(row.room(), ImGui::CalcTextSize(status.c_str()).x);
        row.next(w);
        ImGui::AlignTextToFramePadding();
        layout::textFitted(status, w);
    }
}

void hgrpaint::HgrPaintEditor::renderFileRow(layout::Flow& row)
{
    const char* kLoad = ICON_FA_FOLDER_OPEN " Load";
    const char* kImport = ICON_FA_IMAGE " Import";
    const char* kSave = ICON_FA_FLOPPY_DISK " Save";
    const char* kPng = ICON_FA_FILE_EXPORT " Save PNG";
    row.keep(groupWidth({buttonWidth(kLoad), buttonWidth(kImport), buttonWidth(kSave), buttonWidth(kPng)}));
    if (flowButton(row, kLoad, dhgrMode
            ? "Open a file picker and load a raw 16 KB DHGR (A2FC) image"
            : dlgrMode ? "Open a file picker and load a raw 2 KB DLGR image (aux, then main)"
            : grMode   ? "Open a file picker and load a raw 1 KB GR image"
            : "Open a file picker and load a raw 8 KB HGR image"))
        openFileBrowser(false);
    if (flowButton(row, kImport, "Convert an image for composite, Le Chat Mauve RGB or both."))
        openFileBrowser(false, 0, /*importMode=*/true);
    if (flowButton(row, kSave, "Save the page as a raw dump (NAME#06AAAA, BLOAD-able)"))
        openFileBrowser(true, /*kind=*/0);
    if (flowButton(row, kPng, "Export the canvas as a PNG picture"))
        openFileBrowser(true, /*kind=*/1);
}

void hgrpaint::HgrPaintEditor::renderViewPopup()
{
    if (!ImGui::BeginPopup("##paintview")) return;

    ImGui::SeparatorText("Canvas");
    ImGui::Checkbox("Grid", &showGrid);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pixel grid over the canvas (G).");
    ImGui::SameLine();
    ImGui::Checkbox("Seams", &showConflicts);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(dhgrMode
            ? "Outline pixels whose rendered dots deviate from their block\n"
              "colour (NTSC fringing at colour transitions)."
            : "Mark byte pairs that disagree on the palette bit (NTSC bleed).");
    bool keep = hold_.armed;
    if (ImGui::Checkbox("Keep this page on screen", &keep)) setKeepOnScreen(keep);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kKeepOnScreenTip);
    ImGui::Checkbox("Colour", &ntscColor);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Colour through the pipeline below; untick for the monochrome preview.\n"
                          "The toolbar's colour / black & white button sets it too.");
    // Colour pipeline (when the host offers a choice). The mono preview
    // bypasses it, so it is greyed out then rather than hidden.
    if (host) {
        const auto pipes = host->canvasPipelines();
        if (pipes.size() > 1) {
            float w = 0.0f;
            for (const std::string& p : pipes) w = std::max(w, ImGui::CalcTextSize(p.c_str()).x);
            const int cur = host->canvasPipeline();
            ImGui::BeginDisabled(!ntscColor);
            ImGui::SetNextItemWidth(w + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f);
            if (ImGui::BeginCombo("##canvaspipe",
                                  pipes[static_cast<size_t>(cur) < pipes.size() ? cur : 0].c_str())) {
                for (int i = 0; i < static_cast<int>(pipes.size()); ++i)
                    if (ImGui::Selectable(pipes[i].c_str(), i == cur))
                        host->setCanvasPipeline(i);
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Colour decode pipeline used to display the canvas.");
        }
    }

    ImGui::EndPopup();
}

// ── Left: tools, the tool's options, the navigator ────────────────────────

float hgrpaint::HgrPaintEditor::toolPanelWidth() const
{
    // Three tool buttons a row (or Copy / Cut / Paste, if wider), the
    // panel's padding, and room for its scroll bar so the grid does not
    // reflow when one appears. All in font units: it follows the UI zoom.
    const ImGuiStyle& st = ImGui::GetStyle();
    const float btn = std::round(ImGui::GetFrameHeight() * 1.45f);
    const float inner = std::max(3.0f * btn + 2.0f * st.ItemSpacing.x,
                                 groupWidth({buttonWidth("Copy"), buttonWidth("Cut"), buttonWidth("Paste")}));
    return inner + 2.0f * st.WindowPadding.x + st.ScrollbarSize;
}

void hgrpaint::HgrPaintEditor::renderToolPanel()
{
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // ── Tool palette: icon buttons, as many a row as fit ───────────────────
    const char* toolTips[] = {
        "Pencil (P)", "Eraser (E)", "Line (L)", "Rectangle (R)", "Ellipse (O)",
        "Fill (F)", "Eyedropper (I)", "Select (S)", "Palette shift (M)",
        "Text (T): write with the built-in font or your own\n(TTF, BDF, a picture of characters)" };
    const float btn = std::round(ImGui::GetFrameHeight() * 1.45f);
    {
        Flow tools;
        for (int i = 0; i < kToolCount; ++i) {
            tools.next(btn);
            const bool sel = (static_cast<int>(tool) == i);
            ImGui::PushID(i);
            if (sel) {
                ImGui::PushStyleColor(ImGuiCol_Button, kSelTint);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kSelHover);
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, kSelHover);
            }
            if (ImGui::Button(kToolIcons[i], ImVec2(btn, btn))) { prevTool = tool; tool = static_cast<Tool>(i); }
            if (sel) ImGui::PopStyleColor(3);
            if (sel) dl->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), kSelBorder, 0, 0, 2.0f);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", toolTips[i]);
            ImGui::PopID();
        }
    }

    ImGui::Separator();

    // ── Tool options (contextual) ──────────────────────────────────────────
    // Stroke thickness / brush size — only the tools that stamp the brush use
    // it (Pencil, Eraser, Line, Rectangle, Ellipse).
    const bool usesThickness = (tool == Tool::Pencil || tool == Tool::Eraser ||
                                tool == Tool::Line || tool == Tool::Rectangle ||
                                tool == Tool::Ellipse);
    if (!sixteenMode()) {
        ImGui::Checkbox("Lock phase", &phaseLock_);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Keep bit 7 of each HGR byte. The resulting hue may change.");
        ImGui::Checkbox("Compare NTSC", &compareHgr_);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Preview brush, shapes and paste. The two strips show the original and resulting colours.");
    }
    if (usesThickness) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::SliderInt("##thickness", &brushSize, 1, 7, "Size %d px", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Stroke thickness / brush size  ([ and ])");
    }
    if (tool == Tool::Rectangle || tool == Tool::Ellipse) {
        ImGui::Checkbox("Filled", &rectFilled);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Filled shape (X)");
    }
    // ── Two-colour pattern (MacPaint strip) for the pattern-aware tools ────
    // The pens, None, Shift and the strip drawn live in the two colours:
    // HgrPaintEditor_Pattern.cpp.
    const bool usesPattern = (tool == Tool::Pencil || tool == Tool::Line ||
                              tool == Tool::Rectangle || tool == Tool::Ellipse ||
                              tool == Tool::Fill);
    if (usesPattern) renderPatternOptions();

    // Mirror symmetry — brush/shape plots repeat about the enabled axes
    // (region ops — paste, text, fill — deliberately don't). Fill never routes
    // through applyPlot, so it cannot mirror: offering the toggles there was a
    // UI lie (bug hunt #11). Brush tools only.
    if (usesThickness) {
        Flow sym;
        flowCheckbox(sym, "SymX", &mirrorX, "Mirror drawing about the vertical axis");
        flowCheckbox(sym, "SymY", &mirrorY, "Mirror drawing about the horizontal axis");
    }
    if (tool == Tool::PaletteShift) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::Combo("##msb", &paletteMsbMode, "MSB: clear\0MSB: set\0MSB: toggle\0");
    }
    if (tool == Tool::Select) {
        Flow sel;
        if (flowButton(sel, "Copy", "Copy the selection (Ctrl+C)")) {
            flushOpenStroke();
            copySelection(false);
        }
        if (flowButton(sel, "Cut", "Cut the selection (Ctrl+X)")) {
            flushOpenStroke();
            copySelection(true);
        }
        if (flowButton(sel, "Paste", "Paste the clip, then place it (Ctrl+V)") && clipUsableHere()) {
            flushOpenStroke();
            pasting = true; pasteX = std::min(selX0, selX1); pasteY = std::min(selY0, selY1);
        }
        if (!grMode && !dlgrMode && !pasting && hasSel &&
            flowButton(sel, "Edit as sprite", "Copy the selection to a new sprite frame")) {
            flushOpenStroke();
            copySelection(false);
            sendSelection_ = true;
        }
        // Clip transforms (apply to the clipboard content; paste to commit).
        if (clip.w > 0) {
            sel.keep(groupWidth({buttonWidth("FlipH"), buttonWidth("FlipV"), buttonWidth("Rot")}));
            // The turns keep an HGR clip's hues (HgrPaintModel.h).
            if (flowButton(sel, "FlipH", "Flip the clip left-right")) hgrpaint::flipClipH(clip);
            if (flowButton(sel, "FlipV", "Flip the clip upside down")) hgrpaint::flipClipV(clip);
            if (flowButton(sel, "Rot", "Rotate the clip a quarter turn clockwise")) hgrpaint::turnClipCW(clip);
        }
    }
    if (pasting && clip.spritePalette >= 0) {
        ImGui::Separator();
        ImGui::Text("Sprite %d x %d", clip.w, clip.h);
        ImGui::TextDisabled("X %d   Y %d", pasteX, pasteY);
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::Combo("##blend", &spriteBlend_, "Transparent\0Opaque\0OR\0XOR\0AND\0");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Transparent uses the sprite palette. Bitwise modes keep the page palette.");
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::Combo("##grid", &spriteGrid_, "Free\0Pairs (2)\0Bytes (7)\0Colour (14)\0");
        ImGui::Checkbox("Repeat", &repeatSprite_);
    }
    if (tool == Tool::Text) renderTextOptions();

    // Navigator thumbnail (only shown when the zoomed image overflows the
    // canvas viewport).
    ImGui::Separator();
    renderMinimap();
}

// ── Bottom: the colour palette and the status line ───────────────────────

unsigned hgrpaint::HgrPaintEditor::grSwatch(int i) const
{
    const uint32_t* block = host ? host->canvasBlockColours() : nullptr;
    return block ? static_cast<ImU32>(block[i & 15]) : kGrPalette[i & 15];
}

void hgrpaint::HgrPaintEditor::renderColorBar(layout::Flow& row)
{
    // The swatches sit closer than other items: a palette, not buttons.
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float fh = ImGui::GetFrameHeight();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
                        ImVec2(ImGui::GetStyle().ItemSpacing.x * 0.5f, ImGui::GetStyle().ItemSpacing.y));
    Flow swatches;   // wraps on its own spacing; `row` resumes after it

    // GR / DHGR / DLGR: the 16 Apple II colours, selecting grColor.
    if (sixteenMode()) {
        const ImVec2 grSw(std::round(fh * 1.1f), fh);
        for (int i = 0; i < 16; ++i) {
            swatches.next(grSw.x);
            const bool sel = (i == grColor);
            const ImU32 col = grSwatch(i);   // the canvas's colours (a PAL //e's)
            ImGui::PushID(300 + i);
            ImGui::PushStyleColor(ImGuiCol_Button, col);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, col);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, col);
            if (ImGui::Button("##grsw", grSw)) grColor = i;
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) secondaryIndex_ = i;
            if (i == secondaryIndex_) dl->AddCircleFilled(ImVec2(ImGui::GetItemRectMax().x - 6, ImGui::GetItemRectMin().y + 6), 3, IM_COL32(255,185,55,255));
            ImGui::PopStyleColor(3);
            if (sel) dl->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), kSelBorder, 0, 0, 2.5f);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%d: %s\nRight-click for secondary colour", i, kGrColorNames[i]);
            ImGui::PopID();
        }
    } else {
        const HgrColor palette[] = { HgrColor::Black, HgrColor::White, HgrColor::Violet,
                                     HgrColor::Green, HgrColor::Blue, HgrColor::Orange };
        const ImVec2 swSz(std::round(fh * 1.45f), fh);
        for (int i = 0; i < 6; ++i) {
            swatches.next(swSz.x);
            const HgrColor c = palette[i];
            const bool sel = (c == color);
            ImGui::PushID(200 + i);
            ImGui::PushStyleColor(ImGuiCol_Button, swatchColor(c));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, swatchColor(c));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, swatchColor(c));
            if (ImGui::Button("##sw", swSz)) color = c;
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) secondary_ = c;
            if (c == secondary_) dl->AddCircleFilled(ImVec2(ImGui::GetItemRectMax().x - 6, ImGui::GetItemRectMin().y + 6), 3, IM_COL32(255,185,55,255));
            ImGui::PopStyleColor(3);
            if (sel) dl->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), kSelBorder, 0, 0, 2.5f);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s (%d)\nRight-click for secondary colour", colorName(c), i + 1);
            ImGui::PopID();
        }
    }
    ImGui::PopStyleVar();
    // The chosen colour's name is in the status line, after its swatch.
    row.follow();   // the status continues after the last swatch
}

// "w=30 h=20" of the shape being dragged, the selection or the clip being
// placed, in the units x and y are given in; empty when there is none.
std::string hgrpaint::HgrPaintEditor::sizeText(int lx, int ly) const
{
    const bool blocks = grMode || dlgrMode;
    const int cw = blocks ? 7 : 1, ch = blocks ? 4 : 1;
    int x0 = 0, x1 = 0, y0 = 0, y1 = 0;
    if (pasting) {
        x1 = clip.w - 1; y1 = clip.h - 1;
    } else if (tool == Tool::Select && hasSel) {
        x0 = selX0; x1 = selX1; y0 = selY0; y1 = selY1;
    } else if (dragging && (tool == Tool::Line || tool == Tool::Rectangle || tool == Tool::Ellipse)) {
        x0 = dragStartX; y0 = dragStartY;
        std::tie(x1, y1) = constrainedEnd(lx, ly);
    } else {
        return {};
    }
    return "w=" + std::to_string(std::abs(x1 / cw - x0 / cw) + 1) +
           " h=" + std::to_string(std::abs(y1 / ch - y0 / ch) + 1);
}

void hgrpaint::HgrPaintEditor::renderStatusBar(layout::Flow& row, int lx, int ly, bool hovered)
{
    // Persistent info line (HGR-04): coords, byte, parity-snapped column, tool,
    // colour swatch, page, zoom, undo/redo depth. Survives the mouse leaving the
    // canvas via the cached lastHoverX/Y. Its segments wrap as a whole.
    // Shift draws a square or a circle: the name says so while it is held.
    const bool shift = ImGui::GetIO().KeyShift;
    const char* toolNames[] = { "Pencil", "Eraser", "Line", shift ? "Square" : "Rect",
                                shift ? "Circle" : "Ellipse",
                                "Fill", "Eyedropper", "Select", "Palette", "Text" };
    const HgrColor activeColor = (tool == Tool::Eraser) ? HgrColor::Black : color;

    char where[96];
    if (hovered && lx >= 0 && ly >= 0 && dlgrMode) {
        // The coordinates are those of the smallest point the mode can
        // change: 80x48 blocks here, 40x48 in GR, 140x192 in DHGR, 280x192
        // in HGR (Grouik, 2026-12-02: GR showed the 280x192 position).
        // The bank too: even block columns are in AUX, odd ones in main
        // (dlgrBlockOffset) — the same address in both.
        std::snprintf(where, sizeof where, "x=%3d y=%3d  byte=$%04X %s  colour %d", lx / 7, ly / 4,
                      baseAddr() + hgrpaint::grBlockOffset(lx / 14, ly / 4),
                      ((lx / 7) % 2 == 0) ? "aux" : "main",
                      hgrpaint::dlgrBlockColorAt(shadow.data(), lx / 7, ly / 4));
    } else if (hovered && lx >= 0 && ly >= 0 && dhgrMode) {
        // DHGR: fat colour pixel + the MAIN-plane byte of its first dot (the aux
        // byte lives at the same address in the other bank).
        int offs[2];
        const int n = hgrpaint::dhgrPixelOffsets(lx, ly, offs);
        const int mainOff = (n > 0) ? (offs[0] >= kHiresSize ? offs[0] - kHiresSize : offs[0]) : 0;
        std::snprintf(where, sizeof where, "x=%3d y=%3d  byte=$%04X  colour %d", lx, ly,
                      baseAddr() + mainOff, hgrpaint::dhgrColorAt(shadow.data(), lx, ly));
    } else if (hovered && lx >= 0 && ly >= 0 && grMode) {   // GR: text-page byte (PAINT-3)
        std::snprintf(where, sizeof where, "x=%3d y=%3d  byte=$%04X  colour %d", lx / 7, ly / 4,
                      baseAddr() + hgrpaint::grBlockOffset(lx / 7, ly / 4),
                      hgrpaint::grBlockColorAt(shadow.data(), lx / 7, ly / 4));
    } else if (hovered && lx >= 0 && ly >= 0) {
        // A colour has only every other column: said when the dot lit is not
        // the one pointed at (applyPlotRaw's pair).
        const bool draws = !pasting && (tool == Tool::Pencil || tool == Tool::Line ||
                                        tool == Tool::Rectangle || tool == Tool::Ellipse);
        const int dot = !draws || color == HgrColor::White || color == HgrColor::Black
            ? lx : hgrpaint::snapColumn(lx | 1, color);
        std::snprintf(where, sizeof where, dot == lx ? "x=%3d y=%3d  byte=$%04X"
                                                     : "x=%3d y=%3d  byte=$%04X  lights x=%d",
                      lx, ly, baseAddr() + hgrpaint::hgrByteOffset(dot, ly), dot);
    } else {
        std::snprintf(where, sizeof where, "x=--- y=---  byte=$----");
    }
    // "x= 10 y=120 [w=30 h=20]  byte=$...": the size goes beside the position.
    std::string info = where;
    if (const std::string size = sizeText(lx, ly); !size.empty())
        info.insert(std::min(info.find("  byte"), info.size()), " [" + size + "]");
    char page[32], zoom[16], undoRedo[40];
    std::snprintf(page, sizeof page, "Page %d ($%04X)", page2 ? 2 : 1, baseAddr());
    if (fitToWindow) std::snprintf(zoom, sizeof zoom, "Zoom fit %.1fx", fitScale);
    else std::snprintf(zoom, sizeof zoom, "Zoom %dx", kZoomLadder[zoomIdx]);
    std::snprintf(undoRedo, sizeof undoRedo, "Undo:%zu Redo:%zu", undo.size(), redo.size());

    const float barW = ImGui::CalcTextSize("|").x + ImGui::GetStyle().ItemSpacing.x;
    // A segment: a bar before it when it continues the line. The first one
    // follows the colour palette after a group's gap, with no bar.
    bool first = true;
    auto lead = [&](float w) {
        if (first) { first = false; row.keep(w); row.next(w); }
        else if (row.next(w + barW)) { ImGui::TextDisabled("|"); ImGui::SameLine(); }
        ImGui::AlignTextToFramePadding();
    };
    auto seg = [&](const char* s) { lead(ImGui::CalcTextSize(s).x); ImGui::TextUnformatted(s); };

    seg(info.c_str());
    seg(toolNames[static_cast<int>(tool)]);
    {   // The active colour: a swatch and its name (the 16-colour index on
        // the GR / DHGR / DLGR pages, where the eraser paints colour 0).
        const float h = ImGui::GetTextLineHeight();
        const bool sixteen = sixteenMode();
        const int gi = (tool == Tool::Eraser) ? 0 : grColor;
        char cn[40];
        if (sixteen) std::snprintf(cn, sizeof cn, "%d %s", gi, kGrColorNames[gi]);
        else         std::snprintf(cn, sizeof cn, "%s", colorName(activeColor));
        lead(h + ImGui::GetStyle().ItemSpacing.x + ImGui::CalcTextSize(cn).x);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p(ImGui::GetCursorScreenPos().x,
                       ImGui::GetCursorScreenPos().y + ImGui::GetStyle().FramePadding.y);
        dl->AddRectFilled(p, ImVec2(p.x + h, p.y + h), sixteen ? grSwatch(gi) : swatchColor(activeColor));
        dl->AddRect(p, ImVec2(p.x + h, p.y + h), IM_COL32(160, 160, 160, 255));
        ImGui::Dummy(ImVec2(h, ImGui::GetFrameHeight()));
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(cn);
    }
    seg(page);
    seg(zoom);
    seg(undoRedo);
    // Where the keys go (the editors' rule, DEV.md: a focused editor owns
    // its own keys).
    seg(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)
            ? "Keys: this editor (click the Apple II screen to type to it)"
            : "Keys: the Apple II");
}

// ── The window ─────────────────────────────────────────────────────────────

void hgrpaint::HgrPaintEditor::render(const std::vector<uint8_t>& memory,
                                      const std::vector<uint8_t>* aux)
{
    // Not drawn last frame: the window was closed or hidden (a tab behind
    // another, collapsed, kiosk) — the hold lives with the visible window.
    // POM2 lets it go on the frame it is hidden (MainWindow_HgrEditors.cpp
    // calls noteWindowHidden); this catches a host that does not.
    const int frame = ImGui::GetFrameCount();
    if (frame - lastFrame_ > 1) noteWindowHidden();
    lastFrame_ = frame;
    // Where a dropped picture lands (takesFontPictureDrop), read between frames.
    {
        const ImVec2 at = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
        winX0_ = at.x; winY0_ = at.y; winX1_ = at.x + size.x; winY1_ = at.y + size.y;
        winFocused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    }
    // The machine restarted (a reset, a profile switch, a session or
    // snapshot load, a rewind, Step Back): the history's bytes and the page
    // watch describe the machine that was. Undo would poke them into the
    // new one (r5 textedit 2).
    if (host) {
        const uint64_t r = host->machineRestarts();
        if (seenRestarts_ != ~uint64_t(0) && r != seenRestarts_) {
            flushOpenStroke();
            if (!undo.empty() || !redo.empty())
                status = "Undo history cleared: the machine was reset or jumped in time";
            undo.clear();
            redo.clear();
            refusedReplay_ = 0;     // no step is left for a second press to force
            for (auto& history : parked_) history = {};
            // The host writes nothing for it: the restart's display stands.
            releaseHold("Keep on screen released: the machine was reset or jumped in time");
        }
        seenRestarts_ = r;
        // No double modes here any more (a ][ / ][+ now): back to HGR on the
        // same page, rather than a page this machine cannot show.
        if ((dhgrMode || dlgrMode) && !host->supportsDhgr()) {
            switchPage(0, page2);
            status = "This machine has no double hi-res / lo-res: back to HGR";
        }
    }
    // Enter (paste) and Undo must see current RAM before editing it.
    const int oldBase = baseAddr(), oldWidth = logicalW();
    const bool oldGr = grMode;
    refreshShadow(memory, aux);
    handleShortcuts();
    fontPopupShown_ = false;   // the font popups say again this frame whether they are open

    renderTopBar();
    ImGui::Separator();

    // The bottom strip (colour palette + status line) wraps with the width,
    // so its height is MEASURED: last frame's, or a two-row guess the first
    // time. The body takes the rest.
    const ImGuiStyle& st = ImGui::GetStyle();
    const float bottomH = bottomStripH > 0.0f
        ? bottomStripH
        : ImGui::GetFrameHeightWithSpacing() + ImGui::GetTextLineHeightWithSpacing() + st.ItemSpacing.y * 2.0f;

    ImGui::BeginChild("hgrbody", ImVec2(0.0f, -bottomH), ImGuiChildFlags_None);
    {
        ImGui::BeginChild("hgrtools", ImVec2(toolPanelWidth(), 0.0f), ImGuiChildFlags_Borders);
        renderToolPanel();
        ImGui::EndChild();

        ImGui::SameLine();

        ImGui::BeginChild("hgrcanvasside", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
        if (baseAddr() != oldBase || logicalW() != oldWidth || oldGr != grMode)
            refreshShadow(memory, aux);
        renderCanvasArea();
        ImGui::EndChild();
    }
    ImGui::EndChild();
    const float bodyBottom = ImGui::GetItemRectMax().y;

    ImGui::Separator();
    {   // One flow: on a wide window the palette and the status share a line.
        Flow bottom;
        renderColorBar(bottom);
        renderStatusBar(bottom, lastHoverX, lastHoverY, lastHoverX >= 0);
    }
    bottomStripH = std::ceil(ImGui::GetCursorScreenPos().y - st.ItemSpacing.y - bodyBottom);

    renderFileBrowser();    // modal Load / Save / Save PNG / Import picker
    renderImportPreview();  // modal image-import preview with live sliders
}
