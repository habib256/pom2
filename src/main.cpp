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

#include "AtomicFileReplace.h"
#include "CliDispatcher.h"
#include "Settings.h"
#include "TnfsMedia.h"
#include "MediaAutosave.h"
#include "MediaSource.h"
#include "Pom2Build.h"
#include "IconsFontAwesome6.h"
#include "Logger.h"
#include "ThreadGuard.h"
#include "MainWindow.h"
#include "Memory.h"
#include "PrinterPortControl.h"
#include "FujiNetCard.h"
#include "SlotBus.h"
#include "HostConsole.h"
#include "HostOpenFiles.h"
#include "InputRecording.h"
#include "PinchZoomHost.h"
#include "PinchZoom_ImGui.h"
#include "HoverFocus.h"
#include "Pom2Theme.h"
#include "UiFonts.h"
#include "WindowCapture.h"
#include "WindowFit.h"
#include "Version.h"
// MainWindow.h now forward-declares EmulationController and Apple2Display
// to keep its include cone lean. main.cpp dereferences both via
// MainWindow::emul() / displayRef() so it needs the full types.
#include "Apple2Display.h"
#include "EmulationController.h"
#include "CassetteDevice.h"
#include "ChildProcess.h"
#include "HangupSignal.h"
#include "Disk35Image.h"
#include "MediaRescue.h"
#include "PersistentFs.h"
#include "ResourcePaths.h"
#include "ConfigProfileStore.h"
#include "SessionEndHost.h"
#include "SessionLoadQueue.h"
#include "SystemProfile.h"

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "UserLayouts.h"
#include "Utf8Path.h"
#include "Utf8Args.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <functional>
#include <cstdlib>
#include <sstream>
#include <fstream>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cctype>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
#include <thread>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif !defined(__EMSCRIPTEN__)
#include <cerrno>
#include <unistd.h>
#ifdef __APPLE__
#include <crt_externs.h>
#include <spawn.h>
#endif
#endif

#ifndef __EMSCRIPTEN__
namespace {
volatile std::sig_atomic_t gShutdownRequested = 0;
void requestShutdown(int) { gShutdownRequested = 1; }

int restartWithConfig(const std::string& profile)
{
#ifdef __APPLE__
    if (const auto restarted = pom2::restartMacApplication(profile))
        return *restarted ? 0 : 1;
#endif
    const auto executable = pom2::executablePath();
    if (executable.empty()) {
        pom2::log().error("Profile", "Cannot find the POM2 executable to restart it");
        return 1;
    }
#ifdef _WIN32
    std::wstring command = L"\"" + executable.native() + L"\"";
    if (!profile.empty())
        command += L" --config-profile \"" + std::wstring(profile.begin(), profile.end()) + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                       0, nullptr, nullptr, &startup, &process)) {
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return 0;
    }
    const std::error_code error(static_cast<int>(GetLastError()), std::system_category());
#else
    auto path = executable.native();
    auto name = profile;
    char option[] = "--config-profile";
    char* args[] = {path.data(), name.empty() ? nullptr : option, name.data(), nullptr};
#ifdef __APPLE__
    // A standalone dev build has no bundle for Launch Services to open.
    pid_t pid;
    const int result = posix_spawn(&pid, path.c_str(), nullptr, nullptr, args, *_NSGetEnviron());
    if (result == 0) return 0;
    const std::error_code error(result, std::generic_category());
#else
    execv(path.c_str(), args);
    const std::error_code error(errno, std::generic_category());
#endif
#endif
    pom2::log().error("Profile", "Cannot restart POM2: " + error.message());
    return 1;
}
}
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>   // wheel + page-resize callbacks, canvas CSS size
#endif

/// The dock layout, committed atomically (no lock held: the UI thread).
static void saveImguiIni(const std::string& path)
{
    if (path.empty()) return;
    std::size_t n = 0;
    const char* text = ImGui::SaveIniSettingsToMemory(&n);
    std::error_code ec;
    if (text && !pom2::writeFileAtomic(pom2::fsPath(path), text, n, ec))
        pom2::log().warn("UI", "could not save the window layout: " + ec.message());
    ImGui::GetIO().WantSaveIniSettings = false;
}

/// What GLFW said last, for the message of a start that fails.
static std::string gLastGlfwError;

static void glfw_error_callback(int error, const char* description)
{
    std::fprintf(stderr, "GLFW Error %d: %s\n", error, description);
    gLastGlfwError = description ? description : "";
}

static void glfw_char_callback(GLFWwindow* w, unsigned int codepoint)
{
    ImGui_ImplGlfw_CharCallback(w, codepoint);
    if (auto* mw = static_cast<MainWindow*>(glfwGetWindowUserPointer(w))) {
        // Skip the codepoint when ImGui is capturing keyboard (a text
        // input field, a focused editor, etc.). Otherwise the Apple II eats
        // every keystroke even when the user is editing a control widget.
        // (The Alt → Apple-key rule is NOT this gate: HostAltKeys.h.)
        if (!ImGui::GetIO().WantCaptureKeyboard) mw->onChar(codepoint);
    }
}

#ifdef __EMSCRIPTEN__
/// Emscripten's GLFW knows one Alt, the left (DOM keyCode 18): the page sends
/// the right one here (pom2_right_alt below), and the keys typed under it
/// carry the modifier they carry on the desktop.
static bool gRightAltHeld = false;
/// …in GLFW's own table too: ImGui reads the modifiers there, not from the
/// event, and an AltGr with its Alt missing is a Ctrl chord (Windows sends a
/// left Ctrl with it), so @ # { [ could not be typed in a field.
static void holdRightAlt(bool down)
{
    EM_ASM({ if (GLFW.active) GLFW.active.keys[$0] = $1; }, GLFW_KEY_RIGHT_ALT, down ? 1 : 0);
}
#endif

static void glfw_key_callback(GLFWwindow* w, int key, int sc, int action, int mods)
{
#ifdef __EMSCRIPTEN__
    if (gRightAltHeld) mods |= GLFW_MOD_ALT;
#endif
    ImGui_ImplGlfw_KeyCallback(w, key, sc, action, mods);

    // Alt-F4 = quit, handled by POM2 itself rather than relying on the
    // window manager. This matters in exclusive full-screen kiosk, which
    // has no menu / toolbar / close button and where some WMs don't
    // intercept the combo. Requesting close here feeds the normal
    // clean-shutdown path (the main loop watches glfwWindowShouldClose),
    // so pending saves / tape dumps still run. Routed before the
    // MainWindow forward and independent of ImGui keyboard capture.
    if (key == GLFW_KEY_F4 && action == GLFW_PRESS && (mods & GLFW_MOD_ALT)) {
        glfwSetWindowShouldClose(w, GLFW_TRUE);
        return;
    }

    if (auto* mw = static_cast<MainWindow*>(glfwGetWindowUserPointer(w))) {
        // Caps-lock is reported in `mods` on every key event (we asked for
        // GLFW_LOCK_KEY_MODS in main), so latch it here — before the
        // ImGui-capture gate in MainWindow::onKey, which would otherwise miss the toggle
        // whenever a text field has focus. The status bar surfaces it: a
        // stuck caps-lock is a classic "why won't this game take my input"
        // trap on the Apple II.
        mw->setHostCapsLock((mods & GLFW_MOD_CAPS_LOCK) != 0);

        // MainWindow routes global shortcuts, tool focus and guest releases.
        mw->onKey(key, sc, action, mods);
    }
}

static void glfw_cursor_pos_callback(GLFWwindow* w, double x, double y)
{
    // Forward to ImGui first so it tracks the cursor for hover detection.
    ImGui_ImplGlfw_CursorPosCallback(w, x, y);
    // Then route to the Apple II Mouse Card. MainWindow gates on
    // whether the cursor is inside the Apple II Screen widget rect —
    // outside, this is a no-op and ImGui handles the cursor normally.
    if (auto* mw = static_cast<MainWindow*>(glfwGetWindowUserPointer(w))) {
        mw->onMouseMove(x, y);
    }
}

static void glfw_mouse_button_callback(GLFWwindow* w, int button, int action, int mods)
{
    ImGui_ImplGlfw_MouseButtonCallback(w, button, action, mods);
    if (auto* mw = static_cast<MainWindow*>(glfwGetWindowUserPointer(w))) {
        // Always forward to MainWindow — it does its own
        // cursor-in-screen-rect check (same gate as the cursor-position
        // callback). The `WantCaptureMouse` gate is too coarse: the
        // Apple II Screen is itself an ImGui window, so clicks inside
        // the screen widget would otherwise be swallowed by ImGui.
        mw->onMouseButton(button, action);
    }
}

static void glfw_window_focus_callback(GLFWwindow* w, int focused)
{
    // Chain ImGui's own handler first (same pattern as the key / cursor /
    // button callbacks above): installing ours replaces the one
    // ImGui_ImplGlfw_InitForOpenGL registered.
    ImGui_ImplGlfw_WindowFocusCallback(w, focused);
    if (auto* mw = static_cast<MainWindow*>(glfwGetWindowUserPointer(w))) {
        // Drop a Mouse Card pointer capture on the way out: a grab that
        // survived Alt-Tab would keep eating the desktop's pointer with no
        // visible owner and no window to press Ctrl+Alt+G in.
        mw->onWindowFocus(focused != 0);
    }
}

static void glfw_drop_callback(GLFWwindow* w, int count, const char** paths)
{
    // Honour the README's "drop a .woz/.dsk on the window" promise: route
    // the dropped image(s) through MainWindow, which classifies each one
    // (Disk II / SmartPort 3.5" / ProDOS HDV) and boots it.
    if (auto* mw = static_cast<MainWindow*>(glfwGetWindowUserPointer(w))) {
        mw->onFileDrop(count, paths, true);
    }
}

#ifdef __EMSCRIPTEN__
namespace {
/// The window the page's lifecycle events persist. Set once the frame loop is
/// about to start; null before that, and never cleared — the browser build
/// never tears its MainWindow down (see MainWindow_Session.cpp).
MainWindow* gPersistTarget = nullptr;
bool gPageHidden = false;
bool gResumeAfterVisibility = false;
/// Seconds between two heartbeat persists. The desktop writes this state once,
/// at exit; the browser has no exit, so it writes it on a clock. Long enough
/// that an idle tab is doing nothing measurable, short enough that a visitor
/// who changes something and closes the tab a moment later keeps it.
constexpr double kBrowserPersistSeconds = 10.0;
} // namespace

/// Called from wasm/shell.html on `visibilitychange` → hidden and on
/// `pagehide`: the last moments a browser reliably gives a page. Writes the
/// session and asks for an immediate flush — both best-effort, which is why
/// the heartbeat above exists rather than relying on this.
extern "C" EMSCRIPTEN_KEEPALIVE void pom2_persist_now()
{
    if (!gPersistTarget) return;
    gPersistTarget->checkpointBrowserSession(gPageHidden ? gResumeAfterVisibility :
        gPersistTarget->emul().getMode() == EmulationController::Mode::Running);
    gPersistTarget->persistSession();
    pom2::flushPersistentStateNow();
}

