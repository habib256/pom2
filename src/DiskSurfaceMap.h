// POM2 — GPL-3.0-or-later
#pragma once

#include "DiskFormatMap.h"
#include "DiskImage.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace pom2::surface {
constexpr int bins = 1024;
constexpr float tau = 6.28318530718f;
constexpr float hub = 0.27f;

// A row spans one revolution, clockwise from twelve o'clock. Whole-track
// formats carry 35 rings; WOZ can carry 160 distinct quarter-tracks.
inline std::vector<unsigned> capture(const DiskImage& disk, int step)
{
    const int rows = step == 1 ? DiskImage::kQuarterTracks : DiskImage::kTracks;
    std::vector<unsigned> counts(rows * bins);
    for (int row = 0; row < rows; ++row) {
        const int qt = row * step;
        const auto& events = disk.fluxEvents(qt);
        const int period = disk.trackPeriod(qt);
        if (period <= 0) continue;
        for (int tick : events)
            if (tick >= 0 && tick < period)
                ++counts[row * bins + int(int64_t(tick) * bins / period)];
    }
    return counts;
}

// One row's flux, copied under the machine lock so the counting and the
// format reading (DiskFormatMap.h) run without it. Rows that share their
// track (a WOZ maps up to three quarter-tracks to one) share the copy.
struct RowFlux {
    int period = 0;
    int track = 0;   // the whole track the head stands on there
    int same = -1;   // an earlier row holding the same flux, or -1
    std::vector<int> events;
};

inline std::vector<RowFlux> copyRows(const DiskImage& disk, int step)
{
    const int rows = step == 1 ? DiskImage::kQuarterTracks : DiskImage::kTracks;
    std::vector<RowFlux> out(rows);
    const std::vector<int>* previous = nullptr;
    for (int row = 0; row < rows; ++row) {
        const int qt = row * step;
        auto& r = out[row];
        r.track = DiskImage::wholeTrackOf(qt);
        r.period = disk.trackPeriod(qt);
        const auto& events = disk.fluxEvents(qt);
        if (previous == &events && row > 0 && out[row - 1].period == r.period) {
            r.same = out[row - 1].same >= 0 ? out[row - 1].same : row - 1;
        } else if (r.period > 0) {
            // Bounded: this runs under the state lock, and a crafted WOZ the
            // loader accepts carries a million transitions a track, sixty-four
            // times (a real track has about 50 000). The picture pools them
            // into a few thousand cells anyway.
            constexpr std::size_t kMaxRowEvents = 262144;
            r.events.assign(events.begin(),
                            events.begin() + static_cast<std::ptrdiff_t>(
                                                 std::min(events.size(), kMaxRowEvents)));
        }
        previous = &events;
    }
    return out;
}

inline const RowFlux& sourceOf(const std::vector<RowFlux>& rows, int row)
{
    return rows[rows[row].same >= 0 ? rows[row].same : row];
}

inline std::vector<unsigned> countRows(const std::vector<RowFlux>& rows)
{
    std::vector<unsigned> counts(rows.size() * bins);
    for (int row = 0; row < int(rows.size()); ++row) {
        const auto& r = sourceOf(rows, row);
        if (r.period <= 0) continue;
        for (int tick : r.events)
            if (tick >= 0 && tick < r.period)
                ++counts[row * bins + int(int64_t(tick) * bins / r.period)];
    }
    return counts;
}

/// Each row's slices, as DiskFormatMap reads them.
inline std::vector<FormatSlice> formatRows(const std::vector<RowFlux>& rows)
{
    std::vector<FormatSlice> out(rows.size() * bins);
    for (int row = 0; row < int(rows.size()); ++row) {
        const auto& r = rows[row];
        const auto at = out.begin() + std::ptrdiff_t(row) * bins;
        if (r.same >= 0) {
            // Same flux, but the address fields must name THIS row's track.
            const auto& src = rows[r.same];
            if (src.track == r.track) {
                std::copy_n(out.begin() + std::ptrdiff_t(r.same) * bins, bins, at);
                continue;
            }
            const auto s = classifyTrack(src.events, src.period, r.track, bins);
            std::copy(s.begin(), s.end(), at);
            continue;
        }
        if (r.period <= 0) continue;
        const auto s = classifyTrack(r.events, r.period, r.track, bins);
        std::copy(s.begin(), s.end(), at);
    }
    return out;
}

