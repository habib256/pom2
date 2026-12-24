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

// Pt3Tables — the ProTracker 3 note and volume tables. See the header for
// what they are; this file is only their data and where it came from.
//
// PROVENANCE (the tables are data the format defines, not code; both sources
// below are licence-compatible with POM2's GPL v3 all the same):
//
//   Note tables — [D] zxtune, src/module/players/aym/freq_tables.cpp
//     @ 736bf6006bb86993b3b256ac7fd47a572f8def19 (2026-11-18), LGPL-3.0,
//     by vitamin.caig — all seven PT3 tables, and Vortex Tracker's NATURAL
//     table 4 (added 2026-12-22), copied by a script, not by hand.
//   The four 3.4-3.5 tables are CORROBORATED by a second, independent source:
//     [D] Vince Weaver's pt3_lib, music/pt3_lib/pt3_lib_init.s in
//     github.com/deater/dos33fsprogs @ aa67034ee5389c661a69f5db5a40dae03661ed18,
//     dual-licensed 0BSD / GPL-2.0-only, which GENERATES them at run time
//     (12 seed periods, halved down the octaves, then a per-note +1 bitmask).
//     Its generator, re-run on 2026-11-29, reproduces zxtune's PT 3.4, ST,
//     ASM 3.4 and REAL 3.4 tables entry for entry. The three 3.3 tables
//     have zxtune and Bulba's pt3chk behind them (below; pt3_lib plays 3.4+
//     files only).
//   Volume tables — the 3.3/3.4 and 3.5 tables are identical in zxtune
//     (src/module/players/aym/vortex.cpp, same revision) and in pt3_lib's
//     listing (pt3_lib_init.s, same revision), checked by the same script,
//     and [C] Ivan Roshin's VolTableCreator — the Z80 routine of the
//     Spectrum player (ZXAYHOBETA/VTII10bG.asm), as transcribed to 6502 in
//     pt3_lib_init.s — regenerates both, cell for cell (re-derived in
//     tests/ay_keys_test.cpp). Volutar's C port (MIT, @ aaa5c321) has 11 at
//     3.3/3.4 [12][13]: a typo, the generator gives 10 (Pt3Player.h).
//   [C] S. V. Bulba, pt3chk.dpr (2002, bulba.untergrund.net pt3chk.7z,
//     "An analyzer of ZX Spectrum Pro Tracker 3 tables", built from PT3
//     3.31, 3.32se, 3.4r, 3.4f, 3.42m, 3.43mb, 3.5, 3.51, 3.57): the NINE
//     PT3 tables here (pt3chk has no NATURAL table) are identical, cell for
//     cell, to its PT_33_34r, PT_34_35, ST, ASM_34r, ASM_34_35, REAL_34r,
//     REAL_34_35, VolumeTable_33_34 and _35 (script comparison,
//     2026-12-10). [C] Vortex Tracker II trfuncs.pas
//     (Bulba's) @ ivanpirog/vortextracker 5be961f6 agrees for the 3.4-3.5
//     note tables and the 3.5 volume table (that repository carries no
//     licence: a witness only, nothing copied from it).
//   Naming, per Bulba's notes in the same file: "Pro Tracker note table is
//     same in all PT3.3x and PT3.4r", "ASMorPSC and RealSound note tables are
//     presented since PT 3.4x", "PT 3.4r has own (unique) ASMorPSC and
//     RealSound note tables". So kAsm33 / kReal33 are really PT 3.4r's (a
//     true 3.3x had tables #0 and #1 only), and 3.4r kept the OLD table #0
//     while POM2 (as zxtune) gives every version-4 file the new tables: the
//     header's one version digit cannot tell 3.4r from a later 3.4x. An
//     ambiguity of the format, documented, not a fixable bug.

#include "aykeys/Pt3Tables.h"

