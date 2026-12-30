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

// SoftCardIICard — Microsoft Z-80 SoftCard II: a 6 MHz Z80 with 64 KB of its
// own, Microsoft's answer to the PCPI Applicard. Unlike the SoftCard
// (SoftCardZ80.h) it is NOT a bus master: both CPUs run all the time, each
// on its own memory, and they talk through an AMD Am2950 8-bit
// bidirectional latch. MAME has no model; this is a port of [D] izapple2's
// `cardZ80Softcard2.go` @ 9d8aafa5 (Iván Izaguirre, GPL-3.0), checked by
// booting Microsoft's CP/M 2.28B for the card to its `A>` prompt. [B] Am2950
// data sheet (AMD Am2900 Family Data Book, 1978, p. 2-208, page image): two
// registers, each with a flag that sets when it is loaded and clears on a
// rising edge of its CLR input; the chip has no reset pin.
//
//  - **6502 side**, the card's DEVSEL $C0n0-$C0nF. [F] The decode is
//    unknown (sbabcoc SoftCard2 HARDWARE-REFERENCE.md @ f318c687 § Unknowns
//    lists $C0n2 and $C0n4-F); POM2 assumes A0-A1 only, so $C0n4-F mirror
//    $C0n0-3 — izapple2 decodes 0, 1 and 3 exactly:
//        read  $C0n0  the byte from the Z80 (empties that latch)
//        read  $C0n1  status: bit 7 = a byte from the Z80 waits,
//                             bit 0 = the byte for the Z80 is not taken yet;
//                             [F] bits 1-6, given as 0: no known code looks
//        write $C0n0  a byte for the Z80
//        write $C0n3  resets the Z80 (and the latches, back to boot mode;
//                     [F] whether the board pulses the Am2950's CLR inputs
//                     is unknown, sbabcoc § Unknowns)
//  - **Z80 side**, any port, A0 decoded:
//        IN  even     the byte from the 6502 (empties that latch)
//        IN  odd      status, mirrored: bit 7 = a byte from the 6502 waits,
//                     bit 0 = the byte for the 6502 is not taken yet
//        OUT even     a byte for the 6502
//  - **Boot mode**, from reset to the first OUT: the card's RAM holds
//    nothing, so every Z80 read below $8000 — opcode fetches included —
//    comes from the 6502's latch, and a write below $8000 goes to the
//    latch back to the 6502 only — the simplest decode, sbabcoc's
//    SoftCard2 reconstruction (@ f318c687, [F]); izapple2 also stores it in RAM, which no
//    known code can tell apart. The 6502 thereby feeds the Z80 a
//    loader one byte at a time. A read with the latch empty holds the Z80
//    (on the card, its WAIT line) until the 6502 writes; here the
//    instruction is undone and re-run on the next step, the bytes it had
//    already taken replayed so none is consumed twice. The first OUT ends
//    boot mode and is not itself delivered.
//  - **Clock**: 6 MHz. [B] Microsoft SoftCard II manual p. 212 (text layer):
//    a Z80B "three times as fast" as the earlier SoftCards' (2.041 MHz), "not
//    synchronized or phase-locked to the Apple". [A] Board
//    photo (mirrors.apple2.org.za, Interface Cards/Z80 Cards/Microsoft
//    SoftCard, "v2 - Front"): Y1 is a 12.000000 MHz oscillator, U21 an SGS
//    Z8400BB1; [F] the divide-by-two is inferred. Timed in T-states against
//    the elapsed CPU cycles (the live CPU clock, so an accelerator on the 6502
//    does not speed the Z80 up). A held Z80 keeps losing its time.

#ifndef POM2_SOFTCARD_II_CARD_H
#define POM2_SOFTCARD_II_CARD_H

#include "SlotPeripheral.h"
#include "SoftCard2Protocol.h"
#include "Z80.h"

#include <array>
#include <cstdint>
#include <vector>

class SoftCardIICard : public SlotPeripheral, private pom2::Z80Bus
{
public:
    static constexpr double kZ80Hz = 6'000'000.0;

    SoftCardIICard();

    std::string_view name() const override { return "SoftCard II"; }
    pom2::Z80* z80Core() override { return &z80_; }

