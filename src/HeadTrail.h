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

// HeadTrail — where a disk head (or a block device's reader) has been, for
// the Disk Inspector's fading trail. Shared by every drive kind: the Disk II
// card (per quarter-track), the Sony 3.5" mechanism and the 3.5" medium its
// block service reads (per track and side), and, as `BlockTrail`, a block
// device's whole volume (per block).
//
// What a stamp is: the machine's time at the event, in units of 256 cycles
// of a ~1 MHz machine clock, plus one (0 = never) — the Memory Heatmap's unit
// (HeatData::kStampShift). The clock is the OWNER's: the Disk II card counts
// its own stock bus cycles (`cpuCycleTotal`, which an accelerator does not
// speed up); for the others the Disk Inspector installs the beam's clock
// (Memory::videoNow) the first frame it sees them. Either way it is EMULATED
// time: paused, the trail stands still; at any host pacing it fades in the
// machine's seconds. A clockless trail records nothing — that is the whole
// cost of a trail nobody looks at.
//
// Where it is recorded: at the EVENTS — a head step, a motor stop, a drive
// deselected, a write starting, a block served — plus angular samples only while the inspector observes a drive. The track under a head that is turning NOW is not stamped at all;
// the window derives it from the live head position and the current time.
//
// What it is not: machine state. No snapshot, session, rewind frame or
// replay witness carries it, and the guest cannot see it. A rewind moves the
// clock back under it; `take` then drops the stamps left in the future.

#ifndef POM2_HEAD_TRAIL_H
#define POM2_HEAD_TRAIL_H

#include "Sony35Gcr.h"

#include <array>
#include <cstdint>
#include <vector>

namespace pom2 {

/// A machine clock read through a plain function pointer: cheap to copy, no
/// allocation, and a test can hand it any counter.
struct TrailClock {
    using Read = uint64_t (*)(const void*);
    Read read = nullptr;
    const void* ctx = nullptr;

