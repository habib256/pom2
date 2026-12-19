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

#include "SlotCardPicker.h"

#include "AbstractionLevels_ImGui.h"
#include "IconsFontAwesome6.h"
#include "Pom2Theme.h"
#include "ResourcePaths.h"
#include "SlotCardCatalog.h"
#include "imgui.h"

#include <cfloat>
#include <cstdio>
#include <iterator>

namespace pom2::slots {
namespace {

std::string levelTag(const std::string& key)
{
    if (key.empty()) return {};
    const auto* e = pom2::abstractionEntryForCardKey(key);
    if (!e) return {};
    return std::string("  [") +
           (pom2::levelIsLle(e->level) ? "LLE" : "HLE") + "]";
}

void drawWarnings(Placement hints, bool duplicateKey)
{
    if (duplicateKey) {
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f),
                           "(one only)");
    }
    if (hints.mousePrefers4) {
        ImGui::TextColored(ImVec4(0.95f, 0.6f, 0.4f, 1.0f),
                           "(Extasie & friends want the mouse in slot 4)");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "Apple's mouse slot is 4. Software that scans the\n"
                "slots (A2DeskTop, MousePaint) will find it here,\n"
                "but French titles like Extasie call the slot-4\n"
                "firmware directly and will not see this card.");
    }
    if (hints.audioPrefers4) {
        ImGui::TextColored(ImVec4(0.95f, 0.6f, 0.4f, 1.0f),
                           "(some demos want it in slot 4)");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "Software that scans the slots (DIX, most music\n"
                "players) finds the card here. A few demos — MAD\n"
                "EFFECT among them — address it at $C4xx with no\n"
                "scan and hang without it: put it in slot 4 and\n"
                "move the mouse elsewhere for those.");
    }
    if (hints.videotermNeeds3) {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f),
                           "(firmware only works in slot 3)");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "The Videoterm firmware (v2.4) programs its CRTC at\n"
                "$C0B0/$C0B1 — slot 3's I/O addresses — whatever\n"
                "slot it runs from. Videx: \"The Videoterm must be\n"
                "installed in slot 3.\" Use PR#3.");
    }
    if (hints.slot3 == Slot3Warning::Printer) {
        ImGui::TextColored(ImVec4(0.95f, 0.6f, 0.4f, 1.0f),
                           "(80-col firmware owns slot 3 — use 1)");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "On a //e the internal 80-column firmware uses the "
                "slot-3 screen holes ($0478+3, $057B, $05FB…) for "
                "its own cursor state.\nA printer card in that slot "
                "shares them and prints one character per line.\n"
                "Move it to slot 1 (or 2/4/5/7) — same as on real "
                "hardware.");
    }
    if (hints.slot3 == Slot3Warning::Mouse || hints.slot3 == Slot3Warning::Other) {
        const bool isMouse = hints.slot3 == Slot3Warning::Mouse;
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f),
                           isMouse
                               ? "(invisible in slot 3 — use 4)"
                               : "(slot 3 $C300 window is dead)");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                isMouse
                ? "On a //e the internal 80-column firmware owns "
                  "$C300-$C3FF, so a card there has NO $Cs00 page the "
                  "guest can reach.\nSoftware finds the mouse by "
                  "scanning slots for the Apple signature ($Cn05=$38, "
                  "$Cn07=$18, $Cn0B=$01, $Cn0C=$20) — at $C300 it "
                  "reads the 80-column firmware instead and decides "
                  "there is no mouse.\nA2DeskTop, MousePaint and "
                  "MultiScribe then run keyboard-only.\nMove it to "
                  "slot 4 (Apple's own slot for it), or 5/7 — same as "
                  "on real hardware."
                : "On a //e the internal 80-column firmware owns "
                  "$C300-$C3FF, so slot 3's I/O SELECT never asserts "
                  "and NOTHING in the card's $C300 page is "
                  "reachable.\nThat kills any card that needs it — "
                  "firmware the guest scans for, and registers too: a "
                  "Mockingboard addresses its VIAs through that "
                  "window, so it goes silent there.\nA card that "
                  "only uses its $C0nX soft switches still works.\n"
                  "On real hardware slot 3 belongs to the 80-column "
                  "card.");
    }
}

} // namespace

