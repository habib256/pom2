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

#include "StorageCoordinator.h"
#include "CffaCard.h"
#include "DiskIICard.h"
#include "MediaWritePolicy.h"
#include "MediaNotch.h"
#include "MediaMount.h"
#include "ProDOSHardDiskCard.h"
#include "Settings.h"
#include "SlotBus.h"
#include "SmartPortCard.h"
#include "SmartPortUnit.h"
#include "Utf8Path.h"

#include <filesystem>
#include <utility>

namespace pom2 {

StorageCoordinator::RestoreSettingsResult
StorageCoordinator::restoreMediaFromSettings(
    SlotBus& bus, const Settings& settings) const
{
    RestoreSettingsResult result;
    const auto cards = topology(bus);
    for (auto* card : cards.diskIICards) {
        if (!card) continue;
        const bool isPrimary = card == cards.primaryDiskII;
        const std::string legacyKey =
            "disk_writeback_slot" + std::to_string(card->getSlot());
        const bool legacyWriteBack = settings.getBool(   // absent key = writable
            legacyKey,
            isPrimary ? settings.getBool("disk_writeback", pom2::mediaWritableByDefault())
                      : pom2::mediaWritableByDefault());
        card->setWriteBackEnabled(legacyWriteBack);
        for (std::size_t drive = 0; drive < kDiskIIDriveCount; ++drive) {
            const std::string saved = settings.getString(
                diskIIPathSettingKey(card->getSlot(), drive),
                drive == 0 && isPrimary
                    ? settings.getString("disk_path", "") : std::string());
            const std::string found = resolvePersistedMediaPath(saved);
            // A persisted path that no longer names a file is NOT a silent
            // non-event: the mount vanishes here. The key is reported in
            // unresolvedPathKeys so the caller holds it (an unplugged drive
            // must not have its configured disk written over with "" at
            // quit), and the warning says why the drive is empty — the
            // commonest cause is a RELATIVE path saved from one
            // working directory and reloaded from another (`POM2
            // disks_5.4/x.dsk` launched from the repo, relaunched from the
            // desktop). The SmartPort and generic-bay loops below have always
            // said so; these three did not, which is the difference between a
            // user who moves the file back and a user who reports nothing.
            if (!saved.empty() && found.empty()) {
                result.unresolvedPathKeys.push_back(
                    diskIIPathSettingKey(card->getSlot(), drive));
                if (drive == 0 && isPrimary)
                    result.unresolvedPathKeys.push_back("disk_path");
                result.warnings.push_back(
                    "Disk II slot " + std::to_string(card->getSlot()) +
                    " drive " + std::to_string(drive + 1) +
                    ": persisted path not found: " + saved);
            } else if (!found.empty() &&
                       !card->insertDisk(static_cast<int>(drive), found)) {
                result.warnings.push_back(
                    "Disk II slot " + std::to_string(card->getSlot()) +
                    " drive " + std::to_string(drive + 1) + ": " +
                    card->getLastError(static_cast<int>(drive)));
            }
        }
        {
            std::vector<std::string> paths;
            for (int d = 0; d < DiskIICard::kDriveCount; ++d)
                if (card->isDiskLoaded(d)) paths.push_back(card->getDiskPath(d));
            const bool wb = migrateLegacyWriteBack(legacyWriteBack, paths, result.warnings,
                                                   legacyKey);
            card->setWriteBackEnabled(wb);
            for (int d = 0; d < DiskIICard::kDriveCount; ++d)
                if (card->isDiskLoaded(d))
                    card->setDriveHostWriteProtected(
                        d, pom2::mediaFileIsReadOnly(card->getDiskPath(d)));
        }
    }

    if (cards.primaryHdv) {
        const std::string saved = settings.getString("hdv_path", "");
        const std::string path = resolvePersistedMediaPath(saved);
        if (!saved.empty() && path.empty()) {
            result.unresolvedPathKeys.push_back("hdv_path");
            result.warnings.push_back(
                "HDV slot " + std::to_string(cards.primaryHdv->getSlot()) +
                ": persisted path not found: " + saved);
        } else if (!path.empty() && !cards.primaryHdv->loadImage(path)) {
            result.warnings.push_back(
                "HDV slot " + std::to_string(cards.primaryHdv->getSlot()) +
                ": " + cards.primaryHdv->getLastError());
        }
        const bool legacy = settings.getBool("hdv_writeback", pom2::mediaWritableByDefault());
        cards.primaryHdv->setWriteBackEnabled(migrateLegacyWriteBack(
            legacy, { cards.primaryHdv->getImagePath() }, result.warnings,
            "hdv_writeback"));
        if (cards.primaryHdv->isImageLoaded())
            cards.primaryHdv->setHostWriteProtected(
                pom2::mediaFileIsReadOnly(cards.primaryHdv->getImagePath()));
        restoreHdvDrive2(*cards.primaryHdv, settings, result);
    }

    for (auto* block : cards.blockCards) {
        auto* card = dynamic_cast<CffaCard*>(block);
        if (!card) continue;
        const std::string key =
            "cffa_slot" + std::to_string(card->getSlot());
        const std::string saved = settings.getString(key + "_path", "");
        const std::string path = resolvePersistedMediaPath(saved);
        if (!saved.empty() && path.empty()) {
            result.unresolvedPathKeys.push_back(key + "_path");
            result.warnings.push_back(
                "CFFA slot " + std::to_string(card->getSlot()) +
                ": persisted path not found: " + saved);
        } else if (!path.empty() && !card->loadImage(path)) {
            result.warnings.push_back(
                "CFFA slot " + std::to_string(card->getSlot()) + ": " +
                card->getLastError());
        }
        const bool legacy = settings.getBool(key + "_writeback", pom2::mediaWritableByDefault());
        card->setWriteBackEnabled(migrateLegacyWriteBack(
            legacy, { card->getImagePath() }, result.warnings,
            key + "_writeback"));
        if (card->isImageLoaded())
            card->setHostWriteProtected(pom2::mediaFileIsReadOnly(card->getImagePath()));
        // What its S)AVE menu wrote: on the card it is non-volatile ([B] CFFA
        // Manual 2.11 p. 14), and a rebuilt card reads the dump again.
        const std::string area = settings.getString(card->configAreaKey(), "");
        if (!area.empty() && !card->setConfigArea(area))
            result.warnings.push_back("CFFA slot " + std::to_string(card->getSlot()) +
                                      ": saved menu settings refused, the ROM's own are used");
    }

    for (auto* card : cards.smartPortCards) {
        if (!card) continue;
        const std::string slotKey =
            "smartport_slot" + std::to_string(card->getSlot());
        card->setUnitCount(settings.getInt(slotKey + "_units",
                                           SmartPortCard::kDefaultUnits));
        for (std::size_t bay = 0; bay < SmartPortCard::kMaxUnits; ++bay) {
            const std::string base =
                slotKey + "_unit" + std::to_string(bay);
            const std::string kind =
                settings.getString(base + "_type", "");
            if (kind.empty()) continue;
            auto unit = makeSmartPortUnit(kind);
            if (!unit) {
                result.warnings.push_back(
                    "SmartPort slot " + std::to_string(card->getSlot()) +
                    " bay " + std::to_string(bay + 1) +
                    ": unknown media type '" + kind + "'");
                continue;
            }
            const bool legacyWriteBack =
                settings.getBool(base + "_writeback", pom2::mediaWritableByDefault());
            unit->setWriteBackEnabled(legacyWriteBack);

            const std::string path =
                settings.getString(base + "_path", "");
            const std::string resolved = resolvePersistedMediaPath(path);
            if (!resolved.empty() && !unit->loadImage(resolved)) {
                result.warnings.push_back(
                    "SmartPort slot " + std::to_string(card->getSlot()) +
                    " bay " + std::to_string(bay + 1) + ": " +
                    unit->lastError());
            } else if (resolved.empty() && !path.empty()) {
                result.unresolvedPathKeys.push_back(base + "_path");
                result.warnings.push_back(
                    "SmartPort slot " + std::to_string(card->getSlot()) +
                    " bay " + std::to_string(bay + 1) +
                    ": persisted path not found: " + path);
            }
            unit->setWriteBackEnabled(migrateLegacyWriteBack(
                legacyWriteBack, { unit->path() }, result.warnings,
                base + "_writeback"));
            if (unit->isLoaded())
                unit->setHostWriteProtected(pom2::mediaFileIsReadOnly(unit->path()));
            card->setUnit(bay, std::move(unit));
        }
    }

    // Cards with bays but no keyspace of their own (the Liron, the DAN ][, the SCSI card): the same
    // cwd anchors as the SmartPort units, the same warnings.
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        auto* media = genericMediaCard(bus.peripheral(slot));
        if (!media) continue;
        restoreBayCount(*media, slot, settings);   // decides how many bays
        for (int bay = 0; bay < media->bayCount(); ++bay) {
            const std::string base = genericBayKey(slot, bay);
            const bool legacyWriteBack =
                settings.getBool(base + "_writeback", pom2::mediaWritableByDefault());
            media->setBayWriteBack(bay, legacyWriteBack);
            const std::string path = settings.getString(base + "_path", "");
            // The migration runs whatever happens below: an empty bay, a
            // missing file or a failed mount used to `continue` past it and
            // keep the legacy `false` on the bay for good (bug hunt
            // 2026-09-29). With nothing mounted the flag simply reverts; a
            // successful mount re-runs it with the file to notch.
            if (path.empty()) {
                media->setBayWriteBack(bay, migrateLegacyWriteBack(
                    legacyWriteBack, {}, result.warnings));
                continue;
            }
            const std::string resolved = resolvePersistedMediaPath(path);
            std::string err;
            if (resolved.empty()) {
                result.unresolvedPathKeys.push_back(base + "_path");
                result.warnings.push_back(
                    "slot " + std::to_string(slot) + " bay " +
                    std::to_string(bay + 1) + ": persisted path not found: " + path);
                media->setBayWriteBack(bay, migrateLegacyWriteBack(
                    legacyWriteBack, {}, result.warnings));
            } else if (!media->mountBay(bay, resolved, err)) {
                result.warnings.push_back(
                    "slot " + std::to_string(slot) + " bay " +
                    std::to_string(bay + 1) + ": " + err);
                media->setBayWriteBack(bay, migrateLegacyWriteBack(
                    legacyWriteBack, {}, result.warnings));
            } else {
                media->setBayWriteBack(bay, migrateLegacyWriteBack(
                    legacyWriteBack, { resolved }, result.warnings,
                    base + "_writeback"));
                // The migration may have notched the file after the mount
                // read it: the mounted copy takes the notch too, as in the
                // four card families above.
                media->setBayHostWriteProtected(bay, pom2::mediaFileIsReadOnly(resolved));
            }
        }
    }
    pom2::dropDuplicateMounts(bus, &result.warnings);
    return result;
}

