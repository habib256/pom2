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

// HgrSpriteLayout.h — the sprite editor's body layout as plain arithmetic:
//
//   * WIDE or NARROW. Wide is the Stamp pane BESIDE the canvases; narrow
//     puts it UNDER them, at the full width. Wide only when the column left
//     beside the Stamp pane still holds both canvases side by side at a
//     useful cell size (kUsefulCellEm of the font) and both titles.
//   * The two canvases SIDE BY SIDE or ONE ABOVE THE OTHER — whichever gives
//     the larger cell in the room the canvases have; side by side on a tie,
//     and never side by side when the two titles do not fit next to each
//     other (they would overlap).
//   * The cell size FIT gives them: the largest that fits that room, but
//     never below minCell() while the WIDTH allows more — kMinCellEm of the
//     font, or less when the canvas is kMinCanvasEm long at less — the
//     canvas pane then grows taller than the room and the column scrolls,
//     instead of shrinking the canvases to a stamp.
//
// Why (2026-11-29): docked as a tab of the right-hand column, the editor is
// ~465 px wide, and the old body kept the canvases and the Stamp pane on one
// row whatever the width — the canvases were ~85 px wide over an empty
// two thirds of the window, a title was cut and the Stamp pane's labels were
// past its edge.
//
// Everything is a pure function of the sizes passed in: no ImGui, no state
// from a previous frame, so the arrangement cannot flicker. Wide/narrow and
// the arrangement are decided from WIDTHS; only the cell uses the heights.
// The editor measures (fonts, captions, the rows under the canvases);
// hgr_sprite_undo pins the decisions at the widths paint_ui_probe draws.

#ifndef HGRSPRITE_LAYOUT_H
#define HGRSPRITE_LAYOUT_H

#include <algorithm>

