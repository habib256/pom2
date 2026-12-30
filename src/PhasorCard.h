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

// PhasorCard — Applied Engineering Phasor sound card. Dual-mode
// successor to the Mockingboard: starts in Mockingboard-compat mode
// (so existing MB software works untouched) and software-switches to
// Phasor-native mode (4× AY-3-8913 → 12 voices, doubled chip clock).
//
// Hardware ([D] VIAs, AYs: MAME a2mockingboard.cpp:192-208 @ mame0289; SSI263s: AppleWin, below):
//
//   * 2 × 6522 VIAs (identical to Mockingboard's 2-VIA layout)
//   * 4 × AY-3-8913 PSGs (vs Mockingboard's 2)
//   * 2 × SSI263AP speech chips (primary VIA2, secondary VIA1); the card
//     shipped with the primary only, and each speaks on one side
//   * Mode register (3 bits) driven by reads/writes to $C0(8+s)X
//
// Address map (s = slot number) — AppleWin hardware model, pinned at
// 6c579da5bd94 Mockingboard.cpp:683-692,780-790. VIA selection depends
// on the mode (see PhasorCard::viaSelect):
//
//   Mockingboard-compat mode:
//     $Cs00..$Cs7F   VIA1   (reg = low 4 bits)
//     $Cs80..$CsFF   VIA2   (reg = low 4 bits)
//   Phasor-native mode (via_sel = ((off & $80) >> 6) | ((off & $10) >> 4)):
//     $Cs00..$Cs0F   no VIA (undecoded)
//     $Cs10..$Cs1F   VIA1
//     $Cs80..$Cs8F   VIA2
//     $Cs90..$Cs9F   BOTH   (write broadcast; read = OR of both bytes)
//   The native A7/A4 decode repeats over the whole page (AppleWin
//   6c579da5bd94 Mockingboard.cpp:683-692), without MAME's range gate.
//   Echo+ mode: every 16-byte window maps VIA2. Undefined modes select none.
//   Native SSI reads: $Cs20..2F secondary, $Cs40..4F primary,
//   $Cs60..6F both (reference secondary precedence). Only D7 is driven.
//   SSI writes in native/compat modes select primary on A6, secondary on
//   A5 across the full page, independently of simultaneous VIA selection.
//   Native speech IRQ is direct; compat routes primary/secondary via CA1
//   on VIA2/VIA1. Echo+ hides speech access/IRQ but playback continues.
//   $C0(8+s)0..F     Mode soft-switch (see below)
//
// 6522 → AY wiring (per VIA, same as Mockingboard):
//
//   Port A (8 bits)   → AY data bus D0..D7
//   Port B bit 0      → AY BC1
//   Port B bit 1      → AY BDIR
//   Port B bit 2      → AY /RESET (active LOW)
//   Port B bit 3..4   → CHIP-SELECT (Phasor-native only — see below)
//
// Chip-select decode (native/Echo+, hardware notes in AppleWin GH#1192):
//
//     chip_sel = (~(port_b >> 3)) & 3
//
//   chip_sel:
//      0  none selected   (e.g. PB[4:3] = 0b11 → both bits high → nothing)
//      1  secondary AY    (PB3 low: VIA1 → AY2; VIA2 → AY4)
//      2  primary AY      (PB4 low: VIA1 → AY1; VIA2 → AY3)
//      3  BOTH AYs        (reads OR the driven bytes)
// Native GAL ([A] tomcw's sequences on a real Phasor, AppleWin issue #1192): secondary LATCH addresses/selects both AYs; primary LATCH
// deselects secondary. Primary READ/WRITE also reaches a selected secondary.
// Echo+ retains independent latches. GAL deselection uses reserved bit 6
// of the AY latch byte, preserving snapshot offsets and v1/v2 compatibility.
//
// In Mockingboard-compat mode, PB3..7 are ignored: VIA1 always drives
// AY1, VIA2 always drives AY3 (AY2 / AY4, the "extra" Phasor chips,
// cannot be written and keep playing whatever they were left with). This matches the real card's compat default.
//
// Mode soft-switch. [A] A real Phasor, as AppleWin 3f2fe6612d Mockingboard.cpp:856-870
// reports ("empirical observations"):
//
//   On any read OR write to $C0(8+s)X with offset bits = [b3, b2, b1, b0]:
//     if b3 == 1:                clear mode bits 2:0
//     mode |= (offset & 0b111)
//
//   Resulting mode values:
//     PH_Mockingboard = 0      (compat)
//     PH_Phasor       = 5      (native; written via $C0(8+s)D after clear)
//     PH_EchoPlus     = 7      (VIA2 / dual AY, mirrored to both speakers)
//
//   Initial mode at reset = PH_Mockingboard. Power-up software can
//   switch via the canonical $C0(8+s)8 (force MB) → $C0(8+s)5 (set bits
//   to 5 = Phasor) pattern, or the simpler single-write $C0(8+s)D
//   (clear-then-set-5).
//
// Clock scaling. In Phasor-native mode the AY chip clock is doubled
// (kAyClockHz * 2), so periods produce notes one octave higher than the
// same register values would on a Mockingboard. The chip-clock multiplier
// is surfaced as `clockScale()` for the audio synthesiser to apply.
// [C] Applied Engineering's own player (Phasor disks, 1986,
// MUSIC/PLAY.BIN, org $4000) selects native mode (read of $C0nD) and
// takes its periods from the table at $400E: 24 quarter tones, first
// 4638, note n = table[n % 24] >> (n / 24). COMPOSER's staff code draws
// note byte 78 (period 487.5) on the ledger line between the staves,
// i.e. middle C: 2 040 968 / (16 x 487.5) = 261.7 Hz; at 1 020 484 Hz it
// would be 130.8 Hz, an octave low. [D] AppleWin Mockingboard.cpp:894-910
// @ 6c579da5bd94 and MAME a2mockingboard.cpp:551-563 @ mame0289 double it
// too. [B] against: AE's User's Manual v1.1 p. 26 (text layer),
// "Frequency = 1,020,484 / (Pitch period x 16)", an octave from what that
// player needs. [A] A real Phasor (tomcw, AppleWin issue #1197): a
// tone started in native mode plays "at half frequency" once switched to Echo+ or
// Mockingboard mode. Heard, not scoped.
//
// [C] AE's own software (same disks) also uses the decode above: native
// mode by $C0nD, Mockingboard mode by $C0n8; VIA1 at $Cs10, VIA2 at $Cs80,
// both written at $Cs90; PB4 low = a pair's primary AY, PB3 low = its
// secondary; the fitted SSI 263 at $Cs40-$Cs44.
//
// DIP switches: [B] AE's User's Manual v1.1 p. 4 (text layer): switch 1
// CLOSED = "Software selectable mode", the factory setting and the only one
// modelled. OPEN = the mode is fixed by switch 2: open Echo+, closed
// Mockingboard. 3 and 4 are "not used".
//
// Parts: rev. F board photo (Apple II Documentation Project): 2 x R6522P,
// 4 x AY-3-8913, one SSI 263 AP, 2 x PAL16L8 (the "GAL" of this file), no
// crystal, so every clock comes from the slot.
//
// Audio synth: 4-AY stereo mix
// -----------------------------
// The `AudioSrc` runs all 4 AY-3-8913s in parallel on the audio thread:
// replay the cycle-stamped AY event queue (ayEvents_) into the audio
// thread's own banks, then synthesise
// tone (3 ch/chip × integer counter + fractional accum), noise (17-bit
// LFSR), and envelope (MAME 4-flag state machine) per chip. Each side
// divides by 6 (= 2 chips × 3 channels × peak 1.0; L = VIA1's pair, R =
// VIA2's; the mono fold-down is 0.5 × (L + R)) so a maxed-out
// Phasor-native signal sits at 1.0 before the volume knob. `clockScale`
// (×2 in PH_Phasor) multiplies the per-sample step rate so the same
// register values produce notes one octave higher in native mode — the
// AY register periods don't change, the chip clock does.
//
// MB-compat note: in PH_Mockingboard only 2 of the 4 chips receive
// strobes (AY1 + AY3 — primary of each VIA), so the mix sits ~6 dB
// lower than a real Mockingboard plug at the same volume. The user
// can crank Phasor's slider to compensate; the alternative
// (dynamic divisor) would clip in Phasor-native mode.

