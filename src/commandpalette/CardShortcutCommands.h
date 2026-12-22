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

#include "cardshortcuts/CardShortcutMenu.h"

#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace pom2 {

struct CardShortcutCommand {
    std::string id;
    const char* category;
    std::string label;
    bool enabled, checked;
    CardShortcutAction action;
};

// The palette and dispatcher use the same snapshot of the available actions.
// Never parse a slot number out of an unverified command string.
inline std::vector<CardShortcutCommand> cardShortcutCommands(const CardShortcutMachine& machine,
                                                            int monitor, bool premium)
{
    std::vector<CardShortcutCommand> commands;
    if (!machine.cfg) return commands;

    const auto family = [&](const char* prefix, const char* category, const char* title,
                            std::vector<CardShortcut> choices,
                            const std::vector<CardShortcutRemoval>& removals) {
        for (auto& c : choices) {
            std::string label = title + c.label;
            if (c.builtIn)                   label += " (built in)";
            else if (c.active)               label += " (slot " + std::to_string(c.slot) + ")";
            else if (!c.unavailable.empty()) label += " (" + c.unavailable + ")";
            else if (c.slot > 0)             label += " -> slot " + std::to_string(c.slot);
            else                             label += " (choose a slot)";
            commands.push_back({prefix + c.id, category, std::move(label),
                                c.unavailable.empty(), c.active, std::move(c)});
        }
        for (const auto& r : removals) {
            const auto slot = std::to_string(r.slot);
            commands.push_back({std::string(prefix) + "remove." + slot, category,
                std::string(title) + "remove the " + r.label + " (slot " + slot + ")",
                true, false, r});
        }
    };
    family("gfx.", "Graphics card", "Graphics card: ",
           graphicsCardChoices(machine), graphicsCardRemovals(machine));
    const bool own = planHasOwnPictureCard(machine);
    constexpr const char* labels[] = {
        "Card Monitor switch: the card's soft video switch",
        "Card Monitor switch: main screen shows the Apple",
        "Card Monitor switch: main screen shows the card"
    };
    for (int i = 0; i < 3; ++i)
        commands.push_back({"gfx.monitor." + std::to_string(i), "Graphics card",
                            labels[i], own, monitor == i, CardMonitorChoice{i}});

    family("mega.", "MEGA Audio", "MEGA Audio: ", megaAudioChoices(machine), {});
    family("z80.", "Z80 / CP/M", "Z80 / CP/M card: ",
           z80CardChoices(machine), z80CardRemovals(machine));
    // The toggle rebuilds the machine, which reseeds Slot Configuration's
    // draft: disabled while edits are staged there, as the MEGA Audio rows.
    const auto why = premiumSoftCardUnavailable(*machine.cfg);
    const bool staged = machine.stagedSlotChanges > 0;
    commands.push_back({"z80.premium", "Z80 / CP/M",
        "Z80 / CP/M card: Premium SoftCard //e (" +
            (!why.empty() ? why : staged ? std::string("apply or discard staged slot changes first")
                                         : std::string("aux slot")) + ")",
        why.empty() && !staged, why.empty() && premium, PremiumSoftCardToggle{}});
    return commands;
}

inline const CardShortcutCommand* enabledCardCommand(const std::vector<CardShortcutCommand>& commands,
                                                     std::string_view id)
{
    for (const auto& command : commands)
        if (command.enabled && command.id == id) return &command;
    return nullptr;
}

} // namespace pom2
