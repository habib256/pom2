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

// TrueTypeFace.cpp — see TrueTypeFace.h.
// [B] Apple TrueType Reference Manual, chapters "The TrueType Font File",
//     'cmap', 'glyf', 'head', 'hhea', 'hmtx', 'loca', 'maxp'.

#include "TrueTypeFace.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace hgrpaint {
namespace {

constexpr std::size_t kMaxPoints = 6000;    // one glyph, components included
constexpr int kMaxDepth = 6;                // composites of composites
constexpr int kMaxParts = 256;              // components met in one glyph
constexpr int kSub = 8;                     // subsamples a side: 64 a pixel
constexpr int kCurveSteps = 8;
// Subsample rows summed over the segments a glyph's scan visits. A real
// glyph at the largest size crosses well under a million; a crafted one
// (6000 points zig-zagging over the em) crossed 36 million and took a
// quarter of a second a glyph on the UI thread (bug hunt 2026-12-09).
constexpr double kMaxScanWork = 4.0e6;
// The fill's work is the glyph's box, not its edges: two edges around the
// whole clamped box (8 x 8 em) filled every sample of it, 2.3 s a glyph at
// 512 px (bug hunt 2026-12-17). A box larger than this many em² stays
// blank, its advance kept.
// [F] Host bound, set from a survey, not a rule: over the bundled DejaVu
//     Sans / Sans Mono / Font Awesome and the ~250 fonts of a macOS 15
//     system font folder (2026-12-17), the largest real box was 11.4 em²
//     (Zapfino's 'f'), then 8.0 (Noto Nastaliq U+FDFD), 7.4 (Noto Sans
//     Cuneiform); DejaVu Sans stays under 1.8. Settled by the same survey
//     over a wider corpus (a Windows and a Linux font folder, CJK and
//     display faces): raise it if a real glyph comes out blank.
constexpr double kMaxBoxEm2 = 16.0;

} // namespace

bool TrueTypeFace::findTable(std::size_t dir, unsigned count, const char* tag, Table& out) const
{
    for (unsigned i = 0; i < count; ++i) {
        const std::size_t e = dir + 12u + static_cast<std::size_t>(i) * 16u;
        if (e + 16u > data_.size()) return false;
        if (std::memcmp(data_.data() + e, tag, 4) != 0) continue;
        const std::size_t off = u32(e + 8), len = u32(e + 12);
        if (off > data_.size() || len > data_.size() - off) return false;
        out = {off, len};
        return true;
    }
    return false;
}

bool TrueTypeFace::parse(std::vector<std::uint8_t> bytes, std::string& err)
{
    data_ = std::move(bytes);
    if (data_.size() < 12) { err = "not a font file"; return false; }
    std::size_t dir = 0;
    if (std::memcmp(data_.data(), "ttcf", 4) == 0) dir = u32(12);   // first of a collection
    if (dir > data_.size() - 12u) { err = "damaged font file"; return false; }
    const std::uint32_t kind = u32(dir);
    if (kind == 0x4F54544Fu) {                                       // 'OTTO'
        err = "an OpenType font with PostScript outlines: only TrueType ones are read";
        return false;
    }
    if (kind != 0x00010000u && kind != 0x74727565u) {                // 1.0, 'true'
        err = "not a TrueType font";
        return false;
    }
    const unsigned count = u16(dir + 4);
    if (!findTable(dir, count, "head", head_) || !findTable(dir, count, "maxp", maxp_) ||
        !findTable(dir, count, "hhea", hhea_) || !findTable(dir, count, "hmtx", hmtx_) ||
        !findTable(dir, count, "loca", loca_) || !findTable(dir, count, "glyf", glyf_) ||
        !findTable(dir, count, "cmap", cmap_) || head_.len < 54 || maxp_.len < 6 ||
        hhea_.len < 36) {
        err = "damaged font file, or one with no TrueType outlines";
        return false;
    }
    unitsPerEm_ = u16(head_.off + 18);
    longLoca_ = s16(head_.off + 50) != 0;
    numGlyphs_ = u16(maxp_.off + 4);
    ascent_ = s16(hhea_.off + 4);
    descent_ = s16(hhea_.off + 6);
    lineGap_ = std::max<int>(0, s16(hhea_.off + 8));
    numHMetrics_ = u16(hhea_.off + 34);
    if (unitsPerEm_ < 16 || unitsPerEm_ > 16384 || numGlyphs_ == 0 || numHMetrics_ == 0) {
        err = "damaged font file";
        return false;
    }

    // The widest Unicode map the font has.
    int best = 0;
    const unsigned subs = u16(cmap_.off + 2);
    for (unsigned i = 0; i < subs; ++i) {
        const std::size_t e = cmap_.off + 4u + static_cast<std::size_t>(i) * 8u;
        if (e + 8u > cmap_.off + cmap_.len) break;
        const unsigned platform = u16(e), encoding = u16(e + 2);
        const std::size_t rel = u32(e + 4);
        if (rel >= cmap_.len) continue;
        const unsigned format = u16(cmap_.off + rel);
        if (format != 0 && format != 4 && format != 6 && format != 12) continue;
        int rank = 0;
        if (platform == 3 && encoding == 10) rank = 5;
        else if (platform == 0)              rank = format == 12 ? 4 : 2;
        else if (platform == 3 && encoding == 1) rank = 3;
        else if (platform == 3 && encoding == 0) rank = 1;
        else if (platform == 1 && encoding == 0) rank = 1;
        if (rank <= best) continue;
        best = rank;
        sub_ = cmap_.off + rel;
        symbol_ = platform == 3 && encoding == 0;
    }
    if (best == 0) { err = "the font has no character map POM2 reads"; return false; }
    return true;
}

