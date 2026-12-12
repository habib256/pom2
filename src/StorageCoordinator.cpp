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
#include "MediaWritePolicy.h"
#include "MediaNotch.h"

#include "AtomicFileReplace.h"
#include "CffaCard.h"
#include "Disk35Image.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "EmulationController.h"
#include "Logger.h"
#include "MediaMount.h"
#include "MountableMediaCard.h"
#include "ProDOSBlockCard.h"
#include "ProDOSHardDiskCard.h"
#include "ProDOSVolume.h"
#include "Settings.h"
#include "SlotBus.h"
#include "SlotPeripheral.h"
#include "SmartPortCard.h"
#include "SmartPort35Unit.h"
#include "SmartPortHdvUnit.h"
#include "SmartPortUnit.h"
#include "Sony35Drive.h"
#include "Utf8Path.h"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <utility>

namespace pom2 {

namespace {

// A failed eject commit leaves the medium mounted: a host-folder volume
// adopts the stamp its partial decode published (STORAGE-014 #2).
void adoptFolderStamp(SlotPeripheral* card, const std::string& folder,
                      std::filesystem::file_time_type stamp)
{
    if (card && !folder.empty())
        for (Block512Backing* b : card->blockBackings()) if (b) b->adoptFolderStamp(folder, stamp);
}

SmartPortCard* smartPortAt(SlotBus& bus, int requestedSlot = -1)
{
    if (requestedSlot >= 1 && requestedSlot < SlotBus::kSlotCount)
        return dynamic_cast<SmartPortCard*>(bus.peripheral(requestedSlot));
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        if (auto* card = dynamic_cast<SmartPortCard*>(bus.peripheral(slot)))
            return card;
    }
    return nullptr;
}

struct SettingUpdate {
    std::string key;
    std::string stringValue;
    bool boolValue = false;
    bool isBool = false;
};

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

void applySettingUpdates(Settings& settings,
                         const std::vector<SettingUpdate>& updates)
{
    for (const auto& update : updates) {
        if (update.isBool)
            settings.setBool(update.key, update.boolValue);
        else
            settings.setString(update.key, update.stringValue);
    }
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

// Defined beside the rebuild snapshot (StorageCoordinator_Persist.cpp), which
// reads the same keyspace.
MountableMediaCard* genericMediaCard(SlotPeripheral* peripheral)
{
    return StorageCoordinator::genericMediaCard(peripheral);
}

std::string genericBayKey(int slot, int bay)
{
    return StorageCoordinator::genericBayKey(slot, bay);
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
    if (auto* media = genericMediaCard(&peripheral)) {
        if (bay < 0 || bay >= media->bayCount()) return false;
        const MediaBayInfo info = media->bayInfo(bay);
        const std::string base = genericBayKey(slot, bay);
        appendStringSetting(updates, base + "_path",
                            info.loaded ? info.remountPath() : std::string());
        appendBoolSetting(updates, base + "_writeback", pom2::persistedWriteBack(info.writeBackEnabled));
        return true;
    }
    return false;
}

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
    if (!unit || unit->kindKey() != kind) {
        // Replacing the type destroys the current unit. Flush explicitly so
        // a failed write-back leaves the only dirty copy mounted for retry.
        if (unit && !unit->saveDirty()) {
            error = "unsaved changes on SmartPort unit " +
                    std::to_string(bay + 1) +
                    " could not be written: " + unit->lastError();
            return false;
        }
        auto replacement = makeSmartPortUnit(kind);
        if (!replacement) {
            error = "unsupported SmartPort media type '" +
                    std::string(kind) + "'";
            return false;
        }
        card.setUnit(index, std::move(replacement));
        unit = card.unit(index);
    }
    if (!unit) {
        error = "SmartPort unit creation failed";
        return false;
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
    (void)appendMediaBaySettingUpdates(
        updates, card, card.getSlot(), bay, -1, autoSmartPortSlot);
    return true;
}

std::string freePoNameFor(const std::string& wozPath)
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
        if (!std::filesystem::exists(candidate, error))
            return pom2::utf8(candidate);
        error.clear();
    }
    return {};
}

/// The ONE definition of the on-board 3.5" keys (drive 0 = internal bay,
/// drive 1 = the external port). Written on every mount / eject / write-back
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

void appendOnboardDisk35SettingUpdates(std::vector<SettingUpdate>& updates,
                                       const Disk35Image& image, int drive)
{
    appendStringSetting(updates, disk35PathSettingKey(drive),   // a diverted drive: its copy
                        image.isLoaded() ? image.persistedPath() : std::string());
    appendBoolSetting(updates, disk35WriteBackSettingKey(drive),
                      image.isWriteBackEnabled());
}

/// A bay's whole-file flush as the image's commit payload, capture order kept.
Disk35Image::PendingWriteBack imagePayload(MountableMediaCard::PendingBayFlush&& f)
{
    return {true, std::move(f.path), std::move(f.bytes), f.seq, f.lineage, {}, std::move(f.bitstream), f.mounted};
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
}

