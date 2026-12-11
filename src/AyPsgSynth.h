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
// (`ay8910.cpp:1298`, `stream_alloc(0, m_streams, master_clock / 8)`)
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
// 8 x 2, as [D] MAME splits it. That die is an 8910; the 8913's is unknown.
//
// ─── Band-limiting ───────────────────────────────────────────────────
//
// MAME renders on the chip's clock/8 grid and hands the result to a
// decimating resampler (`src/emu/resampler.cpp`). POM2 renders straight
// to the device rate, so the decimation has to happen inline:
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

#include <cmath>
#include <cstdint>

namespace pom2 {
namespace ay {

/// Logarithmic 4-bit volume → linear amplitude. [A] Matthew Westcott,
/// comp.sys.sinclair, Dec 2001 — measured on an AY-3-8912 in a ZX Spectrum
/// 128, not on an 8910/8913 (parite-ay8910-2026-11-01.md); relayed by [D]
/// MAME `ay8910.cpp:695-712` (`ay8910_param`, f69af40d25 and later).
/// Renormalised to 0..1. Index 0 is silence, index
/// 15 the per-channel peak, so three channels at peak put one AY at 3.0.
///
/// This is not MAME's `build_single_table` output. At revision
/// a2b6ba2d4be7, ay8910.cpp:1577-1580 defaults AY8913 to
/// AY8910_LEGACY_OUTPUT; the Mockingboard does not override it, so
/// normalize=1 maps to [-0.125,+0.375] (:820-854). MAME also models
/// the load (default 1 kOhm) and separate fixed/envelope zero levels.
/// POM2 retains the measured curve above a zero baseline; analogue
/// amplitudes therefore remain an approximation, documented in the audit.
inline constexpr float kVolumeTable[16] = {
    0.0000f, 0.0105f, 0.0154f, 0.0223f, 0.0321f, 0.0468f, 0.0635f, 0.1061f,
    0.1319f, 0.2164f, 0.2974f, 0.3909f, 0.5128f, 0.6371f, 0.8186f, 1.0000f
};

/// How the three counters decide that a period has elapsed — the one place
/// the AY-3-8913 is modelled as SOUNDING different from the 8910 (AUDIO-014;
/// what it READS BACK is `Ay3_8910::chip`, a separate and grade-A matter).
///
///   Ay8910 — the counter fires when it reaches OR PASSES the period
///            ([D] MAME `ay8910.cpp` @ mame0288 (27a8d9e8) :1077-1082,
///            `while (tone->count >= period)`; :1120 for the envelope).
///            Lowering a period below the running count fires at once.
///            Every emulator does this; it is POM2's default.
///   Ay8913 — the counter fires only on EQUALITY, and otherwise wraps:
///            12 bits for a tone, 16 (+ the /2 prescaler) for the
///            envelope. Lowering a period below the running count makes
///            that counter run the long way round — up to 4096 base ticks
///            (32 ms at the Mockingboard's 1 MHz) for a tone, 131072
///            (~1 s) for the envelope — during which the output HOLDS.
///
/// The evidence, graded (DEV.md § Mockingboard, "The AY-3-8913"):
///  [A] tomcw, AppleWin issue #1330 (2024-09/10), on a real 8913: three
///      channels given the same period at different moments stay phase-
///      aligned (an 8910/YM2149 keeps the offset); Cybernoid's channel A,
///      re-periodised every 20 ms, "decays to zero, then there's a new spike
///      when the amplitude changes" — the output held, not muted — and is
///      far less broken at the Phasor's 2 MHz than at 1 MHz.
///  [A] French Touch (fenarinarsa.com/?p=3183, 2024-05-19): envelope basses
///      "buggy" on every 8913 tried (SMS Mockingboard M, RM 2.1/2.2, RM
///      Phasor, an 8913 in a Mockingboard 4C, an Arduino at 2 MHz); captures
///      show the envelope frozen at a level for many tone cycles, and the
///      fault "still the same" at 2 MHz — too long for a 12-bit wait.
///  [F] The mechanism — equality comparators — is POM2's inference: the
///      smallest change to the counters that yields all of the above, and
///      after a /RESET (periods 0) it leaves every tone counter free-running
///      in lock-step, which IS tomcw's "global 12-bit counter" (his working
///      theory: AppleWin branch GH1330-AY-3-8913 @ 99947b6 (2024-10-06, branch head; AY8910.cpp:559-567, 668-693 — at 0ebebf93, cited here until 2026-12-03, any R0-R5 write armed the comparator), never merged,
///      mutes the channel instead — the recordings show a HELD level).
///      Not modelled: the noise counter (5 bits; no observation either way),
///      and FT's remark that with R7=$FF the envelope bass sounded right.
///      Settled by: a scope on one 8913 channel, tone period lowered below
///      the running count at a known cycle (gap = 4096 - count + period),
///      and the same for R11/R12; or a die shot of the 8913's comparators.
///  [B] The one die read so far is an 8910's (lvd2 @ cf8d14db,
///      rtl/ay_model.v:1163-1226: "carry_out=1 when counter>=period") —
///      the Ay8910 path below. The [A] 8913 observations do not fit a >=
///      counter, so the 8913 is presumably another die revision; no 8913
///      decap was found (2026-12-10 search).
///
/// `Voicing` itself, and the process-wide choice, are declared in
/// `Ay3_8910.h` so a card header can name them without this one.

/// One PSG's audio-thread synthesis state. Counters are INTEGERS (MAME
/// parity — `ay8910.cpp:998-1015`); `tickPhase` carries the fractional
/// position between clock/8 ticks so the render loop can integrate.
///
/// Audio-thread-only: never snapshotted, never touched by the CPU side.
struct ChipSynthState {
    /// Position inside the current clock/8 tick, in tick units [0,1).
    /// Shared by tone, noise and envelope — they run off the same base
    /// tick, so one phase serves all three.
    float    tickPhase       = 0.0f;

