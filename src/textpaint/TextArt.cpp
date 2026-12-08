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

// TextArt — see TextArt.h. Ported from POM1's AsciiArt.cpp (same author).

#include "TextArt.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

namespace textpaint {
namespace art {

namespace {

/// A glyph as it lands in its 7 x 8 cell: 1 = lit dot.
using Cell = std::array<float, kCellW * kCellH>;

Cell glyphCell(const GlyphRows& g, uint8_t code)
{
    Cell c{};
    for (int r = 0; r < kCellH; ++r)
        for (int x = 0; x < kCellW; ++x)
            c[static_cast<std::size_t>(r * kCellW + x)] = (g[code][static_cast<std::size_t>(r)] >> x) & 1u ? 1.0f : 0.0f;
    return c;
}

/// 3 x 3 box blur inside the cell, edges clamped: two shapes one dot apart
/// should score as near, not as far as two unrelated ones.
Cell blur(const Cell& in)
{
    Cell out{};
    for (int y = 0; y < kCellH; ++y) {
        for (int x = 0; x < kCellW; ++x) {
            float sum = 0.0f;
            int n = 0;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const int yy = y + dy, xx = x + dx;
                    if (yy < 0 || yy >= kCellH || xx < 0 || xx >= kCellW) continue;
                    sum += in[static_cast<std::size_t>(yy * kCellW + xx)];
                    ++n;
                }
            }
            out[static_cast<std::size_t>(y * kCellW + x)] = sum / static_cast<float>(n);
        }
    }
    return out;
}

float mean(const Cell& c)
{
    float s = 0.0f;
    for (float v : c) s += v;
    return s / static_cast<float>(c.size());
}

float adjust(float v, const Params& p)
{
    if (p.invert) v = 1.0f - v;
    v = (v - 0.5f) * p.contrast + 0.5f + p.brightness;
    v = std::min(1.0f, std::max(0.0f, v));
    const float g = std::min(5.0f, std::max(0.2f, p.gamma));
    return std::pow(v, 1.0f / g);
}

int columnsOf(const Params& p) { return p.cols == 80 ? 80 : kCols; }

/// Frame, then area-sample into the (cols x 7) x 192 dot grid. Picture
/// outside the frame is dropped; frame outside the picture samples black.
std::vector<float> sampleDots(const Grey& pic, const Params& p)
{
    const int dotsW = columnsOf(p) * kCellW, dotsH = kRows * kCellH;
    std::vector<float> dots(static_cast<std::size_t>(dotsW * dotsH), 0.0f);
    const FrameRect fr = frameRect(pic.w, pic.h, p.framing);
    const double sx = fr.w / dotsW, sy = fr.h / dotsH;
    for (int dy = 0; dy < dotsH; ++dy) {
        const double ya = fr.y + dy * sy, yb = ya + sy;
        for (int dx = 0; dx < dotsW; ++dx) {
            const double xa = fr.x + dx * sx, xb = xa + sx;
            // Weights over the whole dot (outside = black, counted in the area).
            double acc = 0.0;
            const int y0 = std::max(0, static_cast<int>(std::floor(ya)));
            const int y1 = std::min(pic.h, static_cast<int>(std::ceil(yb)));
            const int x0 = std::max(0, static_cast<int>(std::floor(xa)));
            const int x1 = std::min(pic.w, static_cast<int>(std::ceil(xb)));
            for (int y = y0; y < y1; ++y) {
                const double wy = std::min<double>(y + 1, yb) - std::max<double>(y, ya);
                if (wy <= 0) continue;
                for (int x = x0; x < x1; ++x) {
                    const double wx = std::min<double>(x + 1, xb) - std::max<double>(x, xa);
                    if (wx <= 0) continue;
                    acc += wx * wy * pic.px[static_cast<std::size_t>(y) * static_cast<std::size_t>(pic.w) +
                                            static_cast<std::size_t>(x)];
                }
            }
            dots[static_cast<std::size_t>(dy * dotsW + dx)] = adjust(static_cast<float>(acc / (sx * sy)), p);
        }
    }
    return dots;
}

} // namespace