namespace hgrsprite {
namespace layout {

// A cell this many font sizes wide is "useful" (16 px at the 14 px font).
constexpr float kUsefulCellEm = 16.0f / 14.0f;
// Fit never goes below this while the width allows more (8 px at 14 px) ...
constexpr float kMinCellEm = 8.0f / 14.0f;
// ... unless the canvas's longer side is already this many font sizes at a
// smaller cell (168 px at 14 px): a 1 x 96 sprite is not a stamp at 2 px.
constexpr float kMinCanvasEm = 12.0f;
// Slack kept free in each direction (the canvas outline, rounding).
constexpr float kSlack = 2.0f;

// What the editor measures once per frame (all in screen pixels).
struct BodyMetrics {
    float font = 14.0f;          // ImGui::GetFontSize()
    float spacingX = 8.0f;       // style ItemSpacing
    float spacingY = 6.0f;
    float scrollbar = 12.0f;     // style ScrollbarSize, kept free for the column's bar
    float toolBarW = 0.0f;       // the left tool column
    float stampPaneW = 0.0f;     // the Stamp pane when it stands beside the canvases
    float shapeTitleW = 0.0f;    // "Black & white (shape)"
    float colourTitleW = 0.0f;   // "Colour (NTSC)" (or its ×2 / DHGR form)
    float titleH = 0.0f;         // a title line plus the spacing under it
    float canvasGap = 16.0f;     // between the two canvases side by side
};

// Width right of the tool column, in a body `bodyW` wide.
inline float mainWidth(const BodyMetrics& m, float bodyW)
{
    return std::max(0.0f, bodyW - m.toolBarW - m.spacingX);
}

// Width the canvases may be fitted to, in a column `colW` wide: the
// column's own vertical scroll bar is always kept free, so whether it shows
// never changes the cell (that would be a loop: bar -> smaller cell ->
// shorter content -> no bar -> larger cell ...).
inline float fitWidth(const BodyMetrics& m, float colW)
{
    return std::max(0.0f, colW - m.scrollbar);
}

// Width of the canvas column in each arrangement.
inline float canvasColumnWidth(const BodyMetrics& m, float bodyW, bool wide)
{
    const float main = mainWidth(m, bodyW);
    return wide ? std::max(0.0f, main - m.stampPaneW - m.spacingX) : main;
}

inline bool titlesSideBySide(const BodyMetrics& m, float w)
{
    return m.shapeTitleW + m.canvasGap + m.colourTitleW + kSlack <= w;
}

// The two canvases' footprint at `cell`, titles included.
inline float sideBySideWidth(const BodyMetrics& m, int cell, int spriteW)
{
    const float c = static_cast<float>(cell) * spriteW;
    return std::max(c, m.shapeTitleW) + m.canvasGap + std::max(c, m.colourTitleW);
}
inline float sideBySideHeight(const BodyMetrics& m, int cell, int spriteH)
{
    return m.titleH + static_cast<float>(cell) * spriteH;
}
inline float stackedWidth(const BodyMetrics& m, int cell, int spriteW)
{
    return std::max({ static_cast<float>(cell) * spriteW, m.shapeTitleW, m.colourTitleW });
}
inline float stackedHeight(const BodyMetrics& m, int cell, int spriteH)
{
    return 2.0f * (m.titleH + static_cast<float>(cell) * spriteH) + m.spacingY;
}

// Wide: the column beside the Stamp pane holds both canvases side by side at
// a useful cell, and both titles. Depends on widths only.
inline bool isWide(const BodyMetrics& m, float bodyW, int spriteW)
{
    const float w = fitWidth(m, canvasColumnWidth(m, bodyW, true));
    const int useful = static_cast<int>(m.font * kUsefulCellEm + 0.5f);
    return titlesSideBySide(m, w) && sideBySideWidth(m, useful, spriteW) + kSlack <= w;
}

// The canvas titles are too long for the column (narrow, and either title
// wider than the canvases may be): the editor uses their short forms
// ("Shape", "Colour"), the long one in a tooltip, and plans again with them.
// Wide never needs it: it requires both titles side by side.
inline bool needShortTitles(const BodyMetrics& m, float bodyW, int spriteW)
{
    if (isWide(m, bodyW, spriteW)) return false;
    return std::max(m.shapeTitleW, m.colourTitleW) + kSlack
           > fitWidth(m, canvasColumnWidth(m, bodyW, false));
}

// The smallest cell Fit gives while the width allows more (see the top).
inline int minCell(const BodyMetrics& m, int spriteW, int spriteH, int zoomMin, int zoomMax)
{
    const int byFont = static_cast<int>(m.font * kMinCellEm + 0.5f);
    const int longSide = std::max(1, std::max(spriteW, spriteH));
    const int byCanvas = static_cast<int>((m.font * kMinCanvasEm + longSide - 1) / longSide);
    return std::clamp(std::min(byFont, byCanvas), zoomMin, zoomMax);
}

struct CanvasFit {
    int   cell = 0;          // canvas pixels per sprite pixel
    bool  stacked = false;   // one above the other (else side by side)
    float paneH = 0.0f;      // the canvas pane filling its room (Fit: grown to needH)
    float needH = 0.0f;      // what the two canvases and titles take, slack included
};

// Fit the two canvases into `w` x `h` (`w` already fitWidth()). `zoomMin` /
// `zoomMax` bound the cell; `fixedCell` > 0 is a cell chosen by hand (Zoom
// slider, pinch): it keeps the arrangement Fit would pick and the pane
// height of the room, and may overflow it (the pane scrolls — that is zoom).
inline CanvasFit fitCanvases(const BodyMetrics& m, float w, float h,
                             int spriteW, int spriteH, int zoomMin, int zoomMax,
                             int fixedCell = 0)
{
    const int floorCell = minCell(m, spriteW, spriteH, zoomMin, zoomMax);
    // Largest cell whose footprint passes `fits`, or 0.
    auto largest = [&](auto&& fits) {
        for (int c = zoomMax; c >= zoomMin; --c)
            if (fits(c)) return c;
        return 0;
    };
    const bool sideOk = titlesSideBySide(m, w);
    const int sideW = sideOk ? largest([&](int c) {
        return sideBySideWidth(m, c, spriteW) + kSlack <= w; }) : 0;
    const int stackW = largest([&](int c) {
        return stackedWidth(m, c, spriteW) + kSlack <= w; });
    const int sideH = largest([&](int c) {
        return sideBySideHeight(m, c, spriteH) + kSlack <= h; });
    const int stackH = largest([&](int c) {
        return stackedHeight(m, c, spriteH) + kSlack <= h; });
    // The cell each arrangement gets: bounded by the width, by the height
    // too unless that would drop it below the minimum.
    auto cellOf = [&](int byW, int byH) {
        if (byW <= 0) return 0;
        return std::min(byW, std::max(byH, std::min(floorCell, byW)));
    };
    const int side = sideOk ? cellOf(sideW, sideH) : 0;
    const int stack = cellOf(stackW, stackH);

    CanvasFit f;
    if (side == 0 && stack == 0) {
        // Not even the smallest cell fits the width (a sprite of hundreds
        // of pixels in a narrow column): the smallest cell, one above the
        // other (the narrower footprint), and the pane scrolls.
        f.stacked = true;
        f.cell = zoomMin;
    } else {
        f.stacked = stack > side;
        f.cell = f.stacked ? stack : side;
    }
    if (fixedCell > 0) f.cell = std::clamp(fixedCell, zoomMin, zoomMax);
    f.needH = (f.stacked ? stackedHeight(m, f.cell, spriteH)
                         : sideBySideHeight(m, f.cell, spriteH)) + kSlack;
    f.paneH = fixedCell > 0 ? h : std::max(h, f.needH);
    return f;
}

// The whole body: wide or narrow from the widths, then the canvases fitted
// in the column that leaves. `colH` is the height of the canvas column;
// `belowWide` / `belowNarrow` what sits under the canvases in each mode
// (wide: the files row; narrow: the Stamp pane and the files row).
struct BodyPlan {
    bool      wide = false;
    float     columnW = 0.0f;   // the canvas column (narrow: the whole main width)
    CanvasFit fit;
};

inline BodyPlan planBody(const BodyMetrics& m, float bodyW, float colH,
                         float belowWide, float belowNarrow,
                         int spriteW, int spriteH, int zoomMin, int zoomMax,
                         int fixedCell = 0)
{
    BodyPlan p;
    p.wide = isWide(m, bodyW, spriteW);
    p.columnW = canvasColumnWidth(m, bodyW, p.wide);
    const float room = std::max(0.0f, colH - (p.wide ? belowWide : belowNarrow));
    p.fit = fitCanvases(m, fitWidth(m, p.columnW), room, spriteW, spriteH,
                        zoomMin, zoomMax, fixedCell);
    return p;
}

} // namespace layout
} // namespace hgrsprite

#endif // HGRSPRITE_LAYOUT_H
