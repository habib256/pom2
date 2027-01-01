# The notch: write-protect belongs to the disk; persisted media paths

How a disk is write-protected, what flipping that on a mounted disk does, and
how the settings' media keys are written and restored.

Files: `src/MediaNotch.h`, `src/StorageCoordinator_Notch.cpp`, `src/StorageCoordinator_Persist.cpp`, `src/StorageCoordinator_Restore.cpp`, `src/MediaWritePolicy.h`, `src/MainWindow_SlotConfig.cpp`, `src/MainWindow_Startup.cpp`

Rule: [conventions](../conventions.md) ("Media write by default").

## Model

A 5.25" disk is write-enabled by a notch in its sleeve and protected by a
sticker over it; a 3.5" has a tab. Protection is a property of the **disk** and
follows it into any drive: two disks in one card carry two protections.

The notch is the image file's **host read-only bit**.

- `pom2::mediaFileIsReadOnly` is the probe (an `ofstream` open for read+write) that every
  loader uses: `DiskImage`, `Disk35Image`, and `Block512Backing::readImageFile`,
  which records `hostWritable`.
- `pom2::setMediaNotch(path, protect)` sets or clears the write bits
  (`std::filesystem::permissions`; on Windows the read-only attribute) and
  verifies the probe agrees.
- Each leaf keeps the bit apart from its header flag (`hostReadOnly_` next to
  `fileWriteProtected` / `wpHeader_`), so clearing the notch cannot un-protect a
  WOZ or a locked 2IMG.
- Each leaf exposes `setHostWriteProtected(bool)`, so a flip on a mounted disk
  takes effect without a remount: `DiskIICard::setDriveHostWriteProtected(drive, …)`
  per DRIVE, `Disk35Image`, and `Block512Backing` through `ProDOSBlockCard` /
  `SmartPortUnit`.

## Entry points

`StorageCoordinator::setMediaNotch(controller, path, protect)` is the one entry
point:

1. Phase 1, unlocked: the file. That is the whole persistence; there is no
   `state.cfg` key.
2. Phase 2, locked: every mounted copy of that path, in any Disk II drive, the
   //c+ on-board 3.5" drives, block cards, every `MountableMediaCard` bay (Liron
   units, the HDV card's drive 2) and SmartPort units. Paths are matched with
   `fs::equivalent` first, unlocked (`sameImageFile`), so a relative Library
   path and an absolute CLI mount are one disk; under the lock it is string
   lookups only.

| Caller | Call | Names |
|---|---|---|
| Disk Library right-click, HDV panel | `setMediaNotch` | a file |
| Drive-level ticks: Disk II, 3.5", SmartPort panels, Slot Config rows, the drive rack, the Library's "Mounted" header | `setDriveMediaNotch(controller, shownPath, protect)` | the path the drive shows, first turned into the file it **saves into** |

The two differ for a diverted mount
([external change](storage-external-change.md)): the copy is the guest's disk
and the one notched, and phase 2 matches every medium by the file it saves into,
so a notch on the image another program rewrote leaves the drive alone. Notching
the image instead would lock the other program out of its own file, leave the
copy writable, and the next rebuild or launch, which remounts the copy, would
bring the protected disk back writable.

Order and races:

- A protect first runs `syncFloppyMedia`, and `setDriveMediaNotch` looks the
  drive's file up only **after** it: that sync's own commit may be what diverts
  the drive. Looked up first, the notch goes to the other program's file while
  the drive, saving into the copy by then, stays writable.
- Writes the sync cannot take (a sector write in progress, a rewind scrub) still
  land in the copy after the notch: `notchFile` marks it with
  `pom2::noteMediaSideFileNotch` before the chmod, and a commit treats a copy
  read-only by POM2's own notch as its own. Read as a stranger's, those writes
  would open a second copy, writable, which the settings would then name. A
  chmod from outside still makes it a stranger's (`media_external_change`).
- A drive that still owes such writes to an image another program changed has
  no copy yet, so its tick is refused with nothing changed until the drive is
  quiet.
- The checkbox is disabled on an empty drive, because a notch belongs to a disk.

**A notch cannot be undone by a commit.** A rename replaces the inode, so every
media commit copies the image's mode onto its temp file.
`replaceMediaFileAtomic` (`AtomicFileReplace.h`) reads that mode **at the
rename**, not before writing the payload, under `mediaPermissionMutex()`
(`MediaNotch.h`), which `setMediaNotch` takes too; otherwise a notch set during
a 32 MiB autosave is reverted. In-process only. Pinned in `atomic_file_replace`.

**A notch flipped on a mounted block image never strands what the guest already
wrote.** `Block512Backing::takeWriteBack` and the four save-on-eject guards
(`ProDOSHardDiskCard` / `CffaCard`, eject and detach) gate the flush on
`isMediumLocked()` (the 2IMG header's locked bit alone), not on
`isWriteProtected()`, while `writeBlock`/`writeByte` keep refusing under the
notch. The commit writes a temp sibling and renames, which a chmod-read-only
file accepts (`syncFileContents` opens `O_RDONLY` for exactly this reason), and a
medium protected at mount holds no dirty block, since writes are refused from
the first access. Pinned by `block512_notch_flush`. `Disk35Image` and `DiskImage`
have the same shape; `media_notch` and `media_contract` probe all three.

## `writeBackEnabled` is not a user setting

The per-card / per-drive flags survive only as the **process default**
(`MediaWritePolicy.h`, how the suite runs protected). A legacy
`*_writeback = false` key is migrated once, in `restoreMediaFromSettings` (and
the on-board 3.5" restore in `MainWindow_Startup.cpp`): the disk it protected
gets the notch, the flag reverts, the key is rewritten `true` at the next save.
If the host refuses the chmod, the old flag is kept for the session and a
warning says so. Under a protected default there is nothing to migrate.

Pinned by `media_notch`: per disk in one card, follows the disk across drives,
live through the coordinator on all three media classes, legacy key → notch.

## Persisted media paths

- **A persisted path that no longer resolves is said out loud by every card
  kind.** `restoreMediaFromSettings` gates each mount on `is_regular_file`, and
  every branch (Disk II, both HDV drives, CFFA, SmartPort units, the generic
  bays) warns "persisted path not found" (`storage_restore_missing_path`). The
  key goes into `unresolvedPathKeys`, which the caller holds
  (`Settings::holdUnresolvedPath`, `MainWindow_SlotConfig.cpp`), so the quit's
  `""` does not erase the configured path.
- The commonest cause is a relative path saved from one working directory and
  reloaded from another. Every branch resolves through one rule,
  `resolvePersistedMediaPath` (`StorageCoordinator_Persist.cpp`, ARCH-006),
  which also probes `../` and `../../` for a relative path.
- **The pure half lives apart.** `StorageCoordinator_Persist.cpp` holds
  everything that reads the bus and writes settings without taking a lock or
  touching the controller: the topology walk, `captureRebuildSnapshot`, the five
  `persist*` functions and the key builders. `storage_rebuild_persist` links it
  and the cards only (TODO G5-4).
- **`hdv_path` has one writer and one rule** (TODO G5-8).
  `persistRebuildSettings` writes the HDV keys, and `persistSessionSettings`
  (which calls it) adds nothing to them: a primary HDV card that is the
  auto-provisioned one-shot slot, or no HDV card at all, leaves both drive keys
  alone. Pinned by `storage_coordinator`.
