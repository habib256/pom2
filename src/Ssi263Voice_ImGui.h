// POM2 — GPL-3.0-or-later
#pragma once

#include "Settings.h"
#include "Ssi263.h"
#include "imgui.h"

namespace pom2 {

inline void drawSsi263VoiceCombo(Settings& settings)
{
    using V = Ssi263::Voice;
    const bool haveRom = Ssi263::nativeAvailable();
    const auto preference = settings.getString("ssi263_voice", "auto");
    const V requested = Ssi263::voiceFromSetting(preference);
    // Only the three explicit settings name a voice. Other values use auto,
    // just as they do when the audio coordinator reloads the setting.
    const bool isAutomatic = preference != Ssi263::voiceSettingName(requested);
    const char* automatic = haveRom ? "Automatic (chip model)" : "Automatic (recorded phonemes)";
    const char* names[] = {"Recorded phonemes", "Formant synthesis",
                           "Chip model (parameter ROM)"};
    const char* preview = names[static_cast<int>(requested)];
    if (isAutomatic)
        preview = automatic;
    else if (requested == V::Native && !haveRom)
        preview = "Chip model (using recordings)";
    ImGui::SetNextItemWidth(14.0f * ImGui::GetFontSize());
    if (ImGui::BeginCombo("Speech chip voice", preview)) {
        if (ImGui::Selectable(automatic, isAutomatic)) {
            settings.setString("ssi263_voice", "auto");
            Ssi263::setVoice(Ssi263::voiceFromSetting("auto"));
        }
        for (int i = 0; i < 3; ++i) {
            const V v = static_cast<V>(i);
            const bool usable = v != V::Native || haveRom;
            if (!usable) ImGui::BeginDisabled();
            if (ImGui::Selectable(names[i], preference == Ssi263::voiceSettingName(v))) {
                Ssi263::setVoice(v);
                settings.setString("ssi263_voice", Ssi263::voiceSettingName(v));
            }
            if (!usable) {
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("Needs %s (the SSI-263A parameter ROM,\n"
                                      "2 KiB) - not shipped with POM2.",
                                      Ssi263NativeVoice::kRomPath);
            }
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("SSI 263 speech (Mockingboard, Phasor, Echo).\n"
                          "Chip model: computed from the chip's parameter ROM\n"
                          "and circuit. Automatic selects it when its ROM is present.\n"
                          "Recorded: pitch writes do not retune the recordings.\n"
                          "Filter register $FF mutes playback.\n"
                          "Formant: an older model from the registers, never\n"
                          "measured against the chip.");
}

} // namespace pom2
