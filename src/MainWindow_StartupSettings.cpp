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

#include "Apple2Display.h"
#include "CpuClock.h"
#include "EmulationController.h"
#include "FloppyEmuDevice.h"
#include "HgrPaintEditor.h"
#include "PanelCatalog.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "SettingsList.h"
#include "Utf8Path.h"
#include "Voxel3DRenderer.h"
#include "diskinspector/DiskInspectorView.h"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>

void MainWindow::restoreStartupSettings()
{
    restoreStartupVideoMode();
    loadPanelVisibility();
    restoreFloppyEmuSettings();
    restorePaintSettings();
    restorePageMonitorSettings();
    diskInspector_.setFadeSeconds(settings->getFloat("disk_inspector_fade", pom2::diskview::kDefaultFadeSeconds));
    restoreTextEditorSettings();
    controller->rewind().setEnabled(settings->getBool("rewind_enabled", false));
    // History length, in seconds → frames at THIS profile's refresh rate.
    // The panel writes the key (renderRewindWindow); without this read the
    // ring silently came back at its 30 s default on every launch.
    {
        const int histSec = settings->getInt("rewind_history_seconds", 0);
        if (histSec >= 5 && histSec <= 120) {
            const int hz =
                pom2VideoTiming(controller->getVideoStandard()).refreshHz;
            controller->rewind().setMaxFrames(
                static_cast<size_t>(histSec) * static_cast<size_t>(hz));
        }
    }
    restoreJoystickSettings();
    restorePrinterSettings();   // MainWindow_Printer.cpp
    diskTurboWhileMotor = settings->getBool("disk_turbo",      diskTurboWhileMotor);
    // Dallas DS1216E "No-Slot Clock" — under the motherboard ROM
    // (Monitor on a II+, $C300/$C800 on a //e) AND under the ROM of
    // the card in `nsclock_slot` (default 1, the Grappler+): the
    // ProDOS NSC drivers scan slot ROMs, and on a II+ nothing else.
    // Default ON (battery-backed RTC for all profiles incl. //c,
    // which never had a slot to host a ThunderClock card).
    controller->noSlotClock().setEnabled(
        settings->getBool("nsclock_enable", true));
    controller->noSlotClock().setSlot(
        settings->getInt("nsclock_slot", 1));
    // Zip Chip in the CPU socket (ZipChip.h) — off by default.
    controller->zipChip().setBootFast(settings->getBool("zip_chip_boot_fast", true));
    controller->setZipChipInstalled(settings->getBool("zip_chip", false));
    // FASTChip //e, the other socket part (FastChip.h) — off by default;
    // the Zip Chip wins if a hand-edited file asks for both.
    controller->fastChip().setPowerOnSpeed(
        static_cast<uint8_t>(std::clamp(settings->getInt("fast_chip_speed", pom2::FastChip::kSpeedMax),
                                        0, int(pom2::FastChip::kSpeedMax))));
    if (!controller->zipChipInstalled())
        controller->setFastChipInstalled(settings->getBool("fast_chip", false));
    restoreStartupDisplaySettings();
    loadAppearanceSettings();
    // Docking: has a layout already been seeded into imgui.ini? Without
    // this the default layout would be rebuilt on every launch, throwing
    // away whatever the user had docked.
    dockSeeded_ = settings->getBool("ui_dock_seeded", false);
    libraryFavourites_ = pom2::splitSettingList(settings->getString("library_favourites", ""));
    libraryRecents_    = pom2::splitSettingList(settings->getString("library_recents", ""));
    if (libraryRecents_.size() > kMaxLibraryRecents)
        libraryRecents_.resize(kMaxLibraryRecents);
#ifdef __EMSCRIPTEN__
    // Browser startup is intentionally chrome-light: keep only the menu,
    // toolbar, Apple II Screen window, and bottom status bar. Users can
    // still open panels from the menus after boot.
    //
    // FIRST VISIT ONLY, since 2026-09-01. This block used to run on every
    // browser launch, which was harmless while the browser build had no
    // persistence at all and actively wrong once it did: the settings
    // store had just restored the visitor's panels three lines above
    // (loadPanelVisibility), and this closed every one of them again. A
    // returning visitor gets what they left; a new one gets the curated
    // opening. `empty()` is the honest test — no state.cfg in IDBFS, or
    // an IDBFS that could not be read.
    if (settings->empty()) {
        display->setHiResMode(Apple2Display::HiResMode::ColorCompMedium);
        lastColorHiResMode_ = Apple2Display::HiResMode::ColorCompMedium;
        // Was 28 assignments naming 28 panels, which meant every panel
        // added after it was written stayed open on the browser build —
        // the list could only rot in one direction. The registry knows
        // all of them.
        hideAllPanels();
        monitorArtworkEnabled = false;
        // …except the greeting a browser user with no ROM still needs:
        // the constructor opened it above, and chrome-light is about
        // chrome.
        if (!romLoaded_) show(pom2::PanelId::Welcome) = true;
    }
    // Seed the Apple II Screen alone (2026-10-23; it used to open beside
    // Drives, `wasm_screen_drives_layout`). Once per visitor, returning
    // ones included, so a layout from that time gets it once too; later
    // visits keep their panels and docking through state.cfg and
    // imgui.ini. The Emulation preset still assigns the storage panels
    // to a right column, so one opened from the menus docks there
    // instead of floating over the screen. Also when imgui.ini is missing:
    // ImGui writes it after 5 s, and a first visit shorter than that kept
    // the flag without the layout.
    if (std::error_code ec; !settings->getBool("wasm_screen_only_layout", false) ||
        !std::filesystem::exists(pom2::userConfigDir() / "imgui.ini", ec)) {
        hideAllPanels();
        if (!romLoaded_) show(pom2::PanelId::Welcome) = true;
        dockSeeded_ = true;
        pendingDockLayout_ = DockLayout::Emulation;
        dockLayoutRequested_ = true;
        settings->setBool("wasm_screen_only_layout", true);
    }
#endif
}

