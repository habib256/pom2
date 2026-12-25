// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// Sony35Gcr — the Apple 800K 3.5" GCR *read* path, as one pure module.
//
// Two things in POM2 have to turn Sony GCR cells back into 512-byte ProDOS
// blocks, and they arrive at the cells from opposite directions:
//
//   * `Sony35Drive` — the guest wrote them, a track at a time, through the
//     IWM; `decodeAndCommit` folds them back into the mounted image.
//   * `Disk35Image` — a WOZ/MOOF capture keeps its cells (the Sony drive
//     reads them and writes flux into them) and is also decoded here once,
//     at LOAD time, into blocks for the block services.
//
// The decode is identical either way and is a port of MAME
// `flopimg.cpp:2109 @ mame0289 extract_sectors_from_track_mac_gcr6` (address field
// D5 AA 96 + track/sector/side/format/checksum, data field D5 AA AD + 175
// 4-in-3 GCR groups + the three-way running checksum + DE AA).
// [B] Apple 699-0285-A (Dec 1984) App. B sheet 34 of 39 (page image): the
// header is "D5 AA 96 Trk Sect Side Fmt ChkSum DE AA"; Side "decoded bit 5 =
// 0 for side 0, 1 for side 1", "decoded bit 0 is the high-order bit of the
// track number"; the checksum XORs the track, sector, side and format
// fields — what decodeSectors checks. Keeping one
// copy is the point of this file: a second transcription of the tables and
// the checksum walk is a second thing to get subtly wrong.

#ifndef POM2_SONY35_GCR_H
#define POM2_SONY35_GCR_H

#include <cstdint>
#include <functional>
#include <vector>

