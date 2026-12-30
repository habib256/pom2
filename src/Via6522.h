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

// Via6522 — minimal 65C22 VIA model, used by every POM2 card that fronts
// AY-3-8910/8913 PSGs (Mockingboard, Phasor, Echo+). Originally lived as
// a private nested struct inside MockingboardCard; extracted 2026-05-27
// so PhasorCard can share the same VIA model verbatim without
// duplicating the timer / IFR / Port-A/B logic.
//
// Scope: T1 (both modes, INCLUDING the ACR.7 PB7 square-wave output),
// T2 (one-shot phase-2), IFR/IER, Port A/B output latches + DDR, port-A
// input latching (ACR.0), CA1 input edge (setCa1NegativeEdge — Sound II
// SSI263 A/!R wiring) and the MAME `CLR_PA_INT()` rule (any reg-1/ORA
// access clears IFR.CA1 + IFR.CA2-unless-independent; reg $F/ORANH is
// side-effect-free).
//
// NOT modelled (matching the original MB scope) — the complete list:
//
//   * SR serial data path (reg $A is a byte store). Selecting T2 as
//     the shift clock does affect the timer and IFR5.
//   * CA2 / CB1 / CB2: no input pins, no output/handshake/pulse modes,
//     no IFR.CB1 (0x10) / IFR.CB2 (0x08) / IFR.SR (0x04) sources. Only
//     CA1 exists here, and only as an edge injector (the Sound/Speech I
//     raises and clears IFR.CB1 itself, Mockingboard.cpp).
//   * **Port-B input latching (ACR.1)**, because it latches on a CB1
//     active edge and this model has no CB1. Port-A latching (ACR.0) IS
//     modelled — CA1 exists. MAME `6522via.cpp:645-653 @ mame0289` / `:1179-1184 @ mame0289`.
//   * PB6 pulse counting for T2 (ACR.5 is honoured as "stop counting
//     phase-2"): no card drives PB6 from outside. [F] A program that pulses
//     it as an output: the die's detector is on the pad (6502.org t=7241,
//     posts 93985, 94002), so it should count. Settled by ten lines on any card.
//   * CA1's rising edge (PCR.0 = 1) at the SSI263's acknowledge.
//   * Port-B external inputs: `readPortB()` pulls DDR=0 pins high. No
//     POM2 card drives port B from outside (the AY read strobe is on
//     port A, which does have `setPortAInput`).
//
// Header-only: every method is `inline`, no `Via6522.cpp` to link.
// Cards include this header, instantiate via `std::make_unique<Via6522>`,
// and reach the public methods directly.
//
// Started as a port of MAME `machine/6522via.cpp` for the subset above; it diverges from MAME wherever hardware evidence disagrees (read-back bias, IFR edge, free-run period, one-shot reload, PB7: DEV.md § Mockingboard, the 6522 table). The
// detailed per-method MAME line references live next to each switch
// case below.

#ifndef POM2_VIA6522_H
#define POM2_VIA6522_H

#include "ByteIO.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pom2 {

struct Via6522
{
    // ─── Register layout ([B] WDC W65C22 datasheet, Feb 2024, Table 2-1, p. 7) ───
    enum : uint8_t {
        VIA_ORB    = 0x0,  // Output Reg B / Input Reg B
        VIA_ORA    = 0x1,  // Output Reg A (with handshake)
        VIA_DDRB   = 0x2,
        VIA_DDRA   = 0x3,
        VIA_T1CL   = 0x4,  // Timer 1 counter low
        VIA_T1CH   = 0x5,  // Timer 1 counter high
        VIA_T1LL   = 0x6,  // Timer 1 latch low
        VIA_T1LH   = 0x7,  // Timer 1 latch high
        VIA_T2CL   = 0x8,
        VIA_T2CH   = 0x9,
        VIA_SR     = 0xA,
        VIA_ACR    = 0xB,
        VIA_PCR    = 0xC,
        VIA_IFR    = 0xD,
        VIA_IER    = 0xE,
        VIA_ORANH  = 0xF,  // Output Reg A no handshake
    };

    // IFR / IER bit positions.
    static constexpr uint8_t IFR_CA2 = 0x01;
    static constexpr uint8_t IFR_CA1 = 0x02;
    static constexpr uint8_t IFR_T2  = 0x20;
    static constexpr uint8_t IFR_T1  = 0x40;
    static constexpr uint8_t IFR_ANY = 0x80;   // computed on read

    // ─── State ───────────────────────────────────────────────────────────
    uint8_t portAOut = 0x00;
    /// External level driven onto port A's pins. Real 6522 port-A reads
    /// return `(out & ddr) | (pin & ~ddr)`; POM2 had no pin model, so an
    /// AY READ strobe had nowhere to land (see Ay3_8910::busOut).
    uint8_t portAIn  = 0xFF;
    uint8_t portBOut = 0x00;
    uint8_t ddrA = 0x00;
    uint8_t ddrB = 0x00;
    uint8_t acr  = 0x00;
    uint8_t pcr  = 0x00;
    uint8_t sr   = 0x00;
    // Timer 1 latches and counter. `t1Counter` is signed-extended to 32
    // bits so we can detect the underflow transition (16-bit counter goes
    // 0 → -1, i.e. the pulse fires when we count *through* zero).
    uint16_t t1Latch = 0xFFFF;
    int32_t  t1Counter = 0xFFFF;
    /// IFR bits raised on the last advanced cycle, not yet on the pin
    /// (irqOut). Saved in the free bit 7 of the snapshot's IFR byte (the
    /// layout is fixed): before 2026-12-09 a restore kept the LIVE object's
    /// flag, and a restored IRQ came an instruction early or late depending
    /// on the machine running before.
    uint8_t  ifrFresh_ = 0;
    bool     t1FireArmed = false;  // post-reset T1 doesn't fire until SW loads T1CH
    // Timer 2. One-shot on phase-2 (ACR.bit5 PB6 pulse-counting NOT
    // modelled — no POM2 card drives PB6 externally). Unlocks Ultima IV
    // Echo+ speech driver, FrenchTouch sample demos.
    uint8_t  t2ll       = 0xFF;
    uint16_t t2Latch    = 0xFFFF;  // {t2lh:t2ll}, set by T2CH write
    int32_t  t2Counter  = 0xFFFF;
    bool     t2Active   = false;   // armed → fires one IRQ on underflow
    // At low-byte rollover, $FF is visible for a cycle before the
    // reload. A loaded $FF looks identical but counts down next cycle.
    enum class T2Phase : uint8_t { Count, Reload, Transfer };
    T2Phase t2Phase = T2Phase::Count;
    static bool t2ClocksShift(uint8_t control)
    {
        // [B] W65C22 Table 2-10 and §§2.12–13. ACR5 selects PB6 instead
        // of phi2. POM2 has no external PB6 transitions.
        const auto mode = control & 0x3C;
        return mode == 0x04 || mode == 0x10 || mode == 0x14;
    }
    // IFR / IER store only per-source bits (0..6); bit 7 computed on read.
    uint8_t ifr = 0x00;
    uint8_t ier = 0x00;
    /// T1 square-wave state on PB7 (ACR bit 7). MAME `m_t1_pb7`
    /// (`6522via.cpp:279 @ mame0289` device_start = 0, `:347 @ mame0289` device_reset = 1).
    /// Toggled by every ARMED underflow (each one in continuous mode, the
    /// first in one-shot), cleared by a T1CH write while ACR.7 = 1, held at
    /// 1 while ACR.7 = 0, and it REPLACES bit 7 of every
    /// port-B read, IGNORING DDRB (`T1_SET_PB7(c) = (c & 0x80)`,
    /// `6522via.cpp:85 @ mame0289` + `:595-631 @ mame0289`). The sheets
    /// disagree on DDRB: [B] MOS MCS6522 preliminary (Nov 1977) p. 7 NOTE,
    /// "PB7 will act as an output if DDRB7 = 1 or if ACR7 = 1" (this code's
    /// reading, and [D] MAME's); [B] Rockwell R6522 p. 9 (page image; PDF
    /// pages throughout this file, p. 9 is printed 2-38) and [B] Synertek
    /// SY6522, 1983 Data Book p. 3-93, note to Fig. 19 (page image), "Both
    /// DDRB bit 7 and ACR bit 7 must be 1 for PB7 to function as the timer
    /// output", else "PB7 functions as a normal output pin, controlled by
    /// ORB bit 7". [A] The MOS part follows its own
    /// sheet: VICE testprogs VIC20/viavarious via10-via13, reference checked
    /// on a real VIC-20 (gpz), read the timer in ORB bit 7 under ACR = $80
    /// and $C0 with DDRB7 0 or 1; this code matches all 8192 samples. [F]
    /// Rockwell and WDC. Settled by: the same read on each.
    /// No POM2 card wires PB7: only a guest's ORB read sees it.
    bool    t1Pb7 = true;
    /// Port-A input latch (ACR bit 0). Loaded from the composed port-A
    /// value on an active CA1 edge and returned by ORA/ORANH while
    /// IFR.CA1 is still set — MAME `6522via.cpp:662-700 @ mame0289` + `:1107-1110 @ mame0289`.
    uint8_t latchA = 0xFF;

