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
#include "Pom2Theme.h"
#include "Settings.h"
#include "imgui.h"

#include <array>
#include <cstdint>
#include <cstdio>

using namespace pom2::aypanel;

// ─── Mockingboard live state panel ───────────────────────────────────────
//
namespace {
using MockingboardView = pom2::AudioCoordinator::MockingboardSnapshot;
void drawMockingboardVoices(const MockingboardView& mb)
{
    if (!beginVoiceTable("voices")) return;
    pom2::ScopedMonoFont mono;
    for (int chip = 0; chip < 2; ++chip) {
        const auto& regs = mb.via[chip].ay;
        drawAyVoiceRows(chip, regs);
    }
    ImGui::EndTable();
    if (!ImGui::BeginTable("generators", 4, kChipTable)) return;
    for (const char* heading : {"Chip", "Noise period", "Env period", "Shape"})
        ImGui::TableSetupColumn(heading);
    ImGui::TableHeadersRow();
    for (int c = 0; c < 2; ++c) {
        const auto& regs = mb.via[c].ay;
        ImGui::TableNextColumn(); ImGui::Text("AY%d", c);
        ImGui::TableNextColumn(); ImGui::Text("$%02X", regs[6] & 31);
        ImGui::TableNextColumn(); ImGui::Text("$%04X", regs[11] | (regs[12] << 8));
        ImGui::TableNextColumn(); ImGui::Text("$%X", regs[13] & 15);
    }
    ImGui::EndTable();
}

// A register name and the corresponding value on each physical chip.
void drawMockingboardRegisters(const MockingboardView& mb, bool via)
{
    const int chips = via && mb.sharedVia ? 1 : 2;
    if (!ImGui::BeginTable("registers", chips + 1, kChipTable)) return;
    ImGui::TableSetupColumn("Register", ImGuiTableColumnFlags_WidthStretch, 2.5f);
    for (int c = 0; c < chips; ++c) {
        char name[32];
        if (via) std::snprintf(name, sizeof name, "VIA%d $C%d%02X", c + 1, mb.slot, c * 0x80);
        else std::snprintf(name, sizeof name, "AY%d", c);
        ImGui::TableSetupColumn(name, ImGuiTableColumnFlags_WidthStretch, via ? 1.5f : 1.0f);
    }
    ImGui::TableHeadersRow();
    pom2::ScopedMonoFont mono;
    for (int r = 0; r < 16; ++r) {
        ImGui::TableNextColumn();
        if (via) ImGui::Text("+%X  %s", r, pom2::via6522RegisterName(r));
        else ImGui::Text("R%-2d %s", r, kAyRegisterNames[r]);
        for (int c = 0; c < chips; ++c) {
            ImGui::TableNextColumn();
            const int value = via ? mb.via[c].registers[r] : mb.via[c].ay[r];
            const bool selected = !via && mb.via[c].selectedAyRegister == r;
            if (selected)
                ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, ImGui::GetColorU32(ImGuiCol_Header));
            ImGui::Text("$%02X", value);
            if (ImGui::IsItemHovered()) {
                if (via) ImGui::SetTooltip("$%04X = %d", 0xC000 + (mb.slot << 8) + c * 0x80 + r, value);
                else ImGui::SetTooltip("R%d = %d%s", r, value, selected ? " · Selected by AY" : "");
            }
        }
    }
    ImGui::EndTable();
}

void drawMockingboardBus(const MockingboardView& mb)
{
    if (!ImGui::BeginTable("bus", 3, kChipTable)) return;
    ImGui::TableSetupColumn("Bus activity");
    for (int c = 0; c < 2; ++c) {
        char name[32];
        std::snprintf(name, sizeof name, "AY%d ($C%d%02X)", c, mb.slot, c * 0x80);
        ImGui::TableSetupColumn(name);
    }
    ImGui::TableHeadersRow();
    ImGui::TableNextColumn();
    ImGui::TextUnformatted("Selected register");
    for (const auto& chip : mb.via) {
        ImGui::TableNextColumn();
        if (chip.selectedAyRegister < 0) ImGui::TextDisabled("None");
        else ImGui::Text("R%d", chip.selectedAyRegister);
    }
    constexpr const char* commands[] = {"Inactive", "Read", "Write", "Latch"};
    ImGui::TableNextColumn();
    ImGui::TextUnformatted("AY command");
    for (const auto& chip : mb.via) {
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(chip.ayCommand < 4 ? commands[chip.ayCommand] : "Unknown");
    }
    using Chip = pom2::AudioCoordinator::ViaAySnapshot;
    const auto row = [&](const char* label, uint32_t Chip::*field) {
        ImGui::TableNextColumn(); ImGui::TextUnformatted(label);
        for (const auto& chip : mb.via) {
            ImGui::TableNextColumn(); ImGui::Text("%u", chip.*field);
        }
    };
    row("VIA writes", &Chip::viaWrites);
    row("AY writes", &Chip::ayWrites);
    row("AY resets", &Chip::ayResets);
    row("Latch", &Chip::cmdLatch);
    row("Write", &Chip::cmdWrite);
    row("Read", &Chip::cmdRead);
    row("Inactive", &Chip::cmdInactive);
    ImGui::EndTable();
}
} // namespace

