// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

// DiskFormatMap — which parts of a 5.25" track a stock DOS 3.3 RWTS would
// read, for the Disk Inspector's "Formats" picture: the flux of standard
// sectors in the density colours, everything else in warm ones, the way the
// flux imagers show a copy-protected disk.
//
// A track's flux (DiskImage::fluxEvents, LSS cycles of 0.5 µs) becomes bit
// cells (one per 4 µs, the interval rounded), the cells become disk bytes
// through the Disk II's shift register (a byte is complete when bit 7 is
// set), and the bytes are read as RWTS reads them:
//
//   [C] DOS 3.3 RWTS, read off the System Master (680-0210-A) T0 S2-S3
//       (booted at $3600, run at $B600 on a 48K machine; the addresses
//       below are the $B600 ones):
//       RDADR16 ($B944) — prologue D5 AA 96, four 4-and-4 pairs (volume,
//       track, sector, checksum = their XOR), then it checks DE ($B990)
//       and AA. A field naming another track is refused by the caller.
//       READ16 ($B8DC) — LDY #$20 / DEY / BEQ error: the data prologue
//       D5 AA AD must arrive within 31 nibble reads of being called, then
//       342 6-and-2 nibbles + a checksum nibble whose running XOR is 0,
//       then DE ($B934) and AA.
//   [C] DOS 3.2 RWTS, read off its System Master (DOS32STD.d13, the test
//       media), track 0 file offsets $2FD-$3BF: the same code for 13
//       sectors — prologue D5 AA B5, four 4-and-4 pairs, then DE ($3B1) and
//       AA; READ13 ($2FD) the same LDY #$20 window, D5 AA AD, $9A (154) +
//       256 5-and-3 nibbles, the checksum nibble, then DE ($355) and AA.
//   [C] Where the 31 reads start: POM2 running each master's own RWTS
//       through its boot (pom2_headless --trace-file), from the LDA that
//       returns the address field's AA to READ's first LDA $C08C,X — 96 CPU
//       cycles on DOS 3.3 (87 reads, all equal), 91 on DOS 3.2 (30 reads).
//       The first read returns the byte still held in the data register
//       then, else the next one to finish; a finished byte is held 8 CPU
//       cycles, 16 when two zero cells follow it ([C] Apple's P6 PROM, the
//       windows lss_window_probe measured — DEV § DiskIICard).
//       So a data field is READ's when its D5 is one of the 31 bytes from
//       that first one. The delay runs from RDADR's read of the AA, and its
//       LDA $C08C,X / BPL loop (4 + 3 cycles) reads a finished byte 0 to 6
//       cycles after its last cell — where in that loop the byte lands is
//       set by the drive's and the CPU's clocks, so it changes from one
//       revolution to the next. RWTS retries a failed read (the DEC $0578 /
//       BPL loop around RDADR16 at $BDC9), so a data field counts as read
//       when READ finds it from the earliest first read OR the latest one:
//       the window runs from the first byte of the one to the 31st of the
//       other.
//
// Every nibble gets a kind. Standard: Sync (self-sync $FF), Address, Data,
// Gap (between those: sync bytes read out of step after a splice, and up to
// three other bytes). Warm:
// NonStandard (valid bytes RWTS will not take: a field without DE AA where
// RWTS looks for it — taken up to the next D5 AA, so the shorter fields of
// a custom format keep their marks —, a wrong track number, a data field
// too far from its address field, long runs of anything else), Damaged (a
// field with DOS's layout, DE AA in place, whose bytes or checksum are
// wrong) and Invalid (three or more zero cells in a row).
//   [C] The map is stricter than RWTS: RDADR16 decodes ((a<<1)|1)&b with no
//       clock-bit check (System Master $B976-$B97E) and READ16 has no
//       validity check of its own, so a pair or a data nibble RWTS would
//       accept may be labelled BadNibble here.
//   [C] No byte of the 6-and-2 or 5-and-3 tables, no prologue or epilogue
//       byte, and no 10-cell sync byte holds three zero cells in a row, so
//       no byte RWTS writes does; a splice between two writes can (pinned by disk_format_map).
//   [B] Beneath Apple DOS (Worth & Lechner, Fourth Printing May 1982), ch.
//       3, read on the page images of archive.org item Beneath_Apple_DOS_OCR
//       (PDF pp. 19, 25, 31): p. 3-20, DOS 3.3 "The high
//       bit must still be set, but now the byte may contain one (and only
//       one) pair of consecutive zero bits"; p. 3-14, the P6 PROM's "state
//       machine" was changed, "now allowing two consecutive zero bits";
//       p. 3-8, DOS 3.2.1's nine-bit sync was "due to the hardware's
//       inability to always detect two consecutive zero bits".
//   [B] Why three zero cells are not relied on: Sather, Understanding the
//       Apple II (OCR). P. 9-11: with too much space between field reversals
//       "the MC3470 starts putting out false read pulses". P. 9-26: "your time
//       reference is unstable and your read interface can't do it anyway";
//       ZEROs in a row that read reliably: "Two." The 3.3 sequencer itself
//       "will handle more than two" (p. 9-32).
//
// Some formats RWTS does not take are named instead of left unknown. DOS's own
// sectors behind other marks, and the 10-sector 4-and-4 layouts of SSG and
// Nibbles Away II, are found by what they hold (SectorFields.h, with their
// sources). A disk with its own 6-and-2 table is not named: a track alone does
// not say which table it is. And RW18, the 18-sector routine of Roland Gustafsson that Broderbund's titles load. It
// stays NonStandard (orange), with its track and sector; Damaged if its data
// field is whole but its checksum fails.
//   [C] Measured on the woz-a-day images (4am), not read in a document: nine of
//       the local set hold it, 1 817 sectors (Airheart, Prince of Persia and its
//       demo, Tetris, The Last Ninja, Wings of Fury, Where in the USA is Carmen
//       Sandiego, Bank Street Writer III and Plus). Six sectors a track:
//       D5 9D, then track, sector and check as one 6-and-2 nibble each, their XOR 0,
//       then AA; FF FF; an ID byte (A4, A9, 9C, A6 or 96 by title); 1 024
//       6-and-2 nibbles (768 bytes); a nibble making their XOR 0; D4.
//   [D] Casso Rw18Format.h @ 01dbe292 reads the same layout, but says the ID
//       byte is never a 6-and-2 nibble: A6 and 96 are.
//   [F] Whether RW18 itself insists on the FF FF. Settled by: disassembling its
//       reader at $D000 in one of these titles.