// Only data transfers light a sector. RWTS searches by reading *other*
// sectors' address fields. Keep repeated sector IDs at different angles
// separate, and join both halves of a data field crossing the index.
struct DataArc { int start = 0, length = 0; };
inline DataArc dataArc(const std::vector<FormatSlice>& fields, int row, int bin)
{
    if (row < 0 || static_cast<std::size_t>(row) >= fields.size() / bins || bin < 0 || bin >= bins)
        return {};
    const auto* track = fields.data() + row * bins;
    const auto sector = track[bin].sector;
    const auto matches = [&](int i) {
        const auto& f = track[i % bins];
        return f.sector == sector && (f.kind == Format::Data || f.part == FieldPart::Data);
    };
    if (sector < 0 || !matches(bin)) return {};
    DataArc arc{bin, 1};
    while (arc.length < bins && matches(arc.start + bins - 1)) {
        arc.start = (arc.start + bins - 1) % bins;
        ++arc.length;
    }
    while (arc.length < bins && matches(arc.start + arc.length)) ++arc.length;
    // A polled address or a sync byte can fall in the boundary bin.
    // Require a sample inside the payload before lighting the full field.
    const int offset = (bin + bins - arc.start) % bins;
    const int margin = arc.length / 5;
    return offset >= margin && offset < arc.length - margin ? arc : DataArc{};
}

// Image and probe share the same polar coordinates.
inline int index(float x, float y, int rows)
{
    const float r = std::sqrt(x*x + y*y);
    if (r > 1 || r < hub || rows <= 0) return -1;
    // One radial scale for every disk, so a 35-track DSK and a WOZ with
    // 40 track positions are drawn alike.
    const int slots = rows == DiskImage::kTracks ? DiskImage::kQuarterTracks : rows;
    const int slot = std::min(slots - 1, int((1-r) * slots / (1-hub)));
    const int row = rows == DiskImage::kTracks ? DiskImage::wholeTrackOf(slot) : slot;
    if (row >= rows) return -1;
    float angle = std::atan2(x, -y);
    if (angle < 0) angle += tau;
    return row * bins + std::min(bins-1, int(angle * bins / tau));
}

// A sequential scale: low densities are dark blue, high densities are gold.
inline std::array<uint8_t, 3> densityColor(unsigned count)
{
    constexpr std::array<std::array<int, 3>, 6> stops{{
        {8, 15, 29}, {28, 51, 96}, {39, 101, 147},
        {51, 163, 165}, {166, 207, 151}, {255, 227, 151}
    }};
    const unsigned scaled = std::min(count, 50u);
    const unsigned band = std::min(scaled / 10, 4u);
    const int part = int(scaled - band * 10);
    std::array<uint8_t, 3> rgb{};
    for (size_t c = 0; c < rgb.size(); ++c)
        rgb[c] = uint8_t((stops[band][c] * (10-part) + stops[band+1][c] * part) / 10);
    return rgb;
}

// The colour scale a slice is painted with (DiskFormatMap.h): the density
// scale for what RWTS reads, orange for non-standard, red for damaged.
enum class Scale : uint8_t { Density, NonStandard, Damaged };
inline Scale scaleOf(Format f)
{
    return f == Format::NonStandard ? Scale::NonStandard
         : f == Format::Damaged || f == Format::Invalid ? Scale::Damaged : Scale::Density;
}

// `formats`, when given (one slice per count), paints the slices RWTS would
// not read in the warm scales — the Disk Inspector's "Formats" picture.
inline std::vector<uint8_t> raster(const std::vector<unsigned>& counts, int size, bool color = true,
                                   const std::vector<FormatSlice>* formats = nullptr)
{
    const int rows = int(counts.size()) / bins;
    std::vector<uint8_t> rgba(size * size * 4);
    std::array<std::array<std::array<uint8_t, 3>, 51>, 3> palette;
    for (unsigned i = 0; i < 51; ++i) {
        const auto gray = uint8_t(i * 255 / 50);
        palette[0][i] = color ? densityColor(i) : std::array<uint8_t, 3>{gray, gray, gray};
        palette[1][i] = nonStandardColor(i);
        palette[2][i] = damagedColor(i);
    }
    const bool warm = color && formats && formats->size() == counts.size();
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const int i = index((2*x+1.f)/size-1, (2*y+1.f)/size-1, rows);
            if (i < 0) continue;
            const auto scale = warm ? scaleOf((*formats)[i].kind) : Scale::Density;
            const auto& rgb = palette[static_cast<int>(scale)][std::min(50u, counts[i])];
            auto* p = &rgba[(y * size + x) * 4];
            std::copy(rgb.begin(), rgb.end(), p);
            p[3] = 255;
        }
    }
    return rgba;
}
}
