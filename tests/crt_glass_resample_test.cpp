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

// Pins two properties of the CrtEffectStack glass pass that only exist on the
// way to the WINDOW — no headless render reaches them, and both are invisible
// in /screen.ppm because that capture is taken before this stage.
//
// 1. MINIFICATION MUST LOW-PASS, ON EITHER AXIS. MainWindow derives the
//    on-screen target from the 280-dot geometry (`size.x = 280 * s`), so a
//    560-wide framebuffer (DHGR, 80-col, Chat Mauve, the OE demod output) is
//    minified horizontally by s/2 whenever the screen widget is narrower than
//    560 physical pixels — while the vertical axis still magnifies by s.
//    Neither branch of the shader's sampleSrc() filtered that at first: a
//    `mag <= 1.25` shortcut point-sampled, and above it Catmull-Rom is a
//    reconstruction filter, not a decimation one. A flat 1-on/1-off 560-dot
//    grid — which must present as a flat mid-grey — came out swinging the
//    full 0..255, i.e. scattered white dots and dotted lines, with single-dot
//    vertical detail dropping out entirely. The height comes from 192 lines
//    but a card picture (UltraTerm, VidHD, Videoterm, E-Z Color) is taller,
//    so the vertical axis minifies too (1d). And the vertical kernel must not
//    change with the horizontal one (1c), nor the Catmull-Rom branch leave
//    light (1b).
//
// 2. THE FIRST FRAME AFTER A (RE)ALLOCATION HAS NO PHOSPHOR HISTORY. The
//    ping-pong output textures are freshly allocated there, so the pass binds
//    the SOURCE to uPrev instead — un-warped, un-glassed, full brightness —
//    and `max(rgb, prev * persistence)` then re-lights everything the glass
//    darkened, notably the black border outside the barrel-warped picture.
//    A window drag makes every frame a reallocation frame, so what should be
//    a one-frame flash is a permanent bright halo around the tube while the
//    user drags.
//
// 3. PERSISTENCE IS A PROPERTY OF TIME, NOT OF THE HOST'S PRESENT RATE. The
//    pass runs once per host present (vsync); `persistence` is what one frame
//    of the 60/50 Hz machine keeps. Applied raw per pass, a 120 Hz panel
//    decayed the afterglow twice per emulated frame (0.16 instead of 0.4) and
//    a 144 Hz one 2.4 times (bug hunt 2026-11-01). Two presents 1/120 s apart
//    must leave what one present 1/60 s later leaves.
//
// Needs a real GL context; exits 77 (ctest SKIP) where none can be made.

#include "CrtEffectStack.h"
#include "NtscPostProcessor.h"
#include "Pom2GL.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <initializer_list>
#include <vector>

