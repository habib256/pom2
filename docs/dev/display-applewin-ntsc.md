# AppleWin NTSC (`ColorAppleWin`)

What POM2 takes from AppleWin's CPU-side NTSC simulation, what it deliberately does not, and where the decoder reads each dot.

Files: `src/AppleWinNtsc.h`, `src/AppleWinNtsc.cpp`, `src/Apple2Display_Burst.cpp` (`renderAppleWinFrame`)

Related: [composite shader](display-composite-oe.md) (the shared dot stream), docs/dev/video-colour-burst.md § Colour burst per scanline: the Apple's side and the pipelines, [`docs/graphics_modes_comparison.md`](../graphics_modes_comparison.md) (mode by mode against MAME / OpenEmulator / hardware).

## Contract

**Port** of AppleWin's composite simulation (`source/NTSC.cpp`, by Sheldon Simms /
Tom Charlesworth / Michael Pohoreski — GPL v2+): its table builder
`initChromaPhaseTables` and the part of its scanner that places a line and chooses
a table. AppleWin is another emulator — a **[D]** source: this mode is **parity
with AppleWin**, not evidence about what a real monitor shows. Citations are
inline in `src/AppleWinNtsc.cpp`.

It consumes the same 14.318 MHz luminance bitstream `fillCompositeSignal`
generates for `ColorCompositeOE`, through static tables built once at first use by
`AppleWinNtsc::ensureInitialized()`.

### Sub-modes (`Apple2Display::AppleWinSubMode`)

The desktop menus expose only TV, "AppleWin NTSC (TV line blur)"; the SDK and the
libretro core all three.

| Sub-mode | Is |
|---|---|
| **Monitor** | AppleWin's Color Monitor: `g_hueMonitor` (luma y0) |
| **TV** | AppleWin's Color TV: `g_hueColorTV` (comb luma y1) + a **3/4 + 1/4** blend with the previous Apple scanline **of this frame** — no history between frames: `AppleWinNtsc::renderFrame`'s `(3u*c + p + 2) >> 2`. AppleWin's `updateFramebufferTVDoubleScanline` writes the unblended colour to the Apple line and 50/50 with the previous Apple line to the one between, whose mean is exactly 3/4 + 1/4. It models the comb-filter blur of a consumer TV, not phosphor persistence (that is the CRT stack's own `persistence`) |
| **Idealized** | **POM2's own**, despite the name: NOT AppleWin's `VT_COLOR_IDEALIZED` (`Video.h:21`, a palette-cell renderer in `RGBMonitor.cpp`, never ported). Monitor luma with the chroma ×1.6 (the libretro core labels it "NTSC saturated colours (POM2)"). The enum, `DisplayMode::AppleWinIdealized` and the option value `applewin-idealized` keep the old name for compatibility |

## The tables

- For each (colour phase 0..3, 12-bit signal history): walk the 12 bits *oldest
  first*, **2× oversampled** (`phi += 45°` per half-step, 90° per dot — Apple II's
  4× subcarrier alignment), through three cascaded 2-pole IIR filters:
  `initFilterSignal` (input low-pass), `initFilterChroma` (band-pass @ fs/4 — the
  inverted-`x[0]` zero is what actually isolates chroma), `initFilterLuma0/1`
  (luma low-pass).
- Quadrature-demodulate chroma (cos→I, sin→Q, single-pole `/8` smoothing), then
  YIQ→RGB (FCC matrix). `y0` → Monitor table; `y1` (luma of *signal − chroma*, a
  comb) → Color-TV table; the newest bit and `y1` → AppleWin's two black-and-white
  tables.
- **Trap**: the dedicated band-pass is needed. A luma window too narrow to notch
  the subcarrier absorbs it, and `signal − luma` then cancels chroma inside steady
  fills: only edge fringes keep colour.
- **The arithmetic is AppleWin's type for type** (float literals for pi, the
  angles, the coefficients and the YIQ matrix; double filters; a float clamp and
  ×255), and `AppleWinNtsc.cpp` is built with no fused multiply-add: the Monitor
  and TV tables equal AppleWin's byte for byte, pinned by `applewin_ntsc_tables`
  (an FNV-1a of each). A double pi puts 1182 Monitor and 1591 TV entries 1/255 off.
- `rebuildForPhase()` adds an offset to `CYCLESTART` for the render tool's sweep.

## Placement and colour per column

- Runtime is a causal 12-bit shift register + one LUT lookup per dot
  (`getScanlineColor`, `NTSC.cpp:395-399`), placed as AppleWin places it: output
  dot `x` reads the history ending at sample `x + 2` (`AppleWinNtsc::kLead`), so a
  lit run's 50 % points land within half a dot of the dot stream's (measured:
  Monitor and the saturated mode 0.37 dot early, TV 0.1; without the lead 1.6 and
  1.9 dots late).
