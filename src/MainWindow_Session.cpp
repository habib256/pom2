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

// MainWindow_Session — everything the next launch needs to look like this
// one: the mounted media, the video mode, the panels, the audio levels, the
// window geometry.
//
// Not inline in `~MainWindow()`, which the browser never reaches: the WASM
// build hands its frame loop to `emscripten_set_main_loop_arg(...,
// simulate_infinite_loop=1)`, and that call unwinds `main()` WITHOUT running
// the destructors of its locals, by design (the loop's captured state must
// live as long as the tab). The browser's heartbeat and page events call it
// instead, and IDBFS keeps what it writes.
//
// Everything here is idempotent and safe to run mid-session: the media
// flushes only write media that is dirty, and the settings writes are into
// the in-memory store, which `Settings::save()` commits only when it differs
// from what is already on disk.

#include "MediaWritePolicy.h"
#include "MainWindow.h"
#include "HostPacing.h"
#include "PinchZoom.h"

#include "AiControlServer.h"
#include "AtomicFileReplace.h"
#include "ConfigProfileStore.h"
#include "Apple2Display.h"
#include "AudioCoordinator.h"
#include "CharRomCatalog.h"
#include "CffaCard.h"
#include "CrtEffectStack.h"
#include "Disk35Image.h"
#include "EmulationController.h"
#include "FujiNetCard.h"
#include "HgrPaintEditor.h"
#include "FloppyEmuDevice.h"
#include "ImageWriter.h"
#include "Logger.h"
#include "MediaAutosave.h"
#include "NtscPostProcessor.h"
#include "NetworkCoordinator.h"
#include "PrinterCoordinator.h"
#include "PrinterMechanism.h"
#include "PrinterSoundDevice.h"
#include "ProgramLoad.h"
#include "Pom2Theme.h"
#include "ProDOSHardDiskCard.h"
#include "ResourcePaths.h"
#include "SessionMachine.h"
#include "SessionSettings.h"
#include "Settings.h"
#include "SettingsList.h"
#include "SlotConfigurationCoordinator.h"
#include "StorageCoordinator.h"
#include "SystemProfile.h"
#include "Voxel3DRenderer.h"

#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <mutex>
#include <string>

void MainWindow::persistMediaDiversions()
{
    // A disk that began saving to a copy beside its image (another program
    // rewrote the image) must be remounted as that copy, and the next launch
    // remounts what the keys name. The background autosave finds most of
    // these and tells no key: without this, a crash before the next Apply or
    // clean quit relaunches on the other program's file.
    // As at the quit: a loaded session's machine writes no media keys, and a
    // kiosk none at all. Checked BEFORE the count is taken as seen, so that
    // such a diversion is written on the first frame that may write again.
    if (sessionMachineActive_ || settingsReadOnly()) return;
    // One atomic load a frame; the rewrite runs only when the count moved.
    static std::uint64_t seen = 0;   // one MainWindow per process
    const std::uint64_t epoch = pom2::mediaDiversionEpoch().load(std::memory_order_acquire);
    if (epoch == seen) return;
    seen = epoch;
    storageCoordinator_->persistMediaDiversions(*controller, *settings);
}