namespace {

GLuint gTex = 0;

void uploadSrc(const std::vector<uint8_t>& rgba, int w, int h)
{
    if (gTex == 0) {
        glGenTextures(1, &gTex);
        glBindTexture(GL_TEXTURE_2D, gTex);
        // NEAREST, exactly like MainWindow::uploadScreenTexture().
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBindTexture(GL_TEXTURE_2D, gTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
}

std::vector<uint8_t> readTex(GLuint t, int w, int h)
{
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * 4, 0);
    glBindTexture(GL_TEXTURE_2D, t);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
    return out;
}

struct Span { int lo, hi; };
Span spanOf(const std::vector<uint8_t>& rgba, int w, int /*h*/,
            int x0, int y0, int x1, int y1)
{
    int lo = 255, hi = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            const uint8_t* p = &rgba[(static_cast<size_t>(y) * w + x) * 4];
            const int v = std::max({int(p[0]), int(p[1]), int(p[2])});
            lo = std::min(lo, v); hi = std::max(hi, v);
        }
    return {lo, hi};
}

pom2::NtscParams neutral()
{
    pom2::NtscParams p;
    p.brightness = 0.0f; p.contrast = 1.0f; p.saturation = 1.0f; p.hue = 0.0f;
    p.sharpness = 0.5f;  p.persistence = 0.0f; p.phosphorGamma = 1.0f;
    p.scanlines = 0.0f;  p.barrel = 0.0f; p.centerLighting = 1.0f;
    p.luminanceGain = 1.0f; p.rgbBandwidthMHz = 0.0f;
    p.shadowMask = pom2::NtscParams::ShadowMask::Off;
    p.shadowMaskStrength = 0.0f;
    return p;
}

// A 560-wide 1-on/1-off vertical dot grid: the finest thing a 560-dot mode
// can put on the wire, and a flat grey once band-limited — the grey with half
// the light of white (code 186 at gamma 2.2), the average being taken in light.
std::vector<uint8_t> dotGrid560()
{
    std::vector<uint8_t> v(static_cast<size_t>(560) * 192 * 4, 255);
    for (int y = 0; y < 192; ++y)
        for (int x = 0; x < 560; ++x) {
            const uint8_t c = (x & 1) ? 255 : 0;
            const size_t i = (static_cast<size_t>(y) * 560 + x) * 4;
            v[i+0] = c; v[i+1] = c; v[i+2] = c; v[i+3] = 255;
        }
    return v;
}

// ── 1. minification must low-pass ────────────────────────────────────────
// 307x230 is what AspectMode::Crt43 produces in a short content region
// (magX = 0.55 against a 560-wide source, magY = 1.20); 350x240 is a small
// docked panel; 420x288 is the Square s = 1.5 case (magX = 0.75), which
// before the box existed cleared the old point-sampling shortcut and took
// the Catmull-Rom path — and aliased just as badly, because Catmull-Rom
// reconstructs, it does not decimate. All three now take the horizontal box
// (mag2.x <= 1.25); checkCubicBranch below is the case past it.
//
// The bound is the physics, not a magic number. One output pixel covers
// w = 560/dstW source texels; over a period-2 square wave an exact BOX filter
// of width w (1 < w < 2) still leaves a residual swing of (2-w)/w — 0.095 at
// w = 1.82, but 0.50 at w = 1.33, where 1.33 texels simply cannot average a
// 2-texel period away. So each case is checked against its own analytic
// ceiling plus 15 % + 8 codes of driver headroom. The shipped code swings the
// full 0..255 at every one of them.
bool checkMinify(pom2::CrtEffectStack& fx)
{
    fx.setParams(neutral());
    const auto src = dotGrid560();
    struct D { int w, h; const char* tag; } ds[] = {
        {307, 230, "Crt43 short   (box, magX 0.55)"},
        {350, 240, "small dock    (box, magX 0.63)"},
        {420, 288, "Square s=1.5  (box, magX 0.75)"},
    };
    bool ok = true;
    for (const D& d : ds) {
        uploadSrc(src, 560, 192);
        GLuint out = 0;
        for (int i = 0; i < 3; ++i)              // past firstFrame
            out = fx.process(gTex, 560, 192, d.w, d.h);
        if (out == 0) { std::printf("FAIL process() returned 0\n"); return false; }
        const auto img = readTex(out, d.w, d.h);
        const Span s = spanOf(img, d.w, d.h, 10, 20, d.w - 10, d.h - 20);
        const int span = s.hi - s.lo;
        const double texelsPerOutPx = 560.0 / d.w;
        const int    ceiling = 8 + static_cast<int>(
            255.0 * (2.0 - texelsPerOutPx) / texelsPerOutPx * 1.15);
        std::printf("  %-38s %4dx%-4d span=%3d (lo=%3d hi=%3d) ceiling=%3d\n",
                    d.tag, d.w, d.h, span, s.lo, s.hi, ceiling);
        if (span > ceiling) {
            std::printf("FAIL a flat 560-dot grid must not swing more than an "
                        "exact box filter would; span %d > %d\n", span, ceiling);
            ok = false;
        }
        // The average is taken in LIGHT (2026-12-04): half the columns lit is
        // half the light of white, code 186 on a gamma-2.2 screen — not 128,
        // which is 22 % of it and made a striped line dimmer in a narrow
        // window than in a wide one. The centre of the residual swing is
        // checked, within the swing's own asymmetry.
        const int centre = (s.lo + s.hi) / 2;
        if (centre < 160 || centre > 215) {
            std::printf("FAIL a half-lit 560-dot grid must average to half the "
                        "LIGHT of white (about 186), got %d\n", centre);
            ok = false;
        }
    }
    return ok;
}

// Light of the centre column of `img`, summed over its rows, in source rows
// (the output rows' light scaled by srcH / dstH).
double columnLight(const std::vector<uint8_t>& img, int dstW, int dstH, int srcH)
{
    double sum = 0.0;
    for (int y = 0; y < dstH; ++y)
        sum += std::pow(img[(static_cast<size_t>(y) * dstW + dstW / 2) * 4] / 255.0, 2.2);
    return sum * srcH / dstH;
}

// White rows `litRows` (indices) on black, srcW x srcH, opaque.
std::vector<uint8_t> litRowsOnBlack(int w, int h, std::initializer_list<int> litRows)
{
    std::vector<uint8_t> v(static_cast<size_t>(w) * h * 4, 0);
    for (size_t i = 3; i < v.size(); i += 4) v[i] = 255;
    for (int y : litRows)
        for (int x = 0; x < w; ++x) {
            const size_t i = (static_cast<size_t>(y) * w + x) * 4;
            v[i] = v[i + 1] = v[i + 2] = 255;
        }
    return v;
}

std::vector<uint8_t> renderOnce(pom2::CrtEffectStack& fx, const std::vector<uint8_t>& src,
                                int srcW, int srcH, int dstW, int dstH)
{
    uploadSrc(src, srcW, srcH);
    GLuint out = 0;
    for (int i = 0; i < 3; ++i)                  // past firstFrame
        out = fx.process(gTex, srcW, srcH, dstW, dstH);
    return out ? readTex(out, dstW, dstH) : std::vector<uint8_t>{};
}

// ── 1b. the Catmull-Rom branch, measured ─────────────────────────────────
// Past mag2.x = 1.25 both axes run Catmull-Rom on texel centres, in light.
// A 1-on/1-off 280-dot grid magnified 3x is RESOLVED, not greyed (black and
// white reached), and half its columns lit is half the light of white: the
// mean light over a row is 0.5. Interpolated in encoded values the same row
// held 31-36 % of white's light (bug hunt 2026-12-04, round 2). Bounds: 0.499
// measured on Apple's GL; clipped negative lobes can add a little light and
// the 8-bit output rounds, so 0.45..0.56 leaves room for a driver and still
// fails the encoded-value interpolation by a wide margin.
bool checkCubicBranch(pom2::CrtEffectStack& fx)
{
    fx.setParams(neutral());
    constexpr int W = 280, H = 192, OW = 840, OH = 576;
    std::vector<uint8_t> src(static_cast<size_t>(W) * H * 4, 255);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const size_t i = (static_cast<size_t>(y) * W + x) * 4;
            src[i] = src[i + 1] = src[i + 2] = (x & 1) ? 255 : 0;
        }
    const auto img = renderOnce(fx, src, W, H, OW, OH);
    if (img.empty()) { std::printf("FAIL process() returned 0\n"); return false; }
    double light = 0.0;
    int lo = 255, hi = 0;
    for (int x = 30; x < OW - 30; ++x) {
        const int v = img[(static_cast<size_t>(OH / 2) * OW + x) * 4];
        light += std::pow(v / 255.0, 2.2);
        lo = std::min(lo, v); hi = std::max(hi, v);
    }
    light /= (OW - 60);
    std::printf("  280-dot grid at 840x576: mean light %.3f, lo %d, hi %d\n", light, lo, hi);
    bool ok = true;
    if (lo > 8 || hi < 247) {
        std::printf("FAIL the cubic must resolve a 280-dot grid at 3x (lo %d hi %d)\n", lo, hi);
        ok = false;
    }
    if (light < 0.45 || light > 0.56) {
        std::printf("FAIL half the columns lit must keep half of white's light, got %.3f\n", light);
        ok = false;
    }
    return ok;
}

