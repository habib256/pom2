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

// Tools ▸ Real hardware — POM2 as the host of a REAL Apple II over a serial
// cable: pick the port and its speed, one or two ProDOS-order volumes, Start.
// The window is the face of AdtHost (which is AdtServer on a thread); it
// holds no protocol and never touches the emulated machine. A volume POM2
// already uses is refused at Start, and a served volume is refused to every
// drive until the server stops (AdtServer.h, "one image, one writer").
// docs/adt_server_plan.md, step 2.

#ifndef POM2_REAL_HARDWARE_IMGUI_H
#define POM2_REAL_HARDWARE_IMGUI_H

#include "AdtHost.h"
#include "SerialPort.h"

#include <array>
#include <string>
#include <vector>

namespace pom2 {

class Settings;

class RealHardwarePanel
{
public:
    /// Reads `real_hw_*` from the settings (absent keys: 115200 baud, no
    /// port, no volume).
    explicit RealHardwarePanel(const Settings& settings);

    /// Draw the window. `settings` is written when a server starts — the
    /// choices that worked are the ones worth keeping — unless `readOnly`
    /// (a kiosk session writes no setting).
    void render(bool& open, Settings& settings, bool readOnly);

    /// A file dropped on POM2's window (MainWindow::routeRealHardwareDrop):
    /// whether this window takes it — shown, and either under the drop point
    /// (`atPointer`, window coordinates) or, with no point, the window in
    /// front. As of the last frame drawn.
    bool takesDrop(bool atPointer, float x, float y) const;
    /// A .po / .hdv volume dropped on the window: the first free drive, else
    /// drive 1. Not while serving, not another kind of file, not a path the
    /// field cannot hold. True when taken.
    bool offerVolume(const std::string& path);
    bool serving() const { return host_.state() == AdtHost::State::Serving; }
    /// The window was closed: a server nobody can see is stopped, and the
    /// window takes no drop.
    void stop() { host_.stop(); shown_ = false; }

private:
    void refreshPorts();

    AdtHost                        host_;
    std::vector<SerialPort::Info>  ports_;
    std::array<char, 512>          port_{};
    int                            baud_ = SerialPort::kDefaultBaud;
    std::array<std::array<char, 1024>, 2> volume_{};
    std::array<bool, 2>            readOnly_{false, false};
    bool                           shown_   = false;   ///< drawn, and not collapsed, last frame
    bool                           focused_ = false;   ///< in front, last frame
    float                          x0_ = 0, y0_ = 0, x1_ = 0, y1_ = 0;   ///< its rectangle, last frame
};

} // namespace pom2

#endif // POM2_REAL_HARDWARE_IMGUI_H