void MainWindow::persistSession(bool flushMedia, bool publishSettings)
{
    // Who may call this (ARCH-002). It reads card state and walks the slot
    // bus without `stateMutex`: safe only while nothing else runs the
    // machine. Desktop shutdown stops the worker and configuration
    // capture parks it with MachineHold. The browser's heartbeat and pagehide
    // run on the thread that steps the CPU, there being no worker. A new
    // mid-session caller on the desktop must take the lock instead — say
    // so loudly rather than race.
#ifndef __EMSCRIPTEN__
    if (controller->getMode() != EmulationController::Mode::Stopped) {
        pom2::log().error("Session", "persistSession called with the CPU worker running");
        assert(false && "persistSession needs the CPU worker stopped (ARCH-002)");
    }
#endif
    // Slot media: flushed FIRST, before the settings write that names them.
    {
        // ONE flush per quit, and it goes through `flushSlotMedia` — which
        // takes `stateMutex` around the capture and writes the deferred half
        // with it released.
        //
        // Desktop shutdown has already flushed. Configuration capture
        // skips this slot-media flush (the on-board 3.5" commit below still
        // runs, whatever flushMedia says). Browser persistence flushes media here.
        if (flushMedia) {
            std::string flushError;
            if (!flushSlotMedia(flushError))
                pom2::log().warn("Storage", "session flush: " + flushError);
        }

        // Both drives, and the legacy unsuffixed aliases (`disk_path`,
        // `disk_writeback`) from the lowest-slot card so an older POM2 build
        // reading this file still finds the disk. The HDV keys are written
        // here only (persistSessionSettings): never beside it (TODO G5-8).
        std::lock_guard<pom2::StateMutex> lk(controller->stateMutex());
        const auto snapshot = storageCoordinator_->captureRebuildSnapshot(
            controller->memory().slotBus());
        if (!sessionMachineActive_) storageCoordinator_->persistSessionSettings(*settings, snapshot);
    }

    // The on-board 3.5" disks. Two-phase (StorageCoordinator::
    // commitOnboardDisk35): a save is 800 KB plus two fsyncs, against a
    // machine the browser heartbeat leaves RUNNING. A failed flush leaves the
    // file untouched (atomic temp+rename), but the only copy of the session's
    // writes dies with the process — say so; the drive stays dirty so a
    // heartbeat save retries.
    {
        std::string error;
        if (!storageCoordinator_->commitOnboardDisk35(*controller, error))
            pom2::log().warn("Disk35", "session flush failed for " + error);
    }
    // The paths only once the writes have landed: the commit above can find
    // the image changed by another program and save the guest's disk to a
    // sibling, and the key must name that sibling.
    struct Disk35SessionState {
        bool        loaded = false;
        bool        writeBack = false;
        std::string path;
    };
    std::array<Disk35SessionState, 3> onboard35{};
    std::array<bool, 3> sonyConnected{};
    {
        std::lock_guard<pom2::StateMutex> lk(controller->stateMutex());
        for (int drive = 1; drive < 3; ++drive)
            sonyConnected[drive] = controller->externalSony35Connected(drive);
        for (std::size_t i = 0; i < 3; ++i) {
            const pom2::Disk35Image& image = controller->disk35(static_cast<int>(i));
            onboard35[i].loaded    = image.isLoaded();
            onboard35[i].writeBack = image.isWriteBackEnabled();
            // The guest's disk (a diverted mount's sibling), as the Disk II's.
            if (onboard35[i].loaded) onboard35[i].path = image.persistedPath();
        }
    }
    // Paths AND the write-back flag: without its key a drive comes back at
    // mediaWritableByDefault(), not as the user left it. Written with the SAME prefix + suffix the
    // restore reads them with (MainWindow_Startup.cpp), so that
    // tools/check_settings_keys.sh sees one key on both sides: do not spell
    // them out per drive.
    for (std::size_t i = 0; !sessionMachineActive_ && i < onboard35.size(); ++i) {
        const std::string suffix = std::to_string(i + 1);
        settings->setString("disk35_path_" + suffix,
                            onboard35[i].loaded ? onboard35[i].path : std::string());
        settings->setBool("disk35_writeback_" + suffix, pom2::persistedWriteBack(onboard35[i].writeBack));
        if (i > 0)   // the internal drive is always connected
            settings->setBool("disk35_connected_" + suffix, sonyConnected[i]);
    }

    // EVERY plugged CFFA card: `cffa` is multi-instance. (blockCards() also
    // returns synthetic HDV cards — those persist via hdv_path; skipped.)
    for (auto* blk : blockCards()) {
        auto* cffa = dynamic_cast<pom2::CffaCard*>(blk);
        if (!cffa || sessionMachineActive_) continue;
        const std::string key = "cffa_slot" + std::to_string(cffa->getSlot());
        settings->setString(key + "_path",
                            cffa->isImageLoaded() ? cffa->getImagePath()
                                                  : std::string());
        settings->setBool(key + "_writeback", pom2::persistedWriteBack(cffa->isWriteBackEnabled()));
    }

    // Serial ports + No-Slot Clock: skipped on a loaded session's machine,
    // whose values came from the session file, not from the user.
    pom2::persistSerialAndClockSettings(*settings, controller->memory().slotBus(),
                                        controller->noSlotClock(), sessionMachineActive_);

    // FujiNet relay — transport choice and its parameters, per slot.
    // Resolved from the live bus rather than an alias: the destructor runs
    // after controller->stop(), so this is a UI-thread topology read.
    pom2::FujiNetCard* fujiNet = nullptr;
    // Not on a session's machine: its relay is the session's, not the user's.
    for (int s = 1; !sessionMachineActive_ && s < SlotBus::kSlotCount && !fujiNet; ++s)
        fujiNet = dynamic_cast<pom2::FujiNetCard*>(
            controller->memory().slotBus().peripheral(s));
    if (fujiNet) {
        const std::string sk = "_slot" + std::to_string(fujiNet->getSlot());
        const auto& link = fujiNet->transportLink();
        settings->setBool("fujinet_enabled" + sk, link.isRunning());
        settings->setInt ("fujinet_timeout_ms" + sk, link.timeoutMs());
        settings->setString("fujinet_transport" + sk,
                            link.mode() == pom2::FujiNetTransport::Mode::Serial
                                ? "serial" : "tcp");
        settings->setInt   ("fujinet_port" + sk, link.tcpPort());
        settings->setString("fujinet_serial_path" + sk, link.serialPath());
        settings->setInt   ("fujinet_serial_baud" + sk, link.serialBaud());
        settings->setString("fujinet_helper_path" + sk,
                            networkCoordinator_->helperPath());
    }

    // AI control listener, re-armed on next launch by the constructor.
    // Only the PANEL's toggle is a persistent opt-in. `--ai-control` is a
    // one-run boot flag and must never be saved: every LATER plain `POM2`
    // would silently reopen the loopback control plane — /mem, /disk,
    // /snapshot/load — with nothing on screen to say so.
    if (!aiControlFromCliOnly_) {
        settings->setBool("ai_control_enable", aiServer->isRunning());
        settings->setInt ("ai_control_port",   aiServer->isRunning() ? aiServer->getPort() : aiPortInput);
    }
    settings->setString("ai_control_token",  aiTokenInput);
    // Persist the per-slot card mapping so changes via the Slot
    // Configuration panel survive a restart. Slots the ACTIVE profile forces
    // (//c/+ on-board SSC/Mouse/SmartPort/Disk II, and the empty virtual slots
    // on a no-physical-slots model) are NOT persisted — `slotCards` holds the
    // forced built-in there, and writing it would clobber the user's real
    // choice (e.g. quitting on //c would overwrite slot_4_card=mockingboard
    // with the //c's on-board "mouseaw", losing it when they go back to //e).
    // The Le Chat Mauve rear-connector adapter IS user-controllable on //c, so
    // it persists. (Mirrors the "saved key left untouched" contract in
    // plugSlotsFromSettings.)
    {
        const auto& cfg = pom2::profileConfig(activeProfile);
        for (int s = 1; !sessionMachineActive_ && s <= 7; ++s) {
            if (s == storageCoordinator_->autoProvisionedHdvSlot()) continue;   // session-local auto-plug
            if (s == storageCoordinator_->autoProvisionedSmartPortSlot()) continue;   // idem (Floppy Emu)
            // Profile-forced slots (built-ins / noPhysicalSlots) hold the
            // profile's value, not the user's — shared guard with the Slot
            // Config Apply button (pom2::slotKeyIsUserChoice).
            const std::string key = pom2::slotCardSettingKey(cfg, s);
            // savedSlotCardKey, not the raw key: a //c's DB-15 adapter may
            // still be carried in the pre-split `slot_7_card`, and the guard
            // has to see it or the user's removal is never written.
            const std::string saved = pom2::savedSlotCardKey(*settings, cfg, s);
            // A slot the single-instance policy EMPTIED (the same card asked
            // for twice) reads back as "" in the plan while the saved key
            // still names the card. Leave the key alone, or the card is gone
            // on the next launch with nothing to undo it; the warning in
            // resolve() already said the slot was ignored.
            if (!pom2::slotKeyShouldPersist(cfg, s, slotCards[s], saved,
                                            slotConfigCoordinator_->dedupCleared(s)))
                continue;
            settings->setString(key, slotCards[s]);
        }
    }

    settings->setString("hi_res_mode", Apple2Display::hiResModeName(display->getHiResMode()));
    // No `applewin_submode`: the loader forces the TV sub-mode whatever the
    // file says (MainWindow_StartupSettings.cpp).
    savePanelVisibility();
    settings->setString("floppyemu_mode",
                        pom2::FloppyEmuDevice::modeKey(floppyEmu->mode()));
    settings->setString("floppyemu_sd_root", floppyEmu->sdRoot());
    {
        const auto hs = hgrPaintEditor->session();
        settings->setInt   ("hgr_paint_mode",  hs.mode);
        settings->setBool  ("hgr_paint_page2", hs.page2);
        settings->setInt   ("hgr_paint_zoom",  hs.zoomIdx);
        settings->setBool  ("hgr_paint_ntsc",  hs.ntscColor);
        settings->setBool  ("hgr_paint_fit",   hs.fit);
        settings->setBool  ("hgr_paint_magnifier", hs.magnifier);
        settings->setInt   ("hgr_paint_magnifier_split", static_cast<int>(hs.magnifierSplit * 100.0f + 0.5f));
        settings->setInt   ("hgr_paint_pipe",  hs.canvasPipeline);
        settings->setString("hgr_paint_dir",   hs.browserDir);
        settings->setString("hgr_paint_font",  hs.font);
        settings->setString("hgr_paint_font_dir", hs.fontDir);
        settings->setString("hgr_paint_font_recent", hs.fontRecent);
        settings->setInt   ("hgr_paint_color", hs.color);
        settings->setInt   ("hgr_paint_color16", hs.color16);
        settings->setInt   ("hgr_paint_secondary", hs.secondary);
        settings->setInt   ("hgr_paint_secondary16", hs.secondary16);
        settings->setInt   ("hgr_paint_pattern", hs.pattern);
        settings->setInt   ("hgr_paint_pattern_shift", hs.patternShift);
        settings->setBool  ("hgr_paint_pattern_none", hs.patternNone);
        settings->setBool  ("hgr_paint_pattern_greys", hs.patternGreys);
        settings->setInt   ("hgr_paint_pattern_shade", hs.patternShade);
        settings->setString("hgr_paint_recent_mixes", hs.recentMixes);
    }
    savePageMonitorSettings();
    settings->setFloat("disk_inspector_fade", diskInspector_.fadeSeconds());
    saveTextEditorSettings();
    settings->setBool  ("rewind_enabled",  controller->rewind().enabled());
    // The printer's settings under its own lock: the CPU thread drives it
    // (PrinterMechanism.h).
    std::unique_lock<std::mutex> printerLock;
    if (auto* mech = printerCoordinator_->mechanism()) printerLock = mech->lock();
    settings->setInt   ("imagewriter_paper",
                        static_cast<int>(imageWriter->paperSize()));
    settings->setInt   ("imagewriter_dpi",    imageWriter->dpi());
    settings->setInt   ("imagewriter_model",
                        static_cast<int>(imageWriter->model()));
    settings->setBool  ("imagewriter_backpressure", printerBackPressure);
    settings->setInt   ("imagewriter_ribbon",
                        static_cast<int>(imageWriter->ribbon()));
    settings->setInt   ("imagewriter_autolf_mode",
                        static_cast<int>(imageWriter->autoFeedMode()));
    settings->setInt   ("imagewriter_speed",
                        static_cast<int>(imageWriter->speed()));
    settings->setBool  ("imagewriter_speed_by_font", true);   // MainWindow_Printer.cpp
    settings->setInt   ("imagewriter_dip_sw1", imageWriter->dip().sw1);
    settings->setInt   ("imagewriter_dip_sw2", imageWriter->dip().sw2);
    settings->setBool  ("imagewriter_form_follows_paper",
                        imageWriter->formFollowsPaper());
    settings->setInt   ("imagewriter_paper_kind",
                        static_cast<int>(imageWriter->paperKind()));
    settings->setInt   ("imagewriter_paper_stack", imageWriter->stackSheets());
    settings->setInt   ("imagewriter_dot_shape",
                        static_cast<int>(imageWriter->dotShape()));
    if (printerLock.owns_lock()) printerLock.unlock();   // before the machine's lock below
    // No-ops when no Grappler+ is plugged, so the keys keep their previous
    // values rather than being overwritten with a default.
    printerCoordinator_->persistGrappler(*settings, *controller);
    saveCrtSettings();
    settings->setBool  ("crt_effects_enabled", crtEffectsEnabled);
    settings->setBool  ("monitor_artwork", monitorArtworkEnabled);
    if (voxel3d_) {
        settings->setFloat("voxel_depth",       voxel3d_->voxelDepth);
        settings->setFloat("voxel_colorshift",  voxel3d_->colorShift);
        settings->setFloat("voxel_fill",        voxel3d_->cubeFill);
        settings->setFloat("voxel_ambient",     voxel3d_->ambient);
        settings->setInt  ("voxel_supersample", voxel3d_->superSample);
        settings->setBool ("voxel_mono",           voxel3d_->mono);
        settings->setBool ("voxel_percolor_depth", voxel3d_->perColorDepth);
    }
    settings->setString("aspect_mode",
        aspectMode == AspectMode::Crt43    ? "crt43" :
        aspectMode == AspectMode::Integer  ? "integer" :
        aspectMode == AspectMode::Measured ? "measured" : "square");
    settings->setString("ui_accent", pom2::accentKey(uiAccent_));
    settings->setFloat ("ui_scale",  uiScale_);
    settings->setBool  ("pinch_zoom_inverted", pom2::pinch::router().inverted());
    settings->setBool  ("ui_dock_seeded", dockSeeded_);
    settings->setString("library_favourites", pom2::joinSettingList(libraryFavourites_));
    settings->setString("library_recents",    pom2::joinSettingList(libraryRecents_));
    settings->setBool  ("disk_turbo",      diskTurboWhileMotor);
    // One call for the whole audio block, host controls and slot cards alike.
    // Each live card gets its own per-slot key (two Mockingboard variants may
    // be plugged), and the highest slot of each type still writes the legacy
    // type-wide key so existing state.cfg files keep working.
    audioCoordinator_->persist(*settings,
                               controller->speaker(),
                               controller->cassette(),
                               controller->floppySound525(),
                               controller->floppySound35(),
                               *printerSound);
    settings->setString("char_rom_locale",        pom2::charRomLocaleKey(charRomLocale));

    // Kiosk is a read-only launcher: don't write state.cfg, so the disk it
    // booted (and any HDV card auto-plugged for it by ensureHdvCardForBoot)
    // never leak into the user's saved GUI config. The setString calls
    // above are in-memory only and discarded with `settings` here.
    // Record where the window ended up so the next launch (and any later
    // kiosk round-trip) reopens at the same size and place. Skipped while
    // in kiosk — the live geometry is full-screen, not what we want to
    // restore; the value captured on the way INTO kiosk still stands.
    // NB the geometry itself was captured by main() via
    // captureWindowGeometryNow() while GLFW was still up — measuring here
    // would be too late (see that function).
    if (!settingsReadOnly()) {
        saveWindowGeometryToSettings();
        // A speed the command line imposed (`--speed`, `--cpu-max`,
        // `--preset`: noteCliSpeedOverride) is one-shot: while the machine
        // still runs at it, a named profile keeps its saved speed — else one
        // `--cpu-max` would run that profile flat out for good.
        const int base = controller->getBaseCyclesPerFrame();
        if (settings->has("profile_cycles_per_frame") &&
            (cliSpeedBudget_ <= 0 || base != cliSpeedBudget_)) {
            settings->setInt("profile_cycles_per_frame", base);
            // The frame it is a budget OF (restoreConfigProfileSpeed rescales).
            settings->setInt("profile_frame_cycles",
                             pom2VideoTiming(controller->getVideoStandard()).cyclesPerFrame);
        }
        if (publishSettings) settings->save();
    }
}