FrameRect frameRect(int w, int h, const Framing& f)
{
    FrameRect r;
    if (w <= 0 || h <= 0) return r;
    const double aspect = f.aspect > 0.0f ? static_cast<double>(f.aspect)
                                          : static_cast<double>(w) / h;
    double cw = w, ch = h;
    const double shape = cw / ch;
    if (shape > aspect * (1.0 + 1e-6)) cw = ch * aspect;
    else if (shape < aspect * (1.0 - 1e-6)) ch = cw / aspect;
    const double zoom = std::min<double>(kMaxZoom, std::max<double>(kMinZoom, f.zoom));
    r.w = cw / zoom;
    r.h = ch / zoom;
    r.x = std::min(1.0, std::max(0.0, static_cast<double>(f.centerX))) * w - r.w / 2.0;
    r.y = std::min(1.0, std::max(0.0, static_cast<double>(f.centerY))) * h - r.h / 2.0;
    return r;
}

Framing framingFor(int w, int h, const Framing& f, double cx, double cy, double frameW)
{
    Framing out = f;
    if (w <= 0 || h <= 0 || !(frameW > 0.0)) return out;
    Framing unit = f;
    unit.zoom = 1.0f;
    const double fullW = frameRect(w, h, unit).w;
    out.zoom = static_cast<float>(std::min<double>(kMaxZoom, std::max<double>(kMinZoom, fullW / frameW)));
    out.centerX = static_cast<float>(std::min(1.0, std::max(0.0, cx / w)));
    out.centerY = static_cast<float>(std::min(1.0, std::max(0.0, cy / h)));
    return out;
}

Framing panFrame(int w, int h, const Framing& f, double dx, double dy)
{
    const FrameRect r = frameRect(w, h, f);
    return framingFor(w, h, f, r.x + r.w / 2.0 + dx, r.y + r.h / 2.0 + dy, r.w);
}

Framing zoomFrameAbout(int w, int h, const Framing& f, double factor, double px, double py)
{
    if (!(factor > 0.0)) return f;
    const FrameRect r = frameRect(w, h, f);
    // The zoom clamps first, so the anchor follows the factor actually taken.
    const Framing sized = framingFor(w, h, f, r.x + r.w / 2.0, r.y + r.h / 2.0, r.w / factor);
    const double k = r.w / frameRect(w, h, sized).w;
    const double cx = px + (r.x + r.w / 2.0 - px) / k;
    const double cy = py + (r.y + r.h / 2.0 - py) / k;
    return framingFor(w, h, sized, cx, cy, r.w / k);
}

Framing centreFrameOn(int w, int h, const Framing& f, double px, double py)
{
    return framingFor(w, h, f, px, py, frameRect(w, h, f).w);
}

Framing fitWholePicture(int w, int h, const Framing& f)
{
    if (w <= 0 || h <= 0) return f;
    Framing unit = f;
    unit.zoom = 1.0f;
    const FrameRect r = frameRect(w, h, unit);
    const double frameW = std::max<double>(w, h * (r.w / r.h));
    return framingFor(w, h, f, w / 2.0, h / 2.0, frameW);
}

View fitView(int w, int h, const FrameRect& fr, double viewW, double viewH, double marginPx)
{
    View v;
    if (w <= 0 || h <= 0) return v;
    const double x0 = std::min(0.0, fr.x), y0 = std::min(0.0, fr.y);
    const double x1 = std::max<double>(w, fr.x + fr.w), y1 = std::max<double>(h, fr.y + fr.h);
    const double availW = std::max(1.0, viewW - 2.0 * marginPx);
    const double availH = std::max(1.0, viewH - 2.0 * marginPx);
    v.scale = std::min(availW / (x1 - x0), availH / (y1 - y0));
    v.originX = (viewW - (x1 - x0) * v.scale) / 2.0 - x0 * v.scale;
    v.originY = (viewH - (y1 - y0) * v.scale) / 2.0 - y0 * v.scale;
    return v;
}

