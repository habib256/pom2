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

// PageMonitor.h — the Page Monitor's rules, as pure functions (no ImGui):
//
//   * the video pages a window can offer (kVideoPages — the Paint editor's
//     page row takes the eight it can paint, the Page Monitor all ten);
//   * what one pane of the Page Monitor shows (PaneChoice): a page picked
//     from that list, the page on screen, or the page NOT displayed — the
//     same mode on the other page, where a double-buffered program draws its
//     next frame — its defaults, and how it is kept in the settings;
//   * the CELL a point of the picture falls in, in each mode's own grid —
//     280 x 192 HGR, 40 x 48 GR, 560 x 192 DHGR, 80 x 48 DLGR, 40 / 80 x 24
//     TEXT — with its byte's address and bank (the hover tooltip).
//
// Modes as the monitor numbers them: 0 HGR, 1 GR, 2 DHGR, 3 DLGR, 4 TEXT.
//
// [B] The layouts are the Apple II's own: text / lo-res rows at
// ((row & 7) << 7) + (row >> 3) * 40 in the 1 KB page, hi-res lines at
// hgrRowAddress, 7 dots a byte, and in 80 columns / the double modes the AUX
// byte left of the main one (Apple IIe Technical Reference).
//
// Portable like the rest of hgrpaint/ (no host header), header-only;
// pinned by dhgr_paint_model (the cells) and page_monitor_policy
// (the page list, the panes, their defaults and their settings form).

#ifndef HGRPAINT_PAGE_MONITOR_H
#define HGRPAINT_PAGE_MONITOR_H

#include <cstdint>
#include <string>

#include "HgrPaintModel.h"   // hgrRowAddress, kHiresBase, VideoPage

