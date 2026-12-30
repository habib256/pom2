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

// a2heaven's FASTChip //e — a 65C02 running from its own SRAM at up to
// 16.6 MHz, cabled into the 6502 socket from any slot. To the machine it is
// what a Zip Chip is, a CPU-socket accelerator (CpuSocketAccelerator.h);
// it differs in its registers, which sit at $C06A-$C06F.
//
// From the FASTChip IIe User's Guide v0.06 (a2heaven.com, 18 July 2017),
// "Programmer's Reference", pp. 22-25:
//
//   $C06A  W  $6A four times in a row unlocks; $A6 locks ([F] what breaks the
//             run: here another value at $C06A only, not a write elsewhere, as
//             the Zip's manual says of the Zip). [B] p. 22 (text
//             layer): "While unlocked, any write other than $A6 or $6A will
//             initiate an indefinate syncronous sequence" (sic). The Guide
//             does not say what that is. [F] Inferred from Zip's manual, which
//             has the same sentence for $C05A and adds "(turns off the High
//             Speed Mode) setting the system to normal Apple speed": POM2 runs
//             at the stock clock, still unlocked, the registers closed, until
//             $C06B is written or a RESET. The speed register keeps its value
//             and $A6 only locks. [D] izapple2 cardFastChip.go: it just locks.
//             Settled by: $00 to $C06A unlocked, then a timed loop.
//   $C06B  W  any byte enables the registers (once unlocked)
//          R  bit 7 = the FASTChip is there and enabled
//   $C06C  RW slot speeds, bit n = slot n fast (1) or normal (0)
//   $C06D  RW the speed: 0 = off (the motherboard's 6502), 1-40 = 0.20 to
//             16.6 MHz (the table on p. 23; 9 = 1.00 MHz)
//   $C06E  RW configuration register index; $C06F RW its data:
//             0 speed, 1 slot speeds, 2 speaker delay (NONE FAST NORMAL
//             MUSIC HIFI), 3 joystick delay (NONE SHORT LONG), 4-7 the
//             RamFactor / RamWorks emulations and the backlight (kept, inert)
//
// The usual sequence ([B] the Guide's ENABLE / SET_SPEED, pp. 24-25, text layer;
// [C] 4cade @ be5ce928 hw.accel.a:367-376): unlock, write $C06B, write $C06D, lock
// with $A6. The speed survives the lock; the registers answer only while enabled.
//
// Slow-downs: an access to a slot marked normal, or to the speaker / the
// paddles while their delay is not NONE, runs the next stretch at 1 MHz.
// [B] The Guide gives one length, p. 14 (text layer): in "FAST" sound mode
// "a 1 ms delay is added to the timing loop". [F] The others have none, and
// that one may not mean a 1 ms stretch at 1 MHz, so POM2 uses
// the Zip Chip's (MAME apple2e.cpp: 52 ms after a slot access, 5 ms after a
// speaker or paddle one) for every setting other than NONE, FAST included,
// and its rule that a shorter window does not end a longer one.
//
// Machines: a //e only (the CpuSocketAccelerator default, fitsAppleII false).
// [B] User's Guide v0.06 p. 26 (page image), FAQ: "you can use FASTChip //e
// only on Apple //e, Enhanced //e or compatible clones … compatibility with
// the Apple II/II+ is not guaranteed". On a ][ / ][+ it stays installed and
// inert (multiplier 1.0), so the setting follows the user back to a //e.
//
// CPU: [B] the Guide, p. 4 (text layer), "FASTChip //e consists of a
// 65C02/65C816 CPU"; p. 11 (text layer), speed "Off" means "the Apple //e
// uses the original 6502/65C02 CPU and clock speed on the Apple //e
// motherboard". So at any speed but Off the program runs on the board's
// 65C02 (or 65C816), and an unenhanced //e would execute 65C02 code then.
// The board of the Guide carries a 65C02: its control panel names the CPU in
// the title, "FASTChip //e Control Panel - 65C02" ([B] pp. 11-18, page
// images, firmware 0.3c). Not modelled: POM2 leaves the CPU alone
// (runsOwn65C02 false), because the switch would follow the speed register,
// where the Zip's is fixed. [F] What a 65C816 board does with the 65C02's
// extra opcodes. Settled by RMB0 ($07) and PHX ($DA) run at speed 9 on one.

#ifndef POM2_FAST_CHIP_H
#define POM2_FAST_CHIP_H

#include "CpuClock.h"
#include "CpuSocketAccelerator.h"

#include <array>

namespace pom2 {

class FastChip final : public CpuSocketAccelerator
{
public:
    static constexpr uint8_t kSpeedOff   = 0;
    static constexpr uint8_t kSpeed1MHz  = 9;
    static constexpr uint8_t kSpeedMax   = 40;    // 16.6 MHz
    static constexpr int     kSlotDelayMs  = 52;  // the Zip Chip's (see above)
    static constexpr int     kShortDelayMs = 5;

    /// MHz for a speed register value (0 = off: the stock clock).
    static double speedMHz(uint8_t value);

    ReadResult ioRead(uint8_t low, uint64_t now, uint8_t stateByte, uint64_t stockNow) override;
    void   ioWrite(uint8_t low, uint8_t value, uint64_t now) override;
    double cpuSpeedMultiplier(uint64_t now) const override;
    uint64_t stockCyclesBetween(uint64_t from, uint64_t to) const override;
    uint64_t speedChangeAt(uint64_t now) const override
    { return now < slowUntil_ ? slowUntil_ : kNoChange; }
    void   onReset(uint64_t now) override;
    void   appendSnapshotState(std::vector<uint8_t>& out) const override;
    bool   validateSnapshotState(const uint8_t* data, std::size_t len) const override;
    bool   loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// A slow-down past one second of stock time is no window this chip
    /// opens (its longest is tens of milliseconds): it ends now.
    void   boundRestoredDeadline(uint64_t now) override
    {
        if (slowUntil_ > now + static_cast<uint64_t>(stockHz_)) slowUntil_ = now;
    }

    void setStockClockHz(double hz) { if (hz > 0) stockHz_ = hz; }
    /// The speed saved in the chip's configuration — what it starts at.
    void setPowerOnSpeed(uint8_t v) { powerOnSpeed_ = v > kSpeedMax ? kSpeedMax : v; }
    uint8_t powerOnSpeed() const { return powerOnSpeed_; }

    // Diagnostics / tests.
    bool    unlocked() const { return unlocked_; }
    bool    enabled() const { return enabled_; }
    uint8_t speed() const { return config_[0]; }
    uint8_t slotMask() const { return config_[1]; }
    bool    delayActive(uint64_t now) const { return now < slowUntil_; }
    bool    forcedNormal() const { return forcedNormal_; }

private:
    void slowFor(int ms, uint64_t now);
    double multiplier() const;

    double   stockHz_ = static_cast<double>(POM2_CPU_CLOCK_HZ);
    uint8_t  powerOnSpeed_ = kSpeedMax;
    bool     unlocked_ = false;
    int      unlockCount_ = 0;
    bool     enabled_ = false;
    bool     forcedNormal_ = false;         // the $C06A "synchronous sequence"
    uint8_t  index_ = 0;                    // $C06E
    std::array<uint8_t, 8> config_{};       // [0] speed, [1] slot mask, [2] speaker, [3] joystick, …
    uint64_t slowUntil_ = 0;
};

} // namespace pom2

#endif // POM2_FAST_CHIP_H
