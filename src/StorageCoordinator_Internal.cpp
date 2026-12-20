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
#include "AtomicFileReplace.h"
#include "CffaCard.h"
#include "Disk35Image.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "Logger.h"
#include "MediaWritePolicy.h"
#include "ProDOSHardDiskCard.h"
#include "Settings.h"
#include "SlotBus.h"
#include "SmartPortCard.h"
#include "SmartPort35Unit.h"
#include "SmartPortUnit.h"
#include "Utf8Path.h"

#include <filesystem>
#include <utility>

namespace pom2::storage_detail {

void appendStringSetting(std::vector<SettingUpdate>& updates,
                         std::string key, std::string value)
{
    updates.push_back({std::move(key), std::move(value), false, false});
}

void appendBoolSetting(std::vector<SettingUpdate>& updates,
                       std::string key, bool value)
{
    updates.push_back({std::move(key), {}, value, true});
}

void saveSettingUpdates(Settings& settings,
                         const std::vector<SettingUpdate>& updates)
{
    for (const auto& update : updates) {
        if (update.isBool)
            settings.setBool(update.key, update.boolValue);
        else
            settings.setString(update.key, update.stringValue);
    }
    if (!updates.empty()) (void)settings.save();
}

void appendDiskIIDriveSettingUpdates(
    std::vector<SettingUpdate>& updates, const SlotBus& bus,
    const DiskIICard& card, int drive)
{
    const std::string path = card.isDiskLoaded(drive)
        ? std::string(card.getDiskPath(drive)) : std::string();
    appendStringSetting(
        updates, diskIIPathSettingKey(card.getSlot(), drive), path);
    appendBoolSetting(
        updates, "disk_writeback_slot" + std::to_string(card.getSlot()),
        pom2::persistedWriteBack(card.isWriteBackEnabled()));

    const auto cards = StorageCoordinator{}.topology(bus);
    if (drive == 0 && cards.primaryDiskII == &card) {
        appendStringSetting(updates, "disk_path", path);
        appendBoolSetting(updates, "disk_writeback",
                          pom2::persistedWriteBack(card.isWriteBackEnabled()));
    }
}

bool appendMediaBaySettingUpdates(
    std::vector<SettingUpdate>& updates, SlotPeripheral& peripheral,
    int slot, int bay, int autoHdvSlot, int autoSmartPortSlot)
{
    if (auto* card = dynamic_cast<SmartPortCard*>(&peripheral)) {
        if (slot == autoSmartPortSlot) return false;
        if (bay < 0 || bay >= static_cast<int>(SmartPortCard::kMaxUnits))
            return false;
        const std::string base = "smartport_slot" + std::to_string(slot) +
                                 "_unit" + std::to_string(bay);
        const SmartPortUnit* unit = card->unit(static_cast<std::size_t>(bay));
        if (unit && unit->path().rfind("[host folder] ", 0) == 0) return false;   // no file
        // A diverted 3.5" image is saved to its sibling: that is the disk the
        // next mount must open (MediaBayInfo::remountPath). A block unit's
        // path() already names its copy.
        std::string path = unit ? unit->path() : std::string();
        if (const auto* u35 = dynamic_cast<const SmartPort35Unit*>(unit))
            path = u35->image().persistedPath();
        appendStringSetting(
            updates, base + "_type", card->persistedBayKind(bay));
        appendStringSetting(updates, base + "_path", path);
        appendBoolSetting(
            updates, base + "_writeback",
            pom2::persistedWriteBack(unit ? unit->isWriteBackEnabled() : false));
        return true;
    }
    if (auto* card = dynamic_cast<CffaCard*>(&peripheral)) {
        const std::string base = "cffa_slot" + std::to_string(slot);
        appendStringSetting(updates, base + "_path", card->getImagePath());
        appendBoolSetting(
            updates, base + "_writeback", pom2::persistedWriteBack(card->isWriteBackEnabled()));
        return true;
    }
    if (auto* card = dynamic_cast<ProDOSHardDiskCard*>(&peripheral)) {
        // Session-only auto-provisioned cards and synthetic host-folder
        // volumes must not overwrite the user's configured HDV.
        if (bay < 0 || bay >= ProDOSHardDiskCard::kDrives) return false;
        const auto& backing = card->backing(bay);
        if (slot == autoHdvSlot || backing.path().rfind("[host folder] ", 0) == 0)
            return false;
        appendStringSetting(updates, StorageCoordinator::hdvDriveKey("hdv_path", bay),
                            backing.isLoaded() ? backing.path() : std::string());
        appendBoolSetting(
            updates, StorageCoordinator::hdvDriveKey("hdv_writeback", bay),
            pom2::persistedWriteBack(backing.isWriteBackEnabled()));
        return true;
    }
    if (auto* media = StorageCoordinator::genericMediaCard(&peripheral)) {
        if (bay < 0 || bay >= media->bayCount()) return false;
        const MediaBayInfo info = media->bayInfo(bay);
        const std::string base = StorageCoordinator::genericBayKey(slot, bay);
        appendStringSetting(updates, base + "_path",
                            info.loaded ? info.remountPath() : std::string());
        appendBoolSetting(updates, base + "_writeback", pom2::persistedWriteBack(info.writeBackEnabled));
        return true;
    }
    return false;
}

namespace {

/// The ONE definition of the on-board 3.5" keys (drive 0 = internal bay,
/// drives 1 and 2 = external Sony drives). Written on every mount / eject / write-back
/// toggle, not only at shutdown: a mid-session mount that was never persisted
/// came back only if the user quit cleanly, and `disk35_writeback_N` did not
/// exist at all — the drive returned write-protected after every restart.
std::string disk35PathSettingKey(int drive)
{
    return "disk35_path_" + std::to_string(drive + 1);
}

std::string disk35WriteBackSettingKey(int drive)
{
    return "disk35_writeback_" + std::to_string(drive + 1);
}

} // namespace

void appendOnboardDisk35SettingUpdates(std::vector<SettingUpdate>& updates,
                                       const Disk35Image& image, int drive)
{
    appendStringSetting(updates, disk35PathSettingKey(drive),   // a diverted drive: its copy
                        image.isLoaded() ? image.persistedPath() : std::string());
    // persistedWriteBack: a process protected by default records the
    // default, never an opt-out the next launch would notch the image for.
    appendBoolSetting(updates, disk35WriteBackSettingKey(drive),
                      pom2::persistedWriteBack(image.isWriteBackEnabled()));
}

/// A mount or an eject makes every frame already in the rewind ring describe
/// a machine with DIFFERENT media in it. Restoring one then puts the old
/// disk's in-flight controller state — a SmartPort card's primed 512-byte
/// write block, a Disk II write burst — back on top of whatever is in the bay
/// NOW, and the next commit writes it into the new image. Only `DiskIICard`
/// checks a media identity hash on restore; nothing else does.
///
/// The guest's own writes to media that cannot be captured already restart
/// the history through `pom2::mediaWriteEpoch()`; a HOST-side swap is the
/// other half of the same rule, and it is cleared immediately rather than at
/// the next capture point because a mount can happen with the machine
/// stopped, where no capture point runs and a scrub would still find frames
/// from the previous disk.
///
/// A recording of host input ends here too, as `noteHostMediaSwap`
/// (MediaMount.cpp) ends it for the raw helpers: its session holds the disks
/// it started with, so a playback cannot replay the change. Only the ring
/// was cleared here, and a disk dropped on a drive mid-recording left it
/// running — its playback then stopped at the next checkpoint, "the machine
/// left the recording", instead of the recording ending at the swap (bug
/// hunt 2026-12-17).
void invalidateRewindForMediaChange(EmulationController& controller)
{
    // Under the lock, like `MainWindow::applyProfile`'s clear: the worker
    // captures frames with `stateMutex` held, so this cannot land mid-frame.
    // Never called from inside another locked scope — every command clears
    // AFTER its critical section (the handle is non-recursive).
    auto state = controller.lockState();
    controller.rewind().clear();
    controller.endInputJournalLocked("a disk was changed");
}

/// Clear crash debris out of the directory an image is being mounted from.
///
/// Every write-back in POM2 commits through a sibling `*.pom2tmp` and renames
/// it over the target. A process killed between the two leaves the temp file
/// behind FOREVER: its name carries the dead pid, so no later run reuses it
/// and nothing collects it. It accumulates exactly where the user keeps their
/// disk images, and in a folder served as a ProDOS volume it is not even
/// inert — `buildVolumeFromFolder` scans the directory, so yesterday's failed
/// save becomes a file on the guest's volume today.
///
/// A mount is the natural moment: it is the one point where POM2 knows the
/// directory matters to the user, and the sweep is a single directory listing
/// off the state lock (this runs in the unlocked phase of every mount). Only
/// files older than a day go, so a second POM2 mid-write in the same folder
/// is never the one deleted.
void sweepMountDirDebris(const std::string& imagePath)
{
    if (imagePath.empty()) return;
    const std::filesystem::path p(pom2::fsPath(imagePath));
    const std::filesystem::path dir =
        p.has_parent_path() ? p.parent_path() : std::filesystem::path(".");
    if (const std::size_t swept = pom2::sweepStaleTempSiblings(dir))
        pom2::log().info("Storage", "swept " + std::to_string(swept) +
                         " stale temp file(s) from " + pom2::utf8(dir));
}

StorageCoordinator::MediaCommandResult commandError(std::string error)
{
    StorageCoordinator::MediaCommandResult result;
    result.error = std::move(error);
    return result;
}

} // namespace pom2::storage_detail
