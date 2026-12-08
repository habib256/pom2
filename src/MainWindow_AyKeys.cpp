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

// MainWindow_AyKeys — Tools > AY Keyboard in the window: the panel's draw,
// its place on the audio bus, and the drop route for AY tunes. The window
// itself is src/aykeys/ (AyKeysEditor.h); its host is Pom2AyKeysHost.h.

#include "MainWindow.h"

#include "Pom2AyKeysHost.h"
#include "aykeys/AyKeysEditor.h"
#include "aykeys/AyTuneLoader.h"
#include "imgui.h"
#include "Utf8Path.h"

#include <filesystem>
#include <string>

void MainWindow::renderAyKeysWindow()
{
    // Drawn every frame (the registry's `always`): the frame it is closed,
    // the keyboard grab goes and the tune pauses — a tool that went on
    // playing after its window was shut would be sound from nowhere.
    bool& open = show(pom2::PanelId::AyKeys);
    if (!open) {
        ayKeysEditor_->onWindowClosed();
        return;
    }
    // On the bus while open. The registration is idempotent, and it has to
    // be renewed: a profile switch or a Slot Configuration Apply unregisters
    // every source (MainWindow::unregisterAllAudioSources).
    registerAudioSource(&ayKeysHost_->audio());
    ImGui::SetNextWindowSize(ImVec2(820, 470), ImGuiCond_FirstUseEver);
    // A tab hidden behind another in its dock group is not closed: the tune
    // keeps playing, only the keyboard grab is dropped.
    if (ImGui::Begin("AY Keyboard", &open)) ayKeysEditor_->render();
    else                                    ayKeysEditor_->onWindowHidden();
    ImGui::End();
}

bool MainWindow::routeAyTuneDrop(int count, const char** paths)
{
    // By name, as every other drop route here is chosen; the window then
    // reads the file by CONTENT and says in its status line what it is (an
    // LHA-packed .ym is named as such, not called corrupt).
    for (int i = 0; i < count; ++i) {
        if (!paths[i] || !aykeys::isTuneFileName(paths[i])) continue;
        // Opened, not focused: this runs inside glfwPollEvents, between two
        // ImGui frames, where focusing a window is not ImGui's to do.
        show(pom2::PanelId::AyKeys) = true;
        // A load that failed says why, not the name as if it had loaded.
        tapeStatusMessage = ayKeysEditor_->loadFile(paths[i])
                                ? "AY Keyboard: " + pom2::utf8(std::filesystem::u8path(paths[i]).filename())
                                : "AY Keyboard: " + ayKeysEditor_->status();
        tapeStatusUntil = lastFrameTime + 4.0;
        return true;
    }
    return false;
}
