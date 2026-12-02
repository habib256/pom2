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

#include "DiskInspectorView.h"

#include "Disk35Image.h"
#include "DiskSurfaceMap.h"
#include "Sony35Gcr.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace pom2::diskview {

float trailLevel(uint32_t stamp, uint32_t now)
{
    if (stamp == 0 || now == 0 || stamp > now) return 0.0f;
    const uint32_t age = now - stamp;
    if (age >= kTrailHorizon) return 0.0f;
    const float x = 1.0f - static_cast<float>(age) / static_cast<float>(kTrailHorizon);
    return 0.15f + 0.85f * x;
}

double stampAgeSeconds(uint32_t stamp, uint32_t now)
{
    if (stamp == 0 || stamp > now) return -1.0;
    return static_cast<double>(now - stamp) * (1u << TrailClock::kStampShift) / 1020000.0;
}

float ringRadius(int slot, int slots)
{
    return slots > 0 ? 1.0f - (static_cast<float>(slot) + 0.5f) * (1.0f - surface::hub) / static_cast<float>(slots)
                     : 1.0f;
}

float ringWidth(int slots)
{
    return slots > 0 ? (1.0f - surface::hub) / static_cast<float>(slots) : 0.0f;
}

int slotAtRadius(float r, int slots)
{
    if (slots <= 0 || r > 1.0f || r < surface::hub) return -1;
    return std::min(slots - 1, static_cast<int>((1.0f - r) * static_cast<float>(slots) / (1.0f - surface::hub)));
}

// ── 3.5" nominal layout ─────────────────────────────────────────────────────
//
// GCR (400K, 800K): the fields as POM2's Sony drive encodes them, which is
// [D] MAME flopimg.cpp:2017-2106 `build_mac_track_gcr` @ mame0287 as ported in
// Sony35Drive.cpp `buildTrackBits`: a pregap of cellsPerRev - 6208 x sectors
// cells, then per physical sector 384 cells of sync, an 88-cell address field
// (D5 AA 96, five GCR bytes, DE AA FF), 48 cells of sync and a 5688-cell data
// field. Cells per turn: MAME's 60 / 1.979 us over the zone's RPM (394 .. 590).
// [B] Apple IIGS Firmware Reference (Addison-Wesley, 1987) p. 140, Fig. 7-8
// "Disk-sector format": the same field order — D5 AA 96, track, sector,
// sides, format, checksum, two slip bytes; "5-10 bytes sync"; D5 AA AD,
// sector, the data, checksum, DE AA FF.
//
// The INTERLEAVE and the format byte are the format's, not the drive's, and
// differ by machine: an Apple II disk is 4:1, a Macintosh one 2:1. The image
// decides (Disk35Image::gcrFormat → sony35::formatFor, Sony35Gcr.h, where the
// sources are — [B] Apple II Tech Note UniDisk 3.5 #4, [B] Apple's 3.5"
// drive specification 699-0285-A App. B, [B] IIGS Firmware Reference
// pp. 140-148, [C] the UniDisk 3.5 and //c Plus ROMs, [A] flux captures of
// Mac 400K / 800K and IIgs 800K disks), and the Sony
// drive's encoder asks the same question, so the picture and the synthesised
// track cannot disagree. The slot order is sony35::sectorInSlot, the
// formatters' own table: 4:1 on 12 sectors puts 0 3 6 9 1 4 7 10 2 5 8 11
// around the track.
//
// MFM (1.44 MB): [B] ECMA-125 (1st edition, December 1987) § 10 "Track
// layout", pp. 29-32 — index gap "at least 32 and at most 146 bytes"; per
// sector an identifier of 12 (00) + 3 (A1)* + (FE) + C H S + (02) + 2 EDC
// (22 bytes), an identifier gap of 22 (4E), a data block of 12 (00) + 3
// (A1)* + (FB) + 512 + 2 EDC (530 bytes), a data block gap of 101 (4E); then
// (4E) "until Index occurs". § 9.4.1: 62.8 urad a bit cell, i.e. 100 000 cells
// = 12 500 bytes a turn. A sector is therefore 675 bytes and 146 + 18 x 675
// leaves 204 bytes of track gap.
// [C] Apple II 3.5 Disk Controller card ROM 341-0438-A, card CPU $F2A3-$F4AE:
// writes exactly that — 80 (4E), 12 (00), 3 (C2) + (FC), 50 (4E) after the
// index (146 bytes), the ECMA identifier and data block, 22 (4E) between them,
// and a data block gap of $B6 bytes, which $F008 sets to $65 = 101 on HD
// media. The sector order is its interleave table ($F262-$F2A2) at $62, which
// the same $F008 sets to 2 for the default (type 0) and the $0A format, and
// the $0C format to 1 (table $EF55). ECMA allows any order (§ 10.2.2.2: "The
// sectors may be recorded in any order of their sector numbers.").
// [B] Apple II 3.5 Disk Controller Card Owner's Guide (1991) p. 37: ProDOS
// "1440K 2:1" is the default ("Make sure that the default interleave option
// of 2:1 is highlighted"), "1440K 1:1" the other choice. The interleave this
// picture uses comes from the image (sony35::formatFor, Sony35Gcr.h): 2:1
// for ProDOS and anything unrecognised, 1:1 for a FAT boot sector or a Mac
// volume — [A] flux captures of two Mac HFS and one PC FAT 1.44 MB disk, IDs
// 1..18 in order on every track, and [C] MS-DOS 4.0 FORMAT's track table;
// sources, and the one [F] left (the Mac's own MFM formatter), there.
namespace {
constexpr int kSonyCellNumerator = 30318342;
constexpr std::array<int, 5> kRpm{{394, 429, 472, 525, 590}};
constexpr int kCellsPerSector = 6208;
constexpr int kGap1Cells = 384, kAddressCells = 88, kGap2Cells = 48;
constexpr int kMfmTrackBytes = 12500, kMfmPregap = 146, kMfmSector = 22 + 22 + 530 + 101;
constexpr int kMfmIdStart = 12, kMfmIdEnd = 22;          // (A1)* x3, (FE), C H S N, EDC
constexpr int kMfmDataStart = 44 + 12, kMfmDataEnd = 44 + 530;   // (A1)* x3, (FB), 512, EDC
static_assert(kMfmSector == 675 && kMfmTrackBytes - kMfmPregap - 18 * kMfmSector == 204);

bool isMfm(uint32_t blockCount) { return blockCount == 2880; }

int cellsPerRev(int track)
{
    return kSonyCellNumerator / kRpm[static_cast<std::size_t>(std::min(track / 16, 4))];
}

}  // namespace

