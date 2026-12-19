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

    // Shadow-mask emulation (post-effect, after demodulation). The mask
    // is a multiplicative pattern in RGB space — triad (3-stripe RGB
    // mask of consumer TVs), aperture grille (vertical RGB stripes of
    // Trinitron/Sony), or Bayer-like dot-mask (offset triads). Strength
    // 0 = off (the GPU bypasses the mask multiplication entirely);
    // strength 1 = full darkening of the off-channels in each cell.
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

    // Phosphor response curve: a per-channel power law applied to the beam
    // intensity → emitted light, modelling the CRT's gamma. `rgb = rgb^γ`,
    // applied after BCS and before the spatial scanline/mask modulation.
    // 1.0 = identity (off — preserves every existing golden/parity test);
    // γ > 1 deepens shadows for more CRT-like contrast, γ < 1 lifts them.
    // CrtEffectStack glass pass only (pairs with `persistence`, the temporal
    // half of the phosphor model).
    float phosphorGamma = 1.0f;  // 0.6..2.6 (1.0 = flat)

    // Bloom (halation): the glow around the bright parts of the picture —
    // light scattered in the faceplate glass, which is why lit text on a
    // monochrome tube looks soft-edged and fills the gaps between scanlines
    // beside it. Only pixels brighter than `bloomThreshold` scatter (a soft
    // knee below it, so nothing bands as content crosses the threshold); the
    // bright part is blurred with a separable 9-tap Gaussian whose step is
    // `bloomRadius` dots of the 560-dot line, the same physical distance down
    // the screen (a step longer than one texel makes each tap a box that
    // covers it: nine boxes, every texel counted; beyond the picture's edge
    // is black), and `bloom` times that is ADDED after the scanlines and the
    // mask. 0 = off, and off is the default: every golden image stays as it
    // is. CrtEffectStack glass pass only.
    // [D] libretro glsl-shaders bloom by hunterk (public domain; revision not
    //     recorded when it was ported: to be re-pinned) and Casso's
    //     adaptation of it (`Shaders/CRT/bloom_*.hlsl` @ 2d899adf, CC0 +
    //     MIT) — the Gaussian weights, the bright-pass knee and the
    //     picture-relative radius. [F] the default radius and threshold:
    //     taste, there is no measurement of a tube's halation behind them.
    float bloom          = 0.0f;  // 0..1 strength (0 = off)
    float bloomRadius    = 2.0f;  // 0.5..6 dots of the 560-dot line per tap
    float bloomThreshold = 0.5f;  // 0..1 brightness above which light scatters

    // Analog RGB bandwidth, in MHz — the video chain between the machine and
    // the tube, modelled the way OpenEmulator models its "connection" types.
    // A digital/TTL RGB link carries square dots and needs no filter; an
    // ANALOG one does not. The Le Chat Mauve cards are the concrete case:
    // they have two connectors (docs/chatmauve_plan.md § 3.7) — a TTL RGB
    // header, and a Péritel/SCART socket whose R, G and B each leave through
    // a resistor ladder and three trim pots, then a metre of cable. That path
    // rolls off well before the dot rate, so single-dot detail arrives with a
    // rise time instead of a vertical edge.
    //
    // The filter is a windowed-sinc FIR applied horizontally, per channel, on
    // the SOURCE sample grid — which is what makes it self-consistent across
    // video modes without a second special case. A 560-wide framebuffer is
    // sampled at 14.318 MHz, a 280-wide one at 7.16 MHz (`Apple2Display`'s
    // `frame80` / `frame`), so the same MHz figure is a different fraction of
    // Nyquist in each: ~5 MHz visibly softens a true 560-dot DHGR / COL280
    // picture, barely touches a 280-dot HGR one doubled into frame80, and is
    // above Nyquist — hence a no-op, and skipped outright — on the 280-wide
    // buffer. That is the real behaviour of one cable carrying all of them.
    //
    // 0 = off (the TTL connector, and the default: no existing look changes).
    // ~5-6 MHz is the analog Péritel figure. CrtEffectStack only.
    float rgbBandwidthMHz = 0.0f;  // 0 = off, else ~2..8

    // PAL composite mode: the PAL decoder's delay line — each line's chroma
    // averaged with the line before's (2026-11-28; it used to flip the V
    // sign on odd lines of a signal that never alternated). On a real PAL
    // set this cancels hue errors at the cost of vertical chroma
    // resolution: the softer-coloured European Apple II look. Off by default — POM2 ships defaults that match the NTSC
    // Apple II that 90% of users have in mind.
    bool palMode = false;

    // When ColorCompositeOE (or its CPU twin) is selected and the whole
    // screen is in TEXT mode (40 or 80 col), this toggle decides whether the shader
    // demodulates the glyph bit-stream (composite-faithful, but blurry
    // for white-on-black text) or whether MainWindow draws the sharp
    // RGB framebuffer directly (legible, but breaks immersion). On by
    // default — readability wins for daily use.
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
