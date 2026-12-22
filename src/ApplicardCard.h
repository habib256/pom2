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

// ApplicardCard — PCPI Appli-Card: a 6 MHz Z80B with 64 KB of its own and a
// 2 KB boot ROM, running beside the 6502 (no bus mastery, no shared memory).
// Ported from [D] MAME `src/devices/bus/a2bus/a2applicard.cpp` @ mame0289 (R. Belmont,
// BSD-3-Clause), with the port decode of [D] izapple2's `cardApplicard.go`
// @ 9d8aafa5 (GPL-3.0). [B] Appli-Card OEM manual ch. 4 pp. 14-16 (page
// images; applelogic.org `Applicard OEM Manual.pdf`) for the registers.
//
//  - **6502 side**, DEVSEL $C0n0-$C0n7:
//        read  $C0n0  the byte from the Z80 (empties that latch)
//        r/w   $C0n1  write: a byte for the Z80; read: that byte back ([B]
//                     p. 14 lists an output port only; the read-back is [D]
//                     MAME a2applicard.cpp:184-185 @ mame0289)
//        read  $C0n2  bit 7 = the byte for the Z80 is not taken yet
//        read  $C0n3  bit 7 = a byte from the Z80 waits
//        any   $C0n5  resets the Z80 (ROM back on, both latches empty)
//        any   $C0n6  Z80 interrupt through CTC channel 3 ([B] p. 14); the
//                     CTC is optional (PCPI mini-manual, 1993) and modelled
//                     as an empty socket: nothing happens
//        any   $C0n7  Z80 NMI
//  - **Z80 ports**, each repeated over its 32-port range (A5-A7 decoded):
//        OUT $00  a byte for the 6502        IN $20  the byte from the 6502
//        IN  $40  bit 7 = a byte from the 6502 waits, bit 0 = own byte not
//                 taken yet                  OUT $60  bit 0: ROM on / off
//        $80+     the CTC socket, empty: reads $FF
//    [D] MAME a2applicard.cpp:99,241-269 @ mame0289 decodes the exact ports;
//    [D] izapple2 @ 9d8aafa5 and Appletini One's README_APPLICARD mirror each
//    over 32 ports (A5-A7), which is what is modelled. [B] The OEM manual
//    pp. 15-16 lists the base ports only. [F] The board's decode is unseen.
//  - **The ROM** is on at power-up and reset, repeated over $0000-$7FFF;
//    while it is on the low 32 KB of RAM is neither read nor written. The
//    RAM keeps its contents across a reset (the ROM skips its memory test
//    on a warm start).
//  - **Clock**: [B] OEM manual p. 15: "4 MHZ or 6 MHZ Z-80" — two versions.
//    [D] MAME a2applicard.cpp:108 @ mame0289: 12_MHz_XTAL / 2, the 6 MHz one,
//    which is modelled; timed in T-states against the live CPU clock as the
//    SoftCard II is.

#ifndef POM2_APPLICARD_CARD_H
#define POM2_APPLICARD_CARD_H

#include "SlotPeripheral.h"
#include "Z80.h"

#include <array>
#include <cstdint>
#include <vector>

class ApplicardCard : public SlotPeripheral, private pom2::Z80Bus
{
public:
    static constexpr double kZ80Hz = 6'000'000.0;
    static constexpr std::size_t kRomBytes = 2048;
    static constexpr const char* kRomPath = "roms/applicard_v9.bin";

    ApplicardCard();

    /// The 2 KB Z80 boot ROM (MAME `applicard-v9.bin`); false if not 2 KB.
    bool loadRom(const std::vector<uint8_t>& bytes);

    std::string_view name() const override { return "Applicard"; }
    pom2::Z80* z80Core() override { return &z80_; }

    uint8_t deviceSelectRead(uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;
    void onReset() override { resetZ80(); }
    /// Power off and on: the card's DRAM does not keep the last session.
    /// Left to the default (onReset), all of it survived a cold boot, so the
    /// card's own firmware could take it for a warm start (bug hunt
    /// 2026-11-17). [F] Real DRAM powers up in no known pattern; the state
    /// of a freshly plugged card (all zero, the array's initialiser) stands
    /// in for it; POM2 does not model the decay.
    void onPowerCycle() override { ram_.fill(0); onReset(); }
    void advanceCycles(int cycles) override;
    /// The Z80 owes kZ80Hz / hz T-states per 6502 cycle, so a clock no
    /// machine runs at is refused and the last one kept: at 1 Hz (a damaged
    /// recording's clock entry) one 4096-cycle slice owed 2.5e10 T-states
    /// and held the CPU thread for minutes. [1e5, 1e9] Hz is the range the
    /// Echo+ and the Porte Parole accept; the slowest real machine clock is
    /// a FASTChip's 0.2 MHz. The comparisons refuse NaN and infinities too.
    void setCpuClock(double hz) override { if (hz >= 1e5 && hz <= 1e9) { cpuHz_ = hz; } }
    // Menu pacing advances the whole machine; only hardware clocks divide Z80 work.
    void setMachineCpuClock(double hz) override { setCpuClock(hz); }

    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// The Z80's T-state debt, beside the blob in a rewind frame.
    void appendReplayPacing(std::vector<uint8_t>& out) const override;
    void loadReplayPacing(const uint8_t* data, std::size_t len) override;

    // Test/debug hooks.
    const pom2::Z80& z80() const { return z80_; }
    pom2::Z80&       z80()       { return z80_; }
    bool romOn() const { return romOn_; }

    /// Session (SessionCardsCpu.cpp): the boot ROM the card runs, and the
    /// Z80's T-state debt the rewind blob leaves out (set it AFTER
    /// loadSnapshotState, which clears it; a rewind frame carries it beside
    /// the blob: appendReplayPacing).
    const std::array<uint8_t, kRomBytes>& rom() const { return rom_; }
    double sessionTOwed() const { return tOwed_; }
    void   setSessionTOwed(double v) { tOwed_ = v; }

private:
    uint8_t z80MemRead(uint16_t addr) override;
    void    z80MemWrite(uint16_t addr, uint8_t v) override;
    uint8_t z80IoRead(uint16_t port) override;
    void    z80IoWrite(uint16_t port, uint8_t v) override;

    void resetZ80();
    /// $C0n5-$C0n7: the same on a read or a write.
    void control(uint8_t low4);

    pom2::Z80 z80_;
    std::array<uint8_t, kRomBytes> rom_{};
    std::array<uint8_t, 0x10000> ram_{};
    bool romOn_ = true;

    uint8_t toZ80_       = 0;
    bool    toZ80Full_   = false;
    uint8_t fromZ80_     = 0;
    bool    fromZ80Full_ = false;

    double cpuHz_ = 1'022'727.0;
    double tOwed_ = 0.0;
};

#endif // POM2_APPLICARD_CARD_H
