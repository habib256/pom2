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

#include "CrtEffectStack.h"
#include "OpenGLShader.h"
#include "Logger.h"

#include <algorithm>
#include <string>

#include "Pom2GL.h"
#include <GLFW/glfw3.h>

#if POM2_GL_ES
#elif defined(__APPLE__)
#else

// Lazily-loaded GL 2.0+ entry points (Linux/Windows). Same dynamic-loader
// strategy as NtscPostProcessor.cpp / OpenGLShader.cpp — see those for the
// rationale. Kept file-local so the two post-processors stay independent.
namespace {
PFNGLGENFRAMEBUFFERSPROC        glGenFramebuffers_        = nullptr;
PFNGLBINDFRAMEBUFFERPROC        glBindFramebuffer_        = nullptr;
PFNGLFRAMEBUFFERTEXTURE2DPROC   glFramebufferTexture2D_   = nullptr;
PFNGLCHECKFRAMEBUFFERSTATUSPROC glCheckFramebufferStatus_ = nullptr;
PFNGLDELETEFRAMEBUFFERSPROC     glDeleteFramebuffers_     = nullptr;
PFNGLGENVERTEXARRAYSPROC        glGenVertexArrays_        = nullptr;
PFNGLBINDVERTEXARRAYPROC        glBindVertexArray_        = nullptr;
PFNGLDELETEVERTEXARRAYSPROC     glDeleteVertexArrays_     = nullptr;
PFNGLGENBUFFERSPROC             glGenBuffers_             = nullptr;
PFNGLBINDBUFFERPROC             glBindBuffer_             = nullptr;
PFNGLBUFFERDATAPROC             glBufferData_             = nullptr;
PFNGLDELETEBUFFERSPROC          glDeleteBuffers_          = nullptr;
PFNGLENABLEVERTEXATTRIBARRAYPROC glEnableVertexAttribArray_ = nullptr;
PFNGLVERTEXATTRIBPOINTERPROC    glVertexAttribPointer_    = nullptr;
PFNGLUSEPROGRAMPROC             glUseProgram_             = nullptr;
PFNGLGETUNIFORMLOCATIONPROC     glGetUniformLocation_     = nullptr;
PFNGLUNIFORM1IPROC              glUniform1i_              = nullptr;
PFNGLUNIFORM1FPROC              glUniform1f_              = nullptr;
PFNGLUNIFORM2FPROC              glUniform2f_              = nullptr;
PFNGLACTIVETEXTUREPROC          glActiveTexture_          = nullptr;
bool entryPointsLoaded_ = false;
bool loadEntryPoints()
{
    if (entryPointsLoaded_) return true;
    auto get = [](const char* n) {
        return reinterpret_cast<void*>(glfwGetProcAddress(n));
    };
#define LOAD(t, v, n) v = reinterpret_cast<t>(get(n))
    LOAD(PFNGLGENFRAMEBUFFERSPROC,        glGenFramebuffers_,        "glGenFramebuffers");
    LOAD(PFNGLBINDFRAMEBUFFERPROC,        glBindFramebuffer_,        "glBindFramebuffer");
    LOAD(PFNGLFRAMEBUFFERTEXTURE2DPROC,   glFramebufferTexture2D_,   "glFramebufferTexture2D");
    LOAD(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus_, "glCheckFramebufferStatus");
    LOAD(PFNGLDELETEFRAMEBUFFERSPROC,     glDeleteFramebuffers_,     "glDeleteFramebuffers");
    LOAD(PFNGLGENVERTEXARRAYSPROC,        glGenVertexArrays_,        "glGenVertexArrays");
    LOAD(PFNGLBINDVERTEXARRAYPROC,        glBindVertexArray_,        "glBindVertexArray");
    LOAD(PFNGLDELETEVERTEXARRAYSPROC,     glDeleteVertexArrays_,     "glDeleteVertexArrays");
    LOAD(PFNGLGENBUFFERSPROC,             glGenBuffers_,             "glGenBuffers");
    LOAD(PFNGLBINDBUFFERPROC,             glBindBuffer_,             "glBindBuffer");
    LOAD(PFNGLBUFFERDATAPROC,             glBufferData_,             "glBufferData");
    LOAD(PFNGLDELETEBUFFERSPROC,          glDeleteBuffers_,          "glDeleteBuffers");
    LOAD(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray_, "glEnableVertexAttribArray");
    LOAD(PFNGLVERTEXATTRIBPOINTERPROC,    glVertexAttribPointer_,    "glVertexAttribPointer");
    LOAD(PFNGLUSEPROGRAMPROC,             glUseProgram_,             "glUseProgram");
    LOAD(PFNGLGETUNIFORMLOCATIONPROC,     glGetUniformLocation_,     "glGetUniformLocation");
    LOAD(PFNGLUNIFORM1IPROC,              glUniform1i_,              "glUniform1i");
    LOAD(PFNGLUNIFORM1FPROC,              glUniform1f_,              "glUniform1f");
    LOAD(PFNGLUNIFORM2FPROC,              glUniform2f_,              "glUniform2f");
    LOAD(PFNGLACTIVETEXTUREPROC,          glActiveTexture_,          "glActiveTexture");
#undef LOAD
    entryPointsLoaded_ =
        glGenFramebuffers_ && glBindFramebuffer_ && glFramebufferTexture2D_ &&
        glCheckFramebufferStatus_ && glDeleteFramebuffers_ &&
        glGenVertexArrays_ && glBindVertexArray_ && glDeleteVertexArrays_ &&
        glGenBuffers_ && glBindBuffer_ && glBufferData_ && glDeleteBuffers_ &&
        glEnableVertexAttribArray_ && glVertexAttribPointer_ &&
        glUseProgram_ && glGetUniformLocation_ &&
        glUniform1i_ && glUniform1f_ && glUniform2f_ && glActiveTexture_;
    return entryPointsLoaded_;
}
} // namespace
#  define glGenFramebuffers        glGenFramebuffers_
#  define glBindFramebuffer        glBindFramebuffer_
#  define glFramebufferTexture2D   glFramebufferTexture2D_
#  define glCheckFramebufferStatus glCheckFramebufferStatus_
#  define glDeleteFramebuffers     glDeleteFramebuffers_
#  define glGenVertexArrays        glGenVertexArrays_
#  define glBindVertexArray        glBindVertexArray_
#  define glDeleteVertexArrays     glDeleteVertexArrays_
#  define glGenBuffers             glGenBuffers_
#  define glBindBuffer             glBindBuffer_
#  define glBufferData             glBufferData_
#  define glDeleteBuffers          glDeleteBuffers_
#  define glEnableVertexAttribArray glEnableVertexAttribArray_
#  define glVertexAttribPointer    glVertexAttribPointer_
#  define glUseProgram             glUseProgram_
#  define glGetUniformLocation     glGetUniformLocation_
#  define glUniform1i              glUniform1i_
#  define glUniform1f              glUniform1f_
#  define glUniform2f              glUniform2f_
#  define glActiveTexture          glActiveTexture_
#endif