namespace pom2 {
namespace sony35 {

/// Sectors on 3.5" track `t` (0..79) — the 5 zones, 12/11/10/9/8.
/// [B] Apple 699-0452-A 800K Double-Sided Drive ERS (Sep 1986), App. B
/// "Sector Format", sheet 39 of 47 (page image; bitsavers
/// pdf/apple/disk/sony/MP-F51_specs/669-0452-A_800K_Double-Sided_ERS_Sep86.pdf
/// — the file name says 669) format table: tracks 0-15 12
/// sectors, 16-31 11, 32-47 10, 48-63 9, 64-79 8; the same in the SWIM Chip
/// User's Reference (Apple, Jan 1988) p. 6.
/// [D] MAME ap_dsk35.cpp:368 @ mame0289 — `int ns = 12 - (track/16);`
/// (the `apple35_sectors_per_track[]` table went in dc57db5ceb, 2022-09-25).
constexpr int sectorsForTrack(int track) { return 12 - (track / 16); }

// ── How a block image is laid down on the disk ──────────────────────────────
//
// A .po / .2mg holds blocks, not a track: the drive synthesises the track,
// and two things in it are the FORMAT's, not the drive's — the physical
// order of the sectors (the interleave) and the format byte every address
// field carries (interleave | $20 when double-sided). They differ by the
// machine that formatted the disk:
//
// [B] Apple II Technical Note UniDisk 3.5 #4, "Accessing Macintosh Disks"
//     (rev. November 1988): "The Macintosh uses a 2:1 physical block
//     interleave; the UniDisk 3.5 uses a 4:1 interleave." — and "Macintosh
//     MFS disks are single sided; UniDisk 3.5 disks are double sided."
// [B] Apple, "Specification for 3.5 inch single sided disk drive", drawing
//     699-0285-A (Dec. 1984), App. B "Sector Format", sheets 33-34 of 39:
//     the format byte's "decoded bit 5 = 0 for single-sided formats", "decoded
//     bits 0-4 define the format interleave: standard 2:1 interleave formats
//     have a 2 in this field"; at 2:1, "0-6-1-7-2-8-3-9-4-10-5-11" (12
//     sectors) down to "0-4-1-5-2-6-3-7" (8) — sectorInSlot's order.
// [A] Applesauce flux captures, every address field decoded (files, hashes:
//     DEV.md § SmartPort 3.5" stack): Macintosh Pascal 1.0 (Apple 690-5010-A,
//     400K) $02 on all 800 sectors, SimCity 1.2 (800K) $22 on all 1600, both
//     2:1; Apple IIgs System Disk 3.1 (800K) $24 on all 1600, 4:1 — each in
//     sectorInSlot's order in all five zones.
// [A] A disk written by a UniDisk 3.5 (robertrico/a2m2053_controller @
//     9eb1d0f, docs/captures/m3 scan7_driveA_caps, scan5_drive2; decoded
//     2026-12-24): $24, and sectorInSlot's 4:1 order in all five zones.
//     Sectors about 6120 cells apart (6096 here, Sony35Drive.cpp), one gap of
//     6950 to 7460 at the seam; address mark to data mark 160 cells, as here.
// [B] Apple IIGS Firmware Reference (Addison-Wesley, 1987) p. 141,
//     SetInterleave: "sets the sector interleave to be layed down on the disk
//     by the Format call", $01 to $0C; p. 148, WriteTrk: "Interleave ($62): set
//     physical interleave"; p. 147, Format: both heads are formatted before
//     the head steps. p. 140, Fig. 7-8: the address field is track, sector,
//     sides, format, checksum.
// [C] UniDisk 3.5 drive ROM (8 KB at $E000): INIT, $E7BC, sets IntLeave ($62)
//     to 4 and FormSides ($63) to $80; $E3F0-$E416 builds the slot table
//     (below); $E417-$E460 writes the format byte as $62, OR $20 when $63
//     says double-sided — $24.
// [C] Apple //c Plus ROM, bank 1: the formatter sets its interleave ($CE10)
//     to 4 at $E603, builds the same table at $E54F-$E598 and the format byte
//     as $CE10 | $20 at $E534-$E54D.
// [D] MAME ap_dsk35.cpp `apple_gcr_format::load` @ mame0289 lays every image
//     at 2:1 with $22 / $02 — a Macintosh disk, whatever the volume. POM2
//     does not follow it for an Apple II disk: B and C above outrank it.
struct GcrFormat {
    int interleave = 4;          ///< n:1 — the next sector `interleave` slots on
    uint8_t formatByte = 0x24;   ///< the address field's format byte
};

/// The format of a block image, decided from the strongest evidence it holds:
///  1. `declaredFormatByte` (-1 = none) — DiskCopy 4.2's header byte +081,
///     which a DiskCopy image converted by POM2 keeps (TwoImgHeader.h).
///     [B] Apple II File Type Note $E0/$0005 (May 1992): "$12 = 400K",
///     "$22 = >400K Macintosh (DiskCopy uses this value for all Apple II
///     disks not 800K in size, and even for some of those)", "$24 = 800K
///     Apple II disk". Only $24 on 800K is taken: $12 says "400K", not whose,
///     and $22 is not evidence against an Apple II disk — both fall to 2.
///     This is DiskCopy's HEADER code, not the address field's format byte:
///     DiskCopy says $12 for a 400K disk whose address fields carry $02.
///  2. The volume (`block0`, `block2`: 512 bytes each, or null): a Macintosh
///     master directory block in block 2 — HFS $4244 ("BD") or MFS $D2D7 at
///     its first word — means a Macintosh disk. [B] Inside Macintosh: Files
///     (1992) ch. 2, "Master Directory Blocks": "For HFS volumes, this field
///     contains $4244; for the obsolete flat MFS volumes, this field contains
///     $D2D7"; [B] Inside Macintosh (1984), File Manager: "Logical block 2 of
///     the volume begins the master directory block"; [B] Technical Note
///     TN1150: "An HFS volume always contains a Master Directory Block (MDB),
///     at offset 1024 bytes."
///  3. 800K: a Macintosh volume is 2:1, $22; anything else (ProDOS, Pascal,
///     CP/M, blank) an Apple II disk, 4:1, $24 — the formatters' default.
///     [F] The Apple II 3.5 Disk Controller card also offers ProDOS "800K
///     2:1" (Owner's Guide p. 37, below); a disk made that way is drawn and
///     synthesised 4:1. No block image records the choice; settled per disk
///     by a capture.
///  4. 400K: 2:1, $02, whatever the volume. The single-sided disk is the
///     Macintosh's (the Tech Note above; $02 at 2:1 is [B] 699-0285-A and [A]
///     the Macintosh Pascal capture, both above); the one single-sided format Apple's
///     Apple II 3.5 Disk Controller card offers is that Mac 400K disk at 2:1
///     ([C] ROM 341-0438-A, format table $EF55 entry 2 = interleave 2, and
///     $F044 `cpx #$02 / bne / stz $63` = single-sided), and its address fields
///     carry $62 | ($20 if double-sided) = $02 ([C] $F251-$F25A, the rule
///     the UniDisk applies at $E43C-$E443). A UniDisk told SetSides(single)
///     would write 4:1 with $04 — a CONTROL call away from its default, which
///     no image records. [F] Whether such ProDOS 400K disks exist; settled by
///     a capture of one.
///  5. 1.44 MB (2880 blocks, MFM, no format byte): 2:1 — [B] Apple II 3.5 Disk
///     Controller Card Owner's Guide (Apple, 1991) p. 37: the ProDOS choices
///     are "1440K 2:1", "1440K 1:1", "800K 2:1", "800K 4:1", and "Make sure
///     that the default interleave option of 2:1 is highlighted"; [C] its ROM
///     sets $62 = 2 for that default ($F008), on the branch $EFE9 takes when
///     the drive's sense register $F reads low — HD media: [D] MAME
///     floppy.cpp:3309-3310 @ mame0289, register $F = `is_2m()`, which the
///     SuperDrive model (mfd75w, :3494-3503) answers true for SSDD/DSDD media
///     and false for DSHD. A FAT boot sector (block 0
///     ending $55 $AA — [B] Microsoft FAT Specification, 2005, p. 10:
///     "Set to 0x55 (at byte offset 510) and 0xAA (at byte offset 511)") or
///     an HFS / MFS volume: 1:1. [A] Flux captures, every ID field decoded:
///     two Macintosh HFS disks (All The Right Type 1.5.2 HD; Apple's Color
///     StyleWriter 2500 Disk 1) and a PC FAT one (Simple Simon Says:
///     Christmas for Windows R2) carry sectors 1..18 in order on all 160
///     tracks (files, hashes: DEV.md). [C] MS-DOS 4.0 FORMAT (Microsoft's
///     published source, FORMAT.ASM `LoadSectorTable`) fills the track table
///     with IDs 1, 2, 3 ...; the BIOS hands it in that order to INT 13h
///     AH=05h (MSIOCTL.INC `FORMATRETRY`). [F] The Mac's own MFM formatter:
///     the Mac captures are duplicated disks; settled by a capture of a disk
///     the Finder initialised.
GcrFormat formatFor(uint32_t blockCount, const uint8_t* block0, const uint8_t* block2,
                    int declaredFormatByte = -1);

/// The logical sector in physical `slot` (0 = the first after the index) of a
/// track of `n` sectors (up to 18) laid down at `interleave`:1, and the
/// inverse; -1 out of range. The formatters' own algorithm ([C] UniDisk 3.5
/// ROM $E3F0, //c Plus ROM $E54F): logical 0 in slot 0, each next logical
/// `interleave` slots on, wrapping, to the next free slot when that one is
/// taken. 4:1 on 12 sectors: 0 3 6 9 1 4 7 10 2 5 8 11. At 2:1 it is MAME's
/// `si = (si + 2) % ns; if (si == 0) si++;` on every zone.
int sectorInSlot(int slot, int n, int interleave);
int slotOfSector(int sector, int n, int interleave);

/// Block index of (track, head, logical sector) in the flat 1600-block
/// ProDOS payload. [B] Apple 699-0452-A 800K ERS (1986), App. B sheet 39
/// of 47 (page image): "These blocks are to be interleaved with side 0 blocks in a
/// cylinder fashion (blocks 0-11 will be on side 0, track 0, blocks 12-23
/// will be on side 1 track 0, etc)". [D] MAME `apple_gcr_format::load` (ap_dsk35.cpp:366-386
/// @ mame0289):
/// linear by track, then head, then sector.
int blockIndexFor(int track, int head, int sector);

/// One byte per bit-cell (0/1) → the self-synced disk-byte stream, as the
/// IWM's shifter would see it. [D] MAME `flopimg.cpp:1533-1551 @ mame0289` alignment.
std::vector<uint8_t> nibblesFromCells(const std::vector<uint8_t>& cells);

/// Expand WOZ-style PACKED bits (MSB first) into the one-byte-per-cell form
/// `nibblesFromCells` takes. `bitCount` may be shorter than 8*len.
std::vector<uint8_t> cellsFromPackedBits(const uint8_t* data, std::size_t len,
                                         uint32_t bitCount);

/// A decoded sector: `data` is the 512-byte block (the 12 tag bytes ahead of
/// it are dropped, as the ProDOS payload has no room for them).
using SectorSink = std::function<void(int track, int head, int sector,
                                      const uint8_t* data)>;

/// Walk `nib` and hand every sector that passes BOTH checksums to `sink`.
/// Returns the number of sectors delivered.
///
/// `expectTrack >= 0` filters to that track — what `Sony35Drive` wants,
/// since it knows where its head is and a stray address field from a
/// neighbouring track would commit blocks the guest never wrote. Pass -1 to
/// accept whatever the address fields say; the file loaders pass the track
/// they are walking (Disk35Image).
int decodeSectors(const std::vector<uint8_t>& nib, int expectTrack,
                  const SectorSink& sink);

/// Where a sector lies on a track of bit cells: the cells its address field
/// (D5 AA 96) and its data field (D5 AA AD, checksum and epilogue included)
/// begin at and the cell the data ends at, from the track's cell 0; a field
/// that crosses it ends past `cells.size()`. `data` = `end` = 0: an address
/// with no data field behind it.
struct SectorSpan { int track = 0, head = 0, sector = 0; std::size_t address = 0, data = 0, end = 0; };
/// Every sector whose address field checks, as `decodeSectors` reads it — for
/// a picture: the data is not checked.
std::vector<SectorSpan> locateSectors(const std::vector<uint8_t>& cells);

}  // namespace sony35
}  // namespace pom2

#endif  // POM2_SONY35_GCR_H