    /// How THIS instance departs from a real 6522 — configuration, not
    /// state (never reset, never in a snapshot). Every field's default is
    /// the neutral value a WDC/Rockwell/Synertek part has, and each is
    /// applied as arithmetic or a mask, never as a branch on the card: a card with
    /// a real 6522 runs exactly the code it ran before the fields existed
    /// (PERFORMANCE.md §§ 8.2/8.5; `tools/check_bench_identity.sh`).
    /// The one non-neutral set is the MEGA Audio's FPGA 6522
    /// (`setMegaAudio`, where the evidence and its grades are).
    struct Quirks {
        /// Cycles the T1 counter spends past $FFFF before it reloads and
        /// raises IFR.T1: 0 on a 6522 (IFR on $FFFF, reload next cycle,
        /// period latch + 2), 1 on the MEGA Audio ($FFFE, latch + 3).
        uint8_t  t1ExtraCycles = 0;
        /// A T1 latch of $0000 counts as this latch instead (0 = as $0000).
        uint16_t t1ZeroLatchAs = 0;
        /// ANDed into reads of IRB / IRA / ORANH.
        uint8_t  portReadMask  = 0xFF;
        /// ORed into reads of IER: bit 7 reads 1 on a 6522 ([B] Rockwell
        /// R6522 p. 14, Fig. 30 note 3, page image: "Bit 7 will be '1'";
        /// Synertek SY6522 p. 3-97, page image, the same; [C] AE's Phasor
        /// TEST expects $80). [B] against: MOS MCS6522 preliminary (Nov
        /// 1977) p. 13, page image: "Bit 7 will be read as a logic 0".
        uint8_t  ierReadBit7   = 0x80;
        /// T2 counter read-back: low byte ORed, high byte ANDed.
        uint8_t  t2ReadLoOr    = 0x00;
        uint8_t  t2ReadHiAnd   = 0xFF;
    };
    Quirks quirks;

    /// The MEGA Audio (a2heaven) FPGA's 6522, as measured on real cards.
    /// The modelled firmware is the one on Andrew Roughan's card, measured
    /// with mb-audit 1.4A-1.4D in April 2023 (tomcw/mb-audit issue #9; the
    /// firmware revision is not recorded there, and the card can only be
    /// re-flashed with a JTAG programmer — Plamen Vaysilov, a2heaven, in
    /// AppleWin #796). Its 2021-09-05 observations on the same card agree
    /// with every item below where they overlap.
    ///  * T1 interrupt one cycle late. [A] AppleWin #796, tomcw's
    ///    TestMegaAudio (2020-07-04, Archange427's card): T1 one-shot at 1,
    ///    CLI, LDA #1, LDA #2 — a real 6522 interrupts with A = 1, the MEGA
    ///    Audio with A = 2. [A] mb-audit `DetectMegaAudioCard` @ 3b6eb43f
    ///    relies on it.
    ///  * T1 counts $FFFE before it reloads. [A] mb-audit #9 (2023-04-09):
    ///    T1 = $0004 read 7 cycles after the arm gives $FE where a 6522
    ///    gives $04 (`T6522_A_MA`); the reads before the underflow match a
    ///    6522 (its sub-tests 0-2 pass). [D] AppleWin @ d3c98bae `6522.cpp`
    ///    `kExtraMegaAudioTimerCycles = kExtraTimerCycles + 1` ("MegaAudio
    ///    asserts IRQ 1 cycle late!"): period latch + 3, one-shot AND
    ///    continuous. [F] The continuous period was never measured on the
    ///    card (mb-audit runs no continuous test on it); POM2 follows
    ///    AppleWin. Settled by: mb-audit `T6522_9`/continuous tests on the
    ///    card, or a free-running T1 raster on it.
    ///  * T1 latch $0000 counts as $FFFF. [A] mb-audit #9 (2023-04-09,
    ///    `T6522_B_MA`): after ~$9301 cycles T1CH reads $6C where a 6522
    ///    reads $00/$FF — "$10000 (or $FFFF)"; [D] AppleWin @ d3c98bae
    ///    uses $FFFF, which POM2 takes (the session bound on a counter is
    ///    65537).
    ///  * IER bit 7 reads 0. [A] mb-audit #9 (2021-09-05).
    ///  * T2 reads $00FF. [A] mb-audit #9 (2021-09-05: "Timer2 seems to
    ///    always read as $00FF"); [D] AppleWin @ d3c98bae. [A] mb-audit
    ///    #9 (2023-04-10) read IFR.T2 set after waiting for T1 ($0234).
    ///    Both IRQs were enabled, so T1 alone could account for IFR bit 7.
    ///  * IRA reads $00 — the AY read-back never arrives: [A] mb-audit #9
    ///    (2023-04-10, "AY READ doesn't work and just returns 00"). IRB reads
    ///    $00 too: [D] AppleWin @ d3c98bae only.
    /// Not modelled: [F] whether T2's interrupt is also a cycle late
    /// (AppleWin @ d3c98bae makes it so). See DEV.md for the T2-only
    /// measurement and the tests mb-audit skips on this card.
    inline void setMegaAudio(bool on)
    {
        quirks = Quirks{};
        if (!on) return;
        quirks.t1ExtraCycles = 1;
        quirks.t1ZeroLatchAs = 0xFFFF;
        quirks.portReadMask  = 0x00;
        quirks.ierReadBit7   = 0x00;
        quirks.t2ReadLoOr    = 0xFF;
        quirks.t2ReadHiAnd   = 0x00;
    }
    /// The latch T1 actually counts from (`t1ZeroLatchAs` for $0000).
    inline int32_t t1EffectiveLatch() const
    {
        return static_cast<int32_t>(t1Latch) +
               (t1Latch == 0 ? static_cast<int32_t>(quirks.t1ZeroLatchAs) : 0);
    }

