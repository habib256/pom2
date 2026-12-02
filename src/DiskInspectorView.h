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

// DiskInspectorView — how the Disk Inspector draws, without ImGui or GL: how
// fresh a head-trail mark is, where a track's ring sits on the disc, the
// surface of a 3.5" medium (its flux or bit cells when the image holds them,
// the nominal layout of its sectors when it holds only blocks), and the block
// map of a block device, max-pooled when it has more blocks than pixels. The
// window (MainWindow_DiskInspector.cpp) paints with it; `disk_head_trail`
// pins it. The 5.25" surface itself is DiskSurfaceMap.h's.

#ifndef POM2_DISK_INSPECTOR_VIEW_H
#define POM2_DISK_INSPECTOR_VIEW_H

#include "HeadTrail.h"

#include <cstdint>
#include <vector>

namespace pom2 { class Disk35Image; }

namespace pom2::diskview {

struct Rgb { uint8_t r = 0, g = 0, b = 0; };

/// How fresh a mark is: 0 (never, gone, or stamped after `now`) to 1 (now),
/// falling linearly over kTrailHorizon with a floor of 0.15 so the end of the
/// fade still shows against the surface.
float trailLevel(uint32_t stamp, uint32_t now);
/// A stamp's age in seconds of a ~1.02 MHz machine, for a tooltip.
double stampAgeSeconds(uint32_t stamp, uint32_t now);

/// The centre of ring `slot` of `slots` (0 = outermost) as a fraction of the
/// disc's radius, on the same radial scale as surface::index; and the width
/// of one ring in the same unit.
float ringRadius(int slot, int slots);
float ringWidth(int slots);
/// The ring at radius `r` (a fraction of the disc's), -1 off the band.
int slotAtRadius(float r, int slots);

// ── 3.5" ───────────────────────────────────────────────────────────────────

constexpr int kTracks35 = 80;
/// Sectors on a side of `track` for a medium of `blockCount` blocks.
int sectorsOnTrack35(int track, uint32_t blockCount);

/// A part of a turn, clockwise from the index (twelve o'clock).
struct Arc { float start = 0, length = 0; };
/// Where logical `sector` of `track` lies in the nominal layout, its sectors
/// laid down at `interleave`:1 (Disk35Image::gcrFormat — the order the Sony
/// drive synthesises, sony35::sectorInSlot).
Arc sectorArc35(int track, int sector, uint32_t blockCount, int interleave);

enum class Field35 : uint8_t { Gap, Address, Data };
struct Spot35 { Field35 field = Field35::Gap; int sector = -1; };
/// What the nominal layout puts at `turn` (0..1) of `track`.
Spot35 spotAt35(int track, float turn, uint32_t blockCount, int interleave);

/// The nominal layout of one side, binned like a surface: 80 rows (track 0
/// first) of surface::bins, gaps dark, address fields mid, data bright.
std::vector<unsigned> nominal35(uint32_t blockCount, int side, int interleave);
/// One side of a mounted 3.5" medium, 80 rows of surface::bins: flux
/// transitions (or 1 cells) per bin when the image holds a capture (WOZ,
/// MOOF), else the nominal layout — `nominal` says which.
std::vector<unsigned> capture35(const Disk35Image& img, int side, bool& nominal);

// ── Block map ──────────────────────────────────────────────────────────────

/// Columns of the block grid: a power of two from 16 to 256, the smallest
/// whose square holds every block (65 536 blocks: 256 x 256).
int blockMapColumns(uint32_t blockCount);
struct BlockCell { uint8_t read = 0, write = 0; bool used = false; };
/// Max-pool the volume's `cols`-wide grid into outW x outH cells (each at
/// most the grid's): each kind keeps its freshest block, so one access never
/// averages away. `used` = the cell holds at least one block of the volume.
void poolBlocks(const std::vector<uint32_t>& read, const std::vector<uint32_t>& write,
                uint32_t now, int cols, int outW, int outH, std::vector<BlockCell>& out);
/// A cell as 0xAABBGGRR: a dim base (darker past the volume's end) with the
/// read and write colours added by level, as the Memory Heatmap adds its own.
uint32_t blockColour(const BlockCell& c, Rgb readRgb, Rgb writeRgb);

}  // namespace pom2::diskview

#endif  // POM2_DISK_INSPECTOR_VIEW_H
