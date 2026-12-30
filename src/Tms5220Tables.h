// POM2 — adapted from MAME, BSD-3-Clause.
// Copyright Frank Palazzolo, Aaron Giles, Jonathan Gevaryahu, Raphael Nabet,
// Couriersud, Michael Zapf. See THIRD-PARTY.md and Tms5220Tables.h.
// [D] MAME src/devices/sound/tms5220.cpp:960-1373,1561-1664 @ mame0289 (2026-10-18).
// TMS5220C: native clock/80 synthesis, patent interpolation/lattice/DAC.
#pragma once
#include <cstdint>
namespace pom2::tmsdetail {
struct tms5100_coeffs
{
 int subtype;
 int num_k;
 int energy_bits;
 int pitch_bits;
 int kbits[10];
 unsigned short energytable[(1<<6)];
 unsigned short pitchtable[(1<<6)];
 int ktable[10][(1<<6)];
 int16_t chirptable[52];
 int8_t interp_coeff[8];
};
// Pitch and K1-K10: [B] TI TMS5220 VSP Data Manual (preliminary, June 1981),
// last page, "TMS 5220 CODING TABLE" (page image): the 64 pitch codes are
// equal, the 168 K values within 1/512. Energy: [B] US patent 4,335,277 Table IV
// column E (0, 1, 2, 3, 4, 6, 8, $0B ... $72, 0): the 16 codes are equal; TI's
// manual prints an RMS scale instead. Interpolation shifts: [B] same patent,
// Table I (page image), N = 8 8 8 4 4 2 2, then 1. Chirp: [D] MAME, as above,
// which says it matches a TMS5220CNL die (sum $3DA, as here); the patent's Table III is an older one.
static const struct tms5100_coeffs tms5220_coeff =
{
 128,
 10,
 4,
 6,
 { 5, 5, 4, 4, 4, 4, 4, 3, 3, 3 },
 { 0, 1, 2, 3, 4, 6, 8, 11, 16, 23, 33, 47, 63, 85,114, 0 },
 { 0, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 44, 46, 48, 50, 52, 53, 56, 58, 60, 62, 65, 68, 70, 72, 76, 78, 80, 84, 86, 91, 94, 98, 101, 105, 109, 114, 118, 122, 127, 132, 137, 142, 148, 153, 159},
 {
 { -501, -498, -497, -495, -493, -491, -488, -482, -478, -474, -469, -464, -459, -452, -445, -437, -412, -380, -339, -288, -227, -158, -81, -1, 80, 157, 226, 287, 337, 379, 411, 436 }, { -328, -303, -274, -244, -211, -175, -138, -99, -59, -18, 24, 64, 105, 143, 180, 215, 248, 278, 306, 331, 354, 374, 392, 408, 422, 435, 445, 455, 463, 470, 476, 506 }, { -441, -387, -333, -279, -225, -171, -117, -63, -9, 45, 98, 152, 206, 260, 314, 368 }, { -328, -273, -217, -161, -106, -50, 5, 61, 116, 172, 228, 283, 339, 394, 450, 506 }, { -328, -282, -235, -189, -142, -96, -50, -3, 43, 90, 136, 182, 229, 275, 322, 368 }, { -256, -212, -168, -123, -79, -35, 10, 54, 98, 143, 187, 232, 276, 320, 365, 409 }, { -308, -260, -212, -164, -117, -69, -21, 27, 75, 122, 170, 218, 266, 314, 361, 409 }, { -256, -161, -66, 29, 124, 219, 314, 409 }, { -256, -176, -96, -15, 65, 146, 226, 307 }, { -205, -132, -59, 14, 87, 160, 234, 307 },
 },
 { 0x00, 0x03, 0x0f, 0x28, 0x4c, 0x6c, 0x71, 0x50, 0x25, 0x26, 0x4c, 0x44, 0x1a, 0x32, 0x3b, 0x13, 0x37, 0x1a, 0x25, 0x1f, 0x1d, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
 { 0, 3, 3, 3, 2, 2, 1, 1 }
};
}
