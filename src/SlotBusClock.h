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

// SlotBusClock — converts elapsed CPU cycles into ticks of the SLOT BUS
// clock (phase 0), for a card whose chips hang off that line rather than
// off the CPU.
//
// Why it exists (bug hunt 2026-09-29, round three). The Mockingboard's and
// the Phasor's 6522s are clocked by the slot's phase-0 line, and so are
// their AYs' pin-20 CLOCK. An accelerator (TransWarp, the //c+'s on-board
// 4x) speeds the 6502 up; it does not speed phase 0 up. [D] MAME
// a2mockingboard.cpp:153-206 @ mame0289 clocks the 6522s and AYs at a
// fixed 1 022 727 Hz literal (NTSC phase 0, even on its PAL machines),
// whatever the CPU does. POM2 handed those
// cards the ACCELERATED clock through `setCpuClock` and ticked the VIAs
// once per CPU cycle, so under a TransWarp every AY note came out 3.5x
// sharp and every VIA-T1-paced tune played 3.5x fast.
//
// The card keeps the CPU clock for what IS measured in CPU cycles (its
// emuCycles replay cursor) and asks this divider how many bus ticks a
// span of CPU cycles is worth. The bus clock comes from
// `SlotPeripheral::setStandardClock`; until that is called the divider
// follows the CPU clock (ratio 1), which is the pre-fix behaviour and what
// a hand-built card in a test expects.
//
// Not thread-safe: the owner guards it with its own card mutex.

#pragma once

#include "CpuClock.h"

#include <cstdint>

namespace pom2 {

class SlotBusClock
{
public:
    void setCpuClock(double hz)
    {
        if (hz > 0.0) { cpuHz_ = hz; recompute(); }
    }
    void setBusClock(double hz)
    {
        if (hz > 0.0) { busHz_ = hz; recompute(); }
    }

    /// Bus ticks elapsed over `cpuCycles` CPU cycles. The fractional
    /// remainder is carried, so a long run of short spans (one per MMIO
    /// access) sums to exactly what one long span would. Ratio 1 — every
    /// machine without an accelerator — returns its input untouched.
    uint64_t busTicks(uint64_t cpuCycles)
    {
        // Time that passes at ratio 1 leaves no remainder: this is where a
        // carry from an accelerated stretch is dropped (see recompute()).
        if (ratio_ == 1.0) { frac_ = 0.0; return cpuCycles; }
        const double t = static_cast<double>(cpuCycles) * ratio_ + frac_;
        const uint64_t n = static_cast<uint64_t>(t);
        frac_ = t - static_cast<double>(n);
        return n;
    }

    /// `busTicks` without consuming: where a span that is still running
    /// (an access inside an instruction) lands, from the carried remainder.
    uint64_t peekBusTicks(uint64_t cpuCycles) const
    {
        if (ratio_ == 1.0) return cpuCycles;
        return static_cast<uint64_t>(static_cast<double>(cpuCycles) * ratio_ + frac_);
    }

    /// Bus ticks per CPU cycle: < 1 under an accelerator above the stock
    /// clock, > 1 under one set below it (a Zip at $C05D = $84).
    double ratio() const { return ratio_; }
    /// The carried remainder: machine state under an accelerator. A restore
    /// that kept the live one ran a 6522 timer one tick off the timeline it
    /// restored (a netplay rollback on a //c Plus at 4 MHz, 2026-11-24).
    double fraction() const { return ratio_ == 1.0 ? 0.0 : frac_; }
    void setFraction(double f) { frac_ = (ratio_ == 1.0 || !(f >= 0.0 && f < 1.0)) ? 0.0 : f; }
    /// The bus clock in Hz (the CPU clock while no bus clock was given).
    double busHz() const { return busHz_ > 0.0 ? busHz_ : cpuHz_; }

private:
    // The carry is NOT dropped here when the ratio lands on 1: the fan-out
    // (EmulationController::applyClockLocked) hands a card the PACED clock
    // first and the machine's right after, and a card that feeds both into
    // this divider passes through bus/paced on the way. When the speed
    // menu's k times the accelerator's multiplier is exactly 1 (a FASTChip at
    // 2.00 MHz under 50 % slow motion), that transient ratio was 1 and wiped
    // up to a tick of 6522 / 6840 phase — at that pacing and not at x1, a
    // difference the guest could see (the host-pacing law, CLAUDE.md). A
    // remainder is dropped instead when time actually runs at ratio 1
    // (busTicks), and reads as none meanwhile (fraction / peekBusTicks), so
    // a machine whose ratio is really 1 behaves exactly as before.
    void recompute()
    {
        ratio_ = (busHz_ > 0.0) ? busHz_ / cpuHz_ : 1.0;
    }

    double cpuHz_ = static_cast<double>(POM2_CPU_CLOCK_HZ);
    double busHz_ = 0.0;     // 0 = not given: follow the CPU clock
    double ratio_ = 1.0;
    double frac_  = 0.0;
};

} // namespace pom2
