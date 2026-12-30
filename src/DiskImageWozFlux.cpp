// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DiskImage.h"
#include "Block512Backing.h"
#include "Logger.h"
#include "MacBinary.h"
#include "SessionIO.h"
#include "WozFluxPhase.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

DiskImage::RawFluxTrack DiskImage::rawFluxTrack(int qt) const
{
    if (qt < 0 || qt >= kQuarterTracks || wozQtFluxPeriodTicks[qt] == 0) return {};
    return {wozQtFluxPeriodTicks[qt], &wozQtFluxTicks[qt]};
}

// One FLUX quarter track, from ticks to LSS cycles (DiskImage.h, fluxBusHz_).
// The clamp cannot fire for a tick inside the revolution (floor < ceil); it
// is there for a tick list that is not.
void DiskImage::projectFluxTrack(int slot) const
{
    const int periodLss = static_cast<int>(
        fluxPeriodToLss(wozQtFluxPeriodTicks[slot]));
    auto& events = fluxStream[slot];
    auto& bits   = bitStream[slot];
    const auto& ticks = wozQtFluxTicks[slot];
    events.clear();
    events.reserve(ticks.size());
    bits.assign(periodLss > 0 ? static_cast<size_t>(cellAtLss(periodLss - 1) + 1) : 0, 0);
    for (int tick : ticks) {
        int cycle = static_cast<int>(fluxTicksToLss(tick));
        if (cycle >= periodLss) cycle = periodLss > 0 ? periodLss - 1 : 0;
        events.push_back(cycle);
        const size_t cell = static_cast<size_t>(cellAtLss(cycle));
        if (cell < bits.size()) bits[cell] = 1;
    }
    fluxQtPeriodLss[slot] = periodLss;
    bitStreamValid[slot]  = true;
    fluxStreamValid[slot] = true;
}

void DiskImage::setFluxClockHz(double busHz)
{
    const int hz = static_cast<int>(busHz + 0.5);
    // Half to twice the stock clock: anything else is not a bus clock, and
    // the conversion divides by it.
    if (hz < kNtscBusHz / 2 || hz > kNtscBusHz * 2) return;
    if (hz == fluxBusHz_) return;
    fluxBusHz_ = hz;
    for (int slot = 0; slot < kQuarterTracks; ++slot) {
        if (wozQtFluxPeriodTicks[slot] == 0) continue;
        // The period is needed before any event is (angular carry between
        // tracks); the events and cells wait for the head.
        fluxQtPeriodLss[slot] = static_cast<int>(
            fluxPeriodToLss(wozQtFluxPeriodTicks[slot]));
        bitStreamValid[slot]  = false;
        fluxStreamValid[slot] = false;
    }
}

void DiskImage::writeWozFlux(int qt, int64_t start, int64_t end, int count,
                             const int64_t* transitions, int64_t revolutionStart)
{
    const int period = trackPeriod(qt);
    if (period <= 0 || end <= start) return;
    const int64_t origin = revolutionStart >= 0 ? revolutionStart : 0;
    // A window longer than one revolution writes the surface over itself:
    // what stays is the LAST revolution. Clamping the duration from the
    // front kept the first one instead, and folding every later transition
    // onto it (modulo the period) laid revolution two on top of one.
    if (end - start > period) start = end - period;
    const int64_t begin = ((start - origin) % period + period) % period;
    const int64_t duration = end - start;
    const int64_t limitedEnd = end;
    if (begin + duration > period) {
        const int64_t split = start + period - begin;
        writeWozFlux(qt, start, split, count, transitions, revolutionStart);
        writeWozFlux(qt, split, limitedEnd, count, transitions, revolutionStart);
        return;
    }

    // LSS cycles → 125 ns ticks (DiskImage.h, fluxBusHz_): the ticks that
    // project into the window, no more. A window that runs to the end of the
    // revolution takes the surface to its last tick.
    const int periodTicks = wozQtFluxPeriodTicks[qt];
    const int firstTick = static_cast<int>(
        std::min<int64_t>(lssToFluxTicks(begin), periodTicks));
    const int lastTick = begin + duration >= period ? periodTicks :
        static_cast<int>(std::min<int64_t>(lssToFluxTicks(begin + duration), periodTicks));
    if (firstTick >= lastTick) return;
    auto& ticks = wozQtFluxTicks[qt];
    std::vector<int> replacement;
    replacement.reserve(static_cast<size_t>(std::max(0, count)));
    const int64_t base = start - begin;
    for (int i = 0; i < count; ++i) {
        // Only this window's own transitions: a split half, or the earlier
        // revolutions of a long window, must not fold in.
        if (transitions[i] < start || transitions[i] >= limitedEnd) continue;
        const int64_t pos = ((transitions[i] - base) % period + period) % period;
        const int64_t tick = lssToFluxTicks(pos);
        if (tick >= firstTick && tick < lastTick)
            replacement.push_back(static_cast<int>(tick));
    }
    std::sort(replacement.begin(), replacement.end());
    replacement.erase(std::unique(replacement.begin(), replacement.end()), replacement.end());
    const auto first = std::lower_bound(ticks.begin(), ticks.end(), firstTick);
    const auto last = std::lower_bound(first, ticks.end(), lastTick);
    if (static_cast<size_t>(last - first) == replacement.size() &&
        std::equal(first, last, replacement.begin())) return;
    if (pom2::replayWithholdsMediaWrite()) return;   // a diverging replay (Block512Backing.h)
    ticks.erase(first, last);
    ticks.insert(std::lower_bound(ticks.begin(), ticks.end(), firstTick),
                 replacement.begin(), replacement.end());

    // FLUX maps can alias one TRKS entry at several quarter tracks.
    for (int a = 0; a < kQuarterTracks; ++a) {
        if (wozQtFluxHeaderOff[a] != wozQtFluxHeaderOff[qt] ||
            wozQtFluxPeriodTicks[a] == 0) continue;
        if (a != qt) wozQtFluxTicks[a] = ticks;
        projectFluxTrack(a);
    }
    wozQtDirty[qt] = true;
    anyDirty = true;
    autosave_.noteWrite();
    pom2::noteMediaWrite();
}

