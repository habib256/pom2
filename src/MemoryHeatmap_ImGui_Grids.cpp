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

// Memory Heatmap, the magnified grids. The ROM & I/O column has nothing
// below $C000, and at the overview the three pages a demo coder watches most
// are one row of pixels each: the I/O page ($C000-$C0FF, the soft switches
// and every card's $C0nX registers), the zero page and the stack. So the
// empty box holds them, 16 x 16, a cell a byte — as PART OF THE MAP:
//
//   * WHERE: laid out once in map units (heatview::layoutMagGridsOnMap,
//     GL-free, pinned by the `memory_heatmap` test) at the fit transform's
//     proportions — so at the fit the cells are square and on whole pixels —
//     and again only when the fit changes (a resize, a column shown or
//     hidden, the UI scale), never on a zoom. Then drawn through the view's
//     transform like every byte: they zoom (a zoom on them makes the cells
//     large, with the byte's value in each once it fits, as on the map), pan
//     and clip with the map, and the minimap draws them in their place.
//   * WHICH: the I/O page first; the zero page, then the stack, while their
//     cells stay readable at the fit; a grid whose cells are drawn smaller
//     than that on screen is skipped.
//   * WHAT: each cell is the map's own colour for that byte (heatview::
//     compose over the column's cells, so the mode, the fade, the four
//     kinds' filters and a frozen picture all hold). The zero page and the
//     stack are those of the bank the CPU addresses now (ALTZP, read through
//     Memory::debugBank under the lock in refresh()); in aux, the bank the
//     AUX column shows (RamWorks). Their plane must be a drawn column: with
//     MAIN (or AUX) hidden, that grid is not drawn.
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

constexpr ImU32 kCaption  = IM_COL32(200, 206, 222, 220);
constexpr ImU32 kTick     = IM_COL32(128, 134, 150, 255);
constexpr ImU32 kTickLit  = IM_COL32(255, 255, 255, 255);
constexpr ImU32 kCellGap  = IM_COL32(13, 14, 17, 255);    // the map's canvas
constexpr ImU32 kSpMark   = IM_COL32(120, 220, 255, 255);
constexpr ImU32 kLabelTag = IM_COL32(120, 190, 255, 235);

}  // namespace

// ── Where ──────────────────────────────────────────────────────────────────

