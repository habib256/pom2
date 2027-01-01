# Beam columns: where a mid-line soft switch lands

Answers: at which byte column each display switch takes effect, on what evidence, and what the picture shows at the seam.

Files: `src/Apple2Display_Beam.cpp` (`frameCycleToPos`, `beamColForEvent`), `src/Apple2VideoDecode.h` (§ ShiftLoad, `sevenMLoresByte`), `src/Apple2Display_LoRes7M.cpp`, `src/ScreenLead.h`

The replay that uses these columns: [display-beam-racing](display-beam-racing.md).

## The rule

`Apple2Display::frameCycleToPos(emuCycle)` maps an event to `{scanline, byteCol}` with
`byteCol = clamp((emuCycle % 65) − 24, 0, 40)`. The 40-byte visible window opens at
horizontal cycle 25; the −24 is because the scanner has already latched its byte in
phi1 of the cycle whose phi2 the CPU uses, so an access in cycle N reaches the byte
fetched in N + 1. `beamColForEvent` then adjusts per kind:

| Switch | Column | Evidence |
|---|---|---|
| PAGE2 `$C054/$C055`, 80STORE, HiRes `$C056/$C057`, 80COL `$C00C/$C00D` | `hpos − 24` | they reach the byte fetched in the NEXT cycle, as a store to video RAM does ([A], below) |
| DHIRES / AN3 `$C05E/$C05F`, 80COL on (double hi-res on/off) | `hpos − 24` | goes with them; checked by eye on OLDSKOOL, not measured |
| DHIRES / AN3 `$C05E/$C05F`, 80COL off (HGR half-dot mask) | `hpos − 25` | the byte fetched IN the access cycle: [A] logic analyser |
| ALTCHAR `$C00E/$C00F` | `hpos − 25` | one column left of PAGE2: [A] VIDSYNC photographed on a //e |
| TEXT `$C050/$C051`, MIXED `$C052/$C053` | `hpos − 23` | one cycle after a PAGE2 flip on the same cycle: [A] tomcw's photos |
| AN2 `$C05C/$C05D`, dual-bank character ROM only | `hpos − 24` | PAGE2's, by default: [F] not measured; settled by a photograph or a trace of a mid-line `$C05C/$C05D` |

AN3 is the one kind whose column depends on the state: `beamColForEvent` gets the
80COL state of the event's own moment from a pre-pass in time order.

**Do not move a single kind against a single demo**: calibrate all of French Touch's
parts at once with `grouik_sync_probe` (target `probes`). Pinned by
`raster_switch_kind_offset` (a mid-line HiRes split lands on the same byte column as a
PAGE2 split on the same cycle) and `beam_view` (the debugger's beam view against the
painter).

## Evidence

**The absolute anchor, `$C019`.** `$C019` and the //c's VBLINT carry a one-cycle lead.
[A] arekkusu42's BEAMPOS (VidModes disk, 2026-04-21) compares the `$C019` edge with the
floating bus, two reads POM2 stamps alike: the CPU reads in PHASE 0, after the
scanner's counters advanced. Without the lead BEAMPOS fails by exactly one cycle on every
//e and on the //c; with it BEAMPOS passes, and so does its FLOATBUS disk
(nine spot checks per machine), on //e unenhanced and enhanced, //c, PAL and NTSC. Every
French Touch part syncs on `$C019`, so the lead and the columns move together: the DIX
corpus frames (menu, the tour's 16 parts, OLDSKOOL and DIGIDREAM SID on the //c) are
pixel for pixel those of the former convention, only at a slightly different instant.
The user ran DIX by eye in POM2 on the //c PAL with this anchoring on 2026-11-08: "DIX
est excellent" (a visual check of the emulator, not a hardware measurement).

> **Old convention.** Before the re-anchoring of 2026-11-08 every offset was quoted one cycle larger:
> old −25 is today's −24, old −24 is today's −23. The French Touch figures below are
> in the OLD convention.

**Logic analyser.** [A] S. Champailler, traces of a real PAL //e rev B (Accurapple
`composite/tests/logic_ana` @ 69f45f3). After the soft-switch access cycle:

