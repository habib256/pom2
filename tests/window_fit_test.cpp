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

// Where POM2's window may open — pins src/WindowFit.h, the one rule main()'s
// first window, the saved geometry (MainWindow::setGlfwWindow) and both ways
// out of kiosk follow. Header-only and GLFW-free: it links nothing but itself.
//
// HiDPI is not the rule's business: GLFW gives work areas, window rectangles
// and frame extents in the same screen coordinates, so no case here scales.
// The real window on a real 1366x768 screen is tests/windows_launch_test.ps1.

#include "WindowFit.h"

#include <cstdio>
#include <string>
#include <vector>

using pom2::WindowFrame;
using pom2::WindowRect;

namespace {

int failures = 0;

void check(bool ok, const std::string& what)
{
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++failures;
}

std::string str(const WindowRect& r)
{
    return std::to_string(r.w) + "x" + std::to_string(r.h) + "@(" +
           std::to_string(r.x) + "," + std::to_string(r.y) + ")";
}

// Windows 10/11 at 100 %: the frame GLFW reads there, invisible resize
// borders included (AdjustWindowRectEx).
const WindowFrame kWin{8, 31, 8, 8};

// The frame, title bar included, lies inside the work area.
bool frameInside(const WindowRect& r, const WindowRect& a, const WindowFrame& f)
{
    return r.x - f.left >= a.x && r.y - f.top >= a.y &&
           r.x + r.w + f.right <= a.x + a.w && r.y + r.h + f.bottom <= a.y + a.h;
}

// A 1366x768 laptop with a 40-pixel taskbar at the bottom.
const WindowRect kLaptop{0, 0, 1366, 728};

void testLaptopDefault()
{
    // main()'s first window: 1568x850 wherever Windows cascades it.
    const WindowRect got = pom2::fitWindowRect({26, 26, 1568, 850}, {kLaptop}, kWin);
    check(frameInside(got, kLaptop, kWin),
          "1366x768 + taskbar: the default window fits, title bar included: " + str(got));
    check(got.w == 1366 - 16 && got.h == 728 - 39,
          "1366x768 + taskbar: it takes the whole work area minus the frame");
}

void testSavedOnBiggerScreen()
{
    // The defect: 1568x850 at (100,100) saved on 1920x1080, reopened on a
    // 1366x768 screen. Clamped to the VIDEO MODE, it overflowed both ways.
    const WindowRect got = pom2::fitWindowRect({100, 100, 1568, 850}, {kLaptop}, kWin);
    check(frameInside(got, kLaptop, kWin),
          "saved 1568x850@(100,100) reopens inside a 1366x768 work area: " + str(got));
    check(got.x == 8 && got.y == 31, "and its title bar starts at the top-left");
}

void testUnchangedWhenItFits()
{
    const WindowRect full{0, 0, 1920, 1040};
    const WindowRect want{200, 150, 1280, 800};
    check(pom2::fitWindowRect(want, {full}, kWin) == want,
          "a window that already fits is returned unchanged");
    // On the edge, frame exactly at the work area's edge.
    const WindowRect edge{8, 31, 1920 - 16, 1040 - 39};
    check(pom2::fitWindowRect(edge, {full}, kWin) == edge,
          "a window filling the work area exactly is returned unchanged");
}

void testNegativeOriginMonitor()
{
    // A second monitor LEFT of and above the primary: negative coordinates.
    const WindowRect primary{0, 0, 1920, 1040};
    const WindowRect left{-1680, -200, 1680, 1010};
    const std::vector<WindowRect> areas{primary, left};
    const WindowRect onLeft{-1500, -100, 1200, 700};
    check(pom2::fitWindowRect(onLeft, areas, kWin) == onLeft,
          "a window on a negative-origin monitor stays there");
    // Too big for it: shrunk and kept on THAT monitor, not dragged home.
    const WindowRect big = pom2::fitWindowRect({-1600, -150, 1900, 1100}, areas, kWin);
    check(frameInside(big, left, kWin),
          "an oversized window on the negative-origin monitor fits there: " + str(big));
    // Title bar above that monitor's top: pulled down onto it.
    const WindowRect high = pom2::fitWindowRect({-1000, -215, 800, 600}, areas, kWin);
    check(frameInside(high, left, kWin) && high.x == -1000,
          "a title bar above a negative-origin monitor comes back onto it: " + str(high));
    // The primary is not always index 0.
    const WindowRect gone = pom2::fitWindowRect({5000, 5000, 800, 600}, {left, primary},
                                                kWin, /*primary=*/1);
    check(frameInside(gone, primary, kWin),
          "a lost window recentres on the primary, whatever its index: " + str(gone));
}

void testDisconnectedMonitor()
{
    // Saved on a second screen at x=2560 that is no longer plugged.
    const WindowRect primary{0, 0, 1920, 1040};
    const WindowRect got = pom2::fitWindowRect({2700, 120, 1400, 800}, {primary}, kWin);
    check(frameInside(got, primary, kWin), "a window from a gone monitor comes back: " + str(got));
    check(got.w == 1400 && got.h == 800, "with its size, which fits the primary");
    check(got.x == 8 + (1904 - 1400) / 2 && got.y == 31 + (1001 - 800) / 2,
          "centred on the primary's work area");
}

void testLargestOverlap()
{
    // Top-left in no work area (above the screen) but mostly on the second
    // monitor: it goes there, not to the primary.
    const WindowRect primary{0, 0, 1920, 1040};
    const WindowRect right{1920, 0, 2560, 1400};
    const WindowRect got = pom2::fitWindowRect({2000, -60, 1000, 700}, {primary, right}, kWin);
    check(frameInside(got, right, kWin) && got.x == 2000,
          "a window above the screens goes onto the monitor it overlaps most: " + str(got));
}

void testKioskExitDefault()
{
    // Leaving kiosk on a machine that never ran windowed: 1280x850 centred.
    // The old form centred on the video mode from (0,0) with no frame:
    // y = (768 - 850) / 2 = -41, the title bar above the screen.
    const WindowRect got = pom2::centredWindowRect(1280, 850, {kLaptop}, kWin);
    check(frameInside(got, kLaptop, kWin),
          "kiosk exit default on 1366x768: inside, title bar included: " + str(got));
    // On a big screen it is just centred.
    const WindowRect big{0, 25, 2560, 1390};   // macOS: a menu bar above
    const WindowFrame mac{0, 28, 0, 0};
    const WindowRect c = pom2::centredWindowRect(1280, 850, {big}, mac);
    check(c.w == 1280 && c.h == 850 && c.x == (2560 - 1280) / 2 &&
              c.y == 25 + 28 + (1390 - 28 - 850) / 2,
          "kiosk exit default on a big screen: centred, unshrunk: " + str(c));
    // A primary right of a negative-origin monitor: centred on the PRIMARY.
    const WindowRect left{-1920, 0, 1920, 1040};
    const WindowRect onPrimary = pom2::centredWindowRect(1568, 850, {kLaptop, left}, kWin);
    check(frameInside(onPrimary, kLaptop, kWin),
          "an oversized default stays on the primary, not the monitor left of it: " +
              str(onPrimary));
}

void testDegenerate()
{
    check(pom2::fitWindowRect({10, 10, 800, 600}, {}, kWin) == WindowRect{10, 10, 800, 600},
          "no monitor known: the rectangle is left alone");
    const WindowRect zero = pom2::fitWindowRect({100, 100, 0, 0}, {kLaptop}, kWin);
    check(zero.w == pom2::kMinWindowWidth && zero.h == pom2::kMinWindowHeight,
          "a 0x0 saved size gets the floor: " + str(zero));
    // A work area smaller than the floor: the title bar wins.
    const WindowRect tiny{0, 0, 320, 240};
    const WindowRect t = pom2::fitWindowRect({50, 50, 800, 600}, {tiny}, kWin);
    check(t.x == 8 && t.y == 31 && t.w == pom2::kMinWindowWidth,
          "a screen below the floor: top-left first, the title bar reachable: " + str(t));
    // An out-of-range primary index does not crash.
    const WindowRect p = pom2::fitWindowRect({9000, 9000, 800, 600}, {kLaptop}, kWin, 7);
    check(frameInside(p, kLaptop, kWin), "an out-of-range primary index falls back to 0");
}

}  // namespace

int main()
{
    testLaptopDefault();
    testSavedOnBiggerScreen();
    testUnchangedWhenItFits();
    testNegativeOriginMonitor();
    testDisconnectedMonitor();
    testLargestOverlap();
    testKioskExitDefault();
    testDegenerate();
    if (failures) {
        std::printf("window_fit: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("window_fit: all passed\n");
    return 0;
}