    uint8_t deviceSelectRead(uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;
    /// [F] The bus RESET resets the Z80 as $C0n3 does: RESET (pin 31) is
    /// wired on the board (photo, sbabcoc HARDWARE-REFERENCE.md @ f318c687);
    /// what it drives is inferred.
    void onReset() override { resetZ80(); }
    /// Power off and on: the card's DRAM does not keep the last session.
    /// Left to the default (onReset), all of it survived a cold boot, so the
    /// card's own firmware could take it for a warm start (bug hunt
    /// 2026-11-17). [F] Real DRAM powers up in no known pattern; the state
    /// of a freshly plugged card (all zero, the array's initialiser) stands
    /// in for it; POM2 does not model the decay.
    void onPowerCycle() override { ram_.fill(0); z80_.powerOn(); onReset(); }
    void advanceCycles(int cycles) override;
    /// Refused outside [1e5, 1e9] Hz, the last clock kept: the Z80 owes
    /// kZ80Hz / hz T-states per 6502 cycle (ApplicardCard::setCpuClock).
    void setCpuClock(double hz) override { if (hz >= 1e5 && hz <= 1e9) { cpuHz_ = hz; } }
    // Menu pacing advances the whole machine; only hardware clocks divide Z80 work.
    void setMachineCpuClock(double hz) override { setCpuClock(hz); }

    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// The Z80's T-state debt, beside the blob in a rewind frame.
    void appendReplayPacing(std::vector<uint8_t>& out) const override;
    void loadReplayPacing(const uint8_t* data, std::size_t len) override;

    /// Am2950 status byte: bit 7 = `readable`, bit 0 = `writePending`.
    static uint8_t status(bool readable, bool writePending)
    {
        return uint8_t((readable ? 0x80 : 0) | (writePending ? 0x01 : 0));
    }

    // Test/debug hooks.
    const pom2::Z80& z80() const { return z80_; }
    pom2::Z80&       z80()       { return z80_; }
    bool booting() const { return booting_; }
    uint8_t cardRam(uint16_t a) const { return ram_[a]; }

    /// Session (SessionCardsCpu.cpp): the Z80's T-states owed to or by the
    /// elapsed CPU time, which the rewind blob leaves out (its loader
    /// restarts it at zero; a rewind frame carries it beside the blob:
    /// appendReplayPacing). Set it AFTER loadSnapshotState.
    double sessionTOwed() const { return tOwed_; }
    void   setSessionTOwed(double v) { tOwed_ = v; }

private:
    uint8_t z80MemRead(uint16_t addr) override;
    uint8_t z80Peek(uint16_t addr) override;
    void    z80MemWrite(uint16_t addr, uint8_t v) override;
    uint8_t z80IoRead(uint16_t port) override;
    void    z80IoWrite(uint16_t port, uint8_t v) override;

    void resetZ80();
    /// True while the trace watches; loses the decoder's step when the
    /// observer appears or changes (SoftCard2Protocol::loseStep).
    bool feedTrace();
    /// One instruction; false when it was held for the 6502 and undone.
    bool stepZ80(int& tStates);

    pom2::Z80 z80_;
    /// The 6502 BIOS calls on the mailbox, decoded for the OS-call trace —
    /// fed only while the trace hangs an observer on the Z80, and lost by
    /// every restore (loadSnapshotState, SoftCard2Protocol::loseStep): it is
    /// host-side, not in the blob.
    pom2::SoftCard2Protocol proto_{ [this](const std::string& l) {
        if (auto* o = z80_.observer()) o->onCardLine(l.c_str()); } };
    /// The observer the decoder was last fed for (feedTrace).
    pom2::Z80Observer* fedFor_ = nullptr;
    std::array<uint8_t, 0x10000> ram_{};
    bool booting_ = true;

    // The Am2950's two latches.
    uint8_t toZ80_       = 0;
    bool    toZ80Full_   = false;
    uint8_t fromZ80_     = 0;
    bool    fromZ80Full_ = false;

    // Boot-mode hold: bytes the undone instruction took, replayed on retry.
    bool stalled_ = false;
    std::vector<uint8_t> fetched_;
    std::size_t fetchPos_ = 0;

    double cpuHz_ = 1'022'727.0;
    double tOwed_ = 0.0;   // Z80 T-states the elapsed CPU time pays for, not yet run
};

#endif // POM2_SOFTCARD_II_CARD_H