    uint16_t toneCounter[3]  = { 0, 0, 0 };
    uint8_t  toneOut    [3]  = { 0, 0, 0 };

    uint16_t noiseCounter    = 0;
    uint32_t noiseLfsr       = 1;      // MAME ay8910.cpp:1309 reset seed
    // MAME reads the AY-3-8910's noise output as `m_rng & 1`
    // (`ay8910.h:284 noise_output()`, non-expanded branch — `m_noise_out`
    // is the AY8930-only path), and `ay8910_reset_ym` seeds `m_rng = 1`.
    // So the noise output is HIGH from the very first base tick after a
    // reset. Seeding this cache to 0 held the noise channel LOW for the
    // first 2*NP-1 base ticks after every /RESET strobe (up to 61 ticks =
    // 477 us at NP=31), clipping the attack of a drum hit fired straight
    // after the reset a music driver issues at init.
    uint8_t  noiseOut        = 1;
    uint8_t  noisePrescale   = 0;

    // Envelope state machine — verbatim port of MAME `ay8910.h:243-259`
    // (set_shape) + `ay8910.cpp:1113-1147` (step + ramp end). `envStep`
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

    // Card-side bookkeeping the audio thread compares against, so a
    // wholesale CPU-side reset or a same-value R13 store is visible here.
    uint32_t lastSeenResetCount    = 0;
    uint32_t lastSeenEnvWriteCount = 0;