void MainWindow::restoreConfigProfileSpeed()
{
    int budget = settings->getInt("profile_cycles_per_frame", 0);
    if (budget <= 0 || budget > POM2_MAX_CYCLES_PER_FRAME) return;
    // A budget is cycles per frame OF the standard it was saved on: rescaled
    // when the start fell back to a profile of the other one (its ROM missing:
    // PAL //e → ][+ NTSC would run x2 as x2.38), as a session rebuild does.
    // The frame comes from its own key, else from the profile the
    // configuration names.
    const int savedFrame = settings->has("profile_frame_cycles")
        ? settings->getInt("profile_frame_cycles", 0)
        : pom2::profileConfig(pom2::profileFromKey(
              settings->getString("system_profile", ""))).defaultCyclesPerFrame;
    const int nowFrame = pom2VideoTiming(controller->getVideoStandard()).cyclesPerFrame;
    if (savedFrame > 0 && savedFrame != nowFrame)
        budget = pom2::rescalePacingBudget(budget, savedFrame, nowFrame, POM2_MAX_CYCLES_PER_FRAME);
    controller->setCyclesPerFrame(budget);
    pom2::log().info("Profile", "Restored " + std::to_string(budget) + " cycles/frame");
}

bool MainWindow::saveConfigProfile(const std::string& name, bool replace,
                                   std::string& error, bool& exists)
{
    exists = false;
    namespace fs = std::filesystem;
    if (settingsReadOnly() || sessionMachineActive_) {
        error = "Save a configuration from a normal windowed machine.";
        return false;
    }
    const auto destination = pom2::namedConfigDir(name);
    if (destination.empty()) {
        error = "Use 1–48 letters, digits, spaces, hyphens or underscores. "
                "Start without a space or hyphen and end without a space.";
        return false;
    }
    std::error_code ec;
    // An existing name is replaced only once the dialog has asked. The new
    // profile is written whole first; commitConfigProfileStage then swaps its
    // three files in, and puts the old ones back if any step fails. When
    // that profile is the one running, the directory keeps everything else
    // it holds (layouts/), and the quit writes this process's settings and
    // layout there afterwards, as it does for any running profile.
    if (fs::exists(fs::symlink_status(destination, ec)) && !replace) {
        exists = true;
        return false;
    }
    const auto layout = captureLayout();
    if (layout.imguiIni.empty()) {
        error = "The window layout is not ready yet.";
        return false;
    }
    {
        pom2::MachineHold hold(*controller);
        hold.engage();
        captureWindowGeometryNow();
        persistSession(/*flushMedia=*/false, /*publishSettings=*/false);
    }
    pom2::Settings snapshot = *settings;
    snapshot.setString("system_profile", std::string(pom2::profileConfig(activeProfile).key));
    snapshot.setInt("profile_cycles_per_frame", controller->getBaseCyclesPerFrame());
    snapshot.setInt("profile_frame_cycles",
                    pom2VideoTiming(controller->getVideoStandard()).cyclesPerFrame);
    snapshot.setBool("ui_dock_seeded", true);

    fs::create_directories(destination.parent_path(), ec);
    if (ec) { error = ec.message(); return false; }
    const auto stage = pom2::tempSiblingPath(destination.parent_path() / "profile-stage");
    if (!fs::create_directory(stage, ec)) {
        error = ec ? ec.message() : "Could not create a temporary profile directory.";
        return false;
    }
    if (!snapshot.saveCopyTo(stage / "state.cfg"))
        ec = std::make_error_code(std::errc::io_error);
    else if (pom2::writeFileAtomic(stage / "imgui.ini", layout.imguiIni.data(), layout.imguiIni.size(), ec) &&
             pom2::writeFileAtomic(stage / "name.txt", name.data(), name.size(), ec) &&
             pom2::commitConfigProfileStage(stage, destination, error)) {
        pom2::log().info("Profile", (replace ? "Replaced configuration profile " :
                                               "Saved configuration profile ") + name);
        return true;
    }
    if (ec) error = ec.message();
    std::error_code ignored;
    fs::remove(stage / "state.cfg", ignored);
    fs::remove(stage / "imgui.ini", ignored);
    fs::remove(stage / "name.txt", ignored);
    fs::remove(stage, ignored);
    return false;
}
