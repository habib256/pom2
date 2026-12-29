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

// Sn76489Synth — the audio-thread half of an SN76489 (`Sn76489.h` is the
// register half): three tone counters, the noise counter and its shift
// register, the attenuators, and the band-limiting that turns their 1-bit
// outputs into samples. Same shape and same reasons as `AyPsgSynth.h` —
// read its header for the box-integration argument (point-sampling a 1-bit
// generator folds everything above Nyquist back into the audible band) —
// and it reuses that header's DC blocker rather than carrying a second one.
//
// ─── Rate model ──────────────────────────────────────────────────────────
//
// The chip divides its CLOCK input by 16 and counts that tick: a tone
// counter reloads from its 10-bit divider N and toggles the channel's
// flip-flop each time it runs out, so a full cycle is 2N ticks and
//
//     f = clock / (32 N)
//
// [B] TI SN76489AN data sheet, "Tone generators": f = N / (32 n), N the
// reference clock, n the 10-bit number. [D] MAME sn76496.cpp @ mame0289
// (f34f0250) gets the same /16 from a stream at clock/2 (:234) ticking
// every `m_clock_divider` = 8 samples (:403-409).
// [B] SN76489AN Table 3 prints 00 twice. TI Applications Report Example 3
// orders NF0 NF1 (D1 D0) as 00, 01, 10 from fastest to slowest, so use
// N/512, N/1024, N/2048 respectively (32, 64, 128 ticks). Code 11
// follows tone 3, one shift per full cycle of twice its divider.
//
// ─── Output ──────────────────────────────────────────────────────────────
//
// A channel contributes its attenuator's level while its flip-flop (or the
// shift register's bit 0) is high, nothing while it is low: a unipolar
// output, like the AY's, AC-coupled on the card (`ay::DcBlocker`). The
// attenuator is 2 dB a step, 15 = off ([B] TI Table 1, A0–A3 in TI
// order weigh 16, 8, 4, 2 dB). One channel at attenuation 0 is 1.0.
// [D] MAME @ mame0289 scales that by 1/4 (:263-278, MAX_OUTPUT / 4, "four
// channels, each gets 1/4") and negates the SN76489's sum (:463); the card
// applies its own gain.

#ifndef POM2_SN76489_SYNTH_H
#define POM2_SN76489_SYNTH_H

#include "AyPsgSynth.h"   // ay::DcBlocker — the DC handling every PSG card shares
#include "Sn76489.h"

#include <cmath>
#include <cstdint>

namespace pom2 {
namespace sn {

/// Attenuation step `a` (0-15) → linear level, 2 dB a step, 15 = silence.
/// [B] TI SN76489A Applications Report, Example 4, attenuation table:
/// codes 0..14 select 0..28 dB attenuation, code 15 switches the channel off.
inline float attenuationLevel(uint8_t a)
{
    a &= 0x0F;
    if (a == 15) return 0.0f;
    return static_cast<float>(std::pow(10.0, -2.0 * a / 20.0));
}

/// One chip's audio-thread state: its own copy of the registers (fed by
/// replaying the stamped bytes through `Registers::write`) plus the
/// generators. Never touched by the CPU thread.
struct ChipSynth {
    Registers   regs;
    ChipVariant variant = kSN76489;

    /// Position inside the current clock/16 tick, in tick units [0,1).
    float    tickPhase   = 0.0f;
    int32_t  count[4]    = { 0, 0, 0, 0 };
    uint8_t  output[4]   = { 0, 0, 0, 0 };
    uint32_t rng         = kSN76489.feedbackMask;
    float    level[4]    = { 0.0f, 0.0f, 0.0f, 0.0f };   // per attenuator

    /// Power-on: [D] MAME device_start @ mame0289 :238-253 — counters and
    /// flip-flops 0, the shift register seeded with the feedback mask.
    void powerOn(const ChipVariant& v)
    {
        variant = v;
        regs = Registers{};
        tickPhase = 0.0f;
        for (int i = 0; i < 4; ++i) { count[i] = 0; output[i] = 0; }
        rng = variant.feedbackMask;
        output[3] = static_cast<uint8_t>(rng & 1u);
        refreshLevels();
    }

    /// Take the registers wholesale (a restore or a re-prime from the CPU
    /// side): the generators keep running, the noise register is untouched.
    void adoptRegisters(const Registers& r) { regs = r; refreshLevels(); }

    void refreshLevels()
    {
        for (int c = 0; c < 4; ++c) level[c] = attenuationLevel(static_cast<uint8_t>(regs.reg[c * 2 + 1]));
    }

