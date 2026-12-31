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

// DisasmListing — see the header. The body was the Debugger's own listing,
// moved here on 2026-11-30 so a Memory Viewer draws the same one; since
// 2026-12-13 `ListingFrame::debugger` gives the Debugger a drawing of its own.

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

std::string operandInfo(const ListingFrame& f, uint16_t addr)
{
    const uint8_t op = f.memory[addr];
    const auto mode = describeOpcode6502(op, f.isa).mode;
    if (mode == AM_REL || mode == AM_ZPR) {
        if (addr != f.pc) return {};
        bool taken = true;
        if (mode == AM_ZPR) {
            const uint8_t zp = f.memory[uint16_t(addr + 1)];
            const bool set = (f.memory[zp] & (1 << ((op >> 4) & 7))) != 0;
            taken = set == bool(op & 0x80);
        } else if (op != 0x80) {
            constexpr uint8_t masks[] = {0x80, 0x40, 0x01, 0x02};
            taken = bool(f.p & masks[op >> 6]) == bool(op & 0x20);
        }
        if (!taken) return "not taken";
        const auto offset = f.memory[uint16_t(addr + (mode == AM_ZPR ? 2 : 1))];
        return offset & 0x80 ? "taken back" : "taken fwd";
    }
    uint16_t target;
    if (!effectiveOperand(f.memory, addr, f.isa, f.x, f.y, target)) return {};
    // The PC line's store / read-modify-write: the cell it will write.
    if (addr == f.pc && f.pcWrites)
        return writeCellNote(target, f.banks[target], f.memory[target], f.pcWriteBank, f.pcWriteReplaced);
    char info[8];
    std::snprintf(info, sizeof info, "%04X:%02X", target, f.memory[target]);
    return info;
}
// The assembler prints a mnemonic followed by a space and its operand.
// Keep hexadecimal A separate from accumulator A, including in BBR/BBS.
void drawInstruction(ImDrawList& draw, ImVec2 pos, std::string_view code, bool light, int profile)
{
    const auto ink = ImGui::GetColorU32(ImGuiCol_Text);
    const bool contrast = profile == 3;
    const auto grey = contrast ? ink : light ? IM_COL32(79,79,79,255) : IM_COL32(167,167,167,255);
    const auto number = contrast ? (light ? IM_COL32(0,0,160,255) : IM_COL32(0,255,255,255)) :
                        profile == 1 ? (light ? IM_COL32(142,66,0,255) : IM_COL32(255,195,100,255)) :
                        light ? IM_COL32(0,98,126,255) : IM_COL32(101,214,232,255);
    const auto immediate = light ? IM_COL32(158,64,0,255) : IM_COL32(255,180,101,255);
    const auto reg = light ? IM_COL32(110,40,152,255) : IM_COL32(203,160,250,255);
    auto token = [&](size_t n, ImU32 colour) {
        n = std::min(n, code.size());
        const char* first = code.data();
        draw.AddText(pos, colour, first, first + n);
        pos.x += ImGui::CalcTextSize(first, first + n).x;
        code.remove_prefix(n);
    };
    const auto op = code.substr(0, code.find(' '));
    ImU32 mnemonic = ink;
    if (profile == 1) mnemonic = light ? IM_COL32(0,65,136,255) : IM_COL32(110,200,255,255);
    if (profile == 2 && !op.empty()) {
        if (op.front() == 'B' || op.front() == 'J' || op == "RTI" || op == "RTS") mnemonic = reg;
        else if (op.substr(0, 2) == "ST" || op.substr(0, 2) == "PH") mnemonic = immediate;
        else if (op.substr(0, 2) == "LD" || op.substr(0, 2) == "PL") mnemonic = number;
    }
    if (contrast) mnemonic = light ? IM_COL32(0,0,0,255) : IM_COL32(255,255,255,255);
    token(op.size(), mnemonic);
    while (!code.empty()) {
        const char c = code.front();
        if (c == '#' || c == '$')
            token(code.find_first_not_of("#$0123456789ABCDEFabcdef"), c == '#' ? immediate : number);
        else
            token(1, c == 'X' || c == 'Y' || c == 'A' ? reg : grey);
    }
}

}  // namespace

// ── StatedStarts ─────────────────────────────────────────────────────────

