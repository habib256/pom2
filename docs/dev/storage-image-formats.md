# 5.25" image formats: detection, 13-sector, slot classification

How a file is recognised as a disk, which skew and envelope it gets, and which
controller takes it.

Files: `src/DiskImage.{h,cpp}`, `src/DiskImage_WriteBack.cpp`, `src/TwoImg.h`,
`src/DiskIIBootRom13.h` · WOZ: [storage-woz.md](storage-woz.md) · archives and
URLs: [storage-media-source.md](storage-media-source.md)

## Format detection

`loadFile(path)` slurps once and dispatches by content (`detectFormat()`,
`enum ImageKind`). Order: MacBinary strip → 2IMG envelope → WOZ magic →
35×6656 NIB → 35×6384 CNib2 → 116 480-byte 13-sector → 143 360-byte sector.
Unknown → false and a specific `lastError`.

| Step | Rule |
|---|---|
| Skew sniff (143 360) | Looks for the ProDOS volume-directory key block at `file[0x400]` (`.po`) and `file[0xB00]` (`.dsk`); overrides the extension when only the other position fits. Predicate: `prev=0`, plausible `next`, storage_type `$F`, name chars in `A-Z 0-9 .` |
| 2IMG | 64 B header: format byte (0 DOS, 1 ProDOS, 2 NIB), dataOffset, dataLength, flags: bit 31 locked/WP; bit 8 = volume number in bits 0-7 valid; bit 0 counts as WP only while bit 8 is clear (`TwoImg.h`). Raw header and trailer are kept in `twoImgHeaderRaw`/`twoImgTrailerRaw` and re-emitted by `saveDirty()`, so the envelope stays byte-identical |
| MacBinary | 128 B prefix stripped (AppleWin predicate: `b[0]==0`, name length [1..63], terminator and reserved zeros) **only** when stripping turns an unrecognised length into a recognised one or exposes 2IMG/WOZ magic: ordinary images match the predicate by chance |
| CNib2 (35×6384) | Padded to 6656 a track on load with `$FF` (sync), or `$00` past a track already cut to one turn (`cutToOneTurn`); truncated to 6384 on save |
| Volume number | Per image (2IMG flags, or default `$FE`), through `nibblizeTrack(track, sectors, vol, skew)` |

Pinned: `disk_image_smoke`, `disk_skew_sniff_smoke`, `disk_2mg_smoke`,
`disk_2mg_writeback_smoke`, `disk_macbinary_smoke`, `disk_cnib2_smoke`,
`disk_refuse_smoke`.

## Which controller: `classifyDiskForSlot`

Returns `DiskSlotClass` = `Floppy525/Sony35/Hdv` for the positional-disk CLI, the
kiosk scan, drag-and-drop autoboot and the Disk Library's scan
(`DiskLibrary_ImGui::rescanInto`: every file with a library extension, `.2mg`
included; a `.woz` is listed in both floppy tabs, and the Floppy Emu tab lists
every library extension without sorting).

| File | Class |
|---|---|
| `.hdv`, any 512-aligned size | HDV |
| `.dsk` of exactly 409600, 819200 or 1474560 bytes | Sony 3.5" |
| `.image` of those sizes, up to 4095 bytes more for a header | Sony 3.5" |
| larger raw `.po` or `.image`, whole 512-byte blocks up to 65536 | HDV (what `pom2_disk new X.po --prodos --blocks N` writes) |
| `.2mg`, payload 143360 / 232960 / 223440 | 5.25" |
| `.2mg`, payload 409600 / 819200 / 1474560 | 3.5" |
| `.2mg`, any other 512-multiple | HDV |

**`.2mg` is classified by parsing the header, never by the file size**
(`read2mgPayloadLength`: magic, `dataOff`/`dataLen` at bytes 24/28, validated
against the real length). The envelope allows an arbitrary data offset and a
comment/creator trailer, as `Block512Backing` parses it; size arithmetic
refuses ordinary CiderPress output. Data may start at 52, after the short
header the loaders also take. A file that is not a readable 2IMG falls back to
size heuristics, so a malformed envelope degrades instead of breaking. Pinned:
`cli_kiosk`.

## Mount and boot: `insertAndBootImage`

The single mount+boot entry point (`MainWindow.*`), behind the positional-disk CLI, the
kiosk and drag-and-drop. It auto-plugs a missing
controller (`ensureHdvCardForBoot()` / `ensureSmartPortCardForBoot()`,
session-local, never persisted) and **honours `bootFromSlot`'s `bool`**: that
call degrades to a plain cold boot when the card has no `$Cn01/03/05` JSR
trio, so reporting "booted" without checking it is a lie the user sees as a
BASIC prompt. For the same reason a drop with no main ROM loaded is refused up
front, and held until there is one (`DiskWaitingForRom`).

## 13-sector (5-and-3, before DOS 3.3)

DOS 3.1/3.2/3.2.1: 35×13×256 = **116 480 B**, `Dos32_13`, always DOS order.
`loadSectorImageFromBuffer` calls `nibblizeTrack13` and sets
`sectorsPerTrack_=13` (`is13Sector()`).

- **Encoding** as MAME `formats/ap2_dsk.cpp` `a2_13sect_format`
  (`:306-376 @ mame0289`): `nibblizeTrack13/writeDataField13`, `kTranslate5[32]`,
  address prologue `D5 AA B5`, data prologue `D5 AA AD`, 411-nibble data;
  write-back by `decodeNibbles13/kUntranslate5`; interleave
  `sector = (i*10)%13`. The sync gaps are POM2's own: 14 + 5 ten-cell `$FF`
  where MAME lays 40 + 11 nine-bit bytes. Byte-for-byte round trip pinned by
  `d13_roundtrip_smoke`.
- **Boot PROM**: Apple's 341-0009 (`roms/disk2_13.rom`) when present, else
  POM2's own (`DiskIIBootRom13.h`), served at `$Cn00` while **drive 1** holds a
  13-sector disk (the drive both PROMs boot):
  `serving13_ = drive 1 is 13s && bootRom13Loaded`. POM2's page leaves phase 0
  energised at the hand-over, as 341-0009 does (`$Cn3E-$Cn52`; pinned
  `diskii_boot13`).
- **A 13-sector disk in either drive forces the bit-level LSS**: the 341-0009
  read loop is tighter than the legacy 32-cycle gate. The read sequencer stays
  the 16-sector one (Apple's P6 341-0028 when `diskii_p6.rom` is loaded, else
  `ownSequencerStep`): the LSS is encoding-agnostic, 5-and-3 is decoded in
  software by the boot PROM and the DOS 3.2 RWTS. Pinned: `dos32_boot_trace`.
