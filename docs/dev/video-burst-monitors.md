# Burst monitors: how a monitor answers a short or missing colour burst

Given the burst states of each line, which lines does each modelled monitor show in colour, grey or inverted, and how well is that known?

Files: `src/BurstMonitor.h/.cpp` (every constant graded there). The burst itself and what the pipelines paint: [colour burst](video-colour-burst.md). The A.C.C. and hues: docs/dev/display-pal-encoder.md § PAL //e colour encoder.

## The choice

The Apple's side is one; the answer to a shortened or missing burst is a model per
monitor. CRT Settings ▸ Monitor shows the ones the machine's colour circuit admits
(the PAL //e's encoder, `palEncoder_`; a //c PAL or a ][+ on 50 Hz has the timing
and not the circuit). A PAL //e chooses between two (setting `pal_monitor`,
`Apple2Display::setPalMonitor`, `pom2::PalMonitor`); every other machine has the
one NTSC monitor, shown and not chosen. The two reference monitors are the JVC
TM-1010PN, the unit that served to calibrate POM2's JVC model, and the Philips
CM8802.

| Monitor | Standard | Model | Grade |
|---|---|---|---|
| JVC TM-1010PN (`jvc_tm1010pn`, default) | PAL | `PalDecoder`: line by line, a Schmitt-and-recharge identification, a killer, an A.C.C. | [A] the photographs taken for POM2; [B, by analogy] the Matsushita patents; [F] the values |
| Philips CM8802 (`philips_cm8802`) | PAL | `PhilipsCm8802`: for the whole frame, colour cut when fewer than 50 lines carry a burst or an odd number carry none; any burst counts, however short; the identification corrects the V switch at once when its filter is empty, else after 48 wrong lines | [D] AccurApple @ 15ed7739 `src/gfx_tv3.rs:75-336` (AGPL-3.0), its author's fit to his own monitor ("almost pure guess based on tests"), restated from the description, no code taken; [B] TDA4510 product specification (1986) p. 4 for a killer that counts fields |
| AppleColor Composite Monitor IIe | NTSC | `NtscColourKiller`: a leaky level, +4 per gated burst state (hpos 15-16 only), −5 per line with none, on above 96, off below 60 | [D] GSSquared @ e569985e `AppleColorKiller.hpp:21-77` (GPL-3.0-or-later), its author's fit to photographs of an NTSC //e on that monitor |

Hues, saturation and an ordinary picture are the same on every monitor: nothing
measured tells two apart there. The other hosts take the same choice, spelled as
the setting is (`palMonitorKey` / `parsePalMonitorKey`), the JVC by default: the
SDK (`Core::setPalMonitor`), the libretro core (option `pom2_pal_monitor`),
`pom2_headless --pal-monitor` (its screenshot) and the corpus manifest's
`pal-monitor` line.

Codes per line: `Normal`, `Killed`, `VInverted`, `VCancelled` (B-Y only),
`Reduced` (chroma partly there: coming back after the killer releases, or fading
out after a cut). The numbers (`LineColour`: gain, R-Y factor) go to the
pipelines.

*Not offered, with why.* A "TDA3560-kind" decoder (the JVC's model without the
recharge mechanism): no monitor stands behind its numbers. AppleWin's immediate
kill on 50 Hz (@ 0aee064a) is an emulator's shortcut, not a monitor.

## Steady state, and patterns that never settle

The model runs over the frame three times before it answers, so a re-rendered
frame is byte-identical and a repeated effect is shown as the monitor has settled
on it. The transient of a mode change is not modelled [F].

Some patterns never settle on the JVC model (the first found by a fuzz of 6 000 frames;
the list is not closed; an odd number
of burst-less lines in the frame does settle, where the Philips cuts such a frame
whole):

| Pattern | Walk |
|---|---|
| TEXT on every third line, full bursts between | grey with nine PAIRS of inverted lines (gain 0.28, then a fading 0.12 line from `kCutLines`), moving three lines a frame, period 7 |
| a burst-less line every 5th, full bursts between | period 2 for most phases of the frame's wrap: a pair of inverted lines every other frame, 25 Hz |
| every 6th, 3-state bursts between | period 3, every visible line killed (only the state walks) |
| every 7th | period 2, visible |
| every 8th | period 5, every line killed |