namespace aykeys::pt3 {

namespace {

constexpr uint16_t kPt33[96] = {
    0xC21, 0xB73, 0xACE, 0xA33, 0x9A0, 0x916, 0x893, 0x818, 0x7A4, 0x736, 0x6CE, 0x66D,
    0x610, 0x5B9, 0x567, 0x519, 0x4D0, 0x48B, 0x449, 0x40C, 0x3D2, 0x39B, 0x367, 0x336,
    0x308, 0x2DC, 0x2B3, 0x28C, 0x268, 0x245, 0x224, 0x206, 0x1E9, 0x1CD, 0x1B3, 0x19B,
    0x184, 0x16E, 0x159, 0x146, 0x134, 0x122, 0x112, 0x103, 0x0F4, 0x0E6, 0x0D9, 0x0CD,
    0x0C2, 0x0B7, 0x0AC, 0x0A3, 0x09A, 0x091, 0x089, 0x081, 0x07A, 0x073, 0x06C, 0x066,
    0x061, 0x05B, 0x056, 0x051, 0x04D, 0x048, 0x044, 0x040, 0x03D, 0x039, 0x036, 0x033,
    0x030, 0x02D, 0x02B, 0x028, 0x026, 0x024, 0x022, 0x020, 0x01E, 0x01C, 0x01B, 0x019,
    0x018, 0x016, 0x015, 0x014, 0x013, 0x012, 0x011, 0x010, 0x00F, 0x00E, 0x00D, 0x00C,
};
constexpr uint16_t kPt34[96] = {
    0xC22, 0xB73, 0xACF, 0xA33, 0x9A1, 0x917, 0x894, 0x819, 0x7A4, 0x737, 0x6CF, 0x66D,
    0x611, 0x5BA, 0x567, 0x51A, 0x4D0, 0x48B, 0x44A, 0x40C, 0x3D2, 0x39B, 0x367, 0x337,
    0x308, 0x2DD, 0x2B4, 0x28D, 0x268, 0x246, 0x225, 0x206, 0x1E9, 0x1CE, 0x1B4, 0x19B,
    0x184, 0x16E, 0x15A, 0x146, 0x134, 0x123, 0x112, 0x103, 0x0F5, 0x0E7, 0x0DA, 0x0CE,
    0x0C2, 0x0B7, 0x0AD, 0x0A3, 0x09A, 0x091, 0x089, 0x082, 0x07A, 0x073, 0x06D, 0x067,
    0x061, 0x05C, 0x056, 0x052, 0x04D, 0x049, 0x045, 0x041, 0x03D, 0x03A, 0x036, 0x033,
    0x031, 0x02E, 0x02B, 0x029, 0x027, 0x024, 0x022, 0x020, 0x01F, 0x01D, 0x01B, 0x01A,
    0x018, 0x017, 0x016, 0x014, 0x013, 0x012, 0x011, 0x010, 0x00F, 0x00E, 0x00D, 0x00C,
};
constexpr uint16_t kSt[96] = {
    0xEF8, 0xE10, 0xD60, 0xC80, 0xBD8, 0xB28, 0xA88, 0x9F0, 0x960, 0x8E0, 0x858, 0x7E0,
    0x77C, 0x708, 0x6B0, 0x640, 0x5EC, 0x594, 0x544, 0x4F8, 0x4B0, 0x470, 0x42C, 0x3FD,
    0x3BE, 0x384, 0x358, 0x320, 0x2F6, 0x2CA, 0x2A2, 0x27C, 0x258, 0x238, 0x216, 0x1F8,
    0x1DF, 0x1C2, 0x1AC, 0x190, 0x17B, 0x165, 0x151, 0x13E, 0x12C, 0x11C, 0x10A, 0x0FC,
    0x0EF, 0x0E1, 0x0D6, 0x0C8, 0x0BD, 0x0B2, 0x0A8, 0x09F, 0x096, 0x08E, 0x085, 0x07E,
    0x077, 0x070, 0x06B, 0x064, 0x05E, 0x059, 0x054, 0x04F, 0x04B, 0x047, 0x042, 0x03F,
    0x03B, 0x038, 0x035, 0x032, 0x02F, 0x02C, 0x02A, 0x027, 0x025, 0x023, 0x021, 0x01F,
    0x01D, 0x01C, 0x01A, 0x019, 0x017, 0x016, 0x015, 0x013, 0x012, 0x011, 0x010, 0x00F,
};
constexpr uint16_t kAsm33[96] = {
    0xD3E, 0xC80, 0xBCC, 0xB22, 0xA82, 0x9EC, 0x95C, 0x8D6, 0x858, 0x7E0, 0x76E, 0x704,
    0x69F, 0x640, 0x5E6, 0x591, 0x541, 0x4F6, 0x4AE, 0x46B, 0x42C, 0x3F0, 0x3B7, 0x382,
    0x34F, 0x320, 0x2F3, 0x2C8, 0x2A1, 0x27B, 0x257, 0x236, 0x216, 0x1F8, 0x1DC, 0x1C1,
    0x1A8, 0x190, 0x179, 0x164, 0x150, 0x13D, 0x12C, 0x11B, 0x10B, 0x0FC, 0x0EE, 0x0E0,
    0x0D4, 0x0C8, 0x0BD, 0x0B2, 0x0A8, 0x09F, 0x096, 0x08D, 0x085, 0x07E, 0x077, 0x070,
    0x06A, 0x064, 0x05E, 0x059, 0x054, 0x050, 0x04B, 0x047, 0x043, 0x03F, 0x03C, 0x038,
    0x035, 0x032, 0x02F, 0x02D, 0x02A, 0x028, 0x026, 0x024, 0x022, 0x020, 0x01E, 0x01D,
    0x01B, 0x01A, 0x019, 0x018, 0x015, 0x014, 0x013, 0x012, 0x011, 0x010, 0x00F, 0x00E,
};
constexpr uint16_t kAsm34[96] = {
    0xD10, 0xC55, 0xBA4, 0xAFC, 0xA5F, 0x9CA, 0x93D, 0x8B8, 0x83B, 0x7C5, 0x755, 0x6EC,
    0x688, 0x62A, 0x5D2, 0x57E, 0x52F, 0x4E5, 0x49E, 0x45C, 0x41D, 0x3E2, 0x3AB, 0x376,
    0x344, 0x315, 0x2E9, 0x2BF, 0x298, 0x272, 0x24F, 0x22E, 0x20F, 0x1F1, 0x1D5, 0x1BB,
    0x1A2, 0x18B, 0x174, 0x160, 0x14C, 0x139, 0x128, 0x117, 0x107, 0x0F9, 0x0EB, 0x0DD,
    0x0D1, 0x0C5, 0x0BA, 0x0B0, 0x0A6, 0x09D, 0x094, 0x08C, 0x084, 0x07C, 0x075, 0x06F,
    0x069, 0x063, 0x05D, 0x058, 0x053, 0x04E, 0x04A, 0x046, 0x042, 0x03E, 0x03B, 0x037,
    0x034, 0x031, 0x02F, 0x02C, 0x029, 0x027, 0x025, 0x023, 0x021, 0x01F, 0x01D, 0x01C,
    0x01A, 0x019, 0x017, 0x016, 0x015, 0x014, 0x012, 0x011, 0x010, 0x00F, 0x00E, 0x00D,
};
constexpr uint16_t kReal33[96] = {
    0xCDA, 0xC22, 0xB73, 0xACF, 0xA33, 0x9A1, 0x917, 0x894, 0x819, 0x7A4, 0x737, 0x6CF,
    0x66D, 0x611, 0x5BA, 0x567, 0x51A, 0x4D0, 0x48B, 0x44A, 0x40C, 0x3D2, 0x39B, 0x367,
    0x337, 0x308, 0x2DD, 0x2B4, 0x28D, 0x268, 0x246, 0x225, 0x206, 0x1E9, 0x1CE, 0x1B4,
    0x19B, 0x184, 0x16E, 0x15A, 0x146, 0x134, 0x123, 0x113, 0x103, 0x0F5, 0x0E7, 0x0DA,
    0x0CE, 0x0C2, 0x0B7, 0x0AD, 0x0A3, 0x09A, 0x091, 0x089, 0x082, 0x07A, 0x073, 0x06D,
    0x067, 0x061, 0x05C, 0x056, 0x052, 0x04D, 0x049, 0x045, 0x041, 0x03D, 0x03A, 0x036,
    0x033, 0x031, 0x02E, 0x02B, 0x029, 0x027, 0x024, 0x022, 0x020, 0x01F, 0x01D, 0x01B,
    0x01A, 0x018, 0x017, 0x016, 0x014, 0x013, 0x012, 0x011, 0x010, 0x00F, 0x00E, 0x00D,
};
constexpr uint16_t kReal34[96] = {
    0xCDA, 0xC22, 0xB73, 0xACF, 0xA33, 0x9A1, 0x917, 0x894, 0x819, 0x7A4, 0x737, 0x6CF,
    0x66D, 0x611, 0x5BA, 0x567, 0x51A, 0x4D0, 0x48B, 0x44A, 0x40C, 0x3D2, 0x39B, 0x367,
    0x337, 0x308, 0x2DD, 0x2B4, 0x28D, 0x268, 0x246, 0x225, 0x206, 0x1E9, 0x1CE, 0x1B4,
    0x19B, 0x184, 0x16E, 0x15A, 0x146, 0x134, 0x123, 0x112, 0x103, 0x0F5, 0x0E7, 0x0DA,
    0x0CE, 0x0C2, 0x0B7, 0x0AD, 0x0A3, 0x09A, 0x091, 0x089, 0x082, 0x07A, 0x073, 0x06D,
    0x067, 0x061, 0x05C, 0x056, 0x052, 0x04D, 0x049, 0x045, 0x041, 0x03D, 0x03A, 0x036,
    0x033, 0x031, 0x02E, 0x02B, 0x029, 0x027, 0x024, 0x022, 0x020, 0x01F, 0x01D, 0x01B,
    0x01A, 0x018, 0x017, 0x016, 0x014, 0x013, 0x012, 0x011, 0x010, 0x00F, 0x00E, 0x00D,
};
// Table 4, Vortex Tracker's "IvanRochin NATURAL Cmaj/Am" (a just-intonation
// scale). [D] zxtune freq_tables.cpp:187-199 @ 736bf600 (TABLE_NATURAL_SCALED,
// LGPL-3.0, copied by a script like the tables above); [C] Vortex Tracker II
// trfuncs.pas:566-575 @ 5be961f6 has the same 96 values (a witness only:
// that repository carries no licence). [F] VT's comment above the table reads
// "//3041280 //1520640 MHz", and the values agree: 1520640 / (16 × 1728) = 55.000 Hz, an exact A.
// What clock a table-4 tune assumes is not settled. Settled by: a
// .vt2 text module using table 4, with its ChipFreq= line.
constexpr uint16_t kNatural[96] = {
    2880, 2700, 2560, 2400, 2304, 2160, 2025, 1920, 1800, 1728, 1620, 1536,
    1440, 1350, 1280, 1200, 1152, 1080, 1013,  960,  900,  864,  810,  768,
     720,  675,  640,  600,  576,  540,  506,  480,  450,  432,  405,  384,
     360,  338,  320,  300,  288,  270,  253,  240,  225,  216,  203,  192,
     180,  169,  160,  150,  144,  135,  127,  120,  113,  108,  101,   96,
      90,   84,   80,   75,   72,   68,   63,   60,   56,   54,   51,   48,
      45,   42,   40,   38,   36,   34,   32,   30,   28,   27,   25,   24,
      23,   21,   20,   19,   18,   17,   16,   15,   14,   14,   13,   12,
};
constexpr uint8_t kVol33[256] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1,
    0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2,
    0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3,
    0, 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 4,
    0, 0, 0, 1, 1, 1, 2, 2, 3, 3, 3, 4, 4, 4, 5, 5,
    0, 0, 0, 1, 1, 2, 2, 3, 3, 3, 4, 4, 5, 5, 6, 6,
    0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7,
    0, 0, 1, 1, 2, 2, 3, 3, 4, 5, 5, 6, 6, 7, 7, 8,
    0, 0, 1, 1, 2, 3, 3, 4, 5, 5, 6, 6, 7, 8, 8, 9,
    0, 0, 1, 2, 2, 3, 4, 4, 5, 6, 6, 7, 8, 8, 9, 10,
    0, 0, 1, 2, 3, 3, 4, 5, 6, 6, 7, 8, 9, 9, 10, 11,
    0, 0, 1, 2, 3, 4, 4, 5, 6, 7, 8, 8, 9, 10, 11, 12,
    0, 0, 1, 2, 3, 4, 5, 6, 7, 7, 8, 9, 10, 11, 12, 13,
    0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
};
constexpr uint8_t kVol35[256] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1,
    0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2,
    0, 0, 0, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 3, 3, 3,
    0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4,
    0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 4, 5, 5,
    0, 0, 1, 1, 2, 2, 2, 3, 3, 4, 4, 4, 5, 5, 6, 6,
    0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7,
    0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8,
    0, 1, 1, 2, 2, 3, 4, 4, 5, 5, 6, 7, 7, 8, 8, 9,
    0, 1, 1, 2, 3, 3, 4, 5, 5, 6, 7, 7, 8, 9, 9, 10,
    0, 1, 1, 2, 3, 4, 4, 5, 6, 7, 7, 8, 9, 10, 10, 11,
    0, 1, 2, 2, 3, 4, 5, 6, 6, 7, 8, 9, 10, 10, 11, 12,
    0, 1, 2, 3, 3, 4, 5, 6, 7, 8, 9, 10, 10, 11, 12, 13,
    0, 1, 2, 3, 4, 5, 6, 7, 7, 8, 9, 10, 11, 12, 13, 14,
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
};

}  // namespace

