# Sony 3.5" GCR track layout, interleave and format byte

How POM2 lays a block image down on a 3.5" track, which interleave and format byte
it picks, on what evidence, and what that costs in time.

Files: `src/Sony35Gcr.{h,cpp}`, `src/Sony35Drive.cpp`, `src/Disk35Image.{h,cpp}`,
`src/ExchangeMedia.{h,cpp}`, `src/TwoImgHeader.h`. The mechanism:
[storage-sony35-drive.md](storage-sony35-drive.md).

This concerns only TRACKS POM2 SYNTHESISES: the //c Plus's own drives and a Liron
bay with its bus responder off (`Sony35Drive`). A WOZ/MOOF capture plays its own
cells; the SmartPort / Liron / //c external bus responders and the SmartPort card
serve blocks; a guest's own format writes real cells. The write-back decodes by
address field (`Sony35Drive::decodeAndCommit` → `sony35::decodeSectors`, keyed on the
field's track/side/sector, `Sony35Gcr.cpp` "Address-field decode"), so nothing there
depends on the order.

## The rule (`sony35::formatFor`)

A block image does not record how its disk was formatted, so the encoder asks the
image (`Disk35Image::gcrFormat`), the same answer the Disk Inspector draws.

| Image | Interleave | Format byte | Why |
|---|---|---|---|
| 800K, DiskCopy byte $24 carried | 4:1 | $24 | "800K Apple II disk" — even on an HFS volume (a IIgs formatted it) |
| 800K, HFS $4244 / MFS $D2D7 at block 2 | 2:1 | $22 | a Macintosh disk |
| 800K, anything else (ProDOS, Pascal, CP/M, blank) | 4:1 | $24 | the Apple II formatters' default; [F] the 3.5 card's optional ProDOS "800K 2:1" is not recorded in a block image |
| 400K, any volume | 2:1 | $02 | the Mac 400K disk — the one single-sided format Apple II hardware offers (card type 2); a UniDisk after SetSides(single) would write 4:1 / $04, which no image records ([F]) |
| 1.44 MB, ProDOS or unrecognised | 2:1 | — | the card's documented default |
| 1.44 MB, FAT boot sector or HFS / MFS | 1:1 | — | what PC and Mac disks carry ([A] the captures below) and what MS-DOS FORMAT writes ([C]); [F] the Mac's own MFM formatter — the Mac captures are duplicated disks; settled by a capture of a disk the Finder initialised |

The slot order is the formatters' own table (`sony35::sectorInSlot`: logical 0 in
slot 0, each next logical `interleave` slots on, wrapping, to the next free slot);
4:1 on 12 sectors is 0 3 6 9 1 4 7 10 2 5 8 11. `disk_head_trail` pins
`sony35::formatFor` (DiskCopy's byte included) and the slot table;
`smartport_35_smoke` pins the order and byte on every zone and side.

DiskCopy's header byte is a header CODE, not the address field's byte: "$12 = 400K"
for a disk whose address fields carry $02 ([C] the card ROM's $62 | ($20 if
double-sided) rule, which the UniDisk applies at `$E43C`; [D] MAME writes $02 too;
[B] 699-0285-A App. B and [A] the Macintosh Pascal capture, both below). Inside
Macintosh and the *Guide to the Macintosh Family Hardware* (2nd ed., 1990, ch. 9)
describe the drive and the encoding, not the address field.

## Cells

A port of [D] MAME `flopimg.cpp::build_mac_track_gcr 2019-2107` @ mame0289, but for
the cell counts, the sector order and the format byte.

| Zone | 0 | 1 | 2 | 3 | 4 |
|---|---|---|---|---|---|
| RPM | 394 | 429 | 472 | 525 | 590 |
| `kCellsPerRev` = 60 × 489600 / RPM | 74558 | 68475 | 62237 | 55954 | 49789 |

- [B] Apple's memo "Macintosh versus IIgs Sector Sizes and Two-to-One Interleave"
  (2 May 1988, p. 1): 2.0425 µs a cell and 762 nybbles a sector on a UniDisk 3.5 or a
  Macintosh. [A] A UniDisk's own disk: 74692 to 49810 cells. MAME's 1.979 µs and 6208
  cells are neither.
- CPU cycles per revolution = `60 × clock / RPM`, the clock being the video standard's
  crystal clock (`Sony35Drive::setStandardClock`), never the accelerated one: the IWM
  counts ticks of the same crystal, so an accelerator must not stretch the revolution
  (`device_standard_clock`). The NTSC constant on a PAL machine makes the turn 0.7 % long.
- 64-entry `kGcr6fw[]` (MAME line 967); `gcr6Encode(va,vb,vc)` packs 3 in, 4 out (MAME
  line 512).