    /// RES clears every register EXCEPT the T1/T2 latches and counters and
    /// SR ([B] WDC W65C22 data sheet § 3.9 "Reset (RESB)", p. 36: "Reset
    /// clears all internal registers (except T1 and T2 counters and latches,
    /// and the SR"; MAME `6522via.cpp:329-362 @ mame0289` device_reset never
    /// touches m_t1l*/m_t2l*/m_sr; [A by report] mb-audit's reset
    /// test @ 3b6eb43f, real cards, for the T1 latch). Only `powerCycle` puts them back to a deterministic
    /// $FFFF — AppleWin's choice, as a latch < ~7 defeats MB detection.
    inline void reset(bool powerCycle = false)
    {
        portAOut = portBOut = 0;
        portAIn  = 0xFF;
        latchA   = 0xFF;
        t1Pb7    = true;     // MAME device_reset (`6522via.cpp:347` @ mame0289)
        ddrA = ddrB = 0;
        acr  = pcr = 0;
        if (powerCycle) {
            sr = 0;
            t1Latch    = 0xFFFF;
            t1Counter  = 0xFFFF;
            t2ll       = 0xFF;
            t2Latch    = 0xFFFF;
            t2Counter  = 0xFFFF;
        }
        t1FireArmed = false;
        t2Active   = false;
        t2Phase    = T2Phase::Count;
        ifr = 0;
        ifrFresh_ = 0;
        ier = 0;
    }

    // ─── Snapshot (rewind) ───────────────────────────────────────────────
    // Fixed 25-byte layout (24 before 2026-07-30) of the register/timer
    // state. Lazily-synced
    // counters are captured as-is (the next syncToCpuCycle re-advances them,
    // exactly as it would have on the live machine).
    // NOT carried: `t1Pb7` and `latchA`. No POM2 card wires PB7 or a
    // latched port A to anything, but a GUEST can read both: ORB bit 7 with
    // ACR.7 set, ORA with ACR.0 set. They are NOT re-derived after a restore
    // — continuous T1 TOGGLES PB7 on every underflow, so a wrong phase stays
    // wrong until a T1CH write or a one-shot underflow (bug hunt 2026-11-17;
    // this comment used to say otherwise). Kept out because the session
    // format replays MBS3 / PHS3 canonically: widening this layout refuses
    // every saved session with a Mockingboard or a Phasor. Echo+ TMS, whose
    // blob is its own, saves both. `loadSnapshot` leaves whatever the live
    // object held; `reset()` puts them back to 1 / $FF.
    /// v1 layout (pre-2026-07-30): everything except `portAIn`.
    static constexpr std::size_t kSnapshotBytesV1 = 24;
    /// Current layout — v1 plus the port-A input pin latch.
    static constexpr std::size_t kSnapshotBytes = 25;
    inline void appendSnapshot(std::vector<uint8_t>& o) const
    {
        byteio::putU8(o, portAOut); byteio::putU8(o, portBOut);
        byteio::putU8(o, ddrA);     byteio::putU8(o, ddrB);
        byteio::putU8(o, acr);      byteio::putU8(o, pcr); byteio::putU8(o, sr);
        byteio::putU16(o, t1Latch); byteio::putU32(o, static_cast<uint32_t>(t1Counter));
        byteio::putU8(o, t1FireArmed ? 1 : 0);
        byteio::putU8(o, t2ll);     byteio::putU16(o, t2Latch);
        byteio::putU32(o, static_cast<uint32_t>(t2Counter));
        // Byte 21 was 0 or 1. Its upper bits are zero for ordinary T2.
        byteio::putU8(o, static_cast<uint8_t>((static_cast<unsigned>(t2Phase) << 1) | t2Active));
        // IFR bit 7 is computed on read, so the stored byte's bit 7 is free:
        // it carries "a flag of the last cycle is not on the pin yet"
        // (ifrFresh_). Re-derived from the counters alone, a restore held
        // the line one cycle where the running machine had not, and a
        // netplay / run-ahead replay diverged (bug hunt 2026-12-10).
        byteio::putU8(o, static_cast<uint8_t>((ifr & 0x7F) | (ifrFresh_ ? 0x80 : 0)));
        byteio::putU8(o, ier);
        byteio::putU8(o, portAIn);
    }
    /// The T1 and T2 counters of a saved section (at `d`, either layout) are
    /// ones a running 6522 can hold: at most the 16-bit latch plus two
    /// cycles, T1 down to -`t1Extra` (the MEGA Audio sits on -1). The
    /// session reader checks the same (safeMockingboardState); the card
    /// loaders did not, and an SDK / libretro state with a counter of
    /// 0x80000000 made the next timer read overflow (bug hunt 2026-12-09).
    static bool snapshotCountersInRange(const uint8_t* d, int t1Extra)
    {
        const auto i32 = [d](std::size_t at) {
            return static_cast<int32_t>(uint32_t(d[at]) | uint32_t(d[at + 1]) << 8 |
                                        uint32_t(d[at + 2]) << 16 | uint32_t(d[at + 3]) << 24);
        };
        const int32_t t1 = i32(9), t2 = i32(17);
        const unsigned phase = d[21] >> 1;
        if (phase && (!t2ClocksShift(d[4]) || phase > 2 || (d[17] != phase - 1))) return false;
        return t1 >= -t1Extra && t1 <= 65537 && t2 >= 0 && t2 <= 65537;
    }
    /// `size` selects the layout: kSnapshotBytesV1 for a pre-2026-07-30
    /// blob (portAIn absent → left at its reset value), kSnapshotBytes for
    /// the current one. Caller ensures at least `size` bytes are readable.
    inline void loadSnapshot(const uint8_t* d,
                             std::size_t size = kSnapshotBytes)
    {
        byteio::Reader r(d, size);
        portAOut = r.u8(); portBOut = r.u8(); ddrA = r.u8(); ddrB = r.u8();
        acr = r.u8(); pcr = r.u8(); sr = r.u8();
        t1Latch = r.u16(); t1Counter = static_cast<int32_t>(r.u32());
        t1FireArmed = r.u8() != 0;
        t2ll = r.u8(); t2Latch = r.u16(); t2Counter = static_cast<int32_t>(r.u32());
        const auto t2Flags = r.u8();
        t2Active = (t2Flags & 1) != 0;
        t2Phase = T2Phase::Count;
        if (t2ClocksShift(acr)) {
            if ((t2Flags >> 1) == 1 && !(t2Counter & 0xFF)) t2Phase = T2Phase::Reload;
            if ((t2Flags >> 1) == 2 && (t2Counter & 0xFF) == 1) t2Phase = T2Phase::Transfer;
        }
        const uint8_t ifrByte = r.u8();
        ifr = ifrByte & 0x7F; ier = r.u8();
        if (size >= kSnapshotBytes) portAIn = r.u8();
        // The hold, as saved (bit 7, appendSnapshot); which timer it was is
        // the one whose counter sits on 0 — the cycle after its underflow. A
        // blob without the bit (older) holds nothing.
        ifrFresh_ = 0;
        if (ifrByte & 0x80) {
            if (t1Counter + static_cast<int32_t>(quirks.t1ExtraCycles) == 0 && (ifr & IFR_T1))
                ifrFresh_ |= IFR_T1;
            if (!(acr & 0x20) && t2Counter == 0 && !t2Active && (ifr & IFR_T2))
                ifrFresh_ |= IFR_T2;
            if (!ifrFresh_) ifrFresh_ = ifr & (IFR_T1 | IFR_T2);
        }
    }

