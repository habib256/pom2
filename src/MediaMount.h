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

// Two-phase media mount — read the file unlocked, install it under the lock.
//
// The problem this exists to remove: `stateMutex` is taken by the CPU worker
// for every 4096-cycle chunk AND by the UI thread to paint every frame, so
// anything slow held inside it freezes the machine and the window together —
// including the button that would cancel it. Mounting a disk used to do all of
// its file I/O in there, because `DiskIICard::insertDisk(path)` reads, decodes
// and installs in one call and gave the caller no way to split it.
//
// Measured on a warm cache, so these are optimistic floors:
//     read of a 32 MB image            12.8 ms   (0.6 of a 20 ms PAL frame)
//     write of 4 MB + one fsync        30.1 ms   (1.5 frames; a commit does two)
//
// The shape here is the fix: phase 1 reads and decodes into a detached image
// with no lock held, phase 2 takes the lock only to swap the finished object
// in. Call sites become one line, which also keeps this out of MainWindow.cpp
// — the god-object the file-size ratchet is now holding still.
//
// One case deliberately keeps its cost: if the OUTGOING medium has unsaved
// changes, DiskIICard::installDisk still flushes it inline and still refuses
// the swap when that flush fails. Losing somebody's only copy of a disk to
// save a frame is not a trade worth making. Images are writable by default,
// subject to media protection; a clean outgoing medium needs no flush.

#ifndef POM2_MEDIA_MOUNT_H
#define POM2_MEDIA_MOUNT_H

#include <string>
#include <vector>
#include <cstdint>
#include <map>
#include <utility>

class DiskIICard;
class SlotBus;
class EmulationController;

namespace pom2 {
class ProDOSBlockCard;
class SmartPortUnit;
}

