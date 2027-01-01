# PAL //e colour encoder

What colours a PAL //e sends, where each constant of the model comes from, how it compares with photographs of a real tube, and which machines get it.

Files: `src/PalColourEncoder.h`, `src/PalColourEncoder.cpp`, `src/BurstMonitor.h` (A.C.C., `palCrossColour`), `src/Apple2Display_Burst.cpp`, `src/Apple2Display_OeDemod.cpp`, `src/NtscPostProcessor.cpp` (`uPalEnc`)

Related: docs/dev/video-colour-burst.md § Colour burst per scanline: the Apple's side and the pipelines (burst, killer, "The PAL luminance trap", 3-state photographs); [composite shader](display-composite-oe.md); [AppleWin decoder](display-applewin-ntsc.md).

## Contract

A PAL //e does not send the dot pattern's own chroma: it latches each 4-dot
word and re-encodes it onto a 4.43 MHz carrier. `PalColourEncoder` is that
circuit. Every colour pipeline that can take it does, on a PAL //e only
(`palenc::fittedTo`).

With d0..d3 the lit dots on D0..D3 (a lit dot is a 0 on the flip-flop),
a = d0 − d2, b = d1 − d3:

    U = −cU·a        V = −cV·(b − a·R49/R48)

- Luminance is the window's mean ([B] the trapped, inverted dot stream).
- HGR's green and violet (a = b) take the short combination, orange and blue
  (a = −b) the long one.
