// POM2 — GPL-3.0-or-later
#include "MainWindow.h"
#include "DiskIICard.h"
#include "DriveRackInventory.h"
#include "DriveRack_ImGui.h"
#include "DriveRackMount.h"
#include "EmulationController.h"
#include "IconsFontAwesome6.h"
#include "JoystickInput.h"
#include "MediaSource.h"
#include "Memory.h"
#include "MountableMediaCard.h"
#include "Settings.h"
#include "StorageCoordinator.h"
#include "SystemProfile.h"
#include "Utf8Path.h"
#include <cfloat>
#include <utility>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

std::vector<pom2::DrivePicture> MainWindow::collectDrivePictures(bool measureUsage) {
    auto drives = pom2::captureDriveRack(*controller, *storageCoordinator_, activeProfile, measureUsage);
    // The other disks of a loaded disk's archive (a game's sides). Read once
    // per image: this list is rebuilt every frame and the set never changes.
    for (auto& drive : drives) {
        if (!drive.loaded || drive.path.empty()) continue;
        auto it = diskSetCache_.find(drive.path);
        if (it == diskSetCache_.end())
            it = diskSetCache_.emplace(drive.path, pom2::mediaSetOf(drive.path, pom2::mediaCacheDir())).first;
        if (it->second.size() < 2) continue;
        drive.diskSet = it->second;
        for (const auto& disk : drive.diskSet) drive.diskSetNames.push_back(pom2::mediaDisplayName(disk));
    }
    return drives;
}

bool MainWindow::isCompactDriveProfile() const {
    return pom2::profileConfig(activeProfile).noPhysicalSlots;
}

void MainWindow::renderDriveRackWindow() {
    using Kind = pom2::DrivePictureKind;
    const bool compact = isCompactDriveProfile();
    auto drives = collectDrivePictures();
    for (auto& drive : drives)
        if (drive.kind == Kind::DiskII)
            drive.texture = compact ? retroArtwork_.driveIIc(drive.loaded, drive.busy)
                                    : retroArtwork_.drive(drive.bay, drive.loaded, drive.busy);
        else if (drive.kind == Kind::Floppy35)
            drive.texture = retroArtwork_.drive35(drive.busy);
        else if (drive.kind == Kind::HardDisk)
            drive.texture = retroArtwork_.hardDisk(drive.busy);
    if (focusDefaultDrives_) { ImGui::SetNextWindowFocus(); focusDefaultDrives_ = false; }
    const auto result = pom2::renderDriveRack(show(pom2::PanelId::Drives), drives);
    driveRackHits_ = result.hits;
    driveRackHitFrame_ = ImGui::GetFrameCount();
    if (result.manage)
        show(pom2::PanelId::Media) = true;
    for (const auto& action : result.actions)
        runDriveRackAction(drives.at(action.driveIndex), action.type, action.path);
}