/// How `ejectAllMedia` names one bay in a failure line. Preserved verbatim
/// from the three per-family loops it replaced, so the strings a user (and
/// the tests) see do not change with the refactor.
std::string ejectAllBayLabel(SlotPeripheral* peripheral, int slot, int bay)
{
    if (dynamic_cast<SmartPortCard*>(peripheral)) {
        return "SmartPort slot " + std::to_string(slot) + " bay " +
               std::to_string(bay + 1);
    }
    if (dynamic_cast<ProDOSBlockCard*>(peripheral))
        return "block device slot " + std::to_string(slot);
    return "slot " + std::to_string(slot) + " bay " + std::to_string(bay + 1);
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
void invalidateRewindForMediaChange(EmulationController& controller)
{
    // Under the lock, like `MainWindow::applyProfile`'s clear: the worker
    // captures frames with `stateMutex` held, so this cannot land mid-frame.
    // Never called from inside another locked scope — every command clears
    // AFTER its critical section (the handle is non-recursive).
    auto state = controller.lockState();
    controller.rewind().clear();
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

/// The volume name a synthesised image carries (block 2, offset 4: the
/// volume directory header's name). Read back rather than passed in, so the
/// re-synthesis below needs no second copy of the callers' constant.
std::string synthVolumeName(const std::vector<std::uint8_t>& bytes)
{
    constexpr std::size_t kHeader = 2u * 512u + 4u;
    if (bytes.size() < kHeader + 16u) return "HOST";
    const std::size_t len = bytes[kHeader] & 0x0Fu;
    if (len == 0) return "HOST";
    return std::string(reinterpret_cast<const char*>(&bytes[kHeader + 1]), len);
}

/// Save the outgoing medium before its replacement, with no state lock held.
/// Capture is locked; commit is unlocked; failure restores dirty state and
/// refuses the mount. This keeps whole-file writes/fsyncs out of adoptBay's
/// locked phase (a dirty 32 MiB HDV previously held it for 179 ms).
/// Optional capturedMount names the medium observed with the payload, so
/// callers can refuse to replace a newcomer after the unlocked work.
bool flushOutgoingBay(EmulationController& controller, int slot, int bay,
                      std::string& error, std::string* notice = nullptr,
                      MediaBayInfo* capturedMount = nullptr)
{
    error.clear();
    Block512Backing::PendingWriteBack pending;
    MountableMediaCard::PendingBayFlush imageFlush;
    bool twoPhase = false;
    // Phase 0, unlocked: the capture's buffer, sized and touched here so
    // the locked phase 1 allocates nothing (MediaMount.h).
    pending.dirtyBytes = prefaultCaptureBuffer(controller, slot, bay);
    {
        auto state = controller.lockState();
        auto* media = dynamic_cast<MountableMediaCard*>(
            state.memory().slotBus().peripheral(slot));
        if (!media || bay < 0 || bay >= media->bayCount()) return true;
        if (capturedMount) *capturedMount = media->bayInfo(bay);
        std::string prepareError;
        twoPhase = media->prepareEjectBay(bay, pending, prepareError);
        if (!twoPhase && !prepareError.empty()) {
            error = prepareError;
            return false;
        }
        // `prepareEjectBay` declining with an EMPTY error means "this bay is
        // not block-backed", NOT "nothing to write" — a Liron 3.5" bay lands
        // exactly there. Reading it as nothing-to-do left the write to the
        // LOCKED phase: `mountBay` → `Disk35Image::loadFile`, whose first
        // statement is `saveDirty()` — 800 KB plus two fsyncs with
        // `stateMutex` held, freezing the CPU worker and the painter behind
        // it (CLAUDE.md's standing rule). The card already offers the
        // whole-file capture that `flushAll` uses; ask for it here too, and
        // the later locked save finds the bay already clean.
        if (!twoPhase) {
            std::string flushError;
            if (!media->prepareFlushBay(bay, imageFlush, flushError) &&
                !flushError.empty()) {
                error = flushError;
                return false;
            }
        }
    }

    // Phase 2 for a non-block bay: commit the captured image OUTSIDE the lock.
    if (!twoPhase) {
        if (!imageFlush.valid) return true;
        const uint64_t capturedLineage = imageFlush.lineage;
        Disk35Image::PendingWriteBack imagePending =
            imagePayload(std::move(imageFlush));
        std::string commitError, divertedTo;
        const bool saved = Disk35Image::commitWriteBack(std::move(imagePending), commitError, &divertedTo);
        // A failed replacement leaves this medium mounted: retain its notice.
        if (!saved || !divertedTo.empty()) {
            auto state = controller.lockState();
            auto* media = dynamic_cast<MountableMediaCard*>(state.memory().slotBus().peripheral(slot));
            if (media && saved) media->noteFlushBayDiversion(bay, capturedLineage, divertedTo);
            else if (media) media->restoreFlushBayDirty(bay, capturedLineage);
        }
        if (saved) {
            if (notice && !divertedTo.empty()) *notice = describeDiversion(divertedTo);
            return true;
        }
        error = "unsaved changes in slot " + std::to_string(slot) + " bay " +
                std::to_string(bay + 1) + " could not be written: " +
                (commitError.empty() ? std::string("write-back failed")
                                     : commitError);
        return false;
    }
    if (!pending.valid) return true;

    const std::vector<std::uint32_t> captured = pending.dirtyIndices;
    const std::string folder = pending.synth ? pending.hostFolder : std::string();
    auto stamp = std::filesystem::file_time_type::min();
    std::string commitError;
    if (Block512Backing::commitWriteBack(std::move(pending), commitError, &stamp, notice))
        return true;
    // Put the captured dirty set back so the still-mounted medium is dirty
    // again and a retry re-captures it, then refuse the mount.
    {
        auto state = controller.lockState();
        auto* card = state.memory().slotBus().peripheral(slot);
        if (auto* media = dynamic_cast<MountableMediaCard*>(card))
            media->restoreBayDirty(bay, captured);
        adoptFolderStamp(card, folder, stamp);
    }
    error = "unsaved changes in slot " + std::to_string(slot) + " bay " +
            std::to_string(bay + 1) + " could not be written: " +
            (commitError.empty() ? std::string("write-back failed")
                                 : commitError);
    return false;
}

/// A loaded 3.5" disk in a card bay: the SmartPort card's 3.5" unit
/// (`typeKey` "35") or a Liron bay holding a `Disk35Image` (label "UniDisk
/// 3.5 …"). What decides whether a bay command plays the 3.5" click.
bool bayHolds35(const MediaBayInfo& info)
{
    return info.loaded && (info.typeKey == "35" ||
                           info.kindLabel.find("3.5") != std::string::npos);
}

StorageCoordinator::MediaCommandResult commandError(std::string error)
{
    StorageCoordinator::MediaCommandResult result;
    result.error = std::move(error);
    return result;
}

} // namespace

StorageCoordinator::InventorySnapshot
StorageCoordinator::captureInventory(EmulationController& controller) const
{
    InventorySnapshot snapshot;
    auto state = controller.lockState();
    const auto cards = topology(state.memory().slotBus());
    for (auto* card : cards.diskIICards)
        snapshot.diskIISlots.push_back(card->getSlot());
    for (auto* card : cards.blockCards)
        snapshot.blockSlots.push_back(card->getSlot());
    for (auto* card : cards.smartPortCards)
        snapshot.smartPortSlots.push_back(card->getSlot());
    if (cards.primaryDiskII)
        snapshot.primaryDiskIISlot = cards.primaryDiskII->getSlot();
    if (cards.primaryHdv)
        snapshot.primaryHdvSlot = cards.primaryHdv->getSlot();
    if (cards.primaryCffa)
        snapshot.primaryCffaSlot = cards.primaryCffa->getSlot();
    if (cards.primarySmartPort)
        snapshot.primarySmartPortSlot = cards.primarySmartPort->getSlot();
    return snapshot;
}

StorageCoordinator::MediaCommandResult StorageCoordinator::mountDiskII(
    EmulationController& controller, Settings& settings, int slot, int drive,
    const std::string& path, bool seekTrackZero) const
{
    MediaCommandResult result;
    std::vector<SettingUpdate> updates;
    if (!DiskIICard::validDrive(drive))
        return commandError("invalid Disk II drive " +
                            std::to_string(drive + 1));

    // Phase 1, NO lock: read the file and run the nibble decode. Doing this
    // under stateMutex is what MediaMount.h exists to prevent — the worker
    // takes that lock every 4096 cycles and the UI takes it to paint, so a
    // 12.8 ms warm-cache read freezes the machine and the window together.
    //
    // The write-back flag is read unlocked on purpose: prepareDisk only needs
    // it to decide whether the decode keeps its write buffers, and phase 2
    // re-checks the card it actually installs into.
    bool writeBack = false;
    {
        auto state = controller.lockState();
        auto* card = dynamic_cast<DiskIICard*>(
            state.memory().slotBus().peripheral(slot));
        if (!card)
            return commandError("no Disk II card in slot " +
                                std::to_string(slot));
        writeBack = card->isWriteBackEnabled();
    }
    if (pom2::imageMountedElsewhereAt(controller, slot, drive, path, result.error))
        return result;
    sweepMountDirDebris(path);
    auto prepared = std::make_unique<DiskImage>();
    if (!DiskIICard::prepareDisk(path, writeBack, *prepared, result.error))
        return result;

    // Save the OUTGOING disk now, unlocked, through the floppy autosave:
    // `installDisk` flushes a dirty outgoing medium inline, a sector
    // re-encode + write + fsync with `stateMutex` held (CLAUDE.md's standing
    // rule; bug hunt 2026-10-16). Normally a no-op; a failure here is not
    // fatal — the inline flush stays the fallback and still refuses the
    // swap when the medium cannot be saved.
    { std::string ignored; (void)controller.syncFloppyMedia(ignored); }

    // Phase 2 — re-resolve by SLOT, never through a pointer carried across
    // the gap. This is the caller contract MediaMount.h spells out for
    // anything that is not plain UI-thread code: the bus can have been
    // rebuilt while the read was running.
    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        auto* card = dynamic_cast<DiskIICard*>(bus.peripheral(slot));
        if (!card)
            return commandError("Disk II card in slot " +
                                std::to_string(slot) +
                                " went away during the mount");
        if (!card->installDisk(drive, std::move(*prepared)))
            return commandError(card->getLastError(drive));
        if (seekTrackZero) card->seekTrack0();
        appendDiskIIDriveSettingUpdates(updates, bus, *card, drive);
        result.ok = true;
    }
    if (result.ok) controller.noteFloppyLatch(true);
    // The bay holds different media now — see invalidateRewindForMediaChange.
    invalidateRewindForMediaChange(controller);
    applySettingUpdates(settings, updates);
    if (!updates.empty()) (void)settings.save();
    return result;
}