- It is linear, so for the OE demod it is a 2x2 map on the (U, V) recovered from
  the dots (`palenc::chromaMatrix`, applied before the monitor's per-line gains;
  the shader's `uPalEnc`), and for the LUT/MAME pipelines a 16-entry palette
  (`palenc::palette`, `Apple2Display::compositePalette`).

Result (palette index → hue, chroma, luminance; chroma at `kMonitorSaturation`
0.75, the figures at 1.0 in brackets):

| Colour | Hue | Chroma | Luminance |
|---|---|---|---|
| orange / blue | 119° / 299° | 0.282 (0.376) | 0.5 |
| green / violet | 214° / 34° | 0.164 (0.219) | 0.5 |
| dark red / dark green | 90° / 270° | ~0.16-0.17 (~0.21-0.23) | |
| brown and yellow | 150° | same | |
| dark and light blue | 330° | same | |
| the two greys | — | — | equal |

Pinned by `pal_colour_encoder`.

### Constants

| Constant | Value | Grade |
|---|---|---|
| Resistors, Q9's saturated swing (5.94 V down, 3.96 V up) | Fig. 8.6 | [B]; V_CE(sat) 0.1 V [F] |
| `kVOverU` — the V half's gain over U's | 1.70 | [B] TCA650 typical demodulator outputs: (B-Y) 1.47 V p-p from 0.22 V at pin 9, (R-Y) 1.1 V from 0.28 V at pin 11; [F] for this board: pins 10 and 12 are tied, so the ratio of the two output loads (2.4-4.2 kΩ each, not known apart) allows 1.0-3.0; carriers pin 13 / pin 15 = 2.8 / 3.1 at mid-range [B], 90° network 0.73 into 1 kΩ, 1.07 into 1.5 (computed). Not fitted (§ Why `kVOverU` stays 1.70) |
| `kTtlSwingVolts` | 3.0 V | [F] LS175 into 1-2 mA; saturation only |
| `kMonitorSaturation` (colour control at its detent) | 0.75 | [A, weak] the bars' reflection in the bezel, least error at 0.72-0.80, 0.4-1.1 within 1.5 times it; [A, by eye] less saturated than 1.0 (§ Absolute saturation) |
| Burst reference | 0.15 V / 0.7 V | [B] PAL |

### Where it applies

| Pipeline | Encoder |
|---|---|
| OE CPU and GPU | The same 2x2 map in both. `oe_demod_gpu_cpu_parity` (with PAL cases) checks the CPU demod against a C++ copy of the shader within 1 LSB (measured 0); the GLSL itself is run by no test (compiled by hand with glslangValidator as 330 core and 300 es, 2026-12-02) |
| LUT/MAME (ColorNTSC, CompMedium, Comp4Bit) | HGR, DHGR, GR, DLGR through the palette; the HGR row cache is keyed on it |
| AppleWin | Not applied: static NTSC phase tables, AppleWin's own look [D] |
| 3D voxel view's private palette | Not applied |
| Mono, Le Chat Mauve RGB | Not applied: no encoder on those wires |
| Any NTSC machine | Untouched |

## Machines on PAL timing without the encoder: the //c PAL and a ][ / ][+

`palenc::fittedTo` gives the encoder to the PAL //e motherboard only.

- **The //c PAL.** [A] A photograph (Asimov `documentation/hardware/video`) of a
  UK //c (A2S4000B) showing games in colour on an AppleColor Composite Monitor
  IIe A2M6021X, whose Owner's Guide ([B] 030-2053-C) lists an "NTSC/50 Hz
  3.562456 MHz" colour reference; [B] the //c Technical Reference (1987)
  p. 257: European //cs "require an external adapter" for PAL video. So: no
  PAL encoder, an NTSC-style colour signal at 50 Hz. The rest stays [E],
  owners' reports, no schematic and no measurement in hand (lukazi, "IIc PAL
  colour", 2015: "The PAL version of the Apple IIc only came out with monochrome
  output", at the RCA jack and the expansion port's composite pin; hackaday.io
  project 183445 the same; applefritter node 33920: the onboard signal "does
  have the NTSC colour burst" and Apple's colour monitor sold there "tap[s] the
  NTSC 3.56 signal"). What is reported: monochrome on a PAL-only monitor, a
  3.56 MHz NTSC-style burst on the signal, PAL colour only with Apple's A2M4023
  PAL Modulator/Adapter (the A2M4020 colours only an NTSC //c). So none of Fig.
  8.6 is on that board: no encoder, no LS175 latch, no trap, no PAL burst.
- **A ][ / ][+ on PAL timing** (libretro `pom2_video_standard=pal`, the SDK,
  `pom2_headless --pal`). [B] Sather, *Understanding the Apple II* (1983)
  p. 8-14: the "Eurapple" jumpers give 50 Hz scanning "but not color signal
  compatibility"; p. 1-5: "a 'Eurocolor' card in slot seven is necessary for
  European color compatibility". POM2 has no Eurocolor card.

What POM2 shows for both: their own NTSC-style signal, decoded by the NTSC
rules with PAL line timing (`Apple2Display_Burst.cpp`): the NTSC killer, MIXED
text coloured, no text chroma cut, no trap texture, and no delay line in the SDK
(`Pom2Core.cpp renderFrame` follows `fittedTo` at every frame, so a host that
sets its display mode before `loadRom` — when a //c is not yet known to be one —
gets the same picture; the desktop leaves the delay line to the user,
`ntsc_pal`, off by default).

That is the picture of a monitor that decodes a 3.56 MHz signal; a 4.43 MHz-only
PAL decoder cannot lock it (870 kHz off; the TDA3560's stated catching range is
> 500 Hz) and shows monochrome, which POM2's Mono modes show. The //c PAL's
default picture is its Le Chat Mauve RGB everywhere (desktop, browser, libretro
"auto"), so these rules do not touch it. In a composite mode chosen on it they
make a difference on frames that switch TEXT/MIXED during the frame, and (signal
pipelines) on a MIXED screen, whose text band is demodulated as on NTSC.

OWNER DECISION, open: whether the composite modes on these machines should
instead show the monochrome picture of a PAL-only monitor (the JVC class), or —
for the //c PAL — the A2M4023's colours (if that dongle is Fig. 8.6's circuit,
`PalColourEncoder` would apply; not established). Settled by: the European
//c's and the A2M4023's schematics.

## The circuit

- [B] Sather, *Understanding the Apple IIe*, Fig. 8.6 p. 8-18 (Apple's drawing)
  and pp. 8-17..8-19: PICTURE' shifts at 14 MHz through an LS164 (UC14); "Every
  time COLOR REFERENCE rises, a new 4-dot pattern is latched in an LS175" (UA15:
  D3, D0, D1, D2 from Q3, Q4, Q5, Q6, /CLR = GR+2); "the 4-bit color word is
  converted through summing resistors to DC voltage levels ... applied to the R-Y
  and B-Y reference inputs of a TCA650", used backwards as a modulator; "no
  chrominance signal ... when the 4-bit color word is 1111".
- [B] Second source, Apple's own drawing: schematic 050-0054-A (A2E EURO, June
  1982, engineering release), sheet 4 (page image) has the same wiring and
  values for R47-R61, R68 and R69, "V BAL" on the pin-7 net and "U BAL" on the
  pin-6 net.