    static constexpr int kStampShift = 8;
    /// A clock that reads a plain counter of machine cycles.
    static TrailClock counter(const uint64_t* cycles)
    {
        return {[](const void* c) { return *static_cast<const uint64_t*>(c); }, cycles};
    }
    explicit operator bool() const { return read != nullptr; }
    /// Now, as a stamp. Hold the final stamp for one extra tick at wrap:
    /// zero means no clock or no mark.
    uint32_t stamp() const
    {
        if (!read) return 0;
        const uint32_t stamp = static_cast<uint32_t>(read(ctx) >> kStampShift) + 1u;
        return stamp == 0 ? UINT32_MAX : stamp;
    }
};

/// How long a mark stays on the picture unless the window's Fade slider says
/// otherwise (diskview::TrailTime::setHorizon): about three seconds of a ~1.02 MHz
/// machine (NTSC 1 022 727 Hz, PAL 1 015 625 Hz), in stamp units.
constexpr uint32_t kTrailHorizon = (3u * 1020000u) >> TrailClock::kStampShift;

/// Where a block of a 3.5" medium sits under the head: track (0 outermost),
/// side and logical sector — the sector number its address field carries,
/// whatever its physical place on the track (the interleave is the
/// format's: sony35::formatFor). The inverse of Disk35Image::blockIndexFor.
/// CYLINDER order: block N fills side 0 of a track, then side 1 of the same
/// track, then the next track; sectors in their numbered order; 12/11/10/9/8
/// sectors a side by 16-track zone (sony35::sectorsForTrack); a 400K disk
/// has side 0 only. The 1.44 MB MFM disk: 18 a side, the same order.
/// [C] UniDisk 3.5 drive ROM (8 KB at $E000, SHA-1 69f3dee9…), $E69B-$E6DF:
///     block/64 indexes a start table ($E6F2, in track*2+side units on a
///     double-sided disk) and an offset table ($E718); the rest is counted
///     off 12 - track/16 sectors at a time, then track = index >> 1 and the
///     side = its low bit.
/// [C] Apple //c Plus ROM, bank 1 (roms/apple2cp.rom + $4000), $EAB7-$EB4C:
///     the block less each zone's 384/352/320/288/256 blocks ($EB4D), the
///     track from 24/22/20/18/16 blocks a cylinder ($EB61), side 1 when the
///     rest is at least 12/11/10/9/8 ($EB66) — the sector is the remainder.
/// [C] Apple II 3.5 Disk Controller ("SuperDrive") card ROM 341-0438-A, card
///     CPU $DBB0-$DBFF: an MFM block counted off 18 at a time; track = count
///     >> 1, side = its low bit.
/// [B] Apple IIGS Firmware Reference (Addison-Wesley, 1987) p. 147, Format:
///     "If FormSides is set to double sided ($80), both heads are formatted
///     before the head is stepped to the next track."
/// [D] MAME ap_dsk35.cpp:366-386 @ mame0289 (`apple_gcr_format::load`) —
///     the same order, as an image file holds it.
struct Place35 { int track = -1, side = 0, sector = 0; };
inline bool hasGeometry35(uint32_t blockCount)
{
    return blockCount == 800 || blockCount == 1600 || blockCount == 2880;
}

inline Place35 placeOf35(uint32_t blk, uint32_t blockCount)
{
    Place35 p;
    if (!hasGeometry35(blockCount) || blk >= blockCount) return p;
    if (blockCount == 2880) {
        p.track = static_cast<int>(blk / 36);
        p.side = static_cast<int>((blk / 18) % 2);
        p.sector = static_cast<int>(blk % 18);
        return p;
    }
    const int sides = blockCount == 800 ? 1 : 2;
    uint32_t first = 0;
    for (int t = 0; t < 80; ++t) {
        const uint32_t n = static_cast<uint32_t>(sony35::sectorsForTrack(t));
        if (blk < first + n * static_cast<uint32_t>(sides)) {
            p.track = t;
            p.side = static_cast<int>((blk - first) / n);
            p.sector = static_cast<int>((blk - first) % n);
            return p;
        }
        first += n * static_cast<uint32_t>(sides);
    }
    return p;
}
/// The block at (track, side, logical sector), -1 when there is none.
inline int blockOf35(int track, int side, int sector, uint32_t blockCount)
{
    if (!hasGeometry35(blockCount) || track < 0 || track >= 80 || side < 0 || sector < 0) return -1;
    if (blockCount == 2880)
        return side < 2 && sector < 18 ? (track * 2 + side) * 18 + sector : -1;
    const int sides = blockCount == 800 ? 1 : 2;
    if (side >= sides || sector >= sony35::sectorsForTrack(track)) return -1;
    int first = 0;
    for (int t = 0; t < track; ++t) first += sides * sony35::sectorsForTrack(t);
    return first + side * sony35::sectorsForTrack(track) + sector;
}

/// Per drive: the last time the head was over each position with the disk
/// turning (`read`), and the last time it wrote there (`write`). A position
/// is a quarter-track on a 5.25" drive (0-159) and `track * 2 + side` on a
/// 3.5" one (0-159 as well).
struct HeadTrail {
    static constexpr int kPositions = 160;

    TrailClock clock;
    std::array<uint32_t, kPositions> read{};
    std::array<uint32_t, kPositions> write{};
    /// The medium the marks belong to (0 = whatever is mounted: the Disk II
    /// card clears its trail itself on a media change).
    uint64_t media = 0;
    /// A block device has no head: the block it served last stands for one
    /// ("derived from block access"). -1 = none.
    int lastPos = -1;
    int lastSector = -1;
    uint32_t lastAt = 0;

    // A bounded history, allocated only for a displayed drive. A 5.25"
    // sample records where the CPU transferred a nibble, not where the
    // motor happened to be at repaint. 3.5" block accesses carry sector IDs.
    struct Access {
        uint32_t at;
        int pos, index;
        bool writing;
    };
    static constexpr int angularBins = 256;
    static constexpr std::size_t historyLimit = 8192;
    std::vector<Access> accesses;
    std::size_t next = 0;
    bool observing = false;