// ── 1c. the vertical kernel does not depend on the horizontal one ────────
// One lit row of white across the width. The horizontal filter cannot change
// it (the row is uniform along x), so the light it keeps depends only on the
// vertical kernel and the window height. Until 2026-12-05 the horizontal box
// (mag2.x <= 1.25) took its taps between rows — the GPU's bilinear on encoded
// values — while the cubic branch filtered in light: 0.60 of a source row's
// light at 349 px wide against 1.09 at 351 (280-wide source, 288 high), and
// at the default 2x window 1.09 for a 280-wide mode against 0.58 for a
// 560-wide one, so toggling 80 columns halved every horizontal stroke.
// Tolerance: the same kernel at the same height gives the same light, up to
// the 8-bit rounding of the 3-6 output pixels it lights (under 0.01 source
// rows); 0.05 is a fifth of nothing like the 0.5 the defect made.
bool checkRowLightAcrossSwitch(pom2::CrtEffectStack& fx)
{
    fx.setParams(neutral());
    struct Pair { int srcA, dstA, srcB, dstB, dstH; const char* tag; } ps[] = {
        {280, 349, 280, 351, 288, "280 wide, box vs cubic (349 | 351 px)"},
        {560, 699, 560, 701, 525, "560 wide, box vs cubic (699 | 701 px)"},
        {280, 560, 560, 560, 384, "2x window, 40 vs 80 columns       "},
    };
    bool ok = true;
    for (const Pair& p : ps) {
        const int srcH = 192;
        const auto a = renderOnce(fx, litRowsOnBlack(p.srcA, srcH, {96}), p.srcA, srcH, p.dstA, p.dstH);
        const auto b = renderOnce(fx, litRowsOnBlack(p.srcB, srcH, {96}), p.srcB, srcH, p.dstB, p.dstH);
        if (a.empty() || b.empty()) { std::printf("FAIL process() returned 0\n"); return false; }
        const double la = columnLight(a, p.dstA, p.dstH, srcH);
        const double lb = columnLight(b, p.dstB, p.dstH, srcH);
        std::printf("  %s  light %.3f | %.3f source rows\n", p.tag, la, lb);
        if (std::fabs(la - lb) > 0.05) {
            std::printf("FAIL one lit row keeps %.3f and %.3f rows of light: the "
                        "vertical filter changed with the horizontal one\n", la, lb);
            ok = false;
        }
        // Catmull-Rom on a magnifying axis keeps a row's light, plus what
        // its clipped negative lobes add (up to ~10 %).
        if (la < 0.95 || la > 1.2) {
            std::printf("FAIL one lit row keeps %.3f rows of light, not about one\n", la);
            ok = false;
        }
    }
    return ok;
}

