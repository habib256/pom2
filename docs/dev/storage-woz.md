# WOZ images: tracks, write-back, FLUX time base, bit timing

How POM2 reads, plays, writes and saves a 5.25" `.woz`.

Files: `src/DiskImage.{h,cpp}`, `src/DiskImageWozFlux.cpp`,
`src/DiskImage_WriteBack.cpp`, `src/WozBitTiming.h`; the 3.5" FLUX side is
`src/Disk35Image.cpp`, `src/Disk35Image_Bitstream.cpp`. Head, weak bits and write
bursts: [storage-disk2-surface.md](storage-disk2-surface.md).

## Reference and layout

The reference is the format's own specification, [B] WOZ 2.1 reference
(applesaucefdc.com), cited in `DiskImage.cpp` / `DiskImageWozFlux.cpp`. The code
started as a port of [D] MAME `lib/formats/woz_dsk.cpp` (since renamed
`as_dsk.cpp`; `woz_format::load` is `as_dsk.cpp:308-397 @ mame0289`); where the
two differ the specification wins:

- a TRK record that the TMAP reads as bit cells and the FLUX map as flux mounts
  read-only (`woz2RecordOverlap`, pinned `woz_writeback_smoke`);
- a version-2 INFO's +46/+48 are never read or moved as FLUX fields
  (`growWozForTrack`, pinned `woz_unmapped_track_write`);
