# The calibration disk — real monitors against POM2's models

*(Built 2026-12-16; group G and the quick test 2026-12-17 — version 2 of
the disk, its quick test reworded the same day after a first run on a real
PAL //e. Every picture and every prediction below is POM2's, or MAME's where
said.)*

A bootable 5.25" disk for an Apple //e on a composite monitor — PAL first,
NTSC as well — that shows 85 numbered test screens in seven groups (A-G),
each held steady by a beam kernel exact to the cycle, and a **quick test**:
fifteen of them, one key per screen, about five minutes, no camera, a
35-character code at the end that `decode_burst.py` turns into a comparison
with POM2's monitor models (§ The quick test). An owner photographs (or films) the screens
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
| `tools/calibration/band_iie.s` | group G (the text band: its line routines built from six bytes a screen, the COMPUTED numbers, the lab G1 and its film hook), the start page, contents page 2, the quick test and its code; runs from the language card |
| `tools/calibration/draw.s` | picture command interpreter, line marks, the two HGR fonts |
| `tools/calibration/calib.cfg` | ld65 map: loaded at `$4000`, entered at `$6000`; `$4000-$5FFF` (LCCODE) copied to the language card at start; variables in text page 2 and `$0200` |
| `tools/calibration/build.sh` | the build: `build/calibration/calib.bin`, `calib.dsk`, `patterns.md` |
| `tools/calibration/calib_payload.bin` | the committed build product the ctest boots (a build tree need not have ca65; the Linux CI leg installs cc65 and checks it with `calibration_payload_current`) |
| `tests/calibration_disk_test.cpp` | ctest `calibration_disk`; `--quick-code jvc\|philips` types the quick test as a model answers and prints the code |
| `tools/calibration/decode_burst.py` | the code → the answers in clear → POM2's models' predictions → the disagreements and the constants they bear on; `--fit` |
| `src/BurstPredict.h/.cpp`, `pom2_burst_predict` | what a monitor following POM2's model answers to each quick-test screen; the tool behind the decoder, `--tune`, `--fit` |
| `tests/calibration_burst_decode.py` | ctest `calibration_burst_decode`: the round trip |

```bash
tools/calibration/build.sh            # -> build/calibration/calib.dsk (needs ca65, ld65, python3, build/pom2_disk)
tools/calibration/build.sh --update   # after changing a source: refresh calib_payload.bin, commit both
tools/calibration/build.sh --check    # = ctest calibration_payload_current (registered where ca65 exists; required on the Linux CI leg)
```

No ca65 or ld65: the script says so and exits 0. The build is
deterministic (the same sources give the same bytes; `--check` compares
them). The disk is `pom2_disk boot calib.dsk calib.bin --load 4000 --entry
6000`: POM2's own loader (`DiskBuilder.h`), no Apple code, 128 sectors on
tracks 1-8. Its first 8 KB (`$4000-$5FFF`, HGR page 2 before anything is
drawn there) are copied to the language card at start, and the card is
left reading RAM: nothing after the start calls the ROM. It works with
Apple's boot PROM and POM2's own. It is a build product: it is
not tracked and not in any package.

In POM2: `POM2 build/calibration/calib.dsk` with the profile "Apple //e
Enhanced PAL (50 Hz)" (or Unenhanced PAL for an NMOS 6502, or an NTSC //e),
or headless:

```bash
build/pom2_headless --iie --pal --pal-monitor jvc_tm1010pn --disk build/calibration/calib.dsk \
    --no-setup --type 3:C --type 4:5 --frames 520 --screenshot c5.ppm
```

(The disk takes about 6.8 s to load at the Disk II's speed — 342 frames
on the PAL 65C02 //e, 341 on the PAL NMOS one, 406 on NTSC, as the ctest
`calibration_disk` prints them; it fails past 10 s; a key typed earlier
waits in the latch. On the start page a letter and digits go to that screen
as anywhere.)

## What the volunteer does

1. Power the //e on with the disk in drive 1. After a few seconds the
   start page appears: the machine found (`//E ENH 65C02 AUX`), the frame
   length measured on `$C019` (`FRAME = PAL 20280` or `NTSC 17030`), **Q**
   the quick test, **L** the text band lab, **ESC** all screens, **V** the
   language (English / French: the start page, the quick test, its result
   and the lab; kept until power-off; groups A-F stay in English). Nothing
   starts by itself.
   ESC gives the contents page: groups A-F, 66 screens in three columns:
   number, short name, `P` photo / `F` film / `L` look, `*` = needs the
   auxiliary 64K; **TAB** flips to page 2, group G (Q, L and R — the result
   page — work there too).
