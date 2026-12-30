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

#pragma once

// NoSlotClock — Dallas DS1216E "SmartWatch" emulation.
//
// The DS1216E is a 28-pin socket that physically sits under a ROM chip
// and intercepts reads to the underlying ROM. It is the canonical
// "clock without using a slot" solution for the Apple //c (which has
// no expansion slots) and for any //e/II+ owner short on slot count.
//
// [B] Protocol — read off Dallas's OWN `DS1216E SmartWatch ROM 64/256K` data
// sheet, pp. 5-22..5-25 of the `1992 Dallas Semiconductor Product Data Book`
// (fetched 2026-11-01 from bitsavers, components/dallasSemiconductor/
// _dataBooks), and cross-checked against AppleWin's `NoSlotClock.cpp` (itself
// from Nick Westgate's csa2 post). Where the two differ the data sheet wins:
// AppleWin drops the write path entirely (NoSlotClock.cpp:139 @ d3c98bae,
// "our clock register is read-only"), and `NoSlotClock.cpp` says where
// POM2 follows the silicon instead. The register layout, the 12/24-hour mode
// bit and the one divergence POM2 keeps on purpose (the DAY register's
// oscillator / RESET control bits) are all quoted at `endTransfer`.
//
//   The host CPU drives the chip via reads to the protected address
//   range ($F800-$FFFF when sat under the Monitor ROM). Address bit
//   A2 selects the operation:
//
//     A2 = 0  → "write" cycle: feed the next 1-bit of the magic key.
//               The bit value comes from A0 (so $F800 sends 0,
//               $F801 sends 1, $F802 sends 0, $F803 sends 1, etc.).
//               64 consecutive matches transition the chip into
//               clock-readout phase.
//     A2 = 1  → "read" cycle: emit the next clock-register bit on D0.
//               During pattern-matching this also RESETS the matcher
//               (host reverting to readout from a half-walked key).
//
//   Mismatch behaviour: a single wrong A0 bit DISABLES further
//   writes — the matcher stays "dead" until the host issues an A2=1
//   read (or until system reset clears state). [B] p. 5-23, its own
//   words, under OPERATION: "If a match is not found, the pointer does
//   not advance and all subsequent write cycles are ignored", and "if a
//   read cycle occurs at any time during pattern recognition, the
//   present sequence is aborted and the comparison register pointer is
//   reset". A bad pattern is sticky; a read is the way out.
//
// Where the chip is probed depends on the machine, because it hides
// under whichever ROM the era's drivers walk:
//
//   II / II+        $F800-$FFFF (Monitor ROM), only while the LC maps
//                   ROM — they have no internal slot-3/8 ROM to sit
//                   under. Not AppleWin's gate, which also tests
//                   the write enable (Memory.cpp).
//   //e, //c-class  $C300-$C3FF and $C800-$C8FF, inside the
//                   INTCXROM / SLOTC3ROM branches — this is where
//                   the ProDOS No-Slot Clock drivers step the magic
//                   key; ProDOS 8 itself has none. [D] AppleWin
//                   Memory.cpp:903-909 @ d3c98bae (IsPotentialNoSlotClockAccess)
//                   answers $C8xx under INTCXROM only; POM2 also answers
//                   it under the INTC8ROM latch, where the internal ROM is
//                   selected too.
//
// POM2 hooks this class into `Memory::memRead` / `memWrite` for those
// windows when `nsclock_enable` is true (default on; the pass-through
// path is a no-op for software that doesn't trigger the magic key).
// Detail → DEV.md § No-Slot Clock.

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <functional>
#include <vector>

namespace pom2 {

class NoSlotClock
{
public:
    /// Time source. Defaults to `pom2::hostLocalTimeNow()` (HostClock.h: the host's local
    /// time, or a recording's own clock); tests swap a
    /// deterministic source via the second constructor, and the SDK can run
    /// the clock from emulated cycles (a callable, hence std::function).
    using TimeFn = std::function<std::tm()>;

    NoSlotClock();
    /// `zoneless`: true while `fn` hands out a time already in the machine's
    /// own zone, whose fields must not go through the host's (the SDK's clock:
    /// one state, two hosts in two time zones, one date).
    /// `centi`: the hundredths of `fn`'s second; without it register 0 stays 00.
    explicit NoSlotClock(TimeFn fn, std::function<bool()> zoneless = {}, std::function<int()> centi = {});

    void setEnabled(bool on)        { enabled_ = on; }

    /// The slot whose card ROM the chip ALSO sits under, or -1 for none.
    ///
    /// The chip answers under the motherboard ROM on every machine (the
    /// AppleWin placement: Monitor ROM on a II/II+, `$C300` + `$C800` on a
    /// //e / //c). That is where the //e drivers and the DOS 3.3-era II+
    /// patches look — and where NO ProDOS driver looks on a II+: SMT's 1991
    /// `NS.CLOCK.SYSTEM` and a2stuff's rework both scan slot 3's
    /// ROM, then slots 1 to 7 (`LDA $Cn00,Y` key walk, data on `$Cn04`), then
    /// `$C800` under INTCXROM. On a real II+ the SmartWatch goes under a peripheral card's ROM: a
    /// 28-pin one as it is, a 24-pin one (SSC, Videoterm) with its pins 1, 26, 27 and 28 joined
    /// ([E] ReActiveMicro wiki, "No-Slot Clock"), which is exactly the case those drivers were
    /// written for. `slot` names that card; `Memory` intercepts the slot's `$Cn00-$CnFF` reads
    /// and writes only while a card is plugged there. Setting
    /// `nsclock_slot`, default 1 (the fresh-install Grappler+).
    void setSlot(int slot)          { slot_ = (slot >= 1 && slot <= 7) ? slot : -1; }
    int  slot() const               { return slot_; }
    bool isEnabled() const          { return enabled_; }