// A bit-cell WOZ track: the window's cells spliced straight into
// bitStream[qt], which saveDirty() later packs back into wozRaw.
//
// The surface says WHERE a burst starts (the angle of its first transition);
// from there the cells are counted on the WRITE's clock, eight LSS cycles
// each, one image cell per written cell. [B] Sather, Understanding the Apple
// II p. 9-13 (page image): "The sequencing and data transfer clock is Q3
// falling": the controller's. [F] One image cell for each is POM2's model (DEV.md). Until 2026-12-30
// every transition was put in the cell of its own angle: on a track played at
// 33 two ones fell in one cell now and then, at 30 a zero crept in, and a
// saved sector could not be read back (bug hunt 2026-12-30). A track played
// at 32 has the same cells either way.
//
// `writeFraming[]` carries the burst from one flush to the next, the cell a
// flush cuts in two included: neither half may clear it alone, and until
// 2026-12-30 no one did, so an old 1 stayed there. Fields, on a WOZ:
//   origin    LSS start of the cell in progress (before the first transition:
//             of the burst)            nextCell  that cell's index on the track
//   heldBit   it already has its transition
//   nibbleIdx 0 = no transition yet, 1 = counting       heldCell  quarter track
void DiskImage::writeWozBits(int qt, int64_t start, int64_t end, int count,
                             const int64_t* transitions, int64_t revolutionStart)
{
    // A track TMAP leaves out takes the write (STORAGE-012) — but not an
    // erase: unformatted surface erased is unformatted surface.
    if (wozQtBitCount[qt] == 0 &&
        (count <= 0 || pom2::replayWithholdsMediaWrite() || !allocateWozTrack(qt))) return;
    const int period = trackPeriod(qt);
    if (period <= 0 || end <= start) return;
    auto& bits = bitStream[qt];
    const int64_t bitCount = static_cast<int64_t>(wozQtBitCount[qt]);
    // [F] Every TMAP entry that names this TRK is taken for ONE ring of surface; not so
    // a whole track away ([B] Shugart ES 30172-0 § 2.0, track and erase widths) (real
    // images give a track two or three quarter-track slots — fastloader.woz:
    // TMAP[3] = TMAP[4] = TMAP[5] = 1), unpacked each into its own bitStream:
    // mirror each changed cell, or a read a quarter-track off returns the
    // old surface and saveDirty splices a stale copy over the write. FLUX
    // slots carry wozQtBitCount == 0 and never join an alias set.
    int alias[kQuarterTracks];
    int nAlias = 0;
    for (int a = 0; a < kQuarterTracks; ++a)
        if (a != qt && wozQtBitCount[a] == wozQtBitCount[qt] &&
            wozQtByteOff[a] == wozQtByteOff[qt] && bitStream[a].size() == bits.size())
            alias[nAlias++] = a;
    // A diverging replay changes no WOZ cell (Block512Backing.h).
    const bool withheld = pom2::replayWithholdsMediaWrite();
    bool changed = false;
    const auto put = [&](int64_t cell, uint8_t v) {
        const auto dst = static_cast<size_t>(cell % bitCount);
        if (withheld || bits[dst] == v) return;
        bits[dst] = v;
        for (int k = 0; k < nAlias; ++k) bitStream[alias[k]][dst] = v;
        changed = true;
    };

    WriteFraming& fr = writeFraming[static_cast<size_t>(std::min(qt / 4, kTracks - 1))];
    if (fr.nextCycle != start || fr.nibbleIdx < 0 || fr.heldCell != qt) {
        fr = WriteFraming{};
        fr.nibbleIdx = 0;
        fr.origin    = start;
        fr.heldCell  = qt;
    }
    fr.nextCycle = end;

    constexpr int64_t kWriteCell = 8;       // LSS cycles, 4 us
    int i = 0;
    while (i < count && transitions[i] < start) ++i;
    if (fr.nibbleIdx == 0) {
        // Nothing but erase current so far: the cells it covers whole, by angle.
        // Reduced through the revolution anchor — [D] MAME `find_position`,
        // floppy.cpp:1067-1089 @ mame0289, the reduction getNextTransition applies.
        const bool found = i < count && transitions[i] < end;
        const int64_t stop = found ? transitions[i] : end;
        const int64_t from = std::max(start, stop - period);   // the last turn stays
        const int64_t origin = (revolutionStart >= 0) ? revolutionStart : int64_t{0};
        const int64_t angle = (((from - origin) % period) + period) % period;
        const int64_t turnBase = from - angle;                 // LSS cycle of cell 0
        const auto cellAt = [&](int64_t lss) {
            const int64_t t = lss - turnBase;
            return (t / period) * bitCount + cellAtLss(t % period);
        };
        const auto cellBegins = [&](int64_t cell) {
            return turnBase + (cell / bitCount) * period + cellStartLss(cell % bitCount);
        };
        const int64_t last = cellAt(stop);                     // the cell `stop` is in
        for (int64_t c = cellAt(from); c < last; ++c)
            if (cellBegins(c) >= fr.origin) put(c, 0);
        if (found) {
            fr.nibbleIdx = 1;
            fr.origin    = stop - kWriteCell / 2;              // mid-cell, as it is read
            fr.nextCell  = static_cast<int>(last % bitCount);
        }
    }
    if (fr.nibbleIdx == 1) {
        int64_t cells = (end - fr.origin) / kWriteCell;        // whole ones
        if (cells > bitCount) {          // more than a turn: only the last one stays
            const int64_t skip = cells - bitCount;
            fr.origin  += skip * kWriteCell;
            fr.nextCell = static_cast<int>((fr.nextCell + skip) % bitCount);
            fr.heldBit  = false;
            cells       = bitCount;
        }
        const auto transitionBefore = [&](int64_t limit) {
            bool any = false;
            for (; i < count && transitions[i] < limit; ++i) any |= transitions[i] >= fr.origin;
            return any;
        };
        for (; cells > 0; --cells) {
            const bool one = transitionBefore(fr.origin + kWriteCell) || fr.heldBit;
            put(fr.nextCell, one ? 1 : 0);
            fr.heldBit  = false;
            fr.origin  += kWriteCell;
            fr.nextCell = static_cast<int>((fr.nextCell + 1) % bitCount);
        }
        // The cell this window ends in: a 1 is certain, a 0 is for the flush
        // that completes it.
        if (transitionBefore(end)) fr.heldBit = true;
        if (fr.heldBit) put(fr.nextCell, 1);
    }
    if (!changed) return;
    wozQtDirty[qt] = true;
    anyDirty       = true;
    autosave_.noteWrite();
    // The rewind ring cannot undo a WOZ write (its bits are not in the
    // media snapshot): bump the epoch so the controller drops the ring.
    pom2::noteMediaWrite();
    // The flux caches are stale; the bit streams just edited are not.
    for (int k = -1; k < nAlias; ++k) {
        const int a = k < 0 ? qt : alias[k];
        fluxStreamValid[a] = false;
        fluxStream[a].clear();
    }
}

