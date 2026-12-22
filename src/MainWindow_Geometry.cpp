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

#include "MainWindow.h"
#include "Settings.h"
#include "SystemProfile.h"
#include "Version.h"
#include "WindowFit.h"

#include <GLFW/glfw3.h>

#include <vector>

namespace {

/// Every monitor's work area, and which one is the primary's.
std::vector<pom2::WindowRect> monitorWorkAreas(int& primary)
{
    std::vector<pom2::WindowRect> areas;
    primary = 0;
    int count = 0;
    GLFWmonitor** monitors = glfwGetMonitors(&count);
    GLFWmonitor* primaryMonitor = glfwGetPrimaryMonitor();
    for (int i = 0; monitors && i < count; ++i) {
        pom2::WindowRect a;
        glfwGetMonitorWorkarea(monitors[i], &a.x, &a.y, &a.w, &a.h);
        if (a.w <= 0 || a.h <= 0) continue;
        if (monitors[i] == primaryMonitor) primary = static_cast<int>(areas.size());
        areas.push_back(a);
    }
    return areas;
}

/// The frame around `window`'s client area. Read only from a windowed,
/// decorated window: full screen has none, and an X11 window manager reports
/// it only once the window is mapped — kAssumedWindowFrame stands in until
/// then. The browser's canvas has no frame, and glfwGetWindowFrameSize is an
/// abort() stub in Emscripten's GLFW (key_chord_policy scans for it).
pom2::WindowFrame windowFrame(GLFWwindow* window)
{
#ifdef __EMSCRIPTEN__
    (void)window;
    return {};
#else
    if (!window || glfwGetWindowMonitor(window)) return pom2::kAssumedWindowFrame;
    pom2::WindowFrame f;
    glfwGetWindowFrameSize(window, &f.left, &f.top, &f.right, &f.bottom);
    if (f.left <= 0 && f.top <= 0 && f.right <= 0 && f.bottom <= 0)
        return pom2::kAssumedWindowFrame;
    return f;
#endif
}

}  // namespace

pom2::WindowRect pom2::fitWindowToMonitors(GLFWwindow* window, const WindowRect& want)
{
    int primary = 0;
    const auto areas = monitorWorkAreas(primary);
    return fitWindowRect(want, areas, windowFrame(window), primary);
}

pom2::WindowRect pom2::centredWindowOnMonitors(GLFWwindow* window, int w, int h)
{
    int primary = 0;
    const auto areas = monitorWorkAreas(primary);
    return centredWindowRect(w, h, areas, windowFrame(window), primary);
}

void MainWindow::setGlfwWindow(GLFWwindow* w)
{
    window = w;
    // Catch up the title once the handle is available — the constructor
    // may have resolved a non-default profile before main.cpp could hand
    // us the window, so the initial title from glfwCreateWindow wouldn't
    // reflect the active machine otherwise.
    if (window) {
        const auto& cfg = pom2::profileConfig(activeProfile);
        std::string title = "POM2 " POM2_VERSION_STRING " — ";
        title.append(cfg.displayName);
        glfwSetWindowTitle(window, title.c_str());

        // Reopen at the geometry the last windowed session ended with.
        // Skipped in kiosk (main() already created the window full-screen)
        // and when nothing was ever persisted, in which case main()'s
        // default size stands. The saved rectangle goes through the same
        // rule as main()'s first window (WindowFit.h): onto the monitor that
        // holds it — a monitor left of the primary has NEGATIVE coordinates,
        // and must keep its window — inside that monitor's work area, title
        // bar included, and recentred on the primary when its monitor is
        // gone. It used to be clamped to the primary's VIDEO MODE and kept
        // wherever its corner was on a screen, so a 1568x850 window saved
        // on a 1920x1080 screen reopened half off a 1366x768 one.
        if (!kioskMode() && loadWindowGeometryFromSettings()) {
            const pom2::WindowRect fit = pom2::fitWindowToMonitors(
                window, {savedWinX_, savedWinY_, savedWinW_, savedWinH_});
            savedWinX_ = fit.x; savedWinY_ = fit.y;
            savedWinW_ = fit.w; savedWinH_ = fit.h;
            glfwSetWindowSize(window, savedWinW_, savedWinH_);
            glfwSetWindowPos (window, savedWinX_, savedWinY_);
            if (savedWinMaximized_) glfwMaximizeWindow(window);
        }
    }
}

void MainWindow::saveWindowGeometryToSettings()
{
    if (savedWinW_ <= 0 || !settings) return;
    settings->setInt ("window_x", savedWinX_);
    settings->setInt ("window_y", savedWinY_);
    settings->setInt ("window_w", savedWinW_);
    settings->setInt ("window_h", savedWinH_);
    settings->setBool("window_maximized", savedWinMaximized_);
}

bool MainWindow::loadWindowGeometryFromSettings()
{
    if (!settings) return false;
    const int w = settings->getInt("window_w", 0);
    const int h = settings->getInt("window_h", 0);
    if (w <= 0 || h <= 0) return false;
    savedWinX_ = settings->getInt("window_x", 0);
    savedWinY_ = settings->getInt("window_y", 0);
    savedWinW_ = w;
    savedWinH_ = h;
    savedWinMaximized_ = settings->getBool("window_maximized", false);
    return true;
}

void MainWindow::captureWindowGeometryNow()
{
    if (!window || kioskMode() || settingsReadOnly()) return;
    // A MAXIMIZED window reports the maximized rect. Do NOT un-maximize to
    // measure: on X11 glfwRestoreWindow only posts a _NET_WM_STATE message
    // and returns, so the very next query still reads the maximized rect —
    // and we would have un-maximized the user's window for nothing. Record
    // the flag and KEEP whatever non-maximized geometry we already had
    // (from an earlier capture or from settings), so re-maximizing on
    // restore lands correctly and un-maximizing afterwards gives a sane
    // floating size instead of a screen-sized rectangle.
    const bool maximized = glfwGetWindowAttrib(window, GLFW_MAXIMIZED) != 0;
    savedWinMaximized_ = maximized;
    if (!maximized) {
        glfwGetWindowPos(window, &savedWinX_, &savedWinY_);
        glfwGetWindowSize(window, &savedWinW_, &savedWinH_);
    }
    saveWindowGeometryToSettings();
}
