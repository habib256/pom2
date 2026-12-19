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

// The one thing to keep in mind when editing here: a session LAUNCHED with
// `--kiosk` is settings-read-only for its whole life, even after toggling to
// the GUI (`settingsReadOnly()`), because the documented promise is that a
// kiosk run cannot disturb the user's desktop setup. Pinned by `cli_kiosk`.

#include "MainWindow.h"
#include "EmulationController.h"
#include "Logger.h"
#include "Settings.h"
#include "imgui.h"
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdint>
#include <string>

namespace {
#ifndef __EMSCRIPTEN__
GLFWmonitor* monitorContainingWindow(GLFWwindow* window)
{
    GLFWmonitor* best = glfwGetPrimaryMonitor();
    if (!window) return best;

    int wx = 0, wy = 0, ww = 0, wh = 0;
    glfwGetWindowPos(window, &wx, &wy);
    glfwGetWindowSize(window, &ww, &wh);
    int count = 0;
    GLFWmonitor** monitors = glfwGetMonitors(&count);
    std::int64_t bestOverlap = 0;
    for (int i = 0; monitors && i < count; ++i) {
        int mx = 0, my = 0, mw = 0, mh = 0;
        glfwGetMonitorWorkarea(monitors[i], &mx, &my, &mw, &mh);
        const std::int64_t overlapW = std::max(0, std::min(wx + ww, mx + mw) -
                                                 std::max(wx, mx));
        const std::int64_t overlapH = std::max(0, std::min(wy + wh, my + mh) -
                                                 std::max(wy, my));
        const std::int64_t overlap = overlapW * overlapH;
        if (overlap > bestOverlap) {
            bestOverlap = overlap;
            best = monitors[i];
        }
    }
    return best;
}
#endif
}  // namespace

