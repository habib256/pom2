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

// WindowFit — where POM2's window may open: ONE rule for every place that
// places it.
//
// Six paths put the main window somewhere: the first window main() creates,
// the geometry the last session saved (MainWindow::setGlfwWindow), the two
// ways out of kiosk (MainWindow_Kiosk.cpp: the geometry measured before
// entering it, or the saved one after a `--kiosk` launch, or a default when
// neither exists), a personal layout's window size
// (MainWindow::applyLayoutSnapshot) and the Mini-Apple II preset's resize
// (MainWindow::applyDockLayout; both fitted since 2026-12-22). Only the first
// was fitted to the screen (2026-12-18, the
// 1366x768 laptop): a 1568x850 window saved on a 1920x1080 screen reopened
// half off a 1366x768 one, and leaving kiosk on a machine that never ran
// windowed put the title bar 41 pixels above the screen, where Windows gives
// no way to drag it back.
//
// The rule is GLFW-free so a test can reach it (same shape and reason as
// MouseGrab.h and KeyChord.h): given the wanted rectangle, the monitors' work
// areas and the window frame's extents, it returns the rectangle to use.
//
//   * The work area is the one holding the rectangle's position (its top-left
//     corner), else the one the window overlaps most, title bar included,
//     else the primary — and then the window is centred there: it was saved
//     on a monitor that is gone.
//   * The size is clamped to the work area minus the frame, never below a
//     floor (kMinWindowWidth x kMinWindowHeight).
//   * The position is clamped so the whole frame, title bar included, lies
//     inside that work area. Where it cannot (a work area smaller than the
//     floor), the top-left wins: the title bar stays reachable.
//
// Coordinates are GLFW's: a virtual desktop whose origin is the primary
// monitor's corner, so a monitor left of or above it has negative ones. The
// rectangle is the CLIENT area, as glfwSetWindowPos / glfwGetWindowSize use
// it; the frame lies around it. HiDPI is not this helper's business: GLFW
// gives work areas, window positions and sizes and frame extents in the same
// screen coordinates, whatever the monitor's scale.
//
// `fitWindowToMonitors` is the GLFW side (MainWindow_Geometry.cpp): it reads
// the work areas and the frame, then applies this rule. Pinned by
// `window_fit` and tests/windows_launch_test.ps1.

#ifndef POM2_WINDOW_FIT_H
#define POM2_WINDOW_FIT_H

#include <algorithm>
#include <cstdint>
#include <vector>

struct GLFWwindow;