StorageCoordinator::MediaCommandResult StorageCoordinator::ejectDiskII(
    EmulationController& controller, Settings& settings, int slot,
    int drive) const
{
    MediaCommandResult result;
    std::vector<SettingUpdate> updates;
    // Two-phase, exactly as `mountDiskII` above: `DiskIICard::ejectDisk` does
    // a full sector re-encode, a write and two fsyncs, and doing that with
    // `stateMutex` held froze the CPU worker and the window together (the
    // eject side of the v0.8.5 mount split — CLAUDE.md, MediaMount.h). Phase 1
    // lifts the medium out under the lock; phase 2 writes it with the lock
    // released; a failed phase 2 puts the medium back so the user can retry.
    std::shared_ptr<DiskImage> pending;
    bool hadDisk = false;
    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        auto* card = dynamic_cast<DiskIICard*>(bus.peripheral(slot));
        if (!card)
            return commandError("no Disk II card in slot " +
                                std::to_string(slot));
        if (!DiskIICard::validDrive(drive))
            return commandError("invalid Disk II drive " +
                                std::to_string(drive + 1));
        hadDisk = card->isDiskLoaded(drive);
        pending = card->takeEjectWriteBack(drive);
        appendDiskIIDriveSettingUpdates(updates, bus, *card, drive);
        result.ok = true;
    }
    if (pending) {
        std::string error;
        if (!DiskIICard::commitEjectWriteBack(*pending, error)) {
            auto state = controller.lockState();
            auto* card = dynamic_cast<DiskIICard*>(
                state.memory().slotBus().peripheral(slot));
            if (card) (void)card->restoreEjected(drive, std::move(pending));
            return commandError(error);
        }
    }
    // Lid-open only when a disk actually left. An empty bay, and a commit
    // that put the medium back, stay quiet.
    if (hadDisk) controller.noteFloppyLatch(false);
    // The bay holds different media now — see invalidateRewindForMediaChange.
    invalidateRewindForMediaChange(controller);
    applySettingUpdates(settings, updates);
    if (!updates.empty()) (void)settings.save();
    return result;
}

StorageCoordinator::MediaCommandResult
StorageCoordinator::setDiskIIWriteBack(
    EmulationController& controller, Settings& settings, int slot,
    bool enabled) const
{
    MediaCommandResult result;
    std::vector<SettingUpdate> updates;
    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        auto* card = dynamic_cast<DiskIICard*>(bus.peripheral(slot));
        if (!card)
            return commandError("no Disk II card in slot " +
                                std::to_string(slot));
        card->setWriteBackEnabled(enabled);
        appendDiskIIDriveSettingUpdates(updates, bus, *card, 0);
        result.ok = true;
    }
    applySettingUpdates(settings, updates);
    if (!updates.empty()) (void)settings.save();
    return result;
}

StorageCoordinator::MediaCommandResult StorageCoordinator::mountMediaBay(
    EmulationController& controller, Settings& settings, int slot, int bay,
    const std::string& path) const
{
    bool click35 = false;   // a 3.5" landed in a card bay: its click
    MediaCommandResult result;
    std::vector<SettingUpdate> updates;

    // Phase 1, NO lock: read the image. An HDV is up to 32 MiB and this ran
    // under stateMutex before — 25.8 ms with the machine and the window both
    // stopped, against a 20 ms PAL frame.
    if (pom2::imageMountedElsewhereAt(controller, slot, bay, path, result.error))
        return result;
    sweepMountDirDebris(path);
    // Still phase 1, still unlocked: the OUTGOING medium's write-back. See
    // flushOutgoingBay — the adopt below does it otherwise, under the lock.
    MediaBayInfo original;
    if (std::string flushError;
        !flushOutgoingBay(controller, slot, bay, flushError, &result.notice, &original))
        return commandError(std::move(flushError));
    Block512Backing::PreparedImage prepared;
    std::string prepareError;
    const bool preparedOk =
        Block512Backing::readImageFile(path, prepared, prepareError);

    // Phase 2: re-resolve by SLOT — the bus can have been rebuilt while the
    // read ran — then adopt. A bay that declines (a Liron bay given a small
    // image that is no 3.5") reports that with an empty error, and falls back
    // to the one-phase mountBay(), which reads and claims under the lock.
    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        auto* peripheral = bus.peripheral(slot);
        auto* media = dynamic_cast<MountableMediaCard*>(peripheral);
        if (!media)
            return commandError("slot " + std::to_string(slot) +
                                " has no mountable media");
        if (bay < 0 || bay >= media->bayCount())
            return commandError("invalid media bay " +
                                std::to_string(bay + 1));

        const auto now = media->bayInfo(bay);
        if (now.loaded != original.loaded || (original.mountId != 0
                ? now.mountId != original.mountId : now.path != original.path))
            return commandError("medium changed during mount; retry");
        bool mounted = false;
        if (preparedOk) {
            std::string adoptError;
            if (media->adoptBay(bay, std::move(prepared), adoptError))
                mounted = true;
        }
        if (!mounted) {
            // Fall back to the one-phase path on ANY adopt miss, not only on
            // "this bay has no block backing". adoptBay takes the plain
            // 512-byte-block route, while mountBay goes through each card's
            // own loader, which accepts more than that (a 2MG header, an odd
            // trailing partial block). Treating an adopt failure as fatal here
            // would reject images the one-phase path mounts happily, so the
            // fast path is an optimisation and mountBay stays authoritative.
            if (!media->mountBay(bay, path, result.error)) {
                if (result.error.empty()) result.error = prepareError;
                return result;
            }
        }
        click35 = bayHolds35(media->bayInfo(bay));
        (void)appendMediaBaySettingUpdates(
            updates, *peripheral, slot, bay,
            autoHdvSlot_, autoSmartPortSlot_);
        result.ok = true;
    }
    if (click35) controller.noteFloppy35Latch(true);
    // The bay holds different media now — see invalidateRewindForMediaChange.
    invalidateRewindForMediaChange(controller);
    applySettingUpdates(settings, updates);
    if (!updates.empty()) (void)settings.save();
    return result;
}

StorageCoordinator::MediaCommandResult StorageCoordinator::mountBlockBytes(
    EmulationController& controller, Settings& settings, int slot,
    std::vector<std::uint8_t> bytes, const std::string& label,
    const std::string& hostFolder, int bay, bool convertText) const
{
    MediaCommandResult result;
    std::vector<SettingUpdate> updates;

    // One folder, one bay (MED-1) — the folder sibling of the "one image, one
    // drive" check `mountMediaBay` makes. Before the flush below: a refused
    // mount must leave the outgoing medium exactly as it was.
    if (pom2::hostFolderMountedElsewhereAt(controller, slot, bay, hostFolder,
                                           result.error))
        return result;

    // Flush the OUTGOING image first, and off the lock: `loadImageFromBytes`
    // saves whatever is mounted before replacing it. Same three-phase shape,
    // and refusal on failure, as `ejectMediaBay`.
    {
        Block512Backing::PendingWriteBack pending;
        bool twoPhase = false;
        // Phase 0, unlocked (MediaMount.h).
        pending.dirtyBytes = prefaultCaptureBuffer(controller, slot, bay);
        {
            auto state = controller.lockState();
            auto* media = dynamic_cast<MountableMediaCard*>(
                state.memory().slotBus().peripheral(slot));
            if (!media)
                return commandError("slot " + std::to_string(slot) +
                                    " has no ProDOS block device");
            std::string prepareError;
            if (bay < 0 || bay >= media->bayCount())
                return commandError("invalid media bay " +
                                    std::to_string(bay + 1));
            twoPhase = media->prepareEjectBay(bay, pending, prepareError);
            if (!twoPhase && !prepareError.empty())
                return commandError(prepareError);
        }
        if (twoPhase && pending.valid) {
            const std::vector<std::uint32_t> captured = pending.dirtyIndices;
            // The SAME folder, re-mounted with unsaved guest writes: `bytes`
            // was synthesised from the folder BEFORE the flush below puts
            // those writes into it, so installing it would mount the
            // pre-save snapshot over files that now hold the save. Not lost
            // yet — but the stale volume's next flush rewrites every file
            // whose bytes differ from its copy, and the mount stamp taken
            // after this flush is newer than the files it wrote, so nothing
            // preserves them: the guest's first round of saves is reverted
            // by its second. The file-image path has the same hazard and
            // re-reads under the lock (`Block512Backing::adoptImage`); the
            // synth path re-synthesises after the commit.
            // Any spelling of the folder, not only the same string (bug
            // hunt 2026-09-29: "/x/f" then "/x/f/" mounted the stale copy).
            const bool sameFolderDirty =
                pending.synth && !hostFolder.empty() &&
                Block512Backing::sameFile(pending.hostFolder, hostFolder);
            std::string error;
            const std::string folder = pending.synth ? pending.hostFolder : std::string();
            auto stamp = std::filesystem::file_time_type::min();
            if (!Block512Backing::commitWriteBack(std::move(pending), error, &stamp, &result.notice)) {
                auto state = controller.lockState();
                auto* card = state.memory().slotBus().peripheral(slot);
                if (auto* media = dynamic_cast<MountableMediaCard*>(card))
                    media->restoreBayDirty(bay, captured);
                adoptFolderStamp(card, folder, stamp);
                return commandError(
                    "unsaved changes on the mounted volume could not be "
                    "written: " +
                    (error.empty() ? std::string("write-back failed") : error));
            }
            if (sameFolderDirty) {
                std::vector<std::uint8_t> fresh;
                const auto rebuilt = pom2::buildVolumeFromFolder(
                    hostFolder, synthVolumeName(bytes), fresh, convertText);
                if (!rebuilt.ok)
                    return commandError(
                        "host folder could not be re-read after its "
                        "write-back: " + rebuilt.error);
                bytes = std::move(fresh);
            }
        }
    }

    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        auto* peripheral = bus.peripheral(slot);
        if (auto* sp = dynamic_cast<SmartPortCard*>(peripheral)) {
            const std::string why = mountHostFolderOnSmartPort(
                *sp, bay, std::move(bytes), label, hostFolder, convertText);
            if (!why.empty()) return commandError(why);
            result.ok = true;
        } else {
        auto* card = dynamic_cast<ProDOSBlockCard*>(peripheral);
        if (!card)
            return commandError("slot " + std::to_string(slot) +
                                " has no ProDOS block device");
        auto* twoDrive = dynamic_cast<ProDOSHardDiskCard*>(peripheral);
        if (bay != 0 && !twoDrive)
            return commandError("slot " + std::to_string(slot) +
                                " has no drive " + std::to_string(bay + 1));
        const bool loaded = bay == 0
            ? card->loadImageFromBytes(std::move(bytes), label, hostFolder)
            : twoDrive->loadDriveFromBytes(bay, std::move(bytes), label, hostFolder);
        if (!loaded) return commandError(card->getLastError());
        if (twoDrive && !hostFolder.empty()) twoDrive->backing(bay).setHostFolderTextConversion(convertText);
        (void)appendMediaBaySettingUpdates(
            updates, *peripheral, slot, bay,
            autoHdvSlot_, autoSmartPortSlot_);
        result.ok = true;
        }
        if (!hostFolder.empty()) applyFolderSync(*peripheral, label, settings);   // _HdvBays.cpp
    }
    // The bay holds different media now — see invalidateRewindForMediaChange.
    invalidateRewindForMediaChange(controller);
    applySettingUpdates(settings, updates);
    if (!updates.empty()) (void)settings.save();
    return result;
}

