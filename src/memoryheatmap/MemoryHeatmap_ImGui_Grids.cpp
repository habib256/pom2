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

// Credit: the memory heatmap is fenarinarsa's (Cyril Lambin) — the tool he
// wrote into French Touch's AppleWin, https://github.com/Fr3nchT0uch/AppleWin
// (branch `extended_debugger`, read at commit 52ddd021; GPL, as AppleWin).
// POM2's is a REWRITE made from reading that source, not a copy of it: what
// is kept as he draws it, and where POM2 differs, is tabled in DEV.md
// § Memory heatmap and in MemoryHeatmap.h.

// Memory Heatmap, the magnified grids. The ROM & I/O column has nothing
// below $C000, and at the overview the three pages a demo coder watches most
// are one row of pixels each: the I/O page ($C000-$C0FF, the soft switches
// and every card's $C0nX registers), the zero page and the stack. So the
// empty box holds them, 16 x 16, a cell a byte — as PART OF THE MAP:
//
//   * WHERE: laid out once in map units (heatview::layoutMagGridsOnMap,
//     GL-free, pinned by the `memory_heatmap` test) at the fit transform's
//     proportions — so at the fit each cell is a whole number of pixels —
//     and again only when the fit changes (a resize, a column shown or
//     hidden, the UI scale), never on a zoom. Then drawn through the view's
//     transform like every byte: they zoom (a zoom on them makes the cells
//     large, with the byte's value in each once it fits, as on the map), pan
//     and clip with the map, and the minimap draws them in their place.
//   * WHICH: one arrangement, stacked — I/O, zero page, stack — each as wide
//     as the column, the tick gutter inside it, the cells ending on its
//     right edge; the height shared equally, cells never taller than wide;
//     short of height the top ticks go, then the stack, then the zero page.
//     A grid whose cells are drawn smaller than ~0.42 em is skipped.
//   * WHAT: each cell is the map's own colour for that byte (heatview::
//     compose over the column's cells, so the mode, the fade, the four
//     kinds' filters and a frozen picture all hold), through liftForGrid —
//     a visible base for a never-touched byte, a floor under every access. The zero page and the
//     stack are the cells the CPU addresses now (ALTZP, and the Premium
//     SoftCard //e's A15 flip that takes them to aux $8000-$81FF: read
//     through MemoryHeatmap::cellNow under the lock in refresh(), aimed by
//     heatview::aimMagGrids); in aux, the bank the
//     AUX column shows (RamWorks). With MAIN (or AUX) hidden,
//     the grid reads a page source instead (pageCols_, _Show.cpp).
//   * HOW: a cell is its byte — the pointer on it is the pointer on the map
//     (status line, inspector, crosshair), a click selects it, a double
//     click opens the listing, the right-click menu is the map's. A jump (Go
//     to, Back, the hottest bytes) still lands on the byte's own row.

#include "MemoryHeatmap_ImGui.h"

#include "AppleIoNames.h"

#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace pom2 {

using heatview::MagGrid;

namespace {

constexpr ImU32 kCaption  = IM_COL32(232, 234, 242, 255);   // the column titles'
constexpr ImU32 kTick     = IM_COL32(150, 156, 172, 255);
constexpr ImU32 kTickLit  = IM_COL32(255, 255, 255, 255);
constexpr ImU32 kCellGap  = IM_COL32(13, 14, 17, 255);      // the map's canvas: the hairlines
constexpr ImU32 kFrame    = IM_COL32(118, 124, 142, 255);
constexpr ImU32 kHalo     = IM_COL32(0, 0, 0, 210);
constexpr ImU32 kSpMark   = IM_COL32(120, 220, 255, 255);
constexpr ImU32 kLabelTag = IM_COL32(120, 190, 255, 235);

/// An outline OUTSIDE a cell, 1.5 px, over a dark halo — visible on a
/// 10 x 6 px cell and on any colour around it.
void outlineCell(ImDrawList* dl, float ax, float ay, float bx, float by, ImU32 col)
{
    dl->AddRect(ImVec2(ax - 2.0f, ay - 2.0f), ImVec2(bx + 2.0f, by + 2.0f), kHalo, 0.0f, 0, 3.0f);
    dl->AddRect(ImVec2(ax - 1.25f, ay - 1.25f), ImVec2(bx + 1.25f, by + 1.25f), col, 0.0f, 0, 1.5f);
}

}  // namespace

// ── Where ──────────────────────────────────────────────────────────────────

