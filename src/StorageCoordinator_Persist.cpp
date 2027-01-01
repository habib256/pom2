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

// The PURE half of the storage coordinator (TODO G5-4): which media the slot
// bus holds, captured as a snapshot, and the settings keys that snapshot is
// written to. Nothing here may reach EmulationController:
// `storage_rebuild_persist` links this file and the cards it inspects instead
// of the whole emulator. Callers hold the state lock (or own a bus nobody else
// reaches); the commands that take the lock stay in StorageCoordinator.cpp.

#include "MediaWritePolicy.h"
#include "StorageCoordinator.h"

#include <filesystem>

#include "CffaCard.h"
#include "DiskIICard.h"
#include "ProDOSBlockCard.h"
#include "ProDOSHardDiskCard.h"
#include "Settings.h"
#include "SlotBus.h"
#include "SlotPeripheral.h"
#include "SmartPortCard.h"
#include "Utf8Path.h"

#include <cstddef>
#include <string>
#include <utility>

namespace pom2 {

// See StorageCoordinator.h (diskIIPathSettingKey): the ONE definition of the key.
std::string diskIIPathSettingKey(int slot, std::size_t drive)
{
    std::string key = "disk_path_slot" + std::to_string(slot);
    if (drive > 0) key += "_drive" + std::to_string(drive + 1);
    return key;
}

DiskIICard* StorageCoordinator::Topology::diskIIAt(int slot) const noexcept
{
    for (auto* card : diskIICards) {
        if (card && card->getSlot() == slot) return card;
    }
    return nullptr;
}

ProDOSBlockCard*
StorageCoordinator::Topology::preferredBlock() const noexcept
{
    if (primaryCffa) return static_cast<ProDOSBlockCard*>(primaryCffa);
    return static_cast<ProDOSBlockCard*>(primaryHdv);
}

StorageCoordinator::Topology
StorageCoordinator::topology(const SlotBus& bus) const
{
    Topology result;
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        auto* peripheral = bus.peripheral(slot);
        if (auto* card = dynamic_cast<DiskIICard*>(peripheral)) {
            result.diskIICards.push_back(card);
            if (!result.primaryDiskII) result.primaryDiskII = card;
        }
        if (auto* card = dynamic_cast<ProDOSBlockCard*>(peripheral))
            result.blockCards.push_back(card);
        if (auto* card = dynamic_cast<ProDOSHardDiskCard*>(peripheral)) {
            if (!result.primaryHdv) result.primaryHdv = card;
        }
        if (auto* card = dynamic_cast<CffaCard*>(peripheral)) {
            if (!result.primaryCffa) result.primaryCffa = card;
        }
        if (auto* card = dynamic_cast<SmartPortCard*>(peripheral)) {
            result.smartPortCards.push_back(card);
            if (!result.primarySmartPort) result.primarySmartPort = card;
        }
    }
    return result;
}

StorageCoordinator::RebuildSnapshot
StorageCoordinator::captureRebuildSnapshot(const SlotBus& bus) const
{
    static_assert(DiskIICard::kDriveCount ==
                  static_cast<int>(kDiskIIDriveCount));
    RebuildSnapshot snapshot;
    const auto cards = topology(bus);

    snapshot.diskII.reserve(cards.diskIICards.size());
    for (const auto* card : cards.diskIICards) {
        if (!card) continue;
        DiskIISnapshot disk;
        disk.slot = card->getSlot();
        disk.writeBackEnabled = card->isWriteBackEnabled();
        for (std::size_t drive = 0; drive < disk.drives.size(); ++drive) {
            auto& medium = disk.drives[drive];
            medium.loaded = card->isDiskLoaded(static_cast<int>(drive));
            // The guest's disk: a diverted mount's sibling, not the image
            // another program rewrote (DiskImage::persistedPath).
            if (medium.loaded)
                medium.path = card->driveImage(static_cast<int>(drive)).persistedPath();
        }
        snapshot.diskII.push_back(std::move(disk));
    }

    if (cards.primaryHdv) {
        SlotMediumSnapshot medium;
        medium.slot = cards.primaryHdv->getSlot();
        medium.loaded = cards.primaryHdv->isImageLoaded();
        if (medium.loaded) medium.path = cards.primaryHdv->getImagePath();
        medium.writeBackEnabled = cards.primaryHdv->isWriteBackEnabled();
        snapshot.primaryHdv = std::move(medium);
        captureHdvDrive2(*cards.primaryHdv, snapshot);
    }

    snapshot.cffa.reserve(cards.blockCards.size());
    for (const auto* block : cards.blockCards) {
        const auto* card = dynamic_cast<const CffaCard*>(block);
        if (!card) continue;
        CffaSnapshot medium;
        medium.slot = card->getSlot();
        medium.configKey  = card->configAreaKey();
        medium.configArea = card->configArea();
        medium.loaded = card->isImageLoaded();
        if (medium.loaded) medium.path = card->getImagePath();
        medium.writeBackEnabled = card->isWriteBackEnabled();
        snapshot.cffa.push_back(std::move(medium));
    }

    // A SmartPort or Liron unit diverted since its keys were written: they
    // still name the image another program rewrote, and the rebuild mounts
    // from them. A host folder or a session's own copy has no file to name.
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        SlotPeripheral* peripheral = bus.peripheral(slot);
        auto* smartPort = dynamic_cast<SmartPortCard*>(peripheral);
        MountableMediaCard* media = smartPort
            ? static_cast<MountableMediaCard*>(smartPort) : genericMediaCard(peripheral);
        if (!media) continue;
        // bayLimit(): the restore mounts the units past the count too.
        for (int bay = 0; bay < media->bayLimit(); ++bay) {
            const MediaBayInfo info = media->bayInfo(bay);
            if (!info.loaded || info.divertedTo.empty() || !info.hostFolder.empty() ||
                info.persistenceState == "session")
                continue;
            snapshot.divertedBays.push_back({slot, bay, smartPort != nullptr, info.divertedTo});
        }
    }

    return snapshot;
}

