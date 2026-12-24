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
#include "DiskSlotClass.h"
#include "FilePathPicker.h"
#include "Disk35Controller_ImGui.h"
#include "MediaBoot.h"
#include "SystemProfile.h"
#include "imgui.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

bool MainWindow::convertWoz35ToPo(int drive, bool useSmartPort35)
{
    // The way out of a read-only 3.5" WOZ, and the reason it exists: POM2
    // decodes Sony GCR but cannot encode it, so a `.woz` mounted at 800K can
    // never take a guest write — which breaks any program that keeps its
    // configuration on its own program disk (The New Print Shop's printer
    // setup is the canonical case). The decode already produced the exact
    // 1600 blocks a `.po` holds, so the conversion is a file write and
    // nothing more. The WOZ is never touched: it stays the archival master.
    //
    // The coordinator picks the source image by the same routing rule as
    // mount and eject, writes the `.po`, re-mounts it in place of the WOZ and
    // persists the new path — so the drive the panel is showing is the drive
    // that gets converted.
    const auto r = storageCoordinator_->convertDisk35WozToPo(*controller,
                                                             *settings, drive, !useSmartPort35);
    if (!r.ok) {
        tapeStatusMessage = "3.5\" convert failed: " + r.error;
        tapeStatusUntil   = lastFrameTime + 6.0;
        return false;
    }
    // The memoised convert-target name is stale the moment the medium
    // changes: the drive now holds the .po, not the WOZ it was computed from.
    convertSrc_[drive].clear();
    convertDst_[drive].clear();
    tapeStatusMessage = "3.5\" drive " + std::to_string(drive + 1) +
                        " converted to " + r.outputPath + " (now writable)";
    tapeStatusUntil   = lastFrameTime + 6.0;
    return true;
}

void MainWindow::renderDisk35PanelWindow()
{
    if (!show(pom2::PanelId::Disk35)) return;

    pom2::Disk35Controller_ImGui::PanelSnapshot snap;
    // This panel always names the physical Sony mechanisms. Intelligent
    // UniDisk/HD devices have their own SmartPort or Liron media panel.
    snap.supportedByProfile = activeProfile == pom2::SystemProfile::AppleIIcPlus;
    const auto d35 = storageCoordinator_->captureDisk35(*controller, true);
    for (int i = 0; i < 3; ++i) {
        const auto& src = d35.drives[i];
        auto& dst = snap.drives[i];
        dst.connected         = src.connected;
        dst.diskLoaded        = src.loaded;
        dst.motorOn           = src.motorOn;
        dst.track             = src.track;
        dst.side1             = src.side1;
        dst.writeProtected    = src.writeProtected;
        dst.diskPath          = src.path;
        dst.lastError         = src.lastError;
        dst.integrityWarning  = src.integrityWarning;
        dst.hasUnsavedChanges = src.hasUnsavedChanges;
        dst.persistenceState  = src.persistenceState;
        dst.persistenceError  = src.persistenceError;
        dst.writeBackEnabled  = src.writeBackEnabled;
        dst.fileWriteProtected = src.fileWriteProtected;
        dst.isBitstream       = src.isBitstream;
    }

    // Resolve the display hint only on media changes. Conversion checks again.
    for (int i = 0; i < 3; ++i) {
        auto& s = snap.drives[i];
        if (!s.isBitstream) { convertSrc_[i].clear(); convertDst_[i].clear(); continue; }
        if (convertSrc_[i] != s.diskPath) {
            convertSrc_[i] = s.diskPath;
            convertDst_[i] = pom2::StorageCoordinator::freePoNameFor(s.diskPath);
        }
        s.convertTargetPath = convertDst_[i];
    }

    const auto& library = mediaDirs_.disk35(lastFrameTime,
        { "disks_3.5", "../disks_3.5", "../../disks_3.5",
          "disks_5.4", "../disks_5.4", "../../disks_5.4" });
    snap.library.reserve(library.entries.size());
    for (const auto& row : library.entries)
        snap.library.push_back({row.name, row.path});

    ImGui::SetNextWindowPos (ImVec2(1055, 30),  ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(705,  600), ImGuiCond_FirstUseEver);
    char disk35Title[64];
    std::snprintf(disk35Title, sizeof(disk35Title), "Apple 3.5 / Sony (//c+ IWM)");
    auto result = disk35Panel->render(
        disk35Title, show(pom2::PanelId::Disk35), snap);

    if (result.requestConnectionDrive >= 0) {
        const auto command = storageCoordinator_->connectExternalSony35(
            *controller, *settings, result.requestConnectionDrive, result.newConnected);
        tapeStatusMessage = command.ok ? "Sony connection updated" : command.error;
        tapeStatusUntil = lastFrameTime + 4.0;
    }

    if (result.requestConvertDrive >= 0)
        convertWoz35ToPo(result.requestConvertDrive, d35.usesSmartPort());

    for (int d = 0; d < 3; ++d) {
        if (result.requestEject[d]) {
            // Routed like the mount: the coordinator decides whether the
            // medium lives in a SmartPort unit or the on-board pair, ejects
            // there and clears the matching settings key. The two branches
            // here duplicated that decision and only the SmartPort one
            // persisted, so an on-board eject came back on the next launch.
            const auto e = storageCoordinator_->ejectDisk35(*controller,
                                                            *settings, d, true);
            tapeStatusMessage = e.ok
                ? (std::string("3.5\" drive ") +
                   std::to_string(d + 1) + " ejected")
                : ("3.5\" eject failed: " + e.error);
            tapeStatusUntil = lastFrameTime + 4.0;
        }
        // Per-drive write-back toggle. The coordinator applies it under the
        // machine lock — a save-on-eject race against the worker must not
        // half-flip the flag — and persists after unlocking. The on-board
        // branch here never wrote a settings key at all, so that toggle was
        // forgotten every launch.
        if (result.requestWriteBackToggle[d]) {
            // The tab on the disk (MediaNotch.h): the file's read-only bit.
            const bool protect = !result.newWriteBack[d];
            const auto n = storageCoordinator_->setDriveMediaNotch(
                *controller, snap.drives[d].diskPath, protect);
            tapeStatusMessage = std::string("3.5\" drive ")
                + std::to_string(d + 1)
                + (n.ok ? (protect ? ": disk WRITE-PROTECTED"
                                   : ": disk WRITABLE (saved as it is written)")
                        : ": " + n.error);
            tapeStatusUntil = lastFrameTime + 4.0;
        }
    }
    if (result.openMountDialog) {
        disk35Panel->mountDialogOpen     = true;
        disk35Panel->mountDialogForDrive = result.openMountDialogForDrive;
        if (disk35Panel->dialogPath.empty()) disk35Panel->dialogPath = "disks_3.5/";
    }
    if (!result.requestMountPath.empty()) {
        std::string err;
        if (mountOnboard35(result.requestMountDrive, result.requestMountPath, err)) {
            tapeStatusMessage = "3.5\" mounted: " + result.requestMountPath;
        } else {
            tapeStatusMessage = "3.5\" mount failed: " + err;
        }
        tapeStatusUntil = lastFrameTime + 4.0;
    }
    // The reset firmware must be able to reach the requested Sony first.
    if (!result.requestInsertAndBoot.empty()) {
        const int d = result.insertAndBootDrive;
        std::string err;
        if (mountOnboard35(d, result.requestInsertAndBoot, err)) {
            const bool booted = pom2::bootMountedMedia(*controller, -1, d, err);
            tapeStatusMessage = booted ? "Booting Sony drive " + std::to_string(d + 1)
                + ": " + result.requestInsertAndBoot : "Mounted, boot failed: " + err;
        } else {
            tapeStatusMessage = "3.5\" boot failed: " + err;
        }
        tapeStatusUntil = lastFrameTime + 4.0;
    }
}

