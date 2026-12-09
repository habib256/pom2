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

// MainWindow_Chrome — the window furniture: the menu bar, the status bar and
// the command palette.
//
// Everything here is a VIEW over state owned elsewhere, plus one dispatcher.
// `runCommand` is the single place a palette id becomes an action, and the
// panel registry (PanelCatalog.h / PanelRegistry.h) is the single list of
// panels the menus and the palette both derive from — neither enumerates
// panels itself, which is what stopped the two drifting apart.

#include "MainWindow.h"
#include "PinchZoom.h"
#include "SlowMotion.h"
#include "BrowserFiles.h"
#include "TextScreenCapture.h"

#include "AudioCoordinator.h"
#include "AudioDevice.h"
#include "CassetteDevice.h"
#include "CommandPalette_ImGui.h"
#include "DebugCoordinator.h"
#include "Debugger.h"
#include "DevicePanelCoordinator.h"
#include "DiskController_ImGui.h"
#include "DiskIICard.h"
#include "Disk35Controller_ImGui.h"
#include "EmulationController.h"
#include "HdvController_ImGui.h"
#include "ImageWriter.h"
#include "MouseCoordinator.h"
#include "PrinterCoordinator.h"
#include "PrinterMechanism.h"
#include "ProDOSHardDiskCard.h"
#include "SlotConfigurationCoordinator.h"
#include "StorageCoordinator.h"
#include "IconsFontAwesome6.h"
#include "Logger.h"
#include "Memory.h"
#include "PanelCatalog.h"
#include "PanelRegistry.h"
#include "Pom2Theme.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "StatusLed.h"
#include "BugReportUrl.h"
#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif
#include "Version.h"
#include "Apple2Display.h"
#include "SystemProfile.h"

#include "imgui.h"
#include "imgui_internal.h"   // BeginViewportSideBar, ImMax
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#include "ChildProcess.h"
#include "UnsavedMediaNotice_ImGui.h"
#include "Utf8Path.h"
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;

namespace {
// xdg-open, detached: a double fork, so nothing waits for the browser, in a
// new session, with every descriptor above stdio closed. ImGui's opener
// closes none, and nothing in POM2 opens its sockets with SOCK_CLOEXEC: the
// browser would keep the AI-control (6503) and FujiNet (1985) listeners
// bound after POM2 quits (ChildProcess.cpp, trap 2). ChildProcess itself
// does not fit: it ends its child's process group, the browser with it.
// False when nothing could be started (no xdg-open, no fork).
bool openUrlDetached(const std::string& url)
{
    // Everything the children use is made before fork: after it, only
    // async-signal-safe calls (execve on a path resolved here, not execvp).
    const std::string opener = pom2::ChildProcess::findOnPath("xdg-open");
    if (opener.empty()) return false;   // the link is on the clipboard already
    const char* argv[] = {opener.c_str(), url.c_str(), nullptr};
    // The host's environment for the browser: inside the AppImage,
    // LD_LIBRARY_PATH names the bundle's libraries first, which the host's
    // xdg-open, gio and browser must not load (AppRun keeps the caller's).
    std::vector<std::string> environment;
    const char* hostLibraries = std::getenv("POM2_HOST_LD_LIBRARY_PATH");
    // Only AppRun exports that variable: its presence is the bundle (the
    // AppImage runtime's own APPIMAGE is absent when AppRun is run from an
    // extracted tree). The bundle's own variables stay out of a browser
    // that may live on as the user's.
    const bool inBundle = hostLibraries != nullptr;
    for (char** entry = environ; entry && *entry; ++entry) {
        if (inBundle) {
            bool ours = false;
            for (const char* name : {"LD_LIBRARY_PATH=", "POM2_HOST_LD_LIBRARY_PATH=",
                                     "POM2_HOST_LD_LIBRARY_PATH_SET=", "APPIMAGE=", "APPDIR=", "OWD=", "ARGV0="})
                ours = ours || std::strncmp(*entry, name, std::strlen(name)) == 0;
            if (ours) continue;
        }
        environment.emplace_back(*entry);
    }
    if (inBundle && std::getenv("POM2_HOST_LD_LIBRARY_PATH_SET") && *std::getenv("POM2_HOST_LD_LIBRARY_PATH_SET"))
        environment.push_back(std::string("LD_LIBRARY_PATH=") + hostLibraries);
    std::vector<char*> envp;
    for (auto& entry : environment) envp.push_back(entry.data());
    envp.push_back(nullptr);
    const long openMax = ::sysconf(_SC_OPEN_MAX);
    const int maxFd = openMax > 0 && openMax < 65536 ? static_cast<int>(openMax) : 65536;
    const pid_t child = ::fork();
    if (child < 0) return false;
    if (child == 0) {
        ::setsid();
        if (::fork() != 0) ::_exit(0);   // the grandchild is adopted by init
        bool closed = false;
#if defined(SYS_close_range)
        closed = ::syscall(SYS_close_range, 3u, ~0u, 0u) == 0;
#endif
        for (int fd = 3; !closed && fd < maxFd; ++fd) ::close(fd);
        ::execve(argv[0], const_cast<char* const*>(argv), envp.data());
        ::_exit(127);
    }
    int status = 0;
    while (::waitpid(child, &status, 0) < 0 && errno == EINTR) {}   // the first child exits at once
    return true;
}
} // namespace
// The same opener for a FOLDER (UnsavedMediaNotice_ImGui.cpp): xdg-open on a
// directory starts a file manager, which may stay in the foreground too.
bool pom2::openHostPathDetached(const std::string& path) { return openUrlDetached(path); }
#endif


namespace {

/// Switch the colour pipeline under the display's own `demodMutex`.
///
/// `setHiResMode` is not a field assignment: it zeroes the phosphor
/// histories, the composite signal buffer and the AppleWin previous-frame
/// buffers. The AI control server's `/screen` handler walks those very
/// buffers on its own thread holding only `demodMutex`, so a menu click
/// could clear them out from under a capture in progress — a torn PPM at
/// best, and `std::fill` racing a reader at worst. Every UI entry point
/// that changes the pipeline goes through here. No stateMutex is held on
/// these paths, so the documented stateMutex → demodMutex order stands.
void setDisplayPipeline(Apple2Display* display, Apple2Display::HiResMode m)
{
    display->setHiResModeSynced(m);
}

}  // namespace

void MainWindow::noteLibraryRecent(const std::string& path)
{
    if (path.empty()) return;
    auto it = std::find(libraryRecents_.begin(), libraryRecents_.end(), path);
    if (it != libraryRecents_.end()) libraryRecents_.erase(it);
    libraryRecents_.insert(libraryRecents_.begin(), path);
    if (libraryRecents_.size() > kMaxLibraryRecents)
        libraryRecents_.resize(kMaxLibraryRecents);
}

void MainWindow::openCommandPalette()
{
    if (cmdPalette) cmdPalette->open();
}