- Per sector, in cells: self-sync 248 + D5AA96 24 + 5 GCR header bytes 40 + DEAAFF 24 +
  self-sync 72 + D5AAAD 24 + sector byte 8 + 174 × 32 (3-in-4) + last group 24 +
  checksum 32 + DEAAFFFF 32 = 6096.

## Evidence

| Evidence | Grade | What it settles |
|---|---|---|
| Apple II Technical Note UniDisk 3.5 #4 (rev. Nov. 1988): "The Macintosh uses a 2:1 physical block interleave; the UniDisk 3.5 uses a 4:1 interleave"; "Macintosh MFS disks are single sided; UniDisk 3.5 disks are double sided." | B | Apple II 800K = 4:1, Mac = 2:1 |
| Apple, "Specification for 3.5 inch single sided disk drive", drawing 699-0285-A (Dec. 1984; bitsavers `pdf/apple/disk/sony/699-0285-A_400K_Disk_Dec84.pdf`, SHA-256 `6b13f4482524274e70fd6851aad2b51fe819cba4e516077b42a9250d7da2bdcb`), App. B "Sector Format", sheets 33-34 of 39: "Format: encoded format specification: decoded bit 5 = 0 for single-sided formats; decoded bits 0-4 define the format interleave: standard 2:1 interleave formats have a 2 in this field"; "Sectors are typically interleaved 2:1 because of the write recovery time … speed group 1: 0-6-1-7-2-8-3-9-4-10-5-11 … speed group 5: 0-4-1-5-2-6-3-7" | B | the Macintosh format byte ($02 single-sided, so $22 double-sided) and its 2:1 order, which is `sectorInSlot`'s |
| Applesauce flux captures on archive.org, every address field decoded (scratch 6-and-2 decoder, D5 AA 96 + checksum): *Macintosh Pascal v1.0*, Apple 690-5010-A, 400K (item `moofaday_Macintosh_Pascal`, extras zip, `macintosh pascal 1.0 690-5010a.a2r`, SHA-256 `d2179cfc7a9bc96c426c4fa01103a597d4d116130bce38c951756a7cc1ebdaa7`): $02 on all 800 sectors, 2:1; *SimCity v1.2*, 800K (item `moofaday_SimCity_v12BW`, extras zip, `SimCity - Disk 1.a2r`, `dc10888f02e6be1bf3975c91dd93d61c102044ec97c10c2efbc194bf7a01b224`): $22 on all 1600, 2:1; *Apple IIgs System Disk v3.1*, 800K (item `Antoine_Vignau_3.5_Floppies_Flux_May_2019_Batch`, `Apple IIgs System Disk - Disk 1 - copy 2.a2r`, `0a268498276363157ac63f738592eb9efabd2057ee815fdaf5605016c5f5e210`): $24 on all 1600, 4:1 (track 32 side 0 around the turn: 0 5 3 8 1 6 4 9 2 7). Every track of all three is `sectorInSlot`'s order, rotated (a capture starts anywhere on the turn). All three are duplicated (commercial) disks | A | Mac 400K = $02 at 2:1, Mac 800K = $22 at 2:1, Apple II 800K = $24 at 4:1 |
| Apple IIGS Firmware Reference (1987) p. 140 Fig. 7-8 (address field: track, sector, sides, format, checksum); p. 141 SetInterleave ($01-$0C); p. 147 Format (both heads before the step); p. 148 WriteTrk ("Interleave ($62): set physical interleave") | B | the field, and that the interleave is a format parameter |
| UniDisk 3.5 ROM: `$E7BC` INIT sets $62 = 4, $63 = $80; `$E3F0-$E416` the slot table; `$E417-$E460` format byte = $62 OR $20 if double-sided | C | 4:1, $24, the order |
| Apple //c Plus ROM bank 1: `$E603` interleave $CE10 = 4; `$E54F-$E598` the same table; `$E534-$E54D` format byte $CE10 OR $20 | C | the same, on the //c+'s own drive |
| Apple II File Type Note $E0/$0005 (May 1992), DiskCopy 4.2 byte +081: "$12 = 400K", "$22 = >400K Macintosh (DiskCopy uses this value for all Apple II disks not 800K in size, and even for some of those)", "$24 = 800K Apple II disk" | B | what a DC42 header may declare |
| Inside Macintosh: Files (1992) ch. 2, "Master Directory Blocks": drSigWord $4244 (HFS), $D2D7 (MFS); Inside Macintosh (1984) File Manager: "Logical block 2 of the volume begins the master directory block"; TN1150: the MDB "at offset 1024 bytes" | B | how a Macintosh volume is recognised |
| MAME `ap_dsk35.cpp` `apple_gcr_format::load` @ mame0289: every image at 2:1, $22 / $02 | D | a Macintosh disk, whatever the volume — outranked above |
| Apple II 3.5 Disk Controller Card Owner's Guide (Apple, 1991) p. 37: the ProDOS choices "1440K 2:1", "1440K 1:1", "800K 2:1", "800K 4:1"; "Make sure that the default interleave option of 2:1 is highlighted"; "Using disks with a non-recommended interleave won't prevent you from reading a disk, though it may slow down data access times." | B | 1.44 MB ProDOS default 2:1 |
| 341-0438-A card ROM: format table `$EF55` (type 2 = 2:1 single-sided, 4 = 4:1, 6 = 2:1, 8 = 720K 1:1, $0A = 1.44 MB 2:1, $0C = 1.44 MB 1:1); `$F044` type 2 → single-sided; `$F251-$F25A` format byte $62 OR $20; `$F008` $62 = 2 on HD media | C | the Mac 400K disk Apple II hardware writes (2:1, $02); 1.44 MB 2:1 |
| MAME `floppy.cpp:3309-3310` @ mame0289: register $F = `is_2m()`, true on SSDD/DSDD media for the SuperDrive (`mfd75w`, `:3494-3503`) | D | sense $F low = HD media, the branch the card's `$EFE9` takes |
| Microsoft FAT Specification (2005) p. 10: "Set to 0x55 (at byte offset 510) and 0xAA (at byte offset 511)" | B | how a FAT 1.44 MB disk is recognised |
| Flux captures of 1.44 MB disks, every ID field decoded (A1 A1 A1 FE C H R N + CRC): *All The Right Type v1.5.2 HD* (archive.org item `a2r_mac`, `All The Right Type - Disk 1.a2r`, SHA-256 `98f8d0c4744a27faf2eb311aa81241e9586ac373f65f5cc10f9f0dd2d86ce0e7`) and Apple's *Color StyleWriter 2500 Disk 1* (`a2r_mac`, `Color StyleWriter 2500 - Disk 1.a2r`, `6cb388350aaa3b69ea12108d5bd2b08c811f2f1cc458dadeb5bff51a0e841492`), both HFS ($4244 read at block 2 of the capture); *Simple Simon Says: Christmas for Windows R2*, FAT (item `christmas_windows_simon2`, Greaseweazle KryoFlux-stream `flux.zip`, `c3a6dc8ed99766d59b82d74ea53d88674569bcff9502c5eb20a9cbdbdfab4e82`): R = 1, 2 … 18 in order on all 160 tracks of each. All duplicated disks. (An Applesauce *Fast Imager* MOOF is no evidence: it rebuilds the track — Claris Organizer's has the same bit count and first ID at the same cell on all 160 tracks.) | A | Mac and PC 1.44 MB disks are 1:1 |
| MS-DOS 4.0 source, github.com/microsoft/MS-DOS @ `2d04cacc` (MIT): `v4.0/src/CMD/FORMAT/FORMAT.ASM` `LoadSectorTable` fills `DP_SectorTable` with IDs `mov ax, 1` … `inc ax`, one per `BPB_SectorsPerTrack`, when no layout was given; `v4.0/src/BIOS/MSIOCTL.INC` ("TRACKTABLE CONTAINS A 4-TUPLES (C,H,R,N) FOR EACH SECTOR IN A TRACK") copies it in that order and `FORMATRETRY` hands it to the ROM format call (`AH = ROMFORMAT`, INT 13h 05h) | C | a PC FORMAT lays 1.44 MB down 1:1 |
| 2MG (2IMG) format, GS WorldView (Summer 2003): "Creator" "refers to application creating the image"; the Comment then the Creator-specific data chunk after the data | B | where a POM2-converted DiskCopy image keeps its byte |