- **A byte column with no colour** reads the black-and-white table, inside the
  decoder, so the TV line blend carries it: Monitor and the saturated mode the raw
  dot (unshifted, as AppleWin's black-and-white Monitor lines are), TV the soft
  `y1` luma (shifted like its colour). Which columns is the burst model's answer
  (`Apple2Display::renderAppleWinFrame`, `Apple2Display_Burst.cpp`):
  - a line the NTSC killer cut;
  - a PAL //e's text columns (its latch) and its killed columns whose dots reach
    the monitor;
  - the MIXED band when it is not coloured (the "MIXED text" choice, a PAL //e);
  - every column of a full-screen TEXT frame in the TV sub-mode.
- A frame that shows any graphics is decoded whatever its last switch; full-screen
  TEXT in Monitor and the saturated mode stays the painters' crisp picture.
- **On top, POM2's own monitor model** where it belongs: the PAL //e chroma
  scaling, trap-out stripes and cross-colour (`paintPendingBurst`), a card's text
  colours (a VidHD's `$C022`: the text columns then read the raw dot and are
  tinted; a full-screen TEXT frame and a MIXED band under a tint stay the
  painters').

## Pin table

AppleWin is cited at **`d3c98bae`** (master, 2026-11-29; `NTSC.cpp` unchanged since
`3e8054b462`); every `NTSC.cpp:line` on this page is at that commit. Three older
revisions are cited elsewhere in POM2 and were checked against it on 2026-12-05:

- **`0aee064a`** (`BurstMonitor.h`) and **`7fd7fd7c`** (the Le Chat Mauve files,
  `Apple2Display.cpp`'s RGB painters): `NTSC.cpp` and `RGBMonitor.cpp` are
  byte-identical to `d3c98bae`'s;
- **`98b72658`** (v1.29.15.0): `updateScreenDoubleLores40`
  (`Apple2Display_LoRes7M.cpp`, `Apple2VideoDecode.h`) is identical
  (`NTSC.cpp:1415-1447` at `d3c98bae`) and `UpdateDHiResCellRGB`
  (`RGBMonitor.cpp:749` at `d3c98bae`) differs only in type names and the alpha of
  its black.

| AppleWin @ d3c98bae | Taken? |
|---|---|
| Tables: `initChromaPhaseTables` `NTSC.cpp:919-1080`, filters `:1111-1162`, constants `:58-68`, `:151-170`, `clampZeroOne` `:374-379`, black-and-white `:957-967` | **Taken**, type for type — byte-identical (`applewin_ntsc_tables`) |
| `NTSC_REMOVE_WHITE_RINGING` / `_BLACK_GHOSTING` / `_GRAY_CHROMA` = 1 (`:38-40`; `:998-1032`, `:1047-1063`) | **Taken**: white and black forced in both tables, the two greys (`0x83`, `0x78`) in the Monitor's only |
| Lookup `getScanlineColor` `:395-399` | **Taken** |
| Line start two pixels early, TV always and the Monitor on a coloured line (`:766-769`, GH#341); the black-and-white Monitor line unshifted | **Taken** (`kLead`; per column, so a mid-line switch is placed as AppleWin's `:2081-2105` places it) |
| One more pixel early for DHGR / DLGR / 80-column text (`:776-784`, GH#555) | **Not taken**: it undoes AppleWin's one-dot data delay of those modes (`:1405`, `:1810`), which POM2 does not have (its 14 MHz phase is `phaseOffset`, MAME's rotl4 absX+1); inside the 560 dots POM2's DHGR and 80 columns land where AppleWin's do relative to hi-res; the real 7-dot lead, which AppleWin does not draw, is added afterwards (`assembleLeadFrame`). AppleWin's DLGR has no data delay and still takes the pixel (`:1478-1515`), one dot left of its DHGR: **not followed** — POM2's DLGR is placed and phased as its DHGR |
| Two samples past the line's end (`:686-711`): the last column's pixel, then 0 | **Taken** as two 0 samples (POM2's stream has no data delay, so both are 0); AppleWin then forces its DHGR's last pixel black (`:706-709`): **not followed** (one column) |
| Black-and-white table per line when the burst counter says so (`updatePixels` `:603-655`) | **Taken**, per byte column, but **which** columns is POM2's burst model, not AppleWin's counter |
| Burst window `VIDEO_SCANNER_HORZ_COLORBURST_BEG/END` hpos 12-15 (`:98-99`), the counter (graphics set 1024, text −1 per cycle in the window, colour while ≥ 2: `:581-584`, `:1709-1737`) — the first TEXT frame keeps colour until it decays | **Not taken**: POM2's burst gate is Sather's hpos 13-16 (`ColourBurst.h`, [B]) and its monitor's answer `BurstMonitor.h` |
| PAL: colour off at once from line 160 of a 50 Hz MIXED frame (`:750-756`, GH#763/#1119), and on a mid-line switch on the Monitor but not the TV (`:2071-2079`, GH#1443) | **Not taken**: POM2's PAL //e colour latch (Sather Fig. 8.6, `PalColourEncoder.h`) and PAL monitor (`BurstMonitor.h`) |
| TV in-between line (`updateFramebufferTVDoubleScanline` `:534-551`, GH#650) | **Taken**, folded into one row: 3/4 + 1/4 |
| 50 % scanlines, AppleWin's default (`VS_DEFAULT = VS_HALF_SCANLINES`, `Video.h:38-41`; `:509-531`) | **Not taken**: left to the CRT pass — so POM2's rows weigh 3/4 + 1/4 where AppleWin's default pair averages 5/8 + 1/8 |
| Monochrome colour applied to the black-and-white tables (`updateMonochromeTables` `:1187-1201`, ×255 >> 8: white is 254) | **Not taken**: POM2's lit dot is 255 |
| `VT_COLOR_IDEALIZED` (`Video.h:21`, `RGBMonitor.cpp`) | **Not ported**; POM2's "Idealized" is its own |

## Tests

| Test | Pins |
|---|---|
| `applewin_ntsc_smoke` | Idempotent init, all-black/all-white sanity, $7F neutral luma, **$2A solid-fill saturation guard** (colour inside a steady fill), the saturated mode's artifact non-black, the TV blend, multi-line wrapping |
| `applewin_ntsc_tables` | The tables, the placement, the black-and-white columns |
| `colour_burst_pipelines` | The per-line burst through the decoder |
