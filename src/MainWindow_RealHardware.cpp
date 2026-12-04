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

// Tools ▸ Real hardware: the window of POM2's host for a real Apple II
// (RealHardware_ImGui.h, docs/adt_server_plan.md step 2). Built on first use;
// it owns its server thread, stopped when the window closes. A .po / .hdv
// dropped on it fills a Volumes field (routeRealHardwareDrop, called from
// onFileDrop in MainWindow_Input.cpp).

#include "MainWindow.h"

#include "RealHardware_ImGui.h"
#include "Settings.h"

#include <GLFW/glfw3.h>

#include <string>

void MainWindow::renderRealHardwareWindow()
{
    // Drawn every frame (the registry's `always`): the frame the window is
    // closed, its server stops — a port served from a window nobody can see
    // would go on writing into the volumes.
    bool& open = show(pom2::PanelId::RealHardware);
    if (!open) { if (realHardware_) realHardware_->stop(); return; }
    if (!realHardware_) realHardware_ = std::make_unique<pom2::RealHardwarePanel>(*settings);
    realHardware_->render(open, *settings, settingsReadOnly());
}

bool MainWindow::routeRealHardwareDrop(int count, const char** paths, bool atPointer)
{
    // Only onto the window itself — under the drop point, or in front when
    // the host gives no point — so a disk dropped on a drive still goes to
    // the drive. Runs inside glfwPollEvents, between two frames: the
    // window's place is the one it was drawn at.
    if (!realHardware_) return false;
    double x = 0, y = 0;
    if (atPointer && window) glfwGetCursorPos(window, &x, &y);
    if (!realHardware_->takesDrop(atPointer && window, static_cast<float>(x), static_cast<float>(y)))
        return false;
    bool taken = false;
    for (int i = 0; i < count; ++i)
        if (paths[i] && realHardware_->offerVolume(paths[i])) taken = true;
    return taken;
}
