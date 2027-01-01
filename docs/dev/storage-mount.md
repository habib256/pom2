# Mount, eject and flush without holding `stateMutex`

Which phase of a mount, an eject or a flush runs under the machine lock, what a
failure leaves behind, and why one image or one folder sits in one bay only.

Files: `src/MediaMount.{h,cpp}`, `src/MountableMediaCard.h`, `src/StorageCoordinator*.cpp`, `src/Block512Backing.{h,cpp}`, `src/DiskIICard.{h,cpp}`, `src/StateMutex.h`, `src/MediaFileLock.h`, `src/EmulationController.{h,cpp}`, `src/Sony35Drive.cpp`, `src/ProfileSwitch.cpp`

Rule: [conventions](../conventions.md) ("Never hold `stateMutex` across file
I/O"). `stateMutex` is taken by the CPU worker for every 4096-cycle chunk **and**
by the UI thread to paint every frame, so anything slow inside it freezes the
machine and the window together, cancel button included.

Warm-cache costs, so optimistic floors, against a 20 ms PAL frame:

| Operation | Cost | In PAL frames |
|---|---|---|
| read a 32 MB `.hdv` | 12.8 ms | 0.6 |
| write 4 MB + one `fsync` | 30.1 ms | 1.5 |
| `AtomicFileReplace` commit | two `fsync` | — |

**The lock is not fair.** Releasing it between two chunks is not enough:
`std::mutex` lets the worker take it back before the thread it woke runs. At x1
the worker then sleeps until the next tick; under MAX, on a host too slow to burn
1 000 000 cycles a tick, it never does, and each UI lock waits 0.1 to 0.6 s.
`StateMutex.h` counts who waits, and the worker calls `letWaiterIn()` before each
chunk: 4-6 frames a second become 50 for the same emulated speed (2026-12-28).
Pinned by `ui_worker_contention`.

## Mounting a 5.25" disk: two phases

- **Phase 1, unlocked**: `DiskIICard::prepareDisk(path, writeBack, out, err)`
  reads and decodes into a detached `DiskImage`. Touches no card state.
- **Phase 2, locked**: `DiskIICard::installDisk(drive, std::move(prepared))` swaps
  the finished object in and re-anchors the LSS. A move plus arithmetic. The
  image's claim on its file (`MountedMediaFileHold`, a lock file another POM2
  tests), taken in phase 1, moves in with it; the claim the outgoing disk drops is
  released after the lock (docs/dev/storage-media-source.md § Disks from a URL or an archive (`MediaSource`),
  `MediaFileLock.h`).

`pom2::mountDiskII()` wraps the pair, so a call site is one line.
`insertDisk(path)` (flush, read, decode, install in one call) stays for the
single-threaded callers: CLI, headless, tests.