void MainWindow::renderMockingboardPanelWindow()
{
    if (!show(pom2::PanelId::Mockingboard)) return;

    ImGui::SetNextWindowPos (ImVec2(720, 45),  ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(380, 540), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Mockingboard (VIA + AY state)",
                      &show(pom2::PanelId::Mockingboard),
                      ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }

    const auto mb = audioCoordinator_->captureMockingboard(mockingboardPanelSlot_);
    if (!mb.plugged) {
        ImGui::TextWrapped("No Mockingboard installed. Open Devices → Slot Configuration to add one.");
        ImGui::End();
        return;
    }
    char slotLabel[16];
    std::snprintf(slotLabel, sizeof slotLabel, "Slot %d", mb.slot);
    if (mb.slots.size() > 1) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
        if (ImGui::BeginCombo("##slot", slotLabel)) {
            for (int slot : mb.slots) {
                char name[16];
                std::snprintf(name, sizeof name, "Slot %d", slot);
                if (ImGui::Selectable(name, slot == mb.slot)) mockingboardPanelSlot_ = slot;
            }
            ImGui::EndCombo();
        }
    } else ImGui::TextUnformatted(slotLabel);
    ImGui::SameLine();
    if (mb.slotIrq) ImGui::TextColored(ImVec4(1.0f, 0.68f, 0.3f, 1.0f), "/IRQ asserted");
    else ImGui::TextDisabled("/IRQ released");
    ImGui::SameLine();
    ImGui::TextDisabled("Volume %.0f%%%s", mb.volume * 100.0f, mb.muted ? " (muted)" : "");

    if (ImGui::BeginTabBar("##mb_inspector", ImGuiTabBarFlags_FittingPolicyScroll)) {
        if (ImGui::BeginTabItem("Voices")) {
            drawMockingboardVoices(mb);
            drawAyVoicingCombo(*settings);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("AY Inspector")) {
            ayTracePanel_.mb.render(*controller, mb.slot);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Envelope A/B")) {
            ayTracePanel_.render(*controller, mb.slot);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("IRQ & timers")) {
            drawViaInterrupts(mb.via, mb.sharedVia ? 1 : 2);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("VIA")) {
            if (mb.sharedVia) ImGui::TextWrapped("Mockingboard 4c shares VIA1 at $C%d00 and $C%d80.", mb.slot, mb.slot);
            drawMockingboardRegisters(mb, true);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("AY registers")) {
            drawMockingboardRegisters(mb, false);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Bus")) {
            drawMockingboardBus(mb);
            ImGui::EndTabItem();
        }

        const auto& ssiSnap = mb.ssi;
        if (mb.hasSsi && ImGui::BeginTabItem("Speech")) {
            ImGui::TextColored(ImVec4(0.7f, 0.85f, 1.0f, 1.0f),
                               "Sound II SSI263  $C%d40-$C%d44", mb.slot, mb.slot);
            if (ssiSnap.powerDown) {
                ImGui::TextColored(ImVec4(0.7f, 0.7f, 0.4f, 1.0f),
                                   "  CTL=1  →  POWER DOWN (silent)");
            }
            ImGui::TextColored(ssiSnap.aRequest
                                 ? ImVec4(1.0f, 0.6f, 0.2f, 1.0f)
                                 : ImVec4(0.5f, 0.5f, 0.5f, 1.0f),
                               "A/!R: %s",
                               ssiSnap.aRequest ? "REQUEST" : "running");
            const auto& via2 = mb.via[1].registers;
            ImGui::TextWrapped("VIA2 CA1 interrupt %s, flag %s",
                               (via2[14] & 0x02) ? "enabled" : "disabled",
                               (via2[13] & 0x02) ? "pending" : "clear");
            ImGui::TextWrapped("Phoneme $%02X (%d)  remaining %d cycles",
                        ssiSnap.currentPhoneme, ssiSnap.currentPhoneme,
                        ssiSnap.phonemeRemainingCycles);
            ImGui::TextWrapped("Writes since reset %u  |  IRQ %s",
                        ssiSnap.phonemeWriteCount,
                        ssiSnap.irqEnabled ? "enabled" : "disabled");
            ImGui::TextWrapped("Registers  $00=%02X  $01=%02X  $02=%02X  $03=%02X  $04=%02X",
                        ssiSnap.regs[0], ssiSnap.regs[1], ssiSnap.regs[2],
                        ssiSnap.regs[3], ssiSnap.regs[4]);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    ImGui::End();
}
