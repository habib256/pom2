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

#include "MouseCoordinator.h"
#include "imgui.h"
#include <fstream>
#include <memory>
#include <string>

namespace pom2 {
struct MouseInspectorHost {
    ImVec2 screenMin, screenMax;
    int displayWidth, displayHeight;
    int logicalWidth, logicalHeight;
    double hostX, hostY;
    unsigned counterX, counterY;
    double subX, subY;
    bool grabbed, buttonHeld;
};

struct MouseInspectorLog {
    std::string& path;
    std::unique_ptr<std::ofstream>& stream;
    double& lastTime;
};

void drawMouseInspector(const MouseInspectorHost& host, const MouseCoordinator::Snapshot& mouse,
                        MouseInspectorLog log);
} // namespace pom2
