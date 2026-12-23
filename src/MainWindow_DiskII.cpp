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
#include "Settings.h"
#include "StorageCoordinator.h"
#include "FilePathPicker.h"
#include "DiskController_ImGui.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "disklibrary/DiskLibrary_ImGui.h"
#include "DriveRackMount.h"
#include "Logger.h"
#include "MediaBoot.h"
#include "MediaMount.h"
#include "MediaSource.h"
#include "Memory.h"
#include "ProgramLoad.h"
#include "ResourcePaths.h"
#include "SystemProfile.h"
#include "WozCompat.h"
#include "Utf8Path.h"
#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

void MainWindow::renderDiskPanelWindow()
{
    if (!show(pom2::PanelId::DiskII)) return;

    // Disk library is the same for every plugged DiskII (it's the
    // contents of disks_5.4/ on disk). Build it once and share via copy.
    std::vector<pom2::DiskController_ImGui::LibraryEntry> sharedLibrary;
    const auto& library = mediaDirs_.listing(lastFrameTime, "diskII:panel",
        { "disks_5.4", "../disks_5.4", "../../disks_5.4" },
        { ".dsk", ".do", ".po", ".d13", ".nib", ".nb2", ".woz" }, /*recursive=*/true);
    sharedLibrary.reserve(library.entries.size());
    for (const auto& row : library.entries)
        sharedLibrary.push_back({row.name, row.path});

    // (Auto-turbo lives in updateAutoTurbo(), called every frame from
    // render() — it must run even when this panel window is hidden, which is
    // the default. See MainWindow::updateAutoTurbo.)

    // ── Render one window per plugged DiskII ──────────────────────────
    // Title carries the slot number so ImGui assigns each card its own
    // window state (position, size, dock). The primary (lowest-slot) card
    // gets the curated default position; subsequent cards cascade slightly
    // down/right so they don't perfectly overlap on first show.
    // Hoisted: each call walks the bus, so re-reading it per iteration would
    // make this quadratic in slot count for no gain — the topology cannot
    // change inside one UI-thread loop.
    const auto diskCardList = diskIICards();
    for (size_t idx = 0; idx < diskCardList.size() && idx < diskPanels.size(); ++idx) {
        DiskIICard*                       card  = diskCardList[idx];
        pom2::DiskController_ImGui*       panel = diskPanels[idx].get();
        if (!card || !panel) continue;

        pom2::DiskController_ImGui::DriveSnapshot snap;
        {
            std::lock_guard<std::mutex> lk(controller->stateMutex());
            snap.bootRomLoaded     = card->hasBootRom();
            snap.diskLoaded        = card->isDiskLoaded();
            snap.motorOn           = card->isMotorOn();
            snap.track             = card->getCurrentTrack();
            snap.halfTrack         = card->getHalfTrack();
            snap.trackPos          = card->getTrackPosition();
            snap.diskPath          = card->getDiskPath();
            snap.lastError         = card->getLastError();
            snap.writeBackEnabled  = card->isWriteBackEnabled();
            snap.hasUnsavedChanges = card->hasUnsavedChanges();
            const auto persisted   = card->persistence();
            snap.persistenceState  = persisted.state;
            snap.persistenceError  = persisted.error;
            snap.fileWriteProtected = card->isFileWriteProtected();
            if (card->isDiskLoaded()) {
                const DiskImage& img = card->driveImage(0);
                snap.integrityWarning = img.integrityWarning();
                // What the image says it is for, against the machine it is
                // in (WozCompat.h). RAM: 64K with the language card, 128K
                // with the //e's and //c's auxiliary bank, plus RamWorks.
                const Memory& mem = controller->memory();   // stateMutex is held
                const unsigned ramK = mem.isIIE()
                    ? 128u + (mem.ramWorksBanks() > 1 ? (mem.ramWorksBanks() - 1) * 64u : 0u)
                    : 64u;
                snap.machineWarning = pom2::woz::machineWarning(
                    img.wozCompatibleHardware(), img.wozRequiredRamK(),
                    pom2::wozHardwareBit(activeProfile),
                    std::string(pom2::profileConfig(activeProfile).displayName), ramK);
                snap.prodosOrder = img.getSectorOrder() == DiskImage::SectorOrder::ProDOS;
                snap.sectorOrderChoosable = !img.isNib() && !img.isWoz() &&
                                            !img.is13Sector();
            }
            for (int d = 0; d < 2; ++d) {
                auto& flux = snap.flux[d];
                flux.loaded = card->isDiskLoaded(d);
                if (!flux.loaded) continue;
                flux.quarterTrack = card->getQuarterTrack(d);
                flux.period = card->driveImage(d).trackPeriod(flux.quarterTrack);
                flux.position = card->getFluxPosition(d);
                flux.transitions = card->driveImage(d).fluxEvents(flux.quarterTrack);
            }
        }
        if (snap.sectorOrderChoosable) {   // a 2IMG or odd size cannot be re-read raw
            std::error_code ec;
            snap.sectorOrderChoosable =
                std::filesystem::file_size(pom2::fsPath(snap.diskPath), ec) == 143360 && !ec;
        }
        snap.turboWhileMotor = diskTurboWhileMotor;
        snap.turboActive     = diskTurboActive;
        snap.library         = sharedLibrary;     // shared copy

        const float baseX = 1055.0f, baseY = 30.0f;
        ImGui::SetNextWindowPos (
            ImVec2(baseX - static_cast<float>(idx) * 30.0f,
                   baseY + static_cast<float>(idx) * 30.0f),
            ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(705, 960), ImGuiCond_FirstUseEver);

        char title[64];
        std::snprintf(title, sizeof(title),
                      "Disk II (slot %d)", card->getSlot());
        // Only the primary card honours `show(pom2::PanelId::DiskII)` (the menu toggle).
        // Secondary cards share the same toggle for simplicity — the user
        // sees them appear/disappear together. We feed the same flag to
        // each render() call.
        auto result = panel->render(title, show(pom2::PanelId::DiskII), snap);

        if (result.turboToggleChanged) {
            diskTurboWhileMotor = result.turboNewValue;
        }
        if (result.writeBackToggleChanged) {
            // The notch: the file's read-only bit, then the mounted image
            // (MediaNotch.h). It travels with the disk, so nothing to
            // persist here — and no per-card key to forget at restart.
            // Through the drive: a diverted disk is its copy, not the image.
            const bool protect = !result.writeBackNewValue;
            const auto n = storageCoordinator_->setDriveMediaNotch(
                *controller, snap.diskPath, protect);
            tapeStatusMessage = "slot " + std::to_string(card->getSlot()) +
                (n.ok ? (protect ? ": disk WRITE-PROTECTED"
                                 : ": disk WRITABLE (saved as it is written)")
                      : ": " + n.error);
            tapeStatusUntil = lastFrameTime + 4.0;
        }
        if (result.requestReload || result.requestSectorOrder >= 0) {
            std::string err;
            const bool prodos = result.requestSectorOrder == 1;
            if (result.requestReload)
                tapeStatusMessage = pom2::reloadDiskII(*controller, *card, 0, err)
                    ? "Updated disk image loaded" : err;
            else
                tapeStatusMessage = pom2::remountDiskIIWithOrder(*controller, *card, 0, prodos, err)
                    ? std::string("Disk re-read in ") + (prodos ? "ProDOS" : "DOS 3.3") + " sector order"
                    : "Sector order not changed: " + err;
            tapeStatusUntil = lastFrameTime + 4.0;
        }
        if (result.requestEject) {
            const auto r = storageCoordinator_->ejectDiskII(
                *controller, *settings, card->getSlot(), 0);
            tapeStatusMessage = r.ok
                ? ("Disk ejected (slot " + std::to_string(card->getSlot()) + ")")
                : ("Eject failed: " + r.error);
            tapeStatusUntil   = lastFrameTime + 4.0;
        }
        if (result.requestBoot) {
            std::string error;
            const bool booted = pom2::bootMountedMedia(*controller, card->getSlot(), 0, error);
            tapeStatusMessage = booted ? "Booting Disk II slot " + std::to_string(card->getSlot())
                                      : "Boot failed: " + error;
            tapeStatusUntil   = lastFrameTime + 3.0;
        }
        if (!result.requestInsertAndBoot.empty()) {
            const std::string path = result.requestInsertAndBoot;
            // Through the coordinator, as insert-only is: it alone writes
            // `disk_path_slot<N>`, and insert + boot is the DEFAULT click —
            // the disk was forgotten if POM2 died before a clean quit.
            const auto m = storageCoordinator_->mountDiskII(
                *controller, *settings, card->getSlot(), 0, path, /*seekTrackZero=*/true);
            std::string err = m.error;
            const bool ok = m.ok;
            if (ok) {
                noteLibraryRecent(path);
                const bool booted = pom2::bootMountedMedia(*controller, card->getSlot(), 0, err);
                pom2::log().info("Disk II",
                    "slot " + std::to_string(card->getSlot()) +
                    " Library click → insert + boot: " + path);
                tapeStatusMessage = booted ? "Booting: " + path : "Mounted, boot failed: " + err;
            } else {
                tapeStatusMessage = "Boot failed: " + err;
            }
            tapeStatusUntil = lastFrameTime + 4.0;
        }
        if (!result.requestInsertOnly.empty()) {
            const std::string path = result.requestInsertOnly;
            // Through the coordinator, not the raw two-phase helper: only the
            // coordinator writes `disk_path_slot<N>[_drive2]` (and `disk_path`
            // for the primary card), so an insert made from here used to be
            // lost on restart while the identical insert from the File menu
            // survived (bug hunt 4 #7).
            const auto r = storageCoordinator_->mountDiskII(
                *controller, *settings, card->getSlot(), 0, path,
                /*seekTrackZero=*/false);
            const bool ok = r.ok;
            const std::string err = r.error;
            if (ok) {
                noteLibraryRecent(path);
                pom2::log().info("Disk II",
                    "slot " + std::to_string(card->getSlot()) +
                    " Library right-click → insert only: " + path);
                tapeStatusMessage = "Inserted (no boot): " + path;
            } else {
                tapeStatusMessage = "Insert failed: " + err;
            }
            tapeStatusUntil = lastFrameTime + 4.0;
        }
    }
}

