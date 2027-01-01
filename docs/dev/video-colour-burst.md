# Colour burst per scanline: the Apple's side and the pipelines

On which lines does the Apple send a colour burst, and what does each colour pipeline paint when a line has none or a short one?

Files: `src/ColourBurst.h/.cpp`, `src/ProfileBurstBoard.h`, `src/Apple2Display_Burst.cpp`, `src/Apple2Display_OeDemod.cpp`, `src/MixedTextChoice.h`. How a monitor answers the burst (`src/BurstMonitor.h/.cpp`): [burst monitors](video-burst-monitors.md).

The Apple decides, line by line, whether a colour burst goes out, and the monitor
decides what to do with it. POM2 models both at render time, from the
beam-stamped soft-switch log (`Memory::takeVideoEvents`); the CPU path is not
touched.

| File | Concern |
|---|---|
| `ColourBurst.h/.cpp` | the Apple: burst states 0-4 and CLRGATE' falls on every line of the frame |
| `BurstMonitor.h/.cpp` | the monitor: per visible line, `Normal` / `Killed` / `VInverted` / `VCancelled` / `Reduced` |
| `Apple2Display_Burst.cpp` | what each colour pipeline paints for that answer |

## The gate

[B] Sather, *Understanding the Apple IIe* Fig. 8.5 (p. 8-10):
`CLRGATE' = (TEXT'·HBL·H3·H2)'`, re-registered every scanner state by Q3 falling
during PHASE 0; p. 8-16: COLOR BURST' is "a 14-cycle (four video scanner states)
inverted sample of the COLOR REFERENCE ... gated by CLRGATE'", which "never drops
low if TEXT is set".

In POM2's hpos (state index from H = $00: HBL 0-24, display from 25) that is
**sync hpos 9-12, burst hpos 13-16** (Table 3.2 p. 3-15 counts the same states
from the first visible one: sync CK 49-52, BURST CK 53-56). The gate is decided
state by state, so a TEXT flip inside the window leaves 0 to 4 burst states, and
a TEXT period entirely in HBL (a zero-width segment the beam replay drops) still
removes the line's burst (AppleWin GH#1443 models the same gate).

### The lag (`kBurstTextLag = 1`)

The stamp of a `$C050`/`$C051` event is the bus cycle of the access
(`Memory::accessCycle`, the 4th cycle of `BIT abs`).

- [B] Sather p. 7-3 note 3 puts the IOU soft-switch window at PHASE 0 · RAS' ·
  Q3, and p. 8-16 has CLRGATE' clocked out by Q3 falling during PHASE 0, the edge
  that closes that window: a register clocked by the edge that ends the write
  cannot take the new level on it, so CLRGATE' shows it one state later.
- [A] Real PAL //e + JVC TM-1010PN, photographs, 2026-11-28 (private test
  program), bounding it on both sides: a TEXT period ending on hpos 11, 12 or 13
  leaves the colours as they are, one ending on hpos 14 makes the killer act, one
  ending on hpos 15 gives R-Y inverted. With lag 1 those are 4, 4, 3, 2 and 1
  burst states; lag 0 would make hpos 14 a 3-state burst (colour), lag 2 would
  make hpos 13 a 2-state one (killed).
