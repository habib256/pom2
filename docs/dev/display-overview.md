# Display: renderer, modes, DHGR, DLGR, 80-column text

Answers: what `Apple2Display` draws, in which buffer, and the dot rules of each Apple video mode.

Files: `src/Apple2Display.cpp/.h`, `src/Apple2Display_Internal.h`, `src/Apple2Display_Beam.cpp`, `src/Apple2Display_LoRes7M.cpp`, `src/Apple2VideoDecode.h`, `src/MainWindow_Screen.cpp`

Related pages: [beam racing](display-beam-racing.md) ·
[switch columns](display-beam-columns.md) ·
[character ROMs](display-char-roms.md) · [Le Chat Mauve](display-chat-mauve.md) ·
[Videx Videoterm](card-videx-videoterm.md) · docs/dev/card-vidhd.md § VidHD card (Super Hi-Res) ·
docs/dev/display-composite-oe.md § Composite NTSC shader (`ColorCompositeOE`) ·
docs/dev/display-applewin-ntsc.md § AppleWin NTSC (`ColorAppleWin`).

## Contract

- Pure software renderer to RGBA; the UI uploads with `glTex(Sub)Image2D`.
- Picture size: 280×192; 560×192 in //e 80-column and double modes; 567 wide for
  a frame that mixes single-res and double-res lines
  ([why](display-beam-columns.md#altchar-and-80col)); or a card's own picture
  (720×216 Videoterm, 640×1000 VidHD Super Hi-Res).
- It reads the PUBLISHED frame: `Memory::getDisplayStateAtFrameStart()` plus that
  frame's soft-switch events. `getDisplayState()` serves only before the first
  published frame. Video RAM is read as the beam fetched it (video write log,
  `MemoryVideoLog.cpp`, through `BeamTimeRam`).

**Text flash**

| Machine | Clock | Source |
|---|---|---|
| //e | emulated frame count, `frame_number() & 0x10`: 16-frame half period at the machine's own 50/60 Hz | |
| ][ / ][+ | a 555 astable, 2.18 Hz by its parts, whatever the video standard (`Apple2Display::kFlash555HalfPeriod`) | [B] Apple's schematic. No ][+ was timed; an Apple-1 replica's 555 measured 19 % slower than its parts |

The II/II+ FLASH range blinks in antiphase with MAME's, and with POM2's own //e:
observed, not changed.

## The ten `HiResMode`

| Mode | What it does |
|---|---|
| `ColorNTSC` | 7-bit sliding artifact window → `kArtifactColorLut[2][128]` (verbatim MAME `apple2video.cpp:433-473 @ mame0289`) rotated by `rotl4b(absX)` → lo-res palette; 560 sub-pixels pair-averaged to 280 (MAME `composite_color_mode=0`) |
| `ColorCompMedium` (=1), `ColorComp4Bit` (=2) | the other two LUT modes; 4Bit has no artifact |
| `ChatMauveRGB` | only with a `LeChatMauveCard` |
| `ColorCompositeOE` | OpenEmulator-style NTSC simulation, GLSL shader |
| `ColorCompositeOECpu` | the same demodulation on the CPU into the RGBA framebuffer, no GLSL. Same knobs as the shader (hue / Sharpness / PAL / textSharp, mirrored via `setOeDemodParams`); pixel-identical, pinned by `oe_demod_gpu_cpu_parity` |
| `MonoWhite` / `MonoGreen` / `MonoAmber` | a phosphor history: max(lit, previous × decay). Green is a chosen look: the Monitor II's tube is P31, whose tint and 32 ms decay POM2 does not paint. Amber's tint and long afterglow are a chosen look too |
| `ColorAppleWin` | AppleWin-style IIR NTSC simulation, CPU LUT of 4 phases × 4096 entries |

Per-mode comparison with each origin source (algorithm provenance, deviations,
pinned tests, captures): [graphics_modes_comparison](../graphics_modes_comparison.md).

## DHGR (`eightyCol && hiRes && dhgr && !textMode`)

`renderDhgr` interleaves, per byte, aux (dots `c*14..+6`) with main (`+7..+13`)
into a 560-dot stream. Mixed = DHGR top 160 lines + 80-column text in the bottom
4 rows. Three colour paths:

- **`ColorNTSC`**, as MAME `apple2video.cpp`: 7-bit sliding window over 560 dots →
  `kArtifactColorLut[128]` → `rotl4b(value, absX+1)` → 4-bit lo-res palette, per
  pixel. The `+1` is MAME's `is_80_column=1` in `render_line_artifact_color`.
- **`ChatMauveRGB`**: the RGB card's clean decode, deliberately not MAME's.
  `renderDhgr` asks `chatMauve->dhgrMode()` and paints COL140 (4-dot cells, nibble
  rotl 1 → `kChatMauveLoResPalette`), BW560, the per-dot **mixed** mux, the
  Video-7's 160 chunky, or hands the Eve's COL280A/B / CP280 / blank to their own
  painters. Rules: [Le Chat Mauve](display-chat-mauve.md).
- **`Mono*`**: native 560-dot luminance × tint. HGR, GR, DHGR and DLGR share the
  560-wide phosphor history; HGR keeps the half-dot delay.

Pinned: `dhgr_render_smoke`, `video7_parity_smoke`, `chatmauve_dot_rules`,
`le_chat_mauve_smoke`, `dhgr_phase_signal`, `dlgr_render_smoke`, and the
`cm/<variant>/…` block of `display_golden_hash`.

## Edges of an HGR line

- **First dot, ][ / ][+.** A delayed first byte puts bit 6 of the last byte
  scanned in HBL on the screen (`hblDot`, `Apple2Display_Beam.cpp`, with the
  sources): an orange line at x = 279 draws a dark magenta one at x = 0, 64 lines
  lower. That byte belongs to another row: the write log places a store to it on
  both rows (`lastHblByte`), and a PAGE2 or HIRES access at hpos 24 is too late
  for it (`noteHblFetch`).
- **First dot, //e:** starts from black.
- The RGB cards' painters shift no dots and are left out.
- **Last dot of column 39** is cut on every machine; for a ][ the two Sather
  books disagree (same comment).

Pinned by `hgr_render_smoke` and `drol_pageflip_render`.

## DLGR (`eightyCol && !hiRes && dhgr && !textMode`)

`renderLoResDouble`: 80 cells, 560-wide `frame80`. Mixed = DLGR top 40 block-rows
+ 80-column text in the bottom 4 rows.

**The bit stream is raw; the rotation belongs to the colour path only.** MAME's
`lores_update<Double>` serialises

- `aux = (nib*0x111)&0x7f` → dot absX = `aNib[absX & 3]`
- `main = (nib*0x0880)&0x3f80` → dot absX = `mNib[(absX+1) & 3]`

then demodulates with `is_80_column = true`, the `+1` that turns `aNib[absX&3]`
into the block colour `rotl4(aNib,1)`. So:

- the mono painter and `fillCompositeSignal` emit the raw stream;
- the lo-res branch of `paintSignalBand` sets `signalPhaseOffset_` for DLGR, as
  the DHGR branch does;
- the RGB block painter applies the rotation: aux nibble `rotl4(NIBBLE(aux),1)`,
  main nibble as is.

**Trap:** baking `rotl4` into the stream puts the mono dots and the composite
signal one 560-dot column off MAME's.

Apple's video ROM holds the same patterns ([C] 342-0265-A, all bytes and columns
compared 2026-12-30; [B] Sather, *Understanding the Apple IIe*, p. 8-12).

Pinned by `dlgr_mame_phase` (signal and MonoWhite frame dot for dot against MAME's
builder, the phase term, the block colours), `dlgr_render_smoke`, and goldens
`iie/dlgr` + `iie/dlgrmixed` in `display_golden_hash`. Lo-res with AN3 low and
80COL off is another mode: [7M LORES](display-beam-columns.md#7m-lores).

## 80-column text

Aux RAM (cells 0, 2, …) interleaved with main (1, 3, …) into the 560-wide frame.
Mixed (HIRES + 80COL + MIXED): HGR top 20 rows doubled, 80-column rows 20..23
overlaid. ALTCHAR selects MouseText from a 4 KB //e character ROM; it is a no-op
against the built-in fallback font.

80-column TEXT under the CPU demodulators keeps phase 0 where MAME uses the
80-column term: observed, not changed. There is no colour oracle, as MAME renders
text monochrome.