void MainWindow::renderFileMenuDrives() {
    using Kind = pom2::DrivePictureKind;
    const auto drives = collectDrivePictures();
    if (drives.empty()) {
        ImGui::TextDisabled("No drive in this machine");
        return;
    }
    for (const auto& drive : drives) {
        const char* icon = drive.kind == Kind::HardDisk ? ICON_FA_HARD_DRIVE
                                                        : ICON_FA_FLOPPY_DISK;
        const std::string id = "##drive" + std::to_string(drive.slot) + "_" +
                               std::to_string(drive.bay);
        if (!drive.loaded) {
            const std::string label = std::string(icon) + "  " + drive.label +
                                      "  —  Insert…" + id;
            if (ImGui::MenuItem(label.c_str()))
                runDriveRackAction(drive, pom2::DriveRackAction::Type::Insert);
            continue;
        }
        const std::string name = pom2::utf8(pom2::fsPath(drive.path).filename());
        const std::string label = std::string(icon) + "  " + drive.label + "  —  " +
                                  name + id;
        if (ImGui::BeginMenu(label.c_str())) {
            // A session's disk with no file behind it: an eject would drop
            // the guest's writes, as every other panel already refuses (bug
            // hunt 2026-12-09). Saving the session keeps it.
            if (ImGui::MenuItem(ICON_FA_EJECT "  Eject", nullptr, false,
                                drive.path != "(session disk)"))
                runDriveRackAction(drive, pom2::DriveRackAction::Type::Eject);
            if (ImGui::MenuItem(ICON_FA_LOCK "  Write-protected", nullptr, drive.writeProtected))
                runDriveRackAction(drive, pom2::DriveRackAction::Type::ToggleWrite);
            if (drive.diskSet.size() > 1) {
                ImGui::Separator();
                ImGui::TextDisabled(ICON_FA_SHUFFLE "  Change disk");
                for (std::size_t i = 0; i < drive.diskSet.size(); ++i) {
                    const bool current = drive.diskSet[i] == drive.path;
                    const std::string item = "    " + drive.diskSetNames[i] + "##set" + std::to_string(i);
                    if (ImGui::MenuItem(item.c_str(), nullptr, current, !current))
                        runDriveRackAction(drive, pom2::DriveRackAction::Type::Swap, drive.diskSet[i]);
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", drive.path.c_str());
    }
}

// One drive action, wherever it was asked for (the rack's picture, the File
// menu). Insert opens the rack's file picker on that drive.
void MainWindow::runDriveRackAction(const pom2::DrivePicture& drive,
                                    pom2::DriveRackAction::Type type,
                                    const std::string& path) {
    using Kind = pom2::DrivePictureKind;
    if (type == pom2::DriveRackAction::Type::Insert) {
#ifdef __EMSCRIPTEN__
        chooseBrowserDisk(&drive);
#else
        driveRackPickerProfile_ = activeProfile;
        driveRackFilePicker_.open(drive);
#endif
        return;
    }
    if (type == pom2::DriveRackAction::Type::Mount) {
        insertDriveRackImage(drive, path);
        return;
    }
    if (type == pom2::DriveRackAction::Type::Swap) {
        swapDriveDisk(drive, path);
        return;
    }
    pom2::StorageCoordinator::MediaCommandResult command;
    if (type == pom2::DriveRackAction::Type::ToggleWrite)
        command = storageCoordinator_->setDriveMediaNotch(*controller, drive.path, !drive.writeProtected);
    else if (drive.slot < 0)
        command = storageCoordinator_->ejectDisk35(*controller, *settings, drive.bay, true);
    else if (drive.kind == Kind::DiskII)
        command = storageCoordinator_->ejectDiskII(*controller, *settings, drive.slot, drive.bay);
    else
        command = storageCoordinator_->ejectMediaBay(*controller, *settings, drive.slot, drive.bay);
    tapeStatusMessage = command.ok
        ? (type == pom2::DriveRackAction::Type::Eject ? "Disk ejected" : "Disk write protection updated")
        : command.error;
    tapeStatusUntil = lastFrameTime + 4.0;
}

bool MainWindow::insertDriveRackImage(const pom2::DrivePicture& target, const std::string& path,
                                      bool explain) {
    std::string error;
    DiskSlotClass fileKind = DiskSlotClass::Unknown;
    const bool ok = pom2::mountEmptyDrive(*controller, *settings, *storageCoordinator_, target, path,
                                          error, &fileKind);
    if (ok) noteLibraryRecent(path);
    tapeStatusMessage = ok ? "Inserted into " + target.label + ": " + path : error;
    tapeStatusUntil = lastFrameTime + 5.0;
    if (!ok && explain) {
        showDiskRefusal(path, error);
        // A disk of the wrong kind for this drive: offer the empty drive of
        // this machine that does take it (Stephane's 5.25-inch image dropped
        // on the 3.5-inch drive of the web demo, 2026-10-20). A button, not a
        // silent redirection: the user picked a drive and is told why not.
        // Only for a file of the wrong KIND: a right-kind file the loader
        // refused (a truncated .dsk, an HDV too large) would fail the same
        // way in the other drive.
        if (fileKind != DiskSlotClass::Unknown && !pom2::driveTakes(target.kind, fileKind)) {
            const auto drives = collectDrivePictures();
            if (const auto* other = pom2::emptyDriveFor(drives, fileKind);
                other && !(other->slot == target.slot && other->bay == target.bay && other->kind == target.kind)) {
                diskRefusalAlternative_ = *other;
                diskRefusalPath_ = path;
            }
        }
    }
    return ok;
}

bool MainWindow::swapDriveDisk(const pom2::DrivePicture& drive, const std::string& path)
{
    std::string error;
    const bool ok = pom2::swapRackDisk(*controller, *settings, *storageCoordinator_, drive, path, error);
    tapeStatusMessage = ok ? drive.label + ": " + pom2::mediaDisplayName(path) : error;
    tapeStatusUntil = lastFrameTime + 5.0;
    if (!ok) showDiskRefusal(path, error);
    return ok;
}

void MainWindow::showDiskRefusal(const std::string& path, const std::string& why)
{
    diskRefusalAlternative_.reset();
    diskRefusalPath_.clear();
    diskRefusalFile_ = pom2::utf8(pom2::fsPath(path).filename());
    diskRefusalText_ = why;
    diskRefusalPending_ = true;
}

void MainWindow::renderDiskRefusal()
{
    constexpr const char* kTitle = "Disk not inserted###diskrefusal";
    if (diskRefusalPending_) {
        diskRefusalPending_ = false;
        ImGui::OpenPopup(kTitle);
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(ImGui::GetFontSize() * 26, 0),
                                        ImVec2(ImGui::GetFontSize() * 34, FLT_MAX));
    if (!ImGui::BeginPopupModal(kTitle, nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        return;
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32);
    ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.30f, 1.0f), ICON_FA_TRIANGLE_EXCLAMATION
                       "  %s was not inserted", diskRefusalFile_.empty()
                           ? "The disk" : diskRefusalFile_.c_str());
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::TextUnformatted(diskRefusalText_.c_str());
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    const float w = ImGui::GetFontSize() * 6;
    bool insertElsewhere = false;
    // Enter takes the offer only once the dialog has been on screen a moment,
    // and only a fresh press: in the browser the refusal arrives when the
    // upload ends, maybe while the player is typing RETURN into the Apple
    // (bug hunt 2026-11-25).
    if (ImGui::IsWindowAppearing()) diskRefusalShownAt_ = ImGui::GetTime();
    const bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter, /*repeat=*/false) &&
                       ImGui::GetTime() - diskRefusalShownAt_ > 0.5;
    // A kiosk may have a gamepad and nothing else.
    const bool padClose = kioskMode() && joystick && ImGui::GetTime() - diskRefusalShownAt_ > 0.5 &&
                          (joystick->uiNav().confirm || joystick->uiNav().cancel);
    if (diskRefusalAlternative_) {
        const std::string label = ICON_FA_ARROW_RIGHT "  Insert into " + diskRefusalAlternative_->label;
        if (ImGui::Button(label.c_str()) || enter) insertElsewhere = true;
        ImGui::SameLine();
    }
    ImGui::SetCursorPosX(ImGui::GetWindowWidth() - w - ImGui::GetStyle().WindowPadding.x);
    if (insertElsewhere || ImGui::Button(diskRefusalAlternative_ ? "Cancel" : "OK", ImVec2(w, 0)) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape) || padClose ||
        (!diskRefusalAlternative_ && enter))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (insertElsewhere) {
        const auto target = *diskRefusalAlternative_;
        const auto path = diskRefusalPath_;
        diskRefusalAlternative_.reset();
        insertDriveRackImage(target, path);
    }
}