bool DiskImage::growWozFluxSlot(int qt, size_t bytesNeeded)
{
    const size_t blocks = (bytesNeeded + 511) / 512;
    const size_t extra = blocks * 512;
    if (blocks == 0 || blocks > 0xFFFF ||
        extra > 16u * 1024u * 1024u - wozRaw.size()) return false;

    auto read16 = [&](size_t pos) -> size_t {
        return static_cast<size_t>(wozRaw[pos]) |
               (static_cast<size_t>(wozRaw[pos + 1]) << 8);
    };
    auto read32 = [&](size_t pos) -> size_t {
        return read16(pos) | (read16(pos + 2) << 16);
    };
    auto write16 = [&](size_t pos, size_t value) {
        wozRaw[pos] = static_cast<uint8_t>(value);
        wozRaw[pos + 1] = static_cast<uint8_t>(value >> 8);
    };
    auto write32 = [&](size_t pos, size_t value) {
        write16(pos, value);
        write16(pos + 2, value >> 16);
    };

    size_t trksHeader = 0, trksData = 0, trksLength = 0, infoData = 0;
    for (size_t pos = 12; pos <= wozRaw.size() && wozRaw.size() - pos >= 8;) {
        const size_t length = read32(pos + 4);
        if (length > wozRaw.size() - pos - 8) return false;
        if (std::memcmp(wozRaw.data() + pos, "TRKS", 4) == 0) {
            trksHeader = pos; trksData = pos + 8; trksLength = length;
        } else if (std::memcmp(wozRaw.data() + pos, "INFO", 4) == 0 && length >= 50) {
            infoData = pos + 8;
        }
        pos += 8 + length;
    }
    if (trksData == 0 || infoData == 0 || trksLength < 160 * 8 ||
        wozQtFluxHeaderOff[qt] < trksData ||
        wozQtFluxHeaderOff[qt] >= trksData + 160 * 8) return false;
    const size_t insertAt = trksData + trksLength;
    if (infoData >= insertAt || insertAt % 512 != 0 ||
        insertAt / 512 > 0xFFFF ||
        trksLength + extra > UINT32_MAX) return false;

    // Track blocks are absolute file offsets. Extend TRKS at its block
    // boundary, shifting later chunks (notably FLUX) as a whole.
    wozRaw.insert(wozRaw.begin() + insertAt, extra, 0);
    write32(trksHeader + 4, trksLength + extra);
    for (size_t i = 0; i < 160; ++i) {
        const size_t hdr = trksData + i * 8;
        const size_t block = read16(hdr);
        if (block != 0 && block * 512 >= insertAt)
            write16(hdr, block + blocks);
    }
    const size_t fluxBlock = read16(infoData + 46);
    if (fluxBlock != 0 && fluxBlock * 512 >= insertAt)
        write16(infoData + 46, fluxBlock + blocks);
    // [B] WOZ 2.1 reference, INFO +44 Largest Track: "a buffer with a size safe
    // for all tracks"; +48 Largest Flux Track, the same for the flux ones.
    for (const size_t field : {size_t{44}, size_t{48}})
        if (blocks > read16(infoData + field)) write16(infoData + field, blocks);
    for (int a = 0; a < kQuarterTracks; ++a) {
        if (wozQtByteOff[a] >= insertAt && wozQtByteLen[a] != 0)
            wozQtByteOff[a] += extra;
        if (wozQtFluxHeaderOff[a] == wozQtFluxHeaderOff[qt] &&
            wozQtFluxPeriodTicks[a] != 0) {
            wozQtByteOff[a] = insertAt;
            wozQtByteLen[a] = extra;
        }
    }
    const size_t hdr = wozQtFluxHeaderOff[qt];
    write16(hdr, insertAt / 512);
    write16(hdr + 2, blocks);
    return true;
}

// A quarter-track the image does not carry (TMAP $FF — Applesauce leaves a
// half-used disk's empty tracks out) is unformatted surface, and real media
// takes the write. writeFlux used to drop it: no dirty flag, no error, a
// format verify that failed and a disk that could never be reformatted.
// MAME writes the flux and creates the track on save. A WOZ that cannot grow
// refuses with one warning per quarter-track, not one per flush.
bool DiskImage::allocateWozTrack(int qt)
{
    if (!growWozForTrack(qt)) {
        if (qt >= 0 && qt < kQuarterTracks && !wozAllocFailed_[qt]) {
            wozAllocFailed_[qt] = true;
            lastError = "WOZ: cannot add quarter-track " + std::to_string(qt / 4.0) +
                        " to this image; writes to it are lost";
            pom2::log().warn("Disk II", lastError);
        }
        return false;
    }
    return true;
}