Rgba shrinkToFit(const uint8_t* rgba, int w, int h, int maxSide)
{
    Rgba out;
    if (rgba == nullptr || w <= 0 || h <= 0 || maxSide <= 0) return out;
    const int longest = std::max(w, h);
    if (longest <= maxSide) {
        out.w = w;
        out.h = h;
        out.px.assign(rgba, rgba + static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
        return out;
    }
    out.w = std::max(1, static_cast<int>(static_cast<long long>(w) * maxSide / longest));
    out.h = std::max(1, static_cast<int>(static_cast<long long>(h) * maxSide / longest));
    out.px.assign(static_cast<std::size_t>(out.w) * static_cast<std::size_t>(out.h) * 4, 0);
    for (int y = 0; y < out.h; ++y) {
        const double ya = static_cast<double>(y) * h / out.h;
        const double yb = std::min<double>(h, static_cast<double>(y + 1) * h / out.h);
        for (int x = 0; x < out.w; ++x) {
            const double xa = static_cast<double>(x) * w / out.w;
            const double xb = std::min<double>(w, static_cast<double>(x + 1) * w / out.w);
            double colour[3] = {};
            double coverage = 0.0;
            for (int sy = static_cast<int>(ya); sy < yb; ++sy) {
                const double wy = std::min<double>(sy + 1, yb) - std::max<double>(sy, ya);
                for (int sx = static_cast<int>(xa); sx < xb; ++sx) {
                    const double wx = std::min<double>(sx + 1, xb) - std::max<double>(sx, xa);
                    const auto* pixel = rgba + (static_cast<std::size_t>(sy) * w + sx) * 4;
                    const double alpha = wx * wy * pixel[3];
                    coverage += alpha;
                    for (int c = 0; c < 3; ++c)
                        colour[c] += alpha * pixel[c];
                }
            }
            auto* pixel = out.px.data() + (static_cast<std::size_t>(y) * out.w + x) * 4;
            pixel[3] = static_cast<uint8_t>(std::lround(coverage / ((xb - xa) * (yb - ya))));
            if (coverage > 0.0)
                for (int c = 0; c < 3; ++c)
                    pixel[c] = static_cast<uint8_t>(std::lround(colour[c] / coverage));
        }
    }
    return out;
}

Grey greyFromRgba(const uint8_t* rgba, int w, int h)
{
    Grey g;
    if (rgba == nullptr || w <= 0 || h <= 0) return g;
    g.w = w;
    g.h = h;
    g.px.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
    for (std::size_t i = 0; i < g.px.size(); ++i) {
        const uint8_t* p = rgba + i * 4;
        const float l = (0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]) / 255.0f;
        g.px[i] = l * (p[3] / 255.0f);
    }
    return g;
}

int litDots(const GlyphRows& glyphs, uint8_t code)
{
    int n = 0;
    for (uint8_t row : glyphs[code])
        for (int x = 0; x < kCellW; ++x) n += (row >> x) & 1;
    return n;
}