// ── 1d. vertical minification must low-pass ──────────────────────────────
// The target height comes from 192 lines, but a card picture reaches the
// pass at its own height (UltraTerm 80x48: 720x432), so a window 300 px high
// minifies it by 0.694. A lone lit raster must keep that much light (in
// OUTPUT rows) whichever row it is on: the exact box conserves light. Before
// the vertical box it kept 0.125 to 0.715 depending on its row, and
// single-raster strokes vanished row by row. Tolerance 0.03 output rows: the
// raster lights one or two output pixels, each rounded to 8 bits.
bool checkVerticalMinify(pom2::CrtEffectStack& fx)
{
    fx.setParams(neutral());
    constexpr int W = 720, H = 432, OW = 420, OH = 300;
    const double expect = double(OH) / H;
    bool ok = true;
    std::printf("  720x432 at 420x300, a lone raster (expect %.3f):", expect);
    for (int y = 200; y < 209; ++y) {
        const auto img = renderOnce(fx, litRowsOnBlack(W, H, {y}), W, H, OW, OH);
        if (img.empty()) { std::printf("\nFAIL process() returned 0\n"); return false; }
        const double light = columnLight(img, OW, OH, OH);   // in output rows
        std::printf(" %.3f", light);
        if (std::fabs(light - expect) > 0.03) {
            std::printf("\nFAIL a raster on source row %d keeps %.3f output rows of "
                        "light, not %.3f\n", y, light, expect);
            ok = false;
        }
    }
    std::printf("\n");
    return ok;
}

// ── 2. no phosphor history on a (re)allocation frame ─────────────────────
// The barrel border is BLACK: edgeMask fades to 0 outside the warped picture.
// It must stay black on the frame that reallocates the ping-pong pair, and on
// every frame of a drag that reallocates it again and again.
bool checkFirstFramePersistence(pom2::CrtEffectStack& fx)
{
    pom2::NtscParams p = neutral();
    p.persistence = 0.4f;    // ntsc_persistence, as shipped
    p.barrel      = 0.014f;  // ntsc_barrel, as shipped
    p.scanlines   = 0.25f;
    fx.setParams(p);

    std::vector<uint8_t> white(static_cast<size_t>(560) * 192 * 4, 255);
    int dstW = 840, dstH = 576;
    GLuint out = 0;
    for (int f = 0; f < 6; ++f) {
        uploadSrc(white, 560, 192);
        out = fx.process(gTex, 560, 192, dstW, dstH);
    }
    Span s = spanOf(readTex(out, dstW, dstH), dstW, dstH, 0, 0, 6, 6);
    std::printf("  steady          corner max=%3d\n", s.hi);
    if (s.hi > 8) {
        std::printf("FAIL the barrel border is not black even in steady "
                    "state (max %d) — the rest of this check is meaningless\n",
                    s.hi);
        return false;
    }

    bool ok = true;
    for (int f = 0; f < 4; ++f) {           // a drag: resize every frame
        ++dstW; ++dstH;
        uploadSrc(white, 560, 192);
        out = fx.process(gTex, 560, 192, dstW, dstH);
        s = spanOf(readTex(out, dstW, dstH), dstW, dstH, 0, 0, 6, 6);
        std::printf("  resize %dx%-4d corner max=%3d\n", dstW, dstH, s.hi);
        if (s.hi > 8) {
            std::printf("FAIL a reallocation frame lit the barrel border to "
                        "%d/255 — the persistence blend fed on the raw source "
                        "because there is no previous output to decay\n", s.hi);
            ok = false;
        }
    }
    return ok;
}

// ── 3. persistence paced by host time × the machine's refresh ────────────
// Centre pixel after a white -> black step: one present at dt = 1/60 against
// two at dt = 1/120 (and 2.4 at 1/144 is the helper's arithmetic).
int glowAfterStep(pom2::CrtEffectStack& fx, float dt, int blackPresents)
{
    pom2::NtscParams p = neutral();
    p.persistence = 0.4f;
    fx.setParams(p);
    fx.setFramePacing(dt, 60.0f);
    std::vector<uint8_t> white(static_cast<size_t>(560) * 192 * 4, 255);
    std::vector<uint8_t> black(static_cast<size_t>(560) * 192 * 4, 0);
    for (size_t i = 3; i < black.size(); i += 4) black[i] = 255;
    const int dstW = 560, dstH = 384;
    GLuint out = 0;
    for (int f = 0; f < 4; ++f) { uploadSrc(white, 560, 192); out = fx.process(gTex, 560, 192, dstW, dstH); }
    for (int f = 0; f < blackPresents; ++f) { uploadSrc(black, 560, 192); out = fx.process(gTex, 560, 192, dstW, dstH); }
    return spanOf(readTex(out, dstW, dstH), dstW, dstH, 270, 182, 290, 202).hi;
}