namespace pom2 {

/// A rectangle in virtual-desktop screen coordinates. For a window it is the
/// client area; for a monitor, its work area (screen minus taskbar, Dock,
/// menu bar).
struct WindowRect {
    int x = 0, y = 0, w = 0, h = 0;
    bool operator==(const WindowRect& o) const
    {
        return x == o.x && y == o.y && w == o.w && h == o.h;
    }
    bool operator!=(const WindowRect& o) const { return !(*this == o); }
};

/// What the window manager draws around the client area.
struct WindowFrame {
    int left = 0, top = 0, right = 0, bottom = 0;
};

/// A floor against a degenerate saved size (0x0, a few pixels): not what the
/// UI needs to be usable, only what still lets the user grab a corner.
inline constexpr int kMinWindowWidth  = 400;
inline constexpr int kMinWindowHeight = 300;

/// The frame assumed while the real one cannot be read: before the window is
/// decorated (an X11 window manager sets _NET_FRAME_EXTENTS only once the
/// window is mapped), while it is still full screen (no frame at all), and in
/// the browser (a canvas: fitWindowToMonitors uses no frame there).
/// [F] Assumed: about what Windows 10/11 reports at 100 % scale, the
/// invisible 8-pixel resize borders included (GLFW's AdjustWindowRectEx);
/// macOS has a title bar of about 28 points and no side borders. The real
/// extents replace it as soon as glfwGetWindowFrameSize gives them, which is
/// every call made on a windowed, decorated window.
inline constexpr WindowFrame kAssumedWindowFrame{8, 32, 8, 8};

namespace windowfit_detail {

inline bool holds(const WindowRect& area, int x, int y)
{
    return x >= area.x && x < area.x + area.w && y >= area.y && y < area.y + area.h;
}

inline std::int64_t overlap(const WindowRect& a, const WindowRect& b)
{
    const std::int64_t w = std::max<std::int64_t>(
        0, std::min<std::int64_t>(std::int64_t{a.x} + a.w, std::int64_t{b.x} + b.w) -
               std::max(a.x, b.x));
    const std::int64_t h = std::max<std::int64_t>(
        0, std::min<std::int64_t>(std::int64_t{a.y} + a.h, std::int64_t{b.y} + b.h) -
               std::max(a.y, b.y));
    return w * h;
}

/// `lo` wins when the range is empty: the window's top-left (title bar)
/// stays on screen when the window cannot fit whole.
inline int clampLowWins(int v, int lo, int hi)
{
    return std::max(lo, std::min(v, hi));
}

/// Size and place `want` in one work area: the size inside the area minus
/// the frame (never below the floor), centred there when asked, then the
/// whole frame moved inside, top-left first.
inline WindowRect placeIn(const WindowRect& area, const WindowRect& want,
                          const WindowFrame& frame, bool centre)
{
    const int availW = area.w - frame.left - frame.right;
    const int availH = area.h - frame.top - frame.bottom;
    WindowRect out = want;
    if (out.w <= 0) out.w = kMinWindowWidth;
    if (out.h <= 0) out.h = kMinWindowHeight;
    out.w = std::max(kMinWindowWidth,  std::min(out.w, availW));
    out.h = std::max(kMinWindowHeight, std::min(out.h, availH));
    if (centre) {
        out.x = area.x + frame.left + (availW - out.w) / 2;
        out.y = area.y + frame.top  + (availH - out.h) / 2;
    }
    out.x = clampLowWins(out.x, area.x + frame.left,
                         area.x + area.w - frame.right - out.w);
    out.y = clampLowWins(out.y, area.y + frame.top,
                         area.y + area.h - frame.bottom - out.h);
    return out;
}

}  // namespace windowfit_detail

/// The rectangle to give the window. `areas` are the monitors' work areas
/// (empty = nothing known: `want` comes back unchanged); `primary` indexes
/// the primary monitor's. A rectangle that already fits comes back unchanged.
inline WindowRect fitWindowRect(const WindowRect& want,
                                const std::vector<WindowRect>& areas,
                                const WindowFrame& frame, int primary = 0)
{
    namespace d = windowfit_detail;
    if (areas.empty()) return want;   // nothing known about the screens
    if (primary < 0 || primary >= static_cast<int>(areas.size())) primary = 0;

    // Which monitor: the one holding the position, else the most overlapped,
    // else the primary (and then recentre: the window's monitor is gone).
    int pick = -1;
    for (int i = 0; i < static_cast<int>(areas.size()) && pick < 0; ++i)
        if (d::holds(areas[static_cast<std::size_t>(i)], want.x, want.y)) pick = i;
    bool recentre = false;
    if (pick < 0) {
        const WindowRect outer{want.x - frame.left, want.y - frame.top,
                               std::max(0, want.w) + frame.left + frame.right,
                               std::max(0, want.h) + frame.top + frame.bottom};
        std::int64_t best = 0;
        for (int i = 0; i < static_cast<int>(areas.size()); ++i) {
            const std::int64_t o = d::overlap(outer, areas[static_cast<std::size_t>(i)]);
            if (o > best) { best = o; pick = i; }
        }
    }
    if (pick < 0) { pick = primary; recentre = true; }
    return d::placeIn(areas[static_cast<std::size_t>(pick)], want, frame, recentre);
}

/// A window of `w` x `h` (shrunk to fit) centred in the primary work area:
/// the default for a machine that never ran POM2 windowed.
inline WindowRect centredWindowRect(int w, int h, const std::vector<WindowRect>& areas,
                                    const WindowFrame& frame, int primary = 0)
{
    if (areas.empty()) return {64, 64, w, h};
    if (primary < 0 || primary >= static_cast<int>(areas.size())) primary = 0;
    return windowfit_detail::placeIn(areas[static_cast<std::size_t>(primary)],
                                     {0, 0, w, h}, frame, /*centre=*/true);
}

/// The GLFW side (MainWindow_Geometry.cpp): reads every monitor's work area
/// and the window's frame (kAssumedWindowFrame while `window` is null, full
/// screen or not yet decorated; none in the browser), then fitWindowRect.
WindowRect fitWindowToMonitors(GLFWwindow* window, const WindowRect& want);

/// The same, for the default size centred on the primary monitor.
WindowRect centredWindowOnMonitors(GLFWwindow* window, int w, int h);

}  // namespace pom2

#endif  // POM2_WINDOW_FIT_H