void MainWindow::restoreStartupVideoMode()
{
    // Default when the key is absent (fresh install) is the
    // OpenEmulator GPU composite: it is POM2's best-looking colour
    // pipeline and the one the CRT Settings panel is built around. It
    // degrades safely — with no GL shader available `NtscPostProcessor`
    // falls back to the NTSC LUT, so this can't leave a user with a
    // black screen.
    const std::string mode =
        settings->getString("hi_res_mode", "ColorCompositeOE");
    if      (mode == "ColorNTSC")       display->setHiResMode(Apple2Display::HiResMode::ColorNTSC);
    else if (mode == "ColorCompMedium") display->setHiResMode(Apple2Display::HiResMode::ColorCompMedium);
    else if (mode == "ColorComp4Bit")   display->setHiResMode(Apple2Display::HiResMode::ColorComp4Bit);
    else if (mode == "ChatMauveRGB")    display->setHiResMode(Apple2Display::HiResMode::ChatMauveRGB);
    else if (mode == "ColorCompositeOE") display->setHiResMode(Apple2Display::HiResMode::ColorCompositeOE);
    else if (mode == "ColorCompositeOECpu") display->setHiResMode(Apple2Display::HiResMode::ColorCompositeOECpu);
    else if (mode == "MonoWhite")       display->setHiResMode(Apple2Display::HiResMode::MonoWhite);
    else if (mode == "MonoGreen")       display->setHiResMode(Apple2Display::HiResMode::MonoGreen);
    else if (mode == "MonoAmber")       display->setHiResMode(Apple2Display::HiResMode::MonoAmber);
    else if (mode == "ColorAppleWin")   display->setHiResMode(Apple2Display::HiResMode::ColorAppleWin);
    // AppleWin NTSC: only the TV (line-blur) sub-mode is exposed now
    // (Monitor / Idealized were dropped) — force it regardless of any
    // legacy applewin_submode value left in the settings file.
    display->setAppleWinSubMode(Apple2Display::AppleWinSubMode::Tv);

    // Seed the toolbar's colour-side memory from what was just restored,
    // so the first mono → colour round-trip returns to the mode the user
    // is actually looking at rather than to this member's ColorNTSC
    // initialiser. Mattered the moment the default stopped being
    // ColorNTSC.
    {
        const auto m = display->getHiResMode();
        if (m == Apple2Display::HiResMode::MonoWhite ||
            m == Apple2Display::HiResMode::MonoGreen ||
            m == Apple2Display::HiResMode::MonoAmber)
            lastMonoHiResMode_ = m;
        else
            lastColorHiResMode_ = m;
    }
}

void MainWindow::restoreFloppyEmuSettings()
{
    pom2::FloppyEmuMode fm;
    if (pom2::FloppyEmuDevice::modeFromKey(
            settings->getString("floppyemu_mode", "smartporthd"), fm))
        floppyEmu->setMode(fm);
    std::string sd = settings->getString("floppyemu_sd_root", "");
    if (sd.empty()) {
        // The Floppy Emu owns a DEDICATED 'floppyemu/' folder — its
        // virtual SD card, kept separate from the Disk Library's
        // disks_5.4/ ・ disks_3.5/ ・ hdv/. Probe the usual cwd anchors and,
        // if none exists, create it so there's always a clear place
        // to drop images.
        namespace fs = std::filesystem;
        std::error_code ec;
        for (const char* c : { "floppyemu", "../floppyemu",
                               "../../floppyemu" }) {
            if (fs::is_directory(pom2::fsPath(c), ec)) { sd = c; break; }
        }
        if (sd.empty()) {
#ifdef __EMSCRIPTEN__
            fs::create_directories("floppyemu", ec);
            sd = "floppyemu";
#else
            // Never the working directory: that is $HOME from a
            // Linux menu, and Contents/Resources inside a macOS .app
            // (GLFW chdirs there), where a new folder breaks the
            // bundle's signature. The per-user data dir, absolute,
            // so the next launch finds the same card.
            const fs::path own = pom2::userDataDir() / "floppyemu";
            fs::create_directories(own, ec);
            sd = pom2::utf8(own);
#endif
        }
    }
    floppyEmu->setSdRoot(sd);
}

