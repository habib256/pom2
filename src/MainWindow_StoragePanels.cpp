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
#include "ProDOSHardDiskCard.h"
#include "Settings.h"
#include "StorageCoordinator.h"
#include "FilePathPicker.h"
#include "HdvController_ImGui.h"
#include "Logger.h"
#include "MediaBoot.h"
#include "ProDOSVolume.h"
#include "SmartPort_ImGui.h"
#include "imgui.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace {
// Sentinel prefix used in HdvController_ImGui::LibraryEntry::fullPath to
// flag the synthetic prodos_folder/ host-folder mount. The dispatcher in
// renderHdvPanelWindow detects this prefix and routes to the synthesiser
// instead of treating the path as a real .hdv file.
constexpr const char* kProDOSHostSentinel = "@PRODOS_HOST_FOLDER@:";
} // namespace

void MainWindow::renderSmartPortPanelWindow()
{
    if (!show(pom2::PanelId::SmartPort)) return;

    // One acquisition for every unit row, with the card resolved from the live
    // bus inside it: a unit pointer kept across acquisitions can be freed by a
    // slot rebuild.
    const auto snap = storageCoordinator_->captureSmartPortPanel(*controller);

    char title[64];
    if (snap.plugged) {
        std::snprintf(title, sizeof(title),
                      "SmartPort Configuration (slot %d)", snap.slot);
    } else {
        std::snprintf(title, sizeof(title),
                      "SmartPort Configuration");
    }

    auto r = smartPortPanel->render(title, show(pom2::PanelId::SmartPort), snap);

    if (!snap.plugged) return;

    // Notch toggles first, unlocked (they chmod the file), and taken out of
    // the request so applySmartPortPanel's write-back branch — kept for the
    // AI server — does not also flip the process flag.
    for (std::size_t i = 0; i < r.units.size() && i < snap.units.size(); ++i) {
        if (!r.units[i].writeBackChanged) continue;
        r.units[i].writeBackChanged = false;
        const bool protect = !r.units[i].writeBackOn;
        if (snap.units[i].hostFolder) {
            setHostFolderSync(snap.slot, static_cast<int>(i), !protect);
            continue;
        }
        const auto n = storageCoordinator_->setDriveMediaNotch(
            *controller, snap.units[i].path, protect);
        tapeStatusMessage = "SmartPort unit " + std::to_string(i + 1) +
            (n.ok ? (protect ? ": WRITE-PROTECTED" : ": WRITABLE") : ": " + n.error);
        tapeStatusUntil = lastFrameTime + 4.0;
    }

    // Settings under the lock; type changes, ejects, mounts after it, each
    // saving the outgoing unit unlocked (a failed save aborts it, bug hunt 4
    // #3); each drops the rewind ring and ends an input recording.
    const auto status =
        storageCoordinator_->applySmartPortPanel(*controller, *settings,
                                                 snap.slot, r);
    if (!status.message.empty()) {
        tapeStatusMessage = status.message;
        tapeStatusUntil   = lastFrameTime + status.visibleSeconds;
    }
}