void MainWindow::processDriveRackFileDrop() {
    if (const auto selected = driveRackFilePicker_.render()) {
        if (driveRackPickerProfile_ != activeProfile) {
            driveRackFilePicker_.complete(false, "Machine changed. Cancel and select a drive again.");
        } else if (selected->boot) {
            std::string error;
            const bool ok = insertAndBootImage(selected->path, error);
            tapeStatusMessage = ok ? "Disk inserted and booted: " + selected->path
                                   : "Insert and boot failed: " + error;
            tapeStatusUntil = lastFrameTime + (ok ? 5.0 : 10.0);
            driveRackFilePicker_.complete(ok, error);
        } else {
            // Explained like a drop: a file of the wrong kind gets the offer
            // of the drive that takes it, which the picker alone never made.
            (void)insertDriveRackImage(selected->target, selected->path, /*explain=*/true);
            // The refusal dialog explains a failure: the picker closes behind it.
            driveRackFilePicker_.complete(true, "");
        }
    }
    if (driveRackPendingDrop_.empty()) return;
    auto paths = std::move(driveRackPendingDrop_);
    driveRackPendingDrop_.clear();
    if (driveRackHitFrame_ == ImGui::GetFrameCount()) {
        for (const auto& hit : driveRackHits_) {
            if (driveRackDropPosition_.x < hit.x0 || driveRackDropPosition_.x >= hit.x1 ||
                driveRackDropPosition_.y < hit.y0 || driveRackDropPosition_.y >= hit.y1) continue;
            insertDriveRackImage(hit.drive, paths.front());
            return; // No fallback to another drive, including on error or an occupied bay.
        }
    }
    // Not the ROM offer: dropping your own dump is an answer to it, and a disk
    // dropped then waits for the ROM.
    const bool overRomOffer = ImGui::GetFrameCount() - romOfferFrame_ <= 1;
    if (!overRomOffer &&
        ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
        tapeStatusMessage = "Close the dialog first, then drop the file again.";
        tapeStatusUntil = lastFrameTime + 4.0;
        return;
    }
    std::vector<const char*> raw;
    for (const auto& path : paths) raw.push_back(path.c_str());
    onFileDrop(static_cast<int>(raw.size()), raw.data());
}

