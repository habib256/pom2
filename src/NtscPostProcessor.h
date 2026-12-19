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

// OpenEmulator-inspired NTSC composite simulation as a GLSL shader pass.
// Consumes a 560×192 R8 luminance signal produced by Apple2Display when
// hiResMode == ColorCompositeOE, demodulates Y/U/V from the 14.318 MHz
// subcarrier, low-pass filters chroma, applies the decoder's knobs (hue, the
// chroma sharpness, the PAL delay line) and renders into an RGBA texture
// that MainWindow hands to the glass pass (CrtEffectStack: brightness,
// contrast, saturation, persistence, scanlines, barrel, …) or draws as is.
//
// The algorithm is reimplemented from public NTSC spec (FCC/CCIR §73.682
// composite encoding), Linards Ticmanis' Apple II video timing notes,
// and Zellyn Hunter's openemulator-explainer notebook. No OpenEmulator /
// libemulation source is copied — POM2 is GPL-3.0-or-later.

#ifndef POM2_NTSC_POSTPROCESSOR_H
#define POM2_NTSC_POSTPROCESSOR_H

#include "NtscParams.h"

#include <cstdint>
#include <string>

namespace pom2 {

class NtscPostProcessor
{
public:
    NtscPostProcessor();
    ~NtscPostProcessor();
    NtscPostProcessor(const NtscPostProcessor&) = delete;
    NtscPostProcessor& operator=(const NtscPostProcessor&) = delete;

    // First-call setup. Compiles the shader and allocates a fullscreen-quad
    // VAO; the signal texture, the output texture and the FBO are allocated
    // by the first process(), which needs the signal's dimensions. Returns true on success;
    // on failure (shader compile error, GL entry points missing, …) the
    // postprocessor reports `available()` = false and process() becomes
    // a no-op so callers can fall through to the regular RGB path.
    // Must be called with a current GL context. Safe to call multiple
    // times — second and later calls are no-ops.
    bool initialize();

    bool available() const { return ready; }
    /// The shader was asked for and could not be built. NOT the same as
    /// `!available()`: it is built lazily, on the first frame the GPU path
    /// demodulates, so a session whose frames all went another way (a mono
    /// or LUT mode, frames routed to the CPU twin) has it neither ready nor
    /// failed — the CRT panel said "shader unavailable … fall back to the
    /// NTSC LUT" there, of a shader nobody had asked for (owner's report,
    /// 2026-12-05).
    bool failed() const { return initialized && !ready; }

    // Replace the live parameter set. Cheap (only writes a struct
    // copy); the new values take effect on the next process() call.
    void setParams(const NtscParams& p) { params = p; }
    const NtscParams& getParams() const { return params; }

    // The MACHINE's colour encoder, not a user knob: on a PAL //e the chroma
    // is re-encoded by its own circuit (PalColourEncoder.h), a 2x2 map on
    // U/V given as (uu, uv, vu, vv) — Apple2Display::palEncoderMatrix.
    // Off (the default) leaves the NTSC demod exactly as it was.
    void setPalEncoder(bool on, const float m[4])
    {
        palEnc_ = on;
        for (int i = 0; i < 4; ++i) palEncM_[i] = m[i];
    }

    // Run one frame of the NTSC simulation. `signal` points to a
    // signalWidth × signalHeight R8 buffer (typically 560×192 = the
    // Apple II's 4×-subcarrier sample grid). Returns the GL texture
    // name holding the RGBA output (the caller draws it via ImGui).
    // Returns 0 if the postprocessor isn't `available()`.
    unsigned int process(const uint8_t* signal,
                         int signalWidth, int signalHeight,
                         int phaseOffset = 0);

    // Dimensions of the texture returned by process(). Since the Phase-4
    // demod-only split these equal the signal dimensions (560×192) — the
    // scanline/upscale work moved to CrtEffectStack.
    int outputWidth () const { return outW; }
    int outputHeight() const { return outH; }

    // Diagnostics for the Settings panel.
    const std::string& lastError() const { return errorMsg; }

private:
    bool   ready         = false;
    bool   initialized   = false;
    std::string errorMsg;

    // GL objects (declared unsigned int to keep this header GL-include
    // free; the cpp casts as needed). Demod-only since Phase 4: a single
    // output texture (no persistence ping-pong — persistence moved to
    // CrtEffectStack downstream).
    unsigned int program   = 0;
    unsigned int signalTex = 0;
    unsigned int outputTex = 0;
    unsigned int fbo       = 0;
    unsigned int vao       = 0;
    unsigned int vbo       = 0;

    // Uniform locations resolved at link time. -1 if absent. Only the
    // colour-recovery knobs remain; the CRT-glass uniforms (brightness,
    // contrast, saturation, persistence, scanlines, barrel, shadow mask)
    // moved to CrtEffectStack.
    int uSignal     = -1;
    int uSignalSize = -1;
    int uHue        = -1;
    int uSharpness  = -1;
    int uPalMode    = -1;
    int uPhaseOffset = -1;
    int uPalEnc      = -1;
    int uPalEncU     = -1;
    int uPalEncV     = -1;
    bool  palEnc_      = false;
    float palEncM_[4]  = {1.0f, 0.0f, 0.0f, 1.0f};

    int outW    = 0;
    int outH    = 0;
    int signalW = 0;
    int signalH = 0;
    // GL_MAX_TEXTURE_SIZE, read once at initialize() — see clampTexDim().
    int maxTexSize_ = 0;

    NtscParams params{};

    bool createTextures(int signalW_, int signalH_);
    // A texture dimension this GL implementation can actually allocate.
    int  clampTexDim(int v) const
    {
        return (maxTexSize_ > 0 && v > maxTexSize_) ? maxTexSize_ : v;
    }
    void destroyGL();
};

} // namespace pom2

#endif // POM2_NTSC_POSTPROCESSOR_H
