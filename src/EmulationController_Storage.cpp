// POM2 — GPL-3.0-or-later
#include "EmulationController.h"
#include "Block512Backing.h"
#include "SlotBus.h"
#include "BlockWriteBackExecutor.h"
#include "Disk35Image.h"
#include "Logger.h"
#include "MountableMediaCard.h"
#include "Sony35Drive.h"

namespace {
/// A card that streams a block byte by byte into its image (the `hdv`
/// card's $C0n2 loop: ~7,700 cycles a block, across the 4096-cycle chunks)
/// would be captured half new, half old: the timed poll waits for the block
/// to end (bug hunt 2026-12-09) — a WRITE only: one stray read of the data
/// register held the autosave off until the next block (2026-12-10). A
/// forced sync does not wait.
bool midBlock(SlotPeripheral* card, size_t bay)
{
    auto* media = dynamic_cast<pom2::MountableMediaCard*>(card);
    return media && media->writeInFlight(static_cast<int>(bay));
}

void pollBlocks(Memory& memory)
{
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot)
        if (auto* card = memory.slotBus().peripheral(slot)) {
            const auto backings = card->blockBackings();
            for (size_t bay = 0; bay < backings.size(); ++bay)
                if (auto* backing = backings[bay]) {
                    backing->setWriteBackExecutor(pom2::blockWriteBackExecutor());
                    if (!midBlock(card, bay)) backing->pollWriteBack();
                }
        }
}
}  // namespace

template <class Fn>
void EmulationController::forEachFloppy(Memory& memory, Fn&& fn)
{
    // Slot 0 = the //c+ on-board Sony drives, which belong to no card.
    fn(0, 0, static_cast<pom2::AutosavedMedium&>(*image35Int));
    fn(0, 1, static_cast<pom2::AutosavedMedium&>(*image35Ext));
    fn(0, 2, static_cast<pom2::AutosavedMedium&>(*image35Ext2));
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        auto* card = memory.slotBus().peripheral(slot);
        if (!card) continue;
        const auto media = card->autosavedMedia();
        for (size_t bay = 0; bay < media.size(); ++bay)
            if (media[bay]) fn(slot, int(bay), *media[bay]);
    }
}

void EmulationController::pollBlockWriteBacks()
{
    auto state = lockState();
    pollBlocks(state.memory());
}

void EmulationController::pollMediaWriteBacks()
{
    auto state = lockState();
    pollBlocks(state.memory());
    if (rewindScrubbing()) return;
    forEachFloppy(state.memory(), [](int, int, pom2::AutosavedMedium& m) {
        (void)m.pollAutosave(pom2::mediaCommitExecutor(), false);
    });
}

std::vector<EmulationController::BlockPersistence>
EmulationController::blockPersistence()
{
    std::vector<BlockPersistence> result;
    auto state = lockState();
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        auto* card = state.memory().slotBus().peripheral(slot);
        if (!card) continue;
        const auto backings = card->blockBackings();
        for (size_t bay = 0; bay < backings.size(); ++bay) {
            auto* b = backings[bay];
            if (!b || !b->isLoaded()) continue;
            b->setWriteBackExecutor(pom2::blockWriteBackExecutor());
            if (!midBlock(card, bay)) b->pollWriteBack();
            result.push_back({slot, int(bay), b->path(), b->persistenceState(),
                              b->persistenceError(), b->hasUnsavedChanges()});
        }
    }
    return result;
}

std::vector<EmulationController::BlockPersistence>
EmulationController::floppyPersistence()
{
    std::vector<BlockPersistence> result;
    auto state = lockState();
    const bool scrubbing = rewindScrubbing();
    forEachFloppy(state.memory(),
        [&](int slot, int bay, pom2::AutosavedMedium& m) {
            if (!scrubbing) (void)m.pollAutosave(pom2::mediaCommitExecutor(), false);   // publish completions
            const auto p = m.persistence();
            if (p.loaded)
                result.push_back({slot, bay, p.path, p.state, p.error, p.pending});
        });
    return result;
}

