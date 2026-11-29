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

// Memory Heatmap, what is shown: six independent choices — the columns
// MAIN, AUX, ROM & I/O and the magnified pages I/O, zero page, stack — any
// combination, the last one shown refusing to go. What is ticked fills the
// window (heatview::layoutFor): the columns side by side as always; the pages
// under the ROM & I/O column, in a column of their own when it is hidden, or
// over the whole canvas when no column is shown.
//
// Chosen from the toolbar's six chips or the View popup; a click on a
// column's title or a grid's caption shows it ALONE (a solo), and the same
// click again brings back what was ticked before. A solo is not saved: the
// options text keeps the choice it will restore.
//
// The pages read their bytes from the column that holds them, or, when that
// column is hidden, from a page source: the same copy, made for them alone
// (refresh(), pageCols_), and frozen with the rest.

#include "MemoryHeatmap_ImGui.h"

#include "imgui.h"

#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {

using heatview::MagGrid;

bool& MemoryHeatmap_ImGui::showFlag(int item)
{
    switch (item) {
    case ShowMain: return opt_.showMain;
    case ShowAux: return opt_.showAux;
    case ShowRom: return opt_.showRom;
    case ShowIo: return opt_.showIo;
    case ShowZp: return opt_.showZp;
    default: return opt_.showStack;
    }
}

bool MemoryHeatmap_ImGui::shown(int item) const
{
    switch (item) {
    case ShowMain: return opt_.showMain;
    case ShowAux: return opt_.showAux;
    case ShowRom: return opt_.showRom;
    case ShowIo: return opt_.showIo;
    case ShowZp: return opt_.showZp;
    default: return opt_.showStack;
    }
}

int MemoryHeatmap_ImGui::shownCount() const
{
    int n = 0;
    for (int i = 0; i < kShowItems; ++i) n += shown(i) ? 1 : 0;
    return n;
}

void MemoryHeatmap_ImGui::toggleShow(int item)
{
    bool& f = showFlag(item);
    if (f && shownCount() <= 1) {
        say("At least one bank or page stays shown.");
        return;
    }
    f = !f;
    soloSaved_ = false;   // the choice made by hand is the one now
    soloItem_ = -1;
}

void MemoryHeatmap_ImGui::solo(int item)
{
    if (item < 0 || item >= kShowItems) return;
    if (soloSaved_ && soloItem_ == item) {   // again: what was there before
        for (int i = 0; i < kShowItems; ++i) showFlag(i) = soloShown_[static_cast<std::size_t>(i)];
        soloSaved_ = false;
        soloItem_ = -1;
        return;
    }
    if (!soloSaved_)
        for (int i = 0; i < kShowItems; ++i) soloShown_[static_cast<std::size_t>(i)] = shown(i);
    soloSaved_ = true;
    soloItem_ = item;
    for (int i = 0; i < kShowItems; ++i) showFlag(i) = i == item;
}

std::string MemoryHeatmap_ImGui::optionsText() const
{
    if (!soloSaved_) return heatview::optionsText(opt_);
    heatview::Options o = opt_;
    o.showMain = soloShown_[ShowMain];
    o.showAux = soloShown_[ShowAux];
    o.showRom = soloShown_[ShowRom];
    o.showIo = soloShown_[ShowIo];
    o.showZp = soloShown_[ShowZp];
    o.showStack = soloShown_[ShowStack];
    return heatview::optionsText(o);
}

int MemoryHeatmap_ImGui::titleAt(float x, float y) const
{
    for (const TitleHit& t : titleHits_)
        if (x >= t.x0 && x < t.x1 && y >= t.y0 && y < t.y1) return t.item;
    return -1;
}

bool MemoryHeatmap_ImGui::titleRect(int item, float& x0, float& y0, float& x1, float& y1) const
{
    for (const TitleHit& t : titleHits_)
        if (t.item == item) {
            x0 = t.x0; y0 = t.y0; x1 = t.x1; y1 = t.y1;
            return true;
        }
    return false;
}

// ── The pages' sources ─────────────────────────────────────────────────────

std::vector<int> MemoryHeatmap_ImGui::pagePlanes() const
{
    std::vector<int> v;
    auto need = [&](int plane) {
        if (plane < 0 || columnOf(plane)) return;
        for (int p : v)
            if (p == plane) return;
        v.push_back(plane);
    };
    if (opt_.showIo) {
        MagGrid g;
        g.kind = MagGrid::Io;
        need(gridPlane(g));
    }
    if (opt_.showZp || opt_.showStack) {
        MagGrid g;
        g.kind = MagGrid::ZeroPage;
        need(gridPlane(g));
    }
    return v;
}

const MemoryHeatmap_ImGui::Column* MemoryHeatmap_ImGui::sourceOf(int plane) const
{
    if (const Column* c = columnOf(plane)) return c;
    for (const Column& c : pageCols_)
        if (c.plane == plane) return &c;
    return nullptr;
}

bool MemoryHeatmap_ImGui::gridWorldPoint(int plane, uint16_t phys, float& cx, float& cy) const
{
    for (const MagGrid& g : gridsMap_) {
        if (gridPlane(g) != plane || phys < g.address(0) || phys > g.address(255)) continue;
        float ax = 0, ay = 0, bx = 0, by = 0;
        heatview::magCellRect(g, phys - g.address(0), ax, ay, bx, by);
        cx = (ax + bx) * 0.5f;
        cy = (ay + by) * 0.5f;
        return true;
    }
    return false;
}

bool MemoryHeatmap_ImGui::isShown(int plane, uint16_t phys) const
{
    float cx = 0, cy = 0;
    return columnOf(plane) || gridWorldPoint(plane, phys, cx, cy);
}

std::string MemoryHeatmap_ImGui::shortIoName(uint16_t addr) const
{
    // The action, without its explanation: "PAGE2 on (page 2)" -> "PAGE2
    // on", "Disk II slot 6: motor on" -> "motor on"; nothing for a register
    // POM2 has no name for (a bare "slot n I/O, register X").
    std::string n = ioName(addr);
    if (n.rfind("slot ", 0) == 0 || n.find(", slot ") != std::string::npos) return {};
    if (const std::size_t colon = n.find(": "); colon != std::string::npos && n.rfind("LC:", 0) != 0)
        n = n.substr(colon + 2);
    if (const std::size_t paren = n.find(" ("); paren != std::string::npos) n.resize(paren);
    return n;
}

}  // namespace pom2