    // A DOS address search polls the data bytes too. After D5 AA AD,
    // returning to the same polling instruction that found D5 means
    // "still searching". A decoder enters a different loop. Compare
    // sites, never absolute ROM/RWTS addresses (relocated loaders).
    struct Scanner {
        int pos = -1;
        uint16_t bytes = 0, first = 0, second = 0;
        // A seek can land halfway through someone else's data. Wait for
        // a mark before classifying it. Fall back to angular sampling on
        // custom tracks with no DOS marks for longer than a 13-sector field.
        int untilMark = 512;
        bool afterMark = false, searching = true;
    } scan;
    bool dataRead(int pos, uint8_t byte, uint16_t pc)
    {
        if (scan.pos != pos) { scan = {}; scan.pos = pos; }
        if (scan.untilMark && --scan.untilMark == 0) scan.searching = false;
        if (scan.afterMark) scan.searching = pc == scan.first;
        if (scan.bytes == 0xD5AA) scan.untilMark = 512;
        scan.afterMark = scan.bytes == 0xD5AA && byte == 0xAD;
        if (scan.bytes == 0xD5AA && (byte == 0x96 || byte == 0xB5)) scan.searching = true;
        if (!scan.afterMark) scan.first = scan.second;
        scan.second = pc;
        scan.bytes = static_cast<uint16_t>((scan.bytes << 8) | byte);
        return !scan.searching && !scan.afterMark && byte != 0xD5 && scan.bytes != 0xD5AA;
    }

    void observe(bool enabled)
    {
        if (enabled == observing) return;
        observing = enabled;
        scan = {};
        if (enabled) accesses.reserve(historyLimit);
        else { std::vector<Access>().swap(accesses); next = 0; }
    }

    void noteAccess(int pos, int index, bool writing)
    {
        if (!observing || !clock || pos < 0 || pos >= kPositions || index < 0) return;
        const Access a{clock.stamp(), pos, index, writing};
        if (!accesses.empty()) {
            auto& prev = accesses[next ? next - 1 : accesses.size() - 1];
            if (prev.pos == pos && prev.index == index && prev.writing == writing) {
                prev.at = a.at;
                return;
            }
        }
        if (accesses.size() < historyLimit) accesses.push_back(a);
        else accesses[next] = a;
        next = (next + 1) % historyLimit;
    }

    HeadTrail() = default;
    explicit HeadTrail(TrailClock c) : clock(c) {}

    void clear()
    {
        scan = {};
        accesses.clear();
        next = 0;
        read.fill(0);
        write.fill(0);
        lastPos = lastSector = -1;
        lastAt = 0;
    }
    /// Forget marks left by another medium; returns *this for one-line calls.
    HeadTrail& on(uint64_t mediaId)
    {
        if (mediaId != media) {
            clear();
            media = mediaId;
        }
        return *this;
    }
    /// The head is over `pos` now (a motor stopping, a drive deselected, a
    /// write starting): a read pass when the disk turns, and a write too
    /// when `writing`.
    void stamp(int pos, bool spinning, bool writing)
    {
        if (!spinning || !clock || pos < 0 || pos >= kPositions) return;
        const uint32_t now = clock.stamp();
        read[static_cast<std::size_t>(pos)] = now;
        if (writing) write[static_cast<std::size_t>(pos)] = now;
    }
    /// A head step from `from` to `to`: every position crossed, both ends
    /// included, `stride` apart (1 on a 5.25" drive; 2 on a 3.5", where the
    /// side is the low bit).
    void step(int from, int to, bool spinning, bool writing, int stride = 1)
    {
        if (!spinning || !clock || stride <= 0) return;
        const uint32_t now = clock.stamp();
        const int span = (to >= from ? to - from : from - to) / stride;
        const int dir = to >= from ? stride : -stride;
        for (int k = 0, p = from; k <= span; ++k, p += dir) {
            if (p < 0 || p >= kPositions) continue;
            read[static_cast<std::size_t>(p)] = now;
            if (writing) write[static_cast<std::size_t>(p)] = now;
        }
    }
    /// A 3.5" block served with no head modelled (a SmartPort unit, a
    /// Liron bay on the bus): the track and side it lives on, derived.
    void block(uint32_t blk, uint32_t blockCount, bool isWrite)
    {
        if (!clock) return;
        const Place35 p = placeOf35(blk, blockCount);
        if (p.track < 0) return;
        const uint32_t now = clock.stamp();
        const auto pos = static_cast<std::size_t>(p.track * 2 + p.side);
        (isWrite ? write : read)[pos] = now;
        lastPos = static_cast<int>(pos);
        lastSector = p.sector;
        noteAccess(lastPos, lastSector, isWrite);
        lastAt = now;
    }