/// Browser tabs stop receiving regular animation frames when hidden. Park the
/// guest immediately and resume only a run that visibility itself stopped.
extern "C" EMSCRIPTEN_KEEPALIVE void pom2_set_page_visible(int visible)
{
    if (!gPersistTarget) return;
    auto& emu = gPersistTarget->emul();
    if (!visible) {
        if (gPageHidden) return; // pagehide may follow visibilitychange
        gPageHidden = true;
        gResumeAfterVisibility =
            emu.getMode() == EmulationController::Mode::Running;
        if (gResumeAfterVisibility)
            emu.setMode(EmulationController::Mode::Stopped);
    } else {
        if (!gPageHidden) return;
        gPageHidden = false;
        if (gResumeAfterVisibility &&
            emu.getMode() == EmulationController::Mode::Stopped)
            emu.setMode(EmulationController::Mode::Running);
        gResumeAfterVisibility = false;
    }
}

/// File ▸ Copy link to this setup, callable from the page — what the
/// browser smoke (tools/wasm_links_smoke.mjs) presses (WASM-004).
extern "C" EMSCRIPTEN_KEEPALIVE void pom2_copy_setup_link()
{
    if (gPersistTarget) gPersistTarget->copyBrowserSetupLink();
}

/// The right Alt key (Solid-Apple), and AltGr on Windows: shell.html's
/// listener, which keeps the event from GLFW.
extern "C" EMSCRIPTEN_KEEPALIVE void pom2_right_alt(int down, int ctrl, int shift)
{
    GLFWwindow* w = glfwGetCurrentContext();
    if (!w || (down != 0) == gRightAltHeld) return;
    gRightAltHeld = down != 0;
    holdRightAlt(gRightAltHeld);
    glfw_key_callback(w, GLFW_KEY_RIGHT_ALT, 0, down ? GLFW_PRESS : GLFW_RELEASE,
                      (down ? GLFW_MOD_ALT : 0) | (ctrl ? GLFW_MOD_CONTROL : 0) |
                      (shift ? GLFW_MOD_SHIFT : 0));
}

/// Read-only status for the browser smoke test and page diagnostics.
extern "C" EMSCRIPTEN_KEEPALIVE int pom2_browser_running()
{
    return gPersistTarget &&
           gPersistTarget->emul().getMode() == EmulationController::Mode::Running;
}
#endif

#ifndef __EMSCRIPTEN__   // main() never returns in the browser
/// Host input and cassette recordings still held in RAM at a quit. The caller
/// still has its MainWindow; the machine is stopped here.
static void saveRecordingsAtQuit(MainWindow& mainWindow, const pom2::CliPlan& plan)
{
    // ── A recording of host input still running at quit is saved ────────
    // Stop (File menu) and a recording that ended by itself
    // (MainWindow::pollInputRecording) were its only savers: quitting
    // mid-recording threw it away. Same folder and name as Stop's. The
    // worker is parked first, so the recording ends on a slice boundary.
    {
        EmulationController& emul = mainWindow.emul();
        if (emul.inputJournalMode() == EmulationController::InputJournalMode::Recording ||
            emul.inputRecordingEndedWaiting()) {
            emul.stop();
            {
                auto st = emul.lockState();
                if (emul.inputJournalMode() == EmulationController::InputJournalMode::Recording)
                    emul.endInputJournalLocked("POM2 was closed");
            }
            std::string why, error;
            std::string path = pom2::newInputRecordingPath();
            if (pom2::saveNewInputRecording(emul, path, why, error))
                pom2::log().info("Input", "recording of host input saved at quit (" + why + "): " + path);
            else
                pom2::log().error("Input", "recording of host input not saved at quit: " + error);
        }
    }

    // ── --save-tape: dump the cassette before anything is torn down ─────
    // The flag and --save-tape-format were parsed, documented in the usage
    // and in the README, and then consumed by nobody: resolveSaveTapePath()
    // had zero callers, so a session recorded with --rec and --save-tape
    // exited with the recording still only in RAM. This is the clean-shutdown
    // point — MainWindow is still alive, and the commit goes through the same
    // atomic write-back the deck's Save uses. The worker is still running
    // here (~MainWindow stops it), so stop it first: cycles recorded after
    // the copy were dropped from the saved tape.
    if (!plan.saveTapePath.empty()) {
        mainWindow.emul().stop();
        const std::string out =
            pom2::resolveSaveTapePath(plan.saveTapePath, plan.saveTapeFormat);
        if (mainWindow.emul().saveTape(out))
            pom2::log().info("CLI", "--save-tape wrote " + out);
        else
            pom2::log().error("CLI", "--save-tape failed for " + out + ": " +
                              mainWindow.emul().cassette().getLastError());
    }
}

/// What the end of a Windows session needs of main()'s locals. Set before the
/// frame loop; the window's user pointer says whether MainWindow still lives.
static const pom2::CliPlan* gSessionPlan = nullptr;
static std::string gSessionIniPath;

static void saveAtSessionEnd(GLFWwindow* w)
{
    auto* mw = static_cast<MainWindow*>(glfwGetWindowUserPointer(w));
    if (!mw || !gSessionPlan) return;
    // Called by Windows: no exception may cross it. In three parts, so that a
    // failure in one leaves the others their turn.
    pom2::runGuarded("Session end", [&] { mw->saveForSessionEnd(); });
    pom2::runGuarded("Session end", [&] { saveImguiIni(gSessionIniPath); });
    pom2::runGuarded("Session end", [&] {
        saveRecordingsAtQuit(*mw, *gSessionPlan);
        mw->saveTakesForSessionEnd();
    });
}
#endif

/// Set by the SIGINT handler installed around the pre-window TNFS fetch, and
/// polled by it between chunks. File-scope because a signal handler cannot
/// capture: it is the hook a future UI (a Cancel button on a progress panel)
/// sets instead, without the fetch learning anything new.
static std::atomic<bool> g_tnfsAbort{false};

int main(int argc, char* argv[])
{
    pom2::Utf8Args utf8Args(argc, argv);   // UTF-8 on Windows too (Utf8Args.h)
    if (const int broker = pom2::ChildProcess::runConsoleSignalBrokerIfRequested(
            argc, argv); broker >= 0)
        return broker;
    pom2::log().info("POM2", POM2_VERSION_STRING " - Apple II Emulator (Dear ImGui)");

    bool helpRequested = false;
    auto plan = pom2::parseCli(argc, argv, helpRequested);
#ifdef __EMSCRIPTEN__
    // In the browser the argv is a link's parameters: a refusal is said on
    // the page (shell.html pom2StartFailed), not only on the console where
    // the splash hid it (bug hunt 2026-12-10).
    if (helpRequested || !plan) {
        EM_ASM({ if (globalThis.pom2StartFailed)
                     pom2StartFailed("the link's parameters were refused (see the console)"); });
        return helpRequested ? 0 : 1;
    }
#endif
    if (helpRequested) return 0;
    if (!plan)         return 1;
    // A user's profile of that name, else a built-in one (created on
    // its first opening, ConfigProfileStore.h).
    if (std::string why; !plan->configProfile.empty() &&
                         !pom2::openConfigProfile(plan->configProfile, why)) {
        pom2::log().error("CLI", "Cannot open configuration profile " + plan->configProfile +
                                 ": " + why);
        return 1;
    }

    // Clear yesterday's crash debris out of the config directory before
    // anything writes there. Every atomic commit in POM2 goes through a
    // sibling `*.pom2tmp`, and a process killed between the write and the
    // rename leaves one behind for good: the name carries the dead pid, so no
    // later run picks it up again. Nothing else ever removes them. 24 h of
    // slack so a second POM2 writing in the same directory RIGHT NOW is never
    // the file we delete. Best effort, and silent unless something went.
    if (const std::filesystem::path cfgDir = pom2::userConfigDir();
        !cfgDir.empty()) {
        if (const std::size_t swept = pom2::sweepStaleTempSiblings(cfgDir))
            pom2::log().info("POM2", "swept " + std::to_string(swept) +
                             " stale temp file(s) from " + pom2::utf8(cfgDir));
    }
#ifndef __EMSCRIPTEN__
    // A disk the quit cannot save goes to a rescue copy beside its image, or
    // here when that folder cannot take it, and the next launch says where
    // (MediaRescue.h, UnsavedMediaNotice_ImGui.cpp). Set before any card.
    {
        const std::filesystem::path unsaved = pom2::userDataDir() / "unsaved-media";
        pom2::setMediaRescueFallbackDir(pom2::utf8(unsaved));
        pom2::setMediaRescueNoticeFile(pom2::utf8(unsaved / "pending-notice.txt"));
    }
#endif

#ifndef __EMSCRIPTEN__
    pom2::absolutizeCliPaths(*plan);
#endif

#ifdef __EMSCRIPTEN__
    // Match shell.html when a host supplies no arguments: PAL Apple //c
    // booting the bundled DIX disk. An explicit preset or disk stays intact,
    // including ?preset=iie&nodisk=1 for a BASIC-only launch.
    const bool wasmPlanWasDefault =
        (plan->preset == pom2::CliPreset::Default) &&
        plan->bootDiskPath.empty();
    if (wasmPlanWasDefault) {
        plan->preset       = pom2::CliPreset::AppleIIcPAL;
        plan->bootDiskPath = "bundled_disks/DIX-fix.po";
    }
#endif

    pom2::releaseOwnConsole();
    glfwSetErrorCallback(glfw_error_callback);
    // macOS: a disk image double-clicked in Finder or dropped on the POM2
    // icon arrives as an Apple Event, not in argv and not as a window drop.
    // Hooked BEFORE glfwInit, because that is where AppKit delivers the
    // opens a launch carries (HostOpenFiles_mac.mm), and again after it as
    // the fallback. No-op on other hosts.
    pom2::installHostOpenFilesHandler();
    if (!glfwInit()) {
        pom2::reportStartupFailure("The display could not be opened.\n\n" + gLastGlfwError);
        return -1;
    }
    pom2::installHostOpenFilesHandler();

#if POM2_GL_ES
    // GLES 3.0 tier — WebGL2 in the browser, Mesa V3D on a Raspberry Pi.
    //
    // WebGL2 ≈ OpenGL ES 3.0. ImGui's OpenGL3 backend selects shader
    // source variant from the GLSL version string — desktop "#version
    // 150" produces shaders WebGL2 can't compile, so ImGui silently
    // draws nothing (CPU + audio keep running → black canvas symptom).
    // CMake forces -sUSE_WEBGL2 / MIN=MAX=2 so the actual context is
    // always WebGL2 regardless of these hints; we still set them so
    // GLFW's Emscripten port doesn't fight us. GLFW_ALPHA_BITS=0 → the
    // canvas is opaque, otherwise the page background bleeds through
    // wherever we don't draw.
    const char* glsl_version = "#version 300 es";
    glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_ES_API);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
    glfwWindowHint(GLFW_ALPHA_BITS, 0);