- [B] Third drawing, another maker's slot-7 card (Biwave "PAL Encoder Card",
  traced by P. Schaefer in 2000, applefritter node 32771): the same chain and the
  same matrix, the taps one dot newer because a ][ gives the card its video one
  14M later.

The resistors, read off the figure:

| Net (Apple's name) | TCA650 pin | Branches | To the pin |
|---|---|---|---|
| "R-Y" | 6 | Q0 via R47 2.2k, Q2' via R51 2.2k | R54 10k |
| "B-Y" | 7 | Q0' via R48 2.2k, Q1 via R49 1k, Q2 via R50 2.2k, Q3' via R52 1k | R53 10k |
| burst | 6, 7 | Q9 collector (down) via R60 56k on 6, emitter (up) via R57 56k on 7 | — |

Each pin node is a Millman sum whose conductance divides the colour word and
the burst on that pin alike, so a scale common to both pins cancels after the
monitor's A.C.C. and only the two branch currents count. A difference between
the two nodes does not cancel — it scales V against U like `kVOverU`: R53's
and R54's sources differ by 0.4 %, but the TCA650's two pin inputs (each
0.75-1.25 kΩ, [B] data sheet) and the balance pots' wipers are not known
apart, up to about ±30 % on V/U at the extremes [F].

### Which net is U

[B] Philips, *Integrated Circuits Part 2, Bipolar ICs for video equipment*
(1980), TCA650: pin 13 is the "(R-Y) chrominance output" and "a PAL switch ...
reverses the phase of the (R-Y) component"; pin 15 the (B-Y) output; pin 9 feeds
the (B-Y) demodulator (reference pin 7), pin 11 the (R-Y) one (reference pin 6).
Fig. 8.6 crosses them — pin 13 → the 90° network → pin 9, pin 15 → pin 11 — so:

- the "B-Y" net (pin 7) modulates the ALTERNATING carrier: **it is V**;
- the "R-Y" net (pin 6) **is U**.

Trap: Sather's text has pin 15 alternating. The data sheet wins, and three
things agree with it: Apple's own pots (the pin-7 one is "V BAL", the pin-6 one
"U BAL"), the burst ("B-Y raises and R-Y lowers" is then V up, U down — the
standard 135° PAL burst), and the photographs (Sather's reading runs the hues
the wrong way round the circle).

The 90° network is a tank (C120 27 pF into L8 15 µH ∥ C121 62 pF, ~4.36 MHz;
C121 is 47 pF on 050-0054-A, ~4.78 MHz): the tuned coupling `kVSwitchTauStates`
assumes (`ColourBurst.h`).

### The latch phase

Bit i of a lo-res palette index ↔ D(3 − i), [B] and [A] together. Trap: D0/D1
are the bits that stay high under violet, and a lit dot is a 0.

- Sather p. 8-32 and Fig. 8.13 (page images) place HIRES40 violet on the even
  dots, "a quarter cycle of COLOR REFERENCE low followed by a quarter cycle of
  COLOR REFERENCE high": lit for the 14M before the CLRREF rise and the one
  after.
- On 050-0054-A sheet 3 the S109 that makes 3.58M, the 74166 and the LS164 share
  the 14M edge, so UA15 takes UC14 as it stood before that edge's shift ([B] TI:
  LS164 clock to output 17-21 ns typical, LS175 hold 5 ns; the S109's own delay
  not read): Q3..Q6 are the samples 4..7 edges back.