bool EmulationController::syncBlockMedia(std::string& error)
{
    struct Wait {
        std::string path;
        std::shared_ptr<pom2::Block512Backing::WriteBackOperation> future;
    };
    std::vector<Wait> writes;
    error.clear();
    auto fail = [&](const std::string& message) {
        if (!error.empty()) error += "; ";
        error += message;
    };
    {
        auto state = lockState();
        for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
            auto* card = state.memory().slotBus().peripheral(slot);
            if (!card) continue;
            for (auto* b : card->blockBackings()) {
                if (!b || !b->isLoaded() || b->isSynthVolume()) continue;
                if (b->hasUnsavedChanges() && !b->isWriteBackEnabled()) {
                    fail(b->path() + ": persistence disabled");
                    continue;
                }
                // As a floppy's: the writes are on disk, but not in the file
                // the caller is about to read.
                if (!b->divertedFrom().empty())
                    fail(b->divertedFrom() + ": " + pom2::describeDiversion(b->path()));
                b->setWriteBackExecutor(pom2::blockWriteBackExecutor());
                auto future = b->pollWriteBack(true);
                if (future) writes.push_back({b->path(), std::move(future)});
                else if (!b->persistenceError().empty()) fail(b->path() + ": " + b->persistenceError());
            }
        }
    }
    // No borrowed card pointers cross this boundary: eject, mount and profile
    // switching may proceed while the immutable payloads are committed.
    for (auto& write : writes) {
        const auto result = write.future->wait();
        if (!result.ok) fail(write.path + ": " + result.error);
    }
    pollBlockWriteBacks(); // publish completion; later guest writes stay pending
    return error.empty();
}

bool EmulationController::syncFloppyMedia(std::string& error)
{
    struct Wait {
        std::string path;
        std::shared_ptr<pom2::MediaCommitOperation> op;
    };
    std::vector<Wait> writes;
    error.clear();
    auto fail = [&](const std::string& message) {
        if (!error.empty()) error += "; ";
        error += message;
    };
    {
        auto state = lockState();
        if (rewindScrubbing()) {
            error = "a rewind scrub owns the machine; floppy media not synced";
            return false;
        }
        forEachFloppy(state.memory(),
            [&](int, int, pom2::AutosavedMedium& m) {
                auto op = m.pollAutosave(pom2::mediaCommitExecutor(), true);
                const auto p = m.persistence();
                if (!p.loaded) return;
                if (op) writes.push_back({p.path, std::move(op)});
                else if (p.state == "disabled")
                    fail(p.path + ": persistence disabled");
                else if (!p.error.empty())
                    fail(p.path + ": " + p.error);
            });
    }
    // Same shape as the block sync: the payloads are immutable captures, so
    // the machine keeps running while they are committed.
    for (auto& write : writes) {
        const auto result = write.op->wait();
        if (!result.ok) fail(write.path + ": " + result.error);
        // The writes are on disk, but NOT in the file the caller is about to
        // read: a sync that reported success here would be a lie.
        else if (!result.divertedTo.empty())
            fail(write.path + ": " + pom2::describeDiversion(result.divertedTo));
    }
    {
        auto state = lockState();   // publish completion (retire dirty flags)
        forEachFloppy(state.memory(), [](int, int, pom2::AutosavedMedium& m) {
            (void)m.pollAutosave(pom2::mediaCommitExecutor(), false);
        });
    }
    return error.empty();
}

bool EmulationController::eject35(int idx) { return eject35Round(idx, 0, 0); }