bool checkPersistencePacing(pom2::CrtEffectStack& fx)
{
    bool ok = true;
    // The cable's cutoff: an Apple line by its width, a card by its crystal.
    if (std::fabs(pom2::crtBandwidthCutoff(5.0f, 560, 0.0) - 5.0f / 14.31818f) > 1e-5f ||
        std::fabs(pom2::crtBandwidthCutoff(5.0f, 280, 0.0) - 5.0f / 7.15909f) > 1e-5f ||
        std::fabs(pom2::crtBandwidthCutoff(5.0f, 1440, 28.7595e6) - 5.0f / 28.7595f) > 1e-5f) {
        std::printf("FAIL crtBandwidthCutoff\n");
        ok = false;
    }
    const float r = pom2::crtRetention(0.4f, 1.0f / 144.0f, 60.0f);
    if (std::fabs(std::pow(r, 2.4f) - 0.4f) > 1e-4f) {
        std::printf("FAIL crtRetention(0.4, 1/144, 60)^2.4 = %f, not 0.4\n",
                    double(std::pow(r, 2.4f)));
        ok = false;
    }
    if (pom2::crtRetention(0.0f, 1.0f / 60.0f, 60.0f) != 0.0f ||
        pom2::crtRetention(0.4f, 0.0f, 60.0f) != 0.0f) {
        std::printf("FAIL crtRetention must be 0 with no persistence or no time\n");
        ok = false;
    }
    const int at60  = glowAfterStep(fx, 1.0f / 60.0f, 1);
    const int at120 = glowAfterStep(fx, 1.0f / 120.0f, 2);
    std::printf("  glow 1/60 s later: 60 Hz present %d, 120 Hz presents %d\n", at60, at120);
    if (at60 < 90 || at60 > 110) {
        std::printf("FAIL one 60 Hz present should keep ~0.4 x 255, got %d\n", at60);
        ok = false;
    }
    if (std::abs(at60 - at120) > 3) {
        std::printf("FAIL the afterglow depends on the host present rate: "
                    "%d at 60 Hz, %d at 120 Hz\n", at60, at120);
        ok = false;
    }
    return ok;
}

// ── 4. bloom: only bright light scatters, into a round halo ──────────────
// A white block on black. With bloom off (the default) the black stays black
// to the last code; with it on, the black beside the block is lit and the
// glow falls away with distance. A block below the threshold scatters
// nothing. And the halo is as wide as it is tall ON THE SCREEN, whatever the
// source grid's own aspect (280x192 here, shown 4:3).
std::vector<uint8_t> blockOnBlack(int w, int h, uint8_t level)
{
    std::vector<uint8_t> v(static_cast<size_t>(w) * h * 4, 0);
    for (size_t i = 3; i < v.size(); i += 4) v[i] = 255;
    for (int y = h / 2 - 16; y < h / 2 + 16; ++y)
        for (int x = w / 2 - 24; x < w / 2 + 24; ++x) {
            const size_t i = (static_cast<size_t>(y) * w + x) * 4;
            v[i] = v[i + 1] = v[i + 2] = level;
        }
    return v;
}