    // Composed Port reads: input pins (DDR=0) pulled high (Mockingboard /
    // Phasor have no inputs wired), output pins reflect the latch.
    inline uint8_t readPortB() const
    {
        const uint8_t input = 0xFF;
        uint8_t pb = static_cast<uint8_t>((portBOut & ddrB) | (input & ~ddrB));
        // ACR bit 7 (T1_SET_PB7): PB7 stops being a port bit and becomes
        // the T1 output. MAME overwrites it in `input_pb`, `output_pb` AND
        // `read_pb` (`6522via.cpp:595-631 @ mame0289`) without consulting DDRB
        // — the MOS 1977 reading; Rockwell's differs (see `t1Pb7`).
        if (acr & 0x80) pb = static_cast<uint8_t>((pb & 0x7F) | (t1Pb7 ? 0x80 : 0x00));
        return pb;
    }
    inline uint8_t readPortA() const
    {
        // Input pins come from `portAIn` (default 0xFF = pulled high, the
        // old hard-coded behaviour). Cards that drive port A externally —
        // the Mockingboard/Phasor AY READ strobe — latch the chip's bus
        // value there.
        return (portAOut & ddrA) | (portAIn & ~ddrA);
    }
    /// Latch an external level onto port A's input pins.
    inline void setPortAInput(uint8_t v) { portAIn = v; }

    /// What a guest read of a counter byte would return, with no side
    /// effect — `written + 1 - elapsed`, the line `read()` implements and
    /// `via_t1_rearm_chain` pins. The diagnostic panels re-implemented this
    /// as the RAW counter and were one too high on all four bytes, which is
    /// the one number somebody debugging a raster problem would trust.
    inline uint8_t counterReadback(bool t2, bool high) const
    {
        const int32_t rb = (t2 ? t2Counter : t1Counter) - 1;
        return static_cast<uint8_t>((high ? (rb >> 8) : rb) & 0xFF);
    }

    /// What a bus read of ORA/ORANH sees. With ACR bit 0 set the port is
    /// LATCHED: the value frozen by the last active CA1 edge stands until
    /// IFR.CA1 is acknowledged. MAME `6522via.cpp:662-671 @ mame0289` (ORA) and
    /// `:690-700 @ mame0289` (ORANH), both `(PA_LATCH_ENABLE(m_acr) != 0) && ((m_ifr
    /// & INT_CA1) != 0) ? m_latch_a : input_pa()`.
    inline uint8_t latchedPortA() const
    {
        if ((acr & 0x01) && (ifr & IFR_CA1)) return latchA;
        return readPortA();
    }

    /// The /IRQ pin as the 6502 acts on it. A flag raised on the LAST cycle
    /// the VIA has been advanced to (`ifrFresh_`) is readable in IFR at once
    /// but kept off the pin until one more cycle has passed: the 6502
    /// samples IRQ on an instruction's penultimate cycle, POM2's core at its
    /// boundary (M6502::step, "still approximate IRQ sampling"),
    /// and holding a last-cycle flag back one cycle is what makes the two
    /// agree. Together with the N + 2 flag edge in `advance()` this is the
    /// hardware: IFR polled exactly at N + 2 (mb-audit T6522_F/10/11), the
    /// interrupt taken where MAME's N + 3 used to put it (the French Touch
    /// raster pins).
    inline bool irqOut() const { return (ifr & ~ifrFresh_ & ier & 0x7F) != 0; }

    /// MAME 6522via.cpp:99 @ mame0289 — `CLR_PA_INT()` = `clear_int(INT_CA1 |
    /// ((!CA2_IND_IRQ(m_pcr)) ? INT_CA2 : 0))`, executed on EVERY read or
    /// write of register 1 (ORA, the handshake port). `CA2_IND_IRQ(c)` =
    /// `((c & 0x0a) == 0x02)` (6522via.cpp:51 @ mame0289) — when CA2 is configured as
    /// an "independent interrupt" input, an ORA access leaves IFR.CA2 set.
    /// IFR.CA1 is always cleared. Register $F (ORANH, "no handshake") has
    /// no such side effect (6522via.cpp:690-700 read, :888-896 write @ mame0289).
    /// Needed since setCa1NegativeEdge() can latch IFR.CA1 (Sound II
    /// SSI263 wiring) — a driver acking via the standard ORA access would
    /// otherwise see a stuck IRQ.
    /// [B] WDC W65C22, IFR clearing conditions and independent-input footnote.
    inline void clearPaInt()
    {
        uint8_t mask = IFR_CA1;
        if ((pcr & 0x0A) != 0x02) mask |= IFR_CA2;   // CA2 not independent
        ifr &= ~mask;
    }

    inline uint8_t computedIfr() const
    {
        // Bit 7 is the OR of the enabled flags, the node that drives /IRQ:
        // it rises WITH the flag. Only the pin is held a cycle (irqOut(),
        // `ifrFresh_`), for the 6502's sampling — a register read at N + 2
        // sees $C0 (bug hunt 2026-10-31; built on irqOut() it read $40).
        return static_cast<uint8_t>(
            (ifr & 0x7F) | ((ifr & ier & 0x7F) ? IFR_ANY : 0));
    }

    // T1 mode bits live in ACR bits 7..6.
    inline bool t1Continuous() const { return (acr & 0x40) != 0; }

    // 6522 read — `reg` in 0..15. Three reads have a side effect in this
    // model: ORA acknowledges IFR.CA1 (+ CA2 unless independent), T1CL
    // IFR.T1, T2CL IFR.T2. [B] Rockwell R6522 (29000D47 Rev. 9) p. 14,
    // Fig. 29 (IFR; page image): the chip also clears CB1/CB2 on a read or
    // write of ORB and the shift-register flag on a read or write of SR —
    // not modelled (the
    // CB lines and the shift register are not driven here). The byte itself
    // is `peek`'s, so what the debugger shows and what the CPU reads are one
    // line of code.
    inline uint8_t read(uint8_t reg)
    {
        const uint8_t v = peek(reg);
        switch (reg & 0x0F) {
        // MAME 6522via.cpp:662-688 (CLR_PA_INT() at :676) @ mame0289: the value is
        // sampled BEFORE the acknowledge, so a latched port A reads its
        // latch. CA2 pulse/handshake *output* modes stay unmodelled.
        case VIA_ORA:  clearPaInt();      break;
        case VIA_T1CL: ifr &= ~IFR_T1;    break;
        // T2CL read clears IFR.T2 (MAME `6522via.cpp:731-736 @ mame0289`).
        case VIA_T2CL: ifr &= ~IFR_T2;    break;
        default:                          break;
        }
        return v;
    }