- Violet is then lit on D3 and D2, blue on D2 and D1, green on D1 and D0, orange
  on D0 and D3 — `encodeNibble`'s words 3, 6, 12, 9. A latch after the shift
  would turn all four by one dot, which the photographs refuse.
- The luminance tap follows from the same count: after the latch Q7 shows
  samples 7, 6, 5, 4 edges back, so the word is held over the very four dots it
  was made of.

## Against the iron

[A] Real PAL //e + JVC TM-1010PN, photographs of 2026-12-02 (five-bar test
picture, private), CHROMA at its centre detent. Each bar read in two places on
the tube (8×8-pixel block means over the middle half of the bar), camera Y'UV
with the camera's neutral (its tint on the killed picture's grey bars, in
proportion to Y) removed; redone through the JPEG's linear values, white balance
from those greys and a CRT gamma of 2.2-2.8: hues move ≤ 2°, the chroma ratio
0.516-0.523.

"Encoder" is the encoder alone (the inverted lock a mirror of V); "with A.C.C."
adds the monitor's gain of ~1.6 over the band, clipped (§ The inverted lock's
chroma).

| Picture | Bar | Photo hue (spread) | Encoder | Δ | With A.C.C. | Δ |
|---|---|---|---|---|---|---|
| normal | orange / blue / green / violet | 125 (±1) / 300 (±0) / 225 (±4) / 28 (±5) | 119 / 299 / 214 / 34 | +6 / +1 / +10 / −7 | gain 1, same | |
| half-dot delay off | orange bar / blue bar | 228 (±1) / 23 (±2) | green 214 / violet 34 | +14 / −11 | gain 1, same | |
| switch locked inverted | orange / blue / green / violet | 256 / 57 / 137 / 315 | 241 / 61 / 146 / 326 | +15 / −4 / −9 / −11 | 241 / 61 / 143 / 323 | +15 / −4 / −6 / −8 |
| inverted, delay off | orange bar / blue bar | 137 / 308 | 146 / 326 | −9 / −18 | 143 / 323 | −6 / −15 |

Chroma: green + violet over orange + blue 0.51 on the photographs, 0.58 in the
model.

### What the model does not reproduce

- **The killed picture's luminance order.** The circuit gives the four patterns
  one luminance (two dots in four, through the trap); the photograph's greys
  differ by up to 15 %, and the order follows the bars' places on the tube (both
  violet bars sit at the screen's edges; the other three trade places between the
  two rows) — vignetting, not the Apple.
- **Absolute saturation** and the per-colour light level (CRT gamma, camera tone
  curve) — below.

### Absolute saturation (`kMonitorSaturation` = 0.75)

- [A, by eye, reported 2026-12-04] POM2's window at 1.0 on a laptop beside the
  JVC showing the same five bars: the tube looked brighter and less saturated
  than POM2, with its colour control at maximum as well; a brighter laptop
  widened the gap.
