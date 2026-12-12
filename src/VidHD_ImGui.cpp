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

#include "VidHD_ImGui.h"

#include "VidHDCard.h"

#include "imgui.h"

#include <cstddef>

namespace pom2 {
namespace {

namespace vh = vidhd;

// A combo whose rows carry a swatch of the card's colour.
bool colourCombo(const char* label, int& index, const uint8_t* choices, int count)
{
    bool changed = false;
    const char* preview = (index >= 0 && index < 18) ? vh::kColourLabels[index] : "?";
    if (ImGui::BeginCombo(label, preview)) {
        for (int i = 0; i < count; ++i) {
            const int c = choices[i];
            ImGui::PushID(i);
            const float s = ImGui::GetTextLineHeight();
            ImGui::ColorButton("##sw", ImGui::ColorConvertU32ToFloat4(VidHDCard::colourTable(c)),
                               ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoBorder, ImVec2(s, s));
            ImGui::SameLine();
            if (ImGui::Selectable(vh::kColourLabels[c], c == index)) { index = c; changed = true; }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return changed;
}

template <class E, std::size_t N>
bool enumCombo(const char* label, E& value, const char* const (&labels)[N])
{
    int v = static_cast<int>(value);
    if (!ImGui::Combo(label, &v, labels, static_cast<int>(N))) return false;
    value = static_cast<E>(v);
    return true;
}

}  // namespace

VidHdPanelResult renderVidHdPanelWindow(const VidHdPanelView& v, bool* open)
{
    VidHdPanelResult r;
    r.prefs = v.prefs; r.text = v.text; r.background = v.background; r.border = v.border;
    r.ctrl6 = v.ctrl6;
    ImGui::SetNextWindowSize(ImVec2(440, 560), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(kVidHdPanelWindowName, open)) {
        ImGui::End();
        return r;
    }
    ImGui::Text("VidHD Display: //e, slot %d", v.slot);
    if (v.paused)
        ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.2f, 1.0f),
                           "Paused by the guest ($C06E = $%02X): the picture is frozen.", v.regs[7]);
    ImGui::Separator();

    // ── Preferences: POM2's, kept across launches ───────────────────────
    ImGui::TextDisabled("Card preferences (POM2 keeps them)");
    const float field = 200.0f;
    ImGui::SetNextItemWidth(field);
    enumCombo("Monochrome", r.prefs.monochrome, vh::kMonochromeLabels);
    ImGui::SetNextItemWidth(field);
    enumCombo("Video Mode", r.prefs.videoMode, vh::kVideoModeLabels);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", vh::videoModeEffect(r.prefs.videoMode));
    ImGui::PopTextWrapPos();
    ImGui::SetNextItemWidth(field);
    enumCombo("Show Scan-lines", r.prefs.scanLines, vh::kScanLineLabels);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The gap between Super Hi-Res lines: Light 75 %%, Medium 50 %%,\n"
                          "Dark black, No none. On the card's Super Hi-Res picture only;\n"
                          "the Apple's modes take POM2's CRT scanlines.");
    ImGui::Checkbox("Wide Borders", &r.prefs.wideBorders);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("10 bus cycles of border a side (Yes) or 6 (No), when a border\n"
                          "colour is set.");
    r.prefsChanged = r.prefs != v.prefs;

    // ── Screen colours: the card's registers ────────────────────────────
    ImGui::Separator();
    ImGui::TextDisabled("Screen Colors (the card's registers; lost at power-off)");
    static constexpr uint8_t kSixteen[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
    ImGui::SetNextItemWidth(field);
    r.textChanged = colourCombo("Text", r.text, vh::kTextChoices, 17);
    ImGui::SetNextItemWidth(field);
    r.backChanged = colourCombo("Background", r.background, kSixteen, 16);
    ImGui::SetNextItemWidth(field);
    r.borderChanged = colourCombo("Border", r.border, kSixteen, 16);

    ImGui::Separator();
    r.ctrl6Changed = ImGui::Checkbox("Ctrl-6 opens this panel", &r.ctrl6);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("As the card's Ctrl-6 does. The guest receives the key as well\n"
                          "(on the card too); the machine is not paused.");

    if (ImGui::CollapsingHeader("Registers (write-only on the card)")) {
        ImGui::Text("$C021 MONOCOLOR  $%02X    $C022 SCREENCOLOR $%02X", v.regs[0], v.regs[1]);
        ImGui::Text("$C029 NEWVIDEO   $%02X    $C02B LANGSEL     $%02X", v.regs[2], v.regs[3]);
        ImGui::Text("$C034 BORDER     $%02X    $C035 SHADOW      $%02X", v.regs[4], v.regs[5]);
        ImGui::Text("$C068 STATEREG   $%02X    $C06E PAUSE       $%02X", v.regs[6], v.regs[7]);
    }
    ImGui::End();
    return r;
}

}  // namespace pom2
