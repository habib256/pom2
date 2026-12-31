# The //c calibration disk — real //c machines against POM2's models

*(Built 2026-12-16. Nothing on it has run on a real Apple //c yet: every
picture and every prediction below is POM2's.)*

A bootable 5.25" disk for an Apple //c — PAL with Le Chat Mauve's
"Adaptateur IIc" on the DB-15 first, then PAL composite, NTSC composite,
and the //c Plus — with 78 numbered screens in six sections, the same look
and keys as the //e disk ([calibration_disk.md](calibration_disk.md)), the
same engine (`tools/calibration/`), and a page of automatic results with a
check digit per line. It asks the machine the questions of the //c
measurement specification drafted on 2026-12-16 for the measurement disk
work ([measurement_disk_plan.md](measurement_disk_plan.md); its question
IDs A-01 … G-19 are kept in the tables below) that a program and a phone
photo or film can settle.

## Files and build

| Path | What |
|---|---|
| `tools/calibration/patterns_iic.py` | THE //c table: every screen, its picture, every soft-switch access, the reel's 24 sequences, the timed reads of the boot and of the results page; imports `patterns.py` (helpers, the //e screens it repeats); writes `patterns_iic.inc` and `patterns_iic.md` (the table below) |
| `tools/calibration/calib_iic.s` | the //c build: the //e engine (`engine.inc`, `kernel.s`, `screens.s`, `bench.s`, `draw.s`) assembled with `IIC` defined, plus the three files below |
| `tools/calibration/machine_iic.s` | stage 0, identity, CPU, ROM CRC, the language card and aux copies, the //c Plus slow-down, the VBLINT lock, the generated PRE (VBL disarm, the reel's one-shot) |
| `tools/calibration/screens_iic.s` | contents page in sections, key dispatch, status lines, text pages, the reel's keys and automatic advance, the two //c picture commands (COPY, RAMP) |
| `tools/calibration/results_iic.s` | R1 automatic results, R2 serial clock (opt-in), R3 one-hour frame counter (opt-in) |
| `tools/calibration/calib_iic.cfg` | ld65 map: loaded at `$0C00`, entered at `$6000` |
| `tools/calibration/calib_iic_payload.bin` | the committed build product the ctest boots (a build tree need not have ca65; the Linux CI leg installs cc65 and checks it with `calibration_payload_current`) |
| `tests/calibration_disk_iic_test.cpp` | ctest `calibration_disk_iic`; with `--shots DIR`, a PPM of every screen |

```bash
tools/calibration/build.sh            # both disks -> build/calibration/calib.dsk, calib_iic.dsk
tools/calibration/build.sh --update   # refresh both committed payloads
tools/calibration/build.sh --check    # = ctest calibration_payload_current (both payloads)
build/test_calibration_disk_iic --shots /tmp/shots   # every screen, RGB / PAL / NTSC, as PPM
```

**The //e payload does not change.** Every //c difference in the shared
engine files sits behind `.ifdef IIC` (memory map, PRE, the reel's hook,
the contents page, the letters, the status lines, `video_text`, page 6 =
aux HGR page 2, the 80STORE switches in the bench); `build.sh --check`
compares the //e bytes with `calib_payload.bin`, and ctest
`calibration_disk` still boots them.

**Memory.** 42,085 bytes: more than the //e's 32,683, more than `$6000-$BFFF`.
The loader (`pom2_disk boot … --load 0C00 --entry 6000`, POM2's own, no
Apple code, 165 sectors) fills `$0C00-$BFFF`; `$0C00-$5FFF` is a staging
area emptied before anything is drawn there: the pattern data (LCDATA,
9 KB) goes to the language card (bank 2, `$D000-$FFF9`, read there with
`$C080`), each screen's picture (AUXPIC, 11.8 KB) to aux `$6000-$BFFF`, and
is copied back to POOL to be drawn. Code and strings from `$6000`. The
disk takes about 14 s from power-on to M1 (measured in POM2, //c PAL:
M1 running at 14.16 M cycles; bug hunt pass 5).

## What the volunteer does

1. Power the //c **off for 30 seconds**, put the disk in the internal drive,
   power on. The first screen is **M1**, the adapter's power-on latch,
   before the disk has touched AN3 or 80COL. Its third header line says
   `COLD BOOT: VALID`, `WARM BOOT: NOT VALID` (the disk found its own mark
   in aux memory: the machine was not off long enough) or `LATCH ALREADY
   CHANGED` (M1 shown again later). Photograph it.
2. **ESC** opens the contents page: 78 screens in six sections — **M**
   Chat Mauve (RGB), **P** composite, **N** NTSC and monitor kinds, **G**
   timing and machine, **F** free bench, **R** results — and its second
   line, what the disk found: `//C ROM 4 PAL 20280 COLD BOOT` (ROM 255, 0,
   3, 4; `//C+ ROM 5` on a //c Plus; NTSC 17030 or PAL 20280).
3. Keys, anywhere: **SPACE** / **→** next, **←** previous, a **section
   letter** its first screen, then **digits** (M, 1, 9 = M19), **ESC** the
   contents, **RETURN** the help overlay (PHOTO / FILM / LOOK with the
   exposure for the standard), **Q** quit (adapter in colour, a //c Plus
   back at its speed, VBL interrupt off). In the reel (M19): **SPACE** /
   **←** step the 24 cases, **TAB** runs them alone (each case three times,
   2 s each) for a film, and stops by itself after the 24th case (about
   3 min); TAB again stops it earlier. On R2: **T** sends. On R3: **H**
   starts the counter, ESC stops it.
4. Each screen holds still until a key; after a key, about a second of
   garbage (the picture is copied from aux memory first: 1.0-1.1 s measured
   in POM2) and up to 8 frames of lock. After a section letter, and after a
   digit a second one may follow, the disk waits about 0.7 s for the next
   key before it draws (`screens.s` `show_wait`, 2026-12-17): before, a
   key typed during the copy replaced the one before it in the keyboard
   latch, and `M19` typed at a normal pace landed on M9. One key typed
   during a redraw still waits in the latch and is taken.
5. On a //e, a ][ / ][+ or a IIgs: a message and nothing else (a //e is
   sent to the //e disk; a IIgs is supported by neither). A frame that
   is neither 20280 nor 17030 cycles: a message (an accelerator).

## How to photograph, by display

General rules as for the //e disk (§ How to photograph there): **manual
exposure**, 1/25 s on PAL, 1/30 s on NTSC (or 1/12.5, 1/15); **fixed white
balance** (daylight, 6500 K); the whole screen and the bezel, facing it;
the monitor's knobs at their centre detents; note the machine (//c PAL or
NTSC, ROM version as shown, a //c Plus), the display (maker, model), the
input used, and the screen numbers.

| Display | Advice |
|---|---|
| **RGB / Péritel TV through the adapter** | The M section is for this. Write the adapter's label (A2M4020F) and the TV's model. A Péritel TV often has its own "RGB" input setting: note it. A capture through an RGB path (OSSC, RetroTINK on SCART RGB) is better than a photo for M6 and M7 (colours), a photo is enough for everything else. Expose for the white bars: a TV's sharpening halos are not the adapter's. |
| **Composite, PAL //c** | Sections P and N. Write which input: the RCA jack, DB-15 pin 12 through a cable, the A2M4023 PAL adapter (P2 is for its owners), SCART CVBS or RF. Say whether the monitor shows colour at all (P1) — that answer alone is wanted (spec B-01). |
| **Composite, NTSC //c, colour** | Sections P and N (N1, N2: where the colour goes and returns). An AppleColor Composite or a TV; write the model. |
| **Monochrome** (Apple's //c monitor, any mono) | N3 (phosphor colour, sharpness), the G section (seams read best in mono), M18. A colour photo of a green/amber screen is fine; no white-balance correction. |
| **LCD / capture device** | Its own decoder (deinterlacer, scaler, comb filter) decides the picture: a composite capture says nothing about the Apple, so only the G section (column positions) and R1 are worth it. An RGB capture of the M section is welcome (above). |

**FILM**: M19 (the reel, about 3 minutes with TAB) at 50 frames per second
or more on PAL, 60 on NTSC; keep the phone still.

## The sections

POM2's rule for where a mid-line switch lands is
`Apple2Display_Beam.cpp` `beamColForEvent`: PAGE2 / HIRES / 80STORE /
80COL / DHIRES with 80COL on at column h − 24, TEXT / MIXED at h − 23,
ALTCHAR and DHIRES with 80COL off at h − 25; the //c's chips "assumed to shift
the same way" as the //e's ([F]). The kernel is the //e disk's (§ The beam
kernel there): 65-cycle line routines compiled at run time, the frame
program from line 200 round to line 199, interrupts off. Only the lock and
VBL differ (§ The lock).

### M — Le Chat Mauve "Adaptateur IIc" (RGB / Péritel)

The adapter sees only the DB-15 ([B] Apple IIc Technical Reference 2nd ed.
Table 11-17, read on OCR): no AN3, no 80COL, no data bus. POM2 models it as
the patent's two-bit shift register — data 80COL, clock the AN3 rising edge
`$C05E→$C05F` (`LeChatMauveCard.cpp` `clockFifo`), power-on COL140
(`armPowerOnLatch`, [B] for the Féline, [E] for the adapter), 160 folded to
COL140 (`dhgrModeFor`). **The latch probe picture (LPP)**, M1-M5, M17 and
the reel: double hi-res from line 40, band L (bytes 1-13) code 6 with bit 7
set, band M (14-26) code 6 bit 7 clear, band R (27-38) bytes `$21`; header
and label strip in HGR with AN3 off and 80COL off (no clock). Reading: L and
M solid blue = **COL140**; L and M thin stripes = **BW560**; L blue, M
stripes = **MIXED**; R two colours per byte = a **160** decode.

**The clocking rule of every screen.** An M screen re-clocks its latch once
a frame, in VBL (line 192: `$C05E`, 80COL a, `$C05F`, `$C05E`, 80COL b,
`$C05F`), and its display never raises AN3 unless 80COL is on (so the latch
stays COL140), or never at all when its latch is not COL140. M1 never
raises AN3. Every text page of the disk first puts the latch back to COL140
(two edges with 80COL on), ending with AN3 high, so the ROM's `$C05F` at a
Ctrl-Reset is not an edge: the adapter is left in colour (the latch
survives a reboot, [A] AppleWin #633). The P and G screens repeated from
the //e raise AN3 only with 80COL on, except G15 (AN3 off with 80COL off,
by definition; it leaves the latch 00 until the next text page).

| Screen | Spec | Settles | Outcomes, and what each means for POM2 |
|---|---|---|---|
| M1 power-on latch | A-01 | `armPowerOnLatch` for `IIcAdapter` | COL140 = the Féline rule is the adapter's: `[A]` replaces `[E]`. 560 mono = the Video-7 patent's power-on: `IIcAdapter` takes `0b00`. Valid only with `COLD BOOT: VALID` |
| M2-M5 the four sequences | A-02 | `clockFifo`, `dhgrModeFor` | as POM2: BW560, COL140, MIXED, COL140 (160 folded). Another picture: the latch rule differs (plan P5 opens with data) |
| M6 LORES / DLORES | A-08 | the adapter's lo-res path (`Apple2Display_ChatMauve.cpp`, [F]) | bars in palette order in both rows = POM2; rotation, or a block split in two colours = the adapter decodes the dot stream (a DHGR-like decoder for lo-res) |
| M7 palette, greys, HGR 6 | A-09 | `ChatMauvePalette.h` (the Féline capture, [D]) | an RGB capture: the adapter's palette; a photo: the order, whether 5 and 10 differ |
| M8-M12 MIXED | A-11 | the MIXED band through the adapter | crisp text = POM2; colour garbage in rows 20-23 = the band goes through the DHGR rule (TEXT ≠ ¬GR in DHGR mode) |
| M13 text 40/80 | A-10 | `textMode` (white, no colour text) | white = POM2; a colour = a text mode to model |
| M14 text, DHIRES on, aux `$1F`/`$C4` | A-10b | no F/B text on the adapter (POM2) | white = POM2; colours per aux byte = a Video-7-like F/B mode |
| M15 HGR edges, bit-7 pairs | A-07 | `renderHiResChatMauve80`, the bank of a straddling cell, the first/last dots ([D] AppleWin only) | the colour of each pair's shared cell (which byte's bit 7 wins); whether dots 0, 1, 278, 279 show |
| M16 MIXED boundaries | A-06 | mixed DHGR cut / repeat over a free 4-dot grid ([A] one unit) | each bit-7 change at the four grid phases (stream bytes 20-23): POM2's capture is the prediction; a second unit |
| M17 latch changed mid-frame | A-05 | the latch replay (`forEachBeamSegment`, `latchBefore`), the AN3 column (h − 24, [F]) | BW560 to line 64, MIXED to 128, COL140 below; the line and column where each change lands |
| M18 40/80 alignment | A-13 | 80-column picture against 40 (POM2 since 2026-12-31: 7 dots left, as on a //e; MAME: aligned) | 80 columns half a character left = POM2, the //e's shift; `!` columns in line = MAME |
| M19 the reel | A-03 | plan P5: does the adapter infer 80COL from what it sees? | § The reel |
| M20 adapter set to colour | A-99 | hazard | a text page; the latch COL140 |

### P — composite (PAL //c first)

New //c screens, then screens repeated from the //e disk **unchanged**
(same pictures, same cycles; the header's second line says `SAME AS //E
B5`), so a //c photo and a //e photo compare pattern by pattern.

| Screen | Spec | Settles | Outcomes |
|---|---|---|---|
| P1 colour test card (HGR 6, crosshatch, LORES 16, MIXED) | B-01, B-08, C-04 | DEV § PAL colour encoder, the owner's open decision: what each monitor shows of a //c PAL's NTSC-style chroma | colour / monochrome / unstable colour — per monitor model and input |
| P2 TEXT inside graphics (lines 40-79, hpos 40-52), MIXED, LORES 16 | B-02 | the A2M4023: the //e's PAL encoder, or a transcoder ([E]) | text white = an encoder that clears on text (`PalColourEncoder` applies); coloured = a transcoder |
| P3, P4 = //e A8, A9 | B-04, C-01 | MIXED text colour on the //c ([E]) | coloured fringes = POM2 (burst kept); crisp = a //c rule |
| P5-P8 = //e A1, A2, A3, A5 | B-01, B-08 | references | as on the //e disk |
| P9-P15 = //e C15-C21 (TEXT off at hpos 11-17, on at 6) | B-03, C-02 | `kBurstTextLag` on the //c ([F]: the //e's) | where the colour goes; the //e disk's table gives POM2's states per hpos |
| P16 = //e C13 (sweep in bands) | B-03 | the same in one photo | |
| P17-P22 = //e C4-C6, C10-C12 | B-03 | partial bursts | |
| P23-P32 = //e B1-B7, B15-B17 | C-03 | burst loss | |

The specification's B-03 has TEXT on at hpos 2; the //e's screens (on at
6) are kept so the two disks pair up: both are inside HBL, before the burst.

### N — NTSC composite and monitor kinds

| Screen | Spec | Settles | Outcomes |
|---|---|---|---|
| N1 burst-less bands of 1, 2, 4, 8, 16, 32 lines (16 lines apart) | C-03 | `BurstMonitor.h`, the NTSC killer ([D] GSSquared's AppleColor model) | per band: colour kept, or lost from line x to y |
| N2 burst-less 64 lines (0-63) and 100 lines (92-191) | C-03 | the killer after a long run (GSSquared: ~131 lines) | first grey line, first coloured line after |
| N3 text and a white field | C-04 | mono phosphor tints (`Apple2Display.cpp`, amber [E]) | the //c monitor's phosphor colour |

The spec asks for 30-line gaps in N1; the frame holds 16.

### G — timing and machine

| Screen | Spec | Settles | Outcomes |
|---|---|---|---|
| G1-G12 = //e D1-D12 (seams: HIRES, PAGE2, TEXT, LORES/TEXT, AN3, 80COL) | G-01 | `beamColForEvent` on the //c ([F]: the //e's, the TMG/GLU "assumed to shift the same way") | the seam moves one byte per band from hpos 30; a column off by one for a kind = a //c table |
| G13 MIXED (rows 20-23, 2-line bands, hpos 30-45) | G-01 | MIXED's column (h − 23) | |
| G14 80STORE with PAGE2 on (page 2 → page 1 at the seam) | G-01 | 80STORE's column (h − 24) | |
| G15 DHIRES on with 80COL off, HGR, bit-7 bytes | G-01 | h − 25, and the half-dot shift lost right of the seam | |
| G16 ALTCHAR (flash → MouseText) | G-02 | ALTCHAR's column (h − 25 in POM2, from [A] arekkusu42's table on a //e; not measured on a //c) | |
| G17 LORES with DHIRES on, 80COL off | G-03, A-12 | `sevenMLores` for the //c ([F]) | fragments as on the //e = keep; plain lo-res = drop it for //c-class |
| G18, G19 the 256 codes, ALTCHAR off / on; rows 20-23 with `$C05D` read at line 160 | G-13 | which character ROM a localised //c has; AN2 on a //c (POM2 switches the //e's alternate set) | one photo per keyboard-switch position; rows 20-23 like the grid = AN2 ignored |

The spec's G-01 also had a video-RAM store as a self-calibrating reference
band. The kernel stores only to soft switches; the calibration is R1's
floating-bus line instead (six beam positions, the column of each).

### F1 — the free bench

The //e's (§ F1 there), with 80STORE (`$C000`/`$C001`) added to the 14
switches: TEXT, MIXED, PAGE2, HIRES, DHIRES (`$C05E`/`$C05F`, IOUDIS on),
80COL, ALTCHAR, 80STORE. Aux pages hold patterns too (80-column and DHGR
experiments). The header shows the live values.

### R — results and the opt-ins

**R1, the automatic results.** No question asked, nothing written outside
RAM. Each line ends with a **check digit** in column 39: the line's
characters from column 0 through the last non-space, as ASCII codes,
weighted 1, 2 … 10, 1, 2 …; the sum modulo 11; 10 is written `X`
(`results_iic.s` `check_digit`; the ctest recomputes it). A misread
character changes it.

| Line | Read or measured | What it says | POM2 today (//c PAL, ROM 0) |
|---|---|---|---|
| `ID 06 00 04 ROM 4 PAL 20280 COLD` | `$FBB3 $FBC0 $FBBF`, the standard, the boot | identity | `ID 06 00 00 ROM 0 PAL 20280 COLD` |
| `CPU 65C02 DECIMAL-Z 1 RMB0 n` | `$99 + 1` in decimal (Z valid on a 65C02); `.byte $07,$EA` (RMB0 on a Rockwell/WDC part, two NOPs otherwise) | which 65C02 | `RMB0 0` |
| `VBLINT 0 1 1 0 1 0 OK` | after the lock: `$C019` at E+F−1, at E+2F, again, after a read of `$C07E`, at the next edge, after `$C070` | the frame is F cycles; [B] Tech Note #9: the latch holds through reads, `$C07E` and `$C070` acknowledge (G-05) | `OK` |
| `FBUS +0 +0 +0 +0 +0 +0 OK` | `LDA $C050` at six beam positions (line 0 hpos 26 … line 191 hpos 56) over HGR page 1 filled with `(L & 7) << 5 \| c` | the **lock's calibration** (G-04): the column each read got, minus POM2's prediction; `?` a byte from another line | `+0` ×6 |
| `LOW7 19K 41F 60F 61F 62F 63F` / `LOW7 64F 65F 66F 67F 7EF KEY nn` | `$C019 $C041 $C060-$C067 $C07E` at two positions, each against the floating-bus byte, the key latch and zero | the low 7 bits of each (G-06): F floating bus, K key latch, 0, ? | as shown ([D] MAME `c000_iic_r`) |
| `SER1 ST 50/50 CM 00 CT 00 MIR YYY`, `SER2 ST 10/10 …` | port 1 `$C099-B`, port 2 `$C0A9-B` (status 16 times: OR / AND), against `$C09D-F` / `$C0AD-F` | DCD/DSR with nothing plugged (G-08), the A2 mirror (G-07) | the idle ACIA (`Memory.cpp`, no SSC in the SDK) |
| `SERFLT 90 F 97 F A0 F A7 F` | `$C090 $C097 $C0A0 $C0A7` at the two positions | floating bus there (G-07) | `F` |
| `PDL 128 128 BTN 0 0 1 0 0` | PDL(0), PDL(1) (11 cycles a count), `$C061 $C062 $C063 $C066 $C067` bit 7 over 16 reads (X = varies) | the game port's idle state (G-14) | `128 128`: centred paddles (`game_port_connected` on) |
| `RAM MAIN LC 00FF00FF 47/48 MIX 1`, `RAM AUX … /180 …` | stage 0: the LC RAM bank 2 and `$E000-$FFFF` (48 pages), aux `$0C00-$BFFF` (180 pages), before anything is written: the first page's class (its 4 bytes when the page repeats them), pages of it, MIX pages | the power-on RAM (G-12); main below `$C000` has been through the firmware and the loader | POM2's fill `00 FF 00 FF` ([D] MAME); the one MIX page is the //c ROM's IRQ vector at `$FFFE` (§ What POM2 and MAME answer) |
| `LC 1 0 CRC0 xxxxxxxx CRC1 xxxxxxxx` | `$C011`, `$C012` bit 7 before any `$C08x`; CRC-32 of `$C100-$FFFF` in bank 0 and bank 1 (`$CC00-$CFFF` left out on a //c Plus); `NONE` on ROM 255 | the LC state at power-on; the ROM (a dump request if unknown) | the CRCs of the dumps |
| `PLUS 3.2X C041 1111 C060 0` | //c Plus: loops a frame before / after the slow-down (×10), `$C041` bit 7 at each step of the CGGA sequence, `$C060` bit 7 over 64 reads | D-02, D-01 | `PLUS NONE C060 n` on a //c |

### R1 edge and CPU measurements

Read the last line from left to right. POM2 predicts
`EDGE 1110000 1110000 DC00 FC00 5C01`. The final column is the usual
check digit. The disk displays the observed bits without grading them.
Keep the ID, CPU, VBLINT and FBUS lines in the photograph. Record the CPU
marking if already known. RMB0 alone cannot identify an NCR chip.

| Field | Measurement | Interpretation |
|---|---|---|
| First seven bits | With VBL armed, store to $C070 at offsets −3 through +3 from the first cycle where $C019 sees VBL | A 1 means the new edge survived the acknowledgement. |
| Next seven bits | With VBL disabled, store to $C05B at the same offsets | A 1 means enabling caught this frame. |
| DC and FC | Set X to 1 and run the opcode with operand $C050 twice, starting in graphics then text. Read TEXT via $C01A after each run. | 00 selects graphics (absolute), 11 selects text (indexed), 01 leaves both states unchanged. The last case alone cannot identify the address read. |
| 5C | Run `5C 15 00` before two $C019 samples scheduled at E−1 and E assuming eight cycles. | 01 indicates eight cycles, 00 a shorter instruction, 11 a longer one. This does not identify its bus addresses. |

Each VBL trial locks afresh, clears the previous flag, keeps IOUDIS off
and samples $C019 at E + 6500 cycles. The fourth bit tests same-cycle
priority. POM2 processes the edge first in both cases [F]. The CPU
tests are skipped on a detected 65816 because these opcodes are jumps.
Use the disk on the intended 65C02 machines. The two timing probes
assume the VBLINT lock passed and the CPU runs at stock speed.

**R2, the serial clock (opt-in, spec G-10/G-11).** Only after **T**, on a
screen that says it sends 4000 bytes (`$55`) out of the **modem port**
(port 2) at 19200 baud 8N1, and to unplug it first. It reads port 2's
command and control, writes control `$1F` and command `$0B`, sends polling
TDRE while VBLINT counts the frames, then a 31-cycle loop to the next edge;
command and control are written back. Shown: `TX 4000 FRAMES f REST r` and
`CYCLES c` = (f + 1) × F − 31 r, the time from the edge before the first
byte to the edge after the 3999th has left (4000 bytes polled, the last
one in the shift register). If port 2 never reports its register empty
within 10 s, the page says `TIME-OUT: PORT 2 NEVER READY (10 S)` and shows
no figure (2026-12-17: it used to show the figures of the cut-off run
unmarked). Expected: 1.8432 MHz crystal → 3999 × 10 /
19200 s = 2.0828 s: **2 115 356** cycles at POM2's PAL clock, **2 130 149**
at NTSC (14.31818 MHz / 14); ROM 255's 14M/8 → 18 643.5 baud → **2 193 737**
on NTSC. A PAL //c
with the crystal gives its CPU clock to ~100 ppm: f = c × 19200 / 39990.
POM2's SDK //c has no serial card behind the ports (the idle 6551 of
`Memory.cpp` answers): the test there only shows the opt-in and the
restore. The application's //c (an SSC behind each port) reports the
transmit register empty whenever its host buffer has room
(`SuperSerialCard.cpp`: with no peer the 6551 never stalls), so R2 there
reads about 228 000 cycles (//c PAL, measured 2026-12-17): not the
machine's figure either.

**R3, the one-hour counter (opt-in, B-07(b)).** **H** starts; VBLINT counts
every frame; seven big digits (one redrawn per frame from a snapshot every
8 frames) move every 3000 frames. Two photos an hour apart: frames /
seconds between the photos' own times. ±0.5 s on an hour is ±140 ppm:
enough between 1 015 625 (POM2) and 1 016 966 (MAME).

## The lock

`machine_iic.s`. `$C019` on a //c is VBLINT, a latch: armed by `$C05B` with
IOUDIS off (`STA $C079`, `STA $C05B`, `STA $C078`), held through reads,
cleared by any `$C070-$C07F` access. SYNC1 arms it, clears it, waits for
it (a read 0-6 cycles past the edge), then F − 14 cycles with a clear
10 000 cycles in; SYNC2 is F − 12 cycles with a clear 10 000 cycles in, the
read, BMI back: each read one cycle earlier than the last until it lands
just before the edge, when PRE starts at line 192 hpos 4 — French Touch's
`TIMERS_SYNC` ([A], DIX `loader.a`). In POM2 the first read to see the
latch set is at line 191 hpos 64 ([A] arekkusu42's BEAMPOS on a //c; pinned
`ft_loader_sync`). At boot, two reads a frame apart prove F (VBLINT line of
R1). Each display pattern starts PRE by disarming the VBL interrupt (`STA $C079`,
`STA $C05A`, `STA $C078`, `LDA $C070`, 16 cycles), with interrupts masked. The boot verification and R1 timed
measurements keep VBL armed as needed and disarm it on return.

On a real //c the loop finds the real edge whatever it is; R1's FBUS line
then says where POM2's anchor stands against it, to the cycle (a column).

## The reel (M19)

Spec A-03. One pattern, 24 cases: 12 conditions × 2 directions (UP:
BW560 → COL140; DOWN: COL140 → BW560). Each case is a **one-shot**
sequence PRE runs once after the lock (`machine_iic.s` `gen_reel`, from
`(f, line, hpos, switch)` entries); the steady picture (the LPP) never
clocks. Every case starts in VBL with the start state (80COL s, two edges),
80COL on (the display in DHGR), then the condition and the target edges
(80COL t, `$C05F $C05E $C05F $C05E`, then 80COL on), at the clock point:

| # | Condition | Clock point |
|---|---|---|
| 1 | VBL | line 250 |
| 2 | display | line 100, hpos 26-46 |
| 3, 4 | page 2 on screen at clock time, all bytes bit 7 clear / set | line 100 |
| 5 | TEXT on (lines 96-103) | line 100 |
| 6 | MIXED on (the frame) | line 170 |
| 7 | HIRES off (lines 96-103) | line 100 |
| 8 | 80COL written 4 cycles before each edge | line 100 |
| 9 | 80COL written one frame before the edges | line 198 of the next frame |
| 10 | `$C05E` then `LDA $C057` before each `$C05F` (Prince of Persia's order) | line 100 |
| 11 | the two edges one line apart | lines 100, 101 |
| 12 | the two edges one frame apart | line 100, twice |

Cases 13-24: the same, DOWN. POM2 (the patent rule) ends every UP case in
COL140 and every DOWN case in BW560. A case that ends otherwise on the
real adapter, reproducibly, names a condition of the adapter's inference
(plan P5), and each such case becomes a test. Step by step (SPACE) for
photos, TAB for a film (each case three times, 2 s each, about 3 min).
The exact accesses: the table below and the generated
`build/calibration/patterns_iic.md`.

## Hazards — what the disk never does

- **Writes to a disk**: no `$C0E9-$C0EF`; the only drive access is
  `$C0E8` (motor off) once at start. No IWM mode write.
- **`$C0C0-$C0CF`** (ROM 3/4 memory expansion): never touched.
  **`$C100-$CFFF`**: never written (a Mockingboard 4c wakes on a write).
- **`$C020-$C02F`**: exactly two reads of `$C028`, from RAM, interrupts
  off, for bank 1's CRC; none on ROM 255.
- **Serial**: reads only of status, command and control (never `$C098`,
  `$C09C`, `$C0A8`, `$C0AC`) and `$C090/$C097/$C0A0/$C0A7`; writes only in
  R2 after T, restored.
- **I/O**: only the addresses above, `$C000-$C01F` keyboard and MMU,
  `$C041`, `$C050-$C05F`, `$C060-$C067`, `$C070`, `$C078/$C079` (IOUDIS,
  left ON), `$C07E` (read), `$C080/$C082/$C083` (stage 0 and the language
  card's data).
- **Interrupts**: off throughout; the VBL interrupt armed only during a
  lock, disarmed by every PRE and by Q; the mouse interrupts never.
- **The adapter** is left in COL140 by every text page and by Q.
- **//c Plus**: slowed at start (unlock `$5A` ×4 to `$C05A`, `$08`, lock
  `$A5`), and again after a Ctrl-Reset; Q puts it back at speed and locks
  it.
- **Ctrl-Reset**: `$03F2`/`$03F4` point at `resume`: the contents page,
  the VBL interrupt off, a //c Plus slowed down again (its reset sped it up).
- **Long static screens**: R3's digits move every minute.

The ctest checks every item above on every machine it boots.

## What POM2 and MAME answer today

R1 in POM2 (ctest output) and in MAME 0.288 `apple2c` (ROM 255 NTSC; the
set put together from the local dumps: `a2c.128`, the //e character ROM
whose SHA-1 MAME's `341-0265-a.chr` names, `342-0132-c.e12`; no Chat
Mauve in MAME):

| Line | POM2 //c PAL ROM 0 | POM2 //c NTSC ROM 255 | POM2 //c Plus | MAME `apple2c` |
|---|---|---|---|---|
| ID | `06 00 00 ROM 0 PAL 20280` | `06 00 FF ROM 255 NTSC 17030` | `06 00 05 ROM 5 NTSC 17030` | `06 00 FF ROM 255 NTSC 17030` |
| CPU | `DECIMAL-Z 1 RMB0 0` | same | same | same |
| VBLINT | `0 1 1 0 1 0 OK` | same | same | same |
| FBUS | `+0` ×6 | same | same | **same**: MAME's VBLINT edge and floating bus agree with POM2's to the cycle |
| LOW7 | `19K 41F 60F … 7EF` | same | same | same |
| SER1 / SER2 | `ST 50/50 CM 00 CT 00 MIR YYY` / `ST 10/10 …` | same | same | `ST 60/60 … MIR NNN`: MAME's status has TDRE clear, and `$C09D-F` are not mirrors |
| PDL / BTN | `128 128`, `0 0 1 0 0` | same | same | `255 255`: MAME has no joystick plugged |
| RAM MAIN LC | `47/48 MIX 1` | same | `48/48` | `47/48 MIX 1` |
| CRC0 | `4C017D1E` (CRC1 `A6072F17`) | `6426F553`, `NONE` | `3EE6FF4F`, `5F30D157` | `6426F553` |
| PLUS / C060 | `NONE C060 0` | same | `3.2X C041 1111 C060 0` | `C060 1` (the 80/40 switch read as 40) |

The one MIX page of the language card is `$FF00`: the //c ROM stores its
IRQ vector (`$C803`) at `$FFFE` of the language card's RAM at boot (POM2
and MAME alike; not the //c Plus). Three lines differ between the two
emulators — the serial status and mirror (spec G-07/G-08), the game port
with nothing plugged (G-14) and `$C060` — which is what the disk asks a
real //c. No POM2 bug was found while building the disk.

POM2's SDK //c has no serial card behind the built-in ports (the
application's //c profile plugs one; the SDK answers with the idle 6551 of
`Memory.cpp`): R2's figures in the SDK are not the machine's.

## What is not verified

- **Nothing has run on a real Apple //c.** The lock, every access of every
  screen, the reel's one-shots, the results page and the hazards are
  verified in POM2 only (ctest `calibration_disk_iic`: //c PAL with and
  without the adapter, //c NTSC on ROM 255, //c Plus) and in MAME 0.288
  `apple2c` (ROM 255 NTSC: M1, M2 and R1 above; MAME has no Chat Mauve,
  and its other //c sets were not run).
- The spec's disk mechanics (G-15 to G-18), the keyboard strobe on port 2
  (G-09) and the drive's sound (G-19) are not on this disk; nor the QR
  return (a text page with check digits instead).
- The adapter's real behaviour on M6, M7, M14-M16, M19 is exactly what is
  unknown; POM2's pictures are predictions graded `[F]`/`[E]`/`[D]` in the
  files named.

## The table — every access, as the kernel makes it

Generated by `patterns_iic.py` (`build/calibration/patterns_iic.md`).
`hpos` is POM2's, the cycle of the bus access; "192" is the first VBL
line's routine, "last VBL line" the last one's.

| ID | Spec | Do | Title | Latch | Switch accesses (line: hpos switch) |
|---|---|---|---|---|---|
| M1 | A-01 | photo | LATCH AT POWER-ON | - | 40: 6 80COL ON; 176: 6 80COL OFF; 192: 6 AN3 OFF (DHIRES ON); last VBL line: 6 80COL OFF, 10 TEXT OFF, 14 MIXED OFF, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR OFF, 30 80STORE OFF |
| M2 | A-02 | photo | 80COL OFF,OFF > BW560 | BW560 | 40: 6 80COL ON; 176: 6 80COL OFF; 192: 6 AN3 OFF (DHIRES ON), 10 80COL OFF, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL OFF, 26 AN3 ON (DHIRES OFF), 30 AN3 OFF (DHIRES ON); last VBL line: 6 80COL OFF, 10 TEXT OFF, 14 MIXED OFF, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR OFF, 30 80STORE OFF |
| M3 | A-02 | photo | 80COL ON,ON > COL140 | COL140 | 40: 6 80COL ON; 176: 6 80COL OFF; 192: 6 AN3 OFF (DHIRES ON), 10 80COL ON, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL ON, 26 AN3 ON (DHIRES OFF), 30 AN3 OFF (DHIRES ON); last VBL line: 6 80COL OFF, 10 TEXT OFF, 14 MIXED OFF, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR OFF, 30 80STORE OFF |
| M4 | A-02 | photo | 80COL OFF,ON > MIXED | MIXED | 40: 6 80COL ON; 176: 6 80COL OFF; 192: 6 AN3 OFF (DHIRES ON), 10 80COL OFF, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL ON, 26 AN3 ON (DHIRES OFF), 30 AN3 OFF (DHIRES ON); last VBL line: 6 80COL OFF, 10 TEXT OFF, 14 MIXED OFF, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR OFF, 30 80STORE OFF |
| M5 | A-02 | photo | 80COL ON,OFF > 160 | 160 | 40: 6 80COL ON; 176: 6 80COL OFF; 192: 6 AN3 OFF (DHIRES ON), 10 80COL ON, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL OFF, 26 AN3 ON (DHIRES OFF), 30 AN3 OFF (DHIRES ON); last VBL line: 6 80COL OFF, 10 TEXT OFF, 14 MIXED OFF, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR OFF, 30 80STORE OFF |
| M6 | A-08 | photo | LORES AND DLORES BARS | COL140 | 52: 6 HIRES OFF; 104: 6 AN3 OFF (DHIRES ON), 10 HIRES ON; 116: 6 80COL ON, 10 HIRES OFF; 168: 6 80COL OFF, 10 HIRES ON; 192: 6 AN3 OFF (DHIRES ON), 10 80COL ON, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL ON, 26 AN3 ON (DHIRES OFF); last VBL line: 6 80COL OFF, 10 TEXT OFF, 14 MIXED OFF, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR OFF, 30 80STORE OFF |
| M7 | A-09 | photo | PALETTE AND GREYS | COL140 | 40: 6 AN3 OFF (DHIRES ON); 52: 6 80COL ON; 124: 6 80COL OFF; 136: 6 80COL ON; 152: 6 80COL OFF; 164: 6 80COL ON, 10 AN3 ON (DHIRES OFF), 14 80COL OFF; 192: 6 AN3 OFF (DHIRES ON), 10 80COL ON, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL ON, 26 AN3 ON (DHIRES OFF); last VBL line: 6 80COL OFF, 10 TEXT OFF, 14 MIXED OFF, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR OFF, 30 80STORE OFF |
| M8 | A-11 | photo | HGR + MIXED, 40 COL | COL140 | 192: 6 AN3 OFF (DHIRES ON), 10 80COL ON, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL ON, 26 AN3 ON (DHIRES OFF); last VBL line: 6 80COL OFF, 10 TEXT OFF, 14 MIXED ON, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR ON, 30 80STORE OFF |
| M9 | A-11 | photo | DHGR + MIXED, COL140 | COL140 | 40: 6 80COL ON; 192: 6 AN3 OFF (DHIRES ON), 10 80COL ON, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL ON, 26 AN3 ON (DHIRES OFF), 30 AN3 OFF (DHIRES ON); last VBL line: 6 80COL OFF, 10 TEXT OFF, 14 MIXED ON, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR ON, 30 80STORE OFF |
| M10 | A-11 | photo | DHGR + MIXED, BW560 | BW560 | 40: 6 80COL ON; 192: 6 AN3 OFF (DHIRES ON), 10 80COL OFF, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL OFF, 26 AN3 ON (DHIRES OFF), 30 AN3 OFF (DHIRES ON); last VBL line: 6 80COL OFF, 10 TEXT OFF, 14 MIXED ON, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR ON, 30 80STORE OFF |
| M11 | A-11 | photo | LORES + MIXED, 40 COL | COL140 | 40: 6 HIRES OFF; 192: 6 AN3 OFF (DHIRES ON), 10 80COL ON, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL ON, 26 AN3 ON (DHIRES OFF); last VBL line: 6 80COL OFF, 10 TEXT OFF, 14 MIXED ON, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR ON, 30 80STORE OFF |
| M12 | A-11 | photo | DLORES + MIXED, 80 COL | COL140 | 40: 6 80COL ON, 10 HIRES OFF; 192: 6 AN3 OFF (DHIRES ON), 10 80COL ON, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL ON, 26 AN3 ON (DHIRES OFF), 30 AN3 OFF (DHIRES ON); last VBL line: 6 80COL OFF, 10 TEXT OFF, 14 MIXED ON, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR ON, 30 80STORE OFF |
| M13 | A-10 | photo | TEXT 40 AND 80 COLUMNS | COL140 | 48: 6 ALTCHAR ON; 96: 6 80COL ON; 192: 6 AN3 OFF (DHIRES ON), 10 80COL ON, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL ON, 26 AN3 ON (DHIRES OFF); last VBL line: 6 80COL OFF, 10 TEXT ON, 14 MIXED OFF, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR OFF, 30 80STORE OFF |
| M14 | A-10b | photo | TEXT WITH DHIRES ON | COL140 | 192: 6 AN3 OFF (DHIRES ON), 10 80COL ON, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL ON, 26 AN3 ON (DHIRES OFF), 30 AN3 OFF (DHIRES ON); last VBL line: 6 80COL OFF, 10 TEXT ON, 14 MIXED OFF, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR OFF, 30 80STORE OFF |
| M15 | A-07 | photo | HGR EDGES, BIT 7 PAIRS | COL140 | 192: 6 AN3 OFF (DHIRES ON), 10 80COL ON, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL ON, 26 AN3 ON (DHIRES OFF); last VBL line: 6 80COL OFF, 10 TEXT OFF, 14 MIXED OFF, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR OFF, 30 80STORE OFF |
| M16 | A-06 | photo | MIXED MODE BOUNDARIES | MIXED | 50: 6 80COL ON; 58: 6 80COL OFF; 68: 6 80COL ON; … (10 more runs) …; 166: 6 80COL OFF; 176: 6 80COL ON; 184: 6 80COL OFF; 192: 6 AN3 OFF (DHIRES ON), 10 80COL OFF, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL ON, 26 AN3 ON (DHIRES OFF), 30 AN3 OFF (DHIRES ON); last VBL line: 6 80COL OFF, 10 TEXT OFF, 14 MIXED OFF, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR OFF, 30 80STORE OFF |
| M17 | A-05 | photo | LATCH CHANGE MID-FRAME | COL140 | 40: 6 80COL ON; 64: 40 AN3 ON (DHIRES OFF), 44 AN3 OFF (DHIRES ON); 128: 40 AN3 ON (DHIRES OFF), 44 AN3 OFF (DHIRES ON); 176: 6 80COL OFF; 192: 6 AN3 OFF (DHIRES ON), 10 80COL OFF, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL OFF, 26 AN3 ON (DHIRES OFF), 30 AN3 OFF (DHIRES ON); last VBL line: 6 80COL OFF, 10 TEXT OFF, 14 MIXED OFF, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR OFF, 30 80STORE OFF |
| M18 | A-13 | photo | 40 AND 80 COLUMN EDGES | COL140 | 96: 6 80COL ON; 192: 6 AN3 OFF (DHIRES ON), 10 80COL ON, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL ON, 26 AN3 ON (DHIRES OFF); last VBL line: 6 80COL OFF, 10 TEXT ON, 14 MIXED OFF, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR OFF, 30 80STORE OFF |
| M19 | A-03 | film | MODE SEQUENCE REEL | - | 24 one-shot cases (§ The reel); 40: 6 80COL ON; 176: 6 80COL OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 80COL OFF, 26 AN3 OFF (DHIRES ON), 30 ALTCHAR OFF, 34 80STORE OFF |
| M20 | A-99 | look | ADAPTER SET TO COLOUR | COL140 | text screen (§ Adapter Set To Colour) |
| P1 | B-01, B-08, C-04 | photo | COLOUR TEST CARD | COL140 | 128: 6 HIRES OFF; 192: 6 AN3 OFF (DHIRES ON), 10 80COL ON, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL ON, 26 AN3 ON (DHIRES OFF); last VBL line: 6 80COL OFF, 10 TEXT OFF, 14 MIXED ON, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR OFF, 30 80STORE OFF |
| P2 | B-02 | photo | TEXT INSIDE GRAPHICS | - | 40-79: 40 TEXT ON, 52 TEXT OFF; 96: 20 HIRES OFF; 192: 6 TEXT OFF, 10 MIXED ON, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P3 (= //e A8) | B-04, C-01 | photo | MIXED, 40-COLUMN TEXT | - | 192: 6 TEXT OFF, 10 MIXED ON, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P4 (= //e A9) | B-04, C-01 | photo | MIXED, 80-COLUMN TEXT | - | 192: 6 TEXT OFF, 10 MIXED ON, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL ON, 30 ALTCHAR OFF, 34 80STORE OFF |
| P5 (= //e A1) | B-01 | photo | HGR COLOURS | - | 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P6 (= //e A2) | B-01 | photo | LORES 16 COLOURS | - | 40: 20 HIRES OFF; 176: 20 HIRES ON; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P7 (= //e A3) | B-01 | photo | DOUBLE HI-RES 16 | - | 40: 20 AN3 OFF (DHIRES ON); 176: 20 AN3 ON (DHIRES OFF); 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL ON, 30 ALTCHAR OFF, 34 80STORE OFF |
| P8 (= //e A5) | B-08 | photo | LUMINANCE, BANDWIDTH | - | 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P9 (= //e C15) | B-03, C-02 | photo | TEXT OFF AT HPOS 11 | - | 64-191: 6 TEXT ON, 11 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P10 (= //e C16) | B-03, C-02 | photo | TEXT OFF AT HPOS 12 | - | 64-191: 6 TEXT ON, 12 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P11 (= //e C17) | B-03, C-02 | photo | TEXT OFF AT HPOS 13 | - | 64-191: 6 TEXT ON, 13 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P12 (= //e C18) | B-03, C-02 | photo | TEXT OFF AT HPOS 14 | - | 64-191: 6 TEXT ON, 14 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P13 (= //e C19) | B-03, C-02 | photo | TEXT OFF AT HPOS 15 | - | 64-191: 6 TEXT ON, 15 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P14 (= //e C20) | B-03, C-02 | photo | TEXT OFF AT HPOS 16 | - | 64-191: 6 TEXT ON, 16 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P15 (= //e C21) | B-03, C-02 | photo | TEXT OFF AT HPOS 17 | - | 64-191: 6 TEXT ON, 17 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P16 (= //e C13) | B-03, C-02 | photo | TEXT OFF SWEEP 10-18 | - | 44-47: 6 TEXT ON, 10 TEXT OFF; 60-63: 6 TEXT ON, 11 TEXT OFF; 76-79: 6 TEXT ON, 12 TEXT OFF; … (3 more runs) …; 140-143: 6 TEXT ON, 16 TEXT OFF; 156-159: 6 TEXT ON, 17 TEXT OFF; 172-175: 6 TEXT ON, 18 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P17 (= //e C4) | B-03 (partial bursts) | photo | 3-STATE BURST TO END | - | 64-191: 9 TEXT ON, 13 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P18 (= //e C5) | B-03 (partial bursts) | photo | 2-STATE BURST TO END | - | 64-191: 10 TEXT ON, 14 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P19 (= //e C6) | B-03 (partial bursts) | photo | 1-STATE BURST TO END | - | 64-191: 11 TEXT ON, 15 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P20 (= //e C10) | B-03 (partial bursts) | photo | 1 STATE, END CUT | - | 64-191: 13 TEXT ON, 22 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P21 (= //e C11) | B-03 (partial bursts) | photo | 2 STATES, END CUT | - | 64-191: 14 TEXT ON, 22 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P22 (= //e C12) | B-03 (partial bursts) | photo | 3 STATES, END CUT | - | 64-191: 15 TEXT ON, 22 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P23 (= //e B1) | C-03 (burst loss) | photo | NO BURST, 1 LINE | - | 64: 11 TEXT ON, 18 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P24 (= //e B2) | C-03 (burst loss) | photo | NO BURST, 2 LINES | - | 64-65: 11 TEXT ON, 18 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P25 (= //e B3) | C-03 (burst loss) | photo | NO BURST, 3 LINES | - | 64-66: 11 TEXT ON, 18 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P26 (= //e B4) | C-03 (burst loss) | photo | NO BURST, 4 LINES | - | 64-67: 11 TEXT ON, 18 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P27 (= //e B5) | C-03 (burst loss) | photo | NO BURST, 8 LINES | - | 64-71: 11 TEXT ON, 18 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P28 (= //e B6) | C-03 (burst loss) | photo | NO BURST, 16 LINES | - | 64-79: 11 TEXT ON, 18 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P29 (= //e B7) | C-03 (burst loss) | photo | NO BURST, 32 LINES | - | 64-95: 11 TEXT ON, 18 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P30 (= //e B15) | C-03 (burst loss) | photo | NO BURST TO THE BOTTOM | - | 64-191: 11 TEXT ON, 18 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| P31 (= //e B16) | C-03 (burst loss) | photo | NO BURST IN VBL ONLY | - | 192: 11 TEXT ON, 15 MIXED OFF, 19 PAGE2 OFF, 23 HIRES ON, 27 AN3 ON (DHIRES OFF), 31 80COL OFF, 35 ALTCHAR OFF, 39 80STORE OFF; last VBL line: 30 TEXT OFF |
| P32 (= //e B17) | C-03 (burst loss) | photo | BURST BACK AT LINE 96 | - | 0: 18 TEXT OFF; 1-95: 11 TEXT ON, 18 TEXT OFF; 192: 11 TEXT ON, 15 MIXED OFF, 19 PAGE2 OFF, 23 HIRES ON, 27 AN3 ON (DHIRES OFF), 31 80COL OFF, 35 ALTCHAR OFF, 39 80STORE OFF |
| N1 | C-03 | photo | BURST-LESS BANDS | - | 40: 11 TEXT ON, 18 TEXT OFF; 57-58: 11 TEXT ON, 18 TEXT OFF; 75-78: 11 TEXT ON, 18 TEXT OFF; 95-102: 11 TEXT ON, 18 TEXT OFF; 119-134: 11 TEXT ON, 18 TEXT OFF; 151-182: 11 TEXT ON, 18 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| N2 | C-03 | photo | BURST-LESS 64 AND 100 | - | 0-63: 11 TEXT ON, 18 TEXT OFF; 92-191: 11 TEXT ON, 18 TEXT OFF; 192: 6 TEXT OFF, 10 MIXED OFF, 14 PAGE2 OFF, 18 HIRES ON, 22 AN3 ON (DHIRES OFF), 26 80COL OFF, 30 ALTCHAR OFF, 34 80STORE OFF |
| N3 | C-04 | photo | MONOCHROME REFERENCE | COL140 | 192: 6 AN3 OFF (DHIRES ON), 10 80COL ON, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL ON, 26 AN3 ON (DHIRES OFF); last VBL line: 6 80COL OFF, 10 TEXT ON, 14 MIXED OFF, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR OFF, 30 80STORE OFF |
| G1 (= //e D1) | G-01 (as on the //e) | photo | HIRES ON > OFF | - | 40-47: 20 HIRES ON, 30 HIRES OFF; 48-55: 20 HIRES ON, 31 HIRES OFF; 56-63: 20 HIRES ON, 32 HIRES OFF; … (13 more runs) …; 168-175: 20 HIRES ON, 46 HIRES OFF; 176-183: 20 HIRES ON, 47 HIRES OFF; 184-191: 20 HIRES ON, 48 HIRES OFF; 192: 4 TEXT OFF, 8 MIXED OFF, 12 PAGE2 OFF, 16 HIRES ON, 20 AN3 ON (DHIRES OFF), 24 80COL OFF, 28 ALTCHAR OFF, 32 80STORE OFF |
| G2 (= //e D2) | G-01 (as on the //e) | photo | HIRES OFF > ON | - | 40-47: 20 HIRES OFF, 30 HIRES ON; 48-55: 20 HIRES OFF, 31 HIRES ON; 56-63: 20 HIRES OFF, 32 HIRES ON; … (13 more runs) …; 168-175: 20 HIRES OFF, 46 HIRES ON; 176-183: 20 HIRES OFF, 47 HIRES ON; 184-191: 20 HIRES OFF, 48 HIRES ON; 192: 4 TEXT OFF, 8 MIXED OFF, 12 PAGE2 OFF, 16 HIRES ON, 20 AN3 ON (DHIRES OFF), 24 80COL OFF, 28 ALTCHAR OFF, 32 80STORE OFF |
| G3 (= //e D3) | G-01 (as on the //e) | photo | PAGE2 OFF > ON | - | 40-47: 20 PAGE2 OFF, 30 PAGE2 ON; 48-55: 20 PAGE2 OFF, 31 PAGE2 ON; 56-63: 20 PAGE2 OFF, 32 PAGE2 ON; … (13 more runs) …; 168-175: 20 PAGE2 OFF, 46 PAGE2 ON; 176-183: 20 PAGE2 OFF, 47 PAGE2 ON; 184-191: 20 PAGE2 OFF, 48 PAGE2 ON; 192: 4 TEXT OFF, 8 MIXED OFF, 12 PAGE2 OFF, 16 HIRES ON, 20 AN3 ON (DHIRES OFF), 24 80COL OFF, 28 ALTCHAR OFF, 32 80STORE OFF |
| G4 (= //e D4) | G-01 (as on the //e) | photo | PAGE2 ON > OFF | - | 40-47: 20 PAGE2 ON, 30 PAGE2 OFF; 48-55: 20 PAGE2 ON, 31 PAGE2 OFF; 56-63: 20 PAGE2 ON, 32 PAGE2 OFF; … (13 more runs) …; 168-175: 20 PAGE2 ON, 46 PAGE2 OFF; 176-183: 20 PAGE2 ON, 47 PAGE2 OFF; 184-191: 20 PAGE2 ON, 48 PAGE2 OFF; 192: 4 TEXT OFF, 8 MIXED OFF, 12 PAGE2 OFF, 16 HIRES ON, 20 AN3 ON (DHIRES OFF), 24 80COL OFF, 28 ALTCHAR OFF, 32 80STORE OFF |
| G5 (= //e D5) | G-01 (as on the //e) | photo | TEXT OFF > ON | - | 40-47: 4 TEXT OFF, 30 TEXT ON; 48-55: 4 TEXT OFF, 31 TEXT ON; 56-63: 4 TEXT OFF, 32 TEXT ON; … (13 more runs) …; 168-175: 4 TEXT OFF, 46 TEXT ON; 176-183: 4 TEXT OFF, 47 TEXT ON; 184-191: 4 TEXT OFF, 48 TEXT ON; 192: 4 TEXT OFF, 8 MIXED OFF, 12 PAGE2 OFF, 16 HIRES ON, 20 AN3 ON (DHIRES OFF), 24 80COL OFF, 28 ALTCHAR OFF, 32 80STORE OFF |
| G6 (= //e D6) | G-01 (as on the //e) | photo | TEXT ON > OFF | - | 40-47: 18 TEXT ON, 30 TEXT OFF; 48-55: 18 TEXT ON, 31 TEXT OFF; 56-63: 18 TEXT ON, 32 TEXT OFF; … (13 more runs) …; 168-175: 18 TEXT ON, 46 TEXT OFF; 176-183: 18 TEXT ON, 47 TEXT OFF; 184-191: 18 TEXT ON, 48 TEXT OFF; 192: 4 TEXT OFF, 8 MIXED OFF, 12 PAGE2 OFF, 16 HIRES ON, 20 AN3 ON (DHIRES OFF), 24 80COL OFF, 28 ALTCHAR OFF, 32 80STORE OFF |
| G7 (= //e D7) | G-01 (as on the //e) | photo | LORES > TEXT ON | - | 40-47: 4 TEXT OFF, 8 HIRES OFF, 30 TEXT ON; 48-55: 4 TEXT OFF, 8 HIRES OFF, 31 TEXT ON; 56-63: 4 TEXT OFF, 8 HIRES OFF, 32 TEXT ON; … (13 more runs) …; 168-175: 4 TEXT OFF, 8 HIRES OFF, 46 TEXT ON; 176-183: 4 TEXT OFF, 8 HIRES OFF, 47 TEXT ON; 184-191: 4 TEXT OFF, 8 HIRES OFF, 48 TEXT ON; 192: 4 TEXT OFF, 8 MIXED OFF, 12 PAGE2 OFF, 16 HIRES ON, 20 AN3 ON (DHIRES OFF), 24 80COL OFF, 28 ALTCHAR OFF, 32 80STORE OFF |
| G8 (= //e D8) | G-01 (as on the //e) | photo | TEXT > LORES | - | 40-47: 8 HIRES OFF, 18 TEXT ON, 30 TEXT OFF; 48-55: 8 HIRES OFF, 18 TEXT ON, 31 TEXT OFF; 56-63: 8 HIRES OFF, 18 TEXT ON, 32 TEXT OFF; … (13 more runs) …; 168-175: 8 HIRES OFF, 18 TEXT ON, 46 TEXT OFF; 176-183: 8 HIRES OFF, 18 TEXT ON, 47 TEXT OFF; 184-191: 8 HIRES OFF, 18 TEXT ON, 48 TEXT OFF; 192: 4 TEXT OFF, 8 MIXED OFF, 12 PAGE2 OFF, 16 HIRES ON, 20 AN3 ON (DHIRES OFF), 24 80COL OFF, 28 ALTCHAR OFF, 32 80STORE OFF |
| G9 (= //e D9) | G-01 (as on the //e) | photo | AN3 ON > OFF | - | 40-47: 20 AN3 ON (DHIRES OFF), 30 AN3 OFF (DHIRES ON); 48-55: 20 AN3 ON (DHIRES OFF), 31 AN3 OFF (DHIRES ON); 56-63: 20 AN3 ON (DHIRES OFF), 32 AN3 OFF (DHIRES ON); … (13 more runs) …; 168-175: 20 AN3 ON (DHIRES OFF), 46 AN3 OFF (DHIRES ON); 176-183: 20 AN3 ON (DHIRES OFF), 47 AN3 OFF (DHIRES ON); 184-191: 20 AN3 ON (DHIRES OFF), 48 AN3 OFF (DHIRES ON); 192: 4 TEXT OFF, 8 MIXED OFF, 12 PAGE2 OFF, 16 HIRES ON, 20 AN3 ON (DHIRES OFF), 24 80COL ON, 28 ALTCHAR OFF, 32 80STORE OFF |
| G10 (= //e D10) | G-01 (as on the //e) | photo | AN3 OFF > ON | - | 40-47: 20 AN3 OFF (DHIRES ON), 30 AN3 ON (DHIRES OFF); 48-55: 20 AN3 OFF (DHIRES ON), 31 AN3 ON (DHIRES OFF); 56-63: 20 AN3 OFF (DHIRES ON), 32 AN3 ON (DHIRES OFF); … (13 more runs) …; 168-175: 20 AN3 OFF (DHIRES ON), 46 AN3 ON (DHIRES OFF); 176-183: 20 AN3 OFF (DHIRES ON), 47 AN3 ON (DHIRES OFF); 184-191: 20 AN3 OFF (DHIRES ON), 48 AN3 ON (DHIRES OFF); 192: 4 TEXT OFF, 8 MIXED OFF, 12 PAGE2 OFF, 16 HIRES ON, 20 AN3 ON (DHIRES OFF), 24 80COL ON, 28 ALTCHAR OFF, 32 80STORE OFF |
| G11 (= //e D11) | G-01 (as on the //e) | photo | 80COL OFF > ON | - | 40-47: 18 TEXT ON, 22 80COL OFF, 30 80COL ON; 48-55: 18 TEXT ON, 22 80COL OFF, 31 80COL ON; 56-63: 18 TEXT ON, 22 80COL OFF, 32 80COL ON; … (13 more runs) …; 168-175: 18 TEXT ON, 22 80COL OFF, 46 80COL ON; 176-183: 18 TEXT ON, 22 80COL OFF, 47 80COL ON; 184-191: 18 TEXT ON, 22 80COL OFF, 48 80COL ON; 192: 4 TEXT OFF, 8 MIXED OFF, 12 PAGE2 OFF, 16 HIRES ON, 20 AN3 ON (DHIRES OFF), 24 80COL OFF, 28 ALTCHAR OFF, 32 80STORE OFF |
| G12 (= //e D12) | G-01 (as on the //e) | photo | 80COL ON > OFF | - | 40-47: 18 TEXT ON, 22 80COL ON, 30 80COL OFF; 48-55: 18 TEXT ON, 22 80COL ON, 31 80COL OFF; 56-63: 18 TEXT ON, 22 80COL ON, 32 80COL OFF; … (13 more runs) …; 168-175: 18 TEXT ON, 22 80COL ON, 46 80COL OFF; 176-183: 18 TEXT ON, 22 80COL ON, 47 80COL OFF; 184-191: 18 TEXT ON, 22 80COL ON, 48 80COL OFF; 192: 4 TEXT OFF, 8 MIXED OFF, 12 PAGE2 OFF, 16 HIRES ON, 20 AN3 ON (DHIRES OFF), 24 80COL OFF, 28 ALTCHAR OFF, 32 80STORE OFF |
| G13 | G-01 | photo | MIXED OFF > ON | - | 160-161: 20 MIXED OFF, 30 MIXED ON; 162-163: 20 MIXED OFF, 31 MIXED ON; 164-165: 20 MIXED OFF, 32 MIXED ON; … (10 more runs) …; 186-187: 20 MIXED OFF, 43 MIXED ON; 188-189: 20 MIXED OFF, 44 MIXED ON; 190-191: 20 MIXED OFF, 45 MIXED ON; 192: 4 TEXT OFF, 8 MIXED OFF, 12 PAGE2 OFF, 16 HIRES ON, 20 AN3 ON (DHIRES OFF), 24 80COL OFF, 28 ALTCHAR OFF, 32 80STORE OFF |
| G14 | G-01 | photo | 80STORE OFF > ON | - | 40-47: 16 PAGE2 ON, 20 80STORE OFF, 30 80STORE ON; 48-55: 16 PAGE2 ON, 20 80STORE OFF, 31 80STORE ON; 56-63: 16 PAGE2 ON, 20 80STORE OFF, 32 80STORE ON; … (13 more runs) …; 168-175: 16 PAGE2 ON, 20 80STORE OFF, 46 80STORE ON; 176-183: 16 PAGE2 ON, 20 80STORE OFF, 47 80STORE ON; 184-191: 16 PAGE2 ON, 20 80STORE OFF, 48 80STORE ON; 192: 4 TEXT OFF, 8 MIXED OFF, 12 PAGE2 OFF, 16 HIRES ON, 20 AN3 ON (DHIRES OFF), 24 80COL OFF, 28 ALTCHAR OFF, 32 80STORE OFF |
| G15 | G-01 | photo | AN3 OFF, 80COL OFF | - | 40-47: 20 AN3 ON (DHIRES OFF), 30 AN3 OFF (DHIRES ON); 48-55: 20 AN3 ON (DHIRES OFF), 31 AN3 OFF (DHIRES ON); 56-63: 20 AN3 ON (DHIRES OFF), 32 AN3 OFF (DHIRES ON); … (13 more runs) …; 168-175: 20 AN3 ON (DHIRES OFF), 46 AN3 OFF (DHIRES ON); 176-183: 20 AN3 ON (DHIRES OFF), 47 AN3 OFF (DHIRES ON); 184-191: 20 AN3 ON (DHIRES OFF), 48 AN3 OFF (DHIRES ON); 192: 4 TEXT OFF, 8 MIXED OFF, 12 PAGE2 OFF, 16 HIRES ON, 20 AN3 ON (DHIRES OFF), 24 80COL OFF, 28 ALTCHAR OFF, 32 80STORE OFF |
| G16 | G-02 | photo | ALTCHAR OFF > ON | - | 40-47: 18 TEXT ON, 22 ALTCHAR OFF, 30 ALTCHAR ON; 48-55: 18 TEXT ON, 22 ALTCHAR OFF, 31 ALTCHAR ON; 56-63: 18 TEXT ON, 22 ALTCHAR OFF, 32 ALTCHAR ON; … (13 more runs) …; 168-175: 18 TEXT ON, 22 ALTCHAR OFF, 46 ALTCHAR ON; 176-183: 18 TEXT ON, 22 ALTCHAR OFF, 47 ALTCHAR ON; 184-191: 18 TEXT ON, 22 ALTCHAR OFF, 48 ALTCHAR ON; 192: 4 TEXT OFF, 8 MIXED OFF, 12 PAGE2 OFF, 16 HIRES ON, 20 AN3 ON (DHIRES OFF), 24 80COL OFF, 28 ALTCHAR OFF, 32 80STORE OFF |
| G17 | G-03, A-12 | photo | LORES WITH DHIRES ON | COL140 | 52: 6 HIRES OFF; 104: 6 AN3 OFF (DHIRES ON), 10 HIRES ON; 116: 6 HIRES OFF; 168: 6 HIRES ON; 192: 6 AN3 OFF (DHIRES ON), 10 80COL ON, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL ON, 26 AN3 ON (DHIRES OFF); last VBL line: 6 80COL OFF, 10 TEXT OFF, 14 MIXED OFF, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR OFF, 30 80STORE OFF |
| G18 | G-13 | photo | CHARSET, ALTCHAR OFF | COL140 | 160: 14 AN2 ON ($C05D); 192: 6 AN3 OFF (DHIRES ON), 10 80COL ON, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL ON, 26 AN3 ON (DHIRES OFF); last VBL line: 6 80COL OFF, 10 TEXT ON, 14 MIXED OFF, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR OFF, 30 80STORE OFF, 34 AN2 OFF ($C05C) |
| G19 | G-13 | photo | CHARSET, ALTCHAR ON | COL140 | 160: 14 AN2 ON ($C05D); 192: 6 AN3 OFF (DHIRES ON), 10 80COL ON, 14 AN3 ON (DHIRES OFF), 18 AN3 OFF (DHIRES ON), 22 80COL ON, 26 AN3 ON (DHIRES OFF); last VBL line: 6 80COL OFF, 10 TEXT ON, 14 MIXED OFF, 18 PAGE2 OFF, 22 HIRES ON, 26 ALTCHAR ON, 30 80STORE OFF, 34 AN2 OFF ($C05C) |
| F1 | any | look | FREE BENCH | - | live (see § F1) |
| R1 | G-04 to G-08, G-12, G-14, D-01, D-02 | photo | AUTOMATIC RESULTS | - | text screen (§ Automatic Results) |
| R2 | G-10, G-11 | photo | SERIAL CLOCK (OPT-IN) | - | text screen (§ Serial Clock (Opt-In)) |
| R3 | B-07(b) | photo | ONE-HOUR FRAME COUNTER | - | text screen (§ One-Hour Frame Counter) |

Reel cases (T = cycles after line 192 hpos 4, PAL / NTSC; accesses as line:hpos switch):

| Case | Condition | Direction | One-shot accesses (frame f, line, hpos) |
|---|---|---|---|
| 1 | CLOCKED IN VBL L250 | BW560 > COL140 | f0 194:10 C0C; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 250:26 C0D; f0 250:30 5F; f0 250:34 5E; f0 250:38 5F; f0 250:42 5E; f0 250:46 C0D |
| 2 | CLOCKED IN DISPLAY | BW560 > COL140 | f0 194:10 C0C; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 100:26 C0D; f0 100:30 5F; f0 100:34 5E; f0 100:38 5F; f0 100:42 5E; f0 100:46 C0D |
| 3 | BIT 7 CLEAR ON SCREEN | BW560 > COL140 | f0 194:10 C0C; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 198:10 PG2; f0 100:26 C0D; f0 100:30 5F; f0 100:34 5E; f0 100:38 5F; f0 100:42 5E; f0 100:46 C0D; f1 194:10 PG1 |
| 4 | BIT 7 SET ON SCREEN | BW560 > COL140 | f0 194:10 C0C; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 198:10 PG2; f0 100:26 C0D; f0 100:30 5F; f0 100:34 5E; f0 100:38 5F; f0 100:42 5E; f0 100:46 C0D; f1 194:10 PG1 |
| 5 | TEXT ON AT CLOCK TIME | BW560 > COL140 | f0 194:10 C0C; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 96:20 TX1; f0 100:26 C0D; f0 100:30 5F; f0 100:34 5E; f0 100:38 5F; f0 100:42 5E; f0 100:46 C0D; f0 104:20 TX0 |
| 6 | MIXED ON, CLOCK L170 | BW560 > COL140 | f0 194:10 C0C; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 198:10 MX1; f0 170:26 C0D; f0 170:30 5F; f0 170:34 5E; f0 170:38 5F; f0 170:42 5E; f0 170:46 C0D; f1 194:10 MX0 |
| 7 | HIRES OFF AT CLOCK | BW560 > COL140 | f0 194:10 C0C; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 96:20 LR; f0 100:26 C0D; f0 100:30 5F; f0 100:34 5E; f0 100:38 5F; f0 100:42 5E; f0 100:46 C0D; f0 104:20 HR |
| 8 | 80COL 4 CYC BEFORE | BW560 > COL140 | f0 194:10 C0C; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 100:26 C0D; f0 100:30 5F; f0 100:34 5E; f0 100:38 C0D; f0 100:42 5F; f0 100:46 5E; f0 100:50 C0D |
| 9 | 80COL ONE FRAME BEFORE | BW560 > COL140 | f0 194:10 C0C; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 198:10 C0D; f1 198:30 5F; f1 198:34 5E; f1 198:38 5F; f1 198:42 5E; f1 198:46 C0D |
| 10 | C05E THEN C057 (POP) | BW560 > COL140 | f0 194:10 C0C; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 100:20 C0D; f0 100:24 5F; f0 100:28 5E; f0 100:32 HR; f0 100:36 5F; f0 100:40 5E; f0 100:44 HR; f0 100:48 C0D |
| 11 | EDGES ONE LINE APART | BW560 > COL140 | f0 194:10 C0C; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 100:26 C0D; f0 100:30 5F; f0 100:34 5E; f0 101:30 5F; f0 101:34 5E; f0 101:38 C0D |
| 12 | EDGES ONE FRAME APART | BW560 > COL140 | f0 194:10 C0C; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 100:26 C0D; f0 100:30 5F; f0 100:34 5E; f1 100:30 5F; f1 100:34 5E; f1 100:38 C0D |
| 13 | CLOCKED IN VBL L250 | COL140 > BW560 | f0 194:10 C0D; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 250:26 C0C; f0 250:30 5F; f0 250:34 5E; f0 250:38 5F; f0 250:42 5E; f0 250:46 C0D |
| 14 | CLOCKED IN DISPLAY | COL140 > BW560 | f0 194:10 C0D; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 100:26 C0C; f0 100:30 5F; f0 100:34 5E; f0 100:38 5F; f0 100:42 5E; f0 100:46 C0D |
| 15 | BIT 7 CLEAR ON SCREEN | COL140 > BW560 | f0 194:10 C0D; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 198:10 PG2; f0 100:26 C0C; f0 100:30 5F; f0 100:34 5E; f0 100:38 5F; f0 100:42 5E; f0 100:46 C0D; f1 194:10 PG1 |
| 16 | BIT 7 SET ON SCREEN | COL140 > BW560 | f0 194:10 C0D; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 198:10 PG2; f0 100:26 C0C; f0 100:30 5F; f0 100:34 5E; f0 100:38 5F; f0 100:42 5E; f0 100:46 C0D; f1 194:10 PG1 |
| 17 | TEXT ON AT CLOCK TIME | COL140 > BW560 | f0 194:10 C0D; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 96:20 TX1; f0 100:26 C0C; f0 100:30 5F; f0 100:34 5E; f0 100:38 5F; f0 100:42 5E; f0 100:46 C0D; f0 104:20 TX0 |
| 18 | MIXED ON, CLOCK L170 | COL140 > BW560 | f0 194:10 C0D; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 198:10 MX1; f0 170:26 C0C; f0 170:30 5F; f0 170:34 5E; f0 170:38 5F; f0 170:42 5E; f0 170:46 C0D; f1 194:10 MX0 |
| 19 | HIRES OFF AT CLOCK | COL140 > BW560 | f0 194:10 C0D; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 96:20 LR; f0 100:26 C0C; f0 100:30 5F; f0 100:34 5E; f0 100:38 5F; f0 100:42 5E; f0 100:46 C0D; f0 104:20 HR |
| 20 | 80COL 4 CYC BEFORE | COL140 > BW560 | f0 194:10 C0D; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 100:26 C0C; f0 100:30 5F; f0 100:34 5E; f0 100:38 C0C; f0 100:42 5F; f0 100:46 5E; f0 100:50 C0D |
| 21 | 80COL ONE FRAME BEFORE | COL140 > BW560 | f0 194:10 C0D; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 198:10 C0C; f1 198:30 5F; f1 198:34 5E; f1 198:38 5F; f1 198:42 5E; f1 198:46 C0D |
| 22 | C05E THEN C057 (POP) | COL140 > BW560 | f0 194:10 C0D; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 100:20 C0C; f0 100:24 5F; f0 100:28 5E; f0 100:32 HR; f0 100:36 5F; f0 100:40 5E; f0 100:44 HR; f0 100:48 C0D |
| 23 | EDGES ONE LINE APART | COL140 > BW560 | f0 194:10 C0D; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 100:26 C0C; f0 100:30 5F; f0 100:34 5E; f0 101:30 5F; f0 101:34 5E; f0 101:38 C0D |
| 24 | EDGES ONE FRAME APART | COL140 > BW560 | f0 194:10 C0D; f0 194:14 5F; f0 194:18 5E; f0 194:22 5F; f0 194:26 5E; f0 196:10 C0D; f0 100:26 C0C; f0 100:30 5F; f0 100:34 5E; f1 100:30 5F; f1 100:34 5E; f1 100:38 C0D |
