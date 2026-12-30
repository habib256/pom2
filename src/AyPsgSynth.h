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

// AyPsgSynth — the audio-thread synthesis core shared by every card that
// carries AY-3-8910/8913 PSGs: MockingboardCard (2 chips), PhasorCard
// (4 chips), and any future board. `Ay3_8910.h` owns the CPU-side
// register bank and the VIA control-bus decoder; THIS header owns what
// happens on the audio thread — tone/noise/envelope generators, the
// mixer, and the band-limiting that turns their 1-bit outputs into
// samples.
//
// Extracted 2026-08-01. Until then MockingboardCard and PhasorCard each
// carried a private, verbatim-duplicated copy (~130 lines, 4 differing
// lines) and had already drifted apart: Phasor never gained the
// cycle-stamped event queue, so every register write inside an audio
// buffer collapsed to its last value. Duplicated synthesis meant every
// audio fix had to be applied twice or one card silently regressed.
//
// ─── Rate model ──────────────────────────────────────────────────────
//
// The AY's CLOCK pin — pin 20 on the AY-3-8913 every slot card carries
// (22 on the 8910; [B] GI 1982 Microelectronics Data Catalog p. 5-19, OCR:
// "CLOCK (Input) pin 22 (AY-3-8910) pin 20 (AY-3-8913)"; until 2026-12-10
// this said pin 22) — is wired to the slot's phase-0 line, so the chip
// runs at the BUS clock — 1 022 727 Hz on NTSC, 1 015 625 Hz on PAL — and
// not at an accelerated CPU clock (the card's `busHz()`, SlotBusClock.h).
// Tone, noise and envelope all derive from ONE base tick at clock/8
// (~127.8 kHz); MAME allocates a single stream at exactly that rate
// (`ay8910.cpp:1298 @ mame0289`, `stream_alloc(0, m_streams, master_clock / 8)`)
// and advances all three counters together. The datasheet's
// clock/(16*TP) tone formula ([B] GI 1982 Data Catalog p. 5-21: "first
// counting down the input clock by 16, then ... by the programmed 12-bit
// Tone Period") comes out of a clock/8 counter because the AY has a
// divide-by-2 output T-flop, which is the `^= 1` toggle here. [B] AY-3-8910
// die netlist (deathsoft & lvd, github.com/lvd2/ay-3-8910_reverse_engineered
// @ cf8d14db, rtl/ay_model.v:205-279, 970-1010 — a gate model of a
// transistor schematic redrawn from die photos; read, not simulated): the
// input clock divided by 2, 4, 8 gives the phases that clock every counter,
// and each counter carry toggles the channel's output flip-flop — the /16 is
// 8 x 2, as [D] MAME splits it. The 8913 uses the same base tick.
//
// ─── Band-limiting ───────────────────────────────────────────────────
//
// [D] MAME renders on the chip's clock/8 grid (`ay8910.cpp:1298 @ mame0289`)
// and hands the result to a decimating resampler (`src/emu/resampler.cpp`). POM2
// renders straight to the device rate, so the decimation has to happen inline:
// `renderChipSample` BOX-INTEGRATES the mixer across the ~2.9 base ticks
// that one output sample spans, weighting the partial ticks at each end
// by their true duration.
//
// That is not a cosmetic refinement. The previous code advanced the same
// counters in the same integer ticks and then point-sampled the mixer
// once per output sample, discarding the sub-sample edge position it had
// just computed. Two consequences, both measured:
//
//   * Every square-wave edge snapped to the output grid (+/-22.7 us of
//     jitter at 44.1 kHz) and everything above Nyquist folded back into
//     the audible band — 7 % of total output power was inharmonic on an
//     ordinary 4 kHz note. With box integration that falls to 0.5 %.
//     (`tests/mockingboard_audio_quality_test.cpp`, test 1.)
//   * At envelope periods below 2, whole envelope steps were never
//     sampled at all.
//
// ─── DC ──────────────────────────────────────────────────────────────
//
// The channel model is unipolar — a channel contributes `table[level]`
// or nothing — so a 50 %-duty tone carries a DC term of half its
// amplitude, and a channel with tone AND noise masked off in R7 (the
// volume-register PWM / digi technique) is pure DC. Every note and every
// volume write then steps the DC level, which is an audible click, and
// half the headroom is spent on an inaudible offset. Real hardware
// AC-couples through the card's output capacitor.
//
// MAME high-passes every speaker channel by default, and `DcBlocker` is
// a verbatim port of that filter — see its own comment for the
// coefficients. Until 2026-08-02 POM2 used a 1-POLE blocker at the same
// 20 Hz corner and the comment here claimed it was "the equivalent". It
// is not: MAME's is a 2-pole Butterworth biquad, which is maximally FLAT
// in the passband where a 1-pole is already drooping. Measured on a
// single tone at amplitude 15 (`mockingboard_audio_quality`, `testLowFrequencyResponse`),
// the 1-pole cost 1.83 dB at 27.5 Hz, 0.53 dB at 55 Hz and 0.24 dB at
// 82.5 Hz against 1.07 / 0.08 / 0.01 dB for MAME's — i.e. up to 0.8 dB
// of bass thrown away below 80 Hz, on the AY's lowest two octaves.