void MainWindow::renderHdvPanelWindow()
{
    if (!show(pom2::PanelId::Hdv)) return;

    pom2::HdvController_ImGui::DriveSnapshot snap;
    if (primaryHdvCard()) {
        std::lock_guard<std::mutex> lk(controller->stateMutex());
        snap.imageLoaded       = primaryHdvCard()->isImageLoaded();
        snap.imagePath         = primaryHdvCard()->getImagePath();
        snap.blockCount        = primaryHdvCard()->getBlockCount();
        snap.writeBackEnabled  = primaryHdvCard()->isWriteBackEnabled();
        snap.writeProtected    = primaryHdvCard()->isWriteProtected();
        snap.hasUnsavedChanges = primaryHdvCard()->hasUnsavedChanges();
        snap.supportsWriteBack = primaryHdvCard()->canWriteBack();
        snap.isSynthVolume     = primaryHdvCard()->isSynthVolumeMounted();
        if (snap.isSynthVolume) snap.writeBackEnabled = primaryHdvCard()->backing().folderSync();
        snap.textConversion    = primaryHdvCard()->backing().hostFolderTextConversion();
        snap.persistenceState  = primaryHdvCard()->backing().persistenceState();
        snap.persistenceError  = primaryHdvCard()->backing().persistenceError();
    }

    // Library scan — hdv/ for .hdv and .2mg, sorted alphabetically so the
    // list stays stable across frames regardless of dirent order. Plus a
    // synthetic entry for prodos_folder/ if that folder exists (host-folder
    // mount: contents are synthesised into a read-only ProDOS volume on
    // click, see kProDOSHostSentinel below).
    {
        // Cached and non-throwing — this ran a RECURSIVE walk of hdv/ on
        // every frame the panel was open, with the throwing overloads. See
        // MediaDirectoryCache.
        const auto& library = mediaDirs_.listing(lastFrameTime,
            "hdv:panel", { "hdv", "../hdv", "../../hdv" },
            { ".hdv", ".2mg", ".2img" }, /*recursive=*/true);
        for (const auto& row : library.entries) {
            pom2::HdvController_ImGui::LibraryEntry e;
            e.displayName = row.name;
            e.fullPath    = row.path;
            snap.library.push_back(std::move(e));
        }

        // The host-folder mount; its count is every regular file.
        const auto& hostFolder = mediaDirs_.listing(lastFrameTime,
            "prodos_folder",
            { "prodos_folder", "../prodos_folder", "../../prodos_folder" },
            {}, /*recursive=*/false);
        if (!hostFolder.dir.empty()) {
            pom2::HdvController_ImGui::LibraryEntry e;
            e.displayName = "[host folder] " + hostFolder.dir + "/  ("
                          + std::to_string(hostFolder.entries.size())
                          + " files)";
            e.fullPath    = std::string(kProDOSHostSentinel) + hostFolder.dir;
            snap.library.push_back(std::move(e));
        }
    }

    // HDV = bottom-left panel in the curated layout (under the Screen).
    ImGui::SetNextWindowPos (ImVec2(5,    600), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(1040, 390), ImGuiCond_FirstUseEver);
    // Title reflects the actual slot the HDV card is plugged in.
    char hdvTitle[48];
    std::snprintf(hdvTitle, sizeof(hdvTitle), "HDV (slot %d)",
                  primaryHdvCard() ? primaryHdvCard()->getSlot() : 5);
    auto result = hdvPanel->render(hdvTitle, show(pom2::PanelId::Hdv), snap);

    if (result.writeBackToggleChanged && primaryHdvCard() && snap.isSynthVolume) {
        setHostFolderSync(primaryHdvCard()->getSlot(), 0, result.writeBackNewValue);
    } else if (result.writeBackToggleChanged && primaryHdvCard()) {
        // The notch on the image file (MediaNotch.h) — travels with it.
        const bool protect = !result.writeBackNewValue;
        const auto n = storageCoordinator_->setMediaNotch(
            *controller, snap.imagePath, protect);
        tapeStatusMessage = !n.ok ? "HDV: " + n.error
            : protect ? "HDV: image WRITE-PROTECTED" : "HDV: image WRITABLE";
        tapeStatusUntil   = lastFrameTime + 4.0;
    }
    if (result.requestEject && primaryHdvCard()) {
        const auto r = storageCoordinator_->ejectMediaBay(
            *controller, *settings, primaryHdvCard()->getSlot(), 0);
        if (r.ok) hdvStatus = "no image mounted";
        tapeStatusMessage = r.ok
            ? (r.notice.empty() ? "HDV ejected" : "HDV ejected: " + r.notice)
            : "HDV eject failed: " + r.error;
        tapeStatusUntil   = lastFrameTime + (r.notice.empty() ? 4.0 : 10.0);
    }
    if (result.requestBoot && primaryHdvCard()) {
        bootHdvImage();
    }
    if (!result.requestMountAndBoot.empty() && primaryHdvCard()) {
        const std::string path = result.requestMountAndBoot;
        const std::string sentinel(kProDOSHostSentinel);

        if (path.rfind(sentinel, 0) == 0) {
            // Host-folder mount: synthesise a ProDOS volume from
            // the folder contents and load it into drive 1 of the first HDV
            // card (`primaryHdvCard()`, slot 5 on the default map). We do
            // NOT auto-boot — block 0 is zero, so the volume isn't
            // bootable. The user boots ProDOS from elsewhere (Disk II or
            // an HDV) and ProDOS then sees /HOST/ as a second drive.
            const std::string hostDir = path.substr(sentinel.size());
            std::vector<std::uint8_t> bytes;
            auto br = pom2::buildVolumeFromFolder(
                hostDir, "HOST", bytes, hdvPanel->convertHostFolderText);
            if (!br.ok) {
                tapeStatusMessage = "ProDOS synth failed: " + br.error;
                tapeStatusUntil   = lastFrameTime + 5.0;
                return;
            }
            // Through the coordinator: `loadImageFromBytes` SAVES whatever
            // is mounted before replacing it, and this held `stateMutex`
            // across that write — up to 30 ms for a 32 MiB HDV, against a
            // 20 ms PAL frame. The coordinator flushes the outgoing image
            // two-phase and refuses the mount if it could not be saved.
            const auto mounted = storageCoordinator_->mountBlockBytes(
                *controller, *settings, primaryHdvCard()->getSlot(),
                std::move(bytes), std::string("[host folder] ") + hostDir,
                hostDir, 0, hdvPanel->convertHostFolderText);
            const bool ok = mounted.ok;
            if (ok) {
                hdvPath   = path;
                hdvStatus = std::string("synth from ") + hostDir +
                            " (" + std::to_string(br.filesIncluded) + " files)";
            } else {
                hdvStatus = mounted.error.empty() ? "synth load failed"
                                                  : mounted.error;
            }
            if (ok) {
                char msg[200];
                std::snprintf(msg, sizeof(msg),
                    "/HOST/ mounted from %s (%zu files, %zu skipped, %zu blocks). Boot ProDOS from another drive.",
                    hostDir.c_str(), br.filesIncluded, br.filesSkipped, br.totalBlocks);
                tapeStatusMessage = msg;
                if (!mounted.notice.empty()) tapeStatusMessage += " " + mounted.notice;
                pom2::log().info("HDV",
                    std::string("Synthesised volume from ") + hostDir +
                    " (" + std::to_string(br.filesIncluded) + " files, " +
                    std::to_string(br.totalBlocks) + " blocks)");
            } else {
                tapeStatusMessage = "Synth load failed";
            }
            tapeStatusUntil = lastFrameTime + (mounted.notice.empty() ? 8.0 : 12.0);
            return;
        }

        // Real .hdv / .2mg / .po file: load under the lock so the card
        // has the right blocks before bootFromSlot wipes RAM and jumps
        // PC = $C(N)00 (where N is the slot the card actually lives in).
        // Two-step lock is safe — the CPU worker only resumes when
        // bootFromSlot flips mode to Running.
        bool ok = false;
        std::string err;
        std::string notice;
        {
            // Through the coordinator: same two-phase read (32 MiB off the
            // lock), plus the hdv_path key written with the mount. The bare
            // helper left the key stale, so the panel and settings disagreed
            // until the next shutdown.
            {
                const auto r = storageCoordinator_->mountMediaBay(
                    *controller, *settings, primaryHdvCard()->getSlot(), 0,
                    path);
                ok  = r.ok;
                err = r.error;
                notice = r.notice;
            }
            if (ok) {
                noteLibraryRecent(path);
                hdvPath   = path;
                hdvStatus = std::string("loaded: ") + path;
            } else {
                hdvStatus = "no image mounted";
            }
        }
        if (ok) {
            const bool booted = pom2::bootMountedMedia(*controller, primaryHdvCard()->getSlot(), 0, err);
            pom2::log().info("HDV",
                "slot " + std::to_string(primaryHdvCard()->getSlot()) +
                " library click → mount + boot: " + path);
            tapeStatusMessage = booted ? "Mounting + booting HDV (slot " +
                std::to_string(primaryHdvCard()->getSlot()) + "): " + path
                : "Mounted, boot failed: " + err;
            if (!notice.empty()) tapeStatusMessage += " " + notice;
        } else {
            tapeStatusMessage = "Boot failed: " + err;
        }
        tapeStatusUntil = lastFrameTime + (notice.empty() ? 4.0 : 10.0);
    }
    if (!result.requestMountOnly.empty() && primaryHdvCard()) {
        // Right-click "mount only": swap the image without booting.
        // Host-folder sentinel is handled the same as mount-and-boot
        // above (it never auto-boots anyway), so funnel both branches
        // here when no Apple II reset is wanted.
        const std::string path = result.requestMountOnly;
        const std::string sentinel(kProDOSHostSentinel);

        bool ok = false;
        std::string err;
        std::string notice;
        if (path.rfind(sentinel, 0) == 0) {
            const std::string hostDir = path.substr(sentinel.size());
            std::vector<std::uint8_t> bytes;
            auto br = pom2::buildVolumeFromFolder(
                hostDir, "HOST", bytes, hdvPanel->convertHostFolderText);
            if (!br.ok) {
                tapeStatusMessage = "ProDOS synth failed: " + br.error;
                tapeStatusUntil   = lastFrameTime + 5.0;
                return;
            }
            // Same as the mount-and-boot branch above: the coordinator
            // flushes the outgoing image off the lock and refuses the mount
            // when that write fails.
            const auto mounted = storageCoordinator_->mountBlockBytes(
                *controller, *settings, primaryHdvCard()->getSlot(),
                std::move(bytes), std::string("[host folder] ") + hostDir,
                hostDir, 0, hdvPanel->convertHostFolderText);
            ok = mounted.ok;
            notice = mounted.notice;
            if (ok) {
                hdvPath   = path;
                hdvStatus = std::string("synth from ") + hostDir;
            } else {
                err = mounted.error.empty() ? "synth load failed"
                                            : mounted.error;
                hdvStatus = err;
            }
        } else {
            // Through the coordinator: same two-phase read (32 MiB off the
            // lock), plus the hdv_path key written with the mount. The bare
            // helper left the key stale, so the panel and settings disagreed
            // until the next shutdown.
            {
                const auto r = storageCoordinator_->mountMediaBay(
                    *controller, *settings, primaryHdvCard()->getSlot(), 0,
                    path);
                ok  = r.ok;
                err = r.error;
                notice = r.notice;
            }
            if (ok) {
                noteLibraryRecent(path);
                hdvPath   = path;
                hdvStatus = std::string("loaded: ") + path;
            } else {
                hdvStatus = "no image mounted";
            }
        }
        if (ok) {
            pom2::log().info("HDV",
                std::string("Library right-click → mount only: ") + path);
            tapeStatusMessage = "Mounted (no boot): " + path;
            if (!notice.empty()) tapeStatusMessage += " " + notice;
        } else {
            tapeStatusMessage = "Mount failed: " + err;
        }
        tapeStatusUntil = lastFrameTime + (notice.empty() ? 4.0 : 10.0);
    }
}