void MainWindow::renderCommandPalette()
{
    if (!cmdPalette || !cmdPalette->isOpen()) return;

    using Cmd = pom2::CommandPalette_ImGui::Command;
    std::vector<Cmd> cmds;
    cmds.reserve(80);

    auto add = [&cmds](const char* id, const char* cat, std::string label,
                       const char* shortcut = "", bool enabled = true,
                       bool checked = false) {
        Cmd c;
        c.id       = id;
        c.category = cat;
        c.label    = std::move(label);
        c.shortcut = shortcut;
        c.enabled  = enabled;
        c.checked  = checked;
        cmds.push_back(std::move(c));
    };

    const auto mode = controller->getMode();

#ifndef __EMSCRIPTEN__
    add("session.save", "File", "Save session...");
    add("session.open", "File", "Open session...");
    // Quick save / load (QuickSlots.h, chords in KeyChord.h).
    for (int n = 1; n <= 9; ++n) {
        static const char* kSave[] = {"", "Ctrl+Alt+Shift+1", "Ctrl+Alt+Shift+2", "Ctrl+Alt+Shift+3",
            "Ctrl+Alt+Shift+4", "Ctrl+Alt+Shift+5", "Ctrl+Alt+Shift+6", "Ctrl+Alt+Shift+7",
            "Ctrl+Alt+Shift+8", "Ctrl+Alt+Shift+9"};
        static const char* kLoad[] = {"", "Ctrl+Alt+1", "Ctrl+Alt+2", "Ctrl+Alt+3", "Ctrl+Alt+4",
            "Ctrl+Alt+5", "Ctrl+Alt+6", "Ctrl+Alt+7", "Ctrl+Alt+8", "Ctrl+Alt+9"};
        static const char* kSaveId[] = {"", "session.quicksave.1", "session.quicksave.2",
            "session.quicksave.3", "session.quicksave.4", "session.quicksave.5",
            "session.quicksave.6", "session.quicksave.7", "session.quicksave.8", "session.quicksave.9"};
        static const char* kLoadId[] = {"", "session.quickload.1", "session.quickload.2",
            "session.quickload.3", "session.quickload.4", "session.quickload.5",
            "session.quickload.6", "session.quickload.7", "session.quickload.8", "session.quickload.9"};
        add(kSaveId[n], "File", "Quick save to slot " + std::to_string(n), kSave[n]);
        add(kLoadId[n], "File", "Quick load slot " + std::to_string(n), kLoad[n]);
    }
    add("session.quicksave.new", "File", "Save the state to a new file", "Ctrl+Alt+Shift+0");
    add("session.undoload", "File", "Undo the last quick load", "Ctrl+Alt+0");
#endif

    // ── Machine ──────────────────────────────────────────────────────────
    add("machine.run",      "Machine", "Run", "",
        mode != EmulationController::Mode::Running);
    add("machine.pause",    "Machine", "Pause", "",
        mode == EmulationController::Mode::Running);
    add("machine.togglePause", "Machine", "Pause / Resume", "F3");
    add("machine.step",     "Machine", "Step one instruction", "",
        mode != EmulationController::Mode::Running);
    add("machine.reset",    "Machine", "Reset (Ctrl-Reset)", "F11");
    add("machine.hardreset","Machine", "Hard reset", "F12");
    add("machine.coldboot", "Machine", "Cold boot (wipe RAM)");
#ifndef __EMSCRIPTEN__
    add("machine.saveConfigProfile", "Machine", "Save configuration profile as...", "",
        !settingsReadOnly() && !sessionMachineActive_);
    add("machine.openConfigProfile", "Machine", "Open configuration profile...", "",
        !settingsReadOnly());
#endif
    add("machine.screenshot","Machine","Save screenshot", "F9");
    add("printer.dumpscreen","Machine","Print screen (dump to printer)");
    add("view.kiosk", "View",
        kiosk_ ? "Leave full screen (kiosk)" : "Full screen (kiosk)",
        "Ctrl+Alt+F / F10", true, kiosk_);
    add("view.mousegrab", "View",
        mouseGrabbed_ ? "Release mouse capture" : "Capture mouse",
        "Ctrl+Alt+G", mouseCoordinator_->capture().plugged(),
        mouseGrabbed_);

    // Speed buckets. They are HOST PACING — the whole machine, cards, drives,
    // printer and sound alike, k times faster in the host's time — not a
    // CPU frequency, which is an accelerator's unit (the host-pacing law).
    {
        const VideoTiming& vt = pom2VideoTiming(controller->getVideoStandard());
        const int cur = controller->getCyclesPerFrame();
        add("speed.toggle", "Machine", "Toggle 1x / last speed", "F4");
        // 1x is one video frame per tick at the standard's clock (CpuClock.h).
        add("speed.1x", "Machine", "Speed 1x (real time)", "", true, cur == vt.cyclesPerFrame);
        add("speed.2x", "Machine", "Speed 2x — whole machine", "", true, cur == vt.cyclesPerFrame * 2);
        add("speed.4x", "Machine", "Speed 4x — whole machine", "", true, cur == vt.cyclesPerFrame * 4);
        char buf[64];
        add("speed.max", "Machine", "Speed MAX (uncapped)", "", true,
            cur == 1'000'000);
        for (const pom2::SlowSpeed& slow : pom2::kSlowSpeeds) {
            std::snprintf(buf, sizeof buf, "Speed %s (slow motion)", slow.label);
            add((std::string("speed.slow.") + slow.id).c_str(), "Machine", buf, "", true,
                cur == pom2::slowSpeedBudget(vt.cyclesPerFrame, slow.factor));
        }
    }

    // ── Profiles ─────────────────────────────────────────────────────────
    for (pom2::SystemProfile p : pom2::allProfiles()) {
        const auto& cfg = pom2::profileConfig(p);
        add(("profile." + std::to_string(static_cast<int>(p))).c_str(),
            "Profile", std::string(cfg.displayName), "", true,
            p == activeProfile);
    }

    // ── Display ──────────────────────────────────────────────────────────
    {
        const auto cur = display->getHiResMode();
        auto pipe = [&](const char* id, const char* label,
                        Apple2Display::HiResMode m, bool enabled = true) {
            add(id, "Display", label, "", enabled, cur == m);
        };
        pipe("disp.ntsc",     "NTSC (MAME)",  Apple2Display::HiResMode::ColorNTSC);
        pipe("disp.ntscmed",  "NTSC (MAME) medium", Apple2Display::HiResMode::ColorCompMedium);
        pipe("disp.ntsc4bit", "NTSC (MAME) 4-bit square", Apple2Display::HiResMode::ColorComp4Bit);
        pipe("disp.oegpu",    "Composite (OpenEmulator, GPU)", Apple2Display::HiResMode::ColorCompositeOE);
        pipe("disp.oecpu",    "Composite (OpenEmulator, CPU)", Apple2Display::HiResMode::ColorCompositeOECpu);
        pipe("disp.applewin", "AppleWin NTSC (TV line blur)", Apple2Display::HiResMode::ColorAppleWin);
        pipe("disp.rgb",      "RGB card - Le Chat Mauve", Apple2Display::HiResMode::ChatMauveRGB,
             devicePanelCoordinator_->captureInventory().chatMauvePlugged());
        pipe("disp.mono",     "Monochrome white", Apple2Display::HiResMode::MonoWhite);
        pipe("disp.green",    "Monochrome green (P31)", Apple2Display::HiResMode::MonoGreen);
        pipe("disp.amber",    "Monochrome amber", Apple2Display::HiResMode::MonoAmber);
        add("disp.aspect.square",  "Display", "Aspect: square pixels", "", true,
            aspectMode == AspectMode::Square);
        add("disp.aspect.crt43",   "Display", "Aspect: 4:3 CRT shape", "", true,
            aspectMode == AspectMode::Crt43);
        add("disp.aspect.integer", "Display", "Aspect: integer scale", "", true,
            aspectMode == AspectMode::Integer);
        add("disp.aspect.measured", "Display", "Aspect: measured window (Sather)", "", true,
            aspectMode == AspectMode::Measured);
        add("disp.crttoggle", "Display", "Toggle CRT effects", "", true,
            crtEffectsEnabled);
        add("disp.monitor", "Display", "Monitor II frame", "", true,
            monitorArtworkEnabled);
    }

    // ── Layout + interface ───────────────────────────────────────────────
    add("tools.sfx",   "Tools", "Speaker SFX editor", "", true, showSfxEditor_);
    add("memviewer.new",  "Tools", "New Memory Viewer");
    add("memviewer.hex",  "Tools", "Memory Viewer: hex view");
    add("memviewer.code", "Tools", "Memory Viewer: code view (the Debugger's listing)");
    add("drive.chooseImage", "File", "Change disk…", "F2");
    add("help.shortcuts", "Help", "Keyboard shortcuts", "F1");
    add("help.about",  "Help", "About POM2");
    add("help.thanks", "Help", "Thank you (credits)");
    add("help.bug",    "Help", "Report a bug");
    add("layout.emulation", "Layout", "Emulation layout");
    add("layout.reset",     "Layout", "Mini-Apple II layout");
    add("layout.debug",     "Layout", "Basic Dev layout (screen, Debugger, Watch)");
    forEachLayoutCommand([&add](const std::string& id, const std::string& label, bool enabled) {
        add(id.c_str(), "Layout", label, "", enabled);
    });
    {
        std::size_t n = 0;
        const pom2::UiAccent* accents = pom2::allAccents(n);
        for (std::size_t i = 0; i < n; ++i) {
            add((std::string("accent.") + pom2::accentKey(accents[i])).c_str(),
                "Interface", std::string("Accent: ") +
                pom2::accentLabel(accents[i]), "", true,
                uiAccent_ == accents[i]);
        }
        add("ui.zoomin",  "Interface", "Zoom in");
        add("ui.zoomout", "Interface", "Zoom out");
        add("ui.zoom100", "Interface", "Zoom reset to 100%");
    }

    // ── Panels ───────────────────────────────────────────────────────────
    // One line, and it is the point of the exercise: this list used to be 38
    // hand-written entries here and 38 more in runCommand's dispatch table,
    // with a third copy of the same names in the menus. All three are now
    // views of PanelCatalog.h + registerPanels().
    forEachPanelCommand([&add](const char* id, const std::string& label,
                               const char* shortcut, bool enabled, bool checked) {
        add(id, "Panel", label, shortcut, enabled, checked);
    });

    // ── Card shortcuts ───────────────────────────────────────────────────
    // Display ▸ Graphics card and Devices ▸ Z80 / CP/M cards, row for row:
    // "video7", "feline", "cpm", "softcard" find them.
    forEachCardShortcutCommand([&add](const std::string& id, const char* cat,
                                      const std::string& label, bool enabled,
                                      bool checked) {
        add(id.c_str(), cat, label, "", enabled, checked);
    });

    // ── Media ────────────────────────────────────────────────────────────
    add("media.ejectall", "Media", "Eject all disks");

    cmdPalette->setCommands(std::move(cmds));
    const auto r = cmdPalette->render();
    if (r.executed) runCommand(r.commandId);
}

void MainWindow::runCommand(const std::string& id)
{
    auto toggle = [](bool& f) { f = !f; };

#ifndef __EMSCRIPTEN__
    if (id == "session.save") { sessionFilePicker_.open(true); return; }
    if (id == "session.open") { sessionFilePicker_.open(false); return; }
    if (id == "session.quicksave.new") { runQuickSlot(pom2::QuickSlots::Action::SaveNew, 0); return; }
    if (id == "session.undoload")      { runQuickSlot(pom2::QuickSlots::Action::UndoLoad, 0); return; }
    if (id.size() == 19 && id.compare(0, 18, "session.quicksave.") == 0 && id[18] >= '1' && id[18] <= '9') {
        runQuickSlot(pom2::QuickSlots::Action::Save, id[18] - '0'); return;
    }
    if (id.size() == 19 && id.compare(0, 18, "session.quickload.") == 0 && id[18] >= '1' && id[18] <= '9') {
        runQuickSlot(pom2::QuickSlots::Action::Load, id[18] - '0'); return;
    }
#endif

    // Machine
    if (id == "machine.run")        { controller->setMode(EmulationController::Mode::Running); return; }
    if (id == "machine.pause")      { controller->setMode(EmulationController::Mode::Stopped); return; }
    if (id == "machine.togglePause"){ toggleMachinePause(); return; }
    if (id == "machine.step")       { controller->requestStep(); return; }
    if (id == "machine.reset")      { controller->softReset();  return; }
    if (id == "machine.hardreset")  { controller->hardReset();  return; }
    if (id == "machine.coldboot")   { controller->coldBoot();   return; }
#ifndef __EMSCRIPTEN__
    if (id == "machine.saveConfigProfile") { configProfileRequested_ = true; return; }
    if (id == "machine.openConfigProfile") { configProfileOpenRequested_ = true; return; }
#endif
    if (id == "machine.screenshot") { saveScreenshot();         return; }
    if (id == "printer.dumpscreen") { dumpScreenToPrinter();    return; }
    if (id == "view.kiosk")        { toggleKioskMode();        return; }
    if (id == "view.mousegrab")    { toggleMouseGrab();        return; }

    if (id.rfind("speed.", 0) == 0) {
        const VideoTiming& vt = pom2VideoTiming(controller->getVideoStandard());
        if      (id == "speed.toggle") controller->toggleNormalSpeed();
        else if (id == "speed.1x")  controller->setCyclesPerFrame(vt.cyclesPerFrame);
        else if (id == "speed.2x")  controller->setCyclesPerFrame(vt.cyclesPerFrame * 2);
        else if (id == "speed.4x")  controller->setCyclesPerFrame(vt.cyclesPerFrame * 4);
        else if (id == "speed.max") controller->setCyclesPerFrame(1'000'000);
        else for (const pom2::SlowSpeed& slow : pom2::kSlowSpeeds)
            if (id == std::string("speed.slow.") + slow.id)
                controller->setCyclesPerFrame(
                    pom2::slowSpeedBudget(vt.cyclesPerFrame, slow.factor));
        return;
    }

    if (id.rfind("profile.", 0) == 0) {
        const int idx = std::atoi(id.c_str() + 8);
        for (pom2::SystemProfile p : pom2::allProfiles())
            if (static_cast<int>(p) == idx) { applyProfile(p); return; }
        return;
    }

    // Display
    if (id == "disp.ntsc")     { setDisplayPipeline(display.get(), Apple2Display::HiResMode::ColorNTSC); return; }
    if (id == "disp.ntscmed")  { setDisplayPipeline(display.get(), Apple2Display::HiResMode::ColorCompMedium); return; }
    if (id == "disp.ntsc4bit") { setDisplayPipeline(display.get(), Apple2Display::HiResMode::ColorComp4Bit); return; }
    if (id == "disp.oegpu")    { setDisplayPipeline(display.get(), Apple2Display::HiResMode::ColorCompositeOE); return; }
    if (id == "disp.oecpu")    { setDisplayPipeline(display.get(), Apple2Display::HiResMode::ColorCompositeOECpu); return; }
    if (id == "disp.applewin") {
        display->setAppleWinSubMode(Apple2Display::AppleWinSubMode::Tv);
        setDisplayPipeline(display.get(), Apple2Display::HiResMode::ColorAppleWin);
        return;
    }
    if (id == "disp.rgb")   { setDisplayPipeline(display.get(), Apple2Display::HiResMode::ChatMauveRGB); return; }
    if (id == "disp.mono")  { setDisplayPipeline(display.get(), Apple2Display::HiResMode::MonoWhite); return; }
    if (id == "disp.green") { setDisplayPipeline(display.get(), Apple2Display::HiResMode::MonoGreen); return; }
    if (id == "disp.amber") { setDisplayPipeline(display.get(), Apple2Display::HiResMode::MonoAmber); return; }
    if (id == "disp.aspect.square")  { aspectMode = AspectMode::Square;  return; }
    if (id == "disp.aspect.crt43")   { aspectMode = AspectMode::Crt43;   return; }
    if (id == "disp.aspect.integer") { aspectMode = AspectMode::Integer; return; }
    if (id == "disp.aspect.measured"){ aspectMode = AspectMode::Measured;return; }
    if (id == "disp.crttoggle")      { toggle(crtEffectsEnabled);        return; }
    if (id == "disp.monitor")        { toggle(monitorArtworkEnabled);    return; }

    // Layout + interface
    if (id == "tools.sfx")   { showSfxEditor_ = !showSfxEditor_; return; }
    if (debugCoordinator_->runCommand(id)) return;          // memviewer.*
    if (id == "drive.chooseImage") { openDiskSwap(); return; }
    if (id == "help.shortcuts") { openShortcutHelp(); return; }
    if (id == "help.about")  { showAbout = true; return; }
    if (id == "help.thanks") { showThanks_ = true; return; }
    if (id == "help.bug")    { openBugReport(); return; }
    // Through requestDockLayout, like the menu: the arrangement on screen is
    // kept first, so "Previous layout" can bring it back.
    if (id == "layout.reset")       { requestDockLayout(DockLayout::Reset);       return; }
    if (id == "layout.emulation")   { requestDockLayout(DockLayout::Emulation);   return; }
    if (id == "layout.debug")       { requestDockLayout(DockLayout::Debug);       return; }
    if (runLayoutCommand(id)) return;   // previous, save as, personal layouts
    if (id.rfind("accent.", 0) == 0) {
        uiAccent_ = pom2::accentFromKey(id.c_str() + 7);
        applyUiTheme();
        return;
    }
    if (id == "ui.zoomin")  { uiScale_ = std::clamp(uiScale_ + pom2::kUiScaleStep * 2.0f, pom2::kUiScaleMin, pom2::kUiScaleMax); applyUiTheme(); return; }
    if (id == "ui.zoomout") { uiScale_ = std::clamp(uiScale_ - pom2::kUiScaleStep * 2.0f, pom2::kUiScaleMin, pom2::kUiScaleMax); applyUiTheme(); return; }
    if (id == "ui.zoom100") { uiScale_ = 1.0f; applyUiTheme(); return; }

    // Panels: one lookup in the registry. This used to be a 38-row table of
    // id → &showXxx, kept in step by hand with the 38 rows that BUILT those
    // commands 80 lines above and with the menu rows that toggle the same
    // flags. `runPanelCommand` returns false for a non-panel id, so the
    // handling below it is unchanged.
    if (runPanelCommand(id)) return;
    if (runCardShortcutCommand(id)) return;

    if (id == "media.ejectall") { ejectAllDisks(); return; }
}

