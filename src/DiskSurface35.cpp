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

#include "DiskSurface35.h"

#include "BlockVolumeMap.h"
#include "Disk35Image.h"
#include "Disk35Mfm.h"
#include "DiskSurfaceMap.h"
#include "Sony35Drive.h"
#include "Sony35Gcr.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace pom2::diskview {

namespace {
constexpr std::size_t kRows = static_cast<std::size_t>(kTracks35);
constexpr std::size_t kBins = static_cast<std::size_t>(surface::bins);

// A field from cell `from` to `to` of a track of `n`, which may run past it.
void mark(Slice35* row, std::size_t from, std::size_t to, std::size_t n, int16_t block, Field35 field)
{
    if (to <= from || n == 0 || to - from >= n) return;
    const std::size_t first = from * kBins / n, last = (to - 1) * kBins / n;
    for (std::size_t b = first; b <= last; ++b) row[b % kBins] = {block, field};
}

void fieldsOfGcr(Slice35* row, const std::vector<uint8_t>& cells, int track, int head, uint32_t blockCount)
{
    for (const auto& s : sony35::locateSectors(cells)) {
        if (s.track != track || s.head != head) continue;
        const auto block = static_cast<int16_t>(blockOf35(track, head, s.sector, blockCount));
        mark(row, s.address, s.address + 88, cells.size(), block, Field35::Address);
        if (s.end) mark(row, s.data, s.end, cells.size(), block, Field35::Data);
    }
}

void fieldsOfMfm(Slice35* row, const std::vector<uint8_t>& cells, int track, int head)
{
    const std::size_t n = cells.size();
    if (n < 16 * 1024) return;
    std::vector<uint8_t> turn = cells;
    turn.insert(turn.end(), cells.begin(), cells.begin() + 16 * 600);   // a field may cross cell 0
    int block = -1;
    unsigned word = 0;
    for (std::size_t i = 0; i + 16 * 8 < turn.size() && i < n + 16 * 60; ++i) {
        // Three A1 with a missing clock ($4489), then the mark.
        word = ((word << 1) | turn[i]) & 0xFFFFu;
        if (word != 0x4489 || i < 15) continue;
        const std::size_t sync = i - 15;
        if (mfm35::mfmWord(turn, sync + 16) != 0x4489 || mfm35::mfmWord(turn, sync + 32) != 0x4489) continue;
        const std::size_t at = sync + 48;
        const uint8_t markByte = mfm35::mfmByte(turn, at);
        if (markByte == 0xFE) {
            const int c = mfm35::mfmByte(turn, at + 16), h = mfm35::mfmByte(turn, at + 32),
                      r = mfm35::mfmByte(turn, at + 48);
            block = c == track && h == head && r >= 1 && r <= 18 ? blockOf35(track, head, r - 1, 2880) : -1;
            if (block >= 0) mark(row, sync, at + 16 * 7, n, static_cast<int16_t>(block), Field35::Address);
        } else if ((markByte == 0xFB || markByte == 0xF8) && block >= 0) {
            mark(row, sync, at + 16 * 515, n, static_cast<int16_t>(block), Field35::Data);
            block = -1;
        }
    }
}

// Pixel → row * bins + bin of an 80-row disc, -1 off it: one atan2 a pixel,
// asked for both sides at every repaint.
const std::vector<int32_t>& polar(int size)
{
    static std::vector<int32_t> lut;
    static int made = 0;
    if (made != size) {
        made = size;
        lut.resize(static_cast<std::size_t>(size) * static_cast<std::size_t>(size));
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x)
                lut[static_cast<std::size_t>(y * size + x)] =
                    surface::index((2 * x + 1.f) / size - 1, (2 * y + 1.f) / size - 1, kTracks35);
    }
    return lut;
}

void put(uint8_t* p, Rgb c, bool color)
{
    if (!color) {
        const auto grey = static_cast<uint8_t>((c.r * 77u + c.g * 150u + c.b * 29u) / 256u);
        c = {grey, grey, grey};
    }
    p[0] = c.r; p[1] = c.g; p[2] = c.b; p[3] = 255;
}
}  // namespace