void StorageCoordinator::restoreRebuildSnapshot(
    SlotBus& bus, const RebuildSnapshot& snapshot) const
{
    for (const auto& disk : snapshot.diskII) {
        if (disk.slot < 1 || disk.slot >= SlotBus::kSlotCount) continue;
        auto* card = dynamic_cast<DiskIICard*>(bus.peripheral(disk.slot));
        if (!card) continue;

        // DiskImage snapshots the card policy during insert, so this order is
        // observable by the guest's write-protect probe.
        card->setWriteBackEnabled(disk.writeBackEnabled);
        for (std::size_t drive = 0; drive < disk.drives.size(); ++drive) {
            const auto& medium = disk.drives[drive];
            if (!medium.loaded || medium.path.empty()) {
                // The settings phase may have mounted a path last saved
                // before an in-session eject. A live snapshot entry proves
                // this card/drive existed and was empty, so it overrides that
                // stale setting. Cards absent from the snapshot are untouched.
                if (card->isDiskLoaded(static_cast<int>(drive)))
                    (void)card->ejectDisk(static_cast<int>(drive));
                continue;
            }
            std::error_code ec;
            if (std::filesystem::is_regular_file(pom2::fsPath(medium.path), ec)) {
                (void)card->insertDisk(static_cast<int>(drive), medium.path);
            }
        }
    }

    const auto rebuilt = topology(bus);
    if (rebuilt.primaryHdv && snapshot.primaryHdv) {
        const auto& medium = *snapshot.primaryHdv;
        bool restored = false;
        if (medium.loaded && !medium.path.empty()) {
            std::error_code ec;
            if (std::filesystem::is_regular_file(pom2::fsPath(medium.path), ec))
                restored = rebuilt.primaryHdv->loadImage(medium.path);
        }
        if (!restored && rebuilt.primaryHdv->isImageLoaded())
            (void)rebuilt.primaryHdv->ejectImage();
        rebuilt.primaryHdv->setWriteBackEnabled(medium.writeBackEnabled);
    }
    if (rebuilt.primaryHdv) restoreHdvDrive2(*rebuilt.primaryHdv, snapshot);

    for (const auto& medium : snapshot.cffa) {
        if (medium.slot < 1 || medium.slot >= SlotBus::kSlotCount) {
            continue;
        }
        auto* card = dynamic_cast<CffaCard*>(bus.peripheral(medium.slot));
        if (!card) continue;
        bool restored = false;
        if (medium.loaded && !medium.path.empty()) {
            std::error_code ec;
            if (std::filesystem::is_regular_file(pom2::fsPath(medium.path), ec))
                restored = card->loadImage(medium.path);
        }
        if (!restored && card->isImageLoaded()) (void)card->ejectImage();
        // Preserve the historical ordering for mounted CFFA images: apply
        // the opt-in after loading. Empty live state still owns the policy.
        card->setWriteBackEnabled(medium.writeBackEnabled);
    }
    pom2::dropDuplicateMounts(bus, nullptr);   // warned in the log only: no result here
}

} // namespace pom2
