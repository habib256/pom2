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


// ElectricDuet — the two-voice speaker songs of Paul Lutus's Electric Duet,
// played on an AY. Pure: file bytes in, AyTimeline out.
//
// [C] A2 File Cmd, src/plugins/duet.c and duet.s
// @ 70d60f4449857016d14150433fe7f2e652250b23 (GPL-3.0, by POM2's own author),
// whose speaker routine is Alexander Patalenski's, transcribed instruction for
// instruction. A song is a run of three-byte records:
//
//   0 x x    end
//   1 a b    the original player's pulse shapes, one per voice
//   d a b    two notes held for d units: a and b are periods, 0 a rest
//
// One turn of the player's loop is 73 cycles; a unit of d is 256 turns, 18 688
// cycles, and a voice of pitch p has a period of p turns. The AY's period is
// 16 TP cycles, so TP = 73 p / 16.
//
// Not the speaker's sound: there each voice is a train of narrow pulses, and
// the AY plays a square. Same notes, same tempo, another timbre; the timeline
// says so in its notes. The Mockingboard rendition of A2 File Cmd, after
// Cybernesto's electric-mock, makes the same choice.
//
// The format has no signature. A file is taken for a song only when its NAME
// says so (see isElectricDuetName) and its structure agrees.

#ifndef AYKEYS_ELECTRIC_DUET_H
#define AYKEYS_ELECTRIC_DUET_H

#include "aykeys/AyTimeline.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace aykeys {

/// `NAME.ED`, or a file taken out of a ProDOS disk with its type in its name
/// (`NAME#D5D0E7`: $D5 music, auxiliary type $D0E7), any case.
bool isElectricDuetName(const std::string& name);

/// The structure: whole records, at least one note, and the end record last.
/// All 47 songs read on 2026-12-28 (Electric Duet's own disk, "MusicDisk",
/// A2DeskTop's JESU.JOY, A2 File Cmd's CANON.ED) end exactly there; only
/// zeros may follow it.
bool looksLikeElectricDuet(const uint8_t* data, std::size_t size);

bool renderElectricDuet(const uint8_t* data, std::size_t size, AyTimeline& out, std::string& error);

}  // namespace aykeys

#endif  // AYKEYS_ELECTRIC_DUET_H
