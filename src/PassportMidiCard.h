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

// PassportMidiCard — Passport Designs' MIDI Interface for the Apple II (and
// its Yamaha / clone cousins): an MC6840 timer and an MC6850 ACIA on the
// $C0nX window, no ROM. Catalog key `passportmidi`. Ultima V, Master Tracks
// and Passport's own sequencers find it in slot 2.
//
// [B] Passport Designs MH-02 manual §4.1 (p. 20), slot-relative addresses:
//   $C0n0-$C0n7  the 6840 (RS2..RS0 = A2..A0)
//   $C0n8-$C0n9  the 6850 (RS = A0: control/status, then data)
//   $C0nE/$C0nF  drum sync SET/CLEAR. Printed p. 10 shows software-driven
//                clock (pin 1) and active-low start/stop pulse (pin 3).
//                No drum output is emulated. [F] Readback at $C0nA-F is a
//                zero placeholder. Check on a card with a known bus byte.
// [B] MH-02 p. 22 labels $15 "Turn off ACIA". Tables 5-7 pp. 31-32
// and Motorola MC6850 p. 8 (page images) agree that $15 selects /16,
// 8N1 with both IRQs disabled. The transmitter and receiver keep running.
// [D] MAME a2midi.cpp @ mame0289 (f34f0250) models the clocks as follows:
//   the ACIA at 31 250 × 16 = 500 kHz (not followed: kBusTicksPerAciaClock);
//   the PTM on the bus 1 MHz, internal or "external" — MAME wires all three
//   C inputs to the same 1 MHz;
//   RESET reaches the PTM, not the ACIA ("ACIA has no reset input").
// Two more divergences from that source, on purpose:
//   * the /IRQ is the OR of both chips. a2midi.cpp's ptm_irq_w stores the
//     PTM's line into m_acia_irq — a copy of acia_irq_w — so in MAME a
//     timer interrupt can be dropped by the ACIA's next transition and the
//     ACIA's held one forgotten. Both chips' IRQ pins are open-drain onto
//     the one slot line ([B] each data sheet).
//   * the ACIA's transmitter takes real time (Mc6850Acia.h): 320 bus
//     ticks per 8N1 byte (313 µs), 352 at the 8N2 Passport's own programs
//     set ([B] Passport MIDI User's Manual, text layer: printed p. 17,
//     listing line 3240 POKE AC,17; Tables #5-#6 pp. 31-32: $11 = ÷16,
//     8 data + 2 stop), during which TDRE stays low for the next one.
//
// Output: every character the ACIA finishes sending is kept, stamped with
// the CPU cycle it ended at and the slot-bus tick (the one the host times it
// by: MidiOutByte::busTick), for the host to drain (PassportMidiCard::
// drainMidiOut -> MidiOutputCoordinator). The card does not know what plays
// it — a host MIDI port, a .mid recording — the way a printer card does not
// know the ImageWriter.

#ifndef POM2_PASSPORT_MIDI_CARD_H
#define POM2_PASSPORT_MIDI_CARD_H

#include "Mc6840Ptm.h"
#include "Mc6850Acia.h"
#include "SlotBusClock.h"
#include "SlotPeripheral.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string_view>
#include <vector>