void MainWindow::openDiskSwap()
{
    if (diskSwapHold_ || ImGui::GetTopMostPopupModal()) return;
    auto drives = collectDrivePictures(true);
    using Kind = pom2::DrivePictureKind;
    drives.erase(std::remove_if(drives.begin(), drives.end(), [](const auto& drive) {
        return drive.kind != Kind::DiskII && drive.kind != Kind::Floppy35;
    }), drives.end());
    if (drives.empty()) {
        showDiskRefusal({}, "This machine has no floppy drive.");
        return;
    }
    const auto active = std::min_element(drives.begin(), drives.end(), [](const auto& a, const auto& b) {
        if (a.busy != b.busy) return a.busy;
        if (a.lastUseAge != b.lastUseAge) return a.lastUseAge < b.lastUseAge;
        return a.loaded && !b.loaded;
    });
    const auto selected = static_cast<std::size_t>(active - drives.begin());
    driveRewindHold(false);
    if (kiosk_.open()) closeKioskMenu();
    diskSwapProfile_ = activeProfile;
    diskSwapRestoreGrab_ = mouseGrabbed_;
    setMouseGrab(false);
    diskSwapHold_ = std::make_unique<pom2::MachineHold>(*controller);
    diskSwapHold_->engage();
    controller->memory().releaseHeldKeys();
    diskLibrary->beginDiskSwap(std::move(drives), selected);
}

