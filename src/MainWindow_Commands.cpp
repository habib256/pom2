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
#include "commandpalette/CommandPalette_ImGui.h"
#include "commandpalette/QuickSlotCommands.h"
#include "commandpalette/CardShortcutCommands.h"
#include "Apple2Display.h"
#include "DebugCoordinator.h"
#include "debugger/Debugger_ImGui.h"
#include "DevicePanelCoordinator.h"
#include "EmulationController.h"
#include "MouseCoordinator.h"
#include "Pom2Theme.h"
#include "SlowMotion.h"
#include "SystemProfile.h"
#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace {
using Mode = Apple2Display::HiResMode;
struct DisplayChoice {
    const char* id;
    Mode mode;
    const char* menu;
    const char* palette;
    const char* tip;
};

// The menu and the palette have distinct wording but select the same modes.
constexpr DisplayChoice displayChoices[] = {
    {"disp.ntsc", Mode::ColorNTSC, "NTSC (MAME)", "NTSC (MAME)",
     "7-bit artifact LUT — the canonical composite look."},
    {"disp.ntscmed", Mode::ColorCompMedium, "NTSC (MAME) — medium", "NTSC (MAME) medium",
     "composite_color_mode 1: biases 4-dot colour runs (uglier 40-col text)."},
    {"disp.ntsc4bit", Mode::ColorComp4Bit, "NTSC (MAME) — 4-bit square", "NTSC (MAME) 4-bit square",
     "composite_color_mode 2: each 4-dot nibble → palette index, sharp edges."},
    {"disp.oegpu", Mode::ColorCompositeOE, "Composite (OpenEmulator, GPU)", "Composite (OpenEmulator, GPU)",
     "True subcarrier demodulation in a GLSL shader (tuned in CRT Settings)."},
    {"disp.oecpu", Mode::ColorCompositeOECpu, "Composite (OpenEmulator, CPU)", "Composite (OpenEmulator, CPU)",
     "Same OpenEmulator demodulation computed on the CPU into the\n"
             "framebuffer — no GLSL shader. Works without a GL shader path\n"
             "and lets you A/B the two. The CRT effects still apply."},
    {"disp.applewin", Mode::ColorAppleWin, "AppleWin NTSC (TV line blur)", "AppleWin NTSC (TV line blur)",
     nullptr},
    {"disp.rgb", Mode::ChatMauveRGB, "RGB card — Le Chat Mauve", "RGB card - Le Chat Mauve",
     nullptr},
    {"disp.mono", Mode::MonoWhite, "Monochrome — White", "Monochrome white",
     nullptr},
    {"disp.green", Mode::MonoGreen, "Monochrome — Green (P31)", "Monochrome green (P31)",
     nullptr},
    {"disp.amber", Mode::MonoAmber, "Monochrome — Amber", "Monochrome amber",
     nullptr},
};

bool available(const DisplayChoice& choice, bool rgbPlugged)
{
    return choice.mode != Mode::ChatMauveRGB || rgbPlugged;
}

