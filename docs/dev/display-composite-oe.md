# Composite NTSC shader (`ColorCompositeOE`)

How the two OpenEmulator-style modes demodulate the Apple II dot stream into colour, on the GPU and on the CPU.

Files: `src/NtscPostProcessor.h`, `src/NtscPostProcessor.cpp`, `src/Apple2Display_OeDemod.cpp`, `src/ScreenEffects.h`, `src/ScreenEffects.cpp`, `src/OpenGLShader.h`, `src/OpenGLShader.cpp`, `tools/oe_luma_kernel.py`

Related: [CRT glass pass](display-crt-glass.md) (everything after the demodulation), [CRT settings](display-crt-settings.md) (the knobs), [PAL //e encoder](display-pal-encoder.md).

## Contract

- `NtscPostProcessor` is **demod-only**. Barrel, persistence, scanlines, shadow
  mask, brightness, contrast and saturation belong to the shared
  `CrtEffectStack`, which OE chains into like every other mode.
- **The GPU demod phase must match `renderCompositeOeCpu()`**: the CPU path
  mirrors `lumaK` and the soft↔sharp chroma blend. Pinned by
  `oe_demod_gpu_cpu_parity`; see `docs/archive/oe_gpu_cpu_parity.md`
  (historical).
- The live hue / Sharpness / PAL / textSharp knobs reach the CPU path every frame
  through `Apple2Display::setOeDemodParams` (called by MainWindow). Without it
  the sliders are silently dead in OE-CPU mode and pop off on OE-GPU mixed
  frames, whose graphics band demodulates on the CPU.
- If shader compilation fails (driver too old, GLES2-only context…),
  `NtscPostProcessor::available()` returns false and POM2 silently falls back to
  the `ColorNTSC` LUT framebuffer: the menu entry stays usable but the picture is
  indistinguishable from `ColorNTSC`.

## The signal

Instead of decoding to RGB on the CPU, `Apple2Display::fillCompositeSignal()`
serialises the active video mode (HGR / DHGR / 40-col text / 80-col text / 40-col
lo-res / DLGR) into a 1-bit 14.318 MHz luminance waveform — 560 samples × 192
lines, one byte per sample (`signalBuf`). The demodulator recovers the 16 colours
by the spectral mechanism a real CRT uses (no palette lookup).

| Mode | How it is serialised |
|---|---|
| HGR | `buildBitStream()`, so the per-byte half-dot delay is preserved |
| Lo-res | `(nibble >> (absX & 3)) & 1` at every sample |
| DLGR | the raw aux nibble at `absX & 3` and the main nibble at `(absX+1) & 3`, like `renderLoResDouble` (MAME's word builder — docs/dev/display-overview.md § DLGR (`eightyCol && !hiRes && dhgr && !textMode`)) |

## The demodulation (`NtscPostProcessor.cpp` `kFragmentShader`)

`pom2::processScreen` (`ScreenEffects.cpp`, called by
`MainWindow::drawScreenImage()`) uploads `signalBuf` to an `R8` GL texture and
runs `NtscPostProcessor::process()`:

1. **17 taps per output fragment**, 9 symmetric coefficients a kernel, for the
   *AppleColor Composite Monitor IIe*:
   - **`lumaK`** (sum 1; `tools/oe_luma_kernel.py`) is −6 dB at 3.0 MHz, the
     "video bandwidth" of colour graphics in [B] Apple's guide for that monitor
     (030-2053-C, App. p. 11), and **zero at fs/4**, so no dot crawl. [F] Apple
     gives no dB criterion. OpenEmulator's own is 2.0 MHz ([D]): −3 dB at
     1.64 MHz, a softer picture.
   - **Chroma** (sum 2 = the ×2 demod gain) is **OpenEmulator's**: a
     Dolph-Chebyshev(50 dB) window × sinc lowpass, reproduced with libemulation's
     own realIDFT recipe (`OEVector::chebyshevWindow`/`lanczosWindow` +
     `OpenGLCanvas.cpp`), 0.6 MHz, Y'UV. The **Sharpness** knob blends this soft
     kernel ↔ a sharp 2.0 MHz one. At **0.5** (default) the soft kernel alone is
     used, on GPU and CPU (avoids hue-ringed edges at transitions while solid
     fills stay correct).
2. **Chroma** is recovered by multiplying each tap with
   `sin(π/2 · (x + phaseOffset))` and `cos(π/2 · (x + phaseOffset))` — Apple II's
   4× subcarrier alignment. **`phaseOffset = 1` in DHGR** (HGR/text = 0) so OE
   GPU/CPU and ColorAppleWin match MAME `rotl4b(lutEntry, absX+1)`.
3. On a PAL //e, the encoder's 2x2 map (`uPalEnc`, `uPalEncU`, `uPalEncV`).
4. Optional **PAL decoding** (CRT Settings ▸ "PAL decoding (delay line)"): each
   line's U/V averaged with the previous line's (the cancellation of hue errors
   at the cost of vertical chroma resolution). It does not flip the V sign on odd
   scanlines (docs/dev/video-colour-burst.md § Colour burst per scanline: the Apple's side and the pipelines).
   Off by default.
5. **Hue** rotates the U/V vector by `hue·π`, then YUV → RGB through
   OpenEmulator's decoder matrix. Trap: a YIQ matrix there turns blue orange.

## Sharp-text bypass

TEXT under composite is faithful to a real CRT but blurry. The `textSharp` knob
makes `pom2::screenRoute` (`ScreenEffects.h`, for
`MainWindow::drawScreenImage()`) skip the shader for the whole text screen and
draw the crisp RGB framebuffer instead (and the CPU twin skip its demod). CRT
Settings ▸ Signal ▸ "Crisp full-screen TEXT", shown on the two OpenEmulator modes
only; on by default. A frame that is not wholly TEXT is not concerned (MIXED:
"MIXED text").

## GL plumbing

`OpenGLShader.cpp` provides `compileShaderProgram()` and a lazy
`glfwGetProcAddress` table on Linux/Windows (macOS gets GL 3.x from
`<OpenGL/gl3.h>`, Emscripten from `<GLES3/gl3.h>`). The shader source is
single-pass:

| Platform | `#version` |
|---|---|
| macOS | 150 |
| Linux, Windows | the highest of 150 / 140 / 130 the driver accepts (the Raspberry Pi's desktop GL stops at 1.40) |
| `POM2_GL_ES` (WebGL2, a GLES Raspberry Pi build) | 300 es |

**Licence**: no OpenEmulator / libemulation code is copied — the implementation
is rewritten from the public NTSC spec (FCC/CCIR §73.682) and the
openemulator-explainer notebook by Zellyn Hunter (algorithm description only).
