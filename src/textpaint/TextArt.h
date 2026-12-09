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

// TextArt — picture -> Apple II text page: 40 (or 80) x 24 screen codes,
// matched against the glyphs of a real character generator.
//
// Ported from POM1 (same author, same licence): src/AsciiArt.{h,cpp}, the
// Apple-1 "Image to Apple-1 Text" converter, itself inspired by RDK Apple-1's
// Photo -> ASCII (crates/apple1-core/src/asciiart.rs @ 0ef0d79,
// Old-Wirehead/rdk-apple1): the 40 x 24 grid and the framing of the picture.
// The shape matcher against the real ROM is POM1's.
//
// PURE: pixels, a glyph table and a list of allowed screen codes in, screen
// codes out. No ROM file, no host, no ImGui — the Text editor's import
// dialog (TextEditor_Import.cpp) is the front end, and the host hands it the
// glyphs of the character generator the user picked.
//
// What changed for the Apple II:
//   * the glyphs are any generator's 256 screen codes as the screen shows
//     them (TextPageModel.h GlyphRows: 7 dots a row, all of them drawn), and
//     the caller decides which codes may be used (allowedCodes): upper case
//     only on a ][+, never a flashing code (it adds no shape), MouseText on request;
//   * the Apple II CAN draw dark on lit: the inverse codes double the shapes
//     and take the density ramp up to a fully lit cell;
//   * nothing is printed, the page is poked: all 40 columns of the last row
//     are used (POM1 kept the 40th blank because printing it scrolled);
//   * 80 columns: 80 x 24 cells over a 560 x 192 dot grid;
//   * POM1's BASIC and 6502 program outputs are not carried over — "copy as
//     text" is (toText).
//
// Two ways to choose a character, because they want different pictures:
//   * SHAPE — each 7 x 8-dot cell is compared with every allowed glyph AS
//     DRAWN, after a light blur so near-misses still score: line art, logos.
//   * DENSITY — each cell's brightness is matched to a glyph's lit-dot count,
//     a ramp computed from the same glyphs rather than typed in: photographs.
// Both can error-diffuse (Floyd-Steinberg over cells), invert, and take
// brightness / contrast / gamma.

#ifndef TEXTPAINT_TEXT_ART_H
#define TEXTPAINT_TEXT_ART_H

#include "TextPageModel.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace textpaint {
namespace art {

/// A grey picture, row-major, 0 = black ... 1 = white.
struct Grey {
    int w = 0;
    int h = 0;
    std::vector<float> px;
};

/// From 8-bit RGBA. A transparent pixel is black — the screen's background.
Grey greyFromRgba(const uint8_t* rgba, int w, int h);

enum class Mode : uint8_t { Shape, Density };

/// Framing. The frame is the screen's 4:3 shape; at zoom 1 it is the largest
/// 4:3 window that fits the picture. Zoom > 1 frames closer (up to 16x),
/// zoom < 1 pulls back and the frame overhangs the picture, the margin black
/// like the screen (down to 0.25x or far enough to fit a very wide or tall
/// picture). The centre is in picture fractions.
struct Framing {
    float zoom = 1.0f;
    float centerX = 0.5f;
    float centerY = 0.5f;
    /// Width / height of the frame in PICTURE pixels. 4:3 keeps the picture's
    /// proportions on the monitor; 0 takes the picture's own shape.
    float aspect = 4.0f / 3.0f;
};

/// The frame `f` cuts out of a w x h picture, in picture pixels.
struct FrameRect { double x = 0, y = 0, w = 0, h = 0; };
FrameRect frameRect(int w, int h, const Framing& f);

inline constexpr float kMinZoom = 0.25f;
inline constexpr float kMaxZoom = 16.0f;

/// The inverse of frameRect(): the Framing whose frame is centred on picture
/// point (cx, cy) and `frameW` picture pixels wide.
Framing framingFor(int w, int h, const Framing& f, double cx, double cy, double frameW);
/// Slide the frame by (dx, dy) picture pixels.
Framing panFrame(int w, int h, const Framing& f, double dx, double dy);
/// Zoom by `factor` (> 1 = closer) keeping picture point (px, py) in place.
Framing zoomFrameAbout(int w, int h, const Framing& f, double factor, double px, double py);
/// Centre the frame on picture point (px, py), same size.
Framing centreFrameOn(int w, int h, const Framing& f, double px, double py);
/// The zoom at which the whole picture fits inside the frame, centred.
Framing fitWholePicture(int w, int h, const Framing& f);

/// How a panel shows the picture: panel = origin + picture x scale.
struct View {
    double originX = 0, originY = 0, scale = 1;
    double toPanelX(double x) const { return originX + x * scale; }
    double toPanelY(double y) const { return originY + y * scale; }
    double toPictureX(double x) const { return (x - originX) / scale; }
    double toPictureY(double y) const { return (y - originY) / scale; }
};
/// Fit the picture and the frame `fr` together into a viewW x viewH panel,
/// centred, with `marginPx` free on every side.
View fitView(int w, int h, const FrameRect& fr, double viewW, double viewH, double marginPx);

/// An 8-bit RGBA picture.
struct Rgba {
    int w = 0;
    int h = 0;
    std::vector<uint8_t> px;
};
/// A copy no side longer than `maxSide`, area-filtered with alpha-weighted
/// colours. The picture itself when it already fits.
Rgba shrinkToFit(const uint8_t* rgba, int w, int h, int maxSide);

struct Params {
    Framing framing;
    Mode mode = Mode::Shape;
    bool dither = true;
    bool invert = false;
    float brightness = 0.0f;   ///< added, -1 ... 1
    float contrast = 1.0f;     ///< around mid-grey, 0 ... 3
    float gamma = 1.0f;        ///< 0.2 ... 5; > 1 opens the shadows
    int cols = kCols;          ///< 40, or 80 for an 80-column page
};

/// kRows rows of `cols` screen codes, row-major.
struct Art {
    int cols = kCols;
    std::vector<uint8_t> codes;
    uint8_t at(int col, int row) const
    {
        return codes[static_cast<std::size_t>(row) * static_cast<std::size_t>(cols) +
                     static_cast<std::size_t>(col)];
    }
};

/// The picture is framed, area-sampled into (cols x 7) x 192 dots, then each
/// cell becomes the best of `allowed` (screen codes into `glyphs`). An empty
/// picture gives a page of the darkest allowed code; an empty `allowed`
/// gives a blank page ($A0).
Art convert(const Grey& picture, const GlyphRows& glyphs,
            const std::vector<uint8_t>& allowed, const Params& params);

/// Lit dots of one code's glyph, 0 ... 56.
int litDots(const GlyphRows& glyphs, uint8_t code);

/// kRows lines of plain text: each code as the character it shows (an
/// inverse or flashing one as its letter, MouseText as its index's capital,
/// DEL — the checkerboard — as '#', never a raw $7F).
std::string toText(const Art& art, bool altChar, bool lowercase,
                   NationalSet national = NationalSet::None, bool mouseText = true);

/// The page bytes of `art`: 1 KB in 40 columns, [aux 1 KB][main 1 KB] in 80
/// (TextPageModel.h cellBufferOffset). Holes stay `hole`.
std::vector<uint8_t> toPage(const Art& art, uint8_t hole = 0);

} // namespace art
} // namespace textpaint

#endif // TEXTPAINT_TEXT_ART_H