## Carrying DiskCopy's byte

A DiskCopy 4.2 image is converted on mount (`ExchangeMedia`). With format byte $24 on
800K, the one value the rule takes, it becomes a `.2mg` of POM2's own: creator `POM2`,
a comment ("DiskCopy 4.2 image "NAME", format byte $24") and a 6-byte creator chunk
`DC42` + diskFormat + formatByte (`TwoImgHeader.h` `twoImgDiskCopyFormatByte`), which
`Disk35Image::gcrFormat` reads back and saves unchanged with the image. Every other
DiskCopy image becomes a `.po`.

- A copy an older POM2 already converted to `.po` keeps serving the guest's writes
  (`MediaSource.cpp` `resolveExchange`; the old leaf is the old NAME cut by
  `cacheLeaf`, so a name past the leaf limit is found too).
- The libretro core does the same in both modes. Played in place, an unchanged
  archive's `NAME.po` stays the disk (`archive_content.cpp` `convertExchange`). With a
  save folder, the `.2mg` notes its earlier form (`ArchiveNotes::previousForm` →
  `StorageNames::previousOriginal`) and, with no copy of its own yet, the copy made
  from the `.po`, found by the hash of the `.2mg`'s blocks, is the disk
  (`disk_storage.cpp`, `libretro_disk_storage`).
