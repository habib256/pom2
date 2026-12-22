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

#pragma once

#include <functional>

class EmulationController;

namespace pom2 {

class Settings;
enum class SystemProfile;

// Machine and Devices submenus. No dependency on MainWindow or panel state.
struct HardwareMenu {
    EmulationController& controller;
    Settings& settings;
    bool readOnly;
    /// Rebuild the slots (MainWindow::restartEmulationFromSettings): a live
    /// change of CPU kind with a CPU-dependent firmware plugged needs it.
    std::function<void()> rebuildSlots = {};

    void cpu(SystemProfile profile) const;
    void wiring(SystemProfile profile) const;
    void accelerators(SystemProfile profile) const;
};

} // namespace pom2
