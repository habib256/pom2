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

// Memory Heatmap, the toolbar: one row when the window is wide, as many as
// it needs when not (heatview::wrapToolbar: its groups move whole to the
// next row, the Go to field shrinks first) — the mode as a segmented control,
// the four kinds as coloured chips (they are the legend), the fade, Clear /
// Freeze / PNG, a View popup holding every other choice, Go to with Back /
// Forward and Fit. Also the keys, and the jumps (Go to, the hottest list,
// the history) that all land the same way.

#include "MemoryHeatmap_ImGui.h"

#include "EmulationController.h"
#include "IconsFontAwesome6.h"
#include "Memory.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace pom2 {

namespace {

/// A two-state segmented control; returns the index chosen.
int segmented(const char* a, const char* b, int value, const char* tipA, const char* tipB)
{
    const ImGuiStyle& st = ImGui::GetStyle();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(1.0f, st.ItemSpacing.y));
    for (int i = 0; i < 2; ++i) {
        if (i) ImGui::SameLine();
        const bool on = value == i;
        ImGui::PushStyleColor(ImGuiCol_Button, on ? st.Colors[ImGuiCol_ButtonActive]
                                                  : st.Colors[ImGuiCol_FrameBg]);
        ImGui::PushStyleColor(ImGuiCol_Text, on ? st.Colors[ImGuiCol_Text] : st.Colors[ImGuiCol_TextDisabled]);
        if (ImGui::Button(i ? b : a)) value = i;
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", i ? tipB : tipA);
    }
    ImGui::PopStyleVar();
    return value;
}

/// A kind of access as a coloured chip: a dot and its name, filled when
/// shown, outlined when hidden. The chips ARE the legend.
void chip(const char* label, heatview::Rgb c, bool& on, const char* tip)
{
    const float h = ImGui::GetFrameHeight();
    const ImVec2 ts = ImGui::CalcTextSize(label);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 size(ts.x + h * 1.25f, h);
    ImGui::PushID(label);
    if (ImGui::InvisibleButton("##chip", size)) on = !on;
    const bool hov = ImGui::IsItemHovered();
    ImGui::PopID();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 col = IM_COL32(c.r, c.g, c.b, 255);
    const ImVec2 q(p.x + size.x, p.y + size.y);
    if (on) dl->AddRectFilled(p, q, IM_COL32(c.r, c.g, c.b, hov ? 70 : 48), h * 0.5f);
    dl->AddRect(p, q, IM_COL32(c.r, c.g, c.b, on ? 200 : (hov ? 150 : 90)), h * 0.5f, 0, 1.2f);
    dl->AddCircleFilled(ImVec2(p.x + h * 0.5f, p.y + h * 0.5f), h * 0.2f,
                        on ? col : IM_COL32(c.r, c.g, c.b, 90));
    dl->AddText(ImVec2(p.x + h * 0.85f, p.y + (h - ts.y) * 0.5f),
                on ? IM_COL32(238, 240, 246, 255) : IM_COL32(150, 154, 166, 255), label);
    if (hov) ImGui::SetTooltip("%s\n(click to %s)", tip, on ? "hide" : "show");
}

}  // namespace

