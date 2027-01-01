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

// Pt3Tables — the lookup tables a ProTracker 3 module is played through.
//
// A PT3 note is an index 0-95 into one of five tone-period tables, chosen by
// the header byte at $63 (0 ProTracker, 1 Sound Tracker, 2 ASM, 3 "real",
// 4 Vortex Tracker's NATURAL); three of them exist in a 3.3 and a 3.4+
// variant that differ by one in a few entries. The periods are AY tone
// periods for the clock the module was written for — a Spectrum AY, not the
// Mockingboard's (Pt3Player.h, "the clock"). A channel's 4-bit amplitude is
// then scaled by its 4-bit volume through one of two 16x16 tables, again by
// version.
//
// Data and provenance in Pt3Tables.cpp.

#ifndef AYKEYS_PT3_TABLES_H
#define AYKEYS_PT3_TABLES_H

#include <cstdint>

namespace aykeys::pt3 {

/// Tone period of `note` (clamped to 0-95) in note table `table` (0-4; any
/// other value reads table 0) for a module of `version` (3.x minor digit).
uint16_t notePeriod(int table, int version, int note);

/// Amplitude 0-15 out of a channel volume 0-15 and a sample amplitude 0-15.
uint8_t volume(int version, int channelVolume, int amplitude);

}  // namespace aykeys::pt3

#endif  // AYKEYS_PT3_TABLES_H