#ifndef POM2_AY_PSG_SYNTH_H
#define POM2_AY_PSG_SYNTH_H

#include "Ay3_8910.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace pom2 {
namespace ay {

/// Logarithmic 4-bit volume → linear amplitude. [A] Matthew Westcott,
/// comp.sys.sinclair, Dec 2001 — measured on an AY-3-8912 in a ZX Spectrum
/// 128, not on an 8910/8913 (parite-ay8910-2026-11-01.md); relayed by [D]
/// MAME `ay8910.cpp:695-711,720-726 @ mame0289` (`ay8910_param`, f69af40d25 and later).
/// Renormalised to 0..1. Index 0 is silence, index
/// 15 the per-channel peak, so three channels at peak put one AY at 3.0.
/// The post itself ("AY output measurements", 2001-12-22, thread
/// -zCR2kxMryY on Google Groups, text) gives volts, 1.147 at level 0 to 2.58
/// at 15; every entry is (V - 1.147) / 1.433 to 0.0001.
/// [F] An 8913's DAC. Settled by: measuring one.
///
/// [D] This is not MAME's `build_single_table` output. At revision
/// a2b6ba2d4be7, ay8910.cpp:1577-1580 defaults AY8913 to
/// AY8910_LEGACY_OUTPUT; the Mockingboard does not override it, so
/// normalize=1 maps to [-0.125,+0.375] (:820-854). MAME also models
/// the load (default 1 kOhm) and separate fixed/envelope zero levels.
/// POM2 retains the measured curve above a zero baseline; analogue
/// amplitudes therefore remain an approximation, documented in the audit.
inline constexpr float kVolumeTable[16] = {
    0.0000f, 0.0105f, 0.0154f, 0.0216f, 0.0314f, 0.0461f, 0.0635f, 0.1061f,
    0.1319f, 0.2164f, 0.2974f, 0.3909f, 0.5128f, 0.6371f, 0.8186f, 1.0000f
};

/// Generator timing and reset state (AUDIO-014). Readback depends on
/// the physical socket type, independently of the chosen sound model.
///
///   Ay8910 — the counter fires when it reaches OR PASSES the period
///            ([D] MAME `ay8910.cpp` @ mame0288 (27a8d9e8) :1077-1082,
///            `while (tone->count >= period)`; :1120 for the envelope).
///            Lowering a period below the running count fires at once.
///            Every emulator does this; it is POM2's default.
///   Ay8913 — [B] frozen-signal, AY-3-8913 die 90-32120 001. [B] Applied
///   Engineering, Phasor manual v1.1 p. 26 (text), on the card's 8913s:
///   tone period 0 "doesn't make sense unless you think of it as 4096",
///   envelope period 0 is 65536 — the full count the equality model gives.
///   https://github.com/frozen-signal/AY-3-8913-REVERSE-ENGINEERED
///   die-analysis/AY-3-8913-functional-reference.md and VHDL
///   PERIOD_COUNTER, NOISE_PERIOD, NOISE_SHIFT and ENVELOPE_STEP_CONTROL.
///   The 12/5/16-bit counters match on equality. A period below the
///   running count waits for wrap. Noise and envelope divide the matches
///   by two. Model settled clock/8 boundaries, not sub-clock races when a
///   write overlaps a match. GI's octal R15 is register 13 ($0D) here.
///
/// `Voicing` itself, and the process-wide choice, are declared in
/// `Ay3_8910.h` so a card header can name them without this one.

/// One PSG's audio-thread synthesis state. Counters are INTEGERS (MAME
/// parity — [D] `ay8910.cpp:1071-1105 @ mame0289`); `tickPhase` carries the fractional
/// position between clock/8 ticks so the render loop can integrate.
///
/// Owned by the audio thread on the Mockingboard and the Phasor, by the CPU
/// thread under the card's mutex on the Echo+. Serialized in the SDK state and
/// the Echo+'s rewind record, never in a session (settleRestoredEnvelope).
struct ChipSynthState {
    /// Position inside the current clock/8 tick, in tick units [0,1).
    /// Shared by tone, noise and envelope — they run off the same base
    /// tick, so one phase serves all three.
    float    tickPhase       = 0.0f;