Such a frame is shown as ITS step of the walk (`monitorLineChroma`'s `frameIndex`,
the emulated frame's number): after the three settling passes, a fourth that
leaves the state elsewhere starts a search for the walk's period, at most 64
frames, and the frame is read `frameIndex mod period` passes on. So the lines
crawl, and a frame painted twice is still the same bytes (pinned `colour_burst`).
[F] What a real monitor shows there is not known: this is the model's own answer,
followed frame by frame.

## JVC TM-1010PN (`PalDecoder`)

### Per line

1. The decoder's PAL switch steps; the Apple's steps once per CLRGATE' fall (an
   even count leaves them one apart).
2. The detector reads `ident` against that relative phase into a one-pole
   integrator, the voltage on the killer's capacitor.
3. Below −`kIdentLow` an identification error is found: the capacitor is recharged
   (`kRecharge` a line, the detector still pulling against it) and the flip-flop
   toggles when it is back above `kIdentHigh`. Until then the flip-flop is still
   wrong: that is the long grey after inverted lines.
4. The killer acts below `kOff` and releases above `kOn`; the colour is also
   **muted while a recharge runs**. Trap: left to the killer, which releases at
   `kOn`, the still-inverted colour comes back for about eight lines before the
   toggle, a second inverted band no photograph shows; a fit on half-rises alone
   does not see it. [F] that the IC mutes: no document says so; the photographs
   show grey there.