void MainWindow::renderDisk35FileDialog()
{
    if (disk35Panel->mountDialogOpen) {
        ImGui::OpenPopup("Mount 3.5\" image");
        disk35Panel->mountDialogOpen = false;
    }
    if (!ImGui::BeginPopupModal("Mount 3.5\" image", nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize)) return;

    const int drive = disk35Panel->mountDialogForDrive;
    if (drive == 0)
        ImGui::TextUnformatted("Target drive: 1 (internal Sony, //c+ IWM)");
    else
        ImGui::Text("Target drive: %d (external Sony %d, //c+ IWM)", drive + 1, drive);
    ImGui::TextUnformatted("Sony 3.5\" image — .po, .2mg, .2img, .woz, .moof, .dsk or .image");
    pom2::filePathInput("##Disk35Path", disk35Panel->dialogPath);

    pom2::browseFilePath(false, "Choose 3.5-inch image", pom2::image_files::kFloppy35, disk35Panel->dialogPath);

    {
        const auto& listing = mediaDirs_.images(lastFrameTime,
            "disks_3.5",
            { "disks_3.5", "../disks_3.5", "../../disks_3.5" },
            pom2::image_files::kFloppy35, /*recursive=*/false);
        if (!listing.dir.empty()) {
            ImGui::Separator();
            ImGui::TextDisabled("%s/", listing.dir.c_str());
            for (const auto& row : listing.entries) {
                if (ImGui::Selectable(row.name.c_str()))
                    disk35Panel->dialogPath = row.path;
            }
        }
    }

    ImGui::Separator();
    if (ImGui::Button("Mount", ImVec2(120, 0))) {
        if (!disk35Panel->dialogPath.empty()) {
            // This panel names only the //c+'s physical Sony drives; a card's
            // units are mounted from their own drive rows.
            std::string err;
            if (mountOnboard35(disk35Panel->mountDialogForDrive,
                             disk35Panel->dialogPath, err)) {
                tapeStatusMessage = "3.5\" mounted: " + disk35Panel->dialogPath;
            } else {
                tapeStatusMessage = "3.5\" mount failed: " + err;
            }
            tapeStatusUntil = lastFrameTime + 5.0;
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}
