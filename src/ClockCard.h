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

// ClockCard — ThunderClock+-compatible real-time clock card. Plugs into
// a slot (4 by convention) and emulates the bit-banged uPD1990AC RTC
// chip well enough that ProDOS 8 / 2.4's hardcoded ThunderClock driver
// reads host wall-clock through it. With this in place ProDOS file
// timestamps and BASIC.SYSTEM `DATE` / `TIME` reflect real time.
//
// Detection signature
// -------------------
// ProDOS scans slots 1-7 at boot for the canonical clock-card bytes:
//
//   $Cs00 = $08,  $Cs02 = $28,  $Cs04 = $58,  $Cs06 = $70
//
// (Signature BYTES: in the U9 v1.3 EPROM $Cs04 is the operand of
// BIT $FF58, not a CLI.)
//
// [C] ThunderClock+ U9 v1.3, +$00..$0C: all four signature bytes match.
// +$08 sets carry and branches to +$0C, while +$0B clears carry.
// On match ProDOS copies its ThunderClock driver into RAM (around $D742)
// and rewrites its $BF06-$BF08 vector to JMP into that copy — and that
// driver CALLS THE CARD'S FIRMWARE: `LDA #$A3 / JSR $Cs0B` (format `#`)
// then `JSR $Cs08`, which leaves "MM,DW,DD,HH,MN,SS" in $200 (Apple II
// Technical Note ProDOS #1). The firmware talks to the chip through the
// device-select range below. Without roms/thunderclock_u9_v1.3.bin the
// page is POM2's own fallback with the same two entries (buildRom).
//
// uPD1990AC bit-bang protocol
// ---------------------------
// All chip access goes through a single soft-switch register at $C0n0
// (slot 4 → $C0C0):
//
//   write $C0n0:
//     bit 0  DATA_IN     (serial command bit input)
//     bit 1  CLK         (rising edge = shift one bit)
//     bit 2  STB         (rising edge = latch mode bits)
//     bit 3  C0          mode bit 0
//     bit 4  C1          mode bit 1
//     bit 5  C2          mode bit 2
//
//   read  $C0n0:
//     bit 5  IRQ_ASSERTED (this card pulled the slot IRQ line — [B] manual p. 5-3)
//     bit 6  TP          (the chip's timing pulse — board schematic)
//     bit 7  DATA_OUT    (LSB of shift register, sampled after CLK)
//
// Interrupts (TP / Timing-Pulse)
// ------------------------------
// The uPD1990AC's TP output toggles at a software-selectable rate. The
// ThunderClock+ wires TP (gated by an enable latch) to the slot IRQ line,
// giving a periodic interrupt source (used by clock/scheduler utilities).
// [B] ThunderClock Plus manual ch. V, pp. 5-1 to 5-4:
//
//   write $C0n0 bit 6 ($40)  enable interrupts   ("INTERRUPT CONTROL REG")
//   write $C0n0 bit 6 = 0     disable: no new request, a pending one stays
//   LDA $C088,Y               clears a pending request and holds it clear
//   LDA $C080,Y               re-arms the card (deviceSelectRead has the sources)
//   RESET                     disables interrupts and holds the request clear
//
// "The THUNDERCLOCK CONTROL REGISTER must always be addressed using the
// indexed-Y mode" (p. 5-2, text layer): the dummy read of STA $C080,Y re-arms
// the card. A rule POM2 does not enforce: the board's SET/PROTECT switch must be in SET to change the interrupt rate
// (p. 5-4, where setting the time also selects 64 Hz) — POM2's is always SET.
//
// The rate is the chip's TP rate, selected via the C0/C1/C2 mode field:
// MODE_TP_64HZ/256/2048 (= codes 4, 5, 6). The parallel uPD1990AC's 3-bit
// C field can't reach the uPD4990A interval timers (1/10/30/60 s, enum
// 8..11), so those are not modelled — and it cannot reach MODE_TP_4096HZ
// either. Code 7 on the PARALLEL field is MODE_TEST: MAME
// `upd1990a.cpp:198-205 @ mame0289` `stb_w` does `m_c = m_c_unlatched; if (m_c == 7)
// m_c = MODE_TEST;` unless `is_serial_mode()` (`:63-67 @ mame0289`, a uPD4990A with
// C=7), and `a2thunderclock.cpp:94 @ mame0289` fits a plain `UPD1990A`. So 4096 Hz is
// simply not a rate this card can produce. [B] NEC p. 797 (page image): TEST
// MODE advances the counters at 1024 Hz (all in parallel with OUT ENBL=0,
// the time counter with OUT ENBL=1). [F] Not modelled: POM2's time stays the
// host's in test mode. [D] MAME makes a following SHIFT / TIME_READ latch put
// TP at 32 Hz (`:240-242`, `:307-309 @ mame0289`); POM2 does the same. The
// firmware exposes only 64/256/2048 Hz to the user ("," "." "/" write-mode
// chars), so nothing shipped ever writes 7.
//
// To read time, the host driver writes mode = 0b011 (MODE_TIME_READ),
// pulses STB to load the current time counter into the 40-bit shift
// register, strobes MODE_SHIFT (0b001: CLK shifts only there), then pulses
// CLK 40 times, sampling bit 7 of $C0n0 before each rising edge to
// assemble 5 bytes:
//
//   sec, min, hr, day, (month<<4)|dow
//
// There is NO year on this chip: [B] NEC data sheet p. 795, a 40-bit register; [D] MAME
// upd1990a.cpp:396 @ mame0289, 5 bytes; [C] the ThunderClock firmware clocks exactly
// 10 nibbles = 40 pulses (see the 40-bit note in deviceSelectWrite).
// The host driver converts BCD → binary and packs into ProDOS DATE/TIME,
// supplying the year itself.