- LORES/HIRES change the LS166's load on the 3rd LDPS, TEXT on the 4th (GR+2 moves
  2.41 µs after the access); 80COL's first or last aux load belongs to the 3rd.
- AN3 with 80COL off only masks HGR's half-dot delay (bit 7). `test_p_line88.lac`
  (`multi_tests.s` test_P: `LDA AN3OFF / LDA $01 / LDA AN3ON` mid-line in HGR): the
  IOU's AN3 pin moves 0.8 µs into the access, and the first byte delayed again after
  AN3ON is on the 2nd LDPS from the access, the byte fetched in that cycle.
- With 80COL on, AN3 starts or stops the aux loads, which follow 80COL's schedule.

**TEXT/MIXED behind PAGE2.** [A] tomcw, AppleWin GH#656, real //e PAL photos; [B]
Sather, *Understanding the Apple IIe* p. 8-11 (page image: GR+2, GR delayed two scanner
clocks; p. 8-9: MIXED switching "delayed by two scanner clocks"); audit
[parite-apple2video](../archive/parite-apple2video-2026-11-01.md).

**PAGE2 and HiRes, from French Touch's DIX**, the release built for real PAL machines
([A]: timings tuned on the real machines, [conventions](../conventions.md)), measured
with `grouik_sync_probe` on 2026-11-08, old convention:

- [A] Crazy Cycles II part 1 draws 8 cells × 5 bytes with PAGE2 flips 5 cycles apart. At
  −24 every boundary sits one column right (a sliver at column 0, a 4-byte last cell);
  at −25 every flip is at cell phase 0.
- [A] Mad Effect's silhouette edges sweep beam cycles 40-64, and all land on screen only
  for an offset of exactly 25. (The comment at `beamColForEvent` says "in [25, 40]" for
  the same measurement; not reconciled.)
- OLDSKOOL FORT ET VERT's only mid-line switches are HiRes at cycles 25/26: 2 columns
  off with both switches at −24, 1 column off with PAGE2 alone moved.
- Checked by eye by the user in POM2 at −25 (not a hardware measurement): OLDSKOOL
  "parfait" on the unenhanced //e PAL (it is 6502-only), Mad Effect "parfait", Mad
  Effect 2 and Crazy Cycles II "parfaitement calé", Crazy Cycles "marche parfaitement".

**Traps, so nobody re-tunes against one demo again:**

- A standalone `MADEF.dsk` of unknown build gives −24 (old) for PAGE2, one column off.
  Its source ships both a "REAL PAL" and an AppleWin `RET_VBL`, and an image dated
  before June 2020 may carry the timing of the author's first card, a MEGA Audio, whose
  interrupt is one cycle late (AppleWin #796), the size of this error. The current DIX
  builds are timed on real Mockingboards (Grouik, e-mail of 2026-11-29;
  docs/dev/audio-megaaudio.md § The timing reference is the real Mockingboard).
- The T1CL/T2CL "IRL" comments in `loader.a` predate the current 13-cycle PHA prologue.
  Corrected for it, their ranges are $0A..$11 and $D0..$D7, and POM2's reads fall inside
  them.

### ALTCHAR and 80COL

[A] arekkusu42's VIDSYNC (VidModes_260421, the disk `arekkusu_disks` runs; source
`src/VIDSYNC.S` in the release zip) runs one 65-cycle loop for every switch (on, then off
five cycles later) over a five-column box between chevrons, and compensates each switch's
latency in its own timing. MAME PR #15247's "VIDMODE LATENCY" photographs (page image)
show, on a real //e, the ALTCHAR box's five Apple logos exactly between the chevrons, like
the PAGE2 box's five 2's.