uint16_t notePeriod(int table, int version, int note)
{
    if (note < 0) note = 0;
    if (note > 95) note = 95;
    // [D] zxtune vortex.cpp GetFreqTable (lines 403-421) @ 736bf600: version
    // 3.3 or older takes the 3.3 tables; 3.4 and later take the 3.4-3.5 ones.
    // ST has a single table. Table 4 is Vortex Tracker's "IvanRochin NATURAL
    // Cmaj/Am" ([C] Vortex Tracker II trfuncs.pas:514-519, 566-575 @ 5be961f6;
    // zxtune TABLE_NATURAL_SCALED, the same 96 values). A number past 4 is no
    // table: zxtune (protracker3_compiled.cpp:337-344) plays table 0, and so
    // does POM2 (the caller says so); Vortex Tracker's GetNoteFreq would play
    // NATURAL for any value >= 4 (trfuncs.pas:710-718) — the two readings
    // differ only there. Until 2026-12-22 table 4 played as table 0 too.
    const bool old = version <= 3;
    switch (table) {
    case 1:  return kSt[note];
    case 4:  return kNatural[note];
    case 2:  return old ? kAsm33[note] : kAsm34[note];
    case 3:  return old ? kReal33[note] : kReal34[note];
    default: return old ? kPt33[note] : kPt34[note];
    }
}

uint8_t volume(int version, int channelVolume, int amplitude)
{
    channelVolume &= 0x0F;
    amplitude &= 0x0F;
    // [D] zxtune vortex.cpp @ 736bf600 and pt3_lib_init.s @ aa67034e agree:
    // the 3.3/3.4 table for versions up to 4, the 3.5 table after.
    const uint8_t* t = version <= 4 ? kVol33 : kVol35;
    return t[channelVolume * 16 + amplitude];
}

}  // namespace aykeys::pt3