    // The byte a CPU read of `reg` returns, with no side effect: nothing
    // acknowledged, nothing clocked. The debugger's view of a card's 6522
    // (`MockingboardCard::peekSlotRom` and its cousins) and the cards' own
    // diagnostics read this. The counters are as of the cycle the VIA was
    // last advanced to; see the card for how far that is from "now".
    inline uint8_t peek(uint8_t reg) const
    {
        switch (reg & 0x0F) {
        case VIA_ORB:    return static_cast<uint8_t>(readPortB() & quirks.portReadMask);
        case VIA_ORA:    return static_cast<uint8_t>(latchedPortA() & quirks.portReadMask);
        case VIA_DDRB:   return ddrB;
        case VIA_DDRA:   return ddrA;
        // Counter read-back: while a timer is ARMED the live counter
        // carries the +2 IRQ pre-bias (see T1CH/T2CH write cases), which
        // must NOT be visible to the guest — MAME's get_counter1_value()
        // returns `remaining - IFR_DELAY` while active (6522via.cpp:113-127
        // @ mame0289), i.e. our `counter - 2`. After underflow (one-shot
        // disarmed) MAME switches to the free-running 0xFFFF-elapsed
        // epoch; POM2 instead reloads the counter from the latch on every
        // underflow, one-shot or not, and raises IFR at counter == 0 (shown $FFFF; see advance()). A bare read of the biased counter
        // returned N+2 right after a T1CH write — absolute-value
        // detectors (write $12xx, read back expecting $12) saw $13.
        // T1 counter read-back bias is -1, NOT MAME's -IFR_DELAY (-2 on
        // our +2-biased counter): the visible line is `written + 1 -
        // elapsed` — the 6522 loads the counter on the phi2 AFTER the
        // T1C-H write, so a read e cycles later shows N-(e-1).
        // [A] French Touch's TRIBU, a chain tuned on the iron — code whose
        // cycle timings were tuned on a real machine is grade A (ruling of
        // 2026-11-08, CLAUDE.md); [C] is a ROM disassembly, which this is
        // not (DIX
        // anthology, GPLv3; github.com/Fr3nchT0uch/DIX TRIBU/Sources/main.a)
        // phase-locks five chained T1 IRQs per PAL frame by reading the
        // free-running counter mid-handler (`ADC $C404 … STA $C405`,
        // 21 cycles read→write) and re-arming with `TIMERn + readback`,
        // every TIMERn carrying "DELAY = 24 ; value FOR APPLEWIN / REAL
        // APPLE II". Per-link period = TIMERn + 21 + 1 + bias-line: the
        // -1 bias holds the chain at exactly 20280 cycles/frame (drift
        // 0, as released on hardware); with MAME's -2 every link lost
        // one cycle — POM2 running the real disk drifted -5 cycles/frame,
        // every raster edge crawling left one character cell every ~3
        // frames. The continuous auto-reload period stays latch+2
        // (`via_t1_continuous_period`, MAD EFFECT); the same -1 applies
        // disarmed (one-shot fired, counter free-running) so the line
        // is continuous through the underflow. Pinned by
        // `via_t1_rearm_chain`.
        // [A] Grouik (French Touch), e-mail of 2026-11-29: their code is
        // timed on REAL Mockingboards (8910/8913), so this chain is real-
        // 6522 timing; it agrees with [B] WDC § 2.6 and [A] mb-audit. (His
        // first card, a MegaAudio, interrupts one cycle late — AppleWin
        // #796, fixed in his code in June 2020; POM2 models that card apart,
        // `setMegaAudio`.) Cite the build: the re-arm reads
        // are commented out in the DIX repository's TRIBU (main.a
        // @ b7a6f233, `;ADC $CF08`); the chain transcribed in the test is
        // the standalone 2020 disk's. DEV.md § Mockingboard ▸ Which card
        // French Touch timed on.
        case VIA_T1CL: {
            const int32_t rb = t1Counter - 1;
            return static_cast<uint8_t>(rb & 0xFF);
        }
        case VIA_T1CH: {
            const int32_t rb = t1Counter - 1;
            return static_cast<uint8_t>((rb >> 8) & 0xFF);
        }
        case VIA_T1LL:   return static_cast<uint8_t>(t1Latch & 0xFF);
        case VIA_T1LH:   return static_cast<uint8_t>((t1Latch >> 8) & 0xFF);
        case VIA_T2CL: {
            // Read-back bias -1, NOT MAME's -2: the same hardware rule the
            // T1 cases above carry (commit c58528a) — the visible counter
            // line is `written + 1 - elapsed`, because the counter loads on
            // the phi2 AFTER the CxH write. T2 is the identical load/
            // decrement silicon ([B] Synertek SY6522, 1983 Data Book p. 3-92,
            // Fig. 18, page image: "T1 COUNT" and "T2 COUNT" on one time axis,
            // both N in the first cycle after the write; [B] W65C22 § 2.9,
            // p. 19: T2 one-shot "is similar to T1"), so MAME's extra cycle is
            // the same one-low divergence that made DIX rasters crawl on
            // T1; a beam-racer re-arming from a T2 read-back would drift
            // the same way. Unconditional, like T1, so the line stays
            // continuous through the underflow (armed counter carries the
            // +2 pre-bias; after the one-shot fires, the +0x10000 free-run
            // continues the same line). Pinned by `via_t2_timing`.
            const int32_t rb = t2Counter - 1;
            return static_cast<uint8_t>((rb & 0xFF) | quirks.t2ReadLoOr);
        }
        case VIA_T2CH: {
            const int32_t rb = t2Counter - 1;
            return static_cast<uint8_t>(((rb >> 8) & 0xFF) & quirks.t2ReadHiAnd);
        }
        case VIA_SR:     return sr;
        case VIA_ACR:    return acr;
        case VIA_PCR:    return pcr;
        case VIA_IFR:    return computedIfr();
        case VIA_IER:    return static_cast<uint8_t>(ier | quirks.ierReadBit7);
        case VIA_ORANH:  return static_cast<uint8_t>(latchedPortA() & quirks.portReadMask);
        default:         return 0xFF;
        }
    }

