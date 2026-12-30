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

// Apple2Display_OeDemod.cpp — the CPU port of the OpenEmulator demod shader
// (NtscPostProcessor's demod-only fragment shader). One concern: turning
// signalBuf into frame80 the way the GPU does. Same Y/U/V recovery, YUV→RGB
// matrix, subcarrier phase AND user knobs (hue rotation, chroma-bandwidth
// sharpness blend, the PAL delay line via setOeDemodParams) as the GPU path —
// any edit here must be mirrored in the GLSL (NtscPostProcessor.cpp
// kFragmentShader) and re-pinned by oe_demod_gpu_cpu_parity. CRT glass
// (scanlines / mask / barrel / persistence) is layered on afterward by
// CrtEffectStack when enabled.
//
// Two inputs the shader does not have, because the frames that need them are
// handed to this twin (Apple2Display_Burst.cpp): the line's colour burst as
// the monitor answers it (a chroma gain, the R-Y factor, the PAL text
// columns whose chroma the Apple cut) and the PAL //e's luminance trap.
//
// On a PAL //e the chroma is not the dot pattern's own: the Apple latches each
// 4-dot word and re-encodes it (PalColourEncoder.h). The circuit is linear in
// the latched bits, so it is a 2x2 map on the (U, V) this demod recovers —
// applied before the monitor's gains (the encoder is the Apple's, the gains
// the monitor's). The shader takes the same map (uPalEnc).
//
// Optimised: the tap weights depend only on the tap offset i, and the
// subcarrier sin/cos depend only on (x+i) mod 4 — both hoisted out of the
// per-pixel loop, so the inner loop is mul/add only (no trig per pixel).

#include "Apple2Display.h"
#include "BurstMonitor.h"
#include "PalColourEncoder.h"

#include <algorithm>
#include <array>
#include <cmath>