void MainWindow::restorePaintSettings()
{
    hgrpaint::HgrPaintEditor::Session hs;
    hs.mode       = settings->getInt   ("hgr_paint_mode",  0);
    hs.page2      = settings->getBool  ("hgr_paint_page2", false);
    hs.zoomIdx    = settings->getInt   ("hgr_paint_zoom",  2);
    hs.ntscColor  = settings->getBool  ("hgr_paint_ntsc",  true);
    hs.fit        = settings->getBool  ("hgr_paint_fit",   true);
    hs.magnifier  = settings->getBool ("hgr_paint_magnifier", false);
    hs.magnifierSplit = static_cast<float>(settings->getInt("hgr_paint_magnifier_split", 60)) / 100.0f;
    hs.canvasPipeline = settings->getInt("hgr_paint_pipe", 0);
    hs.browserDir = settings->getString("hgr_paint_dir",   "");
    hs.font       = settings->getString("hgr_paint_font",  "");
    hs.fontDir    = settings->getString("hgr_paint_font_dir", "");
    hs.fontRecent = settings->getString("hgr_paint_font_recent", "");
    hs.color       = settings->getInt ("hgr_paint_color", 1);          // White
    hs.color16     = settings->getInt ("hgr_paint_color16", 15);
    hs.secondary   = settings->getInt ("hgr_paint_secondary", 0);      // Black
    hs.secondary16 = settings->getInt ("hgr_paint_secondary16", 0);
    hs.pattern     = settings->getInt ("hgr_paint_pattern", 0);
    hs.patternShift = settings->getInt("hgr_paint_pattern_shift", 0);
    hs.patternNone = settings->getBool("hgr_paint_pattern_none", false);
    hs.patternGreys = settings->getBool("hgr_paint_pattern_greys", false);
    hs.patternShade = settings->getInt ("hgr_paint_pattern_shade", 0);
    hs.recentMixes = settings->getString("hgr_paint_recent_mixes", "");
    hgrPaintEditor->restoreSession(hs);
}

void MainWindow::restoreStartupDisplaySettings()
{
    // The CRT glass settings, per monitor (CrtPresets.h). Builds `ntscFx`
    // with the look of the current display mode; its GL side stays lazy.
    loadCrtSettings();
    crtEffectsEnabled = settings->getBool("crt_effects_enabled",
                                          crtEffectsEnabled);
    monitorArtworkEnabled = settings->getBool("monitor_artwork", monitorArtworkEnabled);
    // Own the renderer up-front (ctor is GL-free; initialize() stays lazy)
    // so the settings panel and persistence can bind to its tunables even
    // before the 3D view is first toggled on.
    if (!voxel3d_) voxel3d_ = std::make_unique<pom2::Voxel3DRenderer>();
    // Same slider-range clamps as the NTSC params above: negative depth
    // extrudes the slab away, fill 0 makes every cube invisible, and
    // ambient >1 flips the diffuse term — all persisted, so a stray
    // Ctrl+click-typed value would survive restarts.
    voxel3d_->voxelDepth  = std::clamp(settings->getFloat("voxel_depth",      voxel3d_->voxelDepth),  0.0f, 12.0f);
    voxel3d_->colorShift  = std::clamp(settings->getFloat("voxel_colorshift", voxel3d_->colorShift),  0.0f, 24.0f);
    voxel3d_->cubeFill    = std::clamp(settings->getFloat("voxel_fill",       voxel3d_->cubeFill),    0.2f, 1.0f);
    voxel3d_->ambient     = std::clamp(settings->getFloat("voxel_ambient",    voxel3d_->ambient),     0.0f, 1.0f);
    voxel3d_->superSample = std::clamp(settings->getInt  ("voxel_supersample", voxel3d_->superSample), 1, 4);
    voxel3d_->mono          = settings->getBool("voxel_mono",          voxel3d_->mono);
    voxel3d_->perColorDepth = settings->getBool("voxel_percolor_depth", voxel3d_->perColorDepth);
    const std::string asp = settings->getString("aspect_mode", "");
    if      (asp == "crt43")    aspectMode = AspectMode::Crt43;
    else if (asp == "integer")  aspectMode = AspectMode::Integer;
    else if (asp == "measured") aspectMode = AspectMode::Measured;
    else if (asp == "square")   aspectMode = AspectMode::Square;
}