    /// Re-seed the generators the way MAME's `ay8910_reset_ym` does after
    /// a PB2=0 strobe (or a card reset) zeroes the bank. MAME
    /// `ay8910.cpp ay8910_reset_ym`:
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
            toneOut[ch]     = 0;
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
        lastShape    = -1;
        tickPhase    = 0.0f;
    }
};

/// R13 (shape) re-initialisation — MAME `ay8910.h:243-259 set_shape`,
/// which runs on EVERY R13 store, including a store of the value the
/// register already holds. `envRetrigger` (fed from the card's
/// `ayEnvWriteCount_`) is how a same-value store reaches us, since the
/// register snapshot alone cannot reveal one.
inline void applyEnvShape(ChipSynthState& cs, const uint8_t* r)
{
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
    // envCounter deliberately NOT touched: [D] MAME's `set_shape` (the cited
    // verbatim source) leaves the envelope period counter running — only
    // reset zeroes it. Zeroing here made every mid-period R13 retrigger
    // (the standard buzz-bass technique across the French Touch / DIX
    // corpus) wait a full 2×EP for its first step, up to a period later
    // than MAME, shifting the buzz timbre. (This said "vs hardware/MAME"
    // until 2026-12-10: no hardware evidence was ever cited; it is MAME's.)
    // TWO READINGS, kept for the owner (2026-12-10):
    //  [B] 8910 die netlist (lvd2 @ cf8d14db, rtl/ay_model.v:659, 667, 679,
    //      685, 691, 726) — `env_rst = reg_wr & sel_r15` (R15 octal = R13):
    //      ANY R13 write, the same value included (which confirms the
    //      same-value re-arm above), sets the flip-flop that resets the
    //      period counter, and resets f_env and the step counter. So on that
    //      die the first step comes a FIXED delay after the write — the
    //      reset POM2 removed. Read, NOT simulated (whether that delay is EP
    //      or 2·EP needs the simulation), and an 8910 die: every POM2 card
    //      carries 8913s, and French Touch [A], timed on real Mockingboards,
    //      rely on this retrigger for their buzz basses.
    //  Not changed. Settled by: a recording of a real 8913 retriggering R13
    //  mid-period at a known cycle, or simulating ay_model.v.
    // NOTE: `ay_env_retrigger` is not a registered ctest — the closest live
    // coverage is `mockingboard_audio_quality` and `ay_mame_parity`.
    cs.lastShape  = shape;
}

/// Advance one PSG by exactly ONE clock/8 base tick — the grid MAME's
/// stream runs on (`ay8910.cpp:1071-1147`). `kEqualityCompare` is the
/// AY-3-8913 voicing (`Voicing` above); the `false` instantiation is the
/// 8910 path, unchanged instruction for instruction, so the default render
/// stays byte-identical (pinned `ay8913_voicing`).
template <bool kEqualityCompare>
inline void stepTickImpl(ChipSynthState& cs, const uint8_t* r)
{
    // ── Tone (MAME `ay8910.cpp:1073-1084`) ──
    // 12-bit period; period 0 behaves as 1 (MAME clamps identically,
    // `std::max<int>(1, tone->period)` at `:1077`). [B] 8910 die netlist
    // (lvd2 @ cf8d14db, rtl/ay_model.v:1220-1225): the comparator is
    // counter >= period, so period 0 = period 1 on the 8910. The `^= 1`
    // toggle is the AY's divide-by-2 output T-flop (:970-1010).
    for (int ch = 0; ch < 3; ++ch) {
        const int pv = ((r[ch * 2 + 1] & 0x0F) << 8) | r[ch * 2];
        if constexpr (kEqualityCompare) {
            // [F] 8913: a 12-bit up-counter that fires on EQUALITY only.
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
            // MAME ay8910.cpp:1073-1084 (a2b6ba2d4be7) subtracts the
            // period repeatedly. A live period reduction can cross several
            // expiries: keep the remainder and toggle by their parity.
            // Zeroing the count and toggling once lost modulation phase.
            const uint16_t expiries = cs.toneCounter[ch] / p;
            cs.toneCounter[ch] %= p;
            cs.toneOut[ch] ^= static_cast<uint8_t>(expiries & 1);
        }
    }
    // ── Noise (MAME `ay8910.cpp:1086-1105`) ──
    // `noisePrescale` is MAME's `m_prescale_noise`: it toggles on every
    // counter expiry and the LFSR ticks only on alternate expiries,
    // making the effective LFSR rate clock/(16*NP). [B] 8910 die netlist
    // (lvd2 @ cf8d14db, rtl/ay_model.v:600-652): a 5-bit counter with the
    // same >= comparator (NP 0 = NP 1), the shift clock every second carry,
    // a 17-bit register fed (r[16] ^ r[13]) | all-zero — x^17 + x^14 + 1
    // (POM2 shifts right: the mirror image).
    const uint16_t noisePer =
        static_cast<uint16_t>((r[6] & 0x1F) ? (r[6] & 0x1F) : 1);
    if (++cs.noiseCounter >= noisePer) {
        cs.noiseCounter = 0;
        cs.noisePrescale ^= 1;
        if (!cs.noisePrescale) {
            // 17-bit LFSR, x^17 + x^14 + 1 (MAME `ay8910.h:263-273`).
            const uint32_t bit = ((cs.noiseLfsr >> 0) ^ (cs.noiseLfsr >> 3)) & 1;
            cs.noiseLfsr = (cs.noiseLfsr >> 1) | (bit << 16);
            cs.noiseOut  = static_cast<uint8_t>(cs.noiseLfsr & 1);
        }
    }
    // ── Envelope (MAME `ay8910.cpp:1113-1147`) ──
    // MAME wraps the WHOLE counter update in `if (holding == 0)`
    // (`:1117-1119`), so a held envelope freezes its counter too.
    if (!cs.envHolding) {
        // Period = R11 | R12<<8, times MAME's `m_step` = 2 for
        // PSG_TYPE_AY (`ay8910.cpp:1576`; `period = envelope->period *
        // m_step` at `:1119`). NOT clamped at 0, after [D] MAME:
        // `set_period` has no clamp, so EP=0 steps every base tick,
        // exactly double the EP=1 rate (still so at dd06c01b, :1119-1120).
        // TWO READINGS, kept for the owner (2026-12-10):
        //  [B] 8910 die netlist (lvd2 @ cf8d14db, rtl/ay_model.v:687-697
        //      and :1220) — the envelope counter has the tone counters'
        //      >= comparator, so EP 0 carries on every tick exactly as EP 1
        //      does: EP 0 = EP 1, one step per 2 base ticks. [D] ayumi
        //      @ 07c08b48 ayumi.c:187-189 clamps the same. Read, NOT
        //      simulated; and an 8910 die, while every POM2 card carries
        //      8913s and French Touch [A] rely on envelope behaviour.
        //  Not changed. Settled by: a recording of a real 8913 (and 8910)
        //  with R11 = R12 = 0 against EP = 1, or simulating ay_model.v.
        const uint32_t threshold =
            static_cast<uint32_t>(r[11] | (r[12] << 8)) * 2u;
        bool fire;
        if constexpr (kEqualityCompare) {
            // [F] 8913: the envelope's 16-bit counter (behind the /2
            // prescaler, hence 17 bits of base ticks) fires on EQUALITY
            // only. A period lowered below the count freezes the level for
            // up to 131072 ticks (~1 s at 1 MHz, ~0.5 s at 2 MHz) — French
            // Touch's frozen bass ([A] fenarinarsa.com/?p=3183). EP = 0 is
            // reached at the wrap. Unlike the 8910 path, where EP = 0 steps
            // every tick, that last part has no observation behind it.
            cs.envCounter = (cs.envCounter + 1) & 0x1FFFFu;
            fire = cs.envCounter == threshold;
        } else {
            fire = ++cs.envCounter >= threshold;
        }
        if (fire) {
            cs.envCounter = 0;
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
    // `volume = step ^ attack` (MAME `ay8910.cpp:1020`).
    const uint8_t envOut = static_cast<uint8_t>(cs.envStep ^ cs.envAttack);
    // [B] General Instrument AY-3-8910/12/13, Mixer Control diagram: a zero
    // enables tone in R7 bits 0..2 or noise in bits 3..5, in A/B/C order.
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
        // [B] GI PSG Data Manual, Amplitude Control: B4 selects the envelope.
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
    applyEnvShape(cs, r);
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
/// It is on by DEFAULT in MAME — `filter.cpp reset_highpass_active`:
/// `m_highpass_active = d ? d->highpass_active() : true;`, and
/// `reset_fh`: `m_fh = d ? d->fh() : 20;`. `reset_qh` takes
/// `DEFAULT_Q = 0.7071067f` (`filter.h`) = Butterworth. The companion
/// LOW-pass defaults OFF (`reset_lowpass_active` falls back to `false`),
/// so the high-pass is the whole default chain and there is nothing else
/// to port. Coefficients are `filter.cpp build_highpass`, Zölzer "DAFX"
/// Table 2.2:
///
///     K = tan(pi * fh / sr);  K2 = K*K;  d = K2*Q + K + Q;
///     b0 = Q/d;  b1 = -2*Q/d;  b2 = b0;
///     a1 = 2*Q*(K2-1)/d;  a2 = (K2*Q - K + Q)/d;
///
/// and the difference equation is `filter.h filter::apply`:
/// `b0*x[n] + b1*x[n-1] + b2*x[n-2] - a1*y[n-1] - a2*y[n-2]`.
///
/// ORDER, not just corner, is what makes this the right filter. MAME
/// runs ONE such filter per speaker CHANNEL (`filter.cpp apply` loops
/// `channel` over `m_history[channel]`), and its Mockingboard puts AY1
/// on channel 0 and AY2 on channel 1 of a single 2-channel speaker
/// ([D] `a2mockingboard.cpp:159-165` @ a2b6ba2d). POM2's dcL/dcR are the same
/// one-per-channel arrangement — the two are in PARALLEL on independent
/// signals, never cascaded, so the high-pass order is not multiplied and
/// the mono fold-down (both sides at +0.5) cannot cancel anything.
struct DcBlocker {
    static constexpr float kCornerHz = 20.0f;
    /// MAME `filter.h`: `static constexpr float DEFAULT_Q = 0.7071067f;`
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
        const float y = b0_ * x + b1_ * x1_ + b2_ * x2_ - a1_ * y1_ - a2_ * y2_;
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
    // instead of zeroing it (MAME `filter.h filter::clear`).
    float b0_ = 1.0f, b1_ = 0.0f, b2_ = 0.0f, a1_ = 0.0f, a2_ = 0.0f;
    float x1_ = 0.0f, x2_ = 0.0f, y1_ = 0.0f, y2_ = 0.0f;
};

}  // namespace ay
}  // namespace pom2

#endif  // POM2_AY_PSG_SYNTH_H