StorageCoordinator::MediaCommandResult StorageCoordinator::ejectMediaBay(
    EmulationController& controller, Settings& settings, int slot,
    int bay) const
{
    bool click35 = false;   // a 3.5" left a card bay: its click
    MediaCommandResult result;
    std::vector<SettingUpdate> updates;

    // Save outside the state lock, then eject only the original mount.
    // Repeat captures for guest writes made while the save runs unlocked.
    MediaBayInfo original;
    bool firstCapture = true;
    const auto sameMount = [&](const MediaBayInfo& now) {
        return now.loaded == original.loaded && (original.mountId != 0
            ? now.mountId == original.mountId : now.path == original.path);
    };
    for (int round = 0; round < 4; ++round) {
    Block512Backing::PendingWriteBack pending;
    MountableMediaCard::PendingBayFlush imageFlush;
    bool twoPhase = false;
    // Phase 0, unlocked: the capture's buffer, sized and touched here so
    // the locked phase 1 allocates nothing (MediaMount.h).
    pending.dirtyBytes = prefaultCaptureBuffer(controller, slot, bay);
    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        auto* peripheral = bus.peripheral(slot);
        auto* media = dynamic_cast<MountableMediaCard*>(peripheral);
        if (!media)
            return commandError("slot " + std::to_string(slot) +
                                " has no mountable media");
        if (bay < 0 || bay >= media->bayCount())
            return commandError("invalid media bay " +
                                std::to_string(bay + 1));
        const auto now = media->bayInfo(bay);
        if (firstCapture) { original = now; firstCapture = false; }
        else if (!sameMount(now)) return commandError("medium changed during eject; retry");
        std::string prepareError;
        twoPhase = media->prepareEjectBay(bay, pending, prepareError);
        if (!twoPhase && !prepareError.empty())
            return commandError(prepareError);
        // Whole-image bays also capture here, avoiding locked file writes.
        if (!twoPhase) {
            std::string flushError;
            if (!media->prepareFlushBay(bay, imageFlush, flushError) &&
                !flushError.empty())
                return commandError(flushError);
        }
    }

    // Phase 2 for a non-block bay — outside the lock, like its sibling below.
    if (!twoPhase && imageFlush.valid) {
        const uint64_t capturedLineage = imageFlush.lineage;
        Disk35Image::PendingWriteBack imagePending =
            imagePayload(std::move(imageFlush));
        std::string error;
        if (!Disk35Image::commitWriteBack(std::move(imagePending), error)) {
            // Re-mark dirty so the still-mounted medium is saved again on the
            // next attempt, then refuse: a failed commit must never cost the
            // guest's writes. Re-resolved because the bus can be rebuilt while
            // the commit runs unlocked.
            auto state = controller.lockState();
            auto& bus = state.memory().slotBus();
            if (auto* media =
                    dynamic_cast<MountableMediaCard*>(bus.peripheral(slot)))
                media->restoreFlushBayDirty(bay, capturedLineage);
            return commandError(error.empty()
                ? "the image could not be saved" : error);
        }
    }

    if (twoPhase && pending.valid) {
        const std::vector<std::uint32_t> captured = pending.dirtyIndices;
        const std::string folder = pending.synth ? pending.hostFolder : std::string();
        auto stamp = std::filesystem::file_time_type::min();
        std::string error;
        const bool saved = Block512Backing::commitWriteBack(std::move(pending), error, &stamp, &result.notice);
        // Both success and partial failure publish our decode's stamp. A
        // second capture must not mistake our own first save for a host edit
        // and divert the guest's next write into .pom2-conflicts (STORAGE-014).
        // A replacement mount must inherit neither the stamp nor dirty set.
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        auto* media = dynamic_cast<MountableMediaCard*>(bus.peripheral(slot));
        if (media && sameMount(media->bayInfo(bay))) {
            if (!saved) media->restoreBayDirty(bay, captured);
            adoptFolderStamp(bus.peripheral(slot), folder, stamp);
        }
        if (!saved) return commandError(error.empty() ? "the image could not be saved" : error);
    }
    auto st = controller.lockState();
    auto* m = dynamic_cast<MountableMediaCard*>(st.memory().slotBus().peripheral(slot));
    if (!m || bay >= m->bayCount()) break;
    const auto now = m->bayInfo(bay);
    if (!sameMount(now)) return commandError("medium changed during eject; retry");
    if (!now.hasUnsavedChanges) break;
    }

    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        auto* peripheral = bus.peripheral(slot);
        auto* media = dynamic_cast<MountableMediaCard*>(peripheral);
        // Re-resolved: the bus can be rebuilt while the commit runs unlocked.
        if (!media)
            return commandError("slot " + std::to_string(slot) +
                                " has no mountable media");
        if (bay < 0 || bay >= media->bayCount())
            return commandError("invalid media bay " +
                                std::to_string(bay + 1));
        if (!sameMount(media->bayInfo(bay)))
            return commandError("medium changed during eject; retry");
        // Phase 1 retired what it captured; a straggler past the rounds
        // above kept its flag and this ejectBay flushes it inline.
        click35 = bayHolds35(media->bayInfo(bay));
        if (!media->ejectBay(bay)) {
            const auto info = media->bayInfo(bay);
            return commandError(info.lastError.empty()
                ? "the image could not be saved" : info.lastError);
        }
        (void)appendMediaBaySettingUpdates(
            updates, *peripheral, slot, bay,
            autoHdvSlot_, autoSmartPortSlot_);
        result.ok = true;
    }
    if (click35) controller.noteFloppy35Latch(false);
    // The bay holds different media now — see invalidateRewindForMediaChange.
    invalidateRewindForMediaChange(controller);
    applySettingUpdates(settings, updates);
    if (!updates.empty()) (void)settings.save();
    return result;
}

