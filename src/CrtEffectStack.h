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

// Universal CRT effect stack. NtscPostProcessor only demodulates a 1-bit
// composite SIGNAL into RGB (ColorCompositeOE); this pass takes the RGBA
// output of ANY colour pipeline (that one, MAME LUT NTSC, Chat Mauve RGB card,
// monochrome phosphor, AppleWin) and applies the glass: barrel geometry,
// brightness/contrast/saturation, phosphor persistence, scanlines, shadow mask.
//
// pom2::NtscParams is shared with the OE demod path, so one "CRT Settings"
// panel drives both. Hue is applied here too. Sharpness is a spatial
// unsharp-mask/soften (centre-neutral at 0.5): the demod stage's
// chroma-bandwidth meaning has none on an RGB framebuffer. palMode, textSharp
// and mixedText are the renderer's and ignored here. Which knob acts on which
// display mode: CrtPanelPolicy.h.
//
// Opt-in: MainWindow routes the framebuffer through this only while the "CRT
// effects" switch (top of CRT Settings) is on. If the shader fails to compile
// or GL entry points are missing, the stack stays not ready and the caller
// presents the raw framebuffer unchanged.

#ifndef POM2_CRT_EFFECT_STACK_H
#define POM2_CRT_EFFECT_STACK_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

#include "NtscPostProcessor.h"   // pom2::NtscParams

namespace pom2 {

/// The glass pass's per-pass phosphor retention. `p` (NtscParams::persistence)
/// is what one EMULATED frame keeps of the previous one at the machine's own
/// refresh (60 Hz NTSC, 50 Hz PAL); the pass itself runs once per HOST present,
/// so it is raised to the frames of the machine this present spans,
/// `dtSeconds * refreshHz`. Without it the afterglow is 2-2.4x shorter on a
/// 120/144 Hz panel. Wall time, not the emulated frame index: a paused machine
/// still fades like a tube does (a frozen history keeps erased dots lit).
inline float crtRetention(float p, float dtSeconds, float refreshHz)
{
    if (!(p > 0.0f) || !(dtSeconds > 0.0f) || !(refreshHz > 0.0f)) return 0.0f;
    return std::pow(std::min(p, 0.98f), dtSeconds * refreshHz);
}

/// The cable's cutoff in cycles per sample of a picture `srcW` dots wide. An
/// Apple line is 560 dots at 14.31818 MHz, or `srcW` of them doubled or paired;
/// a card's picture has its own clock (`dotClockHz`, 0 = the Apple's).
inline float crtBandwidthCutoff(float mhz, int srcW, double dotClockHz)
{
    const double fs = dotClockHz > 0.0 ? dotClockHz / 1e6 : srcW * (14.31818 / 560.0);
    return static_cast<float>(mhz / fs);
}

class CrtEffectStack
{
public:
    CrtEffectStack();
    ~CrtEffectStack();
    CrtEffectStack(const CrtEffectStack&) = delete;
    CrtEffectStack& operator=(const CrtEffectStack&) = delete;

    // Compile the shader + allocate the fullscreen-quad VAO. Lazy texture/
    // FBO allocation happens on the first process() (we need the source
    // dimensions). Returns true on success; on any GL failure the stack
    // stays not ready and process() becomes a no-op (returns 0).
    bool initialize();

    void setParams(const NtscParams& p) { params = p; }
    /// The pass about to run is on host frame `frame` (ImGui's count). When
    /// the previous one ran earlier than the frame before, the persistence
    /// history is a stale picture (the screen was hidden behind another tab,
    /// or the CRT switch was off) that would flash back: it starts over.
    void notePassFrame(int frame)
    {
        if (lastPassFrame_ >= 0 && frame - lastPassFrame_ > 1) firstFrame = true;
        lastPassFrame_ = frame;
    }
    /// The next source's dot clock (crtBandwidthCutoff), 0 = the Apple's.
    void setSourceDotClock(double hz) { srcDotHz_ = hz; }
    /// Host time since the previous present, and the emulated machine's
    /// refresh rate (crtRetention). The defaults keep one pass = one frame.
    void setFramePacing(float dtSeconds, float refreshHz)
    {
        dtSeconds_ = std::clamp(dtSeconds, 0.0f, 0.1f);
        refreshHz_ = refreshHz;
    }

    // Apply the enabled effect layers to RGBA source texture `srcTex`
    // (logical size srcW × srcH — drives the scanline/mask frequency), and
    // render the result at the target size dstW × dstH. Rendering at the
    // target's size, not the source's, lets the scanline/mask patterns be
    // analytically anti-aliased (no barrel moiré). Returns a GL texture name
    // (dstW × dstH), or 0 when not ready.
    //
    // [F] Known limit, HiDPI: dstW/dstH are the screen widget's size in ImGui
    // units (MainWindow_Screen.cpp), from glfwGetWindowSize; the ratio to the
    // framebuffer is io.DisplayFramebufferScale (imgui_impl_glfw.cpp
    // ImGui_ImplGlfw_GetWindowSizeAndFramebufferScale @ b334d19b, the
    // imgui_pin.env commit; forced to 1 on X11). A unit is therefore:
    // - macOS (Retina) and Wayland at 2x: a POINT. The pass works at half the
    //   physical resolution on each axis and ImGui stretches the result 2x
    //   (scanAA and maskAA are judged against points too).
    // - Windows and X11 at 200 %: a physical pixel, the screen's resolution.
    // - The browser: a CSS pixel; the compositor stretches the canvas.
    // Kept on purpose on macOS and Wayland, the owner's call: the per-monitor
    // presets have no photograph or measurement behind them (CrtPresets.h)
    // and were set at this resolution, and physical pixels cost 4x the
    // fragments and change how finely the mask and the scanlines are drawn.
    // Settled by: the presets re-tuned against a render at
    // DisplayFramebufferScale, compared side by side on a 2x macOS screen (in
    // the browser the canvas would first have to be sized in device pixels).
    // See docs/dev/display-crt-glass.md § CRT glass pass (`CrtEffectStack`), "Glass-pass
    // rules".
    unsigned int process(unsigned int srcTex, int srcW, int srcH,
                         int dstW, int dstH);

