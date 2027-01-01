# Background autosave of mounted images

When and how a mounted image's guest writes reach the host file while the disk
stays in the drive: hard-disk images (blocks) and floppies (whole images).

Files: `src/EmulationController_Storage.cpp`, `src/Block512Backing_WriteBack.cpp`, `src/BlockWriteBackExecutor.{h,cpp}`, `src/MediaAutosave.h`, `src/DiskImage_WriteBack.cpp`, `src/Disk35Image.cpp`, `src/Sony35Drive.cpp`

See also: [external change](storage-external-change.md) (the file was rewritten
by another program), [rescue copy](storage-rescue.md) (the last save fails),
[how a write commits](storage-atomic-write.md), [eject](storage-mount.md).

## At a glance

| | Block images | Floppies |
|---|---|---|
| Media | HDV, CFFA, SmartPort HDV/2MG | a Disk II's `DiskImage` (`.dsk`/`.do`/`.po`/`.d13`/`.nib`/`.woz`, 2IMG- and MacBinary-wrapped); a `Disk35Image` wherever it sits (SmartPort and Liron 3.5" units, //c+ on-board Sony drives) |
| Starts | about 1 s after pending data is observed, every batch (a success re-arms the wait) | once the medium has been *quiet* for 1 s |
| Retry after failure | 5 s, then 10, 20, 40, 80 s while it keeps failing | 5 s, doubling up to 60 s; each distinct error logged once |
| Polled by | every worker iteration, Stopped included; `tickFrame` in the browser | the same (`pollMediaWriteBacks`) |
| Commit thread | `Block512Backing::WriteBackExecutor` (`blockWriteBackExecutor()`) | `MediaCommitExecutor`, one worker thread, injected from `BlockWriteBackExecutor.cpp` |
| Browser | virtual filesystem write inline; the IDBFS heartbeat handles IndexedDB durability | inline |
| Tests | `block_autosave`, `ai_control_server_smoke` | `floppy_autosave`, `media_external_change` |

## Block images

- Write protection and the process write-back default apply. Synthesized
  host-folder volumes keep their explicit synchronization policy.
- Cards expose their backings through `SlotPeripheral::blockBackings`; vector
  indices remain bay numbers, including empty SmartPort units.
- Bytes are captured under the machine lock but dirty flags stay until success.
  Each changed block has a version; completion clears only versions it actually
  committed. Mount generations keep an old completion from affecting a
  replacement image.
- The executor is an injected runtime transport: desktop file work uses a
  separate thread with an exception barrier and no borrowed machine pointers.
- Every captured payload, explicit flush/eject included, has an ordered commit
  ticket. The full read/modify/atomic-replace waits for earlier captures,
  outside the lock on the asynchronous paths. A cancelled capture releases its
  ticket without letting successors overtake its predecessors.
- Host-image transactions share an I/O-only mutex, so two mounts of one image
  cannot lose disjoint block edits or collide on the temporary file.
- An eject captures the still-dirty data too, so a failed autosave cannot make
  it lose the only copy. Dirty state and failure details remain visible in Slot
  Config and the HDV/SmartPort panels.
- A commit refused because another program replaced the file is followed at once
  by the save that diverts.

## Floppies

**When.** A guest write bumps the medium's write serial. A DOS SAVE is one burst
of sectors and should land as one commit; each capture also costs the rewind
history (below). A track that no longer decodes fails until the guest rewrites
it.

**How.** `takeWriteBack` captures under `stateMutex`, with no syscall: a WOZ
splices its dirty bits into `wozRaw` and copies it, a `.nib` copies its tracks,
a sector image copies its dirty tracks' nibbles. The commit decodes a sector
format on top of the file's current sectors, on the worker. `saveDirty()` is the
two phases run back to back, so eject, swap and `flushAll` share this one copy
of the logic.

**Dirty state.** Kept until the commit lands, and retired only if the serial did
not move since the capture, so a write that races the commit is never cleared by
it. Panels: `(saving to file)`, `(save failed)`; `(unsaved)` is kept for
write-back off.

**No capture while a drive is being written.** `DiskIICard::autosavedMedia()`
hands out one adapter per drive. While the write session is open (selected,
spinning, Q7 high) it only collects and takes no capture, so a forced sync fails
with "drive N is being written to" instead of saving a half-written sector.

