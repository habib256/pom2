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
#include "Ssi263.h"
#include "imgui.h"

#include <cstdint>

// ─── Echo+ ───────────────────────────────────────────────────────────────

void MainWindow::renderEchoPlusPanelWindow()
{
    if (!show(pom2::PanelId::EchoPlus)) return;

    ImGui::SetNextWindowPos (ImVec2(720, 45),  ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(420, 400), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Echo+ (SSI263 speech)", &show(pom2::PanelId::EchoPlus),
                      ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }

    const auto ep = audioCoordinator_->captureEchoPlus();
    if (!ep.plugged) {
        ImGui::TextDisabled("No Echo+ plugged. Use Devices → Slot "
                            "Configuration to assign it to a slot.");
        ImGui::End();
        return;
    }
    const auto& s = ep.chip;
    const bool slotIrq = ep.slotIrq;
    ImGui::Text("Slot %d  |  Volume: %.2f %s",
                ep.slot, ep.volume, ep.muted ? "(MUTED)" : "");
    ImGui::TextColored(slotIrq
                         ? ImVec4(1.0f, 0.6f, 0.2f, 1.0f)
                         : ImVec4(0.5f, 0.5f, 0.5f, 1.0f),
                       "Slot IRQ: %s", slotIrq ? "ASSERTED (low)" : "released");
    ImGui::Separator();

    // ── Live chip state ───────────────────────────────────────────────
    if (s.powerDown) {
        ImGui::TextColored(ImVec4(0.7f, 0.7f, 0.4f, 1.0f),
                           "CTL=1  →  POWER DOWN (silent)");
    } else {
        ImGui::Text("CTL=0  →  RUN");
    }
    const char* modeStr =
        (s.mode == pom2::Ssi263::MODE_IRQ_DISABLED)                    ? "00 IRQ disabled" :
        (s.mode == pom2::Ssi263::MODE_FRAME_IMMEDIATE_INFLECTION)      ? "01 Frame imm. infl." :
        (s.mode == pom2::Ssi263::MODE_PHONEME_IMMEDIATE_INFLECTION)    ? "10 Phon. imm. infl." :
        (s.mode == pom2::Ssi263::MODE_PHONEME_TRANSITIONED_INFLECTION) ? "11 Phon. trans. infl." :
                                                                          "??";
    ImGui::Text("Mode: %s  |  IRQ enable: %s",
                modeStr, s.irqEnabled ? "yes" : "no");
    ImGui::TextColored(s.aRequest
                         ? ImVec4(1.0f, 0.6f, 0.2f, 1.0f)
                         : ImVec4(0.5f, 0.5f, 0.5f, 1.0f),
                       "A/!R: %s", s.aRequest ? "REQUEST (phoneme done)"
                                              : "running");
    ImGui::Text("Current phoneme: $%02X (%d)",
                s.currentPhoneme, s.currentPhoneme);
    ImGui::Text("Duration remaining: %d cycles (≈ %.1f ms)",
                s.phonemeRemainingCycles,
                s.phonemeRemainingCycles / 1022.727);
    ImGui::Text("Phoneme writes since reset: %u",
                s.phonemeWriteCount);
    ImGui::Separator();

    // ── Register dump ──────────────────────────────────────────────────
    ImGui::TextDisabled("SSI263 registers ($Cs00-$Cs04):");
    const char* labels[5] = {
        "$00 DURPHON", "$01 INFLECT", "$02 RATEINF",
        "$03 CTTRAMP", "$04 FILFREQ"
    };
    for (int r = 0; r < 5; ++r) {
        ImGui::Text("%s = $%02X (%3u)", labels[r], s.regs[r], s.regs[r]);
    }
    ImGui::Separator();

    // ── Status footer ──────────────────────────────────────────────────
    ImGui::TextWrapped(
        "Audio: live, in the voice chosen in Audio Mixer > Speech chip voice "
        "(chip model, recorded phonemes or formant synthesiser), scaled by the "
        "AMP register. Power-down (CTL=1) or FILFREQ=$FF squelches output.");

    ImGui::End();
}