namespace pom2 {

#if POM2_GL_ES || defined(__APPLE__)
namespace { [[maybe_unused]] bool loadEntryPoints() { return true; } }
#endif

namespace {

const char* kVertexShader = R"GLSL(
in vec2 aPos;
out vec2 vUv;
void main() {
    vUv = aPos * 0.5 + 0.5;
    gl_Position = vec4(aPos, 0.0, 1.0);
}
)GLSL";

// Effect-only fragment shader. Input is an already-decoded RGBA framebuffer
// (any colour pipeline); we apply the same post-effects the OE shader does,
// in the same order, so the look is consistent whichever path produced the
// pixels. Hue is applied here too (chroma rotation on RGB); only the genuine
// PAL delay line doesn't appear here; sharpness is a spatial unsharp mask.
const char* kFragmentShader = R"GLSL(
in vec2 vUv;
out vec4 fragColor;

uniform sampler2D uSrc;        // RGBA Apple II framebuffer
uniform sampler2D uPrev;       // previous output (persistence)
uniform vec2  uSrcSize;        // (width, height) of uSrc
uniform vec2  uOutSize;        // (width, height) of this pass output
uniform float uBrightness;
uniform float uContrast;
uniform float uSaturation;
uniform float uHue;            // -0.5..+0.5 → ±π/2 chroma rotation (hue·π)
uniform float uSharpness;      // 0.5 = neutral; >0.5 sharpen, <0.5 soften
uniform float uPersistence;
uniform float uScanlines;
uniform float uBarrel;
uniform int   uShadowMask;     // 0=off,1=triad,2=aperture grille,3=dot
uniform float uShadowStrength; // 0..1
uniform float uLuminanceGain;  // post-glass re-brighten, 1.0 = neutral
uniform float uCenterLighting; // vignette: 1.0 = flat (off), <1 darkens edges
uniform float uPhosphorGamma;  // CRT phosphor response γ: 1.0 = flat (off)
uniform sampler2D uBloomTex;   // blurred bright part of the picture
uniform float uBloom;          // 0 = off (uBloomTex is then not sampled)

// Catmull-Rom cubic weight (4 taps per axis). Used on an axis the CRT pass
// magnifies, so scanlines/mask sit on smooth colour instead of NEAREST blocks.
float cubicWeight(float x)
{
    x = abs(x);
    if (x < 1.0) return x * x * (1.5 * x - 2.5) + 1.0;
    if (x < 2.0) return x * (x * (-0.5 * x + 2.5) - 4.0) + 2.0;
    return 0.0;
}

// Weight of tap `i` on one axis, the taps starting at texel `t0`, for an
// output pixel centred at `c` (in texels on that axis): an exact coverage box
// `w` texels wide when `box`, else Catmull-Rom on the texel's centre — there
// t0 = floor(c - 0.5) - 1, so tap i sits i - 1 - fract(c - 0.5) away (written
// that way it rounds exactly as the 4x4 loop it replaced did).
float axisWeight(int i, float t0, float c, float w, bool box)
{
    float t = t0 + float(i);
    if (box) return max(0.0, min(c + 0.5 * w, t + 1.0) - max(c - 0.5 * w, t));
    return cubicWeight(float(i) - 1.0 - fract(c - 0.5));
}

// The resampler, one kernel per axis, chosen by that axis alone, and the
// whole 2-D sum taken in LIGHT.
//
// ── An axis that MINIFIES gets an exact box ──
// A reconstruction filter (Catmull-Rom, the sampler's bilinear) does not
// low-pass, and aliases as soon as one output pixel covers more than one
// source texel. Horizontally that happens on every 560-wide mode (DHGR,
// 80-col, Chat Mauve, the OE demod output) whenever the screen widget is
// narrower than 560 of the units the pass renders in — ImGui units, which
// are physical pixels except on a HiDPI screen under macOS or Wayland
// (points: half the physical resolution each way at 2x) and in the browser
// (CSS pixels); see CrtEffectStack::process in the header. MainWindow
// derives the target from the 280-dot geometry (`size.x = 280*s`), so
// magX = s/2 while magY = s. A flat
// 1-on/1-off 560-dot grid — which must present as a flat mid-grey — came out
// swinging the full 0..255 (307x230: min 0, max 255) and single-dot vertical
// detail dropped out. Vertically it happens on a CARD picture: the target
// height comes from 192 lines (every aspect mode keeps dstH >= 192), but the
// pass receives the card's own height (Videoterm and E-Z Color 216, VidHD
// 1000, UltraTerm up to 1024), so a window shorter than the picture minifies
// it — a 720x432 UltraTerm frame at 420x300 kept 0.13 to 0.72 output rows of
// a lone lit raster depending on its row (0.69 expected), and single-raster
// strokes vanished row by row. The box weights each texel by how much of it
// the output pixel covers and samples it at its CENTRE (with a bilinear
// sampler a tap between two texels would already be their encoded mean).
// Horizontally the box also serves up to a slight magnification
// (mag <= 1.25: it then covers one or two columns); vertically it starts
// below 1.0. The two kernels agree only AT 1.0, where Catmull-Rom on texel
// centres is the identity: above it the output rows drift across the source
// rows and Catmull-Rom keeps 1.00 to 1.14 of a lone row's light (its clipped
// negative lobes; at most 1.135, near a magnification of 1.09), against the
// box's exact 1.0 just below (computed from this shader's kernel for
// magnifications 1 to 3 and every row phase, 2026-12-05; it tends to 1.08
// above — not a display property).
//
// ── One choice for the whole frame ──
// The kernel and the box width come from uOutSize / uSrcSize, one value for
// the frame, so the barrel warp is not seen: its local scale (the derivative
// of `buv` in main) reaches about 1.08 inside the visible picture at the
// default 0.02 and 1.6 at the maximum 0.3 (computed from that formula).
// Horizontally that is harmless at the default (a frame that takes
// Catmull-Rom magnifies by more than 1.25 at the centre, so still by more
// than 1.15 at the edge); vertically a card picture shown less than ~8 %
// taller than its own height takes Catmull-Rom while its edges are slightly
// minified, and a strong barrel does the same on either axis. Choosing per
// fragment (fwidth(uv * uSrcSize)) was tried on 2026-12-05 and set aside:
// it moves the kernel switch INTO the picture, a curve across which a lone
// dot changes by the 6-12 % the two kernels differ at their switch
// (measured on this shader, DEV § Glass-pass rules). [F] Known limit;
// settled by: a kernel that has no switch (a footprint-wide filter that is
// the identity at 1.0 and Catmull-Rom-sharp above), then chosen per fragment.
//
// ── An axis that magnifies gets Catmull-Rom on texel centres ──
// Including the vertical axis while the horizontal one boxes. Until
// 2026-12-05 the box branch took each column's tap at uv.y — a column centre
// but not a row centre — so its vertical filter was the GPU's bilinear on
// ENCODED values while the cubic branch filtered in light: one lit row kept
// 0.60 of a source row's light at 349 px wide and 1.09 at 351 px (280-wide
// source), and at the default 2x window a 280-wide mode gave 1.09 rows, a
// 560-wide one 0.58 — toggling 80 columns halved every horizontal stroke.
//
// ── In light ──
// The texels one output pixel gathers add on a screen as light does, so each
// tap is raised to the display gamma before the sum and the mean brought back
// (2026-12-04). In encoded values a 1-on/1-off grid averaged to 128 — 22 % of
// the light of white, where the grid itself, seen at full size, gives 50 %
// (code 186). That was visible on a PAL //e line whose luminance carries the
// dot pattern (BurstMonitor.h kTrapOutStripeContrast): its colours are
// brighter and paler than the flat colour because of that very average, and a
// window narrower than 560 pixels lost the effect. With only the minifying
// branch in light, a striped line was at 50 % of white's light under 557
// pixels and 31-36 % above (bug hunt 2026-12-04, round 2): both kernels work
// in light. [B] W3C CSS Color 4 §10.2: half-light encodes to 188 in
// 8-bit sRGB versus 186 with this power law. At code 10, linear light is
// 0.00304 in sRGB versus 0.00080 here. [F] Actual host response is unmeasured.
vec3 sampleSrc(vec2 uv)
{
    uv = clamp(uv, 0.0, 1.0);
    vec2 mag2 = uOutSize / uSrcSize;
    const vec3 kGamma = vec3(2.2);

    // Taps per axis. A box w texels wide touches at most ceil(w) + 1 of them,
    // so 8 taps hold any w <= 7. The worst cases the window can ask for:
    // horizontally the UltraTerm's 1440 columns into the narrowest target,
    // Measured NTSC at its 192-line floor (192 x 1.225 = 235 px), w = 6.1;
    // vertically its 1024 rows into the 192-line floor of every aspect mode,
    // w = 5.3. A smaller target (a caller other than the window) has w
    // CLAMPED to 7: the box is then narrower than the output pixel and
    // aliases, but every tap it keeps is still weighted exactly and the light
    // it gathers still sums to one.
    const int kTaps = 8;
    bool boxX = mag2.x <= 1.25;
    bool boxY = mag2.y < 1.0;
    vec2 w  = min(1.0 / mag2, vec2(float(kTaps - 1)));   // texels per output pixel
    vec2 c  = uv * uSrcSize;
    vec2 t0 = vec2(boxX ? floor(c.x - 0.5 * w.x) : floor(c.x - 0.5) - 1.0,
                   boxY ? floor(c.y - 0.5 * w.y) : floor(c.y - 0.5) - 1.0);
    vec2 hc = 0.5 / uSrcSize;                          // half a texel

    // The horizontal weights once; a Catmull-Rom axis leaves taps 4..7 at 0.
    float wx[kTaps];
    float sx[kTaps];
    for (int i = 0; i < kTaps; ++i) {
        float t = t0.x + float(i);
        wx[i] = axisWeight(i, t0.x, c.x, w.x, boxX);
        sx[i] = clamp((t + 0.5) / uSrcSize.x, hc.x, 1.0 - hc.x);
    }
    vec3  acc  = vec3(0.0);
    float wsum = 0.0;
    for (int j = 0; j < kTaps; ++j) {
        float t  = t0.y + float(j);
        float wy = axisWeight(j, t0.y, c.y, w.y, boxY);
        if (wy == 0.0) continue;
        float y = clamp((t + 0.5) / uSrcSize.y, hc.y, 1.0 - hc.y);
        for (int i = 0; i < kTaps; ++i) {
            if (wx[i] == 0.0) continue;
            float k = wx[i] * wy;
            // Each tap is a texel centre, so the sampler adds nothing of its
            // own: the weights apply to light.
            acc  += k * pow(texture(uSrc, vec2(sx[i], y)).rgb, kGamma);
            wsum += k;
        }
    }
    // The cubic's negative lobes can undershoot: no light is less than none.
    return pow(max(acc / max(wsum, 1e-4), vec3(0.0)), 1.0 / kGamma);
}

void main()
{
    // ── Barrel distortion ─────────────────────────────────────────
    vec2 cuv = vUv * 2.0 - 1.0;
    float r2 = dot(cuv, cuv);
    vec2 buv = cuv * (1.0 + uBarrel * r2);
    vec2 uv  = buv * 0.5 + 0.5;
    // Soft, analytic-AA border: fade to black across one output pixel at the
    // warped edge instead of a hard 1-pixel cutoff (which goes jaggy under
    // curvature). edgeMask is 1 inside, ramps to 0 right at the border.
    vec2  edge     = min(uv, 1.0 - uv);
    vec2  edgeFw   = max(fwidth(uv), vec2(1e-4));
    float edgeMask = clamp(min(edge.x / edgeFw.x, edge.y / edgeFw.y), 0.0, 1.0);
    vec3 rgb = sampleSrc(uv);

    // ── Sharpness (unsharp mask / soften, centre-neutral at 0.5) ──
    // The source is already-decoded RGB (any pipeline), so the OE shader's
    // chroma-bandwidth notion of "sharpness" has no meaning here; instead we
    // give the same knob a spatial meaning that works on ANY framebuffer:
    // 0.5 = passthrough, >0.5 sharpens (unsharp mask against a 4-tap cross
    // blur), <0.5 softens (blends toward that blur). The OE path forces this
    // neutral (its demod stage already did the chroma-bandwidth sharpness).
#ifdef SHARPEN
    {
        float amt = (uSharpness - 0.5) * 2.0;   // -1 (soft) .. +1 (sharp)
        if (amt != 0.0) {
            vec2 t = 1.0 / uSrcSize;
            vec3 blur = (
                sampleSrc(uv + vec2(-t.x, 0.0)) +
                sampleSrc(uv + vec2( t.x, 0.0)) +
                sampleSrc(uv + vec2(0.0, -t.y)) +
                sampleSrc(uv + vec2(0.0,  t.y))) * 0.25;
            rgb = clamp(rgb + amt * (rgb - blur), 0.0, 1.0);
        }
    }
#endif

    // ── Hue rotation ──────────────────────────────────────────────
    // The source is already RGB (any colour pipeline), so we rotate the
    // chroma the same way the OE demod does: RGB→YUV (BT.601), spin U/V by
    // uHue·π, YUV→RGB with the OpenEmulator decoder matrix. Same convention
    // as NtscPostProcessor so the knob behaves identically across modes.
    if (uHue != 0.0) {
        float Y = dot(rgb, vec3( 0.299,    0.587,    0.114));
        float U = dot(rgb, vec3(-0.14713, -0.28886,  0.436));
        float V = dot(rgb, vec3( 0.615,   -0.51499, -0.10001));
        float a  = uHue * 3.14159265;
        float cs = cos(a), sn = sin(a);
        float Ur = U * cs - V * sn;
        float Vr = U * sn + V * cs;
        rgb = vec3(Y                 + 1.139883 * Vr,
                   Y - 0.394642 * Ur - 0.580622 * Vr,
                   Y + 2.032062 * Ur);
    }

    // ── Brightness / contrast / saturation ────────────────────────
    rgb = (rgb - 0.5) * uContrast + 0.5 + uBrightness;
    float luma = dot(rgb, vec3(0.299, 0.587, 0.114));
    rgb = mix(vec3(luma), rgb, clamp(uSaturation, 0.0, 4.0));
    rgb = clamp(rgb, 0.0, 1.0);

    // ── Phosphor response curve (CRT gamma) ───────────────────────
    // Per-channel power law on the beam intensity → emitted light, applied
    // before the spatial scanline/mask modulation (which attenuates the light
    // the phosphor already produced). γ = 1.0 is identity, so the default
    // leaves every existing golden untouched; γ > 1 deepens shadows.
    if (uPhosphorGamma != 1.0) {
        rgb = pow(max(rgb, vec3(0.0)), vec3(uPhosphorGamma));
    }

    // ── Scanlines (smooth beam, analytic anti-alias) ──────────────
    // Logical scanline coordinate: 2 units per source row. fwidth() is how
    // many scanline-units one OUTPUT pixel spans. Where the barrel warp
    // compresses the picture (the curved edges) that rises past ~1 and a
    // hard scanline pattern would alias into moiré, so we fade the
    // modulation out exactly there. The derivative is taken against the
    // pixels of THIS pass's target, which is the screen widget's size in
    // ImGui units (see CrtEffectStack::process in the header): one physical
    // pixel each on a standard-density screen and on Windows and X11 at any
    // scale, so there it is screen-pixel accurate; on a 2x screen under
    // macOS or Wayland each is 2x2 physical pixels and ImGui stretches the
    // result (in the browser the compositor stretches the whole canvas), so
    // at a 2x window (one source row = 2 target pixels, fwidth(outRow) = 1)
    // scanAA is 0 and the scanlines are gone, though the screen has the 4
    // physical pixels a row that would draw them.
    float outRow = uv.y * (uSrcSize.y * 2.0);
    float rowFw  = max(fwidth(outRow), 1e-4);
    float scanAA = clamp(1.0 - (rowFw - 0.5) / 0.5, 0.0, 1.0); // 1 crisp → 0 alias
    // MINUS, not plus. `outRow` is 2k+1 at the CENTRE of source row k and 2k
    // at the seam between rows, so `0.5 + 0.5*cos(pi*outRow)` put beam = 0 —
    // maximum darkening — through the middle of every scanline the Apple
    // actually drew, and beam = 1 on the empty gap between two rows. Single-row
    // HGR detail and the horizontal strokes of text glyphs were notched out
    // while the gaps were lit. Invisible at exactly 2x (fwidth(outRow) == 1
    // makes scanAA 0), which is why eyeballing never caught it.
    //
    // OpenEmulator's own glass shader is the oracle
    // (libemulation/src/libemulation-hal/OpenGLCanvas.cpp:128-129 @ 8288db41, fetched and quoted
    // 2026-11-01): `float scanline = sin(PI * textureSize.y * q.y);
    // c *= mix(1.0, scanline * scanline, scanlineLevel);`. sin^2(pi*H*y) is 1
    // at the row centre and 0 at the seams, and by the half-angle identity it
    // is exactly `0.5 - 0.5*cos(pi*outRow)` for POM2's outRow = y*2H —
    // verified equal to 1e-12 at rows 0, 1, 5 and 97.
    float beam   = 0.5 - 0.5 * cos(3.14159265 * outRow);       // period 2, smooth
    rgb *= 1.0 - uScanlines * (1.0 - beam) * scanAA;

    // ── Shadow mask (procedural, analytic anti-alias) ─────────────
    if (uShadowMask != 0 && uShadowStrength > 0.0) {
        // Mask pitch is a property of the GLASS, not of the signal: a real
        // tube's triads have a fixed pitch in millimetres whatever resolution
        // is fed to it. Deriving this coordinate from uSrcSize.x tied it to
        // the framebuffer instead, so the 280-wide modes (40-col text, 40-col
        // HGR, lo-res — Apple2Display's legacy `frame`) got a mask exactly
        // twice as coarse as the 560-wide ones (80-col, DHGR, Chat Mauve, and
        // the OE demod output, which is 560 too), and merely switching video
        // mode visibly changed the tube. Pin it to the 560-dot line at the
        // same 2-units-per-dot scale the scanline coordinate uses for rows —
        // the row axis never had the bug because uSrcSize.y is always the
        // Apple II's 192. The scanline count IS a signal property (192 real
        // beam sweeps); the mask is not, hence the asymmetry. 560 x 2 = 1120
        // leaves every 560-wide mode pixel-identical and only brings the
        // 280-wide ones onto the same glass.
        const float kMaskUnitsX = 1120.0;
        float oxBase = uv.x * kMaskUnitsX;
        // Triad period is 3 units; as one output pixel approaches a whole
        // triad the mask is undersampled and would moiré, so fade it to
        // neutral there. Keeps the mask crisp where the picture has room.
        // Derivative taken on the base coord (before the dot-mask vertical
        // stagger) so a row-boundary jump doesn't spike fwidth.
        float maskFw   = max(fwidth(oxBase), 1e-4);
        float maskAA   = clamp(1.0 - (maskFw - 1.0) / 2.0, 0.0, 1.0);
        float ox = oxBase;
        if (uShadowMask == 3) {
            ox += (mod(floor(outRow * 0.5), 2.0) < 1.0) ? 0.0 : 1.5;
        }
        float strength = uShadowStrength * maskAA;
        int phase = int(mod(floor(ox), 3.0));
        // Lottes dark/light triplet (lottes.glsl): the lit channel is boosted
        // to maskLight and the two off-channels dimmed to maskDark, so the
        // triad preserves average luminance instead of crushing 2/3 channels
        // to black (the old pure-primary mask over-saturated and darkened).
        const float maskDark = 0.5, maskLight = 1.5;
        vec3 mask = vec3(maskDark);
        if      (phase == 0) mask.r = maskLight;
        else if (phase == 1) mask.g = maskLight;
        else                 mask.b = maskLight;
        vec3 atten = mix(vec3(1.0), mask, strength);
        if (uShadowMask == 1 || uShadowMask == 3) {
            // Triad/dot also gap horizontally — dim one row in three, gently.
            float vrow = mod(floor(outRow), 3.0);
            if (vrow < 1.0) atten *= mix(1.0, 0.7, strength);
        }
        rgb *= atten;
    }

    // ── Bloom (halation) ──────────────────────────────────────────
    // Light scattered in the faceplate: added AFTER the scanlines and the
    // mask, because it is what fills the dark between them beside a lit dot.
    if (uBloom > 0.0) {
        rgb += texture(uBloomTex, clamp(uv, 0.0, 1.0)).rgb * uBloom;
    }

    // ── Center lighting / vignette (OpenEmulator order: after mask) ───
    // lighting = cuv·(1/cl − 1); rgb *= exp(−dot(lighting)). cl = 1.0 → 0 →
    // exp(0) = 1 (flat, the OE Apple II default); lower cl darkens the edges.
    {
        vec2 lighting = cuv * (1.0 / uCenterLighting - 1.0);
        rgb *= exp(-dot(lighting, lighting));
    }

    // ── Luminance gain (post-glass) ───────────────────────────────
    // Re-brighten what scanlines/mask dimmed (OpenEmulator's luminanceGain).
    rgb *= uLuminanceGain;

    rgb *= edgeMask;

    // ── Persistence (CRT phosphor decay) ──────────────────────────
    // Applied LAST, on the final glass-corrected colour, feeding back the
    // final colour. When persistence ran before the scanline/mask multiply
    // (and fed back the post-glass output) the trail was re-attenuated by
    // the glass every frame, crushing the afterglow to near-invisible.
    // Decaying the displayed colour instead gives a clean exponential
    // afterglow that the slider visibly controls in every mode.
    // The -0.5/256 floor (OpenEmulator, OpenGLCanvas.cpp:140 @ 8288db41) drags faint trails all the way to
    // black in finite time instead of lingering forever at the quantization
    // step. (Slider stays a per-frame retention factor — POM2's documented
    // punchy model — rather than OE's seconds time-constant.)
    vec3 prev = texture(uPrev, vUv).rgb;
    rgb = max(rgb, prev * clamp(uPersistence, 0.0, 0.98) - 0.5 / 256.0);

    fragColor = vec4(rgb, 1.0);
}
)GLSL";