namespace pom2 {

/// A mounted image's physical location. Slot -1 is the //c+ Sony pair.
struct MountedImageLocation {
    int slot;
    int bay;
    std::string path;
    /// The image the user mounted, when `path` is the copy its saves moved to.
    std::string divertedFrom = {};
    const std::string& image() const { return divertedFrom.empty() ? path : divertedFrom; }
};
std::vector<MountedImageLocation> mountedImageLocations(EmulationController& ctrl);

/// Mount `path` into `card`'s `drive` (0 or 1) without holding `stateMutex`
/// across the file read.
///
/// `seekTrack0` re-seeks the head after a successful install, which is what
/// every "insert and boot" path wants; leave it false for a bare mount.
///
/// Returns false with `error` filled in — the image could not be read, or the
/// outgoing medium's write-back failed and the swap was refused.
///
/// A SUCCESSFUL mount clears the rewind ring, and so do the two block-device
/// helpers below. That is the "a rewind may never cross a media change" half
/// of CLAUDE.md's storage rule: `StorageCoordinator` had always cleared on its
/// own mounts and these raw helpers had not, so the AI control server, the
/// CLI and every GUI button that called them left the ring spanning the swap
/// (bug hunt 4 #7/#8). It happens in its own lock scope after the swap — the
/// state lock is non-recursive.
///
/// **Caller contract**: `card` must stay alive and plugged for the whole call.
/// The two phases take `stateMutex` separately, and a profile switch nulls and
/// destroys card pointers under that same lock — so this is safe only from the
/// UI thread, which is also the thread that swaps the SlotBus (CLAUDE.md's
/// "UI-thread-confined SlotBus topology reads"). A caller on any other thread
/// must drive `prepareDisk` / `installDisk` itself and re-check its card
/// pointer under the lock before installing; `AiControlServer::handleDiskInsert`
/// is the worked example.
bool mountDiskII(EmulationController& ctrl, DiskIICard& card, int drive,
                 const std::string& path, std::string& error,
                 bool seekTrack0 = false);

// The BACKING FILE for a blank diskette is made by `pom2::createDiskette`
// (NewDiskette.h; `DiskImage::createBlankFile` is the same writer) —
// it makes a file and needs none of the mount machinery here.

/// Mount `path` into `card`'s `drive` as a diskette that has NEVER BEEN
/// FORMATTED — no address fields anywhere, the medium an INIT has to
/// create rather than overwrite.
///
/// Not the same thing as mounting a zero-filled image: every loader
/// nibblizes on insert, so `mountDiskII` on a file of zeros gives a
/// perfectly formatted disk whose 560 sectors hold zeros and which RWTS
/// reads happily. This applies `DiskImage::eraseSurface()` between the two
/// phases — off `stateMutex`, like the decode it follows — so what lands
/// in the drive carries no flux at all.
///
/// The file stays the write-back target: once the guest formats the disk,
/// the tracks it wrote decode into `path` as an ordinary image. The
/// unformatted state itself is not persistable in a .dsk (the container
/// cannot say "no address field here"), so it lives from this call until
/// the guest formats.
///
/// Same caller contract as mountDiskII: UI thread only.
bool mountBlankDiskII(EmulationController& ctrl, DiskIICard& card, int drive,
                      const std::string& path, std::string& error,
                      bool seekTrack0 = false);

/// Accept an external build on an idle Disk II, without ejecting or seeking.
bool reloadDiskII(EmulationController& ctrl, DiskIICard& card, int drive, std::string& error);

/// Re-read the disk in `drive` as a DOS 3.3 (`prodos` false) or ProDOS
/// sector-order image, bypassing the content sniff (STORAGE-006: the Disk II
/// panel's "Sector order" choice, for an image the sniff got wrong). The
/// outgoing medium is saved first in its old order, as on any swap. Plain
/// 143 360-byte images only. Not persisted: the next mount sniffs again.
/// Same caller contract as mountDiskII: UI thread only.
bool remountDiskIIWithOrder(EmulationController& ctrl, DiskIICard& card, int drive,
                            bool prodos, std::string& error);

/// The same FILE, whatever the spelling: a relative and an absolute path, or
/// a symlink and its target, name one image (`std::filesystem::equivalent`).
/// A path that is not a file on disk — a synthesised host-folder volume's
/// label — compares as a string. Does a `stat`: keep it off `stateMutex`
/// unless the caller already does file I/O under it.
bool sameImageFile(const std::string& a, const std::string& b);

/// Every image path mounted anywhere on the machine, as each leaf reports it
/// (Disk II drives, every media bay, the //c+ on-board 3.5" drives). Takes
/// the state lock to copy the strings; compare them after, unlocked.
std::vector<std::string> mountedImagePaths(EmulationController& ctrl);

/// True, with `error` set, when `path` is already mounted in a drive or bay
/// other than the target, whose current medium is `targetPath` (empty = the
/// target is empty). Two mounted copies of one image each write their own
/// view of the disk back into the same file, which ends up a volume neither
/// copy ever held (bug hunt 2026-09-16). Also true for a file a mounted disk
/// saves into beside its image — a diverted mount's `.guest-…` copy, a
/// refused save's `.recovered.woz` (`pom2::heldMediaSideFiles`) — until that
/// disk is ejected, whatever the target — and for a file this process's ADT
/// server is serving to a real Apple II (Tools > ADTPro Server,
/// `pom2::mediaFileServed`, ServedMediaFiles.h) until it stops, the error
/// naming the server — and for one ANOTHER POM2 on this computer is serving
/// (`pom2::mediaFileServedElsewhere`, a lock file). The mount helpers below
/// call it; a caller that drives the two phases itself (the AI control
/// server) calls it before phase 1, and again once phase 1 holds the claim. Takes the state lock only to copy path strings, so it
/// is safe from any thread; the comparison runs unlocked.
bool imageMountedElsewhere(EmulationController& ctrl, const std::string& path,
                           const std::string& targetPath, std::string& error);

/// The same rule for a caller that addresses its target by slot: `slot < 0`
/// names an on-board //c+ 3.5" drive (`index` 0/1), otherwise `index` is the
/// Disk II drive or media bay whose current medium is the one being replaced.
/// Used by StorageCoordinator's own mount commands (bug hunt 2026-09-17).
bool imageMountedElsewhereAt(EmulationController& ctrl, int slot, int index,
                             const std::string& path, std::string& error);

/// One FOLDER, one bay — the same rule for a host directory served as a
/// synthesised ProDOS volume (bug hunt 2026-11-01 round 2, MED-1). Two bays
/// serving one tree each keep their own snapshot: after the first guest
/// write each flush sees the other's output as host-newer and copies it to
/// `.pom2-conflicts/` for ever, and two decodes interleave their writes.
/// True, with `error` set, when `folder` is already served by a bay other
/// than (`slot`, `bay`) — compared as a directory (`/work` and `/work/`, a
/// symlink and its target are one folder), never as the bay's label. Takes
/// the state lock only to copy strings; the `stat`s run unlocked.
bool hostFolderMountedElsewhereAt(EmulationController& ctrl, int slot, int bay,
                                  const std::string& folder, std::string& error);

/// The restore-time half of the same rule: after every persisted path has
/// been loaded inline, keep each image in the first drive or bay (slot
/// order) that holds it and eject it from the others, appending a line per
/// ejection to `warnings` when non-null. A file this process's ADT server
/// is serving (`pom2::mediaFileServed`) is ejected from every drive that
/// took it back. Not the //c+ on-board 3.5" drives (not on the bus): two
/// of them may still hold one image after a restore; a SERVED file they
/// refuse themselves (`EmulationController::mount35`).
/// Caller holds the state lock, or
/// owns a bus nothing else can reach yet. Does a `stat` per pair.
void dropDuplicateMounts(SlotBus& bus, std::vector<std::string>* warnings);

/// Mount `path` into a ProDOS block device (CFFA, the synthetic HDV card)
/// without holding `stateMutex` across the file read.
///
/// This is the big one: an HDV is up to 32 MiB, the largest single stall the
/// tree had. Measured warm-cache floor for the inline form, 12.8 ms — most of
/// a PAL frame, with the machine and the window both stopped.
///
/// Same caller contract as mountDiskII: UI thread only, because the two
/// phases take the lock separately and a profile switch destroys card
/// pointers under it.
bool mountBlockCard(EmulationController& ctrl, ProDOSBlockCard& card,
                    const std::string& path, std::string& error);

/// Same, for a SmartPort unit. Both unit kinds implement `adoptImage` (HDV:
/// its backing; 3.5": `Disk35Image::loadPrepared`); a kind without it
/// reports that with an empty error, and this falls back to the inline
/// `loadImage` rather than failing the mount.
bool mountSmartPortUnit(EmulationController& ctrl, SmartPortUnit& unit,
                        const std::string& path, std::string& error);

/// Phase 0 of a two-phase flush or eject, with NO lock held: the buffer the
/// locked capture (`MountableMediaCard::prepareEjectBay` →
/// `Block512Backing::takeWriteBack`) will fill, sized from the bay's
/// `MediaBayInfo::unsavedBlocks` plus some slack and TOUCHED here, so its
/// page faults happen while the machine runs. The capture into a fresh
/// vector — 30 MiB of it after a volume copy or a format of a 32 MiB HDV —
/// held `stateMutex` for 3-5 ms on a desktop and 33 ms on a CI virtual
/// machine, the memcpy itself a fraction of that (storage_lock_budget D,
/// 2026-11-01). Hand the result to phase 1 through
/// `PendingWriteBack::dirtyBytes`. Empty when the bay has nothing to write
/// or is not block-backed; a bay that dirtied more blocks meanwhile makes
/// the capture grow it, which is the old cost for the rare case.
std::vector<std::uint8_t> prefaultCaptureBuffer(EmulationController& ctrl,
                                                int slot, int bay);

/// The same for EVERY dirty block bay on the bus, keyed by (slot, bay) — for
/// `StorageCoordinator::ejectAllMedia`, whose phase 1 is one locked walk.
std::map<std::pair<int, int>, std::vector<std::uint8_t>>
prefaultCaptureBuffers(EmulationController& ctrl);

} // namespace pom2

#endif // POM2_MEDIA_MOUNT_H
