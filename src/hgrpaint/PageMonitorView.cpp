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

// PageMonitorView.cpp — the Page Monitor window: one or two panes,
// each with its choice above its picture, then a status line saying what the
// machine shows and what each pane shows, then the toolbar (Split, Stack vertically, Colour,
// Zoom) — render() draws them in that order (the sketch below shows the
// parts, not their order).
//
//   ┌─ [x] Split  [x] Colour  Zoom [Fit] ──────────────────────────────────┐
//   │ On screen: HGR page 1 · A: HGR page 1 · B: HGR page 2 · read-only     │
//   ├──────────────────────────────────────────────────────────────────────┤
//   │ A [Page on screen    v]          B [Page not displayed v]             │
//   │ ┌──────────────────────┐         ┌──────────────────────┐            │
//   │ │                      │         │                      │            │
//   │ └──────────────────────┘         └──────────────────────┘            │
//   └──────────────────────────────────────────────────────────────────────┘
//
// Moved out of the Paint editor (HgrPaintEditor_Monitor.cpp, 2026-11-28/29)
// when the owner made the monitor a window of its own; what it does is what
// the editor's Monitor + Split boxes did, plus the settings it now keeps, a
// zoom, and the byte under the mouse in either pane (the single view had
// it; the split had lost it). It writes nothing: no byte, no soft switch.
//
// Every size follows the font, and at Fit a pane fills its column's
// width (the height may scroll); a zoom factor scrolls both ways.
//
// Portable (shared with POM1): everything machine-specific goes through
// IHgrPaintHost (liveVideo, the render* pipelines, the textures).

#include "PageMonitorView.h"
#include "PaintLayout.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>

