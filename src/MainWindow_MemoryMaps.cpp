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

#include "MainWindow.h"
#include "DebugCoordinator.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "M6502.h"
#include "Memory.h"
#include "memoryviewer/MemoryViewer_ImGui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace {
using pom2::DebugCoordinator;
using Bank = pom2::DebugBank;
enum Layer { Read, Write, Regions };

struct Ink { ImU32 color; const char* name; };
constexpr Ink mainRam{IM_COL32(69, 169, 162, 255), "Main RAM"};
constexpr Ink auxRam{IM_COL32(112, 149, 231, 255), "Auxiliary RAM"};
constexpr Ink language{IM_COL32(202, 132, 218, 255), "Language card"};
constexpr Ink rom{IM_COL32(236, 177, 100, 255), "ROM"};
constexpr Ink slotRom{IM_COL32(162, 144, 226, 255), "Slot"};
constexpr Ink io{IM_COL32(233, 128, 132, 255), "I/O"};
constexpr Ink ignored{IM_COL32(95, 98, 111, 255), "Ignored"};
constexpr Ink flat{IM_COL32(150, 164, 174, 255), "Flat memory"};

Ink bankInk(Bank bank)
{
    switch (bank.kind) {
    case Bank::Main: return mainRam;
    case Bank::Aux:
    case Bank::AuxA15: return auxRam;   // the Premium SoftCard //e's flip lands in aux RAM
    case Bank::Language: return language;
    case Bank::AuxLanguage: return {IM_COL32(138, 125, 216, 255), "Aux language card"};
    case Bank::Rom: return rom;
    case Bank::Slot: return slotRom;
    case Bank::Io: return io;
    case Bank::Ignored: return ignored;
    default: return flat;
    }
}

std::string bankTitle(Bank bank)
{
    switch (bank.kind) {
    case Bank::Aux: return "AUX " + std::to_string(bank.index);
    case Bank::AuxA15: return "AUX " + std::to_string(bank.index) + ", A15 inverted";
    case Bank::Language:
    case Bank::AuxLanguage: {
        const auto prefix = bank.kind == Bank::Language ? std::string("LC") :
            "AUX " + std::to_string(bank.index) + " LC";
        return prefix + (bank.segment ? " bank " + std::to_string(bank.segment) : " shared");
    }
    case Bank::Rom: return "ROM " + std::to_string(bank.index);
    case Bank::Slot: return "Slot " + std::to_string(bank.index);
    default: return bankInk(bank).name;
    }
}

struct Page {
    Bank read, write;
    Ink region;
};

struct Map {
    std::array<Page, 256> pages;
    uint16_t pc, stack;
    std::array<uint16_t, 3> vectors;
    std::array<bool, 8> disks{};
};

Ink regionAt(int page, bool diskRom)
{
    if (page == 0) return {IM_COL32(220, 196, 128, 255), "Zero page"};
    if (page == 1) return {io.color, "Stack"};
    if (page >= 4 && page < 12)
        return {IM_COL32(140, 202, 157, 255), page < 8 ? "Text 1" : "Text 2"};
    if (page >= 0x20 && page < 0x60)
        return {IM_COL32(114, 181, 220, 255), page < 0x40 ? "HGR 1" : "HGR 2"};
    if (page == 0xc0) return io;
    if (diskRom) return {slotRom.color, "Disk II PROM"};
    if (page >= 0xc1 && page < 0xd0)
        return {slotRom.color, page < 0xc8 ? "Slot ROM area" : "Expansion ROM area"};
    if (page >= 0xd0) return {rom.color, page < 0xf8 ? "Applesoft area" : "Monitor area"};
    return {mainRam.color, "User RAM"};
}

