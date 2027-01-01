// SPDX-License-Identifier: GPL-3.0-or-later
// DeckCounter — the cassette deck's three-digit counter and reel motion,
// derived from where the TAPE is (CassetteDevice::tapePositionSeconds /
// recordedSeconds), never from the host's frame time: a peripheral the user
// watches follows the machine's time (CLAUDE.md, host pacing). Counting UI
// frames would turn the reels while the machine is paused, run at x1 while
// the tape plays at x4, and count during a "decorative" FF that moves no
// program tape. GUI-free, so `cassette_deck_counter` pins it.

#ifndef POM2_DECK_COUNTER_H
#define POM2_DECK_COUNTER_H

#include <cmath>
#include <cstdint>

namespace pom2::deckcounter {

/// Tape seconds per counter tick. [F] A look, not a measurement: a home
/// deck's counter turns with the take-up reel, so its rate changes along the
/// tape; one tick every 1.5 s puts a 30-minute side near 999.
inline constexpr double kPlaySecPerTick = 1.5;

/// The digits shown for a tape at `positionSec`, the counter having been
/// reset (its button, a new tape) at `resetSec`. Wraps 999 -> 000 forward
/// and 000 -> 999 when the tape is rewound past the reset mark, as a
/// mechanical counter does.
inline std::uint32_t display(double positionSec, double resetSec)
{
    const double ticks = std::floor((positionSec - resetSec) / kPlaySecPerTick);
    if (!std::isfinite(ticks)) return 0;
    const double wrapped = ticks - 1000.0 * std::floor(ticks / 1000.0);
    return static_cast<std::uint32_t>(wrapped) % 1000u;
}

/// How far the reels turn, in radians, for the tape moving from `prevSec`
/// to `nowSec`: backwards on a rewind, not at all while the tape is still.
/// A jump (a tape swapped, a session loaded) turns them at most half a turn.
inline float reelTurn(double prevSec, double nowSec)
{
    constexpr double kRadPerSec = 4.0, kMaxTurn = 3.14159265;
    const double turn = (nowSec - prevSec) * kRadPerSec;
    if (!std::isfinite(turn)) return 0.0f;
    return static_cast<float>(turn > kMaxTurn ? kMaxTurn : turn < -kMaxTurn ? -kMaxTurn : turn);
}

} // namespace pom2::deckcounter

#endif // POM2_DECK_COUNTER_H