MountableMediaCard* StorageCoordinator::genericMediaCard(SlotPeripheral* peripheral)
{
    // The SmartPort, CFFA and HDV cards keep their own keys — those are on
    // disk in every user's settings — and the generic keyspace only covers
    // what they do not, so a card never answers under two names.
    if (!peripheral) return nullptr;
    if (dynamic_cast<SmartPortCard*>(peripheral) ||
        dynamic_cast<CffaCard*>(peripheral) ||
        dynamic_cast<ProDOSHardDiskCard*>(peripheral))
        return nullptr;
    return dynamic_cast<MountableMediaCard*>(peripheral);
}

std::string StorageCoordinator::genericBayKey(int slot, int bay)
{
    return "media_slot" + std::to_string(slot) + "_bay" + std::to_string(bay);
}

void StorageCoordinator::persistDivertedBayPaths(
    Settings& settings, const RebuildSnapshot& snapshot) const
{
    for (const auto& bay : snapshot.divertedBays) {
        // The auto-plugged SmartPort card is session-only and writes no keys
        // (appendMediaBaySettingUpdates); a diversion does not change that.
        if (bay.smartPort && bay.slot == autoSmartPortSlot_) continue;
        const std::string key = bay.smartPort
            ? "smartport_slot" + std::to_string(bay.slot) + "_unit" + std::to_string(bay.bay)
            : genericBayKey(bay.slot, bay.bay);
        settings.setString(key + "_path", bay.path);
    }
}

void StorageCoordinator::persistRebuildSettings(
    Settings& settings, const RebuildSnapshot& snapshot) const
{
    for (const auto& disk : snapshot.diskII) {
        for (std::size_t drive = 0; drive < disk.drives.size(); ++drive) {
            const auto& medium = disk.drives[drive];
            settings.setString(diskIIPathSettingKey(disk.slot, drive),
                               medium.loaded ? medium.path : std::string());
        }
        settings.setBool("disk_writeback_slot" + std::to_string(disk.slot),
                         pom2::persistedWriteBack(disk.writeBackEnabled));
    }

    // This function RESYNCS the live state into the keys before a rebuild
    // reads them back: write what the card ACTUALLY holds, including
    // "nothing" and the write-back flag.
    //
    // Excluded: the session-local auto-provisioned slot and a synthesised
    // "[host folder] " volume, which would return as a real mount. Both, and
    // a machine with no HDV card, leave the key ALONE: writing "" would wipe
    // the configured image (after `--prodos-folder` borrowed the drive, or
    // when a rebuild has no card yet).
    if (snapshot.primaryHdv && snapshot.primaryHdv->slot != autoHdvSlot_ &&
        snapshot.primaryHdv->path.rfind("[host folder] ", 0) != 0) {
        settings.setString("hdv_path",
                           snapshot.primaryHdv->loaded ? snapshot.primaryHdv->path
                                                       : std::string());
        settings.setBool("hdv_writeback",
                         pom2::persistedWriteBack(snapshot.primaryHdv->writeBackEnabled));
    }
    persistHdvDrive2(settings, snapshot);

    for (const auto& medium : snapshot.cffa) {
        const std::string key =
            "cffa_slot" + std::to_string(medium.slot);
        settings.setString(key + "_path",
                           medium.loaded ? medium.path : std::string());
        settings.setBool(key + "_writeback", pom2::persistedWriteBack(medium.writeBackEnabled));
        if (medium.configKey.empty()) continue;
        if (medium.configArea.empty()) settings.erase(medium.configKey);
        else settings.setString(medium.configKey, medium.configArea);
    }

    persistDivertedBayPaths(settings, snapshot);
    // "Migrated once": the flag of a key whose disk took the notch reverts in
    // the store too, whichever family of bays it belongs to.
    for (const std::string& migratedKey : migratedLegacyWriteBackKeys())
        if (settings.has(migratedKey) && !settings.getBool(migratedKey, true))
            settings.setBool(migratedKey, true);
}

