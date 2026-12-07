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

// DisasmListing — see the header. The body is the Debugger's own listing,
// moved here unchanged (2026-11-30) so a Memory Viewer draws the same one.

#include "DisasmListing.h"

#include "AppleIoNames.h"
#include "Disassembler6502.h"
#include "DisasmNavigation.h"

#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <string_view>

namespace pom2 {

namespace {
// The Debugger's colours (Debugger_ImGui.cpp): the PC line, a breakpoint's.
const ImVec4 kListingPcColour   {0.95f, 0.78f, 0.25f, 1.0f};
const ImVec4 kListingBreakColour{0.85f, 0.30f, 0.25f, 1.0f};
}  // namespace

void drawListing(const ListingFrame& f, ListingCursor& c, const ListingLabel& label,
                 bool ioNames, const ListingHooks& hooks)
{
    const int rows = std::max(8, static_cast<int>(
        ImGui::GetContentRegionAvail().y / ImGui::GetTextLineHeightWithSpacing()) - 1);

    // The wheel moves the listing by instructions (three a notch, as a text
    // editor scrolls three lines); Page Up / Page Down by a screenful. Ctrl +
    // wheel is left alone: it is POM2's interface zoom.
    const ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsWindowHovered() && io.MouseWheel != 0.0f && !io.KeyCtrl) {
        c.wheelAccum -= io.MouseWheel * 3.0f;
        const int whole = static_cast<int>(c.wheelAccum);   // toward zero
        if (whole != 0) {
            c.wheelAccum -= static_cast<float>(whole);
            if (hooks.scroll) hooks.scroll(whole);
        }
    }
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !io.WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_PageDown) && hooks.scroll) hooks.scroll(rows - 4);
        if (ImGui::IsKeyPressed(ImGuiKey_PageUp) && hooks.scroll)   hooks.scroll(-(rows - 4));
    }

    // Start three instructions above the anchor so the user sees where the
    // machine came from, not just where it is. Walking back through variable-
    // length code is a vote (DisasmNavigation.h): exact on real code, a guess
    // on data.
    uint16_t addr = disasmStep(f.memory, c.viewAddr, -3, f.isa);
    c.listed.clear();

    for (int i = 0; i < rows; ++i) {
        int len = 1;
        const std::string mnem = disassemble6502(f.memory, addr, len, f.isa);
        c.listed.push_back(addr);
        const bool isPc = (addr == f.pc);
        const DebugAddress location{addr, f.banks[addr]};
        const std::vector<DebugAddress>& bps = *f.breakpoints;
        const bool wildcard = std::binary_search(bps.begin(), bps.end(), DebugAddress{addr, {}});
        // The list holds physical cells (Debugger::addBreakpoint): a line
        // fetched with A15 inverted is looked up at the cell it reaches.
        const bool isBp = wildcard || std::binary_search(bps.begin(), bps.end(), physicalCell(location));

        // The gutter IS the control: clicking it toggles the breakpoint, the
        // way every debugger since Turbo Pascal has worked. A separate "add
        // breakpoint" dialog for the common case would be a worse tool.
        ImGui::PushID(static_cast<int>(addr));
        const char* mark = isBp ? "*" : " ";
        if (ImGui::SmallButton(mark) && hooks.toggleBreakpoint)
            hooks.toggleBreakpoint(addr, location.bank, isBp, wildcard);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(isBp ? "Remove breakpoint at $%04X"
                                   : "Break at $%04X (right-click the line for more)", addr);
        ImGui::PopID();
        ImGui::SameLine();

        char bytes[12] = {0};
        for (int b = 0; b < len && b < 3; ++b)
            std::snprintf(bytes + b * 3, sizeof(bytes) - static_cast<std::size_t>(b) * 3,
                          "%02X ", f.memory[(addr + b) & 0xFFFF]);

        // address  bytes  mnemonic   [own label]   ; what the operand is
        char line[192];
        const std::string own  = label ? label(addr, location.bank) : std::string();
        const std::string note = listingOperandNote(f, label, ioNames, addr, len);
        std::snprintf(line, sizeof(line), "%-11s %-9s %-12s %s%s%s%s", location.text().c_str(), bytes,
                      mnem.c_str(), own.c_str(), own.empty() || note.empty() ? "" : "  ",
                      note.empty() ? "" : "; ", note.c_str());

        if (isPc)      ImGui::PushStyleColor(ImGuiCol_Text, kListingPcColour);
        else if (isBp) ImGui::PushStyleColor(ImGuiCol_Text, kListingBreakColour);
        const ImGuiSelectableFlags flags = hooks.followOperand ? ImGuiSelectableFlags_AllowDoubleClick : 0;
        if (ImGui::Selectable(line, c.cursorValid && addr == c.cursorAddr, flags)) {
            c.cursorAddr  = addr;
            c.cursorBank  = location.bank;
            c.cursorValid = true;
            uint16_t target;
            if (hooks.followOperand && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)
                && disasmFollowTarget(f.memory, addr, f.isa, target))
                hooks.followOperand(target, io.KeyShift);
        }
        if (isPc || isBp) ImGui::PopStyleColor();
        // Right click: the breakpoints and the watch this line can give.
        // (After the colour is popped: the menu is not the line's colour.)
        ImGui::PushID(static_cast<int>(addr) + 0x10000);
        if (ImGui::BeginPopupContextItem("##line")) {
            c.cursorAddr = addr; c.cursorBank = location.bank; c.cursorValid = true;
            // Hold the listing still under the menu: following a running PC
            // would take this line, and the menu with it, off the list.
            c.lookingAround = true;
            if (hooks.lineMenu) hooks.lineMenu(addr, len, mnem, isBp, wildcard);
            ImGui::EndPopup();
        }
        ImGui::PopID();

        addr = static_cast<uint16_t>(addr + len);
    }
}