Traced in POM2 on that disk, the `on` writes land at hpos 39 (TEXT, MIXED), 40 (PAGE2,
HIRES, 80STORE) and 41 (ALTCHAR, AN3, 80COL). With the box at column 16, TEXT's
`hpos − 23`, PAGE2's `hpos − 24` and AN3's `hpos − 25` all put it there; ALTCHAR at
`hpos − 23` would put the logos two columns right (rendered with the //e character ROM).
The table beside the photographs gives the same order (TEXT/MIXED 3, PAGE2 2, ALTCHAR 1
on the IIgs scale, "//e −1"), and [D] MAME `apple2video.cpp` @ mame0289 delays
`altcharset_w` like `an3_w`.

In 80 columns the ALTCHAR change falls between a column's aux and main halves ([B,
inferred] from Sather p. 8-14's bus timing; [D] MAME's notes in that PR: seven 14M later;
unmeasured). A byte-column split cannot show it: it is placed as in 40 columns, one
80-column character early.

80COL, also written at hpos 41, lands at column 17 under its own logic-analyser rule,
which is left as measured. The table's note b ("//e shifts 80VID to left") is about where
80-column video sits:

- [A] Accurapple's captures (`test_c_palhal.lac`, `test_n_palhal.lac` @ 15ed7739) show
  LDPS' falling ~345 ns after PHASE 0 falls in both modes, and also ~835 ns after it in
  double-res, so the aux byte leaves 7 dots of 14M before the place of a 40-column byte.
  [B] Sather, *Understanding the Apple IIe*, p. 8-26, says the same.
- So a frame that shows both kinds of line is published **567 dots wide**, the double-res
  lines from dot 0 and the others from dot 7 (`Apple2Display::noteDoubleResRows`, applied
  to the finished picture by `assembleLeadFrame`; pinned by `horizontal_split_560`). Any
  other frame keeps its 280 or 560 dots. The window places such a frame with
  `ScreenLead.h`. An RGB card shows it too ([A] a photo, beside the code).
- Left aligned, [F]: a frame with a line that is double-res on one side only, and a VidHD.

## The seam is decoded from the dots actually sent

Each segment is painted from its own page and mode, but the composite decode of a pixel
sees the dots on both sides:

- On the 280-wide LUT paths (NTSC, Medium, 4-bit), when the frame has no 560-wide segment,
  `renderBeamRacing` re-decodes the two pixels either side of a graphics switch (HGR page
  ↔ page, HGR ↔ LORES) from the left segment's last byte and the right one's first, and
  the whole column before a change of shift rate (next section).
- In `fillCompositeSignal`, a delayed HGR byte (bit 7) starts with the last dot actually
  emitted, even when another page or TEXT emitted it.

That follows the //e's half-dot delay ([B] Sather, *Understanding the Apple IIe*, ch. 8);
the colours at the seam are the decode's, [F]. `dix_modpage_split` leaves those two pixels
out of its per-page comparison. The `pal/split-midline` goldens and the corpus checks
`dix-oldskool-iic` checkerboard-a/b/c and `deater-hectic` raster/raster-later include the
seam columns.

## The column in flight at a change of shift rate

On a //e every byte column reaches the 74LS166 as an 8-bit pattern from the video ROM, and
the register rotates end around between loads. The timing HAL clocks it every 14M in
LORES40 and every other 14M in TEXT40 and HIRES40 ([B] Sather, *Understanding the Apple
IIe*, pp. 8-12 and 8-14, page images; the ROM's HIRES patterns have their MSB set, a dark
eighth dot). A HIRES/LORES or TEXT/LORES switch changes that rate while the last pattern of
the old mode is in the register: that one column keeps its own pattern, shifted at the new
rate. A HIRES or TEXT pattern is squeezed to one dot per 14M and wraps round (a 7 MHz
alternation, grey on a composite monitor); a LORES pattern is stretched.

- **Ticks**, [A] S. Champailler's logic-analyser captures of a PAL //e rev B (Accurapple @
  15ed7739, `composite/video_scanner/test_g_hires_lores.lac` and `test_i_gr40_txt40.lac`):
  counted from the load, shifts at 2, 4, 5 … 13 when 7 MHz becomes 14 MHz, at 1, 2, 4 … 12
  the other way; the next load is the new mode's.
