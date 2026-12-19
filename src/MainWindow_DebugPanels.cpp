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
#include "DebugCoordinator.h"
#include "EmulationController.h"
#include "Rewind_ImGui.h"
#include "Settings.h"
#include "debugger/Debugger_ImGui.h"
#include "imgui.h"

#include <utility>

void MainWindow::renderMemoryViewerWindow()
{
    // The whole body — the eight windows, the ONE locked copy they share,
    // and what they ask of the machine applied after the lock is released —
    // belongs to DebugCoordinator. The ordering is the reason it is one
    // unit: the write sink re-takes stateMutex to push each poke through
    // Memory::memWrite like a CPU store, and that mutex is non-recursive.
    // The Debugger lends its labels, its Go to parser and its menu actions.
    debugCoordinator_->renderMemoryViewers(*debuggerPanel);
}

void MainWindow::driveRewindHold(bool held)
{
    // Edge-detect: hold → step the machine backwards one frame; release →
    // resume live from the rewound point. No-op when recording is off
    // (holdRewind/beginScrub bail out), so it never surprises a non-user.
    if (held)                  rewindPanel_->holdRewind(*controller, 1);
    else if (rewindHeldPrev_)  rewindPanel_->releaseHold(*controller);
    rewindHeldPrev_ = held;
}

void MainWindow::toggleMachinePause()
{
    // Releasing F6 completes the rewind gesture before a manual pause or
    // resume can take effect.
    if (rewindHeldPrev_) return;
    using Mode = EmulationController::Mode;
    const bool pausing = controller->getMode() == Mode::Running;
    controller->setMode(pausing ? Mode::Stopped : Mode::Running);
    // An open Debugger comes forward on the PC (a closed one stays closed).
    if (pausing) debuggerPanel->focusOnUserPause();
}

void MainWindow::renderRewindWindow(float deltaSeconds)
{
    if (!show(pom2::PanelId::Rewind)) return;
    auto result = rewindPanel_->render("Rewind", show(pom2::PanelId::Rewind), *controller, deltaSeconds);
    // The one rewind setting a user actually tunes had no key at all: the
    // ring came back at its 30 s default every launch. Persisted in SECONDS
    // (not frames) because the frame budget depends on the profile's refresh
    // rate, and the profile can change between sessions.
    if (result.historySecondsChanged > 0) {
        settings->setInt("rewind_history_seconds",
                         result.historySecondsChanged);
        settings->save();
    }
    if (!result.statusMessage.empty()) {
        tapeStatusMessage = std::move(result.statusMessage);
        tapeStatusUntil   = lastFrameTime + 3.0;
    }
}