// Analog RGB bandwidth pre-pass. Windowed-sinc low-pass, horizontal only,
// applied per channel on the SOURCE sample grid (see NtscParams::
// rgbBandwidthMHz for why the grid, not the screen, is the right place).
//
// h[k] = 2·fc · sinc(2·fc·k) · hann(k), fc in cycles/sample; 17 taps (N=8
// each side plus the centre). The caller only runs this pass when fc < 0.5,
// so the "cutoff above Nyquist" case costs nothing rather than being a
// numerically-transparent filter. Weights are normalised by their own sum, so
// a flat field stays exactly flat whatever fc and however the window truncates
// the kernel — no DC droop, no brightness step when the knob is dragged.
const char* kBandwidthFragmentShader = R"GLSL(
in vec2 vUv;
out vec4 fragColor;

uniform sampler2D uSrc;
uniform vec2  uSrcSize;
uniform float uCutoff;      // cycles/sample, 0 < uCutoff < 0.5

const int   kTaps = 8;
const float kPi   = 3.14159265;

void main()
{
    float texel = 1.0 / uSrcSize.x;
    float fc2   = 2.0 * uCutoff;

    // k = 0: sinc(0) = 1, hann(0) = 1.
    vec3  acc  = texture(uSrc, vUv).rgb * fc2;
    float wsum = fc2;

    for (int k = 1; k <= kTaps; ++k) {
        float x = fc2 * float(k);
        float h = fc2 * (sin(kPi * x) / (kPi * x))
                      * (0.5 + 0.5 * cos(kPi * float(k) / float(kTaps + 1)));
        // Clamp rather than trust the caller's wrap mode: a GL_REPEAT source
        // would fold the right edge of the line onto the left one.
        float dx = float(k) * texel;
        acc += (texture(uSrc, vec2(clamp(vUv.x - dx, 0.0, 1.0), vUv.y)).rgb +
                texture(uSrc, vec2(clamp(vUv.x + dx, 0.0, 1.0), vUv.y)).rgb) * h;
        wsum += 2.0 * h;
    }

    fragColor = vec4(acc / max(wsum, 1e-4), 1.0);
}
)GLSL";