    /// What the window draws, copied under the machine lock.
    struct View {
        std::vector<Access> accesses;
        std::array<uint32_t, kPositions> read{};
        std::array<uint32_t, kPositions> write{};
        uint32_t now = 0;        // 0: no clock yet, nothing is drawn
        int lastPos = -1, lastSector = -1;
        uint32_t lastAt = 0;
    };
    /// Drop the marks a rewind left in the future, then copy. `mediaId` as
    /// for `on` (0 for the Disk II card).
    View take(uint64_t mediaId)
    {
        on(mediaId);
        View v;
        v.now = clock.stamp();
        for (int p = 0; p < kPositions; ++p) {
            auto& r = read[static_cast<std::size_t>(p)];
            auto& w = write[static_cast<std::size_t>(p)];
            if (r > v.now) r = 0;
            if (w > v.now) w = 0;
        }
        if (lastAt > v.now) {
            lastPos = lastSector = -1;
            lastAt = 0;
        }
        for (auto& a : accesses) {
            if (a.at > v.now) a.at = 0;
            if (a.at) v.accesses.push_back(a);
        }
        v.read = read;
        v.write = write;
        v.lastPos = lastPos;
        v.lastSector = lastSector;
        v.lastAt = lastAt;
        return v;
    }
};

/// A block device's whole volume (HDV, CFFA, SmartPort hard disk, DAN ][):
/// per block, the last read and the last write. Allocated only while the
/// Disk Inspector shows that device (Block512Backing::observeBlocks); a
/// 32 MiB volume is 65 536 blocks, 512 KiB of stamps.
struct BlockTrail {
    TrailClock clock;
    uint64_t media = 0;
    std::vector<uint32_t> read, write;
    int64_t last = -1;
    bool lastWrite = false;
    /// Writes noted since this map began: that it moved is what a rescan of
    /// the volume's structure follows (BlockVolumeMap.h).
    uint64_t writes = 0;

    /// Size the tables for this medium; a new one starts blank.
    void fit(uint64_t mediaId, uint32_t blockCount)
    {
        if (mediaId == media && read.size() == blockCount) return;
        media = mediaId;
        read.assign(blockCount, 0);
        write.assign(blockCount, 0);
        last = -1;
        lastWrite = false;
        writes = 0;
    }
    void note(uint64_t mediaId, uint32_t blockCount, uint32_t blk, bool isWrite)
    {
        if (!clock) return;
        fit(mediaId, blockCount);
        if (blk >= blockCount) return;
        (isWrite ? write : read)[blk] = clock.stamp();
        last = blk;
        lastWrite = isWrite;
        writes += isWrite;
    }

    struct View {
        std::vector<uint32_t> read, write;
        uint32_t now = 0;
        int64_t last = -1;
        bool lastWrite = false;
        uint64_t writes = 0;
    };
    /// Drop the marks a rewind left in the future, then copy into `out`
    /// (its vectors keep their capacity from frame to frame).
    void take(uint64_t mediaId, uint32_t blockCount, View& out)
    {
        fit(mediaId, blockCount);
        out.now = clock.stamp();
        for (std::size_t b = 0; b < read.size(); ++b) {
            if (read[b] > out.now) read[b] = 0;
            if (write[b] > out.now) write[b] = 0;
        }
        if (last >= 0 && (lastWrite ? write : read)[static_cast<std::size_t>(last)] == 0) {
            last = -1;
            lastWrite = false;
        }
        out.read = read;
        out.write = write;
        out.last = last;
        out.lastWrite = lastWrite;
        out.writes = writes;
    }
};

}  // namespace pom2

#endif  // POM2_HEAD_TRAIL_H