    // 6522 write. Returns a bit-pattern of which "events" happened so
    // the caller can react: bit 0 = Port B pins changed, bit 1 = Port A
    // output changed. Both are PIN edges: a store that moves no pin is
    // invisible to whatever hangs off the port.
    inline uint8_t write(uint8_t reg, uint8_t v)
    {
        uint8_t events = 0;
        switch (reg & 0x0F) {
        case VIA_ORB: {
            // [B] W65C22 data sheet §§ 2.2, 2.4; Rockwell R6522 p. 5 and
            //     Synertek SY6522 p. 3-89 (page images): port B handshakes
            //     "on a write operation only". An ORB store drives the output
            //     pins from the new latch; a store of the SAME byte moves
            //     no pin, and the only write strobe the chip can emit is
            //     CB2 in handshake / pulse mode — which no card here wires
            //     to the AY (MAME a2mockingboard.cpp:184 @ a2b6ba2d routes
            //     CB2 to the SC-01A alone). The AY cannot see such a store.
            // [A] (by report) AppleWin Mockingboard.cpp:366-437 @ 6c579da5
            //     — "functions only work from inactive state", from a test
            //     on a real Mockingboard (GH#320, Grouik / French Touch,
            //     2016): a held WRITE does NOT re-strobe R13.
            // [D] MAME 6522via.cpp:847-853 @ a2b6ba2d dispatches EVERY ORB
            //     store with outputs enabled and its ayboard re-runs
            //     via_psg_ctrl on each — an artefact of the port callback,
            //     not a bus event. POM2 adopted it on 2026-10-03 and
            //     reverted on 2026-11-01 (audit parite-queue-audio):
            //     AMONT FAUX, do not re-align. Pinned by
            //     mockingboard_bus_edges.
            const uint8_t prev = readPortB();
            portBOut = v;
            if (readPortB() != prev) events |= 0x01;
            break;
        }
        case VIA_ORA: {
            const uint8_t prev = portAOut;
            portAOut = v;
            // Writing ORA clears IFR.CA1 (+ CA2 unless independent) —
            // MAME 6522via.cpp:866-886 (CLR_PA_INT() at :875) @ mame0289.
            clearPaInt();
            if ((prev & ddrA) != (v & ddrA)) events |= 0x02;
            break;
        }
        // A DDR write moves PINS, not just the latch — the event has to be
        // reported on the composed pin value (`readPortB`/`readPortA`), which
        // is also what the consumer is handed. Comparing `latch & ddr` missed
        // every bit whose latch is 0: the pin goes from pulled-up 1 to driven
        // 0, a real edge, with both sides of the comparison reading 0. On the
        // Mockingboard and the Phasor that pin can be PB2, the AY's /RESET —
        // so a driver that drives only BC1+BDIR (DDRB = $03, /RESET left to
        // the board's pull-up) and later takes PB2 over as an output asserted
        // a reset the AY never saw, and kept the previous program's registers.
        case VIA_DDRB: {
            const uint8_t prev = readPortB();
            ddrB = v;
            if (readPortB() != prev) events |= 0x01;
            break;
        }
        case VIA_DDRA: {
            const uint8_t prev = readPortA();
            ddrA = v;
            if (readPortA() != prev) events |= 0x02;
            break;
        }
        case VIA_T1CL:
        case VIA_T1LL:
            t1Latch = (t1Latch & 0xFF00) | v;
            break;
        case VIA_T1CH:
            // Latch high, transfer latches into counter, start timer,
            // clear IFR.T1.
            t1Latch = (t1Latch & 0x00FF) | (static_cast<uint16_t>(v) << 8);
            // MAME schedules the FIRST T1 shot at `TIMER1_VALUE + IFR_DELAY`
            // (`6522via.cpp:927-943`, adjust at :941; IFR_DELAY = 3 at :102 @ mame0289)
            // — same constant the continuous reload uses (t1_tick,
            // `6522via.cpp:536-543 @ mame0289`). POM2's `advance()` raises IFR.T1 on
            // the cycle the counter reaches 0 (it shows $FFFF), so the +2
            // pre-bias puts the flag at N+2 (mb-audit T6522_F) and, held one
            // cycle off the pin by `ifrFresh_`, /IRQ at N+3 — MAME's
            // first shot. The RECURRING period below is
            // a different number — latch+2, not latch+3 — because IFR_DELAY
            // is a one-off underflow→IFR latency and does not repeat; see
            // the free-run comment in `advance()`. Same pre-bias protocol as
            // the T2CH case — see the DIX beam-racing rationale there.
            // Counter readback DELTAS are unaffected (pinned by
            // mockingboard_4am_detect).
            t1Counter = t1EffectiveLatch() + 2;
            t1FireArmed = true;
            ifr &= ~IFR_T1;
            // A T1CH write clears the PB7 flip-flop — but only when ACR.7
            // gives it the pin; while ACR.7 = 0 the flip-flop is held SET
            // (6522 die analysis, 6502.org "MOS 6522 dissection"; VICE
            // testprogs VIC20/via_pb7, checked on a real VIC-20; [D] MAME
            // 6522via.cpp:1034 @ b4d7ff30e2 `m_t1_pb7 = T1_SET_PB7(m_acr) ? 0 : 1`).
            t1Pb7 = (acr & 0x80) == 0;
            break;
        case VIA_T1LH:
            // Latch high only: NO counter transfer, NO restart — but the
            // T1 interrupt flag IS cleared. [B] Rockwell R6522 (29000D47
            // Rev. 9, 1987) p. 9 (page image): "The interrupt flag can be
            // cleared by writing T1C-H or T1L-H, by reading T1C-L"; [B] WDC
            // W65C22 § 2.6 p. 17: "reset by either writing high order T1
            // latch, or by reading low order T1 counter"; [B] MOS MCS6522
            // preliminary (Nov 1977) p. 6 table, "Reset T1 interrupt flag",
            // and p. 13 (page images); its p. 7 prose omits this write, as does Synertek's p. 3-92.
            // [A by report] mb-audit test 15 @ 3b6eb43f, on real cards. [D] MAME and AppleWin too.
            t1Latch = (t1Latch & 0x00FF) | (static_cast<uint16_t>(v) << 8);
            ifr &= ~IFR_T1;
            break;
        case VIA_T2CL:
            // Store the low latch only — no effect on the running counter
            // (MAME `6522via.cpp:945-947 @ mame0289`).
            t2ll    = v;
            t2Latch = static_cast<uint16_t>((t2Latch & 0xFF00) | v);
            break;
        case VIA_T2CH:
            // Latch high, transfer {t2lh:t2ll} into counter, clear IFR.T2,
            // arm T2 (MAME `6522via.cpp:949-967 @ mame0289`).
            t2Latch    = static_cast<uint16_t>((static_cast<uint16_t>(v) << 8) | t2ll);
            // MAME schedules the underflow IRQ at `TIMER2_VALUE + IFR_DELAY`
            // (`:958 @ mame0289`), with IFR_DELAY = 3 (latch-copy + IRQ-latch settle —
            // same constant T1 uses above). As for T1, `advance()` raises
            // IFR.T2 when the counter reaches 0: the +2 pre-bias puts the flag
            // at N+2 (mb-audit T6522_11) and /IRQ, held a cycle, at N+3. This
            // is what lets a Timer-2-synced beam-racer
            // (French Touch DIX: `T2 = 7512 - latency`) land its effect on the
            // intended scanline instead of two bytes early.
            // In PB6 pulse-counting mode (ACR.5) the counter does not run on
            // phi2 at all, so the load is visible at once: a read gives N, not
            // N+1 (die analysis; VICE; [D] MAME 6522via.cpp:174 @ b4d7ff30e2
            // returns m_t2cl | (m_t2ch << 8)).
            t2Counter  = static_cast<int32_t>(t2Latch) + ((acr & 0x20) ? 1 : 2);
            // With $FF low, the pre-bias crosses a byte boundary. The
            // first tick transfers the latch without clocking T2H.
            t2Phase = t2ClocksShift(acr) && t2ll == 0xFF ? T2Phase::Transfer : T2Phase::Count;
            ifr       &= ~IFR_T2;
            t2Active   = true;
            break;
        case VIA_SR:    sr  = v; break;
        case VIA_ACR: {
            // An ACR write arms nothing: T1 is armed ONLY by a T1CH write
            // (6522 die analysis — the "RS" flip-flop is set by that write
            // alone; VICE viacore; [D] MAME @ b4d7ff30e2 (since 33d8aca83c)
            // dropped the ACR re-arm POM2
            // had copied from it, and mb-audit T6522_1 on real Mockingboards
            // agrees). A one-shot that already fired stays quiet in
            // continuous mode until the next T1CH write.
            const uint8_t old = acr;
            // PA latching: enabling it while IFR.CA1 is already set freezes
            // the pins as they are NOW (die analysis; MOS/Synertek: "as long
            // as the CA1 interrupt flag is set, the data on the pins can
            // change without affecting the latches"; VICE).
            if (!(old & 0x01) && (v & 0x01) && (ifr & IFR_CA1)) latchA = readPortA();
            // T2 pulse counting (PB6): entering it, the counter takes one
            // more phi2 tick and freezes; leaving it, counting resumes one
            // cycle after the write (VICE testprogs viavarious/via9, captured
            // on a real VIC-20).
            if (!(old & 0x20) && (v & 0x20)) {
                t2Counter -= 1;                    // from 0 it wraps, as advance() does
                if (t2Counter < 0) t2Counter += 0x10000;
            }
            else if ((old & 0x20) && !(v & 0x20)) t2Counter += 1;
            if (!t2ClocksShift(v)) t2Phase = T2Phase::Count;
            else if ((old & 0x20) && (t2Counter & 0xFF) == 1) t2Phase = T2Phase::Transfer;
            acr = v;
            if (!(acr & 0x80)) t1Pb7 = true;   // ACR.7 = 0 holds the flip-flop set
            break;
        }
        case VIA_PCR:   pcr = v; break;
        case VIA_IFR:
            // Writing 1s to IFR clears those bits (only 0..6 user-clearable).
            ifr &= ~(v & 0x7F);
            break;
        case VIA_IER:
            // [B] WDC W65C22, IER: bit 7 selects set/clear for each masked bit;
            // [B] Rockwell R6522 p. 14 (page image), IER text and Fig. 30.
            if (v & 0x80) ier |= (v & 0x7F);
            else          ier &= ~(v & 0x7F);
            break;
        case VIA_ORANH: {
            const uint8_t prev = portAOut;
            portAOut = v;
            if ((prev & ddrA) != (v & ddrA)) events |= 0x02;
            break;
        }
        default: break;
        }
        return events;
    }