void MemoryHeatmap_ImGui::drawToolbar(EmulationController& ctrl)
{
    static const struct { int kind; const char* label; const char* tip; } kKinds[] = {
        {HeatData::Write, "Write", "Writes by the 6502."},
        {HeatData::Read, "Read", "Data reads by the 6502 (an instruction's own bytes are execution)."},
        {HeatData::Exec, "Exec", "Instruction bytes the 6502 executed."},
        {HeatData::Dma, "DMA", "Accesses made by a card's processor holding the bus (SoftCard Z80)."},
    };
    const bool frozen = frozen_ != nullptr;
    const char* freezeLabel = frozen ? ICON_FA_SNOWFLAKE " Frozen" : ICON_FA_SNOWFLAKE;
    const char* viewLabel = ICON_FA_SLIDERS " View";

    // The items' widths, then their rows (heatview::wrapToolbar): one row
    // when the window is wide, groups whole on the next row when it is not.
    const ImGuiStyle& st = ImGui::GetStyle();
    const float fs = ImGui::GetFontSize(), fh = ImGui::GetFrameHeight();
    auto button = [&](const char* label) { return ImGui::CalcTextSize(label, nullptr, true).x + st.FramePadding.x * 2.0f; };
    auto chipW = [&](const char* label) { return ImGui::CalcTextSize(label).x + fh * 1.25f; };
    std::vector<heatview::ToolItem> items;
    items.push_back({button("Recent") + 1.0f + button("Cumulative"), 0.0f, 0, 0.0f, false});   // 0
    for (int i = 0; i < 4; ++i) items.push_back({chipW(kKinds[i].label), i ? 4.0f : 14.0f, 1, 0.0f, false});  // 1-4
    // What is shown: MAIN AUX ROM | I/O ZP Stack, a group of its own.
    static const struct { const char* label; const char* tip; } kShow[] = {
        {"MAIN", "MAIN: the main 64K and its language card."},
        {"AUX", "AUX: the //e's aux 64K (or the RamWorks bank chosen in View)."},
        {"ROM", "ROM & I/O: $C000-$FFFF as the CPU reads it."},
        {"I/O", "The I/O page $C000-$C0FF, magnified: the soft switches and the cards' registers."},
        {"ZP", "The zero page $0000-$00FF, magnified, in the bank the CPU uses now."},
        {"Stack", "The stack $0100-$01FF, magnified, with SP."},
    };
    for (int i = 0; i < kShowItems; ++i)
        items.push_back({chipW(kShow[i].label), i == 0 ? 12.0f : i == ShowIo ? 10.0f : 4.0f, 6, 0.0f, false});   // 5-10
    items.push_back({fs * 10.0f, 12.0f, 2, 0.0f, false});                                           // 11 fade
    items.push_back({button(ICON_FA_ERASER), 12.0f, 3, 0.0f, false});                              // 6
    items.push_back({button(freezeLabel), 4.0f, 3, 0.0f, false});                                  // 7
    items.push_back({button(ICON_FA_CAMERA), 4.0f, 3, 0.0f, false});                               // 8
    items.push_back({button(viewLabel), 4.0f, 3, 0.0f, false});                                    // 9
    items.push_back({fs * 14.6f, 12.0f, 4, fs * 8.5f, true});                                       // 10 Go to
    items.push_back({button(ICON_FA_ARROW_LEFT), 4.0f, 4, 0.0f, true});                            // 11
    items.push_back({button(ICON_FA_ARROW_RIGHT), 4.0f, 4, 0.0f, true});                           // 12
    items.push_back({button(ICON_FA_EXPAND), 4.0f, 5, 0.0f, true});                                // 13 Fit
    int rows = 1;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const std::vector<heatview::ToolPlace> at = heatview::wrapToolbar(items, ImGui::GetContentRegionAvail().x, rows);
    const float rowH = ImGui::GetFrameHeightWithSpacing();
    toolRects_.assign(items.size(), {});
    std::size_t item = 0;
    ImVec2 start;
    auto next = [&]() {   // to item's place
        start = ImVec2(origin.x + at[item].x, origin.y + static_cast<float>(at[item].row) * rowH);
        ImGui::SetCursorScreenPos(start);
    };
    auto done = [&]() {   // its rectangle, for the probe
        toolRects_[item] = {start.x, start.y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y};
        ++item;
    };

    next();
    const int mode = segmented("Recent", "Cumulative", opt_.style.cumulative ? 1 : 0,
                               "Each access fades with its age (AppleWin FT's map).",
                               "How often each byte was reached since Clear (log scale): a footprint.");
    opt_.style.cumulative = mode == 1;
    done();

    for (const auto& k : kKinds) {
        next();
        chip(k.label, heatview::kindColour(k.kind), opt_.style.show[static_cast<std::size_t>(k.kind)], k.tip);
        done();
    }

    // The six choices (lit = shown; the last one shown stays): banks in a
    // cool grey, pages in teal.
    for (int i = 0; i < kShowItems; ++i) {
        next();
        bool on = shown(i);
        const bool na = i == ShowAux && !machine_.iie;   // no aux 64K on a ][ / ][+
        ImGui::BeginDisabled(na);
        chip(kShow[i].label, i < ShowIo ? heatview::Rgb{150, 162, 196} : heatview::Rgb{96, 206, 190}, on,
             na ? "AUX: a //e's aux 64K (not on this machine)." : kShow[i].tip);
        ImGui::EndDisabled();
        if (on != shown(i)) toggleShow(i);
        done();
    }

    next();
    ImGui::SetNextItemWidth(at[item].width);
    ImGui::BeginDisabled(opt_.style.cumulative);
    ImGui::SliderInt("##fade", &opt_.style.fadeFrames, 1, 1500, "fade %d fr", ImGuiSliderFlags_Logarithmic);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("An access fades to nothing in %d frames, %.2f s of emulated time.",
                          opt_.style.fadeFrames,
                          static_cast<double>(opt_.style.fadeFrames) * machine_.frameCycles / machine_.clockHz);
    done();

    next();
    if (ImGui::Button(ICON_FA_ERASER)) { wantClear_ = true; frozen_.reset(); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Clear: forget every access recorded (C).");
    done();
    next();
    if (frozen) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(40, 110, 170, 255));
    if (ImGui::Button(freezeLabel)) toggleFreeze(ctrl);
    if (frozen) ImGui::PopStyleColor();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Freeze: keep this picture while the machine runs on; the recording goes on (F).");
    done();
    next();
    if (ImGui::Button(ICON_FA_CAMERA)) exportPng();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Save the map and its rails as a PNG (screenshots folder).");
    done();
    next();
    if (ImGui::Button(viewLabel)) ImGui::OpenPopup("##heatview");
    viewBtn_[0] = ImGui::GetItemRectMin().x; viewBtn_[1] = ImGui::GetItemRectMin().y;
    viewBtn_[2] = ImGui::GetItemRectMax().x; viewBtn_[3] = ImGui::GetItemRectMax().y;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Banks shown, regions, labels, rails, orientation, fill,\n"
                          "minimap, loupe, inspector.");
    done();
    drawViewPopup(ctrl);

    // Go to with Back / Forward, then Fit: at the right edge of their row.
    next();
    ImGui::SetNextItemWidth(at[item].width);
    if (focusGoto_) { ImGui::SetKeyboardFocusHere(); focusGoto_ = false; }
    if (ImGui::InputTextWithHint("##goto", ICON_FA_MAGNIFYING_GLASS " $addr, bank:$addr, label",
                                 gotoText_.data(), gotoText_.size(), ImGuiInputTextFlags_EnterReturnsTrue))
        gotoPending_ = true;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Go to an address (2000, $D000), one in a bank (aux:$2000, lc1:$D000,\n"
                          "aux3:$1000) or a label of the loaded symbols. Ctrl+G.");
    done();
    next();
    ImGui::BeginDisabled(historyPos_ <= 0);
    if (ImGui::Button(ICON_FA_ARROW_LEFT)) historyStep(-1);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Back (Alt+Left).");
    done();
    next();
    ImGui::BeginDisabled(historyPos_ < 0 || historyPos_ + 1 >= static_cast<int>(history_.size()));
    if (ImGui::Button(ICON_FA_ARROW_RIGHT)) historyStep(1);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Forward (Alt+Right).");
    done();
    next();
    if (ImGui::Button(ICON_FA_EXPAND)) fitPending_ = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Fit the whole map (Home).");
    done();
    // What follows starts under the last row, as after one row of widgets.
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + static_cast<float>(rows) * rowH));
}

