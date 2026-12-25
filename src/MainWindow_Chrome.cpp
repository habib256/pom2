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
#include "RecentDisksMenu.h"
#include "diskcommander/DiskCommander_ImGui.h"
#include "commandpalette/QuickSlotCommands.h"
#include "BrowserFiles.h"
#include "TextScreenCapture.h"
#include "DebugCoordinator.h"
#include "debugger/Debugger_ImGui.h"
#include "DevicePanelCoordinator.h"
#include "EmulationController.h"
#include "MouseCoordinator.h"
#include "IconsFontAwesome6.h"
#include "HardwareMenu.h"
#include "Memory.h"
#include "PanelCatalog.h"
#include "PanelRegistry.h"
#include "Pom2Theme.h"
#include "Settings.h"
#include "Apple2Display.h"
#include "SystemProfile.h"
#include "Utf8Path.h"
#include "imgui.h"

#include <GLFW/glfw3.h>
#include <algorithm>
#include <cstdio>
#include <string>

void MainWindow::noteLibraryRecent(const std::string& path)
{
    if (path.empty()) return;
    auto it = std::find(libraryRecents_.begin(), libraryRecents_.end(), path);
    if (it != libraryRecents_.end()) libraryRecents_.erase(it);
    libraryRecents_.insert(libraryRecents_.begin(), path);
    if (libraryRecents_.size() > kMaxLibraryRecents)
        libraryRecents_.resize(kMaxLibraryRecents);
}

void MainWindow::renderMenuBar()
{
    if (!ImGui::BeginMainMenuBar()) return;

    const pom2::HardwareMenu hardware{*controller, *settings, settingsReadOnly(),
                                      [this] { (void)restartEmulationFromSettings(); }};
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
        pom2::openMenuIfAsked(pom2::kRecentDisksMenu);
        if (const auto chosen = pom2::recentDisksMenu(libraryRecents_); !chosen.empty()) {
            std::string error;
            const bool ok = insertAndBootImage(chosen, error);
            tapeStatusMessage = ok ? "Booting " + chosen : "Cannot boot disk: " + error;
            tapeStatusUntil = lastFrameTime + (ok ? 5.0 : 10.0);
        }
        renderRebuiltDiskMenuItem();
        panelMenuItem(pom2::PanelId::DiskLibrary);
        if (ImGui::MenuItem("Disk Commander…")) diskCommander_->open();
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
            ImGui::SetTooltip("The Applesoft or Integer BASIC program in memory as text, in the listings\n"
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
            const auto& quick = pom2::quickSlotCommands();
            const auto item = [&](const pom2::QuickSlotCommand& cmd) {
                if (ImGui::MenuItem(cmd.menuLabel.c_str(), cmd.shortcut.c_str()))
                    runQuickSlot(cmd.action, cmd.slot);
            };
            for (const auto& cmd : quick.saves) item(cmd);
            ImGui::Separator();
            for (const auto& cmd : quick.loads) item(cmd);
            ImGui::Separator();
            item(quick.saveNew);
            item(quick.undo);
            ImGui::TextDisabled("Slots: %s", pom2::utf8(quickSlots_.directory()).c_str());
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

    pom2::openMenuIfAsked("Machine");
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
            debuggerPanel->focusOnUserPause();   // an open Debugger only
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
        hardware.cpu(activeProfile);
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
        hardware.wiring(activeProfile);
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
        hardware.accelerators(activeProfile);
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
                // The shape COMPUTED for a correctly adjusted monitor,
                // which is none of the three above. Labelled with the live
                // number because it follows the video standard: 1.225 on NTSC
                // ([B] Sather, CpuClock.h) and [F] ~1.51 on PAL, where the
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
        // A card with its own picture (Videoterm, UltraTerm, VidHD) opens it
        // as a tab by itself (MainWindow_CardMonitor.cpp); this row reopens
        // it once closed. It was in no menu until 2026-12-22 (palette only).
        panelMenuItem(pom2::PanelId::CardMonitor);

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

    // Existing profiles keep their menu. A new profile starts compact.
    // Preserve open windows, keyboard commands and breakpoint handling.
    bool advanced = settings->getBool("advanced_tools", false);
    pom2::openMenuIfAsked("View");
    if (ImGui::BeginMenu("View")) {
        // ── Full screen = kiosk ─────────────────────────────────────────
        // There is no separate "full screen": going full screen IS kiosk
        // mode (exclusive full-screen, chrome-free, settings read-only).
        // The machine keeps running across the switch — no state is lost.
        if (ImGui::MenuItem(ICON_FA_EXPAND " Full screen (kiosk)",
                            "Ctrl+Alt+F", kioskMode())) {
            toggleKioskMode();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "Exclusive full screen with no UI chrome — the kiosk view.\n"
                "Ctrl+Alt+F (or F10) toggles back; the emulated machine\n"
                "keeps running across the switch, so nothing is lost.\n"
                "Settings are not written while in kiosk.");

        if (ImGui::MenuItem("Advanced tools", nullptr, &advanced)) {
            settings->setBool("advanced_tools", advanced);
            if (!settingsReadOnly()) settings->save();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Show debugging and external control in Tools, and Basic Dev in Layout.\n"
                              "Open windows and keyboard shortcuts remain available.");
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
            if (advanced) layoutItem(ICON_FA_BUG "  Basic Dev", DockLayout::Debug,
                       "The Apple II screen on the left, the Debugger on the right\n"
                       "with the Watch window under it.");
            // Previous layout, the user's own layouts, Save as / Manage.
            layoutMenuRows();
            ImGui::Separator();
            ImGui::TextDisabled("Drag any tab to re-dock; layout is saved.");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "Docks persist in imgui.ini in POM2's configuration directory.\n"
                    "Slot-numbered panels (Disk II, HDV, SmartPort, Printer)\n"
                    "build their title at runtime, so presets can't\n"
                    "place them — dock them once and they stay put.");
            ImGui::EndMenu();
        }
        ImGui::Separator();

        renderAppearanceMenu();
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
            ImGui::SetTooltip("Design sound effects for the Apple II's 1-bit speaker: 70 built-in\n"
                              "cues, a pitch and duration curve, live preview, and an assembler\n"
                              "export of the table your program plays through $C030.");
        panelMenuItem(pom2::PanelId::AyKeys);

        if (advanced) {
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
        } else {
            ImGui::TextDisabled("Debugging: View > Advanced tools");
        }
        // The ADTPro Server (once "Real hardware") was in the panel catalog,
        // so the palette, but in no menu from the day it landed: the docs
        // said Tools > Real hardware and the owner looked for it there
        // (2026-12-08). It is ALWAYS in the menu, Advanced tools or not
        // (owner's ruling): it serves a real Apple II on the host's serial
        // port, not a debugging aid. The AI control server stays behind it.
        const bool aiShown = advanced && !panels_.hidden(pom2::PanelId::AiControl);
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
