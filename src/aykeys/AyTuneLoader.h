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

// AyTuneLoader — which format a file is, and the one call that turns its
// bytes into an AyTimeline. Detection is by CONTENT (signatures), never by
// the file name: a tune renamed or served without an extension still loads,
// and a mis-named one is not mis-read. One format has no signature, Electric
// Duet: that one alone needs its name as well as its structure.
//
// The formats, in the order they are tried:
//   gzip   ($1F $8B)          — a .vgz: inflated through the caller's
//                               `Gunzip`, then detected again. Without one,
//                               refused by name.
//   LHA    ("-l??-" at 2)     — the wrapper most YM files in the wild come
//                               in: a one-member -lh5- or -lh0- archive is
//                               unpacked (LhaArchive.h, CRC-checked), then
//                               detected again; the tune's clock origin then
//                               ends ", LHA-packed (lh5)". Any other method,
//                               several members, a nested wrapper: refused
//                               by name.
//   VGM    ("Vgm ")           — AyRegisterStream.h
//   YM     ("YM2!"..."YM6!")  — AyRegisterStream.h
//   PT3    ("ProTracker 3." / "Vortex Tracker II", or the header text
//           after an overwritten signature) — Pt3Player.h
//   MB1    ("MB1")            — Mb1Player.h
//   Electric Duet             — ElectricDuet.h; last, and only for a file
//                               whose name says so

#ifndef AYKEYS_AY_TUNE_LOADER_H
#define AYKEYS_AY_TUNE_LOADER_H

#include "aykeys/AyTimeline.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace aykeys {

enum class TuneFormat { Unknown, Gzip, Lha, Vgm, Ym, Pt3, Mb1 };

TuneFormat detectTune(const uint8_t* data, std::size_t size);

/// Inflate a gzip stream (RFC 1952) into `out`; false when it cannot.
using Gunzip = std::function<bool(const std::vector<uint8_t>& in, std::vector<uint8_t>& out)>;

/// True when a file NAME says AY tune (.pt3, .vgm, .vgz, .ym, .mb, .ed, any case):
/// how a host routes a dropped file to the AY Keyboard before reading it.
/// The load itself still goes by content.
bool isTuneFileName(const std::string& name);

/// Bytes → timeline, whatever the format. False, with a one-line `error`
/// fit for the window's status line, when the file cannot be played.
/// `name` matters to Electric Duet only (see the top of this file).
bool loadTune(const std::vector<uint8_t>& bytes, AyTimeline& out, std::string& error,
              const Gunzip& gunzip = {}, const std::string& name = {});

}  // namespace aykeys

#endif  // AYKEYS_AY_TUNE_LOADER_H