StorageCoordinator::MediaCommandResult
StorageCoordinator::setMediaBayWriteBack(
    EmulationController& controller, Settings& settings, int slot, int bay,
    bool enabled) const
{
    MediaCommandResult result;
    std::vector<SettingUpdate> updates;
    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        auto* peripheral = bus.peripheral(slot);
        auto* media = dynamic_cast<MountableMediaCard*>(peripheral);
        if (!media)
            return commandError("slot " + std::to_string(slot) +
                                " has no mountable media");
        if (bay < 0 || bay >= media->bayCount())
            return commandError("invalid media bay " +
                                std::to_string(bay + 1));
        media->setBayWriteBack(bay, enabled);
        noteFolderSync(*peripheral, media->bayInfo(bay).path, settings);   // _HdvBays.cpp
        (void)appendMediaBaySettingUpdates(
            updates, *peripheral, slot, bay,
            autoHdvSlot_, autoSmartPortSlot_);
        result.ok = true;
    }
    applySettingUpdates(settings, updates);
    if (!updates.empty()) (void)settings.save();
    return result;
}

StorageCoordinator::MediaCommandResult StorageCoordinator::setMediaBayType(
    EmulationController& controller, Settings& settings, int slot, int bay,
    const std::string& kind) const
{
    MediaCommandResult result;
    std::vector<SettingUpdate> updates;

    // Save outside the state lock before replacing the unit. A failed save
    // must retain its medium; a concurrent replacement must remain untouched.
    MediaBayInfo original;
    Block512Backing::PendingWriteBack pending;
    MountableMediaCard::PendingBayFlush imageFlush;
    bool twoPhase = false;
    pending.dirtyBytes = prefaultCaptureBuffer(controller, slot, bay);
    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        auto* peripheral = bus.peripheral(slot);
        auto* media = dynamic_cast<MountableMediaCard*>(peripheral);
        if (!media)
            return commandError("slot " + std::to_string(slot) +
                                " has no mountable media");
        if (bay < 0 || bay >= media->bayCount())
            return commandError("invalid media bay " +
                                std::to_string(bay + 1));
        original = media->bayInfo(bay);
        const auto options = media->bayTypeOptions(bay);
        const bool supported = std::any_of(
            options.begin(), options.end(), [&](const auto& option) {
                return option.first == kind;
            });
        if (!supported)
            return commandError("unsupported media type '" + kind + "'");
        std::string prepareError;
        twoPhase = media->prepareEjectBay(bay, pending, prepareError);
        if (!twoPhase && !prepareError.empty())
            return commandError(prepareError);
        // An EMPTY error means "not block-backed", not "nothing to write" —
        // and a bay whose CURRENT medium is a 3.5" reaches here whenever the
        // user switches its type. Leaving it to phase 3 wrote 800 KB plus two
        // fsyncs inline, under the lock these three phases exist to keep
        // clear. Capture it here; phase 3 then finds the bay clean.
        if (!twoPhase) {
            std::string flushError;
            if (!media->prepareFlushBay(bay, imageFlush, flushError) &&
                !flushError.empty())
                return commandError(flushError);
        }
    }

    // Phase 2 for a non-block bay — outside the lock, like its sibling below.
    if (!twoPhase && imageFlush.valid) {
        const uint64_t capturedLineage = imageFlush.lineage;
        Disk35Image::PendingWriteBack imagePending =
            imagePayload(std::move(imageFlush));
        std::string error;
        if (!Disk35Image::commitWriteBack(std::move(imagePending), error)) {
            // Re-mark dirty and ABORT the type change: the medium is still
            // mounted, so the user can retry rather than lose the writes.
            auto state = controller.lockState();
            auto& bus = state.memory().slotBus();
            if (auto* media =
                    dynamic_cast<MountableMediaCard*>(bus.peripheral(slot)))
                media->restoreFlushBayDirty(bay, capturedLineage);
            return commandError(
                "unsaved changes in slot " + std::to_string(slot) + " bay " +
                std::to_string(bay + 1) + " could not be written: " +
                (error.empty() ? std::string("the image could not be saved")
                               : error));
        }
    }

    if (twoPhase && pending.valid) {
        const std::vector<std::uint32_t> captured = pending.dirtyIndices;
        const std::string folder = pending.synth ? pending.hostFolder : std::string();
        auto stamp = std::filesystem::file_time_type::min();
        std::string error;
        if (!Block512Backing::commitWriteBack(std::move(pending), error, &stamp)) {
            auto state = controller.lockState();
            auto& bus = state.memory().slotBus();
            if (auto* media =
                    dynamic_cast<MountableMediaCard*>(bus.peripheral(slot)))
                media->restoreBayDirty(bay, captured);
            adoptFolderStamp(bus.peripheral(slot), folder, stamp);
            return commandError(
                "unsaved changes in slot " + std::to_string(slot) + " bay " +
                std::to_string(bay + 1) +
                " could not be written: " +
                (error.empty() ? std::string("the image could not be saved")
                               : error));
        }
    }

    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        auto* peripheral = bus.peripheral(slot);
        auto* media = dynamic_cast<MountableMediaCard*>(peripheral);
        // Re-resolved: the bus can be rebuilt while the commit runs unlocked.
        if (!media)
            return commandError("slot " + std::to_string(slot) +
                                " has no mountable media");
        if (bay < 0 || bay >= media->bayCount())
            return commandError("invalid media bay " +
                                std::to_string(bay + 1));
        const auto now = media->bayInfo(bay);
        if (now.loaded != original.loaded || (original.mountId != 0
                ? now.mountId != original.mountId : now.path != original.path))
            return commandError("medium changed during type change; retry");
        // Whatever phase 1 could not lift out (a 3.5" unit has no block
        // backing, and the guest may have dirtied more blocks while phase 2
        // ran unlocked) is flushed inline here. `flushBay` is the honest test:
        // the base default REFUSES a dirty bay with no flush path, and
        // SmartPortCard now overrides it with the real saveDirty.
        std::string flushError;
        if (!media->flushBay(bay, flushError))
            return commandError(
                "unsaved changes in slot " + std::to_string(slot) + " bay " +
                std::to_string(bay + 1) +
                " could not be written: " +
                (flushError.empty() ? std::string("write-back failed")
                                    : flushError));
        media->setBayType(bay, kind);
        (void)appendMediaBaySettingUpdates(
            updates, *peripheral, slot, bay,
            autoHdvSlot_, autoSmartPortSlot_);
        result.ok = true;
    }
    // The bay holds different media now — see invalidateRewindForMediaChange.
    invalidateRewindForMediaChange(controller);
    applySettingUpdates(settings, updates);
    if (!updates.empty()) (void)settings.save();
    return result;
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
    for (auto& drive : snapshot.drives) {
        if (drive.isBitstream) drive.convertTargetPath = freePoNameFor(drive.path);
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
        applySettingUpdates(settings, updates);
        if (!updates.empty()) (void)settings.save();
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
        applySettingUpdates(settings, updates);
        if (!updates.empty()) (void)settings.save();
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
        applySettingUpdates(settings, updates);
        if (!updates.empty()) (void)settings.save();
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
    applySettingUpdates(settings, updates);
    if (!updates.empty()) (void)settings.save();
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
    applySettingUpdates(settings, updates);
    if (!updates.empty()) (void)settings.save();
    return result;
}

