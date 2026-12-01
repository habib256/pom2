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

// HeatReplayMute — the scope guard that silences the memory heatmap while
// Step Back / Run Back re-execute history (why: MemoryHeatmap.h § Step Back
// / Run Back).
#pragma once

namespace pom2 {

/// While one lives, every MemoryHeatmap fed on THIS thread records nothing:
/// a Step Back / Run Back replay (MemoryHeatmap.h, header comment). The replay runs on
/// the caller's thread with the CPU worker parked, so a thread-local count
/// mutes exactly the replay's accesses and no other machine's. In its own
/// header, below the heatmap's layer, so the runtime's time-travel code
/// raises it without including or linking the heatmap (a frontend file).
/// Nests.
class HeatReplayMute {
public:
    HeatReplayMute() { ++depth(); }
    ~HeatReplayMute() { --depth(); }
    HeatReplayMute(const HeatReplayMute&) = delete;
    HeatReplayMute& operator=(const HeatReplayMute&) = delete;
    static bool active() { return depth() != 0; }
private:
    static int& depth() { static thread_local int d = 0; return d; }
};

} // namespace pom2