void StorageCoordinator::persistSessionSettings(
    Settings& settings, const RebuildSnapshot& snapshot) const
{
    persistRebuildSettings(settings, snapshot);

    // The lowest-slot Disk II is the legacy primary. Keep the unsuffixed
    // aliases for older settings consumers; drive 2 never had such an alias.
    const DiskIISnapshot* primaryDisk = nullptr;
    for (const auto& disk : snapshot.diskII) {
        if (!primaryDisk || disk.slot < primaryDisk->slot)
            primaryDisk = &disk;
    }
    if (primaryDisk) {
        const auto& drive1 = primaryDisk->drives[0];
        settings.setString("disk_path",
                           drive1.loaded ? drive1.path : std::string());
        settings.setBool("disk_writeback", pom2::persistedWriteBack(primaryDisk->writeBackEnabled));
    }

    // The HDV keys were written by persistRebuildSettings above, under the
    // one contract every writer shares (TODO G5-8): an auto-provisioned card
    // or NO card is SKIPPED, never cleared. The shipped default map and both
    // //c profiles carry no HDV card: clearing would wipe the configured path
    // at every quit. A one-shot `POM2 image.hdv` still does not survive a
    // quit: no writer ever records the auto-provisioned slot.
}

bool StorageCoordinator::persistDiskIIDrive(
    Settings& settings, const SlotBus& bus, int slot, int drive) const
{
    if (slot < 1 || slot >= SlotBus::kSlotCount || drive < 0 ||
        drive >= DiskIICard::kDriveCount) {
        return false;
    }
    auto* card = dynamic_cast<DiskIICard*>(bus.peripheral(slot));
    if (!card) return false;

    const std::string path = card->isDiskLoaded(drive)
        ? std::string(card->driveImage(drive).persistedPath()) : std::string();
    settings.setString(
        diskIIPathSettingKey(slot, static_cast<std::size_t>(drive)), path);
    settings.setBool("disk_writeback_slot" + std::to_string(slot),
                     pom2::persistedWriteBack(card->isWriteBackEnabled()));

    if (drive == 0 && topology(bus).primaryDiskII == card) {
        settings.setString("disk_path", path);
        settings.setBool("disk_writeback", pom2::persistedWriteBack(card->isWriteBackEnabled()));
    }
    return true;
}

std::string StorageCoordinator::hdvDriveKey(const char* base, int drive)
{
    // `hdv_path` / `hdv_writeback` for drive 1, as they always were; the
    // Disk II's `_drive2` suffix (`diskIIPathSettingKey`) for drive 2.
    return drive == 1 ? std::string(base) + "_drive2" : std::string(base);
}

void StorageCoordinator::captureHdvDrive2(const ProDOSHardDiskCard& hdv,
                                          RebuildSnapshot& snapshot)
{
    const auto& drive2 = hdv.backing(1);
    SlotMediumSnapshot medium;
    medium.slot = hdv.getSlot();
    medium.loaded = drive2.isLoaded();
    if (medium.loaded) medium.path = drive2.path();
    medium.writeBackEnabled = drive2.isWriteBackEnabled();
    snapshot.primaryHdvDrive2 = std::move(medium);
}

void StorageCoordinator::persistHdvDrive2(Settings& settings,
                                          const RebuildSnapshot& snapshot) const
{
    // Same exclusions as drive 1: the session-only auto-provisioned slot,
    // and a synthesised "[host folder] " volume.
    if (!snapshot.primaryHdvDrive2 ||
        snapshot.primaryHdvDrive2->slot == autoHdvSlot_ ||
        snapshot.primaryHdvDrive2->path.rfind("[host folder] ", 0) == 0)
        return;
    const auto& medium = *snapshot.primaryHdvDrive2;
    settings.setString(hdvDriveKey("hdv_path", 1),
                       medium.loaded ? medium.path : std::string());
    settings.setBool(hdvDriveKey("hdv_writeback", 1), pom2::persistedWriteBack(medium.writeBackEnabled));
}

std::string StorageCoordinator::resolvePersistedMediaPath(const std::string& path)
{
    if (path.empty()) return {};
    std::error_code ec;
    if (std::filesystem::is_regular_file(pom2::fsPath(path), ec)) return path;
    if (pom2::fsPath(path).is_absolute()) return {};
    for (const std::string& candidate : { "../" + path, "../../" + path }) {
        ec.clear();
        if (std::filesystem::is_regular_file(pom2::fsPath(candidate), ec)) return candidate;
    }
    return {};
}

} // namespace pom2