bool EmulationController::eject35Round(int idx, int round, uint64_t expectMount)
{
    if (idx < 0 || idx >= kSony35Drives) return false;

    // Two-phase, for the reason in MediaMount.h and mount35 above: an 800 KB
    // rewrite plus two fsyncs under `stateMtx` freezes the CPU worker and the
    // UI thread together. Phase 1 lifts the payload out (a memcpy), phase 2
    // writes it with the lock released, phase 3 drops the medium.
    pom2::Disk35Image::PendingWriteBack pending;
    uint64_t pendingMount = 0;   // the mount, not the path (a same-file remount)
    for (;;) {
        {
            std::lock_guard<pom2::StateMutex> lk(stateMtx);
            pom2::Disk35Image* image = &disk35(idx);
            pom2::Sony35Drive* drive = &sony35(idx);
            if (!image) return false;
            if (!image->isLoaded()) return true;  // already empty — no-op
            // A restarted round: the disk it was ejecting is gone and another
            // was mounted meanwhile — that one is not this call's to eject.
            if (round > 0 && image->mountId() != expectMount) return true;
            // A firmware eject already holds this medium's writes in the
            // queue. Taking the (now clean) medium out from under it would
            // leave that commit nothing to hand the writes back to if it
            // fails — the only copy, gone. Let it finish first, unlocked:
            // its completion takes `stateMtx`.
            if (!drive || !drive->isEjectPending()) {
                pending     = image->takeWriteBack();
                // The image's mount, not the capture's: a clean medium
                // yields an invalid capture, and phase 3 still has to
                // recognise it as the disk it was asked to eject — by
                // mount, as StorageCoordinator does (bug hunt 2026-11-07).
                pendingMount = image->mountId();
                // The capture left the medium clean: a guest EjectOn during
                // phase 2 would drop it on the spot, and a failing commit
                // below would then have nothing to hand the writes back to.
                // Reserve the drive so such a strobe is held until phase 3
                // decides (Sony35Drive::reserveHostEject) — the Disk II's
                // `ejecting_` and the block bays' detach reservation guard
                // the same window.
                if (drive) drive->reserveHostEject();
                break;
            }
        }
        writeBackQueue_.drain();
    }

    // Phase 2, unlocked. Nothing may leave the drive reserved: a throw out
    // of the commit — or out of the test seam, hence inside the try too — is
    // a failed commit (the write-back queue treats it the same way), and
    // phase 3 below always releases the reservation.
    std::string error;
    bool committed = true;
    try {
        if (eject35CommitHook_) eject35CommitHook_();
        committed = !pending.valid ||
                    pom2::Disk35Image::commitWriteBack(std::move(pending), error);
    } catch (const std::exception& e) {
        committed = false; error = std::string("write-back threw: ") + e.what();
    } catch (...) {
        committed = false; error = "write-back threw";
    }

    // The ejected disk's claim on its file is released after the lock.
    pom2::DeferMediaFileReleases deferredReleases;
    std::unique_lock<pom2::StateMutex> lk(stateMtx);
    pom2::Disk35Image* image = &disk35(idx);
    pom2::Sony35Drive* drive = &sony35(idx);
    // First, before any return: the guest's EjectOn is no longer held.
    const bool guestEjectHeld = drive && drive->releaseHostEject();
    if (!image) return false;
    if (!committed) {
        // Refuse the eject and hand the writes back, so the user can fix the
        // cause and retry — the pre-split behaviour. Only if the SAME medium
        // is still in the bay: a mount that landed while phase 2 ran unlocked
        // owns the drive now, and re-dirtying it would write this disk's
        // blocks into that one's file. The reservation kept a guest EjectOn
        // from removing it meanwhile; that eject is refused too, as a
        // sinkless EjectOn whose save fails is (Sony35Drive.cpp, reg 7).
        if (image->isLoaded() && image->mountId() == pendingMount)
            image->restoreDirty();
        pom2::log().warn("Sony35", "3.5\" eject refused: " + error +
            (guestEjectHeld ? " (the guest's own eject, strobed meanwhile, "
                              "is refused with it: the disk stays in)" : ""));
        return false;
    }
    // On success the host eject below takes the disk out, which is also
    // what a held guest EjectOn asked for.
    (void)guestEjectHeld;
    if (!image->isLoaded()) return true;          // ejected under us — done
    // A mount that landed while phase 2 ran unlocked owns the bay now; the
    // disk this call was asked to eject is already gone. Leave the new one.
    if (image->mountId() != pendingMount) return true;
    // The guest may have written AND strobed its own eject during phase 2:
    // the firmware capture then holds those writes in the queue and left the
    // medium clean, so the late capture below finds nothing and `eject()`
    // would drop the only place a FAILED queued commit could hand them back
    // to. Phase 1 waits for exactly this; phase 3 must too (bug hunt
    // 2026-10-16). Drain unlocked, then start over: the completion has
    // either ejected the disk (→ no-op) or put it back loaded and dirty.
    if (drive && drive->isEjectPending()) {
        lk.unlock();
        writeBackQueue_.drain();
        return eject35Round(idx, round, expectMount);
    }
    // The CPU kept running through phase 2, and a block ProDOS wrote during
    // the commit re-dirtied the medium AFTER the capture — `eject()` would
    // discard it silently and report success. Same defect the slot-card
    // bays closed on 2026-09-02 (`ejectBay` saves inline first); this
    // on-board sibling never got it (bug hunt 2026-10-06). Capture again:
    // normally nothing is owed and this is a no-op. When something is, the
    // capture is the WHOLE image (800 KB + fsync, Disk35Image.cpp: "the
    // payload is the whole image either way"), not one block's worth as
    // this said — so it does not go to the file under the lock (bug hunt
    // 2026-12-03: the CPU worker and the window froze for the commit, and
    // for whatever floppy commit was ahead of it in the media order). Start
    // over instead: phase 1 captures it, phase 2 writes it unlocked. The
    // reservation was released above; between the two locks a guest eject
    // goes through the write-back queue, which phase 1 waits for.
    // A guest that writes during EVERY pass would never let this end, so
    // after two restarts the commit is paid inline, as before.
    // The test is a REAL capture, not the dirty flag: a medium that cannot
    // be written (write-back off, a protected file, a detached session
    // disk) stays dirty with nothing to capture, and would restart for
    // nothing. The next round only ejects the SAME mount (expectMount): a
    // disk mounted between the two locks owns the bay.
    auto late = image->takeWriteBack();
    if (late.valid && round < 2) {
        image->restoreDirty();                 // hand it back for phase 1
        lk.unlock();
        return eject35Round(idx, round + 1, pendingMount);
    }
    // On failure the medium stays loaded and dirty, like the branch above.
    if (late.valid) {
        std::string lateError;
        if (!pom2::Disk35Image::commitWriteBack(std::move(late), lateError)) {
            image->restoreDirty();
            pom2::log().warn("Sony35", "3.5\" eject refused: " + lateError);
            return false;
        }
    }
    image->eject();
    if (drive) {
        drive->notifyMediaChange();
        // Mechanical click on user-initiated eject — pairs with
        // the click emitted by `mount35` above.
        drive->emitInsertClick(false);
    }
    return true;
}

