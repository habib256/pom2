# `DiskImage`: 5.25" tracks, sector order, WOZ surfaces

How a 5.25" image becomes tracks and goes back to sectors, how its sector order
is decided, and what a damaged WOZ does.

Files: `src/DiskImage.{h,cpp}`, `src/DiskImageWozFlux.cpp`, `src/DiskImage_WriteBack.cpp`, `src/DiskImage_Catalog.cpp`, `src/DiskImage_Session*.cpp`, `src/DiskIICard*.cpp`

See also: [formats](storage-formats.md), [autosave](storage-autosave.md),
[external change](storage-external-change.md).

## Nibble tracks

A sector image (143 360 bytes; 116 480 for 13 sectors) is pre-nibblized into 35 × 6656-byte buffers, of
which it uses what one 200 ms revolution holds; the rest hold `$00` and are no
part of the track (`DiskImage::kSectorTrackNibbles`, `trackNibbles(track)`).
GCR per "Beneath Apple DOS".

| Track | Slots used |
|---|---|
| 16 sectors | 6281 |
| 13 sectors | 6240 |
| `.nib` | the file's 6656, until a guest writes a whole turn without stopping |

- **Trap:** filling the rest with sync bytes makes a turn last 215 ms, and
  ProDOS's formatter, which measures the drive, answers
  `DISK II DRIVE TOO SLOW`.
- After a whole turn written to a `.nib`, the track is that turn, 6281 slots
  from where the writing began (`cutToOneTurn`, both read gates), and the file
  keeps the rest as `$00`. The stretch being written is not in a session: one
  saved in mid-format needs the formatter's next pass. A session saved before
  2026-12-13 has its full buffer.
- A nibble track's angles come from its own bytes (a `$FF` of a run is 10
  cells, any other byte 8), so a write that changes them moves the map.
  `DiskIICard::endWriteBurst` therefore puts the revolution anchor back under
  the last nibble written when Q7 falls: DOS 3.2's `INIT` reads sector 0 right
  after a track of `$FF` fields, and loses it otherwise (`diskii_boot13` § D).

Pinned by `disk_writeflux_anchor`, `disk_cnib2_smoke`.

The buffers live in a fixed-count vector on the heap (STORAGE-003). On this
ARM64 build the object is 20688 bytes (253624 with the buffers inside); copies
are deep, moves transfer the buffers, and session memory accounting includes
their capacity. A moved-from image must be destroyed, reassigned, ejected or
reloaded before inspection; `loadFile` clears its stale dirty state before
flushing. The session validator ejects its sources after moving them, so
destruction cannot flush a pending burst through transferred buffers. Stack,
copy/move/reload and session-burst regressions cover this; measurements:
[consolidation audit](../archive/core-consolidation-2026-11-09.md).

## Decoding back to sectors