// The colour-pipeline picks for the Display menu.
void MainWindow::renderColorPipelineItems()
{
    const Apple2Display::HiResMode cur = display->getHiResMode();
    auto pipeItem = [&](const char* label, const char* tip,
                        Apple2Display::HiResMode m) {
        if (ImGui::MenuItem(label, nullptr, cur == m))
            setDisplayPipeline(display.get(), m);
        if (tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
    };
    pipeItem("NTSC (MAME)", "7-bit artifact LUT — the canonical composite look.",
             Apple2Display::HiResMode::ColorNTSC);
    pipeItem("NTSC (MAME) — medium",
             "composite_color_mode 1: biases 4-dot colour runs (uglier 40-col text).",
             Apple2Display::HiResMode::ColorCompMedium);
    pipeItem("NTSC (MAME) — 4-bit square",
             "composite_color_mode 2: each 4-dot nibble → palette index, sharp edges.",
             Apple2Display::HiResMode::ColorComp4Bit);
    pipeItem("Composite (OpenEmulator, GPU)",
             "True subcarrier demodulation in a GLSL shader (tuned in CRT Settings).",
             Apple2Display::HiResMode::ColorCompositeOE);
    pipeItem("Composite (OpenEmulator, CPU)",
             "Same OpenEmulator demodulation computed on the CPU into the\n"
             "framebuffer — no GLSL shader. Works without a GL shader path\n"
             "and lets you A/B the two. The CRT effects still apply.",
             Apple2Display::HiResMode::ColorCompositeOECpu);

    // AppleWin NTSC — only the TV (line-blur) sub-mode is exposed here
    // (the Monitor / Idealized variants were dropped from the desktop menus;
    // the SDK and the libretro core still offer them). Flat entry that
    // forces the Tv sub-mode and selects the pipeline. Same label as the
    // command palette's `disp.applewin`.
    if (ImGui::MenuItem("AppleWin NTSC (TV line blur)", nullptr,
                        cur == Apple2Display::HiResMode::ColorAppleWin)) {
        display->setAppleWinSubMode(Apple2Display::AppleWinSubMode::Tv);
        setDisplayPipeline(display.get(), Apple2Display::HiResMode::ColorAppleWin);
    }

    // RGB card — clean Péritel decode, two distinct grays. Greyed out
    // when no Le Chat Mauve card is plugged in slot 7.
    ImGui::BeginDisabled(
        !devicePanelCoordinator_->captureInventory().chatMauvePlugged());
    pipeItem("RGB card — Le Chat Mauve", nullptr,
             Apple2Display::HiResMode::ChatMauveRGB);
    ImGui::EndDisabled();

    pipeItem("Monochrome — White",      nullptr, Apple2Display::HiResMode::MonoWhite);
    pipeItem("Monochrome — Green (P31)", nullptr, Apple2Display::HiResMode::MonoGreen);
    pipeItem("Monochrome — Amber",      nullptr, Apple2Display::HiResMode::MonoAmber);
}

void MainWindow::renderMenuBar()
{
    if (!ImGui::BeginMainMenuBar()) return;

    pom2::openMenuIfAsked("File");
    if (ImGui::BeginMenu("File")) {
#ifdef __EMSCRIPTEN__
        // In the browser the session rows stay FIRST: its File menu's length
        // depends on the machine's drives, and tools/wasm_persistence_smoke.mjs
        // clicks "Automatic resume" at row 3 and "Import disk and boot" at
        // row 4. On the desktop they are at the bottom (below).
        if (ImGui::MenuItem(ICON_FA_FLOPPY_DISK "  Save session...")) sessionFilePicker_.open(true);
        if (ImGui::MenuItem(ICON_FA_FOLDER_OPEN "  Open session...")) sessionFilePicker_.open(false);
        renderBrowserSessionMenu();
        if (ImGui::MenuItem(ICON_FA_FILE_IMPORT "  Import disk and boot...")) chooseBrowserDisk();
        if (ImGui::MenuItem(ICON_FA_LINK "  Copy link to this setup")) copyBrowserSetupLink();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("A link that opens this machine with these disks: the profile,\n"
                              "and one parameter per drive (?s6d1=, ?s6d2=, ?s5d1=, …).\n"
                              "Disks from a URL or the bundle go in it; a disk imported\n"
                              "from your computer cannot.");
#else
        if (ImGui::MenuItem(ICON_FA_FILE_IMPORT "  Insert disk and boot...")) {
            driveRackPickerProfile_ = activeProfile;
            driveRackFilePicker_.openForBoot();
        }
#endif
#ifndef __EMSCRIPTEN__
        if (ImGui::MenuItem(ICON_FA_GLOBE "  Open disk from URL...")) openUrlRequested_ = true;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("An http(s) link to a disk image — a .dsk, .po, .woz, .2mg, .hdv,\n"
                              "or one inside a .zip, .7z or .gz — downloaded with curl into the\n"
                              "media cache, then booted. What the guest writes stays in the\n"
                              "cached copy; the server is never written to.");
#endif
        panelMenuItem(pom2::PanelId::DiskLibrary);
        if (ImGui::MenuItem("Change disk…", "F2")) openDiskSwap();
#ifdef __EMSCRIPTEN__
        if (ImGui::MenuItem(ICON_FA_ROCKET "  Boot A2FileCmd") &&
            pom2::loadBrowserBundledDisk("A2FILECMD")) {
            browserDiskTargetsDrive_ = false;
            browserDiskProfile_ = activeProfile;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Download A2FileCmd on first use, then boot it (32 MiB).");
#endif
        // Every drive of the machine, the Drives window's own list and
        // actions (collectDrivePictures / runDriveRackAction): it used to
        // offer the primary Disk II's drive 1 and the primary HDV only, so a
        // second drive, a 3.5" bay or a Liron unit was unreachable from here.
        // Each action goes through the coordinator, which also clears or
        // writes the persisted path key with the medium.
        pom2::menuHeading("Drives");
        renderFileMenuDrives();
        // What you keep of the machine goes at the bottom, just above Quit:
        // the BASIC listing, then the session.
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_FA_FILE_LINES "  Save BASIC listing")) saveBasicListing();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The Applesoft program in memory as text, in the listings\n"
                              "folder and on the clipboard. To move files to and from a\n"
                              "DOS 3.3 disk, see the pom2_dos33 tool.");
        if (!basicListingStatus_.empty()) ImGui::TextDisabled("%s", basicListingStatus_.c_str());
#ifndef __EMSCRIPTEN__
        // Two different things kept apart (owner, 2026-11-29): a session is
        // the machine as it stands; a recording is what was typed and moved,
        // played back from a session it carries.
        pom2::menuHeading("Session");
        if (ImGui::MenuItem(ICON_FA_FLOPPY_DISK "  Save session...")) sessionFilePicker_.open(true);
        if (ImGui::MenuItem(ICON_FA_FOLDER_OPEN "  Open session...")) sessionFilePicker_.open(false);
        if (ImGui::BeginMenu("Session options")) {
            sessionFilePicker_.renderMenuOptions();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(ICON_FA_BOLT "  Quick save / load")) {
            for (int n = 1; n <= 9; ++n) {
                const std::string label = "Save to slot " + std::to_string(n);
                const std::string keys = "Ctrl+Alt+Shift+" + std::to_string(n);
                if (ImGui::MenuItem(label.c_str(), keys.c_str()))
                    runQuickSlot(pom2::QuickSlots::Action::Save, n);
            }
            ImGui::Separator();
            for (int n = 1; n <= 9; ++n) {
                const std::string label = "Load slot " + std::to_string(n);
                const std::string keys = "Ctrl+Alt+" + std::to_string(n);
                if (ImGui::MenuItem(label.c_str(), keys.c_str()))
                    runQuickSlot(pom2::QuickSlots::Action::Load, n);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Save the state to a new file", "Ctrl+Alt+Shift+0"))
                runQuickSlot(pom2::QuickSlots::Action::SaveNew, 0);
            if (ImGui::MenuItem("Undo the last quick load", "Ctrl+Alt+0"))
                runQuickSlot(pom2::QuickSlots::Action::UndoLoad, 0);
            ImGui::TextDisabled("Slots: %s", quickSlots_.directory().u8string().c_str());
            ImGui::EndMenu();
        }
        renderBrowserSessionMenu();
        pom2::menuHeading("Record & play");
        renderInputRecordingMenu();
        // Quit is a no-op in the browser: the frame loop is driven by
        // emscripten_set_main_loop_arg (main.cpp), which ignores
        // glfwWindowShouldClose, and a canvas cannot close its own tab.
        // Hide the entry under WASM so the menu stays honest.
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_FA_RIGHT_FROM_BRACKET "  Quit")) {
            if (window) glfwSetWindowShouldClose(window, 1);
        }