#  ifndef __EMSCRIPTEN__
    // NATIVE GLES (Raspberry Pi & co) must go through EGL. GLX can only hand
    // out a GLES context when the X server advertises
    // GLX_EXT_create_context_es2_profile, and V3D — the Pi's driver, the whole
    // reason this tier exists — does not. Without this hint GLFW picks GLX by
    // default on Linux and context creation fails, which looks exactly like the
    // desktop-GL failure this tier was added to avoid. Emscripten's GLFW port
    // has no such knob (and needs none), hence the guard.
    glfwWindowHint(GLFW_CONTEXT_CREATION_API, GLFW_EGL_CONTEXT_API);
#  endif
#else
    const char* glsl_version = "#version 150";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
#ifdef __APPLE__
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#endif
#endif

#ifndef __EMSCRIPTEN__
    // The window's class ties it to its launcher: StartupWMClass in
    // packaging/POM2.desktop is this same string (tools/check_window_class.sh).
    // [D] GLFW 3.4 x11_window.c:742-765, wl_window.c:938 — left unset, the
    // X11 class is the window title, which carries the version, and the
    // Wayland app id is empty.
#ifdef GLFW_X11_CLASS_NAME
    glfwWindowHintString(GLFW_X11_CLASS_NAME, "POM2");
    glfwWindowHintString(GLFW_X11_INSTANCE_NAME, "POM2");
#endif
#ifdef GLFW_WAYLAND_APP_ID      // GLFW 3.4; the build accepts 3.3
    glfwWindowHintString(GLFW_WAYLAND_APP_ID, "POM2");
#endif
#endif

    // Native keeps the curated desktop layout: Apple II Screen on the
    // left plus room for the unified Disk Library on the right. In the
    // browser this is only the size until the first fit below: the canvas
    // then takes the whole page.
    const char* kWindowTitle = "POM2 " POM2_VERSION_STRING " - Apple II Emulator";
    constexpr int kDefaultWindowWidth =
#ifdef __EMSCRIPTEN__
        1125;
#else
        1568;
#endif
    constexpr int kDefaultWindowHeight =
#ifdef __EMSCRIPTEN__
        825;
#else
        850;
#endif
    GLFWwindow* window = nullptr;
#ifdef __EMSCRIPTEN__
    // In the browser `--kiosk` is the embed mode (WASM-005, ?embed=1): the
    // chrome-free render path in the page's own canvas. A monitor here would
    // be a requestFullscreen, which a page may only make on a user gesture.
    if (false) {
#else
    if (plan->kiosk) {
#endif
        // Exclusive full-screen on the primary monitor at its current
        // video mode (no resolution change beyond what the mode dictates).
        // Copying the mode's bit depths + refresh into the hints is the
        // GLFW-recommended way to request a "windowed full screen" that
        // doesn't force a mode switch.
        GLFWmonitor* mon = glfwGetPrimaryMonitor();
        const GLFWvidmode* vm = mon ? glfwGetVideoMode(mon) : nullptr;
        if (mon && vm) {
            glfwWindowHint(GLFW_RED_BITS,     vm->redBits);
            glfwWindowHint(GLFW_GREEN_BITS,   vm->greenBits);
            glfwWindowHint(GLFW_BLUE_BITS,    vm->blueBits);
            glfwWindowHint(GLFW_REFRESH_RATE, vm->refreshRate);
            window = glfwCreateWindow(vm->width, vm->height, kWindowTitle,
                                      mon, nullptr);
            pom2::log().info("CLI", "--kiosk: full-screen " +
                std::to_string(vm->width) + "x" + std::to_string(vm->height));
        }
        if (!window) {
            pom2::log().warn("CLI",
                "--kiosk: no primary monitor / video mode — falling back "
                "to a windowed canvas");
        }
    }
    if (!window) {
        window = glfwCreateWindow(kDefaultWindowWidth, kDefaultWindowHeight,
                                  kWindowTitle, nullptr, nullptr);
#ifndef __EMSCRIPTEN__
        // The default is wider than a 1366x768 laptop: the first launch opened
        // with its right and bottom edges off the screen. Keep it inside the
        // work area, title bar included — the one rule every placement of the
        // window follows (WindowFit.h). A saved geometry is applied later
        // (MainWindow::setGlfwWindow, MainWindow_Geometry.cpp) and replaces
        // this one. The frame is read from the window, so after it exists.
        if (window) {
            pom2::WindowRect want{0, 0, kDefaultWindowWidth, kDefaultWindowHeight};
            glfwGetWindowPos(window, &want.x, &want.y);
            const pom2::WindowRect fit = pom2::fitWindowToMonitors(window, want);
            if (fit != want) {
                glfwSetWindowSize(window, fit.w, fit.h);
                glfwSetWindowPos(window, fit.x, fit.y);
            }
        }
#endif
    }
    if (!window) {
        // A PC with no graphics driver, or a remote or virtual one, has no
        // OpenGL 3.2. POM2 used to exit there without a word.
        pom2::reportStartupFailure(
            "This computer did not give POM2 an OpenGL window.\n\n"
#if POM2_GL_ES
            "POM2 needs OpenGL ES 3.0. "
#else
            "POM2 needs OpenGL 3.2. "
#endif
            "Installing the graphics driver of the card's maker usually "
            "brings it; a remote desktop or a virtual machine may not have it."
            "\n\n" + gLastGlfwError);
        glfwTerminate();
        return -1;
    }
#ifdef __EMSCRIPTEN__
    // The canvas fills the browser page (wasm/shell.html), and the GLFW
    // window — so ImGui's main viewport and the DockSpace over it — follows
    // its CSS size: a wider browser window is width the panels can dock
    // into. It used to stay 1125x825 and the page letterboxed it, leaving
    // black bars nothing could use. Not GLFW_SCALE_TO_MONITOR: the backing
    // store stays in CSS pixels, as it was.
    {
        auto fitCanvas = [](int, const EmscriptenUiEvent*, void* w) -> EM_BOOL {
            double cssW = 0.0, cssH = 0.0;
            emscripten_get_element_css_size("#canvas", &cssW, &cssH);
            if (cssW >= 1.0 && cssH >= 1.0)
                glfwSetWindowSize(static_cast<GLFWwindow*>(w),
                                  static_cast<int>(cssW), static_cast<int>(cssH));
            return EM_FALSE;
        };
        fitCanvas(0, nullptr, window);
        emscripten_set_resize_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, window,
                                       false, fitCanvas);
    }
#endif
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO(); (void)io;

    // Docking. POM2 ships ~33 free-floating panels; without docking they pile
    // up on top of each other and of the Apple II screen, and the user spends
    // the session dragging windows out of the way. `MainWindow::render()`
    // hosts a DockSpace over the viewport work area and seeds a curated
    // default layout the first time (see applyDockLayout).
    //
    // Multi-viewport is deliberately NOT enabled: it would move panels into
    // separate OS windows, which means per-viewport GL contexts and a
    // different render loop. Docking alone is the part that pays here.
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    // Dock by dragging a tab/title bar as usual — no modifier. The screen
    // window's own NoMove flag keeps it from being dragged out by accident.
    io.ConfigDockingWithShift = false;
    // Leave `ConfigDpiScaleFonts` off: it would silently overwrite
    // `style.FontScaleDpi`, which Pom2Theme owns (monitor scale × user zoom).
    // Two writers on one field is how the zoom control would start fighting
    // the monitor scale.
    io.ConfigDpiScaleFonts     = false;
    io.ConfigDpiScaleViewports = false;
    // Note: ImGui's global `ConfigWindowsMoveFromTitleBarOnly` would be
    // the obvious knob to make the Apple II Screen content-area click-
    // through, but the user wants only THAT window restricted (others
    // keep the comfort of drag-from-anywhere). We instead apply
    // `ImGuiWindowFlags_NoMove` to the Apple II Screen and roll our
    // own title-bar drag inside `MainWindow::renderScreenWindow`.
    // Persist ImGui window positions / sizes / docking state to
    // userConfigDir()/imgui.ini, beside the normal state.cfg. MainWindow
    // seeds the initial docking layout; subsequent launches restore the
    // user's placement. With no configuration directory, use
    // $HOME/.pom2_imgui.ini, or cwd imgui.ini when HOME is absent.
    // Kiosk keeps a deterministic startup layout and must not restore or
    // overwrite the user's desktop window placement. WASM used to be lumped
    // in with it for the same reason — but "deterministic" there meant "the
    // browser build cannot remember anything", which is the bug, not the
    // policy. It now persists like the desktop, into the IDBFS mount; a
    // visitor who drags the panels into a mess still has View → Layout to
    // get back to a curated one.
    static std::string iniPath;
    if (plan->kiosk) {
        io.IniFilename = nullptr;
    } else {
        namespace fs = std::filesystem;
        // Same directory as state.cfg, from the same function — the copy of
        // the platform dance that used to live here drifted from Settings's
        // under Emscripten, which is how the browser build ended up writing
        // its layout to a filesystem that does not survive a reload.
        if (const fs::path dir = pom2::userConfigDir(); !dir.empty()) {
            iniPath = pom2::utf8(dir / "imgui.ini");
            // Up to v0.8.5 this file lived at ~/.config/POM2/imgui.ini on
            // every Unix (macOS included) and in the launch directory on
            // Windows, while state.cfg already used the per-platform
            // directory. Moving it under userConfigDir() would have left
            // every existing user's dock layout behind, with nothing to
            // re-seed it (ui_dock_seeded stays true in state.cfg) — every
            // panel floating on the first launch after upgrade. Carry the
            // old file over, once, when the new place is empty.
            std::error_code ec;
            if (!fs::exists(pom2::fsPath(iniPath), ec)) {
                std::vector<fs::path> legacy;
#if defined(_WIN32)
                legacy.emplace_back("imgui.ini");
#else
                if (const fs::path home = pom2::envPath("HOME"); !home.empty())
                    legacy.emplace_back(home / ".config" / "POM2" / "imgui.ini");
#endif
                for (const fs::path& old : legacy) {
                    if (pom2::utf8(old) == iniPath || !fs::exists(old, ec)) continue;
                    if (fs::copy_file(old, pom2::fsPath(iniPath), ec) && !ec) {
                        pom2::log().info("UI", "Migrated ImGui layout from " +
                                         pom2::utf8(old) + " to " + iniPath);
                        break;
                    }
                }
            }
        } else if (const fs::path home = pom2::envPath("HOME"); !home.empty()) {
            iniPath = pom2::utf8(home / ".pom2_imgui.ini");
        } else {
            iniPath = "imgui.ini";
        }
#ifdef __EMSCRIPTEN__
        // Manual ini handling in the browser. Not a style preference: with
        // `IniFilename` set, ImGui writes the file from inside NewFrame and
        // tells nobody, and a write to the IDBFS mount that nobody hears
        // about is a write that never reaches IndexedDB (PersistentFs.h).
        // Driving load and save ourselves gives us the one thing the
        // automatic path withholds — the moment the file changed.
        io.IniFilename = nullptr;
#else
        // The desktop drives it too (saveImguiIni): ImGui's own writer is a
        // plain fopen("wt") every 5 s, and a kill or a power loss during it
        // left an empty or torn layout; two windows on one config directory
        // interleaved their writes (bug hunt 2026-12-09). Written through
        // the atomic commit every other config file uses.
        io.IniFilename = nullptr;
#endif
        // The layout is read HERE, on every host, through the window renames
        // (UserLayouts.h renameLegacyWindows): a window POM2 has renamed keeps
        // the place its old name had. ImGui does not read the file again once
        // settings were loaded from memory, and IniFilename is null on every host: POM2 writes the file itself (saveImguiIni on the desktop, SaveIniSettingsToDisk in the browser loop).
        {
            std::error_code ec;
            if (std::filesystem::exists(pom2::fsPath(iniPath), ec) && !ec) {
                std::ifstream in(pom2::fsPath(iniPath), std::ios::binary);
                std::ostringstream text;
                text << in.rdbuf();
                // A dock tree cut short would crash ImGui here, at every launch.
                const std::string ini = pom2::layouts::dropDamagedDocking(
                    pom2::layouts::renameLegacyWindows(text.str()));
                if (!ini.empty()) ImGui::LoadIniSettingsFromMemory(ini.data(), ini.size());
            }
        }
    }
    // POM2's own style, replacing bare StyleColorsDark(). The headline change
    // is that every window background is opaque — the stock dark theme's 0.94
    // alpha made panels unreadable over a running HGR game.
    //
    // Applied here at 1:1 so the font-loading code below sees a valid style;
    // the real scale (monitor DPI × the user's persisted zoom) is applied by
    // `mainWindow.setDpiScale()` once the GLFW backend is initialised — the
    // content-scale query below needs it.
    pom2::applyTheme(pom2::UiAccent::Amber, 1.0f, 1.0f);

    // Report the caps-lock *lock* state (not the key press) in the modifier
    // bits of every key event, so the status bar can warn about it. Without
    // this GLFW only ever sets GLFW_MOD_CAPS_LOCK while the key is held.
    // Guarded: the mode is GLFW 3.3+, and Emscripten's GLFW port does not
    // define it — the browser never reports lock state anyway, so the badge
    // simply stays hidden there.