Two things are deliberately **not** optimised on this path (block devices and
3.5" media took the other road, below):

1. **The outgoing flush can run under the lock.** `pom2::mountDiskII` first saves
   the outgoing disk unlocked through the floppy autosave (`syncFloppyMedia`). If
   that save fails, `installDisk` still commits inline
   (`DiskIICard::flushOutgoingForSwap`, called from `installDisk` and
   `insertDisk`) and refuses the swap when that commit fails. Moving it out would
   mean swapping before knowing whether the old medium could be written, or
   handing the dirty image back to a caller that may drop it: latency is worth
   less than the only copy of somebody's disk. A clean medium takes the fully
   unlocked path.
2. **Same-file re-insert degrades to the inline cost.** Phase 1 reads *before*
   phase 2 flushes, so re-inserting a file the guest has written to would install
   pre-flush bytes and roll the writes back. `installDisk` detects the collision
   (`Block512Backing::sameFile`: the same FILE, not the same spelling; dirty or
   not, because the autosave can clear the flag between the phases), flushes, then
   re-reads under the lock.

Pinned by `two_phase_mount`. Its case 3 discriminates on what the *guest* would
see: step the head to another track, write there, flush, and check that track 0
still carries the first burst (a stale mounted image writes its whole self back
and reverts track 0). The obvious assertions (the file changed, no unsaved
changes) pass either way. Verified falsifiable with the collision check forced to
`false`.

## Mounting a block device (HDV / 2IMG)

* `readImageFile(path, PreparedImage&, error)`: **static**, touches no object
  state: open, size gates, read, and the host-writability probe (a syscall, so it
  belongs on this side). No lock held.
* `adoptImage(PreparedImage&&)`: flush, parse, adopt. Under the lock, with **no
  syscalls** but one case: a same-file remount does `sameFile` (two stats) and, on
  a match, a re-read under the lock, dirty or not, because the block autosave can
  clear the dirty set between the phases.

| Class | Its `adoptImage` |
|---|---|
| `ProDOSBlockCard`, `SmartPortUnit` | the matching interface |
| `SmartPortHdvUnit` | forwards to its `Block512Backing` |
| `CffaCard::adoptImage` | also resets the ATA device, only when the adopt succeeds |
| `ProDOSHardDiskCard::adoptDrive` | restarts the firmware cursor (`mediumChanged`), only when the adopt succeeds |
| `SmartPort35Unit` | adopts through `Disk35Image::loadPrepared` |
| `SmartPortUnit` default | returns false with an empty error, so a unit kind without the split still mounts through `pom2::mountSmartPortUnit`'s inline fallback |

**Trap: `loadImageFromBytes` is not a ready-made phase 2.** It is for
**synthesised** volumes: it skips the 2IMG header parse, forces `synth_`, and ties
`supportsWriteBack_` to it. Route a real `.hdv`/`.2mg` through it and the
container's 64-byte header becomes block data, while write-protect and write-back
go quietly wrong. `two_phase_block_mount` case 2 exists to fail loudly if anyone
"simplifies" back onto it (verified by doing exactly that).

Measured on a 32 MiB image (2026-08-22):

| | one-phase | two-phase |
|---|---|---|
| held under `stateMutex` | 25.8 ms | **0.0 ms** |
| unlocked read | — | 13.5 ms |
| inline `loadImage` total | 25.8 ms | 13.4 ms |

After the parse, a raw `.hdv` (payload is the whole file) **moves** the buffer
phase 1 allocated. A 2IMG still copies, because its payload starts after a header
and moving then shifting would be the same memcpy. The inline path (CLI, tests,
profile-switch remount) goes through `adoptPrepared` too.

## The outgoing medium

`flushOutgoingBay` (a free function in `StorageCoordinator.cpp`) runs before a
mount replaces a bay: phase 1 locks and captures the dirty payload
(`prepareEjectBay`), phase 2 commits unlocked, phase 3 on failure puts the dirty
set back (`restoreBayDirty`) and the mount is refused, the same shape and refusal
as `ejectMediaBay`. Inline under the lock, a dirty 32 MiB image costs 115-180 ms of
`stateMutex`.

- Used by `mountMediaBay`, `mountHdv` and the SmartPort branch of `mountDisk35`.
- `applySmartPortPanel` queues its ejects and runs them through `ejectMediaBay`
  after its critical section, and its type swaps and clears through
  `setMediaBayType`.
- Liron and SmartPort 3.5" units: `prepareEjectBay` declines (no block backing)
  and the caller takes the whole-image capture from `prepareFlushBay` instead,
  with `restoreFlushBayDirty` on failure.

Pinned by `storage_lock_budget`.

## Eject and flush: three phases, plus phase 0

| Phase | Lock | Work |
|---|---|---|
| 0 | none held for the buffer | `pom2::prefaultCaptureBuffer(ctrl, slot, bay)` reads `MediaBayInfo::unsavedBlocks` under a short lock, then sizes and **touches** a buffer with none held (1 MiB of slack for blocks the guest dirties meanwhile) |
| 1 | held | `MountableMediaCard::prepareEjectBay(bay, out, err)` / `prepareFlushBay` *capture* the payload: the dirty-block set as a `Block512Backing::PendingWriteBack` (block bays) or the whole image as a `PendingBayFlush` (3.5" bays) |
| 2 | none | `Block512Backing::commitWriteBack` writes and `fsync`s |
| 3 | held | re-resolve the card from the SlotBus (it may have been unplugged), then retire the bay or, on failure, put the medium back: `DiskIICard::restoreEjected`, `restoreFlushBayDirty` |

**A failed commit leaves the disk loaded and dirty**, so a retry loses nothing.

- Phase 1 is opt-in: a card that does not override it returns false with an EMPTY
  payload and the caller falls back to the inline form. Implemented by
  `SmartPortCard`, `ProDOSBlockCard`, `ProDOSHardDiskCard`, `LironCard`, `Dan2Card`
  (forwarding to its two SD images) and `AppleScsiCard` (its two SCSI targets).
- **Why phase 0**: the cost of the capture is the page faults of a fresh vector,
  not the memcpy. After a volume copy or a format, 30 MiB of first-touched pages
  with `stateMutex` held is 3-5 ms on a desktop, **33 ms on a CI virtual machine**
  (2026-11-01).
  The driver puts the buffer in `pending.dirtyBytes` before phase 1 and
  `Block512Backing::takeWriteBack(scratch)` captures into it: a shrink frees and
  faults nothing, and contiguous runs copy as one memcpy. Too small or absent, the
  capture grows it. `prefaultCaptureBuffers(ctrl)` does every dirty bay at once for
  `ejectAllMedia`'s single locked walk. The autosave (`pollWriteBack`, on the CPU
  worker) still captures into a fresh vector: it has no unlocked phase to prepare
  one in. Pinned by `two_phase_block_mount` (the payload IS the handed-in storage)
  and the 32 MiB case of `storage_lock_budget` (D).
- **The drive is reserved while the payload lives**, because another thread (the AI
  control server) can mount into it between phases 1 and 3, leaving a failed commit
  nowhere to go. `DiskIICard::takeEjectWriteBack` returns a `shared_ptr` and keeps
  a `weak_ptr`; `Block512Backing::takeDetachWriteBack` (every `detachImage` / Liron
  capture) puts a token in the payload. While either is alive, installs and adopts
  into that drive are refused with "still being saved — retry". **A caller must
  drop its payload before it mounts into the same drive**; `restoreEjected`
  releases the Disk II one itself. The autosave capture (`takeWriteBack`) reserves
  nothing: it keeps the dirty flags until the file lands, so an adopt's own flush
  covers it.

Drivers, all in `StorageCoordinator.cpp`: `flushOutgoingBay`, `mountBlockBytes` (the
host-folder mount's outgoing image), `ejectMediaBay`, `setMediaBayType`,
`ejectAllMedia` and `flushAll` (its Liron capture).

**Firmware 3.5" eject.** It cannot block at all, so it hands the payload to
`EmulationController::WriteBackQueue` (its `Disk35WriteBack` thread is spawned in
`EmulationController.cpp`), and `Sony35Drive::ejectPending_` holds the mechanical
eject until the sink reports the file landed. The host eject
(`EmulationController::eject35`) drains the queue first when that flag is up: the
medium it would find is already clean, and dropping it would leave a failing queued
commit nothing to restore (`disk35_eject_pending`). `drainDeferredWriteBacks()` is
called before the settings are written at quit, so the queue cannot outlive the
process.

**One caller keeps the inline form on purpose**: the profile-switch remount in
`pom2::switchProfile` (`ProfileSwitch.cpp`, called from `MainWindow_Slots.cpp`),
where the SlotBus rebuild and the remounts must be one atomic step against the AI
server's handlers. The stall is invisible there: the CPU worker is already stopped
and a cold boot follows.

## One image, one drive

Two mounted copies each write their own view back and the file becomes a volume
neither held. So the helpers in `MediaMount.cpp` refuse to mount a file another
drive or bay already holds (`refusedAsSecondMount`, compared with
`fs::equivalent`: a relative path, an absolute one and a symlink are the same
file). Re-inserting a disk into its own drive is allowed.

- The AI control server drives `prepareDisk` / `installDisk` itself and asks the
  same question through the public `pom2::imageMountedElsewhere` (409 Conflict).
- The inline restore paths (`restoreMediaFromSettings`, the profile-switch
  `restoreRebuildSnapshot`) cannot refuse a load half-way, so they run
  `pom2::dropDuplicateMounts` afterwards: the first holder in slot order keeps the
  image, the others are emptied and a warning says so.
- The //c+ on-board 3.5" drives are off the bus and not covered there.

Pinned in `storage_coordinator` and `ai_control_server_smoke`.

## One folder, one bay

The same rule for a host directory served as a synthesised ProDOS volume:
`StorageCoordinator::mountBlockBytes` asks `pom2::hostFolderMountedElsewhereAt`
before it flushes anything, and refuses a folder another bay already serves. Two
bays on one tree each keep their own snapshot, so every flush sees the other's
output as host-newer and copies it to `.pom2-conflicts/` for ever.

- The comparison is on the DIRECTORY, through `MediaBayInfo::hostFolder`, which the
  four block-backed cards fill in (`fs::equivalent`: `/work` and `/work/` are one
  folder), never on the bay's label `"[host folder] /work"`, which `sameImageFile`
  would compare as a string. A bay may take its own folder back.
- Behind the refusal, `Block512Backing::commitWriteBack` takes `imageCommitMutex` on
  the synth branch too: two decodes of one tree would interleave their file writes,
  with the losing blocks already retired clean.
- Every unlocked folder save (eject, an image or another folder mounted over it, a
  unit's type change) gives the bay the stamp it left on the directory
  (`adoptFolderStamp`), so a guest write made meanwhile is saved into the file and
  not set aside as a host edit. Pinned by `storage_folder_eject_race`.

Pinned in `storage_coordinator` (§ "One folder, one bay"; bug hunt 2026-11-01
round 2, MED-1).