    /// Strobe an external CA1 input edge — used by Mockingboard "Sound II"
    /// when the on-board SSI263's A/!R signal toggles. PCR bit 0 selects
    /// the active edge: 0 = negative-going, 1 = positive-going. We model
    /// the canonical Mockingboard wiring (the SSI263's A/R pin (4) goes
    /// straight to CA1, [B] Arnold's clone schematic v1.0, page image, and FALLS on a
    /// request, [B] data sheet p. 4; D7, POM2's aRequest(), is its inverse), so `setCa1NegativeEdge()`
    /// sets IFR.CA1 only when PCR.0 == 0. If the host CPU has IER.CA1
    /// (= IFR_CA1 bit) enabled, `irqOut()` will then go high.
    /// AppleWin parity: `if ((GetPCR(m_device) & 1) == 0) UpdateIFR(0, IxR_SSI263)`.
    inline void setCa1NegativeEdge()
    {
        if ((pcr & 0x01) == 0) { latchPortAOnCa1(); ifr |= IFR_CA1; }
    }

    /// MAME `6522via.cpp:1107-1110 @ mame0289` (`ca1_w`): an active CA1 transition
    /// freezes port A into the input latch when ACR bit 0 is set. Done
    /// BEFORE IFR.CA1 is raised so `latchedPortA()` cannot return a
    /// stale latch on the very same edge.
    inline void latchPortAOnCa1()
    {
        if (acr & 0x01) latchA = readPortA();
    }

    // [B] MOS 6522 rev 0, ttlworks & Frank Wolf, 6502.org t=7241
    // post 93995 §§15a–d. When the SR selects T2, each low-byte borrow
    // decrements the high byte. Only T2L reloads. A high-byte borrow
    // sets IFR5 once per T2CH write. [D] VICE viacore.c @ 6dab92f1,
    // viacore_t2_zero_alarm, and VIC20/viavarious/via20 and via21.
    inline bool advanceShiftTimer(int cycles)
    {
        if (t2Phase != T2Phase::Count) {
            if (t2Phase == T2Phase::Reload)
                t2Counter = ((t2Counter - 1) & 0xFF00) + t2ll + 1;
            else
                --t2Counter;
            t2Phase = T2Phase::Count;
            if (--cycles == 0) return false;
        }
        const int visible = (t2Counter - 1) & 0xFFFF;
        const int first = (visible & 0xFF) + 1;
        if (cycles < first) {
            t2Counter = visible + 1 - cycles;
            return false;
        }
        // Collapse whole low-byte periods, including the $FF cycle.
        const int high = visible >> 8;
        const int period = t2ll + 2;
        const int left = cycles - first;
        const int borrows = 1 + left / period;
        const int phase = left % period;
        const int nextHigh = (high - borrows) & 0xFF;
        if (phase == 0) {
            t2Counter = ((nextHigh + 1) & 0xFF) << 8;
            t2Phase = T2Phase::Reload;
        } else {
            t2Counter = (nextHigh << 8) + period - phase;
        }
        if (!t2Active || borrows <= high) return false;
        if (left == high * period && !(ifr & IFR_T2)) ifrFresh_ |= IFR_T2;
        ifr |= IFR_T2;
        t2Active = false;
        return true;
    }

