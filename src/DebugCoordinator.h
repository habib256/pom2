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

// Coordinates host-side debug tooling with the emulation state boundary.
// It owns the Memory Viewers — up to eight windows at once (Grouik's
// request, 2026-11-30; MemoryViewerPolicy.h says why a pool of eight) — and
// enforces their contract: ONE lock per frame copies what every open viewer
// needs, the viewers draw unlocked, and what they ask of the machine (a byte
// typed in, a breakpoint, run to here) is applied after, each action taking
// the lock itself.

#ifndef POM2_DEBUG_COORDINATOR_H
#define POM2_DEBUG_COORDINATOR_H

#include "memoryviewer/MemoryViewerPolicy.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

class EmulationController;
class MemoryViewer_ImGui;
struct MemoryViewerFrame;

namespace pom2 {

class Debugger_ImGui;

class DebugCoordinator
{
public:
    explicit DebugCoordinator(EmulationController& controller);
    ~DebugCoordinator();

    DebugCoordinator(const DebugCoordinator&) = delete;
    DebugCoordinator& operator=(const DebugCoordinator&) = delete;

    /// The viewer the entry points elsewhere talk to: the one focused last
    /// when it is open, else the first one open, else viewer 1.
    MemoryViewer_ImGui& memoryViewer() noexcept;
    const MemoryViewer_ImGui& memoryViewer() const noexcept;
    MemoryViewer_ImGui& memoryViewer(int index) noexcept;

    /// The viewers' "open" flags live in the panel registry (catalog rows
    /// MemViewer … MemViewer8); bound once, by MainWindow.
    void bindViewerFlags(std::function<bool&(int index)> flag) { flag_ = std::move(flag); }

    /// Draw every open viewer, one lock for all of them, then apply what
    /// they asked (the Debugger's breakpoints, Watch, listing). Call it
    /// every frame, open or not (it is free while every viewer is closed).
    void renderMemoryViewers(Debugger_ImGui& debugger);

    /// "Show $xxxx in the Memory Viewer" from another window: the viewer
    /// focused last if it is open, else the first one open, else viewer 1,
    /// opened and brought forward.
    void showInMemoryViewer(uint16_t addr);
    /// "New Memory Viewer": the first one closed, opened at `addr` (or where
    /// the viewer focused last stands). False when all eight are open.
    bool openNewViewer(int addr = -1);
    bool anyViewerOpen() const;

    /// Palette commands: `memviewer.new`, and `memviewer.hex` /
    /// `memviewer.code` (the viewer focused last — or the one opened last —
    /// switches view). False for any other id.
    bool runCommand(const std::string& id);

    /// Every viewer's choices, as the settings value `memory_viewer_state`.
    std::string settingsText() const;
    void setSettingsText(std::string_view text);

private:
    EmulationController& controller_;
    std::array<std::unique_ptr<MemoryViewer_ImGui>, memview::kViewerCount> viewers_;
    std::unique_ptr<MemoryViewerFrame> frame_;
    std::function<bool&(int)> flag_;
    int lastFocused_ = -1;
    /// Bring this viewer's window forward at its next draw.
    std::array<bool, memview::kViewerCount> focusNext_{};

    std::array<bool, memview::kViewerCount> openFlags() const;
    int target() const;
};

} // namespace pom2

#endif // POM2_DEBUG_COORDINATOR_H