- **An address field routes only when its checksum checks out.**
  `decodeNibbles` / `decodeNibbles13` check `vol ^ trk ^ sec` first, as RWTS
  does (Beneath Apple DOS) and `Sony35Gcr` does on the 3.5" side, so one bad
  nibble cannot send a data field into another sector on write-back. A failing
  header is skipped, its sector does not decode, and the whole track is refused
  ([a track goes in whole or not at all](storage-autosave.md#a-track-goes-in-whole-or-not-at-all)).
- The DE AA epilogue is deliberately not checked: some `.nib` dumps carry
  non-standard ones that decode fine.
- A data field is stepped over whole only when it decodes; after one that does
  not, the search resumes just past its prologue, so a stale prologue left in a
  gap hides no sector.

Pinned in `disk_writeback_smoke`, on an image whose sectors are all distinct: a
uniform one hides the relocation.

## Sector order

Skew tables (physical → logical):

- DOS 3.3: `{0,7,14,6,13,5,12,4,11,3,10,2,9,1,8,15}`
- ProDOS:  `{0,8,1,9,2,10,3,11,4,12,5,13,6,14,7,15}`

**The extension is a hint; the content decides.** `.po` means ProDOS order and
everything else DOS order, unless the bytes say otherwise (`detectFormat`, the
"143 360-byte image" branch). Each sniff is armed only by its own signature, so
none can trip on another system's disk:

| System | Armed by | Decided by |
|---|---|---|
| ProDOS | the volume directory key block (prev = 0, next < 280, storage type `$F`, a legal name) | it is at `$400` in a ProDOS-order file and at `$B00` in a DOS-order one; one matches and the other does not |
| DOS 3.3 | the VTOC (track 17 sector 0; catalog at T17, release 3, 35 × 16 × 256), at `$11000` in **both** orders (sectors 0 and 15 are fixed points of the skew), so it cannot decide | the catalog chain: sector 15 links to sector 14, at `$11E00` in a DOS-order file and `$11100` (ProDOS index 1) in a ProDOS-order one |
| Apple Pascal | the volume header (first block 0, next 6, a name of 1-7 characters, 280 blocks) | the same two offsets as ProDOS's |

Any other content (CP/M, a disk with no VTOC) keeps the extension's order, so a
`.dsk` mounted ProDOS by its contents and then reformatted as one of these is
read in DOS order at the next mount: the "Sector order" switch recovers it.

Pinned by `sector_order_smoke` with the real systems as the oracle: ProDOS 2.4.3
boots, SAVEs and writes back on the `.po`, its DOS-order twin and each under the
other extension, and the four de-skew to one byte-identical volume (the only
pin the write-side skew has); the DOS 3.3 master and its ProDOS-order twin boot
to the prompt under both extensions. Pascal: `disk_catalog_media`.

## WOZ quarter-tracks that share a TRK are one surface

Every real image gives a whole track two or three TMAP slots (`fastloader.woz`:
`TMAP[3] = TMAP[4] = TMAP[5] = 1`); a wide track may cover five entries (The
Bilestoad's 28-32). Entries that are not one run mount read-only.
`loadWozBytes` unpacks each slot into its own `bitStream[qt]`, so `writeFlux`
mirrors every changed cell into the aliases (same `wozQtByteOff` / bit count /
size) and drops their flux caches. FLUX slots use their own tick-accurate
writer, which mirrors all transitions to quarter-tracks sharing the same TRKS
entry. Pinned in `woz_writeback_smoke` with a shared-TRK image.

## A damaged WOZ mounts read-only

| Damage | Result |
|---|---|
| CRC32 mismatch | mounts read-only |
| TMAP or FLUX-index entry naming an unreadable track record | mounts read-only |
| file cut inside a chunk after INFO, TMAP and TRKS (its META) | mounts read-only |
| file cut inside INFO, TMAP or TRKS, or before the end of a FLUX map in use | refused |
| all-zero TRK record | an empty track, not damage |

`fileWriteProtected` is forced and the reason is in
`DiskImage::integrityWarning()` (Disk II panel: "Read-only: this image is
damaged", the detail in the tooltip). The readable tracks stay readable, and
nothing is written, because a save would stamp a valid CRC over the damage.
MAME refuses a CRC mismatch instead (`as_dsk.cpp:325-327 @ mame0289`, grade D):
one flipped byte in a META chunk then makes every track unreachable.

A save recomputes the header CRC at commit time, off the lock, over the payload
that reaches the file (`PendingWriteBack::wozCrc`, `DiskImage::wozCrc32`). Zero
is legal ("no CRC has been calculated", WOZ 2.1 reference, grade B) but discards
the file's only integrity check.

3.5" WOZ/MOOF (`Disk35Image`) also mounts read-only on an unreadable track
record, but still refuses a CRC mismatch: the same change is owed there.

Salvaging a damaged WOZ into a sound copy is done off-line, never at mount:
`pom2_disk recover` ([host tools](storage-host-tools.md#woz-recovery-repairs-the-container-never-the-content)).
Pinned by `woz_writeback_smoke`, `media_external_change`.

## Write-back

`saveDirty()` covers `.dsk`/`.do`/`.po`/`.nib`, `.2mg` envelopes and `.woz`, on
by default. `setWriteBackEnabled(false)` is the process default
`MediaWritePolicy.h` can flip (pinned by `media_write_default`); the user's
write-protect is [the notch](storage-notch.md).