void MemoryHeatmap_ImGui::drawViewPopup(EmulationController& ctrl)
{
    if (!ImGui::BeginPopup("##heatview")) return;
    if (ImGui::BeginMenu("Copy code/data CSV")) {
        for (const Column& c:columns_) {
            const int plane=c.plane;
            const std::string label=plane==HeatData::kMain ? "MAIN" : plane==HeatData::kRom ?
                "ROM & I/O" : "AUX "+std::to_string(plane-HeatData::kAux0);
            if (!ImGui::MenuItem(label.c_str())) continue;
            HeatData copy;
            if (!frozen_) {
                copy.planeForWrite(plane);
                auto st=ctrl.lockState();
                heat_->copyPlanesInto(copy,{plane});
            }
            ImGui::SetClipboardText((frozen_ ? *frozen_ : copy).codeDataCsv(plane).c_str());
        }
        ImGui::EndMenu();
    }
    ImGui::SeparatorText("Show");
    // The toolbar's six chips: the columns in their order (MAIN, AUX, then
    // ROM & I/O at the right), then the magnified pages. The last one shown
    // stays (toggleShow).
    auto box = [&](const char* label, int item) {
        bool on = shown(item);
        if (ImGui::Checkbox(label, &on)) toggleShow(item);
    };
    box("MAIN", ShowMain);
    if (machine_.iie) {
        ImGui::SameLine();
        box("AUX", ShowAux);
    }
    ImGui::SameLine();
    box("ROM & I/O", ShowRom);
    box("I/O page", ShowIo);
    ImGui::SameLine();
    box("Zero page", ShowZp);
    ImGui::SameLine();
    box("Stack", ShowStack);
    if (machine_.iie) {
        if (machine_.auxBanks > 1) {
            ImGui::SetNextItemWidth(200.0f);
            char preview[48];
            if (opt_.auxChoice < 0)
                std::snprintf(preview, sizeof preview, "the CPU's (bank %d)", machine_.cpuAuxSlot);
            else
                std::snprintf(preview, sizeof preview, "bank %d", opt_.auxChoice);
            if (ImGui::BeginCombo("AUX bank", preview)) {
                if (ImGui::Selectable("Follow the CPU's bank", opt_.auxChoice < 0)) opt_.auxChoice = -1;
                for (int b = 0; b < machine_.auxBanks; ++b) {
                    // Copied under the lock (refresh): the CPU thread
                    // allocates a bank's plane on its first access.
                    const bool touched = machine_.auxTouched[static_cast<std::size_t>(b)];
                    char item[48];
                    std::snprintf(item, sizeof item, "bank %d%s%s", b, b == machine_.cpuAuxSlot ? "  (CPU)" : "",
                                  touched ? "  \xe2\x80\xa2" : "");
                    if (ImGui::Selectable(item, opt_.auxChoice == b)) opt_.auxChoice = b;
                }
                ImGui::EndCombo();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("RamWorks: which aux bank the AUX column shows (\xe2\x80\xa2 = touched).");
        }
    }

    // No "Look" section (owner, 2026-11-28: not useful): the palette, the
    // bits-set background, the trail and the glow are fixed — see
    // MemoryHeatmap_ImGui::setOptionsText.
    ImGui::SeparatorText("Map");
    ImGui::Checkbox("Regions", &opt_.regions);
    ImGui::SameLine();
    ImGui::Checkbox("Labels", &opt_.labels);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The debugger's symbols drawn on their bytes once the zoom leaves room.");
    ImGui::SameLine();
    ImGui::Checkbox("Rails", &opt_.rails);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Beside each bank (AppleWin FT): where the CPU reads (blue) and writes (red)\n"
                          "now, page by page, and in white the pages the video shows.");
    if (ImGui::Checkbox("$0000 at the bottom", &opt_.bottomUp)) fitPending_ = true;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Apple's memory maps and AppleWin FT put $FFFF on top; untick for a hex dump's order.");
    ImGui::SameLine();
    if (ImGui::Checkbox("Fill", &opt_.fill)) fitPending_ = true;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Rows fill the window's height (bytes taller than wide until the zoom\n"
                          "makes them square). Untick for square bytes, as in AppleWin FT.");

    ImGui::SeparatorText("Panels");
    ImGui::Checkbox("Minimap", &opt_.minimap);
    ImGui::SameLine();
    ImGui::Checkbox("Loupe", &opt_.loupe);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The bytes around the pointer, with values, while they are small.");
    ImGui::SameLine();
    ImGui::Checkbox("Inspector", &opt_.inspector);
    if (miniCollapsed_ && opt_.minimap) {
        ImGui::SameLine();
        if (ImGui::SmallButton("show the minimap")) miniCollapsed_ = false;
    }
    viewPopup_[0] = ImGui::GetWindowPos().x; viewPopup_[1] = ImGui::GetWindowPos().y;
    viewPopup_[2] = viewPopup_[0] + ImGui::GetWindowSize().x;
    viewPopup_[3] = viewPopup_[1] + ImGui::GetWindowSize().y;
    ImGui::EndPopup();
}