#ifndef POM2_DISK_FORMAT_MAP_H
#define POM2_DISK_FORMAT_MAP_H

#include <array>
#include <cstdint>
#include <vector>

namespace pom2::surface {

enum class Format : uint8_t {
    NoFlux,       // no transition in this slice
    Sync, Address, Data, Gap,              // what RWTS reads
    NonStandard, Damaged, Invalid,         // what it does not
};

/// Why a slice is NonStandard or Damaged.
enum class FormatWhy : uint8_t {
    None,
    Checksum,     // the field's checksum fails
    BadNibble,    // a byte outside the field's encoding table
    Epilogue,     // not DE AA after the field
    WrongTrack,   // an address field naming another track
    BadSector,    // a sector number beyond the format's
    Orphan,       // a data field no standard address field leads to
    Unknown,      // bytes that are none of the fields above
    Rw18,         // a field of Broderbund's RW18
    AlteredMarks, // a DOS sector announced by other bytes than DOS's
    FourAndFour,  // a 10-sector layout with 4-and-4 data (SSG, Nibbles Away II)
};

/// The part of a named non-DOS sector a slice belongs to.
enum class FieldPart : uint8_t { None, Address, Data };

struct FormatSlice {
    Format kind = Format::NoFlux;
    FormatWhy why = FormatWhy::None;
    int8_t sector = -1;      // a field's sector, when it has one
    uint8_t track = 0xFF;    // what an address field names
    bool sector13 = false;   // a 13-sector (5-and-3) field
    FieldPart part = FieldPart::None;
    bool rw18 = false;       // of an RW18 sector
};

bool isStandard(Format f);

/// One revolution of a track — `events` the transitions in [0, period),
/// sorted, `period` in LSS cycles — as `bins` slices clockwise from the index,
/// the same as surface::capture. `physicalTrack` is the whole track the head
/// stands on (DiskImage::wholeTrackOf), which an address field must name.
std::vector<FormatSlice> classifyTrack(const std::vector<int>& events, int period,
                                       int physicalTrack, int bins);

/// What a slice is, in a few words, for the tooltip.
const char* formatLabel(const FormatSlice& slice);
const char* formatWhyLabel(FormatWhy why);

/// The warm scales, 0..50 transitions as densityColor: orange for
/// NonStandard, red for Damaged / Invalid.
std::array<uint8_t, 3> nonStandardColor(unsigned count);
std::array<uint8_t, 3> damagedColor(unsigned count);

}  // namespace pom2::surface

#endif