5. Cut, the colour fades out over `kCutLines`. Releasing lets the saturation
   voltage climb back over `kSatRampLines`, from the bottom when the fade had
   finished, else from where the fade stood ([F], no photograph: pinned by
   `colour_burst`'s short-cut case); chroma only shows above `kSatThreshold` of
   the way.
6. R-Y comes out as (relative + previous line's)/2.

A brief loss of burst on a locked JVC can leave the picture in colour: phase
recovers on a full burst within two lines while identification remains strong. [F]
the duration and circuit mechanism are estimates. Predicted for a run of N
burst-less lines between full bursts:

| N | Predicted |
|---|---|
| 1, and every even N | colour kept (the hold, then the parity of the two switches); from N = 10 it begins to fade inside the run |
| every odd N from 3 | an identification error: 8-10 lines of inverted colour, 12-14 lines under half gain in all |

So a screen of 1, 2, 3, 4 and 8 burst-less lines shows a grey band after the 3
only: the parity rule (`falls`), not an artefact of the two-line counter, whose
re-arm on a run's fourth line never resets the switch (the detector has decayed
under the Schmitt's high level by then). [F] Nothing photographed covers N > 2.

### What the photographs show

[A] Real PAL //e + JVC TM-1010PN, photographs of 2026-11-28 (private test program;
per-line profiles measured on them):

- 2-state bursts on every line: killer; 1-state: R-Y negated; 3-4 states and TEXT
  ending on hpos 11-13: normal colour.
- The killer is **per line** (AccurApple's 312-line window does not apply to this
  monitor): after a run of 2-state lines, full bursts bring colour back **7 ± 1
  lines** later, a flat grey band, then a ~2.5-line rise (dot texture ends at line
  151.3, chroma half-rise at 158.3; 1.85 photo pixels per line, ±1 pixel on each
  edge).
- After a run of 1-state lines, the negated colour holds ~3 lines, then ~12 lines
  of grey, then normal colour (two photos: 44.3 / 56.2 after a run ending on line
  40; 119.4 / 131.4 after one ending on 116).

[A] Same machine and monitor, photographs of 2026-12-02 (a five-bar test picture,
CHROMA at its centre detent; the burst changed 16 lines before the first visible
line and kept to the bottom), **how long the killer takes to ACT**:

- 2-state bursts: the first visible line is already grey, so 16 lines suffice.
  That 15 would not is a further report, not a photograph [F].
- 1-state bursts: grey down to visible line 8, the negated colour rises over lines
  9-12 and holds to the bottom (half-rise at 10.6 ± 0.6: four bars, two
  photographs).

### Constants and fit

[F] All nine are fitted to those photographs at once; they are measurements of this
monitor, not published values.

| Constant | Value | Meaning |
|---|---|---|
| `kIdentLines` | 4.9 | detector time constant, lines |
| `kIdentLow` / `kIdentHigh` | 0.074 / 0.20 | Schmitt: error below −0.074, toggle above +0.20 |
| `kRecharge` | 0.135 | recharge a line |
| `kOn` / `kOff` | 0.064 / 0.060 | killer releases above / acts below |
| `kSatRampLines` / `kSatThreshold` | 8.4 / 0.77 | saturation ramp, lines / floor |
| `kCutLines` | 6.5 | fade of a cut, lines |

| Transition (lines after the run, half rise or fall) | Photographs | Model |
|---|---|---|
| 1-state colour appears (visible line) | 10.2 | 10.4 (10.35 with the A.C.C., whose gain is above 1 there) |
| colour back after 2-state lines | 7.5 | 7.4 |
| negated colour ends after a 1-state run | 2.7-4.2 | 3.2 |
| normal colour back after it | 14.9-16.1 | 15.4 |

The model's figures are the decoder's alone, and the photographs' are converted to
the model's own count: that is why they differ from the raw readings above. Full bursts bring the A.C.C.'s gain
back to exactly 1 on their first line, so the returns are the killer's alone.

**The 16-line kill sits on an edge, by construction.** The killer itself acts about
ten lines after the full bursts stop, and the fade spends the margin. With a
15-line lead of 2-state bursts a trace of colour is left on the first visible line
(gain 0.077 from the decoder, 0.079 with the A.C.C.), none with 16, which is the
15/16-line report; with burst-less lines a 15-line lead leaves no trace (14 does).
Each constant moved by ±5 % in turn keeps the steady states and the four
transitions (each moves by a line at most), but **not the 16-line kill**:
`kIdentLines` ×1.04 already leaves gain 0.08 on the first visible line with a
16-line lead (the other eight at ±5 % keep it).

[F] What in the IC makes the fade: the saturation control's capacitor discharging
is the likely reading. Not settled: the recharge's real current and the time the
decoder can hold phase through a dropout. Settled by: a scope on the AN5625N's pin
13 across a transition.

### Tried and rejected: do not refit without a new mechanism

| Model | Why it fails |
|---|---|
| One integrator, mirrored correction. Integrator 9 lines, flip 0.06, on 0.03, off 0.02, ramp 12, floor 0.75 | takes 37 lines to kill (the top 21 stay coloured); 1-state colour's half-rise at visible line 19.0 (photographs 10.6 ± 0.6); 2-state recovery +3.7 lines late (line 162 against 158.3); negated colour ends 1.0 line after a 1-state run (photographs 2.4 and 3.9); the 1-state one ~2 early (42 / 54 against 44.3 / 56.2; 118 / 130 against 119.4 / 131.4): one integrator cannot make the second band (flip + recovery) as much longer than the first as the photographs show |
| The same at 6 lines, flip 0.06, on 0.05, off 0.04, ramp 10, floor 0.70 (best of a grid of 21 079 sets that keep the 16-line kill and the steady states) | the kill is right (16 lines), 1-state half-rise at 8.9, 2-state recovery 7.7 lines against 6.4-7.0 (10.0 with the row above); but after a 1-state run the negated colour ends at once (0.2 line; photographs 2.4 and 3.9) and normal colour is back 4.4-5.6 lines early (9.6 lines after the run against 14.0 and 15.2). Counted from the end of the dot texture; in the model's own count, the four of the table above: 8.5 / 8.5 / 0.5 / 10.5 |
| Ten variants: separate rising / falling time constants, a saturation voltage that falls over some lines, a second pole on the killer's decision, a bistable correction that leaves the capacitor's voltage where it is (the more physical reading) | none holds the four transitions: the kill must take 16 lines from full bursts (ident 0.42 toward 0.013) and the negated colour survive 3.5 lines of full bursts in the wrong phase (0.089 toward −0.42), a stronger drive answered more slowly, which no single-pole detector does, whatever its two slopes. Best set (physical correction, six constants), in the order of the table above: 9.85 / 8.85 / 0.5 / 11.85 (normal colour still 3.65 early, and a 15-line lead no longer leaves the first visible line coloured) |
| The saturation voltage itself falling on a cut (linear, over nine lines, or as one RC both ways) | meets the third transition only on a knife's edge: a 5 % change of any constant breaks the 16-line kill (the fall and the kill ask opposite things of one ramp); the voltage is not at the bottom when a recharge ends, and the returns jump by 2.5-5 lines at a 5 % change |
| The A.C.C. gain reaching the identification's burst | a refit holds the four only on the same knife's edge |
| The passive RC alone: a clamped leaky integrator at 159 lines (worked by hand) | the 16-line kill squeezes every threshold within 10 % under the clamp, the correction and the release then follow within a line or two, and colour comes back after inverted lines as fast as after killed ones, where the photographs show it 8 lines later |

### Evidence for the circuit

**The monitor's IC is a Panasonic AN5625N, not a TDA3560.** [B] JVC service manual
No. 51180 (Jan. 1997), schematic p. 12 and parts list, read on the page image
(archive.org item `manual_TM1010PN_JVC`): IC303 AN5625N, a 1H delay line (DL302),
a 4.43 MHz crystal (X301).

| Pin | Function | Parts |
|---|---|---|
| 13 | "colour killer filter" (9.5 V) | C325 0.015 µF and R357 680 kΩ to ground: 10.2 ms, **159 lines** |
| 12 | "APC filter" | C323 0.01 µF and C324 10 µF in series with R350 22 kΩ |
| 10 | "ACC filter" | C320 0.47 µF with R347 220 kΩ (103 ms; topology not fully traced) |
| 14 | burst gate pulse | |

[B] Panasonic "ICs for TV", AN5625N pp. 292-294 (page images): blocks ACC Det.,
Burst Gate, Color Killer Det. (pin 13), APC Det., Line Ident., Static Flip-flop, 1H
Flip-flop (the Killer Det. feeds the Line Ident., which feeds the Static Flip-flop,
beside a free-running 1H Flip-flop); killer level 38 / 43 / 48 dB under a 150 mV
colour bar; APC pull-in ±500 Hz min; **no ident pin**: the identification is
internal and the killer's filter is the only external time constant on that path.
No text at all on how the killer decides, its delays, how the identification sets
the flip-flop, or short bursts.

The passive constants are 15-32 times the fitted ones (159 lines against 4.9 on the
killer, ~1600 against 110 on the A.C.C.): the IC's own currents set the real rates,
and they are not published. [F] Settled by: the AN5625N's internal schematic (a
Matsushita patent, a chassis training manual), or a scope on pin 13 across a
transition.