    /// Called by `Memory::memReadSlowBody` for every read in the watched
    /// windows (`$F800-$FFFF` on a ][ / ][+, `$C300-$C3FF` and
    /// `$C800-$C8FF` on a //e / //c, and the `setSlot` card's
    /// `$Cn00-$CnFF`). `romByte` is what the ROM/RAM
    /// underneath would normally return. The intercept returns the
    /// byte the CPU actually sees: pass-through except during clock-
    /// readout phase, where D0 carries the next clock bit.
    uint8_t interceptRead(uint16_t addr, uint8_t romByte);

    /// WRITE cycles drive the SAME DS1216E state machine — the key bit
    /// rides on A0 of the ADDRESS, R/W is irrelevant to the matcher
    /// (AppleWin `CNoSlotClock::Write(address)` calls the identical
    /// ClockRead/ClockWrite pair). Some NSC drivers feed the 64-bit key
    /// with STA; with only the read hook they never unlocked the clock.
    void interceptWrite(uint16_t addr)
    {
        uint8_t discard = 0xFF;
        (void)interceptRead(addr, discard);
    }

    /// State accessor for UI / tests.
    enum class Phase { Idle, MatchingKey, ReadingClock };
    Phase   phase() const;
    int     keyBitsMatched() const  { return bitsMatched_; }
    int     clockBitsRead()  const  { return bitsRead_;    }

    /// Force a hardware-style reset: re-enables pattern matching and
    /// clears the matcher state. Not auto-called on CPU softReset
    /// because the DS1216E is battery-backed on real hardware and
    /// keeps state across resets.
    void    onReset();

    /// The comparison register, from Figure 1 of the DS1216E data sheet
    /// (p. 5-24): BYTE 0..7 = C5 3A A3 5C C5 3A A3 5C, "sent to the
    /// SmartWatch LSB to MSB", so packed little-endian here and shifted out
    /// from bit 0 ([B] page image). Matches [D] AppleWin NoSlotClock.h:73
    /// @ d3c98bae `kClockInitSequence`.
    /// Read the FIGURE, not the prose NOTE under it: that sentence lists
    /// only seven bytes ("C5, 3A, 5C, C5, 3A, A3, 5C") — it drops the first
    /// A3, and the bit table is the authority.
    static constexpr uint64_t kMagicKey = 0x5CA33AC55CA33AC5ULL;

    /// Snapshot / rewind. The chip is a bit-serial state machine walked
    /// across MANY CPU reads: a driver is typically 40-odd bits into the
    /// 64-bit magic key, or halfway through shifting a BCD date out, when
    /// a rewind frame is captured. Restoring RAM + PC without the matcher
    /// cursor resumed the driver mid-sequence against a chip that had
    /// silently moved (or reset) — the read-back date came out garbage and,
    /// because a mismatched bit is sticky, the clock then stayed dead for
    /// the session. `enabled_` is a USER setting and is deliberately not
    /// carried. Self-describing (magic + version); an unrecognised or
    /// truncated blob leaves the live chip untouched and returns false.
    void appendSnapshotState(std::vector<uint8_t>& out) const;
    /// commit=false only validates; live shifters/cursors remain unchanged.
    bool loadSnapshotState(const uint8_t* data, std::size_t len, bool commit = true);
    /// The length of the record at `data`, by its own version (0: not one).
    static std::size_t snapshotSize(const uint8_t* data, std::size_t len);

private:
    void    loadClockSnapshot();
    static std::tm defaultTimeFn();
    std::time_t toTime(std::tm& tm, bool zoned) const;
    std::tm     sampleTime(int& centi) const;   // one instant, both sources
    std::tm     addSeconds(std::tm tm, int64_t seconds) const;

    TimeFn   timeFn_       = nullptr;
    std::function<bool()> zoneless_;
    std::function<int()>  centi_;
    bool     enabled_      = true;
    int  slot_    = -1;
    bool     writeEnabled_ = true;     // false after a mismatched key bit
                                       //   (sticky; cleared by A2=1 read)
    bool     readingClock_ = false;    // 64-bit clock-out phase active
    uint8_t  bitsMatched_  = 0;        // 0..63 (key-feed progress)
    uint8_t  bitsRead_     = 0;        // 0..63 (clock-out progress)
    uint64_t clockShift_   = 0;        // shifted out LSB-first to D0
    // Setting the clock (DS1216 data sheet): after recognition each A2=0
    // access writes A0 into the register bit being transferred; the 64th
    // commits it. Bits not written keep the time the transfer started from.
    uint64_t writeShift_   = 0;
    bool     written_      = false;
    int64_t  offsetSec_    = 0;        // guest-set fields, as UTC, minus host time
    uint8_t  offsetCenti_  = 0;        // 0..99, on top of offsetSec_
    bool     set_          = false;    // a guest has set the clock
    bool     zoned_        = false;    // by a record before v4: fields in the host's zone
    // [B] DS1216E p. 5-24, Figure 2 (page image): hours bit 7 is a stored
    // 12/24-hour MODE, and DAY (register 4) is a counter of its own, not
    // derived from the date. Both are kept as the guest last wrote them.
    bool     twelveHour_   = false;    // hours read back in 12-hour form
    uint8_t  dowAdjust_    = 0;        // 0..6: written day minus derived day
    void     endTransfer();
};

}  // namespace pom2