Art convert(const Grey& picture, const GlyphRows& glyphs,
            const std::vector<uint8_t>& allowed, const Params& params)
{
    const int cols = columnsOf(params);
    const int dotsW = cols * kCellW;
    Art art;
    art.cols = cols;
    art.codes.assign(static_cast<std::size_t>(cols) * kRows, kBlank);
    if (allowed.empty()) return art;
    if (picture.w <= 0 || picture.h <= 0 ||
        picture.px.size() / static_cast<std::size_t>(picture.w) < static_cast<std::size_t>(picture.h)) {
        const auto darkest = std::min_element(allowed.begin(), allowed.end(), [&](uint8_t a, uint8_t b) {
            return litDots(glyphs, a) < litDots(glyphs, b);
        });
        std::fill(art.codes.begin(), art.codes.end(), *darkest);
        return art;
    }

    // Candidates, with what each is matched on.
    struct Candidate { uint8_t code; Cell shape; float ink; };
    std::vector<Candidate> cands;
    cands.reserve(allowed.size());
    int maxDots = 1;
    for (uint8_t code : allowed) {
        const Cell raw = glyphCell(glyphs, code);
        cands.push_back({code, blur(raw), mean(raw)});
        maxDots = std::max(maxDots, litDots(glyphs, code));
    }
    // Density mode compares brightness with ink scaled to the densest glyph,
    // so a white cell maps to the densest character, not to an unreachable 1.0.
    const float inkScale = static_cast<float>(kCellW * kCellH) / static_cast<float>(maxDots);

    const std::vector<float> dots = sampleDots(picture, params);
    std::vector<float> carry(static_cast<std::size_t>(cols * kRows), 0.0f);   // diffused error

    for (int row = 0; row < kRows; ++row) {
        for (int col = 0; col < cols; ++col) {
            Cell patch{};
            for (int y = 0; y < kCellH; ++y)
                for (int x = 0; x < kCellW; ++x)
                    patch[static_cast<std::size_t>(y * kCellW + x)] =
                        dots[static_cast<std::size_t>((row * kCellH + y) * dotsW + col * kCellW + x)];
            const float bias = params.dither ? carry[static_cast<std::size_t>(row * cols + col)] : 0.0f;
            const Cell target = blur(patch);
            const float want = std::min(1.0f, std::max(0.0f, mean(patch) + bias));

            const Candidate* best = &cands.front();
            float bestScore = std::numeric_limits<float>::max();
            for (const Candidate& c : cands) {
                float score;
                if (params.mode == Mode::Density) {
                    score = std::fabs(c.ink * inkScale - want);
                } else {
                    score = 0.0f;
                    for (std::size_t i = 0; i < target.size(); ++i) {
                        const float d = target[i] + bias - c.shape[i];
                        score += d * d;
                    }
                }
                if (score < bestScore) { bestScore = score; best = &c; }
            }
            art.codes[static_cast<std::size_t>(row * cols + col)] = best->code;

            if (params.dither) {
                // Floyd-Steinberg over cells, on the brightness the cell asked
                // for versus the ink the glyph gives.
                const float got = params.mode == Mode::Density ? best->ink * inkScale : best->ink;
                const float err = want - got;
                auto push = [&](int r, int c, float w) {
                    if (r < kRows && c >= 0 && c < cols)
                        carry[static_cast<std::size_t>(r * cols + c)] += err * w;
                };
                push(row, col + 1, 7.0f / 16.0f);
                push(row + 1, col - 1, 3.0f / 16.0f);
                push(row + 1, col, 5.0f / 16.0f);
                push(row + 1, col + 1, 1.0f / 16.0f);
            }
        }
    }
    return art;
}

std::string toText(const Art& art, bool altChar, bool lowercase)
{
    std::string out;
    for (int row = 0; row < kRows; ++row) {
        std::string line;
        for (int col = 0; col < art.cols; ++col) {
            const char c = decodeScreenCode(art.at(col, row), altChar, lowercase).ascii;
            // $FF (and inverse $7F) is DEL, a control character on a host
            // clipboard; the Apple II draws a checkerboard there: '#'.
            line += (c == 0x7F) ? '#' : c;
        }
        while (!line.empty() && line.back() == ' ') line.pop_back();
        out += line;
        out += '\n';
    }
    return out;
}

std::vector<uint8_t> toPage(const Art& art, uint8_t hole)
{
    const int cols = art.cols == 80 ? 80 : kCols;
    std::vector<uint8_t> page(static_cast<std::size_t>(cols == 80 ? 2 * kPageBytes : kPageBytes), hole);
    if (art.codes.size() < static_cast<std::size_t>(cols) * kRows) return page;
    for (int row = 0; row < kRows; ++row)
        for (int x = 0; x < cols; ++x)
            page[static_cast<std::size_t>(cellBufferOffset(x, row, cols))] = art.at(x, row);
    return page;
}

} // namespace art
} // namespace textpaint