bool checkBloom(pom2::CrtEffectStack& fx)
{
    constexpr int W = 280, H = 192, OW = 840, OH = 630;       // 3x, 4:3
    const auto lit = [&](const pom2::NtscParams& p, uint8_t level) {
        fx.setParams(p);
        uploadSrc(blockOnBlack(W, H, level), W, H);
        GLuint out = 0;
        for (int i = 0; i < 3; ++i) out = fx.process(gTex, W, H, OW, OH);
        return out ? readTex(out, OW, OH) : std::vector<uint8_t>{};
    };
    const auto px = [&](const std::vector<uint8_t>& img, int x, int y) {
        return int(img[(static_cast<size_t>(y) * OW + x) * 4]);
    };
    // The block spans x 348..492 and y 262..368 in output pixels.
    const int cy = OH / 2, cx = OW / 2, right = 492, top = 368;

    pom2::NtscParams off = neutral();
    const auto plain = lit(off, 255);
    if (plain.empty()) { std::printf("FAIL process() returned 0\n"); return false; }
    bool ok = true;
    if (px(plain, right + 12, cy) != 0 || px(plain, cx, cy) < 250) {
        std::printf("FAIL without bloom: beside the block %d (want 0), inside %d\n",
                    px(plain, right + 12, cy), px(plain, cx, cy));
        ok = false;
    }

    pom2::NtscParams on = neutral();
    on.bloom = 1.0f; on.bloomRadius = 4.0f; on.bloomThreshold = 0.5f;
    const auto glow = lit(on, 255);
    const int near = px(glow, right + 6, cy), far = px(glow, right + 30, cy),
              gone = px(glow, right + 120, cy);
    std::printf("  halo beside a white block: %d at 6 px, %d at 30 px, %d at 120 px\n",
                near, far, gone);
    if (!(near > 20 && near > far && far >= gone && gone == 0)) {
        std::printf("FAIL the halo must be lit beside the block and fall to nothing\n");
        ok = false;
    }
    // Round on the screen: the same glow the same distance above the block.
    const int above = px(glow, cx, top + 6);
    if (std::abs(above - near) > std::max(8, near / 4)) {
        std::printf("FAIL the halo is not round: %d beside, %d above\n", near, above);
        ok = false;
    }

    // Below the threshold nothing scatters. The cut is a quadratic knee that
    // starts at HALF the threshold (a hard cut bands as content crosses it),
    // so "below" means below the knee's foot: 0.20 against a foot of 0.25.
    // A level inside the knee (0.35) scatters a little, by design — and far
    // less than its share of what white scatters.
    const auto dim = lit(on, 50);
    if (px(dim, right + 6, cy) != 0) {
        std::printf("FAIL a block under the knee has a halo (%d)\n",
                    px(dim, right + 6, cy));
        ok = false;
    }
    const int inKnee = px(lit(on, 90), right + 6, cy);
    if (inKnee * 8 > near) {
        std::printf("FAIL a block inside the knee glows %d against %d for white\n",
                    inKnee, near);
        ok = false;
    }
    // …and the knob at zero is the picture without the feature.
    on.bloom = 0.0f;
    if (lit(on, 255) != plain) {
        std::printf("FAIL bloom = 0 changes the picture\n");
        ok = false;
    }
    return ok;
}

// ── 4b. the halo of a lone line is smooth, whatever the source grid ──────
// One tap of the bloom is `bloomRadius` dots of the 560-dot line, so on a
// 560-wide source at the default radius 2 it is 2 texels, and on a tall card
// picture the vertical step is several rows. Until 2026-12-05 the nine taps
// were points that far apart: the texels between them got nothing, and the
// halo of one white column came out striped (`0 25 0 16 0 7 0 2` at 560 ->
// 560, radius 2) or as separate ghost copies of the column (`16 7 0 0 0 0 6
// 19 19 6` at 560 -> 1120, radius 4). The halo must fall away from the line
// without a single rise: each pixel at most one code (8-bit rounding) above
// the one before it. Measured as (bloom on) - (bloom off), from the first
// output pixel outside the line.
bool checkBloomSmooth(pom2::CrtEffectStack& fx)
{
    struct C { int sw, sh, dw, dh; float radius; bool rows; const char* tag; } cs[] = {
        {560, 192,  560, 384, 2.0f, false, "560 -> 560,  radius 2, column"},
        {560, 192, 1120, 768, 4.0f, false, "560 -> 1120, radius 4, column"},
        {280, 192,  560, 384, 6.0f, false, "280 -> 560,  radius 6, column"},
        {720, 432,  720, 540, 4.0f, true,  "720x432 -> 720x540, radius 4, row"},
    };
    bool ok = true;
    for (const C& c : cs) {
        std::vector<uint8_t> src(static_cast<size_t>(c.sw) * c.sh * 4, 0);
        for (size_t i = 3; i < src.size(); i += 4) src[i] = 255;
        const int line = (c.rows ? c.sh : c.sw) / 2;
        for (int k = 0; k < (c.rows ? c.sw : c.sh); ++k) {
            const int x = c.rows ? k : line, y = c.rows ? line : k;
            const size_t i = (static_cast<size_t>(y) * c.sw + x) * 4;
            src[i] = src[i + 1] = src[i + 2] = 255;
        }
        pom2::NtscParams on = neutral();
        on.bloom = 1.0f; on.bloomRadius = c.radius; on.bloomThreshold = 0.5f;
        fx.setParams(on);
        const auto glow = renderOnce(fx, src, c.sw, c.sh, c.dw, c.dh);
        fx.setParams(neutral());
        const auto base = renderOnce(fx, src, c.sw, c.sh, c.dw, c.dh);
        if (glow.empty() || base.empty()) { std::printf("FAIL process() returned 0\n"); return false; }
        // The first output pixel past the line's own (its far edge, + 1).
        const int len = c.rows ? c.dh : c.dw;
        const int first = ((line + 1) * len + (c.rows ? c.sh : c.sw) - 1) / (c.rows ? c.sh : c.sw);
        std::printf("  %-34s halo:", c.tag);
        int prev = 256;
        bool smooth = true;
        for (int d = 0; d < 24; ++d) {
            const int p = first + d;
            const int x = c.rows ? c.dw / 2 : p, y = c.rows ? p : c.dh / 2;
            const size_t i = (static_cast<size_t>(y) * c.dw + x) * 4;
            const int h = int(glow[i]) - int(base[i]);
            std::printf(" %d", h);
            if (d == 0 && h < 4) smooth = false;      // a halo there at all
            if (h > prev + 1) smooth = false;
            prev = h;
        }
        std::printf("\n");
        if (!smooth) {
            std::printf("FAIL the halo of a lone line must start lit and fall away "
                        "with no rise\n");
            ok = false;
        }
    }
    return ok;
}