- **Which column:** the old mode's last, `hpos − 25` for HIRES (SEGB moves after the 2nd
  LDPS' from the access), `hpos − 24` for TEXT (GR+2 after the 3rd).
- **Which byte:** the old mode's own, fetched and decoded in the old mode. Sather's
  p. 8-39 footnote has the RAM address switch on GR+1 and reach the ROM aligned with its
  GR+2 inputs; HIRES's address and SEGB are one scanner clock apart the same way, so no
  byte is fetched in one mode and decoded in the other.
- **Code:** the rule lives once (`Apple2VideoDecode.h` § ShiftLoad: `inFlightDots`;
  `Apple2Display::singleResLoad`, `rateChanges`). `fillCompositeSignal` rewrites that
  column of the signal (`signalInFlightColumn`), which the OE GPU, its CPU twin and the
  AppleWin decoder all read; the LUT paths' seam re-decode (`renderBeamRacing`'s `join`)
  decodes the same dots over that column and two pixels either side (a TEXT side keeps its
  crisp dots).
- A page flip, and HIRES ↔ TEXT, keep the rate: no column in flight.
- **TEXT's eighth dot** is the pattern's MSB in the //e video ROM, the cell's background
  (set on every normal pattern, clear on every inverse one, the same on all eight rows),
  read from a 4 KB set. **Trap:** it is not the glyph's eighth row, which is not blank on
  13 of that ROM's text codes ('_' at $1F/$9F/$DF and ten MouseText glyphs).
- Two changes of rate one column apart (`JMP ($C056)` reads $C056 then $C057) put two
  columns in flight; the LUT re-decode of the second takes the first as it was sent.

**[F] Not settled:** a delayed HIRES byte in flight (derived: loaded one 14M late, then
shifted from tick 3); the //c (assumed to shift as the //e); the ][ / ][+ (other shift
registers, not modelled); the 80-column and double modes; MIXED rows 160-191. Settled by
test_g's capture over bytes with bit 7 set, and the same captures on a //c.

**Not modelled:** a switch whose new mode's first column would be 40 (a HIRES/LORES access
at hpos 64, a TEXT one at hpos 63) leaves column 39 in flight on the model's own terms, but
`forEachBeamSegment` gives no segment at column 40, so column 39 is painted at its own rate.
The monochrome modes and the 560-wide LUT frames (any 80-column or double segment) do not
apply the rule either.

Pinned by `horizontal_split_composite` (the four cases dot by dot, written from the captured
ticks, and TEXT → LORES over '_') and `horizontal_split` (the LUT column decodes grey; two
switches one column apart).

## 7M LORES

AN3 low with 80COL off in LORES graphics is a mode of its own: [B] Sather, *Understanding
the Apple IIe*, p. 8-22, "an abnormal undelayed 7M LORES mode can be selected by resetting
80COL and bringing FRCTXT' low", the lo-res pattern shifted at HIRES40 speed: fragmented
blocks, except 0000 black, 1111 white, 0101 violet/green and 1010 green/violet by column
parity.

- POM2 draws what the shift register sees: one undelayed HGR byte per column, bit k =
  nibble bit (2c + k) & 3 (`sevenMLoresByte`; [D] AppleWin @ 98b72658
  `updateScreenDoubleLores40` builds the same bytes), through the HGR painters, so every
  pipeline (LUT, mono, composite signal, beam-split bands) gives it the HIRES40 colours.
- [B] The bit order inside the 7 MHz load follows from Sather pp. 8-12 (the nibble twice,
  rotated two bits in odd columns), 8-14 (LSB first) and 8-22 (VID7M = 7M), page images. No
  capture: Accurapple's `multi_mode.s` TEST 8 (LORES40 ↔ LORES7M) on a real //e would
  confirm it.
- A Le Chat Mauve keeps its lo-res decode [F].
- Not modelled: Sather's other way in, holding CONTROL-RESET over a lo-res screen.

Pinned by `dlgr_render_smoke` (§ 7M LORES).
