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

// StockTimeline — maps the machine's CPU-cycle counter onto the STOCK
// timeline (cycles of the unaccelerated bus clock), for a sound card that
// stamps its writes and has them replayed on the audio thread.
//
// Extracted 2026-11-29 from SamCard, which had it inline, so the A.L.F.
// music card (AlfMusicCard) stamps on the same axis by the same rules
// instead of growing a second copy that would drift.
//
//     stock(cycle) = cycle * ratio + offset
//
// re-based at every clock change so the axis never jumps (only its slope
// changes from the current cycle on — the split SpeakerDevice::
// setCpuClockAt makes), and re-anchored on a time jump. Identity on a stock
// machine. The audio thread replays stamps at `replayHz()`, the stock rate:
// replaying at the accelerated clock re-timed writes already queued (a Zip
// dropping its 52 ms slot slow-down after the last write played the tail of
// every S.A.M. utterance ~4x fast).
//
// The stock axis is EMULATED time (2026-11-30). `ratio` is the stock clock
// over the MACHINE clock (setMachineCpuClock: the standard times any
// accelerator, never the speed menu's pacing), and `replayHz()` is the stock
// clock times the pacing k (HostPacing.h): the conversion to host samples is
// the one place the speed menu acts. Until then the ratio was taken against
// the PACED clock, so a stamp was host time: the S.A.M. came out right by
// accident (a DAC level has no pitch of its own), the A.L.F. kept its pitch
// at x2 while its tempo doubled (its chips count stamps), and its latch-
// collision count depended on the host's pacing. A host that never gives
// the machine clock (a hand-built card) keeps the paced one, as before.
//
// Not thread-safe: CPU thread only (the card's bus accesses and the clock
// fan-out both run under stateMutex).

#ifndef POM2_STOCK_TIMELINE_H
#define POM2_STOCK_TIMELINE_H

#include "HostPacing.h"

#include <cstdint>

namespace pom2 {

class StockTimeline
{
public:
    double toStock(uint64_t cycle) const
    {
        const double s = static_cast<double>(cycle) * ratio_ + offset_;
        return s > 0.0 ? s : 0.0;
    }
    /// The stamp of a write landing on CPU cycle `cycle`.
    uint64_t stamp(uint64_t cycle) const
    {
        return static_cast<uint64_t>(toStock(cycle) + 0.5);
    }

    /// The PACED CPU clock changed (an accelerator, the speed menu,
    /// PAL/NTSC). `now` is the bus counter. Returns the replay rate to hand
    /// the audio side. It sets the axis's slope only while no machine clock
    /// has been given.
    double setCpuClock(double hz, uint64_t now)
    {
        if (!(hz > 0.0)) return replayHz();
        pacedHz_ = hz;
        // k moves with the MACHINE clock's call, which the controller makes
        // right after this one: computed here, it paired the new paced clock
        // with the old machine one and published a rate off by the
        // accelerator's factor for that moment (bug hunt 2026-12-09).
        if (!(machineHz_ > 0.0)) rebase(pacedHz_, now);
        return replayHz();
    }
    /// The MACHINE clock changed (an accelerator, PAL/NTSC — never the speed
    /// menu): the slope of the axis from `now` on.
    double setMachineCpuClock(double hz, uint64_t now)
    {
        if (!(hz > 0.0)) return replayHz();
        machineHz_ = hz;
        pacing_ = pom2::hostPacing(pacedHz_, machineHz_);
        rebase(machineHz_, now);
        return replayHz();
    }
    /// The video standard's nominal clock: the stock axis.
    double setStandardClock(double hz, uint64_t now)
    {
        if (!(hz > 0.0)) return replayHz();
        stockHz_ = hz;
        const double clock = stampClockHz();
        rebase(clock > 0.0 ? clock : hz, now);
        return replayHz();
    }

    /// A rewind / snapshot load moved the counter: the offset an accelerator
    /// left is anchored on the counter the jump landed on, or a restore to a
    /// lower one stamped every write 0 (bug hunt 2026-11-18).
    void onTimeJump(uint64_t now)
    {
        offset_ = static_cast<double>(now) * (1.0 - ratio_);
    }

    /// The rate stamps are replayed at, in stamps per HOST second: the stock
    /// clock once given (else the CPU clock, else 0 — never given, the
    /// caller keeps its default), times the speed menu's pacing k. Exactly
    /// the stock clock at x1.
    double replayHz() const
    {
        const double base = stockHz_ > 0.0 ? stockHz_ : stampClockHz();
        return base * pacing_;
    }
    /// Stock cycles per CPU cycle (1 on a stock machine).
    double ratio() const { return ratio_; }

private:
    /// The clock the CPU cycles are counted at: the machine's once given,
    /// else the paced one, else 0.
    double stampClockHz() const { return machineHz_ > 0.0 ? machineHz_ : pacedHz_; }
    double pacing_ = 1.0;   ///< k, set with the machine clock (setMachineCpuClock)

    void rebase(double cpuHz, uint64_t now)
    {
        const double newHz = stockHz_ > 0.0 ? stockHz_ : cpuHz;
        const double ratio = newHz / cpuHz;
        if (ratio != ratio_) {
            const double at = toStock(now);
            ratio_  = ratio;
            offset_ = at - static_cast<double>(now) * ratio;
        }
    }

    double pacedHz_   = 0.0;   // 0 = never given
    double machineHz_ = 0.0;   // 0 = never given: the paced clock stamps
    double stockHz_   = 0.0;   // 0 = never given: follow the CPU clock
    double ratio_   = 1.0;
    double offset_  = 0.0;
};

} // namespace pom2

#endif // POM2_STOCK_TIMELINE_H
