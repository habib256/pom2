// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A2rFlux — an Applesauce A2R flux capture of a 5.25" disk turned into a WOZ
// 2.1 image with FLUX tracks, which DiskImage already plays at the true
// drive clock (DiskImageWozFlux.cpp). A2R is the preservation capture: the
// raw flux of each quarter track, usually more than one revolution. A WOZ
// flux track is one looped revolution.
//
// [B] A2R 2.x reference (applesaucefdc.com/a2r2-reference/, v2.0.1,
//     fetched 2026-11-24): "A2R2" header, INFO (disk type 1 = 5.25"), STRM
//     captures (location in quarter tracks, type 1 timing / 2 bits /
//     3 xtiming, an estimated loop point), 125 ns ticks, a byte per
//     transition with 255 continuing the count.
// [B] A2R 3.x reference (applesaucefdc.com/a2r/, v3.0, fetched 2026-11-24):
//     "A2R3", INFO drive type 1 = 5.25" SS at 0.25 step, RWCP captures with
//     a resolution in picoseconds a tick (62.5 ns by default) and the index
//     signals of the capture, and SLVD: an already "solved" single
//     revolution a track, with the neighbouring Locations its flux also
//     covers (Mirror Distance Outward/Inward, +3/+4, fetched 2026-12-22).
// [B] WOZ 2.1 reference (applesaucefdc.com/woz/reference2/): INFO v3
//     flux_block / largest_flux_track, the FLUX map (TMAP's shape), TRKS
//     entries whose bit count is a byte count for flux, 125 ns ticks.
//
// An A2R 3 capture that did not start on the index takes its turn and its
// angles from two index signals (turnFromIndex). A lone signal is the turn
// unless the flux repeats better elsewhere; then the track is looped near
// 300 rpm and the note warns.
//
// Prefer SLVD unless only the raw captures can preserve a synchronized
// index. Rank raw captures by readable sectors, starting with the longest.
// For a damaged standard data field with intact marks, compare complete
// turns and splice a checksum-valid copy when all readable copies agree.
// On synchronized captures, try an adjacent quarter track at the same
// angle if the centered captures cannot supply the field.
// Decode the merged track again before accepting the repair.
// Match repeated flux around the index signal, estimated loop point or
// nominal turn. Keep a measured index when there is too little overlap.
// Keep the index position in P2PH (WozFluxPhase.h) so POM2 can align FLUX
// streams without adding a transition at the index. Other WOZ readers can
// still read the FLUX streams and may ignore those positions.
// [F] The refinement (a 512-transition window compared by absolute
//     difference) is POM2's; Applesauce's own solver is not documented.
//     Settled by: comparing a converted capture's revolution against the
//     SLVD Applesauce wrote for the same track.

#ifndef POM2_A2R_FLUX_H
#define POM2_A2R_FLUX_H

#include <cstdint>
#include <string>
#include <vector>

namespace pom2::a2r {

bool looksLikeA2r(const std::vector<uint8_t>& bytes);

/// Convert. `note` says what came out (version, tracks, how each loop was
/// found). False with the reason: not an A2R, a 3.5" or PC capture, no
/// timing capture, a damaged chunk, or a disk beyond the WOZ loader's limits.
bool toWoz(const std::vector<uint8_t>& a2r, std::vector<uint8_t>& woz,
           std::string& note, std::string& error);

} // namespace pom2::a2r

#endif // POM2_A2R_FLUX_H