    int outputWidth () const { return outW; }
    int outputHeight() const { return outH; }
    const std::string& lastError() const { return errorMsg; }

private:
    bool        ready       = false;
    bool        initialized = false;
    std::string errorMsg;

    unsigned int program      = 0;       ///< the current one of glass_
    unsigned int glass_[2]    = {0, 0};  ///< without, with the sharpness taps
    bool sharpen_ = false, sharpenFailed_ = false, bwTried_ = false, bloomTried_ = false;
    bool useGlass(bool sharpen);
    void buildBandwidth();
    void buildBloom();
    unsigned int outputTex[2] = {0, 0};   // ping-pong for persistence
    unsigned int fbo[2]       = {0, 0};
    unsigned int vao          = 0;
    unsigned int vbo          = 0;

    // Analog RGB bandwidth pre-pass (NtscParams::rgbBandwidthMHz). A separate
    // program rendering at SOURCE resolution: band-limiting is an operation on
    // the sample grid, not on the screen, so filtering here — before the glass
    // pass upscales — is both correct and cheap (560x192, once per frame).
    // Allocated lazily and only while the knob is non-zero.
    unsigned int bwProgram    = 0;
    unsigned int bwTex        = 0;
    unsigned int bwFbo        = 0;
    int          bwW_ = 0, bwH_ = 0;
    int          uBwSrc      = -1;
    int          uBwSrcSize  = -1;
    int          uBwCutoff   = -1;

    // Bloom pre-pass (NtscParams::bloom): bright-pass + horizontal Gaussian
    // into bloomTex[0], vertical Gaussian into bloomTex[1], both on the
    // source grid; the glass pass adds bloomTex[1]. Allocated lazily and only
    // while the knob is non-zero.
    unsigned int bloomProgram = 0;
    unsigned int bloomTex[2]  = {0, 0};
    unsigned int bloomFbo[2]  = {0, 0};
    int          bloomW_ = 0, bloomH_ = 0;
    int          uBlSrc = -1, uBlStep = -1, uBlThreshold = -1;
    int          uBloomTex = -1, uBloom = -1;

    int uSrc         = -1;
    int uPrevFrame   = -1;
    int uSrcSize     = -1;
    int uOutSize     = -1;
    int uBrightness  = -1;
    int uContrast    = -1;
    int uSaturation  = -1;
    int uHue         = -1;
    int uSharpness   = -1;
    int uPersistence = -1;
    int uScanlines   = -1;
    int uBarrel      = -1;
    int uShadowMask  = -1;
    int uShadowStr   = -1;
    int uLuminanceGain = -1;
    int uCenterLighting = -1;
    int uPhosphorGamma = -1;

    int  outW = 0, outH = 0;
    // GL_MAX_TEXTURE_SIZE, read once at initialize(). The glass pass renders
    // at the on-screen size, and that can exceed the limit on the small GPUs
    // POM2 targets (the Pi's V3D caps at 4096): an unclamped glTexImage2D
    // there fails with GL_INVALID_VALUE, the FBO goes incomplete and the
    // window goes black with nothing in the log.
    int  maxTexSize_ = 0;
    int  pingPongIdx = 0;
    bool firstFrame  = true;
    int  lastPassFrame_ = -1;   ///< notePassFrame

    NtscParams params{};
    double srcDotHz_ = 0.0;
    float dtSeconds_ = 1.0f / 60.0f;
    float refreshHz_ = 60.0f;

    bool createTextures(int w, int h);
    // w/h clamped to what this GL implementation can actually allocate.
    int  clampTexDim(int v) const;
    // Delete every GL object this stack owns. Called from the destructor: the
    // context is still current there (~MainWindow runs before glfwTerminate),
    // and a defaulted destructor would leak them all.
    void destroyGL();
    // Run the bandwidth pre-pass over `srcTex` (srcW x srcH). Returns the
    // filtered texture, or 0 when the filter is inactive / unavailable — in
    // which case the caller simply keeps using srcTex.
    unsigned int applyBandwidth(unsigned int srcTex, int srcW, int srcH);
    // Run the two bloom passes over `srcTex`. Returns the blurred bright
    // part, or 0 when bloom is off / unavailable.
    unsigned int applyBloom(unsigned int srcTex, int srcW, int srcH);
};

} // namespace pom2

#endif // POM2_CRT_EFFECT_STACK_H
