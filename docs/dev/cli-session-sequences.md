# Disks, debugger state and quick slots around a session load

How are disks swapped into a restored session, its source files reopened, its debugger state restored, and the quick slots kept?

Files: `src/SessionLoadQueue.h/.cpp`, `src/SessionMedia.h/.cpp`, `src/SessionDebugger.h/.cpp`, `src/SessionFiles.cpp`, `src/QuickSlots.h/.cpp`, `src/MainWindow_SessionFiles.cpp`, `src/StorageCoordinator.h/.cpp`

User contract and wire layout: [session-format.md](../session-format.md). Phases, hold and `--stop`:
[cli-dispatcher.md](cli-dispatcher.md). The Disk II drive being written at the swap:
[storage-disk2-write-cut.md](storage-disk2-write-cut.md).

## A `--mount` after a `--session-load` is a swap

A session embeds its disks and never reopens a file, so a part that reads the disk after the restore would read the disk as
it was at the save. `--mount sNdM:path` written after a `--session-load` becomes a deferred action
(`CliAction::Kind::Mount`): restore, swap, load, run, the machine held throughout. It is a user's floppy swap: the drive keeps
head quarter-track, motor, phases and sequencer.

**Where it runs.** `SessionLoadQueue` is the UI owner's generic queue: a task posted from the CLI or AI thread, run on the owner
(`call`), the caller blocking.