#ifdef GLFW_LOCK_KEY_MODS
    glfwSetInputMode(window, GLFW_LOCK_KEY_MODS, GLFW_TRUE);
#endif

    // The UI fonts — DejaVu Sans with Latin-1 + punctuation, the FontAwesome
    // icons merged into it, DejaVu Sans Mono for the debugger's columns
    // (UiFonts.cpp, shared with the probes that screenshot POM2's windows).
    pom2::setMonoFont(pom2::loadUiFonts(io));

    ImGui_ImplGlfw_InitForOpenGL(window, true);
#ifdef __EMSCRIPTEN__
    // The Emscripten GLFW port doesn't feed wheel events to ImGui, so
    // io.MouseWheel stayed 0 in the browser (3D voxel zoom did nothing).
    // Register a DOM wheel handler that feeds ImGui directly, with the same
    // delta scaling as ImGui's own backend handler. We do this surgically
    // rather than ImGui_ImplGlfw_InstallEmscriptenCallbacks() so its canvas-
    // resize / fullscreen hooks don't fight wasm/shell.html's own sizing.
    emscripten_set_wheel_callback("#canvas", nullptr, false,
        [](int, const EmscriptenWheelEvent* e, void*) -> EM_BOOL {
            // A wheel with ctrlKey is a trackpad PINCH in Chrome / Firefox /
            // Edge (no Ctrl key event comes with it), or a real Ctrl+wheel:
            // a zoom either way, never a scroll (PinchZoom.h). Returning
            // true also stops the browser zooming the whole page.
            if (e->mouse.ctrlKey) {
                pom2::pinch::router().push(
                    pom2::pinch::domCtrlWheelToLog(e->deltaY, static_cast<int>(e->deltaMode)));
                return EM_TRUE;
            }
            const float m = (e->deltaMode == DOM_DELTA_PIXEL) ? 1.0f / 100.0f
                          : (e->deltaMode == DOM_DELTA_LINE)  ? 1.0f / 3.0f
                          : 80.0f;
            ImGui::GetIO().AddMouseWheelEvent(
                static_cast<float>(e->deltaX) * -m,
                static_cast<float>(e->deltaY) * -m);
            return EM_TRUE;
        });
#endif
    ImGui_ImplOpenGL3_Init(glsl_version);
    // Two-finger pinch zoom: the macOS magnify monitor, the Windows window
    // procedure (chained AFTER ImGui's backend hooked its own), nothing on
    // Linux or in the browser (PinchZoomHost.h).
    pom2::installPinchZoomSources(window);

    // ── A boot disk that lives on a TNFS server ──────────────────────────
    // `POM2 tnfs://host/path/image.po` pulls the image into a local cache and
    // then becomes an ordinary positional disk — so classifyDiskForSlot picks
    // the drive, the two-phase mount moves it in off the state mutex, and
    // writes land on the local copy. TNFS is served read-only here, and a
    // local copy is the only honest place for a write to go.
    //
    // Done HERE, before the window loop rather than inside the boot
    // countdown: the fetch is seconds of blocking network I/O, and the boot
    // countdown runs between frames on the UI thread.
    //
    // The `tnfs://` scheme is REQUIRED for the positional. parseTnfsUrl also
    // accepts a bare host/path — convenient in a text field — but a bare
    // `disks/foo.po` is a relative filename, and the positional argument
    // cannot be allowed to guess between the two.
    {
        std::string lower = plan->bootDiskPath;
        for (char& ch : lower)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (lower.rfind("tnfs://", 0) == 0) {
            pom2::Settings settingsForPaths;
            const std::filesystem::path store(pom2::fsPath(settingsForPaths.getStorePath()));
            const std::filesystem::path cache =
                (store.has_parent_path() ? store.parent_path()
                                         : std::filesystem::path("."))
                / "tnfs_cache";
            // Ctrl+C is the ONLY user interface that exists at this point —
            // the fetch runs before the window loop, so there is no button to
            // press and no frame being painted. Wire it to the limits' abort
            // flag: the transfer checks it between chunks, gives up with a
            // message naming how far it got, and the machine still comes up.
            // Without this, SIGINT during a fetch killed the process outright.
            //
            // The handler writes one atomic<bool>; it is lock-free on every
            // platform POM2 builds for, which is what makes it legal from a
            // signal handler (a lock-free atomic is async-signal-safe).
            static_assert(std::atomic<bool>::is_always_lock_free,
                          "the TNFS abort flag is set from a signal handler");
            g_tnfsAbort.store(false);
            const auto previousSigint = std::signal(SIGINT, [](int sig) {
                // A SECOND Ctrl+C is the user telling us the first one did
                // not work. Nothing in a fetch is interruptible faster than
                // one per-request timeout, so rather than appear to swallow
                // the interrupt, restore the default disposition and re-raise:
                // the process then dies the way the terminal expects.
                // `signal` and `raise` are both async-signal-safe.
                if (g_tnfsAbort.exchange(true)) {
                    std::signal(sig, SIG_DFL);
                    std::raise(sig);
                }
            });
            pom2::TnfsFetchLimits limits;
            limits.openLegacySave = plan->tnfsOpenLegacy;
            limits.abort = &g_tnfsAbort;
            const auto got = pom2::tnfsFetchImage(plan->bootDiskPath,
                                                  pom2::utf8(cache), limits);
            if (previousSigint != SIG_ERR) std::signal(SIGINT, previousSigint);
            if (got.ok) {
                plan->bootDiskPath = got.localPath;
            } else {
                // Same shape as a positional disk that will not mount: say so
                // and carry on to a usable machine, rather than exiting and
                // leaving the user with no way to look at anything.
                pom2::log().error("CLI", "TNFS: " + got.error);
                plan->bootDiskPath.clear();
            }
        }
    }

    // An http(s) URL, a .zip, a .7z or a .gz: its local image (MediaSource.h), like
    // the TNFS fetch above — before the window, the lock or the classifier.
    // Before the window means before the drives remembered from the last
    // session are mounted, so nothing tells this resolve which cache files
    // they hold: it leaves an older POM2's copies where they stand (one of
    // them may be what drive 2 is about to restore) and a later open in the
    // app moves them.
    if (!plan->bootDiskPath.empty() && pom2::needsMediaResolve(plan->bootDiskPath)) {
        const auto got = pom2::resolveMediaSource(plan->bootDiskPath, pom2::mediaCacheDir(), nullptr,
                                                  pom2::OlderCacheCopies::Leave);
        if (got.ok) {
            pom2::log().info("CLI", plan->bootDiskPath + ": " + got.note + " -> " + got.localPath);
            plan->bootDiskPath = got.localPath;
        } else {
            pom2::log().error("CLI", got.error);
            plan->bootDiskPath.clear();
        }
    }

    // A positional path that simply is not there used to reach the classifier
    // and come back as "unrecognised disk image (extension/size)" — which
    // sends the user checking the format of a file they mistyped the name of.
    // Say what actually happened, before anything looks at the extension.
    if (!plan->bootDiskPath.empty()) {
        std::error_code existEc;
        if (!std::filesystem::exists(pom2::fsPath(plan->bootDiskPath), existEc)) {
            pom2::log().error("CLI", "file not found: " + plan->bootDiskPath);
            plan->bootDiskPath.clear();
        }
    }
    // A session brings its own disks and the actions run after the positional
    // boot, so the disk named here boots and is then replaced: allowed, said.
    if (!plan->bootDiskPath.empty())
        for (const auto& action : plan->deferredActions)
            if (action.kind == pom2::CliAction::Kind::SessionLoad) {
                pom2::log().warn("CLI", "--session-load replaces " + plan->bootDiskPath +
                                 " with the session's own disks; write --mount sNdM:<image> after "
                                 "--session-load to put it in the restored machine");
                break;
            }

    // Heap-owned, not a plain local, so its lifetime can END BEFORE the GL /
    // GLFW / ImGui teardown at the bottom of main(). ~MainWindow deletes GPU
    // objects — the About and keyboard textures, the paint/sprite editors'
    // textures, and (through its members) Voxel3DRenderer's FBO + program.
    // As a local it was destroyed after glfwTerminate(), i.e. every one of
    // those glDelete* calls hit a context that no longer existed: undefined
    // behaviour, and a driver-dependent crash at exit. See the `reset()`
    // next to captureWindowGeometryNow() below.
    auto mainWindowOwner = std::make_unique<MainWindow>(plan->forceIIPlus);
    MainWindow& mainWindow = *mainWindowOwner;
    if (plan->forceIIPlus) {
        pom2::log().info("CLI", "--ii-plus: ignoring apple2e.rom, booting as II+");
    }
    // Kiosk flag FIRST: setGlfwWindow restores the persisted windowed
    // geometry, and doing that to the exclusive full-screen window this
    // path already created would trigger a video MODE SWITCH to the old
    // window's size (GLFW: glfwSetWindowSize on a full-screen window
    // changes its desired video mode). The flag makes setGlfwWindow skip
    // the restore.
    mainWindow.setKioskMode(plan->kiosk);
    // Hand the GLFW window to MainWindow BEFORE any applyProfile() call so
    // the profile-driven title update (step 13 in applyProfile) sees a
    // valid handle even when --preset triggers the switch.
    // FujiNet relay, armed BEFORE the machine boots so the autostart slot
    // scan finds a FujiNet on its first pass rather than falling through to
    // the Disk II and needing a manual reboot.
    if (plan->fujiNet != pom2::CliPlan::FujiNetTransport::None) {
        std::string err;
        const bool serial = plan->fujiNet == pom2::CliPlan::FujiNetTransport::Serial;
        const bool presetHasNoSlots =
            plan->preset == pom2::CliPreset::AppleIIc ||
            plan->preset == pom2::CliPreset::AppleIIcPlus ||
            plan->preset == pom2::CliPreset::AppleIIcPAL;
        // `slot` is in/out: without an explicit --fujinet-slot it may be
        // relocated to the first free slot, and the log line must name the one
        // actually used. MainWindow remembers the request, so a `--preset`
        // rebuild below re-plugs the card instead of destroying it.
        int slot = plan->fujiNetSlot;
        if (presetHasNoSlots) {
            pom2::log().error("CLI", "--fujinet: the selected //c-class "
                                      "profile has no physical expansion slots");
        } else if (plan->preset != pom2::CliPreset::Default) {
            // The live machine may still be a saved //c. Plugging now
            // refuses, leaves cliFujiNetSlot_ at 0, and applyProfile
            // below never installs the card on the slotted machine the
            // user asked for (hunt #21). Remember the request; step 7
            // of applyProfile plugs it on the new bus (and relocates
            // if slot 7 holds the Chat Mauve).
            mainWindow.rememberCliFujiNet(slot, plan->fujiNetSlotExplicit,
                                          serial, plan->fujiNetSerialPath,
                                          plan->fujiNetPort);
            pom2::log().info("CLI", "FujiNet will occupy slot " +
                                        std::to_string(slot) +
                                        " after --preset" +
                                        (serial ? " (serial)" : " (TCP :" +
                                            std::to_string(plan->fujiNetPort) + ")"));
        } else if (mainWindow.plugFujiNetFromCli(slot, plan->fujiNetSlotExplicit,
                                          serial, plan->fujiNetSerialPath,
                                          plan->fujiNetPort, err)) {
            pom2::log().info("CLI", "FujiNet card in slot " +
                                        std::to_string(slot) +
                                        (serial ? " (serial)" : " (TCP :" +
                                            std::to_string(plan->fujiNetPort) + ")"));
        } else {
            pom2::log().error("CLI", "--fujinet: " + err);
        }
    }

    mainWindow.setGlfwWindow(window);
    // Re-applies the theme with the settings-restored accent + user zoom on
    // top of the monitor scale. The ctor can't do it: it loads `state.cfg`
    // but has no way to know the display's content scale.
    //
    // Use the BACKEND's helper, not `glfwGetWindowContentScale` directly.
    // They differ exactly where it matters: on macOS, Wayland, Emscripten and
    // Android the framebuffer is already larger than the window, so ImGui's
    // DisplayFramebufferScale path handles HiDPI and the helper returns 1.0f.
    // Querying GLFW ourselves would report 2.0 there and scale the UI twice.
    // It also preserves the 0.0 that virtual/accessibility monitors report
    // (imgui #7902) — `setDpiScale` clamps that back to 1.
    mainWindow.setDpiScale(ImGui_ImplGlfw_GetContentScaleForWindow(window));
    // (setKioskMode already ran above, before setGlfwWindow — see there.)