#endif
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Edit")) {
        // Copy first, then the pastes: the order every Edit menu has.
        if (ImGui::MenuItem(ICON_FA_COPY "  Copy screen text")) {
            pom2::CapturedScreenText captured;
            {
                auto st = controller->lockState();
                captured = pom2::captureTextScreen(st.memory());
            }
            // Clipboard I/O must not hold the machine lock.
            if (captured.rows > 0) ImGui::SetClipboardText(captured.text.c_str());
            tapeStatusMessage = captured.rows > 0 ? "Screen text copied"
                : "No Apple text rows in the current graphics mode";
            tapeStatusUntil = lastFrameTime + 3.0;
        }
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_FA_PASTE "  Paste from clipboard", "Ctrl+V"))
            pasteFromClipboard();
        if (ImGui::MenuItem(ICON_FA_FILE_ARROW_UP "  Paste from file..."))
            showPasteFileDialog = true;
        ImGui::Separator();
        const size_t pending = controller->memory().pendingPasteSize();
        ImGui::BeginDisabled(pending == 0);
        if (ImGui::MenuItem(ICON_FA_BAN "  Cancel pending paste")) {
            controller->memory().cancelPaste();
            tapeStatusMessage = "Paste cancelled";
            tapeStatusUntil   = lastFrameTime + 3.0;
        }
        ImGui::EndDisabled();
        ImGui::Separator();
        ImGui::MenuItem(ICON_FA_FONT "  Auto-uppercase pasted text", nullptr, &pasteAutoUppercase);
        if (pending > 0) {
            ImGui::Separator();
            ImGui::TextDisabled("(%zu chars pending)", pending);
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Machine")) {
        const auto m = controller->getMode();
        if (ImGui::MenuItem(ICON_FA_PLAY "  Run",
                            m == EmulationController::Mode::Running ? nullptr : "F3",
                            m == EmulationController::Mode::Running)) {
            controller->setMode(EmulationController::Mode::Running);
        }
        if (ImGui::MenuItem(ICON_FA_PAUSE "  Pause",
                            m == EmulationController::Mode::Running ? "F3" : nullptr,
                            m == EmulationController::Mode::Stopped)) {
            controller->setMode(EmulationController::Mode::Stopped);
        }
        if (ImGui::MenuItem(ICON_FA_FORWARD_STEP "  Step (one instr)")) controller->requestStep();
        // Rewind sits with the transport: run, pause, step, go back.
        panelMenuItem(pom2::PanelId::Rewind);
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_FA_ROTATE_LEFT "  Reset (Ctrl-Reset)",     "F11")) controller->softReset();
        if (ImGui::MenuItem(ICON_FA_ARROWS_ROTATE "  Hard reset",             "F12")) controller->hardReset();
        if (ImGui::MenuItem(ICON_FA_POWER_OFF "  Cold boot (wipe RAM)"))          controller->coldBoot();
        ImGui::Separator();
        if (ImGui::BeginMenu(ICON_FA_DESKTOP "  Profile")) {
            // `applyProfile()` cold-boots the chosen model with its ROMs,
            // CPU and slot cards. Mounted disks survive the switch.
            for (pom2::SystemProfile p : pom2::allProfiles()) {
                const auto& cfg = pom2::profileConfig(p);
                const bool selected = (activeProfile == p);
                // ImGui's MenuItem 3rd-arg `selected` draws the native
                // checkmark on the right of the row — that's enough; no
                // need to append an extra "✓" to the label (the double
                // mark looked wrong, 2026-05-15). string_view → string
                // for guaranteed null-termination.
                const std::string label(cfg.displayName);
                if (ImGui::MenuItem(label.c_str(), nullptr, selected)) {
                    applyProfile(p);
                }
            }
            ImGui::Separator();
            ImGui::TextDisabled("Profile = full cold reset.");
            ImGui::TextDisabled("Mounted disks survive the switch.");
            ImGui::EndMenu();
        }
        // CPU type selector — removed with the Machine menu's realignment of
        // f298f092 (2026-12-08) while the setting stayed read at every
        // launch and profile switch, so a stored NMOS / 65C02 choice could no
        // longer be undone; put back the same day. Three settings:
        //   * Auto (profile default) — NMOS for II/II+, CMOS for IIe/IIc/IIc+
        //   * NMOS 6502 — force NMOS regardless of profile (e.g. test
        //     IIe NMOS-unenhanced behaviour)
        //   * 65C02 — force CMOS (e.g. run NMOS-era software on 65C02)
        // Persisted to settings as `cpu_mode_override` so the choice
        // survives a relaunch. A profile switch re-applies the override.
        M6502::CpuMode curCpu;
        { auto st = controller->lockState(); curCpu = st.cpu().getCpuMode(); }
        const std::string curOverride = settings->getString("cpu_mode_override", "auto");
        if (ImGui::BeginMenu(ICON_FA_MICROCHIP "  CPU")) {
            const auto& cfg = pom2::profileConfig(activeProfile);
            // CMOS-only machines (//c, //c+, enhanced //e, PAL variants) have
            // a 65C02 soldered in — an NMOS override is physically impossible
            // AND freezes their 65C02 ROMs (KIL opcodes). resolveCpuMode()
            // clamps it; mirror that here so the menu can't re-arm the freeze.
            const bool cmosOnly = (cfg.defaultCpu == M6502::CpuMode::CMOS);
            const char* profileLabel = cmosOnly ? "65C02" : "NMOS 6502";
            char autoLabel[64];
            std::snprintf(autoLabel, sizeof(autoLabel),
                "Auto (profile default: %s)", profileLabel);
            if (ImGui::MenuItem(autoLabel, nullptr, curOverride == "auto")) {
                settings->setString("cpu_mode_override", "auto");
                settings->save();
                auto st = controller->lockState();
                st.cpu().setCpuMode(cfg.defaultCpu);
                controller->rewind().clear();   // its frames name the other CPU
            }
            ImGui::BeginDisabled(cmosOnly);
            // On a CMOS-only profile the NMOS override is inert (clamped), so
            // never show it checked there — the running CPU is 65C02.
            if (ImGui::MenuItem(ICON_FA_MICROCHIP "  NMOS 6502", nullptr,
                                !cmosOnly &&
                                (curOverride == "nmos" ||
                                 (curOverride == "auto" && curCpu == M6502::CpuMode::NMOS
                                  && curOverride != "65c02")))) {
                settings->setString("cpu_mode_override", "nmos");
                settings->save();
                auto st = controller->lockState();
                st.cpu().setCpuMode(M6502::CpuMode::NMOS);
                controller->rewind().clear();   // its frames name the other CPU
            }
            ImGui::EndDisabled();
            if (ImGui::MenuItem(ICON_FA_MICROCHIP "  65C02 (CMOS)", nullptr,
                                curOverride == "65c02" ||
                                (curOverride == "auto" && curCpu == M6502::CpuMode::CMOS
                                 && curOverride != "nmos"))) {
                settings->setString("cpu_mode_override", "65c02");
                settings->save();
                auto st = controller->lockState();
                st.cpu().setCpuMode(M6502::CpuMode::CMOS);
                controller->rewind().clear();   // its frames name the other CPU
            }
            ImGui::Separator();
            ImGui::TextDisabled("NMOS = original 1975. Disables");
            ImGui::TextDisabled("STZ/BRA/PHX/etc. and SMB/RMB/");
            ImGui::TextDisabled("BBR/BBS extensions.");
            ImGui::TextDisabled("Override persists across profile");
            ImGui::TextDisabled("switches (NMOS ignored on 65C02-");
            ImGui::TextDisabled("only models: //c, //c+, enh. //e).");
            ImGui::EndMenu();
        }
#ifndef __EMSCRIPTEN__
        if (ImGui::MenuItem("Save configuration profile as...", nullptr, false,
                            !settingsReadOnly() && !sessionMachineActive_))
            configProfileRequested_ = true;
        if (ImGui::MenuItem("Open configuration profile...", nullptr, false, !settingsReadOnly()))
            configProfileOpenRequested_ = true;
