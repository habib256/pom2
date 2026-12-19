// SPDX-License-Identifier: GPL-3.0-or-later
#include "commandpalette/QuickSlotCommands.h"
#include "KeyChord.h"
#include <cstdio>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #expr); return 1; } } while (false)

int main()
{
    using namespace pom2::keychord;
    using Action = pom2::QuickSlots::Action;
    const auto& commands = pom2::quickSlotCommands();
    for (int digit = 0; digit <= 9; ++digit) {
        const auto n = std::to_string(digit);
        for (bool shift : {false, true}) {
            const auto chord = quickSlotChord(kKey0 + digit,
                kModControl | kModAlt | (shift ? kModShift : 0), false, false, false);
            const auto id = shift ? (digit ? "session.quicksave." + n : "session.quicksave.new")
                                  : (digit ? "session.quickload." + n : "session.undoload");
            const auto* cmd = commands.find(id);
            CHECK(cmd && cmd->slot == chord.slot);
            CHECK(cmd->shortcut == (shift ? "Ctrl+Alt+Shift+" : "Ctrl+Alt+") + n);
            CHECK(!cmd->menuLabel.empty() && !cmd->paletteLabel.empty());
            switch (chord.action) {
            case QuickSlotKey::Save: CHECK(cmd->action == Action::Save); break;
            case QuickSlotKey::Load: CHECK(cmd->action == Action::Load); break;
            case QuickSlotKey::SaveNew: CHECK(cmd->action == Action::SaveNew); break;
            case QuickSlotKey::UndoLoad: CHECK(cmd->action == Action::UndoLoad); break;
            case QuickSlotKey::None: return 1;
            }
        }
    }
    CHECK(!commands.find("session.quickload.0"));
    CHECK(!commands.find("session.quicksave.10"));
    CHECK(!commands.find("session.quickload.1x"));
}