- The tag bytes (12 a sector, the Macintosh file system's scavenger data: "Apple II
  operating systems always leave these bytes zeroed", File Type Note $E0/$0005) are
  checked and dropped; the synthesised data field carries 12 zero tag bytes, which no
  Apple II reads.
- A session stores raw blocks, not the 2IMG: the byte travels beside them in the
  optional core section `D35FMT` (on-board //c-class drives, sessions and SDK states;
  `docs/session-format.md`) and comes back on the restored copy
  (`Disk35Image::setDeclaredFormatByte`, `session_iic`). A Liron bay's medium does not
  carry it: with its bus responder on (the default) its blocks are served, never laid
  out on a track.

## Timing, measured

Measured 2026-12-02, re-measured 2026-12-22: blocks 1-1599 after block 0, scaled by
1600/1599; a one-off probe, not in the tree. The //c Plus ROM boots a block 0 that
calls its own block driver (`$C50A`) for READ of blocks 0-1599 of A2DeskTop 1.5's 800K
volume, CPU at 1.0227 MHz (no accelerator), signed ProDOS (4:1) or HFS (2:1).

| Rotation model | 4:1 | 2:1 |
|---|---|---|
| Current: /ENBL high presets the motor latch off (ERS 699-0452-A § 3.2.4.3), the angle coasts, every call takes the ROM's MotorOn wait (`$E9C5-$EA02`: the strobe, then 16 × `$EE2D`, ~80 000 cycles at 1 MHz). Measured before the track layout of 2026-12-25 and not since | 304 882 664 cycles, 298.1 s, 190 551 a block (a turn plus ~4.4 sector times: the wait misses the next 4:1 sector) | 265 561 806 cycles, 259.7 s, 165 976 a block (the wait fits in the turn 2:1 already lost) |
| For comparison, motor latch ignoring /ENBL (2026-12-02 to 2026-12-22) | 99 774 259 cycles, 97.6 s, 62 359 a block, 5 turns a side | 253 616 938 cycles, 248.0 s, 158 511 a block, 14 turns a side |
| For comparison, angle re-anchored at every drive select (before 2026-12-02) | 177 681 284 cycles, 173.7 s, 111 051 a block, ~9 turns a 12-sector side | 177 681 095 cycles, the same |

- **Re-anchoring hides the order.** The firmware deselects the drive after every block
  (48 deselects, 0 motor-offs over 48 blocks); each READ then starts at the index and
  costs a fixed ~47 500 cycles plus its slot's position, whose sum over a track is the
  same for any permutation.
- **Why Apple formats Apple II disks 4:1.** [C] //c Plus ROM bank 1 `$EB97-$EC3x`
  denibblises the sector from the MIG's RAM into the caller's buffer AFTER the data
  field has passed (~22 000 cycles, ~21.5 ms, the largest PC bucket after the
  address-field wait `$E0C1-$E0DF`): longer than the ~13 ms a 2:1 track leaves before
  the next logical sector, shorter than the ~37.6 ms a 4:1 track leaves. With the motor
  still on, 2:1 costs a full turn a block and 4:1 none; the MotorOn wait costs that
  turn at 4:1 too.
- `iicplus_boot35` is the regression (its rotation check): 12 blocks of track 0 side 0,
  16.57 sector times a block at 4:1, 14.34 at 2:1 (4.38 and 14.52 without the /ENBL
  preset, 9.78 for both when re-anchored).
- Boot, same harness, A2DeskTop 1.5, measured 2026-12-02 and not since the preset: the
  ProDOS 8 banner at 3.829 s (5.784 s re-anchored), the last head movement of the
  DeskTop load (track 53) at 29.3 s (40.1 s).

Sessions and recordings across a layout change: a session saved mid-write keeps the
track's old cells (`appendSessionWriteState` stores them); one saved otherwise restores
onto a track rebuilt at the current order, same angle, another sector under it, which an
RWTS (it waits for the address field it wants) absorbs in at most one revolution. A `.pom2rec` that reads a synthesised 3.5" track
leaves its recording at the first fingerprint check that sees the difference and stops
with "the machine left the recording before cycle N" (`EmulationController_Input.cpp`).