#endif
        ImGui::Separator();
        {
            // `keyboard_alt_apple_keys` — until 2026-09-17 settable only by
            // editing state.cfg (TODO G5-7).
            bool altApple = altAppleKeysSetting();
            if (ImGui::MenuItem(ICON_FA_KEYBOARD "  Alt keys are the Apple keys", nullptr, &altApple))
                setAltAppleKeysSetting(altApple);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "Left Alt = Open-Apple, right Alt = Solid-Apple — which are\n"
                    "also the joystick fire buttons. Turn it off on a layout\n"
                    "where Alt/Option types characters (macOS French: { } [ ] |),\n"
                    "and use the on-screen //e keyboard for the Apple keys.\n"
                    "Windows AltGr never presses them either way.");
        }
        {
            // INPUT-003: the host mouse as paddles 0/1 (PaddleMouse.h).
            bool mousePdl = paddleMouseEnabled();
            if (ImGui::MenuItem(ICON_FA_COMPUTER_MOUSE "  Mouse drives paddles 0/1", nullptr, &mousePdl)) {
                settings->setBool("paddle_mouse", mousePdl);
                if (!settingsReadOnly()) settings->save();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "The pointer over the Apple II screen turns paddle 0 (across)\n"
                    "and paddle 1 (down); the buttons follow 'Mouse buttons = fire\n"
                    "buttons' (left/right = PB0/PB1 by default). The screen's edges\n"
                    "are the knob's stops. Off while the Mouse Card holds the\n"
                    "pointer. Replaces a pad's paddles 0/1.");
            if (mousePdl) {
                int range = settings->getInt("paddle_mouse_range", 100);
                ImGui::SetNextItemWidth(160.0f);
                if (ImGui::SliderInt("Paddle mouse range", &range, 20, 100, "%d%% of the screen")) {
                    settings->setInt("paddle_mouse_range", range);
                    if (!settingsReadOnly()) settings->save();
                }
            }
        }
        renderMousePaddleButtonsMenu();   // issue #26 (MousePaddleButtons.h)
        if (pom2::profileConfig(activeProfile).iieMode &&
            !pom2::profileConfig(activeProfile).noPhysicalSlots) {
            // The //e Shift-key mod (INPUT-001): Shift wired to PB2.
            bool shiftMod = settings->getBool("keyboard_shift_key_mod", false);
            if (ImGui::MenuItem(ICON_FA_KEYBOARD "  Shift key mod (Shift on $C063)", nullptr, &shiftMod)) {
                settings->setBool("keyboard_shift_key_mod", shiftMod);
                if (!settingsReadOnly()) settings->save();
                auto st = controller->lockState();
                controller->noteWiringChangedLocked();   // a recording cannot keep it
                st.memory().setShiftKeyMod(shiftMod);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "The //e modification that wires the Shift key to the third\n"
                    "game-port button: $C063 reads Shift instead (bit 7 = 1 with\n"
                    "Shift UP). Some word processors use it to tell upper from\n"
                    "lower case. The game port's own button 2 is cut off.");
        }
        {
            bool plugged = controller->lockState().memory().gamePortConnected();
            if (ImGui::MenuItem(ICON_FA_GAMEPAD "  Joystick plugged into the game port", nullptr, &plugged)) {
                settings->setBool("game_port_connected", plugged);
                if (!settingsReadOnly()) settings->save();
                auto st = controller->lockState();
                controller->noteWiringChangedLocked();
                st.memory().setGamePortConnected(plugged);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "Off = nothing on the game port, as the real machine reads it:\n"
                    "every paddle at 255, and on a ][ / ][+ buttons 0 and 1 read\n"
                    "PRESSED (their pull-downs are in the joystick; the //e has its\n"
                    "own). On by default: most games would see fire held down.");
        }
        if (!pom2::profileConfig(activeProfile).iieMode) {
            // The ][ / ][+ Shift-key mods: MAME apple2.cpp's three wirings.
            static const char* const kWirings[] = {
                "Not fitted", "SW2 = Shift ($C063)",
                "PADDL2 = Shift, PADDL3 = Ctrl ($C066/$C067)",
                "SW0 = Shift, SW1 = Ctrl ($C061/$C062)" };
            const int cur = std::clamp(settings->getInt("keyboard_shift_key_mod_ii", 0), 0, 3);
            if (ImGui::BeginMenu(ICON_FA_KEYBOARD "  Shift key mod")) {
                for (int i = 0; i < 4; ++i)
                    if (ImGui::MenuItem(kWirings[i], nullptr, cur == i) && i != cur) {
                        settings->setInt("keyboard_shift_key_mod_ii", i);
                        if (!settingsReadOnly()) settings->save();
                        auto st = controller->lockState();
                        controller->noteWiringChangedLocked();
                        st.memory().setIiShiftWiring(pom2::PaddleInputs::IiShiftWiring(i));
                    }
                ImGui::EndMenu();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "A ][+ keyboard sends upper case only, so owners wired Shift\n"
                    "(and for some word processors Ctrl) to a game-port input.\n"
                    "Each reads bit 7 = 1 with the key UP. SW2 is the common one;\n"
                    "Zardax wants PADDL2/3; Format-II and Sandy's want SW0/SW1.");
        }
        if (pom2::profileConfig(activeProfile).noPhysicalSlots &&
            activeProfile != pom2::SystemProfile::AppleIIcPlus) {
            // The //c keyboard's 80/40 key, read at $C060 (Memory.h). A
            // latching key on the real machine, so it is a setting, not state.
            // Not on a //c Plus: that machine has no such switch (its
            // Technical Reference, 2nd ed.), so the item is not offered.
            bool forty = settings->getBool("iic_40col_switch", false);
            if (ImGui::MenuItem(ICON_FA_TOGGLE_ON "  40/80 switch in the 40-column position", nullptr, &forty)) {
                settings->setBool("iic_40col_switch", forty);
                if (!settingsReadOnly()) settings->save();
                auto st = controller->lockState();
                controller->noteWiringChangedLocked();
                st.memory().setIic40ColumnSwitch(forty);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "The //c's 40/80 key, above the keyboard. Programs that\n"
                    "read it ($C060) choose 40 or 80 columns from it.");
        }
        ImGui::EndMenu();
    }

    pom2::openMenuIfAsked("Devices");
    if (ImGui::BeginMenu("Devices")) {
        // Slot Configuration first: it decides what the rest contains. Then
        // one submenu per kind of device, so the menu is seven lines and not
        // thirty (2026-11-25; it was one flat list under SeparatorText
        // headers since 2026-05-31). Each panel's label, tooltip, greyed-out
        // condition and slot number live in PanelCatalog.h; this menu says
        // only which groups it shows and in what order.
        //
        // Grouped by what the device IS to the user: storage, sound, input,
        // printing/serial, network, the other cards, the Z80 / CP/M cards
        // (slot cards and the //e's aux-slot Premium SoftCard, 2026-11-28),
        // and last the hardware that is NOT in a slot — the CPU-socket
        // accelerators — which used to sit in the Machine menu. Rewind is
        // not a device: it is in Machine, under Step.
        panelMenuItem(pom2::PanelId::SlotConfig);
        // Drives is the panel everyone opens: second row, not inside a
        // submenu. tools/wasm_persistence_smoke.mjs clicks it at that row
        // (Devices, then (200, 65)) — moving it breaks the browser CI job.
        panelMenuItem(pom2::PanelId::Drives);
        ImGui::Separator();
        const auto group = [this](const char* title, pom2::PanelGroup g) {
            if (ImGui::BeginMenu(title)) {
                for (const pom2::PanelInfo& info : pom2::kPanelCatalog)
                    if (info.group == g && info.id != pom2::PanelId::Drives) panelMenuItem(info.id);
                if (g == pom2::PanelGroup::DevSound) renderMegaAudioMenu();
                ImGui::EndMenu();
            }
        };
        group(ICON_FA_HARD_DRIVE "  Storage",           pom2::PanelGroup::DevStorage);
        group(ICON_FA_VOLUME_HIGH "  Sound",             pom2::PanelGroup::DevSound);
        group(ICON_FA_GAMEPAD "  Input",             pom2::PanelGroup::DevInput);
        group(ICON_FA_PRINT "  Printers & serial", pom2::PanelGroup::DevPrinting);
        group(ICON_FA_NETWORK_WIRED "  Network",           pom2::PanelGroup::DevNetwork);
        // Every graphics card valid on this machine, and Le Chat Mauve's
        // own panel with them (owner, 2026-11-29).
        renderGraphicsCardMenu();
        group(ICON_FA_MICROCHIP "  Other cards",       pom2::PanelGroup::DevOther);
        // The Z80 cards — four slot cards and the //e's aux-slot Premium
        // SoftCard — as one group (2026-11-28; MainWindow_CardShortcuts.cpp).
        renderZ80CardMenu();
        if (ImGui::BeginMenu(ICON_FA_BOLT "  Accelerators")) {
            {
                // Zip Chip — an accelerator in the 6502 SOCKET, not a slot card,
                // so it is a machine option rather than a Slot Config row.
                bool zip = controller->zipChipInstalled();
                if (ImGui::MenuItem(ICON_FA_BOLT "  Zip Chip (4 MHz, CPU socket)", nullptr, &zip)) {
                    controller->setZipChipInstalled(zip);
                    settings->setBool("zip_chip", zip);
                    if (zip) settings->setBool("fast_chip", false);   // one socket
                    settings->save();
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip(
                        "Zip Technologies' 4 MHz accelerator, seated in the CPU socket.\n"
                        "//e-class machines with slots only (the //c Plus has its own).\n"
                        "Software controls it at $C05A-$C05F (unlock, speed, slow-down\n"
                        "mask); it drops to 1 MHz around disk and speaker accesses.");
                bool bootFast;
                {
                    auto st = controller->lockState();
                    bootFast = controller->zipChip().bootFast();
                }
                if (ImGui::MenuItem(ICON_FA_BOLT "  Zip Chip: start at 4 MHz", nullptr, &bootFast)) {
                    {
                        auto st = controller->lockState();
                        controller->zipChip().setBootFast(bootFast);
                    }
                    settings->setBool("zip_chip_boot_fast", bootFast);
                    settings->save();
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Select the Zip Chip speed after the next reset.");

                // FASTChip //e — the same socket, so one or the other.
                bool fast = controller->fastChipInstalled();
                if (ImGui::MenuItem(ICON_FA_GAUGE_HIGH "  FASTChip //e (to 16.6 MHz, CPU socket)", nullptr, &fast)) {
                    controller->setFastChipInstalled(fast);
                    settings->setBool("fast_chip", fast);
                    if (fast) settings->setBool("zip_chip", false);
                    settings->save();
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip(
                        "a2heaven's FASTChip //e: a 65C02 from 0.2 to 16.6 MHz in the CPU\n"
                        "socket. Software drives it at $C06A-$C06F (unlock, speed, slot\n"
                        "speeds); it drops to 1 MHz around slots set to normal, the\n"
                        "speaker and the paddles. Takes the Zip Chip's place.");
                int speed;
                {
                    auto st = controller->lockState();
                    speed = controller->fastChip().powerOnSpeed();
                }
                char label[32];
                std::snprintf(label, sizeof label, speed ? "%.2f MHz" : "off",
                              pom2::FastChip::speedMHz(static_cast<uint8_t>(speed)));
                ImGui::SetNextItemWidth(140.0f);
                if (ImGui::SliderInt("FASTChip start speed", &speed, 0, pom2::FastChip::kSpeedMax, label)) {
                    {
                        auto st = controller->lockState();
                        controller->fastChip().setPowerOnSpeed(static_cast<uint8_t>(speed));
                    }
                    settings->setInt("fast_chip_speed", speed);
                    settings->save();
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("The speed saved in the chip's configuration: what it starts at\n"
                                      "after the next reset (the manual's SET Speed).");
            }
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }

    pom2::openMenuIfAsked("Display");
    if (ImGui::BeginMenu("Display")) {
        ImGui::MenuItem(ICON_FA_TV "  Monitor II frame", nullptr, &monitorArtworkEnabled);
        // No "Graphics card" submenu HERE (removed 2026-11-29; it is now
        // Devices > Graphics cards, MainWindow_CardShortcuts.cpp):
        // the cards are chosen in Slot Configuration, or by name in the
        // command palette ("video7", "feline"…).
        // Presentation aspect (Phase 6). The Apple II pixel is not square;
        // these pick how the 280×192 active area fills the window.
        if (ImGui::BeginMenu(ICON_FA_EXPAND "  Aspect ratio")) {
            if (ImGui::MenuItem(ICON_FA_SQUARE "  Square pixels (1:1)", nullptr,
                                aspectMode == AspectMode::Square))
                aspectMode = AspectMode::Square;
            if (ImGui::MenuItem(ICON_FA_TV "  4:3 (CRT shape)", nullptr,
                                aspectMode == AspectMode::Crt43))
                aspectMode = AspectMode::Crt43;
            if (ImGui::MenuItem(ICON_FA_BORDER_ALL "  Integer scale (crisp)", nullptr,
                                aspectMode == AspectMode::Integer))
                aspectMode = AspectMode::Integer;
            {
                // The shape a ruler finds on a correctly adjusted monitor,
                // which is none of the three above. Labelled with the live
                // number because it follows the video standard: 1.225 on
                // NTSC (Sather's own figure) and ~1.51 on PAL, where the
                // Apple fills only 192 of 312 lines.
                const float r = measuredWindowAspect(
                    controller->getVideoStandard());
                char label[64];
                std::snprintf(label, sizeof(label),
                              "Measured window (%.3f:1)", static_cast<double>(r));
                if (ImGui::MenuItem(label, nullptr,
                                    aspectMode == AspectMode::Measured))
                    aspectMode = AspectMode::Measured;
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip(
                        "The lit rectangle on a correctly adjusted CRT.\n"
                        "Sather, Understanding the Apple II, ch. 8: the Apple\n"
                        "displays 560 of 912 dot periods and 192 of %d lines,\n"
                        "so the window is %.3f times as wide as it is high.\n"
                        "4:3 is the whole raster, which the Apple never fills.",
                        pom2VideoTiming(controller->getVideoStandard()).scanlinesPerFrame,
                        static_cast<double>(r));
            }
            ImGui::EndMenu();
        }

        // CRT glass sliders (scanlines / mask / barrel / persistence /
        // sharpness / BCS). The shared effect stack runs on every pipeline,
        // so this one panel governs the CRT look across all modes.
        panelMenuItem(pom2::PanelId::Crt);

        // The decorative view, one small "Extras" submenu (owner,
        // 2026-11-29): the 3D
        // voxel view (MicroM8 "Voxel Cube": the screen as an upright 4:3
        // slab of equal-depth cubes; left-drag orbits, middle-drag pans,
        // wheel zooms; any colour mode) with its settings.
        if (ImGui::BeginMenu(ICON_FA_WAND_MAGIC_SPARKLES "  Extras")) {
            panelMenuItem(pom2::PanelId::Voxel);
            panelMenuItem(pom2::PanelId::VoxelSettings);
            ImGui::EndMenu();
        }

        // ── Color pipeline ──────────────────────────────────────────────
        // How the Apple II bit stream becomes colour. One pick; the CRT
        // glass below is an independent, composable layer (Phase 3/4 — one
        // shared effect stack downstream of every pipeline).
        pom2::menuHeading("Color pipeline");
        renderColorPipelineItems();
        ImGui::EndMenu();
    }

    pom2::openMenuIfAsked("View");
    if (ImGui::BeginMenu("View")) {
        // ── Full screen = kiosk ─────────────────────────────────────────
        // There is no separate "full screen": going full screen IS kiosk
        // mode (exclusive full-screen, chrome-free, settings read-only).
        // The machine keeps running across the switch — no state is lost.
        if (ImGui::MenuItem(ICON_FA_EXPAND " Full screen (kiosk)",
                            "Ctrl+Alt+F", kiosk_)) {
            toggleKioskMode();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "Exclusive full screen with no UI chrome — the kiosk view.\n"
                "Ctrl+Alt+F (or F10) toggles back; the emulated machine\n"
                "keeps running across the switch, so nothing is lost.\n"
                "Settings are not written while in kiosk.");

        // ── Mouse capture ───────────────────────────────────────────────
        // Greyed with no Mouse Card on the bus: capturing the pointer with
        // nothing to feed it is the one state this feature must not reach.
        {
            const bool haveCard = mouseCoordinator_->capture().plugged();
            if (ImGui::MenuItem(ICON_FA_ARROW_POINTER " Capture mouse",
                                "Ctrl+Alt+G", mouseGrabbed_, haveCard)) {
                toggleMouseGrab();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    haveCard
                    ? "Give the host pointer to the Apple II Mouse Card.\n"
                      "Captured, motion is unbounded (the guest cursor can\n"
                      "always reach its own clamp edges) and the OS cursor\n"
                      "is hidden. Ctrl+Alt+G or a middle click releases it."
                    : "No Mouse Card plugged — add 'mouse' (MAME, needs both\n"
                      "ROMs) or 'mouseaw' (AppleWin HLE) in Slot Configuration.");
        }
        ImGui::Separator();

        // ── Docking layout ──────────────────────────────────────────────
        // Task-oriented presets. No checkmarks on purpose: the entries are
        // actions, and the moment the user drags a tab the "active" preset
        // stops describing what's on screen.
        pom2::openMenuIfAsked(ICON_FA_TABLE_COLUMNS " Layout");
        if (ImGui::BeginMenu(ICON_FA_TABLE_COLUMNS " Layout")) {
            auto layoutItem = [&](const char* label, DockLayout p,
                                  const char* tip) {
                if (ImGui::MenuItem(label)) requestDockLayout(p);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
            };
            layoutItem(ICON_FA_DESKTOP "  Emulation", DockLayout::Emulation,
                       "Widest screen; Drives, Disk Library and Slot\n"
                       "Configuration in one right column.");
            layoutItem(ICON_FA_KEYBOARD "  Mini-Apple II", DockLayout::Reset,
                       "The machine on a desk: the screen above its keyboard on\n"
                       "the left; Drives, Disk Library and Slot Configuration\n"
                       "tabbed on the right.");
            layoutItem(ICON_FA_BUG "  Basic Dev", DockLayout::Debug,
                       "The Apple II screen on the left, the Debugger on the right\n"
                       "with the Watch window under it.");
            // Previous layout, the user's own layouts, Save as / Manage.
            layoutMenuRows();
            ImGui::Separator();
            ImGui::TextDisabled("Drag any tab to re-dock; layout is saved.");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "Docks persist in imgui.ini in POM2's configuration directory.\n"
                    "Slot-numbered panels (Disk II, 3.5\", HDV, SmartPort,\n"
                    "Printer) build their title at runtime, so presets can't\n"
                    "place them — dock them once and they stay put.");
            ImGui::EndMenu();
        }
        ImGui::Separator();

        // ── Interface appearance ────────────────────────────────────────
        // Accent + zoom. Both re-theme immediately (applyUiTheme rebuilds
        // the style from scratch, so repeated calls don't compound the
        // scale) and both persist to state.cfg on exit.
        if (ImGui::BeginMenu(ICON_FA_PALETTE " Interface")) {
            pom2::menuHeading("Accent");
            std::size_t nAccents = 0;
            const pom2::UiAccent* accents = pom2::allAccents(nAccents);
            for (std::size_t i = 0; i < nAccents; ++i) {
                const pom2::UiAccent a = accents[i];
                if (ImGui::MenuItem(pom2::accentLabel(a), nullptr,
                                    uiAccent_ == a)) {
                    uiAccent_ = a;
                    applyUiTheme();
                }
            }

            pom2::menuHeading("Zoom");
            // Percent rather than a raw multiplier — "125 %" is the unit
            // every other desktop app uses for this control.
            //
            // The scale is applied when the slider is LET GO, not while it
            // moves: applying it resizes this menu and the slider with it, so
            // the grab slid out from under the pointer and the value ran
            // away. While held, the slider shows the value it will apply.
            static int heldPct = 0;   // 0 = not held (UI thread only)
            int pct = heldPct ? heldPct
                              : static_cast<int>(uiScale_ * 100.0f + 0.5f);
            ImGui::SetNextItemWidth(180.0f);
            ImGui::SliderInt("##uiscale", &pct,
                             static_cast<int>(pom2::kUiScaleMin * 100.0f),
                             static_cast<int>(pom2::kUiScaleMax * 100.0f),
                             "%d %%");
            heldPct = ImGui::IsItemActive() ? pct : 0;
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                uiScale_ = std::clamp(static_cast<float>(pct) / 100.0f,
                                      pom2::kUiScaleMin, pom2::kUiScaleMax);
                applyUiTheme();
            }
            auto zoomStep = [&](const char* label, float delta) {
                if (ImGui::MenuItem(label)) {
                    uiScale_ = std::clamp(uiScale_ + delta,
                                          pom2::kUiScaleMin, pom2::kUiScaleMax);
                    applyUiTheme();
                }
            };
            zoomStep("Zoom in",  +pom2::kUiScaleStep * 2.0f);
            zoomStep("Zoom out", -pom2::kUiScaleStep * 2.0f);
            if (ImGui::MenuItem(ICON_FA_MAGNIFYING_GLASS "  Reset to 100 %")) {
                uiScale_ = 1.0f;
                applyUiTheme();
            }
            // The views that zoom (heatmap, Paint, sprites, Screen
            // Inspector, paper, 3D view) follow a two-finger pinch the way
            // the platform does: fingers apart = zoom in. PinchZoom.h.
            bool pinchInverted = pom2::pinch::router().inverted();
            if (ImGui::MenuItem("Reverse the pinch direction", nullptr, &pinchInverted))
                pom2::pinch::router().setInverted(pinchInverted);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "Two fingers on a touchpad or a touch screen (and Ctrl+wheel,\n"
                    "Cmd+wheel on a Mac) zoom the view under them.\n"
                    "Off: fingers apart zoom in, as everywhere else on the system.\n"
                    "On: fingers together zoom in.");
            if (dpiScale_ != 1.0f) {
                ImGui::Separator();
                ImGui::TextDisabled("Display scale: %.0f %% (from the OS)",
                                    dpiScale_ * 100.0f);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip(
                        "Monitor content scale reported by the windowing\n"
                        "system. The zoom above multiplies on top of it —\n"
                        "effective UI scale is %.0f %%.",
                        uiScale_ * dpiScale_ * 100.0f);
            }
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }

    pom2::openMenuIfAsked("Tools");
    if (ImGui::BeginMenu("Tools")) {
        if (ImGui::MenuItem(ICON_FA_TERMINAL "  Command palette...", "Ctrl+Shift+P"))
            openCommandPalette();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Fuzzy-search every menu item, panel and machine\n"
                              "action. Type \"mock\", \"amber\", \"eject\"...");
        pom2::menuHeading("Creative tools");
        panelMenuItem(pom2::PanelId::HgrPaint);
        panelMenuItem(pom2::PanelId::TextEditor);
        panelMenuItem(pom2::PanelId::HgrSprite);
        ImGui::MenuItem(ICON_FA_VOLUME_HIGH "  Speaker SFX editor", nullptr, &showSfxEditor_);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Design sound effects for the Apple II's 1-bit speaker: 50 built-in\n"
                              "cues, a pitch and duration curve, live preview, and an assembler\n"
                              "export of the table your program plays through $C030.");
        panelMenuItem(pom2::PanelId::AyKeys);

        pom2::menuHeading("Debugging");
        panelMenuItem(pom2::PanelId::Debugger);
        panelMenuItem(pom2::PanelId::Watch);
        if (ImGui::BeginMenu(ICON_FA_MEMORY "  Memory")) {
            panelMenuItem(pom2::PanelId::MemViewer);
            if (ImGui::MenuItem(ICON_FA_PLUS "  New Memory Viewer"))
                (void)debugCoordinator_->openNewViewer();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Another Memory Viewer window (up to eight): its own address,\n"
                                  "bank, view and width; dock it as a tab anywhere.");
            if (ImGui::BeginMenu("Bank Viewers")) {
                panelMenuItem(pom2::PanelId::MemGrid, "Grid");
                panelMenuItem(pom2::PanelId::MemBarH, "Horizontal bar");
                panelMenuItem(pom2::PanelId::MemBar, "Vertical bar");
                ImGui::EndMenu();
            }
            ImGui::EndMenu();
        }
        panelMenuItem(pom2::PanelId::MemHeatmap);
        panelMenuItem(pom2::PanelId::ScreenInspector);
        panelMenuItem(pom2::PanelId::PageMonitor);
        panelMenuItem(pom2::PanelId::DiskInspector);
        // The ADTPro Server (once "Real hardware") was in the panel catalog,
        // so the palette, but in no menu from the day it landed: the docs
        // said Tools > Real hardware and the owner looked for it there
        // (2026-12-08).
        const bool aiShown = !panels_.hidden(pom2::PanelId::AiControl);
        const bool adtShown = !panels_.hidden(pom2::PanelId::AdtProServer);
        if (aiShown || adtShown) {
            pom2::menuHeading("External control");
            if (adtShown) panelMenuItem(pom2::PanelId::AdtProServer);
            if (aiShown) panelMenuItem(pom2::PanelId::AiControl);
        }
        ImGui::EndMenu();
    }

    pom2::openMenuIfAsked("Help");
    if (ImGui::BeginMenu("Help")) {
        // Three rows, and one of them used to be wrong: ROM Status's tooltip
        // was attached to the Abstraction Levels item (two IsItemHovered
        // blocks after the same MenuItem), so one row showed the other's tip
        // and ROM Status showed none. Both now come from the catalog.
        panelMenuGroup(pom2::PanelGroup::Help);
        if (ImGui::MenuItem(ICON_FA_KEYBOARD "  Keyboard shortcuts", "F1")) openShortcutHelp();
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_FA_BUG "  Report a bug..."))
            openBugReport();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Opens a new GitHub issue already holding the version, the machine,\n"
                              "its cards and disks, the CPU and the video state. The same report\n"
                              "is copied to the clipboard.");
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_FA_HEART "  Thank you...")) showThanks_ = true;
        if (ImGui::MenuItem(ICON_FA_CIRCLE_INFO "  About POM2")) showAbout = true;
        ImGui::EndMenu();
    }

    ImGui::EndMainMenuBar();
}