bool DiskImage::growWozForTrack(int qt)
{
    if (!wozFormat || qt < 0 || qt >= kQuarterTracks ||
        wozQtBitCount[qt] != 0 || wozQtFluxPeriodTicks[qt] != 0 ||
        wozRaw.size() < 12) return false;
    const bool woz1 = std::memcmp(wozRaw.data(), "WOZ1", 4) == 0;

    auto read16 = [&](size_t pos) -> size_t {
        return static_cast<size_t>(wozRaw[pos]) |
               (static_cast<size_t>(wozRaw[pos + 1]) << 8);
    };
    auto read32 = [&](size_t pos) -> size_t {
        return read16(pos) | (read16(pos + 2) << 16);
    };
    auto write16 = [&](size_t pos, size_t value) {
        wozRaw[pos] = static_cast<uint8_t>(value);
        wozRaw[pos + 1] = static_cast<uint8_t>(value >> 8);
    };
    auto write32 = [&](size_t pos, size_t value) {
        write16(pos, value);
        write16(pos + 2, value >> 16);
    };
    size_t trksHeader = 0, trksData = 0, trksLength = 0;
    size_t infoData = 0, infoLength = 0, tmapData = 0;
    for (size_t pos = 12; pos <= wozRaw.size() && wozRaw.size() - pos >= 8;) {
        const size_t length = read32(pos + 4);
        if (length > wozRaw.size() - pos - 8) return false;
        if (std::memcmp(wozRaw.data() + pos, "TRKS", 4) == 0) {
            trksHeader = pos; trksData = pos + 8; trksLength = length;
        } else if (std::memcmp(wozRaw.data() + pos, "INFO", 4) == 0) {
            infoData = pos + 8; infoLength = length;
        } else if (std::memcmp(wozRaw.data() + pos, "TMAP", 4) == 0 && length >= 160) {
            tmapData = pos + 8;
        }
        pos += 8 + length;
    }
    if (trksData == 0 || tmapData == 0 || infoData == 0) return false;

    // The new track is as long as the image's own tracks: they carry this
    // drive's speed (and INFO+39's cell width). Nearest populated whole
    // track first; with none, one revolution at the image's timing, the
    // 51 200 cells of 4 us a sector image's track has (kTurnLssCycles).
    size_t bits = 0;
    for (int d = 0; d < kQuarterTracks && bits == 0; ++d) {
        for (int a : {qt - d, qt + d}) {
            if (a >= 0 && a < kQuarterTracks && (a & 3) == 0 &&
                wozQtBitCount[a] != 0) { bits = wozQtBitCount[a]; break; }
        }
    }
    if (bits == 0) bits = static_cast<size_t>(kTurnLssCycles / 8) * 32u / static_cast<size_t>(optimalBitTiming);

    const size_t insertAt = trksData + trksLength;
    size_t extra = 0, capacity = 0;
    int index = -1;
    if (woz1) {
        // WOZ1: fixed 6656-byte slots, which TMAP indexes in order.
        constexpr size_t kSlot = 6656, kBitBytes = 6646;
        bits = std::min(bits, kBitBytes * 8);
        if (trksLength % kSlot != 0 || trksLength / kSlot >= 0xFF) return false;
        index = static_cast<int>(trksLength / kSlot);
        extra = kSlot;
        if (extra > 16u * 1024u * 1024u - wozRaw.size()) return false;
        wozRaw.insert(wozRaw.begin() + insertAt, extra, 0);
        write32(trksHeader + 4, trksLength + extra);
        write16(insertAt + 6646, (bits + 7) / 8);   // bytes_used
        write16(insertAt + 6648, bits);             // bit_count
        write16(insertAt + 6650, 0xFFFF);           // no splice point
        capacity = kBitBytes;
    } else {
        // WOZ2: a free 8-byte header among the 160, data blocks appended at
        // TRKS's block-aligned end — the shape growWozFluxSlot uses.
        if (trksLength < 160 * 8 || insertAt % 512 != 0 ||
            insertAt / 512 > 0xFFFF) return false;
        // INFO after TRKS (a non-conforming order the loader accepts) would
        // move under the insert below and the INFO edits land on shifted
        // bytes: refuse, as growWozFluxSlot does.
        if (infoData >= insertAt) return false;
        // An all-zero record is free only when NO other map entry names it:
        // the loader mounts a quarter-track mapped to an empty record as
        // absent, and taking that record gave the other quarter-track this
        // track's data at the next mount (bug hunt 2026-12-19).
        std::array<bool, 160> named{};
        for (int q = 0; q < kQuarterTracks; ++q)
            if (q != qt && wozRaw[tmapData + static_cast<size_t>(q)] < 160)
                named[wozRaw[tmapData + static_cast<size_t>(q)]] = true;
        // [B] WOZ 2.1 reference, INFO: +46 FLUX Block and +48 Largest Flux
        // Track are INFO version 3 fields; to find a FLUX chunk "make sure
        // that BOTH this value and the next one … are non-zero" — the loader's rule (loadWozBytes). On a v2
        // INFO those bytes are reserved, never a block number to read or move.
        const bool fluxMap = infoLength >= 50 && wozRaw[infoData] >= 3 &&
                             read16(infoData + 46) != 0 && read16(infoData + 48) != 0;
        if (fluxMap) {
            // The FLUX map (INFO+46, in blocks): 160 more entries.
            const size_t fmap = read16(infoData + 46) * 512 + 8;
            if (fmap > 8 && fmap + 160 <= wozRaw.size())
                for (size_t q = 0; q < 160; ++q)
                    if (wozRaw[fmap + q] < 160) named[wozRaw[fmap + q]] = true;
        }
        for (int i = 0; i < 160 && index < 0; ++i) {
            const size_t hdr = trksData + static_cast<size_t>(i) * 8;
            if (!named[static_cast<size_t>(i)] &&
                read16(hdr) == 0 && read16(hdr + 2) == 0 && read32(hdr + 4) == 0)
                index = i;
        }
        if (index < 0) return false;
        const size_t blocks = ((bits + 7) / 8 + 511) / 512;
        extra = blocks * 512;
        if (blocks > 0xFFFF || extra > 16u * 1024u * 1024u - wozRaw.size() ||
            trksLength + extra > UINT32_MAX) return false;
        wozRaw.insert(wozRaw.begin() + insertAt, extra, 0);
        write32(trksHeader + 4, trksLength + extra);
        // Every block number at or past the insertion moves: other tracks'
        // data and the FLUX chunk (INFO+46).
        for (size_t i = 0; i < 160; ++i) {
            const size_t hdr = trksData + i * 8;
            const size_t block = read16(hdr);
            if (block != 0 && block * 512 >= insertAt)
                write16(hdr, block + blocks);
        }
        if (fluxMap) {
            const size_t fluxBlock = read16(infoData + 46);
            if (fluxBlock != 0 && fluxBlock * 512 >= insertAt)
                write16(infoData + 46, fluxBlock + blocks);
        }
        if (infoLength >= 46 && blocks > read16(infoData + 44))
            write16(infoData + 44, blocks);         // largest_track
        const size_t hdr = trksData + static_cast<size_t>(index) * 8;
        write16(hdr, insertAt / 512);
        write16(hdr + 2, blocks);
        write32(hdr + 4, bits);
        capacity = extra;
    }
    for (int a = 0; a < kQuarterTracks; ++a)
        if (wozQtByteLen[a] != 0 && wozQtByteOff[a] >= insertAt)
            wozQtByteOff[a] += extra;
    // TMAP normally precedes TRKS, but nothing says it must.
    const size_t tmap = tmapData >= insertAt ? tmapData + extra : tmapData;
    // [B] WOZ 2.1 reference, TMAP: the head reads a track a quarter-track off too ("the
    // data of track 1.00 is actually visible while reading from track 0.75 or
    // 1.25"), so the record goes to both neighbours, as saveAsWoz gives it — to a
    // free one only: a neighbour that has data, or names a record, keeps it. A
    // later write at a neighbour lands on this same ring, as writeWozBits' aliases do.
    for (int q = std::max(qt - 1, 0); q <= std::min(qt + 1, kQuarterTracks - 1); ++q) {
        uint8_t& entry = wozRaw[tmap + static_cast<size_t>(q)];
        if (q != qt && (entry != 0xFF || wozQtBitCount[q] != 0 || wozQtFluxPeriodTicks[q] != 0))
            continue;
        entry = static_cast<uint8_t>(index);
        wozQtByteOff[q]  = insertAt;
        wozQtByteLen[q]  = capacity;
        wozQtBitCount[q] = bits;
        bitStream[q].assign(bits, 0);    // blank surface: no flux yet
        bitStreamValid[q]  = true;
        fluxStreamValid[q] = false;
        fluxStream[q].clear();
    }
    // The file layout changed even if the write that follows changes no
    // cell: the new TRK has to reach the file.
    wozQtDirty[qt] = true;
    anyDirty = true;
    autosave_.noteWrite();
    pom2::noteMediaWrite();
    return true;
}