int TrueTypeFace::lineHeight(int px) const
{
    const double scale = static_cast<double>(px) / unitsPerEm_;
    const int h = static_cast<int>(std::lround((ascent_ - descent_ + lineGap_) * scale));
    return std::clamp(h, 1, px * 4);
}

unsigned TrueTypeFace::glyphIndex(std::uint32_t codePoint) const
{
    unsigned g = cmapLookup(codePoint);
    if (g == 0 && symbol_ && codePoint < 0x100) g = cmapLookup(0xF000u + codePoint);
    return g < numGlyphs_ ? g : 0;
}

unsigned TrueTypeFace::cmapLookup(std::uint32_t cp) const
{
    switch (u16(sub_)) {
    case 0:
        return cp < 256 ? u8(sub_ + 6 + cp) : 0u;
    case 6: {
        const std::uint32_t first = u16(sub_ + 6), n = u16(sub_ + 8);
        return cp >= first && cp - first < n ? u16(sub_ + 10 + (cp - first) * 2u) : 0u;
    }
    case 4: {
        if (cp > 0xFFFF) return 0;
        const std::size_t segs = u16(sub_ + 6) / 2u;
        const std::size_t ends = sub_ + 14, starts = ends + segs * 2 + 2;
        const std::size_t deltas = starts + segs * 2, ranges = deltas + segs * 2;
        for (std::size_t i = 0; i < segs; ++i) {
            if (cp > u16(ends + i * 2)) continue;
            const std::uint32_t start = u16(starts + i * 2);
            if (cp < start) return 0;
            const std::uint32_t range = u16(ranges + i * 2);
            const std::uint32_t delta = u16(deltas + i * 2);
            if (range == 0) return (cp + delta) & 0xFFFFu;
            const unsigned g = u16(ranges + i * 2 + range + (cp - start) * 2u);
            return g ? (g + delta) & 0xFFFFu : 0u;
        }
        return 0;
    }
    case 12: {
        std::uint32_t lo = 0, hi = u32(sub_ + 12);
        while (lo < hi) {
            const std::uint32_t mid = lo + (hi - lo) / 2;
            const std::size_t e = sub_ + 16 + static_cast<std::size_t>(mid) * 12u;
            if (cp < u32(e)) hi = mid;
            else if (cp > u32(e + 4)) lo = mid + 1;
            else return u32(e + 8) + (cp - u32(e));
        }
        return 0;
    }
    default:
        return 0;
    }
}