void Apple2Display::renderCompositeOeCpu(int rows)
{
    constexpr float kPi = 3.14159265358979f;
    constexpr int   N = 8;
    const int   sw = kSignalWidth;                       // 560
    const int   sh = std::min(rows, kSignalHeight);     // ≤ 192 (per-row FIR)
    const uint8_t* sig = signalBuf.data();

    // 17-tap FIR kernels; see NtscPostProcessor.cpp for the GPU twin and the
    // sources. lumaK: -6 dB at Apple's 3.0 MHz, sum 1, zero at fs/4
    // (tools/oe_luma_kernel.py). The chroma ones are OpenEmulator's
    // (Dolph-Chebyshev(50 dB) × sinc, realIDFT recipe, [D] libemulation
    // OEVector.cpp + OpenGLCanvas.cpp @ 8288db41). chromaSoft: OE-faithful 0.6 MHz, sum 2 (the ×2
    // demod gain) — the neutral kernel at Sharpness 0.5. chromaSharp: the
    // 2.0 MHz kernel × 2, blended in over the upper half of the Sharpness
    // slider exactly like the GPU shader's mix(). Symmetric, [0]=centre.
    static const float lumaK[N + 1] = {
        0.41169f, 0.30502f, 0.08357f, -0.07236f, -0.06228f,
        0.01741f, 0.04143f, -0.00007f, -0.01856f
    };
    // A PAL line whose sync saw text has the Apple's 3.56 MHz luminance trap
    // out (ColourBurst.h LineBurst::trap, [B] Sather Fig. 8.6; [A] the
    // photographs show the texture on exactly those lines): the dot pattern
    // reaches the monitor in its luminance. lumaK's fs/4 notch stands for that
    // trap in this pipeline (fs/4 of the dot clock = 3.56 MHz on a PAL //e), so
    // such a line takes a kernel without it: three taps {k, 1-2k, k}, whose
    // response at fs/4 is 1-2k = pom2::kTrapOutStripeContrast (BurstMonitor.h,
    // which carries the measurement and its grade; 0.6 since 2026-12-04, a
    // 1-2-1 binomial's 0.5 before). Sum 1, like lumaK.
    static const float lumaWideSide = 0.5f * (1.0f - pom2::kTrapOutStripeContrast);
    static const float lumaWide[N + 1] = { pom2::kTrapOutStripeContrast, lumaWideSide,
                                           0, 0, 0, 0, 0, 0, 0 };
    static const float chromaSoft[N + 1] = {
        0.26030f, 0.24788f, 0.21373f, 0.16602f, 0.11509f,
        0.07008f, 0.03648f, 0.01543f, 0.00515f
    };
    static const float chromaSharp[N + 1] = {
        0.55882f, 0.47185f, 0.26923f, 0.07331f, -0.03077f,
        -0.04421f, -0.01999f, -0.00144f, 0.00259f
    };
    // Chroma-bandwidth sharpness: 0.5 = neutral (pure soft kernel); only the
    // upper half of the slider blends toward the sharper 2.0 MHz kernel —
    // same clamp + mix as the GPU shader.
    const float sharp =
        std::clamp((oeDemod_.sharpness - 0.5f) * 2.0f, 0.0f, 1.0f);
    float chromaK[N + 1];
    for (int a = 0; a <= N; ++a)
        chromaK[a] = chromaSoft[a] + (chromaSharp[a] - chromaSoft[a]) * sharp;
    // [D] OpenEmulator demod (OpenGLCanvas.cpp:78-79 @ 8288db41): chroma =
    // composite·(sin φ, cos φ) → U,V; YUV→RGB matrix below. The subcarrier table is built
    // at the four raw phases π/2·k; signalPhaseOffset_ enters ONCE, at the index `k = (xi+po)&3`
    // below — matching [D] MAME's rotl4(absX + offset) (apple2video.cpp:517, :941
    // @ mame0289: DHGR is_80_column → absX+1) and the AppleWin LUT path
    // (AppleWinNtsc.cpp renderLine: `lut[(n + phase) & 3]`). Baking the
    // offset into the table AND the index applied it twice (2·po) and
    // rotated every DHGR hue by 90° (N=1 demodulated green, not the MAME
    // dark blue). Probe-verified against the MAME-LUT render for the four
    // aligned nibble patterns (see dhgr_phase_signal_test).
    float sinP[4], cosP[4];
    for (int k = 0; k < 4; ++k) {
        const float ph = kPi * 0.5f * static_cast<float>(k);
        sinP[k] = std::sin(ph);
        cosP[k] = std::cos(ph);
    }
    // Optional hue rotation in the U/V plane (user knob) — same convention
    // as the GPU shader: h = uHue·π, applied after the delay line.
    const float hueCs = std::cos(oeDemod_.hue * kPi);
    const float hueSn = std::sin(oeDemod_.hue * kPi);

    // The PAL delay line (the "PAL decoding (delay line)" knob): a PAL decoder averages
    // each line's chroma with the line before's, both taken through its own
    // switch — [B] TDA3560 (Philips 1986): "DELAY LINE" between the chroma
    // amplifier and the (B-Y)/(R-Y) demodulators. In step, the switch undoes
    // the Apple's own alternation and the average is a vertical chroma blur;
    // out of step the two lines cancel or invert — each line signed by the
    // burst model's switch (LineColour::relative, in demodRel_) before the
    // average. The line above the picture is blanking: no chroma.
    // THE KILLER IS TAKEN TO ACT AFTER THE DELAY LINE (2026-12-05) — an
    // inference, the two readings below — so a line's gain multiplies the
    // average, not what goes into it: the first killed line
    // is grey, as in the other pipelines, where it used to keep half of the
    // line above's chroma (the gain was applied before the average).
    // [B] Panasonic "ICs for TV", AN5625N p. 292 (page image): pin 7 ->
    //     band-pass amp -> colour control -> pin 5 -> the 1H delay line ->
    //     pin 1, with pin 3 the direct signal, both into the "Delay Line
    //     Matrix"; the Color Killer Det.'s only drawn output goes, through
    //     Line Ident and the Static Flip-flop, into that matrix. JVC service
    //     manual No. 51180 (TM-1010PN), schematic p. 12 and signal PWB
    //     diagram: the same blocks around IC303 and DL302.
    // [B, by analogy] the same data book, AN5622 (p. 261) and AN5620X (p. 376), the same maker's
    //     PAL chroma ICs: the block is drawn "DL Matrix / Killer / Blanking",
    //     fed by the direct and the delayed inputs — the kill is in the
    //     matrix. The AN5622 specifies the residual colour with the killer
    //     on at the R-Y output.
    // [F] The AN5625N's own sheet has no text on what its killer does, and
    //     its drawing shows the killer detector's output on the
    //     identification's path, not a kill being applied: "after" rests on
    //     the sister ICs and on no arrow going anywhere else. THE OTHER
    //     READING: the TDA3560, the analogy the burst model's saturation
    //     ramp comes from (BurstMonitor.h), kills by pulling the saturation
    //     control down, and that control is BEFORE its delay line — the
    //     first killed line would then keep half of the line above, as this
    //     demod drew it until today. Settled by: a scope on the AN5625N's
    //     direct and delayed inputs (pins 3 and 1) while the killer acts.
    //     The colour CONTROL is before the delay line on it ([B] above), so a
    //     saturation that ramps would be averaged over two lines — the
    //     model's returning ramp and fade are applied after, with the kill:
    //     half a line's difference at most, inside the fit's error.
    // Until 2026-11-28 this knob flipped V on odd rows of a signal that never
    // alternated — every other row R-Y inverted (DEV § Colour burst).
    const bool delayLine = oeDemod_.palMode;
    const bool palEnc = palEncoder_;
    const pom2::palenc::ChromaMatrix em = pom2::palenc::chromaMatrix();
    std::array<float, kSignalWidth> uPrev{}, vPrev{}, uRow{}, vRow{};
    // Once: one value for the frame; times the monitor's colour control, as
    // in finishBurstFrame (Apple2Display_Burst.cpp).
    const float xcAmount = crossColour_.load() * pom2::palenc::kMonitorSaturation;
    pom2::PalCrossColourCache xcCache;            // each line's demodulation serves the next

    for (int y = 0; y < sh; ++y) {
        const auto yi = static_cast<std::size_t>(y);
        const uint8_t* row = sig + yi * static_cast<std::size_t>(sw);
        uint32_t* outRow = frame80.data() + yi * kWidth80;
        const int rowPhase = signalPhaseRow_[yi];
        // The line's colour burst (Apple2Display_Burst.cpp): the monitor's
        // chroma gain, and on PAL the text columns whose chroma the Apple cut.
        const std::uint64_t cut = demodChromaCut_[yi];
        // A line cut in every column (a whole PAL text line) has no chroma to
        // demodulate: skip its taps instead of testing the mask 17 times a
        // sample (a full TEXT screen with Sharp text off cost 15-30 % more
        // once whole lines were cut: a reviewer's measurement, 2026-12-05).
        const bool noChroma = cut == ((std::uint64_t{1} << 40) - 1u);
        const float uGain = demodUGain_[yi];
        const float vGain = demodVGain_[yi];
        const float* lk = demodLumaWide_[yi] ? lumaWide : lumaK;
        // Cross-colour on a PAL //e line whose trap is out and that keeps
        // its colour (BurstMonitor.h palCrossColour): the monitor's chroma
        // demodulator on the pattern left in the luminance. Through
        // palCrossColour's own delay line, whatever `delayLine` says; scaled
        // by the line's chroma gain; graphics columns only, as the other
        // pipelines (a text column's glyph strokes got coloured fringes).
        const bool xc = palEnc && demodLumaWide_[yi] && uGain != 0.0f && xcAmount > 0.0f &&
                        sw <= kSignalWidth;
        std::array<float, kSignalWidth> xcU{}, xcV{};   // read only where filled; {} for GCC
        if (xc)
            pom2::palCrossColour(row, (y > 0 && demodLumaWide_[yi - 1]) ? row - sw : nullptr, sw, y,
                                 xcU.data(), xcV.data(), xcAmount, &xcCache);
        for (int x = 0; x < sw; ++x) {
            float Y = 0.0f, U = 0.0f, V = 0.0f;
            for (int i = -N; i <= N; ++i) {
                const int xi = x + i;
                if (xi < 0 || xi >= sw) continue;
                const float s = row[xi] ? 1.0f : 0.0f;
                const float c = (cut && ((cut >> (xi / 14)) & 1u)) ? 0.0f : s;
                const int   k = (xi + rowPhase) & 3;
                const int   a = i < 0 ? -i : i;
                Y += s * lk[a];                   // FIR luma (sum=1)
                if (noChroma) continue;
                U += c * sinP[k] * chromaK[a];    // FIR chroma (sum=2 → ×2 gain)
                V += c * cosP[k] * chromaK[a];
            }
            if (palEnc) {
                const float u0 = U, v0 = V;
                U = em.uu * u0 + em.uv * v0;
                V = em.vu * u0 + em.vv * v0;
            }
            // The delay line averages the chroma as it LEFT the Apple; the
            // monitor's gain — the killer — comes after it (header above).
            if (delayLine) {
                // Each line's R-Y goes in with its own switch sign (the
                // decoder's against the Apple's, demodRel_), so a line where
                // the switch slips shows half the DIFFERENCE of the two
                // lines' R-Y, as the real matrix does — LineColour::v, the
                // sign of two equal lines averaged, would zero it. The gain
                // alone comes after.
                V *= demodRel_[yi];
                uRow[static_cast<std::size_t>(x)] = U;
                vRow[static_cast<std::size_t>(x)] = V;
                U = 0.5f * (U + uPrev[static_cast<std::size_t>(x)]) * uGain;
                V = 0.5f * (V + vPrev[static_cast<std::size_t>(x)]) * uGain;
            } else {
                U *= uGain;
                V *= vGain;
            }
            if (xc && !(cut && ((cut >> (x / 14)) & 1u))) {
                U += xcU[static_cast<std::size_t>(x)] * uGain;
                V += xcV[static_cast<std::size_t>(x)] * uGain;
            }
            const float Ur = U * hueCs - V * hueSn;
            const float Vr = U * hueSn + V * hueCs;
            // YUV → RGB. [B] ITU-R BT.470-6 Table 2 items 2.4-2.5 (p. 9,
            // page image): Y = 0.299R + 0.587G + 0.114B, U = 0.493(B - Y),
            // V = 0.877(R - Y); this is the inverse, with 0.49211 and 0.87728
            // for the rounded 0.493 and 0.877. [D] the same digits in
            // libemulation OpenGLCanvas.cpp:949-951 @ 8288db41.
            float r = Y                  + 1.139883f * Vr;
            float g = Y - 0.394642f * Ur - 0.580622f * Vr;
            float b = Y + 2.032062f * Ur;
            auto cl = [](float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); };
            const uint32_t R = static_cast<uint32_t>(cl(r) * 255.0f + 0.5f);
            const uint32_t G = static_cast<uint32_t>(cl(g) * 255.0f + 0.5f);
            const uint32_t B = static_cast<uint32_t>(cl(b) * 255.0f + 0.5f);
            outRow[x] = (static_cast<uint32_t>(0xFF) << 24) | (B << 16) | (G << 8) | R;
        }
        uPrev = uRow;
        vPrev = vRow;
    }
}

bool Apple2Display::palEncoderMatrix(float m[4]) const
{
    const pom2::palenc::ChromaMatrix id{};
    const pom2::palenc::ChromaMatrix& em = palEncoder_ ? pom2::palenc::chromaMatrix() : id;
    m[0] = em.uu;
    m[1] = em.uv;
    m[2] = em.vu;
    m[3] = em.vv;
    return palEncoder_;
}
