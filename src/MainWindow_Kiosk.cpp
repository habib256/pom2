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
// kiosk run cannot disturb the user's desktop setup. Pinned by `kiosk_navigation`.

#include "MainWindow.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "EmulationController.h"
#include "JoystickInput.h"
#include "MediaMount.h"
#include "Memory.h"
#include "ResourcePaths.h"
#include "Utf8Path.h"
#include "WindowFit.h"
#include <filesystem>
#include <mutex>
#include <optional>
#include <vector>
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

struct MainWindow::KioskHost final : pom2::kiosk::Host {
    MainWindow& ui;
    explicit KioskHost(MainWindow& owner) : ui(owner) {}

    bool running() const override
    {
        return ui.controller->getMode() == EmulationController::Mode::Running;
    }

    void ensureStopped() override
    {
        if (ui.controller->getMode() != EmulationController::Mode::Stopped)
            ui.controller->setMode(EmulationController::Mode::Stopped);
    }

    void resume() override
    {
        // The audio callback advanced over silence while the CPU was parked.
        ui.controller->speaker().reset();
        ui.controller->setMode(EmulationController::Mode::Running);
    }

    DiskIICard* drive() const
    {
        for (auto* card : ui.diskIICards())
            if (card && card->getSlot() == 6) return card;
        return ui.primaryDiskII();
    }

    void restart(int slot) override
    {
        if (slot == 0) {
            if (auto* card = drive()) slot = card->getSlot();
        }
        if (slot > 0) ui.controller->bootFromSlot(slot);   // runs the machine itself
        else { ui.controller->coldBoot(); ui.controller->resumeAfterBoot(); }
    }

    void sendKey(std::uint8_t ascii) override
    {
        ui.controller->memory().queueKey(ascii, pom2::KeySource::Injected);   // no held key (Keyboard.h)
    }

    std::optional<std::string> mountedDisk() const override
    {
        auto* card = drive();
        if (!card) return std::nullopt;
        std::lock_guard<pom2::StateMutex> lock(ui.controller->stateMutex());
        return card->getDiskPath(0);
    }

    pom2::kiosk::Media classify(const std::string& path) const override
    {
        using pom2::kiosk::Media;
        switch (classifyDiskForSlot(path)) {
        case DiskSlotClass::Unknown: return Media::Unsupported;
        case DiskSlotClass::Floppy525: return Media::Swap;
        default: return Media::Boot;
        }
    }

    bool swap(const std::string& path, std::string& error) override
    {
        auto* card = drive();
        if (!card) { error = "No Disk II card in this config"; return false; }
        return pom2::mountDiskII(*ui.controller, *card, 0, path, error);
    }

    bool boot(const std::string& path, std::string& error) override
    {
        return ui.insertAndBootImage(path, error);
    }

    std::vector<std::string> loadFolders(bool& failed) const override
    {
        failed = false;
        if (!ui.settings) return {};
        const auto store = ui.settings->getStorePath();
        auto file = pom2::settingsSidePath(store, "kiosk_romdirs.txt");
        std::error_code ec;
        if (!std::filesystem::exists(file, ec))
            file = pom2::fsPath(store).parent_path() / "kiosk_romdirs.txt";
        const auto folders = pom2::readPathListFile(file, &failed);
        if (failed)
            pom2::log().warn("Kiosk", "ROM folder list not read, left as it is: " + pom2::utf8(file));
        return folders;
    }

    void saveFolders(const std::vector<std::string>& folders) override
    {
        if (!ui.settings) return;
        const auto file = pom2::settingsSidePath(ui.settings->getStorePath(), "kiosk_romdirs.txt");
        std::error_code ec;
        if (!pom2::writePathListFile(file, folders, ec))
            pom2::log().warn("Kiosk", "ROM folders not saved: " + ec.message());
    }
};

void MainWindow::closeKioskMenu()
{
    KioskHost host(*this);
    kiosk_.close(host);
}