void selectDisplay(Apple2Display& display, Mode mode)
{
    if (mode == Mode::ColorAppleWin)
        display.setAppleWinSubMode(Apple2Display::AppleWinSubMode::Tv);
    // Reset the decoder and phosphor history under demodMutex. The AI
    // server can be reading the same buffers for a screenshot.
    display.setHiResModeSynced(mode);
}
} // namespace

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
    const auto& quick = pom2::quickSlotCommands();
    const auto addQuick = [&](const pom2::QuickSlotCommand& cmd) {
        add(cmd.id.c_str(), "File", cmd.paletteLabel, cmd.shortcut.c_str());
    };
    for (std::size_t i = 0; i < quick.saves.size(); ++i) {
        addQuick(quick.saves[i]);
        addQuick(quick.loads[i]);
    }
    addQuick(quick.saveNew);
    addQuick(quick.undo);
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
        kioskMode() ? "Leave full screen (kiosk)" : "Full screen (kiosk)",
        "Ctrl+Alt+F / F10", true, kioskMode());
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
        add("speed.8x", "Machine", "Speed 8x — whole machine", "", true, cur == vt.cyclesPerFrame * 8);
        char buf[64];
        add("speed.max", "Machine", "Speed MAX (uncapped, no sound)", "", true,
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
        const bool rgb = devicePanelCoordinator_->captureInventory().chatMauvePlugged();
        for (const auto& choice : displayChoices)
            add(choice.id, "Display", choice.palette, "", available(choice, rgb), cur == choice.mode);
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
    const auto cards = pom2::cardShortcutCommands(cardShortcutMachine(),
        static_cast<int>(display->cardMonitor()), premiumSoftCardTicked());
    for (const auto& card : cards)
        add(card.id.c_str(), card.category, card.label, "", card.enabled, card.checked);

    // ── Media ────────────────────────────────────────────────────────────
    add("media.ejectall", "Media", "Eject all disks");

    cmdPalette->setCommands(std::move(cmds));
    const auto r = cmdPalette->render(pom2::palette());
    if (r.executed) runCommand(r.commandId);
}

void MainWindow::runCommand(const std::string& id)
{
    auto toggle = [](bool& f) { f = !f; };

#ifndef __EMSCRIPTEN__
    if (id == "session.save") { sessionFilePicker_.open(true); return; }
    if (id == "session.open") { sessionFilePicker_.open(false); return; }
    if (const auto* quick = pom2::quickSlotCommands().find(id)) {
        runQuickSlot(quick->action, quick->slot);
        return;
    }
#endif

    // Machine
    if (id == "machine.run")        { controller->setMode(EmulationController::Mode::Running); return; }
    if (id == "machine.pause")      { controller->setMode(EmulationController::Mode::Stopped);
                                      debuggerPanel->focusOnUserPause(); return; }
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
        else if (id == "speed.8x")  controller->setCyclesPerFrame(vt.cyclesPerFrame * 8);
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
    for (const auto& choice : displayChoices) {
        if (id == choice.id) {
            selectDisplay(*display, choice.mode);
            return;
        }
    }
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
        uiThemePending_ = true;
        return;
    }
    if (id == "ui.zoomin")  { stepUiScale(1); return; }
    if (id == "ui.zoomout") { stepUiScale(-1); return; }
    if (id == "ui.zoom100") { setUiScale(1.0f); return; }

    // Panels: one lookup in the registry. This used to be a 38-row table of
    // id → &showXxx, kept in step by hand with the 38 rows that BUILT those
    // commands 80 lines above and with the menu rows that toggle the same
    // flags. `runPanelCommand` returns false for a non-panel id, so the
    // handling below it is unchanged.
    if (runPanelCommand(id)) return;
    if (runCardShortcutCommand(id)) return;

    if (id == "media.ejectall") { ejectAllDisks(); return; }
}

bool MainWindow::runCardShortcutCommand(const std::string& id)
{
    if (id.rfind("gfx.", 0) != 0 && id.rfind("mega.", 0) != 0 && id.rfind("z80.", 0) != 0)
        return false;

    // The profile or slot plan may have changed since the palette opened.
    const auto machine = cardShortcutMachine();
    const auto commands = pom2::cardShortcutCommands(machine,
        static_cast<int>(display->cardMonitor()), premiumSoftCardTicked());
    const auto* command = pom2::enabledCardCommand(commands, id);
    if (!command) return false;

    applyCardShortcutAction(command->action, machine);
    return true;
}

// The colour-pipeline picks for the Display menu.
void MainWindow::renderColorPipelineItems()
{
    const Apple2Display::HiResMode cur = display->getHiResMode();
    const bool rgb = devicePanelCoordinator_->captureInventory().chatMauvePlugged();
    for (const auto& choice : displayChoices) {
        if (ImGui::MenuItem(choice.menu, nullptr, cur == choice.mode, available(choice, rgb)))
            selectDisplay(*display, choice.mode);
        if (choice.tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", choice.tip);
    }
}