Map snapshot(EmulationController& controller)
{
    Map map;
    auto state = controller.lockState();
    auto& mem = state.memory();
    map.pc = state.cpu().getProgramCounter();
    map.stack = 0x100 + state.cpu().getStackPointer();
    for (int slot = 1; slot <= 7; ++slot)
        map.disks[slot] = dynamic_cast<const DiskIICard*>(mem.slotBus().peripheral(slot)) != nullptr;
    for (int p = 0; p < 256; ++p) {
        const auto addr = static_cast<uint16_t>(p << 8);
        Page& page = map.pages[p];
        page.read = mem.debugBank(addr);
        page.write = mem.debugBank(addr, true);
        page.region = regionAt(p, p >= 0xc1 && p <= 0xc7 && map.disks[p - 0xc0]);
        if (page.region.color == mainRam.color) {
            // The cells the CPU reads there. Under the Premium SoftCard //e's
            // A15 flip (AuxA15) that is aux RAM at addr ^ $8000 — or the aux
            // language card, for $60-$7F — not aux[addr] and not main RAM
            // (pom2::physicalCell; Memory::peekCpuView reads the same cell).
            // Every user-RAM page lies below $C000, where the flip is that XOR.
            bool zero = true;
            if (page.read.kind == Bank::AuxA15) {
                for (unsigned i = 0; zero && i < 256; ++i)
                    zero = mem.auxPhysicalPeek(page.read.index, static_cast<uint16_t>((addr + i) ^ 0x8000)) == 0;
            } else {
                const auto* ram = page.read.kind == Bank::Aux ? mem.auxData() : mem.data();
                zero = std::all_of(ram + addr, ram + addr + 256, [](uint8_t b) { return b == 0; });
            }
            if (zero) page.region = {IM_COL32(47, 91, 94, 255), "User RAM (zero)"};
        }
    }
    for (unsigned i = 0; i < map.vectors.size(); ++i) {
        const auto addr = static_cast<uint16_t>(0xfffa + 2*i);
        map.vectors[i] = mem.peekCpuView(addr) | (mem.peekCpuView(addr + 1) << 8);
    }
    return map;
}

Ink ink(const Page& page, int layer)
{
    if (layer == Regions) return page.region;
    return bankInk(layer == Read ? page.read : page.write);
}

void probe(const Page& page, int addr, bool grid)
{
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImGui::BeginTooltip();
    if (grid) ImGui::Text("$%04X - $%04X", addr, addr + 255);
    else ImGui::Text("$%04X", addr);
    ImGui::TextUnformatted(page.region.name);
    ImGui::Separator();
    ImGui::Text("Page read    %s", bankTitle(page.read).c_str());
    ImGui::Text("Page write   %s", bankTitle(page.write).c_str());
    ImGui::TextDisabled("Click to open in Memory Viewer");
    ImGui::EndTooltip();
}

void legend(const Map& map, int layer)
{
    std::vector<Ink> inks;
    for (const Page& page : map.pages) {
        const Ink key = ink(page, layer);
        if (std::none_of(inks.begin(), inks.end(), [&](Ink i) {
            return std::string_view(i.name) == key.name;
        })) inks.push_back(key);
    }
    const float line = ImGui::GetTextLineHeight();
    const float indent = ImGui::GetCursorPosX();
    const float right = indent + ImGui::GetContentRegionAvail().x;
    float next = indent;
    for (const Ink key : inks) {
        const float width = line + ImGui::CalcTextSize(key.name).x;
        if (next != indent && next + width <= right) ImGui::SameLine(next);
        else next = indent;
        auto p = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddCircleFilled({p.x + line*.34f, p.y + line*.5f}, line*.27f, key.color);
        ImGui::GetWindowDrawList()->AddText({p.x + line, p.y}, ImGui::GetColorU32(ImGuiCol_Text), key.name);
        ImGui::Dummy({width, line});
        next += width + line;
    }
}