namespace hgrpaint {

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

// ── The video pages a window offers ──────────────────────────────────────
// ONE list for the two windows that name pages, so a label or a tooltip
// cannot drift between them: the Paint editor paints the first eight, the
// Page Monitor shows all ten (TEXT is a page one reads, not one one paints).
struct VideoPageEntry {
    const char* label;
    int         mode;           ///< 0 HGR, 1 GR, 2 DHGR, 3 DLGR, 4 TEXT
    bool        page2;
    const char* tip;
};

inline constexpr int kVideoPageCount = 10;
inline constexpr VideoPageEntry kVideoPages[kVideoPageCount] = {
    { "HGR",   0, false, "HIRES page 1 ($2000)" },
    { "HGR2",  0, true,  "HIRES page 2 ($4000)" },
    { "GR",    1, false, "Lo-res GR page 1 ($0400)" },
    { "GR2",   1, true,  "Lo-res GR page 2 ($0800)" },
    { "DHGR",  2, false, "Double hi-res page 1 (aux+main $2000)" },
    { "DHGR2", 2, true,  "Double hi-res page 2 (aux+main $4000)" },
    { "DLGR",  3, false, "Double lo-res page 1 (aux+main $0400)" },
    { "DLGR2", 3, true,  "Double lo-res page 2 (aux+main $0800)" },
    { "TEXT",  4, false, "Text page 1 ($0400; 80 columns when 80COL is on)" },
    { "TEXT2", 4, true,  "Text page 2 ($0800)" },
};

/// Whether a window can offer this page: the double modes need an aux bank
/// (`dbl`), TEXT a text pipeline (`text`).
constexpr bool videoPageOffered(const VideoPageEntry& e, bool dbl, bool text)
{
    return !((e.mode == 2 || e.mode == 3) && !dbl) && !(e.mode == 4 && !text);
}

/// The list's label for a mode and page ("?" for none).
inline const char* videoPageLabel(int mode, bool page2)
{
    for (const VideoPageEntry& e : kVideoPages)
        if (e.mode == mode && e.page2 == page2) return e.label;
    return "?";
}

// ── One pane of the Page Monitor ─────────────────────────────────────────
// What a pane follows. The numbers are what the settings keep (encodePane):
// never renumber them.
enum class PaneFollow : int {
    Picked       = 0,   ///< the page picked from the list, whatever is on screen
    OnScreen     = 1,   ///< the page the machine displays now
    NotDisplayed = 2,   ///< the same mode, the other page: the one behind it
};

struct PaneChoice {
    PaneFollow follow = PaneFollow::OnScreen;
    /// The page shown: the pick, or the last one followed — so a pane that
    /// stops following stays on what it showed, and one that follows a host
    /// that cannot report its switches keeps a sensible page.
    int  mode  = 0;
    bool page2 = false;
};

/// The Page Monitor opens SPLIT, the displayed page beside the page not
/// displayed (owner, 2026-11-29) — the double-buffering pair a demo coder
/// watches. A user who turns the
/// split off keeps it off (the window's settings).
inline constexpr bool       kDefaultSplit = true;
inline constexpr PaneChoice kDefaultPaneA{PaneFollow::OnScreen,     0, false};
inline constexpr PaneChoice kDefaultPaneB{PaneFollow::NotDisplayed, 0, true};

/// What a pane shows this frame, given the page on screen `on`: its pick,
/// the page on screen, or the page not displayed (same mode, other page —
/// 80STORE is already folded into `on`, scannedVideoPage). The pane keeps
/// the result, so it still knows its page when the host stops reporting.
inline VideoPage followPane(PaneChoice& c, VideoPage on)
{
    if (c.follow == PaneFollow::OnScreen) {
        c.mode = on.mode;
        c.page2 = on.page2;
    } else if (c.follow == PaneFollow::NotDisplayed) {
        c.mode = on.mode;
        c.page2 = !on.page2;
    }
    return VideoPage{c.mode, c.page2};
}

/// A page picked from the list: the pane stops following and stays there.
inline void pickPage(PaneChoice& c, int mode, bool page2)
{
    c.follow = PaneFollow::Picked;
    c.mode = mode;
    c.page2 = page2;
}

/// A pane as one settings integer, readable in state.cfg: follow x 100 +
/// mode x 10 + page — 100 = the page on screen, 201 = the page not
/// displayed (last seen on page 2), 41 = TEXT page 2 picked.
constexpr int encodePane(const PaneChoice& c)
{
    return static_cast<int>(c.follow) * 100 + c.mode * 10 + (c.page2 ? 1 : 0);
}

/// Back from the settings. Anything this window cannot show — a number
/// out of range, a hand edit, or a double-mode / TEXT page on a host that
/// has none — gives `fallback`, never a pane stuck on a page it cannot draw.
inline PaneChoice decodePane(int v, const PaneChoice& fallback, bool dbl, bool text)
{
    if (v < 0 || v > 299) return fallback;
    const int follow = v / 100, mode = (v / 10) % 10, page = v % 10;
    if (mode > 4 || page > 1) return fallback;
    PaneChoice c;
    c.follow = static_cast<PaneFollow>(follow);
    c.mode = mode;
    c.page2 = page == 1;
    // A followed pane shows its kept page whenever the host cannot report
    // its switches, so its page has to be drawable too, not only a pick's.
    const VideoPageEntry e{nullptr, c.mode, c.page2, nullptr};
    return videoPageOffered(e, dbl, text) ? c : fallback;
}

/// The editors' notice when the page they were asked to show has left the
/// screen (shownPageLoss, HgrPaintModel.h), worded per cause; empty for
/// None. `on` is the page on screen now (scannedVideoPage), `onCol80` the
/// machine's 80COL. One wording for both editors.
inline std::string shownPageNotice(ShownPageLoss why, int wantMode, bool wantPage2,
                                   bool wantCol80, VideoPage on, bool onCol80)
{
    const std::string want = videoPageLabel(wantMode, wantPage2);
    switch (why) {
    case ShownPageLoss::None:    return {};
    case ShownPageLoss::Store80: return "The program switched 80STORE back on: page 2 is no longer on screen";
    case ShownPageLoss::Page:
        return std::string("The program switched to page ") + (on.page2 ? "2" : "1") + ": " + want +
               " is no longer on screen";
    case ShownPageLoss::Mode:
        return std::string("The program switched the screen to ") + videoPageLabel(on.mode, on.page2) +
               ": " + want + " is no longer on screen";
    case ShownPageLoss::Columns:
        return std::string("The program switched to ") + (onCol80 ? "80" : "40") + " columns: the " +
               (wantCol80 ? "80" : "40") + "-column page is no longer on screen";
    }
    return {};
}

/// Zoom choices: 0 = fit the window, else a whole factor of 280 x 192.
inline constexpr int kZoomMax = 4;
constexpr int clampZoom(int z) { return z < 0 ? 0 : (z > kZoomMax ? kZoomMax : z); }

} // namespace hgrpaint

#endif // HGRPAINT_PAGE_MONITOR_H