// The destructor's last word on the //c+ 3.5" disks, after the media worker
// was drained: what could not be saved goes to a rescue copy (MediaRescue.h).
// COLLECTED first — an autosave that landed during the drain leaves the disk
// "dirty" until its result is collected, and a disk that WAS saved got a
// `.guest-` copy, an error line and a notice at the next launch (bug hunt
// 2026-12-03; Block512Backing::rescueUnsaved has always collected first).
// A poll may also start the capture of a disk gone quiet meanwhile: drained
// and collected too, so nothing is still in flight when the images die.
void EmulationController::rescueOnboardDisk35()
{
    const auto images = {image35Int.get(), image35Ext.get(), image35Ext2.get()};
    // Forced: what is dirty is captured NOW, so the collecting poll after the
    // drain has nothing left to START (an unforced poll starts a capture when
    // the quiet second runs out, and one started by the last poll was neither
    // drained nor collected: a rescue copy beside a commit still in flight).
    for (auto* image : images)
        if (image) (void)image->pollAutosave(pom2::mediaCommitExecutor(), true);
    pom2::drainMediaCommits();
    for (auto* image : images)
        if (image) (void)image->pollAutosave(pom2::mediaCommitExecutor(), false);
    pom2::drainMediaCommits();
    for (auto* image : images)
        if (image) (void)image->rescueUnsaved("Disk35");
}

void EmulationController::rescueUnsavedMedia()
{
    if (getMode() != Mode::Stopped) {
        pom2::log().error("Storage", "rescueUnsavedMedia called with the CPU worker running");
        return;
    }
    pom2::drainMediaCommits();
    {
        auto st = lockState();
        for (int slot = 0; slot < SlotBus::kSlotCount; ++slot)
            if (auto* card = st.memory().slotBus().peripheral(slot)) card->rescueUnsavedMedia();
    }
    rescueOnboardDisk35();
}