StorageCoordinator::EjectAllResult StorageCoordinator::ejectAllMedia(
    EmulationController& controller, Settings& settings) const
{
    EjectAllResult result;
    std::vector<SettingUpdate> updates;
    std::array<bool, 3> onboardDisk35Loaded{};

    // Three critical sections, the shape `ejectDiskII` and `ejectMediaBay`
    // already use — this was the last inline holdout, and "eject everything"
    // is precisely the command that can queue several whole-image rewrites at
    // once with `stateMutex` held (CLAUDE.md's standing rule; a 32 MiB HDV is
    // 30 ms of it on its own).
    //   1. locked   — capture every write-back payload; Disk II media leaves
    //                 the drive here, bay media stays MOUNTED
    //   2. unlocked — commit, and undo the capture on failure
    //   3. locked   — drop the bay media that committed, and persist
    // Aggregated-failure semantics are unchanged: a medium whose write-back
    // fails stays mounted and is reported, without aborting the others.
    struct PendingDiskII {
        int slot = 0;
        int drive = 0;
        std::shared_ptr<DiskImage> image;
        bool failed = false;
    };
    struct PendingBay {
        int slot = 0;
        int bay = 0;
        std::string label;
        Block512Backing::PendingWriteBack pending;
        /// The 3.5" half of the same idea. `prepareEjectBay` serves only
        /// block-backed bays, so a Liron 3.5" left `twoPhase` false and its
        /// 800 KB image was written INLINE by phase 3's `ejectBay`, under
        /// `stateMutex` — on every quit and every profile switch, which is
        /// exactly when this function runs.
        MountableMediaCard::PendingBayFlush imageFlush;
        /// What phase 1 found mounted. Phase 2 runs unlocked, so the bay may
        /// hold ANOTHER disk by phase 3, mounted after this eject-all began;
        /// that one is not ours to eject.
        std::string path;
        uint64_t    mountId = 0;   // preferred over `path` when known
        bool is35 = false;         // a 3.5" disk: its eject clicks
        bool twoPhase = false;
        bool failed = false;
    };
    std::vector<PendingDiskII> diskII;
    std::vector<PendingBay>    bays;

    // Phase 0, unlocked: a touched capture buffer per dirty block bay, so the
    // one locked walk below allocates nothing (MediaMount.h).
    auto prefaulted = prefaultCaptureBuffers(controller);

    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        const auto cards = topology(bus);

        for (auto* card : cards.diskIICards) {
            if (!card) continue;
            for (int drive = 0; drive < DiskIICard::kDriveCount; ++drive) {
                if (!card->isDiskLoaded(drive)) continue;
                PendingDiskII entry;
                entry.slot  = card->getSlot();
                entry.drive = drive;
                entry.image = card->takeEjectWriteBack(drive);
                diskII.push_back(std::move(entry));
            }
        }
        // ONE walk for every mountable bay — block devices, SmartPort units
        // and the generic cards alike. They took three separate loops through
        // three different APIs before, which is how the generic one ended up
        // being the only inline-eject holdout twice over.
        for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
            auto* peripheral = bus.peripheral(slot);
            auto* media = dynamic_cast<MountableMediaCard*>(peripheral);
            if (!media) continue;
            for (int bay = 0; bay < media->bayCount(); ++bay) {
                const MediaBayInfo info = media->bayInfo(bay);
                if (!info.loaded) continue;
                PendingBay entry;
                entry.slot  = slot;
                entry.bay   = bay;
                entry.path  = info.path;
                entry.mountId = info.mountId;
                entry.is35  = bayHolds35(info);
                entry.label = ejectAllBayLabel(peripheral, slot, bay);
                std::string prepareError;
                if (auto hit = prefaulted.find({slot, bay}); hit != prefaulted.end())
                    entry.pending.dirtyBytes = std::move(hit->second);
                entry.twoPhase =
                    media->prepareEjectBay(bay, entry.pending, prepareError);
                if (!entry.twoPhase && !prepareError.empty()) {
                    result.failures.push_back(entry.label + ": " +
                                              prepareError);
                    continue;
                }
                // Empty error = "not block-backed", not "nothing to write".
                // Capture the whole image here so phase 2 writes it with the
                // machine running; phase 3's `ejectBay` then finds the bay
                // already clean.
                if (!entry.twoPhase) {
                    std::string flushError;
                    if (!media->prepareFlushBay(bay, entry.imageFlush,
                                                flushError) &&
                        !flushError.empty()) {
                        result.failures.push_back(entry.label + ": " +
                                                  flushError);
                        continue;
                    }
                }
                bays.push_back(std::move(entry));
            }
        }
        onboardDisk35Loaded[0] = controller.disk35Internal().isLoaded();
        onboardDisk35Loaded[1] = controller.disk35External().isLoaded();
        onboardDisk35Loaded[2] = controller.disk35(2).isLoaded();
    }

    // Phase 2 — the file writes, with the machine running.
    for (auto& entry : diskII) {
        if (!entry.image) continue;
        std::string error;
        if (DiskIICard::commitEjectWriteBack(*entry.image, error)) continue;
        entry.failed = true;
        {
            auto state = controller.lockState();
            auto* card = dynamic_cast<DiskIICard*>(
                state.memory().slotBus().peripheral(entry.slot));
            if (card)
                (void)card->restoreEjected(entry.drive, std::move(entry.image));
        }
        result.failures.push_back(
            "Disk II slot " + std::to_string(entry.slot) + " drive " +
            std::to_string(entry.drive + 1) + ": " +
            (error.empty() ? std::string("the image could not be saved")
                           : error));
    }
    for (auto& entry : bays) {
        // The non-block bays: commit the captured image here, unlocked.
        if (!entry.twoPhase) {
            if (!entry.imageFlush.valid) continue;
            const uint64_t capturedLineage = entry.imageFlush.lineage;
            Disk35Image::PendingWriteBack imagePending =
                imagePayload(std::move(entry.imageFlush));
            std::string error;
            if (Disk35Image::commitWriteBack(std::move(imagePending), error))
                continue;
            entry.failed = true;
            {
                auto state = controller.lockState();
                if (auto* media = dynamic_cast<MountableMediaCard*>(
                        state.memory().slotBus().peripheral(entry.slot)))
                    media->restoreFlushBayDirty(entry.bay, capturedLineage);
            }
            result.failures.push_back(
                entry.label + ": " +
                (error.empty() ? std::string("the image could not be saved")
                               : error));
            continue;
        }
        if (!entry.pending.valid) continue;
        const std::vector<std::uint32_t> captured = entry.pending.dirtyIndices;
        const std::string folder = entry.pending.synth ? entry.pending.hostFolder : "";
        auto stamp = std::filesystem::file_time_type::min();
        std::string error;
        const bool saved = Block512Backing::commitWriteBack(std::move(entry.pending), error, &stamp);
        {
            auto state = controller.lockState();
            auto* card = state.memory().slotBus().peripheral(entry.slot);
            auto* media = dynamic_cast<MountableMediaCard*>(card);
            const auto now = media ? media->bayInfo(entry.bay) : MediaBayInfo{};
            if (media && now.loaded && (entry.mountId != 0
                    ? now.mountId == entry.mountId : now.path == entry.path)) {
                if (!saved) media->restoreBayDirty(entry.bay, captured);
                adoptFolderStamp(card, folder, stamp); // success also precedes a possible final flush
            }
        }
        if (saved) continue;
        entry.failed = true;
        result.failures.push_back(
            entry.label + ": " +
            (error.empty() ? std::string("the image could not be saved")
                           : error));
    }

    // Phase 3 — drop what committed, and persist every key. One click per
    // mechanism kind, not one per disk: a burst of identical clicks is noise.
    bool ejected525 = false, ejected35 = false;
    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        for (const auto& entry : diskII) {
            if (entry.failed) continue;
            result.changed = true;
            ejected525 = true;
            auto* card = dynamic_cast<DiskIICard*>(bus.peripheral(entry.slot));
            if (card)
                appendDiskIIDriveSettingUpdates(updates, bus, *card,
                                                entry.drive);
        }
        for (const auto& entry : bays) {
            if (entry.failed) continue;
            auto* peripheral = bus.peripheral(entry.slot);
            auto* media = dynamic_cast<MountableMediaCard*>(peripheral);
            if (!media || entry.bay >= media->bayCount()) continue;
            // Swapped meanwhile: the newcomer stays mounted. By mount
            // identity when the card reports one — the same file mounted
            // again is still a newcomer — else by path.
            if (const MediaBayInfo now = media->bayInfo(entry.bay);
                !now.loaded || (entry.mountId != 0
                                    ? now.mountId != entry.mountId
                                    : now.path != entry.path))
                continue;
            // Any block the guest dirtied while phase 2 ran unlocked kept its
            // flag; this ejectBay flushes that (normally empty) remainder.
            if (!media->ejectBay(entry.bay)) {
                const auto info = media->bayInfo(entry.bay);
                result.failures.push_back(
                    entry.label + ": " +
                    (info.lastError.empty()
                         ? std::string("the image could not be saved")
                         : info.lastError));
                continue;
            }
            result.changed = true;
            ejected35 = ejected35 || entry.is35;
            (void)appendMediaBaySettingUpdates(
                updates, *peripheral, entry.slot, entry.bay,
                autoHdvSlot_, autoSmartPortSlot_);
        }
    }
    if (ejected525) controller.noteFloppyLatch(false);
    if (ejected35)  controller.noteFloppy35Latch(false);
    if (result.changed) invalidateRewindForMediaChange(controller);

    // EmulationController::eject35 owns the same state lock internally, so
    // on-board media must be handled after the slot-media critical section.
    // It is two-phase inside, for the same reason as everything above.
    //
    // BEFORE the persist below, and appending its own keys. This ran after
    // `settings.save()` and wrote nothing: `disk35_path_N` kept naming the
    // image that had just been ejected, so the next launch mounted it again
    // — "Eject all" undone by a restart, for the one pair of drives that is
    // not a slot card. Every other eject path here persists through the same
    // `appendOnboardDisk35SettingUpdates`.
    for (int drive = 0; drive < EmulationController::kSony35Drives; ++drive) {
        if (!onboardDisk35Loaded[drive]) continue;
        if (controller.eject35(drive)) {
            result.changed = true;
            {
                auto state = controller.lockState();
                const auto& image = controller.disk35(drive);
                appendOnboardDisk35SettingUpdates(updates, image, drive);
            }
            invalidateRewindForMediaChange(controller);
            continue;
        }
        auto state = controller.lockState();
        const auto& image = controller.disk35(drive);
        result.failures.push_back(
            "on-board 3.5-inch drive " + std::to_string(drive + 1) +
            ": " + image.lastError());
    }

    applySettingUpdates(settings, updates);
    if (!updates.empty()) (void)settings.save();
    return result;
}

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

    // Cards with bays but no keyspace of their own (the Liron): the same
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