    uint16_t toneCounter[3]  = { 0, 0, 0 };
    /// High after a reset. [B] 8910 die netlist (lvd2 @ cf8d14db, rtl/ay_model.v:970-1010);
    /// the 8913 [A], as applyEnvShape. [D] MAME starts them low, as POM2 did until 2026-12-30.
    uint8_t  toneOut    [3]  = { 1, 1, 1 };

    uint16_t noiseCounter    = 0;
    uint32_t noiseLfsr       = 1;      // MAME ay8910.cpp:1309 @ mame0289 reset seed
    // MAME reads the AY-3-8910's noise output as `m_rng & 1`
    // (`ay8910.h:284 @ mame0289 noise_output()`, non-expanded branch — `m_noise_out`
    // is the AY8930-only path), and `ay8910_reset_ym` seeds `m_rng = 1`.
    // POM2's 8910 follows that [D] seed: HIGH until the first shift, then
    // LOW for sixteen. The better sources disagree with it and on the level:
    // [B] the 8910 die netlist (lvd2 @ cf8d14db, rtl/ay_model.v:640-652)
    // clears the register and inverts its output: HIGH for 17 shifts, then
    // the complement of MAME's stream. [A] An 8913 (frozen-signal @ 189282fd,
    // circuit-notes/noise-start-after-reset.md): LOW for 17 shifts, first
    // high at clock 273-274 with R6 = 1, eight warm starts; the Ay8913
    // voicing does that. [F] A real 8910's level. Settled by: a scope on its
    // channel A, noise only, after /RESET. Seeding this cache to 0 held the noise channel LOW for the
    // first 2*NP-1 base ticks after every /RESET strobe (up to 61 ticks =
    // 477 us at NP=31), clipping the attack of a drum hit fired straight
    // after the reset a music driver issues at init.
    uint8_t  noiseOut        = 1;
    uint8_t  noisePrescale   = 0;

    // [B] GI AY-3-8910/12/13 pp. 5-21–22, Figs. 1–3. The 16 encodings
    // give ten rows of 16-step ramps. Alternating ramps repeat the endpoint.
    // [D] Implementation from MAME `ay8910.h:243-260 @ mame0289`
    // (set_shape) + `ay8910.cpp:1113-1149 @ mame0289` (step + ramp end). `envStep`
    // walks 15 → 0; on reaching -1, hold/alternate decide the wrap.
    // `volume = step ^ attack` is the live 4-bit DAC level.
    uint32_t envCounter      = 0;
    int      envStep         = 15;
    uint8_t  envAttack       = 0;      // 0 or 15
    uint8_t  envHold         = 0;
    uint8_t  envAlternate    = 0;
    uint8_t  envHolding      = 0;
    int      lastShape       = -1;     // forces applyEnvShape on sample 1
    bool     envRetrigger    = false;
    bool     envPending      = false; // 8913: advance visible at the next sample window
    Voicing  activeVoicing   = Voicing::Ay8910;

    // Keep the original 8910 snapshot byte-for-byte. The period counter
    // and divider occupy just 17 bits. Use two spare bits to remember
    // which generator owns the state and a pending 8913 output change.
    template<class Field> void visitEnvelopeTiming(Field& field)
    {
        uint32_t packed = envCounter | (uint32_t(envPending) << 17) |
                          (uint32_t(activeVoicing == Voicing::Ay8913) << 18);
        field(packed);
        envCounter = packed & 0x1ffffu;
        envPending = (packed & 0x20000u) != 0;
        activeVoicing = (packed & 0x40000u) ? Voicing::Ay8913 : Voicing::Ay8910;
    }

    // Card-side counters copied here for the diagnostics and the saved
    // state; nothing compares them since the stamped queue carries resets
    // and same-value R13 stores.
    uint32_t lastSeenResetCount    = 0;
    uint32_t lastSeenEnvWriteCount = 0;

