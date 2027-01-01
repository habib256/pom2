# The rescue copy: when a medium's last save fails

Where the guest's unsaved writes go when the medium is about to be destroyed and
its last save failed, and how the user is told.

Files: `src/MediaRescue.h`, `src/UnsavedMediaNotice_ImGui.cpp`, `src/DiskIICard_Cycles.cpp`, `src/LironCard.cpp`, `src/SmartPort35Unit.cpp`, `src/SmartPortHdvUnit.cpp`, `src/ProDOSHardDiskCard.cpp`, `src/CffaCard.cpp`, `src/EmulationController.cpp`

A failed save keeps the guest's writes in memory and retries
([autosave](storage-autosave.md)), which holds only while the medium LIVES. The
quit (`~MainWindow`: `flushSlotMedia`, then `persistSession`'s
`commitOnboardDisk35`), a headless run's end, the libretro core's
`retro_unload_game` / `retro_deinit` and an SDK `Core` going away each try a last
save. It can fail on a full volume, a read-only folder or file, a path a rename
cannot replace (a directory now in its place), a hard-disk image that is gone, or
a Windows file held without delete sharing. The medium's **last owner** then
calls `rescueUnsaved(tag)`, and anything still owed is written WHOLE to a rescue
copy. Nothing owed → nothing done: a clean quit pays a few flag tests.

## Who calls it

| Owner | Covers |
|---|---|
| `~DiskIICard` (in `DiskIICard_Cycles.cpp`) | both drives, after `flushPendingWrites` |
| `~LironCard` | every bay, 3.5" and hard disk, past the unit count too |
| `~SmartPort35Unit` / `~SmartPortHdvUnit` | the unit, after its own save |
| `~ProDOSHardDiskCard` | its drives (so the DAN ][ too) |
| `~CffaCard` | rescue only: the host flushes the HDV and CFFA cards first |
| `~EmulationController` | the //c+ on-board drives, after `drainMediaCommits`; a firmware-eject payload whose commit fails in `WriteBackQueue::shutdown` goes through `Disk35Image::rescuePending` |
| `Core::Impl` (SDK) | the //c+ drives, after its save |

**Does not rescue**, because nothing dies dirty there: a profile switch, a Slot
Config Apply and a session load all REFUSE when the flush before them fails (the
running machine stays as it was), and the running program keeps retrying. The
browser build sets no folder (its machine is never destroyed). Out of scope: the
ProDOS host folder (its decode has its own conflict copies).

## What is written

| Medium | Rescue copy |
|---|---|
| WOZ, `.nib` | its whole payload (the WOZ CRC recomputed) |
| sector image | decoded from the WHOLE surface, or, when a track no longer decodes, the surface as `….recovered.woz` ([whole track rule](storage-autosave.md#a-track-goes-in-whole-or-not-at-all)) |
| 3.5" image | its whole file with the 2IMG envelope; a WOZ/MOOF capture whose tracks cannot be re-encoded: the decoded volume as a `.po`, as Export writes it |
| hard disk | the bare volume (`.hdv` for a 2IMG) |

## Where

The name is the diversion's, `<stem>.guest-<YYYYMMDD-HHMMSS><ext>`, beside the
image; when that folder cannot take it, the same name in the host's fallback
folder (`setMediaRescueFallbackDir`):

| Host | Fallback |
|---|---|
| desktop, `pom2_headless` | `<user data>/unsaved-media` |
| libretro core | `<save dir>/pom2/unsaved-media` |
| SDK | none unless the host sets one |

Published with `writeFileAtomic(…, replaceExisting=false)`: never over an
existing file, never into the image. A name collision during publication advances
the suffix in the same folder before trying the fallback. If neither folder
works, both reasons are logged.

## The notice

- The log line is at ERROR level and names the copy. Headless and libretro have
  no next launch: stderr and the frontend's log callback are the notice.
- On the desktop each rescue also appends a line to
  `<user data>/unsaved-media/pending-notice.txt` (`setMediaRescueNoticeFile`; a
  file, not a setting, so a kiosk session records it too). The next launch reads
  it, shows it once in a modal with a button that opens the copy's folder, and
  deletes it (`UnsavedMediaNotice_ImGui.cpp`).
- A take renames the notice to its own `<notice>.taking-<pid>-<n>` and reads
  every `.taking…` file in the folder, including those of a launch that died
  mid-take. A file it cannot read whole stays for the next launch, and nothing is
  renamed over.
- The versioned rows escape backslashes, tabs and line breaks in both paths; the
  reader also accepts the earlier unescaped rows.

## Test: `media_rescue` (also in the Windows portable set)

- a `.dsk` whose folder became a file → the fallback copy, decoded to the guest's
  tracks, and the notice read back once; a deleted `.dsk` → the sibling;
- an HDV gone → the sibling; a 2IMG hard disk whose folder became a file → the
  bare volume under user data;
- a SmartPort 3.5" unit whose path became a directory → the sibling; the //c+
  internal drive → user data;
- a save that lands → no copy, no notice; nowhere to write → nothing recorded,
  the medium still dirty;
- simultaneous rescues, and both generations of notice rows;
- cases 7 and 8: the volume that went away
  ([the file is gone](storage-external-change.md#the-file-is-gone)).
