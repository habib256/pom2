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

#include "BlockVolumeMap.h"
#include "HeadTrail.h"

#include <cstddef>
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

/// The Fade slider's range, in seconds of the window's time.
constexpr float kMinFadeSeconds = 0.25f, kDefaultFadeSeconds = 3.0f, kMaxFadeSeconds = 60.0f;
/// A stored value brought into it (NaN: the default).
float clampFade(float seconds);

/// The time the window fades its marks by: the machine's, with one
/// exception. Paused, nothing fades; at the speed menu's pacing the fade
/// follows the machine. But while a drive streams, the DISK TURBO runs ~50
/// frames of machine time per window frame (1 000 000 cycles a tick,
/// MainWindow::updateAutoTurbo) and keeps it up for 8 window frames after
/// the last access (Block512Backing's busy hysteresis): a 3 s fade counted
/// in machine time was over in three window frames, before the burst had
/// even ended. That is what the owner saw — no trail on a 3.5" served by a
/// SmartPort card, a black block map on a hard disk: every read they made
/// ran under the turbo. So the time run under the turbo counts at the
/// machine's normal rate here (`rate` = base budget / turbo budget), and a
/// mark lasts ~3 s on screen as it does without one.
class TrailTime {
public:
    /// One window frame: the beam's clock now (a stamp, the unit every
    /// trail the window reads is in) and the rate this frame's time counts.
    void advance(uint32_t now, double rate = 1.0);
    /// Machine time unchanged, up to `now` (a test, or one picture).
    static TrailTime at(uint32_t now);
    uint32_t now() const { return knots_.empty() ? 0 : knots_.back().at; }
    /// How long ago `stamp` was, in shown stamp units (kNeverAccessed for
    /// none, or one stamped after now).
    uint32_t age(uint32_t stamp) const;
    /// trailLevel on the shown time.
    float level(uint32_t stamp) const;
    double ageSeconds(uint32_t stamp) const;
    /// How long a mark takes to fade (the window's Fade slider), in shown
    /// stamp units; kTrailHorizon until set. Changes how the marks already
    /// made are drawn, not when they were made.
    void setHorizon(uint32_t stamps) { horizon_ = stamps ? stamps : 1; }
    void setFadeSeconds(double seconds);
    /// Now, on the shown time (a stamp count, modulo 2^32 like every stamp):
    /// what `follow` holds by. The shown time never goes back, so after a
    /// rewind it runs ahead of the beam's clock and can pass 2^32 — through
    /// uint64_t, as a double above UINT32_MAX does not convert to uint32_t.
    uint32_t shownNow() const
    {
        return knots_.empty() ? 0 : static_cast<uint32_t>(static_cast<uint64_t>(knots_.back().shown));
    }
    /// How many knots are kept (bounded: one per rate change in the last
    /// 2 x kMaxFadeSeconds of shown time, plus the ends). For the tests.
    std::size_t knotCount() const { return knots_.size(); }

private:
    /// `rate`: how the segment ENDING at this knot ran (the first knot's is
    /// unused).
    struct Knot { uint32_t at; double shown; double rate; };
    uint32_t horizon_ = kTrailHorizon;
    std::vector<Knot> knots_;   // rate changes over the last frames, oldest first
};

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
/// A block touched since the map began, its mark faded, keeps `touched`
/// (0-1): the map remembers what the guest has used, as the Memory
/// Heatmap's "trail" does (0 = plain fade).
void poolBlocks(const std::vector<uint32_t>& read, const std::vector<uint32_t>& write,
                const TrailTime& time, int cols, int outW, int outH, std::vector<BlockCell>& out,
                float touched = 0.0f);
/// Spread each lit cell to its eight neighbours at about half its level, so
/// one block of a 32 MiB volume (a pixel or so) reads as a spot. For a map
/// drawn under 3 pixels a block.
void dilateBlocks(std::vector<BlockCell>& cells, int w, int h);
/// What a block holds, as a colour: one hue per use, brighter with the
/// variety of its bytes, and two shades by owner so neighbouring files part.
/// Kept dim and off the trail's blue and red, which are drawn over it.
Rgb volumeColour(const BlockVolumeMap& map, uint32_t block);
/// The legend's swatch for a use.
Rgb useColour(BlockUse use);
/// volumeColour for each cell `poolBlocks` makes, averaged over its blocks
/// (near black past the volume's end); `color` false: as grey.
void poolVolume(const BlockVolumeMap& map, int cols, int outW, int outH, bool color, std::vector<Rgb>& out);
/// A cell as 0xAABBGGRR: what it holds, dimmed under a fresh mark, with the
/// read and write colours added by level, as the Memory Heatmap adds its own.
uint32_t blockColour(const BlockCell& c, Rgb base, Rgb readRgb, Rgb writeRgb);

// ── Drive in use ───────────────────────────────────────────────────────────
//
// What a pane set to "Drive in use" shows: the device being read or written,
// judged in emulated time, without flapping between two devices a program
// uses in turn (a copy from a floppy to a hard disk).

constexpr uint32_t kNeverAccessed = 0xFFFFFFFFu;
/// One device's activity this frame: how long since its last access, in
/// stamp units of its own clock (0 = now: a spinning drive). Unloaded
/// devices are kNeverAccessed.
struct Activity { int id = -1; uint32_t idle = kNeverAccessed; };
/// In stamp units of a ~1.02 MHz machine (256 cycles each).
constexpr uint32_t kBusyStamps = 200u * 1020u / 256u;    // ~0.2 s: "being accessed"
constexpr uint32_t kHoldStamps = 250u * 1020u / 256u;    // ~0.25 s
constexpr uint32_t kQuietStamps = 1000u * 1020u / 256u;  // ~1 s
struct Follow { int shown = -1; int rival = -1; uint32_t rivalSince = 0; };
/// A device's idle for `follow`, on the window's time (TrailTime): the disk
/// turbo runs a second of machine time per window frame, and judged on
/// machine time a hard disk read under it was stale before the next frame,
/// so "Drive in use" never left the boot floppy.
inline uint32_t idleOf(bool active, uint32_t lastAccess, const TrailTime& time)
{
    return active ? 0u : time.age(lastAccess);
}
/// Update `f` for this frame and return the device to show (-1: none yet).
/// The candidate is the device accessed most recently. Nothing shown yet:
/// the candidate, at once (the boot device as soon as it is read).
/// Otherwise the shown device is kept until another has been the candidate
/// for kHoldStamps without a break — a short read on another volume, then
/// silence, moves the pane there; two devices used in turn (a copy) do not
/// — or until the shown one has been quiet for kQuietStamps while another is
/// busy (idle <= kBusyStamps). A device gone from the inventory is let go.
/// `now` and the idles: the window's time (TrailTime::shownNow, idleOf).
int follow(Follow& f, const std::vector<Activity>& devices, uint32_t now);

}  // namespace pom2::diskview

#endif  // POM2_DISK_INSPECTOR_VIEW_H
