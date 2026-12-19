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
#include "EmulationController.h"
#include "SmartPortCard.h"
#include "DiskIICard.h"
#include "Settings.h"
#include "StorageCoordinator.h"
#include "FloppyEmuDevice.h"
#include "FloppyEmu_ImGui.h"
#include "LironCard.h"
#include "MediaBoot.h"
#include "MediaMount.h"
#include "Memory.h"
#include "MountableMediaCard.h"
#include "SystemProfile.h"
#include "Utf8Path.h"
#include "imgui.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

void MainWindow::renderFloppyEmuWindow()
{
    if (!show(pom2::PanelId::FloppyEmu)) return;
    namespace fs = std::filesystem;
    using Mode = pom2::FloppyEmuMode;
    const Mode mode = floppyEmu->mode();

    auto baseName = [](const std::string& p) {
        return pom2::utf8(pom2::fsPath(p).filename());
    };
    auto human = [](uint64_t b) -> std::string {
        if (b == 0)              return std::string();
        if (b >= 1024 * 1024)    return std::to_string(b / (1024 * 1024)) + "M";
        if (b >= 1024)           return std::to_string(b / 1024) + "K";
        return std::to_string(b) + "B";
    };
    auto intelligentSlot = [&]() -> int {
        if (auto* card = primarySmartPortCard()) return card->getSlot();
        for (int slot = 1; slot < 8; ++slot)
            if (dynamic_cast<pom2::LironCard*>(controller->memory().slotBus().peripheral(slot)))
                return slot;
        return -1;
    };
    auto controllerReady = [&](Mode m) -> bool {
        switch (m) {
            case Mode::Disk525:   return primaryDiskII() != nullptr;
            case Mode::Disk35: return activeProfile == pom2::SystemProfile::AppleIIcPlus;
            case Mode::Unidisk35:
            case Mode::SmartportHD: return intelligentSlot() >= 0;
        }
        return false;
    };
    auto controllerHint = [&](Mode m) -> std::string {
        switch (m) {
            case Mode::Disk525:
                return "No Disk II controller — add 'Disk II' in Slot Configuration.";
            case Mode::Disk35:
                return "Apple 3.5 / Sony requires the //c+ IWM; Liron requires UniDisk mode.";
            case Mode::Unidisk35:
            case Mode::SmartportHD:
                return "Intelligent UniDisk / HD requires a SmartPort or Liron controller.";
        }
        return std::string();
    };
    auto insertedLabel = [&](Mode m) -> std::string {
        // Snapshot-under-lock: load state / paths are worker-mutable
        // (inserts can come from soft-switch-triggered write-back paths
        // and other panels). Lock released before any rendering.
        const auto st = controller->lockState();
        switch (m) {
            case Mode::Disk525:
                return (primaryDiskII() && primaryDiskII()->isDiskLoaded())
                           ? baseName(primaryDiskII()->getDiskPath()) : std::string();
            case Mode::Disk35:
                return controller->disk35External().isLoaded()
                    ? baseName(controller->disk35External().path()) : std::string();
            case Mode::Unidisk35:
            case Mode::SmartportHD:
                if (const int slot = intelligentSlot(); slot >= 0) {
                    auto* media = dynamic_cast<pom2::MountableMediaCard*>(
                        st.memory().slotBus().peripheral(slot));
                    if (media) return baseName(media->bayInfo(0).path);
                }
                return std::string();
        }
        return std::string();
    };
    auto mountImage = [&](const std::string& path, Mode m) {
        std::string err;
        // Selecting an image BOOTS it, like a left-click in the Disk Library
        // ("left-click = insert + boot"). Mounting alone left the user
        // staring at whatever was already on screen with a status line
        // telling them to go and reboot the machine themselves — the image
        // was in the drive and nothing had happened, which reads as "the
        // click did nothing". Routing stays MODE-driven, not
        // extension-driven: the Floppy Emu emulates the device its mode
        // says, so a .2mg selected in Smartport mode must boot from the
        // SmartPort slot even though insertAndBootImage would classify the
        // same file by its extension. -1 = mount succeeded but no explicit
        // boot slot (cold-boot instead); -2 = nothing mounted.
        constexpr int kNoMount   = -2;
        constexpr int kColdBoot  = -1;
        int bootTarget = kNoMount;
        switch (m) {
            case Mode::Disk525: {
                if (!primaryDiskII()) { floppyEmuStatus = controllerHint(m); break; }
                // Two-phase (MediaMount): the decode runs unlocked, and the
                // lock is taken only to swap the track buffers the worker's
                // LSS streams from. seekTrack0 parks the head before the boot
                // PROM reads — the same step insertAndBootImage does.
                std::string mountErr;
                const bool ok = pom2::mountDiskII(*controller, *primaryDiskII(), 0,
                                                  path, mountErr,
                                                  /*seekTrack0=*/true);
                if (ok) bootTarget = primaryDiskII()->getSlot();
                floppyEmuStatus = ok
                    ? ("Booting " + baseName(path))
                    : ("5.25 mount failed: " + baseName(path) +
                       (mountErr.empty() ? "" : " — " + mountErr));
                break;
            }
            case Mode::Disk35:
                if (!controllerReady(m)) { floppyEmuStatus = controllerHint(m); break; }
                if (mountOnboard35(1, path, err)) {
                    bootTarget = kColdBoot;
                    floppyEmuStatus = "External Sony mounted; resetting " + baseName(path);
                } else floppyEmuStatus = "Sony mount failed: " + err;
                break;
            case Mode::Unidisk35:
            case Mode::SmartportHD: {
                if (!controllerReady(m)) ensureSmartPortCardForBoot();
                const auto mounted = m == Mode::Unidisk35
                    ? storageCoordinator_->mountDisk35(*controller, *settings, 0, path)
                    : storageCoordinator_->mountHdv(*controller, *settings, path, true);
                if (mounted.ok) {
                    bootTarget = mounted.bootSlot;
                    floppyEmuStatus = "Booting " + baseName(path);
                } else floppyEmuStatus = "Intelligent SmartPort mount failed: " + mounted.error;
                break;
            }
        }
        if (bootTarget != kNoMount) {
            if (!pom2::bootMountedMedia(*controller, bootTarget,
                                       m == Mode::Disk35 ? 1 : 0, err))
                floppyEmuStatus = "Mounted, boot failed: " + err;
        }
    };
    auto ejectCurrent = [&](Mode m) {
        bool ok = false;
        std::string err;
        switch (m) {
            case Mode::Disk525: {
                // Through the coordinator, like the 3.5" cases below: the
                // direct `ejectDisk()` this replaces cleared no settings key,
                // so the ejected image came back on the next launch. Note the
                // default argument was drive 1 only, which is the drive this
                // button means.
                if (auto* d2 = primaryDiskII()) {
                    // A session's disk with no file: refused, as the other
                    // panels do (bug hunt 2026-12-09).
                    std::string current;
                    {
                        auto st = controller->lockState();
                        current = d2->isDiskLoaded(0) ? d2->getDiskPath(0) : std::string();
                    }
                    if (current == "(session disk)") {
                        err = "this session's disk has no file: save the session to keep it";
                        break;
                    }
                    const auto e = storageCoordinator_->ejectDiskII(
                        *controller, *settings, d2->getSlot(), 0);
                    ok = e.ok;
                    if (!ok) err = e.error;
                }
                break;
            }
            case Mode::Disk35: {
                const auto e = storageCoordinator_->ejectDisk35(*controller, *settings, 1, true);
                ok = e.ok;
                err = e.error;
                break;
            }
            case Mode::Unidisk35:
            case Mode::SmartportHD: {
                const int slot = intelligentSlot();
                if (slot < 0) { err = "no SmartPort or Liron controller"; break; }
                const auto e = storageCoordinator_->ejectMediaBay(*controller, *settings, slot, 0);
                ok = e.ok;
                err = e.error;
                break;
            }
        }
        floppyEmuStatus = ok ? "Ejected" : "Eject failed: " + err;
    };

    // ── Build the snapshot. ──────────────────────────────────────────────
    pom2::FloppyEmu_ImGui::Snapshot snap;
    snap.modeLabel = pom2::FloppyEmuDevice::modeLabel(mode);
    snap.sdPresent = floppyEmu->sdPresent();
    snap.sdRootDisplay = floppyEmu->sdRoot();
    {
        const std::string cur = floppyEmu->currentDir();
        const std::string root = floppyEmu->sdRoot();
        snap.dirLabel = (cur.size() >= root.size() &&
                         cur.compare(0, root.size(), root) == 0)
                            ? cur.substr(root.size()) : cur;
    }
    // The folder and favdisks.txt, read at most every two seconds
    // or when the folder or mode changes — not every frame (a directory walk
    // and two canonicalisations per favourite, 60 times a second) — and the
    // ONE listing that both the rows and SELECT use: SELECT re-listed, and a
    // file copied in meanwhile booted another image than the one highlighted
    // (bug hunt 2026-12-09).
    auto& feCache = floppyBrowser_;
    if (feCache.root != floppyEmu->sdRoot() || feCache.dir != floppyEmu->currentDir() ||
        feCache.mode != mode || lastFrameTime < feCache.stamp ||
        lastFrameTime - feCache.stamp >= pom2::MediaDirectoryCache::rescanSeconds) {
        feCache.root = floppyEmu->sdRoot();
        feCache.dir = floppyEmu->currentDir();
        feCache.mode = mode;
        feCache.stamp = lastFrameTime;
        feCache.listing = floppyEmu->listing();
        feCache.fav = floppyEmu->favorites();
    }
    const auto& fav = feCache.fav;
    snap.favoritesAvailable = fav.present;
    snap.favoritesActive    = floppyEmuFavActive_ && fav.present;
    if (snap.favoritesActive) {
        for (const auto& e : fav.entries) {
            pom2::FloppyEmu_ImGui::Item it;
            it.label = e.name; it.sublabel = human(e.sizeBytes);
            snap.items.push_back(std::move(it));
        }
    } else {
        for (const auto& e : feCache.listing) {
            pom2::FloppyEmu_ImGui::Item it;
            it.label = e.name; it.isDir = e.isDir; it.isUp = e.isUp;
            it.sublabel = e.isDir ? "DIR" : human(e.sizeBytes);
            snap.items.push_back(std::move(it));
        }
    }
    snap.controllerReady = controllerReady(mode);
    snap.controllerHint  = controllerHint(mode);
    snap.insertedLabel   = insertedLabel(mode);
    snap.statusLine      = floppyEmuStatus;
    for (Mode m : pom2::FloppyEmuDevice::allModes()) {
        snap.modeOptions.push_back(pom2::FloppyEmuDevice::modeLabel(m));
        if (m == mode) snap.currentModeIndex =
            static_cast<int>(snap.modeOptions.size()) - 1;
    }

    const auto r = floppyEmuPanel->render("Floppy Emu (BMOW)", show(pom2::PanelId::FloppyEmu), snap);

    // ── Apply actions. ───────────────────────────────────────────────────
    if (r.setModeIndex >= 0) {
        const auto modes = pom2::FloppyEmuDevice::allModes();
        if (r.setModeIndex < static_cast<int>(modes.size())) {
            floppyEmu->setMode(modes[r.setModeIndex]);
            floppyEmuFavActive_ = false;
            floppyEmuStatus = std::string("Mode: ") +
                pom2::FloppyEmuDevice::modeLabel(modes[r.setModeIndex]);
        }
    }
    if (r.toggleFavorites) floppyEmuFavActive_ = !floppyEmuFavActive_;
    if (r.requestConfigureController) {
        if (mode == Mode::Disk525)
            floppyEmuStatus = "Add a Disk II card in Slot Configuration (Apply restarts).";
        else {
            const int s = ensureSmartPortCardForBoot();
            floppyEmuStatus = (s >= 0)
                ? ("Added SmartPort card in slot " + std::to_string(s))
                : "No free slot for a SmartPort card.";
        }
    }
    if (r.requestEject) ejectCurrent(mode);
    if (r.activateIndex >= 0) {
        if (snap.favoritesActive) {
            if (r.activateIndex < static_cast<int>(fav.entries.size())) {
                const std::string chosen = fav.entries[static_cast<std::size_t>(r.activateIndex)].fullPath;
                mountImage(chosen, mode);
            }
        } else {
            const auto& items = feCache.listing;   // the rows the user saw
            if (r.activateIndex < static_cast<int>(items.size())) {
                const auto& e = items[static_cast<std::size_t>(r.activateIndex)];
                if (e.isDir || e.isUp) floppyEmu->enterDir(e);
                else                   mountImage(e.fullPath, mode);
                feCache.stamp = -1e9;   // read again next frame
            }
        }
    }
}
