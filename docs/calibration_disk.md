# The calibration disk — real monitors against POM2's models

*(Built 2026-12-16. Nothing on it has run on a real Apple II yet: every
picture and every prediction below is POM2's, or MAME's where said.)*

A bootable 5.25" disk for an Apple //e on a composite monitor — PAL first,
NTSC as well — that shows 66 numbered test screens, each held steady by a
beam kernel exact to the cycle. An owner photographs (or films) the screens
on the real machine; the photographs settle what POM2 only estimates about
monitors (`BurstMonitor.h`, `PalColourEncoder.h`, `ColourBurst.h`; the
constants table of [DISPLAY-015](backlog/display.md#display-015)), and the
same disk run in POM2 gives the picture to compare. It is also a bench for
anyone who races the beam: screen F1 puts two soft-switch accesses on any
hpos of any lines, live.

It is the "proposed measurement disk — POM2 PAL Calibration" of
DISPLAY-015, and the photographed half of
[measurement_disk_plan.md](measurement_disk_plan.md) (§ 1, "where
mid-line switches land"); the QR-code results disk of that plan is another
disk, not built.

## Files and build

| Path | What |
|---|---|
| `tools/calibration/patterns.py` | THE pattern table: every screen, its picture commands and every soft-switch access, in one place; writes `patterns.inc` (ca65 data) and `patterns.md` (the table below) |
| `tools/calibration/calib_iie.s` | the //e build: includes the modules below in one assembly |
| `tools/calibration/engine.inc` | memory map, zero page, the status block the ctest reads, macros |
| `tools/calibration/machine_iie.s` | the only machine-specific file: //e identification, `$C019` frame measurement, the beam lock. Another machine (a //c) supplies its own with the same three promises written at its top |
| `tools/calibration/kernel.s` | the line-routine compiler, the frame program, the VBL routines (key poll, per-frame hooks) |
| `tools/calibration/screens.s` | contents page, header, help overlay, key dispatch |
| `tools/calibration/bench.s` | F1, the free bench |
| `tools/calibration/draw.s` | picture command interpreter, line marks, the two HGR fonts |
| `tools/calibration/calib.cfg` | ld65 map: code at `$6000`, variables in text page 2 |
| `tools/calibration/build.sh` | the build: `build/calibration/calib.bin`, `calib.dsk`, `patterns.md` |
| `tools/calibration/calib_payload.bin` | the committed build product the ctest boots (CI has no ca65) |
| `tests/calibration_disk_test.cpp` | ctest `calibration_disk` |

```bash
tools/calibration/build.sh            # -> build/calibration/calib.dsk (needs ca65, ld65, python3, build/pom2_disk)
tools/calibration/build.sh --update   # after changing a source: refresh calib_payload.bin, commit both
tools/calibration/build.sh --check    # = ctest calibration_payload_current (registered only where ca65 exists)
```

No ca65 or ld65: the script says so and exits 0. The build is
deterministic (the same sources give the same bytes; `--check` compares
them). The disk is `pom2_disk boot calib.dsk calib.bin --load 6000`: POM2's
own loader (`DiskBuilder.h`), no Apple code, 85 sectors on tracks 1-6. It
works with Apple's boot PROM and POM2's own. It is a build product: it is
not tracked and not in any package.

In POM2: `POM2 build/calibration/calib.dsk` with the profile "Apple //e
Enhanced PAL (50 Hz)" (or Unenhanced PAL for an NMOS 6502, or an NTSC //e),
or headless:

```bash
build/pom2_headless --iie --pal --pal-monitor jvc_tm1010pn --disk build/calibration/calib.dsk \
    --no-setup --type 3:C --type 4:5 --frames 520 --screenshot c5.ppm
```

(The disk takes about 5 s to load at the Disk II's speed; a key typed
earlier waits in the latch.)

## What the volunteer does

1. Power the //e on with the disk in drive 1. After a few seconds the
   contents page appears: the machine found (`//E ENH 65C02 AUX`), the frame
   length measured on `$C019` (`FRAME = PAL 20280` or `NTSC 17030`), and the
   66 screens in three columns: number, short name, `P` photo / `F` film /
   `L` look, `*` = needs the auxiliary 64K.
2. Keys, anywhere: **SPACE** or **→** next screen, **←** previous, a
   **letter** A-F the first screen of that group, then **digits** (B, 1, 4 =
   B14), **ESC** the contents page, **RETURN** the help overlay on or off
   (the header's three lines become: what to do — PHOTO / FILM / LOOK with
   the exposure for this standard — and two lines of instruction; it stays
   on from screen to screen until RETURN again).
3. Each screen holds still until a key. After a key the picture is redrawn
   (about half a second of garbage, then the beam lock takes up to 8 frames).
4. Never writes to the disk: no drive write switch is in the code; the
   motor is switched off at start. A ][ / ][+, a //c or a IIgs get a message
   and nothing else (the //c's `$C019` is a latched VBLINT: another lock,
   another disk, sharing this engine). A frame that is neither 20280 nor
   17030 cycles (an accelerator left on) is refused with a message.

## How to photograph

A phone on automatic exposes a bright tube too long: the whites clip, and
clipped whites carry no colour and no line structure. So:

- **Manual exposure**, about **1/25 s on PAL** (two fields' worth: 1/50 s
  would catch half a frame and a dark band) or **1/30 s on NTSC**; longer is
  fine in multiples (1/12.5, 1/6). ISO low; aperture so that **the white
  bars are not clipped** — check the histogram, or bracket one stop under.
- **Fixed white balance** (daylight or 6500 K), never automatic: the
  automatic one "corrects" the very colours being measured.
- **The whole screen and the bezel** in the frame, facing it, no zoom tricks;
  then a **close-up** where the screen says CLOSE-UP (A5, the D group).
- **Monitor knobs at their centre detents** (colour, tint/hue if any,
  brightness, contrast, sharpness); write down any that has no detent.
- **FILM** screens: 50 frames per second or more on PAL (60 on NTSC), or a
  slow-motion mode; 25/30 fps at least. Keep the phone still.
- Note with the photos: the machine (//e enhanced or not, PAL or NTSC, the
  board revision if known), the monitor (maker, model, serial number) and
  the screen numbers.

## The beam kernel (what the cycles mean)

**Position convention.** Every hpos here is POM2's: 0-64 within the
65-cycle line, counted at the cycle of the bus access (the 4th cycle of
`LDA abs` / `STA abs`). HBL is hpos 0-24, horizontal sync 9-12, the colour
burst states 13-16 ([B] Sather, *Understanding the Apple IIe*, Fig. 8.5 and
Table 3.2; `ColourBurst.h`), the first visible byte is fetched at hpos 25.
Lines 0-191 are visible, 192 to 311 (PAL) / 261 (NTSC) are vertical
blanking. Where a switch shows on screen is `DEV.md` § Beam-racing's table
(PAGE2 / HIRES / 80COL column = hpos − 24, TEXT / MIXED hpos − 23, …).

**The lock.** `$C019` is polled until the display, then until VBL; from that
read (0-6 cycles after the edge) each further read is placed exactly F − 1
cycles after the last (F = 20280 or 17030), so it slides one cycle earlier
per frame until it sees the display again — at hpos 63 of line 191, one
cycle before the first read that reports VBL (POM2's `$C019` edge, [A]
arekkusu42's BEAMPOS, DEV.md § Beam-racing). At boot the same code proves F:
a read at E + F − 1 must see the display and one at E + 2F the blanking.

**The frame.** Then the kernel never looks at `$C019` again: every line of
the frame runs one 65-cycle routine called by JSR (6 + 53 + 6 cycles), from
line 200 round to line 199, then a JMP back; interrupts are off. The routine
for line L starts its JSR at hpos *o* of line L (o is per pattern, column
`o` below; negative = on line L − 1), so an access at body cycle b lands on
hpos o + 6 + b; o is chosen so that every access of the pattern fits
(body cycles 3-52, never 51, accesses at least 4 cycles apart). The routines
are compiled at run time from the pattern's (hpos, switch) pairs. The same
instructions take the same cycles on an NMOS 6502 and a 65C02 (LDA/STA abs,
`LDA (zp),Y` with no page crossing, `STA abs,X` on `$C00x` whose dummy read
is a keyboard read, NOP, BIT zp, LDX/DEX/BNE loops that never cross a page;
no read-modify-write abs,X, no decimal mode, no `JMP (ind)`).

**Every frame**, at line 192 (VBL), the *base state* is set: TEXT off at
hpos o + 9, then MIXED off, PAGE2 off, HIRES on, AN3 on (no double hi-res),
80COL off, ALTCHAR off, 80STORE off, 4 cycles apart ("192: base" in the
table; "base but …" lists what a pattern changes). The key poll is the
routine of line 200; screens E1-E5 run a per-frame hook in lines 201-204.
Everything else happens only where the table says.

**Each screen's furniture**: the big pattern number (3x5 font, a pixel = 7
dots x 6 lines) and three lines of small text (a pixel = 2 dots x 2 lines)
in lines 0-31 — title, parameters, standard + frame + CPU — a colour strip
(green, violet, orange, blue, white) in lines 34-38 as an undisturbed colour
reference, and the line marks: a white tick at bytes 0 and 39 every 8 lines,
the line number at bytes 1-3 every 16 lines, all in white (luminance), so
they read on any monitor and in monochrome. In lo-res and double hi-res
bands the numbers cannot be drawn in luminance (blocks; 14 MHz strokes come
out coloured), so those bands carry the ticks only; the text bands carry
them as characters (`-` and the digits).

## The screens

Group by group: what each screen settles, and how to read the possible
outcomes. "Settles" names the POM2 constant or question; the grades are in
the files named.

### A — references (photo)

| Screen | Settles | Outcomes |
|---|---|---|
| A1 HGR colours (both blacks, both whites) | `PalColourEncoder.h` `kVOverU`, `kMonitorSaturation`, the latch alignment; on NTSC the four hues | hue and saturation of each bar against POM2's capture; WH0/WH1 and BK0/BK1 the same except a half-dot shift |
| A2 LORES 16, A3 DHGR 16 (aux) | the PAL encoder's 16 colour words (`palenc::palette`), the latch phase (bit i ↔ D(3 − i)) | each bar's hue; the whole sequence rotated by one = another latch phase; on a real //e LORES n and DHGR n should match |
| A4 geometry | `CpuClock.h` PAL picture aspect; overscan per monitor | the width of the 280 dots against the height of the 192 lines (grid cells are 28 dots x 24 lines); how many dots and lines the bezel hides on each side; the centre cross against the bezel |
| A5 luminance / bandwidth | the PAL //e's 3.56 MHz trap (`kTrapOutStripeContrast`), the monitor's luminance bandwidth and traps | ALT A / ALT B (alternating dots) flat or striped; 1DOT visible as dots or smeared; the finest of 2/3/4-dot bars still resolved; CHECK 1/2 (phase flipped each line) |
| A6 / A7 white windows | beam limiting and blooming (no POM2 constant: [F] behaviour) | size and black level of the small window against the large one at the same exposure; width of A7's 1-line and 7-dot black gaps |
| A8 / A9 MIXED text, 40 / 80 columns (A9 aux) | NTSC: the MIXED band's coloured text (DEV.md § Colour burst per scanline, "NTSC"); PAL: no chroma under text (GR+2 clears the latch) and the monitor's cross-colour (`palCrossColour`, [F]) | NTSC: coloured fringes expected; PAL: any colour in the text rows is the monitor's cross-colour |

### B — burst lost after a stable lock (photo)

The picture is the five bars (green, violet, orange, blue, white) from line
40 to the bottom. A burst is removed from a line without touching its
picture: TEXT on at hpos 11 and off at 18, both inside HBL, so the gate sees
TEXT for states 12-18 (all four burst states gone) while the 3.56 MHz trap,
clocked at sync (hpos 9) from GR two states after the access, still sees
graphics (`ColourBurst.h` `kTrapClockHpos`, `kGrLagStates`; hpos 11 is
outside the uncertain 7-10 range).

| Screen | Settles | Outcomes |
|---|---|---|
| B1-B7: no burst on 1, 2, 3, 4, 8, 16, 32 lines from line 64 (even); B8-B14 the same from 65 (odd) | `BurstMonitor.h` `PalDecoder`: the detector, killer thresholds, the saturation recovery (`kSatRampLines`, `kSatThreshold`), `kCutLines`, the identification; the NTSC killer constants | colour kept through the gap / killed for some lines then back (count the lines from the marks) / lost to the end of the frame; grey or wrong hue in between; even and odd starts differ only if the decoder's PAL switch matters |
| B15: no burst from 64 to the bottom | the killer's ACT time (the 2026-12-02 measurement on the JVC) on other monitors | lines between 64 and the first fully grey line; a fade or a cut |
| B16: no burst in VBL only (TEXT on line 192 hpos 11 → last line hpos 30) | whether the decoder needs bursts in blanking (the steady-state assumption) | full colour from line 0 = it holds over VBL; a grey or odd top band = it does not |
| B17: no burst in VBL and lines 0-95 | the release after a long kill without a frame of lock (`kOn`, `kSatRampLines`) | lines from 96 to full colour; the hue of the first coloured lines |

POM2's prediction (contact sheets): on the **JVC TM-1010PN model**, 1-4
lost lines give a few lines of shifted hue (the delay line averaging with
the next line) and colour back; 8 lines a longer shifted band; 32 lines a
grey band from about line 72 that ends about 8 lines after the burst is
back; B15 grey from about line 76 to the bottom; B17 grey to 96 then colour.
On the **Philips CM8802 model** ([D], another emulator author's) an odd
number of burst-less lines cuts the whole frame to grey (B1, B3, B8, B10,
…), an even number keeps the colour — even 128 lines (B15). On **NTSC**
(GSSquared's AppleColor killer, [D]) the colour holds through every B
screen, B15 included (after a long lock the killer needs about 131
burst-less lines, more than the 128 left below line 64); B17 keeps colour
to about line 58, is monochrome from there, and the colour is back a few
lines after 96. C screens: no change on NTSC (that killer sees only states
15-16 and needs many lines).

### C — partial bursts (photo)

A TEXT access at hpos h is seen by the gate from state h + 1
(`kBurstTextLag = 1`): TEXT off at 13, 14, 15 leaves the last 3, 2, 1
states (the leading ones cut, "LATE"); TEXT on at 14, 15, 16 keeps the
first 1, 2, 3 ("END CUT"); TEXT on at 6 then off at h is the sweep.

| Screen | Settles | Outcomes |
|---|---|---|
| C1-C3: 3, 2, 1 states on line 64 only (TEXT on at 9 / 10 / 11, off at 13 / 14 / 15) | `kVSwitchTauStates`, the identification on an isolated line | no change / one grey line / inverted (wrong hue) lines, and how many |
| C4-C6: the same, line 64 to the bottom | `kBurstTextLag` (on the JVC: 3 states normal, 2 killed, 1 R-Y inverted); the A.C.C. (`kAccDetectStates`, `kAccPeakLines`, `kAccLoopLines`) | normal / grey / V-inverted (orange and blue swapped towards yellow-brown and blue-violet, green and violet towards green and magenta) / a saturation ramp down the picture |
| C7-C9: no burst on 64, then 3 / 2 / 1 states on 65 | the identification after a missing burst followed by a short one | as C1-C3, after a missing line |
| C10-C12: 1, 2, 3 states, the END cut, 64 to the bottom | the R-Y reversal at the START of the burst (`kVSwitchTauStates`) | the same picture as C6-C4 for the same count = the reversal does not matter; a different one = it does |
| C13: sweep, TEXT off at hpos 10 … 18, one 4-line band each, 12 lines of full burst between | `kBurstTextLag`: the first hpos that changes anything | with lag 1: hpos 10-12 nothing, 13 three states, 14 two, 15 one, 16-18 none |
| C14-C22: the sweep, one hpos per screen (10 … 18), 64 to the bottom | the same, with room to recover | as C13, one answer per screen |

TEXT on at hpos 9 or 10 (C1, C2, C4, C5, C7, C8) is inside the range where
the trap's clock edge is not known ([F], `kTrapClockHpos`): under POM2's
model (edge at hpos 9) the trap stays in; a dot texture on those lines in a
photo says the trap clocks later — a second answer from the same photo. The
sweep's TEXT on at 6 puts the trap OUT on its lines under any edge: the dot
texture there is expected.

POM2's prediction: on the JVC model C4 (3 states) keeps the colour, C5 (2)
goes grey from about line 76, C6 (1) gives a grey band then V-inverted
colours to the bottom — the three 2026-11-28 photographs this model was
fitted to — and C10 the same as C6; on the Philips model none of the C
screens changes the picture.

### D — mode-switch seams (photo, close-up)

Each line from 40 sets the left mode in HBL, then throws the switch at hpos
30 + b in band b (lines 40 + 8b to 47 + 8b, b = 0-18): the seam moves one
byte column per band, through every column phase. The pages hold
distinguishable bytes: HGR page 1 even columns black, odd white (`$00`,
`$7F`, bit 7 clear); HGR page 2 even white, odd black, bit 7 SET (`$FF`,
`$80`: delayed half a dot); text page 1 even `$00` (TEXT: inverse `@`, a
white cell; LORES: black), odd `$AA` (TEXT: `*` on black; LORES: grey);
aux HGR white; aux text black. So the column at the seam tells which page /
mode it came from, a delayed byte shows its half-dot step, and a leftover
dot shows as a sliver.

| Screen | Left → right | Seam switch |
|---|---|---|
| D1 / D2 | HGR → LORES / LORES → HGR | HIRES off / on |
| D3 / D4 | HGR page 1 → 2 / 2 → 1 | PAGE2 on / off |
| D5 / D6 | HGR → TEXT / TEXT → HGR (TEXT on at hpos 18, after the burst) | TEXT on / off |
| D7 / D8 | LORES → TEXT / TEXT → LORES | TEXT on / off |
| D9 / D10 (aux) | HGR → DHGR / DHGR → HGR | AN3 off / on |
| D11 / D12 (aux) | 40 → 80 / 80 → 40 columns, TEXT | 80COL on / off |

Settles: `Apple2Display_Beam.cpp` `beamColForEvent` (the column offset per
kind: already [A] on the //e for PAGE2, HIRES, TEXT and AN3 from DIX, AppleWin
GH#656 and a logic analyser) on a monitor; the seam's dots, which POM2
decodes from the dots actually sent (DEV.md § Beam-racing, "A switch's seam
is decoded from the dots actually sent", colours [F]); and the column in
flight at a change of shift rate (DEV.md § Beam-racing, 2026-12-16).

POM2's prediction: the staircase moves one byte per band in every screen
(MAME's apple2ee gives the same column for D3's first band); **D1, D2, D7
and D8** show the column in flight — the last column of the old mode shifted
at the new rate: a HIRES or TEXT pattern squeezed to one dot per 14M (a
7 MHz alternation: grey, with a thin coloured sliver in POM2's picture,
D1/D8), a LORES pattern stretched (the green block at D2's and D7's seam).
D3/D4 and D5/D6 (same shift rate) have no column in flight. Still [F] in
POM2 and readable here: a **delayed** HIRES byte in flight (D1/D2 use page
1's undelayed bytes; F1 on page 2 gives the delayed case), and the
80-column and double modes (D9-D12).

### E — time (film)

| Screen | Settles | Outcomes |
|---|---|---|
| E1 / E2 / E3: 1 / 10 / 50 whole TEXT frames (no burst on any line) in every 100, the others the colour bars | the monitor's transient after frames with no burst — `BurstMonitor.h` models the steady state only ("Steady-state monitor", [F]) | frames (and lines) until full colour after the TEXT frames; whether it fades or cuts |
| E4: HGR page 1 and 2 every other frame (25 Hz each on PAL, 30 on NTSC): white/black, orange/blue, green/violet, white/orange | phosphor persistence and colour mixing (POM2's persistence setting, [F]) | visible flicker; the mixed colour of each pair; a 1/2 s photo shows the average |
| E5: an 8-line white bar moving down 2 lines a frame, wrapping in 40-191 | smear / persistence | the length and colour of the trail above the bar |

In the TEXT frames of E1-E3 the header is on the text page (rows 0-2, the
number at the top right).

### F1 — the free bench (look)

Two soft-switch accesses on chosen lines, live: **↑ / ↓** choose the field
(the `>` in the header), **+** (or `=`) adds 1, **-** subtracts 1, **>**
(or `.`) adds 8, **<** (or `,`) subtracts 8. The header shows

```
S1 C051 H1 11        first switch and its hpos
S2 C050 H2 18        second switch and its hpos (H2 <= H1: on the NEXT line)
L 064 N 008 P 01 PAL first line, number of lines, every P-th line, standard
```

Switches: `$C050-$C057`, `$C05E`, `$C05F`, `$C00C-$C00F` (reads for
`$C05x`, writes for `$C00x`). On lines L, L + P, … below L + N (visible lines
only), S1 lands at hpos H1 and S2 at H1 + span, span = (H2 − H1) mod 65 in
4-48 (values outside are skipped as you step). The kernel origin follows
(o = H1 − 9, or H1 − 10 when the span is 48): any hpos 0-64 is reachable.
Switches stay as left until line 192, where the base state is set again
(TEXT off, HGR page 1, …). The pictures: HGR page 1 the five bars, page 2
the complementary ones (blue, orange, violet, green, black — bytes with bit
7 set), text page 1 inverse spaces and `*`. Defaults: TEXT on at 11, off at
18, line 64, 8 lines — the B5 burst cut. Anything a demo coder wants to try
— a page flip at hpos 40, a TEXT window, an 80COL edge — is on the iron in
seconds, and the same keys give POM2's answer.

## The table — every access, as the kernel makes it

Generated by `patterns.py` (`build/calibration/patterns.md`); the ctest
checks every line of it against the frames POM2 runs, and the burst column
with POM2's own gate (`ColourBurst.h`, lag 1).

| ID | Do | Title | o | Switch accesses (line: hpos switch) | Burst states per line (POM2 rule) |
|---|---|---|---|---|---|
| A1 | photo | HGR COLOURS | -3 | 192: base | all 4 |
| A2 | photo | LORES 16 COLOURS | -3 | 40: 20 HIRES OFF; 176: 20 HIRES ON; 192: base | all 4 |
| A3 | photo | DOUBLE HI-RES 16 | -3 | 40: 20 AN3 OFF (DHIRES ON); 176: 20 AN3 ON (DHIRES OFF); 192: base but 26 80COL ON | all 4 |
| A4 | photo | GEOMETRY | -3 | 192: base | all 4 |
| A5 | photo | LUMINANCE, BANDWIDTH | -3 | 192: base | all 4 |
| A6 | photo | WHITE WINDOW, SMALL | -3 | 192: base | all 4 |
| A7 | photo | WHITE WINDOW, LARGE | -3 | 192: base | all 4 |
| A8 | photo | MIXED, 40-COLUMN TEXT | -3 | 192: base but 10 MIXED ON | all 4 |
| A9 | photo | MIXED, 80-COLUMN TEXT | -3 | 192: base but 10 MIXED ON, 26 80COL ON | all 4 |
| B1 | photo | NO BURST, 1 LINE | -3 | 64: 11 TEXT ON, 18 TEXT OFF; 192: base | 0-63: 4; 64: 0; 65-191: 4 |
| B2 | photo | NO BURST, 2 LINES | -3 | 64-65: 11 TEXT ON, 18 TEXT OFF; 192: base | 0-63: 4; 64-65: 0; 66-191: 4 |
| B3 | photo | NO BURST, 3 LINES | -3 | 64-66: 11 TEXT ON, 18 TEXT OFF; 192: base | 0-63: 4; 64-66: 0; 67-191: 4 |
| B4 | photo | NO BURST, 4 LINES | -3 | 64-67: 11 TEXT ON, 18 TEXT OFF; 192: base | 0-63: 4; 64-67: 0; 68-191: 4 |
| B5 | photo | NO BURST, 8 LINES | -3 | 64-71: 11 TEXT ON, 18 TEXT OFF; 192: base | 0-63: 4; 64-71: 0; 72-191: 4 |
| B6 | photo | NO BURST, 16 LINES | -3 | 64-79: 11 TEXT ON, 18 TEXT OFF; 192: base | 0-63: 4; 64-79: 0; 80-191: 4 |
| B7 | photo | NO BURST, 32 LINES | -3 | 64-95: 11 TEXT ON, 18 TEXT OFF; 192: base | 0-63: 4; 64-95: 0; 96-191: 4 |
| B8 | photo | NO BURST, 1 LINE | -3 | 65: 11 TEXT ON, 18 TEXT OFF; 192: base | 0-64: 4; 65: 0; 66-191: 4 |
| B9 | photo | NO BURST, 2 LINES | -3 | 65-66: 11 TEXT ON, 18 TEXT OFF; 192: base | 0-64: 4; 65-66: 0; 67-191: 4 |
| B10 | photo | NO BURST, 3 LINES | -3 | 65-67: 11 TEXT ON, 18 TEXT OFF; 192: base | 0-64: 4; 65-67: 0; 68-191: 4 |
| B11 | photo | NO BURST, 4 LINES | -3 | 65-68: 11 TEXT ON, 18 TEXT OFF; 192: base | 0-64: 4; 65-68: 0; 69-191: 4 |
| B12 | photo | NO BURST, 8 LINES | -3 | 65-72: 11 TEXT ON, 18 TEXT OFF; 192: base | 0-64: 4; 65-72: 0; 73-191: 4 |
| B13 | photo | NO BURST, 16 LINES | -3 | 65-80: 11 TEXT ON, 18 TEXT OFF; 192: base | 0-64: 4; 65-80: 0; 81-191: 4 |
| B14 | photo | NO BURST, 32 LINES | -3 | 65-96: 11 TEXT ON, 18 TEXT OFF; 192: base | 0-64: 4; 65-96: 0; 97-191: 4 |
| B15 | photo | NO BURST TO THE BOTTOM | -3 | 64-191: 11 TEXT ON, 18 TEXT OFF; 192: base | 0-63: 4; 64-191: 0 |
| B16 | photo | NO BURST IN VBL ONLY | -3 | 192: base but 11 TEXT ON, 15 MIXED OFF, 19 PAGE2 OFF, 23 HIRES ON, 27 AN3 ON (DHIRES OFF), 31 80COL OFF, 35 ALTCHAR OFF, 39 80STORE OFF; last VBL line: 30 TEXT OFF | all 4 |
| B17 | photo | BURST BACK AT LINE 96 | -3 | 0: 18 TEXT OFF; 1-95: 11 TEXT ON, 18 TEXT OFF; 192: base but 11 TEXT ON, 15 MIXED OFF, 19 PAGE2 OFF, 23 HIRES ON, 27 AN3 ON (DHIRES OFF), 31 80COL OFF, 35 ALTCHAR OFF, 39 80STORE OFF | 0-95: 0; 96-191: 4 |
| C1 | photo | 3-STATE BURST, 1 LINE | -3 | 64: 9 TEXT ON, 13 TEXT OFF; 192: base | 0-63: 4; 64: 3; 65-191: 4 |
| C2 | photo | 2-STATE BURST, 1 LINE | -3 | 64: 10 TEXT ON, 14 TEXT OFF; 192: base | 0-63: 4; 64: 2; 65-191: 4 |
| C3 | photo | 1-STATE BURST, 1 LINE | -3 | 64: 11 TEXT ON, 15 TEXT OFF; 192: base | 0-63: 4; 64: 1; 65-191: 4 |
| C4 | photo | 3-STATE BURST TO END | -3 | 64-191: 9 TEXT ON, 13 TEXT OFF; 192: base | 0-63: 4; 64-191: 3 |
| C5 | photo | 2-STATE BURST TO END | -3 | 64-191: 10 TEXT ON, 14 TEXT OFF; 192: base | 0-63: 4; 64-191: 2 |
| C6 | photo | 1-STATE BURST TO END | -3 | 64-191: 11 TEXT ON, 15 TEXT OFF; 192: base | 0-63: 4; 64-191: 1 |
| C7 | photo | NO BURST THEN 3 STATES | -3 | 64: 11 TEXT ON, 18 TEXT OFF; 65: 9 TEXT ON, 13 TEXT OFF; 192: base | 0-63: 4; 64: 0; 65: 3; 66-191: 4 |
| C8 | photo | NO BURST THEN 2 STATES | -3 | 64: 11 TEXT ON, 18 TEXT OFF; 65: 10 TEXT ON, 14 TEXT OFF; 192: base | 0-63: 4; 64: 0; 65: 2; 66-191: 4 |
| C9 | photo | NO BURST THEN 1 STATE | -3 | 64: 11 TEXT ON, 18 TEXT OFF; 65: 11 TEXT ON, 15 TEXT OFF; 192: base | 0-63: 4; 64: 0; 65: 1; 66-191: 4 |
| C10 | photo | 1 STATE, END CUT | -3 | 64-191: 13 TEXT ON, 22 TEXT OFF; 192: base | 0-63: 4; 64-191: 1 |
| C11 | photo | 2 STATES, END CUT | -3 | 64-191: 14 TEXT ON, 22 TEXT OFF; 192: base | 0-63: 4; 64-191: 2 |
| C12 | photo | 3 STATES, END CUT | -3 | 64-191: 15 TEXT ON, 22 TEXT OFF; 192: base | 0-63: 4; 64-191: 3 |
| C13 | photo | TEXT OFF SWEEP 10-18 | -3 | 44-47: 6 TEXT ON, 10 TEXT OFF; 60-63: 6 TEXT ON, 11 TEXT OFF; 76-79: 6 TEXT ON, 12 TEXT OFF; 92-95: 6 TEXT ON, 13 TEXT OFF; 108-111: 6 TEXT ON, 14 TEXT OFF; 124-127: 6 TEXT ON, 15 TEXT OFF; 140-143: 6 TEXT ON, 16 TEXT OFF; 156-159: 6 TEXT ON, 17 TEXT OFF; 172-175: 6 TEXT ON, 18 TEXT OFF; 192: base | 0-91: 4; 92-95: 3; 96-107: 4; 108-111: 2; 112-123: 4; 124-127: 1; 128-139: 4; 140-143: 0; 144-155: 4; 156-159: 0; 160-171: 4; 172-175: 0; 176-191: 4 |
| C14 | photo | TEXT OFF AT HPOS 10 | -3 | 64-191: 6 TEXT ON, 10 TEXT OFF; 192: base | all 4 |
| C15 | photo | TEXT OFF AT HPOS 11 | -3 | 64-191: 6 TEXT ON, 11 TEXT OFF; 192: base | all 4 |
| C16 | photo | TEXT OFF AT HPOS 12 | -3 | 64-191: 6 TEXT ON, 12 TEXT OFF; 192: base | all 4 |
| C17 | photo | TEXT OFF AT HPOS 13 | -3 | 64-191: 6 TEXT ON, 13 TEXT OFF; 192: base | 0-63: 4; 64-191: 3 |
| C18 | photo | TEXT OFF AT HPOS 14 | -3 | 64-191: 6 TEXT ON, 14 TEXT OFF; 192: base | 0-63: 4; 64-191: 2 |
| C19 | photo | TEXT OFF AT HPOS 15 | -3 | 64-191: 6 TEXT ON, 15 TEXT OFF; 192: base | 0-63: 4; 64-191: 1 |
| C20 | photo | TEXT OFF AT HPOS 16 | -3 | 64-191: 6 TEXT ON, 16 TEXT OFF; 192: base | 0-63: 4; 64-191: 0 |
| C21 | photo | TEXT OFF AT HPOS 17 | -3 | 64-191: 6 TEXT ON, 17 TEXT OFF; 192: base | 0-63: 4; 64-191: 0 |
| C22 | photo | TEXT OFF AT HPOS 18 | -3 | 64-191: 6 TEXT ON, 18 TEXT OFF; 192: base | 0-63: 4; 64-191: 0 |
| D1 | photo | HIRES ON > OFF | -5 | band b = lines 40+8b to 47+8b, b = 0-18: 20 HIRES ON, 30+b HIRES OFF; 192: base | all 4 |
| D2 | photo | HIRES OFF > ON | -5 | band b = lines 40+8b to 47+8b, b = 0-18: 20 HIRES OFF, 30+b HIRES ON; 192: base | all 4 |
| D3 | photo | PAGE2 OFF > ON | -5 | band b = lines 40+8b to 47+8b, b = 0-18: 20 PAGE2 OFF, 30+b PAGE2 ON; 192: base | all 4 |
| D4 | photo | PAGE2 ON > OFF | -5 | band b = lines 40+8b to 47+8b, b = 0-18: 20 PAGE2 ON, 30+b PAGE2 OFF; 192: base | all 4 |
| D5 | photo | TEXT OFF > ON | -5 | band b = lines 40+8b to 47+8b, b = 0-18: 4 TEXT OFF, 30+b TEXT ON; 192: base | all 4 |
| D6 | photo | TEXT ON > OFF | -5 | band b = lines 40+8b to 47+8b, b = 0-18: 18 TEXT ON, 30+b TEXT OFF; 192: base | all 4 |
| D7 | photo | LORES > TEXT ON | -5 | band b = lines 40+8b to 47+8b, b = 0-18: 4 TEXT OFF, 8 HIRES OFF, 30+b TEXT ON; 192: base | all 4 |
| D8 | photo | TEXT > LORES | -5 | band b = lines 40+8b to 47+8b, b = 0-18: 8 HIRES OFF, 18 TEXT ON, 30+b TEXT OFF; 192: base | all 4 |
| D9 | photo | AN3 ON > OFF | -5 | band b = lines 40+8b to 47+8b, b = 0-18: 20 AN3 ON (DHIRES OFF), 30+b AN3 OFF (DHIRES ON); 192: base but 24 80COL ON | all 4 |
| D10 | photo | AN3 OFF > ON | -5 | band b = lines 40+8b to 47+8b, b = 0-18: 20 AN3 OFF (DHIRES ON), 30+b AN3 ON (DHIRES OFF); 192: base but 24 80COL ON | all 4 |
| D11 | photo | 80COL OFF > ON | -5 | band b = lines 40+8b to 47+8b, b = 0-18: 18 TEXT ON, 22 80COL OFF, 30+b 80COL ON; 192: base | 0-40: 4; 41-191: 0 |
| D12 | photo | 80COL ON > OFF | -5 | band b = lines 40+8b to 47+8b, b = 0-18: 18 TEXT ON, 22 80COL ON, 30+b 80COL OFF; 192: base | 0-40: 4; 41-191: 0 |
| E1 | film | 1 TEXT FRAME PER 100 | -3 | 192: base; (hook: line 192's TEXT access is ON in 1 frames of 100: those frames carry no burst on any line, VBL included) | all 4 |
| E2 | film | 10 TEXT FRAMES PER 100 | -3 | 192: base; (hook: line 192's TEXT access is ON in 10 frames of 100: those frames carry no burst on any line, VBL included) | all 4 |
| E3 | film | 50 TEXT FRAMES PER 100 | -3 | 192: base; (hook: line 192's TEXT access is ON in 50 frames of 100: those frames carry no burst on any line, VBL included) | all 4 |
| E4 | film | PAGE 1/2 EVERY FRAME | -3 | 192: base; (hook: line 192's PAGE2 access alternates every frame) | all 4 |
| E5 | film | WHITE BAR MOVING DOWN | -3 | 40-47: 20 PAGE2 ON; 48-191: 20 PAGE2 OFF; 192: base; (hook: the 8 page-2 lines move down 2 lines a frame, 40-191, wrapping) | all 4 |
| F1 | look | FREE BENCH | h1-9 | live (see § F1) | live |

## The result form

One block per monitor, per machine — a plain e-mail is fine:

```
Machine:   Apple //e (enhanced? PAL/NTSC? board revision?)  CPU shown: 65C02 / NMOS
Monitor:   maker, model, serial number; knobs at their detents? (which not)
Camera:    phone/camera, exposure (1/25 s?), white balance (fixed to what?)
Contents page line 2, as shown:  //E ENH 65C02 AUX. FRAME = PAL 20280
Screens photographed: A1 ... F1 (list), films: E1 ... E5
For each B / C screen, if you can read it on the monitor:
   B5: colour changes at line ___, grey from ___ to ___, back at ___,
       wrong hue (yes/no, where) ___
For D screens: anything odd at the seam (a dot, a coloured sliver)?
Anything else you noticed:
```

The photographs are the result: POM2's team reads them line by line
against POM2's capture of the same screen (headless command above, with
`--pal-monitor` jvc_tm1010pn or philips_cm8802). Results go under
`docs/audits/`, one file per machine, monitor and date, as grade-A
evidence for the constant they bear on; a monitor that behaves as one of
POM2's models gets its name next to that model, two units of one model
behaving alike would justify a monitor-model setting (DISPLAY-015, last
row).

## What is not verified

- **Nothing has run on a real Apple II.** The lock, the frame measurement
  and every cycle are verified in POM2 (ctest `calibration_disk`: //e PAL
  NMOS and 65C02, //e NTSC 65C02; every access of every pattern on its
  declared line and hpos in each collected frame, no drift) and, for the
  NTSC lock, in MAME 0.288 `apple2ee` (three snapshots of D3 half a second
  apart pixel-identical, the seam staircase in the same columns). MAME's
  French PAL //e (`apple2eefr`) was not run: its ROMs are not in the local
  set. AppleWin was not run.
- The lock is exact in POM2 because POM2's `$C019` edge is anchored [A] on
  BEAMPOS (hpos 64 of line 191 is the first VBL read); on a real //e the
  same converging loop finds the real edge whatever it is, so the absolute
  hpos of every access is then known to the cycle only if POM2's anchor is
  right. The D screens (seam columns) check that anchor on the photographs.
- The //c, //c+ and ][ / ][+ are refused (§ What the volunteer does). The
  //c has its own disk on this engine since 2026-12-16
  ([calibration_disk_iic.md](calibration_disk_iic.md)); its screens P3-P32
  and G1-G12 are this disk's, unchanged, so the photos pair up.