- A posted task owns copies of what it needs: `close()` may release its caller first.
- `load()` is one task kind, `mount()` the other: `MainWindow::mountIntoDrive`, the drive rack's own path
  (`StorageCoordinator::mountDiskII` / `mountMediaBay`: the file read and decoded unlocked, the lock only to swap, the new
  file's notch and write policy). So it serves every drive the rack mounts into: Disk II, SmartPort 3.5" and HDV units, HDV
  and CFFA cards.
- The //c+ on-board Sony drives are slot 0: `--35-disk1/2/3` after a `--session-load` →
  `MainWindow::mountOnboard35` → `StorageCoordinator::mountDisk35` → `EmulationController::mount35`. A pending firmware eject
  lands first, and `Sony35Drive::notifyMediaChange` pulses the disk-change line as a GUI swap does. A plain //c refuses slot 0
  by name.
- With no UI owner (tests, the controller alone) `mountSessionDrive` (`SessionMedia.h`) swaps a Disk II, a card's bay or an
  on-board Sony drive itself, each in two phases.

**The medium replaced** is the session's detached copy, path `(session disk)`. Every eject path drops it without a write:
`DiskImage::saveDirty`, `Block512Backing::takeWriteBack` and `Disk35Image::takeWriteBack` return early on `detachedSession_`,
and `sameFile("(session disk)", new)` is false, so `installDisk` takes no re-read branch.

**The Disk II position** (`installPreparedLocked`, the mount-while-spinning path):

- `headQuarterTrack` and the phases stay; `trackPos` (the legacy gate's nibble index) restarts at 0, valid on any length.
- The bit-level angle stays `(lssCycle - revolutionStartLssCycle) mod trackPeriod(newImage, qt)`, valid for a WOZ track of any
  length; a stopped spindle's `stoppedPosition` is read through the same modulo.
- A burst in flight is committed to the OUTGOING image first (`commitInFlightWrite`); the IWM cache is re-pushed.

Pinned in `cli_runner`: no `(session disk)` file appears, the new image's bytes are unchanged, and the guest proves the order
(a program counting consecutive `$96` nibbles finds a 200-long run on the session's disk of zero sectors, none on the
rebuilt one).

## A block transfer in flight

The block begun on the old medium fails (`MountableMediaCard::transferInFlight` / `failInterruptedTransfer`, asked around every
`mountSessionDrive`):

| Card | What the guest sees |
|---|---|
| SmartPort card (Liron ROM included) | the rest of the block reads `$FF`, a streaming write is dropped, `$C0n4` bit 0 stays set so the driver returns `$27` |
| HDV card | `$FF` / dropped, status bit 5 until the next select |
| CFFA | the ATA command ends ERR+ABRT, the data port reads `$FFFF` (`AtaBlockDevice::failForMediaChange`) |
| SmartPort bus devices (//c external port, Liron card) | a WRITE whose medium changed is refused (`SmartPortBusDevice`, `pendingMedia_` → `$27`); a READ reply already built streams the block read before the swap, as a UniDisk holding it in its RAM |
| Disk II | the write ends at the change: [storage-disk2-write-cut.md](storage-disk2-write-cut.md) |

[F] for the choice of error on each card: no measurement exists of a real drive pulled mid-block.
Pinned in `session_machine`, `session_writable_media`, `two_phase_mount`, `pom2_core_hdd`.

## Reopening the source disks (`HOSTPATH`)

- `saveSessionFile(…, recordPaths)` defaults to **false**: browser checkpoints, input recordings and tests stay path-free and
  byte-identical. The user-facing saves pass true unless `--session-save-no-paths`, the File-menu tick or `"omit_paths":true`.
- Optional section of the CORE snapshot, which every reader skips when unknown. Not a trailing archive record:
  `decodeSessionArchive` refuses trailing data, so an older POM2 would refuse the session.
- Paths are collected under the lock, then made absolute unlocked, and kept only when they are a regular file and plain UTF-8.
  A detached copy, a host-folder volume (its "path" is a label) and anything not a file record nothing. A URL / zip / TNFS
  medium records its local cache file; a reopen never fetches.
- Every `loadSessionFile` validates the record before anything is replaced (version, count, slot/drive range, duplicates,
  length, UTF-8, control bytes, trailing bytes); a malformed one refuses the session.
- `--session-reopen-disks` (modifies the latest `--session-load`; `"reopen_disks":true` on `/session/load` and `/program/load`; the File-menu tick) runs `reopenSessionDisks`
  inside the hold, each file through `mountSessionDrive`. A drive named by a later `--mount` / `--35-diskN` (or
  `/program/load`'s `"mount"`) is skipped. A missing, foreign or wrong-kind file leaves the embedded copy and a note (log, status line,
  `"kept"`).
- A reopened disk is an ordinary mount: the next guest write goes to the file under the normal policy. Its `MediaFileStamp`
  baseline is the file as read at the reopen, so a rebuilt image is never "diverted"; one rebuilt again while mounted is
  (`cli_runner` pins both).
- "Another OS's path" is decided from the text alone (`hostPathShape`): on Windows a drive letter + separator or a UNC path is
  native and a leading `/` foreign; on POSIX the reverse; `C:x` and anything else is relative. Pinned with Windows
  spellings on every platform in `session_machine`, which the Windows CI job runs (`tests/cmake/Pom2PortableTests.cmake`).

## The debugger's working state (`DEBUGGER`)

Two halves, two threads:

| Half | Holds | Reached |
|---|---|---|
| ENGINE, `pom2::Debugger` | every breakpoint with its `DebugBank`, condition and gate; watchpoints | under `stateMutex`, then `syncDebugHook()` |
| WINDOW, `Debugger_ImGui` | Watch list, cycle mark, paths of the loaded symbol / source-map files | on the UI owner, `SessionLoadQueue::DebuggerUi` (`captureDebuggerUi` / `debuggerUiHoldsState` / `applyDebuggerUi`, installed by `MainWindow::initializeSessionLoader`); nothing without a window, so a headless save has the engine half only |

Decisions:

1. Written only when there is something in it: an untouched debugger's session stays byte-identical.
2. A gate's pass COUNTER is not saved: it counts passes in a timeline the session leaves. Restored at zero, "let 3 go" from
   the restored point stops where the first run from that point stopped.
3. Symbol and source-map files are PATHS re-read at restore: an assembler rewrites them at every build, and stale labels over
   new code are worse than none. They follow the disk-path privacy option, never replace a file named with `--symbols` /
   `--source-map` (`Debugger_ImGui::pinCommandLineFiles`), and a foreign or missing one is noted with no file call.
4. `restoreSessionDebugger` (`SessionFiles.cpp`): `Replace` when asked, or `Auto` when the engine holds no breakpoint and no
   watchpoint AND the Watch list is empty; otherwise keep, with a note (status line, log, `"notes"`). `Keep` never touches it.

A bank qualifier is accepted only if its text form round-trips through `DebugBank::parse`, so a forged record cannot plant one
the debugger cannot show. Not in a `.pom2rec`, which calls `captureSession` directly and stays byte-stable.

## Desktop save and quick slots

- The session picker passes replacement permission only after the user confirms **Replace**; an unconfirmed save is published
  as a new file, and a destination that appears while saving sends the picker back to confirmation. Pinned by
  `session_file_picker`.
- A quick slot is a `saveSessionFile` with the debugger record: `QuickSlots.h/.cpp`, chords `KeyChord.h` `quickSlotChord`, glue `MainWindow::runQuickSlot`; the menu
  (`MainWindow_Chrome.cpp`) and the palette (`MainWindow_Commands.cpp`) share `commandpalette/QuickSlotCommands.h`; focus rules in
  `keyboard/KeyRouting.h`. Keys and file locations: [session format](../session-format.md#quick-save--quick-load-desktop).
  Desktop only.
- The location is anchored by `QuickSlots::anchorOn`, called by every load a person asks for by name
  (`SessionLoadOptions::anchorQuickSlots`: File ▸ Open session, `--session-load`, `/session/load`, `/program/load`), never by a
  quick load.
- The undo is a session file, one per window in `<user data>/quicksaves/`, because every session load clears the rewind ring.
  A quick load saves the current state under a unique name and makes it the undo checkpoint after a successful load; an undo
  does the same, so repeating it redoes the load.
- The timestamped save encodes once and publishes exclusively, advancing the numeric suffix on collisions
  (`session_machine` goes past suffix 99).
