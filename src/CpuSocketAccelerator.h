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

// CpuSocketAccelerator — the seam between Memory and an accelerator that
// sits in the 6502 SOCKET rather than in a slot (the Zip Chip, the FASTChip //e, the //c Plus's built-in Zip). A slot
// accelerator (TransWarp) is a SlotPeripheral and reaches the bus through
// SlotBus's snoop; a socket one has no slot, so Memory calls it directly.
//
// Header-only and abstract on purpose: Memory.cpp is linked by dozens of
// test targets, and calling through this interface keeps every one of them
// free of a link dependency on the implementation (same reason the clock
// fan-out in EmulationController goes through SlotPeripheral virtuals).
//
// Every hook is on the $C000-$C0FF I/O path, which is already the slow
// path (memReadSlowBody / memWrite above $C000); nothing here touches the
// RAM fast path (docs/PERFORMANCE.md §§ 8.2/8.5).

#ifndef POM2_CPU_SOCKET_ACCELERATOR_H
#define POM2_CPU_SOCKET_ACCELERATOR_H

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pom2 {

class CpuSocketAccelerator
{
public:
    virtual ~CpuSocketAccelerator() = default;

    /// What a $C0xx READ should do.
    struct ReadResult {
        bool    answer = false;          ///< the chip drives the data bus
        bool    skipMotherboard = false; ///< and the motherboard switch does NOT act
        uint8_t value = 0;
    };

    /// A read of $C000+`low` at CPU cycle `now`. `stateByte` is the
    /// STATEREG-like summary of the //e paging switches (on a ][ / ][+ the
    /// //e-only ones read 0), only meaningful for low == $5E (Memory
    /// computes it only then). `stockNow` is the
    /// same instant on the machine's CRYSTAL (Memory::videoAccessCycle):
    /// what a chip register that taps PH0 counts, whatever the 6502's
    /// speed — the Zip's $C05B bit 7.
    virtual ReadResult ioRead(uint8_t low, uint64_t now, uint8_t stateByte,
                              uint64_t stockNow) = 0;

    /// A write of `value` to $C000+`low`. It reaches the motherboard as
    /// well (MAME calls `do_io` on every one) unless staysInChip.
    virtual void ioWrite(uint8_t low, uint8_t value, uint64_t now) = 0;

    /// Asked before ioWrite, and after an ioRead that answered: the chip
    /// keeps this access to itself and the motherboard switch does NOT act. `pc` is the 6502's program counter at
    /// the access, which names the instruction.
    virtual bool staysInChip(uint8_t low, uint64_t now, uint16_t pc)
    { (void)low; (void)now; (void)pc; return false; }

    /// An unlock sequence is under way: Memory then reports a write outside
    /// $C000-$C0FF through cancelUnlock (Memory::noteUnlockWrite).
    virtual bool unlockUnderWay() const { return false; }
    virtual void cancelUnlock() {}

    /// The 6502 clock multiplier at `now` (1.0 = stock).
    virtual double cpuSpeedMultiplier(uint64_t now) const = 0;
    /// How many STOCK-clock cycles the CPU span [from, to) is worth — for a
    /// device whose time is the machine's crystal, not the 6502's (the //c+
    /// IWM's drive-disable delay). Default: no acceleration, one for one.
    virtual uint64_t stockCyclesBetween(uint64_t from, uint64_t to) const
    { return to > from ? to - from : 0; }
    /// The CPU cycle at which the multiplier will next change BY ITSELF — a
    /// slow-down window running out — or kNoChange. The controller ends its
    /// slice there, so the chip speeds up again on the first instruction
    /// boundary at or after it, whatever the host's pacing made of the tick
    /// (Memory::cyclesToAcceleratorChange). Changes an ACCESS makes are
    /// caught at the access (Memory::accelRead / accelWrite).
    static constexpr uint64_t kNoChange = ~uint64_t{0};
    virtual uint64_t speedChangeAt(uint64_t now) const { (void)now; return kNoChange; }

    /// The machine's reset line. The chip sits in the CPU socket, so it sees
    /// /RES on every machine: Memory calls this on the ][ / ][+ reset path as
    /// well as the //e one.
    virtual void onReset(uint64_t now) = 0;

    /// The part is sold for the Apple ][ and ][+ as well as the //e, so
    /// Memory decodes it on a machine without //e memory. Read once, when
    /// the part is seated (Memory::setCpuSocketAccelerator), never per access.
    virtual bool fitsAppleII() const { return false; }
    /// The part is sold for the plain Apple //c too, whose 65C02 sits in a
    /// socket behind the //c's IOU: Memory decodes it there. Read once, when
    /// the part is seated, never per access. (The //c Plus seats its own.)
    virtual bool fitsAppleIIc() const { return false; }
    /// The part carries its OWN 65C02, which runs the program in place of
    /// the motherboard's CPU: an NMOS machine then executes 65C02 code
    /// (M6502::setSocketCmos). Read when the part is seated and whenever
    /// Memory's machine changes, never per access.
    virtual bool runsOwn65C02() const { return false; }

    virtual void appendSnapshotState(std::vector<uint8_t>& out) const = 0;
    virtual bool validateSnapshotState(const uint8_t*, std::size_t) const { return false; }
    virtual bool loadSnapshotState(const uint8_t* data, std::size_t len) = 0;
    /// After a restore, with the machine's restored cycle counter: a saved
    /// slow-down deadline lies at most one slow window past it. Read raw,
    /// a hand-made file held the machine near 1 MHz until the next RESET
    /// (bug hunt 2026-12-09). No deadline: nothing to bound.
    virtual void boundRestoredDeadline(uint64_t now) { (void)now; }
};

} // namespace pom2

#endif // POM2_CPU_SOCKET_ACCELERATOR_H