// ── 4c. beyond the picture's edge is black, not the edge texel ───────────
// The bloom's textures are CLAMP_TO_EDGE, and until 2026-12-05 every tap that
// fell off the picture read the first or last column or row — so a lone
// white column at x = 0 had a halo several times brighter than the same
// column in the middle (`60 54 47 40` against `13 13 12 12` at 560 -> 1120,
// radius 2; 56 against 26 on the nine-point path; 34 against 14 with taps
// between texels), and so did every glyph stroke in text column 0 or 79 and
// in the top or bottom row. A tube's border is black: the halo of a line on
// the picture's edge is the halo of the same line anywhere else. Checked on
// the first eight output pixels past the line, on both edges against the
// middle, within 2 codes (8-bit rounding of two renders, and a driver).
bool checkBloomEdge(pom2::CrtEffectStack& fx)
{
    struct C { int sw, sh, dw, dh; float radius; bool rows; const char* tag; } cs[] = {
        {560, 192, 1120, 768, 2.0f, false, "560 -> 1120, radius 2, column (boxes)"},
        {280, 192,  560, 384, 2.0f, false, "280 -> 560,  radius 2, column (9 taps)"},
        {560, 192,  560, 384, 0.7f, false, "560 -> 560,  radius 0.7, column (bilinear)"},
        {560, 192, 1120, 768, 2.0f, true,  "560x192 -> 1120x768, radius 2, row"},
        {720, 432,  720, 540, 4.0f, true,  "720x432 -> 720x540, radius 4, row (boxes)"},
    };
    bool ok = true;
    for (const C& c : cs) {
        const int n = c.rows ? c.sh : c.sw;       // source lines across the axis
        const int len = c.rows ? c.dh : c.dw;     // output pixels across it
        // The halo, (bloom on) - (bloom off), of a lone line at source index
        // `line`, read over 8 output pixels walking away from it by `dir`.
        const auto halo = [&](int line, int dir, int out[8]) {
            std::vector<uint8_t> src(static_cast<size_t>(c.sw) * c.sh * 4, 0);
            for (size_t i = 3; i < src.size(); i += 4) src[i] = 255;
            for (int k = 0; k < (c.rows ? c.sw : c.sh); ++k) {
                const int x = c.rows ? k : line, y = c.rows ? line : k;
                const size_t i = (static_cast<size_t>(y) * c.sw + x) * 4;
                src[i] = src[i + 1] = src[i + 2] = 255;
            }
            pom2::NtscParams on = neutral();
            on.bloom = 1.0f; on.bloomRadius = c.radius; on.bloomThreshold = 0.5f;
            fx.setParams(on);
            const auto glow = renderOnce(fx, src, c.sw, c.sh, c.dw, c.dh);
            fx.setParams(neutral());
            const auto base = renderOnce(fx, src, c.sw, c.sh, c.dw, c.dh);
            if (glow.empty() || base.empty()) return false;
            // First output pixel past the line's own, on the `dir` side.
            const int first = dir > 0 ? ((line + 1) * len + n - 1) / n
                                      : (line * len) / n - 1;
            for (int d = 0; d < 8; ++d) {
                const int p = first + dir * d;
                const int x = c.rows ? c.dw / 2 : p, y = c.rows ? p : c.dh / 2;
                const size_t i = (static_cast<size_t>(y) * c.dw + x) * 4;
                out[d] = int(glow[i]) - int(base[i]);
            }
            return true;
        };
        int mid[8], lo[8], hi[8];
        if (!halo(n / 2, +1, mid) || !halo(0, +1, lo) || !halo(n - 1, -1, hi)) {
            std::printf("FAIL process() returned 0\n");
            return false;
        }
        std::printf("  %-42s middle / first line / last line:", c.tag);
        for (const int* h : {mid, lo, hi}) {
            std::printf(" ");
            for (int d = 0; d < 8; ++d) std::printf("%s%d", d ? " " : "", h[d]);
            std::printf(" |");
        }
        std::printf("\n");
        bool same = mid[0] >= 4;                  // a halo there at all
        for (int d = 0; d < 8; ++d)
            same = same && std::abs(lo[d] - mid[d]) <= 2 && std::abs(hi[d] - mid[d]) <= 2;
        if (!same) {
            std::printf("FAIL a line on the picture's edge must glow as it does in "
                        "the middle: the light beyond the edge is black\n");
            ok = false;
        }
    }
    return ok;
}