void MainWindow::renderDiskSwap()
{
    if (!diskSwapHold_) return;
    pom2::DrivePicture target;
    std::string path;
    if (!diskLibrary->renderDiskSwap(target, path, diskSwapProfile_ != activeProfile)) return;

    if (!path.empty() && path != target.path) {
        const auto drives = collectDrivePictures();
        const auto current = std::find_if(drives.begin(), drives.end(), [&](const auto& drive) {
            return drive.slot == target.slot && drive.bay == target.bay && drive.kind == target.kind;
        });
        bool mounted = false;
        if (current == drives.end() || current->path != target.path || current->loaded != target.loaded) {
            showDiskRefusal(path, "The selected drive changed. Press F2 to choose a disk again.");
        } else if (target.slot >= 0) {
            mounted = swapDriveDisk(target, path);
        } else {
            // The Sony mount flushes the outgoing medium before replacing it.
            const auto source = pom2::resolveMediaSource(path, pom2::mediaCacheDir());
            if (!source.ok) showDiskRefusal(path, source.error);
            else if (classifyDiskForSlot(source.localPath) != DiskSlotClass::Sony35)
                showDiskRefusal(path, "The selected drive takes 3.5-inch disk images.");
            else {
                const auto result = storageCoordinator_->mountDisk35(
                    *controller, *settings, target.bay, source.localPath, /*onboard=*/true);
                mounted = result.ok;
                if (!mounted) showDiskRefusal(path, result.error);
                else {
                    tapeStatusMessage = target.label + ": " + pom2::mediaDisplayName(path);
                    tapeStatusUntil = lastFrameTime + 5.0;
                }
            }
        }
        if (mounted) noteLibraryRecent(path);
    }
    if (diskSwapHold_->resumesRunning()) controller->speaker().reset();
    diskSwapHold_.reset();
    if (diskSwapRestoreGrab_ && inputWindowFocused_ && !diskRefusalPending_) setMouseGrab(true);
}