#ifndef POM2_CLOCK_CARD_H
#define POM2_CLOCK_CARD_H

#include "SlotPeripheral.h"
#include "CpuClock.h"

#include <array>
#include <cstdint>
#include <ctime>
#include <memory>
#include <string>
#include <string_view>

class ClockCard : public SlotPeripheral
{
public:
    static constexpr int kDefaultSlot = 4;

    /// Construct with the slot number this card will be plugged into.
    /// The slot bakes into the slot ROM signature offsets but does not
    /// affect the chip protocol.
    explicit ClockCard(int slot = kDefaultSlot);

    int  getSlot() const { return slot; }

    // ─── SlotPeripheral overrides ────────────────────────────────────────
    std::string_view name() const override { return "Clock (ThunderClock+)"; }
    uint8_t deviceSelectRead (uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;
    uint8_t slotRomRead(uint8_t low8) override { return rom[low8]; }
    bool    peekSlotRom(uint8_t low8, uint8_t& out) const override { out = rom[low8]; return true; }
    // //c-class profiles force INTCXROM on, masking every slot ROM with
    // the internal IORom — which means ProDOS's slot scan never sees the
    // $08/$28/$58/$70 ThunderClock signature at $Cs00/02/04/06. Punch
    // the hole so a clock plugged into a free //c slot (typically sl7;
    // sl3 collides with the built-in 80-col firmware) is detectable.
    bool    exposesIicOnboardRom() const override { return true; }
    void    onReset() override;
    void    advanceCycles(int cycles) override;

    /// Emulated CPU clock, for converting the chip's own-crystal TP rate
    /// into emulated cycles. The uPD1990AC's TP derives from ITS crystal
    /// (a real-time reference), so the period in CPU cycles must follow
    /// the host standard: left at the NTSC constant, TP ran 0.7 % slow in
    /// wall-clock under PAL (64 Hz became 63.55 Hz for a guest using TP
    /// IRQs as a timebase). Wired from EmulationController::setVideoStandard.
    void setCpuClock(double hz) override;
    void setMachineCpuClock(double hz) override;
    /// The video standard's crystal clock, never scaled by an accelerator.
    /// TP and DATA_OUT are counted in cycles of THIS clock, converted from
    /// CPU cycles at the machine's rate: the uPD1990AC runs off its own
    /// 32.768 kHz crystal, so its pulses are real time whatever the 6502's
    /// speed, and a record counted this way is the same under every
    /// accelerator (see tpHalfPeriodQ8_). Until it is called the timebase
    /// follows the CPU clock, as a hand-built card in a test expects.
    void setStandardClock(double hz) override;

    /// Snapshot/rewind: 'CLK1'-tagged blob with the uPD1990AC bit-bang
    /// state (40-bit shift register + edge-detect latches + mode), the
    /// user time offset and the TP/IRQ timer. Host wall-clock is NOT
    /// serialized — the clock keeps telling real time — but a rewind
    /// mid-shift-out used to resume against the LIVE shift register and
    /// hand ProDOS a garbled date.
    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;

    // ─── Interrupt / TP state (for debug panels + tests) ─────────────────
    /// True when the INTERRUPT CONTROL REGISTER enable bit ($C0n0 bit 6)
    /// is set, i.e. TP edges currently reach the slot IRQ line.
    bool interruptsEnabled() const { return irqEnabled_; }
    /// True while a TP-driven interrupt request is latched (read bit 5).
    /// [A] Rev. 880-02 trace: a read with A3 high clears the request.
    bool interruptPending() const { return irqPending_; }
    /// Currently-selected TP rate in Hz (0 = TP timer stopped). One of
    /// 64 / 256 / 2048 once a TP/REGISTER_HOLD mode has been latched, or 32
    /// after a SHIFT / TIME_READ latched while the chip is in MODE_TEST.
    /// Never 4096: that enum value is unreachable through the parallel C
    /// field (see the MODE_TEST note at the top of this file).
    int  tpRateHz() const { return tpRateHz_; }
    /// [D] MAME upd1990a.cpp:353 @ mame0289 `m_testmode` — mode code 7 latched.
    bool testModeActive() const { return testMode_; }

    /// Time-source hook. Defaults to `pom2::hostLocalTimeNow()` (HostClock.h: local time, or a
    /// recording's own clock; reentrant:
    /// this card converts on the CPU thread while the UI thread converts
    /// times of its own); the public test factory below swaps in a
    /// deterministic source.
    using TimeFn = std::tm (*)();

    /// Test-only factory: build a ClockCard that reads time through
    /// `fn` instead of the host clock. Returns a unique_ptr so the
    /// caller can transfer it to a SlotBus.
    /// `probeDump=false` skips the roms/ probe so a test can build the
    /// dump-less (synthetic ROM, empty expansion window) card on a tree
    /// that ships the EPROM.
    static std::unique_ptr<ClockCard> makeForTest(int slot, TimeFn fn,
                                                  bool probeDump = true);

    // ─── Expansion ROM ($C800-$CFFF) ────────────────────────────────────
    // Populated only when a 2 KB Thunderware U9 dump is loaded — the synth
    // ROM and the 256 B variant leave it empty (open bus).
    uint8_t expansionRomRead(uint16_t offset) override;
    bool    peekExpansionRom(uint16_t offset, uint8_t& out) const override;
    /// [D] MAME a2thunderclock.cpp:73 @ mame0289 `take_c800() const override { return true; }`
    /// — the ThunderClock+ drives /IOSTB, but only when the 2 KB Thunderware
    /// EPROM is actually loaded. With the synthetic ROM, or with the 256-byte
    /// slot-ROM-only dump `tryLoadDump` also accepts, `expansionRomRead`
    /// answers $FF for the whole window — latching it then starved whichever
    /// card really serves $C800 (bug hunt #9; same rule as the Grappler+).
    bool installSessionIdentity(const std::vector<uint8_t>& bytes);
    bool takesC800() const override { return expansionRomLoaded_; }
    /// The enable latch lets go on ANY $CC00-$CFFF access, and RESET clears
    /// it; the EPROM answers $C800-$CBFF only (its A10 is grounded).
    /// [A] Schematic of a rev 880-02 board traced by a third party (M.
    ///     Aikens, 2024-11-03; not Thunderware's drawing; page image,
    ///     markadev/AppleII-RevEng @ c98d14e8): latch U5C/U5D, set by /IOSEL,
    ///     reset by U4C = /RES AND U5B, U5B = NAND(/IOSTB active, A10).
    /// [C] The v1.3 dump agrees: $CC00-$CFFF is all $FF.
    bool releasesC800At(uint16_t offset) const override { return offset >= 0x400; }
    bool releasesC800OnReset() const override { return true; }

    /// Was the slot ROM sourced from a real Thunderware U9 dump (vs the
    /// synthetic ProDOS-signature stub)? Surfaced for the UI's About /
    /// hardware-status panel.
    bool romFromDump()           const { return romFromDump_; }
    /// Path the dump was loaded from (empty when synthetic).
    const std::string& romSource() const { return romSource_; }
    /// The fallback page failed to assemble (SlotRomAsm) — a test bug.
    bool romLayoutError() const { return romLayoutError_; }

private:
    int slot;
    std::array<uint8_t, 256>   rom{};
    std::array<uint8_t, 0x800> expansionRom_{};   // $C800-$CFFF (2 KB)
    bool                       expansionRomLoaded_ = false;
    bool                       romFromDump_        = false;
    bool                       romLayoutError_     = false;
    std::string                romSource_;
    TimeFn timeFn;

    // ── uPD1990AC bit-bang chip state ─────────────────────────────────
    //
    // The 40-bit shift register lives in the FIRST 5 of these 6 bytes, in
    // shift-out order (LSB of byte 0 goes out first):
    //   shiftReg[0] = seconds (BCD)
    //   shiftReg[1] = minutes (BCD)
    //   shiftReg[2] = hours   (BCD)
    //   shiftReg[3] = day     (BCD)
    //   shiftReg[4] = (month << 4) | (day_of_week)
    //   shiftReg[5] = UNUSED — the chip has no year counter; kept only so
    //                 the array shape (and the snapshot blob) is stable.
    //
    // STB rising edge with MODE_TIME_READ snapshots host time and loads
    // the first five bytes. Each subsequent CLK rising edge shifts the whole
    // bank right by one bit, with DATA_OUT exposing the new LSB of
    // shiftReg[0].
    std::array<uint8_t, 6> shiftReg{};
    uint8_t prevWrite = 0;        // last value seen at $C0n0 write
                                  // (for CLK / STB rising-edge detection)
    uint8_t lastMode  = 0;        // latched group-0 command (0..3; 4-7: an older record)

    // ── MODE_TIME_SET state ────────────────────────────────────────────
    //
    // When the host commits MODE_TIME_SET (STB rising edge after loading
    // the shift register via 40 CLK pulses in MODE_SHIFT), the resulting
    // BCD bytes are converted back to a `time_t` and the delta against
    // the host clock at that moment is stored as `userOffsetSeconds`.
    // Subsequent reads compose `timeFn() + userOffsetSeconds` so the
    // "set time" advances naturally with wall-clock.
    //
    // But NOT from the Time Set itself: [B] NEC uPD1990AC data sheet
    // (1983 NEC Integrated Circuits for Consumer Use) p. 797, Time set MODE
    // [010]: "Presets the data of the 40 Bit Shift Register in the Time
    // Counter. Resets the Flip-Flop (F/F) of 11 to 15 bits of the 15 Stage
    // Binary Divider and hold the Time Counter. By setting other command of
    // group "0", the Time Counter is released from the reset and the hold."
    // So a Time Set parks the set instant in `heldTime_` and the offset is
    // only taken against the host clock when the next Register Hold /
    // Shift / Time Read strobes (releaseHeldCounter). [D] MAME
    // upd1990a.cpp:246-283 @ mame0289 (`m_timer_clock->enable(0)`, l. 249);
    // master 5cc9a8d408 `m_counter_held`. Audit parite-upd1990a constat 1.
    //
    // For a test injector returning a fixed timestamp, the offset is
    // captured once and the effective time stays pinned — matching the
    // existing fixed-snapshot behaviour the smoke test relies on.
    bool        userOffsetActive  = false;
    bool        zoned_            = false;   // from a CLK1 record: times in the host's zone
    std::time_t userOffsetSeconds = 0;
    bool        counterHeld_      = false;   // Time Set seen, not released
    std::time_t heldTime_         = 0;       // the set instant while held
    /// End a Time Set's counter hold: the clock starts from the set
    /// instant NOW (NEC p. 797; application note p. 1117).
    void releaseHeldCounter();

    // ── uPD1990AC TP (Timing Pulse) timer ──────────────────────────────
    //
    // The chip toggles its TP output at 2× the labelled rate ([D] MAME
    // upd1990a.cpp:227, 319-320 @ mame0289 programs `m_timer_tp` at `(clock()/div)*2`).
    // We track the labelled rate plus the CPU cycles per toggle, and drive
    // the toggle from `advanceCycles()`. A TP rising edge is the IRQ-worthy
    // event, so the slot IRQ fires `tpRateHz_` times per second while
    // enabled. tpHalfPeriodQ8_ == 0 means the timer is stopped.
    //
    // Both are in 1/256ths of a cycle of the STANDARD's clock (Q8), not of
    // the CPU's: [B] NEC uPD1990AC data sheet (1983 NEC Integrated Circuits
    // for Consumer Use) p. 792, "employs the oscillation of a 32.768 kHz
    // crystal as a reference" and "Provided with timing pulse outputs
    // (Selection of 64 Hz, 256 Hz or 2 048 Hz)"; p. 797, "64 Hz (duty 50 %)
    // is output from the TP terminal". [D] MAME a2thunderclock.cpp @ mame0289
    // clocks the chip from that 32.768 kHz crystal, not the bus (audit
    // parite-upd1990a-2026-11-01; `kChipXtalHz`). Nothing the Apple's
    // clock does reaches that crystal, so TP is real time under any
    // accelerator and on either standard. The Q8 period used to be counted
    // in the machine's (accelerated) CPU cycles: the same real-time rate, but
    // a record no detached validator — built at the standard clock — could
    // reproduce, so every session saved with a Zip Chip, a FASTChip or a
    // TransWarp running and TP armed was refused by its own loader
    // (2026-11-30). CPU cycles reach this timebase through `toStandard_`
    // with `standardCarry_` kept for exactness; on a stock machine the two
    // clocks are one and nothing is converted. The exact half-period is
    // `timebaseHz() / (2·rate)`, which is fractional: 249.69 cycles at
    // 2048 Hz on an NTSC machine. Rounding that to a whole 250 and
    // subtracting it every toggle is a SYSTEMATIC error, not a dithered one —
    // measured 2045.45 Hz against a nominal 2048 (-0.12 %, 4.5 s/hour for a
    // guest using TP as its timebase). The chip's TP derives from its own
    // 32.768 kHz crystal, so it is a real-time reference and that drift is
    // the same defect class as the 0.7 % PAL error `setCpuClock` exists to
    // fix. In Q8 the residue is carried and the rate lands within 10 ppm.
    /// Exact half-period for `hz`, in 1/256ths of a CPU cycle, at
    /// timebaseHz(). One place so setTpRate, setCpuClock and the
    /// snapshot loader cannot drift apart.
    int  tpHalfPeriodQ8For(int hz) const;

    // Once supplied, machine time owns these guest-visible oscillators;
    // later paced notifications must not rescale their pending phases.
    bool machineClockSet_ = false;
    void applyMachineClock(double hz);
    double cpuClockHz_       = static_cast<double>(POM2_CPU_CLOCK_HZ);
    // The standard's crystal clock (0 = not given: the CPU clock), standard
    // cycles per CPU cycle (1 on a stock machine), and the fraction of a
    // standard cycle not yet counted — machine state under an accelerator,
    // saved as the record's optional last tail.
    double standardClockHz_  = 0.0;
    double toStandard_       = 1.0;
    double standardCarry_    = 0.0;
    double timebaseHz() const { return standardClockHz_ > 0.0 ? standardClockHz_ : cpuClockHz_; }
    /// The clocks moved: re-derive the ratio, and rescale the TP and
    /// DATA_OUT phases when the TIMEBASE moved (`oldTimebase`).
    void retime(double oldTimebase);
    int  tpRateHz_           = 0;
    int  tpHalfPeriodQ8_     = 0;
    int  tpAccumQ8_          = 0;
    bool tpLevel_            = false;     // current TP output level

    // [D] MAME upd1990a.cpp:216-218 @ mame0289 `m_testmode`. Mode code 7 on the PARALLEL
    // C0/C1/C2 field is MODE_TEST on a plain uPD1990A (`:202-204 @ mame0289`), NOT
    // "TP 4096 Hz" — that enum value is only reachable through a uPD4990A's
    // serial command byte, and `a2thunderclock.cpp:94 @ mame0289` fits the 1990A.
    // While set, MODE_SHIFT / MODE_TIME_READ program TP to 32 Hz
    // (`:240-242`, `:307-309 @ mame0289`) instead of leaving it alone.
    bool testMode_           = false;

    // DATA_OUT's pulse in REGISTER_HOLD (1 Hz) and TIME_READ (0.5 Hz): the
    // level the count starts from and the timebase cycles since; a Hold strobe
    // does not restart them. In the snapshot since
    // 2026-11-07 (second optional tail): a restore used to restart the wave.
    bool     dataOutStart_  = false;
    uint64_t dataOutCycles_ = 0;
    bool dataOut() const;

    // ── ThunderClock+ interrupt logic (card-level, POM2-original) ───────
    //
    // [D] MAME a2thunderclock.cpp:92-96 @ mame0289 never binds the chip's
    // tp_callback, so the TP→IRQ path is not modelled upstream; the wiring here
    // follows [B] the ThunderClock Plus manual ch. V. `irqEnabled_` is the $C0n0 bit-6
    // enable latch; `irqPending_` is the request flip-flop clocked by TP;
    // `irqHeldClear_` is A3 of the last status read (1 = request held clear).
    bool irqEnabled_ = false;
    bool irqPending_ = false;
    bool irqHeldClear_ = true;

    void buildRom();

    /// Probe `roms/thunderclock_u9_v1.3.bin` (and a couple of name variants)
    /// and load it in place of the synthetic ROM if found. Accepts a 256 B
    /// slot-ROM-only dump or a 2 KB dump that also covers $C800-$CFFF. On
    /// failure (missing / wrong size / signature mismatch) the synthetic
    /// ROM stays in place. Called once from the constructor before
    /// `onReset`. See `Thunderware Thunderclock Plus` /
    /// `Thunderware_REV_1.3_ROM_U9.bin` in markadev/AppleII-RevEng.
    void tryLoadDump();

    /// (Re)program the TP timer for a freshly-latched C0/C1/C2 mode.
    /// The three TP modes set the rate; REGISTER_HOLD sets 64 Hz only when it
    /// releases test mode, and SHIFT / TIME_READ set 32 Hz only in test mode.
    /// Called on STB rising edge.
    void programTpTimer(uint8_t mode);

    /// Set the TP rate in Hz (0 = stop) and recompute the per-toggle cycle
    /// budget. Resets the accumulator so the rate change takes effect from
    /// the next edge.
    void setTpRate(int hz);

    /// Clear a pending interrupt request and release the slot IRQ line.
    /// The enable latch is left intact so a periodic source keeps firing.
    void clearIrqRequest();

    /// Resolve the time the next MODE_TIME_READ snapshot should emit.
    /// Without a prior TIME_SET this is just `timeFn()`; with a TIME_SET
    /// it is `timeFn()` adjusted by `userOffsetSeconds`.
    std::tm effectiveTime() const;

    /// Snapshot the effective time into shiftReg as five bytes (40 bits).
    /// Called on STB rising edge when MODE_TIME_READ is selected.
    void latchTimeToShiftReg();

    /// Commit the contents of shiftReg as the new "set time" — converts
    /// the 5 BCD bytes to a `time_t` (in the year nearest the host's that
    /// holds the written date on the written weekday) and HOLDS it; the
    /// delta vs the host clock is taken when the next group-0 command
    /// releases the counter (releaseHeldCounter). Called on STB rising
    /// edge when MODE_TIME_SET is selected.
    void commitTimeSetFromShiftReg();

    ClockCard(int slot, TimeFn fn, bool probeDump = true);
};

#endif // POM2_CLOCK_CARD_H
