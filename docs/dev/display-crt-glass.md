# CRT glass pass (`CrtEffectStack`)

What the shared CRT effect pass does to a picture, in which order, at which resolution, and the rules its resampler, mask, glow and bandwidth stages must keep.

Files: `src/CrtEffectStack.h`, `src/CrtEffectStack.cpp`, `src/MainWindow_Screen.cpp`, `src/ScreenEffects.h`, `src/ScreenEffects.cpp`, `libretro/shaders/shaders_slang/pom2/shaders/pom2-glass.slang`, `libretro/shaders/shaders_slang/pom2/shaders/pom2-bloom.inc`

Related: [CRT settings per monitor](display-crt-settings.md) (presets, keys, which knob acts where), [composite shader](display-composite-oe.md), docs/dev/video-colour-burst.md § Colour burst per scanline: the Apple's side and the pipelines ("The PAL luminance trap").

## Contract

- Applies the CRT glass on top of *any* RGBA framebuffer (MAME LUT, Chat Mauve,
  mono, AppleWin), gated by the "CRT effects" switch at the top of CRT Settings;
  it is the single effect implementation, and OE chains into it.
- **Order**: two pre-passes on the source grid (the cable bandwidth, then the
  glow's blur), then the fragment shader: barrel → sharpness → hue → BCS →
  phosphor curve → scanlines → shadow mask → glow → center-lighting (vignette) →
  luminance gain → edge-mask → persistence (ping-pong FBO, last so the afterglow
  isn't re-attenuated by the glass each frame). The
  scanline→mask→lighting→luminanceGain ordering matches OpenEmulator's display
  shader (`OpenGLCanvas.cpp:117-126`).
- **Output size**: `MainWindow::drawScreenImage()` computes the on-screen target
  size **up front** and passes it to `CrtEffectStack::process(src, srcW, srcH,
  dstW, dstH)`, which renders at that resolution. The source dims only drive the
  *scanline* frequency (`uSrcSize.y`); the mask frequency is fixed.
- **Without the CRT pass** (CRT effects off) the frame is drawn by a
  nearest-texel sampler and a narrow window still aliases it.
- **Built on demand.** Start-up builds the glass shader without the sharpness
  taps (`SHARPEN`, `useGlass`); that variant, the bandwidth pass and the bloom
  pass are built when their knob is first used. Why: a software renderer compiles
  at the first draw and takes 12.3 s over the full shader, 2.1 s over this one —
  the window "not responding" at a first launch in a virtual machine.
  `processScreen` logs each first use (`Display: first use`).
- **GL limits and teardown.** This pass and `NtscPostProcessor` clamp their FBOs
  to `GL_MAX_TEXTURE_SIZE` and re-check
  `glCheckFramebufferStatus(...) == GL_FRAMEBUFFER_COMPLETE` after a resize,
  logging the limit they hit: without it a 5K dock on a 4096-px driver (a
  Pi/V3D, typically) paints garbage in silence. `~CrtEffectStack` calls
  `destroyGL()`. `GL_UNPACK_ALIGNMENT` is
  context-global: restore it, ImGui must not find it at 1.
- **Graceful degradation**: a failed compile or an incomplete FBO in the
  bandwidth pre-pass deletes and zeroes `bwProgram` and logs, leaving the glass
  fully working with the knob inert — the pre-pass must never take the CRT stack
  down.
- **The voxel grid** is sized from its tap — under OE-GPU the demod output,
  always 560 wide — not from the framebuffer. `ScreenEffects.cpp` carries the
  decoded texture and its dimensions together. No pin: that file links into POM2
  alone.

## Stages

| Stage | Knob, default | Rule |
|---|---|---|
| Hue | `hue`, 0 | RGB→YUV BT.601, rotate U/V by `hue·π`, YUV→RGB, so the knob works on every mode. The OE demod already rotates hue: MainWindow passes `hue = 0` here on the OE path (no double spin) |
| Phosphor curve | `phosphorGamma`, 1.0 = identity; slider 0.6–2.6 | Per-channel `rgb = rgb^γ`, beam intensity → emitted light, after BCS and before the scanline/mask modulation (which attenuates the light the phosphor already produced). The *luminance* half of the phosphor model; `persistence` is the *temporal* half. γ > 1 deepens shadows, γ < 1 lifts them. Kept as `crt_<monitor>_phosphor_gamma` (the old global `ntsc_phosphor_gamma` is migrated once) |
| Scanlines | 0.25 | Smooth `cos` beam profile, two output rows per source row, faded out where it would alias (`scanAA`) |
| Shadow mask | Off; strength 0.5 when on | Procedural RGB stripes (`Triad` / `ApertureGrille` / `Dot`), no texture: `mod(floor(x), 3)` on the mask coordinate, so the cost is one branch + one vec3 multiply per pixel. `Dot` alternates triplet phase every other row for the quincunx look. Lottes dark/light triplet (off-channels → 0.5, lit channel → 1.5) so the triad preserves average luminance; a pure-primary `(1,0,0)` mask crushes 2/3 channels and over-darkens |
| Center lighting / vignette | `centerLighting`, 1.0 = flat (OE's Apple II default) | `lighting = cuv·(1/cl − 1); rgb *= exp(−dot(lighting))`, verbatim OpenEmulator. Lower darkens the edges |
| Luminance gain | `luminanceGain`, 1.0 | Re-brightens post-mask, mirroring OpenEmulator's stage — pairs with scanlines/mask |
| Persistence | 0.4 | `max(decoded, prev * decay)` with the previous output frame; details below |
| Barrel | 0.02, max 0.3 | Curls UVs at the edges; soft `fwidth`-based border |

- **Defaults are deliberately punchier than OpenEmulator** (`scanlines 0.25`,
  `persistence 0.4` vs OE's ~0.05/0): an intentional product choice, a visible
  CRT look out of the box. OE's 0.05 values remain available via the sliders.
- **Not ported (intentional)**: OpenEmulator and POM2 both run the glass in gamma
  space, so crt-lottes-style linear-light is a *beyond-OE* option, not a parity
  gap.

### Mask pitch is glass, not signal

The mask's horizontal coordinate is pinned to `kMaskUnitsX = 1120.0` (the 560-dot
line at 2 units/dot), *not* derived from `uSrcSize.x`. A real CRT's triad pitch is
fixed in millimetres whatever it is fed; since the triad period is a fixed 3
units, deriving it from the source would put half as many triads on screen in the
280-wide modes (legacy `frame`: 40-col text, 40-col HGR, lo-res) as in the
560-wide ones (`frame80`: 80-col, DHGR, Chat Mauve, OE demod), and flipping video
mode would change the tube.

The vertical axis deliberately keeps `uSrcSize.y * 2.0`: the scanline count **is**
a signal property (192 real beam sweeps). 560 rather than 280 is the reference so
that every 560-wide mode, both OE paths included, stays pixel-identical to a
source-derived pitch. Checked by `crt_barrel_view` (exit 3).

### Persistence

- The retention per pass is `persistence ^ (dt · refreshHz)` (`crtRetention`): the
  knob is what one 50/60 Hz machine frame keeps, the pass runs per host present.
  (Not OE's seconds time-constant.)
- On a `firstFrame` — every output resize, i.e. every frame of a window drag —
  the ping-pong history is undefined, so persistence is 0 on exactly that frame.
- A `−0.5/256` noise floor (OpenEmulator) lets faint trails decay fully to black
  instead of lingering at the quantization step.

### Anti-moiré

The barrel warps the UVs non-linearly; the scanline (period = 2 source rows) and
mask (period = 3 units) patterns are high-frequency, so where the warp compresses
the picture they would exceed the output Nyquist and alias. `fwidth()` of each
coordinate measures how many pattern-units one output pixel spans; as that nears
Nyquist the modulation fades smoothly to neutral. Rendering at the output size
(above) is the other half of the fix.

## Resampling (`sampleSrc`)

One kernel per axis, each chosen by that axis alone; the 2-D product is summed
**in light**: every tap sits on a texel centre and is raised to the screen's gamma
(2.2 [F]; settled by: the exact sRGB transfer curve, IEC 61966-2-1, in place of
the power law, or the host's reported colour space) before the sum, the mean
brought back after.

| Axis | Condition | Kernel |
|---|---|---|
| Horizontal, minified | `outW/srcW <= 1.25` | exact box: each texel weighted by how much of it the output pixel covers |
| Vertical, minified | `outH/srcH < 1` | exact box |
| Any other | | 4-tap Catmull-Rom, negative results clipped (no light is less than none) |

- **Why in light**: in encoded values a 1-on/1-off grid averages to code 128,
  22 % of white's light, where the grid seen at full size gives 50 % (code 186).
  A PAL //e line whose luminance carries the dot pattern (the PAL luminance trap)
  is brighter and paler *because* of that average; 80-column text and DHGR single
  dots would dim the same way.
- **Both axes must filter in light with taps on texel centres**: a box whose taps
  sit at the output row, between two source rows, gets the GPU's bilinear on
  encoded values and halves or swells a lone lit row at the kernel switch.
  Measured with such a box: one lit row kept 0.60 of a source row's light at
  349 px wide and 1.09 at 351 px; at the default 2x window a 280-wide mode kept
  1.09 and a 560-wide one 0.58, so toggling 80 columns halved every horizontal
  stroke.
- **Horizontal minification is the common case**: a 560-wide frame (DHGR, 80-col,
  Le Chat Mauve, the OE demod output) is minified whenever the screen widget is
  narrower than 560 ImGui units, because the target comes from the 280-dot
  geometry.
- **Vertical minification happens only on a card picture**: each of the four
  aspect modes (Square, Crt43, Integer, Measured; `MainWindow.h` `AspectMode`)
  keeps `dstH >= 192`, but the pass receives the card's own height (Videoterm and
  E-Z Color 216, VidHD 1000, UltraTerm up to 1024). Unfiltered, a lone lit raster
  of a 720x432 UltraTerm frame at 420x300 keeps 0.13 to 0.72 output rows of light
  depending on its row (0.69 expected).
- **Eight taps per axis** cover the worst the window asks for (1440 columns into
  235 px, Measured NTSC at its floor: 6.1 texels per pixel; 1024 rows into 192:
  5.3); a smaller target has the box clamped to 7 texels.
- With both axes magnifying past 1.25 the output is the plain 4x4 Catmull-Rom.
- The RetroArch slang port (`pom2-glass.slang`) carries the same resampler, code
  line for line.

### Known limits

- The kernels meet at their switches, where a lone row or column of light changes
  by up to 6-12 % (a box keeps exactly one source row's light, Catmull-Rom
  1.00-1.14 with its clipped lobes — at most 1.135, near a magnification of 1.09,
  computed from the kernel).
- [F] The kernel and the box width are chosen once per frame from
  `outSize / srcSize`, so the barrel warp is not seen: its local scale reaches
  about 1.08 inside the visible picture at the default 0.02 and 1.6 at the maximum
  0.3 (computed from the shader's barrel formula). At the default the horizontal
  choice stays right (a frame that takes Catmull-Rom still magnifies by more than
  1.15 at its edges), but a card picture shown less than ~8 % taller than its own
  height takes Catmull-Rom vertically while its edges are slightly minified, and a
  strong barrel does the same on either axis. A per-fragment footprint
  (`fwidth(uv * srcSize)`) was tried on 2026-12-05 and set aside because it moves
  the switch into the picture, as a curve. Settled by: a kernel with no switch,
  then chosen per fragment.

### What an ImGui unit is, per host

`MainWindow_Screen.cpp` hands the pass the widget's size, and ImGui's GLFW backend
takes `io.DisplaySize` from `glfwGetWindowSize`, the ratio to the framebuffer
being `DisplayFramebufferScale` (`imgui_impl_glfw.cpp` @ b334d19b).

| Host | A unit is | Consequence |
|---|---|---|
| Standard-density screen | a physical pixel | the result is blitted 1:1 |
| macOS (Retina), Wayland, 2x screen | a POINT | the pass renders at half the physical resolution each way and ImGui stretches it 2x. 80-column text is minified under 560 points (1120 physical pixels) and then stretched; at a 2x window `scanAA` reaches 0 — no scanlines — though the screen has 4 physical pixels a source row |
| Windows, X11 at 200 % | a physical pixel | POM2 sets no `GLFW_SCALE_TO_MONITOR`, the window is as large as its framebuffer, the UI is enlarged by `MainWindow::setDpiScale`: already rendered at the screen's resolution |
| Browser | a CSS pixel | the canvas's backing store is kept in CSS pixels (`main.cpp`), `DisplayFramebufferScale` is 1, and on a HiDPI screen the compositor stretches the whole canvas |

[F] Known limit on macOS and Wayland, kept on purpose: the presets have no
photograph or measurement behind them (`CrtPresets.h`) and were set at this
resolution, and rendering at physical pixels costs 4x the fragments and changes
how finely the mask and scanlines are drawn — the owner's decision. Settled by:
the presets re-tuned against a render at `DisplayFramebufferScale`, compared on a
2x macOS screen (in the browser that would change nothing: the canvas would first
have to be sized in device pixels).

## Glow (`bloom`, `bloomRadius`, `bloomThreshold`)

Off (0) in the colour monitors' presets, on in the monochrome ones
([values, grade F](display-crt-settings.md)). A **pre-pass** at source resolution:
the bright part of the picture is blurred by a separable 9-tap Gaussian and added
back in the glass shader after the shadow mask, so the halo is scattered light and
is not re-cut by the mask.

- **Threshold**: through a quadratic knee that starts at half of it, because a
  hard cut bands as content crosses it.
- **One program run twice**: the bright-pass is folded into the horizontal leg's
  taps, so no pass is spent on the threshold alone.
- **Radius** is in 560-dot columns per tap, and the vertical step is scaled by the
  output aspect, so the halo is round on the screen whatever the source grid and
  window. In source texels a tap is `radius x srcW / 560` across (2 on a 560-wide
  mode at the default radius 2) and several rows down a tall card picture.
- **A step longer than one texel makes each tap a box as wide as the step**: every
  texel under the nine boxes is read at its centre (so the bright-pass sees
  texels, not a mix of two) and weighted by how much of it each box covers; the
  taps' weights and the halo's total light are unchanged. Point taps that far
  apart leave the halo of a white column striped or as ghost copies of it —
  visible on 80-column text on the monochrome monitors. Output codes beside one
  white column, measured on this shader:

  | Case | Point taps | Boxes |
  |---|---|---|
  | 560 → 560, radius 2 | `0 25 0 16 0 7 0 2` | `13 12 10 8 6 3 2 1` |
  | 560 → 1120, radius 4 | `16 7 0 0 0 0 6 19 19 6` | `7 7 7 7 7 6 6 6 6 6 6 5 5 4 …` |
- **A step of one texel or less** is nine point taps. A 280-wide mode at radius 2
  sits on that boundary: its step is one texel across, and one texel down only
  when the window's rounded aspect is exactly 280:192 — Square at 281x192 makes it
  1.0036 texels, over the 1.001 switch, and the boxes run there; their weights
  differ from the nine taps' by 0.0044 in all (computed from the kernel), at most
  about one code on full white.
- **Beyond the picture's edge is black**: a tap whose texel centre lies off the
  picture brings no light, a bilinear tap straddling the edge only its share of
  the edge texel (before the bright-pass), and the weights are not renormalised.
  Trap: the textures are `CLAMP_TO_EDGE`, so an unguarded off-picture tap rereads
  the edge column or row and every glyph stroke there glows several times too much
  (a lone white column at x = 0, 560 wide, radius 2, 1120x768: `60 54 47 40`
  against `13 13 12 12` mid-picture, measured on this shader).
- **[F] The step is held at 8 texels**, a cost bound (2 x 36 + 1 = 73 taps per
  texel per pass, 146 for the two): past it — the UltraTerm's 1440 columns or 1024
  rows above radius ~3 — the halo stops widening. `applyBloom` shrinks BOTH steps
  by one factor before either reaches the cap, so it stops widening round: held
  per axis, a 1440x216 picture shown 4:3 reaches the cap across at radius 3.1 and
  never down, and at radius 6 has a halo 8.4 px wide (RMS of its light) across
  against 15.8 px down; with the common factor 8.4 and 8.5 at
  radii 3.2 to 6 (measured on this shader). Settled by: that cost measured on the
  weakest GPU POM2 supports. The slang port (`pom2-bloom.inc`) does the same.
- **At 0** the two passes are skipped and `uBloom` multiplies nothing — the
  picture is bit-identical to the feature being absent.
- **Sources**: [D] the shape is libretro's public-domain bloom (revision not
  recorded when it was ported: to be re-pinned), the knee and the folding Casso's
  (@ 2d899adf); the weights are row 12 of Pascal's triangle.

## Analog RGB bandwidth (`rgbBandwidthMHz`, 0 = off)

A **pre-pass** at source resolution, ahead of the glass: a 17-tap Hann-windowed
sinc low-pass, horizontal, per channel, on the framebuffer's own sample grid. It
models the video chain between machine and tube the way OpenEmulator models its
*connection* types. The motivating case is Le Chat Mauve, which has two connectors
(`docs/chatmauve_plan.md` § 3.7): a TTL RGB header (square dots — leave the knob at
0) and an analog Péritel socket where R/G/B each leave through a resistor ladder
and a trim pot, then a cable (~5-6 MHz).

- **Why the source grid, not the screen.** Band-limiting is an operation on the
  samples. A 560-wide `frame80` is clocked at 14.318 MHz, a 280-wide `frame` at
  7.16 MHz, so one MHz figure is a different fraction of Nyquist per mode — which
  is exactly how one cable behaves, and is why there is no per-mode knob. A card's
  own picture brings its crystal (`CardVideoSource::dotClockHz`: Videoterm
  17.43 MHz, UltraTerm 17.43 or 28.7595).
- Measured on the 560 grid (peak-to-peak out of 215):

  | cutoff | 7.16 MHz content (true 560-dot DHGR / COL280) | 3.58 MHz content (280-dot HGR doubled into `frame80`) |
  |---|---|---|
  | 3 MHz | 1 | 37 |
  | 4 MHz | 1 | 161 |
  | 5 MHz | 1 | 215 |
  | 7 MHz | 173 | 215 |

  So ~5 MHz softens a genuine 560-dot picture and leaves HGR alone; go to 3-4 MHz
  to soften HGR too. On the 280-wide buffer a 5 MHz cutoff is above Nyquist
  (3.58 MHz), `applyBandwidth` returns 0 and the pass is **skipped** outright.
- **Weights are normalised by their own sum**, so DC gain is exactly 1: a flat
  field keeps its level whatever the cutoff (checked — mean 180 → 180, span 0).
  Dragging the slider must not walk the brightness.
- **A windowed-sinc brickwall, deliberately**, not the 1st-order RC rolloff a real
  cable has: a knob that reaches "visibly soft" inside its range is more useful
  than a physically-shaped one that barely does anything, and the transition band
  of a 17-tap Hann is gentle enough to read as analog.

## Tests

All need a GL context and skip without one (`crt_glass_resample`: GL 3.2, exit
77); CI's `gl-software` job runs them on Xvfb + Mesa llvmpipe.

| Test | Pins |
|---|---|
| `crt_glass_resample` | Both minifying axes, one lit row across the horizontal switch and across 40/80 columns, a measured Catmull-Rom case; `firstFrame` and retention |
| — case 4 | Glow: lit beside a white block and falling to nothing, round, nothing under the knee, little inside it, identical at 0 |
| — case 4b | The halo of a lone column (three source widths and radii) and of a lone row of a 720x432 picture falls away with no rise |
| — case 4c | A line on either edge of the picture (columns on three paths, rows on two) glows as it does in the middle |
| — case 4d | Past the cap the halo of a 1440x216 picture is as wide down as across (radii 4 and 6) |
| `crt_glass_knobs` | Each of the seventeen knobs acts where the panel shows it ([table](display-crt-settings.md)) |
| `crt_barrel_view` | Mask pitch (exit 3), the RGB bandwidth pre-pass (exit 4). Renders a barrel + scanline + mask picture (optional PPM source) to `<probe dir>/crt_barrel_{on,off}.ppm` (`$POM2_PROBE_OUT`, else `$TMPDIR/pom2_probes`); the images carry no hash (the GL path is FP/driver-dependent), so they are eyeballed |