    // Advance T1 (and T2 in phase-2 mode) by `cycles` phase-0 (bus clock)
    // ticks — 1.0227 MHz NTSC, 1.0156 MHz PAL, whatever an accelerator does.
    // Sets IFR.T1/T2 on an armed underflow; T1 reloads from the latch on
    // EVERY underflow, one-shot or continuous (see below).
    inline bool advance(int cycles)
    {
        if (cycles <= 0) return false;
        // A cycle has passed: last time's last-cycle flags reach the pin.
        // Not reported as a fire — the cards re-read irqOut() after every
        // advance (MockingboardCard::updateIrq and friends).
        bool fired = false;
        ifrFresh_ = 0;
        const uint8_t ifrBefore = ifr;
        // T1. The visible counter is `t1Counter - 1` (see the T1CL read):
        // N, N-1 … 0, $FFFF, then N again ([B] Rockwell R6522 p. 8, Fig. 15,
        // page image: /IRQ falls on the $FFFF cell, "N + 1.5 CYCLES" after the
        // T1C-H write). The 6522 raises IFR.T1 on the
        // cycle the counter shows $FFFF — `t1Counter == 0` here — and
        // reloads on the NEXT one, so the period is latch + 2 and the first
        // shot after a T1CH write lands N + 2 cycles after it. mb-audit
        // T6522_F reads IFR on the 5th cycle of `LDA (zp),Y` exactly there
        // (real WDC/Rockwell 65C22s, AppleWin); POM2 used to raise IFR with
        // the reload, one cycle late — MAME's `TIMER1_VALUE + IFR_DELAY`.
        //
        // Done arithmetically on the un-reloaded line `lin`: the counter
        // passes through 0 at lin = 0, -P, -2P …, and every pass is an
        // underflow. A counter already sitting on 0 had its underflow
        // counted by the call that put it there.
        {
            // `extra` is `quirks.t1ExtraCycles` (0 on a 6522): the line is
            // counted shifted by it, so IFR rises and the counter reloads
            // that many cycles past $FFFF. At 0 every expression below is
            // the one a real 6522 has always run.
            const int64_t extra  = quirks.t1ExtraCycles;
            const int64_t period = static_cast<int64_t>(t1EffectiveLatch()) + 2 + extra;
            const int64_t before = t1Counter + extra;
            const int64_t lin    = before - cycles;
            int64_t underflows = 0;
            if (lin <= 0) {
                underflows = (-lin) / period + (before > 0 ? 1 : 0);
            }
            if (underflows > 0) {
                const bool armed = t1FireArmed;
                if (armed) {
                    ifr |= IFR_T1;
                    fired = true;
                    if (!t1Continuous()) t1FireArmed = false;
                }
                // PB7 toggles on an underflow only while ACR.7 drives it AND
                // the timer is armed: every underflow in continuous mode
                // (parity of the collapsed ones), only the first — armed — one
                // in one-shot. It TOGGLES (die analysis; VICE via_pb7).
                //
                // A latch of ZERO is no exception: the period is then 2
                // cycles and PB7 toggles every 2. POM2 froze it until
                // 2026-12-03, on MAME's old `if (TIMER1_VALUE > 0)`.
                // [B] Every data sheet states the toggle with no exception:
                //     MOS MCS6522 preliminary (Nov 1977) p. 7, "the signal on
                //     PB7 is inverted each time the counter reaches zero";
                //     R6522 (Rockwell 29000D47 Rev. 9, Jun 1987) p. 9, same
                //     words, Fig. 16 "N + 2 CYCLES"; W65C22 (WDC, 13 Sep
                //     2010) § 2.7 p. 18; SY6522 application note (Synertek,
                //     1982) § 3.2.4, "each succeeding half-phase will be
                //     N + 2 phi2 cycles". Read 2026-12-03 on the 6502.org /
                //     WDC PDFs — text layers, the figures on page images
                //     (the Rockwell scan's OCR is poor, the page legible).
                // [B] MOS 6522 rev 0 die trace (ttlworks & Frank Wolf,
                //     forum.6502.org t=7241, "16b) T1H control", 2022-07-11):
                //     the PB7 flip-flop "toggles during PHI2 after a Timer 1
                //     underflow when the 'Timer 1 active' RS flipflop is
                //     set" — the condition that sets IFR6; nothing reads the
                //     latch value. Rockwell/WDC layouts are not traced.
                // [A] mb-audit T6522_B @ 3b6eb43f, on real Mockingboards:
                //     with T1L = $0000, T1CH reads $FF and one cycle later
                //     $00 — the COUNTER underflows every 2 cycles.
                // [D] MAME b850d81a (2026-11-11 UTC, PR #16804) removed the
                //     guard: "A latch of 0 times out every 2 cycles, so PB7
                //     toggles every 2 cycles"; the PR says the Ensoniq
                //     Mirage clocks its MIDI ACIA from PB7 at latch 0 (not
                //     checked here). The guard (6522via.cpp:532 @ mame0287,
                //     :540 @ mame0289) came from the Victor 9000 (9cdce3047e,
                //     2025-04-11): an inference from EMULATED audio, never
                //     a measurement. VICE viacore.c @ 66952033 toggles too.
                // [F] PB7 itself at latch 0 was never scoped. Settled by: a
                //     scope on PB7 of a Mockingboard 6522 with ACR = $C0,
                //     T1L = 0 (expect a square wave, 4-cycle period); or, as
                //     indirect proof, the Ensoniq Mirage main-board schematic
                //     (PB7 = net SERCLK, per the MAME PR, not read) with its
                //     OS's T1 setup. No POM2 card wires PB7: a guest sees
                //     it only by reading ORB.
                if ((acr & 0x80) && armed) {
                    if (!t1Continuous())         t1Pb7 = !t1Pb7;
                    else if (underflows & 1)     t1Pb7 = !t1Pb7;
                }
            }
            // The counter reloads from the latch on EVERY underflow, one-shot
            // or continuous — one-shot only stops the interrupt (and PB7):
            // "Timer 1 still will be reloaded from the Timer 1 latches after
            // there was a Timer 1 underflow" (6522 die analysis, 6502.org);
            // mb-audit T6522_9 checks it on real Mockingboards (WDC 65C22,
            // Phasor, SMS); VICE ("contrary to the datasheet"), AppleWin and
            // MAME @ b4d7ff30e2 (since 33d8aca83c) agree. [B] Rockwell R6522
            // p. 8 Fig. 15 (page image) draws it too: one-shot, the counter
            // goes 0, FFFF, then N again; so does [B] Synertek SY6522
            // p. 3-92 Fig. 18 (page image). MOS 1977 p. 7 Fig. 5 (page image)
            // draws it running on, FF, FE, FD: mb-audit's [A] decides.
            //
            // Period is latch + 2 — the 6522 free-run contract. French Touch
            // "MAD EFFECT" computes its latch as `20280 - 2`
            // (`Sources/main.a`). Pinned by `via_t1_continuous_period`.
            // The reload is collapsed with a CEILING, so a slice ending ON an
            // underflow leaves the counter at 0 — showing $FFFF, underflow
            // already counted — rather than swallowing a period (bug hunt #8).
            if (lin < 0) {
                const int64_t reloads = (-lin + period - 1) / period;
                t1Counter = static_cast<int32_t>(lin + reloads * period - extra);
            } else {
                t1Counter = static_cast<int32_t>(lin - extra);
            }
            // Counter on 0 now = the underflow was this advance's last cycle.
            if (underflows == 1 && t1Counter + extra == 0 && (ifr & IFR_T1) && !(ifrBefore & IFR_T1))
                ifrFresh_ |= IFR_T1;
        }
        // T2 advance — phase-2 mode only.
        // Same edge as T1: IFR.T2 rises on the cycle the counter shows
        // $FFFF (`t2Counter == 0`), mb-audit T6522_11; the counter itself
        // just wraps and keeps counting ([B] Synertek SY6522 p. 3-92 Fig. 18,
        // page image: FFFF, FFFE, FFFD). Rockwell R6522 p. 10 Fig. 18 draws a
        // reload to N, against that sheet's own text ("continue to decrement").
        if (t2ClocksShift(acr)) {
            if (advanceShiftTimer(cycles)) fired = true;
        } else if ((acr & 0x20) == 0) {
            const int32_t before = t2Counter;
            t2Counter -= cycles;
            if (t2Active && before > 0 && t2Counter <= 0) {
                ifr |= IFR_T2;
                fired = true;
                t2Active = false;
                if (t2Counter == 0 && !(ifrBefore & IFR_T2)) ifrFresh_ |= IFR_T2;
            }
            while (t2Counter < 0) t2Counter += 0x10000;
        }
        return fired;
    }
};

} // namespace pom2

#endif // POM2_VIA6522_H
