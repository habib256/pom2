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

// DiskSurface35 — the surface of a mounted 3.5" medium for the Disk Inspector:
// the flux transitions of each 1/1024 turn, and which sector's field each of
// those slices lies in, so the disc can be painted with what its sectors hold
// (BlockVolumeMap.h) as well as with its flux.
//
// A capture (WOZ, MOOF) gives both from what it holds: its transitions, and
// the address and data fields found in its cells, wherever they are. A block
// image has no surface: the cells are those POM2's drive synthesises from the
// blocks (Sony35Drive::synthesiseTrack; a 1.44 MB disk's are written here,
// ECMA-125's layout), the fields at their nominal place.
//
// `Surface35Scan` builds it a few tracks per window frame: `advance` copies
// them under the machine lock, `digest` works on the copies unlocked.

#ifndef POM2_DISK_SURFACE_35_H
#define POM2_DISK_SURFACE_35_H

#include "diskinspector/DiskInspectorView.h"
#include "Sony35Gcr.h"

#include <array>
#include <cstdint>
#include <vector>

namespace pom2 { class Disk35Image; }

namespace pom2::diskview {

/// A 1/1024 slice of a track: the field it lies in and that field's block
/// (-1: no sector there).
struct Slice35 { int16_t block = -1; Field35 field = Field35::Gap; };

struct Surface35 {
    bool nominal = false;      // a block image: fields at their nominal place
    uint32_t blockCount = 0;
    int sides = 0, interleave = 4;
    /// Transitions per slice that paint full: 50 (GCR), 100 (MFM, twice the
    /// density).
    unsigned full = 50;
    /// Per side, 80 rows of surface::bins.
    std::array<std::vector<unsigned>, 2> counts;
    std::array<std::vector<Slice35>, 2> slices;
};

/// A 1.44 MB track's cells, as ECMA-125 § 10 lays its 18 sectors out
/// (DiskInspectorView.cpp has the layout and its sources).
std::vector<uint8_t> mfmTrackCells(int track, int head, int interleave, const std::vector<uint8_t>& blocks);

class Surface35Scan {
public:
    static constexpr int kTracksPerCall = 8;   // track-sides copied, ~240 KB each on a real disk (up to 1 Mi cells)
    static constexpr int kQuietCalls = 60;     // ~1 s without a write before a rescan
    static constexpr int kShowEvery = 5;       // calls between two pictures of the first scan

    /// One step, under the lock: another medium starts over, a written one
    /// is scanned again once the writes stop, the finished surface staying
    /// on show.
    void advance(const Disk35Image& image);
    /// The rest of the step, unlocked; true when the surface on show changed.
    bool digest();
    void refresh() { stale_ = true; }
    void reset();

    const Surface35& surface() const { return haveShown_ ? shown_ : work_; }
    bool finished() const { return haveShown_; }
    uint64_t mediaId() const { return media_; }
    uint64_t generation() const { return generation_; }

private:
    struct Raw { int track = 0, head = 0; std::vector<uint8_t> cells; std::vector<uint32_t> flux; uint32_t period = 0; };

    void begin(const Disk35Image& image);

    Surface35 shown_, work_;
    sony35::GcrFormat format_;
    std::vector<uint8_t> blocks_;       // a block image's, copied at the start
    std::vector<Raw> raw_;
    uint64_t media_ = 0, serial_ = 0, seenSerial_ = 0, generation_ = 0;
    int next_ = 0, quiet_ = 0, calls_ = 0;
    bool running_ = false, haveShown_ = false, stale_ = false;
};

/// One side as `size` x `size` RGBA: its flux (the Disk Inspector's density
/// scale), or each data field in the colour of what its block holds, address
/// fields a dim slate, gaps dark.
std::vector<uint8_t> rasterFlux35(const Surface35& s, int side, int size, bool color);
std::vector<uint8_t> rasterContents35(const Surface35& s, int side, const BlockVolumeMap& map, int size, bool color);

}  // namespace pom2::diskview

#endif  // POM2_DISK_SURFACE_35_H
