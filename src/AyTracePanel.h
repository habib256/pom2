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

#include "AyTraceReplay.h"
#include "AyInspector.h"
#include <string>

class EmulationController;

namespace pom2 {
class AyTracePanel {
public:
    struct Live {
        int slot = 0, chip = 0, filter = -1;
        bool frozen = false;
        AyInspector view;
        void render(EmulationController&, int preferred);
    } mb, ph;
    void render(EmulationController& controller, int slot);

private:
    pom2::aymusic::Capture inspectorTrace_;
    pom2::aymusic::TraceReplay inspectorReplay_;
    int tracePendingSlot_ = 0, traceSourceSlot_ = 0, traceChip_ = 0, traceZoom_ = 0;
    int traceCursor_ = 0;
    bool traceFiltered_ = true;
    std::string traceStatus_;
};
} // namespace pom2