#ifdef __EMSCRIPTEN__
    mainWindow.setBrowserResetBootImage(plan->bootDiskPath);
#endif
    // CLI --preset selection (must come AFTER MainWindow's legacy boot so
    // it overrides via the full cold-reset path applyProfile uses).
    if (plan->preset != pom2::CliPreset::Default) {
        pom2::SystemProfile sp = pom2::SystemProfile::AppleIIPlus;
        switch (plan->preset) {
            case pom2::CliPreset::AppleII:      sp = pom2::SystemProfile::AppleII;      break;
            case pom2::CliPreset::AppleIIPlus:  sp = pom2::SystemProfile::AppleIIPlus;  break;
            case pom2::CliPreset::AppleIIeUnenhanced:
                                                sp = pom2::SystemProfile::AppleIIeUnenhanced; break;
            case pom2::CliPreset::AppleIIe:     sp = pom2::SystemProfile::AppleIIe;     break;
            case pom2::CliPreset::AppleIIc:     sp = pom2::SystemProfile::AppleIIc;     break;
            case pom2::CliPreset::AppleIIcPlus: sp = pom2::SystemProfile::AppleIIcPlus; break;
            case pom2::CliPreset::AppleIIePAL:  sp = pom2::SystemProfile::AppleIIePAL;  break;
            case pom2::CliPreset::AppleIIcPAL:  sp = pom2::SystemProfile::AppleIIcPAL;  break;
            case pom2::CliPreset::AppleIIeUnenhancedPAL:
                                sp = pom2::SystemProfile::AppleIIeUnenhancedPAL; break;
            case pom2::CliPreset::Default: break;
        }
        mainWindow.setLaunchProfile(sp);
        // A `--slot` override may still free the --fujinet slot: the
        // preset's rebuild only reports it taken (MainWindow_SlotConfig.cpp).
        mainWindow.setCliSlotOverridesPending(!plan->slotCards.empty());
        mainWindow.applyProfile(sp);
    }
    // --slot N=KEY: after the profile, so the key lands in that profile's
    // slot map; each one is a Slot Config Apply (rebuild + cold boot).
    // In rounds, until a round takes none: a flag refused because a card it
    // moves is still in the slot a LATER flag empties (`--slot 4=grappler
    // --slot 1=empty`) is tried again once that one ran, so the result does
    // not depend on the order the flags were written in (bug hunt
    // 2026-12-17: that order left no Grappler at all, and saved it so).
    {
        std::vector<std::pair<int, std::string>> pending(plan->slotCards.begin(),
                                                         plan->slotCards.end());
        std::vector<std::string> errors(pending.size());
        std::vector<bool> done(pending.size(), false);
        for (bool progress = true; progress;) {
            progress = false;
            for (std::size_t i = 0; i < pending.size(); ++i) {
                if (done[i]) continue;
                const auto& [slot, key] = pending[i];
                errors[i].clear();
                if (!mainWindow.setSlotCardFromCli(slot, key, errors[i])) continue;
                done[i] = progress = true;
                pom2::log().info("CLI", "--slot " + std::to_string(slot) + "=" +
                                 (key.empty() ? "empty" : key));
            }
        }
        for (std::size_t i = 0; i < pending.size(); ++i)
            if (!done[i])
                pom2::log().error("CLI", "--slot " + std::to_string(pending[i].first) +
                                  ": " + errors[i]);
    }
    // The verdict the preset's rebuild deferred: was the --fujinet card
    // plugged once every --slot override ran? (Before 2026-12-04 the rebuild
    // warned "not restored" and the next --slot rebuild then plugged it.)
    mainWindow.setCliSlotOverridesPending(false);
    if (plan->preset != pom2::CliPreset::Default && !plan->slotCards.empty() &&
        plan->fujiNet != pom2::CliPlan::FujiNetTransport::None &&
        plan->preset != pom2::CliPreset::AppleIIc &&          // refused above
        plan->preset != pom2::CliPreset::AppleIIcPlus &&
        plan->preset != pom2::CliPreset::AppleIIcPAL) {
        bool plugged = false;
        {
            auto st = mainWindow.emul().lockState();
            for (int s = 1; s <= 7 && !plugged; ++s)
                plugged = dynamic_cast<pom2::FujiNetCard*>(
                              st.memory().slotBus().peripheral(s)) != nullptr;
        }
        if (!plugged)
            pom2::log().warn("CLI", "--fujinet: slot " + std::to_string(plan->fujiNetSlot) +
                                        " is still taken after the --slot overrides "
                                        "— card not plugged");
    }
    // --printer-port N:k=v,...: on the cards the rebuild above left in place.
    for (const auto& spec : plan->printerPortSpecs) {
        int slot = 0;
        std::string options, err;
        bool ok = pom2::parsePrinterPortSpec(spec, slot, options, err);
        if (ok) {
            auto st = mainWindow.emul().lockState();
            ok = pom2::applyPrinterPortOptions(st.memory().slotBus(), slot,
                                               options, err);
        }
        if (ok) pom2::log().info("CLI", "--printer-port " + spec);
        else    pom2::log().error("CLI", "--printer-port " + spec + ": " + err);
    }
    glfwSetWindowUserPointer(window, &mainWindow);
    glfwSetCharCallback(window, glfw_char_callback);
    glfwSetKeyCallback (window, glfw_key_callback);
    glfwSetCursorPosCallback  (window, glfw_cursor_pos_callback);
    glfwSetMouseButtonCallback(window, glfw_mouse_button_callback);
    glfwSetWindowFocusCallback(window, glfw_window_focus_callback);
    glfwSetDropCallback       (window, glfw_drop_callback);
#ifdef __EMSCRIPTEN__
    // emscripten's libglfw.js stores the focus callback and never calls it,
    // so onWindowFocus — held keys AND a held mouse button released — never
    // ran in the browser (bug hunt 2026-11-07). The page's blur does it.
    emscripten_set_blur_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, window, false,
        [](int, const EmscriptenFocusEvent*, void* user) -> EM_BOOL {
            auto* w = static_cast<GLFWwindow*>(user);
            if (auto* mw = static_cast<MainWindow*>(glfwGetWindowUserPointer(w)))
                mw->onWindowFocus(false);
            gRightAltHeld = false;
            holdRightAlt(false);
            return EM_FALSE;
        });
    // …and the page's focus takes it back: without it one Alt-Tab left the
    // keyboard joystick and the velocity paddles dead until a reload.
    emscripten_set_focus_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, window, false,
        [](int, const EmscriptenFocusEvent*, void* user) -> EM_BOOL {
            auto* w = static_cast<GLFWwindow*>(user);
            if (auto* mw = static_cast<MainWindow*>(glfwGetWindowUserPointer(w)))
                mw->onWindowFocus(true);
            return EM_FALSE;
        });
    // Esc takes the pointer back without telling anyone else.
    emscripten_set_pointerlockchange_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, window, false,
        [](int, const EmscriptenPointerlockChangeEvent* e, void* user) -> EM_BOOL {
            auto* w = static_cast<GLFWwindow*>(user);
            auto* mw = static_cast<MainWindow*>(glfwGetWindowUserPointer(w));
            if (mw && e && !e->isActive) mw->setMouseGrab(false);
            return EM_FALSE;
        });
    // Refused: without this the menus stayed dead, the mouse held by nobody.
    emscripten_set_pointerlockerror_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, window, false,
        [](int, const void*, void* user) -> EM_BOOL {
            auto* w = static_cast<GLFWwindow*>(user);
            if (auto* mw = static_cast<MainWindow*>(glfwGetWindowUserPointer(w))) mw->setMouseGrab(false);
            return EM_FALSE;
        });