namespace {

using hgrpaint::PaneChoice;
using hgrpaint::PaneFollow;

const char* modeName(int mode, bool col80)
{
    switch (mode) {
    case 0:  return "HGR";
    case 1:  return "GR";
    case 2:  return "DHGR";
    case 3:  return "DLGR";
    default: return col80 ? "TEXT80" : "TEXT40";
    }
}

// Indexed by PaneFollow. "Page picked" is never a row of the combo: picking
// a page from the list IS that choice, and the preview then names the page.
const char* const kFollow[] = { "Page picked", "Page on screen", "Page not displayed" };

const char* const kZoom[hgrpaint::kZoomMax + 1] = { "Fit", "1x", "2x", "3x", "4x" };

// A combo as wide as its longest choice, so its preview is never cut.
float comboWidthFor(const char* const* items, int n)
{
    float w = 0.0f;
    for (int i = 0; i < n; ++i) w = std::max(w, ImGui::CalcTextSize(items[i]).x);
    return w + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f;
}

float followComboWidth() { return comboWidthFor(kFollow, 3); }

// One pane's choice, as ONE combo: follow the page on screen, the page not
// displayed, or a page picked from the list (which stops following).
void paneCombo(const char* id, float w, PaneChoice& c, bool dbl, bool text)
{
    ImGui::SetNextItemWidth(w);
    const char* preview = c.follow == PaneFollow::Picked
                              ? hgrpaint::videoPageLabel(c.mode, c.page2)
                              : kFollow[static_cast<int>(c.follow)];
    if (ImGui::BeginCombo(id, preview, ImGuiComboFlags_HeightLarge)) {
        for (PaneFollow f : { PaneFollow::OnScreen, PaneFollow::NotDisplayed })
            if (ImGui::Selectable(kFollow[static_cast<int>(f)], c.follow == f)) c.follow = f;
        ImGui::Separator();
        for (const hgrpaint::VideoPageEntry& b : hgrpaint::kVideoPages) {
            if (!hgrpaint::videoPageOffered(b, dbl, text)) continue;
            const bool sel = c.follow == PaneFollow::Picked && c.mode == b.mode &&
                             c.page2 == b.page2;
            if (ImGui::Selectable(b.label, sel)) hgrpaint::pickPage(c, b.mode, b.page2);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", b.tip);
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("What this pane shows: the page on screen, the page not\n"
                          "displayed (the same mode, the other page \xE2\x80\x94 where a\n"
                          "double-buffered program draws its next frame), or one page\n"
                          "picked from the list.");
}

} // namespace

hgrpaint::PageMonitorView::PageMonitorView(IHgrPaintHost* host)
    : host_(host)
{
    panes_[0].choice = kDefaultPaneA;
    panes_[1].choice = kDefaultPaneB;
}

hgrpaint::PageMonitorView::~PageMonitorView()
{
    releaseGL();   // no-op when the host already released them
}

void hgrpaint::PageMonitorView::releaseGL()
{
    for (Pane& p : panes_) {
        if (host_ && p.tex) host_->destroyTexture(p.tex);
        p.tex = nullptr;
    }
}

hgrpaint::PageMonitorView::Session hgrpaint::PageMonitorView::session() const
{
    Session s;
    s.split = split_;
    s.vertical = vertical_;
    s.a = panes_[0].choice;
    s.b = panes_[1].choice;
    s.zoom = zoom_;
    s.colour = colour_;
    return s;
}

void hgrpaint::PageMonitorView::restoreSession(const Session& s)
{
    const bool dbl  = host_ && host_->supportsDhgr();
    const bool text = host_ && host_->supportsTextPages();
    split_ = s.split;
    vertical_ = s.vertical;
    // Through the settings form and back: the one place that knows which
    // panes a host can draw.
    panes_[0].choice = decodePane(encodePane(s.a), kDefaultPaneA, dbl, text);
    panes_[1].choice = decodePane(encodePane(s.b), kDefaultPaneB, dbl, text);
    zoom_ = clampZoom(s.zoom);
    colour_ = s.colour;
}

void hgrpaint::PageMonitorView::readLiveVideo()
{
    IHgrPaintHost::LiveVideo v;
    onKnown_ = false;
    if (!host_ || !host_->liveVideo(v)) {
        screen_ = "(this host does not report its video switches)";
        return;
    }
    // The rule, graded: hgrpaint::scannedVideoPage (HgrPaintModel.h).
    on_ = scannedVideoPage(v.text, v.hires, v.page2, v.col80, v.an3Off, v.store80, v.iie);
    onKnown_ = true;
    col80_   = v.iie && v.col80;
    altChar_ = v.altChar;

    char buf[128];
    std::snprintf(buf, sizeof buf, "On screen: %s page %d%s%s",
                  modeName(on_.mode, col80_), on_.page2 ? 2 : 1,
                  (!v.text && v.mixed) ? " + 4 text lines" : "",
                  (v.iie && v.store80) ? " (80STORE: PAGE2 = aux)" : "");
    screen_ = buf;
}

void hgrpaint::PageMonitorView::renderPage(Pane& p, const std::vector<uint8_t>& memory,
                                           const std::vector<uint8_t>* aux)
{
    const int  mode    = p.choice.mode;
    const bool onPage2 = p.choice.page2;
    const bool lores = (mode == 1 || mode == 3 || mode == 4);
    const bool wide  = (mode == 2 || mode == 3) || (mode == 4 && col80_);
    const std::size_t base = lores ? (onPage2 ? 0x0800u : 0x0400u)
                                   : (onPage2 ? 0x4000u : 0x2000u);
    const std::size_t bytes = lores ? 0x400u : static_cast<std::size_t>(kHiresSize);

    // [main 8 KB][aux 8 KB]: the render pipelines read the first 1 KB of a
    // lo-res half, and the whole 8 KB of a hi-res one.
    buf_.assign(2u * kHiresSize, 0);
    p.haveAux = aux && aux->size() >= base + bytes;
    if (memory.size() >= base + bytes)
        std::copy(memory.begin() + static_cast<std::ptrdiff_t>(base),
                  memory.begin() + static_cast<std::ptrdiff_t>(base + bytes), buf_.begin());
    if (p.haveAux)
        std::copy(aux->begin() + static_cast<std::ptrdiff_t>(base),
                  aux->begin() + static_cast<std::ptrdiff_t>(base + bytes),
                  buf_.begin() + kHiresSize);

    const int w = wide ? 2 * kHiresWidth : kHiresWidth;
    p.rgba.assign(static_cast<std::size_t>(w) * kHiresHeight, 0xFF000000u);
    if (!host_) return;
    const uint8_t* mainP = buf_.data();
    const uint8_t* auxP  = buf_.data() + kHiresSize;
    switch (mode) {
    case 0: host_->renderHgrPage(mainP, p.rgba.data(), !colour_, false); break;
    case 1: host_->renderHgrPage(mainP, p.rgba.data(), !colour_, true);  break;
    case 2: host_->renderDhgrPage(auxP, mainP, p.rgba.data(), !colour_); break;
    case 3: host_->renderDlgrPage(auxP, mainP, p.rgba.data(), !colour_); break;
    default:
        host_->renderTextPage(mainP, p.haveAux ? auxP : nullptr, col80_, altChar_,
                              p.rgba.data(), !colour_);
        break;
    }
    p.tex = host_->uploadTexture(p.tex, p.rgba.data(), w, kHiresHeight, /*linear=*/false);
}

void hgrpaint::PageMonitorView::drawCursor(int hovered, const std::vector<uint8_t>& memory,
                                           const std::vector<uint8_t>* aux) const
{
    const Pane& source = panes_[hovered];
    if (source.size.x <= 0 || source.size.y <= 0) return;
    const ImVec2 mouse = ImGui::GetMousePos();
    const float fx = (mouse.x - source.at.x) / source.size.x;
    const float fy = (mouse.y - source.at.y) / source.size.y;
    const int line = static_cast<int>(fy * kHiresHeight);
    ImDrawList* images = ImGui::GetWindowDrawList();
    const float radius = ImGui::GetFontSize() * 0.6f;
    if (!ImGui::BeginTooltip()) return;
    for (int i = 0; i < (split_ ? 2 : 1); ++i) {
        const Pane& pane = panes_[i];
        const MonitorCell cell = monitorCellAt(pane.choice.mode, col80_, pane.choice.page2, fx, line);
        if (split_) {
            const ImVec2 point(pane.at.x + pane.size.x * fx, pane.at.y + pane.size.y * fy);
            images->PushClipRect(pane.at, ImVec2(pane.at.x + pane.size.x, pane.at.y + pane.size.y), true);
            // Outline both strokes so the cross stays visible on text and patterned graphics.
            for (int pass = 0; pass < 2; ++pass) {
                const ImU32 ink = pass ? IM_COL32(255,255,255,255) : IM_COL32(0,0,0,255);
                const float width = pass ? 1.f : 3.f;
                images->AddLine(ImVec2(point.x - radius, point.y), ImVec2(point.x + radius, point.y), ink, width);
                images->AddLine(ImVec2(point.x, point.y - radius), ImVec2(point.x, point.y + radius), ink, width);
            }
            images->PopClipRect();
            if (i) ImGui::Separator();
            ImGui::Text("%c  %s page %d", 'A' + i, modeName(pane.choice.mode, col80_), pane.choice.page2 ? 2 : 1);
        }
        const auto* bank = cell.aux ? aux : &memory;
        const char* bankName = cell.aux ? "AUX" : "MAIN";
        if (bank && cell.address < bank->size())
            ImGui::Text("$%04X %s = $%02X", cell.address, bankName, (*bank)[cell.address]);
        else
            ImGui::Text("$%04X %s unavailable", cell.address, bankName);
        ImGui::TextDisabled("x %d, y %d of %d x %d  ·  byte column %d",
                            cell.x, cell.y, cell.cols, cell.rows, cell.byteColumn);
    }
    ImGui::EndTooltip();
}

void hgrpaint::PageMonitorView::renderToolbar()
{
    layout::Flow row;
    row.next(layout::checkboxWidth("Split"));
    ImGui::Checkbox("Split", &split_);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Two pages, each with its own choice, at the same\n"
                          "scale \xE2\x80\x94 for a program that changes mode or page during\n"
                          "the frame, or draws into the page not displayed.");
    if (split_) {
        row.next(layout::checkboxWidth("Stack vertically"));
        ImGui::Checkbox("Stack vertically", &vertical_);
    }
    row.next(layout::checkboxWidth("Colour"));
    ImGui::Checkbox("Colour", &colour_);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Off: the pages in monochrome, every dot as stored.");

    const float zw = comboWidthFor(kZoom, kZoomMax + 1);
    const float lw = ImGui::CalcTextSize("Zoom").x + ImGui::GetStyle().ItemInnerSpacing.x;
    row.keep(lw + zw);
    row.next(lw + zw);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Zoom");
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::SetNextItemWidth(zw);
    ImGui::Combo("##pmzoom", &zoom_, kZoom, kZoomMax + 1);
    zoom_ = clampZoom(zoom_);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Fit: each page fills its column width. A factor: 280 x 192 times it,\n"
                          "scrolled when larger than the window.");
}