bool StorageCoordinator::flushAll(const SlotBus& bus,
                                  std::string& error,
                                  std::vector<DeferredFlush>* deferred) const
{
    error.clear();
    bool allSaved = true;
    const auto recordFailure = [&](std::string message) {
        if (!error.empty()) error += "; ";
        error += std::move(message);
        allSaved = false;
    };

    const auto cards = topology(bus);
    for (auto* card : cards.diskIICards) {
        if (!card) continue;
        // Per drive: the card's folded result named drive 1's error for a
        // drive 2 that failed (bug hunt 2026-12-09).
        for (int d = 0; d < DiskIICard::kDriveCount; ++d)
            if (!card->flushDrive(d))
                recordFailure("Disk II slot " + std::to_string(card->getSlot()) +
                              " drive " + std::to_string(d + 1) + ": " +
                              card->getLastError(d));
    }
    for (auto* card : cards.blockCards) {
        if (card && !card->saveDirty()) {
            recordFailure("block device slot " +
                          std::to_string(card->getSlot()) + ": " +
                          card->getLastError());
        }
    }
    for (auto* card : cards.smartPortCards) {
        for (size_t bay = 0; bay < SmartPortCard::kMaxUnits; ++bay) {
            auto* unit = card->unit(bay);
            if (unit && !unit->saveDirty()) {
                recordFailure("SmartPort slot " +
                              std::to_string(card->getSlot()) + " bay " +
                              std::to_string(bay + 1) + ": " +
                              unit->lastError());
            }
        }
    }
    // Every OTHER mountable-media card — today the Liron, whose bays are
    // `Disk35Image`s that no branch above reaches. `topology()` only knows the
    // three historical card families, so a card outside them was flushed by
    // nothing at all: quit and profile-switch both destroyed its medium with
    // the session's writes still in RAM, and the remount read the untouched
    // file back. `genericMediaCard` is the same "cards with no keyspace of
    // their own" filter the settings path uses, so nothing is flushed twice.
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        auto* media = genericMediaCard(bus.peripheral(slot));
        if (!media) continue;
        for (int bay = 0; bay < media->bayCount(); ++bay) {
            const std::string label = "slot " + std::to_string(slot) +
                                      " bay " + std::to_string(bay + 1);
            // Two-phase when the caller asked for it AND the bay offers it:
            // capture here (a memcpy), write outside the lock. `flushAll`
            // runs on every quit, profile switch and slot rebuild with
            // `stateMutex` held, and a Liron bay is an 800 KB image plus two
            // fsyncs — the CPU worker and the paint thread both block behind
            // it (CLAUDE.md's standing rule).
            if (deferred) {
                DeferredFlush capture;
                std::string prepareError;
                if (media->prepareFlushBay(bay, capture.payload,
                                           prepareError)) {
                    if (capture.payload.valid) {
                        capture.slot  = slot;
                        capture.bay   = bay;
                        capture.label = label;
                        deferred->push_back(std::move(capture));
                    }
                    continue;
                }
                if (!prepareError.empty()) {
                    recordFailure(label + ": " + prepareError);
                    continue;
                }
                // Empty error = "this bay flushes inline" — fall through.
            }
            std::string err;
            if (!media->flushBay(bay, err)) {
                recordFailure(label + ": " +
                              (err.empty() ? std::string("write-back failed")
                                           : err));
            }
        }
    }
    return allSaved;
}

bool StorageCoordinator::commitDeferredFlushes(
    EmulationController& controller, std::vector<DeferredFlush>& deferred,
    std::string& error) const
{
    bool allSaved = true;
    for (auto& item : deferred) {
        if (!item.payload.valid) continue;
        // Commit the complete file without retaining a card alias: the bus
        // may be rebuilt while this runs. Notify only the captured mount.
        const uint64_t capturedLineage = item.payload.lineage;
        Disk35Image::PendingWriteBack pending = imagePayload(std::move(item.payload));
        std::string commitError, divertedTo;
        const bool saved = Disk35Image::commitWriteBack(std::move(pending), commitError, &divertedTo);
        if (saved && divertedTo.empty()) continue;
        // Phase 3: report diversion or restore dirty state under a fresh lock.
        {
            auto state = controller.lockState();
            auto* media = dynamic_cast<MountableMediaCard*>(
                state.memory().slotBus().peripheral(item.slot));
            if (media && saved) media->noteFlushBayDiversion(item.bay, capturedLineage, divertedTo);
            else if (media) media->restoreFlushBayDirty(item.bay, capturedLineage);
        }
        if (saved) continue;
        if (!error.empty()) error += "; ";
        error += item.label + ": " +
                 (commitError.empty() ? std::string("write-back failed")
                                      : commitError);
        allSaved = false;
    }
    deferred.clear();
    return allSaved;
}

SmartPort_ImGui::CardSnapshot
StorageCoordinator::captureSmartPortPanel(
    EmulationController& controller) const
{
    SmartPort_ImGui::CardSnapshot snapshot;
    auto state = controller.lockState();
    auto& bus = state.memory().slotBus();
    const auto* card = smartPortAt(bus);
    if (!card) return snapshot;

    snapshot.plugged = true;
    snapshot.slot = card->getSlot();
    snapshot.unitCount = card->unitCount();
    snapshot.superDrive = card->isSuperDriveMode(); snapshot.iicRom255 = state.memory().isIIcRom255();
    static_assert(SmartPort_ImGui::kMaxUnits == SmartPortCard::kMaxUnits, "the panel mirrors the card's bays");
    for (std::size_t unitIndex = 0;
         unitIndex < snapshot.units.size(); ++unitIndex) {
        const SmartPortUnit* unit = card->unit(unitIndex);
        auto& unitSnapshot = snapshot.units[unitIndex];
        if (!unit) continue;
        unitSnapshot.kind = std::string(unit->kindKey());
        unitSnapshot.kindLabel = std::string(unit->kindLabel());
        unitSnapshot.path = unit->path();
        unitSnapshot.lastError = unit->lastError();
        unitSnapshot.blockCount = unit->blockCount();
        unitSnapshot.loaded = unit->isLoaded();
        unitSnapshot.writeProtected = unit->isWriteProtected();
        unitSnapshot.fileWriteProtected = unit->isFileWriteProtected();
        unitSnapshot.writeBackEnabled = unit->isWriteBackEnabled();
        if (auto* b = unit->blockBacking()) {
            unitSnapshot.hostFolder = b->isSynthVolume();
            if (unitSnapshot.hostFolder) unitSnapshot.writeBackEnabled = b->folderSync();
            unitSnapshot.persistenceState = b->persistenceState();
            unitSnapshot.persistenceError = b->persistenceError();
        }
    }
    return snapshot;
}

