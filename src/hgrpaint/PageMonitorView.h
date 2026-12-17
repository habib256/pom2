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

// PageMonitorView — the Page Monitor window's body: a READ-ONLY, live view
// of the machine's video pages, two side by side by default.
//
// Why a window of its own: until 2026-11-29 it was the Paint editor's
// "Monitor" and "Split" boxes, and one window was two tools — an editor that
// writes video RAM and soft switches, and a monitor that must write neither
// (a monitor that drove the display would break the very double buffering it
// is there to watch). The owner split them: this class writes NOTHING, no
// byte and no soft switch, and nothing in it reaches the Paint editor.
//
// Each pane shows a page picked from the list (HGR / GR / DHGR / DLGR /
// TEXT, page 1 or 2), the page on screen, or the page NOT displayed — the
// same mode on the other page, where a double-buffered program draws its
// next frame. Split shows two panes at the same scale so their rows line up,
// for a program that changes mode or page during the frame. The rules (the
// page list, the panes, their defaults and settings form, the cell under the
// mouse) are PageMonitor.h, pinned by page_monitor_policy / dhgr_paint_model.
//
// Idea from French Touch's AppleWin fork (fenarinarsa, "page monitor",
// v1.29.15v100FT): a second view of the page a demo is drawing into while
// the other one is displayed.
//
// Portable (shared with POM1): ImGui and the IHgrPaintHost seam only — the
// host's render pipelines, its liveVideo() switches and its textures.

#ifndef HGRPAINT_PAGE_MONITOR_VIEW_H
#define HGRPAINT_PAGE_MONITOR_VIEW_H

#include <cstdint>
#include <string>
#include <vector>

#include "IHgrPaintHost.h"
#include "PageMonitor.h"

namespace hgrpaint {

class PageMonitorView
{
public:
    explicit PageMonitorView(IHgrPaintHost* host);
    ~PageMonitorView();
    PageMonitorView(const PageMonitorView&) = delete;
    PageMonitorView& operator=(const PageMonitorView&) = delete;

    /// Draw the window body (the caller wraps it in Begin/End). `memory` is
    /// a 64 KB snapshot of main RAM taken under the host's lock, `aux` the
    /// matching aux bank (nullptr without one: no double-mode page offered).
    void render(const std::vector<uint8_t>& memory,
                const std::vector<uint8_t>* aux = nullptr);

    /// What the host keeps between sessions. Defaults: split, the page on
    /// screen beside the page not displayed (PageMonitor.h).
    struct Session {
        bool split = kDefaultSplit;
        PaneChoice a = kDefaultPaneA;
        PaneChoice b = kDefaultPaneB;
        int  zoom = 0;          ///< 0 = fit, else a whole factor (clampZoom)
        bool vertical = false;
        bool colour = true;     ///< false = monochrome render
    };
    Session session() const;
    /// The panes are checked against what this host can draw (decodePane's
    /// rule), so a session from a machine with an aux bank cannot leave a
    /// pane on DHGR here.
    void restoreSession(const Session& s);

    /// The Split box, for a saved layout that restores it
    /// (MainWindow_Layouts.cpp: Previous layout, personal layouts). Leaves each pane's choice as the user left it.
    void setSplit(bool on) { split_ = on; }
    void setVertical(bool on) { vertical_ = on; }
    bool vertical() const { return vertical_; }
    bool splitOn() const { return split_; }

    /// Destroy the textures via the host, BEFORE the GL context goes (the
    /// destructor runs too late). Idempotent.
    void releaseGL();

private:
    // The layout probe sets the panes directly (tests/paint_ui_probe.cpp).
    friend struct PageMonitorViewTestAccess;

    struct Pane {
        PaneChoice choice;
        void* tex = nullptr;
        std::vector<uint32_t> rgba;
        bool haveAux = false;
        ImVec2 at{0.0f, 0.0f};      // the picture on screen, last frame
        ImVec2 size{0.0f, 0.0f};
    };

    IHgrPaintHost* host_;
    Pane panes_[2];
    bool split_ = kDefaultSplit;
    bool vertical_ = false;
    int  zoom_ = 0;
    bool colour_ = true;

    // The machine's video switches this frame (readLiveVideo).
    VideoPage on_;
    bool onKnown_ = false;
    bool col80_ = false;            // TEXT in 80 columns (the machine's 80COL)
    bool altChar_ = false;
    std::string screen_;            // what the machine shows, for the status line
    std::vector<uint8_t> buf_;      // [main 8 KB][aux 8 KB] staging for a render

    void readLiveVideo();
    void renderToolbar();
    // Render the page a pane shows into its texture; sets pane.haveAux.
    void renderPage(Pane& p, const std::vector<uint8_t>& memory,
                    const std::vector<uint8_t>* aux);
    // The byte under the mouse over a pane's picture, in a tooltip.
    void drawCursor(int hovered, const std::vector<uint8_t>& memory,
                      const std::vector<uint8_t>* aux) const;
};

} // namespace hgrpaint

#endif // HGRPAINT_PAGE_MONITOR_VIEW_H