void drawCardPicker(const Connector& row, const ProfileConfig& cfg, float gutter,
                    const std::string& live, std::string& selectedKey, bool duplicateKey,
                    bool mouseAvailable)
{
    // Do not rewrite an out-of-place selection while drawing a row. That
    // would create a phantom edit even immediately after Revert.
    const bool outOfPlace = !acceptsCard(row, selectedKey);
    const std::string preview =
        selectedKey.empty()
            ? std::string("(empty)")
            : std::string(cardLabelForKey(selectedKey)) + levelTag(selectedKey) +
                  (outOfPlace ? std::string("  (on another connector)")
                              : std::string());

    // A staged row is marked where the user is looking.
    const bool staged = (selectedKey != live);
    if (staged) {
        ImGui::PushStyleColor(ImGuiCol_Text,
            ImGui::ColorConvertU32ToFloat4(pom2::palette().accent));
        ImGui::TextUnformatted(ICON_FA_CIRCLE_DOT);
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Staged. Currently plugged: %s",
                              live.empty()
                                  ? "(empty)"
                                  : cardLabelForKey(live));
        ImGui::SameLine(0.0f, 0.0f);
    }
    ImGui::TextUnformatted(row.label.c_str());
    ImGui::SameLine(gutter);
    ImGui::SetNextItemWidth(-FLT_MIN);
    char comboId[24];
    std::snprintf(comboId, sizeof(comboId), "##slotcombo%d", row.slot);
    if (duplicateKey) ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 96, 96, 255));
    if (ImGui::BeginCombo(comboId, preview.c_str())) {
        // Only the mouse status is displayed when the combo is closed.
        // Probe the other firmware files once per open picker.
        const Firmware roms{mouseAvailable, mouseAwRomPresent(),
                            !findResource("roms/341-0437-a.bin").empty(),
                            cffaRomPresent(), videotermRomsPresent()};
        struct Unavailable { const char* label; const char* reason; };
        Unavailable unavailable[std::size(kCardTypes)];
        std::size_t count = 0;
        bool shown = false;
        for (const auto& ct : kCardTypes) {
            if (!acceptsCard(row, ct.key)) continue;
            const char* why = profileConflict(cfg, ct.key);
            if (!why) why = roms.missingReason(ct.key);
            if (why) {
                unavailable[count++] = {ct.label, why};
                continue;
            }
            shown = true;
            const bool selected = (ct.key == selectedKey);
            const std::string itemLabel = ct.label + levelTag(ct.key);
            if (ImGui::Selectable(itemLabel.c_str(), selected))
                selectedKey = ct.key;
            if (const auto* ae = pom2::abstractionEntryForCardKey(ct.key);
                ae && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s\n%s",
                                  pom2::levelName(ae->level),
                                  ae->modelled);
            if (selected) ImGui::SetItemDefaultFocus();
        }
        if (count) {
            if (shown) ImGui::Separator();
            ImGui::TextDisabled("Not available on this machine");
            ImGui::BeginDisabled();
            for (std::size_t i = 0; i < count; ++i) {
                ImGui::Selectable(unavailable[i].label, false);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s", unavailable[i].reason);
            }
            ImGui::EndDisabled();
        }
        ImGui::EndCombo();
    }
    if (duplicateKey) ImGui::PopStyleColor();
    // The combo fills its row. Keep advice below it, even in narrow docks.
    ImGui::Indent(gutter);
    ImGui::PushTextWrapPos(0.0f);
    drawWarnings(placement(cfg, row.slot, selectedKey), duplicateKey);
    ImGui::PopTextWrapPos();
    ImGui::Unindent(gutter);
}

} // namespace pom2::slots