// Bloom pre-pass: one program run twice. First with uThreshold >= 0 — the
// bright-pass folded into the horizontal Gaussian's taps, so the vertical leg
// blurs an already bright-passed picture and no pass is spent on the
// threshold alone — then with uThreshold < 0 for the vertical leg.
// [D] libretro glsl-shaders/bloom (hunterk, public domain) — revision not
//     recorded when it was ported: to be re-pinned. The knee and the folding
//     are Casso's (`bloom_h.hlsl` @ 2d899adf).
// The nine weights are no one's: they are row 12 of Pascal's triangle with
// its two outermost terms dropped — 924, 792, 495, 220, 66 over 4070.
const char* kBloomFragmentShader = R"GLSL(
in vec2 vUv;
out vec4 fragColor;

uniform sampler2D uSrc;
uniform vec2  uStep;        // uv step of one tap, along this pass's axis
uniform float uThreshold;   // >= 0: bright-pass the taps; < 0: plain blur

vec3 tap(vec2 uv)
{
    // Beyond the picture is the tube's black border: a tap whose texel centre
    // lies outside the picture brings no light, and a bilinear tap straddling
    // the edge reads what a black texel beyond it would give (`inside`, its
    // share of the edge texel), BEFORE the bright-pass, as a tap between two
    // texels inside the picture does. The weights are not renormalised — the
    // light that would come from beyond the edge is black.
    // Reading the clamped edge texel instead (CLAMP_TO_EDGE) gave every tap
    // off the picture the first or last column's light: a lone white column
    // at x = 0 had a halo 4.5 times the same column's mid-picture (measured
    // on this shader, 560 wide, radius 2, at 1120x768: 60 54 47 40 against
    // 13 13 12 12), and so did
    // every glyph stroke in text column 0 or 79 or the top or bottom row
    // (2026-12-05).
    vec2  size   = vec2(textureSize(uSrc, 0));
    vec2  q      = uv * size;                        // texel k's centre at k + 0.5
    vec2  in2    = clamp(min(q + 0.5, size + 0.5 - q), 0.0, 1.0);
    float inside = in2.x * in2.y;
    if (inside <= 0.0) return vec3(0.0);
    vec3 c = texture(uSrc, clamp(uv, 0.0, 1.0)).rgb * inside;
    if (uThreshold < 0.0) return c;
    // Only bright pixels scatter. A hard cut would band as content crosses
    // the threshold, so the low end is a quadratic knee.
    float knee = max(uThreshold * 0.5, 0.0001);
    float lum  = max(c.r, max(c.g, c.b));
    float soft = clamp(lum - uThreshold + knee, 0.0, 2.0 * knee);
    float over = max(soft * soft / (4.0 * knee), lum - uThreshold);
    return c * (over / max(lum, 0.0001));
}