2. Keys, anywhere: **SPACE** or **→** next screen, **←** previous, a
   **letter** A-G the first screen of that group, then **digits** (B, 1, 4 =
   B14: after a letter, and after a digit a second one may follow, the disk
   waits about 0.7 s for the next key before it draws — typed at a normal
   pace, B14 landed on B4 before, its "1" overwritten in the keyboard latch
   by the "4" while B1 was drawn), **ESC** the contents page, **RETURN** the help overlay on or off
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

### The 64K test

`detect_aux` (`machine_iie.s`) writes two aux addresses `$400` apart, `$0C00`
then `$0800`, reads both, and does it again with other values — the method of
[B] Apple's Misc. Technical Note #2, needed because a 1K 80-column card reads
back any address and repeats every `$400` ([B] Sather, *Understanding the
Apple IIe* p. 5-38, read from OCR). Until 2026-12-17 one address was tested
and a 1K card passed for 64K. Since 2026-12-20, a failed comparison
with main memory intact triggers up to two complete repetitions. Both
must pass before the disk enables double modes. A failed check of main
memory stops the test immediately. A recovered machine shows the first
reading and `RETRY OK` on the start page. This is a diagnostic safeguard,
not evidence for the cause of the original failure. When the answer is
`NO AUX` the start page
(row 2) and the result page (the monitor's line) show the five bytes read:

| Shown | Means |
|---|---|
| nothing | `A55AC33C00`: 64K found |
| ` AUX 5A5A3C3C00` | the 1K card ([D] MAME 0.288 `std80`) |
| ` AUX A0A0A0A000` or the like | no card: the last byte the video scanner fetched ([B] Sather p. 5-39, OCR; [D] MAME) |
| ` AUX 005AC33C00 RETRY OK` (example) | first probe failed, both repeats passed |
| one or two bits away from `A55AC33C` | possible RAM or contact fault, needs an independent check |
| last two digits not `00` | a write meant for aux reached main memory |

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
states (the leading ones cut, "LATE"); TEXT on at 13, 14, 15 keeps the
first 1, 2, 3 ("END CUT", C10-C12); TEXT on at 6 then off at h is the sweep.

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

### G — the text band (look, photo, and the quick test)

A band of TEXT lines above a colour HGR picture: does the picture under it
lose its colour, for how many lines, and does it depend on how many lines
carried no burst, and on how the band was entered and left? The band is n
lines (0-60) ending at line 95 (the band's bottom edge is fixed), or, on
G13 only, ending at line 191. Under it: the five bars (96-127) and colour
blocks (128-159); above it the colour strip (34-38) is the reference "above
the band" while n <= 57. The text holds fine strokes, normal and inverse
(`IIII`, `MWMW`, `////`, `I I`), where fringes show. Below the picture
three rows of small white text: the computed numbers (lines 161-191), or —
in the quick test and the lab, where the picture ends at line 155 — the
question or the lab's settings (lines 156-191, rows at 157, 169 and 181,
no line marks).

**What is under test — a hypothesis** (not on the disk: a tester told what
to expect may see it). The
//e sends the burst only on lines whose burst states (hpos 13-16) see TEXT
off ([B] Sather, `ColourBurst.h`); a PAL //e steps its R-Y line alternation
only on a line where the gate opens ([B] Sather pp. 8-18..8-19, the TCA650
switch toggling on CLRGATE' falling), so after an ODD number of burst-less
lines the monitor's own alternation is one step out, after an EVEN number in
step. How a monitor reacts — a per-line identification that recovers
(POM2's JVC model), a field-counting killer that greys the whole frame on an
odd count (POM2's Philips model, [D]), or anything else — is what the
screens measure. Nothing on the disk presents a schedule as a recommendation.

**The schedules** (`patterns.py` `band_lines`, `band_iie.s`; a negative hpos
is on the line above, -2 = hpos 63):

| | first band line | the other band lines | exit line (96) |
|---|---|---|---|
| FULL TEXT | TEXT ON at t (entry after) or g (entry before) | nothing | TEXT OFF at e |
| KEPT | TEXT ON at t (after), or ON at g and t (before) | TEXT OFF at g, TEXT ON at t | TEXT OFF at e |

Named: **A** = KEPT, g 2, t 19, e 2 (TEXT off at hpos 2 of each text line:
the luminance trap samples graphics at sync, `kTrapClockHpos` [F]); **B** =
KEPT, g 10, t 19, e 2 (TEXT off at 10: trap out on the text lines). A FULL
band with the entry before the burst is a run of exactly n burst-less lines.

**The cycles.** One 65-cycle routine per line, as everywhere on the disk; a
band screen's origin is **o = min(g, e) − 9**, so the earliest access of the
screen is at body cycle 3 and every access of a line — both of a kept line,
GR at g and TEXT at t, t ≥ g + 4 — sits in that line's own routine at body
cycle h − o − 6 (3 to 32: t ≤ 24, g ≥ −2). The first band line and the exit
line have their own routines (kinds 1 and 2; kind 0 is a kept line, kind 3
the base state, body-relative, from hpos min(g, e) at line 192). So a pair
like "TEXT ON at 19, TEXT OFF at 12 of the next line", a span of 58 that F1
refuses, is simply TEXT OFF at 12 and TEXT ON at 19 of the same line, in one
routine, with the last line's TEXT OFF in the exit routine.
Schedule B, for instance: o = −7, every routine's JSR at hpos 58 of the line
above; a kept line's `LDA $C050` at body 11 (hpos 10) and `LDA $C051` at
body 20 (hpos 19); the exit's `LDA $C050` at body 3 (hpos 2); the base
state at hpos 2, 6, … 30 of line 192. The ctest checks every one of them on
its line and hpos, frame after frame (below). F1 itself was not changed (its
code is shared with the //c disk): it takes such a same-line pair (S1 C050
H1 10, S2 C051 H2 19) but has no exit, so its TEXT stays on to line 192.

**The numbers on a band screen**, labelled COMPUTED — this disk's own rule,
never what a monitor does, and equal to `ColourBurst.h` on the frame the
kernel made (the ctest compares them). On G2-G19 viewed from the contents,
under the picture:

```
COMPUTED  N13 NO BURST 13 ODD        n; lines with no burst state in the whole frame (VBL included); its parity
STATES 1ST 0 REST 0 EXIT 4 TRAP OUT   burst states (0-4) of the first band line, the others, the line after
 FULL  G02  T19  E02  BEFORE  K00     the schedule (FULL / A / B / KEPT), the hpos, the entry, k
```

TRAP is the Apple's 3.56 MHz luminance trap on the band's text lines (IN =
softer text, fewer fringes: [A] that it follows GR at sync, [F] which sync
edge, `ColourBurst.h`). In the lab the same numbers stand in the header,
top right (`COMPUTED: TRAP OUT`, `NO BURST 13 LINES ODD`, `STATES 1ST0
REST0 END4`), apart from the settings below the picture.

**G1, the lab** (look). Everything live. Below the picture (which ends at
line 155 in the lab and the quick test: lines 156-191 hold three rows with
two blank lines between them, no line marks), two rows of settings — `LINES
13  SCHEDULE FULL  ENTRY BEFORE` / `OFF AT 02  ON AT 19  EXIT 02  GAP 00`,
the current field underlined — and the keys on the third:

| Key | Does |
|---|---|
| ↑ ↓ | the field: LINES (N), SCHEDULE, OFF AT (G), ON AT (T), EXIT (E), ENTRY, GAP (K) |
| + = / - _ | +1 / −1 (schedule and entry: flip) |
| > . / < , | +8 / −8 |
| S or TAB | A ↔ B (anything else → A), everything else equal |
| R | film: N = 1, 2, … 24, one step every 2 s (100 frames PAL, 120 NTSC); R again stops |
| H | hold the film / let it go on |
| ? | a help page (text): the keys and what each setting does; any key back to the lab as it was |

Ranges: N 1-60, G and E −2..16 (shown as the beam counts: 63, 64, 0…), T
14-24 with T ≥ G + 4 (the other one follows), K 0-16 (black graphics lines
between the band and the bars). A key redraws only the rows and restarts the
kernel (a fraction of a second, up to 8 frames of lock). It starts as a FULL
band of 13 lines entered before the burst.

**G2-G16 are the quick test** (below), in its order; G17 is B with TEXT off
at 8 (the first hpos whose access the trap misses at sync), G18 and G19 are A
and B with 80-column text (aux).

What each model predicts (`pom2_burst_predict`, the quick test's answers in
words; "back at" = the marker's line, the first normal one; fringes: none or
some):

| Screen | n, schedule | JVC TM-1010PN model | Philips CM8802 model [D] | NTSC (AppleColor model) |
|---|---|---|---|---|
| G2 REF | no band | colour | colour | colour |
| G3 F1 | 1 burst-less line | top, grey, back at 97 (line 96 R-Y cancelled: agrees with "all colour" within 4 lines) | whole screen grey (odd) | colour |
| G4 F2 | 2 | colour | colour | colour |
| G5 F3 | 3 | top, both (wrong hues, then grey), back at 113 | whole screen grey | colour |
| G6 F4 | 4 | colour | colour | colour |
| G7 F8 | 8 | colour | colour | colour |
| G8 F16 | 16 | top, grey, back at 103 | colour | colour |
| G9 F17 | 17 | top, grey, back at 111 | whole screen grey | colour |
| G10 B40 | B, 40 lines | colour | colour | colour |
| G11 B15 | B, TEXT on at 15 (3 states) | colour | colour | colour |
| G12 B16 | B, TEXT on at 16 (4 states) | colour | colour | colour |
| G13 L17 | 17 lines ending at 191 | colour above | whole screen grey, strip too | colour |
| G14 AT | A, fringes | none (trap in) | none | some (no trap on NTSC) |
| G15 BT | B, fringes | some | some | some |
| G16 B6T | B, off at 6, fringes | none | none | some |

**What an answer would change** (the full procedure: § From a code to a
corrected POM2):

- F1-F17 answered as one model and not the other names the mechanism: a
  per-line recovery (JVC model: `PalDecoder`'s identification, killer,
  saturation, the hold rule in `PalDecoder::observe`) or a frame-level
  odd/even killer (`PhilipsCm8802::prepare`: parity, `kMinBurstLines`). The
  line where colour returns on F16/F17 fits `kIdentLines`, `kRecharge`,
  `kSatRampLines`, `kSatThreshold`, `kCutLines`. A grey band on F1 (the
  model keeps colour, [F] in its own comment) asks for the hold rule.
- L17 (the band at the bottom): grey ABOVE the band (the strip, the bars)
  is a frame-level killer; colour above is a per-line one.
- B15/B16: a change between them bounds `kBurstTextLag` and the partial-burst
  response (`kVSwitchTauStates`, the A.C.C.); colour on both agrees with lag 1.
- AT/BT/B6T (and G17): fringes on B and not on A or B6T agree with the trap
  sampled at sync from GR+2 (`kTrapClockHpos` = 9, `kGrLagStates` = 2);
  fringes on A say the trap is clocked later; their strength bears on
  `kTrapOutStripeContrast` and `kCrossColourGain`.
- REF not in colour: the monitor's set-up (knobs, cable), not a constant —
  the other answers of that code are then not read.

## The quick test

About five minutes, no camera, a code at the end. It is the first thing the
start page offers (**Q**); nothing starts by itself. **V** on the start
page first switches it to French.

1. **The monitor**: J JVC TM-1010PN, P Philips CM8802, O another (its name
   goes in the e-mail). Knobs at their centre detents. The same page gives
   the method in three numbered steps.
2. **Fifteen screens**, G2-G16. The header says `QUICK TEST 5/15`, what to
   look at, and the keys that always work: **←** or **DEL** the screen
   before, **SPACE** skip, **ESC** stop (the
   result page, with what is answered so far). Below the picture, one question,
   each choice in its own cell (two columns, three rows, never split); no
   computed numbers are shown, so nothing suggests an answer. The colour
   strip (34-38) is named on the picture, `REFERENCE` under it.
   - colour (G2-G13), first WHERE: **0** all in colour; **1** the top
     of the bars — a white line, one scanline, appears on both sides of the
     bars (bytes 4 and 35-38; from line 128 36-38 only); **+ -** move it a line, **> <** eight, its line shown
     in the question area, **RETURN** takes the first line in colour again
     (the most precise datum), DEL cancels; **2** all the bars (the
     reference still in colour); **3** the bars and the reference;
     **?** not sure. Then, when something is disturbed, WHAT: **G** grey,
     **H** wrong hues, **B** both, **?** not sure — a screen can show wrong
     hues, then grey, then colour, which one key could not say;
   - fringes (G14-G16): **0** none, **1** slight, **2** strong, **?**.
   The first, G2, has no band: it records that the picture is in colour at
   all on that monitor. A key typed while a picture is being drawn is
   dropped: an answer counts only once its picture is up (elsewhere on the
   disk such a key waits in the latch and is taken).
3. **The result page**, as soon as the last answer is given: the code in
   characters four lines a pixel (two rows of three groups, to copy by
   hand), the machine, the monitor and every answer in clear below (`F16 TOP
   103 GREY`). A photo of it is enough: the answers in
   clear settle a misread symbol. It stays until a key (← back to the last
   question to change an answer or resume, Q again, L the lab, ESC group
   G's contents). The code does not depend on the language. Nothing is written
   to the disk.

In POM2 a bot answering as the JVC model takes 45 keys and 37 s of machine
time, as the Philips model 23 keys and 26 s (the ctest prints them): the
time is the pictures' drawing and lock; a person adds the looking.

**The code** (format version 3; a decoder refuses any other). Bits, most
significant first: version (3 bits, = 3), standard (1: 0 PAL, 1 NTSC), CPU
(1: 0 NMOS, 1 65C02), aux (1), enhanced ROM (1), monitor (2: JVC, Philips,
other, not answered), then each screen in order: a colour answer in 8 bits
— WHERE and WHAT packed: 0-239 = 4 × (marker line − 96) + WHAT, 240 + WHAT
all below, 244 + WHAT the whole screen, 248 all in colour, 249 not sure,
250 not answered; WHAT 0 grey, 1 wrong hues, 2 both, 3 not sure — and a
fringe answer in 3 bits (0 none, 1 slight, 2 strong, 3 not sure, 4 not
answered). 114 bits, zero-padded to 120 = 24 symbols of 5 bits from
`23456789ABCDEFGHJKLMNPQRSTUVWXYZ` (no 0, 1, O, I); six groups of four,
each followed by a check symbol (v0 + 3 v1 + 5 v2 + 7 v3 + 9 group + 1) mod
32 — the weights are odd, so any single wrong symbol in a group is caught,
and the group number catches swapped groups. 35 characters with the dashes.
`tools/calibration/decode_burst.py CODE` reads it.

## From a code to a corrected POM2

The quick test ends on a 35-character code (format version 3): one answer per
screen, read by eye. A code of an earlier format is refused (exit 2): it was
made by an earlier version of the disk, and the quick test is run again with
the current one. The host side turns it back into answers, asks POM2's
monitor models what they predict for the same screens, and says which
constants a disagreement bears on.

| Piece | What it is |
|---|---|
| `src/BurstPredict.h/.cpp` | `bandFrame` (the kernel's TEXT edges for a screen, through `computeColourBurst`), `predictAnswer` (the answer a monitor following the model gives), `answersAgree`, `pinnedFactsHold` (the facts a fit must keep) |
| `pom2_burst_predict` | the host tool: predictions, `--tune NAME=VALUE`, `--fit` |
| `tools/calibration/decode_burst.py` | the decoder: code -> answers in clear -> disagreements -> the constants they bear on |
| ctest `calibration_burst_decode` | the round trip (each model's answers decode with no disagreement; an altered answer, a bad check symbol and a planted constant are caught; the booted disk's own code) |

### The procedure

1. Build the tool: `cmake --build build --target pom2_burst_predict`.
2. Decode: `python3 tools/calibration/decode_burst.py XXXXC-XXXXC-XXXXC-XXXXC-XXXXC-XXXXC`.
   Lower case, spaces and dashes are accepted. A typing mistake is caught by
   the group checks: the decoder names the group to retype (exit 2).
3. Read the answers in clear: the header (PAL or NTSC, NMOS or 65C02, aux,
   enhanced, the monitor), then each screen with its parameters and the
   answer in words: WHERE the colour is disturbed, then WHAT is seen there
   ("grey at the top of the bars, colour back from line 103", "wrong hues
   below the band to the bottom of the bars", "all in colour", "slight
   fringes", ...).
4. Read the comparison. The code's monitor picks the model: JVC -> the JVC
   model, Philips -> the CM8802 model, "other" or "not answered" -> both PAL
   models, an NTSC code -> the NTSC killer (`--monitor` overrides). Each
   disagreement is listed with the tester's answer, the model's, and the
   constants of `ColourBurst.h` / `BurstMonitor.h` it bears on. Exit 0 = no
   disagreement, 1 = disagreements, 2 = bad code, 3 = the tool could not run.
5. With disagreements, ask for a fit: add `--fit`.

A colour answer is one byte packed from the disk's two steps (`BurstPredict.h`):
WHERE — a marker on the first normal line 96+L (L 0..59), all of the bars
below the band, the whole screen including the strip above the band (lines
34-38), all in colour — and, where something is disturbed, WHAT — grey,
wrong hues, both. The judged bars are lines 96..155 (for a band at the
bottom of the screen, the lines above it). Agreement is on WHERE first: the
same category, a marker within 4 lines (a line read by eye on a CRT), and a
marker within 4 lines of the top agreeing with "all in colour" (the model's
single R-Y-cancelled line after one burst-less line is a hue shift on one
line, not a band). WHAT is compared only when both sides are disturbed and
the tester is sure of it: the same, except that a model "both" whose wrong
hues are on a single line also agrees with "grey" — a one-line hue shift is
easily missed. "Not sure" and "not answered" are never compared. A
disagreement on WHAT alone (the same place, grey against wrong hues) points
at the identification — wrong hues are the decoder's PAL switch out of step,
grey the killer or a recharge.

### What a quick-test answer is worth

A quick-test answer is **grade A for that one unit of that monitor, read by
eye**: a real machine and a real tube, but one unit, one viewing, no
photograph, and a category rather than a measurement. One unit is not the
model: monitors of one model differ (component tolerances, ageing, the
colour and tint controls), and an eye reads "colour back at line 103" to a
few lines. So:

- **One code disagreeing** is a question, not a correction: ask for a
  photograph of the screens that disagree (the full disk's photo groups) and
  check the monitor's set-up (REF disagreeing means the set-up, not a
  constant).
- **Two units of a model agreeing with each other** against POM2 justify
  changing the model.
- A disagreement on the Philips CM8802 weighs against a [D] model (another
  emulator author's rules): it can correct it, and it should, as [A].

### Which test to extend

The new fact goes into `tests/colour_burst_test.cpp` as a pinned case, with
its citation in the bracket form — e.g. `[A] Real PAL //e + JVC TM-1010PN,
quick test (two units), <date>: a run of 3 burst-less lines leaves the bars
in colour` — in the test function of its kind (`testPalDecoder` for the
burst-less runs and partial bursts, a cross-colour case for the fringe
screens). Then port it into `pinnedFactsHold` (`src/BurstPredict.cpp`, which
cites the test function each fact comes from), so the next fit keeps it.
The facts there are the photographed or measured ones only: the model's own
predictions that the test pins as [F] (the parity rule for runs of N
burst-less lines, the cut shorter than the fade, the walk) are deliberately
NOT constraints, since the quick test exists to check them. One [A] fact is
there that the test does not pin: the 15/16-line report of the PalDecoder
header (2-state bursts from 16 lines above the picture kill by its first
line; 15 lines leave a trace) — without it a fit moved kIdentLines by about 5 %.

### How --fit works

`pom2_burst_predict --fit` (or `decode_burst.py CODE --fit`) searches the
monitor's fitted constants — the JVC's nine (`kIdentLines`, `kIdentLow`,
`kIdentHigh`, `kRecharge`, `kOn`, `kOff`, `kSatRampLines`, `kSatThreshold`,
`kCutLines`) or the CM8802's three (`kMinBurstLines`, `kIdentLock`,
`kIdentSlow`) — for a set that meets every compared answer AND keeps every
pinned fact. It is deterministic (`--seed`, default 1): coordinate scans of
each constant over its search box, then seeded random moves of one to three
constants, then the smallest change that keeps the result (each moved
constant put back if it is not needed, then bisected toward its fitted
value, then rounded to three digits). It minimises the disagreements (WHERE
and WHAT alike), then the lines between the tester's and the model's markers,
then the number of constants moved, then how far. The search boxes are bounds of the
search ([F]), not claims about the hardware.

Its answer is either

    change kSatRampLines 8.4 -> 6.78
    ...

— a set of values that agrees with the tester AND with every pinned fact; or

    fit: no set of these constants satisfies all answers: a mechanism is missing
    conflict F16: not met by any set found even alone (with the pinned facts)

**"No set found" means the model's shape is wrong, not its numbers**: no
value of these constants reproduces both the photographs already pinned and
the tester's answers. That calls for a mechanism (a hold rule, an
identification that counts differently, a killer per frame), found by
photographs of the disagreeing screens, not for a constant moved. Each
remaining answer is fitted alone too: "not met even alone" points at the
pinned facts and that answer conflicting directly; "met alone, not together
with the other answers" points at the answers conflicting with each other.
Example on the JVC model as it stands: the answer "all in colour" after a run
of 16 burst-less lines (F16) cannot be met with the pinned facts — the [A]
16-line kill of 2-state bursts and an F16 held in colour are the same
killer.

A found set is a hypothesis to photograph, not a commit: change the
constants (with the new [A] citation and the old value's grade updated),
extend the test as above, and run `colour_burst`, `colour_burst_pipelines`
and `calibration_burst_decode`.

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
| G1 | look | TEXT BAND LAB | min(g,e)-9 | live (see § G1); starts as n 13 FULL g 2 t 19 e 2 entry before | live, on screen |
| G2 | photo | REFERENCE, NO BAND (colour) | -7 | 192: base from 2 | all 4 |
| G3 | photo | FULL TEXT, 1 LINE (colour) | -7 | 95: 2 TEXT ON; 96: 2 TEXT OFF; 192: base from 2 | 0-94: 4; 95: 0; 96-191: 4 |
| G4 | photo | FULL TEXT, 2 LINES (colour) | -7 | 94: 2 TEXT ON; 96: 2 TEXT OFF; 192: base from 2 | 0-93: 4; 94-95: 0; 96-191: 4 |
| G5 | photo | FULL TEXT, 3 LINES (colour) | -7 | 93: 2 TEXT ON; 96: 2 TEXT OFF; 192: base from 2 | 0-92: 4; 93-95: 0; 96-191: 4 |
| G6 | photo | FULL TEXT, 4 LINES (colour) | -7 | 92: 2 TEXT ON; 96: 2 TEXT OFF; 192: base from 2 | 0-91: 4; 92-95: 0; 96-191: 4 |
| G7 | photo | FULL TEXT, 8 LINES (colour) | -7 | 88: 2 TEXT ON; 96: 2 TEXT OFF; 192: base from 2 | 0-87: 4; 88-95: 0; 96-191: 4 |
| G8 | photo | FULL TEXT, 16 LINES (colour) | -7 | 80: 2 TEXT ON; 96: 2 TEXT OFF; 192: base from 2 | 0-79: 4; 80-95: 0; 96-191: 4 |
| G9 | photo | FULL TEXT, 17 LINES (colour) | -7 | 79: 2 TEXT ON; 96: 2 TEXT OFF; 192: base from 2 | 0-78: 4; 79-95: 0; 96-191: 4 |
| G10 | photo | SCHEDULE B, 40 LINES (colour) | -7 | 56: 19 TEXT ON; 57-95: 10 TEXT OFF, 19 TEXT ON; 96: 2 TEXT OFF; 192: base from 2 | all 4 |
| G11 | photo | B, TEXT ON AT HPOS 15 (colour) | -7 | 56: 15 TEXT ON; 57-95: 10 TEXT OFF, 15 TEXT ON; 96: 2 TEXT OFF; 192: base from 2 | 0-55: 4; 56-95: 3; 96-191: 4 |
| G12 | photo | B, TEXT ON AT HPOS 16 (colour) | -7 | 56: 16 TEXT ON; 57-95: 10 TEXT OFF, 16 TEXT ON; 96: 2 TEXT OFF; 192: base from 2 | all 4 |
| G13 | photo | 17 LINES AT THE BOTTOM (colour) | -7 | 175: 2 TEXT ON; 192: base from 2 | 0-174: 4; 175-191: 0; 192: 4 |
| G14 | photo | A: FRINGES ON TEXT? (fringes) | -7 | 56: 19 TEXT ON; 57-95: 2 TEXT OFF, 19 TEXT ON; 96: 2 TEXT OFF; 192: base from 2 | all 4 |
| G15 | photo | B: FRINGES ON TEXT? (fringes) | -7 | 56: 19 TEXT ON; 57-95: 10 TEXT OFF, 19 TEXT ON; 96: 2 TEXT OFF; 192: base from 2 | all 4 |
| G16 | photo | B, OFF AT 6: FRINGES? (fringes) | -7 | 56: 19 TEXT ON; 57-95: 6 TEXT OFF, 19 TEXT ON; 96: 2 TEXT OFF; 192: base from 2 | all 4 |
| G17 | photo | B, OFF AT 8: FRINGES? (fringes) | -7 | 56: 19 TEXT ON; 57-95: 8 TEXT OFF, 19 TEXT ON; 96: 2 TEXT OFF; 192: base from 2 | all 4 |
| G18 | photo | A, 80 COLUMNS (fringes) | -7 | 56: 19 TEXT ON; 57-95: 2 TEXT OFF, 19 TEXT ON; 96: 2 TEXT OFF; 192: base from 2 with 80COL ON | all 4 |
| G19 | photo | B, 80 COLUMNS (fringes) | -7 | 56: 19 TEXT ON; 57-95: 10 TEXT OFF, 19 TEXT ON; 96: 2 TEXT OFF; 192: base from 2 with 80COL ON | all 4 |

## The result form

The quick test needs none: its code carries the machine, the monitor and
every answer. For the photographs, one block per monitor, per machine — a
plain e-mail is fine:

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

- **First hardware run**, the quick test on a PAL //e (NMOS) with
  a JVC TM-1010PN, 2026-12-17: the disk booted, measured 20280 cycles, held
  its pictures and gave a code that decodes. Its answers are NOT taken as
  measurements: the marker was then a six-line block and the tester could
  not say which edge to align, and "top" / "below" were read as the strip.
  The wording and the marker were changed for that reason.
- **[A] PAL //e, tester report of 2026-12-18.** The full sequence ran
  without error on the same machine, including double lo-res and double
  hi-res. This confirms detection on that run. It does not establish
  calibrated colours or validate the revised quick-test marker.
- **Intermittent `NO AUX` on that //e with a 64K card.** Not reproduced: the
  test then (one address, `$0C00`) found the 64K card in POM2 and, in MAME
  0.288 `apple2e`, the 64K card, the 1K card and a RamWorks III; no model of
  card is known that would fail it. The disk now shows what it read (§ The
  64K test). [F] To narrow this down, record those ten digits and any
  `RETRY OK` after a cold power-on (a RamWorks keeps its bank through a RESET: [B] its manual v1.41).
- **Photo screens (A-F) still need measured comparisons.** The lock, the frame measurement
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
- **Group G and the revised quick test**: automated verification in POM2 (ctest
  `calibration_disk`: every band screen's accesses on their line and hpos,
  frame after frame, NMOS and 65C02, PAL and NTSC; the COMPUTED numbers
  against `ColourBurst.h` on each frame; the lab's keys, film and hold; the
  quick test typed with every kind of answer, in English and in French
  (the same code), and as each model answers; its code read back off the
  hi-res result page and decoded; a key typed during a redraw dropped;
  B14 typed at a normal pace reaching B14; `calibration_burst_decode`: the
  code the booted disk shows decodes with no disagreement against the model
  that typed it). The predictions are POM2's
  models, the Philips one [D]; the JVC model's answers to runs of 3-17
  burst-less lines are its own [F] parity rule (`PalDecoder::observe`) —
  exactly what the quick test exists to check. The marker line
  has not been seen on a real tube.
- The //c, //c+ and ][ / ][+ are refused (§ What the volunteer does). The
  //c has its own disk on this engine since 2026-12-16
  ([calibration_disk_iic.md](calibration_disk_iic.md)); its screens P3-P32
  and G1-G12 are this disk's B, C and D screens, unchanged, so the photos
  pair up (the //c's G is not this disk's group G, the text band).


## Volunteer archives

With pom2_disk built, run `tools/calibration/build.sh` to produce the IIe
and IIc ZIPs in build/calibration. The IIe archive includes the annotated
GUIDE.png. Each disk ships with its own French instructions from
`tools/calibration/guide/`. The `--check` option only checks payloads.
