// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "MainWindow.h"

#include "Block512Backing.h"
#include "Disk35Image.h"
#include "DiskIICard.h"
#include "DiskInspectorDevices.h"
#include "DiskLibrary_ImGui.h"
#include "EmulationController.h"
#include "ProgramLoad.h"
#include "Sony35Drive.h"
#include "aykeys/AyKeysEditor.h"

#include <algorithm>
#include <memory>

namespace {

bool commitCatalogImport(EmulationController& controller, const pom2::DiskFileImport& pending,
                         bool replace, std::string& error)
{
    using pom2::Block512Backing;
    using pom2::inspector::Device;
    using pom2::inspector::devices;
    const auto& path = pending.imagePath;
    if (pom2::mediaFileServed(path) || pom2::mediaFileServedElsewhere(path)) {
        error = "Stop serving the disk before importing into it";
        return false;
    }

    std::vector<std::pair<int, std::string>> mounted;
    {
        auto state = controller.lockState();
        for (const auto& disk : devices(state, controller))
            if (disk.loaded()) mounted.emplace_back(disk.id, disk.path());
    }
    const auto match = std::find_if(mounted.begin(), mounted.end(), [&](const auto& disk) {
        return Block512Backing::sameFile(disk.second, path);
    });
    if (match == mounted.end()) {
        if (pom2::mediaFileIsMounted(path)) {
            error = "The disk is in use by another drive or POM2 process";
            return false;
        }
        return pending.commit(replace, error);
    }
    std::error_code ec;
    const auto selectedImage = std::filesystem::canonical(pom2::fsPath(path), ec);
    if (ec || std::filesystem::canonical(pom2::fsPath(match->second), ec) != selectedImage || ec) {
        error = "Open Disk contents from the mounted drive to import through its image path";
        return false;
    }

    const auto findDrive = [&](const pom2::StateAccess& state) {
        for (const auto& disk : devices(state, controller))
            if (disk.id == match->first && disk.path() == match->second) return disk;
        return Device{};
    };
    pom2::MachineHold hold(controller);
    hold.engage();
    DiskIICard::ReloadRequest request;
    Device before;
    uint64_t mountId = 0;
    {
        auto state = controller.lockState();
        before = findDrive(state);
        if (before.card) {
            const auto& image = before.card->driveImage(before.drive);
            if (image.isWriteProtected() || image.isSurfaceBlank()) {
                error = "Use a formatted, writable disk";
                return false;
            }
            if (!before.card->beginReload(before.drive, request, error)) return false;
        } else if (before.blocks && before.blocks->canReloadCleanImage()) {
            mountId = before.blocks->mountId();
        } else if (before.image35 && before.image35->sessionReplaceable() &&
                   !before.image35->isSessionMedia() && !before.image35->isWriteProtected() &&
                   before.image35->path() == before.image35->persistedPath() &&
                   (!before.sony || !before.sony->isMotorOn())) {
            mountId = before.image35->mountId();
        } else {
            error = "Use an unlocked, file-backed disk and wait for its motor and pending writes to stop";
            return false;
        }
    }
    if (!pending.commit(replace, error)) return false;

    auto floppy = before.card ? std::make_unique<DiskImage>() : nullptr;
    if (floppy && !DiskIICard::prepareDisk(request.path, false, *floppy, error,
                                          request.forcedOrder ? &request.order : nullptr)) {
        error = "File imported on disk. Reinsert the image to see it in the drive. " + error;
        return true;
    }
    Block512Backing::PreparedImage blocks;
    auto bytes = before.card ? std::vector<uint8_t>{} : pending.image;
    if (before.blocks) {
        blocks.bytes = std::move(bytes);
        blocks.path = match->second;
        blocks.stamp = pom2::stampMediaFile(blocks.path, blocks.bytes.data(), blocks.bytes.size());
        blocks.valid = true;
    }
    auto state = controller.lockState();
    const auto drive = findDrive(state);
    bool reloaded = false;
    if (floppy && drive.card == before.card)
        reloaded = drive.card->finishReload(drive.drive, request, std::move(*floppy), error);
    if (drive.blocks && drive.blocks->mountId() == mountId)
        reloaded = drive.blocks->reloadCleanImage(std::move(blocks));
    if (drive.image35 && drive.image35->mountId() == mountId) {
        reloaded = drive.image35->reloadCleanImage(bytes);
        if (reloaded && drive.sony) drive.sony->notifyMediaChange();
    }
    if (reloaded) {
        controller.rewind().clear();
        controller.endInputJournalLocked("a file was imported into a mounted disk");
    } else {
        error = "File imported on disk. Reinsert the image to see it in the drive.";
    }
    return true;
}

} // namespace

void MainWindow::renderDiskContents()
{
    diskLibrary->renderCatalog([this] {
        std::vector<pom2::DiskLibrary_ImGui::MountedDisk> mounted;
        auto state = controller->lockState();
        for (const auto& disk : pom2::inspector::devices(state, *controller))
            if (disk.loaded()) mounted.push_back({disk.label, disk.path()});
        return mounted;
    }, [this](const auto& pending, bool replace, std::string& error) {
        return commitCatalogImport(*controller, pending, replace, error);
    }, [this](const std::vector<uint8_t>& tune, const std::string& name, std::string& error) {
        // Tools > AY Keyboard plays it: opened, loaded, started.
        show(pom2::PanelId::AyKeys) = true;
        if (ayKeysEditor_->loadBytes(tune, name)) return true;
        error = ayKeysEditor_->status();
        return false;
    });
}
