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

#include "StorageCoordinator_Internal.h"
#include "Disk35Image.h"
#include "EmulationController.h"
#include "MediaMount.h"
#include "ProDOSHardDiskCard.h"
#include "Settings.h"
#include "SlotBus.h"
#include "SmartPortCard.h"
#include "SmartPort35Unit.h"
#include "SmartPortHdvUnit.h"
#include "SmartPortUnit.h"
#include "Sony35Drive.h"
#include "Utf8Path.h"

#include <filesystem>
#include <memory>
#include <utility>

namespace pom2 {

using namespace storage_detail;

namespace {

/// `prepared` non-null = the caller already read the image with no lock held
/// (phase 1); the unit adopts those bytes instead of reading the file a second
/// time under `stateMutex`, and takes phase 1's claim on the file with them
/// (MediaFileLock.h). Both unit kinds adopt (the 3.5" one: loadPrepared).
bool mountSmartPortUnitAs(
    SmartPortCard& card, int bay, std::string_view kind,
    const std::string& path, std::vector<SettingUpdate>& updates,
    std::string& error, int autoSmartPortSlot,
    Block512Backing::PreparedImage* prepared = nullptr)
{
    if (bay < 0 || bay >= static_cast<int>(SmartPortCard::kMaxUnits)) {
        error = "invalid SmartPort unit " + std::to_string(bay + 1);
        return false;
    }
    const auto index = static_cast<std::size_t>(bay);
    SmartPortUnit* unit = card.unit(index);
    std::unique_ptr<SmartPortUnit> replacement;
    if (!unit || unit->kindKey() != kind) {
        // Replacing the type destroys the current unit. Flush explicitly so
        // a failed write-back leaves the only dirty copy mounted for retry.
        if (unit && !unit->saveDirty()) {
            error = "unsaved changes on SmartPort unit " +
                    std::to_string(bay + 1) +
                    " could not be written: " + unit->lastError();
            return false;
        }
        replacement = makeSmartPortUnit(kind);
        if (!replacement) {
            error = "unsupported SmartPort media type '" +
                    std::string(kind) + "'";
            return false;
        }
        // Decode before setUnit destroys the outgoing medium and resets the
        // transfer state. A SuperDrive needs its MFM capability during decode.
        if (auto* disk = dynamic_cast<SmartPort35Unit*>(replacement.get()))
            disk->setMfmCapable(card.isSuperDriveMode());
        unit = replacement.get();
    }
    // Phase 2 when the caller ran phase 1: adopting costs no file I/O, where
    // loadImage() would re-read the whole image — up to 32 MiB — with the lock
    // held. An empty error back from adoptImage is the "this unit kind has no
    // block backing" answer, not a failure, so fall back to the inline read
    // for those (same rule as pom2::mountSmartPortUnit).
    bool loaded = false;
    if (prepared) {
        loaded = unit->adoptImage(std::move(*prepared));
        if (!loaded && !unit->lastError().empty()) {
            error = unit->lastError();
            return false;
        }
    }
    if (!loaded && !unit->loadImage(path)) {
        error = unit->lastError();
        return false;
    }
    if (replacement) {
        // A boot goes through the first bay and gives it the disk's kind. The
        // empty drive that stood there takes the place of an empty one of the
        // new kind, when there is one: a machine with a 3.5" drive and a hard
        // disk keeps both (it ended with two of the same, 2026-12-24).
        auto outgoing = card.setUnit(index, std::move(replacement));
        for (int other = 0; outgoing && !outgoing->isLoaded() && other < card.unitCount(); ++other) {
            const auto* spare = card.unit(static_cast<std::size_t>(other));
            if (other == bay || !spare || spare->isLoaded() || spare->kindKey() != kind) continue;
            (void)card.setUnit(static_cast<std::size_t>(other), std::move(outgoing));
            (void)appendMediaBaySettingUpdates(
                updates, card, card.getSlot(), other, -1, autoSmartPortSlot);
        }
    }
    (void)appendMediaBaySettingUpdates(
        updates, card, card.getSlot(), bay, -1, autoSmartPortSlot);
    return true;
}

void copyDisk35ImageState(
    StorageCoordinator::Disk35DriveSnapshot& target,
    const Disk35Image& image)
{
    target.loaded = image.isLoaded();
    target.writeProtected = image.isWriteProtected();
    target.path = image.path();
    target.lastError = image.lastError();
    target.hasUnsavedChanges = image.hasUnsavedChanges();
    target.persistenceState = image.persistence().state;
    target.persistenceError = image.persistence().error;
    target.writeBackEnabled = image.isWriteBackEnabled();
    target.fileWriteProtected = image.isFileWriteProtected();
    target.isBitstream = image.isBitstream();
    target.integrityWarning = image.integrityWarning();
}

} // namespace

std::string StorageCoordinator::freePoNameFor(const std::string& wozPath)
{
    if (wozPath.empty()) return {};
    const std::filesystem::path source(pom2::fsPath(wozPath));
    const auto directory = source.parent_path();
    const std::string stem = pom2::utf8(source.stem());
    std::error_code error;
    for (int number = 1; number <= 99; ++number) {
        const std::string name = number == 1
            ? stem + ".po"
            : stem + " (" + std::to_string(number) + ").po";
        const auto candidate = directory / pom2::fsPath(name);
        if (std::filesystem::symlink_status(candidate, error).type() == std::filesystem::file_type::not_found)
            return pom2::utf8(candidate);
        if (error) return {};
    }
    return {};
}

StorageCoordinator::Disk35Snapshot StorageCoordinator::captureDisk35(
    EmulationController& controller, bool onboard) const
{
    Disk35Snapshot snapshot;
    {
        auto state = controller.lockState();
        const auto cards = topology(state.memory().slotBus());
        if (!onboard && cards.primarySmartPort) {
            snapshot.smartPortSlot = cards.primarySmartPort->getSlot();
            for (int drive = 0; drive < 2; ++drive) {
                const auto* unit = dynamic_cast<const SmartPort35Unit*>(
                    cards.primarySmartPort->unit(
                        static_cast<std::size_t>(drive)));
                if (!unit) continue;
                copyDisk35ImageState(snapshot.drives[drive], unit->image());
            }
        } else {
            const Sony35Drive* drives[3] = {
                &controller.sony35Internal(), &controller.sony35External(), &controller.sony35(2),
            };
            const Disk35Image* images[3] = {
                &controller.disk35Internal(), &controller.disk35External(), &controller.disk35(2),
            };
            for (int drive = 0; drive < EmulationController::kSony35Drives; ++drive) {
                auto& target = snapshot.drives[drive];
                target.connected = drive == 0 || controller.externalSony35Connected(drive);
                copyDisk35ImageState(target, *images[drive]);
                target.loaded = drives[drive]->isInserted();
                target.motorOn = drives[drive]->isMotorOn();
                target.track = drives[drive]->track();
                target.side1 = drives[drive]->side1();
                // No writeProtected line here: `copyDisk35ImageState` above
                // already took it from the medium, and re-reading it off the
                // drive used to overwrite that with a cache the drive only
                // refreshed on mount/reset (bug hunt 4 #17). The drive asks
                // the image now, so the two agree — and the image is the one
                // that answers first.
            }
        }
    }
    return snapshot;
}

StorageCoordinator::RoutedMediaCommandResult
StorageCoordinator::mountDisk35(
    EmulationController& controller, Settings& settings, int drive,
    const std::string& path, bool onboard) const
{
    RoutedMediaCommandResult result;
    int smartPortSlot = -1;
    MediaBayInfo original;
    if (drive < 0 || drive >= (onboard ? EmulationController::kSony35Drives : 2)) {
        result.error = "invalid 3.5-inch drive " +
                       std::to_string(drive + 1);
        return result;
    }

    if (!onboard)
        if (auto viaLiron = mountDisk35OnLiron(controller, settings, drive, path)) return *viaLiron;
    sweepMountDirDebris(path);
    // Capture the SmartPort target with its outgoing save, then verify both
    // the route and mount identity before replacing media under the lock.
    {
        {
            auto state = controller.lockState();
            const auto cards = topology(state.memory().slotBus());
            if (!onboard && cards.primarySmartPort)
                smartPortSlot = cards.primarySmartPort->getSlot();
        }
        // Target: the SmartPort unit, or else (slot -1) the on-board drive.
        if (pom2::imageMountedElsewhereAt(controller, smartPortSlot, drive, path, result.error)) {
            result.usesSmartPort = smartPortSlot >= 0;
            result.bootSlot = smartPortSlot;
            return result;
        }
        if (smartPortSlot >= 0) {
            if (std::string flushError;
                !flushOutgoingBay(controller, smartPortSlot, drive,
                                  flushError, nullptr, &original)) {
                result.usesSmartPort = true;
                result.bootSlot = smartPortSlot;
                result.error = std::move(flushError);
                return result;
            }
        }
    }
    Block512Backing::PreparedImage prepared;   // the unit's phase 1: read and claim, unlocked
    std::string readError;
    const bool preparedOk = smartPortSlot >= 0 && Block512Backing::readImageFile(path, prepared, readError);
    std::vector<SettingUpdate> updates;
    {
        auto state = controller.lockState();
        const auto cards = topology(state.memory().slotBus());
        if (!onboard && (cards.primarySmartPort ? cards.primarySmartPort->getSlot() : -1) != smartPortSlot) {
            result.error = "SmartPort target changed during mount; retry"; return result;
        }
        if (!onboard && cards.primarySmartPort) {
            const auto now = cards.primarySmartPort->bayInfo(drive);
            if (now.loaded != original.loaded || (original.mountId != 0
                    ? now.mountId != original.mountId : now.path != original.path)) {
                result.error = "medium changed during 3.5-inch mount; retry"; return result;
            }
            result.usesSmartPort = true;
            result.bootSlot = cards.primarySmartPort->getSlot();
            result.ok = mountSmartPortUnitAs(
                *cards.primarySmartPort, drive, SmartPort35Unit::kKindKey,
                path, updates, result.error, autoSmartPortSlot_, preparedOk ? &prepared : nullptr);
        }
    }
    if (result.usesSmartPort) {
        if (result.ok) {
            controller.noteFloppy35Latch(true);
            invalidateRewindForMediaChange(controller);
        }
        saveSettingUpdates(settings, updates);
        return result;
    }

    result.ok = controller.mount35(drive, path);
    {
        auto state = controller.lockState();
        const auto& image = controller.disk35(drive);
        if (!result.ok) {
            result.error = image.lastError();
            if (result.error.empty()) result.error = "3.5-inch mount failed";
        } else {
            appendOnboardDisk35SettingUpdates(updates, image, drive);
            if (drive > 0) appendBoolSetting(updates, "disk35_connected_2", true);
            if (drive == 2) appendBoolSetting(updates, "disk35_connected_3", true);
        }
    }
    if (result.ok) {
        invalidateRewindForMediaChange(controller);
        saveSettingUpdates(settings, updates);
    }
    return result;
}

StorageCoordinator::MediaCommandResult StorageCoordinator::ejectDisk35(
    EmulationController& controller, Settings& settings, int drive, bool onboard) const
{
    MediaCommandResult result;
    if (drive < 0 || drive >= (onboard ? EmulationController::kSony35Drives : 2))
        return commandError("invalid 3.5-inch drive " +
                            std::to_string(drive + 1));

    std::vector<SettingUpdate> updates;
    int smartPortSlot = -1;
    {
        auto state = controller.lockState();
        const auto cards = topology(state.memory().slotBus());
        if (!onboard && cards.primarySmartPort) {
            if (!dynamic_cast<SmartPort35Unit*>(cards.primarySmartPort->unit(
                    static_cast<std::size_t>(drive))))
                return commandError("SmartPort unit " +
                    std::to_string(drive + 1) +
                    " is not a 3.5-inch drive");
            smartPortSlot = cards.primarySmartPort->getSlot();
        }
    }
    // The bay command's three phases: unit->eject() saved 800 KB under the lock.
    if (smartPortSlot >= 0)
        return ejectMediaBay(controller, settings, smartPortSlot, drive);

    result.ok = controller.eject35(drive);
    {
        auto state = controller.lockState();
        const auto& image = controller.disk35(drive);
        if (!result.ok) {
            result.error = image.lastError();
            if (result.error.empty()) result.error = "3.5-inch eject failed";
        } else {
            appendOnboardDisk35SettingUpdates(updates, image, drive);
        }
    }
    if (result.ok) {
        invalidateRewindForMediaChange(controller);
        saveSettingUpdates(settings, updates);
    }
    return result;
}

StorageCoordinator::MediaCommandResult
StorageCoordinator::setDisk35WriteBack(
    EmulationController& controller, Settings& settings, int drive,
    bool enabled, bool onboard) const
{
    MediaCommandResult result;
    if (drive < 0 || drive >= (onboard ? EmulationController::kSony35Drives : 2))
        return commandError("invalid 3.5-inch drive " +
                            std::to_string(drive + 1));

    std::vector<SettingUpdate> updates;
    {
        auto state = controller.lockState();
        const auto cards = topology(state.memory().slotBus());
        if (!onboard && cards.primarySmartPort) {
            auto* unit = dynamic_cast<SmartPort35Unit*>(
                cards.primarySmartPort->unit(
                    static_cast<std::size_t>(drive)));
            if (!unit)
                return commandError("SmartPort unit " +
                    std::to_string(drive + 1) +
                    " is not a 3.5-inch drive");
            unit->setWriteBackEnabled(enabled);
            (void)appendMediaBaySettingUpdates(
                updates, *cards.primarySmartPort,
                cards.primarySmartPort->getSlot(), drive,
                autoHdvSlot_, autoSmartPortSlot_);
        } else {
            auto& image = controller.disk35(drive);
            image.setWriteBackEnabled(enabled);
            appendOnboardDisk35SettingUpdates(updates, image, drive);
        }
        result.ok = true;
    }
    saveSettingUpdates(settings, updates);
    return result;
}

StorageCoordinator::RoutedMediaCommandResult
StorageCoordinator::convertDisk35WozToPo(
    EmulationController& controller, Settings& settings, int drive, bool onboard) const
{
    RoutedMediaCommandResult result;
    if (drive < 0 || drive >= (onboard ? EmulationController::kSony35Drives : 2)) {
        result.error = "invalid 3.5-inch drive " +
                       std::to_string(drive + 1);
        return result;
    }

    Disk35Image imageSnapshot;
    {
        auto state = controller.lockState();
        const auto cards = topology(state.memory().slotBus());
        if (!onboard && cards.primarySmartPort) {
            const auto* unit = dynamic_cast<const SmartPort35Unit*>(
                cards.primarySmartPort->unit(
                    static_cast<std::size_t>(drive)));
            if (!unit) {
                result.error = "SmartPort unit " +
                    std::to_string(drive + 1) +
                    " is not a 3.5-inch drive";
                return result;
            }
            imageSnapshot = unit->image();
            result.usesSmartPort = true;
            result.bootSlot = cards.primarySmartPort->getSlot();
        } else {
            imageSnapshot = controller.disk35(drive);
        }
    }
    if (!imageSnapshot.isBitstream()) {
        result.error = "that drive does not hold a 3.5-inch WOZ/MOOF";
        return result;
    }
    result.outputPath = freePoNameFor(imageSnapshot.path());
    if (result.outputPath.empty()) {
        result.error = "no free .po filename beside the WOZ/MOOF";
        return result;
    }
    if (!imageSnapshot.exportRawTo(result.outputPath, result.error))
        return result;

    const auto mounted = mountDisk35(
        controller, settings, drive, result.outputPath, onboard);
    if (!mounted.ok) {
        result.error = "converted, but mounting failed: " + mounted.error;
        return result;
    }
    const auto writeBack = setDisk35WriteBack(
        controller, settings, drive, true, onboard);
    if (!writeBack.ok) {
        result.error = "converted and mounted, but write-back failed: " +
                       writeBack.error;
        return result;
    }
    result.ok = true;
    result.bootSlot = mounted.bootSlot;
    result.usesSmartPort = mounted.usesSmartPort;
    return result;
}

StorageCoordinator::RoutedMediaCommandResult StorageCoordinator::mountHdv(
    EmulationController& controller, Settings& settings,
    const std::string& path, bool smartPortOnly) const
{
    if (auto viaLiron = mountHdvOnLiron(controller, settings, path, smartPortOnly)) return *viaLiron;
    RoutedMediaCommandResult result;
    std::vector<SettingUpdate> updates;
    int targetSlot = -1;
    MediaBayInfo original;

    // Save the chosen outgoing medium unlocked; retain its route and identity.
    {
        {
            auto state = controller.lockState();
            const auto cards = topology(state.memory().slotBus());
            if (!smartPortOnly && cards.preferredBlock())
                targetSlot = cards.preferredBlock()->getSlot();
            else if (cards.primarySmartPort)
                targetSlot = cards.primarySmartPort->getSlot();
        }
        if (targetSlot >= 0 &&
            pom2::imageMountedElsewhereAt(controller, targetSlot, 0, path, result.error)) {
            result.bootSlot = targetSlot;
            return result;
        }
        if (targetSlot >= 0) {
            if (std::string flushError;
                !flushOutgoingBay(controller, targetSlot, 0,
                                  flushError, nullptr, &original)) {
                result.bootSlot = targetSlot;
                result.error = std::move(flushError);
                return result;
            }
        }
    }
    Block512Backing::PreparedImage prepared;
    std::string prepareError;
    const bool preparedOk =
        Block512Backing::readImageFile(path, prepared, prepareError);

    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        const auto cards = topology(bus);
        const int selectedSlot = !smartPortOnly && cards.preferredBlock()
            ? cards.preferredBlock()->getSlot() : cards.primarySmartPort ? cards.primarySmartPort->getSlot() : -1;
        if (selectedSlot != targetSlot) {
            result.error = "HDV target changed during mount; retry"; return result;
        }
        if (selectedSlot >= 0) {
            auto* media = dynamic_cast<MountableMediaCard*>(bus.peripheral(selectedSlot));
            const auto now = media->bayInfo(0);
            if (now.loaded != original.loaded || (original.mountId != 0
                    ? now.mountId != original.mountId : now.path != original.path)) {
                result.error = "medium changed during HDV mount; retry"; return result;
            }
        }
        if (!smartPortOnly) {
            if (auto* card = cards.preferredBlock()) {
                auto* peripheral = bus.peripheral(card->getSlot());
                bool mounted = false;
                if (preparedOk) {
                    std::string adoptError;
                    if (card->adoptBay(0, std::move(prepared), adoptError))
                        mounted = true;   // else fall through, see mountMediaBay
                }
                if (!mounted && !card->mountBay(0, path, result.error)) {
                    if (result.error.empty()) result.error = prepareError;
                    return result;
                }
                if (peripheral) {
                    (void)appendMediaBaySettingUpdates(
                        updates, *peripheral, card->getSlot(), 0,
                        autoHdvSlot_, autoSmartPortSlot_);
                }
                result.bootSlot = card->getSlot();
                result.ok = true;
            }
        }
        if (!result.ok && cards.primarySmartPort) {
            result.usesSmartPort = true;
            result.bootSlot = cards.primarySmartPort->getSlot();
            // The block-card branch either consumed prepared and returned,
            // or never ran. Reuse its unlocked read for the SmartPort route.
            result.ok = mountSmartPortUnitAs(
                *cards.primarySmartPort, 0, SmartPortHdvUnit::kKindKey,
                path, updates, result.error, autoSmartPortSlot_,
                preparedOk ? &prepared : nullptr);
        }
        if (!result.ok && result.error.empty())
            result.error = "no HDV or SmartPort card plugged";
    }
    if (result.ok) invalidateRewindForMediaChange(controller);
    saveSettingUpdates(settings, updates);
    return result;
}

} // namespace pom2