- the header CRC is checked: a damaged WOZ mounts read-only
  (docs/dev/storage-rescue.md § The rescue copy: when a medium's last save fails). A 3.5" WOZ/MOOF
  with a CRC mismatch is refused instead (`Disk35Image`);
- FLUX is converted at the machine's own LSS cycle, and weak bits are at the
  specification's ~30 %.

WOZ stores raw bit cells, MSB first, so protections that tweak timing survive.
WOZ1: 160 × 6656-byte slots, `bit_count` at +6648 (u16). WOZ2: 160 × 8-byte TRK
headers, data at `starting_block × 512`, `bit_count` u32. All 160 TMAP
quarter-track slots are unpacked (FLUX takes precedence over TMAP for a
populated slot), so sub-quarter-track protection positions (Locksmith,
David-DOS) are preserved. Any WOZ in any drive forces `useBitLss=true`
(`DiskIICard::insertDisk`).

## Write-back

`loadWozBytes()` snapshots the file into `wozRaw` and a per-quarter-track
`(byteOff, byteLen, bitCount)`; `writeFlux()` splices into `bitStream[qt]`;
`DiskImage::takeWriteBack()` repacks; `commitWriteBack()` recomputes the header CRC32
over the payload that reaches the file and commits through `writeFileAtomic`
(sibling temp + `fsync` + rename), re-emitting the 2IMG/MacBinary envelope around
`wozRaw` when `twoImgFormat`. `isWriteProtected()` honours
`INFO.write_protected`, the notch (host read-only bit) and the process write-back
default. Pinned: `woz_load_smoke`, `woz_writeback_smoke`.

**A write to a track the image does not carry** (TMAP `$FF`, how Applesauce
images a half-used disk) is a write to unformatted surface, and it is taken.
`allocateWozTrack` adds a TRKS slot to `wozRaw` on the first write:

- WOZ2: a free 8-byte header and blocks appended at TRKS's block-aligned end;
  later block numbers (other tracks, the FLUX chunk at INFO+46) are shifted and
  `largest_track` raised. WOZ1: one more 6656-byte slot.
- The quarter-track's TMAP entry points at it, and it is seeded with a blank bit
  stream as long as the nearest populated whole track (51 200 cells when there
  is none: a WOZ whose map is empty mounts as a blank disk).
- The two neighbouring quarter-tracks get the same record when they are free
  ([B] WOZ 2.1 reference, TMAP: track 1.00 is visible from 0.75 and 1.25); one
  that has data keeps it, and tracks 3/4 apart keep a record each.
- Save, autosave and sessions need nothing more: they splice `bitStream` at
  `wozQtByteOff` as for any track.
- A WOZ that cannot grow (TRKS not block-aligned, no free header, 16 MiB)
  refuses the write, with one warning per quarter-track.

Pinned: `woz_unmapped_track_write` (WOZ2, WOZ1, save + reload, a chunk after
TRKS, write protection) and `diskii_format_woz_unmapped` (DOS 3.3 INIT, CATALOG
and SAVE/LOAD on a WOZ that carried track 0 only).

## FLUX: the last byte is the transition that closes the loop

[B] WOZ 2.1 reference (TRKS) and MOOF reference, applesaucefdc.com: *"Each byte
represents a single flux transition and its value is the number of ticks since
the previous flux transition"*; 255 continues the delta; the streams *"are
properly looped so there is no time warp when wrapping"*. So the **last**
non-255 byte is a transition, at cumulative tick == period, i.e. angular
position 0. [D] MAME `as_dsk.cpp:81-102 @ mame0289` pushes a pulse there
(*"There is always a pulse at index, and it's the last one in the stream"*).
Treating it as a time marker loses one transition per revolution: a 1 read as 0
at the seam, and on a 3.5" image the sector under the seam undecodable
(*"decoded 11 of 1600 blocks"* on the mutant).

The writers (`DiskImageWozFlux.cpp`, `Disk35Image_Bitstream.cpp`) start after the
first transition and end on it one period later, so a track as loaded rewrites
byte for byte. Consequences:

- a track whose transition at 0 was overwritten saves **rotated** onto its first
  remaining transition (no Apple drive has an index sensor; not measured on a
  capture);
- a track with no transition cannot exist in this format and reloads as a single
  pulse at 0.

Pinned: `moof35_load` (seam inside a data field), `woz_writeback_smoke`
(byte-for-byte rewrite, rotation), `woz_bit_timing_smoke`. Audit:
[parite-flopimg-as_dsk-wozfdc-2026-11-01.md](../archive/parite-flopimg-as_dsk-wozfdc-2026-11-01.md).

## FLUX: ticks fall on the machine's own LSS cycles

[B] A WOZ flux stream counts **125 ns ticks**. [B] The sequencer steps twice per
bus cycle (Sather).

| | Bus clock | LSS cycle | Ticks per LSS cycle | 200 ms revolution |
|---|---|---|---|---|
| NTSC | 1 022 727 Hz | 488.9 ns | 176/45 | 409 091 cycles |
| PAL | 1 015 625 Hz | 492.3 ns | 256/65 | 406 250 cycles |

Not a flat 4, which plays every flux track 2.27 % fast (1.56 % on PAL): a cell an
Apple II wrote (4 bus cycles, 31.3 ticks) would come back as 7.82 LSS cycles
where the same cell on a BIT track is 8. [D] Casso converts the same way
(`Disk2NibbleEngine.h:135-143 @ 2d899adf`); MAME instead stretches every flux
track to exactly 200 ms (`as_dsk.cpp:81-101 @ mame0289`).

- `DiskImage::fluxTicksToLss` / `lssToFluxTicks` (`DiskImage.h`) carry the ratio as the bus clock
  (`setFluxClockHz`). `DiskIICard::syncFluxClock` tells the medium on
  `setCpuClock` / `setStandardClock`, on every insert and on a session restore:
  the **standard** bus clock, never an accelerator's.
- The ticks (`wozQtFluxTicks`) are the surface. `fluxStream` / `bitStream` of a
  flux quarter-track are its projection, made **on first use**
  (`projectFluxTrack`, from `expandTrackFlux` / `expandTrackBits`), so a clock
  change or a mount projects one track under the lock, not 160.
- Rounding: a transition belongs to the cycle it happens in (floor), a revolution
  lasts until its last tick is over (ceil), a cycle starts at the first tick that
  belongs to it (ceil). So a position the LSS wrote reads back on the cycle it was
  written at, and a write window covers exactly the ticks that project into it.
- **Bit tracks are not converted.** A bit track records cells and a nominal
  width; playing a nominal 4 µs cell in 8 LSS cycles (3.911 µs) is a convention,
  and 8 LSS cycles is the cell a Disk II writes. Numbers: the note above
  `lssCyclesPerCell`.

Pinned: `woz_writeback_smoke` (`testFluxTimeBase`: both ratios, a write that
survives save + reload, an idempotent rewrite; the mechanics tests run on a 1 MHz
bus where a cycle is exactly 4 ticks) and `device_standard_clock` (the card tells
a mounted disk, and one inserted afterwards). **Not verified: no real FLUX image
is in the corpus.** The test-media archive holds one WOZ (`fastloader.woz`, a
WOZ1, so no FLUX chunk) and the tree none.

## WOZ2 `optimal_bit_timing`

INFO+39, in units of 125 ns: the bit-cell duration. Default 32 = 4 µs = 8 LSS
cycles a cell. `loadWozBytes` reads it when `info_version >= 2` and accepts
[8, 64]; anything else keeps 32 (`optimalBitTiming`).

The cell grid is built in QUARTER LSS cycles, the field's own unit
(`cellQuarters()` = `optimalBitTiming`, q below):

- cell `i` is centred at `(i·q + q/2)/4` and starts at `ceil(i·q/4)`
  (`cellStartLss`, the exact inverse of `cellAtLss` = `⌊4t/q⌋`);
- a track lasts `(bits·q + 2)/4` cycles;
- a multiple of 4 gives the integer grid (32: `8i + 4`, `8·bits`); 33 (Prisoner 2)
  is 8.25 cycles a cell, which an integer division would truncate to 8;
- `lssCyclesPerCell()` stays as the nominal integer for the non-WOZ write framer.

Pinned: `woz_bit_timing_smoke` (32/40/28/33 + WOZ1 fallback, one transition
written at 33) and the protected corpus's `prisoner2`.

**A write counts its cells on the controller's clock** (`writeWozBits`). The
angle places the first transition; after it, each 4 µs written fills one image
cell, whatever the track's own width. Putting every transition in the cell of its
own angle loses or adds bits on any track not played at 32, and the saved data
field cannot be read back. On such a track `endWriteBurst` also moves the head to
the last cell written. The cell a flush cuts in two is carried to the next flush
(`writeFraming`) and written there even when its new value is 0. Pinned: `woz_write_cells`. [F] A real drive would leave 4 µs
cells among wider ones; a WOZ bit track has one width, so the sector plays at the
track's.

**A declared fast cell is checked against the platter** (`WozBitTiming.h`). A
value under 32 is raised by one 125 ns step when the median track fills one
300 RPM revolution at exactly that step: the field was rounded down. Values of 32
and slower are left as declared. The loader logs the substitution. Mr. Do
declares 29 for 53,367-bit tracks (193.8 ms a turn) and boots only at 30: at 29
the latch holds a finished nibble for 6.5 CPU cycles, under the boot PROM's
7-cycle poll, so the PROM loses nibbles on the silicon's own terms. Evidence and
P6 simulation:
[protected-woz-three-way-2026-11-23.md](../archive/protected-woz-three-way-2026-11-23.md).
Pinned: `woz_bit_timing_smoke` (`checkFastObtAgainstRevolution`), the protected
corpus's `mr-do`.

**Border Zone r9, original face B** is a legacy Applesauce v1.1b2 export: it
declares 28 (3.5 µs) and its 35 whole tracks each hold 49,957–49,960 cells, which
fits a 200 ms turn at 32 (4 µs). POM2 plays at 32 the v2 captures with this
creator, the 28 setting and 35 independently recorded whole tracks in that
cell-count range. The stored INFO field and track bits are preserved.
`woz_bit_timing_smoke` also checks partial captures, aliased tracks, different cell
counts and a different producer version.

## The platter's speed drifts

A WOZ track's flux events (bit-cell and FLUX alike, not weak-zone pulses) are
served with a smooth offset of at most ±8 LSS cycles (`DiskImageWozFlux.cpp`),
interpolated between knots every 4096 cycles, drawn per knot of absolute time
from a hash, so it is continuous across the end of a turn. `getNextTransition`
searches 9 cycles early and skips events that drifted into the past, so no event
is lost or served twice; `nextTransitionRaw` is the steady lookup.

Without it a CPU loop phase-locks to the disk, which is why Glutton failed
([audit](../archive/protected-woz-three-way-2026-11-23.md)). `.dsk`/`.nib` keep the
steady platter. `setSpeedDrift(false)` restores it for a WOZ in tests that pin
exact sequencer cycles. Pinned: `woz_bit_timing_smoke` (`checkSpeedDrift`), the
protected corpus's `glutton`.