std::vector<uint8_t> mfmTrackCells(int track, int head, int interleave, const std::vector<uint8_t>& blocks)
{
    std::vector<uint8_t> cells;
    cells.reserve(12500 * 16);
    bool previous = false;
    const auto word = [&](unsigned w) {
        for (int b = 15; b >= 0; --b) cells.push_back(static_cast<uint8_t>((w >> b) & 1u));
        previous = w & 1u;
    };
    const auto byte = [&](uint8_t v) {
        for (int b = 7; b >= 0; --b) {
            const bool data = (v >> b) & 1;
            cells.push_back(!previous && !data);
            cells.push_back(data);
            previous = data;
        }
    };
    const auto run = [&](int n, uint8_t v) { while (n-- > 0) byte(v); };
    // The CRC covers the three A1, the mark and the field.
    const auto field = [&](uint8_t markByte, const uint8_t* data, std::size_t n) {
        run(12, 0x00);
        for (int i = 0; i < 3; ++i) word(0x4489);
        uint16_t crc = 0xFFFF;
        for (int i = 0; i < 3; ++i) crc = mfm35::mfmCrc(crc, 0xA1);
        byte(markByte);
        crc = mfm35::mfmCrc(crc, markByte);
        for (std::size_t i = 0; i < n; ++i) { byte(data[i]); crc = mfm35::mfmCrc(crc, data[i]); }
        byte(static_cast<uint8_t>(crc >> 8));
        byte(static_cast<uint8_t>(crc));
    };
    run(80, 0x4E);
    run(12, 0x00);
    for (int i = 0; i < 3; ++i) word(0x5224);   // C2, its own missing clock
    byte(0xFC);
    run(50, 0x4E);
    for (int slot = 0; slot < 18; ++slot) {
        const int sector = sony35::sectorInSlot(slot, 18, interleave);
        const uint8_t id[4] = {static_cast<uint8_t>(track), static_cast<uint8_t>(head),
                               static_cast<uint8_t>(sector + 1), 2};
        field(0xFE, id, 4);
        run(22, 0x4E);
        const int block = blockOf35(track, head, sector, 2880);
        const std::size_t at = static_cast<std::size_t>(std::max(block, 0)) * 512;
        static const std::vector<uint8_t> blank(512, 0);
        field(0xFB, at + 512 <= blocks.size() ? &blocks[at] : blank.data(), 512);
        run(101, 0x4E);
    }
    while (cells.size() < 12500u * 16u) byte(0x4E);
    return cells;
}

void Surface35Scan::reset()
{
    const uint64_t g = generation_ + 1;
    *this = Surface35Scan{};
    generation_ = g;
}

void Surface35Scan::begin(const Disk35Image& image)
{
    work_ = Surface35{};
    work_.nominal = !image.isBitstream();
    work_.blockCount = image.blockCount();
    work_.sides = image.headCount();
    format_ = image.gcrFormat();
    work_.interleave = format_.interleave;
    work_.full = work_.blockCount == 2880 ? 100 : 50;
    for (int s = 0; s < work_.sides; ++s) {
        work_.counts[static_cast<std::size_t>(s)].assign(kRows * kBins, 0);
        work_.slices[static_cast<std::size_t>(s)].assign(kRows * kBins, Slice35{});
    }
    if (work_.nominal) blocks_ = image.peekBlocks();
    raw_.clear();
    next_ = calls_ = quiet_ = 0;
    running_ = true;
    stale_ = false;
}

void Surface35Scan::advance(const Disk35Image& image)
{
    const uint64_t serial = image.contentSerial();
    if (image.mountId() != media_) {
        reset();
        media_ = image.mountId();
        if (!image.isLoaded()) return;
        serial_ = seenSerial_ = serial;
        begin(image);
    } else if (!running_) {
        quiet_ = serial == seenSerial_ ? std::min(quiet_ + 1, kQuietCalls) : 0;
        seenSerial_ = serial;
        if (!image.isLoaded() || !(stale_ || (serial != serial_ && quiet_ >= kQuietCalls))) return;
        serial_ = serial;
        begin(image);
    }
    for (int k = 0; k < kTracksPerCall && next_ < kTracks35 * work_.sides; ++k, ++next_) {
        Raw r;
        r.track = next_ / work_.sides;
        r.head = next_ % work_.sides;
        if (!work_.nominal) {
            if (const auto* cells = image.originalBitCells(r.track, r.head)) r.cells = *cells;
            if (const auto* flux = image.originalFluxTicks(r.track, r.head)) {
                r.flux = *flux;
                r.period = image.trackPeriod125ns(r.track, r.head);
            }
        }
        raw_.push_back(std::move(r));
    }
}