    /// Replay one data-bus byte at the current position.
    void write(uint8_t data)
    {
        if (regs.write(data)) {
            // An R6 write resets the noise shift register AND the noise
            // output: the output is the register's last stage, not a latch,
            // so it drops at the write. Until 2026-12-03 POM2 held the old
            // level to the next shift (up to one noise period: 16 ms at
            // NF = 11, divider 0). The seeded 1 reaches bit 0 fourteen
            // shifts later.
            // [B] TI SN76489AN data sheet (whtech SN76489.pdf, sha256
            //     4e0e11a4…; no text layer — read on the page images), PDF
            //     p. 2, "Noise generator": "Whenever the noise control
            //     register is changed, the shift register is cleared."
            // [B] SN76489 die — digshadow's photo annotated by gac (WORK IN
            //     PROGRESS; github.com/gchiasso/76489A-analysis @ c552112a,
            //     76489_r1_big.jpg): Q0's Q is labelled "noise DAC enable";
            //     Q0-Q13 carry a reset, Q14 a set (the 0x4000 seed). The
            //     annotator's reading, not a measurement — hence B, as the MOS
            //     6522 die trace in Via6522.h; the R/S net was not traced.
            // [D] MAME sn76496.cpp @ 0392dc17 (2026-11-23) :390-391 sets the
            //     output beside the re-seed, reverting 6fcc0f63 (2010,
            //     "useless code", no measurement cited; MAME issue #16947,
            //     the TI-99's Car Wars). openMSX @ c3b7b326, Genesis Plus GX
            //     @ 0b158a9a and Maxim's core follow at once too; Classic99
            //     @ 43c38dad holds the level ("TODO: verify"). SMS Power's
            //     page says both (prose: the bit shifted off; code: SR & 1).
            // [F] Not seen on a scope. And "changed": whether TI silicon
            //     resets on a rewrite of the SAME value — POM2 and MAME
            //     reset on any write. Settled by: a scope on pin 7 of a real
            //     SN76489N (NF = 11, divider $3FF: a 16 ms pulse; rewrite R6
            //     4 ms in, with the same value and with another).
            rng = variant.feedbackMask;
            output[3] = static_cast<uint8_t>(rng & 1u);
        }
        refreshLevels();
    }

    int32_t noisePeriod() const
    {
        const uint8_t n = regs.noiseControl();
        return (n & 3) == 3 ? static_cast<int32_t>(regs.period(2)) * 2
                            : int32_t{1} << (5 + (n & 3));
    }

    /// Advance exactly ONE clock/16 tick. [D] MAME sound_stream_update
    /// @ mame0289 :403-440:
    /// `count--; if (count <= 0) { output ^= 1; count = period; }`.
    void stepTick()
    {
        for (int c = 0; c < 3; ++c) {
            if (--count[c] <= 0) {
                output[c] ^= 1u;
                count[c] = regs.period(c);
            }
        }
        if (--count[3] <= 0) {
            // White (FB = 1): bit 0 XOR the second tap feeds the top; periodic
            // (FB = 0): bit 0 alone, so the single 1 circulates and the output
            // is high one shift in `length`. [D] MAME:
            //   if (((rng & tap1) != 0) != (((rng & tap2) != 0) && white))
            //       rng = (rng >> 1) | feedback_mask; else rng >>= 1;
            const bool white = (regs.noiseControl() & 0x04) != 0;
            const bool t1 = (rng & variant.whiteTap1) != 0;
            const bool t2 = (rng & variant.whiteTap2) != 0 && white;
            rng >>= 1;
            if (t1 != t2) rng |= variant.feedbackMask;
            output[3] = static_cast<uint8_t>(rng & 1u);
            count[3] = noisePeriod();
        }
    }

    /// [B] TI SN76489AN §3: the output amplifier sums all four channels.
    /// The emulator uses channel units and the variant's polarity.
    float mix() const
    {
        float out = 0.0f;
        for (int c = 0; c < 4; ++c)
            if (output[c]) out += level[c];
        return variant.negate ? -out : out;
    }

    /// Integral of `mix()` over `ticks` clock/16 ticks (tick x level),
    /// weighting the partial ticks at each end by their true duration —
    /// `ay::integrateChipTicks`' rule. `ticks == 0` contributes nothing.
    float integrate(float ticks)
    {
        float acc = 0.0f;
        float remaining = ticks;
        while (remaining > 0.0f) {
            const float avail = 1.0f - tickPhase;
            if (avail <= 0.0f) { tickPhase = 0.0f; stepTick(); continue; }
            const float dt = avail < remaining ? avail : remaining;
            acc       += mix() * dt;
            tickPhase += dt;
            remaining -= dt;
            if (tickPhase >= 1.0f) { tickPhase = 0.0f; stepTick(); }
        }
        return acc;
    }
};

}  // namespace sn
}  // namespace pom2

#endif  // POM2_SN76489_SYNTH_H