- [A, weak] The bars' reflection in the bezel above the picture (photograph of
  2026-12-04, full bursts) is an unclipped copy of the top lines. Each bar taken
  against the white bar's reflection, channel by channel, and fitted with the
  encoder's own four colours through a tube gamma, one saturation factor and one
  neutral veil (the bezel's stray light, 0.12-0.15 of white): the least error is
  at 0.74 (gamma 2.2) and 0.80 (2.5), 0.72-0.74 when the neighbouring bars' light
  is let spill over. The factors within 1.5 times that error run from 0.4 to 1.1,
  so the photograph alone does not exclude 1.0 — it points the way the eye did.
  [F] the interval is that wide.
- The direct photographs cannot give a number: those of the pair over-expose the
  tube (29-63 % of each bar's pixels clipped, white 68-94 %) while the laptop is
  crushed (the camera reads POM2's own colours 1.1-1.9 times more saturated than
  they are), and the monitor is an old one.
- Settled by: one photograph of both screens with neither clipped (exposure
  locked on the tube's white), or a vectorscope of the //e against a PAL
  colour-bar generator on that monitor.
- The CRT panel's Saturation slider (Picture, kept per monitor) multiplies it —
  the monitor's knob, and where a taste for either look goes.

### Why `kVOverU` stays 1.70

Over the normal and AN3 pictures:

| `kVOverU` | 1.5 | 1.7 | 1.9 | 2.0 | 2.2 | 2.5 |
|---|---|---|---|---|---|---|
| Hue rms | 9.6° | 9.0° | 9.4° | 9.9° | 11.1° | 13.4° |
| Chroma ratio (photographs 0.51) | 0.62 | 0.58 | 0.55 | 0.54 | 0.52 | 0.50 |

- The ratio would want ~2.2, the hues ~1.7-1.8 — but the ratio is the weaker
  datum: the camera compresses the bright bars (its chroma scale, measured
  against the model, is 0.45-0.49 on orange, blue and green and 0.36 on violet,
  the brightest), and undoing that alone puts the ratio at ~0.60.
- Counting the inverted pictures' six bars too (twelve hues), the rms is 10.4° at
  1.70 and least, 9.4°, near 2.0 — a shallow minimum on the weakest bars (the
  inverted violet ones, −14° and −20° at 1.70).
- **2.0 was tried on 2026-12-04 and refused**: the gain is all on the inverted
  violets. The normal lock goes to 115 / 295 / 219 / 39 against the photographs'
  125 / 300 / 225 / 28 (rms 8.4°, 7.0° at 1.70), the AN3 blue bar to 16° off
  (`pal_colour_encoder`'s 14° bound refuses it), and the bezel-reflection reading
  of 2026-12-04 (130 / 296 / 228 / 21) pulls the same way.

The two constraints do not pick a value apart from 1.70, so it stays the data
sheet's. Nothing else on the drawing moves it: R48/R49/R50/R52 at 5 % move the
ratio by ±0.02 and the hues by ±1.5°; the Millman loading cancels against the
burst only as far as the two pin nodes match (§ The circuit: that spread is as
large as `kVOverU`'s own); a modulator imbalance would add one fixed vector to
every colour (white included) that the photographs cannot tell from the camera's
white balance.

### The data sheet expects limiting, the photographs do not show it [F]

[B] The TCA650's circuit diagram (pp. 2-3, page images) has no emitter resistors
on the pair that pins 6 and 7 drive (the chroma pairs have them), and note 1 says
of the same pair's SECAM inputs "Limiting starts at" 0.18 V p-p. Computed from
the drawing, a = ±1 moves pin 6 by ±64-127 mV (±99 nominal): an ideal pair would
sit at 0.85-0.99 of full switching.

A tanh model fits the six normal hues as well (rms 9.3° at V/U = 1.31 against
9.2° for the linear one at 1.70) but gives a green + violet over orange + blue
chroma of 0.76, where the photographs read 0.51 (~0.60 with the camera's
compression undone). The linear model stays. Settled by: the 16 lo-res colours on
a vectorscope, or the swing on TCA650 pins 6 and 7.

## The inverted lock's chroma

On the inverted pictures the bars' chroma against the normal picture is not a
mirror:

| | orange | blue | green | violet |
|---|---|---|---|---|
| Photographs | ×1.77 | ×0.67 | ×2.10 | ×1.82 |
| Model, encoder alone | ×1.00 | ×1.00 | ×1.00 | ×1.00 |
| Model with A.C.C., over the band | ×1.43 | ×1.43 | ×1.43 | ×1.43 |
| Model with A.C.C., at the bottom | ×1.57 | ×1.57 | ×2.1 | ×2.1 |

Orange and blue stop at ×1.57 because their R and B clip at the monitor.

### The monitor's A.C.C., supported

Read line by line, the inverted pictures' chroma RISES down the screen (the
orange and violet bars, through the monitor's RGB clipping: a gain of 1.0-1.11 at
visible line 14-18, 1.29-1.57 at 51-54, 1.9-2.22 at 80-84, ~2.2-2.3 from line 156
to the bottom), while the normal picture's bars are flat. [B] TDA3560:
"synchronous detection of the burst signal followed by a peak detector", the key
"about 4 µs for proper A.C.C. operation", > 30 dB range: a 1-state burst fills a
quarter of the key, the peak held from the vertical interval's full bursts leaks
away, and the gain climbs.

`PalDecoder` (`BurstMonitor.h`) has that stage:

| Part | Value | Grade |
|---|---|---|
| Detector reading for n burst states | (1 − e^(−n/2))/(1 − e^(−4/2)): 0.455 for one (the floor the bottom of the picture settles on), 0.90 for three | [F] fitted to the ramp |
| Peak leak | 110 lines | [F] fitted |
| Loop, climbing | 30 lines | [F] fitted |
| Fit | rms 0.17 in gain; model 1.12 / 1.53 / 1.92 / 2.19 at lines 14 / 54 / 84 / 189 | |
| Fall | immediate: a peak detector charges at once, so the first full burst brings the gain back to exactly 1 | [F] no photograph constrains it — every picture taken keeps its weak bursts to the bottom; it is the reading of a peak detector, not a measurement |

- Full bursts leave the gain exactly 1, so a normal picture is bit-identical.
- Trap: letting the fall go through the 30-line loop makes graphics below a TEXT
  band up to ×2.7 too saturated.
- The gain rides `LineColour::gain` (above 1 under the code Normal) into every
  pipeline, whose YUV→RGB clamp is the monitor's clipping.

[A] The 3-state photograph of 2026-12-04 (docs/dev/video-colour-burst.md § Colour burst per scanline: the Apple's side and the pipelines,
"The PAL luminance trap"): hue unchanged (orange and blue within 1°), chroma gain 1.0 ± 0.15 at the
top of the picture against the model's 1.03-1.06. A 3-state burst is a normal
picture, as fitted; the detector's 0.90 for three states is neither confirmed nor
contradicted — it would show as ×1.11 at the bottom of the picture, where those
photographs clip. Still wanted: the same pair with the exposure locked on the
tube's white.

Left over [F]: the blue bar (pink when inverted) reads ×0.67 because the CAMERA
clips it (R and B at 247-248 of 255); the green bars are already ×2 at the top of
the picture where the model gives ×1.1; the orange bar's hue stays 15° off. A
photograph series with 2- and 3-state bursts and the killer held off would
separate the detector from the loop.

### Cross-colour, ruled out as the cause

The trap is out on those lines (TEXT stood at sync), so the dot pattern's
3.56 MHz fundamental (2/π of white for a two-dots-in-four pattern) reaches the
decoder.

- Dot clock 14.2505 MHz ([B] Sather Table 3.1 p. 3-5, PAL notes: NTSC × 0.99527;
  "912 14M periods in a horizontal scan"), so 63.998 µs a line; the pattern is
  228 cycles a line, so the same phase on every line; the Apple's free-running
  4.43361875 MHz carrier makes 283.742 cycles a line, so the beat (0.871 MHz)
  advances 0.742 cycle (−93°) a line.
- Across a bar (112 dots, 7.9 µs) the beat turns 6.8 times: its mean is under
  2.3 % of its amplitude. The delay line keeps |cos(π·0.742)| = 0.69 of it in U
  and 0.73 in V, the same in step and inverted (only V's sign changes).

Cross-colour is the texture the photographs show, with no mean over a bar and the
same on every line — it cannot change a bar's chroma, nor make it change down the
screen.

### Three residuals, deliberately not tuned

Each tuning would contradict a measurement that the model meets (looked at
2026-12-04 and 2026-12-05, owner's question).

1. **The inverted pictures' hues**: orange +15°, green −9°, violet −11° (blue
   −4°, its bar clipped by the camera). All three move AWAY from the B-Y axis,
   which a larger R-Y gain in the inverted lock would give — ×1.5 brings them to
   +6 / −2 / 0 — but it would also raise the orange bar's chroma ×1.4 from the
   first lines, where the photographs read ×1.0-1.1; the same hues by a smaller
   B-Y gain would LOWER the green bar's chroma, which is the bar that reads ×2.
   No gain on either axis fits both. With BOTH axes moved (R-Y ×1.22 and B-Y
   ×0.82, a ratio of 1.5 at constant mean chroma, so the orange and violet bars'
   chroma stays within what was read) orange / green / violet come to +6 / +3 /
   +1, but blue goes from −4 to −13 — orange and blue are opposite ends of one
   diameter and any linear change moves them alike, where the photographs move
   them apart; rms 7.3 for 10.5, with no mechanism (an ideal delay-line decoder
   has the same two gains in either lock, and a static phase error cancels in
   both).
2. **The green bars ×2 at the top** where the violet ones are ×1.0-1.1: green and
   violet are opposite ends of one axis, and any linear decoder treats them
   alike — it is not a linear effect, so no matrix tunes it.
3. **The green bar's −8° with 3-state bursts**: POM2's own stripes, averaged as a
   screen does, move green +3° and violet +13° — the other way.

[F] Settled by: photographs exposed for the tube (the green and violet bars sit
at the picture's edges, where the lens and the tube both fall off).

## Cross-colour (`pom2::palCrossColour`, `BurstMonitor.h`)

On a PAL //e line whose trap is out and that keeps its colour, the untrapped
luminance (the stripes) is:

1. demodulated against the 4.43 MHz reference — 0.311120 cycle a dot, 0.742 cycle
   further on each line ([B] the numbers above);
2. low-passed (a 13-dot raised cosine [F]);
3. averaged with the line before as the delay line does (a line before whose trap
   was in adds nothing);
4. added to the line's chroma at the line's own gain: the LUT/MAME and AppleWin
   pipelines in `paintPendingBurst`, the OE CPU demod in its row loop (a frame
   with such lines already goes to the CPU twin). Both multiply the amount by
   `kMonitorSaturation`: the cross-colour goes through the same colour control as
   the picture's chroma.

- **Size**: a texture with no mean, and nothing on a flat area. Peak 0.094 of
  white on a two-dots-in-four pattern from `palCrossColour` at the default amount
  (`colour_burst`), so 0.07 on screen at saturation 0.75; a quarter of orange's
  own chroma at either saturation (0.094 / 0.376 at 1.0, 0.07 / 0.282 at 0.75).
- **The amount is a CRT setting**, CRT Settings ▸ Signal ▸ Cross-colour
  (`pal_cross_colour`, 0-1, default 0.5 = `kCrossColourGain`; 0 draws none): how
  much of a 3.56 MHz component the decoder's chroma band-pass passes is the one
  figure of this model nobody measured [F], so it is the user's.
- **The frame's starting phase is fixed**: on the iron the Apple's carrier is not
  locked to its lines and the texture crawls from frame to frame — a still
  picture is one instant of it [F].
- The five-bar picture's bar means are unchanged by it (luminance ×1.15 / 1.20 /
  1.22 / 1.18, chroma ×0.70 / 0.79 / 0.85 / 0.78 — measured at saturation 1.0;
  not re-measured at 0.75).
