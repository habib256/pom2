# Disk Inspector: 3.5" surface

What the two-sided 3.5" picture draws, its nominal layout for block images, the interleave and the block order.

Files: `src/DiskSurface35.*`, `src/Disk35Image.*`, `src/diskinspector/`

## The picture

- Both sides at once (owner, 2026-12-02): side 0 left, side 1 right, each with its own surface, trail and caption; one
  above the other when the pane is narrower than two discs of 11 lines; a 400K disk shows one disc.
- Two pictures (owner, 2026-12-03; tick *Contents*, the default): what each sector holds (the
  [block map](inspector-disk-blocks.md)'s colours, legend and file names, from the same scan), or the flux, transitions per
  slice as on a 5.25" disk.
- `Surface35Scan` makes both, eight track-sides a window frame: copied under the lock (`gather`), measured unlocked
  (`digest`). A written disk is scanned again after a second without writes, the finished surface staying on show.
- **WOZ / MOOF**: drawn from what it holds (`Disk35Image::originalFluxTicks`, else `originalBitCells`), its address and data
  fields found in the cells wherever they lie (`sony35::locateSectors`, the MFM marks on 1.44 MB).
- **Block images** (`.po`, `.2mg`) have no surface: the window draws the **nominal layout** and says so. Its flux is what
  POM2's drive synthesises for those blocks (`Sony35Drive::synthesiseTrack`, the drive's own encoder; `mfmTrackCells` for
  1.44 MB).
- Blocks are read through `Disk35Image::peekBlock` (no head-trail stamp); tracks a flux write left undecoded are decoded two
  a frame first (`refreshDecoded`).

## Nominal layout

**GCR**: five zones of 12..8 sectors, 6096 cells a sector as POM2's Sony drive encodes them ([B] Apple's 1988 memo,
docs/dev/storage-sony35-drive.md § Sony 3.5" mechanism (`Sony35Drive`, `SmartPortHub`); the field order is [B] *Apple IIGS Firmware Reference* p. 140, Fig. 7-8).

**The interleave is the format's**: 4:1 on an 800K disk, as an Apple II formats it, 2:1 on a 400K (Macintosh MFS) one.

- [B] Apple II Technical Note UniDisk 3.5 #4 (Nov. 1988): "The Macintosh uses a 2:1 physical block interleave; the UniDisk
  3.5 uses a 4:1 interleave".
- [C] The UniDisk 3.5 ROM (`$E7BC` IntLeave = 4, the table at `$E3F0`) and the //c Plus ROM (bank 1 `$E603`, `$E54F`) build
  the same order, 0 3 6 9 1 4 7 10 2 5 8 11 on 12 sectors.
- [B] Apple's drive specification 699-0285-A App. B gives the Macintosh 2:1 order.
- [A] Flux captures read both, with format bytes $02 (Mac 400K), $22 (Mac 800K) and $24 (IIgs 800K) on every sector.

The image decides, through the SAME function the Sony drive's encoder asks (`Disk35Image::gcrFormat` → `sony35::formatFor`;
rule and evidence table in docs/dev/storage-sony35-drive.md § Sony 3.5" mechanism (`Sony35Drive`, `SmartPortHub`)): a Macintosh volume (HFS `$4244` / MFS `$D2D7` at block 2) is
2:1, any other 800K disk 4:1, a 400K disk 2:1.

**1.44 MB MFM** follows [B] ECMA-125 (1987) § 10: 146 bytes of index gap, 675 a sector (22 identifier, 22 gap, 530 data
block, 101 gap), 204 of track gap in 12 500 a turn: the bytes the Apple II 3.5 Disk Controller card writes ([C] ROM
341-0438-A `$F2A3`), at its documented ProDOS default 2:1 ([B] its Owner's Guide p. 37), or 1:1 for a FAT or Mac volume
([A] flux captures of two Mac HFS and one PC FAT disk, IDs 1..18 in order on every track; [C] MS-DOS 4.0 FORMAT's track
table; [F] only the Mac's own MFM formatter: the rule's table and sources are in docs/dev/storage-sony35-drive.md § Sony 3.5" mechanism (`Sony35Drive`, `SmartPortHub`)).

## Block order (`placeOf35` / `blockOf35`)

Cylinder order: side 0 of a track, then side 1, then the next track; sectors by the number in their address field.
[C] UniDisk 3.5 ROM `$E69B`, //c Plus ROM bank 1 `$EAB7`, 341-0438-A `$DBB0` (MFM); [B] IIGS Firmware Reference p. 147 (the
formatter does both heads before stepping). `HeadTrail.h` cites each.