void StatedStarts::add(const DisasmView& view, const DebugBank* banks, uint16_t addr)
{
    const auto length = static_cast<uint8_t>(disasmOpcodeLength(view.mem, addr, view.set));
    const DebugAddress cell = physicalCell({addr, banks[addr]});
    const auto overlaps = [&](const Start& s) {
        if (s.cell == cell) return true;
        if (physicalCell({s.addr, banks[s.addr]}) != s.cell) return false;   // of another bank
        const int after = static_cast<uint16_t>(s.addr - addr), before = static_cast<uint16_t>(addr - s.addr);
        return after < length || before < s.length;
    };
    starts_.erase(std::remove_if(starts_.begin(), starts_.end(), overlaps), starts_.end());
    if (starts_.size() >= kMax) starts_.erase(starts_.begin());
    starts_.push_back({cell, addr, view.mem[addr], length});
}

void StatedStarts::applyTo(const DisasmView& view, const DebugBank* banks, int pc, std::vector<uint16_t>& known) const
{
    std::vector<uint16_t> stated;
    for (auto it = starts_.rbegin(); it != starts_.rend(); ++it) {   // the later word first
        const Start& s = *it;
        const int length = disasmOpcodeLength(view.mem, s.addr, view.set);
        if (view.mem[s.addr] != s.opcode || physicalCell({s.addr, banks[s.addr]}) != s.cell) continue;
        const auto overlaps = [&](uint16_t other) {
            const int after = static_cast<uint16_t>(other - s.addr), before = static_cast<uint16_t>(s.addr - other);
            return after != 0 && (after < length || before < disasmOpcodeLength(view.mem, other, view.set));
        };
        if (pc >= 0 && overlaps(static_cast<uint16_t>(pc))) continue;
        // Two stated under different banks (lc1:$DFFE, then lc0:$E000).
        if (std::any_of(stated.begin(), stated.end(), overlaps)) continue;
        known.erase(std::remove_if(known.begin(), known.end(), overlaps), known.end());
        stated.push_back(s.addr);
    }
    known.insert(known.end(), stated.begin(), stated.end());
}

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

    const int above = f.debugger ? rows / 2 : 3;
    // The lines come from the walk (DisasmNavigation.h): kept between frames,
    // so a scroll moves through lines already shown instead of guessing the
    // ones above again — and a line that cannot be a whole instruction (it
    // would swallow a known start, or nothing before the next line lands on
    // it) is shown as the bytes it holds.
    const DisasmView view = listingView(f);
    c.place(view);
    std::vector<DisasmLine> lines;
    c.walk.layout(view, above, rows, lines);
    c.listed.resize(lines.size());
    for (std::size_t i = 0; i < lines.size(); ++i) c.listed[i] = lines[i].addr;

    for (std::size_t i = 0; i < lines.size(); ++i) {
        const uint16_t addr = lines[i].addr;
        int len = 1;
        std::string mnem = disassemble6502(f.memory, addr, len, f.isa);
        if (lines[i].data) {
            len = lines[i].length;
            mnem = ".BYTE";
            for (int b = 0; b < len; ++b) {
                char byte[8];
                std::snprintf(byte, sizeof byte, "%s$%02X", b ? "," : " ", f.memory[(addr + b) & 0xFFFF]);
                mnem += byte;
            }
        }
        const bool isPc = addr == f.pc && !f.pcElsewhere;
        const DebugAddress location{addr, f.banks[addr]};
        const std::vector<DebugAddress>& bps = *f.breakpoints;
        const bool wildcard = std::binary_search(bps.begin(), bps.end(), DebugAddress{addr, {}});
        // The list holds physical cells (Debugger::addBreakpoint): a line
        // fetched with A15 inverted is looked up at the cell it reaches.
        const auto cell = physicalCell(location);
        const bool specific = cell != DebugAddress{addr,{}} && std::binary_search(bps.begin(), bps.end(), cell);
        const bool isBp = wildcard || specific;
        // Every breakpoint on the line is switched off: nothing stops there.
        const bool disabled = isBp && hooks.disabled && (!wildcard || hooks.disabled({addr,{}}))
                              && (!specific || hooks.disabled(cell));

        if (hooks.toggleBreakpoint) {
            ImGui::PushID(static_cast<int>(addr));
            if (ImGui::SmallButton(disabled ? "o" : isBp ? "*" : " "))
                hooks.toggleBreakpoint(addr, location.bank, isBp, wildcard);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(disabled ? "Remove breakpoint at $%04X (switched off)"
                                       : isBp ? "Remove breakpoint at $%04X"
                                       : "Break at $%04X (right-click the line for more)", addr);
            ImGui::PopID();
            ImGui::SameLine();
        }

        char bytes[12] = {0};
        for (int b = 0; b < len && b < 3; ++b)
            std::snprintf(bytes + b * 3, sizeof(bytes) - static_cast<std::size_t>(b) * 3,
                          "%02X ", f.memory[(addr + b) & 0xFFFF]);

        // address  bytes  mnemonic   [own label]   ; what the operand is
        char line[192];
        const std::string own  = label ? label(addr, location.bank) : std::string();
        const std::string note = lines[i].data ? std::string() : listingOperandNote(f, label, ioNames, addr, len);
        const bool selected = c.cursorValid && addr == c.cursorAddr;
        const std::string info = f.debugger && selected && !f.running && !lines[i].data ? operandInfo(f, addr) : "";
        std::snprintf(line, sizeof(line), "%-11s %-9s %-12s", location.text().c_str(), bytes, mnem.c_str());
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const float right = pos.x + ImGui::GetContentRegionAvail().x;
        const float gap = ImGui::CalcTextSize(" ").x;
        const float end = right - ImGui::CalcTextSize(info.c_str()).x;
        auto* draw = ImGui::GetWindowDrawList();
        const float h = ImGui::GetTextLineHeight();
        const bool light = ImGui::GetStyleColorVec4(ImGuiCol_Text).y < 0.5f;
        const ImU32 muted = light ? IM_COL32(74,86,105,255) : IM_COL32(173,185,201,255);
        const ImU32 gold = light ? IM_COL32(140,83,0,255) : IM_COL32(241,201,118,255);
        float width = 0;
        if (f.debugger) {
            // A stable highlight, even with the mouse parked over another row.
            const ImVec4 bg = isPc ? ImVec4(0.94f,0.61f,0.08f,0.19f)
                            : selected ? ImVec4(0.2f,0.55f,0.95f,0.24f) : ImVec4(0,0,0,0);
            for (auto col : {ImGuiCol_Header, ImGuiCol_HeaderHovered, ImGuiCol_HeaderActive})
                ImGui::PushStyleColor(col, bg);
        } else {
            if (isPc || isBp) ImGui::PushStyleColor(ImGuiCol_Text, isPc ? kListingPcColour : kListingBreakColour);
            width = ImGui::CalcTextSize(line).x + gap + ImGui::CalcTextSize(own.c_str()).x
                  + (own.empty() ? 0 : 2 * gap) + ImGui::CalcTextSize(note.c_str()).x;
            width = std::max(width, right - pos.x);
        }
        const ImGuiSelectableFlags flags = hooks.followOperand ? ImGuiSelectableFlags_AllowDoubleClick : 0;
        ImGui::PushID(addr);
        if (ImGui::Selectable(f.debugger ? "##instruction" : line, selected || (f.debugger && isPc),
                              flags, ImVec2(width, h))) {
            c.cursorAddr = addr;
            c.cursorBank = location.bank;
            c.cursorValid = true;
            uint16_t target;
            if (hooks.followOperand && !lines[i].data && ImGui::IsItemHovered()
                && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)
                && disasmFollowTarget(f.memory, addr, f.isa, target))
                hooks.followOperand(target, io.KeyShift);
        }
        ImGui::PopID();
        float left = pos.x + ImGui::CalcTextSize(line).x + gap;
        if (f.debugger) {
            ImGui::PopStyleColor(3);
            const float mid = pos.y + 0.5f * h;
            if (isPc)
                draw->AddTriangleFilled({pos.x, mid - h*.34f}, {pos.x + h*.42f, mid},
                                        {pos.x, mid + h*.34f}, gold);
            if (isBp) {
                const ImVec2 dot(pos.x + h*.79f, mid);
                if (disabled) draw->AddCircle(dot, h*.22f, muted, 12, 1.5f);
                else draw->AddCircleFilled(dot, h*.23f, IM_COL32(245,76,80,255));
                if (wildcard && specific) {
                    draw->AddCircle(dot, h*.36f, disabled ? muted : IM_COL32(245,76,80,255), 16, 1.2f);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Two breakpoints: all banks and %s. Right-click for details.", cell.text().c_str());
                }
            }
            const float start = pos.x + h*1.2f;
            const std::string address = location.text();
            const float addressWidth = ImGui::CalcTextSize(address.c_str()).x;
            const bool compact = right - start < 44 * gap;
            float x = start + (compact ? addressWidth : std::max(addressWidth, 11 * gap)) + gap;
            if (!info.empty()) draw->PushClipRect(pos, {std::max(pos.x, end-gap), pos.y+h}, true);
            draw->AddText({start,pos.y}, isPc ? gold : muted, address.c_str());
            if (!compact) {
                draw->AddText({x,pos.y}, gold, bytes);
                x += 10 * gap;
            }
            drawInstruction(*draw, {x,pos.y}, mnem, light, f.colourProfile);
            left = x + std::max(12 * gap, ImGui::CalcTextSize(mnem.c_str()).x) + gap;
        } else if (isPc || isBp) ImGui::PopStyleColor();
        const float namesStart = left;           // the own label, then the operand's name
        if (!own.empty()) {
            draw->AddText({left,pos.y}, muted, own.c_str());
            left += ImGui::CalcTextSize(own.c_str()).x + 2 * gap;
        }
        if (!note.empty()) {
            const auto symbol = light ? IM_COL32(0,102,40,255) : IM_COL32(113,225,153,255);
            draw->AddText({left,pos.y}, f.debugger ? symbol : ImGui::GetColorU32(ImGuiCol_Text), note.c_str());
        }
        // Several names for one cell: the one shown is the symbols' pick,
        // the others are listed when the pointer rests on the names.
        if (hooks.aliases && (!own.empty() || !note.empty()) && ImGui::IsItemHovered() &&
            ImGui::GetMousePos().x >= namesStart) {
            std::string also;
            const auto add = [&](uint16_t at, DebugBank bank, const std::string& shown) {
                if (shown.empty()) return;
                const auto names = hooks.aliases(at, bank);
                if (names.empty()) return;
                also += (also.empty() ? "" : "\n") + shown + " is also:";
                for (const auto& n : names) also += " " + n;
            };
            add(addr, location.bank, own);
            uint16_t target = 0;
            if (listingOperandTarget(f, addr, len, target)) add(target, f.banks[target], note);
            if (!also.empty()) ImGui::SetTooltip("%s", also.c_str());
        }
        if (!info.empty()) {
            draw->PopClipRect();
            const auto green = light ? IM_COL32(0,107,55,255) : IM_COL32(113,225,153,255);
            draw->AddText({std::max(pos.x,end), pos.y}, info.find("taken ") == 0 ? green :
                          info == "not taken" ? muted : gold, info.c_str());
        }
        // Right click: the breakpoints and the watch this line can give.
        // (After the colour is popped: the menu is not the line's colour.)
        ImGui::PushID(static_cast<int>(addr) + 0x10000);
        if (ImGui::BeginPopupContextItem("##line")) {
            c.cursorAddr = addr; c.cursorBank = location.bank; c.cursorValid = true;
            // Hold the listing still under the menu: following a running PC
            // would take this line, and the menu with it, off the list.
            c.lookingAround = true;
            // For a line that starts at the wrong byte: a Go to landed on an
            // operand, or data was read as code (Grouik, 2026-12-31).
            if (ImGui::MenuItem("Disassemble from here")) c.disassembleAt(view, f.banks, addr);
            ImGui::Separator();
            if (hooks.lineMenu) hooks.lineMenu(addr, len, mnem, isBp, wildcard);
            ImGui::EndPopup();
        }
        ImGui::PopID();

    }
}