**Ordering.** Eject, swap, `flushAll` and the //c+ firmware-eject queue commit
on their own threads. Every capture takes a sequence number, and
`commitMediaInOrder` skips an *older* capture of the same mount once a newer one
has landed. The newest capture always carries every unconfirmed write, so
newest-wins is exact. It is keyed per mount (a lineage id set on the first
capture), not per file: two drives holding one image each save their own tracks,
and a sector format's read-modify-write merges them. One mutex serialises every
media commit.

**//c+ on-board 3.5" drive.** Reserved for the length of a host eject's commit
(`Sony35Drive::reserveHostEject`): a guest eject strobed meanwhile is held, and a
failed commit leaves the disk loaded and dirty.

### A track goes in whole or not at all

A dirty track is written only when every one of its 16 (or 13) sectors decodes.
Saving the others would keep the file's old bytes for the broken sector, clear
the dirty flag, and turn the guest's sector silently old at the next mount.
Otherwise the commit fails (dirty state kept, retried as above) and first writes
the complete surface as `<image>.recovered.woz` beside the image, so the guest's
work is on disk even if the track is never repaired
(`DiskImage::buildWozFromSurface`: one bit-cell track per whole track, the
10-cell sync layout the read path uses, unformatted tracks left out of the
TMAP). The error names that file.

### Side files belong to their mount

The `.guest-…` copy of a diverted mount and the `.recovered.woz` of a refused
save are HELD by the mount that writes them (`holdMediaSideFile`):

- `imageMountedElsewhere` refuses to mount one in another drive until that disk
  is ejected.
- They are checked like any image before a write: changed by another program →
  left alone, the hold released, a fresh name (`.recovered.2.woz` …).
- A recovery copy already holding the bytes about to be written is reused, not
  rewritten: replaced at every retry, it would lose a save made into it from a
  second drive.

### Rewind

- A capture bumps `pom2::mediaWriteEpoch()` when it is **taken**, before the
  commit starts (`pom2::noteMediaWrite()` in `DiskImage::takeWriteBack`, WOZ
  included, so every save path), so no scrub can reach back across a floppy
  save: it would restore old tracks with their dirty flags clear and mix two
  timelines in the file. Pinned in `rewind_disk_write`.
- Nibble writes do not bump: the ring captures them and a rewind is meant to undo
  writes not captured yet.
- The poll does not capture while a scrub owns the machine: it would write a
  historical frame to the file and clear the ring under the user's slider.
- `loadMediaSnapshot` bumps the serial, so a commit captured before a restore
  cannot retire the restored dirty flags.

## Host API

`POST /disk/sync` (no body required) captures all mounted block **image** and
floppy writes and waits outside `stateMutex`; the reply's scope reads
`media_images`.

- HTTP 200: those captures reached the host files; newer guest writes may already
  be pending.
- HTTP 500: includes the failing path/reason; failed bytes remain retryable.
- Synthesized folder volumes are **not** flushed by it.

`GET /status` adds `block_storage` and `floppy_storage`, each entry
`{slot, bay, path, state, pending, error}` with zero-based bays.

| Medium | States (`Block512Backing::persistenceState()` for blocks) |
|---|---|
| image | `saved`, `pending`, `saving`, `error`, `disabled`, `diverted`, `session` (a session's detached volume) |
| host folder | `off`, `no guest edits pending`, `pending eject/quit`, `off (guest edits in memory)`, `error` |

`EmulationController::syncFloppyMedia` forces a capture on every mounted floppy
and waits outside the lock; `floppyPersistence` reports the floppy entries. Slot
0 is the //c+ on-board Sony drives (bay 0 internal, bays 1-2 the two external); a
Disk II's bays are its drives. `~EmulationController` drains the worker.

## Tests

- `block_autosave` and `ai_control_server_smoke` inspect host bytes while images
  remain mounted, exercise error recovery, and verify the CPU state lock remains
  available during a blocked synchronization.
- `floppy_autosave` reads the host files while the disks stay mounted: the
  quiet-period save (5.25" and 3.5"), a write racing a commit held on the
  ordering lock, an older capture committed late, two mounts of one image, a
  failure then an automatic retry, write-back off, the epoch bump, and the
  controller poll plus `syncFloppyMedia` over a Disk II card and the //c+
  internal drive. Mutation controls: retiring dirty state regardless of the
  serial fails the racing-write case; dropping the ordering check fails the
  late-capture case.