// Weight of Gaussian tap k (k = -4..4; 0 outside).
float gaussW(float k)
{
    k = abs(k);
    if (k < 0.5) return 0.227027;
    if (k < 1.5) return 0.1945946;
    if (k < 2.5) return 0.1216216;
    if (k < 3.5) return 0.054054;
    if (k < 4.5) return 0.016216;
    return 0.0;
}

// The longest step, in texels, the wide path follows (see main).
const float kMaxStepTexels = 8.0;
const int   kMaxHalfTexels = 36;        // floor(4.5 * kMaxStepTexels + 0.5)

void main()
{
    // Texels of this pass's source between two taps, along its axis. The
    // fragments sit on the source's texel centres (the pass renders at its
    // size).
    float sRaw = length(uStep * vec2(textureSize(uSrc, 0)));

    // A step of at most one texel: nine bilinear taps, every texel reached.
    if (sRaw < 1.001) {
        vec3 acc = tap(vUv) * 0.227027;
        acc += (tap(vUv + uStep)       + tap(vUv - uStep))       * 0.1945946;
        acc += (tap(vUv + uStep * 2.0) + tap(vUv - uStep * 2.0)) * 0.1216216;
        acc += (tap(vUv + uStep * 3.0) + tap(vUv - uStep * 3.0)) * 0.054054;
        acc += (tap(vUv + uStep * 4.0) + tap(vUv - uStep * 4.0)) * 0.016216;
        fragColor = vec4(acc, 1.0);
        return;
    }

    // A longer step: each tap is a BOX as wide as the step, so the nine taps
    // tile [-4.5 s, 4.5 s] and every texel in it is counted, weighted by how
    // much of it each box covers and read at its centre (so the bright-pass
    // sees texels, not a mix of two). Nine point taps two or more texels
    // apart skipped the texels between them: the halo of a lone column came
    // out striped, or as separate ghost copies of the column (2026-12-05).
    // The boxes keep the taps' weights, so the halo's total light is
    // unchanged, and a step of exactly one texel gives the nine point taps
    // back. Past kMaxStepTexels the step is held there: the halo stops
    // widening, and the loop stays bounded at 2 x 36 + 1 texels. applyBloom
    // shrinks BOTH axes' steps by one factor before either reaches it, so
    // the halo stops widening round instead of growing on one axis only;
    // this min() is the shader's own guard. [F] 8 is a cost bound, not a
    // display property: it serves every source up to 560 x 8 / radius
    // texels wide (radius 6: 746, so the UltraTerm's 1440 columns and 1024
    // rows lose width past radius ~3). Settled by: the cost of 73 taps a
    // texel per pass (146 for the two) measured on the weakest GPU POM2
    // supports.
    float s    = min(sRaw, kMaxStepTexels);
    vec2  unit = uStep / sRaw;                       // uv of one texel, along the axis
    int   nHalf = int(floor(4.5 * s + 0.5));
    vec3  acc  = vec3(0.0);
    for (int i = 0; i <= 2 * kMaxHalfTexels; ++i) {
        int m = i - nHalf;
        if (m > nHalf) break;
        float a  = float(m) - 0.5;                   // texel m spans [a, b]
        float b  = float(m) + 0.5;
        float ka = floor(a / s + 0.5);               // the boxes over a and b
        float kb = floor(b / s + 0.5);
        float wt;
        if (ka == kb) {
            wt = gaussW(ka);
        } else {                                     // s > 1: two boxes at most
            float e = (ka + 0.5) * s;
            wt = gaussW(ka) * (e - a) + gaussW(kb) * (b - e);
        }
        acc += tap(vUv + unit * float(m)) * (wt / s);
    }
    fragColor = vec4(acc, 1.0);
}
)GLSL";

} // namespace

CrtEffectStack::CrtEffectStack() = default;
CrtEffectStack::~CrtEffectStack() { destroyGL(); }

int CrtEffectStack::clampTexDim(int v) const
{
    if (maxTexSize_ > 0 && v > maxTexSize_) return maxTexSize_;
    return v;
}