void gridMap(const Map& map, int layer, DebugCoordinator& debug)
{
    const float font = ImGui::GetFontSize();
    const float gutter = ImGui::CalcTextSize("$F000").x + font*.55f;
    const float cell = std::clamp(std::floor((ImGui::GetContentRegionAvail().x-gutter)/16), 3.f, font*2.35f);
    const auto p = ImGui::GetCursorScreenPos();
    auto* dl = ImGui::GetWindowDrawList();
    const ImU32 axis = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const float x0 = p.x + gutter, y0 = p.y + font*1.4f;
    ImGui::InvisibleButton("##pages", {gutter + 16*cell, y0-p.y + 16*cell});
    const auto m = ImGui::GetMousePos();
    const bool over = ImGui::IsItemHovered() && m.x >= x0 && m.y >= y0;
    const int pointed = over ? int((m.y-y0)/cell)*16 + int((m.x-x0)/cell) : -1;
    const bool clicked = ImGui::IsItemClicked();
    for (int r = 0; r < 16; ++r) {
        char label[8];
        std::snprintf(label, sizeof label, "$%X000", r);
        if (cell >= font || !(r % 4))
            dl->AddText({p.x, y0 + (r+.5f)*cell - font*.5f}, axis, label);
        std::snprintf(label, sizeof label, "%X", r);
        if (cell >= font*.75f || !(r % 4))
            dl->AddText({x0 + (r+.5f)*cell - ImGui::CalcTextSize(label).x*.5f, p.y}, axis, label);
        for (int c = 0; c < 16; ++c) {
            const int n = 16*r+c;
            const ImVec2 a{x0+c*cell, y0+r*cell}, b{a.x+cell-1, a.y+cell-1};
            const Page& page = map.pages[n];
            dl->AddRectFilled(a, b, ink(page, layer).color, cell > 12 ? 2.f : 0.f);
            if (page.read != page.write && cell >= 8 && layer != Regions)
                dl->AddTriangleFilled({b.x-cell*.32f,b.y}, {b.x,b.y-cell*.32f}, b,
                                      ink(page, layer == Read ? Write : Read).color);
            if (cell >= font*1.65f) {
                char hex[4];
                std::snprintf(hex,sizeof hex,"%02X",n);
                const auto w = ImGui::CalcTextSize(hex);
                const auto fill = ink(page,layer).color;
                const auto fg = (fill == ignored.color || fill == IM_COL32(47,91,94,255))
                    ? IM_COL32_WHITE : IM_COL32(20,35,42,255);
                dl->AddText({a.x+(cell-w.x)*.5f,a.y+(cell-w.y)*.5f},fg,hex);
            }
            if (n == 1) dl->AddRect(a, b, IM_COL32(52,36,19,255), 2.f, 2.f);
            if (n == (map.pc >> 8)) dl->AddCircleFilled({a.x+cell*.18f,a.y+cell*.18f},
                std::max(1.5f,cell*.085f), IM_COL32(20,29,39,255));
            if (n == pointed) {
                dl->AddRect(a, b, IM_COL32_WHITE, 2.f, 2.f);
                probe(page, n << 8, true);
                if (clicked) debug.showInMemoryViewer(n << 8);
            }
        }
    }
}