namespace pom2 {

struct MidiOutByte {
    uint64_t cycle;   ///< the card's CPU-cycle clock when the stop bit ended
    uint8_t  byte;
    /// The same instant on the card's SLOT BUS clock (phase 0 ticks since
    /// the card was made): the clock to time the output by. A CPU cycle is
    /// worth a different time on each side of an accelerator's change of
    /// speed — a Zip Chip slowing slot 2 for each $C0A8/$C0A9 access, a
    /// TransWarp's windows, a FASTChip — so no single clock converts a
    /// stream of `cycle` stamps; a bus tick is always 1 / busHz() seconds of
    /// the machine's time.
    uint64_t busTick = 0;
};

class PassportMidiCard : public SlotPeripheral
{
public:
    double busClockFraction() const override { return busClock_.fraction(); }
    void setBusClockFraction(double f) override { busClock_.setFraction(f); }
    /// [B] Passport MH-02 demo line 3240 sets control $11 (divide by 16,
    /// Table 5) and leaves the 6840 alone. [A] The clock's source: phase 0,
    /// slot pin 40. Photos (Apple II Documentation Project) of Passport's own
    /// board (MIDI INTERFACE-A-001, front) and of Yamaha's version (MIC-A-001,
    /// both sides) show no crystal; Yamaha's has no contact on another clock
    /// (pins 35-38), and its 6850's pins 3 and 4 (RxC, TxC) are joined.
    /// [F] Phase 0 / 2, 511 kHz NTSC, 508 PAL: inferred, the only whole
    /// division near 500 kHz ([D] MAME's figure). Yamaha's IC3 is wired as a
    /// 74LS74 could be (1 joined to 4, 13 to +5 V), its name hidden by the cable.
    /// Settled by: the trace from pins 3 and 4 to that chip.
    static constexpr double kBusTicksPerAciaClock = 2.0;
    /// Bytes kept for the host before the oldest are dropped (a frozen UI).
    static constexpr std::size_t kMaxPending = 65536;

    explicit PassportMidiCard(int slot);

    /// Everything sent since the last drain, oldest first. Under the
    /// machine lock, like the printer spools.
    void drainMidiOut(std::vector<MidiOutByte>& out);
    /// The card's clock (CPU cycles it has been advanced through).
    uint64_t cycles() const { return cycles_; }
    /// Bus ticks it has been advanced through (MidiOutByte::busTick).
    uint64_t busTicks() const { return busTicks_; }
    /// The machine jumped to another moment (a rewind, a Step Back, a loaded
    /// state): what was sent and not yet drained belongs to neither.
    void onTimeJump() override { pending_.clear(); ++timeJumps_; }
    uint32_t timeJumps() const { return timeJumps_; }
    /// What a bus tick is worth: the standard's clock (setStandardClock),
    /// or the machine's CPU clock while none was given — the divider then
    /// passes CPU cycles through, as for a hand-built card.
    double busHz() const { return busClock_.busHz(); }

    /// One completed MIDI IN frame. No desktop host input is wired yet.
    void receiveMidi(uint8_t b);

    Mc6840Ptm&  ptm()  { return ptm_; }
    Mc6850Acia& acia() { return acia_; }

    // ─── SlotPeripheral ─────────────────────────────────────────────────
    std::string_view name() const override { return "Passport MIDI"; }
    uint8_t deviceSelectRead (uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;
    void    advanceCycles(int cycles) override;
    void    onReset() override;
    void    onPowerCycle() override;
    void    setCpuClock(double hz) override { busClock_.setCpuClock(hz); }
    // The machine's own clock wins over the menu's pacing, which comes first
    // (SlotPeripheral.h): at x2 the 6840 and the MIDI line ran at half
    // the machine's rate, as MockingboardCard's VIAs would without the same
    // override.
    void    setMachineCpuClock(double hz) override { busClock_.setCpuClock(hz); }
    void    setStandardClock(double hz) override;
    void    appendSnapshotState(std::vector<uint8_t>& out) const override;
    void    loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// The 6840 and the 6850 — the whole blob, all of it machine time (the
    /// PTM counts bus ticks, the ACIA's times are bus ticks too). A replay
    /// must arrive on the counters and the status a program reads back
    /// (SlotPeripheral.h). The card's own cycle clock and the bytes queued
    /// for the host port are not in the blob and stay out.
    void    appendReplayWitness(std::vector<uint8_t>& out) const override
    {
        appendSnapshotState(out);
    }

private:
    void syncTo(uint64_t cpuCycle);
    void updateIrq();

    Mc6840Ptm  ptm_;
    Mc6850Acia acia_;
    SlotBusClock busClock_;
    uint64_t cycles_ = 0;      ///< advanced through advanceCycles
    uint64_t synced_ = 0;      ///< the chips have been run up to this cycle
    uint64_t busTicks_ = 0;    ///< bus ticks run through, never restored (like cycles_)
    double   busAtSync_ = 0.0; ///< the ACIA's bus time at `synced_`
    std::vector<Mc6850Acia::Sent> sent_;
    std::deque<MidiOutByte> pending_;
    uint32_t timeJumps_ = 0;
};

} // namespace pom2

#endif