int sectorsOnTrack35(int track, uint32_t blockCount)
{
    if (track < 0 || track >= kTracks35) return 0;
    return isMfm(blockCount) ? 18 : sony35::sectorsForTrack(track);
}

Arc sectorArc35(int track, int sector, uint32_t blockCount, int interleave)
{
    const int n = sectorsOnTrack35(track, blockCount);
    if (sector < 0 || sector >= n) return {};
    if (isMfm(blockCount)) {
        const float t = static_cast<float>(kMfmTrackBytes);
        return {(kMfmPregap + sony35::slotOfSector(sector, n, interleave) * kMfmSector) / t, kMfmSector / t};
    }
    const float cells = static_cast<float>(cellsPerRev(track));
    const int pregap = cellsPerRev(track) - kCellsPerSector * n;
    return {(pregap + sony35::slotOfSector(sector, n, interleave) * kCellsPerSector) / cells,
            kCellsPerSector / cells};
}

Spot35 spotAt35(int track, float turn, uint32_t blockCount, int interleave)
{
    Spot35 s;
    const int n = sectorsOnTrack35(track, blockCount);
    if (n == 0 || turn < 0.0f || turn >= 1.0f) return s;
    if (isMfm(blockCount)) {
        const int byte = static_cast<int>(turn * kMfmTrackBytes) - kMfmPregap;
        if (byte < 0 || byte >= n * kMfmSector) return s;
        const int off = byte % kMfmSector;
        s.sector = sony35::sectorInSlot(byte / kMfmSector, n, interleave);
        s.field = off >= kMfmIdStart && off < kMfmIdEnd ? Field35::Address
                : off >= kMfmDataStart && off < kMfmDataEnd ? Field35::Data : Field35::Gap;
        return s;
    }
    const int cell = static_cast<int>(turn * static_cast<float>(cellsPerRev(track)))
                   - (cellsPerRev(track) - kCellsPerSector * n);
    if (cell < 0 || cell >= n * kCellsPerSector) return s;
    const int off = cell % kCellsPerSector;
    s.sector = sony35::sectorInSlot(cell / kCellsPerSector, n, interleave);
    s.field = off < kGap1Cells ? Field35::Gap
            : off < kGap1Cells + kAddressCells ? Field35::Address
            : off < kGap1Cells + kAddressCells + kGap2Cells ? Field35::Gap : Field35::Data;
    return s;
}

