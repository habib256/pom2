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
#include "AudioCoordinator.h"
#include "EmulationController.h"
#include "AppleIoNames.h"
#include "AyPanelWidgets.h"
#include "PhasorCard.h"
#include "Pom2Theme.h"
#include "imgui.h"

#include <cstdint>
#include <cstdio>

using namespace pom2::aypanel;

// ─── Phasor ──────────────────────────────────────────────────────────────

void MainWindow::renderPhasorPanelWindow()
{
    if (!show(pom2::PanelId::Phasor)) return;

    ImGui::SetNextWindowPos (ImVec2(720, 45),  ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(640, 560), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Phasor (mode + 2×VIA + 4×AY)",
                      &show(pom2::PanelId::Phasor),
                      ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }

    // One acquisition for VIAs + AYs + mode + level, with the card resolved
    // from the live SlotBus inside it.
    const auto ph = audioCoordinator_->capturePhasor();
    if (!ph.plugged) {
        ImGui::TextWrapped("No Phasor installed. Open Devices → Slot Configuration.");
        ImGui::End();
        return;
    }
    const auto mode = static_cast<PhasorCard::Mode>(ph.mode);
    const bool compatible = mode == PhasorCard::PH_Mockingboard;
    const bool native = mode == PhasorCard::PH_Phasor;
    const bool echo = mode == PhasorCard::PH_EchoPlus;
    const auto accessible = [&](int chip) {
        return chip < 4 && (native || (compatible && (chip == 0 || chip == 2)) || (echo && chip >= 2));
    };
    if (ImGui::CollapsingHeader("AY Inspector"))
        ayTracePanel_.ph.render(*controller, ph.slot);
    const int firstChip = echo ? 2 : 0;
    const char* name = compatible ? "Mockingboard compatible" :
        native ? "Phasor native" : echo ? "Echo+" : "Unmapped mode";
    ImGui::TextWrapped("Slot %d · %s", ph.slot, name);
    ImGui::TextWrapped("AY clock ×%d · %s · /IRQ %s", ph.clockScale,
                       native ? "AY0–AY3 accessible" : compatible ? "AY0 and AY2 accessible" :
                       echo ? "AY2 and AY3 accessible" : "No AY accessible",
                       ph.slotIrq ? "asserted" : "released");
    if (compatible) ImGui::TextDisabled("AY1 and AY3 are inaccessible in this mode.");

    if (ImGui::BeginTabBar("##phasor_views", ImGuiTabBarFlags_FittingPolicyScroll)) {
        if (ImGui::BeginTabItem("Voices")) {
            if (!native && !compatible && !echo) {
                ImGui::TextDisabled("No AY registers mapped in this mode.");
            } else if (beginVoiceTable("##phasor_voices")) {
                pom2::ScopedMonoFont mono;
                for (int chip = 0; chip < 4; ++chip) {
                    if (!accessible(chip)) continue;
                    drawAyVoiceRows(chip, ph.ay[chip].regs);
                }
                ImGui::EndTable();
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("IRQ & timers")) {
            drawViaInterrupts(ph.via, 2);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("VIA")) {
            if (ImGui::BeginTable("##phasor_via", 3, kChipTable)) {
                ImGui::TableSetupColumn("Register", ImGuiTableColumnFlags_WidthStretch, 2.5f);
                ImGui::TableSetupColumn("VIA1");
                ImGui::TableSetupColumn("VIA2");
                ImGui::TableHeadersRow();
                pom2::ScopedMonoFont mono;
                for (int reg = 0; reg < 16; ++reg) {
                    ImGui::TableNextColumn();
                    ImGui::Text("+%X %s", reg, pom2::via6522RegisterName(reg));
                    for (const auto& via : ph.via) {
                        ImGui::TableNextColumn();
                        ImGui::Text("$%02X", via.registers[reg]);
                    }
                }
                ImGui::EndTable();
            }
            ImGui::EndTabItem();
        }
        if ((native || compatible || echo) && ImGui::BeginTabItem("Registers")) {
            constexpr const char* chips[] = {"AY0", "AY1", "AY2", "AY3", "None"};
            const auto choose = [&](const char* label, int& value, int& preference, int count, int excluded) {
                ImGui::SetNextItemWidth(7.0f * ImGui::GetFontSize());
                if (!ImGui::BeginCombo(label, chips[value])) return;
                for (int i = 0; i < count; ++i) {
                    ImGui::BeginDisabled(i == excluded || (i < 4 && !accessible(i)));
                    if (ImGui::Selectable(chips[i], value == i)) preference = value = i;
                    ImGui::EndDisabled();
                }
                ImGui::EndCombo();
            };
            int selected = accessible(phasorAy_) ? phasorAy_ : firstChip;
            choose("Chip", selected, phasorAy_, 4, -1);
            int compare = accessible(phasorCompareAy_) && phasorCompareAy_ != selected
                ? phasorCompareAy_ : 4;
            choose("Compare with", compare, phasorCompareAy_, 5, selected);
            const bool comparing = compare < 4;
            if (ImGui::BeginTable("##phasor_ay", comparing ? 3 : 2, kChipTable)) {
                ImGui::TableSetupColumn("Register", ImGuiTableColumnFlags_WidthStretch, 2.5f);
                ImGui::TableSetupColumn(chips[selected]);
                if (comparing) ImGui::TableSetupColumn(chips[compare]);
                ImGui::TableHeadersRow();
                pom2::ScopedMonoFont mono;
                for (int reg = 0; reg < 16; ++reg) {
                    ImGui::TableNextColumn(); ImGui::Text("R%-2d %s", reg, kAyRegisterNames[reg]);
                    ImGui::TableNextColumn(); ImGui::Text("$%02X", ph.ay[selected].regs[reg]);
                    if (comparing) {
                        ImGui::TableNextColumn();
                        if (ph.ay[selected].regs[reg] != ph.ay[compare].regs[reg])
                            ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, ImGui::GetColorU32(ImGuiCol_Header));
                        ImGui::Text("$%02X", ph.ay[compare].regs[reg]);
                    }
                }
                ImGui::EndTable();
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Bus")) {
            ImGui::Text("Volume %.0f%%%s", ph.volume * 100.0f, ph.muted ? " (muted)" : "");
            for (int chip = 0; chip < 2; ++chip)
                ImGui::TextWrapped("VIA%d · %u writes", chip + 1, ph.viaWrites[chip]);
            for (int chip = 0; chip < 4; ++chip)
                ImGui::TextWrapped("AY%d · %u writes · %u resets", chip, ph.ay[chip].writes, ph.ay[chip].resets);
            const int ioPage = 8 + ph.slot;
            ImGui::TextWrapped("Mode switches: $C0%X8 Mockingboard · $C0%XD Phasor", ioPage, ioPage);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}