void MemoryHeatmap_ImGui::toggleFreeze(EmulationController& ctrl)
{
    if (frozen_) { frozen_.reset(); return; }
    if (!heat_) return;
    // Only the planes drawn: everything a frozen window reads — the columns,
    // the inspector, the hottest list, the range summary — is in them; a
    // column moved to another bank while frozen shows that bank empty. The
    // copy's memory is allocated and touched here, with the lock released,
    // so the lock covers a plain copy of at most three planes (~8 MiB), not
    // every RamWorks bank touched (~357 MiB with 8 MB).
    std::vector<int> planes;
    for (const Column& c : columns_) planes.push_back(c.plane);
    for (const Column& c : pageCols_) planes.push_back(c.plane);   // the pages' own sources
    auto picture = std::make_unique<HeatData>();
    for (int p : planes) picture->planeForWrite(p);
    {
        auto st = ctrl.lockState();
        heat_->copyPlanesInto(*picture, planes);
    }
    frozen_ = std::move(picture);
}

// ── Go to and the history ──────────────────────────────────────────────────

void MemoryHeatmap_ImGui::jumpTo(int plane, uint16_t phys, bool record)
{
    // A byte whose column is hidden: its column comes back — unless a page
    // grid shows it (the zero page alone, say): then it is selected there.
    float gx = 0, gy = 0;
    if (!columnOf(plane) && !gridWorldPoint(plane, phys, gx, gy)) {
        if (plane == HeatData::kRom) opt_.showRom = true;
        else if (plane == HeatData::kMain) opt_.showMain = true;
        else { opt_.showAux = true; opt_.auxChoice = plane - HeatData::kAux0; }
        soloSaved_ = false;   // the choice is the one now
        soloItem_ = -1;
    }
    if (record) {
        // Back returns to where the user was, the first time too.
        if (history_.empty() && selected_) history_.push_back({selPlane_, selPhys_});
        if (historyPos_ >= 0) history_.resize(static_cast<std::size_t>(historyPos_) + 1);
        if (history_.empty() || history_.back().plane != plane || history_.back().phys != phys)
            history_.push_back({plane, phys});
        if (history_.size() > 64) history_.erase(history_.begin());
        historyPos_ = static_cast<int>(history_.size()) - 1;
    }
    pendingJump_ = true;
    pendingLoc_ = {plane, phys};
}