bool DiskImage::applyWozFluxWriteBack()
{
    std::vector<std::pair<int, std::vector<uint8_t>>> encodedFlux;
    for (int qt = 0; qt < kQuarterTracks; ++qt) {
        if (!wozQtDirty[qt] || wozQtFluxPeriodTicks[qt] == 0) continue;
        const auto& ticks = wozQtFluxTicks[qt];
        std::vector<uint8_t> bytes;
        int previous = 0;
        auto appendGap = [&](int next) {
            int gap = next - previous;
            while (gap >= 255) {
                bytes.push_back(255);
                gap -= 255;
            }
            bytes.push_back(static_cast<uint8_t>(gap));
            previous = next;
        };
        // [B] WOZ 2.1 reference, TRKS: every non-255 byte is a transition,
        // the last one included (it closes the loop). So the stream must
        // END on one: start after the first transition and close on it,
        // one period later. A track loaded from a file keeps its closing
        // transition at 0, so it rewrites byte for byte; one whose
        // transition at 0 was overwritten comes out rotated by ticks[0]
        // (the Disk II has no index sensor). An empty track cannot be
        // written without a transition: it keeps one at the seam.
        if (!ticks.empty()) {
            previous = ticks.front();
            for (size_t i = 1; i < ticks.size(); ++i) appendGap(ticks[i]);
            appendGap(wozQtFluxPeriodTicks[qt] + ticks.front());
        } else {
            appendGap(wozQtFluxPeriodTicks[qt]);
        }
        if (bytes.size() > wozQtByteLen[qt] &&
            !growWozFluxSlot(qt, bytes.size())) {
            lastError = "WOZ FLUX track " + std::to_string(qt / 4.0) +
                " cannot grow its TRKS allocation; nothing was saved";
            return false;
        }
        const size_t off = wozQtByteOff[qt];
        const size_t capacity = wozQtByteLen[qt];
        const size_t hdr = wozQtFluxHeaderOff[qt];
        if (capacity == 0 || off > wozRaw.size() ||
            capacity > wozRaw.size() - off ||
            hdr == 0 || hdr > wozRaw.size() ||
            wozRaw.size() - hdr < 8 || bytes.size() > capacity) {
            lastError = "WOZ FLUX track " + std::to_string(qt / 4.0) +
                " needs " + std::to_string(bytes.size()) +
                " bytes but its TRKS slot holds " +
                std::to_string(capacity) +
                "; nothing was saved and changes remain in memory";
            return false;
        }
        encodedFlux.emplace_back(qt, std::move(bytes));
    }
    // Growth above may move the chunk. A rewritten stream's seam is now
    // its first transition in index coordinates, including when the write
    // erased the old seam. Update aliases of the same TRKS record as well.
    const size_t fluxPhases = encodedFlux.empty() ? 0 : pom2::wozphase::find(wozRaw);
    for (const auto& [qt, bytes] : encodedFlux) {
        const size_t off = wozQtByteOff[qt];
        std::copy(bytes.begin(), bytes.end(), wozRaw.begin() + off);
        const size_t hdr = wozQtFluxHeaderOff[qt];
        const uint32_t count = static_cast<uint32_t>(bytes.size());
        for (int b = 0; b < 4; ++b)
            wozRaw[hdr + 4 + b] = static_cast<uint8_t>(count >> (b * 8));
        if (!fluxPhases) continue;
        const auto& ticks = wozQtFluxTicks[qt];
        const uint32_t seam = ticks.empty() ? 0 : static_cast<uint32_t>(ticks.front());
        for (int alias = 0; alias < kQuarterTracks; ++alias) {
            if (wozQtFluxHeaderOff[alias] != hdr) continue;
            auto* entry = wozRaw.data() + fluxPhases + static_cast<size_t>(alias) * 4;
            if (pom2::wozphase::read(entry) == pom2::wozphase::kUnknown) continue;
            for (int b = 0; b < 4; ++b) entry[b] = static_cast<uint8_t>(seam >> (b * 8));
        }
    }

    return true;
}

// ─── WOZ2 record bounds (bug hunt 2026-11-01 round 4) ────────────────────
// [B] WOZ 2.1 reference, TRKS: the chunk opens with exactly 160 TRK records
//     (kWoz2TrkRecords), then the bit and flux data. A TMAP or FLUX entry
//     past them (200, say) used to land in the DATA and read 8 bytes of a
//     track as a TRK header; the loader now calls it damage.
// [B] Same reference: "all track data is stored in 512-byte blocks". A
//     record whose `block_count` runs past its region — the end of TRKS when
//     its data starts inside it, else the end of the file — is a
//     non-conforming file, and the spec says nothing on reading one.
// [D] MAME as_dsk.cpp @ b2a182f0b7 pads every track to whole blocks when it
//     writes (count_blocks / save_tracks, :201-262) and checks no bound when
//     it reads.
// POM2 reads such a record when its stream (FLUX) or its bits (bit-cell) are
// all inside the region, and caps the write capacity at the region. Before,
// a FLUX record mounted with the whole count and every save of the track was
// refused (capacity > file - offset), and a bit-cell one was damage —
// unreadable, the image refused when it was the only track. A cap at the
// file's end alone would let a save run over the FLUX chunk after TRKS.
std::size_t DiskImage::woz2Capacity(std::size_t trksOff, std::size_t trksLen,
                                    std::size_t fileSize, std::size_t dataOff,
                                    std::size_t allocBytes, std::size_t used)
{
    const std::size_t trksEnd = trksOff + trksLen;
    const std::size_t regionEnd =
        (dataOff >= trksOff && dataOff < trksEnd) ? trksEnd : fileSize;
    if (dataOff > regionEnd || used > regionEnd - dataOff) return 0;
    return std::min(allocBytes, regionEnd - dataOff);
}

