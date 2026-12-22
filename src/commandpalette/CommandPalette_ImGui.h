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

// CommandPalette_ImGui — fuzzy "type what you want" launcher (Ctrl+Shift+P).
//
// When it was written POM2 had 42 menu items across 8 menus and ~33
// toggleable panels (49 panels in the palette today), and only keyboard
// shortcuts. Finding "Mockingboard" means
// remembering it lives under Devices ▸ Sound; finding the char-ROM locale
// means remembering it is a toolbar combo and not a menu at all. The palette
// removes the remembering: type "mock", "amber", "pal", "eject" and hit Enter.
//
// Same snapshot/result contract as the other `*_ImGui` panels: the host
// (`MainWindow`) fills a command list every frame the palette is open, the palette does
// the matching and the keyboard work, and returns the id of whatever the user
// picked. The palette never touches the emulator — it doesn't even know what a
// command *does*, only its label. That keeps dispatch in one place
// (`MainWindow::runCommand`) and makes a command's availability the host's
// business.

#ifndef POM2_COMMANDPALETTE_IMGUI_H
#define POM2_COMMANDPALETTE_IMGUI_H

#include <string>
#include <utility>
#include <vector>

namespace pom2 {
struct Palette;

class CommandPalette_ImGui
{
public:
    struct Command {
        std::string id;        ///< Stable dispatch key, never shown.
        std::string label;     ///< What the user reads and searches.
        std::string category;  ///< Grouping hint, shown dimmed ("Devices").
        std::string shortcut;  ///< Key hint, right-aligned ("F6"), may be empty.
        /// Greyed and unselectable. Kept in the list rather than filtered out:
        /// seeing "Phasor (no card plugged)" teaches where the thing lives,
        /// which silently omitting it does not.
        bool enabled = true;
        /// Toggle state, drawn as a check. Purely informational.
        bool checked = false;
    };

    struct Result {
        bool        executed = false;
        std::string commandId;
    };

    /// Show the palette and reset the query/selection. Idempotent while open.
    void open();
    void close();
    bool isOpen() const { return open_; }

    /// Replace the command list. The host calls this every frame the palette
    /// is open so `enabled` / `checked` track live machine state.
    void setCommands(std::vector<Command> cmds) { commands_ = std::move(cmds); }

    /// Draw and handle input. Returns the picked command, if any.
    Result render(const Palette& pal);

private:
    bool                 open_        = false;
    bool                 focusQueued_ = false;
    int                  selected_    = 0;
    char                 query_[128]  = {};
    std::vector<Command> commands_;
    /// Indices into `commands_` that matched, best first. Rebuilt each frame;
    /// a member rather than a local so the buffer is reused.
    std::vector<int>     matches_;
};

/// Case-insensitive fuzzy subsequence score. Returns a value >= 0 when every
/// character of `needle` appears in `hay` in order, or -1 when it does not.
/// An empty needle matches everything with score 0. Exposed for testing.
int fuzzyScore(const char* needle, const char* hay);

} // namespace pom2

#endif // POM2_COMMANDPALETTE_IMGUI_H