void barMap(const Map& map, int layer, bool vertical, DebugCoordinator& debug)
{
    const float font = ImGui::GetFontSize();
    const float gutter = ImGui::CalcTextSize("$FFFF").x + font*.6f;
    const auto avail = ImGui::GetContentRegionAvail();
    const float length = vertical ? std::max(font*10, avail.y-font*3) : std::max(1.f,avail.x);
    const float thick = vertical ? font*2.5f : font*1.8f;
    const auto p = ImGui::GetCursorScreenPos();
    const ImVec2 a{p.x + (vertical ? gutter : 0), p.y + (vertical ? 0 : font*1.4f)};
    const auto pos = [&](float t, float cross) -> ImVec2 {
        return vertical ? ImVec2(a.x+cross,a.y+t*length) : ImVec2(a.x+t*length,a.y+cross);
    };
    ImGui::InvisibleButton("##bankbar", vertical ? ImVec2(std::max(avail.x,gutter+thick),length)
                                                  : ImVec2(length,font*1.8f+thick));
    const bool hovered = ImGui::IsItemHovered(), clicked = ImGui::IsItemClicked();
    const auto mouse = ImGui::GetMousePos();
    auto* dl = ImGui::GetWindowDrawList();
    for (int first = 0; first < 256;) {
        const Ink key = ink(map.pages[first],layer);
        const auto same = [&](const Page& page) {
            if (layer == Read) return page.read == map.pages[first].read;
            if (layer == Write) return page.write == map.pages[first].write;
            return std::string_view(key.name) == page.region.name;
        };
        int end = first + 1;
        while (end < 256 && same(map.pages[end])) ++end;
        const float t0 = first/256.f, t1 = end/256.f;
        dl->AddRectFilled(pos(t0,0),pos(t1,thick),key.color);
        dl->AddLine(pos(t0,0),pos(t0,thick),IM_COL32(22,31,43,180));
        const std::string label = layer == Regions ? key.name :
            bankTitle(layer == Read ? map.pages[first].read : map.pages[first].write);
        const float span = (t1-t0)*length;
        if (vertical && span >= font*1.3f) {
            auto where = pos((t0+t1)*.5f,thick+font*.7f);
            const bool rangeFits = span >= font*2.7f;
            const float top = where.y - font*(rangeFits ? 1.f : .5f);
            dl->AddText({where.x,top},ImGui::GetColorU32(ImGuiCol_Text),label.c_str());
            if (rangeFits) {
                char range[24];
                std::snprintf(range, sizeof range, "$%04X - $%04X", first << 8, (end << 8) - 1);
                dl->AddText({where.x,top+font},ImGui::GetColorU32(ImGuiCol_TextDisabled),range);
            }
        } else if (!vertical && span >= ImGui::CalcTextSize(label.c_str()).x+font) {
            auto where = pos((t0+t1)*.5f, (thick-font)*.5f);
            const auto fg = key.color == ignored.color || (layer == Regions && key.color == IM_COL32(47,91,94,255))
                ? IM_COL32_WHITE : IM_COL32(16,25,36,255);
            dl->AddText({where.x-ImGui::CalcTextSize(label.c_str()).x*.5f,where.y},fg,label.c_str());
        }
        first = end;
    }
    if (layer != Regions) {
        // The narrow edge shows the other access path on split pages.
        for (int first = 0; first < 256;) {
            const auto& page = map.pages[first];
            int end = first + 1;
            while (end < 256 && map.pages[end].read == page.read && map.pages[end].write == page.write) ++end;
            if (page.read != page.write) {
                dl->AddRectFilled(pos(first/256.f,thick*.8f), pos(end/256.f,thick),
                                  ink(page,layer == Read ? Write : Read).color);
            }
            first = end;
        }
    }
    const int ticks = length > (vertical ? font*18 : gutter*7) ? 8 : 2;
    for (int i = 0; i <= ticks; ++i) {
        char label[8];
        std::snprintf(label,sizeof label,"$%04X",std::min(65535,i*65536/ticks));
        const float t = float(i)/ticks;
        auto where = pos(t,0);
        const float w = ImGui::CalcTextSize(label).x;
        if (vertical) { where.x = p.x; where.y -= i == ticks ? font : i ? font*.5f : 0; }
        else { where.y = p.y; where.x -= i == ticks ? w : i ? w*.5f : 0; }
        dl->AddText(where,ImGui::GetColorU32(ImGuiCol_TextDisabled),label);
    }
    if (debug.anyViewerOpen()) {
        const auto vp = debug.memoryViewer().getViewportRange();
        dl->AddRectFilled(pos(vp.startAddress/65536.f,0),
            pos(std::min(1.f,std::max((vp.endAddress+1)/65536.f,vp.startAddress/65536.f+2/length)),3),
            IM_COL32_WHITE);
    }
    const float pc = map.pc/65536.f;
    dl->AddTriangleFilled(pos(pc,thick),pos(pc-font*.3f/length,thick+font*.4f),
                          pos(pc+font*.3f/length,thick+font*.4f),ImGui::GetColorU32(ImGuiCol_Text));
    const float t = (vertical ? mouse.y-a.y : mouse.x-a.x)/length;
    const float cross = vertical ? mouse.x-a.x : mouse.y-a.y;
    if (hovered && t >= 0 && t < 1 && cross >= 0 && (vertical || cross < thick)) {
        const int addr = std::min(65535,int(t*65536));
        dl->AddLine(pos(t,0),pos(t,thick),IM_COL32_WHITE,2);
        probe(map.pages[addr>>8],addr,false);
        if (clicked) debug.showInMemoryViewer(addr);
    }
}