// ─── WOZ2 records that a save would write over each other ────────────────
// Track data laid over the TRK table, the FLUX chunk's index or another
// record's data. It READS as it is (the loader keeps such a track), but a save
// splices each track back at its own offset: a guest write then rewrote TRK
// records (start block 1 or 2 puts the data at 512-1535, inside the table at
// 256-1535) or the other track, and the file came back broken. `woz2Capacity`
// keeps a record inside TRKS, not off the table. Same rule as the 3.5" loader
// (Disk35Image_Bitstream.cpp, readBitstreamLayout: an offset below TRKS + 1280
// mounts write-protected) — bug hunt 2026-12-01.
// [B] WOZ 2.1 reference, TRKS: 160 eight-byte TRK records, THEN the bit and
//     flux data, in 512-byte blocks.
std::string DiskImage::woz2RecordOverlap(std::vector<WozRecordSpan> spans,
                                         std::size_t trksOff, std::size_t fluxChunkOff)
{
    const std::size_t tableEnd = trksOff + static_cast<std::size_t>(kWoz2TrkRecords) * 8;
    const std::size_t fidxEnd  = fluxChunkOff ? fluxChunkOff + 8 + 160 : 0;
    std::sort(spans.begin(), spans.end(), [](const WozRecordSpan& a, const WozRecordSpan& b) {
        return a.begin != b.begin ? a.begin < b.begin : a.end < b.end;
    });
    std::vector<std::size_t> bad;
    for (std::size_t i = 0; i < spans.size(); ++i) {
        const WozRecordSpan& r = spans[i];
        if (r.begin < tableEnd || (fluxChunkOff && r.begin < fidxEnd && fluxChunkOff < r.end))
            bad.push_back(r.record);
        // Sorted by start: every later span that starts before this one ends
        // overlaps it. The same record mapped by several quarter tracks is
        // one record, not an overlap — unless one map reads it as FLUX and
        // the other as bit cells: a bit-cell save would splice bits into the
        // flux stream. [B] WOZ 2.1 reference, FLUX: a track that uses flux
        // "should be empty (0xFF) in the TMAP".
        for (std::size_t j = i + 1; j < spans.size() && spans[j].begin < r.end; ++j) {
            if (spans[j].record == r.record && spans[j].flux == r.flux) continue;
            bad.push_back(r.record);
            bad.push_back(spans[j].record);
        }
    }
    if (bad.empty()) return {};
    std::sort(bad.begin(), bad.end());
    bad.erase(std::unique(bad.begin(), bad.end()), bad.end());
    std::string list;
    for (std::size_t i = 0; i < bad.size() && i < 8; ++i)
        list += (i ? ", " : "") + std::to_string(bad[i]);
    if (bad.size() > 8) list += ", ...";
    return "TRK record(s) " + list + " point their track data at the TRK table or "
           "at another record's data, or serve as both FLUX and bit-cell data, "
           "which a save would overwrite";
}

// MacBinary header CRC (MacBinary II: CRC-16/XMODEM over bytes 0-123).
static uint16_t macBinaryCrc(const uint8_t* p)
{
    uint16_t crc = 0;
    for (int i = 0; i < 124; ++i) {
        crc ^= static_cast<uint16_t>(p[i] << 8);
        for (int b = 0; b < 8; ++b)
            crc = (crc & 0x8000) ? static_cast<uint16_t>((crc << 1) ^ 0x1021)
                                 : static_cast<uint16_t>(crc << 1);
    }
    return crc;
}

// A MacBinary envelope around a payload whose size changed (a WOZ 2.1 FLUX
// slot that grew): the header's data-fork length (bytes 83-86) and the
// padding to 128 that opens the trailer must follow it, or the reload cuts
// the WOZ at the old length and refuses it ("chunk length runs past EOF").
// A header CRC that was valid is recomputed. A 2IMG header is left alone.
void DiskImage::refitMacBinaryEnvelope(std::vector<uint8_t>& header,
                                       std::vector<uint8_t>& trailer, std::size_t payload)
{
    if (header.empty() || pom2::macbinary::dataForkOffset(header.data(), header.size()) != header.size()) return;
    const std::size_t old = (std::size_t(header[83]) << 24) | (std::size_t(header[84]) << 16) |
                            (std::size_t(header[85]) << 8)  |  std::size_t(header[86]);
    if (old == payload) return;
    const bool crcValid = ((uint16_t(header[124]) << 8) | header[125]) == macBinaryCrc(header.data());
    header[83] = static_cast<uint8_t>(payload >> 24);
    header[84] = static_cast<uint8_t>(payload >> 16);
    header[85] = static_cast<uint8_t>(payload >> 8);
    header[86] = static_cast<uint8_t>(payload);
    if (crcValid) {
        const uint16_t crc = macBinaryCrc(header.data());
        header[124] = static_cast<uint8_t>(crc >> 8);
        header[125] = static_cast<uint8_t>(crc);
    }
    const std::size_t oldPad = (128 - old % 128) % 128;
    const std::size_t newPad = (128 - payload % 128) % 128;
    const std::size_t drop = std::min(oldPad, trailer.size());
    trailer.erase(trailer.begin(), trailer.begin() + static_cast<std::ptrdiff_t>(drop));
    trailer.insert(trailer.begin(), newPad, 0x00);
}

// A .nib holds nibbles, not cells, so where the self-sync bytes were has to
// be inferred. [D] MAME ap2_dsk.cpp:880-963 @ c5712ea62b0f (2026-08-29; tag
// mame0289 still counts any run of 4+ $FF): only "FF ... FF D5" is a sync pattern —
// every $FF of a run that the next bit-7 byte ends with $D5 is 10 cells, any
// other $FF stays 8, and a byte with bit 7 clear (padding MAME drops; kept
// here at 8 cells) neither ends nor joins a run. It used to give every .nib
// byte 8 cells, so a loader counting sync slip saw none (STORAGE-010).
void DiskImage::computeNibSyncWidths(const uint8_t* buf, uint8_t* widths, int count)
{
    std::fill(widths + count, widths + kNibblesPerTrack, uint8_t{0});   // no slot there
    int anchor = -1;                    // a bit-7, non-$FF byte to start from
    for (int i = 0; i < count; ++i)
        if (buf[i] != 0xFF && (buf[i] & 0x80)) { anchor = i; break; }
    if (anchor < 0) return;             // no address mark anywhere: no syncs
    std::vector<int> run;
    for (int k = 1; k <= count; ++k) {
        const int idx = (anchor + k) % count;
        const uint8_t b = buf[idx];
        if (b == 0xFF) { run.push_back(idx); continue; }
        if (!(b & 0x80)) continue;      // dropped by MAME: transparent here
        if (b == 0xD5) for (int r : run) widths[r] = 10;
        run.clear();
    }
}