void MemoryHeatmap_ImGui::historyStep(int delta)
{
    const int next = historyPos_ + delta;
    if (next < 0 || next >= static_cast<int>(history_.size())) return;
    historyPos_ = next;
    jumpTo(history_[static_cast<std::size_t>(next)].plane, history_[static_cast<std::size_t>(next)].phys, false);
}

void MemoryHeatmap_ImGui::gotoText(EmulationController& ctrl, const ResolveFn& resolve)
{
    if (!gotoPending_) return;
    gotoPending_ = false;
    std::string text(gotoText_.data());
    text.erase(0, text.find_first_not_of(" \t"));
    text.erase(text.find_last_not_of(" \t") + 1);
    if (text.empty()) return;
    DebugAddress at;
    bool ok = resolve && resolve(text, at);
    if (!ok) {   // no symbols wired: a bare hex address
        const char* s = text.c_str();
        if (*s == '$') ++s;
        char* end = nullptr;
        const unsigned long v = std::strtoul(s, &end, 16);
        ok = end != s && *end == '\0' && v <= 0xFFFF;
        at = {static_cast<uint16_t>(v), {}};
    }
    if (!ok) { say("Go to: \"" + text + "\" is neither an address nor a label."); return; }
    HeatData::Cell cell;
    if (at.bank.kind == DebugBank::Any) {
        auto st = ctrl.lockState();
        cell = MemoryHeatmap::cellNow(st.memory(), at.addr);   // where the CPU reaches it now
    } else {
        cell = HeatData::locate(at.addr, at.bank);
    }
    if (cell.plane < 0) { say("Go to: " + at.text() + " is in no bank the map draws."); return; }
    jumpTo(cell.plane, cell.phys);
}