void MemoryHeatmap_ImGui::placeGrids(float ox, float oy, float w, float h)
{
    grids_.clear();
    gridBox_ = {};
    if (fitPending_) return;
    // In map units, at the fit's proportions: laid out again only when the
    // fit, the UI scale or the pages' box changes.
    const heatview::Transform fit = heatview::fit(layout_, w, h, opt_.fill);
    const float fs = ImGui::GetFontSize();
    const std::array<float, 12> key{fit.scale, fit.scaleY, fit.panX, fit.panY, ox, oy, fs,
                                    static_cast<float>(layout_.pages),
                                    static_cast<float>(static_cast<int>(layout_.pagesIn)), layout_.width,
                                    layout_.pagesX, layout_.bottomUp ? 1.0f : 0.0f};
    if (key != gridKey_) {
        gridKey_ = key;
        gridsMap_ = heatview::layoutMagGridsOnMap(layout_, fit, ox, oy, fs);
    }
    // On the cells the CPU's zero page and stack reach now (refresh()).
    heatview::aimMagGrids(gridsMap_, machine_.zpPhys, machine_.stackPhys);
    // The box on screen: the drawing is clipped to it (a belt — the layout
    // never leaves it).
    if (layout_.pagesIn != heatview::Layout::Pages::None) {
        const float inset = 3.0f * xf_.scaleY / std::max(fit.scaleY, 1e-3f);
        const float x0 = ox + xf_.toScreenX(layout_.pagesX), y0 = oy + xf_.toScreenY(layout_.pagesY);
        gridBox_ = {x0, y0 + inset, x0 + layout_.pagesW * xf_.scale, y0 + layout_.pagesH * xf_.scaleY - inset};
    }
    // Through this frame's transform; a grid off the view, or drawn smaller
    // than a readable cell, is left out (it is still in the minimap).
    const float least = static_cast<float>(heatview::magMetrics(fs).minCell) - 0.5f;
    for (const MagGrid& g : gridsMap_) {
        const MagGrid s = heatview::magGridToScreen(g, xf_, ox, oy);
        if (s.x1 < ox || s.x0 > ox + w || s.y1 < oy || s.y0 > oy + h) continue;
        if (std::min(s.cellW, s.cellH) < least || gridPlane(s) < 0) continue;
        grids_.push_back(s);
    }
}

int MemoryHeatmap_ImGui::gridPlane(const MagGrid& g) const
{
    if (g.kind == MagGrid::Io) return HeatData::kRom;
    if (!HeatData::isAux(machine_.zpPlane)) return HeatData::kMain;
    // ALTZP on: the aux bank the AUX column shows (the CPU's, unless the
    // View popup pinned another RamWorks bank there); AUX hidden, the CPU's.
    for (const Column& c : columns_)
        if (HeatData::isAux(c.plane)) return c.plane;
    return machine_.zpPlane;
}

bool MemoryHeatmap_ImGui::gridHit(float x, float y, int& plane, uint16_t& phys) const
{
    std::size_t which = 0;
    int index = 0;
    if (!heatview::magGridHit(grids_, x, y, which, index)) return false;
    const int p = gridPlane(grids_[which]);
    if (p < 0) return false;
    plane = p;
    phys = grids_[which].address(index);
    return true;
}

bool MemoryHeatmap_ImGui::gridPointOf(int plane, uint16_t phys, float& x, float& y) const
{
    for (const MagGrid& g : grids_) {
        if (gridPlane(g) != plane || phys < g.address(0) || phys > g.address(255)) continue;
        float ax = 0, ay = 0, bx = 0, by = 0;
        heatview::magCellRect(g, phys - g.address(0), ax, ay, bx, by);
        x = (ax + bx) * 0.5f;
        y = (ay + by) * 0.5f;
        return true;
    }
    return false;
}

// ── Names ──────────────────────────────────────────────────────────────────

std::string MemoryHeatmap_ImGui::ioName(uint16_t addr) const
{
    if (addr < 0xC000 || addr >= 0xC100) return {};
    // The motherboard's, and the language card's at $C080-$C08F.
    if (addr < 0xC090) {
        const char* n = motherboardIoTip(addr, machine_.iie, machine_.iicClass);
        return n ? std::string(n) : std::string();
    }
    // $C0nX: slot n-8's sixteen, named for the card plugged there as the
    // Debugger's listing names them (listingOperandNote, DisasmListing.cpp).
    const int slot = (addr - 0xC080) >> 4;
    const std::string& card = machine_.slotCard[static_cast<std::size_t>(slot)];
    char t[96];
    if (card == "Disk II")
        std::snprintf(t, sizeof t, "Disk II slot %d: %s", slot, diskIISwitchName(addr & 0x0F));
    else if (!card.empty())
        std::snprintf(t, sizeof t, "%s, slot %d I/O, register %X", card.c_str(), slot, addr & 0x0F);
    else
        std::snprintf(t, sizeof t, "slot %d I/O, register %X (empty slot)", slot, addr & 0x0F);
    return t;
}

