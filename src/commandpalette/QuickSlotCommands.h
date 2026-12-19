// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "QuickSlots.h"
#include <array>
#include <string>

namespace pom2 {
struct QuickSlotCommand {
    QuickSlots::Action action;
    int slot;
    std::string id;
    std::string shortcut;
    std::string menuLabel;
    std::string paletteLabel;
};

// Keep stable command IDs for the dispatcher and both sets of user-visible
// labels. The menu groups saves and loads, the palette pairs them by slot.
struct QuickSlotCommands {
    using Action = QuickSlots::Action;
    std::array<QuickSlotCommand, 9> saves, loads;
    QuickSlotCommand saveNew{Action::SaveNew, 0, "session.quicksave.new", "Ctrl+Alt+Shift+0",
                             "Save the state to a new file", "Save the state to a new file"};
    QuickSlotCommand undo{Action::UndoLoad, 0, "session.undoload", "Ctrl+Alt+0",
                          "Undo the last quick load", "Undo the last quick load"};

    QuickSlotCommands()
    {
        for (int i = 0; i < 9; ++i) {
            const auto n = std::to_string(i + 1);
            saves[i] = {Action::Save, i + 1, "session.quicksave." + n, "Ctrl+Alt+Shift+" + n,
                        "Save to slot " + n, "Quick save to slot " + n};
            loads[i] = {Action::Load, i + 1, "session.quickload." + n, "Ctrl+Alt+" + n,
                        "Load slot " + n, "Quick load slot " + n};
        }
    }

    const QuickSlotCommand* find(const std::string& id) const
    {
        if (id == saveNew.id) return &saveNew;
        if (id == undo.id) return &undo;
        for (const auto& cmd : saves) if (cmd.id == id) return &cmd;
        for (const auto& cmd : loads) if (cmd.id == id) return &cmd;
        return nullptr;
    }
};

inline const QuickSlotCommands& quickSlotCommands()
{
    static const QuickSlotCommands commands;
    return commands;
}
} // namespace pom2