#endif

    // ─── Phase B: apply boot-time overrides on the live emulator ─────────
    // `--speed` and `--cpu-max` set the same knob. Applied in THIS order
    // regardless of the order they were typed, so `--speed N` always wins —
    // it is the specific request, `--cpu-max` the blanket one. Say so when
    // both are present rather than letting one silently evaporate.
    if (!plan->configProfile.empty() && plan->preset == pom2::CliPreset::Default)
        mainWindow.restoreConfigProfileSpeed();
    if (plan->watchDisks) mainWindow.watchRebuiltDisksForThisRun();
    if (plan->cpuMax) {
        mainWindow.emul().setCyclesPerFrame(1'000'000);
        pom2::log().info("CLI", "--cpu-max: emulator running flat-out");
    }
    if (plan->executionSpeed) {
        mainWindow.emul().setCyclesPerFrame(*plan->executionSpeed);
        if (plan->cpuMax)
            pom2::log().warn("CLI", "--speed overrides --cpu-max (both given)");
    }
    if (plan->cpuMax || plan->executionSpeed || plan->preset != pom2::CliPreset::Default)
        mainWindow.noteCliSpeedOverride(mainWindow.emul().getBaseCyclesPerFrame());
    bool aiClientMayCome = false;
    if (plan->aiControl) {
        std::string err;
        aiClientMayCome = mainWindow.startAiControlFromCli(
            static_cast<unsigned short>(plan->aiControlPort), err);
        if (!aiClientMayCome) {
            pom2::log().error("CLI", "--ai-control: " + err);
        }
    }
    if (plan->displayMode != pom2::CliDisplayMode::NoHint) {
        Apple2Display::HiResMode m = Apple2Display::HiResMode::ColorNTSC;
        const char* label = "ntsc";
        switch (plan->displayMode) {
            case pom2::CliDisplayMode::ColorNTSC:
                m = Apple2Display::HiResMode::ColorNTSC;    label = "ntsc";        break;
            case pom2::CliDisplayMode::ChatMauveRGB:
                m = Apple2Display::HiResMode::ChatMauveRGB; label = "chatmauve";   break;
            case pom2::CliDisplayMode::MonoWhite:
                m = Apple2Display::HiResMode::MonoWhite;    label = "mono-white";  break;
            case pom2::CliDisplayMode::MonoGreen:
                m = Apple2Display::HiResMode::MonoGreen;    label = "mono-green";  break;
            case pom2::CliDisplayMode::MonoAmber:
                m = Apple2Display::HiResMode::MonoAmber;    label = "mono-amber";  break;
            case pom2::CliDisplayMode::NoHint: break;
        }
        mainWindow.displayRef().setHiResModeSynced(m);   // --ai-control may already serve /screen
        pom2::log().info("CLI", std::string("--display ") + label);
    }
    // With no ROM, the flags below and every later launch action wait for one:
    // its arrival replaces the machine they are for. A session or a recording
    // brings its own; an --ai-control client drives the one it gets, and may
    // bring its program (tests/windows_launch_test.ps1 does).
    const bool ownMachine = aiClientMayCome ||
        pom2::fsPath(plan->bootDiskPath).extension() == ".pom2rec" ||
        std::any_of(plan->deferredActions.begin(), plan->deferredActions.end(), [](const pom2::CliAction& a) {
            return a.kind == pom2::CliAction::Kind::SessionLoad; });
    const bool waitsForRom = !mainWindow.hasSystemRom() && !ownMachine;
    if (!mainWindow.hasSystemRom() && aiClientMayCome)
        pom2::log().warn("CLI", "--ai-control with no ROM: the command line acts now, and a ROM "
                                "that arrives later starts the machine afresh");
    auto machineFlags = [&] {
    if (plan->rgbCardInvertBit7.has_value()) {
        const bool v = *plan->rgbCardInvertBit7;
        const bool applied = mainWindow.setChatMauveInvertBit7(v);
        pom2::log().info("CLI",
            std::string("--rgb-card-invert-bit7=") + (v ? "on" : "off")
            + (applied ? "" : " (no card plugged at boot)"));
    }
    if (!plan->initialTapePath.empty()) {
        if (mainWindow.emul().loadTape(plan->initialTapePath)) {
            pom2::log().info("CLI", "--tape loaded: " + plan->initialTapePath);
            if (plan->initialTapeAutoPlay) mainWindow.emul().playTape();
        } else {
            pom2::log().warn("CLI", "--tape failed: " +
                mainWindow.emul().cassette().getLastError());
        }
    }
    auto mount35Cli = [&](int idx, const std::string& path, const char* flag) {
        if (path.empty()) return;
        // Documented contract: --35-disk1/2 drive the //c+ on-board Sony 3.5"
        // hub, which only exists on the //c+ profile. On any other profile
        // mount35() would silently write into a hub the machine can't read,
        // so warn and ignore (CliDispatcher.h). Slot SmartPort 3.5" cards on
        // //e/II+ are mounted through the GUI/Library, not this flag.
        if (mainWindow.currentProfile() != pom2::SystemProfile::AppleIIcPlus) {
            pom2::log().warn("CLI", std::string(flag) +
                " ignored: 3.5\" disks require the //c+ profile (--preset iic+)");
            return;
        }
        std::string error;
        if (mainWindow.mountOnboard35(idx, path, error)) {
            pom2::log().info("CLI", std::string(flag) + " mounted: " + path);
        } else {
            pom2::log().warn("CLI",
                std::string(flag) + " failed: " + error);
        }
    };
    mount35Cli(0, plan->disk35Internal, "--35-disk1");
    mount35Cli(1, plan->disk35External, "--35-disk2");
    mount35Cli(2, plan->disk35ExternalSecond, "--35-disk3");
    };
    if (!waitsForRom) machineFlags();

    // --symbols / --source-map / --break: the Debugger's files, loaded here on
    // the thread that draws it (its tables are not shared with the CLI
    // thread), and its window opened when a breakpoint is asked for. A file
    // that does not load is a warning: the machine and the actions go on.
    {
        bool wantsBreak = false;
        for (const auto& a : plan->deferredActions)
            wantsBreak = wantsBreak || a.kind == pom2::CliAction::Kind::Break ||
                         a.kind == pom2::CliAction::Kind::Stop;   // stopped: show where
        if (!plan->symbolsPath.empty() || !plan->sourceMapPath.empty() || wantsBreak) {
            std::string error;
            if (mainWindow.prepareDebuggerFromCli(plan->symbolsPath, plan->sourceMapPath,
                                                  wantsBreak, error))
                pom2::log().info("CLI", "debugger files loaded");
            else
                pom2::log().warn("CLI", error);
        }
    }

    if (waitsForRom && (!plan->deferredActions.empty() || !plan->prodosFolderPath.empty() || !plan->mounts.empty()))
        pom2::log().info("CLI", "no Apple II ROM is installed: the command line's actions wait for one");

    // ─── Phase C deferred actions: kick off in a background thread that
    // sleeps briefly (let the worker thread + first render frame land)
    // then runs every action in order. The thread is TRACKED (not
    // detached) so we can join before MainWindow goes out of scope —
    // otherwise a fast-quit user could close the window in <250 ms and
    // the lambda would dereference a destroyed EmulationController. The
    // `deferredCancelled` flag lets fast-quit skip the actions entirely
    // (sleep loop polls it every 10 ms) so shutdown stays snappy.
    std::atomic<bool>  deferredCancelled{false};
    // Ordering gate vs the positional-disk boot below. The deferred
    // actions (--run / --paste / --step …) are meant to act on the BOOTED
    // machine, but the two used to be paced independently: this thread
    // slept a fixed 250 ms while the boot fired on a frame countdown, so
    // the order flipped with the monitor's refresh rate (30 frames is
    // ~500 ms at 60 Hz but ~208 ms at 144 Hz — the actions then ran
    // against a machine the boot was about to reset out from under them).
    // Pre-set when there is no positional disk, so the no-disk path keeps
    // its old timing exactly.
    // "No positional disk" is not enough: --prodos-folder, --blank-disk and
    // --mount run in the same frame-30 step (cliBootCountdown below), and
    // left ungated they landed AFTER a --session-load at 60 Hz (frame 30 is
    // ~500 ms, the actions start at 250 ms) and before it at 144 Hz — a
    // --mount then replaced the session's restored disk, or was replaced by
    // it, depending on the monitor. The same four conditions as the countdown.
    std::atomic<bool>  bootDiskSettled{plan->bootDiskPath.empty() &&
                                       plan->prodosFolderPath.empty() &&
                                       plan->blankDiskPath.empty() &&
                                       plan->mounts.empty()};
    std::atomic<bool>  romReady{!waitsForRom};
