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
#include "EmulationController.h"
#include "Voxel3DRenderer.h"
#include "mouseinspector/MouseInspector_ImGui.h"
#include "noslotclock/NoSlotClock_ImGui.h"
#include "voxelsettings/VoxelSettings_ImGui.h"

#include "IconsFontAwesome6.h"
#include "imgui.h"

#include <cstdio>

void MainWindow::renderNoSlotClockPanelWindow()
{
    if (!show(pom2::PanelId::NoSlotClock)) return;

    ImGui::SetNextWindowSize(ImVec2(420, 200), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("No-Slot Clock (Dallas DS1216E)###nsclockPanel",
                      &show(pom2::PanelId::NoSlotClock))) {
        ImGui::End();
        return;
    }

    // Capture the serial counters together, then draw without the CPU lock.
    const auto before = [&] {
        auto state = controller->lockState();
        const auto& clock = controller->noSlotClock();
        return pom2::ClockPanelState{clock.isEnabled(), clock.slot(), clock.phase(),
                                     clock.keyBitsMatched(), clock.clockBitsRead()};
    }();
    auto edited = before;
    pom2::drawClockPanel(edited);
    if (edited.enabled != before.enabled || edited.slot != before.slot) {
        auto state = controller->lockState();
        controller->noteWiringChangedLocked();
        auto& clock = controller->noSlotClock();
        if (edited.enabled != before.enabled) clock.setEnabled(edited.enabled);
        if (edited.slot != before.slot) clock.setSlot(edited.slot);
    }
    ImGui::End();
}

void MainWindow::renderVoxelSettingsWindow()
{
    if (!show(pom2::PanelId::VoxelSettings)) return;
    if (!voxel3d_) voxel3d_ = std::make_unique<pom2::Voxel3DRenderer>();
    pom2::drawVoxelSettings(show(pom2::PanelId::VoxelSettings), show(pom2::PanelId::Voxel),
                            *voxel3d_, voxelCam_);
}

// Machine ▸ Mouse buttons = fire buttons (issue #26). The Joystick panel
// carries the same controls; both write through the same setters.
void MainWindow::renderMousePaddleButtonsMenu()
{
    using namespace pom2::mousepaddle;
    if (!ImGui::BeginMenu(ICON_FA_COMPUTER_MOUSE "  Mouse buttons = fire buttons")) {
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "The host mouse buttons press the game-port buttons PB0-PB2\n"
                "($C061-$C063), the paddle / joystick fire buttons.\n"
                "Auto (default): only while no game controller is plugged in.");
        return;
    }
    const Mode cur = mousePaddleButtonsMode();
    if (ImGui::MenuItem("Off", nullptr, cur == Mode::Off)) setMousePaddleButtonsMode(Mode::Off);
    if (ImGui::MenuItem("Auto (no game controller plugged in)", nullptr, cur == Mode::Auto))
        setMousePaddleButtonsMode(Mode::Auto);
    if (ImGui::MenuItem("On (even with a controller)", nullptr, cur == Mode::On))
        setMousePaddleButtonsMode(Mode::On);
    ImGui::Separator();
    const Mapping map = mousePaddleButtonsMapping();
    const bool middleInert = !usable(mousePaddleLastCtx_, kMiddle);
    for (int pb = 0; pb < kPaddleButtons; ++pb) {
        char label[48];
        std::snprintf(label, sizeof(label), "PB%d ($C06%d) = %s###pb%d", pb, pb + 1,
                      buttonKey(map.pb[pb]), pb);
        if (ImGui::BeginMenu(label, cur != Mode::Off)) {
            for (int b = kNone; b < kHostButtons; ++b) {
                char item[48];
                std::snprintf(item, sizeof(item), "%s%s", buttonKey(b),
                              (b == kMiddle && middleInert) ? "  (inert: capture toggle)" : "");
                if (ImGui::MenuItem(item, nullptr, map.pb[pb] == b))
                    setMousePaddleButtonMapping(pb, b);
            }
            ImGui::EndMenu();
        }
    }
    ImGui::Separator();
    if (const char* why = inactiveReason(mousePaddleLastCtx_))
        ImGui::TextDisabled("Inactive now: %s", why);
    else
        ImGui::TextDisabled("Active now");
    ImGui::TextDisabled("A press counts only if it starts on the");
    ImGui::TextDisabled("Apple II screen. Captured pointer, or a");
    ImGui::TextDisabled("program that switched the mouse on: the");
    ImGui::TextDisabled("clicks are the mouse's. Middle = capture");
    ImGui::TextDisabled("toggle while a Mouse Card is plugged.");
    ImGui::EndMenu();
}

void MainWindow::renderMouseInspectorWindow()
{
    if (!show(pom2::PanelId::Mouse)) return;
    ImGui::SetNextWindowPos (ImVec2(40, 80), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(520, 640), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Mouse Inspector", &show(pom2::PanelId::Mouse))) {
        ImGui::End();
        return;
    }

    const pom2::MouseInspectorHost host{
        screenRectMin, screenRectMax, display->width(), display->height(),
        Apple2Display::kWidth, Apple2Display::kHeight, lastMouseHostX, lastMouseHostY,
        mouseAppleX, mouseAppleY, mouseSubAppleX, mouseSubAppleY, mouseGrabbed_, mouseButtonHeld};
    pom2::drawMouseInspector(host, mouseCoordinator_->capture(),
                             {mouseInspectorLogPath, mouseInspectorLogStream, mouseInspectorLastLogTime});
    ImGui::End();
}