bool TrueTypeFace::glyphData(unsigned glyph, std::size_t& off, std::size_t& len) const
{
    if (glyph >= numGlyphs_) return false;
    const std::size_t size = longLoca_ ? 4u : 2u;
    const std::size_t e = static_cast<std::size_t>(glyph) * size;
    if (e + 2 * size > loca_.len) return false;
    const std::size_t a = longLoca_ ? u32(loca_.off + e) : u16(loca_.off + e) * 2u;
    const std::size_t b = longLoca_ ? u32(loca_.off + e + 4) : u16(loca_.off + e + 2) * 2u;
    if (b > glyf_.len || b <= a || b - a < 10) return false;         // empty or bad
    off = glyf_.off + a;
    len = b - a;
    return true;
}

void TrueTypeFace::outline(unsigned glyph, Outline& out, int depth) const
{
    std::size_t off = 0, len = 0;
    // Counted BEFORE the depth test: a component past the depth limit is
    // still a component met, so a composite at the last depth cannot walk a
    // list of 100 000 entries for free, 250 times over (bug hunt 2026-12-17:
    // 4.5 s for one character of a crafted 30 MB font).
    if (++out.parts > kMaxParts || depth > kMaxDepth || !glyphData(glyph, off, len)) return;
    const int contours = s16(off);
    if (contours >= 0) simpleOutline(off + 10, off + len, contours, out);
    else               compositeOutline(off + 10, off + len, out, depth);
}

void TrueTypeFace::simpleOutline(std::size_t off, std::size_t end, int contours,
                                 Outline& out) const
{
    if (contours == 0 || off + static_cast<std::size_t>(contours) * 2 + 2 > end) return;
    std::vector<std::size_t> ends(static_cast<std::size_t>(contours));
    std::size_t points = 0;
    for (std::size_t i = 0; i < ends.size(); ++i) {
        ends[i] = u16(off + i * 2) + std::size_t{1};
        if (ends[i] < points) return;                                // not ascending
        points = ends[i];
    }
    if (points > kMaxPoints || out.points + points > kMaxPoints) return;
    off += ends.size() * 2;
    off += 2u + u16(off);                                            // the instructions

    std::vector<std::uint8_t> flags(points);
    for (std::size_t i = 0; i < points;) {
        if (off >= end) return;
        const std::uint8_t f = u8(off++);
        flags[i++] = f;
        if (f & 8) {
            if (off >= end) return;
            for (unsigned n = u8(off++); n && i < points; --n) flags[i++] = f;
        }
    }
    std::vector<double> xs(points), ys(points);
    const auto coords = [&](std::vector<double>& v, unsigned shortBit, unsigned sameBit) {
        int c = 0;
        for (std::size_t i = 0; i < points; ++i) {
            if (flags[i] & shortBit) {
                if (off >= end) return false;
                const int d = u8(off++);
                c += (flags[i] & sameBit) ? d : -d;
            } else if (!(flags[i] & sameBit)) {
                if (off + 2 > end) return false;
                c += s16(off);
                off += 2;
            }
            v[i] = c;
        }
        return true;
    };
    if (!coords(xs, 2, 16) || !coords(ys, 4, 32)) return;
    out.points += points;
    std::size_t start = 0;
    for (const std::size_t stop : ends) {
        Contour c;
        for (std::size_t i = start; i < stop; ++i)
            c.push_back({xs[i], ys[i], (flags[i] & 1) != 0});
        if (c.size() >= 2) out.contours.push_back(std::move(c));
        start = stop;
    }
}

void TrueTypeFace::compositeOutline(std::size_t off, std::size_t end, Outline& out,
                                    int depth) const
{
    for (;;) {
        if (off + 4 > end) return;
        const unsigned flags = u16(off), part = u16(off + 2);
        off += 4;
        double dx = 0, dy = 0;
        const bool words = (flags & 1) != 0;
        if (off + (words ? 4u : 2u) > end) return;
        if (flags & 2) {                                             // ARGS_ARE_XY
            dx = words ? s16(off)     : static_cast<std::int8_t>(u8(off));
            dy = words ? s16(off + 2) : static_cast<std::int8_t>(u8(off + 1));
        }
        off += words ? 4u : 2u;
        double a = 1, b = 0, c = 0, d = 1;
        const auto f2 = [&](std::size_t o) { return s16(o) / 16384.0; };
        const std::size_t extra = (flags & 0x08) ? 2u : (flags & 0x40) ? 4u
                                : (flags & 0x80) ? 8u : 0u;
        if (off + extra > end) return;
        if (flags & 0x08)      { a = d = f2(off); }
        else if (flags & 0x40) { a = f2(off); d = f2(off + 2); }
        else if (flags & 0x80) { a = f2(off); b = f2(off + 2); c = f2(off + 4); d = f2(off + 6); }
        off += extra;

        const std::size_t first = out.contours.size();
        outline(part, out, depth + 1);
        if (out.parts > kMaxParts) return;
        for (std::size_t i = first; i < out.contours.size(); ++i)
            for (Point& p : out.contours[i]) {
                const double x = p.x, y = p.y;
                p.x = a * x + c * y + dx;
                p.y = b * x + d * y + dy;
            }
        if (!(flags & 0x20)) return;                                 // MORE_COMPONENTS
    }
}

