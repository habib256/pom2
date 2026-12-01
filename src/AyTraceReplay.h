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

#include "AyMusicExport.h"

#include <array>
#include <cstdint>
#include <vector>

namespace pom2::aymusic {

struct EnvelopeEdge {
    uint32_t cycle;  // relative to capture start
    uint8_t level;
};

struct TraceVoice {
    std::vector<EnvelopeEdge> envelope;
    std::vector<float> audio;
};

struct TraceReplay {
    std::array<TraceVoice, 2> voices; // AY-3-8910, AY-3-8913
    std::vector<Write> envelopeWrites;
    uint32_t rate = 0;
};

// Both chips start from the captured registers and the same reset phase.
TraceReplay replayTrace(const Capture& trace, int chip, uint32_t rate, bool filtered);

} // namespace pom2::aymusic