void CrtEffectStack::destroyGL()
{
    // Only touch GL if we ever reached it: initialize() bails before creating
    // anything when the entry points are missing, and a never-initialised
    // instance must not call into a driver that was never loaded.
    if (!initialized) return;
    if (fbo[0] || fbo[1])             glDeleteFramebuffers(2, fbo);
    if (outputTex[0] || outputTex[1]) glDeleteTextures(2, outputTex);
    if (bwFbo)     glDeleteFramebuffers(1, &bwFbo);
    if (bwTex)     glDeleteTextures(1, &bwTex);
    if (bloomFbo[0] || bloomFbo[1]) glDeleteFramebuffers(2, bloomFbo);
    if (bloomTex[0] || bloomTex[1]) glDeleteTextures(2, bloomTex);
    if (bloomProgram) pom2::deleteShaderProgram(bloomProgram);
    bloomFbo[0] = bloomFbo[1] = bloomTex[0] = bloomTex[1] = 0;
    bloomProgram = 0;
    if (vbo)       glDeleteBuffers(1, &vbo);
    if (vao)       glDeleteVertexArrays(1, &vao);
    if (bwProgram) pom2::deleteShaderProgram(bwProgram);
    for (unsigned int& p : glass_) { if (p) pom2::deleteShaderProgram(p); p = 0; }
    program = 0;
    fbo[0] = fbo[1] = 0;
    outputTex[0] = outputTex[1] = 0;
    bwFbo = bwTex = 0;
    vbo = vao = 0;
    bwProgram = program = 0;
    ready = false;
}

bool CrtEffectStack::initialize()
{
    if (initialized) return ready;
    initialized = true;

#if !POM2_GL_ES && !defined(__APPLE__)
    if (!loadEntryPoints()) {
        errorMsg = "GL 3.x entry points unavailable";
        return false;
    }
#endif

    {
        GLint mts = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &mts);
        maxTexSize_ = (mts > 0) ? static_cast<int>(mts) : 2048;
    }

    // Only what the default picture needs. The rest is built when its knob is
    // first used: a software renderer takes seconds over these shaders.
    if (!useGlass(false)) return false;

    const float verts[] = {
        -1.0f, -1.0f,  1.0f, -1.0f, -1.0f,  1.0f,
        -1.0f,  1.0f,  1.0f, -1.0f,  1.0f,  1.0f,
    };
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    glBindVertexArray(0);

    ready = true;
    pom2::log().debug("CRT", "Universal CRT effect stack ready");
    return true;
}

// The glass program with or without the sharpness taps, current on return.
// The taps repeat the 64-tap resampling four times, for a knob that is neutral
// by default. Measured on a 4-core Windows runner with no GPU (Mesa 26.3.1
// llvmpipe, 2027-01-01): the first draw took 12.3 s with them, 2.1 s without.
bool CrtEffectStack::useGlass(bool sharpen)
{
    if (program && sharpen == sharpen_) return true;
    unsigned int& slot = glass_[sharpen ? 1 : 0];
    if (!slot && !(sharpen && sharpenFailed_)) {
        const std::string body = std::string(sharpen ? "#define SHARPEN\n" : "") + kFragmentShader;
        slot = compileShaderProgram(kVertexShader, body.c_str(), &errorMsg);
    }
    if (!slot) {
        if (sharpen && !sharpenFailed_) {
            sharpenFailed_ = true;
            pom2::log().warn("CRT", "sharpness unavailable: " + errorMsg);
        }
        return false;
    }
    program  = slot;
    sharpen_ = sharpen;
    uSrc         = glGetUniformLocation(program, "uSrc");
    uPrevFrame   = glGetUniformLocation(program, "uPrev");
    uSrcSize     = glGetUniformLocation(program, "uSrcSize");
    uOutSize     = glGetUniformLocation(program, "uOutSize");
    uBrightness  = glGetUniformLocation(program, "uBrightness");
    uContrast    = glGetUniformLocation(program, "uContrast");
    uSaturation  = glGetUniformLocation(program, "uSaturation");
    uHue         = glGetUniformLocation(program, "uHue");
    uSharpness   = glGetUniformLocation(program, "uSharpness");
    uPersistence = glGetUniformLocation(program, "uPersistence");
    uScanlines   = glGetUniformLocation(program, "uScanlines");
    uBarrel      = glGetUniformLocation(program, "uBarrel");
    uShadowMask  = glGetUniformLocation(program, "uShadowMask");
    uShadowStr   = glGetUniformLocation(program, "uShadowStrength");
    uLuminanceGain = glGetUniformLocation(program, "uLuminanceGain");
    uCenterLighting = glGetUniformLocation(program, "uCenterLighting");
    uPhosphorGamma = glGetUniformLocation(program, "uPhosphorGamma");
    uBloomTex      = glGetUniformLocation(program, "uBloomTex");
    uBloom         = glGetUniformLocation(program, "uBloom");
    return true;
}

// Bandwidth pre-pass. Optional: if it fails to compile the stack stays
// usable and the knob simply does nothing (bwProgram == 0 disables it),
// rather than taking the whole glass pass down with it.
void CrtEffectStack::buildBandwidth()
{
    if (bwProgram || bwTried_) return;
    bwTried_ = true;
    std::string bwErr;
    bwProgram = compileShaderProgram(kVertexShader,
                                     kBandwidthFragmentShader, &bwErr);
    if (bwProgram) {
        uBwSrc     = glGetUniformLocation(bwProgram, "uSrc");
        uBwSrcSize = glGetUniformLocation(bwProgram, "uSrcSize");
        uBwCutoff  = glGetUniformLocation(bwProgram, "uCutoff");
    } else {
        pom2::log().warn("CRT",
            "analog-bandwidth pre-pass unavailable: " + bwErr);
    }
}

// Bloom pre-pass. Optional in the same way: without it the knob does
// nothing and the glass pass is what it was.
void CrtEffectStack::buildBloom()
{
    if (bloomProgram || bloomTried_) return;
    bloomTried_ = true;
    std::string blErr;
    bloomProgram = compileShaderProgram(kVertexShader, kBloomFragmentShader, &blErr);
    if (bloomProgram) {
        uBlSrc       = glGetUniformLocation(bloomProgram, "uSrc");
        uBlStep      = glGetUniformLocation(bloomProgram, "uStep");
        uBlThreshold = glGetUniformLocation(bloomProgram, "uThreshold");
    } else {
        pom2::log().warn("CRT", "bloom pre-pass unavailable: " + blErr);
    }
}