void MainWindow::renderHdvFileDialog()
{
    if (hdvPanel->mountDialogOpen) {
        ImGui::OpenPopup("Mount HDV image");
        hdvPanel->mountDialogOpen = false;
    }
    if (!ImGui::BeginPopupModal("Mount HDV image", nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize)) return;

    ImGui::TextUnformatted("ProDOS block-device image — .hdv (raw blocks)"
                           " or .2mg (with 2IMG header, ProDOS order)");
    pom2::filePathInput("##HdvPath", hdvPanel->dialogPath);

    pom2::browseFilePath(false, "Choose hard disk image", "hdv,po,2mg,2img", hdvPanel->dialogPath);

    {
        const auto& listing = mediaDirs_.listing(lastFrameTime,
            "hdv:dialog", { "hdv", "../hdv", "../../hdv" },
            { ".hdv", ".2mg", ".2img" }, /*recursive=*/false);
        if (!listing.dir.empty()) {
            ImGui::Separator();
            ImGui::TextDisabled("%s/", listing.dir.c_str());
            for (const auto& row : listing.entries) {
                if (ImGui::Selectable(row.name.c_str()))
                    hdvPanel->dialogPath = row.path;
            }
        }
    }

    ImGui::Separator();
    const bool canMount = primaryHdvCard() && !hdvPanel->dialogPath.empty();
    ImGui::BeginDisabled(!canMount);
    if (ImGui::Button("Mount", ImVec2(120, 0))) {
        std::string mountErr;
        const auto r = storageCoordinator_->mountMediaBay(
            *controller, *settings, primaryHdvCard()->getSlot(), 0,
            hdvPanel->dialogPath);
        mountErr = r.error;
        if (r.ok) {
            hdvPath   = hdvPanel->dialogPath;
            hdvStatus = std::string("loaded: ") + hdvPanel->dialogPath;
            tapeStatusMessage = "HDV mounted: " + hdvPanel->dialogPath;
        } else {
            hdvStatus = "no image mounted";
            tapeStatusMessage = "HDV mount failed: " + mountErr;
        }
        tapeStatusUntil = lastFrameTime + 5.0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Mount and Boot", ImVec2(160, 0))) {
        bool ok = false;
        {
            std::string mountErr;
            const auto r = storageCoordinator_->mountMediaBay(
                *controller, *settings, primaryHdvCard()->getSlot(), 0,
                hdvPanel->dialogPath);
            ok = r.ok;
            mountErr = r.error;
            if (ok) {
                hdvPath   = hdvPanel->dialogPath;
                hdvStatus = std::string("loaded: ") + hdvPanel->dialogPath;
            } else {
                hdvStatus = "no image mounted";
                tapeStatusMessage = "HDV mount failed: " + mountErr;
                tapeStatusUntil   = lastFrameTime + 5.0;
            }
        }
        if (ok) bootHdvImage();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}
