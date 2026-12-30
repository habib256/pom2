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
// [B] "The schematic" below: PCPI, APPLI-CARD, DWG 7039012 rev A, 2-28-83
// (mirrors.apple2.org.za, asimov documentation/hardware/schematics/
// AppliCard_Schematics.pdf, p. 1, page image).
//
//  - **6502 side**, DEVSEL. [B] The schematic: U29, a 74LS138, takes A0-A2
//    only, so $C0n8-$C0nF repeat $C0n0-$C0n7; R/W reaches port 1 alone:
//        any   $C0n0  the byte from the Z80 (empties that latch)
//        write $C0n1  a byte for the Z80; a read drives nothing. [D] MAME
//                     a2applicard.cpp:184-185 @ mame0289 reads it back
//        read  $C0n2  bit 7 = the byte for the Z80 is not taken yet
//        read  $C0n3  bit 7 = a byte from the Z80 waits
//                     (U31 drives bit 7 alone on both; bits 0-6 float)
//        any   $C0n4  not connected
//        any   $C0n5  resets the Z80 (ROM back on, both latches empty); the
//                     Apple's own RESET does not (onPowerCycle)
//        any   $C0n6  Z80 interrupt through CTC channel 3 ([B] p. 14); the
//                     CTC is optional (PCPI mini-manual, 1993) and modelled
//                     as an empty socket: nothing happens ([A] empty, U13,
//                     on the card photographed: see Clock)
//        any   $C0n7  Z80 NMI
//        read  $Cnxx  the last byte from the Z80, the latch left full: the
//                     slot's /IOSEL also enables it (U32), and the card has
//                     no 6502 ROM
//  - **Z80 ports**, each repeated over its 32-port range (A5-A7 decoded):
//        OUT $00  a byte for the 6502        IN $20  the byte from the 6502
//        IN  $40  bit 7 = a byte from the 6502 waits, bit 0 = own byte not
//                 taken yet                  OUT $60  bit 0: ROM on / off
//        $80+     the CTC socket, empty: reads $FF
//    [B] The schematic: U15, a 74LS138 on A5-A7 enabled by /IORQ, printed
//    "CS0 0-1F, CS1 20-3F ... CS7 E0-FF" ([D] MAME a2applicard.cpp:99,241-269
//    @ mame0289 decodes the exact ports). Neither /RD nor /WR gates it: an IN
//    from $00-$1F loads the output latch too, and an OUT to $20-$3F empties
//    the input one. [F] The byte an IN finds on a Z80 bus nothing drives;
//    $FF here. IN $60, which loads the ROM switch from it, is ignored.
//  - **The ROM** is on at power-up and after $C0n5, repeated over $0000-$7FFF;
//    while it is on the low 32 KB of RAM is neither read nor written ([B] the
//    schematic: A15 low with the shadow flip-flop set selects U12 and holds
//    the RAM's CAS off). While it is on, every memory cycle, ROM or RAM, gets
//    four wait states (kRomWaitT): U22 samples /MREQ, U26 counts to QC, and U18
//    pulls /WAIT through E9-E8. [B] The schematic draws E9-E8 with a solid line,
//    where it dots an option not fitted, and marks the PROM "(650NS)", too slow
//    for a 6 MHz Z80 without them. [A] Two boards photographed (S/N 26345, and
//    12047 at gglabs.us/files/PCPI-Appli-Card.jpg) have no R1, the line's only
//    pull-up, so nothing but E9-E8 can hold /WAIT high. That the boards have the
//    link is INFERRED from the two: it would be on the solder side, not seen.
//    Settled by: continuity E8-E9, or the ROM's timeout with a stopwatch (OEM
//    manual p. 18: about two minutes; 154 s here, 84 s with no wait). The
//    RAM keeps its contents across a reset (the ROM skips its memory test
//    on a warm start).
//  - **Clock**: [B] OEM manual p. 15: "4 MHZ or 6 MHZ Z-80" — two versions.
//    [B] The schematic: crystal Y1 "8.0 MHz or 12.0 MHz", halved by U17. The
//    6 MHz one is modelled; timed in T-states against the live CPU clock as the
//    SoftCard II is. [A] Board photo (mirrors.apple2.org.za, Interface
//    Cards/Z80 Cards/PCPI Appli-Card): an SGS Z8400BB1 (Z80B), a 12.000
//    crystal and the V9.0 boot ROM, the one POM2 runs. The second board has
//    the same three.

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
    /// /IOSEL enables the output latch, without emptying it (header).
    uint8_t slotRomRead(uint8_t) override { return fromZ80_; }
    bool peekSlotRom(uint8_t, uint8_t& out) const override { out = fromZ80_; return true; }
    bool slotPageIsRegisters() const override { return true; }
    /// No onReset: the Apple's RESET does not reach this card. [B] The
    /// schematic: edge pin 31 (/RES) is not on the connector; the Z80 is reset
    /// by $C0n5 and an RC at power-on (R9, C20). [B] OEM manual pp. 19-20 (page
    /// images): press the Apple's reset while CP/M waits for a key, write one
    /// to $C0n1 from the Monitor, "we are now back into CP/M". Against: p. 16
    /// has the ROM turned on "at power up, RESET, and RESET command via the
    /// APPLE interface (0C0N5)"; the schematic and the procedure say that this
    /// RESET is not the Apple's key. [C] PCPI's boot code strobes $C0n5 itself.
    /// Power off and on: the card's DRAM does not keep the last session.
    /// Kept, the card's own firmware could take it for a warm start. [F] Real
    /// DRAM powers up in no known pattern; the state of a freshly plugged card
    /// (all zero, the array's initialiser) stands in for it; POM2 does not
    /// model the decay.
    void onPowerCycle() override { ram_.fill(0); z80_.powerOn(); resetZ80(); }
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
    uint8_t z80Peek(uint16_t addr) override { return romOn_ && addr < 0x8000 ? rom_[addr % kRomBytes] : ram_[addr]; }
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
    static constexpr int kRomWaitT = 4;   // header, "The ROM"
    int waitT_ = 0;                       // the instruction in hand's
};

#endif // POM2_APPLICARD_CARD_H