#ifndef POM2_PHASOR_CARD_H
#define POM2_PHASOR_CARD_H

#include "Ay3_8910.h"
#include "AyEventRing.h"
#include "AyInspector.h"
#include "AudioSource.h"
#include "SlotBusClock.h"
#include "SlotPeripheral.h"
#include "Ssi263.h"
#include "Via6522.h"

#include <cstdint>
#include <memory>
#include <atomic>
#include <deque>
#include <mutex>
#include <vector>
#include <string_view>

class M6502;

class PhasorCard : public SlotPeripheral
{
public:
    pom2::AyInspector inspectAy(int socket) const;

    double busClockFraction() const override { return busClock_.fraction(); }
    void setBusClockFraction(double f) override { busClock_.setFraction(f); }
    static constexpr int kDefaultSlot = 4;     // same as Mockingboard

    enum Mode : uint8_t {
        PH_Mockingboard = 0,
        PH_Phasor       = 5,
        PH_EchoPlus     = 7,
    };

    explicit PhasorCard(int slot = kDefaultSlot);
    ~PhasorCard() override;

    int getSlot() const { return slot_; }

    /// Inject the host CPU for the lazy-sync VIA timer back-channel
    /// (`getCycleCountNow()`). Safe to leave null in headless tests.
    void setCpu(M6502* cpu) { cpu_ = cpu; }