bool CrtEffectStack::createTextures(int w, int h)
{
    // w,h are the OUTPUT dimensions: the screen widget's size in ImGui units.
    // Rendering the effect pass at the widget's size, not the source's, is
    // what lets the scanline / shadow-mask patterns be sampled finely enough
    // to be analytically anti-aliased (fwidth in the shader) instead of
    // moiréing. ImGui draws the result 1:1 where its units are physical
    // pixels (a standard-density screen; Windows and X11 at any scale); on a
    // 2x screen under macOS (Retina) or Wayland they are points and ImGui
    // stretches it 2x each way, and in the browser they are CSS pixels and
    // the compositor stretches the whole canvas — see process() in the header.
    outW = clampTexDim(w);
    outH = clampTexDim(h);

    glGenFramebuffers(2, fbo);
    glGenTextures(2, outputTex);
    for (int i = 0; i < 2; ++i) {
        glBindTexture(GL_TEXTURE_2D, outputTex[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, outW, outH, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_2D, outputTex[i], 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            errorMsg = "FBO incomplete";
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glDeleteFramebuffers(2, fbo);
            glDeleteTextures(2, outputTex);
            fbo[0] = fbo[1] = 0;
            outputTex[0] = outputTex[1] = 0;
            return false;
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    firstFrame = true;
    return true;
}

// One MHz figure means a different fraction of Nyquist per video mode, as one
// physical cable behaves: the sample rate follows the picture (crtBandwidthCutoff).

unsigned int CrtEffectStack::applyBandwidth(unsigned int srcTex,
                                            int srcW, int srcH)
{
    if (params.rgbBandwidthMHz <= 0.0f || srcW <= 0) return 0;

    const float cutoff = crtBandwidthCutoff(params.rgbBandwidthMHz, srcW, srcDotHz_);
    // At or above Nyquist the filter is transparent: skip the pass entirely
    // instead of burning a draw on an identity. This is what makes a 5 MHz
    // cable a no-op on the 280-wide modes without a special case anywhere.
    if (cutoff >= 0.5f) return 0;
    buildBandwidth();
    if (bwProgram == 0) return 0;

    if (bwTex == 0 || srcW != bwW_ || srcH != bwH_) {
        if (bwTex == 0) {
            glGenTextures(1, &bwTex);
            glGenFramebuffers(1, &bwFbo);
        }
        glBindTexture(GL_TEXTURE_2D, bwTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, srcW, srcH, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glBindFramebuffer(GL_FRAMEBUFFER, bwFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_2D, bwTex, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            // Give the knob up, keep the glass pass: same graceful-degradation
            // rule as a failed compile above.
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glDeleteFramebuffers(1, &bwFbo);
            glDeleteTextures(1, &bwTex);
            // Delete the program too: zeroing the handle only made it
            // unreachable — the compiled program stayed resident in the
            // driver for the rest of the session.
            pom2::deleteShaderProgram(bwProgram);
            bwFbo = 0; bwTex = 0; bwProgram = 0;
            pom2::log().warn("CRT", "analog-bandwidth FBO incomplete — knob disabled");
            return 0;
        }
        bwW_ = srcW; bwH_ = srcH;
    }

    // Fragment centres of a srcW x srcH render land exactly on source texel
    // centres, and every tap is an integer texel away, so the caller's
    // NEAREST/LINEAR choice is irrelevant here — nothing to save and restore.
    glBindFramebuffer(GL_FRAMEBUFFER, bwFbo);
    glViewport(0, 0, srcW, srcH);
    glUseProgram(bwProgram);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, srcTex);
    if (uBwSrc      >= 0) glUniform1i(uBwSrc, 0);
    if (uBwSrcSize  >= 0) glUniform2f(uBwSrcSize, float(srcW), float(srcH));
    if (uBwCutoff   >= 0) glUniform1f(uBwCutoff, cutoff);
    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    return bwTex;
}

unsigned int CrtEffectStack::applyBloom(unsigned int srcTex, int srcW, int srcH)
{
    if (!(params.bloom > 0.0f) || srcW <= 0 || srcH <= 0 || outW <= 0 || outH <= 0) return 0;
    buildBloom();
    if (bloomProgram == 0) return 0;

    if (bloomTex[0] == 0 || srcW != bloomW_ || srcH != bloomH_) {
        if (bloomTex[0] == 0) {
            glGenTextures(2, bloomTex);
            glGenFramebuffers(2, bloomFbo);
        }
        bool complete = true;
        for (int i = 0; i < 2; ++i) {
            glBindTexture(GL_TEXTURE_2D, bloomTex[i]);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, srcW, srcH, 0,
                         GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glBindFramebuffer(GL_FRAMEBUFFER, bloomFbo[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                   GL_TEXTURE_2D, bloomTex[i], 0);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
                complete = false;
        }
        if (!complete) {
            // Same rule as the bandwidth pass: give the knob up, keep the glass.
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glDeleteFramebuffers(2, bloomFbo);
            glDeleteTextures(2, bloomTex);
            pom2::deleteShaderProgram(bloomProgram);
            bloomFbo[0] = bloomFbo[1] = bloomTex[0] = bloomTex[1] = 0;
            bloomProgram = 0;
            pom2::log().warn("CRT", "bloom FBO incomplete — knob disabled");
            return 0;
        }
        bloomW_ = srcW; bloomH_ = srcH;
    }

    // One tap = `bloomRadius` dots of the 560-dot line, whatever the source's
    // own width, and the same distance on the SCREEN down the picture — so
    // the halo is round and keeps its share of the picture at any window
    // size and in every video mode. In texels of the source that is
    // radius x srcW / 560 across (2 on a 560-wide mode at the default
    // radius 2) and radius x (outW / outH) x srcH / 560 down; the shader
    // turns a step longer than one texel into boxes that cover it.
    float stepX = params.bloomRadius / 560.0f;
    float stepY = stepX * float(outW) / float(outH);
    // The shader holds a step at 8 texels (kMaxStepTexels, [F] a cost bound:
    // see kBloomFragmentShader). Held per axis, the two axes stopped at
    // different radii and the halo became an ellipse: a 1440x216 picture
    // shown 4:3 reached 8 texels across at radius 3.1 and never down, so at
    // radius 6 the halo's RMS width was 8.4 px across against 15.8 px down
    // (measured on this shader, 2026-12-05). Both steps shrink by ONE factor
    // instead, so the halo stops widening round.
    {
        constexpr float kMaxStepTexels = 8.0f;   // the shader's own constant
        const float longest = std::max(stepX * float(srcW), stepY * float(srcH));
        if (longest > kMaxStepTexels) {
            const float k = kMaxStepTexels / longest;
            stepX *= k;
            stepY *= k;
        }
    }

    // A step under one texel puts the taps between texels: the source is
    // sampled bilinearly here whatever filter the caller left on it, and gets
    // that filter back.
    GLint prevMin = GL_NEAREST, prevMag = GL_NEAREST;
    glBindTexture(GL_TEXTURE_2D, srcTex);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &prevMin);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &prevMag);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glUseProgram(bloomProgram);
    glActiveTexture(GL_TEXTURE0);
    if (uBlSrc >= 0) glUniform1i(uBlSrc, 0);
    glViewport(0, 0, srcW, srcH);
    glBindVertexArray(vao);

    // Horizontal, bright-passed.
    glBindFramebuffer(GL_FRAMEBUFFER, bloomFbo[0]);
    glBindTexture(GL_TEXTURE_2D, srcTex);
    if (uBlStep      >= 0) glUniform2f(uBlStep, stepX, 0.0f);
    if (uBlThreshold >= 0) glUniform1f(uBlThreshold, std::clamp(params.bloomThreshold, 0.0f, 1.0f));
    glDrawArrays(GL_TRIANGLES, 0, 6);

    // Vertical.
    glBindFramebuffer(GL_FRAMEBUFFER, bloomFbo[1]);
    glBindTexture(GL_TEXTURE_2D, bloomTex[0]);
    if (uBlStep      >= 0) glUniform2f(uBlStep, 0.0f, stepY);
    if (uBlThreshold >= 0) glUniform1f(uBlThreshold, -1.0f);
    glDrawArrays(GL_TRIANGLES, 0, 6);

    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, srcTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, prevMin);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, prevMag);
    glBindTexture(GL_TEXTURE_2D, 0);
    return bloomTex[1];
}

