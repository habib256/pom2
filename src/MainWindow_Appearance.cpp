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

#include "IconsFontAwesome6.h"
#include "PinchZoom.h"
#include "Pom2Theme.h"
#include "Settings.h"
#include "imgui.h"

#include <algorithm>
#include <cstddef>

void MainWindow::loadAppearanceSettings()
{
    // Interface appearance. Only stored here — the theme is applied by
    // `setDpiScale()`, which main() calls right after construction with
    // the monitor's content scale (unknown at this point). Clamped so a
    // hand-edited state.cfg can't leave the UI unusably small or huge.
    uiAccent_ = pom2::accentFromKey(
        settings->getString("ui_accent",
                            pom2::accentKey(uiAccent_)).c_str());
    uiScale_  = std::clamp(settings->getFloat("ui_scale", uiScale_),
                           pom2::kUiScaleMin, pom2::kUiScaleMax);
    // Two-finger pinch: the platform's direction (spread = zoom in)
    // unless the user reversed it (View ▸ Interface ▸ Zoom).
    pom2::pinch::router().setInverted(settings->getBool("pinch_zoom_inverted", false));
}

void MainWindow::applyUiTheme()
{
    pom2::applyTheme(uiAccent_, uiScale_, dpiScale_);
    uiThemePending_ = false;
}

void MainWindow::setDpiScale(float s)
{
    // Guard against a windowing system reporting 0 (or something absurd) —
    // a zero scale would collapse every padding to 0 and hide the font.
    dpiScale_ = (s > 0.1f && s < 8.0f) ? s : 1.0f;
    applyUiTheme();
}

void MainWindow::setUiScale(float scale)
{
    uiScale_ = std::clamp(scale, pom2::kUiScaleMin, pom2::kUiScaleMax);
    uiThemePending_ = true;
}

void MainWindow::stepUiScale(int direction)
{
    setUiScale(uiScale_ + static_cast<float>(direction) * 2.0f * pom2::kUiScaleStep);
}

void MainWindow::renderAppearanceMenu()
{
    constexpr const char* label = ICON_FA_PALETTE " Interface";
    pom2::openMenuIfAsked(label);
    if (ImGui::BeginMenu(label)) {
        pom2::menuHeading("Accent");
        std::size_t nAccents = 0;
        const pom2::UiAccent* accents = pom2::allAccents(nAccents);
        for (std::size_t i = 0; i < nAccents; ++i) {
            const pom2::UiAccent a = accents[i];
            if (ImGui::MenuItem(pom2::accentLabel(a), nullptr,
                                uiAccent_ == a)) {
                uiAccent_ = a;
                uiThemePending_ = true;
            }
        }

        pom2::menuHeading("Zoom");
        // Percent rather than a raw multiplier — "125 %" is the unit
        // every other desktop app uses for this control.
        //
        // The scale is applied when the slider is LET GO, not while it
        // moves: applying it resizes this menu and the slider with it, so
        // the grab slid out from under the pointer and the value ran
        // away. While held, the slider shows the value it will apply.
        static int heldPct = 0;   // 0 = not held (UI thread only)
        int pct = heldPct ? heldPct
                          : static_cast<int>(uiScale_ * 100.0f + 0.5f);
        ImGui::SetNextItemWidth(180.0f);
        ImGui::SliderInt("##uiscale", &pct,
                         static_cast<int>(pom2::kUiScaleMin * 100.0f),
                         static_cast<int>(pom2::kUiScaleMax * 100.0f),
                         "%d %%");
        heldPct = ImGui::IsItemActive() ? pct : 0;
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            setUiScale(static_cast<float>(pct) / 100.0f);
        }
        if (ImGui::MenuItem("Zoom in"))  stepUiScale(1);
        if (ImGui::MenuItem("Zoom out")) stepUiScale(-1);
        if (ImGui::MenuItem(ICON_FA_MAGNIFYING_GLASS "  Reset to 100 %"))
            setUiScale(1.0f);
        // The views that zoom (heatmap, Paint, sprites, Screen
        // Inspector, paper, 3D view) follow a two-finger pinch the way
        // the platform does: fingers apart = zoom in. PinchZoom.h.
        bool pinchInverted = pom2::pinch::router().inverted();
        if (ImGui::MenuItem("Reverse the pinch direction", nullptr, &pinchInverted))
            pom2::pinch::router().setInverted(pinchInverted);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "Two fingers on a touchpad or a touch screen (and Ctrl+wheel,\n"
                "Cmd+wheel on a Mac) zoom the view under them.\n"
                "Off: fingers apart zoom in, as everywhere else on the system.\n"
                "On: fingers together zoom in.");
        if (dpiScale_ != 1.0f) {
            ImGui::Separator();
            ImGui::TextDisabled("Display scale: %.0f %% (from the OS)",
                                dpiScale_ * 100.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "Monitor content scale reported by the windowing\n"
                    "system. The zoom above multiplies on top of it —\n"
                    "effective UI scale is %.0f %%.",
                    uiScale_ * dpiScale_ * 100.0f);
        }
        ImGui::EndMenu();
    }
}