// ── Keys ───────────────────────────────────────────────────────────────────

void MemoryHeatmap_ImGui::handleKeys(EmulationController& ctrl, float w, float h)
{
    ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) return;
    // Ctrl+G: on macOS ImGui swaps Cmd and Ctrl (ConfigMacOSXBehaviors), so
    // the physical Ctrl arrives as Super — both are taken, as the Debugger does.
    const bool ctrlKey = io.KeyCtrl || (io.ConfigMacOSXBehaviors && io.KeySuper);
    if (ctrlKey && ImGui::IsKeyPressed(ImGuiKey_G)) { focusGoto_ = true; return; }
    if (io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) { historyStep(-1); return; }
    if (io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_RightArrow)) { historyStep(1); return; }
    if (io.KeyCtrl || io.KeyAlt || io.KeySuper) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Home)) fitPending_ = true;
    if (ImGui::IsKeyPressed(ImGuiKey_F, false)) toggleFreeze(ctrl);
    if (ImGui::IsKeyPressed(ImGuiKey_C, false)) { wantClear_ = true; frozen_.reset(); }
    const float cxw = w * 0.5f, cyh = h * 0.5f;
    if (ImGui::IsKeyPressed(ImGuiKey_Equal) || ImGui::IsKeyPressed(ImGuiKey_KeypadAdd))
        heatview::zoomAt(xf_, layout_, w, h, cxw, cyh, 1.5f);
    if (ImGui::IsKeyPressed(ImGuiKey_Minus) || ImGui::IsKeyPressed(ImGuiKey_KeypadSubtract))
        heatview::zoomAt(xf_, layout_, w, h, cxw, cyh, 1.0f / 1.5f);
    if (!selected_) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) { selected_ = ranged_ = false; return; }
    if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
        request_ = {Request::Kind::Listing, HeatData::cpuAddress(selPlane_, selPhys_)};
        return;
    }
    // Arrows move as the map is drawn: up is the page above on screen.
    const int up = opt_.bottomUp ? 0x100 : -0x100;
    int delta = 0;
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) delta = -1;
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) delta = 1;
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) delta = up;
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) delta = -up;
    if (ImGui::IsKeyPressed(ImGuiKey_PageUp)) delta = up * 16;
    if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) delta = -up * 16;
    if (!delta) return;
    const int lo = heatview::firstRow(selPlane_) << 8;
    const int next = std::clamp(static_cast<int>(selPhys_) + delta, lo, 0xFFFF);
    select(selPlane_, static_cast<uint16_t>(next), true);
}

}  // namespace pom2