// ── Drawing ────────────────────────────────────────────────────────────────

void MemoryHeatmap_ImGui::drawGrids(ImDrawList* dl, const LabelFn& labelOf)
{
    if (grids_.empty()) return;
    const heatview::MagMetrics mm = heatview::magMetrics(ImGui::GetFontSize());
    ImFont* font = ImGui::GetFont();
    const float pulse = 0.65f + 0.35f * std::sin(static_cast<float>(ImGui::GetTime()) * 5.0f);
    dl->PushClipRect(ImVec2(gridBox_[0], gridBox_[1]), ImVec2(gridBox_[2], gridBox_[3]), true);
    for (const MagGrid& g : grids_) {
        const int plane = gridPlane(g);
        const Column* col = plane < 0 ? nullptr : sourceOf(plane);
        if (!col) continue;
        const uint16_t base = g.address(0);
        const uint32_t lo = static_cast<uint32_t>(heatview::firstRow(plane)) << 8;
        if (col->cells.size() < base + 256u - lo) continue;   // not painted yet
        const float sideW = 16.0f * g.cellW, sideH = 16.0f * g.cellH;
        const bool here = hovered_ && hoverPlane_ == plane && hoverPhys_ >= base && hoverPhys_ <= base + 0xFF;
        const int hoverIndex = here ? hoverPhys_ - base : -1;
        const bool cpuStack = g.kind == MagGrid::Stack && plane == machine_.zpPlane;

        // The caption, as the column titles: the page, then for the zero
        // page and the stack the bank (main / aux / aux bank N), and SP.
        std::string caption = "I/O  $C000-$C0FF";
        if (g.kind != MagGrid::Io) {
            std::string bank = "main";
            if (HeatData::isAux(plane))
                bank = machine_.auxBanks > 1 ? "aux bank " + std::to_string(plane - HeatData::kAux0) : "aux";
            caption = std::string(g.kind == MagGrid::ZeroPage ? "Zero page  " : "Stack  ") + bank;
            if (cpuStack) {
                char sp[16];
                std::snprintf(sp, sizeof sp, "  SP=$%02X", machine_.sp);
                caption += sp;
            }
        }
        dl->AddText(font, mm.captionFont, ImVec2(g.x0 + 1.0f, g.y0 + 1.0f), here ? kTickLit : kCaption,
                    caption.c_str());
        {   // a click on the caption shows this page alone (titleAt)
            const ImVec2 cs = font->CalcTextSizeA(mm.captionFont, FLT_MAX, 0.0f, caption.c_str());
            titleHits_.push_back({ShowIo + static_cast<int>(g.kind), g.x0, g.y0, std::min(g.x1, g.x0 + cs.x + 2.0f),
                                  g.y0 + cs.y + 2.0f});
        }

        // Ticks, always: $00..$F0 down the gutter (every row when the text
        // fits a row, else every other, else every fourth), +0..+F across
        // when the layout kept their row (the bare digit when "+F" is wider
        // than a cell, every other one when even that is); the hovered
        // byte's row and column lit.
        const int rowStep = g.cellH >= mm.tickFont ? 1 : 2.0f * g.cellH >= mm.tickFont ? 2 : 4;
        for (int r = 0; r < 16; r += rowStep) {
            char t[8];
            std::snprintf(t, sizeof t, "$%X0", r);
            const float tw = font->CalcTextSizeA(mm.tickFont, FLT_MAX, 0.0f, t).x;
            const bool lit = hoverIndex >= 0 && (hoverIndex >> 4) == r;
            dl->AddText(font, mm.tickFont,
                        ImVec2(g.cellX - tw - 4.0f, g.cellY + r * g.cellH + (g.cellH - mm.tickFont) * 0.5f),
                        lit ? kTickLit : kTick, t);
        }
        if (g.topTicks) {
            const bool plus = font->CalcTextSizeA(mm.tickFont, FLT_MAX, 0.0f, "+F").x <= g.cellW;
            const int colStep = plus || font->CalcTextSizeA(mm.tickFont, FLT_MAX, 0.0f, "F").x <= g.cellW ? 1 : 2;
            for (int j = 0; j < 16; j += colStep) {
                char t[4];
                std::snprintf(t, sizeof t, "+%X", j);
                const char* text = plus ? t : t + 1;
                const float tw = font->CalcTextSizeA(mm.tickFont, FLT_MAX, 0.0f, text).x;
                const bool lit = hoverIndex >= 0 && (hoverIndex & 0x0F) == j;
                dl->AddText(font, mm.tickFont,
                            ImVec2(g.cellX + j * g.cellW + (g.cellW - tw) * 0.5f, g.cellY - mm.tickFont - 2.0f),
                            lit ? kTickLit : kTick, text);
            }
        }

        // The cells on the canvas colour, so the seams read as hairlines
        // (from 6 px in that direction), in a 1 px frame. Each is lit as the
        // map lights its byte, lifted for the grid (liftForGrid: a visible
        // base, a floor under every access).
        dl->AddRectFilled(ImVec2(g.cellX, g.cellY), ImVec2(g.cellX + sideW, g.cellY + sideH), kCellGap);
        const float seamX = g.cellW >= 6.0f ? 1.0f : 0.0f, seamY = g.cellH >= 6.0f ? 1.0f : 0.0f;
        // Zoomed in until a value fits, each cell shows its byte as the map's
        // own cells do (no value on the I/O page: a read would be a switch).
        const bool values = plane != HeatData::kRom && valueFits(g.cellW - seamX, g.cellH - seamY);
        // The zero page's symbols, cached (looked up again each second:
        // symbols may be loaded meanwhile).
        const bool zpLabels = g.kind == MagGrid::ZeroPage && opt_.labels && labelOf;
        if (zpLabels && (zpLabelPlane_ != plane || --zpLabelAge_ <= 0)) {
            zpLabelPlane_ = plane;
            zpLabelAge_ = 60;
            for (int i = 0; i < 256; ++i) {
                const DebugAddress at = HeatData::cpuAddress(plane, static_cast<uint16_t>(i));
                zpLabels_[static_cast<std::size_t>(i)] = labelOf(at.addr, at.bank);
            }
        }
        // In a large cell (a page shown alone): the zero page's symbol over
        // its value, the I/O switch's short name (no value: a read flips it).
        const float tf = std::floor(ImGui::GetFontSize() * 0.72f);
        const float fsz = ImGui::GetFontSize();
        const bool names = g.cellW - seamX >= fsz * 3.0f && g.cellH - seamY >= fsz * 1.2f;
        const bool symbols = zpLabels && values && g.cellW - seamX >= fsz * 3.0f && g.cellH - seamY >= fsz + tf + 4.0f;
        const float cellMin = std::min(g.cellW, g.cellH);
        const float tag = std::min(6.0f, cellMin * 0.5f);
        for (int i = 0; i < 256; ++i) {
            float ax = 0, ay = 0, bx = 0, by = 0;
            heatview::magCellRect(g, i, ax, ay, bx, by);
            const heatview::HeatCell lifted = heatview::liftForGrid(col->cells[base + static_cast<uint32_t>(i) - lo]);
            const uint32_t px = heatview::compose(lifted, opt_.style);
            const float cw = bx - seamX - ax, ch = by - seamY - ay;
            dl->AddRectFilled(ImVec2(ax, ay), ImVec2(ax + cw, ay + ch), px | 0xFF000000u);
            const int lum = static_cast<int>((px & 0xFF) * 3 + ((px >> 8) & 0xFF) * 6 + ((px >> 16) & 0xFF)) / 10;
            const ImU32 ink = lum > 140 ? IM_COL32(10, 10, 14, 235) : IM_COL32(226, 230, 240, 200);
            const std::string* label = zpLabels ? &zpLabels_[static_cast<std::size_t>(i)] : nullptr;
            if (label && !label->empty() && cellMin >= 6.0f)   // the map's corner tag
                dl->AddTriangleFilled(ImVec2(ax, ay), ImVec2(ax + tag, ay), ImVec2(ax, ay + tag), kLabelTag);
            if (symbols && label && !label->empty()) {
                dl->PushClipRect(ImVec2(ax + 1.0f, ay), ImVec2(ax + cw - 1.0f, ay + ch), true);
                const ImVec2 ls = font->CalcTextSizeA(tf, FLT_MAX, 0.0f, label->c_str());
                dl->AddText(font, tf, ImVec2(ax + std::max(2.0f, (cw - ls.x) * 0.5f), ay + 2.0f), ink, label->c_str());
                dl->PopClipRect();
                drawCellValue(dl, ax, ay + tf + 2.0f, cw, ch - tf - 2.0f, px, col->values[base + static_cast<std::size_t>(i)]);
            } else if (values && col->values.size() > base + static_cast<std::size_t>(i)) {
                drawCellValue(dl, ax, ay, cw, ch, px, col->values[base + static_cast<std::size_t>(i)]);
            } else if (names && g.kind == MagGrid::Io) {
                const std::string n = shortIoName(base + static_cast<uint16_t>(i));
                if (!n.empty()) {
                    dl->PushClipRect(ImVec2(ax + 1.0f, ay), ImVec2(ax + cw - 1.0f, ay + ch), true);
                    const ImVec2 ns = font->CalcTextSizeA(tf, FLT_MAX, 0.0f, n.c_str());
                    dl->AddText(font, tf, ImVec2(ax + std::max(2.0f, (cw - ns.x) * 0.5f), ay + (ch - ns.y) * 0.5f), ink,
                                n.c_str());
                    dl->PopClipRect();
                }
            }
        }
        dl->AddRect(ImVec2(g.cellX - 1.0f, g.cellY - 1.0f), ImVec2(g.cellX + sideW, g.cellY + sideH), kFrame);

        // The range, then the stack pointer (the first free byte, $0100 +
        // SP: the 6502 stores, then decrements — in the bank the CPU uses
        // now only), the selection and the pointer, each outlined OUTSIDE
        // its cell with a dark halo.
        if (ranged_ && selPlane_ == plane)
            for (int i = 0; i < 256; ++i) {
                const int a = base + i;
                if (a < rangeLo_ || a > rangeHi_) continue;
                float ax = 0, ay = 0, bx = 0, by = 0;
                heatview::magCellRect(g, i, ax, ay, bx, by);
                dl->AddRectFilled(ImVec2(ax, ay), ImVec2(bx - seamX, by - seamY), IM_COL32(255, 210, 64, 80));
            }
        float ax = 0, ay = 0, bx = 0, by = 0;
        if (cpuStack) {
            heatview::magCellRect(g, machine_.sp, ax, ay, bx, by);
            outlineCell(dl, ax, ay, bx - seamX, by - seamY, kSpMark);
        }
        if (selected_ && selPlane_ == plane && selPhys_ >= base && selPhys_ <= base + 0xFF) {
            heatview::magCellRect(g, selPhys_ - base, ax, ay, bx, by);
            outlineCell(dl, ax, ay, bx - seamX, by - seamY, IM_COL32(255, 210, 64, static_cast<int>(255 * pulse)));
        }
        if (hoverIndex >= 0) {
            heatview::magCellRect(g, hoverIndex, ax, ay, bx, by);
            outlineCell(dl, ax, ay, bx - seamX, by - seamY, IM_COL32(255, 255, 255, 245));
        }
    }
    dl->PopClipRect();
}

