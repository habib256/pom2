# External change: an image another program rewrote while it was mounted

How a commit recognises its own file, where the guest's disk goes when the file
is a stranger's, and what happens when the file or its volume is gone.

Files: `src/MediaAutosave.h`, `src/DiskImage_WriteBack.cpp`, `src/Block512Backing.cpp`, `src/Block512Backing_WriteBack.cpp`, `src/StorageCoordinator_Diversions.cpp`, `src/MainWindow_Session.cpp`

Nothing is ever merged: a file POM2 does not recognise is left byte for byte,
and the guest's COMPLETE disk goes to a sibling,
`<stem>.guest-<YYYYMMDD-HHMMSS><ext>`, for that commit and every later one of
the mount. The mount is then **diverted**.

The policy is Casso's (`ExternalChangePolicy.cpp` @ 2d899adf, grade D); the
mechanism is POM2's: no directory watcher, the check is made at the one moment
it matters.

## Is the file ours? (`MediaFileStamp`)

`commitMediaInOrder` takes a stamp (size, modification time, FNV-1a of the
bytes) recorded at mount and compares it with the file before writing. The file
must be what the mount read **or** what a commit of this process left there
(kept per path, so two drives holding one image do not take each other for
strangers).

- A different size rules out a match.
- When a content hash is available it is checked even if the date still matches:
  this detects a same-size restore that preserves the date, and accepts a
  `touch` on identical bytes.
- VSDrive's metadata-only stamps compare size and date after its individual
  in-place block writes.
- A 3.5" image is stamped by contents only: its bytes may come from phase 1 of a
  two-phase mount, and no stat belongs under the machine lock.

## Floppies: the diverted mount

- A sector image captures all 35 tracks for the copy
  (`PendingWriteBack::surface`), because the file may no longer serve as the
  base.
- The commit succeeds (`MediaCommitResult::divertedTo`), the medium reports state
  `diverted` with the sibling in `error`, the panels say `(saved to a copy)`, and
  `syncFloppyMedia` **fails** with that sentence: the writes are on disk, but not
  in the file the caller is about to read.

**A remount opens the sibling** (a Slot Config Apply, a machine switch, the next
launch, a session's reopen): a Disk II or //c+ drive through `persistedPath()`, a
SmartPort or Liron unit through `MediaBayInfo::divertedTo` / `remountPath()`.
Those units are rebuilt from their bay keys (`smartport_slotN_unitK_path`,
`media_slotN_bayK_path`), which every key write of the bay and
`persistDivertedBayPaths` (Apply after its flush, a machine switch, the quit)
point at the sibling.

**The keys follow at once**, so a crash after a background autosave diverted does
not relaunch on the other program's file:

- A diversion bumps `pom2::mediaDiversionEpoch()` (a floppy's first sibling in
  `MediaAutosave::noteDiversion`, a hard disk's copy once it exists).
- The host compares it each frame (`MainWindow::persistMediaDiversions`) and runs
  `StorageCoordinator::persistMediaDiversions`: the Apply keys plus each diverted
  //c+ on-board drive's `disk35_path_N`, saved off the lock.
- While the settings are read-only (a kiosk, even one entered at run time) or a
  loaded session's machine runs, the count is left unread, so the keys are
  written on the first frame that may write again.
- The quit commits the on-board 3.5" drives through
  `StorageCoordinator::commitOnboardDisk35`, which tells the drive of a diversion
  its own commit made, and only then reads the paths.

## Hard disks: refuse, then divert

Block devices (HDV, 2IMG hard disks) need two steps, because their commit patches
dirty blocks into the file as it is and holds no whole volume:

1. The commit that finds the file replaced (`mediaFileIsOurs`, the same mount
   stamp and process-wide `own` stamps) REFUSES and sets the mount's own token
   (an atomic carried by the pending payload: no table, no mutex).
2. The next `takeWriteBack` (under the lock, no I/O) moves the mount to
   `<stem>.guest-<time>-<mount><ext>` (the bare volume, `.hdv` for a 2IMG) and
   carries the whole volume until a commit has created that copy.

`saveDirty()` does both steps in one call (a quit and a card destructor save
once) and the background save follows a refusal at once; a two-phase command
(eject, replace) is refused once and succeeds when repeated.

The mount then reads `diverted`, `POST /disk/sync` fails naming the copy, and its
`path()` IS the copy, so the settings, the rebuild and a session's reopen name
the copy (`divertedFrom()` keeps the original). Pinned `block512_notch_flush`
cases 5-6.

## The file is gone

| Case | Floppy (WOZ, `.nib`, 3.5", sector image) | Hard disk |
|---|---|---|
| nothing at the name, folder still on its volume | written again whole; a sector image is decoded from its captured surface (`commitMediaInOrder`'s `wholeSurface`; owner, 2026-12-17) | not replaced: an unplugged stick comes back, and the save lands when it does |
| a FIFO, a socket, a directory or a name that cannot be stat-ed | diverted to the `.guest-` sibling, never replaced | not diverted: `mediaFileIsOurs` passes a name it cannot stamp |
| folder no longer on the volume the image was read from | refused: nothing written, the medium stays dirty, retried until the volume is back | its `.guest-` copy is refused the same way |

"Gone" means nothing at the name (`mediaFileIsGone`, a dangling link's target
included). Pinned `media_external_change`, `disk_writeback_smoke`.

**The volume check.** `MediaFileStamp::volume` is the `st_dev` of the image's
FOLDER at mount (a file's own can differ from its folder's, on overlayfs), tested
by `mediaFolderOnItsVolume`. Trap it closes: a Linux static mount point whose
volume dropped leaves an empty directory on the ROOT file system; an image
written there is on the wrong disk, reported saved, and hidden under the volume
once it comes back. The rescue at quit skips that folder for the fallback one
(`noteMediaFolderOffVolume`, [rescue](storage-rescue.md)).

- An image that is THERE needs no such proof: a missing `.guest-` copy is made
  beside it whatever the folder's id (`mediaCopyFolderUsable`). Otherwise an
  image mounted through a link to another volume, or a volume mounted again
  under a new id, has its copy refused for ever.
- Windows' `_wstat64` gives the drive number there, so a volume mounted into an
  NTFS folder is not told apart from the drive under it (a removed drive letter
  takes the whole path with it).

Pinned `media_rescue` cases 7 and 8, which fake the volume through
`mediaVolumeProbeOverride`.

## Test: `media_external_change`

On host files: a file rewritten from outside is left byte for byte and the
sibling holds the guest's whole disk; later commits reuse that sibling; an
identical file with a new time, a second commit of the same mount, and two
mounts of one image do not divert; a WOZ with a bad CRC or an unreadable track
record mounts read-only with `integrityWarning()` set
([damaged WOZ](storage-diskimage.md#a-damaged-woz-mounts-read-only)); a track
with one broken data field is refused whole, the file untouched, and the
recovery WOZ reads back the same bit stream.

Mutation controls, each run once: never diverting, trusting the time alone,
accepting a partly decoded track, and forgetting the damaged records each fail
it.
