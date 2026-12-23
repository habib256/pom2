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

#include "NoSlotClock_ImGui.h"

#include "imgui.h"

namespace pom2 {
void drawClockPanel(ClockPanelState& clock)
{
    ImGui::Checkbox("Enabled", &clock.enabled);
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Dallas DS1216E SmartWatch — virtual chip under a ROM.\n"
            "Motherboard placement (AppleWin parity):\n"
            "  II / II+   : under Monitor ROM at $F800-$FFFF\n"
            "  //e / //c  : under $C300 + $C800 internal ROM\n"
            "The ProDOS NSC drivers (NS.CLOCK.SYSTEM) scan slot 3's\n"
            "ROM, then slots 1-7, then $C800 — never the Monitor ROM —\n"
            "so on a II+ the chip must also sit under a card's ROM.\n"
            "Drivers walk the 64-bit key 0x5CA33AC55CA33AC5 (A0 = next\n"
            "bit), then read 64 clock bits on D0 via A2=1 reads.");
    }
    {
        // Which slot card's ROM the chip also sits under. 0 = none.
        static const char* kSocket[] = {
            "motherboard ROM only", "slot 1 card ROM", "slot 2 card ROM",
            "slot 3 card ROM", "slot 4 card ROM", "slot 5 card ROM",
            "slot 6 card ROM", "slot 7 card ROM" };
        int socket = clock.slot < 0 ? 0 : clock.slot;
        if (ImGui::Combo("Also under", &socket, kSocket, IM_ARRAYSIZE(kSocket)))
            clock.slot = socket == 0 ? -1 : socket;
        ImGui::SameLine();
        ImGui::TextDisabled("(?)");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip(
                "A real SmartWatch went into a peripheral card's ROM socket\n"
                "(Grappler+, Videoterm, Super Serial). Only answers while a\n"
                "card is plugged in that slot. Needed on a II/II+ for ProDOS\n"
                "to see a clock; harmless elsewhere.");
        }
    }

    ImGui::Separator();
    const auto phase = clock.phase;
    const char* phaseName = (phase == pom2::NoSlotClock::Phase::Idle)
        ? "idle (pass-through)"
        : (phase == pom2::NoSlotClock::Phase::MatchingKey)
            ? "matching magic key"
            : "reading clock register";
    ImGui::Text("Phase: %s", phaseName);
    ImGui::Text("Key bits matched : %d / 64", clock.keyBitsMatched);
    ImGui::Text("Clock bits read  : %d / 64", clock.clockBitsRead);

    ImGui::Separator();
    ImGui::TextWrapped(
        "ProDOS 8 has no built-in No-Slot Clock support at any version: "
        "run a driver such as NS.CLOCK.SYSTEM (a2stuff prodos-drivers). "
        "Place a ThunderClock card in a slot instead for software that "
        "expects one.");
}

} // namespace pom2