// ── A .nib formatted by the guest ───────────────────────────────────────
// The file's 6656 bytes are more than a turn holds, so a formatter that
// measures the drive found it too slow there (ProDOS's, `DISK II DRIVE TOO
// SLOW`; DOS 4.4's). A capture's track is left as it is: what it holds past
// one turn is the same turn again, and cutting it would be a guess. But once a
// program has written for a whole revolution, the physical track IS what it
// wrote, and the slots it did not reach are not there ([B] Sather,
// Understanding the Apple II, ch. 9: 200 ms, 51 200 cells in POM2). It keeps
// kSectorTrackNibbles of them, a sector image's measure: an erase of 10-cell
// bytes passes over fewer, but denser data may follow it in the same stretch
// (DOS 3.2 fills its fields with $FF of 8 cells). The file
// keeps its size, the missing slots saved as $00: no byte a head can read, and
// MAME drops them ([D] ap2_dsk.cpp, a2_nib_format @ mame0289).
int DiskImage::nibTrackNibbles(int track) const
{
    int& n = nibSlots_[static_cast<std::size_t>(track)];
    if (n == 0) {
        const auto& t = tracks[static_cast<std::size_t>(track)];
        n = kNibblesPerTrack;
        while (n > 0 && t[static_cast<std::size_t>(n - 1)] == 0) --n;
        // Only cutToOneTurn makes a shorter track, and of one length. Any
        // other run of $00 at the end is a surface being written: taken for the
        // track's end, it made the formatter of a zeroed .nib wrap over its own
        // beginning (2026-12-14).
        if (n != kSectorTrackNibbles) n = kNibblesPerTrack;
    }
    return n;
}

int DiskImage::cutToOneTurn(int track, int start, int end)
{
    const int laid = (end - start + kNibblesPerTrack) % kNibblesPerTrack;
    auto& t = tracks[static_cast<std::size_t>(track)];
    std::rotate(t.begin(), t.begin() + start, t.end());
    std::fill(t.begin() + kSectorTrackNibbles, t.end(), uint8_t{0});
    // No $00 inside the turn: they would end it early (nibTrackNibbles).
    std::replace(t.begin(), t.begin() + kSectorTrackNibbles, uint8_t{0}, uint8_t{0xFF});
    dirty[static_cast<std::size_t>(track)] = true;
    anyDirty = true;
    autosave_.noteWrite();
    invalidateWholeTrack(track);
    return laid % kSectorTrackNibbles;
}

int DiskImage::laidByGate(int track, int slot)
{
    if (!nibFormat || track < 0 || track >= kTracks || trackNibbles(track) != kNibblesPerTrack) return slot;
    WriteFraming& fr = writeFraming[static_cast<std::size_t>(track)];
    const int step = (slot - static_cast<int>(fr.turnBegan) + kNibblesPerTrack) % kNibblesPerTrack;
    if (fr.turnStart < 0 || step == 0 || step > 8) { fr.turnStart = slot; fr.turnSlots = 1; }
    else fr.turnSlots += step;
    fr.turnBegan = slot;
    // A slot a nibble on this gate, a 40-cycle self-sync byte included (each
    // store re-times it), so a turn is counted in nibbles, as a sector image's.
    if (fr.turnSlots < kSectorTrackNibbles) return slot;
    const int start = fr.turnStart, end = (slot + 1) % kNibblesPerTrack;
    fr.turnStart = -1;
    const int next = cutToOneTurn(track, start, end);
    return (next + kSectorTrackNibbles - 1) % kSectorTrackNibbles;
}

// Where the burst that ended at `endLssCycle` left the head: the angle, in LSS
// cycles from the start of the track, of the slot its next nibble would take.
// -1 for a WOZ played at 32 (its cells do not move under a write), a FLUX
// track, and when no burst ended there (a protected disk, a head between two
// tracks). A WOZ played at another cell took one cell per 4 us written
// (writeWozBits), so the head is where the last one went: left at the angle of
// the clock, a formatter's next burst would start inside the one before.
int64_t DiskImage::burstEndAngle(int qt, int64_t endLssCycle) const
{
    if (!loaded || qt < 0 || qt >= kQuarterTracks) return -1;
    if (wozFormat) {
        const WriteFraming& fr = writeFraming[static_cast<std::size_t>(std::min(qt / 4, kTracks - 1))];
        if (cellQuarters() == 32 || wozQtBitCount[qt] == 0 || fr.nibbleIdx != 1 ||
            fr.heldCell != qt || fr.nextCycle != endLssCycle) return -1;
        return (cellStartLss(fr.nextCell) + std::max<int64_t>(0, endLssCycle - fr.origin)) % trackPeriod(qt);
    }
    if (betweenTracks(qt)) return -1;
    const int track = wholeTrackOf(qt);
    if (track < 0 || track >= kTracks) return -1;
    const WriteFraming& fr = writeFraming[track];
    if (fr.nibbleIdx < 0 || fr.nextCycle != endLssCycle) return -1;
    uint8_t width[kNibblesPerTrack];
    computeCellWidths(track, width);
    int64_t cells = fr.accBits;
    for (int n = 0; n < fr.nibbleIdx; ++n) cells += width[n];
    return (cells * lssCyclesPerCell()) % trackPeriod(qt);
}

// The nibble-write framing, per track (DiskImage.h: kWriteFramingBytes).
void DiskImage::appendWriteFraming(std::vector<uint8_t>& framing) const
{
    for (const auto& frame : writeFraming) {
        pom2::byteio::putU64(framing, uint64_t(frame.nextCycle));
        pom2::byteio::putU32(framing, uint32_t(frame.nibbleIdx));
        framing.push_back(frame.acc);
        framing.push_back(uint8_t(frame.accBits));
        pom2::byteio::putU64(framing, uint64_t(frame.origin));
        pom2::byteio::putU32(framing, uint32_t(frame.nextCell));
        framing.push_back(uint8_t(frame.heldValid)); framing.push_back(uint8_t(frame.heldBit));
        pom2::byteio::putU32(framing, uint32_t(frame.heldCell));
    }
}