void hgrpaint::PageMonitorView::render(const std::vector<uint8_t>& memory,
                                       const std::vector<uint8_t>* aux)
{
    readLiveVideo();
    const int n = split_ ? 2 : 1;
    const ImGuiStyle& style = ImGui::GetStyle();
    const float gap = std::floor(style.ItemSpacing.x * 2);
    const bool sideBySide = split_ && !vertical_;
    const float avail = ImGui::GetContentRegionAvail().x;
    const float width = zoom_ ? float(kHiresWidth * zoom_) :
        std::max(1.0f, std::floor(sideBySide ? (avail - gap) / 2 : avail));
    const ImVec2 size(width, std::max(1.0f, std::floor(width * kHiresHeight / kHiresWidth)));
    const float labelWidth = split_ ? std::max(ImGui::CalcTextSize("A").x,
                                               ImGui::CalcTextSize("B").x) + style.ItemSpacing.x : 0;
    const float comboWidth = std::min(followComboWidth(), std::max(1.0f, width - labelWidth));

    // Fixed zoom can exceed the window horizontally. Keep the options in the
    // parent window so they stay aligned while the pictures scroll sideways.
    const bool horizontalScroll = zoom_ && (sideBySide ? 2 * width + gap : width) > avail;
    const int rows = sideBySide ? 1 : n;
    const float regionHeight = rows * (ImGui::GetFrameHeightWithSpacing() + size.y)
                             + (rows - 1) * style.ItemSpacing.y + style.ScrollbarSize;
    if (!horizontalScroll || ImGui::BeginChild("##pmpanes", {0, regionHeight}, ImGuiChildFlags_None,
                                               ImGuiWindowFlags_HorizontalScrollbar)) {
        int hovered = -1;
        for (int i = 0; i < n; ++i) {
            Pane& p = panes_[i];
            if (i && sideBySide) ImGui::SameLine(0.0f, gap);
            ImGui::BeginGroup();
            ImGui::PushID(i);
            if (split_) {
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(i ? "B" : "A");
                ImGui::SameLine();
            }
            paneCombo("##pane", comboWidth, p.choice, host_ && host_->supportsDhgr(),
                      host_ && host_->supportsTextPages());
            if (onKnown_) followPane(p.choice, on_);
            renderPage(p, memory, aux);
            if (host_ && p.tex) ImGui::Image(host_->textureToImTexture(p.tex), size);
            else                ImGui::Dummy(size);
            p.at = ImGui::GetItemRectMin();
            p.size = size;
            if (ImGui::IsItemHovered()) hovered = i;
            ImGui::PopID();
            ImGui::EndGroup();
        }
        if (hovered >= 0) drawCursor(hovered, memory, aux);
    }
    if (horizontalScroll) ImGui::EndChild();
    ImGui::Separator();
    {   // What the machine shows and what each pane shows: wrapped, never cut.
        std::string line = screen_;
        char buf[96];
        for (int i = 0; i < n; ++i) {
            const PaneChoice& c = panes_[i].choice;
            std::snprintf(buf, sizeof buf, "  \xC2\xB7  %s%s page %d", split_ ? (i ? "B: " : "A: ") : "showing ",
                          modeName(c.mode, col80_), c.page2 ? 2 : 1);
            line += buf;
        }
        line += "  \xC2\xB7  read-only";
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", line.c_str());
        ImGui::PopStyleColor();
    }
    renderToolbar();
}
