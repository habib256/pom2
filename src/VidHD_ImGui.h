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

// VidHD_ImGui — the VidHD Control Panel WINDOW: draws a view of the card and
// returns what the user changed, touching no machine and no settings. The
// caller (MainWindow_VidHD.cpp) fills the view under the state lock and
// applies the result; the probe `vidhd_panel_ui_probe` draws it off screen.
// The rules it shows are VidHDPreferences.h's.

#ifndef POM2_VIDHD_IMGUI_H
#define POM2_VIDHD_IMGUI_H

#include "VidHDPreferences.h"

#include <cstdint>

namespace pom2 {

inline constexpr const char* kVidHdPanelWindowName = "VidHD Control Panel###vidhdPanel";

struct VidHdPanelView {
    int slot = 0;
    vidhd::Preferences prefs;
    int text = 15, background = 0, border = 0;   // colour numbers, 0-17 / 0-15
    // $C021 $C022 $C029 $C02B $C034 $C035 $C068 $C06E, as latched.
    uint8_t regs[8] = { 0, 0xF0, 0, 0, 0, 0, 0, 0x01 };
    bool paused = false;
    bool ctrl6 = false;                           // vidhd_ctrl6_panel
};

struct VidHdPanelResult {
    bool prefsChanged = false;   vidhd::Preferences prefs;
    bool textChanged = false;    int text = 15;
    bool backChanged = false;    int background = 0;
    bool borderChanged = false;  int border = 0;
    bool ctrl6Changed = false;   bool ctrl6 = false;
};

/// Draws the window (Begin/End included) and returns the user's changes.
VidHdPanelResult renderVidHdPanelWindow(const VidHdPanelView& v, bool* open);

}  // namespace pom2

#endif  // POM2_VIDHD_IMGUI_H
