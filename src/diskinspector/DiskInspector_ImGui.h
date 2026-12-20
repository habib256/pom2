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

// DiskInspector_ImGui — the Disk Inspector window (Tools ▸ Disk Inspector): the
// surface of a 5.25" disk, or the two sides of a 3.5" one side by side, with
// the head and its fading trail, the timing of recorded WOZ FLUX tracks,
// and the block map of a block device. A class of
// its own (not a MainWindow member function) so `disk_inspector_ui_probe`
// can draw the real window off screen over a real machine. The inventory and
// the per-frame read of the machine are DiskInspectorDevices', the rules
// DiskInspectorView's (GL-free, tested), the painting DiskInspectorPaint's.

#ifndef POM2_DISK_INSPECTOR_IMGUI_H
#define POM2_DISK_INSPECTOR_IMGUI_H

#include "DiskInspectorPane.h"
#include "DiskInspectorView.h"

#include <functional>
#include <string>

#include "DiskInspectorHost.h"

namespace pom2 {

class DiskInspectorWindow {
public:
    DiskInspectorWindow();
    /// Every frame, open or not: the frame it is closed, the block devices
    /// it observes are let go. The host supplies snapshots.
    using OpenContents = std::function<void(const std::string&)>;
    void render(const inspector::Host& host, bool& open, const OpenContents& openContents = {});
    /// Show device `id` in the pane, pinned (Internal Disks & Media's Inspect).
    void inspect(int id);
    /// With the GL context current, before it goes.
    void releaseTextures();
    /// The "Contents" tick before the user touches it (the probe).
    void setContents(bool on) { contents_ = on; }
    void setTiming(bool on) {
        pane_.showTiming = on;
        pane_.requestTiming = true;
    }
    /// The Fade slider, in seconds (setting `disk_inspector_fade`).
    void setFadeSeconds(float s) { fade_ = diskview::clampFade(s); }
    float fadeSeconds() const { return fade_; }

private:
    DiskInspectorPane pane_;
    diskview::Follow follow_;
    diskview::TrailTime time_;   // what the marks fade by (DiskInspectorView.h)
    int advancedAt_ = -2;        // ImGui frame of the last time_.advance
    float fade_ = diskview::kDefaultFadeSeconds;
    bool contents_ = true;
    bool focus_ = false;
    bool followRead_ = false;   // the follow choices read from ImGui's state storage
};

}  // namespace pom2

#endif  // POM2_DISK_INSPECTOR_IMGUI_H