**The recharge.** Two Matsushita patents describe circuits of that shape ([B, by
analogy]: neither names the IC):

- US 4,300,155 (priority 1979; page images read): two flip-flops, the H/2 one never
  corrected, the static one reversed "exactly once when detecting a mistaken
  demodulating polarity", and one filtered node carrying both the killer's level
  and the identification's.
- JP H06-083456 B2 (1987; read as OCR of the Japanese text with a machine
  translation, the drawing not seen), the conventional circuit it starts from: the
  detection is held on one capacitor; a killer comparator reads it; a Schmitt
  trigger reads it too, and on an identification error, the voltage having fallen,
  a transistor **charges the capacitor until the comparator reverts, and only
  then** is the pulse produced that toggles the flip-flop.

**The rest is an analogy from another maker's IC**: what a PAL decoder of that
generation does, not evidence for this one. [B, for that other IC] Philips data
book 1986, TDA3560: the burst is keyed by the sandcastle "just after the sync
pulse", ~4 µs (the Apple's whole window); identification is a synchronous H/2
detector on a 330 nF capacitor; "when the colour killer is active, the saturation
control voltage is reduced to a low level ... Colour switch-on can be delayed by
proper choice of the time constant for the saturation control setting circuit",
saturation being linear over a 2-4 V control range; the A.C.C. is "synchronous
detection ... followed by a peak detector" (a short burst lets the held peak leak
and the gain climb down the picture, modelled:
docs/dev/display-pal-encoder.md § PAL //e colour encoder); the PAL switch is a bistable stepped every line and set by
the identification; the delay line averages each line with the one before. Two
details do not carry over: this IC has no 330 nF ident capacitor and no sandcastle.

## Philips CM8802

Its decoder is a **TDA4510**: AccurApple's author says so, and the CM8833's service
manual (archive.org `philipscm8833sm`, read on the page image) has a TDA4510V2 as
IC501, with 100 nF on the identification/killer filter (pin 14) where the data
sheet draws 22 nF. That the CM8802 shares that chassis is **inferred** from their
common user guide: no CM8802 schematic was found.

[B] The data sheet: "The colour-on delay, two or three field periods after
identification of the PAL signal, is achieved by a counter. The colour is switched
off immediately or at the latest one field period after disappearance of the
identification voltage": a killer that counts fields, which is the whole-frame
answer of the model, and nothing like the JVC's line-by-line one.

