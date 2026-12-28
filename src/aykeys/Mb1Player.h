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


// Mb1Player — the "MB1" tunes A2 File Cmd plays (.MB files): six voices on
// the two AY chips of a Mockingboard. Pure: file bytes in, AyTimeline out.
//
// [C] A2 File Cmd, src/plugins/music.c, music.s and src/ay_notes.inc
// @ 70d60f4449857016d14150433fe7f2e652250b23 (GPL-3.0, by POM2's own author):
// the program that defines the format. No separate specification exists.
//
//   +0   "MB1", then a byte its player does not read (0)
//   +4   u16 length, u16 loop offset: the player reads neither, it plays the
//        tune once, and so does this one
//   +8   packets, v = voice 0-5 (0-2: first AY, channels A B C; 3-5: second):
//        $01-$7F   play for that many frames
//        $8v n     note n (0-59, C2 to B6): tone on, noise off, amplitude =
//                  the voice's volume
//        $9v       the voice falls silent
//        $Av x     volume 0-15, and the amplitude at once
//        $Bv x     noise of period 0-31 on the voice, its tone off
//        $E0       end; the file's last byte
//        $F0       fade out
//   The tune fades in: 15 steps of attenuation, one every three frames; $F0
//   goes the other way.
//
// A frame is a period of the 6522's timer 1 with the latch at 20452, hence
// 20454 cycles ([B] MOS MCS6522 data sheet, free-running mode: N + 2):
// 50.0 Hz at the Apple II's 1 022 727 Hz.

#ifndef AYKEYS_MB1_PLAYER_H
#define AYKEYS_MB1_PLAYER_H

#include "aykeys/AyTimeline.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace aykeys {

/// By the signature. Total Replay's own .MB files are something else and do
/// not have it.
bool looksLikeMb1(const uint8_t* data, std::size_t size);

/// False, with `error`, when a packet is unknown, cut, or out of range.
bool renderMb1(const uint8_t* data, std::size_t size, AyTimeline& out, std::string& error);

}  // namespace aykeys

#endif  // AYKEYS_MB1_PLAYER_H