bool MemoryHeatmap_ImGui::gridScreenRect(std::size_t i, float& x0, float& y0, float& x1, float& y1) const
{
    if (i >= grids_.size()) return false;
    x0 = grids_[i].x0; y0 = grids_[i].y0; x1 = grids_[i].x1; y1 = grids_[i].y1;
    return true;
}

void MemoryHeatmap_ImGui::drawGridTooltip(const LabelFn& labelOf)
{
    if (panning_ || rangeDragging_ || ImGui::IsPopupOpen("##heatmenu")) return;
    const DebugAddress at = HeatData::cpuAddress(hoverPlane_, hoverPhys_);
    ImGui::BeginTooltip();
    ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.36f, 1.0f), "$%04X", at.addr);
    ImGui::SameLine();
    ImGui::TextDisabled("%s", heatview::planeTitle(hoverPlane_, machine_.auxBanks).c_str());
    const bool io = hoverPlane_ == HeatData::kRom;
    if (io) {
        const std::string name = ioName(hoverPhys_);
        if (!name.empty()) ImGui::TextUnformatted(name.c_str());
        else ImGui::TextDisabled("no name for this address");
    } else {
        if (labelOf) {
            const std::string label = labelOf(at.addr, at.bank);
            if (!label.empty()) ImGui::TextColored(ImVec4(0.55f, 0.85f, 1.0f, 1.0f), "%s", label.c_str());
        }
        if (hoverPlane_ == machine_.zpPlane && hoverPhys_ == machine_.stackPhys + machine_.sp)
            ImGui::TextColored(ImVec4(0.47f, 0.86f, 1.0f, 1.0f), "SP = $%02X: the first free byte", machine_.sp);
        ImGui::Text("value $%02X", valueOf(hoverPlane_, hoverPhys_));
    }
    ImGui::EndTooltip();
}

}  // namespace pom2