void reference(const Map& map)
{
    if (!ImGui::CollapsingHeader("I/O and CPU vectors")) return;
    ImGui::Text("NMI $%04X    RESET $%04X    IRQ $%04X",map.vectors[0],map.vectors[1],map.vectors[2]);
    ImGui::TextColored(ImVec4(0.7f, 0.85f, 1.0f, 1.0f), "  Keyboard");
    ImGui::BulletText("$C000  KBD     - data + strobe (bit 7)");
    ImGui::BulletText("$C010  KBDSTRB - clear strobe (R/W)");
    ImGui::Spacing();
    ImGui::TextColored(ImVec4(0.7f, 0.85f, 1.0f, 1.0f), "  Speaker / paddles");
    ImGui::BulletText("$C030-$C03F  Speaker toggle (any access)");
    ImGui::BulletText("$C061-$C063  PB0..PB2 (sign bit = pressed; PB2 floats high)");
    ImGui::BulletText("$C064-$C067  PADDL0..3 (RC discharge timer)");
    ImGui::BulletText("$C070        Paddle reset latch");
    ImGui::Spacing();
    ImGui::TextColored(ImVec4(0.7f, 0.85f, 1.0f, 1.0f), "  Display soft switches");
    ImGui::BulletText("$C050/$C051  Graphics / Text");
    ImGui::BulletText("$C052/$C053  Full-screen / Mixed");
    ImGui::BulletText("$C054/$C055  Page 1 / Page 2");
    ImGui::BulletText("$C056/$C057  Lo-res / Hi-res");
    for (int slot = 1; slot <= 7; ++slot) {
        if (!map.disks[slot]) continue;
        const int base = 0xc080 + slot*16;
        ImGui::Text("Disk II (slot %d)",slot);
        ImGui::BulletText("$%04X-$%04X  Phases 0-3",base,base+7);
        ImGui::BulletText("$%04X/$%04X  Motor off / on",base+8,base+9);
        ImGui::BulletText("$%04X/$%04X  Drive 1 / 2",base+10,base+11);
        ImGui::BulletText("$%04X/$%04X  Q6 low / high",base+12,base+13);
        ImGui::BulletText("$%04X/$%04X  Q7 low / high",base+14,base+15);
    }
}
} // namespace

void MainWindow::renderBankViewer(pom2::PanelId id)
{
    using P = pom2::PanelId;
    const bool grid = id == P::MemGrid;
    const bool vertical = id == P::MemBar;
    // Keep the existing ImGui window identity, including users' saved docks.
    const char* oldName = grid ? "Memory Map Grid" : vertical ? "Memory Map Bar" : "Memory Map Bar (Horizontal)";
    const auto title = std::string(pom2::panelInfo(id).title) + "###" + oldName;
    ImGui::SetNextWindowSize(grid ? ImVec2(540,600) : vertical ? ImVec2(320,530) : ImVec2(720,180),
                             ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title.c_str(), &show(id))) { ImGui::End(); return; }
    const Map map = snapshot(*controller);
    const auto key = ImGui::GetID("layer");
    int layer = ImGui::GetStateStorage()->GetInt(key, Regions);
    ImGui::SetNextItemWidth(ImGui::GetFontSize()*8.5f);
    if (ImGui::Combo("##layer", &layer, "Read banks\0Write banks\0Regions\0"))
        ImGui::GetStateStorage()->SetInt(key,layer);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Banks are sampled at the start of each CPU page.\nA corner or stripe marks the opposite access path.");
    for (int i = 0; i < 2; ++i) {
        char label[16];
        const int addr = i == 0 ? map.pc : map.stack;
        std::snprintf(label,sizeof label,"%s $%04X", i == 0 ? "PC" : "SP",addr);
        if (ImGui::GetContentRegionAvail().x + ImGui::GetCursorScreenPos().x -
            ImGui::GetItemRectMax().x >= ImGui::CalcTextSize(label).x +
            2*ImGui::GetStyle().FramePadding.x + ImGui::GetStyle().ItemSpacing.x)
            ImGui::SameLine();
        if (ImGui::SmallButton(label)) debugCoordinator_->showInMemoryViewer(addr);
    }
    if (grid) {
        gridMap(map,layer,*debugCoordinator_);
        legend(map,layer);
        reference(map);
    } else {
        if (vertical) legend(map,layer);
        barMap(map,layer,vertical,*debugCoordinator_);
        if (!vertical) legend(map,layer);
    }
    ImGui::End();
}

void MainWindow::renderMemoryBarWindow() { renderBankViewer(pom2::PanelId::MemBar); }
void MainWindow::renderMemoryBarHorizontalWindow() { renderBankViewer(pom2::PanelId::MemBarH); }
void MainWindow::renderMemoryGridWindow() { renderBankViewer(pom2::PanelId::MemGrid); }