// ── What the operand is ─────────────────────────────────────────────────

bool listingOperandTarget(const ListingFrame& f, uint16_t addr, int len, uint16_t& out)
{
    if (len < 2) return false;
    const auto decoded = describeOpcode6502(f.memory[addr], f.isa);
    if (len == 2 || decoded.mode == AM_ZPR) {
        if (decoded.mode == AM_IMM || decoded.mode == AM_REL || decoded.mode == AM_BRK) return false;
        out = f.memory[uint16_t(addr + 1)];
        return true;
    }
    out = static_cast<uint16_t>(f.memory[(addr + 1) & 0xFFFF] | (f.memory[(addr + 2) & 0xFFFF] << 8));
    return true;
}

std::string listingOperandNote(const ListingFrame& f, const ListingLabel& label, bool ioNames,
                               uint16_t addr, int len)
{
    if (len < 2) return {};
    const uint8_t op = f.memory[addr];
    const auto decoded = describeOpcode6502(op, f.isa);
    if (len == 2 || decoded.mode == AM_ZPR) {
        if (decoded.mode == AM_IMM || decoded.mode == AM_REL || decoded.mode == AM_BRK) return {};
        const uint8_t zp = f.memory[uint16_t(addr + 1)];
        return label ? label(zp, f.banks[zp]) : std::string{};
    }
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
