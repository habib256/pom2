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
// 1. HORIZONTAL MINIFICATION MUST LOW-PASS. MainWindow derives the on-screen
//    target from the 280-dot geometry (`size.x = 280 * s`), so a 560-wide
//    framebuffer (DHGR, 80-col, Chat Mauve, the OE demod output) is minified
//    horizontally by s/2 whenever the screen widget is narrower than 560
//    physical pixels — while the vertical axis still magnifies by s. Neither
//    branch of the shader's sampleSrc() filtered that: the `mag <= 1.25`
//    shortcut point-samples, and above it Catmull-Rom is a reconstruction
//    filter, not a decimation one. A flat 1-on/1-off 560-dot grid — which
//    must present as a flat mid-grey — came out swinging the full 0..255,
//    i.e. scattered white dots and dotted lines, with single-dot vertical
//    detail dropping out entirely.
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
// docked panel; 420x288 is the Square s = 1.5 case, which clears the
// `mag <= 1.25` shortcut, takes the Catmull-Rom branch — and aliased just as
// badly, because Catmull-Rom reconstructs, it does not decimate.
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
        {307, 230, "Crt43 short   (plain-texture branch)"},
        {350, 240, "small dock    (plain-texture branch)"},
        {420, 288, "Square s=1.5  (Catmull-Rom branch)"},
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
    const bool a = checkMinify(fx);
    std::printf("[2] no phosphor history on a (re)allocation frame\n");
    const bool b = checkFirstFramePersistence(fx);
    std::printf("[3] persistence follows host time, not the present rate\n");
    const bool c = checkPersistencePacing(fx);
    std::printf("[4] bloom: bright light scatters into a round halo\n");
    const bool d = checkBloom(fx);

    glfwDestroyWindow(win);
    glfwTerminate();
    if (!a || !b || !c || !d) { std::printf("crt_glass_resample: FAILED\n"); return 1; }
    std::printf("crt_glass_resample: OK\n");
    return 0;
}