#ifndef __EMSCRIPTEN__
    std::thread        deferredThread;
    if (!plan->deferredActions.empty()) {
        // These actions drive the machine (--load, --run, --step, tapes):
        // it starts now, not after the window's first quiet frames.
        mainWindow.powerOnNow();
        // guardedThread, not a bare std::thread: an exception escaping a
        // thread callable calls std::terminate() — the process dies with no
        // log line. The barrier used to wrap only runDeferredActions, leaving
        // the two wait loops above it (and the lambda's own captures)
        // unguarded. CLAUDE.md § Every long-lived thread wears an exception
        // barrier.
        deferredThread = pom2::guardedThread("CLI",
            [actions = plan->deferredActions,
             emu     = &mainWindow.emul(),
             booted  = &bootDiskSettled,
             ready   = &romReady,
             cancel  = &deferredCancelled] {
                // No bound: the user may take minutes to find a ROM.
                while (!ready->load(std::memory_order_acquire)) {
                    if (cancel->load(std::memory_order_acquire)) return;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                for (int i = 0; i < 25; ++i) {
                    if (cancel->load(std::memory_order_acquire)) return;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                // Then wait for the positional-disk boot to land (bounded:
                // ~5 s, well past the 30-frame countdown at any refresh
                // rate, so a failed/absent boot can't wedge the actions).
                for (int i = 0; i < 500 &&
                                !booted->load(std::memory_order_acquire); ++i) {
                    if (cancel->load(std::memory_order_acquire)) return;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                if (cancel->load(std::memory_order_acquire)) return;
                // Deferred actions touch user-named files, so an I/O or alloc
                // failure must not crash the whole emulator — the barrier is
                // the guardedThread above.
                pom2::runDeferredActions(actions, *emu);
            });
    }
#endif

    // Optional auto-boot path for capturing traces / repro headless-ish.
    // POM2_AUTO_BOOT_HDV=<N>  → after N seconds (default 1), call
    //                          bootHdvImage() on the main UI thread.
    // POM2_AUTO_QUIT=<N>      → after N seconds, glfwSetWindowShouldClose
    //                          so the binary exits cleanly without state.cfg
    //                          stomping (state IS saved on clean exit).
    std::atomic<bool> autoBootRequested{false};
    std::atomic<bool> autoQuitRequested{false};
#ifndef __EMSCRIPTEN__
    std::thread       autoBootThread;
    std::atomic<bool> autoBootCancelled{false};
    {
        const char* abEnv = std::getenv("POM2_AUTO_BOOT_HDV");
        const char* aqEnv = std::getenv("POM2_AUTO_QUIT");
        if (abEnv || aqEnv) {
            // strtol, clamped to a day: atoi of a large value was undefined,
            // and `sec * 10` below overflowed an int (bug hunt 2026-12-09).
            const auto seconds = [](const char* text) {
                const long v = std::strtol(text, nullptr, 10);
                return static_cast<int>(std::clamp<long>(v, 0, 86400));
            };
            const int abDelay = abEnv ? seconds(abEnv) : -1;
            const int aqDelay = aqEnv ? seconds(aqEnv) : -1;
            // Both delays count from PROGRAM START — the documented
            // contract is "after N seconds", so the quit timer waits the
            // REMAINDER after the boot timer fired, not aqDelay on top of
            // it. Sliced 100 ms sleeps + a cancel flag (same pattern as
            // deferredThread) so closing the window early doesn't stall
            // shutdown in join() for the rest of the delays.
            autoBootThread = pom2::guardedThread("CLI",
                                            [&, abDelay, aqDelay]() {
                auto sleepSeconds = [&](int sec) {
                    for (int t = 0; t < sec * 10 && !autoBootCancelled; ++t)
                        std::this_thread::sleep_for(
                            std::chrono::milliseconds(100));
                };
                int elapsed = 0;
                if (abDelay >= 0) {
                    const int d = abDelay > 0 ? abDelay : 1;
                    sleepSeconds(d);
                    if (autoBootCancelled) return;
                    autoBootRequested.store(true);
                    elapsed = d;
                }
                if (aqDelay >= 0) {
                    if (aqDelay > elapsed) sleepSeconds(aqDelay - elapsed);
                    if (autoBootCancelled) return;
                    autoQuitRequested.store(true);
                }
            });
        }
    }
#endif

    // Positional disk image → mount + boot once the worker thread and the
    // first few frames have settled (slot cards plugged, CPU running). A
    // small frame countdown keeps this on the UI thread between frames, so
    // the SlotBus mutation in insertAndBootImage() doesn't race the worker.
    // Works in both GUI and --kiosk mode (bare `POM2 disk` boots in GUI).
    int cliBootCountdown = (plan->bootDiskPath.empty() && plan->prodosFolderPath.empty() &&
                            plan->blankDiskPath.empty() && plan->mounts.empty()) ? -1 : 30;

    // Loop iteration packaged as a function so the native path can stay a
    // plain `while`, and the WASM path can hand it to
    // `emscripten_set_main_loop_arg` (which forbids a blocking loop on
    // the main thread — the browser owns the frame schedule there).
    struct FrameCtx {
        GLFWwindow*         window;
        MainWindow*         mainWindow;
        std::string         bootDiskPath;
        std::string         prodosFolderPath;
        /// `--blank-disk`: mounted AFTER the positional boot disk, so a
        /// `POM2 dos33.dsk --blank-disk new.dsk` comes up booted with an
        /// unformatted diskette waiting in drive 2 — which is the whole
        /// point of the flag.
        std::string         blankDiskPath;
        int                 blankDiskDrive;
        /// `--mount sNdM:path`: after the boot disk and the blank one, so a
        /// two-disk link comes up booted on disk 1 with disk 2 waiting.
        std::vector<pom2::CliPlan::Mount> mounts;
        int                 cliBootCountdown;
        std::atomic<bool>*  autoBootRequested;
        std::atomic<bool>*  autoQuitRequested;
        /// Released once the positional-disk boot has run, so the Phase-C
        /// deferred actions always observe the booted machine regardless
        /// of the host refresh rate. Null when there is no boot disk.
        std::atomic<bool>*  bootDiskSettled;
        std::atomic<bool>*  romReady;          ///< false: the launch actions wait for a ROM
        std::atomic<bool>*  deferredCancelled;
        std::function<void()> machineFlags;    ///< run when that ROM arrives
        bool                launchStep;        ///< something for the frame-30 step
        bool                diskHeld = false;  ///< that step ran with no ROM
        bool                skipBoot = false;  ///< the disk booted already, or was given up
        /// Frames to wait before draining the host's open-file queue: the
        /// same 30-frame grace the positional disk gets, for the same
        /// reason — a file opened AT launch must not boot before the window
        /// and the machine have settled. Counts down from the first frame.
        int                 hostOpenGrace;
#ifdef __EMSCRIPTEN__
        bool                firstFrameReadySignaled;
        /// Where ImGui's layout is written, or null in kiosk mode. Held as
        /// a raw pointer into the `iniPath` static above, which outlives the
        /// loop (main() never returns under simulate_infinite_loop).
        const char*         imguiIniPath;
        double              lastPersistSeconds;
        bool browserSessionInitialized = false;
        /// A page that named its drives (?sNdM=) or embeds the machine
        /// (?embed=1 → --kiosk) asked for THAT setup: the automatic resume
        /// of the visitor's saved machine must not replace it, and its
        /// checkpoints must not overwrite it (bug hunt 2026-11-19).
        bool skipBrowserResume = false;
#endif
    } frameCtx{
        window, &mainWindow, plan->bootDiskPath, plan->prodosFolderPath,
        plan->blankDiskPath, plan->blankDiskDrive, plan->mounts, cliBootCountdown,
        &autoBootRequested, &autoQuitRequested, &bootDiskSettled,
        &romReady, &deferredCancelled, machineFlags, cliBootCountdown > 0, false, false, 30
#ifdef __EMSCRIPTEN__
        , false
        , plan->kiosk ? nullptr : iniPath.c_str()
        , 0.0
#endif
    };
    #ifdef __EMSCRIPTEN__
    // The browser's "the user is leaving" signals are JS events, and the only
    // C++ that can answer them is a function with external linkage. main()
    // never returns here (simulate_infinite_loop), so the pointer stays valid
    // for the life of the tab.
    gPersistTarget = &mainWindow;
    // shell.html sets Module.pom2SkipResume when the page named any drive:
    // a link of one disk (?s6d1= alone) reaches the CLI as a positional
    // only, which the C++ cannot tell from the page's default disk.
    frameCtx.skipBrowserResume = !plan->mounts.empty() || plan->kiosk ||
        EM_ASM_INT({ return (typeof Module !== 'undefined' && Module.pom2SkipResume) ? 1 : 0; }) != 0;
    pom2_set_page_visible(EM_ASM_INT({ return document.hidden ? 0 : 1; }));
#endif
    auto iterate = [](void* userdata) {
        auto& c = *static_cast<FrameCtx*>(userdata);
        glfwPollEvents();
        if (c.mainWindow->savedForSessionEnd()) return;   // stopped and saved: only the quit is left
#ifdef __EMSCRIPTEN__
        // Single-threaded build: drive the CPU from the render loop
        // since there's no worker thread on this host. Run one frame's
        // worth of cycles before drawing so input → CPU → display
        // pipeline still updates every frame.
        c.mainWindow->emul().tickFrame();
#endif

        // The ROM the launch actions waited for: the step below runs now, on
        // the new machine, before render() boots the waiting disk by itself.
        if (!c.romReady->load() && c.mainWindow->hasSystemRom()) {
            if (c.mainWindow->sessionMachineActive()) {   // the user loaded a session instead
                c.deferredCancelled->store(true);
                c.cliBootCountdown = -1;
            } else {
                c.machineFlags();
                if (c.launchStep) c.cliBootCountdown = 1;
                // Given up, replaced or never held: not booted after all.
                c.skipBoot = c.diskHeld && !c.mainWindow->launchDiskWaits(c.bootDiskPath);
            }
            c.romReady->store(true, std::memory_order_release);
        }

        if (c.cliBootCountdown > 0 && --c.cliBootCountdown == 0 && !c.romReady->load()) {
            // No ROM: the disk is held and named on the empty screen; the
            // rest of the step runs when a ROM arrives.
            c.cliBootCountdown = -1;
            std::string err;
            c.diskHeld = !c.bootDiskPath.empty();
            if (c.diskHeld && !c.mainWindow->insertAndBootImage(c.bootDiskPath, err)) {
                pom2::log().warn("CLI", "disk boot failed: " + err);
                c.mainWindow->reportLaunchDiskRefusal(c.bootDiskPath, err);
            }
        } else if (c.cliBootCountdown == 0) {
            c.cliBootCountdown = -1;
            std::string err;
            // A boot HDV and the folder both wanted drive 1 of the same HDV
            // card, and the boot disk — mounted second — replaced the folder
            // (bug hunt 2026-10-16). Boot the HDV first; the folder takes
            // drive 2, which ProDOS lists as S<n>,D2.
            // An 800K boot disk is the same story on a SmartPort card: the
            // folder took unit 1 and the 3.5" replaced it (bug hunt
            // 2026-10-23). Mounted after the boot disk, the folder takes the
            // card's next empty unit.
            const bool folder = !c.prodosFolderPath.empty();
            const DiskSlotClass bootClass = c.bootDiskPath.empty()
                ? DiskSlotClass::Unknown : classifyDiskForSlot(c.bootDiskPath);
            const bool hdvBoot = folder && bootClass == DiskSlotClass::Hdv;
            const bool folderAfter = hdvBoot ||
                (folder && bootClass == DiskSlotClass::Sony35);
            if (folder && !folderAfter &&
                !c.mainWindow->mountProDOSFolder(c.prodosFolderPath, err)) {
                pom2::log().warn("CLI", "ProDOS folder mount failed: " + err);
            }
            err.clear();
            if (c.skipBoot) {
                // Nothing to boot; its path still decides the folder's drive.
            } else if (c.bootDiskPath.empty()) {
                // Only true when there WAS a folder: `--blank-disk` alone
                // also runs this step now, and used to log a mount that
                // never happened.
                if (folder)
                    pom2::log().info("CLI", "ProDOS host folder mounted without boot disk");
            } else if (pom2::fsPath(c.bootDiskPath).extension() == ".pom2rec") {
                // A recording of host input: played, with its own machine
                // (InputRecording.h) — `POM2 bug.pom2rec` reproduces a report.
                (void)c.mainWindow->playInputRecordingFile(c.bootDiskPath);
            } else if (c.mainWindow->insertAndBootImage(c.bootDiskPath, err)) {
                pom2::log().info("CLI", "booted disk: " + c.bootDiskPath);
            } else {
                pom2::log().warn("CLI", "disk boot failed: " + err);
                c.mainWindow->reportLaunchDiskRefusal(c.bootDiskPath, err);
            }
            err.clear();
            if (folderAfter &&
                !c.mainWindow->mountProDOSFolder(c.prodosFolderPath, err,
                                                 hdvBoot ? 1 : 0)) {
                pom2::log().warn("CLI", "ProDOS folder mount failed: " + err);
            }
            if (!c.blankDiskPath.empty()) {
                std::string made, berr;
                if (c.mainWindow->insertBlankDiskette(c.blankDiskDrive,
                                                      c.blankDiskPath, made, berr)) {
                    pom2::log().info("CLI",
                        "--blank-disk: unformatted diskette in drive " +
                        std::to_string(c.blankDiskDrive + 1) + ": " + made);
                } else {
                    pom2::log().warn("CLI", "--blank-disk failed: " + berr);
                }
            }
            for (const auto& m : c.mounts) {
                std::string merr;
                const std::string where = "s" + std::to_string(m.slot) + "d" + std::to_string(m.drive);
                if (c.mainWindow->mountIntoDrive(m.slot, m.drive - 1, m.path, merr, c.bootDiskPath))
                    pom2::log().info("CLI", "--mount " + where + ": " + m.path);
                else
                    pom2::log().warn("CLI", "--mount " + where + " failed: " + merr);
            }
            // Release the Phase-C deferred actions — success or failure,
            // the machine's boot state is now settled (see bootDiskSettled).
            if (c.bootDiskSettled)
                c.bootDiskSettled->store(true, std::memory_order_release);
        }

        // Files the host asked POM2 to open (macOS Finder / Dock; see
        // HostOpenFiles.h) take the window-drop path: classify, mount,
        // boot. Held for the same grace as the positional disk, and never
        // ahead of it — a positional boot pending in `cliBootCountdown`
        // is the earlier request.
        if (c.hostOpenGrace > 0) --c.hostOpenGrace;
        if (c.hostOpenGrace == 0 && c.cliBootCountdown <= 0) {
            const auto opened = pom2::takeHostOpenFiles();
            if (!opened.empty()) {
                std::vector<const char*> paths;
                paths.reserve(opened.size());
                for (const auto& p : opened) paths.push_back(p.c_str());
                c.mainWindow->onFileDrop(static_cast<int>(paths.size()),
                                         paths.data());
            }
        }
        if (c.autoBootRequested->exchange(false)) {
            c.mainWindow->bootHdvImage();
        }
        if (c.autoQuitRequested->load()) {
            glfwSetWindowShouldClose(c.window, GLFW_TRUE);
        }

#ifdef __EMSCRIPTEN__
        if (!c.browserSessionInitialized && c.skipBrowserResume) {
            c.mainWindow->holdBrowserSession();
            c.browserSessionInitialized = true;
        }
        if (!c.browserSessionInitialized && c.cliBootCountdown <= 0 && c.hostOpenGrace == 0) {
            auto& emu = c.mainWindow->emul();
            // Restore the intended mode first, then apply tab visibility.
            // A page loaded in the background must neither run hidden nor
            // turn a saved manual pause into a visibility-owned resume.
            if (gPageHidden && gResumeAfterVisibility)
                emu.setMode(EmulationController::Mode::Running);
            c.mainWindow->restoreBrowserSession();
            if (gPageHidden) {
                gResumeAfterVisibility = emu.getMode() == EmulationController::Mode::Running;
                if (gResumeAfterVisibility) emu.setMode(EmulationController::Mode::Stopped);
            }
            c.browserSessionInitialized = true;
        }
#endif
        // Between two frames: the last one is rendered and swapped, the next
        // not begun. A layout put back from View ▸ Layout loads its ImGui
        // settings here, the point where ImGui itself rebuilds its dock
        // tree (DockContextRebuildNodes, run from NewFrame) — never in the
        // middle of a frame whose windows are already submitted.
        c.mainWindow->beforeNewFrame();
        // No machine lock held here: the mounted images' lock files are kept
        // seen, at most once an hour (MediaFileLock.h, temporary-folder cleaners).
        (void)pom2::refreshMountedMediaFiles();
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
        pom2::followPointerFocus();
        pom2::pinchZoomNewFrame();   // Ctrl+wheel → pinch; the gesture's window

        c.mainWindow->render();
        c.mainWindow->processDriveRackFileDrop();

        ImGui::Render();
        int dw, dh;
        glfwGetFramebufferSize(c.window, &dw, &dh);
        glViewport(0, 0, dw, dh);
        glClearColor(0.10f, 0.10f, 0.12f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        pom2::captureWindowIfRequested(dw, dh);   // $POM2_WINDOW_SHOT, WindowCapture.h
        glfwSwapBuffers(c.window);
#ifndef __EMSCRIPTEN__
        // ImGui raises the flag at most every IniSavingRate seconds (5).
        if (ImGui::GetIO().WantSaveIniSettings) saveImguiIni(iniPath);
#endif
#ifdef __EMSCRIPTEN__
        // The layout, then everything durable. ImGui raises the flag at most
        // once every `IniSavingRate` seconds (5 by default), so this writes
        // rarely; the pump then coalesces it with any settings write into one
        // IndexedDB round-trip.
        if (ImGui::GetIO().WantSaveIniSettings && c.imguiIniPath) {
            ImGui::SaveIniSettingsToDisk(c.imguiIniPath);
            ImGui::GetIO().WantSaveIniSettings = false;
            pom2::markPersistentStateDirty();
        }
        // Heartbeat. Everything the desktop writes in ~MainWindow() has no
        // moment to run in the browser, so it runs on a clock instead; a
        // save whose content is unchanged costs a map comparison and stops
        // there (Settings::save).
        {
            // The browser's own clock rather than glfwGetTime(): this loop is
            // driven by requestAnimationFrame, and the wall-clock question
            // "has it been ten seconds" has nothing to do with GLFW.
            const double now = emscripten_get_now() / 1000.0;
            if (now - c.lastPersistSeconds >= kBrowserPersistSeconds) {
                c.lastPersistSeconds = now;
                c.mainWindow->checkpointBrowserSession(gPageHidden ? gResumeAfterVisibility :
                    c.mainWindow->emul().getMode() == EmulationController::Mode::Running);
                c.mainWindow->persistSession();
            }
        }
        pom2::pumpPersistentState();
        if (!c.firstFrameReadySignaled) {
            c.firstFrameReadySignaled = true;
            emscripten_run_script(
                "if (globalThis.pom2FirstFrameReady) "
                "globalThis.pom2FirstFrameReady();");
        }
#endif
    };

#ifdef __EMSCRIPTEN__
    // `1` = simulate_infinite_loop → the runtime throws to terminate
    // main() so the captured FrameCtx and surrounding locals stay alive
    // for the lifetime of the browser tab. fps=0 → browser-driven RAF
    // cadence; WebGL swap takes care of vsync.
    // Captureless lambda decays to `void(*)(void*)` (em_arg_callback_func).
    emscripten_set_main_loop_arg(iterate, &frameCtx, 0, 1);
#else
    // Last of the window procedures, and only now: a session that ends during
    // the start has nothing to save (SessionEndHost.h).
    gSessionPlan    = &*plan;
    gSessionIniPath = iniPath;
    pom2::installSessionEndHook(window, saveAtSessionEnd);
    std::signal(SIGINT, requestShutdown);
    std::signal(SIGTERM, requestShutdown);
    pom2::stopOnHangup<requestShutdown>();
    while (!glfwWindowShouldClose(window)) {
        if (gShutdownRequested)
            glfwSetWindowShouldClose(window, GLFW_TRUE);
        iterate(&frameCtx);
    }
#endif

    // Stop the deferred-actions worker before any destructors run.
    // Signal cancellation so a thread still in its 250 ms wakeup window
    // exits promptly instead of running actions on the about-to-be-
    // destroyed emulator.
    deferredCancelled.store(true, std::memory_order_release);
#ifndef __EMSCRIPTEN__
    autoBootCancelled.store(true, std::memory_order_release);
    // A `--session-load` posted in the last frame waits for a UI frame that
    // will never come: close the queue first, or the join hangs the exit.
    if (auto queue = frameCtx.mainWindow->emul().sessionLoadQueue()) queue->close();
    if (deferredThread.joinable()) deferredThread.join();
    if (autoBootThread.joinable()) autoBootThread.join();

    saveRecordingsAtQuit(mainWindow, *plan);
#endif

    // Record where the window ended up WHILE GLFW is still alive.
    // The capture cannot live in ~MainWindow: glfwGetWindowPos/Size bail on
    // the un-init check, zero their out-params, and the geometry write is
    // silently dropped. (~MainWindow no longer runs after glfwTerminate() —
    // `mainWindowOwner.reset()` a few lines below destroys it while the GL
    // context, the GLFW window and the ImGui context are all still alive —
    // but the capture stays here anyway: it is the one call that must happen
    // before ANY teardown, and moving it back into the destructor would put
    // it after the panels' own GL cleanup for no gain.)
    mainWindow.captureWindowGeometryNow();

    // Destroy the window object HERE, while the GL context, the GLFW window
    // and the ImGui context are all still alive — ~MainWindow issues
    // glDeleteTextures / glDeleteProgram (About + keyboard photos, the paint
    // and sprite editors, Voxel3DRenderer's FBO and shader). Running that
    // after glfwTerminate(), as the old plain-local lifetime did, is a call
    // into a torn-down context. The GLFW callbacks below all go through
    // glfwGetWindowUserPointer, so clear it first: no event dispatched
    // during glfwDestroyWindow can reach the freed object.
    glfwSetWindowUserPointer(window, nullptr);
#ifndef __EMSCRIPTEN__
    const auto restartProfile = mainWindow.configProfileRestart();
#endif
    mainWindowOwner.reset();

    // ~FujiNetCard hands its helper teardown to a detached thread that would
    // die with the process; wake it and wait for the SIGKILL sweep, or a
    // SIGTERM-trapping helper outlives POM2 holding the loopback port.
    pom2::ChildProcess::drainDetached();

#ifndef __EMSCRIPTEN__
    saveImguiIni(iniPath);   // the last layout: ImGui no longer writes it itself
#endif
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
#ifndef __EMSCRIPTEN__
    if (restartProfile) return restartWithConfig(*restartProfile);
#endif
    return 0;
}
