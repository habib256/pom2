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

// PageMonitor.h — the page monitor's split view, as pure rules (no ImGui):
//
//   * the CELL a point of the picture falls in, in each mode's own grid —
//     280 x 192 HGR, 40 x 48 GR, 560 x 192 DHGR, 80 x 48 DLGR, 40 / 80 x 24
//     TEXT — with its byte's address and bank, so a point hovered in one view
//     is marked at the same beam position in the other;
//   * what the beam DISPLAYED on each scanline (DisplayedLine, filled by the
//     host from its video log), and the rail each view draws from it: lit
//     where that view's mode and page are what the line showed, a second tint
//     where the line changed mode or page inside it.
//
// Modes as the monitor numbers them: 0 HGR, 1 GR, 2 DHGR, 3 DLGR, 4 TEXT.
//
// [B] The layouts are the Apple II's own: text / lo-res rows at
// ((row & 7) << 7) + (row >> 3) * 40 in the 1 KB page, hi-res lines at
// hgrRowAddress, 7 dots a byte, and in 80 columns / the double modes the AUX
// byte left of the main one (Apple IIe Technical Reference).
//
// Portable like the rest of hgrpaint/ (no host header), header-only;
// pinned by dhgr_paint_model.

#ifndef HGRPAINT_PAGE_MONITOR_H
#define HGRPAINT_PAGE_MONITOR_H

#include <cstdint>

#include "HgrPaintModel.h"   // hgrRowAddress, kHiresBase, VideoPage

namespace hgrpaint {

/// What the beam displayed on one scanline (0-191) of the last complete
/// frame, as the monitor counts modes and pages.
struct DisplayedLine {
    uint8_t  mode  = 0xFF;      ///< at the line's first byte; 0xFF = not known
    bool     page2 = false;     ///< the page the scanner read (80STORE pins page 1)
    bool     col80 = false;     ///< TEXT in 80 columns
    bool     mixedText = false; ///< MIXED's text band under a graphics mode
    bool     split = false;     ///< the mode or the page changed inside the line
    uint16_t seen  = 0;         ///< displayedBit() of every mode/page the line showed
};

/// The bit of `seen` for one mode and page.
constexpr uint16_t displayedBit(int mode, bool page2)
{
    return (mode < 0 || mode > 4) ? 0
                                  : static_cast<uint16_t>(1u << (mode * 2 + (page2 ? 1 : 0)));
}

/// Fold one stretch of a line into its description: the first one sets the
/// line's mode and page, each one adds its bit, and a second, different bit
/// makes the line split.
inline void noteDisplayed(DisplayedLine& l, VideoPage p, bool col80, bool mixedText)
{
    if (l.seen == 0) {
        l.mode = static_cast<uint8_t>(p.mode);
        l.page2 = p.page2;
        l.col80 = col80;
        l.mixedText = mixedText;
    }
    l.seen = static_cast<uint16_t>(l.seen | displayedBit(p.mode, p.page2));
    l.split = (l.seen & (l.seen - 1)) != 0;    // more than one bit
}

/// A view's rail on one line.
enum class Rail : uint8_t {
    Off,     ///< the beam showed something else there
    Lit,     ///< the whole line came from this view's mode and page
    Split,   ///< part of the line did: it changed mode or page inside it
};

inline Rail railAt(const DisplayedLine& l, int mode, bool page2)
{
    if (!(l.seen & displayedBit(mode, page2))) return Rail::Off;
    return l.split ? Rail::Split : Rail::Lit;
}

/// The cell under a point of a view, in that view's own units.
struct MonitorCell {
    int x = 0, y = 0;           ///< in the view's grid
    int cols = 280, rows = 192; ///< the grid (280/560 x 192, 40/80 x 48, 40/80 x 24)
    int byteColumn = 0;         ///< 0-39 in the page row
    uint16_t address = 0;       ///< the byte's address
    bool aux = false;           ///< the AUX half (80 columns, double modes)
    bool doubled = false;       ///< a double mode or 80-column text: aux / main pairs
    // The cell on the 280 x 192 picture: [fx0, fx1) of its width, lines [y0, y1).
    float fx0 = 0.0f, fx1 = 0.0f;
    int   y0 = 0, y1 = 1;
};

/// The cell at horizontal fraction `fx` (0 <= fx < 1) of scanline `line`
/// (0-191), for a view of `mode` on page 2 or 1. `col80` widens TEXT to 80
/// columns (the double modes are always 80 / 560 wide).
inline MonitorCell monitorCellAt(int mode, bool col80, bool page2, double fx, int line)
{
    if (fx < 0.0) fx = 0.0;
    if (fx > 0.999999) fx = 0.999999;
    line = line < 0 ? 0 : (line > kHiresHeight - 1 ? kHiresHeight - 1 : line);

    MonitorCell c;
    const bool hires = (mode == 0 || mode == 2);
    c.doubled = (mode == 2 || mode == 3 || (mode == 4 && col80));
    const int lineSpan = hires ? 1 : (mode == 4 ? 8 : 4);
    c.rows = kHiresHeight / lineSpan;
    c.cols = hires ? (c.doubled ? 2 * kHiresWidth : kHiresWidth) : (c.doubled ? 80 : 40);
    c.x = static_cast<int>(fx * c.cols);
    c.y = line / lineSpan;
    c.fx0 = static_cast<float>(c.x) / static_cast<float>(c.cols);
    c.fx1 = static_cast<float>(c.x + 1) / static_cast<float>(c.cols);
    c.y0 = c.y * lineSpan;
    c.y1 = c.y0 + lineSpan;

    if (hires) {
        const int byteIndex = c.x / 7;           // 0-39, or 0-79 in DHGR
        c.byteColumn = c.doubled ? byteIndex / 2 : byteIndex;
        c.aux = c.doubled && (byteIndex % 2 == 0);
        c.address = static_cast<uint16_t>((page2 ? 0x4000 : 0x2000) +
                                          (hgrRowAddress(c.y) - kHiresBase) + c.byteColumn);
        return c;
    }
    // Text and lo-res: one byte a cell (two blocks a byte, one above the
    // other, in GR / DLGR), the row in the 24-row text layout.
    c.byteColumn = c.doubled ? c.x / 2 : c.x;
    c.aux = c.doubled && (c.x % 2 == 0);
    const int row = (mode == 4) ? c.y : c.y / 2;
    c.address = static_cast<uint16_t>((page2 ? 0x0800 : 0x0400) +
                                      ((row & 7) << 7) + (row >> 3) * 40 + c.byteColumn);
    return c;
}

} // namespace hgrpaint

#endif // HGRPAINT_PAGE_MONITOR_H