bool DiskImage::loadWriteFraming(const uint8_t* data, std::size_t len)
{
    if (!data || len != kWriteFramingBytes) return false;
    pom2::sessionio::Reader f(data, len);
    auto u64 = [&] { const auto lo = f.u32(); return uint64_t(lo) | (uint64_t(f.u32()) << 32); };
    auto i32 = [&] { const uint32_t v = f.u32(); return v <= INT32_MAX ? int(v) : int(int64_t(v) - (int64_t(1) << 32)); };
    constexpr int64_t maxClock = INT64_MAX / 4;
    std::array<WriteFraming, kTracks> next{};
    for (auto& frame : next) {
        frame.nextCycle = int64_t(u64()); frame.nibbleIdx = i32(); frame.acc = f.u8();
        frame.accBits = f.u8(); frame.origin = int64_t(u64()); frame.nextCell = i32();
        const uint8_t valid = f.u8(), bit = f.u8(); frame.heldValid = valid; frame.heldBit = bit;
        frame.heldCell = i32();
        if ((frame.nextCycle != INT64_MIN && (frame.nextCycle < 0 || frame.nextCycle > maxClock)) ||
            frame.origin < 0 || frame.origin > maxClock || frame.nibbleIdx < -1 || frame.nibbleIdx >= kNibblesPerTrack ||
            frame.accBits > 7 || frame.nextCell < -1 || frame.nextCell > (1 << 24) ||
            frame.heldCell < -1 || frame.heldCell > (1 << 24) || valid > 1 || bit > 1)
            return false;
    }
    writeFraming = next;
    return true;
}

// ── The platter's speed wanders (STORAGE-018) ───────────────────────────
// [A] Applesauce's A2R capture of Glutton (woz-a-day "extras", 2022-01-14):
//     the same flux event comes back on the next revolution offset by tens
//     to hundreds of µs (up to 0.5 ms) depending on where it is in the turn. A
//     real drive never plays two revolutions alike.
// [A] Same capture: single cells measure 28 to 36 ticks of 125 ns around 32.
// A bit-cell track replayed identically on every turn phase-locks the CPU to
// the disk: after Glutton's 9,696 one-bits, `LDA $C08C,X / BPL` reads its
// `$D7` at the same point of the latch window on every revolution, and its
// loader (which needs that `$D7` read twice) never passes. POM2 failed it 706
// times in 150 s. MAME gets there after 85 tries, by its non-integer cell.
// See docs/audits/protected-woz-three-way-2026-11-23.md.
//
// So a WOZ track's flux events are offset by a smooth drift. Knots every 4096
// LSS cycles (2 ms) of absolute time take an offset in [-8, +8] LSS cycles
// (±4 µs) from a hash of the knot, so rewind, run-ahead and the corpus replay
// it exactly. Events between two knots follow the linear interpolation (the
// order of events is kept: the slope is under 1 %). A revolution is not a
// whole number of knots, so each turn meets the curve at another phase.
// Weak-zone pulses are left alone: they are random already.
// [F] ±4 µs is deliberately far under the measured wander. It is enough to
//     break the phase lock, and small enough not to move a cross-track sync
//     or a cell-counting check. The real drift of an Apple Disk II drive (not
//     Applesauce's) is unmeasured. Settled by: index-to-index flux captures
//     on a Disk II. .dsk / .nib images keep a steady platter: their tests pin
//     exact cycles, and they are not captures of a real disk.
namespace {
uint64_t driftHash(int64_t revolution, int64_t knot)
{
    uint64_t x = static_cast<uint64_t>(revolution) * 0x9E3779B97F4A7C15ull
               ^ static_cast<uint64_t>(knot) * 0xD1B54A32D192ED03ull ^ 0x6A17ull;
    x ^= x >> 30; x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 27; x *= 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}
} // namespace

int64_t DiskImage::getNextTransition(int qt, int64_t fromLssCycle,
                                     int64_t revolutionStart) const
{
    int64_t rev = 0, index = -1, angle = 0;
    if (!wozFormat || !speedDrift_)
        return nextTransitionRaw(qt, fromLssCycle, revolutionStart, rev, index, angle);
    constexpr int64_t kKnot = 4096, kAmp = 8;
    // A function of ABSOLUTE time, knots every 2 ms of the drive's clock.
    // It used to be one curve per (revolution, angle), the revolution read
    // off the anchor DiskIICard re-bases every turn: where that number turned
    // over was not angle 0, so mid-revolution the offset jumped from one
    // random curve to another, up to 16 LSS cycles (8 µs, two bit cells) at
    // once, and one byte a turn read wrong. On the woz-a-day corpus that was
    // 13 of the 15 titles POM2 failed and MAME or AppleWin booted (The Royal
    // Rules and its loader family, Raster Blaster, Robot Rascals, Microzine
    // 29...: 2026-11-24). Continuous in time, the drift cannot jump; and as a
    // revolution is not a whole number of knots, the same angle still meets a
    // different offset on every turn, which is what Glutton needs.
    auto knotOffset = [&](int64_t k) -> int64_t {
        return static_cast<int64_t>(driftHash(0, k) % (2 * kAmp + 1)) - kAmp;
    };
    auto drift = [&](int64_t t) -> int64_t {
        const int64_t k = (t >= 0 ? t : t - (kKnot - 1)) / kKnot;   // floor
        const int64_t a = knotOffset(k), b = knotOffset(k + 1);
        return a + (b - a) * (t - k * kKnot) / kKnot;
    };
    // An event served late by up to kAmp may still be ahead of fromLssCycle:
    // search kAmp + 1 cycles early, then skip whatever drifted into the past.
    int64_t from = fromLssCycle - kAmp - 1;
    for (int guard = 0; guard < 8; ++guard) {
        const int64_t at = nextTransitionRaw(qt, from, revolutionStart, rev, index, angle);
        if (at == kFluxNever) return at;
        // A weak zone's fake bits do NOT drift with the surface: they are the
        // read amplifier's noise, not flux, and served undrifted they land a
        // few cycles either side of the 3rd zero, as noise would. Drifted
        // with the surface (2026-11-24, briefly) they sat on the cell grid,
        // and Fighter Command's loader hung where it boots this way.
        const int64_t t = index < 0 ? at : at + drift(at);
        if (t >= fromLssCycle) return t;
        from = at + 1;
    }
    return nextTransitionRaw(qt, fromLssCycle, revolutionStart, rev, index, angle);
}