// ── What the operand is ─────────────────────────────────────────────────

std::string listingOperandNote(const ListingFrame& f, const ListingLabel& label, bool ioNames,
                               uint16_t addr, int len)
{
    if (len != 3) return {};
    const uint8_t op = f.memory[addr];
    const auto decoded = describeOpcode6502(op, f.isa);
    if (decoded.mode == AM_ZPR) return {};
    const uint16_t target = static_cast<uint16_t>(f.memory[(addr + 1) & 0xFFFF] |
                                                  (f.memory[(addr + 2) & 0xFFFF] << 8));
    // The program's own name for it first: a symbol file is its vocabulary.
    std::string own = label ? label(target, f.banks[target]) : std::string();
    if (!own.empty() || !ioNames) return own;
    const auto bank = f.banks[target].kind;
    if (target < 0xC000 || bank == DebugBank::Rom || bank == DebugBank::Any)
        if (const char* rom = monitorEntryName(target)) return rom;
    if ((target & 0xFF00) == 0xBE00 && bank == DebugBank::Main &&
        f.memory[0xBE00] == 0x4C && f.memory[0xBE03] == 0x4C && f.memory[0xBE0C] == 0x4C)
        if (const char* basic = basicSystemName(target)) return basic;
    if (f.iieClass && bank == DebugBank::Rom && target == 0xC300)
        return "80-column firmware (PR#3)";
    if (target < 0xC000 || target > 0xC7FF) return {};
    if (target < 0xC090) {
        const std::string_view mnemonic = decoded.mnemonic;
        const bool store = mnemonic == "STA" || mnemonic == "STX" || mnemonic == "STY" ||
                           mnemonic == "STZ" || mnemonic == "SAX" || mnemonic == "AHX" ||
                           mnemonic == "TAS" || mnemonic == "SHY" || mnemonic == "SHX";
        const bool rmw = mnemonic == "ASL" || mnemonic == "LSR" || mnemonic == "ROL" ||
                         mnemonic == "ROR" || mnemonic == "INC" || mnemonic == "DEC" ||
                         mnemonic == "TRB" || mnemonic == "TSB" || mnemonic == "SLO" ||
                         mnemonic == "RLA" || mnemonic == "SRE" || mnemonic == "RRA" ||
                         mnemonic == "DCP" || mnemonic == "ISC";
        const auto access = store ? IoAccess::Write : rmw ? IoAccess::ReadWrite : IoAccess::Read;
        const char* name = motherboardIoName(target, f.iieClass, f.iicClass, access);
        return name ? name : std::string{};
    }
    char text[64];
    if (target < 0xC100) {                       // $C0nX: slot n-8's switches
        const int slot = ((target >> 4) & 0x0F) - 8;
        if (!f.slotKind || f.slotKind[slot] != 2) return {};
        std::snprintf(text, sizeof text, "Disk II slot %d: %s", slot, diskIISwitchName(target & 0x0F));
        return text;
    }
    const int slot = (target >> 8) & 0x07;        // $Cn00-$CnFF: slot n's page
    if (!f.slotKind || f.slotKind[slot] != 1) return {};
    std::snprintf(text, sizeof text, "Mockingboard slot %d: VIA %d %s", slot,
                  (target & 0x80) ? 2 : 1, via6522RegisterName(target & 0x0F));
    return text;
}

} // namespace pom2