    /// Re-seed the generators the way MAME's `ay8910_reset_ym` does after
    /// a PB2=0 strobe (or a card reset) zeroes the bank. [D] MAME
    /// `ay8910.cpp:1305-1323 @ mame0289 ay8910_reset_ym`:
    ///
    ///     m_rng = 1;  m_noise_out = 0;
    ///     for (int chan = 0; chan < NUM_CHANNELS; chan++)
    ///       { m_tone[chan].reset(); m_envelope[chan].reset(); }
    ///     m_noise_value = 0;  m_count_noise = 0;  m_prescale_noise = 0;
    ///     for (int i = 0; i < AY_PORTA; i++) ay8910_write_reg(i, 0);
    ///
    /// The tone and envelope halves were missing here until 2026-08-02,
    /// so a chip that was mid-ramp when the driver strobed /RESET carried
    /// its envelope step and its tone phase across the reset.
    void resetGenerators()
    {
        noiseLfsr     = 1;
        noisePrescale = 0;
        noiseOut      = 1;          // = m_rng & 1 with m_rng seeded to 1
        noiseCounter  = 0;
        for (int ch = 0; ch < 3; ++ch) {
            toneCounter[ch] = 0;
            toneOut[ch]     = 1;
        }
        envCounter   = 0;
        envAttack    = 0;
        envHold      = 0;
        envAlternate = 0;
        envHolding   = 0;
        // MAME's `envelope_t::reset()` leaves `step` at 0 and the
        // `ay8910_write_reg(13, 0)` at the end of the same function then
        // re-enters `set_shape`, which puts it back to 15. Invalidating
        // `lastShape` is how that second half reaches applyEnvShape here,
        // including when the bank already held shape 0 before the reset.
        envStep      = 15;
        envRetrigger = false;
        envPending = false;
        activeVoicing = Voicing::Ay8910;
        lastShape    = -1;
        tickPhase    = 0.0f;
    }
};

/// R13 (shape) re-initialisation — [D] MAME `ay8910.h:243-260 @ mame0289 set_shape` but for
/// the period counter (below),
/// which runs on EVERY R13 store, including a store of the value the
/// register already holds. `envRetrigger` (set by the audio thread on
/// an R13 event, or by the Echo+ on an R13 write) is how a same-value store reaches us, since the
/// register snapshot alone cannot reveal one.
inline void applyEnvShape(ChipSynthState& cs, const uint8_t* r, Voicing voicing = Voicing::Ay8910)
{
    // A live change of chip keeps the programmed registers and clock
    // phase, but never feeds one generator's counters into the other.
    if (cs.activeVoicing != voicing) {
        const float phase = cs.tickPhase;
        cs.resetGenerators();
        cs.tickPhase = phase;
        cs.activeVoicing = voicing;
    }
    const int shape = r[13] & 0x0F;
    if (shape == cs.lastShape && !cs.envRetrigger) return;
    cs.envRetrigger = false;                       // consumed
    constexpr uint8_t kMask = 0x0F;
    cs.envAttack = (shape & 0x04) ? kMask : uint8_t{0};
    if ((shape & 0x08) == 0) {
        // Continue = 0: map to the equivalent Continue = 1 shape.
        cs.envHold      = 1;
        cs.envAlternate = cs.envAttack;
    } else {
        cs.envHold      = (shape & 0x01) ? 1 : 0;
        cs.envAlternate = (shape & 0x02) ? 1 : 0;
    }
    cs.envStep    = kMask;
    cs.envHolding = 0;
    // Any R13 write starts the period over, the same value included, on both
    // chips: the first step comes a fixed delay after it. [B] 8910 die netlist
    // (lvd2 @ cf8d14db, rtl/ay_model.v:659-726, `env_rst`; its envelope half
    // simulated 2026-12-14: 252-261 clocks at EP 16 whatever the old count);
    // [A] the 8913 measured (frozen-signal @ 189282fd, functional reference,
    // Envelope). [D] MAME's `set_shape` leaves the counter running, as POM2
    // did until 2026-12-14: a buzz bass, which rewrites R13 every note period,
    // stepped at a random phase. The owner's ruling: the chips.
    cs.envCounter = 0;
    // On the 8913 that clears the match divider too (bit 16 of the count).
    // Only reset changes tone/noise phase.
    if (voicing == Voicing::Ay8913) {
        cs.envPending = false;
        if (cs.lastShape < 0) {
            cs.noiseLfsr = 0;
            cs.noiseOut = 0;
        }
    }
    cs.lastShape  = shape;
}

/// A synthesiser that has never run, given the registers of a machine loaded
/// from a SESSION (which holds no generator state). Its first render would take
/// R13 for a shape just written and play again a one-shot note that had ended
/// before the save. A holding shape starts at the level it settles on — a note
/// saved in mid-decay is cut short, the lesser wrong; a repeating shape starts
/// its ramp. Does nothing to a generator that has run (a rewind), nor over an
/// R13 the guest has just written.
inline void settleRestoredEnvelope(ChipSynthState& cs, const uint8_t* r, Voicing voicing)
{
    if (cs.lastShape >= 0 || cs.envRetrigger) return;
    applyEnvShape(cs, r, voicing);
    if (!cs.envHold) return;
    if (cs.envAlternate) cs.envAttack ^= 0x0F;
    cs.envHolding = 1;
    cs.envStep    = 0;
}

/// Advance one PSG by exactly ONE clock/8 base tick — the grid MAME's
/// stream runs on ([D] `ay8910.cpp:1071-1149 @ mame0289`). `kEqualityCompare` is the
/// AY-3-8913 voicing (`Voicing` above); the `false` instantiation is the
/// 8910 path, unchanged instruction for instruction, so the default render
/// stays byte-identical (pinned `ay8913_voicing`).
template <bool kEqualityCompare>
inline void stepTickImpl(ChipSynthState& cs, const uint8_t* r)
{
    if constexpr (kEqualityCompare) {
        if (cs.lastShape < 0) applyEnvShape(cs, r, Voicing::Ay8913);
    }
    // ── Tone (MAME `ay8910.cpp:1073-1084`) ──
    // 12-bit period; period 0 behaves as 1 (MAME clamps identically,
    // `std::max<int>(1, tone->period)` at `:1076 @ mame0289`). [B] 8910 die netlist
    // (lvd2 @ cf8d14db, rtl/ay_model.v:1220-1225): the comparator is
    // counter >= period, so period 0 = period 1 on the 8910. The `^= 1`
    // toggle is the AY's divide-by-2 output T-flop (:970-1010).
    for (int ch = 0; ch < 3; ++ch) {
        const int pv = ((r[ch * 2 + 1] & 0x0F) << 8) | r[ch * 2];
        if constexpr (kEqualityCompare) {
            // [B] 8913: a 12-bit up-counter that fires on EQUALITY only.
            // Period 0 is reached when the counter wraps, every 4096 ticks
            // — so after a /RESET the three counters run in lock-step,
            // which is what lines a later note up with the others ([A]
            // tomcw #1330, mb-audit tone test). A period lowered below the
            // count is missed and the output holds until the wrap.
            cs.toneCounter[ch] = static_cast<uint16_t>((cs.toneCounter[ch] + 1) & 0x0FFF);
            if (cs.toneCounter[ch] == pv) {
                cs.toneCounter[ch] = 0;
                cs.toneOut[ch] ^= 1;
            }
            continue;
        }
        const uint16_t p = static_cast<uint16_t>(pv == 0 ? 1 : pv);
        if (++cs.toneCounter[ch] >= p) {
            // [B] 8910 die netlist (lvd2 @ cf8d14db, rtl/ay_model.v:975-1010;
            // simulated 2026-12-25): a match clears the count and toggles
            // ONCE, a period lowered below the count included. [A] A Sunsoft
            // 5B (YM2149F family, not an AY) does it: rainwarrior's phase_5b,
            // forums.nesdev.org p=236734, 2019-03-29. [D] ayumi @
            // 07c08b48 ayumi.c:47-55 the same. [D] MAME ay8910.cpp:1077-1083
            // @ mame0289 keeps the remainder and toggles by the parity of the
            // quotient, as POM2 did until then: not followed.
            cs.toneCounter[ch] = 0;
            cs.toneOut[ch] ^= 1;
        }
    }
    // ── Noise (MAME `ay8910.cpp:1086-1105 @ mame0289`) ──
    // [B] GI p. 5-21, R6: clock / (16 * NP) for nonzero 5-bit NP.
    // `noisePrescale` is MAME's `m_prescale_noise`: it toggles on every
    // counter expiry and the LFSR ticks only on alternate expiries,
    // making the effective LFSR rate clock/(16*NP). [B] 8910 die netlist
    // (lvd2 @ cf8d14db, rtl/ay_model.v:600-652): a 5-bit counter with the
    // same >= comparator (NP 0 = NP 1), the shift clock every second carry,
    // a 17-bit register fed (r[16] ^ r[13]) | all-zero — x^17 + x^14 + 1
    // (POM2 shifts right: the mirror image).
    // Period 0 is 32 on the 8913, the slowest: [B] frozen-signal reference @
    // 189282fd, "R6 = 0 gives 512 input clocks per shift"; [B] AE Phasor manual
    // v1.1 p. 26 (text), "0 and 31 are highest".
    const unsigned noisePer = r[6] & 31;
    if constexpr (kEqualityCompare) {
        cs.noiseCounter = (cs.noiseCounter + 1) & 31;
    } else {
        ++cs.noiseCounter;
    }
    if (kEqualityCompare ? cs.noiseCounter == noisePer : cs.noiseCounter >= (noisePer ? noisePer : 1)) {
        cs.noiseCounter = 0;
        cs.noisePrescale ^= 1;
        if (!cs.noisePrescale) {
            const uint32_t bit = (cs.noiseLfsr ^ (cs.noiseLfsr >> 3) ^ unsigned(kEqualityCompare)) & 1;
            cs.noiseLfsr = (cs.noiseLfsr >> 1) | (bit << 16);
            cs.noiseOut = static_cast<uint8_t>(cs.noiseLfsr & 1);
        }
    }
    // ── Envelope ([D] MAME `ay8910.cpp:1113-1149 @ mame0289`) ──
    // MAME wraps the WHOLE counter update in `if (holding == 0)`
    // (`:1117-1119 @ mame0289`), so a held envelope freezes its counter too.
    if (!cs.envHolding) {
        // Period = R11 | R12<<8, times MAME's `m_step` = 2 for
        // PSG_TYPE_AY (`ay8910.cpp:1576 @ mame0289`; `period = envelope->period *
        // m_step` at `:1119 @ mame0289`). [B] On the 8910 EP 0 counts as EP 1: the
        // die's envelope counter has the tone counters' >= comparator
        // (lvd2 @ cf8d14db, rtl/ay_model.v:687-697, :1220; simulated
        // 2026-12-14: 16 clocks a step at both); [D] ayumi @ 07c08b48
        // ayumi.c:187-189 clamps the same. [D] MAME does not and steps twice
        // as fast, as POM2 did until then.
        const uint32_t period = r[11] | (r[12] << 8);
        bool fire;
        if constexpr (kEqualityCompare) {
            // Preserve the match divider in bit 16 of the snapshot field.
            // A live period change affects the current half-step only.
            const uint32_t count = (cs.envCounter + 1) & 0xffffu;
            const uint32_t half = cs.envCounter & 0x10000u;
            // ENVELOPE_STEP_CONTROL generates STEP_ENABLE after the
            // window closes. ENVELOPE_SHAPE_GENERATOR samples the new
            // ramp at the next window. A shape write cancels this latch.
            fire = cs.envPending;
            cs.envPending = count == period && half != 0;
            cs.envCounter = count == period ? (half ^ 0x10000u) : (half | count);
        } else {
            fire = ++cs.envCounter >= std::max(1u, period) * 2u;
        }
        if (fire) {
            if constexpr (!kEqualityCompare) cs.envCounter = 0;
            cs.envStep--;
            if (cs.envStep < 0) {
                constexpr uint8_t kMask = 0x0F;
                if (cs.envHold) {
                    if (cs.envAlternate) cs.envAttack ^= kMask;
                    cs.envHolding = 1;
                    cs.envStep    = 0;
                } else {
                    // step is -1 here; -1 & 0x10 == 0x10 in C++, the same
                    // integer promotion MAME's `s8 step` gets.
                    if (cs.envAlternate && (cs.envStep & (kMask + 1)))
                        cs.envAttack ^= kMask;
                    cs.envStep &= kMask;
                }
            }
        }
    }
}

/// The 8910 tick, the name every caller used before the 8913 voicing.
inline void stepTick(ChipSynthState& cs, const uint8_t* r)
{
    stepTickImpl<false>(cs, r);
}

/// Mixed analogue level of one PSG at its CURRENT tick state, in units
/// where one channel at volume 15 contributes 1.0.
inline float chipLevel(const ChipSynthState& cs, const uint8_t* r)
{
    // `volume = step ^ attack` ([D] MAME `ay8910.cpp:1148 @ mame0289`).
    const uint8_t envOut = static_cast<uint8_t>(cs.envStep ^ cs.envAttack);
    // [B] GI 1982 Microelectronics Data Catalog p. 5-21 (page image), Mixer
    // Control-I/O Enable (R7): a zero enables tone in bits 0..2 or noise in
    // bits 3..5, in A/B/C order.
    // Channel = (tone_out | tone_dis) AND
    // (noise_out | noise_dis), gated by amplitude R8/R9/R10.
    const uint8_t mix = r[7];
    float level = 0.0f;
    for (int ch = 0; ch < 3; ++ch) {
        const bool toneEn  = ((mix >> ch)       & 1) == 0;
        const bool noiseEn = ((mix >> (ch + 3)) & 1) == 0;
        const uint8_t chOut = (toneEn  ? cs.toneOut[ch] : uint8_t{1}) &
                              (noiseEn ? cs.noiseOut    : uint8_t{1});
        if (!chOut) continue;
        // [B] GI 1982 Data Catalog p. 5-21 (page image), Amplitude Control
        // (octal R10-R12 = decimal 8-10): B4 "M" selects the envelope.
        const uint8_t ampReg = r[8 + ch];
        const uint8_t lv = (ampReg & 0x10)
                               ? envOut
                               : static_cast<uint8_t>(ampReg & 0x0F);
        level += kVolumeTable[lv & 0x0F];
    }
    return level;
}

/// Render ONE output sample for one PSG, box-integrating the mixer over
/// the `ticksPerSample` base ticks the sample spans. See the header
/// comment for why this and not a point sample.
///
/// `invTicksPerSample` is passed in rather than derived so the caller can
/// hoist the reciprocal out of its inner loop.
/// Integral of the mixer over `ticks` base ticks, in tick x level units —
/// `renderChipSample` without the normalisation. A sample that a register
/// write falls inside is the SUM of its segments' integrals, which is what
/// puts the write at its true sub-sample position instead of retro-applying
/// it to the whole sample (bug hunt #19). `ticks == 0` contributes nothing.
template <bool kEqualityCompare>
inline float integrateChipTicksImpl(ChipSynthState& cs, const uint8_t* r,
                                    float ticks)
{
    applyEnvShape(cs, r, kEqualityCompare ? Voicing::Ay8913 : Voicing::Ay8910);
    float acc       = 0.0f;
    float remaining = ticks;
    while (remaining > 0.0f) {
        const float avail = 1.0f - cs.tickPhase;
        if (avail <= 0.0f) {          // fp equality guard, not a hot path
            cs.tickPhase = 0.0f;
            stepTickImpl<kEqualityCompare>(cs, r);
            continue;
        }
        const float dt = (avail < remaining) ? avail : remaining;
        acc          += chipLevel(cs, r) * dt;
        cs.tickPhase += dt;
        remaining    -= dt;
        if (cs.tickPhase >= 1.0f) {
            cs.tickPhase = 0.0f;
            stepTickImpl<kEqualityCompare>(cs, r);
        }
    }
    return acc;
}

/// Dispatch once per segment, so the per-tick loop carries no voicing test.
inline float integrateChipTicks(ChipSynthState& cs, const uint8_t* r,
                                float ticks, Voicing voicing = Voicing::Ay8910)
{
    return voicing == Voicing::Ay8913
        ? integrateChipTicksImpl<true>(cs, r, ticks)
        : integrateChipTicksImpl<false>(cs, r, ticks);
}

/// One whole output sample, normalised — a single `integrateChipTicks`
/// segment covering it.
inline float renderChipSample(ChipSynthState& cs, const uint8_t* r,
                              float ticksPerSample, float invTicksPerSample,
                              Voicing voicing = Voicing::Ay8910)
{
    return integrateChipTicks(cs, r, ticksPerSample, voicing) * invTicksPerSample;
}

/// MAME's default speaker high-pass, ported verbatim: a 2-pole
/// (biquad) Butterworth at 20 Hz, one instance per output channel.
///
/// [D] On by DEFAULT in MAME — `filter.cpp:39-77 @ mame0289 reset_highpass_active`:
/// `m_highpass_active = d ? d->highpass_active() : true;`, and
/// `reset_fh`: `m_fh = d ? d->fh() : 20;`. `reset_qh` takes
/// `DEFAULT_Q = 0.7071067f` (`filter.h`) = Butterworth. The companion
/// LOW-pass defaults OFF (`reset_lowpass_active` falls back to `false`),
/// so the high-pass is the whole default chain and there is nothing else
/// to port. Coefficients are `filter.cpp:229-250 build_highpass`, Zölzer "DAFX"
/// Table 2.2:
///
///     K = tan(pi * fh / sr);  K2 = K*K;  d = K2*Q + K + Q;
///     b0 = Q/d;  b1 = -2*Q/d;  b2 = b0;
///     a1 = 2*Q*(K2-1)/d;  a2 = (K2*Q - K + Q)/d;
///
/// and the difference equation is `filter.h:64-66 filter::apply`:
/// `b0*x[n] + b1*x[n-1] + b2*x[n-2] - a1*y[n-1] - a2*y[n-2]`.
///
/// ORDER, not just corner, is what makes this the right filter. MAME
/// runs ONE such filter per speaker CHANNEL (`filter.cpp:163-186 apply` loops
/// `channel` over `m_history[channel]`), and its Mockingboard puts AY1
/// on channel 0 and AY2 on channel 1 of a single 2-channel speaker
/// ([D] `a2mockingboard.cpp:159-165` @ a2b6ba2d). POM2's dcL/dcR are the same
/// one-per-channel arrangement — the two are in PARALLEL on independent
/// signals, never cascaded, so the high-pass order is not multiplied and
/// the mono fold-down (both sides at +0.5) cannot cancel anything.
struct DcBlocker {
    static constexpr float kCornerHz = 20.0f;
    /// [D] MAME `filter.h:53 @ mame0289`: `static constexpr float DEFAULT_Q = 0.7071067f;`
    static constexpr float kQ = 0.7071067f;