StorageCoordinator::PanelCommandStatus
StorageCoordinator::applySmartPortPanel(
    EmulationController& controller, Settings& settings, int slot,
    const SmartPort_ImGui::Result& command) const
{
    PanelCommandStatus status;
    std::vector<SettingUpdate> settingUpdates;
    const std::string slotKey = "smartport_slot" + std::to_string(slot);

    // Mounts are collected under the lock and performed after it: an HDV is up
    // to 32 MiB and this panel runs every frame with the CPU worker live, so
    // reading the image inline froze the machine and the window together.
    struct PendingMount {
        std::size_t    unitIndex = 0;
        SmartPortUnit* unit      = nullptr;
        std::string    path;
        std::string    base;
    };
    std::vector<PendingMount> pendingMounts;
    std::vector<std::size_t>  pendingEjects;
    // Set by anything that changes what is IN a bay — a type swap, a clear,
    // an eject. The rewind ring cannot span a media change (CLAUDE.md, and
    // `invalidateRewindForMediaChange` above): SmartPortCard/SmartPortUnit
    // have no media-identity check on snapshot restore, so a frame captured
    // before the swap would put the old unit's primed 512-byte write block
    // back on top of whatever is in the bay now. This panel changed media
    // three ways and cleared nothing (bug hunt 4 #8). Mounts do NOT set it —
    // `pom2::mountSmartPortUnit` clears the ring itself now.
    bool mediaChanged = false;

    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        auto* card = smartPortAt(bus, slot);
        if (!card) return status;

        // The unit count (2/4/6/8) — A2retroNET's `number=`. Persisted per
        // slot; the guest sees the change at its next SmartPort STATUS.
        if (command.setUnitCount) {
            card->setUnitCount(command.setUnitCount);
            settingUpdates.push_back(
                {slotKey + "_units", std::to_string(card->unitCount()), false, false});
            status.message = "SmartPort: " + std::to_string(card->unitCount()) +
                             " units (ProDOS 8 2.4+ remaps units 2+ onto empty slots)";
            status.visibleSeconds = 4.0;
        }

        for (std::size_t unitIndex = 0;
             unitIndex < command.units.size(); ++unitIndex) {
            const auto& action = command.units[unitIndex];
            const std::string base = slotKey + "_unit" +
                                     std::to_string(unitIndex);
            const auto rememberString = [&](std::string key,
                                            std::string value) {
                settingUpdates.push_back(
                    {std::move(key), std::move(value), false, false});
            };
            const auto rememberBool = [&](std::string key, bool value) {
                settingUpdates.push_back(
                    {std::move(key), {}, value, true});
            };

            if (action.clearType || !action.setType.empty()) {
                // `setUnit` drops the outgoing unique_ptr, and the unit
                // destructor flushes with a DISCARDED result
                // (`(void)backing_.saveDirty()`), so a failed write-back took
                // the guest's only copy with it and the panel said "type =
                // hdv" (bug hunt 4 #3). Flush explicitly and refuse the swap
                // — the rule `mountSmartPortUnitAs` already follows.
                //
                // Inline under the lock, deliberately: it is the shape the
                // eject a dozen lines below has always had, this is a
                // once-per-click user action, and hoisting it out means
                // deferring the swap past the panel's own frame. A dirty bay
                // with write-back OFF is a guarded no-op, so the usual case
                // costs nothing.
                if (SmartPortUnit* outgoing = card->unit(unitIndex)) {
                    if (outgoing->hasUnsavedChanges() &&
                        !outgoing->saveDirty()) {
                        status.message = "SmartPort unit " +
                            std::to_string(unitIndex) +
                            ": unsaved changes could not be written (" +
                            outgoing->lastError() + ") — type unchanged";
                        status.visibleSeconds = 5.0;
                        continue;
                    }
                }
                if (action.clearType) {
                    card->setUnit(unitIndex, nullptr);
                    mediaChanged = true;
                    rememberString(base + "_type", "");
                    rememberString(base + "_path", "");
                    rememberBool(base + "_writeback", pom2::persistedWriteBack(pom2::mediaWritableByDefault()));    // writable by default
                    status.message = "SmartPort unit " +
                        std::to_string(unitIndex) + ": cleared";
                } else {
                    auto unit = makeSmartPortUnit(action.setType);
                    if (unit) {
                        card->setUnit(unitIndex, std::move(unit));
                        mediaChanged = true;
                        rememberString(base + "_type", action.setType);
                        rememberString(base + "_path", "");
                        rememberBool(base + "_writeback", pom2::persistedWriteBack(pom2::mediaWritableByDefault()));    // writable by default
                        status.message = "SmartPort unit " +
                            std::to_string(unitIndex) + ": type = " +
                            action.setType;
                    } else {
                        status.message = "SmartPort unit " +
                            std::to_string(unitIndex) + ": unknown type '" +
                            action.setType + "'";
                    }
                }
                status.visibleSeconds = 3.0;
                continue;
            }

            SmartPortUnit* unit = card->unit(unitIndex);
            if (!unit) continue;

            if (action.writeBackChanged) {
                unit->setWriteBackEnabled(action.writeBackOn);
                rememberBool(base + "_writeback", pom2::persistedWriteBack(action.writeBackOn));
                status.message = "SmartPort unit " +
                    std::to_string(unitIndex) + ": write-back " +
                    (action.writeBackOn ? "ON" : "OFF");
                status.visibleSeconds = 3.0;
            }
            if (!action.mountPath.empty()) {
                // Deferred, not mounted here: mountSmartPortUnit takes
                // stateMutex itself for phase 2, and stateMutex is
                // non-recursive — doing it inside this scope would deadlock.
                pendingMounts.push_back(
                    {unitIndex, unit, action.mountPath, base});
            }
            if (action.eject) {
                // Deferred, like the mounts below: `unit->eject()` writes the
                // whole image back — 155 ms of stateMutex for a dirty 32 MiB
                // HDV unit, the CPU worker and the paint thread both stopped
                // (CLAUDE.md). `ejectMediaBay` is the three-phase form of the
                // same operation (2 ms under the lock, measured on the same
                // image) and it re-resolves the card by slot, so it is safe
                // to run once this critical section has been released. It
                // persists `_path`/`_type`/`_writeback` itself and clears the
                // rewind ring, so nothing is remembered here.
                pendingEjects.push_back(unitIndex);
            }
        }
    }

    // Outside the scope above, and before the mounts, because the state lock
    // is non-recursive: a type swap or an eject just changed what is in a bay.
    if (mediaChanged) invalidateRewindForMediaChange(controller);

    // The deferred ejects, with no lock held. Same non-recursive-lock reason
    // as the mounts below.
    for (std::size_t unitIndex : pendingEjects) {
        const auto ejected = ejectMediaBay(controller, settings, slot,
                                           static_cast<int>(unitIndex));
        status.message = "SmartPort unit " + std::to_string(unitIndex) +
            (ejected.ok ? ": ejected" : ": eject failed: " + ejected.error);
        status.visibleSeconds = 4.0;
    }

    // Two phases, both outside the scope above: the read runs with no lock
    // held, the swap takes stateMutex on its own. The unit pointers stay valid
    // across the gap because the unit table is UI-thread-confined and this is
    // the UI thread (same contract as pom2::mountDiskII — MediaMount.h).
    for (auto& mount : pendingMounts) {
        std::string mountError;
        // The outgoing save first, unlocked, like every other mount: the adopt
        // below did it under stateMutex (76 ms, 32 MiB HDV; bug hunt 2026-11-01).
        if (!flushOutgoingBay(controller, slot, int(mount.unitIndex), mountError)) {
            status.message = "SmartPort unit " + std::to_string(mount.unitIndex) +
                             ": mount refused: " + mountError;
            status.visibleSeconds = 5.0;
            continue;
        }
        if (mountSmartPortUnit(controller, *mount.unit, mount.path,
                               mountError)) {
            appendStringSetting(settingUpdates, mount.base + "_path",
                                mount.path);
            status.message = "SmartPort unit " +
                std::to_string(mount.unitIndex) + ": mounted " + mount.path;
        } else {
            status.message = "SmartPort unit " +
                std::to_string(mount.unitIndex) + ": mount failed: " +
                mountError;
        }
        status.visibleSeconds = 4.0;
    }

    // Settings storage is deliberately outside the machine critical section.
    for (const auto& update : settingUpdates) {
        if (update.isBool)
            settings.setBool(update.key, update.boolValue);
        else
            settings.setString(update.key, update.stringValue);
    }
    if (!settingUpdates.empty()) settings.save();
    return status;
}

} // namespace pom2