void MemoryHeatmap_ImGui::placeGrids(float ox, float oy, float w, float h)
{
    grids_.clear();
    if (fitPending_) return;
    // In map units, at the fit's proportions: laid out again only when the
    // fit (or the UI scale, or whether a RAM column is drawn) changes.
    const heatview::Transform fit = heatview::fit(layout_, w, h, opt_.fill);
    bool ram = false;
    for (const Column& c : columns_) ram = ram || c.plane != HeatData::kRom;
    const float fs = ImGui::GetFontSize();
    const std::array<float, 10> key{fit.scale, fit.scaleY, fit.panX, fit.panY, ox, oy, fs, ram ? 3.0f : 1.0f,
                                    layout_.width, layout_.bottomUp ? 1.0f : 0.0f};
    if (key != gridKey_) {
        gridKey_ = key;
        gridsMap_ = heatview::layoutMagGridsOnMap(layout_, fit, ox, oy, fs, ram ? 3 : 1);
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
    if (g.kind == MagGrid::Io) return columnOf(HeatData::kRom) ? HeatData::kRom : -1;
    if (!HeatData::isAux(machine_.zpPlane)) return columnOf(HeatData::kMain) ? HeatData::kMain : -1;
    // ALTZP on: the aux bank the AUX column shows (the CPU's, unless the
    // View popup pinned another RamWorks bank there).
    for (const Column& c : columns_)
        if (HeatData::isAux(c.plane)) return c.plane;
    return -1;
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
        const char* n = motherboardIoName(addr, machine_.iicClass);
        return n ? std::string(n) : std::string();
    }
    // $C0nX: slot n-8's sixteen, named for the card plugged there as the
    // Debugger's listing names them (Debugger_ImGui::operandNote).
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
    for (const MagGrid& g : grids_) {
        const int plane = gridPlane(g);
        const Column* col = plane < 0 ? nullptr : columnOf(plane);
        if (!col) continue;
        const uint16_t base = g.address(0);
        const uint32_t lo = static_cast<uint32_t>(heatview::firstRow(plane)) << 8;
        if (col->cells.size() < base + 256u - lo) continue;   // not painted yet
        const float sideW = 16.0f * g.cellW, sideH = 16.0f * g.cellH;
        const bool here = hovered_ && hoverPlane_ == plane && hoverPhys_ >= base && hoverPhys_ <= base + 0xFF;
        const int hoverIndex = here ? hoverPhys_ - base : -1;

        // The caption: which page, and for the zero page and the stack, in
        // which bank (main / aux, the RamWorks bank).
        std::string caption = "I/O $C000-$C0FF";
        if (g.kind != MagGrid::Io) {
            std::string bank = "main";
            if (HeatData::isAux(plane))
                bank = machine_.auxBanks > 1 ? "aux bank " + std::to_string(plane - HeatData::kAux0) : "aux";
            caption = std::string(g.kind == MagGrid::ZeroPage ? "Zero page" : "Stack") + " \xe2\x80\x94 " + bank;
        }
        dl->PushClipRect(ImVec2(g.x0, g.y0), ImVec2(g.x1, g.y1), true);
        dl->AddText(font, mm.captionFont, ImVec2(g.x0 + 1.0f, g.y0 + 1.0f), here ? kTickLit : kCaption,
                    caption.c_str());

        // Ticks: +0..F across (the bare digit when "+F" is wider than a
        // cell), $x0 down; the hovered byte's row and column lit.
        if (g.ticks) {
            for (int j = 0; j < 16; ++j) {
                char t[4];
                std::snprintf(t, sizeof t, "+%X", j);
                const char* text = font->CalcTextSizeA(mm.tickFont, FLT_MAX, 0.0f, t).x <= g.cellW ? t : t + 1;
                const float tw = font->CalcTextSizeA(mm.tickFont, FLT_MAX, 0.0f, text).x;
                const bool lit = hoverIndex >= 0 && (hoverIndex & 0x0F) == j;
                dl->AddText(font, mm.tickFont, ImVec2(g.cellX + j * g.cellW + (g.cellW - tw) * 0.5f, g.cellY - mm.tickH),
                            lit ? kTickLit : kTick, text);
            }
            for (int r = 0; r < 16; ++r) {
                char t[8];
                std::snprintf(t, sizeof t, "$%X0", r);
                const float tw = font->CalcTextSizeA(mm.tickFont, FLT_MAX, 0.0f, t).x;
                const bool lit = hoverIndex >= 0 && (hoverIndex >> 4) == r;
                dl->AddText(font, mm.tickFont,
                            ImVec2(g.cellX - tw - 3.0f, g.cellY + r * g.cellH + (g.cellH - mm.tickFont) * 0.5f),
                            lit ? kTickLit : kTick, t);
            }
        }
        dl->PopClipRect();

        // The cells, lit as the map lights each byte; a one-pixel seam
        // between them once they are large enough to spare it.
        dl->AddRectFilled(ImVec2(g.cellX - 1.0f, g.cellY - 1.0f), ImVec2(g.cellX + sideW + 1.0f, g.cellY + sideH + 1.0f),
                          kCellGap);
        const float cellMin = std::min(g.cellW, g.cellH);
        const float seam = cellMin >= 8.0f ? 1.0f : 0.0f;
        // Zoomed in until a value fits, each cell shows its byte as the map's
        // own cells do (no value on the I/O page: a read would be a switch).
        const bool values = plane != HeatData::kRom && valueFits(g.cellW - seam, g.cellH - seam);
        for (int i = 0; i < 256; ++i) {
            float ax = 0, ay = 0, bx = 0, by = 0;
            heatview::magCellRect(g, i, ax, ay, bx, by);
            const uint32_t px = heatview::compose(col->cells[base + static_cast<uint32_t>(i) - lo], opt_.style);
            dl->AddRectFilled(ImVec2(ax, ay), ImVec2(bx - seam, by - seam), px | 0xFF000000u);
            if (values && col->values.size() > base + static_cast<std::size_t>(i))
                drawCellValue(dl, ax, ay, bx - seam - ax, by - seam - ay, px, col->values[base + static_cast<std::size_t>(i)]);
        }

        // The zero page's labels: the map's corner tag on each labelled byte.
        if (g.kind == MagGrid::ZeroPage && opt_.labels && labelOf && cellMin >= 8.0f) {
            if (zpLabelPlane_ != plane || --zpLabelAge_ <= 0) {
                zpLabelPlane_ = plane;
                zpLabelAge_ = 60;   // symbols may be loaded meanwhile
                for (int i = 0; i < 256; ++i) {
                    const DebugAddress at = HeatData::cpuAddress(plane, static_cast<uint16_t>(i));
                    zpLabelled_[static_cast<std::size_t>(i)] = !labelOf(at.addr, at.bank).empty();
                }
            }
            const float t = std::min(6.0f, cellMin * 0.4f);
            for (int i = 0; i < 256; ++i) {
                if (!zpLabelled_[static_cast<std::size_t>(i)]) continue;
                float ax = 0, ay = 0, bx = 0, by = 0;
                heatview::magCellRect(g, i, ax, ay, bx, by);
                dl->AddTriangleFilled(ImVec2(ax, ay), ImVec2(ax + t, ay), ImVec2(ax, ay + t), kLabelTag);
            }
        }

        // The stack pointer: the first free byte, $0100 + SP (the 6502
        // stores, then decrements) — in the bank the CPU uses now only.
        if (g.kind == MagGrid::Stack && plane == machine_.zpPlane) {
            float ax = 0, ay = 0, bx = 0, by = 0;
            heatview::magCellRect(g, machine_.sp, ax, ay, bx, by);
            dl->AddRect(ImVec2(ax - 0.5f, ay - 0.5f), ImVec2(bx - seam + 0.5f, by - seam + 0.5f), kSpMark, 0.0f, 0, 1.5f);
            const float t = std::max(3.0f, std::min(cellMin * 0.35f, 10.0f)), cy = (ay + by - seam) * 0.5f;
            dl->AddTriangleFilled(ImVec2(ax + 1.0f, cy - t * 0.6f), ImVec2(ax + 1.0f + t, cy),
                                  ImVec2(ax + 1.0f, cy + t * 0.6f), kSpMark);
        }

        // The range, the selection, the pointer — as on the map.
        if (ranged_ && selPlane_ == plane)
            for (int i = 0; i < 256; ++i) {
                const int a = base + i;
                if (a < rangeLo_ || a > rangeHi_) continue;
                float ax = 0, ay = 0, bx = 0, by = 0;
                heatview::magCellRect(g, i, ax, ay, bx, by);
                dl->AddRectFilled(ImVec2(ax, ay), ImVec2(bx - seam, by - seam), IM_COL32(255, 210, 64, 64));
            }
        if (selected_ && selPlane_ == plane && selPhys_ >= base && selPhys_ <= base + 0xFF) {
            float ax = 0, ay = 0, bx = 0, by = 0;
            heatview::magCellRect(g, selPhys_ - base, ax, ay, bx, by);
            dl->AddRect(ImVec2(ax - 1.5f, ay - 1.5f), ImVec2(bx + 1.5f - seam, by + 1.5f - seam),
                        IM_COL32(255, 210, 64, static_cast<int>(255 * pulse)), 0.0f, 0, 2.0f);
        }
        if (hoverIndex >= 0) {
            float ax = 0, ay = 0, bx = 0, by = 0;
            heatview::magCellRect(g, hoverIndex, ax, ay, bx, by);
            dl->AddRect(ImVec2(ax - 1.0f, ay - 1.0f), ImVec2(bx + 1.0f - seam, by + 1.0f - seam),
                        IM_COL32(255, 255, 255, 235), 0.0f, 0, 1.5f);
        }
    }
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
        if (hoverPlane_ == machine_.zpPlane && hoverPhys_ == 0x0100u + machine_.sp)
            ImGui::TextColored(ImVec4(0.47f, 0.86f, 1.0f, 1.0f), "SP = $%02X: the first free byte", machine_.sp);
        ImGui::Text("value $%02X", valueOf(hoverPlane_, hoverPhys_));
    }
    ImGui::EndTooltip();
}

}  // namespace pom2
