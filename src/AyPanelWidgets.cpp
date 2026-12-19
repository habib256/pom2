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

#include "AyPanelWidgets.h"
#include "Ay3_8910.h"
#include "Settings.h"
#include "Via6522.h"

#include <cstdio>

namespace pom2::aypanel {

// The AY voicing (AUDIO-014): which counters every AY in the machine runs —
// the Mockingboard's two, the Phasor's four, the Echo+'s two. Process-wide
// and taken live, like the speech voice: drawn in the Mixer and in the
// Mockingboard panel, one setting behind both.
void drawAyVoicingCombo(pom2::Settings& settings)
{
    int v = pom2::ay::voicing() == pom2::ay::Voicing::Ay8913 ? 1 : 0;
    ImGui::SetNextItemWidth(14.0f * ImGui::GetFontSize());
    if (ImGui::Combo("AY sound chip", &v,
                     "AY-3-8910 (original)\0AY-3-8913 (90-32120 001)\0")) {
        pom2::ay::setVoicing(v ? pom2::ay::Voicing::Ay8913 : pom2::ay::Voicing::Ay8910);
        settings.setString("mockingboard_ay_voicing", v ? "8913" : "8910");
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Sound model for Mockingboard, Phasor and Echo+.\n"
                          "8910 uses the original POM2 generators.\n"
                          "8913 follows the measured chip timing, noise and envelope restart.\n"
                          "Switching restarts the generators and keeps the programmed registers.\n"
                          "Guest reads still reflect the fitted chip.");
}

bool beginVoiceTable(const char* id)
{
    if (!ImGui::BeginTable(id, 5, kChipTable)) return false;
    for (const char* heading : {"Voice", "Period", "Tone", "Noise", "Level"})
        ImGui::TableSetupColumn(heading);
    ImGui::TableHeadersRow();
    return true;
}

void drawAyVoiceRows(int chip, const std::array<uint8_t, 16>& regs)
{
    for (int ch = 0; ch < 3; ++ch) {
        const int period = regs[2 * ch] | ((regs[2 * ch + 1] & 15) << 8);
        const int level = regs[8 + ch];
        ImGui::TableNextColumn(); ImGui::Text("AY%d %c", chip, 'A' + ch);
        ImGui::TableNextColumn(); ImGui::Text("$%03X", period);
        ImGui::TableNextColumn(); ImGui::TextUnformatted((regs[7] & (1 << ch)) ? "Off" : "On");
        ImGui::TableNextColumn(); ImGui::TextUnformatted((regs[7] & (8 << ch)) ? "Off" : "On");
        ImGui::TableNextColumn();
        if (level & 0x10) ImGui::TextUnformatted("Env");
        else ImGui::Text("%d", level & 15);
    }
}

void drawViaInterrupts(const std::array<pom2::AudioCoordinator::ViaAySnapshot, 2>& via, int chips)
{
    using Via = pom2::Via6522;
    for (int c = 0; c < chips; ++c) {
        const auto& chip = via[c];
        const auto& r = chip.registers;
        const int acr = r[Via::VIA_ACR];
        ImGui::TextWrapped("VIA%d  /IRQ %s", c + 1, chip.viaIrq ? "asserted" : "released");
        ImGui::TextWrapped("T1 $%04X / latch $%04X · %s%s",
                           r[Via::VIA_T1CL] | (r[Via::VIA_T1CH] << 8),
                           r[Via::VIA_T1LL] | (r[Via::VIA_T1LH] << 8),
                           (acr & 0x40) ? "Free run" : "One shot",
                           (acr & 0x80) ? " · PB7 output" : "");
        ImGui::TextWrapped("T2 $%04X · %s", r[Via::VIA_T2CL] | (r[Via::VIA_T2CH] << 8),
                           (acr & 0x20) ? "PB6 pulse mode" : "Timed mode");
        ImGui::Spacing();
    }

    if (!ImGui::BeginTable("irq_sources", chips + 1, kChipTable)) return;
    ImGui::TableSetupColumn("IRQ source");
    ImGui::TableSetupColumn("VIA1");
    if (chips == 2) ImGui::TableSetupColumn("VIA2");
    ImGui::TableHeadersRow();
    constexpr const char* sources[] = {"T1", "T2", "CB1", "CB2", "Shift", "CA1", "CA2"};
    for (int i = 0; i < 7; ++i) {
        const int mask = 0x40 >> i;
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(sources[i]);
        for (int c = 0; c < chips; ++c) {
            const auto& r = via[c].registers;
            const bool pending = (r[Via::VIA_IFR] & mask) != 0;
            const bool enabled = (r[Via::VIA_IER] & mask) != 0;
            const char* flag = pending ? "Pending" : "Clear";
            const char* gate = enabled ? "Enabled" : "Masked";
            ImGui::TableNextColumn();
            if (pending && enabled) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.68f, 0.3f, 1.0f));
            ImGui::TextWrapped("%s · %s", flag, gate);
            if (pending && enabled) ImGui::PopStyleColor();
        }
    }
    ImGui::EndTable();
}

} // namespace pom2::aypanel
