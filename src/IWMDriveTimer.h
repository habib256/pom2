// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#pragma once

#include "CpuClock.h"

namespace pom2 {

// Delay from L4 clear to drive disable, in stock bus cycles. Both the IWM
// and the 5.25-inch shadow use this clock. Mechanical coast is separate.
// [A] UncleBernie, Applefritter node 33721 #74 (comment 111007, rev B):
// LATCH selects 4,063 vs 8,322,815 FCLK independently of ASYNC. MOTIM
// bypasses both. The 8,322,817/8,322,818 readings after RESET (#46) give
// the same first observable bus cycle at seven FCLK per cycle.
// [B] Apple spec rev 19 p. 8 and 343-0041-A sheet 10 (page images) give
// 2^23 +/- 100 with LATCH clear. The measured long count is outside it.
// [B] SWIM Chip User's Reference p. 12 (page image): "If the latch mode bit
// is set the timer is not guaranteed to count up to 2^23"; mode bit 5
// (test) makes it 100 ms instead of 1 s: not modelled.
// US 4,742,448 col. 6 gives only a nominal 0.5 ms with LATCH set.
// [F] This models the rev B bench interval. Repeat with /ENBL and FCLK
// after a transfer and on rev A to resolve the reported history dependence.
// [B] Not modelled: on rev A, a mode write that clears MOTIM within the
// timeout turns the drive back on for the full period (Apple, Protocol
// Converter Code for A//c, 04-JUN-85, PAGES 32 and 44, page images).
// [F] Rev B on that write: settle with /ENBL on a scope.
constexpr int iwmDisableCycles(uint8_t mode)
{
    if (mode & 0x04) return 0;
    const int ticks = (mode & 0x01) ? 4'063 : 8'322'815;
    constexpr int perCycle = POM2_IWM_TICKS_PER_CPU_CYCLE;
    return (ticks + perCycle - 1) / perCycle;
}

} // namespace pom2