// ── 4d. past the step cap the halo stays round ───────────────────────────
// The bloom's step is held at 8 texels (a cost bound). Held per axis, a
// 1440x216 picture shown 4:3 reached the cap across at radius 3.1 and never
// down, so at radius 6 the halo of a line was 8.4 px wide (RMS of its light)
// across against 15.8 px down. A vertical line 5 texels wide and a horizontal
// line 1 row high are both 2.9 px on this screen; their halos' RMS widths
// must agree within 15 %.
double haloRms(pom2::CrtEffectStack& fx, bool rows, float radius)
{
    constexpr int W = 1440, H = 216, OW = 840, OH = 630;
    std::vector<uint8_t> src(static_cast<size_t>(W) * H * 4, 0);
    for (size_t i = 3; i < src.size(); i += 4) src[i] = 255;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            if (rows ? y == H / 2 : (x >= W / 2 - 2 && x <= W / 2 + 2)) {
                const size_t i = (static_cast<size_t>(y) * W + x) * 4;
                src[i] = src[i + 1] = src[i + 2] = 255;
            }
    pom2::NtscParams on = neutral();
    on.bloom = 1.0f; on.bloomRadius = radius; on.bloomThreshold = 0.5f;
    fx.setParams(on);
    const auto glow = renderOnce(fx, src, W, H, OW, OH);
    fx.setParams(neutral());
    const auto base = renderOnce(fx, src, W, H, OW, OH);
    if (glow.empty() || base.empty()) return -1.0;
    const double centre = rows ? (H / 2 + 0.5) * OH / H : (W / 2 + 0.5) * OW / W;
    double s = 0.0, ss = 0.0;
    for (int k = 0; k < (rows ? OH : OW); ++k) {
        const size_t i = rows ? (static_cast<size_t>(k) * OW + OW / 2) * 4
                              : (static_cast<size_t>(OH / 2) * OW + k) * 4;
        const int d = int(glow[i]) - int(base[i]);
        if (d <= 0) continue;
        s += d;
        ss += d * (k + 0.5 - centre) * (k + 0.5 - centre);
    }
    return s > 0.0 ? std::sqrt(ss / s) : -1.0;
}

bool checkBloomRoundPastCap(pom2::CrtEffectStack& fx)
{
    bool ok = true;
    for (float r : {4.0f, 6.0f}) {
        const double across = haloRms(fx, false, r), down = haloRms(fx, true, r);
        std::printf("  1440x216 -> 840x630, radius %.0f: halo RMS %.1f px across, %.1f px down\n",
                    double(r), across, down);
        if (across <= 0.0 || down <= 0.0 || std::fabs(across - down) > 0.15 * across) {
            std::printf("FAIL the halo must stay round past the step cap\n");
            ok = false;
        }
    }
    return ok;
}

} // namespace

int main()
{
    if (!glfwInit()) {
        std::printf("SKIP: glfwInit failed (no display)\n");
        return 77;
    }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* win = glfwCreateWindow(64, 64, "crt_glass_resample",
                                       nullptr, nullptr);
    if (!win) {
        std::printf("SKIP: no GL 3.2 context available\n");
        glfwTerminate();
        return 77;
    }
    glfwMakeContextCurrent(win);

    pom2::CrtEffectStack fx;
    if (!fx.initialize()) {
        std::printf("SKIP: CrtEffectStack unavailable (%s)\n",
                    fx.lastError().c_str());
        glfwDestroyWindow(win);
        glfwTerminate();
        return 77;
    }

    std::printf("[1] horizontal minification must low-pass\n");
    bool a = checkMinify(fx);
    std::printf("[1b] the Catmull-Rom branch resolves, in light\n");
    a = checkCubicBranch(fx) && a;
    std::printf("[1c] one row keeps its light whatever the horizontal kernel\n");
    a = checkRowLightAcrossSwitch(fx) && a;
    std::printf("[1d] vertical minification must low-pass\n");
    a = checkVerticalMinify(fx) && a;
    std::printf("[2] no phosphor history on a (re)allocation frame\n");
    const bool b = checkFirstFramePersistence(fx);
    std::printf("[3] persistence follows host time, not the present rate\n");
    const bool c = checkPersistencePacing(fx);
    std::printf("[4] bloom: bright light scatters into a round halo\n");
    bool d = checkBloom(fx);
    std::printf("[4b] bloom: a lone line's halo falls away smoothly\n");
    d = checkBloomSmooth(fx) && d;
    std::printf("[4c] bloom: beyond the picture's edge is black\n");
    d = checkBloomEdge(fx) && d;
    std::printf("[4d] bloom: past the step cap the halo stays round\n");
    d = checkBloomRoundPastCap(fx) && d;

    glfwDestroyWindow(win);
    glfwTerminate();
    if (!a || !b || !c || !d) { std::printf("crt_glass_resample: FAILED\n"); return 1; }
    std::printf("crt_glass_resample: OK\n");
    return 0;
}
