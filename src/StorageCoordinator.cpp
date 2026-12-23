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
#include "MediaWritePolicy.h"
#include "MediaNotch.h"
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
#include "SmartPortUnit.h"
#include "Sony35Drive.h"
#include "Utf8Path.h"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <utility>

namespace pom2 {

using namespace storage_detail;

namespace {

// A failed eject commit leaves the medium mounted: a host-folder volume
// adopts the stamp its partial decode published (STORAGE-014 #2).
void adoptFolderStamp(SlotPeripheral* card, const std::string& folder,
                      std::filesystem::file_time_type stamp)
{
    if (card && !folder.empty())
        for (Block512Backing* b : card->blockBackings()) if (b) b->adoptFolderStamp(folder, stamp);
}

/// A bay's whole-file flush as the image's commit payload, capture order kept.
Disk35Image::PendingWriteBack imagePayload(MountableMediaCard::PendingBayFlush&& f)
{
    return {true, std::move(f.path), std::move(f.bytes), f.seq, f.lineage, {}, std::move(f.bitstream), f.mounted};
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

/// A loaded 3.5" disk in a card bay: the SmartPort card's 3.5" unit
/// (`typeKey` "35") or a Liron bay holding a `Disk35Image` (label "UniDisk
/// 3.5 …"). What decides whether a bay command plays the 3.5" click.
bool bayHolds35(const MediaBayInfo& info)
{
    return info.loaded && (info.typeKey == "35" ||
                           info.kindLabel.find("3.5") != std::string::npos);
}

} // namespace

/// Save the outgoing medium before its replacement, with no state lock held.
/// Capture is locked; commit is unlocked; failure restores dirty state and
/// refuses the mount. This keeps whole-file writes/fsyncs out of adoptBay's
/// locked phase (a dirty 32 MiB HDV previously held it for 179 ms).
/// Optional capturedMount names the medium observed with the payload, so
/// callers can refuse to replace a newcomer after the unlocked work.
bool storage_detail::flushOutgoingBay(
    EmulationController& controller, int slot, int bay, std::string& error,
    std::string* notice, MediaBayInfo* capturedMount)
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
        if (!media || bay < 0 || bay >= media->bayLimit()) return true;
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
    if (Block512Backing::commitWriteBack(std::move(pending), commitError, &stamp, notice)) {
        // The files this save wrote are its own: a guest write made while it
        // ran is saved again at the mount, and must not find them "edited on
        // the host" (ejectMediaBay, STORAGE-014).
        if (!folder.empty()) {
            auto state = controller.lockState();
            adoptFolderStamp(state.memory().slotBus().peripheral(slot), folder, stamp);
        }
        return true;
    }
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
    saveSettingUpdates(settings, updates);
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
    saveSettingUpdates(settings, updates);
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
    saveSettingUpdates(settings, updates);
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
    saveSettingUpdates(settings, updates);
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
    //
    // Repeated when the guest writes to the SAME folder's volume during the
    // unlocked save: `bytes` would be older than what it just wrote, and its
    // next save of that file would go to `.pom2-conflicts` (2026-12-23). A
    // guest that writes through every round is refused, its volume mounted.
    std::string outgoingFolder;   // the bay's folder, as the backing spells it
    bool sameFolder = false;
    for (int round = 0;; ++round) {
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
            outgoingFolder = media->bayInfo(bay).hostFolder;
            twoPhase = media->prepareEjectBay(bay, pending, prepareError);
            if (!twoPhase && !prepareError.empty())
                return commandError(prepareError);
        }
        sameFolder = !hostFolder.empty() && !outgoingFolder.empty() &&
                     Block512Backing::sameFile(outgoingFolder, hostFolder);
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
            const bool sameFolderDirty = pending.synth && sameFolder;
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
            if (!folder.empty()) {   // as flushOutgoingBay: our own save is no host edit
                auto state = controller.lockState();
                adoptFolderStamp(state.memory().slotBus().peripheral(slot), folder, stamp);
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
        bool written = false;   // since the save above took its copy
        if (sameFolder && peripheral)
            for (const Block512Backing* b : peripheral->blockBackings())
                written |= b && b->hostFolder() == outgoingFolder && b->hasUnsavedChanges() &&
                           b->keepsWrites() && !b->isMediumLocked();
        if (written) {
            if (round < 3) continue;   // unlocks; saved and re-read above
            return commandError("the Apple II is still writing to this folder; "
                                "mount it again when it has finished");
        }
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
    break;
    }
    // The bay holds different media now — see invalidateRewindForMediaChange.
    invalidateRewindForMediaChange(controller);
    saveSettingUpdates(settings, updates);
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
        if (bay < 0 || bay >= media->bayLimit())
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
    if (!m || bay >= m->bayLimit()) break;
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
        if (bay < 0 || bay >= media->bayLimit())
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
    saveSettingUpdates(settings, updates);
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
        if (bay < 0 || bay >= media->bayLimit())
            return commandError("invalid media bay " +
                                std::to_string(bay + 1));
        media->setBayWriteBack(bay, enabled);
        noteFolderSync(*peripheral, media->bayInfo(bay).path, settings);   // _HdvBays.cpp
        (void)appendMediaBaySettingUpdates(
            updates, *peripheral, slot, bay,
            autoHdvSlot_, autoSmartPortSlot_);
        result.ok = true;
    }
    saveSettingUpdates(settings, updates);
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
        if (bay < 0 || bay >= media->bayLimit())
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
        if (!folder.empty()) {   // as flushOutgoingBay: our own save is no host edit
            auto state = controller.lockState();
            adoptFolderStamp(state.memory().slotBus().peripheral(slot), folder, stamp);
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
        if (bay < 0 || bay >= media->bayLimit())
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
    saveSettingUpdates(settings, updates);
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
            for (int bay = 0; bay < media->bayLimit(); ++bay) {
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
            // bayLimit(), as phase 1: a disk in a unit past the count was
            // saved, then left mounted with no failure reported.
            if (!media || entry.bay >= media->bayLimit()) continue;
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
    // — "Eject all" undone by a restart, for the on-board 3.5" drives, the
    // ones that are not a slot card. Every other eject path here persists through the same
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

    saveSettingUpdates(settings, updates);
    return result;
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
    // Every OTHER mountable-media card — the Liron (whose bays are
    // `Disk35Image`s), the DAN ][ and the SCSI card — that no branch above reaches. `topology()` only knows the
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

} // namespace pom2
