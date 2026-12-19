// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// CrtSettings_ImGui — the CRT Settings WINDOW: what it draws, in which order,
// and what a click changes. It knows nothing of the machine, the renderer or
// the settings file: the host (`MainWindow_CrtPanel.cpp`) fills a
// `CrtSettingsView` from them each frame and applies what comes back. Which
// control is drawn, greyed or left out is `CrtPanelPolicy.h`'s decision;
// the per-monitor layers are `CrtPresets.h`'s. The split exists so the window
// can be drawn off screen with no MainWindow (`crt_settings_ui_probe`).

#ifndef POM2_CRT_SETTINGS_IMGUI_H
#define POM2_CRT_SETTINGS_IMGUI_H

#include "CrtPanelPolicy.h"
#include "CrtPresets.h"
#include "NtscParams.h"

#include <string>

namespace pom2 {
struct Palette;

/// The window's ImGui name. It is also its identity in imgui.ini and in saved
/// layouts (MainWindow.cpp docks it by this name). It was "CRT Settings
/// (Composite NTSC)" until 2026-12-05; layouts saved under that name are
/// read through UserLayouts.h renameLegacyWindows, which gives the window
/// the place its old name had.
inline constexpr const char* kCrtSettingsWindowName = "CRT Settings";

struct CrtSettingsView {
    // ── In: what is on screen ──
    crtpanel::Inputs inputs;      ///< `inputs.monitor` is the look being edited
    float barrelMax = 0.30f;      ///< the browser shows at most 0.03 (MainWindow_CrtPanel.cpp)
    std::string shaderError;      ///< NtscPostProcessor::lastError, for the warning's tooltip

    // ── In / out ──
    NtscParams params;            ///< the monitor's resolved look + the machine-level flags
    crt::Overrides* overrides = nullptr;   ///< required
    bool crtEffects   = true;
    bool monitorFrame = true;
    int   palMonitor  = 0;        ///< BurstMonitor.h PalMonitor, as its integer
    float crossColour = 0.5f;

    // ── Out ──
    bool paramsChanged      = false;  ///< `overrides` or the flags in `params` moved: re-resolve
    bool palMonitorChanged  = false;
    bool crossColourChanged = false;
};

/// Draws the window (when `*open`). The caller applies the outputs.
void renderCrtSettingsWindow(CrtSettingsView& v, bool* open, const Palette& pal);

}  // namespace pom2

#endif  // POM2_CRT_SETTINGS_IMGUI_H