void MainWindow::renderKiosk()
{
    // Chrome-free full-viewport window: just the Apple II screen, centred
    // and letterboxed on a black background. No title bar, no resize, no
    // background decoration — the OS window is already full-screen.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 255));
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;
    if (ImGui::Begin("##kiosk", nullptr, flags)) {
        drawScreenImage();
        if (!diskSwapHold_ && (!kioskMenuOpen_ || kioskPage_ == KioskPage::Keys) && !rewindHeldPrev_ &&
            controller->getMode() == EmulationController::Mode::Stopped) {
            const char* text = "Paused · F3 to resume";
            const ImVec2 size = ImGui::CalcTextSize(text);
            const ImVec2 pos(vp->GetCenter().x - size.x / 2.0f,
                             vp->Pos.y + ImGui::GetTextLineHeight());
            const ImVec2 pad = ImGui::GetStyle().FramePadding;
            auto* draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(ImVec2(pos.x - pad.x, pos.y - pad.y),
                                ImVec2(pos.x + size.x + pad.x, pos.y + size.y + pad.y),
                                ImGui::GetColorU32(ImGuiCol_PopupBg), pad.y);
            draw->AddText(pos, ImGui::GetColorU32(ImGuiCol_Text), text);
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

void MainWindow::setKioskMode(bool k)
{
    kiosk_           = k;
    launchedInKiosk_ = k;
    if (k && settings) settings->setReadOnly(true);
}

void MainWindow::setKioskModeRuntime(bool k)
{
    if (k == kiosk_) return;

    if (k) {
        // Entering kiosk. Persist first: kiosk deliberately never writes
        // state.cfg, so anything the user changed in the GUI session would
        // otherwise be lost if they quit from kiosk. (A session LAUNCHED
        // with --kiosk was read-only from the start and stays that way —
        // see settingsReadOnly().)
        if (window) {
#ifdef __EMSCRIPTEN__
            // The browser build must not touch the window/monitor pair at
            // all: Emscripten's GLFW port defines glfwSetWindowMonitor as
            // `abort('glfwSetWindowMonitor not implemented.')` (upstream
            // src/lib/libglfw.js), and an abort() tears the whole module
            // down — the page reports it as a load/init failure and the
            // machine is gone. So the canvas keeps its size and we take the
            // same path as a host with no usable monitor: chrome-free, and
            // nothing else. Real full-screen inside a page belongs to the
            // browser (F11, or the page's own control), not to us.
            pom2::log().info("Kiosk",
                "browser build — chrome-free; canvas size unchanged");
#else
            // Record the windowed geometry to come back to. A MAXIMIZED
            // window reports its maximized size here, so remember the flag
            // separately and re-maximize on the way out — otherwise the
            // user gets an un-maximized window of the maximized size, which
            // most WMs then reposition somewhere unexpected.
            captureWindowGeometryNow();
            // Match the current window, including maximized windows and
            // monitors placed at negative virtual-desktop coordinates.
            // If it straddles two screens, use the one containing most of it.
            GLFWmonitor* mon = monitorContainingWindow(window);
            const GLFWvidmode* vm = mon ? glfwGetVideoMode(mon) : nullptr;
            if (mon && vm) {
                glfwSetWindowMonitor(window, mon, 0, 0,
                                     vm->width, vm->height, vm->refreshRate);
            } else {
                // No monitor info (headless/odd WM): stay windowed but
                // still enter the chrome-free path — the user asked for it.
                pom2::log().warn("Kiosk",
                    "no monitor / video mode — kiosk stays windowed");
            }
#endif
        }
        // Persist AFTER measuring, and BEFORE the flag flips: kiosk never
        // writes state.cfg, so this is the last chance to record both the
        // geometry we just captured and anything the user changed in the
        // GUI session. Without it there was nothing to restore from after a
        // quit-from-kiosk, and a --kiosk launch toggling to the GUI got a
        // hard-coded default size instead of the user's real window.
        // `settings` is optional (a MainWindow built without one, as the
        // headless/test paths do): settingsReadOnly() only reports the kiosk
        // flags, so it is no guard against a null here.
        if (settings && !settingsReadOnly()) {
            saveWindowGeometryToSettings();
            settings->save();
        }
        kiosk_ = true;
        if (settings) settings->setReadOnly(true);   // covers every UI save site
        pom2::log().info("Kiosk", "entered (full-screen, chrome-free, "
                                  "settings read-only)");
    } else {
        // Leaving kiosk. Release the host pointer first, before anything
        // touches the window. Kiosk is the mode where a captured pointer is
        // least of a problem (there is no UI to click), and the GUI is the
        // mode where it is most of one: the user comes back to menus, panels
        // and a docked layout, and every one of those needs a real cursor.
        // Doing it here rather than leaving it to the user also avoids a
        // GLFW_CURSOR_DISABLED pointer riding through the full-screen →
        // windowed monitor change, where the OS re-warps it. Entering kiosk
        // deliberately does NOT touch the grab — a captured mouse is what a
        // game in full screen wants.
        setMouseGrab(false);
        // Close the in-kiosk menu next so its captured
        // key handling doesn't leak into the GUI frame — and un-pause: the
        // menu pauses the machine while it is up, and leaving kiosk from an
        // open menu would otherwise strand the user in the GUI with a
        // silently stopped CPU.
        kioskMenuOpen_ = false;
        // Undo only the pause the MENU imposed — kioskSetPaused keeps a
        // user-initiated pause intact (see kioskPauseWasAlreadyStopped_).
        kioskSetPaused(false);
        if (window) {
#ifdef __EMSCRIPTEN__
            // Nothing to restore: entering kiosk never moved the canvas (see
            // the matching guard above), and glfwSetWindowMonitor would
            // abort() the module here exactly as it does there. This is the
            // path the user actually hits — F10 to leave full-screen — so it
            // is the one that used to kill the emulator mid-session.
            pom2::log().info("Kiosk", "browser build — canvas size unchanged");
#else
            if (savedWinW_ > 0) {
                glfwSetWindowMonitor(window, nullptr, savedWinX_, savedWinY_,
                                     savedWinW_, savedWinH_, GLFW_DONT_CARE);
                // Many window managers IGNORE the position/size passed to
                // glfwSetWindowMonitor when leaving full-screen (they just
                // un-fullscreen and keep their own idea of the geometry) —
                // this is the standard GLFW workaround. Harmless when the
                // WM already honoured the call.
                glfwSetWindowSize(window, savedWinW_, savedWinH_);
                glfwSetWindowPos (window, savedWinX_, savedWinY_);
                if (savedWinMaximized_) glfwMaximizeWindow(window);
                pom2::log().info("Kiosk",
                    "restored window " + std::to_string(savedWinW_) + "x" +
                    std::to_string(savedWinH_) + " at " +
                    std::to_string(savedWinX_) + "," +
                    std::to_string(savedWinY_) +
                    (savedWinMaximized_ ? " (maximized)" : ""));
            } else if (loadWindowGeometryFromSettings()) {
                // Launched with --kiosk: nothing was measured this session,
                // but a previous GUI session persisted its geometry.
                glfwSetWindowMonitor(window, nullptr, savedWinX_, savedWinY_,
                                     savedWinW_, savedWinH_, GLFW_DONT_CARE);
                glfwSetWindowSize(window, savedWinW_, savedWinH_);
                glfwSetWindowPos (window, savedWinX_, savedWinY_);
                if (savedWinMaximized_) glfwMaximizeWindow(window);
                pom2::log().info("Kiosk",
                    "restored window from settings " +
                    std::to_string(savedWinW_) + "x" +
                    std::to_string(savedWinH_));
            } else {
                // Never ran windowed on this machine: centred default.
                GLFWmonitor* mon = glfwGetPrimaryMonitor();
                const GLFWvidmode* vm = mon ? glfwGetVideoMode(mon) : nullptr;
                const int w = 1280, h = 850;
                const int x = vm ? (vm->width  - w) / 2 : 64;
                const int y = vm ? (vm->height - h) / 2 : 64;
                glfwSetWindowMonitor(window, nullptr, x, y, w, h, GLFW_DONT_CARE);
                glfwSetWindowSize(window, w, h);
                glfwSetWindowPos (window, x, y);
                savedWinX_ = x; savedWinY_ = y; savedWinW_ = w; savedWinH_ = h;
            }
#endif
        }
        kiosk_ = false;
        // A session LAUNCHED with --kiosk stays read-only for life (the
        // documented "can't disturb your desktop setup" promise); a GUI
        // session that merely visited kiosk resumes writing.
        if (settings) settings->setReadOnly(launchedInKiosk_);
        pom2::log().info("Kiosk", "left (windowed, full UI)");
    }
}

bool MainWindow::toggleKioskMode()
{
    setKioskModeRuntime(!kiosk_);
    return kiosk_;
}