void MainWindow::updateKioskMenu()
{
    const auto nav = joystick->uiNav();
    const auto& io = ImGui::GetIO();
    const bool plain = !io.KeyAlt && !io.KeyCtrl && !io.KeySuper;
    // F10 belongs to the global full-screen toggle. Alt+Enter must not
    // validate a selection when the window changes mode.
    pom2::kiosk::Input input;
    input.start = nav.menu || (plain && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_F1, false));
    input.select = nav.select || (plain && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_F2, false));
    input.confirm = nav.confirm || (!io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_Enter, false));
    input.cancel = nav.cancel || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    input.left = nav.left || ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false);
    input.right = nav.right || ImGui::IsKeyPressed(ImGuiKey_RightArrow, false);
    input.up = ImGui::IsKeyPressed(ImGuiKey_UpArrow, false);
    input.down = ImGui::IsKeyPressed(ImGuiKey_DownArrow, false);
    input.pageUp = ImGui::IsKeyPressed(ImGuiKey_PageUp, false);
    input.pageDown = ImGui::IsKeyPressed(ImGuiKey_PageDown, false);
    input.leftHeld = nav.leftHeld || ImGui::IsKeyDown(ImGuiKey_LeftArrow);
    input.rightHeld = nav.rightHeld || ImGui::IsKeyDown(ImGuiKey_RightArrow);
    input.upHeld = nav.upHeld || ImGui::IsKeyDown(ImGuiKey_UpArrow);
    input.downHeld = nav.downHeld || ImGui::IsKeyDown(ImGuiKey_DownArrow);
    input.pageUpHeld = nav.pageUpHeld || ImGui::IsKeyDown(ImGuiKey_PageUp);
    input.pageDownHeld = nav.pageDownHeld || ImGui::IsKeyDown(ImGuiKey_PageDown);

    KioskHost host(*this);
    switch (kiosk_.update(host, input, ImGui::GetTime())) {
    case pom2::kiosk::Command::Leave: setKioskModeRuntime(false); break;
    case pom2::kiosk::Command::Quit:
        if (window) glfwSetWindowShouldClose(window, 1);
        break;
    case pom2::kiosk::Command::None: break;
    }
}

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
        if (!diskSwapHold_ && (!kiosk_.open() || kiosk_.keyboard()) && !rewindHeldPrev_ &&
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
    kiosk_.startSession(k);
    if (k && settings) settings->setReadOnly(true);
}

void MainWindow::setKioskModeRuntime(bool k)
{
    if (k == kioskMode()) return;
    KioskHost host(*this);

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
        kiosk_.setActive(true, host);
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
        kiosk_.close(host);
        if (window) {
#ifdef __EMSCRIPTEN__
            // Nothing to restore: entering kiosk never moved the canvas (see
            // the matching guard above), and glfwSetWindowMonitor would
            // abort() the module here exactly as it does there. This is the
            // path the user actually hits — F10 to leave full-screen — so it
            // is the one that used to kill the emulator mid-session.
            pom2::log().info("Kiosk", "browser build — canvas size unchanged");
#else
            // Every way back to a window goes through the rule main()'s first
            // window follows (WindowFit.h): onto a monitor that is still
            // there, inside its work area, title bar included. Twice: while
            // the window is still full screen it has no frame to read, so
            // the first fit assumes one; once it is windowed, the real frame
            // refines it. The default used to be centred on the primary's
            // video mode from (0,0), with neither work area nor frame: on a
            // 1366x768 screen its title bar sat 41 pixels above the screen,
            // and Windows gives no way to drag it back from there.
            const char* from = "measured before kiosk";
            pom2::WindowRect fit;
            if (savedWinW_ > 0) {
                fit = pom2::fitWindowToMonitors(
                    window, {savedWinX_, savedWinY_, savedWinW_, savedWinH_});
            } else if (loadWindowGeometryFromSettings()) {
                // Launched with --kiosk: nothing was measured this session,
                // but a previous GUI session persisted its geometry — saved
                // perhaps on a monitor that is gone.
                from = "from settings";
                fit = pom2::fitWindowToMonitors(
                    window, {savedWinX_, savedWinY_, savedWinW_, savedWinH_});
            } else {
                // Never ran windowed on this machine: centred default.
                from = "default";
                savedWinMaximized_ = false;
                fit = pom2::centredWindowOnMonitors(window, 1280, 850);
            }
            glfwSetWindowMonitor(window, nullptr, fit.x, fit.y, fit.w, fit.h,
                                 GLFW_DONT_CARE);
            fit = pom2::fitWindowToMonitors(window, fit);
            // Many window managers IGNORE the position/size passed to
            // glfwSetWindowMonitor when leaving full-screen (they just
            // un-fullscreen and keep their own idea of the geometry) —
            // this is the standard GLFW workaround. Harmless when the
            // WM already honoured the call.
            glfwSetWindowSize(window, fit.w, fit.h);
            glfwSetWindowPos (window, fit.x, fit.y);
            if (savedWinMaximized_) glfwMaximizeWindow(window);
            // Memory only: nothing here writes settings (a --kiosk launch
            // stays read-only for life; a GUI session measures the real
            // window again when it next saves).
            savedWinX_ = fit.x; savedWinY_ = fit.y;
            savedWinW_ = fit.w; savedWinH_ = fit.h;
            pom2::log().info("Kiosk",
                std::string("restored window (") + from + ") " +
                std::to_string(fit.w) + "x" + std::to_string(fit.h) + " at " +
                std::to_string(fit.x) + "," + std::to_string(fit.y) +
                (savedWinMaximized_ ? " (maximized)" : ""));
#endif
        }
        kiosk_.setActive(false, host);
        // A session LAUNCHED with --kiosk stays read-only for life (the
        // documented "can't disturb your desktop setup" promise); a GUI
        // session that merely visited kiosk resumes writing.
        if (settings) settings->setReadOnly(settingsReadOnly());
        pom2::log().info("Kiosk", "left (windowed, full UI)");
    }
}

bool MainWindow::toggleKioskMode()
{
    setKioskModeRuntime(!kioskMode());
    return kioskMode();
}
