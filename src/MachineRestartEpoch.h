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

// MachineRestartEpoch — "the machine is not the one it was a moment ago".
//
// Bumped by the controller where the running machine is reset (soft, hard,
// cold, a boot from a slot — a profile switch resets through hardReset) or
// jumps in time (noteTimeJump: a session or snapshot load, a rewind scrub,
// Step Back / Run Back). A host-side helper that acts on the machine on the
// user's standing instruction reads it to let go at such a point: the Paint
// and Text editors' "Keep this page on screen" hold is released by any bump
// (hgrpaint::PageHold, HgrPaintModel.h) — a page held across a reset or a
// journey in time would be the editor overriding a machine the user has
// just replaced.
//
// Not the host-I/O epoch (HostIoEpoch.h, a replay barrier) nor the media
// write epoch (Block512Backing.h, the rewind ring): those fence the past;
// this one only says that a discontinuity happened.

#ifndef POM2_MACHINE_RESTART_EPOCH_H
#define POM2_MACHINE_RESTART_EPOCH_H

#include <atomic>
#include <cstdint>

namespace pom2 {

inline std::atomic<uint64_t>& machineRestartEpoch()
{
    static std::atomic<uint64_t> epoch{0};
    return epoch;
}

/// Call where the live machine is reset or jumps in time.
inline void noteMachineRestart() { machineRestartEpoch().fetch_add(1, std::memory_order_relaxed); }

} // namespace pom2

#endif // POM2_MACHINE_RESTART_EPOCH_H