FontGlyph TrueTypeFace::render(std::uint32_t codePoint, int px, int threshold,
                               int maxWidth, int maxHeight) const
{
    const unsigned index = glyphIndex(codePoint);
    const double scale = static_cast<double>(px) / unitsPerEm_;
    FontGlyph g;
    const std::size_t m = std::min(index, numHMetrics_ - 1);
    g.advance = std::clamp(static_cast<int>(std::lround(u16(hmtx_.off + m * 4) * scale)),
                           0, px * 4);

    Outline o;
    outline(index, o, 0);
    // Segments in pixels, y down from the top of the line.
    const double top = std::lround(ascent_ * scale);
    struct Seg { double x0, y0, x1, y1; };
    std::vector<Seg> segs;
    double minX = 1e9, maxX = -1e9, minY = 1e9, maxY = -1e9;
    const auto addSeg = [&](double x0, double y0, double x1, double y1) {
        segs.push_back({x0, y0, x1, y1});
        minX = std::min({minX, x0, x1}); maxX = std::max({maxX, x0, x1});
        minY = std::min({minY, y0, y1}); maxY = std::max({maxY, y0, y1});
    };
    for (const Contour& c : o.contours) {
        // Expand the implied on-curve points, starting on one.
        std::vector<Point> p;
        for (std::size_t i = 0; i < c.size(); ++i) {
            const Point& a = c[i];
            const Point& b = c[(i + 1) % c.size()];
            p.push_back(a);
            if (!a.on && !b.on) p.push_back({(a.x + b.x) / 2, (a.y + b.y) / 2, true});
        }
        std::size_t s = 0;
        while (s < p.size() && !p[s].on) ++s;
        if (s == p.size()) continue;
        std::rotate(p.begin(), p.begin() + static_cast<std::ptrdiff_t>(s), p.end());
        const auto X = [&](const Point& q) { return q.x * scale; };
        const auto Y = [&](const Point& q) { return top - q.y * scale; };
        for (std::size_t i = 0; i < p.size();) {
            const Point& a = p[i];
            const Point& b = p[(i + 1) % p.size()];
            if (b.on) { addSeg(X(a), Y(a), X(b), Y(b)); ++i; continue; }
            const Point& e = p[(i + 2) % p.size()];
            double lx = X(a), ly = Y(a);
            for (int k = 1; k <= kCurveSteps; ++k) {
                const double t = static_cast<double>(k) / kCurveSteps, u = 1 - t;
                const double nx = u * u * X(a) + 2 * u * t * X(b) + t * t * X(e);
                const double ny = u * u * Y(a) + 2 * u * t * Y(b) + t * t * Y(e);
                addSeg(lx, ly, nx, ny);
                lx = nx; ly = ny;
            }
            i += 2;
        }
    }
    if (segs.empty()) return g;

    // A box no larger than a sane glyph, whatever the coordinates say.
    const int lim = px * 4;
    const auto edge = [&](double v, bool up) {
        return static_cast<int>(std::clamp(up ? std::ceil(v) : std::floor(v),
                                           static_cast<double>(-lim), static_cast<double>(lim)));
    };
    const int x0 = edge(minX, false), x1 = edge(maxX, true);
    const int y0 = edge(minY, false), y1 = edge(maxY, true);
    if (x1 <= x0 || y1 <= y0) return g;
    // Fit to page can reject an oversize outline before rasterising it.
    if ((maxWidth && x1 - x0 > maxWidth) || (maxHeight && y1 - y0 > maxHeight)) return g;
    g.x = x0; g.y = y0; g.w = x1 - x0; g.h = y1 - y0;
    const std::size_t w = static_cast<std::size_t>(g.w), h = static_cast<std::size_t>(g.h);
    // Keep the old absolute allocation/work bound when scaling a tiny
    // mark to a page. Test before multiplying, including on 32-bit hosts.
    if (w > (4u * 1024u * 1024u) / h ||
        static_cast<double>(w) * static_cast<double>(h) >
        kMaxBoxEm2 * static_cast<double>(px) * static_cast<double>(px)) {
        g.w = g.h = 0;
        return g;
    }
    // The work is what an active-edge scan visits: each segment on the
    // subsample rows it spans. Past the bound the glyph stays blank (its
    // advance is kept), rather than freezing the window that draws it.
    double work = 0;
    for (const Seg& s : segs) {
        const double lo = std::max(std::min(s.y0, s.y1), static_cast<double>(y0));
        const double hi = std::min(std::max(s.y0, s.y1), static_cast<double>(y1));
        if (hi > lo) work += (hi - lo) * kSub + 1;
    }
    if (work > kMaxScanWork) { g.w = g.h = 0; return g; }
    std::sort(segs.begin(), segs.end(), [](const Seg& a, const Seg& b) {
        return std::min(a.y0, a.y1) < std::min(b.y0, b.y1);
    });
    std::vector<std::uint8_t> cover(w * h, 0);
    std::vector<std::pair<double, int>> hits;
    std::vector<const Seg*> active;
    std::size_t next = 0;
    for (std::size_t sy = 0; sy < h * kSub; ++sy) {
        const double y = y0 + (static_cast<double>(sy) + 0.5) / kSub;
        hits.clear();
        while (next < segs.size() && std::min(segs[next].y0, segs[next].y1) <= y)
            active.push_back(&segs[next++]);
        for (std::size_t i = 0; i < active.size();) {
            const Seg& s = *active[i];
            if (std::max(s.y0, s.y1) <= y) {                 // passed: never again
                active[i] = active.back();
                active.pop_back();
                continue;
            }
            ++i;
            const bool down = s.y0 <= y && s.y1 > y, rise = s.y1 <= y && s.y0 > y;
            if (!down && !rise) continue;
            hits.emplace_back(s.x0 + (y - s.y0) * (s.x1 - s.x0) / (s.y1 - s.y0), down ? 1 : -1);
        }
        std::sort(hits.begin(), hits.end());
        int winding = 0;
        for (std::size_t i = 0; i + 1 < hits.size(); ++i) {
            winding += hits[i].second;
            if (winding == 0) continue;                              // nonzero rule
            // The samples whose centre lies in [left, right).
            const double l = (hits[i].first - x0) * kSub - 0.5;
            const double r = (hits[i + 1].first - x0) * kSub - 0.5;
            const double max = static_cast<double>(w * kSub);
            const std::size_t from = static_cast<std::size_t>(std::clamp(std::ceil(l), 0.0, max));
            const std::size_t to   = static_cast<std::size_t>(std::clamp(std::ceil(r), 0.0, max));
            // A pixel at a time, kSub samples for each one the span covers
            // whole: the same counts as one sample at a time, kSub times
            // less work (the box bound above assumes it).
            if (from >= to) continue;
            std::uint8_t* row = &cover[(sy / kSub) * w];
            const std::size_t p0 = from / kSub, p1 = (to - 1) / kSub;
            if (p0 == p1) { row[p0] = static_cast<std::uint8_t>(row[p0] + (to - from)); continue; }
            row[p0] = static_cast<std::uint8_t>(row[p0] + ((p0 + 1) * kSub - from));
            for (std::size_t p = p0 + 1; p < p1; ++p) row[p] = static_cast<std::uint8_t>(row[p] + kSub);
            row[p1] = static_cast<std::uint8_t>(row[p1] + (to - p1 * kSub));
        }
    }
    g.px.resize(w * h);
    for (std::size_t i = 0; i < cover.size(); ++i) g.px[i] = cover[i] >= threshold ? 1 : 0;
    return g;
}

} // namespace hgrpaint