void MainWindow::renderConfigProfileDialog()
{
#ifndef __EMSCRIPTEN__
    constexpr auto openTitle = "Open configuration profile";
    constexpr auto deleteTitle = "Delete configuration profile";
    if (std::exchange(configProfileOpenRequested_, false)) {
        configProfileNames_ = pom2::namedConfigs();
        configProfileName_[0] = '\0';
        configProfileError_.clear();
        ImGui::OpenPopup(openTitle);
    }
    if (ImGui::BeginPopupModal(openTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize |
                                                  ImGuiWindowFlags_NoSavedSettings)) {
        const auto active = pom2::userConfigDir();
        ImGui::TextUnformatted("Opening a profile restarts POM2.");
        if (ImGui::BeginListBox("##Profiles", ImVec2(ImGui::GetFontSize() * 30, 0))) {
            const auto select = [&](const char* label, const std::string& name, bool current) {
                ImGui::PushID(name.c_str());
                if (ImGui::Selectable(label, name == configProfileName_,
                                      current ? ImGuiSelectableFlags_Disabled : 0)) {
                    std::copy(name.begin(), name.end(), configProfileName_);
                    configProfileName_[name.size()] = '\0';
                    configProfileError_.clear();
                }
                if (current) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("(current)");
                }
                ImGui::PopID();
            };
            select("Default configuration", "", !pom2::usingNamedConfig());
            for (const auto& name : configProfileNames_)
                select(name.c_str(), name, pom2::namedConfigDir(name) == active);
            ImGui::EndListBox();
        }
        const std::string selected = configProfileName_;
        ImGui::BeginDisabled(selected.empty() && !pom2::usingNamedConfig());
        if (ImGui::Button("Restart and open")) {
            const auto names = selected.empty() ? std::vector<std::string>{} : pom2::namedConfigs();
            if (!selected.empty() && std::find(names.begin(), names.end(), selected) == names.end()) {
                configProfileNames_ = names;
                configProfileName_[0] = '\0';
                configProfileError_ = "That profile is no longer available.";
            } else {
                configProfileRestart_ = selected;
                glfwSetWindowShouldClose(window, GLFW_TRUE);
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(selected.empty() || settingsReadOnly() ||
                             pom2::namedConfigDir(selected) == active);
        if (ImGui::Button("Delete...")) ImGui::OpenPopup(deleteTitle);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || (!ImGui::IsPopupOpen(deleteTitle) &&
                                       ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
            ImGui::CloseCurrentPopup();
        if (!configProfileError_.empty()) ImGui::TextWrapped("%s", configProfileError_.c_str());
        if (ImGui::BeginPopupModal(deleteTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize |
                                                        ImGuiWindowFlags_NoSavedSettings)) {
            ImGui::Text("Delete \"%s\"?", selected.c_str());
            ImGui::TextUnformatted("POM2 moves the profile to deleted-profiles.");
            if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                ImGui::CloseCurrentPopup();
            ImGui::SetItemDefaultFocus();
            ImGui::SameLine();
            if (ImGui::Button("Delete profile")) {
                if (pom2::deleteNamedConfig(selected, configProfileError_)) {
                    configProfileNames_ = pom2::namedConfigs();
                    configProfileName_[0] = '\0';
                    configProfileError_.clear();
                }
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        ImGui::EndPopup();
    }

    constexpr auto title = "Save configuration profile";
    if (std::exchange(configProfileRequested_, false)) {
        configProfileName_[0] = '\0';
        configProfileError_.clear();
        ImGui::OpenPopup(title);
    }
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize |
                                               ImGuiWindowFlags_NoSavedSettings)) return;
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    const bool submit = ImGui::InputText("Name", configProfileName_, sizeof(configProfileName_),
                                         ImGuiInputTextFlags_EnterReturnsTrue);
    if (ImGui::Button("Save") || submit) {
        if (saveConfigProfile(configProfileName_, configProfileError_)) {
            tapeStatusMessage = std::string("Saved configuration: ") + configProfileName_;
            tapeStatusUntil = lastFrameTime + 5.0;
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        ImGui::CloseCurrentPopup();
    if (!configProfileError_.empty()) ImGui::TextWrapped("%s", configProfileError_.c_str());
    ImGui::EndPopup();
#endif
}

void MainWindow::openShortcutHelp()
{
    const ImGuiWindow* focused = ImGui::GetCurrentContext()->NavWindow;
    shortcutHelpPanel_ = focused ? focused->RootWindow->Name : "";
    shortcutHelpPanel_ = shortcutHelpPanel_.substr(0, shortcutHelpPanel_.find("##"));
    shortcutHelpRequested_ = true;
}

void MainWindow::renderShortcutHelp()
{
    constexpr auto title = "Keyboard shortcuts";
    const bool requested = std::exchange(shortcutHelpRequested_, false);
    if (kiosk_) {
        if (ImGui::BeginPopupModal(title)) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        return;
    }
    const bool close = requested && ImGui::IsPopupOpen(title);
    if (requested && !close && !ImGui::GetTopMostPopupModal()) ImGui::OpenPopup(title);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing,
                            ImVec2(0.5f, 0.5f));
    bool open = true;
    if (!ImGui::BeginPopupModal(title, &open, ImGuiWindowFlags_AlwaysAutoResize |
                                            ImGuiWindowFlags_NoSavedSettings)) return;

    if (shortcutHelpPanel_ == "Debugger") {
        ImGui::TextUnformatted("Debugger");
        ImGui::BulletText("Shift+F7  Step back     Ctrl+F7  Run back");
        ImGui::BulletText("Ctrl+Space  Step over     Shift+Space  Step out");
        ImGui::BulletText("Ctrl+Down  Run to cursor     Tab  Follow the PC");
    } else if (shortcutHelpPanel_ == "Disk Library" || shortcutHelpPanel_ == "Drives") {
        ImGui::TextUnformatted("Disks");
        ImGui::BulletText("F2  Change a floppy disk without rebooting");
        ImGui::BulletText("Right-click a library image for more mount options");
    } else if (shortcutHelpPanel_ == "Disk Inspector") {
        ImGui::TextUnformatted("Disk Inspector");
        ImGui::BulletText("Surface  Follow the head and the read/write trail");
        ImGui::BulletText("Timing  Pick a WOZ FLUX track and hover a bar for its interval");
        ImGui::BulletText("Refresh  Capture the disk again after writes");
    } else if (shortcutHelpPanel_ == "Apple II Screen") {
        ImGui::TextUnformatted("Apple II Screen");
        ImGui::BulletText("Ctrl+V  Paste clipboard text into the Apple II");
        ImGui::BulletText("Ctrl+Alt+G  Toggle Mouse Card capture");
    } else if (shortcutHelpPanel_.rfind("Memory Viewer", 0) == 0) {
        ImGui::TextUnformatted("Memory Viewer");
        const char* modifier = ImGui::GetIO().ConfigMacOSXBehaviors ? "Cmd" : "Ctrl";
        ImGui::BulletText("%s+G  Go to address     %s+F  Find", modifier, modifier);
        ImGui::BulletText("Arrow keys  Move     Page Up / Down  Scroll");
    } else if (shortcutHelpPanel_ == "Rewind") {
        ImGui::TextUnformatted("Rewind");
        ImGui::BulletText("Enable Record, then hold F6 to rewind");
        ImGui::BulletText("Release F6 to continue from the rewound point");
    }

    static constexpr const char* actions[] = {
        "Keyboard shortcuts / game menu in fullscreen",
        "Change a floppy disk (GUI and fullscreen)",
        "Pause / Resume",
        "Toggle 1x / last speed",
#ifdef __EMSCRIPTEN__
        "Browser refresh (use Run To Cursor in the Debugger)",
#else
        "Run to cursor (Debugger)",
#endif
        "Hold to rewind",
        "Step one instruction (Debugger)",
        "Step over (Debugger)",
        "Save screenshot",
        "Toggle fullscreen (also Ctrl+Alt+F)",
        "Soft reset (Ctrl-Reset)",
        "Hard reset",
    };
    if (ImGui::BeginTable("##function_keys", 2, ImGuiTableFlags_SizingFixedFit)) {
        for (int i = 0; i < 12; ++i) {
            ImGui::TableNextColumn();
            ImGui::TextDisabled("F%d", i + 1);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(actions[i]);
        }
        ImGui::EndTable();
    }
    ImGui::TextDisabled("Shift+F2   On-screen keyboard in fullscreen");
    if (ImGui::Button("Close") || close || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// Help > Report a bug: a GitHub issue that already says which build it is
// about. Reports mixed the browser demo and the desktop packages.
void MainWindow::openBugReport()
{
    const auto& profile = pom2::profileConfig(activeProfile);
    const std::string mode = display ? Apple2Display::hiResModeName(display->getHiResMode()) : "?";
    const std::vector<pom2::BugReportFact> facts = bugReportFacts();
    const std::string url = pom2::bugReportUrl(POM2_VERSION_STRING, pom2::bugReportEdition(),
                                               std::string(profile.displayName), mode, facts);
    // The FULL report goes on the clipboard on every platform: the URL only
    // carries what fits in one, and pasting is the fallback when no browser
    // opens.
    const std::string fullReport = pom2::bugReportBody(POM2_VERSION_STRING, pom2::bugReportEdition(),
                                                       std::string(profile.displayName), mode, facts);
    ImGui::SetClipboardText(fullReport.c_str());
#if defined(__EMSCRIPTEN__)
    const std::string script = "window.open('" + url + "', '_blank', 'noopener')";
    emscripten_run_script(script.c_str());
    // A pop-up blocker can refuse it silently (noopener hides the result):
    // the link is on the clipboard too.
    tapeStatusMessage = "Opening the issue page; the full report is on the clipboard.";
    tapeStatusUntil = lastFrameTime + 8.0;
#elif defined(__linux__)
    // ImGui's opener waits for xdg-open, and xdg-open's generic mode runs the
    // browser in the foreground (Raspberry Pi OS): the window would stop
    // painting until the browser closes. Detached instead, with the link on
    // the clipboard in case nothing opens (bug hunt 2026-11-25).
    tapeStatusMessage = openUrlDetached(url)
        ? "Opening the issue page in your browser; the full report is on the clipboard."
        : "No browser could be opened: the report is on the clipboard, paste it in a new issue at github.com/habib256/pom2.";
    tapeStatusUntil = lastFrameTime + 8.0;
#else
    ImGuiPlatformIO& io = ImGui::GetPlatformIO();
    const bool opened = io.Platform_OpenInShellFn &&
                        io.Platform_OpenInShellFn(ImGui::GetCurrentContext(), url.c_str());
    tapeStatusMessage = opened
        ? "Opening the issue page in your browser; the full report is on the clipboard."
        : "No browser could be opened: the report is on the clipboard, paste it in a new issue at github.com/habib256/pom2.";
    tapeStatusUntil = lastFrameTime + 8.0;
#endif
}

// Bottom-of-viewport status bar. Carries the machine/mode/graphics summary,
// plus the three things that used to require opening a panel to answer:
// is a drive spinning and on what image, is the machine actually keeping up
// with the requested clock, and is host caps-lock on.
//
// Everything past the machine/mode/graphics group is optional and dropped
// when the window is too narrow (widths are measured in em so the pruning
// behaves the same at any UI scale).
void MainWindow::renderStatusBar()
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float height = ImGui::GetFrameHeight();
    // NoDocking: the status bar is chrome. Without it a dragged panel can be
    // dropped into the one-line strip at the bottom of the screen.
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoDocking |
                                   ImGuiWindowFlags_MenuBar;
    if (ImGui::BeginViewportSideBar("##StatusBar", vp, ImGuiDir_Down,
                                    height, flags)) {
        if (ImGui::BeginMenuBar()) {
            const pom2::Palette& pal = pom2::palette();
            const auto  u32   = ImGui::ColorConvertU32ToFloat4;
            // Width unit: everything below budgets in ems so the drop-when-
            // narrow logic survives the UI zoom.
            const float em    = ImGui::GetFontSize();
            auto roomFor = [&](float ems) {
                return ImGui::GetContentRegionAvail().x > ems * em;
            };

            const auto mode = controller->getMode();
            const char* modeStr = "?";
            ImU32       modeCol = pal.textDim;
            switch (mode) {
                case EmulationController::Mode::Running:
                    modeStr = "RUN";  modeCol = pal.ok;   break;
                case EmulationController::Mode::Stopped:
                    modeStr = "STOP"; modeCol = pal.warn; break;
                case EmulationController::Mode::Step:
                    modeStr = "STEP"; modeCol = pal.info; break;
            }
            // Under the lock: this is live soft-switch state the worker
            // rewrites as the guest flips $C050-$C057, and it is copied out
            // as a struct, so an unlocked read can straddle a change.
            Memory::DisplayState state;
            { auto st = controller->lockState(); state = st.memory().getDisplayState(); }
            const char* gfx = state.textMode ? "TEXT"
                            : state.hiRes    ? (state.mixedMode ? "HGR+TXT" : "HGR")
                                             : (state.mixedMode ? "LGR+TXT" : "LGR");
            const auto& cfg = pom2::profileConfig(activeProfile);

            // ── Machine · mode · graphics (always shown) ─────────────────
            ImGui::TextColored(u32(pal.textDim), "%.*s",
                               static_cast<int>(cfg.displayName.size()),
                               cfg.displayName.data());
            pom2::verticalRule();
            ImGui::TextColored(u32(modeCol), "%s", modeStr);
            pom2::verticalRule();
            ImGui::TextColored(u32(pal.textDim), "%s", gfx);
            // Host input recording / playback (File menu).
            switch (controller->inputJournalMode()) {
                case EmulationController::InputJournalMode::Recording:
                    pom2::verticalRule();
                    ImGui::TextColored(u32(pal.danger), ICON_FA_CIRCLE " REC");
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Recording host input - File > Stop recording input");
                    break;
                case EmulationController::InputJournalMode::Playing:
                    pom2::verticalRule();
                    ImGui::TextColored(u32(pal.info), ICON_FA_PLAY " PLAY");
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Playing a recording of host input: the keyboard and\nthe mouse are not heard until it ends.");
                    break;
                default: break;
            }

            // ── Mounted media, every bay, each with its own access LED ───
            // Walked off the SlotBus rather than the named card aliases so a
            // second Disk II, a second CFFA or a SmartPort's two units all
            // appear — the aliases only ever remember one card per kind.
            //
            // The bar is one line and the machine can carry a lot of media,
            // so each entry is added only while `roomFor` still says yes and
            // the rest are dropped silently. Entries go slot 7 down to 1,
            // then each card's drives/bays ascending — the order the Drives
            // rack uses (`renderDriveRackWindow`), which is the //e slot
            // scan — so the bar reads as a flattened copy of that rack and
            // a given machine's layout stays put instead of reshuffling as
            // drives spin up.
            //
            // LED semantics differ per bay and that is deliberate: a Disk II
            // lights on real spindle motion, while a block device has no
            // mechanics and instead bleeds off an activity counter
            // (`Block512Backing::isBusy`). SmartPort units expose no activity
            // signal at all, so theirs stays dark — better an honest dark LED
            // than one that never means anything.
            //
            // Built as a VALUE snapshot under `stateMutex`, then rendered
            // with the lock released. Both halves matter: `getDiskPath()`
            // hands back a reference into live `DiskImage` state that the AI
            // server's HTTP thread rewrites on /disk and /eject, and holding
            // `stateMutex` across ImGui calls is what deadlocked the memory
            // viewer (a non-recursive mutex, and ImGui callbacks can re-enter
            // host code). Snapshot, unlock, draw.
            struct MediaRow {
                bool        active = false;
                const char* icon   = nullptr;
                std::string label;
                std::string tip;
                // Identity, so a click on the chip can act on the exact bay
                // it names. `index` is the Disk II drive or the media bay;
                // `slot < 0` is a //c+ on-board Sony mechanism (no slot
                // card owns it) and `index` is then its drive number.
                int         slot   = 0;
                int         index  = 0;
                bool        diskII = false;
                bool        dirty  = false;   // unsaved changes pending
            };
            std::vector<MediaRow> mediaRows;
            auto baseName = [](const std::string& p) {
                return pom2::utf8(pom2::fsPath(p).filename());
            };
            // The //c+'s Sony mechanisms (internal, then the connected
            // externals) lead, as they do in the Drives rack: they are not
            // slot-card bays, so the bus walk below never sees them. Taken
            // BEFORE the state lock — `captureDisk35` takes it itself and it
            // is non-recursive.
            if (activeProfile == pom2::SystemProfile::AppleIIcPlus) {
                const auto sony =
                    storageCoordinator_->captureDisk35(*controller, true);
                for (int drv = 0; drv < 3; ++drv) {
                    const auto& info = sony.drives[drv];
                    if (!info.connected || !info.loaded || info.path.empty())
                        continue;
                    const std::string where =
                        drv == 0 ? std::string("Internal")
                                 : "External " + std::to_string(drv);
                    mediaRows.push_back(
                        { info.motorOn, ICON_FA_FLOPPY_DISK,
                          baseName(info.path),
                          "Apple 3.5\" · " + where + " — track " +
                              std::to_string(info.track) + "\n" + info.path,
                          /*slot=*/-1, drv, /*diskII=*/false,
                          info.hasUnsavedChanges });
                }
            }
            {
                auto st = controller->lockState();
                for (int slot = 7; slot >= 1; --slot) {
                    SlotPeripheral* per =
                        st.memory().slotBus().peripheral(slot);
                    if (!per) continue;

                    if (auto* d2 = dynamic_cast<DiskIICard*>(per)) {
                        for (int drv = 0; drv < 2; ++drv) {
                            if (!d2->isDiskLoaded(drv)) continue;
                            // Only the SELECTED drive's motor turns: a Disk II
                            // controller drives one spindle at a time.
                            const bool spinning =
                                d2->isMotorOn() && d2->getActiveDrive() == drv;
                            const std::string path = d2->getDiskPath(drv);
                            mediaRows.push_back(
                                { spinning, ICON_FA_FLOPPY_DISK,
                                  baseName(path),
                                  "Slot " + std::to_string(d2->getSlot()) +
                                      ", drive " + std::to_string(drv + 1) +
                                      " — track " +
                                      std::to_string(d2->getCurrentTrack(drv)) +
                                      "\n" + path,
                                  d2->getSlot(), drv, /*diskII=*/true,
                                  d2->hasUnsavedChanges(drv) });
                        }
                        continue;
                    }

                    // Everything else that can hold an image advertises bays,
                    // and each bay reports its own activity — a SmartPort's
                    // two units light independently, which a card-wide flag
                    // could not express.
                    auto* media = dynamic_cast<pom2::MountableMediaCard*>(per);
                    if (!media) continue;

                    for (int bay = 0; bay < media->bayCount(); ++bay) {
                        const pom2::MediaBayInfo info = media->bayInfo(bay);
                        if (!info.loaded || info.path.empty()) continue;
                        std::string tip = "Slot " + std::to_string(slot);
                        if (media->bayCount() > 1)
                            tip += ", bay " + std::to_string(bay + 1);
                        if (!info.kindLabel.empty())
                            tip += " — " + info.kindLabel;
                        tip += "\n" + info.path;
                        mediaRows.push_back({ info.busy, ICON_FA_HARD_DRIVE,
                                              baseName(info.path),
                                              std::move(tip),
                                              slot, bay, /*diskII=*/false,
                                              info.hasUnsavedChanges });
                    }
                }
            }
            {
                const float lineH = ImGui::GetFrameHeight();
                int rowIdx = 0;
                for (const MediaRow& row : mediaRows) {
                    // 6 ems of chrome (rule + dot + icon + padding) plus the
                    // label itself, measured rather than guessed so a long
                    // filename cannot push the row off the end of the bar.
                    const float need =
                        6.0f * em + ImGui::CalcTextSize(row.label.c_str()).x;
                    if (ImGui::GetContentRegionAvail().x <= need) break;
                    ImGui::PushID(rowIdx++);
                    pom2::verticalRule();
                    pom2::indicatorDot(row.active, pal.warn, 4.0f, lineH);
                    // Each chip is a control, not a label: clicking it opens
                    // an eject menu for THAT bay. Brightening on hover is what
                    // says so — a status bar is read as read-only furniture
                    // until something under the pointer reacts.
                    //
                    // Reserved as a REAL item (an InvisibleButton the exact
                    // size of the text) and painted through the draw list,
                    // rather than drawn as text with a hand-rolled
                    // IsMouseHoveringRect. That call is not z-order aware, so
                    // the chip lit up through anything drawn over it — its own
                    // eject popup included — while the click, which goes
                    // through IsItemClicked, correctly did not. One item now
                    // answers hover, tooltip and click alike.
                    const std::string chip =
                        std::string(row.icon) + " " + row.label;
                    const ImVec2 chipSz  = ImGui::CalcTextSize(chip.c_str());
                    const ImVec2 chipPos = ImGui::GetCursorScreenPos();
                    ImGui::InvisibleButton(
                        "##chip", ImVec2(ImMax(chipSz.x, 1.0f), lineH));
                    const bool hot = ImGui::IsItemHovered();
                    ImGui::GetWindowDrawList()->AddText(
                        ImVec2(chipPos.x,
                               chipPos.y + (lineH - chipSz.y) * 0.5f),
                        hot ? pal.accent
                            : (row.active ? pal.text : pal.textDim),
                        chip.c_str());
                    if (hot)
                        ImGui::SetTooltip("%s\n\nClick to eject.",
                                          row.tip.c_str());
                    // A menu rather than eject-on-click: the bar is a dense
                    // strip of small targets right under the screen, and an
                    // accidental click would pull a disk out from under a
                    // running program. One extra click also buys room to name
                    // the bay and to warn about unsaved changes.
                    if (ImGui::IsItemClicked()) ImGui::OpenPopup("##ejectmenu");
                    if (ImGui::BeginPopup("##ejectmenu")) {
                        ImGui::TextDisabled("%s", row.tip.c_str());
                        ImGui::Separator();
                        if (row.dirty)
                            ImGui::TextColored(
                                u32(pal.warn),
                                "Unsaved changes — ejecting writes them back\n"
                                "if write-back is on for this drive, and drops\n"
                                "them if it is not.");
                        if (ImGui::MenuItem(ICON_FA_EJECT " Eject"))
                            ejectMediaBay(row.slot, row.index, row.diskII);
                        ImGui::EndPopup();
                    }
                    ImGui::PopID();
                }
            }

            // ── Mouse capture ────────────────────────────────────────────
            // The ONLY capture indicator now that the on-screen caption is
            // gone — this is the badge a user looks for when the pointer
            // "disappeared". Only ever shown while captured.
            if (mouseGrabbed_ && roomFor(9.0f)) {
                pom2::verticalRule();
                ImGui::TextColored(u32(pal.accent),
                                   ICON_FA_ARROW_POINTER " GRAB");
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip(
                        "The host pointer is captured and feeding the Mouse\n"
                        "Card: motion no longer stops at the edge of the\n"
                        "screen widget, and the OS cursor is hidden.\n"
                        "Ctrl+Alt+G or a middle click gives it back.");
                // Spell the way out in full, in the bar, for a good while
                // after the capture — long enough to read without hunting
                // for a tooltip, and it costs nothing but bar width. It is
                // written out rather than left to the tooltip above because
                // a user who cannot find their pointer is not in a mood to
                // go hovering things to find out why.
                if (lastFrameTime < mouseGrabHintUntil_ && roomFor(30.0f)) {
                    ImGui::SameLine();
                    ImGui::TextColored(u32(pal.textDim),
                                       ICON_FA_ARROW_RIGHT
                                       " Ctrl+Alt+G or middle click to release");
                }
            } else if (!mouseGrabbed_ && screenHovered_ && !mouseAbsoluteActive_ &&
                       mouseCoordinator_->capture().plugged() && roomFor(30.0f)) {
                // Not captured, but the pointer is over the emulated screen
                // with a Mouse Card on the bus — the exact moment the user is
                // about to wonder why the guest cursor won't follow theirs.
                // Say how to hand it over, here rather than on the screen:
                // the on-screen captions were removed for being noise over a
                // running game, and this is the same information in the one
                // place that is already a status surface.
                //
                // `screenHovered_` is ImGui's z-order-aware verdict from
                // renderScreenWindow(), which runs earlier this frame — so a
                // menu or a docked panel drawn over the screen correctly
                // suppresses the hint. Gated on a card being plugged because
                // `shouldToggleGrab` would refuse to capture without one, and
                // advertising a shortcut that then does nothing is worse than
                // silence.
                pom2::verticalRule();
                ImGui::TextColored(u32(pal.textDim),
                                   ICON_FA_ARROW_POINTER
                                   " Ctrl+Alt+G or middle click to capture");
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip(
                        "The Mouse Card is a relative device: uncaptured, "
                        "your pointer\nstops at the edge of the screen "
                        "widget while the guest cursor\nstill has clamp "
                        "window left, and the two drift apart.\n"
                        "Capturing hides the OS cursor and feeds every delta "
                        "to the guest.");
            }

            // ── Host caps-lock ───────────────────────────────────────────
            // Only ever shown when ON: a permanent "CAPS off" badge would be
            // noise. Explains the classic "the game ignores my keys" report.
            if (hostCapsLock_ && roomFor(8.0f)) {
                pom2::verticalRule();
                ImGui::TextColored(u32(pal.warn), ICON_FA_KEYBOARD " CAPS");
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip(
                        "Host caps-lock is on — every letter reaches the\n"
                        "Apple II as uppercase. Harmless on II/II+ (which\n"
                        "are uppercase-only) but breaks lowercase input on\n"
                        "//e and //c software.");
            }

            // A print in progress has to be visible without the paper tray
            // being open: the printer runs at 250 cps of the machine's time,
            // so a page takes minutes at x1, and with the real handshake
            // enabled the guest is deliberately frozen for that whole
            // stretch. Unexplained, that reads as a hung emulator.
            bool printing = false;
            size_t printQueue = 0;
            if (auto* mech = printerCoordinator_->mechanism(); mech && imageWriter) {
                auto lk = mech->lock();   // the CPU thread drives it (PrinterMechanism.h)
                printing = imageWriter->busy();
                printQueue = imageWriter->pendingBytes();
            }
            if (printing) {
                const bool waiting =
                    printerBackPressure &&
                    printerCoordinator_->captureHost(*controller).grapplerBusy;
                pom2::verticalRule();
                ImGui::TextColored(u32(pal.warn),
                                   ICON_FA_PRINT " printing %zu B%s",
                                   printQueue,
                                   waiting ? " (Apple II waiting)" : "");
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip(
                        "The ImageWriter is still laying this job down at "
                        "its real speed, in the machine's time (faster at x2,\n"
                        "stopped while paused). Devices → Printers & serial → ImageWriter II to "
                        "watch the sheet, or \"Print now\" to skip the wait.");
            }

            // Transient disk load / boot (and other) status messages, shown
            // right-aligned and auto-expiring (tapeStatusUntil). This is the
            // text that used to float in a separate overlay near the bottom.
            if (!tapeStatusMessage.empty() && lastFrameTime < tapeStatusUntil) {
                const float msgW = ImGui::CalcTextSize(
                    tapeStatusMessage.c_str()).x;
                const float avail = ImGui::GetContentRegionAvail().x;
                if (avail > msgW) {
                    ImGui::SameLine(0.0f, avail - msgW);
                } else {
                    ImGui::SameLine();
                }
                ImGui::TextColored(
                    ImGui::ColorConvertU32ToFloat4(pom2::palette().accent),
                    "%s", tapeStatusMessage.c_str());
            }
            ImGui::EndMenuBar();
        }
    }
    ImGui::End();
}