bool MainWindow::mountIntoDrive(int slot, int drive, const std::string& path, std::string& errOut,
                                const std::string& bootDisk)
{
    return pom2::mountNamedDrive(*controller, *storageCoordinator_, slot, drive, path, errOut, bootDisk);
}

#ifdef __EMSCRIPTEN__
void MainWindow::copyBrowserSetupLink()
{
    // [{"key":"s6d1","path":"/…"}] — MEMFS paths are POM2's own (bundle
    // paths, /uploads/…), but a quote or a backslash is escaped all the same.
    auto quote = [](const std::string& v) {
        std::string o = "\"";
        for (char c : v) {
            if (c == '"' || c == '\\') o.push_back('\\');
            if (static_cast<unsigned char>(c) >= 0x20) o.push_back(c);
        }
        return o + "\"";
    };
    std::string json = "[";
    {
        auto st = controller->lockState();
        auto& bus = st.memory().slotBus();
        for (int s = 7; s >= 1; --s) {
            SlotPeripheral* card = bus.peripheral(s);
            std::vector<std::pair<int, std::string>> held;
            if (auto* disk = dynamic_cast<DiskIICard*>(card)) {
                for (int d = 0; d < DiskIICard::kDriveCount; ++d)
                    if (disk->isDiskLoaded(d)) held.emplace_back(d, disk->getDiskPath(d));
            } else if (auto* media = dynamic_cast<pom2::MountableMediaCard*>(card)) {
                for (int b = 0; b < media->bayCount() && b < 14; ++b) {
                    const auto info = media->bayInfo(b);
                    if (!info.path.empty()) held.emplace_back(b, info.path);
                }
            }
            for (const auto& [d, p] : held) {
                if (json.size() > 1) json += ",";
                // A disk unpacked from a downloaded .zip / .7z / .gz: the
                // archive's path, which the page knows the URL of.
                const std::string source = pom2::mediaSourceOf(p);
                json += "{\"key\":" + quote("s" + std::to_string(s) + "d" + std::to_string(d + 1)) +
                        ",\"path\":" + quote(source.empty() ? p : source) + "}";
            }
        }
    }
    json += "]";
    const std::string preset(pom2::profileConfig(activeProfile).key);
    int skipped = EM_ASM_INT({
        return Module.pom2CopySetupLink ? Module.pom2CopySetupLink(UTF8ToString($0), UTF8ToString($1)) : -1;
    }, preset.c_str(), json.c_str());
    if (skipped >= 0)
        skipped += pom2::disksOutsideSlots(
            pom2::captureDriveRack(*controller, *storageCoordinator_, activeProfile));
    tapeStatusMessage = skipped < 0 ? std::string("Could not build the link")
        : skipped == 0 ? std::string("Link to this setup copied (also in the address bar)")
        : "Link copied; " + std::to_string(skipped) +
          " disk(s) cannot be put in a link";
    tapeStatusUntil = lastFrameTime + 6.0;
}
#endif