void MainWindow::renderDiskFileDialog()
{
    // Find the panel that currently has its insertDialogOpen flag set.
    // With option C (multi-instance DiskII), any of the per-card panels
    // could have triggered the popup via its "Insert .dsk..." button —
    // we route the eventual insertDisk() to the corresponding card.
    pom2::DiskController_ImGui* triggeredPanel = nullptr;
    DiskIICard*                 triggeredCard  = nullptr;
    const auto diskCardList = diskIICards();
    for (size_t i = 0; i < diskPanels.size() && i < diskCardList.size(); ++i) {
        if (diskPanels[i] && diskPanels[i]->insertDialogOpen) {
            triggeredPanel = diskPanels[i].get();
            triggeredCard  = diskCardList[i];
            break;
        }
    }
    // Top-level "Insert disk image..." menu (no per-panel context) routes
    // to the primary card by convention.
    if (!triggeredPanel && diskPanel && diskPanel->insertDialogOpen) {
        triggeredPanel = diskPanel;
        triggeredCard  = primaryDiskII();
    }

    if (triggeredPanel) {
        ImGui::OpenPopup("Insert disk image");
        triggeredPanel->insertDialogOpen = false;
        // Remember which card the popup routes to until the user clicks
        // Insert / Cancel. ImGui modal state survives between frames so
        // the pointer needs to survive too.
        diskDialogTargetSlot = triggeredCard ? triggeredCard->getSlot() : -1;
    }
    if (!ImGui::BeginPopupModal("Insert disk image", nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize)) return;

    // Resolve the target card via the saved slot — the panel pointer may
    // have moved (rare profile-switch races), but the slot number is
    // stable until plugSlotsFromSettings rebuilds.
    DiskIICard*                 popupCard  = nullptr;
    pom2::DiskController_ImGui* popupPanel = nullptr;
    const auto popupCardList = diskIICards();
    for (size_t i = 0; i < popupCardList.size(); ++i) {
        if (popupCardList[i] && popupCardList[i]->getSlot() == diskDialogTargetSlot) {
            popupCard  = popupCardList[i];
            popupPanel = (i < diskPanels.size()) ? diskPanels[i].get() : nullptr;
            break;
        }
    }
    if (!popupPanel) popupPanel = diskPanel;
    if (!popupCard)  popupCard  = primaryDiskII();

    if (popupCard) {
        ImGui::Text("Target: Disk II slot %d", popupCard->getSlot());
    }
    ImGui::TextUnformatted("Path to a 5.25\" image —"
                           " .dsk / .do / .d13 / .po / .nib / .nb2 / .woz."
                           " Images are writable by default unless the file"
                           " or image container is write-protected.");
    if (popupPanel) {
        pom2::filePathInput("##DiskPath", popupPanel->dialogPath);
    }

    if (popupPanel) pom2::browseFilePath(false, "Choose Disk II image", "dsk,do,po,nib,nb2,woz,d13", popupPanel->dialogPath);

    // Quick list of disk images in disks_5.4/ (mirrors the cassette dialog).
    // Cached: a modal is re-rendered every frame, and this walked the folder
    // each time, with the throwing filesystem overloads.
    {
        const auto& listing = mediaDirs_.listing(lastFrameTime,
            "disks_5.4",
            { "disks_5.4", "../disks_5.4", "../../disks_5.4" },
            { ".dsk", ".do", ".po", ".d13", ".nib", ".nb2", ".woz" }, /*recursive=*/false);
        if (!listing.dir.empty()) {
            ImGui::Separator();
            ImGui::TextDisabled("%s/", listing.dir.c_str());
            for (const auto& row : listing.entries) {
                if (ImGui::Selectable(row.name.c_str()) && popupPanel)
                    popupPanel->dialogPath = row.path;
            }
        }
    }

    ImGui::Separator();
    if (ImGui::Button("Insert", ImVec2(120, 0))) {
        if (popupCard && popupPanel && !popupPanel->dialogPath.empty()) {
            // Coordinator so the path is persisted — see the note on the
            // Library insert above (bug hunt 4 #7).
            const auto m = storageCoordinator_->mountDiskII(
                *controller, *settings, popupCard->getSlot(), 0,
                popupPanel->dialogPath, /*seekTrackZero=*/false);
            const std::string err = m.error;
            if (m.ok) {
                tapeStatusMessage = "Disk inserted (slot " +
                    std::to_string(popupCard->getSlot()) + "): " +
                    popupPanel->dialogPath;
            } else {
                tapeStatusMessage = "Insert failed: " + err;
            }
            tapeStatusUntil = lastFrameTime + 5.0;
        }
        diskDialogTargetSlot = -1;   // popup closed — clear the latched slot
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(120, 0))) {
        diskDialogTargetSlot = -1;   // popup closed — clear the latched slot
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}
