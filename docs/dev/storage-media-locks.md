# Mounted-media claims and lock files

How POM2 knows an image file is in a drive, in this process or another, and why
neither end of a claim runs under `stateMutex`.

Files: `src/MediaFileLock.h`, `src/MediaAutosave.h`, `src/MediaMount.{h,cpp}`,
`src/Block512Backing.cpp` · who asks: [storage-media-source.md](storage-media-source.md)

## Two locks, one folder

Folder: `/tmp/pom2-media-locks-<uid>`, Windows `%TEMP%\pom2-media-locks`: the user's own,
on the local temporary file system. Never beside the image, and never the image itself,
which a commit replaces by a rename. One file per mounted path, named by a hash of it.

| | Claim (`MountedMediaFileHold`) | Save (`MediaCommitLock`, `commit-<hash>.lock`) |
|---|---|---|
| Held | for the mount's life | for one commit: the check that the image is still the file the mount knows, the write and the stamp are one step for every POM2 on the computer |
| Kind | shared `flock` (Windows: the file open with share read/write); a tester asks for an exclusive one without waiting | exclusive; waits for another process's save at most `kWait` (10 s), then saves without it and says so |
| Who | every medium claims the file it was read from: `DiskImage`, `Disk35Image`, `Block512Backing`, so the libretro core and `pom2_headless` too | floppy and hard-disk commits |

**Lock order.** Inside one process the commit lock is the FIRST lock a commit takes: a
hard disk's commit takes it and then the commit-order mutex (through `mediaFileIsOurs`),
and a floppy's (`commitMediaInOrder`) does the same. Reversed, one image in a floppy drive
and a hard-disk bay makes the two commits wait for each other for the whole 10 s, and the
floppy then writes without the lock (`media_file_lock`, `testCommitLockOrder`). It makes a
removed lock folder again, once, as a mount's claim does
(`testCommitLockAfterFolderRemoved`, which says it was not exercised when the user's lock
folder is not empty).

The registry is per process; the operating-system lock is what a second window on the same
user data folder tests when its own table says no. The system drops a lock with its
process, so a crash leaves nothing to clean, and the last holder removes the file.

**Best effort.** No lock folder, a full disk or a file system without `flock` leave the
claim to its own process; nothing refuses a mount or a save. Blind spots, named in the
header:

- `/tmp` on NFS: Linux emulates `flock` with per-process byte-range locks there, which any
  close of the file drops, and a read-only tester cannot take an exclusive one (it always
  answers "not held");
- an older POM2 takes no lock and tests none;
- on Windows, two launches with different `%TEMP%` (another user, a service, a shell that
  set TEMP).

The key is the path's text made absolute, no `stat`; the tester also tries the canonical
form. Pinned: `media_file_lock` (a second process holds, releases, and is killed).

## Keeping the lock files alive

A mount lasts for days and a lock file is never written. macOS's `tmp_cleaner` (macOS 14
and later, daily at 00:00; `/usr/libexec/tmp_cleaner` read on macOS 15.8) deletes under
`/tmp` any file whose atime, mtime and ctime are all older than three days, open or
locked, and any empty folder as old. systemd-tmpfiles skips an entry someone holds a BSD
lock on (tmpfiles.d(5), "Age"), so Linux's default cleaner leaves a held file alone.

`refreshMountedMediaFiles` (`MediaAutosave.h`) sets each held lock file's times to now and
makes a removed one again, at most once an hour, from the desktop's frame loop
(`main.cpp`, between two frames, no lock held) and the libretro core's `retro_run`. A claim
whose folder has gone makes it again at its acquire; a folder that cannot be had is asked
for again at the next claim, not cached as dead, its loss logged each time and its return
too. Windows needs none of it (an open handle without FILE_SHARE_DELETE refuses the
delete). `pom2_headless` does not refresh.

## Never take or release a claim under `stateMutex`

Taking a claim opens a lock file and letting the last one go unlinks it: about 150 µs a
pair on an APFS laptop. So both ends follow the two-phase mount
([conventions](../conventions.md)).

**Taking.** Phase 1 takes the claim with the read: `Block512Backing::readImageFile` puts it
in the `PreparedImage` (`hold`); `DiskIICard::prepareDisk` and `mount35`'s staging get it
from the `loadFile` they run unlocked. Phase 2 only moves it in
(`MountedMediaFileHold::adopt`: swap phase 1's claim in, hand the outgoing medium's back to
the caller's `PreparedImage`, which dies after the lock). `Block512Backing::adoptImage` and
`Disk35Image::loadPrepared` keep phase 1's claim across their same-file re-read. Every
two-phase 3.5" does the same:

- a SmartPort unit: `mountDisk35` reads before the lock and hands the bytes to
  `SmartPort35Unit::adoptImage`, which passes the claim to `Disk35Image::loadPrepared`;
- a Liron bay: `LironCard::adoptBay` decides 3.5" or hard disk from phase 1's bytes (the
  extension, a 2IMG header's payload length, the size) as `looksLike35` decides from the
  file, and loads a 3.5" through `Disk35Image::loadPrepared`.

A claim is still TAKEN under the lock only beside a whole read of the image the lock
already pays for. The list in `MediaFileLock.h` is exact:

- re-inserting an image in its own drive (Disk II `installDisk`, `mount35` when phase 1
  skipped the read);
- the one-phase fallback after a refused adopt (`mountBay` in StorageCoordinator's bay and
  HDV mounts and in SessionMedia's reopen, `loadImage` in `mountSmartPortUnitAs` when phase
  1's read failed, MediaMount's fallback for a unit kind with no adopt, none today);
- the inline restores (settings, profile switch).

**Releasing.** A claim DROPPED under the lock (an eject, a medium replaced by a move, a card
torn down at a slot rebuild or profile switch, a guest's 3.5" EjectOn on the CPU worker) is
handed by the lock's deleter to the thread's `DeferMediaFileReleases`, which lets it go when
it ends. Every `StateAccess` carries one, **declared before its lock so it ends after it**.
The bare `stateMutex` scopes that move media or run the guest declare their own:
`MediaMount.cpp`'s phase 2 and inline fallback, `mount35`, `eject35`, the 3.5" write-back
completion, the worker loop's iteration, `tickFrame`, `runToCycle`, Step Back and Run Back
(a replay can eject a clean 3.5"), and the profile switch's step 8.

The same deferral carries the buffer of a block image dropped under the lock
(`Block512Backing::eject`, an adopt, `loadFromBytes`, the destructor):
`DeferMediaFileReleases::retireImage` frees it after the lock. The in-process table forgets
the claim at the drop itself; only the lock file outlives it, by the rest of the lock scope.
With no deferral alive a release is immediate.

Pinned: `media_file_lock` (the move, the deferral, its hand-over and nesting; on POSIX, a
file and its folder removed under a holder and the refresh), `two_phase_block_mount` and
`smartport_card_smoke` (phase 1's claim moved in, the outgoing one handed back),
`liron_chain` (a Liron bay's two-phase mount, both kinds).
