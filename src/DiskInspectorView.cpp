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
#include <cstddef>
#include <cstdint>
#include <vector>

namespace pom2::diskview {

namespace {
float levelOfAge(uint32_t age)
{
    if (age >= kTrailHorizon) return 0.0f;
    const float x = 1.0f - static_cast<float>(age) / static_cast<float>(kTrailHorizon);
    return 0.15f + 0.85f * x;
}
}  // namespace

float trailLevel(uint32_t stamp, uint32_t now)
{
    if (stamp == 0 || now == 0 || stamp > now) return 0.0f;
    return levelOfAge(now - stamp);
}

void TrailTime::advance(uint32_t now, double rate)
{
    if (knots_.empty() || now < knots_.back().at) {
        // First frame, or a rewind moved the clock back: start again here.
        // The trails dropped what the rewind left in the future (take).
        const double shown = knots_.empty() ? static_cast<double>(now) : knots_.back().shown;
        knots_.clear();
        knots_.push_back({now, shown, 1.0});
        return;
    }
    // No machine time (paused, or under a stamp at slow motion): nothing to
    // record. A knot a frame here grew the list without bound while paused —
    // the drop below only counts shown time, which a pause never advances.
    if (now == knots_.back().at) return;
    const Knot last = knots_.back();
    rate = std::clamp(rate, 0.0, 1.0);
    const Knot next{now, last.shown + static_cast<double>(now - last.at) * rate, rate};
    // The same rate as the segment ending at `last`: one straight segment,
    // extended (age() interpolates it the same). Knots then mark rate
    // changes — a turbo starting or ending — not frames.
    if (knots_.size() >= 2 && last.rate == rate)
        knots_.back() = next;
    else
        knots_.push_back(next);
    // Keep the frames that cover twice the horizon of shown time; older
    // stamps are faded whatever their exact age.
    std::size_t drop = 0;
    while (knots_.size() - drop > 2 && knots_.back().shown - knots_[drop + 1].shown > 2.0 * kTrailHorizon)
        ++drop;
    if (drop) knots_.erase(knots_.begin(), knots_.begin() + static_cast<std::ptrdiff_t>(drop));
}

TrailTime TrailTime::at(uint32_t now)
{
    TrailTime t;
    t.advance(now);
    return t;
}

uint32_t TrailTime::age(uint32_t stamp) const
{
    if (stamp == 0 || knots_.empty() || stamp > knots_.back().at) return kNeverAccessed;
    // The last knot at or before the stamp: its time ran at that knot's rate.
    auto it = std::upper_bound(knots_.begin(), knots_.end(), stamp,
                               [](uint32_t s, const Knot& k) { return s < k.at; });
    double shown;
    if (it == knots_.begin()) {
        shown = knots_.front().shown - static_cast<double>(knots_.front().at - stamp);
    } else {
        const Knot& a = *(it - 1);
        if (it == knots_.end() || it->at == a.at) {
            shown = a.shown + static_cast<double>(stamp - a.at);
        } else {
            const double f = static_cast<double>(stamp - a.at) / static_cast<double>(it->at - a.at);
            shown = a.shown + f * (it->shown - a.shown);
        }
    }
    const double d = knots_.back().shown - shown;
    return d <= 0 ? 0u : d >= 4.0e9 ? kNeverAccessed - 1 : static_cast<uint32_t>(d + 0.5);
}

float TrailTime::level(uint32_t stamp) const
{
    const uint32_t a = age(stamp);
    return a == kNeverAccessed ? 0.0f : levelOfAge(a);
}

double TrailTime::ageSeconds(uint32_t stamp) const
{
    const uint32_t a = age(stamp);
    return a == kNeverAccessed ? -1.0 : static_cast<double>(a) * (1u << TrailClock::kStampShift) / 1020000.0;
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
                const TrailTime& time, int cols, int outW, int outH, std::vector<BlockCell>& out,
                float touched)
{
    const auto n = static_cast<uint32_t>(std::min(read.size(), write.size()));
    const int rows = cols > 0 ? static_cast<int>((n + static_cast<uint32_t>(cols) - 1) / static_cast<uint32_t>(cols)) : 0;
    outW = std::clamp(outW, 0, cols);
    outH = std::clamp(outH, 0, rows);
    out.assign(static_cast<std::size_t>(outW) * static_cast<std::size_t>(outH), BlockCell{});
    if (outW == 0 || outH == 0) return;
    const float floor = std::clamp(touched, 0.0f, 1.0f);
    const auto level = [&time, floor](uint32_t s) {
        if (s == 0) return uint8_t{0};
        return static_cast<uint8_t>(std::max(time.level(s), floor) * 255.0f + 0.5f);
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

void dilateBlocks(std::vector<BlockCell>& cells, int w, int h)
{
    if (w <= 0 || h <= 0 || cells.size() != static_cast<std::size_t>(w) * static_cast<std::size_t>(h)) return;
    const std::vector<BlockCell> src = cells;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const BlockCell& s = src[static_cast<std::size_t>(y * w + x)];
            if (s.read < 2 && s.write < 2) continue;
            const auto half = [](uint8_t v) { return static_cast<uint8_t>(v * 9 / 16); };
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = x + dx, ny = y + dy;
                    if ((dx == 0 && dy == 0) || nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                    BlockCell& n = cells[static_cast<std::size_t>(ny * w + nx)];
                    if (!n.used) continue;
                    n.read = std::max(n.read, half(s.read));
                    n.write = std::max(n.write, half(s.write));
                }
        }
}

uint32_t blockColour(const BlockCell& c, Rgb readRgb, Rgb writeRgb)
{
    // A block of the volume is a visible slate even never touched — the map
    // must read as a map before the first access; past the volume's end it
    // is near black.
    unsigned r = c.used ? 58 : 14, g = c.used ? 66 : 16, b = c.used ? 84 : 20;
    r += readRgb.r * c.read / 255u + writeRgb.r * c.write / 255u;
    g += readRgb.g * c.read / 255u + writeRgb.g * c.write / 255u;
    b += readRgb.b * c.read / 255u + writeRgb.b * c.write / 255u;
    r = std::min(r, 255u);
    g = std::min(g, 255u);
    b = std::min(b, 255u);
    return 0xFF000000u | (b << 16) | (g << 8) | r;
}

// ── Drive in use ────────────────────────────────────────────────────────────

int follow(Follow& f, const std::vector<Activity>& devices, uint32_t now)
{
    int busiest = -1;
    uint32_t best = kNeverAccessed;
    uint32_t shownIdle = kNeverAccessed;
    bool shownPresent = false;
    for (const auto& d : devices) {
        if (d.id == f.shown) { shownPresent = true; shownIdle = d.idle; }
        if (d.idle == kNeverAccessed) continue;
        // The most recently accessed device. Ties go to the device already
        // shown, then to the first listed.
        if (d.idle < best || (d.idle == best && d.id == f.shown)) {
            best = d.idle;
            busiest = d.id;
        }
    }
    if (!shownPresent) f.shown = -1;
    if (f.shown < 0) {
        f.shown = busiest;
        f.rival = -1;
        return f.shown;
    }
    if (busiest < 0 || busiest == f.shown) {
        f.rival = -1;
        return f.shown;
    }
    if (f.rival != busiest || now < f.rivalSince) {
        f.rival = busiest;
        f.rivalSince = now;
    }
    if (now - f.rivalSince >= kHoldStamps || (shownIdle >= kQuietStamps && best <= kBusyStamps)) {
        f.shown = busiest;
        f.rival = -1;
    }
    return f.shown;
}

}  // namespace pom2::diskview