unsigned int CrtEffectStack::process(unsigned int srcTex, int srcW, int srcH,
                                     int dstW, int dstH)
{
    if (!ready || srcTex == 0) return 0;

    dstW = std::max(1, dstW);
    dstH = std::max(1, dstH);

    // srcW/srcH are the LOGICAL source dimensions (drive uSrcSize, i.e. the
    // scanline/mask frequency tied to source rows); outW/outH are the output
    // FBO size = the on-screen target. They are now decoupled.
    // Save the caller's framebuffer BEFORE the allocate/resize block: that
    // block binds our own FBOs to check completeness and used to hand the
    // binding back as 0. On a resize frame (window drag, zoom, 80-col toggle)
    // — and on every early `return 0` inside it — the caller's render target
    // was silently swapped for the default framebuffer.
    int prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);

    if (outputTex[0] == 0) {
        if (!createTextures(dstW, dstH)) {
            pom2::log().warn("CRT",
                "cannot allocate the " + std::to_string(dstW) + "x" +
                std::to_string(dstH) + " glass-pass target (" + errorMsg +
                ") — effects disabled");
            ready = false;
            // createTextures() leaves the default framebuffer bound on its
            // failure path; hand the caller back the one it gave us.
            glBindFramebuffer(GL_FRAMEBUFFER, static_cast<unsigned int>(prevFbo));
            return 0;
        }
    } else if (clampTexDim(dstW) != outW || clampTexDim(dstH) != outH) {
        // Window/zoom changed (or 80-col toggled) — resize the ping-pong pair.
        // Clamped, and the completeness re-checked: a reallocation past
        // GL_MAX_TEXTURE_SIZE (a 5K display on a 4096-limited GPU) leaves the
        // attachment invalid, and the old code kept drawing into a broken FBO
        // — a black screen with nothing said anywhere.
        outW = clampTexDim(dstW); outH = clampTexDim(dstH);
        bool complete = true;
        for (int i = 0; i < 2; ++i) {
            glBindTexture(GL_TEXTURE_2D, outputTex[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, outW, outH, 0,
                         GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glBindFramebuffer(GL_FRAMEBUFFER, fbo[i]);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
                complete = false;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<unsigned int>(prevFbo));
        if (!complete) {
            errorMsg = "FBO incomplete after resize";
            pom2::log().warn("CRT",
                "resize to " + std::to_string(outW) + "x" + std::to_string(outH) +
                " left the FBO incomplete (GL_MAX_TEXTURE_SIZE " +
                std::to_string(maxTexSize_) + ") — glass pass disabled");
            ready = false;
            return 0;
        }
        firstFrame = true;
    }

    // Save the rest of the GL state so we don't disturb ImGui's render
    // (`prevFbo` was captured above, ahead of the resize path).
    int prevViewport[4] = {0};
    glGetIntegerv(GL_VIEWPORT, prevViewport);
    const GLboolean prevBlend = glIsEnabled(GL_BLEND);
    const GLboolean prevDepth = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean prevCull  = glIsEnabled(GL_CULL_FACE);

    const int writeIdx = pingPongIdx;
    const int readIdx  = 1 - pingPongIdx;
    pingPongIdx = readIdx;

    // ── Analog RGB bandwidth pre-pass ────────────────────────────────────
    // Band-limit on the source grid first, then everything below treats the
    // result as if it had always been the framebuffer. Returns 0 when the
    // knob is off or the cutoff sits above the mode's Nyquist, in which case
    // we simply keep the caller's texture.
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    unsigned int glassSrc = srcTex;
    if (const unsigned int filtered = applyBandwidth(srcTex, srcW, srcH))
        glassSrc = filtered;
    // The halo of the picture as the tube receives it (after the cable).
    const unsigned int bloomed = applyBloom(glassSrc, srcW, srcH);

    glBindFramebuffer(GL_FRAMEBUFFER, fbo[writeIdx]);
    glViewport(0, 0, outW, outH);

    // The UI uploads screenTexture / OE demod with GL_NEAREST for crisp 1:1
    // integer scaling when CRT is off. For the effect pass we temporarily
    // switch to LINEAR. sampleSrc() itself does not rely on it — every one of
    // its taps sits on a texel centre, where both filters return the texel
    // and the kernel weights are its own — and the filter is put back after
    // the draw.
    GLint prevMinFilter = GL_NEAREST;
    GLint prevMagFilter = GL_NEAREST;
    glBindTexture(GL_TEXTURE_2D, glassSrc);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &prevMinFilter);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &prevMagFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    (void)useGlass(params.sharpness != 0.5f);   // refused: the other variant draws
    glUseProgram(program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, glassSrc);
    glUniform1i(uSrc, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, firstFrame ? glassSrc : outputTex[readIdx]);
    glUniform1i(uPrevFrame, 1);
    // Unit 2 always holds SOMETHING valid (the source when bloom is off):
    // an unbound sampler is undefined on some GLES drivers even when the
    // branch that reads it is not taken.
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, bloomed ? bloomed : glassSrc);
    if (uBloomTex >= 0) glUniform1i(uBloomTex, 2);
    if (uBloom    >= 0) glUniform1f(uBloom, bloomed ? std::clamp(params.bloom, 0.0f, 1.0f) : 0.0f);

    if (uSrcSize     >= 0) glUniform2f(uSrcSize, float(srcW), float(srcH));
    if (uOutSize     >= 0) glUniform2f(uOutSize, float(outW), float(outH));
    if (uBrightness  >= 0) glUniform1f(uBrightness,  params.brightness);
    if (uContrast    >= 0) glUniform1f(uContrast,    params.contrast);
    if (uSaturation  >= 0) glUniform1f(uSaturation,  params.saturation);
    if (uHue         >= 0) glUniform1f(uHue,         params.hue);
    if (uSharpness   >= 0) glUniform1f(uSharpness,   params.sharpness);
    // Persistence needs a PREVIOUS OUTPUT to decay. On a firstFrame there is
    // none — outputTex[readIdx] was just allocated and holds undefined bytes —
    // so the bind above hands the shader `glassSrc` instead, and that is the
    // RAW source: un-warped, un-glassed, full brightness. `max(rgb, prev*p)`
    // then re-lights everything the glass pass darkened, most visibly the
    // black border OUTSIDE the barrel-warped picture (edgeMask = 0 there, yet
    // the corner came back at 0.4 x white = 102/255 at the shipped
    // persistence). One flash would be tolerable; a window drag makes EVERY
    // frame a firstFrame, so the halo is a permanent bright frame around the
    // tube for as long as the drag lasts. There is no history: switch the
    // blend off for exactly that frame — max(rgb, -0.5/256) == rgb.
    if (uPersistence >= 0)
        glUniform1f(uPersistence, firstFrame ? 0.0f
                                             : crtRetention(params.persistence,
                                                            dtSeconds_, refreshHz_));
    if (uScanlines   >= 0) glUniform1f(uScanlines,   params.scanlines);
    if (uBarrel      >= 0) glUniform1f(uBarrel,      params.barrel);
    if (uShadowMask  >= 0) glUniform1i(uShadowMask,  static_cast<int>(params.shadowMask));
    if (uShadowStr   >= 0) glUniform1f(uShadowStr,   params.shadowMaskStrength);
    if (uLuminanceGain >= 0) glUniform1f(uLuminanceGain, params.luminanceGain);
    if (uCenterLighting >= 0) glUniform1f(uCenterLighting, params.centerLighting);
    if (uPhosphorGamma >= 0) glUniform1f(uPhosphorGamma, params.phosphorGamma);

    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);

    // Restore the caller's NEAREST filter (integer-scale path without CRT).
    // glassSrc is our own bwTex when the bandwidth pass ran, and that one was
    // created LINEAR, so this is a no-op there rather than a wrong restore.
    glBindTexture(GL_TEXTURE_2D, glassSrc);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, prevMinFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, prevMagFilter);

    // Don't leave our private textures bound on any unit.
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);

    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<unsigned int>(prevFbo));
    glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
    if (prevBlend) glEnable(GL_BLEND);      else glDisable(GL_BLEND);
    if (prevDepth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (prevCull)  glEnable(GL_CULL_FACE);  else glDisable(GL_CULL_FACE);

    firstFrame = false;
    return outputTex[writeIdx];
}

} // namespace pom2
