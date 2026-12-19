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

#pragma once

#include "AudioCoordinator.h"
#include "imgui.h"

#include <array>
#include <cstdint>

namespace pom2 {
class Settings;

namespace aypanel {
inline constexpr ImGuiTableFlags kChipTable = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH
                                     | ImGuiTableFlags_SizingStretchProp;

inline constexpr const char* kAyRegisterNames[] = {
    "Tone A fine", "Tone A coarse", "Tone B fine", "Tone B coarse",
    "Tone C fine", "Tone C coarse", "Noise period", "Mixer",
    "Level A", "Level B", "Level C", "Envelope fine", "Envelope coarse",
    "Envelope shape", "Port A", "Port B"
};

void drawAyVoicingCombo(Settings& settings);
bool beginVoiceTable(const char* id);
void drawAyVoiceRows(int chip, const std::array<uint8_t, 16>& regs);
void drawViaInterrupts(const std::array<AudioCoordinator::ViaAySnapshot, 2>& via, int chips);

} // namespace aypanel
} // namespace pom2
