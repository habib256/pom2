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

// AyRegisterStream — the two REGISTER-DUMP formats read back into an
// AyTimeline: VGM (writes stamped at 44.1 kHz) and YM (one register frame
// per video frame). They are the two POM2 itself writes (AyMusicExport.h,
// AUDIO-013), and the reader takes at least everything that writer makes.
//
// VGM — [B] VGM file format specification 1.71 (vgmspec171.txt, vgmrips;
//   read at github.com/vgmrips/vgmplay-legacy VGMPlay/vgmspec171.txt
//   @ 8262c68570d65bf2f41aee11b833552c388d149a). Command $A0 aa dd writes AY
//   register aa, bit 7 of aa selecting the second chip; the AY8910 clock at
//   header $74 carries bit 30 for a dual-chip file. Every other chip's
//   commands are SKIPPED by their documented length (a VGM may hold an AY
//   beside an SN76489 or a YM2612), so the walk never loses its place. A
//   gzip-compressed VGM (.vgz) is the loader's business (AyTuneLoader.h).
//   What POM2 writes: version 1.71, one or two AY8910s at the Apple bus
//   clock, chip type 0 or 2 (AY-3-8913), no loop, no GD3 tag.
//
// YM — [B] ST-Sound, Leonard / Arnaud Carré's own loader and player (MIT),
//   github.com/arnaud-carre/StSound @ a27c29339bed5076cd3342cae8270d2e813b914c,
//   StSoundLibrary/Ymload.cpp and YmMusic.cpp: the format's author's
//   reference implementation, read here as its definition.
//   YM2! (Mad Max) / YM3! / YM3b — 14 interleaved registers a frame at 50 Hz
//   on the Atari ST's 2 MHz (ATARI_CLOCK) — a CONVENTION: the file has no
//   clock field, and an Amstrad CPC rip in YM3 wants 1 MHz (AyTimeline.h);
//   YM3b ends with a little-endian loop frame. YM5! / YM6! — "LeOnArD!",
//   big-endian header (frames, attributes, digidrums, clock at offset 22 —
//   [B] also Leonard's own YM6 table, leonard.oxg.free.fr/ymformat.html —
//   rate at 26, loop frame, extra), drum samples,
//   three NUL-terminated strings, then 16 registers a frame, interleaved
//   when attribute bit 0 is set. R13 = $FF means "not written this frame".
//   What POM2 writes: YM5!, interleaved, uncompressed, no digidrums, the
//   Apple bus clock, the rate rounded to whole hertz.
//   NOT played, and said so in `notes`: the YM5/YM6 special effects (SID
//   voice, DigiDrum, Sinus SID, Sync Buzzer — ST-Sound's readYm6Effect,
//   signalled in R1/R3 bits 4-5), YM2's Mad Max digi-drums, the MIX1 and
//   YMT formats. YM4! is refused: ST-Sound itself dropped it ("No more YM4!
//   support. Use YM5! format.").
//   Most YM files in the wild are LHA (-lh5-) archives: ST-Sound unpacks
//   them first, and so does AyTuneLoader (LhaArchive.h) before handing the
//   member to readYm — which therefore always sees an unpacked file.

#ifndef AYKEYS_AY_REGISTER_STREAM_H
#define AYKEYS_AY_REGISTER_STREAM_H

#include "aykeys/AyTimeline.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace aykeys {

// The clocks: AyTimeline.h (`kAtariStClockHz`, the one YM2/YM3 files
// assume — ST-Sound's `ATARI_CLOCK`). Each reader sets the timeline's
// `clockSource`: Header for a VGM (offset $74) and a YM5/YM6 (offset 22),
// Convention for a YM2/YM3/YM3b.

/// Read a VGM (uncompressed). False, with `error`, when it is not a VGM,
/// holds no AY-3-8910, or is truncated / corrupt.
bool readVgm(const uint8_t* data, std::size_t size, AyTimeline& out, std::string& error);

/// Read a YM2!/YM3!/YM3b/YM5!/YM6! file (already unpacked). False, with
/// `error`, otherwise.
bool readYm(const uint8_t* data, std::size_t size, AyTimeline& out, std::string& error);

}  // namespace aykeys

#endif  // AYKEYS_AY_REGISTER_STREAM_H