- [F] on a board; settled by a scope on IOU pin 37 (CLRGATE') against a
  `BIT $C050`.

### The R-Y reversal (`kVSwitchTauStates = 1.2`)

[B] Sather pp. 8-18..8-19: the TCA650's switch (pin 16) "toggles when CLRGATE'
falls", at the START of the burst, and its phase-alternated output (pin 15) "is
coupled to pin 11, the subcarrier input to the R-Y modulator". A carrier through
a tuned coupling reverses as v(t) = s(1 − 2e^(−t/τ)), τ = Q/(πf): the first
~τ·ln 2 of a burst still carries the previous line's R-Y phase. Integrated over
the burst (`LineBurst::ident`, against the picture's phase):

| Burst states | 4 | 3 | 2 | 1 |
|---|---|---|---|---|
| `ident` | +0.42 | +0.20 | **+0.013** | **−0.089** |

[F] τ (1.17 µs, Q ≈ 16) is fitted to the two photographs; settled by a scope on
TCA650 pin 11 across a CLRGATE' fall, or the circuit values of Fig. 8.6.

## PAL //e

[B] Sather pp. 8-16..8-19, Fig. 8.6: same horizontal timing; the TCA650 makes the
4.43 MHz burst from CLRGATE' and its R-Y phase switch "toggles when CLRGATE'
falls" (`LineBurst::falls`). GR+2 drives /CLR of the LS175 colour-word latch
(UA15): **no chroma leaves the Apple wherever the picture is text**: the MIXED
band, and a TEXT segment on a line that also shows graphics, cut column by column
inside the OE demod ([D] AccurApple @ 15ed7739 `composite_to_rgb.wgsl:455-466`
cuts it per character the same way).

### The PAL luminance trap

[B] Sather Fig. 8.6 and p. 8-19: "a gated trap which removes 3.56 MHz variations
from the LUMINANCE signal during GRAPHICS time": L7/C111 grounded by Q3, driven
by the second half of UC15 (LS74): D = GR (GR+2), clock = SYNC, cleared by the
COLOUR/MONO switch. So the trap follows GR+2 as it stood at the line's sync, for
the whole line (`LineBurst::trap`): a line whose sync saw text keeps the dot
pattern in its luminance, in colour or not. [F] which SYNC edge clocks UC15
(hpos 9 taken).

[A] The photographs of 2026-11-28 agree: the texture shows on every line the TEXT
period touched at sync, in grey under the killer, inside the colours where the
killer does not act (TEXT ending on hpos 11-13: the same hues, paler and striped;
luma steps in the colour areas 24.7 / 25.1 against 15.1 on the untouched picture
at the same scale). The grey band that follows a run is FLAT: the Apple's trap is
back there while the monitor still kills.

**What the pipelines draw with the trap out.** Every colour pipeline draws the
stripes, so a host screen's own gamma brightens the bars the way the tube's does:

- The OE demod uses a three-tap luminance kernel {k, 1−2k, k} on those lines
  instead of `lumaK` (whose fs/4 notch stands for the trap in this pipeline); its
  response at fs/4 is `kTrapOutStripeContrast` (`BurstMonitor.h`) = 0.6.
- The LUT/MAME and AppleWin pipelines show a killed line's dot stream through the
  same response where the trap is out, and the colour's luminance elsewhere. On a
  line that KEEPS its colour they add to each painted pixel the dot stream through
  that kernel minus the same stream through {1,2,2,2,1}/8 (null at fs/4: the
  trapped luminance the colour already carries): ±0.3 on a two-dots-in-four
  pattern, nothing on a flat area. Painted by `paintPendingBurst`;
  `finishBurstFrame` first moves the frame to the 560 domain.
- **AppleWin's Monitor and Idealized sub-modes** keep part of fs/4 in their own
  luminance on every line, two dots late: 0.40 of the full stripes in Monitor,
  0.275 in Idealized, whose chroma boost and RGB clamp eat some of it (measured by
  `colour_burst_pipelines`: an untouched line swings 0.261 and 0.179, at 155° from
  the dot stream). So only the missing part is added, drawn two dots to the right:
  a swing of 0.33 (Monitor) and 0.31 (Idealized) against the OE demod's 0.39 and
  Tv's 0.32. Trap: added whole and in the dot stream's place, the two patterns
  mostly cancel (0.13). The scale and the lag apply only to the rows AppleWin's
  filter painted (`burstJob_.awRows`): not on a frame that ends in TEXT (not
  demodulated), nor on the rows of a patched MIXED band (the LUT painter's), where
  the stripes are whole and in place, as in the LUT pipelines.

**Where 0.6 comes from.** [A] The five-bar picture, photographs of 2026-12-04
(private: full bursts, then 3-state bursts whose TEXT period covers the sync). The
tube is over-exposed on them, but the bars' reflection in the monitor's bezel is
an unclipped copy of the top of the picture, with the 2026-12-02 hues (130 / 296 /
228 / 21 against 125 / 300 / 225 / 28) and the same white in both photographs.
Trap out against trap in, in the camera's values for the photographs; POM2's row
is the LUT pipeline, 3-state bursts against full ones, averaged as a gamma-2.2
screen does (measured at saturation 1.0, not re-measured since
`kMonitorSaturation` is 0.75):

| | orange | blue | green | violet |
|---|---|---|---|---|
| Luminance, photographs | ×1.16 | ×1.17 | ×1.28 | ×1.21 |
| Luminance, POM2 | ×1.15 | ×1.20 | ×1.22 | ×1.19 |
| Chroma, photographs | ×0.88 | ×0.80 | ×0.92 | ×0.79 |
| Chroma, POM2 | ×0.71 | ×0.80 | ×0.89 | ×0.79 |

(The orange bar loses more chroma than the tube's: it clips at POM2's
saturation.) Stripes of ±m about mid-grey through a tube gamma of 2.2-2.5 give
that luminance for m = 0.22-0.37 of the signal's range, 0.44-0.74 of the full
swing, and then predict the chroma within ±0.15 with no change of gain;
`kTrapOutStripeContrast` is the middle of that range ([F] one frequency, one
monitor, an assumed gamma). Pinned by `colour_burst_pipelines`.

In a window narrower than 560 pixels the CRT pass averages the stripes in light
(docs/dev/display-crt-glass.md § CRT glass pass (`CrtEffectStack`), glass-pass rule 1), so
the brightening holds at any width; with CRT effects off the frame is
point-sampled and it does not.

### The OE "PAL composite" knob is the delay line

Each line's U/V is averaged with the line before's (blanking above line 0), in
the CPU demod (`Apple2Display_OeDemod.cpp`) and in the GLSL (two rows sampled),
pinned by `oe_demod_gpu_cpu_parity`. The SDK turns it on for a PAL //e
(`Pom2Core.cpp` `renderFrame`, by `palenc::fittedTo`, each frame).

**The monitor's answer to the burst comes after the average**: the delay line
averages the chroma as it left the Apple, each line's R-Y going in signed by the
decoder's switch on that line (`LineColour::relative`), and the line's gain
multiplies the result. So the first killed line under a coloured one is grey, as
in the LUT and AppleWin pipelines.

- [B] AN5625N data sheet p. 292 and the JVC schematic (page images): colour
  control before the delay line (pin 7 → band-pass amp → colour control → pin 5 →
  DL302 → pin 1; pin 3 direct), the killer's only drawn output into the Delay Line
  Matrix through Line Ident and the static flip-flop.
- [B, by analogy] the AN5622 and AN5620X draw the block "DL Matrix / Killer /
  Blanking".
- [F] the AN5625N's sheet says nothing of what its killer does: its drawing shows
  the detector's output on the identification's path, not a kill being applied, so
  "after" is an inference from the sister ICs. The other reading (the TDA3560
  kills through the saturation control, which is before its delay line) would
  leave half of the line above's chroma on the first killed line; a scope on the
  IC's pins 3 and 1 while the killer acts settles it.
- The IC's colour control being BEFORE the delay line, a ramping saturation would
  be averaged over two lines: the model's ramp and fade go after, with the kill
  (half a line at most).

## NTSC and the MIXED band

No latch: [B] p. 8-16 "Coloring of TEXT characters does occur in MIXED GRAPHICS
mode because the COLOR BURST is not turned off" (and *Understanding the Apple II*
p. 8-5 for the ][, "the four lines of text at the bottom of the screen are still
green and violet"). The signal pipelines (OE GPU/CPU, AppleWin) demodulate the
MIXED band: its text dots go into `signalBuf` (`mixedBand` in
`fillCompositeSignal`) instead of a crisp patch, **whatever "Crisp full-screen
TEXT" says**. Exceptions: the user picks "Crisp, no colour" below (a readability
choice, not the NTSC machine's picture: 80-column MIXED text is hard to read
through the demodulator), or a card colours the Apple's text (a VidHD's `$C022`,
whose tint is painted on the crisp band).

"Crisp full-screen TEXT" (`textSharp`, on by default) is about full-screen TEXT
only, where the burst is off and the real picture is crisp. With it off,
full-screen TEXT is luminance only on both standards: no burst, no colour.

### The MIXED text choice

`NtscParams::mixedText`, `MixedTextChoice.h`, key `ntsc_mixed_text` = `default` |
`coloured` | `crisp`; CRT Settings ▸ Signal ▸ "MIXED text". One setting for every
composite colour mode, global like the other Signal settings, deciding
`mixedTextDots_` (`Apple2Display_Burst.cpp`):

| Choice | Signal pipelines (OE GPU/CPU, AppleWin) | Colour tables (NTSC (MAME) x3, RGB mode with no card) |
|---|---|---|
| As this display mode does (default) | coloured: the machine's picture, [B] above | crisp: MAME's default, [D] below |
| Coloured (real NTSC machine) | coloured | coloured, through the table (below) |
| Crisp, no colour (as on PAL) | crisp | crisp |

Never on a PAL //e (its latch cuts that chroma whatever the choice), monochrome,
RGB with a card, or when a card colours the Apple's text. Under AppleWin, "crisp"
(and a PAL //e's band) is its decoder's black-and-white table: the raw dot on the
Monitor, the soft `y1` luma on the TV, whose line blend gives the band's first
line a quarter of the graphics line above, AppleWin's own picture of a line with
no colour (docs/dev/display-applewin-ntsc.md § AppleWin NTSC (`ColorAppleWin`)).

[D] MAME apple2video.cpp @ caca3844d9a9 :767-768 colours MIXED text only with its
"Text color" machine setting (:1250-1253, "Off" / "40-column only" / "On", Off by
default), against the books, hence the "Coloured" choice in the table modes.
There (`colourMixedBandFromTable`, run from `finishBurstFrame`) the band's dot
stream is `fillCompositeSignal`'s, the one the signal pipelines demodulate, so
glyphs, inverse, FLASH phase, MouseText, 80-column aux/main order, beam-raced
switches and beam-time RAM are theirs. It goes through the pipeline's own decode:
the 7-dot window into `kArtifactColorLut` (row 0, row 1 for Medium) or the 4-dot
square filter (4-bit), rotated by the dot's position plus one in 80 columns,
exactly as `renderHiRes` / `renderDhgr` decode graphics. [D] That is MAME's own
text colouring (`text_update` → `render_line` with `is_80_column`, :767-799;
`render_line_artifact_color`, :513-521; the square filter, :557-564). [F]
40-column text is pair-averaged to 280 like HGR and 80-column text kept at 560
like DHGR: a POM2 choice, MAME having no 280 frame. A line the NTSC killer cut
keeps the painters' white text, like the graphics there.

Pinned by `colour_burst_pipelines` (`testMixedTextChoice`) and
`crt_panel_wiring`; the default and "Crisp" leave the table pipelines' pixels to
`display_golden_hash` and `corpus_ci`. The old boolean `ntsc_mixed_text_sharp` is
read once (true = crisp) when the new key is absent and erased at the next save.
Desktop only: the SDK, the libretro core and the headless tools render with the
default.

## Boards: ][ / ][+ and //c

[B] *Understanding the Apple II* pp. 8-5, 8-11:

| Board | Burst |
|---|---|
| Revision 0 | always sent; window as Revision 1 |
| Revision 1 | adds the Q6 killer (TEXT kills it); window HBL·H4·H2' (hpos 17-20, after an eight-state sync) |
| Revision 7 | window HBL·H3·H2 (hpos 13-16) |
| Revision 8/9 | the same, gated in LSTTL |

`BurstRules` carries the three (`kBurstIIe`, `kBurstIIPreRev7`, `kBurstIIRev0`);
the profile switch picks pre-Revision-7 for the "Apple ][ (1977)" and the //e rule
for the ][+, the //e, the //c, the //c+ and the PAL profiles
(`Apple2Display::setBurstBoard`). The rule lives in `ProfileBurstBoard.h`, in two
functions: `pom2::burstBoardFor` picks the board by profile (the desktop
application), `pom2::burstBoardOf` by board (the SDK: `Machine::AppleII`, used by
the libretro core's ][ and `pom2_corpus`'s `ii`, or `CoreConfig::burstBoard` on a
`Custom`), and both give the ][ the pre-Revision-7 window. `pom2_headless` has no
profile (only `--rom`) and keeps the //e rule.

[F] A profile names a model, not a board; the ][ lag is the //e's unmeasured; the
//c is assumed to share the //e's IOU logic. Settled by a board-revision setting,
a scope on a ][, and the //c Technical Reference's video timing.

## The pipelines

`computeBurstResponse` runs in `render()` after the card check;
`finishBurstFrame` at its end prepares (the dot stream, the 560 domain, the
per-line masks), and `paintPendingBurst()` paints the LUT/MAME and AppleWin pixels
afterwards.

| Pipeline | `Killed` | `VInverted` / `VCancelled` | PAL text cut |
|---|---|---|---|
| LUT/MAME (`ColorNTSC`, `CompMedium`, `Comp4Bit`) | the dot stream where the dot pattern reaches the monitor (NTSC: the 1-bit stream; PAL with the Apple's trap out: through the monitor's luminance response, contrast 0.6), the colour's luminance elsewhere (frame moved to 560) | per pixel in Y'UV: B-Y × gain, R-Y × gain × factor | text is crisp already |
| OE CPU (`Apple2Display_OeDemod.cpp`) | chroma gain 0 (luminance FIR; no 3.56 notch where the Apple's trap is out) | without the delay line: gain and R-Y factor per row; with it: each row's R-Y signed by the switch (`LineColour::relative`) before the average, the gain after it | chroma taps of text columns dropped |
| OE GPU | the frame goes to the CPU twin (as a non-uniform phase does): parity kept without a shader change | same | same |
| AppleWin | dot stream, as LUT | per pixel, as LUT | text columns from the dot stream |
| Mono, Le Chat Mauve RGB | untouched: no burst on those wires | | |

**Cost and lock.** `computeBurstResponse` scans the events for a TEXT or MIXED
edge; with none and TEXT off (nearly every frame) it returns before anything else.
When a frame has work, what needs the machine is prepared in `render()` under the
caller's lock; the per-pixel painting (stripes, cross-colour, scaled chroma) is
done by `paintPendingBurst()`, run from `finishPendingCpuDemod()` once the lock is
dropped, like the OE CPU demod. Under the lock it would stall the CPU worker about
2 ms a UI frame on a picture whose every line has its trap out.

## Tests

- `colour_burst`: the record and the monitor models on synthetic
  edges.
- `colour_burst_pipelines`: a beam-raced 6502 loop of the test's own, PAL and
  NTSC, through every pipeline; the 1-cycle calibration case; NTSC MIXED colour;
  the trap's stripes; mono untouched; OE GPU routed and pixel-identical to OE CPU.
- `oe_demod_gpu_cpu_parity`, `crt_panel_wiring`, `display_golden_hash`,
  `corpus_ci`: as cited above.