bool Surface35Scan::digest()
{
    if (!running_) return false;
    for (Raw& r : raw_) {
        const auto side = static_cast<std::size_t>(r.head);
        const std::size_t row = static_cast<std::size_t>(r.track) * kBins;
        unsigned* counts = &work_.counts[side][row];
        Slice35* slices = &work_.slices[side][row];
        if (work_.nominal) {
            if (work_.blockCount == 2880) r.cells = mfmTrackCells(r.track, r.head, work_.interleave, blocks_);
            else Sony35Drive::synthesiseTrack(r.track, r.head, format_, blocks_, r.cells);
            for (std::size_t b = 0; b < kBins; ++b) {
                const Spot35 s = spotAt35(r.track, (static_cast<float>(b) + 0.5f) / static_cast<float>(kBins),
                                          work_.blockCount, work_.interleave);
                if (s.sector >= 0)
                    slices[b] = {static_cast<int16_t>(blockOf35(r.track, r.head, s.sector, work_.blockCount)), s.field};
            }
        } else if (work_.blockCount == 2880) {
            fieldsOfMfm(slices, r.cells, r.track, r.head);
        } else {
            fieldsOfGcr(slices, r.cells, r.track, r.head, work_.blockCount);
        }
        if (r.period) {
            for (const uint32_t tick : r.flux)
                if (tick < r.period) ++counts[tick * uint64_t{kBins} / r.period];
        } else if (const uint64_t n = r.cells.size()) {
            for (uint64_t i = 0; i < n; ++i)
                if (r.cells[i]) ++counts[i * kBins / n];
        }
    }
    raw_.clear();
    ++calls_;
    if (next_ >= kTracks35 * work_.sides) {
        shown_ = std::move(work_);
        work_ = Surface35{};
        blocks_ = {};
        haveShown_ = true;
        running_ = false;
        ++generation_;
        return true;
    }
    if (haveShown_ || calls_ % kShowEvery != 1) return false;
    ++generation_;
    return true;
}

std::vector<uint8_t> rasterFlux35(const Surface35& s, int side, int size, bool color)
{
    const auto& counts = s.counts[static_cast<std::size_t>(side)];
    const auto& lut = polar(size);
    std::vector<uint8_t> rgba(lut.size() * 4);
    if (counts.empty()) return rgba;
    for (std::size_t i = 0; i < lut.size(); ++i) {
        if (lut[i] < 0) continue;
        const unsigned c = std::min(50u, counts[static_cast<std::size_t>(lut[i])] * 50u / s.full);
        const auto d = surface::densityColor(c);
        const auto grey = static_cast<uint8_t>(c * 255 / 50);
        put(&rgba[i * 4], color ? Rgb{d[0], d[1], d[2]} : Rgb{grey, grey, grey}, true);
    }
    return rgba;
}

std::vector<uint8_t> rasterContents35(const Surface35& s, int side, const BlockVolumeMap& map, int size, bool color)
{
    const auto& slices = s.slices[static_cast<std::size_t>(side)];
    const auto& lut = polar(size);
    std::vector<uint8_t> rgba(lut.size() * 4);
    if (slices.empty()) return rgba;
    std::vector<Rgb> blocks(s.blockCount);
    for (uint32_t b = 0; b < s.blockCount; ++b) blocks[b] = volumeColour(map, b);
    for (std::size_t i = 0; i < lut.size(); ++i) {
        if (lut[i] < 0) continue;
        const Slice35 at = slices[static_cast<std::size_t>(lut[i])];
        const bool known = at.block >= 0 && static_cast<uint32_t>(at.block) < s.blockCount;
        put(&rgba[i * 4], known && at.field == Field35::Data ? blocks[static_cast<std::size_t>(at.block)]
                        : at.field == Field35::Address       ? Rgb{66, 78, 104}
                                                             : Rgb{12, 17, 28}, color);
    }
    return rgba;
}

}  // namespace pom2::diskview