Not taken from AccurApple: its Apple side (POM2 keeps Sather's rule, the V switch
steps on each CLRGATE' fall), and the 40.5° rotation it gives a coloured line that
has no burst: its author does not know the mechanism, and POM2's pipelines carry a
gain and an R-Y sign per line, not a hue [F, not modelled].

Consequences, not measurements [F]: 1- and 2-state bursts on every line show NORMAL
colour on this monitor (they "have a burst"), where the JVC inverts and kills; one
burst-less line cuts the whole frame's colour (an odd count). Bands of graphics
separated by 2, 1 and 1 burst-less lines come out right, right, inverted, right:
the author's real-CRT check ("blue, blue, mauve, blue"), pinned in `colour_burst`.
Settled by: photographs of the five-bar picture on a CM8802.

## AppleColor Composite Monitor IIe (NTSC)

[D] GSSquared @ e569985e `AppleColorKiller.hpp:21-77` (POM2's constants are that
file's own), fitted by its author to
photos of an NTSC //e on an AppleColor monitor: the gate sees hpos 15-16 only, +4
per gated state, −5 per line with none, on > 96, off < 60, cap 716. Pinned: after
100 full lines colour holds 131 more (its issue #217); an isolated burst-less line
keeps colour. [D] AppleWin @ 0aee064a (window h12-15, `NTSC.cpp:98-99, 581-584,
2071-2090`) and MAME @ 20859be2 (no burst model) differ.

- The author's photographs are of "a IIe with AppleColor IIe monitor" (issue #217),
  the platinum A2M6021, which Apple's Service Technical Procedures (vol. 2, rev.
  Aug 88, page image) list as built by one vendor only, series "H" ([D]
  crtdatabase: Hitachi). **Its chroma IC is not known**: no schematic is public.
- The author's own known gap: full-line graphics after text turn colour on at line
  7 on the hardware, line 13 in the model; and "other monitors will behave
  differently and there is no one right answer here".
- The series "S" Apple monitor (the IIc's; [D] Samsung) is another design: a
  reverse-engineered schematic (fredsa/apple-color-monitor-iie-a2m2056 @ 987a6435)
  shows a Toshiba TA7644BP with a killer filter on pin 13, and the data sheet gives
  a killer sensitivity (18 / 29 / 45 mV p-p of burst) but no time constant: a
  monitor that could be offered if someone measures it.
- [B] The Owner's Guide (p. 11): the 220/240 V AppleColor Composite Monitor IIe
  decodes NTSC/50 at 3.56 MHz and PAL/50 at 4.43 MHz. An Apple-branded PAL-capable
  monitor existed (A2M6021X), unmeasured.

## AppleWin GH#1443: Crazy Cycles part II on a PAL //e

French Touch's public demo, DIX's `CC_2015`. The issue's evidence, graded:

- [A, reported] tomcw, Enhanced //e on a Mitsubishi PAL TV (photographs in the
  issue): HGR Homer on the left with TEXT thrown on the right → the whole screen is
  black and white; TEXT on the left, HGR Homer on the right → colour. wiz21b's
  video of a real PAL CRT beside AccurApple shows the same. A TV, not the JVC
  monitor the decoder constants are fitted to: the answer only has to agree in
  kind.
- [D] tomcw's trace (AppleWin): the TEXT-left half throws TEXT at hpos 23 and
  graphics back at hpos ~51-54. POM2's own log of the frame agrees: TEXT-left
  throws `$C051` at hpos 23 and `$C050` at hpos 29-57; HGR-left throws `$C050` at
  hpos 21-23 and `$C051` at hpos 29-57, so TEXT stays on through the next line's
  burst window.
- [D] AppleWin's fix (bc7c6b2150 @ AppleWin master): its PAL colour TV no longer
  kills colour the instant TEXT is set ("TV's can take many lines"); the colour is
  decided from the burst window, as here.
- [E] MJ Mahon, quoted in AppleWin GH#763: analogue sets "take many lines of no
  burst to switch between colour and monochrome", the oscillator flywheeling
  through missing bursts: the shape of the per-line decoder above.
- [A, reported] fenarinarsa in GH#763: a real PAL machine shows MIXED text white,
  the LS175 cut ([colour burst § PAL //e](video-colour-burst.md#pal-e)).

POM2 gives both halves with nothing added: HGR-left lines carry TEXT through hpos
13-16, so no line has a burst and the PAL decoder kills the colour (the Homer half
striped grey, the Apple's trap being out too, as TEXT stood at sync); TEXT-left
lines have TEXT off in the window, full burst, colour. Pinned in the corpus
(`dix-auto` checks `crazy-cycles-hgr-left` / `crazy-cycles-hgr-right`, blessed
2026-11-29 after checking both pictures). The one recorded corpus frame the current
JVC constants moved is `dix-auto` `scroll-scroll-scroll` (DIX's Scroll Scroll
Scroll: the last five lines, under its TEXT band, by a few codes of chroma on a few
pixels).