    /// Inner AudioSource — the caller (MainWindow) registers it with
    /// AudioDevice. Four PSGs plus two SSI263AP voices on one cycle cursor.
    AudioSource* audioSource() override;

    void setSampleRate(uint32_t hz);
    void  setVolume(float v);
    float getVolume() const;
    void setMuted(bool m);
    bool isMuted()  const;

    // ─── SlotPeripheral overrides ────────────────────────────────────────
    std::string_view name() const override { return "Phasor"; }
    uint8_t slotRomRead     (uint8_t low8) override;
    void    slotRomWrite    (uint8_t low8, uint8_t v) override;
    /// The debugger's view (`Memory::peekCpuView`): the OR of the 6522s the
    /// current mode selects at `low8`, as `slotRomRead` returns it, with
    /// nothing acknowledged or clocked (`Via6522::peek`); counters as of the
    /// last instruction boundary (see MockingboardCard::peekSlotRom). False
    /// where no 6522 is selected: that read is the floating bus (plus the
    /// SSI263's D7 when native), the beam's byte of the moment.
    bool    peekSlotRom     (uint8_t low8, uint8_t& out) const override;
    bool    slotPageIsRegisters() const override { return true; }   // never patched as ROM
    uint8_t deviceSelectRead (uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;
    void    advanceCycles(int cycles) override;
    /// The (possibly accelerated) CPU clock — drives the emuCycles replay
    /// cursor only. Mirrors MockingboardCard::setCpuClock.
    void    setCpuClock(double hz) override;
    void    setMachineCpuClock(double hz) override;
    /// Slot phase-0 clock: the four AYs' input clock and the two 6522s'
    /// timer clock, which an accelerator does not speed up. Mirrors
    /// MockingboardCard::setStandardClock.
    void    setStandardClock(double hz) override;
    void    onReset()  override;
    void    onTimeJump() override;   ///< a restore with no record of this card moved the clock forward
    void    onPowerCycle() override;
    void    onUnplug() override;
    // Rewind/snapshot: VIAs, AYs and both SSI263AP chips (PHS v3).
    void    appendSnapshotState(std::vector<uint8_t>& out) const override;
    void    loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// The mode latch, the 6522s, the AYs' registers and the SSI263s'
    /// timers, as a replay must arrive on them (MockingboardCard's rule).
    void    appendReplayWitness(std::vector<uint8_t>& out) const override;
    /// The two SSI263s' rate anchors beside a rewind frame's blob
    /// (MockingboardCard's rule).
    void    appendReplayPacing(std::vector<uint8_t>& out) const override;
    void    loadReplayPacing(const uint8_t* data, std::size_t len) override;

    /// How AY `chip` (0-3) SOUNDS: AY-3-8910 or AY-3-8913 counters
    /// (AUDIO-014, `AyPsgSynth.h`); unset, it follows `pom2::ay::voicing()`.
    /// The Phasor carries 8913s ([A] French Touch, RM Phasor 1.0). At the
    /// Phasor's 2 MHz the 8913's held stretches halve ([A] tomcw #1330).
    void setAyVoicing(int chip, pom2::ay::Voicing voicing);
    pom2::ay::Voicing ayVoicing(int chip) const;

    // ─── Test hooks ──────────────────────────────────────────────────────
    /// Current Phasor mode (see Mode enum).
    Mode mode() const { return mode_; }
    /// Audio-clock multiplier: 1 in MB / EchoPlus, 2 in Phasor native.
    int  clockScale() const { return mode_ == PH_Phasor ? 2 : 1; }

    /// Direct peek into an AY register bank (chip 0..3).
    uint8_t getAyRegister(int chip, int reg) const;
    /// Direct peek into a VIA register without side effects (chip 0..1).
    uint8_t peekViaRegister(int chip, int reg) const;
    /// Slot IRQ contribution (VIAs plus native speech requests).
    bool isIrqAsserted() const { return slotIrqAsserted(); }

    /// Telemetry: per-VIA write count, per-AY write count (incremented
    /// every time the VIA delivers a WRITE strobe that landed on the AY
    /// via chip-select), per-AY reset count.
    uint32_t getViaWriteCount(int chip) const {
        return (chip >= 0 && chip < 2) ? viaWriteCount_[chip] : 0;
    }
    uint32_t getAyWriteCount(int chip) const {
        return (chip >= 0 && chip < 4) ? ayWriteCount_[chip] : 0;
    }
    uint32_t getAyResetCount(int chip) const {
        return (chip >= 0 && chip < 4) ? ayResetCount_[chip] : 0;
    }

    /// Capture everything the diagnostic panel shows, under ONE acquisition
    /// of the card mutex (bug hunt #19).
    ///
    /// The panel used to assemble its view one accessor at a time:
    /// `peekViaRegister` (9 per VIA) + `getAyRegister` (16 per chip) +
    /// `snapshotSsi263` = **51 separate locks of `mtx` per rendered frame**
    /// on the Mockingboard, 82 on the Phasor — the same mutex the realtime
    /// audio thread takes on every callback and the CPU thread takes on
    /// every MMIO access. Two costs, and the second is the real defect:
    ///   * the panel interleaved with the running machine 51 times a frame,
    ///     at 60 Hz, on the lock that gates audio rendering;
    ///   * the values it displayed came from 51 DIFFERENT machine states, so
    ///     VIA1 and VIA2 — or an AY register bank and the IFR that explains
    ///     it — never described the same instant. A timing investigation was
    ///     reading a composite that never existed.
    struct Diagnostics {
        uint8_t  via[2][16]{};     ///< indexed by VIA register number
        bool viaIrq[2]{};
        uint32_t viaWrites[2]{};
        uint8_t  ay[4][16]{};
        uint32_t ayWrites[4]{}, ayResets[4]{};
        bool     irqAsserted = false;
        uint8_t  mode        = 0;
        int      clockScale  = 1;
    };
    Diagnostics captureDiagnostics() const;

private:
    /// Caller holds `mtx_` — see `captureDiagnostics`.
    uint8_t peekViaRegisterLocked(int chip, int reg) const;

    struct AudioSrc;

    int    slot_;
    M6502* cpu_ = nullptr;

    Mode   mode_ = PH_Mockingboard;

    // 2 VIAs + 4 AYs. VIA0 drives AY0/AY1, VIA1 drives AY2/AY3.
    std::unique_ptr<pom2::Via6522>  via_[2];
    std::unique_ptr<pom2::Ay3_8910> ay_[4];
    // Primary speech is tied to VIA2, secondary to VIA1. Fixed AP silicon.
    pom2::Ssi263 ssi_[2];
    std::unique_ptr<AudioSrc>       audio_;

    // Last-sync cycle for lazy VIA timer catch-up. Same protocol as
    // MockingboardCard::syncToCpuCycle.
    uint64_t lastSyncCycle_ = 0;
    /// Slot-bus (phase 0) time the VIAs have reached: `lastSyncCycle_`
    /// converted by `busClock_`, so it runs at the STOCK rate whatever the
    /// accelerator does. AY writes are stamped with it and the audio thread
    /// replays them at the bus clock. Stamped in CPU cycles and replayed at
    /// the clock in force at PLAYBACK time, a backlog made at one speed was
    /// played at another — under the //c+ Zip a bell's tail came out 4x
    /// sharp (bug hunt 2026-10-23). Ratio 1 (no accelerator): equal to
    /// `lastSyncCycle_`, cycle for cycle.
    uint64_t busNow_ = 0;
    /// A small step back of the CPU-side sync point (see syncToCpuCycleAt):
    /// take the same span off bus time, so the two stay equal at ratio 1.
    void rewindBusNow(uint64_t cpuCycles)
    {
        const double r = busClock_.ratio();
        const uint64_t back = (r == 1.0) ? cpuCycles
            : static_cast<uint64_t>(static_cast<double>(cpuCycles) * r);
        busNow_ = busNow_ > back ? busNow_ - back : 0;
    }
    /// CPU cycles -> phase-0 ticks for the VIAs (guarded by mtx_).
    pom2::SlotBusClock busClock_;
    void syncToCpuCycle();
    void syncToCpuCycleAt(uint64_t now);
    void advanceVias(uint64_t cpuCycles);
    void resetCard(bool powerCycle);

    // Telemetry counters.
    uint32_t viaWriteCount_[2]  = {0, 0};
    uint32_t ayWriteCount_[4]   = {0, 0, 0, 0};
    uint32_t ayResetCount_[4]   = {0, 0, 0, 0};
    // Bumped on every R13 write (envelope shape). Telemetry: the stamped R13
    // event sets `envRetrigger` (applyEvent), same value or not.
    uint32_t ayEnvWriteCount_[4] = {0, 0, 0, 0};
    /// Per-chip voicing; -1 = follow `pom2::ay::voicing()`.
    std::atomic<int8_t> ayVoicing_[4] = {{-1}, {-1}, {-1}, {-1}};
    /// PB2 (/RESET) held low, per VIA pair. `onViaPortBChange` runs on every
    /// port-A/B output change, and holding /RESET low across a run of writes
    /// is legal, so an un-gated push queued one idempotent reset event per
    /// write — the flood MockingboardCard::ayResetHeld_ exists to stop
    /// (`Mockingboard.cpp`, the ResetOnly branch). Only the FALLING edge is
    /// stamped.
    bool ayResetHeld_[4] = {false, false, false, false};

    mutable std::mutex mtx_;

    // ── emuCycles-stamped AY register-write queue (2026-09-09) ─────────
    // The Mockingboard's design, verbatim, for four chips: every accepted
    // AY store (and every /RESET strobe) is stamped with the CPU cycle it
    // happened at and replayed by the audio thread at that cycle, instead
    // of the audio thread taking a snapshot of the register banks per
    // buffer — which quantised every beam-raced register change to the
    // buffer (5-10 ms), the one thing that kept the card *Partial* in the
    // MAME parity dashboard. See MockingboardCard for the timeline rules
    // (jitter buffer, re-anchor, breaks on rewind / reset / overflow).
    static constexpr uint8_t kRegAyReset = 0xFF;
    /// Pseudo-register carrying the AY CLOCK SCALE (1 in MB-compat /
    /// EchoPlus, 2 in Phasor-native). The scale is a property of the
    /// TIMELINE, not of "now": the render cursor deliberately trails the
    /// producer by two 20 ms bursts, so reading `clockScale()` per fill
    /// re-tuned the ~40 ms of not-yet-rendered backlog an octave up the
    /// instant the guest touched $C0(8+s)D — 27.8 ms of a 1997 Hz tone came
    /// out at 3996 Hz BEFORE the switch's own cycle was reached. Stamped
    /// like every other AY event, it lands where it happened.
    static constexpr uint8_t kRegClockScale = 0xFE;
    // Its queued value also carries Echo+ stereo routing in bit 7. Compat
    // and Echo+ have equal clocks, but their routing changes at the stamp.
    struct AyRegEvent {
        uint64_t cycle;
        uint8_t  chip;
        uint8_t  reg;
        uint8_t  val;
    };
    /// Fixed capacity, allocated once — see AyEventRing.h and the note on
    /// MockingboardCard's queue.
    pom2::AyEventRing<AyRegEvent> ayEvents_{kMaxAyEvents};  // guarded by mtx_
    std::atomic<uint64_t>  latestAyEventCycle_{0};
    static constexpr size_t kMaxAyEvents = 16384;
    uint32_t ayQueueGen_ = 0;
    /// Did the CHIPS go with the last timeline break? See
    /// invalidateAyTimeline(bool). Audio thread reads it under `mtx_`.
    bool     ayBreakResetsGens_ = true;
    /// Queue one cycle-stamped AY event. Caller holds mtx_.
    pom2::AyInspector inspector_[4];
    void queueAyEvent(int chip, uint8_t reg, uint8_t val);
    /// Declare the stamped stream discontinuous. Caller holds mtx_.
    /// `resetChips` says whether the CHIPS went with it: true for a card
    /// reset or a queue overflow, false for a rewind / snapshot restore,
    /// where the registers are restored and the generators must keep
    /// running — re-seeding them there re-attacked every envelope the guest
    /// had not re-triggered, once per seek of a scrub.
    void invalidateAyTimeline(bool resetChips = true);

    // Slot-ROM VIA select: bit 0 = VIA1, bit 1 = VIA2, 0 =
    // undecoded. See the comment block above the definition for the
    // Full-page address-bit decode and Echo+ aliases. Caller holds mtx_.
    int viaSelect(uint8_t low8) const;

    // Dispatch a VIA Port B change to the AY pair attached to that VIA,
    // honouring the current mode + chip-select decode.
    void onViaPortBChange(int viaIdx);

    // Re-evaluate slot IRQ (VIAs plus native speech requests).
    void updateIrq();

    // Apply the soft-switch mode-update rule to `offset` (low 4 bits of
    // the device-select address). Called by both deviceSelectRead and
    // deviceSelectWrite — real Phasor responds to either side.
    void applyModeSwitch(uint8_t offset);
};

#endif // POM2_PHASOR_CARD_H
