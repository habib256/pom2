# POM2 graphics modes — deep comparison with the original sources

POM2 offers **ten hi-res render modes** (`Apple2Display::HiResMode`,
[`src/Apple2Display.h:84-130`](../src/Apple2Display.h)). Each mode is
ported from a reference emulator (MAME, AppleWin, OpenEmulator) or
models a hardware behaviour (Le Chat Mauve, monochrome phosphors).

For each mode, this document lists: the exact algorithm as implemented
in POM2, the original source with URL, the intentional deviations, the
pinned tests, and the capture of the intro screen produced by
`build/tests/render_total_replay_modes` (probes
`floppyemu/Total Replay v6.1.hdv`, then
`hdv/Total Replay II v1.0-alpha.4.hdv`; default 60 M instructions after
//e boot).

The capture inputs are user-provided media, not package contents. The probe
currently searches the two paths above and fails if neither exists; a source
checkout need not contain them. The PNGs below record that capture run, not
a fresh compatibility result for every later revision. Card-owned pictures
(Videoterm/VidHD) are separate from these motherboard render modes.

---

## Overview

| # | Mode | Original source | Type | Output | Pinned test | Image |
|---|---|---|---|---|---|---|
| 1 | `ColorNTSC` | MAME `apple2video.cpp` (PR #10773) | 7-bit LUT | 280×192 | `hgr_render_smoke`, `dhgr_render_smoke` | [↓](#1-colorntsc) |
| 2 | `ColorCompMedium` | MAME `apple2video.cpp` row 1 | 7-bit LUT | 280×192 | `dhgr_render_smoke` | [↓](#2-colorcompmedium) |
| 3 | `ColorComp4Bit` | MAME `apple2video.cpp` square filter | nibble→palette | 280×192 | `dhgr_render_smoke` | [↓](#3-colorcomp4bit) |
| 4 | `ChatMauveRGB` | AppleWin `RGBMonitor.cpp` (PR #837) + Péritel hardware | direct RGB | 560×192 | `le_chat_mauve_smoke`, `video7_parity_smoke` | [↓](#4-chatmauvergb) |
| 5 | `ColorCompositeOE` | OpenEmulator + apple2shader | GLSL shader | 560×192 | `oe_demod_gpu_cpu_parity`, `text_oecpu_crisp` | [↓](#5-colorcompositeoe) |
| 5b | `ColorCompositeOECpu` | OpenEmulator (same demod, on the CPU) | CPU demod → RGBA framebuffer | 560×192 | `oe_demod_gpu_cpu_parity`, `text_oecpu_crisp` | [↓](#5-colorcompositeoe) |
| 6 | `MonoWhite` | AppleWin VT_MONO_WHITE (empirical palette) | luminance | 560×192 graphics; 280/560×192 text | `display_persistence_smoke` | [↓](#6-monowhite) |
| 7 | `MonoGreen` | AppleWin VT_MONO_GREEN (P31 phosphor) | luminance×tint+decay | 560×192 graphics; 280/560×192 text | `display_persistence_smoke` | [↓](#7-monogreen) |
| 8 | `MonoAmber` | AppleWin VT_MONO_AMBER (long-persistence) | luminance×tint+decay 0.96 | 560×192 graphics; 280/560×192 text | `display_persistence_smoke` | [↓](#8-monoamber) |
| 9 | `ColorAppleWin` | AppleWin `NTSC.cpp` (Simms / Charlesworth) | LUT IIR 4-phase × 4096 | 560×192 | `applewin_ntsc_smoke` | [↓](#9-colorapplewin) |

Captures generated with:

```bash
cmake --build build --target render_total_replay_modes
./build/tests/render_total_replay_modes mode_captures   # default 60 M instructions
```

---

## 1. ColorNTSC

**Source**: MAME `apple2video.cpp` —
[`render_line_artifact_color()`](https://github.com/mamedev/mame/blob/master/src/mame/apple/apple2video.cpp)
introduced in [PR #10773 (benrg)](https://github.com/mamedev/mame/pull/10773),
refined by [PR #10792](https://github.com/mamedev/mame/pull/10792)
(128-entry table derived by symmetry) and
[PR #10835](https://github.com/mamedev/mame/pull/10835)
(`composite_color_mode` 0/1/2 extraction). Composite *color mode 0*.

**POM2 algorithm** ([`Apple2Display.cpp::renderHiRes`](../src/Apple2Display.cpp), `kArtifactColorLut` path):

1. Serialize each HGR scanline into 560 sub-pixels via `buildHgrWordRow`
   (`kBitDoubler[128]` doubles each bit; the MSB applies a half-dot
   shift handled in the stream).
2. Sliding 7-bit window (3 left-context bits + 1 center + 3 right)
   over the stream.
3. Index `kArtifactColorLut[0][w & 0x7F]` (128 entries copied verbatim
   from MAME, [`src/Apple2VideoDecode.h:64`](../src/Apple2VideoDecode.h)).
4. `rotl4b(lutEntry, absX)` extracts the 4-bit palette index for the
   current NTSC phase (4 phases every 4 dots).
5. `kLoResPalette[16]` (MAME's `apple2_palette[]`) yields the final RGB
   color (`Apple2Display::kLoResPalette`).
6. Downsample 560 → 280 by averaging pairs (the optical low-pass of a
   real CRT; otherwise the 14 MHz pattern aliases against the 7 MHz grid).

**Deviations vs MAME**:

| Deviation | Detail |
|---|---|
| Glow / bloom | None in MAME's `apple2video.cpp`. POM2's glow is part of the CRT glass pass (`CrtEffectStack`), on every display mode. |
| Lo-res borders | Lo-res and double lo-res are flat blocks in modes 1, 2 and 3 (the same as MAME with "Lores artifacts" off, its default). A composite monitor shows a fringe where two colours meet: 7 then 8 gives a violet border, and greys 5 and 10 are told apart by theirs ([B] Sather, *Understanding the Apple IIe* p. 8-28, page image). The OpenEmulator and AppleWin modes show it. |
| HGR left edge | On a `][` / `][+` a delayed first byte shows bit 6 of the last byte scanned in HBL ([B] Sather, *Understanding the Apple II* pp. 8-21, 8-22, page images; `Apple2Display::hblDot`). MAME starts every line from black. |
| MSB rev-0 mask | Single HGR with AN3 low (`state.dhgr`, 80COL off) masks bit 7 (`bit7Mask=0x7F`), so it looks as on a rev-0 board ([B] Sather, *Understanding the Apple IIe* p. 8-22 note 5, page image) — `Apple2Display.cpp::renderHiRes`. Same in MAME. |
| 7M LORES | LORES graphics with AN3 low and 80COL off: the lo-res pattern at HIRES40 speed, undelayed ([B] Sather, *Understanding the Apple IIe* p. 8-22) — `Apple2Display_LoRes7M.cpp`. Same in AppleWin. MAME @ e1479b7a knows the mode but does not draw it: `apple2video.cpp` `lores_update` keeps the 14 MHz words under a `// TODO: lo-res in 7M drawing here`. |

**Tests**: `hgr_render_smoke` (LUT corners, $7F→white, MSB shift),
`dhgr_render_smoke` (aux/main interleave, two distinct grays).

![ColorNTSC](img/total_replay_01_ColorNTSC.png)

---

## 2. ColorCompMedium

**Source**: MAME `apple2video.cpp`, *composite_color_mode = 1*. Row 1
of `kArtifactColorLut` — 4 of 128 entries differ from row 0 ($06, $30, $4F, $79),
biased toward "4n medium colors" that render 4-dot color runs
better but make 40-col text uglier.

**POM2 algorithm** ([`Apple2Display.cpp::renderHiRes`](../src/Apple2Display.cpp), `composite_color_mode = 1`):
identical to `ColorNTSC` except `lutRow = 1`.

**Deviations**: those of mode 1 (flat lo-res blocks among them).

**Tests**: no dedicated test — covered by `dhgr_render_smoke`.

![ColorCompMedium](img/total_replay_02_ColorCompMedium.png)

---

## 3. ColorComp4Bit

**Source**: MAME `apple2video.cpp`, *composite_color_mode = 2*. The
"square filter" variant: skip the 7-bit window and take each 4-dot
nibble directly as the palette index. Sharp edges, no inter-byte
fringing.

**POM2 algorithm** ([`Apple2Display.cpp::renderHiRes`](../src/Apple2Display.cpp),
`composite_color_mode = 2` branch, HGR + DHGR):

```
nibble = (window >> (kContextBits - 1)) & 0x0F   // kContextBits = 3
palette_idx = rotl4b(nibble | (nibble << 4), absX + is_80_column - 1)
pixel = kLoResPalette[palette_idx]               // is_80_column = 0 HGR, 1 DHGR
```

**Deviations**: lo-res is drawn as flat blocks, as in mode 1. HGR and DHGR: none. Literal port of MAME `rotl4(w & 0x0f,
x + is_80_column - 1)` (`apple2video.cpp:554-561 @ mame0289`). ⚠️ Fixed 2026-05:
the old formula (`window >> 3`, rotation `absX`) diverged from MAME on
~50 % of interior dots; verified bit-exact against a MAME oracle
(0/2.2 M dots) after a coupled fix of both the nibble origin **and** the
phase. See `docs/archive/video_parity_audit_2026-05-30.md` (history).

**Tests**: `dhgr_render_smoke` + the `*/4bit` hashes of `display_golden_hash`
(regenerated against the MAME-correct output → non-regression pin).

![ColorComp4Bit](img/total_replay_03_ColorComp4Bit.png)

---

## 4. ChatMauveRGB

**Source**: hardware card
**Le Chat Mauve / Video-7 AppleColor RGB** (Péritel, France).
Reference implementation: AppleWin `source/RGBMonitor.cpp`
[PR #837](https://github.com/AppleWin/AppleWin/pull/837)
(its "Feline" palette is a white-balanced video capture of a real card;
POM2 computes the Féline's own from its resistors). MAME variant: `apple2video.cpp:882-978 @ mame0289` (4 DHGR rgbmodes).

**POM2 algorithm** ([`LeChatMauveCard.h`](../src/LeChatMauveCard.h),
[`Apple2Display_ChatMauve.cpp::renderHiResChatMauve80`](../src/Apple2Display_ChatMauve.cpp) + table
`hgrPaletteIndex` ([`ChatMauvePalette.h`](../src/ChatMauvePalette.h)) for HGR, [`::renderDhgr`](../src/Apple2Display.cpp) for DHGR).

The card taps the pre-modulation digital stream at the slot connector:

- **HGR**: byte-by-byte decode of the 7-bit stream, **per pixel** (port
  of the AppleWin `RGBMonitor.cpp UpdateHiResRGBCell` algorithm, updated
  2026-06-10). Bit 7 = palette bank (NOT a half-dot delay, as on
  composite). Each pixel is judged against its **two neighbors**: only an
  isolated `010`/`101` pattern takes the color of its aligned pair
  (`hgrPaletteIndex[2][4]`); any other pattern is **black/white at full
  280 px resolution** (bit runs → sharp white). The earlier variant
  forced everything into pair blocks (1 color / 4 dots = 140 effective px
  → soft image, blurry text/outlines). Native 560-dot output via
  `renderHiResChatMauve80` (each pixel doubled into 2 dots). The Video-7 does
  not follow this rule: `renderHiResVideo7` ports MAME's `hgr_update` for an RGB
  monitor ([D], `artifact_color_lut[1]`, half-dot delay kept), which a film of
  the card supports ([plan § 3.1.2](chatmauve_plan.md)).
- **DHGR**: 4 sub-modes driven by the AN3 FIFO (soft-switches
  `$C00C/$C00D` data + `$C05E/$C05F` clock):
  - `BW560` — strict mono 560×192.
  - `Mixed` — per-byte MSB chooses color-cell vs bit-mapped mono.
  - `Chunky160` — each video byte (aux, then main) is two 4-bit codes, the
    low nibble on 4 dots then the high nibble on 3, across the full 560
    (US 4,631,692; low nibble first [A], an owner's report, *Apple Assembly Line* 1986-08; the 4 + 3 split is [F]).
  - `COL140` — the power-on mode of the Féline, //c adapter, Eve and RVB
    Graph (the Video-7 powers up in BW560); Ctrl-Reset does not change the
    latch. 4-dot block → nibble → `rotl4(n,1)` →
    `chatMauvePalette()` (the card's palette, with two distinct grays
    at indices 5 and 10 — the Chat Mauve "signature", where MAME collapses
    the two indices to a single neutral gray).
- **Colored fg/bg text** (`renderTextChatMauveFgBg` in
  [`Apple2Display.cpp`](../src/Apple2Display.cpp)): 40-col text only, on two
  models: the Video-7 (AN3 off, high nibble = foreground) and the Eve (TXT16 on,
  whatever AN3, high nibble = background); the Féline, the //c adapter and the
  RVB Graph have none. Char code from main RAM, colors from aux RAM. 7-bit glyph doubled into 14 dots. Port of MAME
  `apple2video.cpp:785-788 @ mame0289`.

**Deviations vs MAME**:

| Deviation | Detail |
|---|---|
| Indices 5 ≠ 10 | POM2 keeps the two distinct grays of the RGB cards, computed from the resistors of the Féline and the RVB Graph ([A] board photos, [B] FR 2 509 560 Fig. 5). MAME collapses both to `0xFF808080`. Intentional choice (the Chat Mauve signature). |
| Dragon Wars bit-7 toggle | `LeChatMauveCard::setInvertBit7()` (read back via `invertBit7()`) — inverts the DHGR Mixed mode's bit-7 selector for Dragon Wars, which sets it the opposite way. AppleWin has the same switch (`-rgb-card-invert-bit7`, its issue #633); MAME does not. |
| Native 560 output | `renderHiResChatMauve80` writes directly into `frame80`, rather than upscaling a 280×2 `frame`. Framebuffer fidelity gain (sharp screenshot), visually identical to the screen. |
| Per-pixel HGR decode (not on the Video-7) | POM2 follows AppleWin `UpdateHiResRGBCell` (010/101 pattern → color, otherwise full-resolution B/W), not the pair-based decode: restores the sharpness of the real RGB card on text and sprites. |

**Tests**: `le_chat_mauve_smoke` (FIFO clocking, COL140 vs BW560,
distinct palette indices 5 and 10, NTSC fallback without the card),
`video7_parity_smoke` (the 560 and 140 modes, plain HGR + fg/bg vs a MAME oracle; the 160 mode vs its patent),
`dhgr_render_smoke` (two grays).

![ChatMauveRGB](img/total_replay_04_ChatMauveRGB.png)

---

## 5. ColorCompositeOE

**Source**: **OpenEmulator** (Marc S. Ressl, GPL v3) — NTSC demod in a
GLSL fragment shader. WebGL port by Zellyn Hunter
([`apple2shader`](https://github.com/zellyn/apple2shader),
[Observable explainer](https://observablehq.com/@zellyn/apple-ii-ntsc-emulation-openemulator-explainer)).
POM2 **reimplements** the public NTSC spec (FCC §73.682) — no
OpenEmulator code copied, POM2 stays under its own license.

**POM2 algorithm** (fragment shader at
[`NtscPostProcessor.cpp:160-293`](../src/NtscPostProcessor.cpp)):

1. `Apple2Display::fillCompositeSignal` ([`Apple2Display.cpp`](../src/Apple2Display.cpp))
   serializes the current mode into 1-bit luminance at 14.318 MHz (560×192 R8).
   HGR/DHGR/40-col/80-col text/40-col lo-res all supported.
2. Upload the R8 texture.
3. Fragment shader, per fragment — **demodulation only**
   ([`NtscPostProcessor.cpp:135-153`](../src/NtscPostProcessor.cpp)):
   - 17 taps around the current column, for the AppleColor Composite Monitor
     IIe; the chroma kernels are OpenEmulator's (Dolph-Chebyshev 50 dB
     window × sinc).
   - Y: luma FIR at the 3.0 MHz of Apple's guide, zero at the fs/4 subcarrier.
   - U/V: OE chroma FIR (soft 0.6 MHz at Sharpness **0.5** = neutral, identical
     to the CPU path; the upper half of the slider blends toward a 2.0 MHz
     kernel); demod `sin/cos(π/2·((x+phaseOffset) & 3))` — **DHGR:
     `phaseOffset=1`** (MAME `rotl4(absX+1)`), HGR/text = 0.
   - PAL mode: the delay line, each line's U/V averaged with the previous line's.
   - Hue rotation in the U/V plane.
   - YUV → RGB (OpenEmulator decoder matrix).
4. Barrel geometry, brightness/contrast/saturation, phosphor persistence,
   scanlines and the shadow mask are **not** in this shader any more: they
   are the shared `CrtEffectStack` pass every colour mode goes through.
   The demod output is 1× (no scanline doubling).

**Deviations vs OpenEmulator**:

| Deviation | Detail |
|---|---|
| No comb filter | OE supports notch + comb (configurable). POM2 uses notch (consistent with the Apple II, which violates NTSC phase alternation). |
| Simplified persistence | OE models phosphor decay with configurable persistence + temporal ringing. POM2 applies a per-frame retention factor in the shared `CrtEffectStack` pass (on the final colour, with OE's −0.5/256 floor) — less physically faithful, faster. |
| Approximated PAL | OE simulates the reduced PAL chroma band. POM2 averages each line's chroma with the line before (delay line). |
| Lo-res supported in v2 | Initially OE-only, v2 adds lo-res signal generation via `(nibble >> (absX & 3)) & 1`. |
| Sharp text bypass | UX-only toggle: skip the shader in text mode for legibility (would otherwise lose authentic composite fringing). |

**Tests**: pinned by the ctests `oe_demod_gpu_cpu_parity` and
`text_oecpu_crisp` — the demod exists in three copies (GLSL, the CPU twin
`Apple2Display::renderCompositeOeCpu`, and the test's C++ re-simulation)
under the three-way PARITY CONTRACT stated at
[`NtscPostProcessor.cpp:155-159`](../src/NtscPostProcessor.cpp). The CPU
port in
[`tests/render_total_replay_modes.cpp`](../tests/render_total_replay_modes.cpp)
(`renderCompositeShader`, line 87) also serves as an offline oracle for the
captures.

![ColorCompositeOE](img/total_replay_05_ColorCompositeOE_shader.png)

---

## 6. MonoWhite

**Source**: AppleWin `VT_MONO_WHITE` (monitor reference). Exact RGB
provenance: empirical (visual measurement, no published CIE
chromaticity).

**POM2 algorithm** ([`Apple2Display.cpp::renderMonoGraphics`](../src/Apple2Display.cpp)):

1. Raw bit stream (no LUT, no artifact window).
2. Retain all 560 signal dots → luminance (0/255), including HGR's
   half-dot delay and GR's repeating four-bit patterns.
3. Persistence: `max(target, prev × decay)` with `decay = 0.0` (no
   afterglow for white — it's the neutral reference).
4. Phosphor tint RGB = `(255, 255, 255)` — multiplicative on luminance.

For green/amber graphics, decay follows emulated video frames, not host
repaints. Rendering the same paused frame applies no decay; advancing by
several frames uses `decay^delta`. The whole screen's history fades, also
where text is shown at that moment, and a clock that goes back (a rewind, a
session load) clears it. White always follows the current dots without
retaining history. Text uses the selected phosphor tint and writes no
history. These rules come from `decayPhosphor` and `textLitColor` in
[`Apple2Display.cpp`](../src/Apple2Display.cpp).

**Deviations**: none. Neutral reference.

**Tests**: `hgr_render_smoke` (HGR colour pairs and all 16 GR dot patterns),
`display_persistence_smoke` (decay=0 control case).

The monochrome screenshots below predate the 2026-10-12 correction and show
the former 280-pixel averaging. Monochrome graphics now use 560 dots;
full-screen text keeps its native 280/560 width.

![MonoWhite](img/total_replay_06_MonoWhite.png)

---

## 7. MonoGreen

**Source**: AppleWin `VT_MONO_GREEN`. The Apple Monitor II's tube is P31
([B] its User's Manual, Specifications A.5), whose chromaticity is CIE
x 0.287, y 0.521 ([B] Phosphor Technology Ltd's CRT phosphor table — about
#3DFF6F in sRGB) and which decays to 0.1 % in 32 ms ([B] Tektronix
070-1011-03 Table 3-1). POM2's tint (0x33, 0xFF, 0x33; x 0.301, y 0.578)
and decay are a chosen look, not P31: the "CIE x=0.280, y=0.595" an older
comment quoted had no source and lies outside sRGB.

**Algorithm**: identical to MonoWhite + green tint + `decay = 0.85` per
emulated video frame. The exponential factor has a half-life of about
4.3 frames before integer quantization; visible duration depends on intensity.

**Deviations**:

| Deviation | Detail |
|---|---|
| Empirical RGB tint | (0x33, 0xFF, 0x33) chosen visually (AppleWin variant); P31 itself is about #3DFF6F. Kept as the owner's look. |
| Decay = 0.85 | A look, not P31: 0.85 per frame reaches 0.1 % after 42.5 frames (~0.7 s at 60 Hz), where P31 does in 32 ms (about 0.03 per 60 Hz frame). |

**Tests**: `display_persistence_smoke`.

![MonoGreen](img/total_replay_07_MonoGreen.png)

---

## 8. MonoAmber

**Source**: AppleWin `VT_MONO_AMBER` (long-persistence amber,
Tektronix / Sanyo type). RGB tint `(0xFF, 0xB0, 0x00)` empirical. Decay 0.96
per emulated video frame gives an exponential half-life of about 17 frames
before integer quantization.

**Algorithm**: MonoWhite + amber tint + `decay = 0.96`. One native-dot
persistence buffer (`persistenceL80` 560×192), shared by HGR, GR, DHGR and DLGR.

**Deviations**:

| Deviation | Detail |
|---|---|
| Empirical tint | No formal reference. AppleWin variant reused. |
| Decay 0.96 | Exponential approximation of a multi-component reality. |

**Tests**: `display_persistence_smoke` — pin on the DHGR afterglow
(560-wide buffer).

![MonoAmber](img/total_replay_08_MonoAmber.png)

---

## 9. ColorAppleWin

**Source**: **AppleWin** `source/NTSC.cpp::initChromaPhaseTables`
(Sheldon Simms, Tom Charlesworth, Michael Pohoreski — GPL v2+).
(The file's header reads "William S Simms" and cites a kreativekorp.com page
and *Understanding the Apple II* pp. 3-11 as references.) POM2 does a **faithful port**
of AppleWin (grade [D], another emulator: parity with AppleWin, not a monitor
model): the algorithm, the IIR filter coefficients (`NTSC.cpp:151-170 @
d3c98bae`), the YIQ→RGB matrix and the white/black/gray special cases are
ported line-by-line, type for type, and cited in comments; the Monitor and TV
tables equal AppleWin's byte for byte (`applewin_ntsc_tables`). What is taken
and what is not: DEV.md § AppleWin NTSC, its pin table.

**POM2 algorithm** ([`AppleWinNtsc.cpp`](../src/AppleWinNtsc.cpp)):

1. **Pre-computation** at the first `ensureInitialized()`: tables of 4 phases ×
   4096 12-bit histories → RGBA8. For each entry:
   - Walk the 12 bits *oldest first*, **oversampled ×2**
     (`phi += 45°` per half-step = 90°/dot, 4× subcarrier alignment).
   - Three cascaded 2-pole IIR filters: `initFilterSignal` (input
     low-pass), `initFilterChroma` (**band-pass @ fs/4** — the inverted
     `x[0]` zero is what isolates the chroma), `initFilterLuma0/1` (luma
     low-pass).
   - Quadrature demodulation (cos→I, sin→Q, 1-pole smoothing `/8`).
   - YIQ → RGB FCC matrix. `y0` → Monitor table; `y1` (luma of
     *signal − chroma*, a comb) → Color-TV table; the newest bit and `y1`
     → AppleWin's two black-and-white tables.
2. **Render**: 12-bit **causal** shift register (`hist = ((hist<<1)
   | bit) & 0xFFF`), one lookup per dot of the 560-wide signal, placed as
   AppleWin places it: `out[x] = lut[(x + 2 + phase) & 3][hist12 ending at
   sample x + 2]` (AppleWin starts a filtered line two pixels early, so the
   luma lands on its dots). A column with no colour (the burst model's
   answer: killed lines, text) reads the black-and-white table instead.
3. **Three sub-modes** (`AppleWinNtsc::SubMode`):
   - `Monitor`: `y0` luma table, full artifacts, no line blend.
   - `Tv`: `y1` comb table + AppleWin's in-between line folded into one
     row per Apple line: 3/4 this line + 1/4 the previous line **of the
     same frame** (no history between frames).
   - `Idealized`: POM2's own (despite the name, NOT AppleWin's
     `VT_COLOR_IDEALIZED`, which is a palette-cell renderer) — Monitor luma
     + chroma boost ×1.6.

`CYCLESTART = 45°` aligns the hues to the MAME reference without
extra calibration.

**Fundamental differences with MAME / OpenEmulator**:

| Aspect | POM2 ColorAppleWin | POM2 ColorNTSC (MAME) | POM2 ColorCompositeOE (OE) |
|---|---|---|---|
| Approach | pre-computed 4-phase × 4096-hist LUT, 2-pole IIR (CPU) | static 128-entry 7-bit-window LUT (CPU) | 17-tap GPU shader demod |
| Frame cost | ~1 lookup/dot ≈ 0.3 ms | direct LUT lookup ≈ 0.3 ms | GPU pass ≈ 0.05 ms |
| Chroma separation | dedicated IIR band-pass @ fs/4 | implicit in the LUT | 17-tap Dolph-Chebyshev FIR (0.6 MHz chroma) |
| Typical colors | green / magenta / blue (≈ MAME) | magenta / cyan / green | magenta / cyan / blue |

**Historical note**: before 2026-05 this mode used a Gaussian
approximation (luma σ=1.5, chroma σ=3 + DC-removal, boost ×10) that let
the luma absorb the subcarrier and then canceled it via `signal − luma` —
hence the near-total absence of color in flat areas (only the
transitions were tinted). AppleWin's faithful IIR band-pass fixes the
defect.

**Tests**: `applewin_ntsc_smoke` —
[`tests/applewin_ntsc_smoke_test.cpp`](../tests/applewin_ntsc_smoke_test.cpp).
Pins on:
- LUT idempotence.
- All-black signal → all-black RGB; all-white → RGB > 200 (white-ringing).
- `$7F` repeated → near-neutral high luma, no color cast.
- **`$2A` full flat area → saturated chroma** (avgSat > 40) — anti-regression
  guard for the "almost no color" bug.
- Idealized `$01` → non-black color; the Tv in-between line is 1/4 of the
  line above.
- `renderFrame` iterates correctly over h scanlines.

`applewin_ntsc_tables` pins the tables (FNV-1a of each, equal to AppleWin's
own) and the placement (a lit run's 50 % points within half a dot of the dot
stream's, every sub-mode).

**Captures**:

![AppleWin Monitor](img/total_replay_09_ColorAppleWin_Monitor.png)
*Monitor sub-mode — IIR + 4-phase LUT, sharp scanlines*

![AppleWin TV](img/total_replay_10_ColorAppleWin_Tv.png)
*Historical capture helper: taken when the TV sub-mode still blended with the
previous frame (here a black buffer). It now blends with the line above in the
same frame and keeps no history.*

![AppleWin Idealized](img/total_replay_11_ColorAppleWin_Idealized.png)
*Idealized sub-mode — same 4-phase × 4096-history hue LUT as Monitor/Tv,
chroma ×1.6 (`AppleWinNtsc.cpp:116` `kIdealChromaBoost`, applied at `:255`), "modern flat panel" look*

---

## Cross-cutting comparisons

### Lo-res palettes used

POM2 exposes **distinct 16-color palettes** (the Eve, the //c adapter and the
Video-7 keep AppleWin's capture, `kChatMauveLoResPalette`):

| Index | `kLoResPalette` (NTSC/MAME) | `kChatMauveDacPalette` (Féline, RVB Graph) | Difference |
|---|---|---|---|
| 5 | `0xFF808080` (neutral gray) | `0xFF829891` | distinct! |
| 10 | `0xFF808080` (neutral gray — same as 5) | `0xFF7D676E` | distinct! |
| others | MAME `apple2_palette[]` | resistor network, two or three resistors a gun (four levels of red and of green, eight of blue) | similar |

Source: tables `kLoResPalette` ([`Apple2Display.cpp`](../src/Apple2Display.cpp))
and the Chat Mauve ones ([`ChatMauvePalette.h`](../src/ChatMauvePalette.h)).

### Half-dot delay (MSB)

All implementations must handle the half-pixel shift when bit 7 of an
HGR byte is set (74LS74 flip-flop in the hardware).

| Implementation | Handling |
|---|---|
| MAME | The dot word shifted by one, with the previous word's last bit carried in (`hgr_update` @ mame0289) — before the LUT, as POM2. |
| AppleWin | The same shift and carry on the bit stream, before the filters (`NTSC.cpp:1629-1631` @ d3c98bae). |
| OpenEmulator | Bitstream timing (the sample arrives 1/14 MHz later). |
| **POM2** | **Pre-stream** in `buildHgrWordRow` ([`src/Apple2VideoDecode.h:102`](../src/Apple2VideoDecode.h)): if MSB=1, shift word by 1 + carry from the last bit of the previous word. Consistent with MAME, applicable to all 4 color modes via the common stream. |

### Measured performance (single x86-64 core, Release -O3)

Historical approximate figures for one ARCHON frame on an i7, with HGR
input at 280×192. The original run did not record a reproducible revision,
CPU model or complete toolchain. Output dimensions and execution paths vary
by mode; these figures are not a current performance guarantee.

| Mode | CPU cost | Note |
|---|---|---|
| ColorNTSC | ~0.30 ms | direct 7-bit LUT |
| ColorCompMedium | ~0.30 ms | identical, row 1 |
| ColorComp4Bit | ~0.25 ms | square filter, faster |
| ChatMauveRGB | ~0.40 ms | native 560-dot |
| ColorCompositeOE (CPU) | ~25 ms | first-class mode `ColorCompositeOECpu` (`pom2_bench --mode oecpu`), no longer only an offline oracle |
| ColorCompositeOE (GPU) | ~0.05 ms | frag shader (negligible) |
| MonoWhite/Green/Amber | ~0.40 ms | persistence buffer |
| ColorAppleWin Monitor | ~0.50 ms | LUT lookup, placed 2 samples early |
| ColorAppleWin Tv | ~0.55 ms | + 3/4 + 1/4 line blend |
| ColorAppleWin Idealized | ~0.30 ms | same 4-phase × 4096-history hue LUT as Monitor with chroma ×1.6 — the figure dates from a mistaken "16-entry LUT" description; expect Monitor-class cost |

The recorded OE-CPU figure exceeds a 16.6 ms frame budget. It must not be
combined with the other rows into a claim that every CPU path sustains
60 FPS. For current measurements, use the reproducible recipes in
[PERFORMANCE.md](PERFORMANCE.md); no new timing run is claimed here.

---

## Appendix — sources

- MAME `apple2video.cpp`:
  - PR #10773 — sliding-window LUT https://github.com/mamedev/mame/pull/10773
  - PR #10792 — LUT symmetry https://github.com/mamedev/mame/pull/10792
  - PR #10835 — factoring https://github.com/mamedev/mame/pull/10835
  - PR #11595 — DHGR regression fix https://github.com/mamedev/mame/pull/11595
- AppleWin:
  - `source/RGBMonitor.cpp` (Chat Mauve / Video-7) https://github.com/AppleWin/AppleWin/blob/master/source/RGBMonitor.cpp
  - `source/NTSC.cpp` (composite simulation) https://github.com/AppleWin/AppleWin/blob/master/source/NTSC.cpp
  - PR #837 — RGB videocards https://github.com/AppleWin/AppleWin/pull/837
  - Issue #523 — DHGR mixed mode https://github.com/AppleWin/AppleWin/issues/523
- OpenEmulator:
  - Repo (archived) https://github.com/openemulator/openemulator
  - libemulation https://github.com/openemulator/libemulation
  - apple2shader port (Zellyn Hunter) https://github.com/zellyn/apple2shader
  - Explainer https://observablehq.com/@zellyn/apple-ii-ntsc-emulation-openemulator-explainer
- Hardware:
  - Sather *Understanding the Apple IIe* (Enhanced Edition)
  - Apple II Reference Manual §7 — composite signal generation
  - Apple IIe Auxiliary Memory Softswitches (PDF) https://www.apple.asimov.net/documentation/hardware/machines/APPLE%20IIe%20Auxiliary%20Memory%20Softswitches.pdf
- External articles:
  - Nerdly Pleasures — Apple II Composite Artifact Color http://nerdlypleasures.blogspot.com/2021/10/apple-ii-composite-artifact-color-ntsc.html
  - Apple II Colors (MROB) http://www.mrob.com/pub/xapple2/colors.html
  - Apple IIe Technical Note #3, Double High-Resolution Graphics https://mirrors.apple2.org.za/ground.icaen.uiowa.edu/Technotes/Tn/aiie/TN.AIIE.003

---

## Regenerate the gallery

```bash
cd build && cmake --build . --target render_total_replay_modes
cd ..
./build/tests/render_total_replay_modes mode_captures   # default 60 M instructions
for f in mode_captures/total_replay_*.ppm; do
  base="${f%.ppm}"
  if [[ "$base" == *shader* ]]; then
    convert "$f" -filter Box -resize 200% "${base}.png"
  else
    convert "$f" -filter Box -resize 400% "${base}.png"
  fi
done
cp mode_captures/*.png docs/img/
```

The default (60 M instructions) stops on the title splash of the probed
image. To target another moment, set `POM2_RENDER_INSTRS=N`. The old
cue-sheet (11M = Mr. Robot, 15M ≈ ARCHON, 17M = Pitfall II, 22M = HERO,
30M = Bruce Lee) was tied to the retired Total Replay v5.2 image and no
longer lands on those screens.