std::vector<unsigned> nominal35(uint32_t blockCount, int side, int interleave)
{
    std::vector<unsigned> counts(static_cast<std::size_t>(kTracks35) * surface::bins);
    for (int t = 0; t < kTracks35; ++t) {
        if (blockOf35(t, side, 0, blockCount) < 0) continue;   // no such side
        unsigned* row = &counts[static_cast<std::size_t>(t) * surface::bins];
        for (int b = 0; b < surface::bins; ++b) {
            const Spot35 s = spotAt35(t, (b + 0.5f) / surface::bins, blockCount, interleave);
            row[b] = s.field == Field35::Data ? 42u : s.field == Field35::Address ? 26u : 3u;
        }
    }
    return counts;
}

std::vector<unsigned> capture35(const Disk35Image& img, int side, bool& nominal)
{
    nominal = !img.isBitstream();
    if (nominal) return nominal35(img.blockCount(), side, img.gcrFormat().interleave);
    std::vector<unsigned> counts(static_cast<std::size_t>(kTracks35) * surface::bins);
    for (int t = 0; t < kTracks35; ++t) {
        unsigned* row = &counts[static_cast<std::size_t>(t) * surface::bins];
        if (const auto* flux = img.originalFluxTicks(t, side)) {
            const uint64_t period = img.trackPeriod125ns(t, side);
            for (uint32_t tick : *flux)
                if (tick < period) ++row[tick * uint64_t(surface::bins) / period];
        } else if (const auto* cells = img.originalBitCells(t, side)) {
            const uint64_t n = cells->size();
            for (uint64_t i = 0; i < n; ++i)
                if ((*cells)[i]) ++row[i * surface::bins / n];
        }
    }
    return counts;
}

// ── Block map ───────────────────────────────────────────────────────────────

int blockMapColumns(uint32_t blockCount)
{
    int cols = 16;
    while (cols < 256 && static_cast<uint64_t>(cols) * static_cast<uint64_t>(cols) < blockCount) cols *= 2;
    return cols;
}

void poolBlocks(const std::vector<uint32_t>& read, const std::vector<uint32_t>& write,
                uint32_t now, int cols, int outW, int outH, std::vector<BlockCell>& out)
{
    const auto n = static_cast<uint32_t>(std::min(read.size(), write.size()));
    const int rows = cols > 0 ? static_cast<int>((n + static_cast<uint32_t>(cols) - 1) / static_cast<uint32_t>(cols)) : 0;
    outW = std::clamp(outW, 0, cols);
    outH = std::clamp(outH, 0, rows);
    out.assign(static_cast<std::size_t>(outW) * static_cast<std::size_t>(outH), BlockCell{});
    if (outW == 0 || outH == 0) return;
    const auto level = [now](uint32_t s) {
        return static_cast<uint8_t>(trailLevel(s, now) * 255.0f + 0.5f);
    };
    for (uint32_t b = 0; b < n; ++b) {
        const int col = static_cast<int>(b % static_cast<uint32_t>(cols));
        const int row = static_cast<int>(b / static_cast<uint32_t>(cols));
        auto& c = out[static_cast<std::size_t>(row * outH / rows) * static_cast<std::size_t>(outW)
                      + static_cast<std::size_t>(col * outW / cols)];
        c.used = true;
        c.read = std::max(c.read, level(read[b]));
        c.write = std::max(c.write, level(write[b]));
    }
}

uint32_t blockColour(const BlockCell& c, Rgb readRgb, Rgb writeRgb)
{
    unsigned r = c.used ? 34 : 12, g = c.used ? 38 : 14, b = c.used ? 48 : 18;
    r += readRgb.r * c.read / 255u + writeRgb.r * c.write / 255u;
    g += readRgb.g * c.read / 255u + writeRgb.g * c.write / 255u;
    b += readRgb.b * c.read / 255u + writeRgb.b * c.write / 255u;
    r = std::min(r, 255u);
    g = std::min(g, 255u);
    b = std::min(b, 255u);
    return 0xFF000000u | (b << 16) | (g << 8) | r;
}

}  // namespace pom2::diskview
