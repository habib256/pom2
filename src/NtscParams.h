// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "MixedTextChoice.h"
#include <cstdint>

namespace pom2 {
struct NtscParams
{
    // Standard composite-TV knobs (range 0..1 unless noted).
    float brightness  = 0.0f;   // -0.5..+0.5 added to luma
    float contrast    = 1.0f;   //  0.5..1.5 scaling around 0.5
    float saturation  = 1.0f;   //  0..2 chroma multiplier
    float hue         = 0.0f;   // -0.5..+0.5: a rotation of hue·π, so ±90° at the ends

    // Sharpness controls the chroma low-pass bandwidth. 0.5 is neutral and
    // matches the OE-faithful CPU path; higher values sharpen the chroma
    // bandwidth, while lower values stay on the safe soft kernel.
    float sharpness   = 0.5f;

    // Phosphor persistence: 0 = no afterglow, 1 = infinite. Reasonable
    // CRT values are 0.3..0.6.
    float persistence = 0.4f;

    // Scanlines + barrel are pure post-effects (no NTSC physics).
    float scanlines   = 0.25f;  // 0 = off, 1 = black between every line
    float barrel      = 0.02f;  // 0 = flat, 0.2 = old curved CRT

    // Shadow mask: a multiplicative pattern in RGB space, after demodulation.
    // Strength 0 = off (the GPU bypasses the multiplication entirely);
    // 1 = full darkening of the off-channels in each cell.
    enum class ShadowMask : int {
        Off            = 0,
        Triad          = 1,   // classic 3-stripe shadow mask
        ApertureGrille = 2,   // Trinitron vertical stripes
        Dot            = 3,   // offset triads (consumer CRT)
    };
    ShadowMask shadowMask         = ShadowMask::Off;
    float      shadowMaskStrength = 0.5f;  // 0..1

    // Post-glass luminance gain (multiplicative, applied after the shadow
    // mask). Re-brightens the picture that scanlines + mask necessarily dim,
    // mirroring OpenEmulator's `luminanceGain` stage. 1.0 = neutral; raise
    // toward ~1.5 to compensate heavy scanlines/mask. Only used by the
    // CrtEffectStack glass pass.
    float luminanceGain = 1.0f;  // 1.0..2.0

    // Center lighting (vignette), OpenEmulator-faithful: the shader computes
    // `lighting = cuv·(1/centerLighting − 1); rgb *= exp(−dot(lighting))`, so
    // 1.0 = perfectly flat (OE's Apple II default — vignette off) and lower
    // values darken the edges. CrtEffectStack glass pass only.
    float centerLighting = 1.0f;  // 0.5..1.0 (1.0 = flat)

    // Phosphor response curve (the CRT's gamma): `rgb = rgb^γ` per channel,
    // after BCS and before the spatial scanline/mask modulation. 1.0 =
    // identity (every golden/parity test relies on it); γ > 1 deepens shadows,
    // γ < 1 lifts them. The temporal half of the phosphor model is
    // `persistence`. CrtEffectStack glass pass only.
    float phosphorGamma = 1.0f;  // 0.6..2.6 (1.0 = flat)

    // Bloom (halation): light scattered in the faceplate glass around the
    // bright parts of the picture. Only pixels brighter than `bloomThreshold`
    // scatter (a soft knee below it, so nothing bands); the bright part is
    // blurred with a separable 9-tap Gaussian whose step is `bloomRadius` dots
    // of the 560-dot line, the same physical distance down the screen (a step
    // longer than one texel makes each tap a box that covers it; beyond the
    // picture's edge is black), and `bloom` times that is ADDED after the
    // scanlines and the mask. 0 = off, the default: the golden images rely on
    // it. CrtEffectStack glass pass only.
    // [D] libretro glsl-shaders bloom by hunterk (public domain; revision not
    //     recorded when it was ported: to be re-pinned) and Casso's
    //     adaptation of it (`Shaders/CRT/bloom_*.hlsl` @ 2d899adf, CC0 +
    //     MIT) — the Gaussian weights, the bright-pass knee and the
    //     picture-relative radius. [F] the default radius and threshold:
    //     taste, there is no measurement of a tube's halation behind them.
    float bloom          = 0.0f;  // 0..1 strength (0 = off)
    float bloomRadius    = 2.0f;  // 0.5..6 dots of the 560-dot line per tap
    float bloomThreshold = 0.5f;  // 0..1 brightness above which light scatters

    // Analog RGB bandwidth, in MHz: the video chain between the machine and
    // the tube. 0 = off, the default: a TTL RGB link carries square dots.
    // ~5-6 MHz is the analog Péritel figure — the Le Chat Mauve's SCART socket,
    // whose R, G and B each leave through a resistor ladder and a trim pot,
    // then a cable (docs/chatmauve_plan.md § 3.7): that path rolls off well
    // before the dot rate, so a single dot gets a rise time, not a hard edge.
    //
    // A windowed-sinc FIR, horizontal, per channel, on the SOURCE sample grid:
    // 560-wide is sampled at 14.318 MHz, 280-wide at 7.16 MHz (`Apple2Display`'s
    // `frame80` / `frame`), so one MHz figure is a different fraction of
    // Nyquist in each, as on one real cable. ~5 MHz softens a true 560-dot
    // DHGR / COL280 picture, barely touches HGR doubled into frame80, and is
    // above Nyquist, so skipped, on the 280-wide buffer. CrtEffectStack only.
    // See docs/dev/display-crt-glass.md § CRT glass pass (`CrtEffectStack`)
    float rgbBandwidthMHz = 0.0f;  // 0 = off, else ~2..8

    // PAL composite mode: the PAL decoder's delay line — each line's chroma
    // averaged with the line before's. On a real PAL set this cancels hue
    // errors at the cost of vertical chroma resolution: the softer-coloured
    // European Apple II look. Off by default, to match an NTSC Apple II.
    bool palMode = false;

    // With ColorCompositeOE (or its CPU twin) and the whole screen in TEXT
    // mode (40 or 80 col): true = MainWindow draws the sharp RGB framebuffer
    // (legible, the default); false = the shader demodulates the glyph
    // bit-stream (composite-faithful, but blurry for white-on-black text).
    bool textSharp = true;

    // The MIXED band's text, on a machine decoded by the NTSC rules
    // (MixedTextChoice.h, which grades it): as each display mode does (the
    // default: the signal modes colour it, as the machine does, [B] Sather,
    // Understanding the Apple IIe pp. 8-6, 8-16; the colour tables draw it
    // crisp, as MAME does by default), coloured in every mode, or crisp in
    // every mode — as a PAL //e shows it, NOT what an NTSC machine does, a
    // readability choice (80-column MIXED text is hard to read coloured).
    // Owner's requests, 2026-12-05. No effect on a PAL //e, whose text is
    // always clean. Global, like palMode and textSharp.
    MixedText mixedText = MixedText::PipelineDefault;
};

} // namespace pom2