    void setRate(uint32_t sr)
    {
        if (sr == rate_ || sr == 0) return;
        rate_ = sr;
        const float k  = std::tan(3.14159265358979f * kCornerHz
                                  / static_cast<float>(sr));
        const float k2 = k * k;
        const float d  = k2 * kQ + k + kQ;
        b0_ = kQ / d;
        b1_ = -2.0f * kQ / d;
        b2_ = b0_;
        a1_ = 2.0f * kQ * (k2 - 1.0f) / d;
        a2_ = (k2 * kQ - k + kQ) / d;
    }

    float process(float x)
    {
        float y = b0_ * x + b1_ * x1_ + b2_ * x2_ - a1_ * y1_ - a2_ * y2_;
        // Flush the tail. After a sound, the rounded recursion locks into a
        // zero-input limit cycle in the subnormal range (y1 = y2 ~ 6e-43
        // forever) and never reaches 0, and on x86 every operation on a
        // subnormal costs ~100 cycles, on every sample, forever (bug hunt
        // 2026-12-22). 1e-30 is ~25 orders of magnitude below one AY step.
        if (std::fabs(y) < 1e-30f) y = 0.0f;
        x2_ = x1_; x1_ = x;
        y2_ = y1_; y1_ = y;
        return y;
    }

    void reset() { x1_ = x2_ = y1_ = y2_ = 0.0f; }

    /// The filter's memory, for a card that snapshots its rendered output
    /// (EchoPlusTMS5220Card renders on the CPU thread, so a restore must
    /// continue the same waveform). Coefficients come from setRate.
    struct History { float x1, x2, y1, y2; };
    History history() const { return { x1_, x2_, y1_, y2_ }; }
    void setHistory(const History& h) { x1_ = h.x1; x2_ = h.x2; y1_ = h.y1; y2_ = h.y2; }

private:
    uint32_t rate_ = 0;
    // `clear()` identity coefficients until setRate runs, so a caller
    // that renders before configuring a rate passes the signal through
    // instead of zeroing it ([D] MAME `filter.h:63 @ mame0289 filter::clear`).
    float b0_ = 1.0f, b1_ = 0.0f, b2_ = 0.0f, a1_ = 0.0f, a2_ = 0.0f;
    float x1_ = 0.0f, x2_ = 0.0f, y1_ = 0.0f, y2_ = 0.0f;
};

}  // namespace ay
}  // namespace pom2

#endif  // POM2_AY_PSG_SYNTH_H
