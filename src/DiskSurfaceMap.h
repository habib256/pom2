// POM2 — GPL-3.0-or-later
#pragma once

#include "DiskImage.h"
#include <algorithm>
#include <array>
#include <cmath>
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

// Image and probe share the same polar coordinates.
inline int index(float x, float y, int rows)
{
    const float r = std::sqrt(x*x + y*y);
    if (r > 1 || r < hub || rows <= 0) return -1;
    // Use one radial scale in both panes, including when a 35-track DSK
    // is next to a WOZ with 40 track positions.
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

inline std::vector<uint8_t> raster(const std::vector<unsigned>& counts, int size, bool color = true)
{
    const int rows = int(counts.size()) / bins;
    std::vector<uint8_t> rgba(size * size * 4);
    std::array<std::array<uint8_t, 3>, 51> palette;
    for (unsigned i = 0; i < palette.size(); ++i) {
        const auto gray = uint8_t(i * 255 / 50);
        palette[i] = color ? densityColor(i) : std::array<uint8_t, 3>{gray, gray, gray};
    }
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const int i = index((2*x+1.f)/size-1, (2*y+1.f)/size-1, rows);
            if (i < 0) continue;
            const auto& rgb = palette[std::min(50u, counts[i])];
            auto* p = &rgba[(y * size + x) * 4];
            std::copy(rgb.begin(), rgb.end(), p);
            p[3] = 255;
        }
    }
    return rgba;
}
}
