# Backlog — Display

[Planning index](../../TODO.md) · [Scope decisions](../decisions/project-scope.md)

Reorganised 2026-10-05. Priorities are inherited from the original TODO;
older reports are **To verify**, not confirmed defects on current main.
Before implementation, reproduce the described behavior on current main and
record the result. If already resolved, remove the active entry and link its
resolution in the changelog. Frozen work requires a named software need or
an explicit request before scheduling.

<a id="historical-findings"></a>

## Task index

| Task | Priority | State | Subject |
|---|---|---|---|
| [DISPLAY-001](#display-001) | 🟡 | Partial; needs hardware oracle | VidHD on Apple IIe — SHR display support. |
| [DISPLAY-011](#display-011) | 🟡 | Partial: Eve Leonard golden; rest needs oracle | Le Chat Mauve — what is left after P0-P2 |
| [DISPLAY-012](#display-012) | 🧊 | Frozen: needs a colour oracle | 80-column text colour phase under the CPU demodulators |
| [DISPLAY-002](#display-002) | 🟢 | Partial: ROM and PAL split goldens closed | Fallback upload measurement |
| [DISPLAY-008](#display-008) | 🧊 | Frozen — triage 2026-10-28 | "Smooth" interpolated sub-pixel mode |
| [DISPLAY-010](#display-010) | 🟢 | Partial: F6 only | CRT parity refinements vs OpenEmulator |
| [DISPLAY-003](#display-003) | 🧊 | Frozen | Pure-analog signal-level composite pipeline |
| [DISPLAY-013](#display-013) | 🟢 | Ready | Videx Videoterm: the nine other character sets |
| [DISPLAY-014](#display-014) | 🟡 | To verify | //e unenhanced character ROM: a clone's file under Apple's name |
| [DISPLAY-015](#display-015) | 🟡 | Implemented; constants need an oracle | Colour burst per scanline: the F constants of the burst gate and the monitors |
| [DISPLAY-016](#display-016) | 🟢 | Ready | MIXED band painted from the other text page for one frame after a page flip in vertical blanking |

<a id="display-001"></a>

## DISPLAY-001 — VidHD on Apple IIe — SHR display support.

**Priority:** 🟡 · **State:** Partial, needs a hardware oracle ([triage 2026-10-28](../audits/backlog-triage-2026-10-28.md)): IIgs text/border colours landed 2026-10-21; a real VidHD capture is the remaining evidence.

**Acceptance criterion (after revalidation):** Render VidHD SHR on the IIe with documented register behavior and a reference image or hardware-derived test.

**Status (2026-10-17).** Ported from AppleWin's partial model: the `$Cn00-02`
signature, `$C022/$C029/$C034/$C035` latched off motherboard writes, SHR
(NEWVIDEO `$C0`) painted 640×400 from the CPU's aux bank in 320, 320 + fill
and 640 modes through the display's `CardVideoSource` seam; //e-class slotted
profiles only. Register behaviour is documented in
[DEV § VidHD](../../DEV.md#vidhd-vidhdcard) and pinned by `vidhd_card`
against hand-computed pixels — not yet against a real VidHD capture. Still
open: the VidHD's extended text modes (the IIgs text/border colours landed
2026-10-21), the ][+ aux
mirror, mid-frame SCB/palette changes.

The 2026-10-17 card audit corrected the detection window from `$C0nX` to
the slot ROM `$CnXX`, following AppleWin's actual `InitializeIO` handler
registration. `vidhd_card` pins all seven slot signatures, floating-bus
fallback and the absence of a C800 claim, as well as the SHR painter.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-1072). Original dates and estimates are retained below.

- [ ] **VidHD on Apple IIe — SHR display support.** Model the VidHD card's
  display registers and video-memory observation so IIe software can display
  Super Hi-Res images. This is a display extension: VidHD does not add a
  65816 processor or the IIgs Toolbox and does not turn a IIe into a IIgs.
  Displaying an SHR image alone does not enable execution of IIgs
  applications. Reference: [VidHD Manual 1.2](https://www.callapple.org/docs/vidhd/VidHD_Manual_1.2.pdf).

- [ ] **RamWorks bank under the SHR picture (left as is, bug hunt
  2026-11-01).** The VidHD paints from the aux bank the CPU has selected
  (`Memory.cpp` `setAuxRamRef(aux.data())`, pinned by `vidhd_card` § 4,
  as AppleWin's `MemGetAuxPtr`), while the motherboard scanner reads bank 0
  (`videoAuxData`, MAME `a2eramworks3`). A slot card cannot read the aux
  slot; a real VidHD builds its picture from the aux writes it snoops, so a
  bank switch with no write would not change it — in POM2 it does. Options:
  (a) hand the card `videoAuxData()` (re-pointed on every bank swap), cheap
  but blind to SHR written while another bank is selected; (b) a VidHD-owned
  32 KB shadow fed by every aux write, the hardware model, at the cost of a
  hook on the aux write slow path (`docs/PERFORMANCE.md` § 8 first). Needs a
  VidHD + RamWorks capture to choose.

<a id="display-011"></a>

## DISPLAY-011 — Le Chat Mauve — what is left after P0-P2

**Priority:** 🟡 · **State:** Partial ([triage 2026-10-28](../audits/backlog-triage-2026-10-28.md)): one actionable golden left; the other residuals are frozen until an oracle exists.

**Acceptance criterion:** A third Eve golden from Eve Leonard joins `purplesoft_eve_screens` / `chatmauve_feline_screens`; the Féline and Eve suites stay green unchanged.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-1126); [triage 2026-10-28](../audits/backlog-triage-2026-10-28.md).

**Féline and Eve are core** — dot-exact against AppleWin's hardware-validated
oracles, with golden suites (`purplesoft_eve_screens`, `chatmauve_dot_rules`,
`chatmauve_feline_screens`, `chatmauve_latch_split`). Done since the original
entry, confirmed on `aad2fee5`:

- **Video-7 AppleColor RGB** — 160×192 chunky mode, F/B HGR, colour text
  (`LeChatMauveCard.h`: `Variant::Video7`, `Chunky160`, `FgBg`).
- **RVB Graph** — modelled from its manual on 2026-10-20 (`3c091891`):
  control register at `$C0F0+S+U+K`, eight colour registers at
  `$C70F/$C71F/$C72F/$C73F − Bn`. Unverified on hardware.
- **P7** — the doc step is recorded done in `docs/chatmauve_plan.md`.

**Actionable:** fetch **Eve Leonard** and pin a third Eve golden. It is not
in `disks_5.4/chatmauve/` today.

**Frozen until an oracle** (a board, a scope trace or a schematic): the Eve's
`$C0Bx` switches as beam-time events (applied directly today, `eveDecode`,
`LeChatMauveCard.cpp:213-222`), the exact in-cell dot position, the TTL-RGBI
palette, the three Féline trim pots (R/G/B gain, manual p. 13), the
//c-adapter quirk (P5), Color killer Rev 1 and the 4K→48K strapping RAM.
**P3 stays closed as bounded**: the PLA is a dot-stream router, not the
colour decoder.

<a id="display-012"></a>

## DISPLAY-012 — 80-column text colour phase under the CPU demodulators

**Priority:** 🧊 · **State:** Frozen until a colour reference exists.

**Scheduling condition:** a capture of real 80-column text through a colour
monitor (or another emulator with a stated source) to compare against.

80-column TEXT under the OE/AppleWin CPU demodulators uses phase 0 where
MAME's `is_80_column` term would apply; there is no colour oracle, and the
term is per-frame on a beam-raced split.

**Closed 2026-10-24, no change:** the II/II+ FLASH phase. Bug hunt #15
noted it blinks in antiphase with MAME's model::II. On those machines the
blink comes from a free-running 555 (MAME `apple2video.cpp:1176-1178`,
"approximate 555 flash timer"), unsynchronised with video, so its phase at
power-on is not defined on the hardware or in MAME; POM2's rate (16-frame
half period, ~1.9 Hz) matches. The Videx marker documentation was corrected
on 2026-10-19 (`normaliseCharRom` handles the marked dump).

<a id="display-002"></a>

## DISPLAY-002 — Golden coverage gaps

**Priority:** ✅ · **State:** Done 2026-11-19 (measured; no change); removed from the active index.
2026-11-07; PAL split goldens closed 2026-11-17; only the fallback-upload
measurement remains.

**Acceptance criterion for the remainder:** Measure whether OE-GPU's
fallback-framebuffer upload is actually performed and unused before changing
it. A measurement, not a code change.

**Closed 2026-11-17:** `display_golden_hash` adds four PAL beam-raced split
frames — TEXT/HGR bands on line edges, a mid-line TEXT|HGR split over 32
lines, a PAGE2 flip, DHGR/HGR through AN3 with a mid-line return — under the
seven integer pipelines and the composite signal: 32 pins, 248 in all. The
script names raster positions (line, horizontal cycle) and derives each cycle
from the standard's frame length, in the third frame; every pin is also
rendered on NTSC and must be identical. Mutation control: reading the PAL
cycle count on a 262-line frame in `Memory`'s event recorder fails all 32.
**Limit:** these freeze POM2's current split placement, they do not grade it —
the column offsets themselves are argued in `Apple2Display_Beam.cpp` and
pinned by `raster_switch_kind_offset`.

**Closed 2026-11-07:** `display_golden_hash` adds four real Enhanced-ROM
scenes (40/80 columns × ALTCHAR off/on), freezing all seven deterministic
CPU pipelines and the composite signal: 32 additional pins, with the original
fallback pins unchanged. An independent pixel oracle reads the raw active-low
ROM bytes and checks every screen code, both FLASH phases, MouseText,
inverse lowercase and main/aux cell order. The ROM is **not tracked**:
`tools/test_media.sha256` pins `roms/apple2e_char.rom`, fetched by CI's
`fetch-test-media` action. Missing or corrupt ROMs fail explicitly with the
fixture-fetch command, including in record mode.

**Measured 2026-11-19 — confirmed, not worth a change.** Temporary counters
in `drawScreenImage` (not committed), POM2 under Composite (OpenEmulator)
GPU on an Apple M1, an isolated `HOME`: `uploadScreenTexture()` runs every
frame. On DIX (3000 frames) the upload went unused on 1492 — the
full-graphics frames the shader presents; on an Applesoft text screen (2400
frames) it was used on every one (sharp text, mixed bands and the
shader-unavailable fallback present `screenTexture`). Its CPU-side cost:
84-118 µs a frame for 215-400 KB, about 0.5 % of a 20 ms PAL frame (the
GPU-side transfer was not timed). Skipping it would need the OE decision
moved ahead of the upload and a re-upload on every fallback, for a tenth
of a millisecond: kept as is. Reopen only on a profile where it shows.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-1079);
[triage 2026-10-28](../audits/backlog-triage-2026-10-28.md). Earlier waves
already pinned FLASH, PAGE2/80STORE, rev-0 HGR+AN3,
IIe 80COL+HIRES+MIXED and Chat Mauve sub-modes.

<a id="display-008"></a>

## DISPLAY-008 — "Smooth" interpolated sub-pixel mode

**Priority:** 🧊 · **State:** Frozen — [triage 2026-10-28](../audits/backlog-triage-2026-10-28.md). Cosmetic, no oracle, no named need. Reopen on a user request naming the scaling it should fix.

**Acceptance criterion (after revalidation):** Provide an interpolation toggle and compare HGR/DHGR output at representative scales.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-1110). Original dates and estimates are retained below.

- 🟢 **"Smooth" interpolated sub-pixel mode** — bilinear/Lanczos on
  HGR/DHGR, UI toggle. Inspired by microM8. *2 d.*

<a id="display-010"></a>

## DISPLAY-010 — CRT parity refinements vs OpenEmulator

**Priority:** 🟢 · **State:** Partial ([triage 2026-10-28](../audits/backlog-triage-2026-10-28.md)): F4 is deliberate and F2 a phase-only difference; F6 (luminance-neutral row dim) is fix-on-report.

**Acceptance criterion (after revalidation):** Compare CRT defaults and mono rendering with the documented OpenEmulator reference; document deliberate visual choices.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-1114). Original dates and estimates are retained below.

- 🟢 **CRT parity refinements vs OpenEmulator** — low-priority residuals from
  the 2026-05-30 video audit (detailed implementation notes →
  `docs/archive/video_parity_revalidation_2026-05-30.md` §4):
  - **F4** POM2 CRT defaults 0.25/0.5/0.4 (scanlines/mask/persistence) vs OE
    ~0.05/0.05/0 — *biggest visual gain*, OR own the "punchy" choice and
    document it (`NtscPostProcessor.h`).
  - **F2** cosine scanline → OE's **sin²** (keep the `scanAA` anti-moiré term).
  - **F6** row-dim mask ×0.7 ⚠ (make luminance-neutral, don't drop hard).
  - *(Non-items, documented: F1 clamp double > AppleWin float; F8/F9 amber/green
    tints assumed — optional "AppleWin-faithful" preset.)*

F7 was reproduced and fixed on 2026-10-12: HGR and GR monochrome now
retain all 560 signal dots, preserving orange/blue stripes and phosphor
decay. See [CHANGELOG](../../CHANGELOG.md) and `hgr_render_smoke`.

<a id="display-003"></a>

## DISPLAY-003 — Pure-analog signal-level composite pipeline

**Priority:** 🧊 · **State:** Frozen.

**Scheduling condition:** a named software requirement or an explicit request; define acceptance tests before implementation.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-1087). Original dates and estimates are retained below.

- 🧊 **Pure-analog signal-level composite pipeline** *(deferred, academic)* —
  IIR on the signal itself before demod, against today's 1-bit signal + FIR.
  *5-10 d.* Frozen: an alternative to a pipeline that is already core and green.

<a id="display-013"></a>

## DISPLAY-013 — Videx Videoterm: the nine other character sets

**Priority:** 🟢 · **State:** Ready (2026-11-23).

The card has a primary and an alternate character-set socket. MAME offers 11
sets for each (`a2videoterm.cpp:279-305` @ mame0288): ASCII, ASCII uppercase,
APL, Epson block graphics, **French**, German, Katakana, Spanish,
super/subscript, symbol (MAME marks it `BAD_DUMP`), and inverse.
`VidexVideotermCard::loadCharRoms(normal, alternate)` already takes any pair,
but POM2 catalogues only normal and inverse. The nine others are in
RetroBIOS `bios/Arcade/MAME/a2vidtrm.zip` at the pinned commit.
[ROM gap audit](../audits/rom-gaps-vs-mame-2026-11-23.md).

**Acceptance criterion:** catalogue entries (RomFetch + RomCatalog, and the
archive), a setting per socket in Slot Config, and a test that loads the
French set and checks one of its accented glyphs on the card's own picture.

<a id="display-014"></a>

## DISPLAY-014 — //e unenhanced character ROM: a clone's file under Apple's name

**Priority:** 🟡 · **State:** To verify (2026-11-23).

`apple2e_char_us_unenh.rom` / `apple2e_char_2k.rom` match
`u13.9433c-0202.rcl-zh-32.bin`, the CEC / Zijin clones' character ROM, not
Apple's 342-0133-A. The two differ in 32 glyphs, codes `$60-$7F` of the
first bank: lowercase there, punctuation on Apple's chip. Today nothing on
screen changes. POM2, like MAME, masks `$40-$7F` outside ALTCHAR and moves
`$60-$7F` to `$E0-$FF` with it (`lookupCsbitsGlyph`). The real dump is
already downloaded with the unenhanced firmware (`apple2e.zip`).
[ROM gap audit](../audits/rom-gaps-vs-mame-2026-11-23.md).

**Acceptance criterion:** the catalogue serves 342-0133-A under both names
(the old file still accepted). [F] Settled by: a photo of an unenhanced //e
showing codes `$60-$7F` in both character sets, which says whether those
cells are ever read.

<a id="display-015"></a>

## DISPLAY-015 — Colour burst per scanline: the F constants

**Priority:** 🟡 · **State:** implemented 2026-11-28 (DEV.md § Colour burst per
scanline); every constant below is in one place and graded there.

**Scheduling condition:** any of the measurements listed — each one retunes a
named constant, nothing structural.

| Constant | File | Grade | What would settle it |
|---|---|---|---|
| `kBurstTextLag = 1` (access → first gate state that sees TEXT) | `ColourBurst.h` | [B] reading of Sather p. 7-3 / 8-16, [A] bounded on both sides by photos (hpos 13 normal, 14 killed, 15 inverted) | a scope on IOU pin 37 (CLRGATE') against a `BIT $C050` |
| `kVSwitchTauStates = 1.2` (TCA650 R-Y reversal) | `ColourBurst.h` | [F] fitted to two photos | a scope on TCA650 pin 11 across a CLRGATE' fall; the circuit values of Sather Fig. 8.6 |
| `PalDecoder` detector (4.9 lines), Schmitt identification (−0.074 / +0.20, recharge 0.135 a line, colour muted meanwhile), killer (on 0.064, off 0.060), saturation (8.4 lines up, 0.77 floor) and the fade of the cut (6.5 lines, 2026-12-05) — the 2026-12-04 mechanism; before it 6 / flip 0.06 / 0.05 / 0.04 / 10 / 0.70 (2026-12-02) and 9 / 0.03 / 0.02 / 12 / 0.75 | `BurstMonitor.h` | [B] mechanism by analogy (two Matsushita patents for the identification, JP H06-083456 and US 4,300,155; TDA3560 for the rest — the monitor's own IC is an AN5625N, found 2026-12-04, whose data sheet describes none of it), [F] values fitted to all the photos (DEV.md § Colour burst per scanline: the kill at 16 lines exact, the four transitions within half a line since the fade of 2026-12-05) | the AN5625N's internal schematic or a scope on its pin 13 (the service manual, found 2026-12-04, gives the IC and its external RCs — 159 lines on the killer filter — but not the internal currents that set the rates); photos of an isolated burst-less line (the model predicts ~20 disturbed lines) |
| A.C.C. — modelled since 2026-12-02 (row below); before, left at gain 1 | `BurstMonitor.h` | [B] TDA3560 pin 5, by analogy (the AN5625N has an ACC filter on pin 10, undescribed), [F] for this monitor | the 2026-11-28 note that the 1-state picture looked brighter and LESS saturated (HSV saturation 26/44 vs 49/55) is a camera measure dominated by brightness; the 2026-12-02 photographs, read in Y'UV line by line, show the chroma rising down the picture |
| PAL trap clock edge (hpos 9) and the untrapped luminance kernel (`kTrapOutStripeContrast`, 0.6) | `ColourBurst.h`, `Apple2Display_OeDemod.cpp` | [B] the gating (Sather Fig. 8.6), [A] the photos (texture exactly on the lines whose sync saw text), [F] edge and response | a scope on UC15 pin 9; a capture of the monitor's response to a 3.56 MHz pattern |
| PAL encoder: `kVOverU = 1.70`, `kTtlSwingVolts`, `kMonitorSaturation`, the latch alignment | `PalColourEncoder.h` | [B] circuit and data sheet, [F] values for this board (`kVOverU`, `kTtlSwingVolts`); `kMonitorSaturation` = 0.75 since 2026-12-05, [A, weak] (the bars' reflection in the bezel: least error at 0.72-0.80, 0.4-1.1 within 1.5 times it) + [A, by eye]; [A] alignment | the TCA650's carrier levels at pins 9/11 on a scope; a vectorscope of the 16 colour words; Sather's CLRREF/14M timing for the alignment |
| PAL A.C.C.: `kAccDetectStates = 2`, `kAccPeakLines = 110`, `kAccLoopLines = 30` | `BurstMonitor.h` | [B] mechanism (TDA3560 pin 5: synchronous detection + peak detector; 4 µs key), [F] values fitted to the inverted pictures' chroma ramp (rms 0.17 in gain) | photographs with 2- and 3-state bursts and the killer held off; the JVC's decoder IC and its pin-5 network |
| NTSC killer (GSSquared's constants) | `BurstMonitor.h` | [D] over [A] (AppleColor monitor) | the same photos on another NTSC monitor model |
| ][ revision per profile (`kBurstIIPreRev7` for the 1977 ][) and the ][ lag | `ColourBurst.h` | [B] windows, [F] mapping | a board-revision setting; a scope on a ][ |
| //c / //c+ / //c PAL use the //e rule | `ColourBurst.h` | [F] | the //c Technical Reference's video timing, or a scope |
| Steady-state monitor (no transient across a mode change) | `BurstMonitor.h` | [F] | a video capture of a real monitor across a TEXT → graphics switch |
| **The monitor itself: one model measured** — the colour's RETURN after a run of burst-less lines (the grey band of about 7 lines before the chroma is back, `PalDecoder`'s integrator and saturation recovery above) is the JVC TM-1010PN's and nobody else's | `BurstMonitor.h` | [A] for that monitor, [F] for every other | the same photographs on other monitor models (PAL and NTSC): how many lines until the colour is back, whether it comes back at all within the frame (reported for some monitors: lost until the next frame when the burst is disturbed at the wrong moment), and whether the band is grey or wrongly coloured. Two or three models would say whether a **monitor model setting** (tolerant / strict / the measured ones) is worth offering. A choice exists since 2026-12-04 — setting `pal_monitor`: the JVC TM-1010PN (default, measured) or the Philips CM8802 as another emulator's author modelled his own ([D], `PhilipsCm8802`) — but only one of them is measured for POM2. **And one UNIT, not one model**: its owner warns (e-mail of 2026-11-29) that another TM-1010 may well behave differently — component ageing, production series — showing fewer transition lines, or not returning to colour before the next frame; so the constants are [A] for that set as it is today, and a "JVC TM-1010" preset would claim more than was measured. Several owners of the same model would be needed to name one; the French Touch Discord is where PAL //e + composite monitor owners can be asked (at least one other PAL colour monitor there; fenarinarsa captures through a RetroTINK, which is a different decoder again) |

Cross-checked 2026-11-29 against AppleWin GH#1443 (Crazy Cycles part II on a
real PAL TV, photographs in the issue): both halves agree (DEV.md). What the
issue's colour photograph also shows and POM2 does not: green vertical
fringes over the TEXT half — the TV's cross-colour from text dots that fall in
its chroma band, which POM2's PAL path (no 4.43 MHz chroma, DISPLAY-003)
cannot produce [F].

Not modelled: a TEXT segment on a line that also shows graphics keeps its
colour fringes on NTSC in the LUT/MAME pipelines (text is crisp there by
design); the saturation and brightness of the PAL V-inverted picture (its hues
follow the encoder + the R-Y flip within 4-18 degrees since 2026-12-02; its
chroma does not — DEV.md § PAL colour encoder).

The PAL picture's colours (open gap of 2026-11-28) now come from a model of
the //e's PAL encoder, `PalColourEncoder.h` (DEV.md § PAL colour encoder,
2026-12-02): Fig. 8.6's resistor nets with the TCA650 data sheet's pin
functions — the net Apple names "B-Y" (pin 7) modulates the phase-alternated
carrier, so it is V (R-Y), not the B-Y that Sather's text and the gap's first
note read. What stays open:
`kVOverU` (1.70 from the data sheet's typical gains; settled by the carrier
levels at TCA650 pins 9 and 11 on a scope), absolute saturation, the
inverted-lock chroma (cross-colour from an untrapped luminance), the latch
alignment's [B] confirmation (Sather's CLRREF/14M timing), and the //c PAL
(owners report its composite monochrome on a PAL monitor, colour coming from
Apple's A2M4023 adapter; POM2 gives it the NTSC rules except its line count,
and the owner decides between that, a PAL monitor's monochrome, or the
adapter's colours — DEV.md § PAL colour encoder). A vectorscope of the 16
colour words would settle all the encoder's numbers at once. The inverted
lock's chroma is now the monitor's A.C.C. (row above); its cross-colour
texture is drawn since 2026-12-04 (`palCrossColour`, amount [F]).

<a id="display-016"></a>

## DISPLAY-016 — MIXED band from the other text page, one frame, after a page flip in vertical blanking

**Found** by a differential fuzz of the display pipelines (bug hunt
2026-12-05; 1 frame in 1 500). **Not fixed**: it is in the render dispatch,
predates that day's work, and lasts one frame.

**Smallest frame.** PAL //e, MIXED + PAGE2 + HIRES at the frame's start (40
columns), one read of `$C054` at scanline 235 (vertical blanking), any Sharp
text setting. MonoWhite and ColorNTSC draw the MIXED band from text page 1;
OE CPU, OE GPU and AppleWin draw it from page 2 while their own graphics rows
come from page 1. A lone `$C054` at line 100 agrees in every pipeline.

**Mechanism.** With no video write log covering the frame, the page shortcut
in `forEachBeamSegment` (`Apple2Display_Beam.cpp`, the one-way page flip)
applies the final PAGE2 direction to the whole frame and counts events
stamped in blanking, so the LUT and mono painters and `fillCompositeSignal`'s
graphics rows show the new page; `patchMixedTextBand`'s no-split path
(`Apple2Display.cpp`) paints the band from `render()`'s `state`, which leaves
blanking events out, so the composite pipelines' band shows the old page.

**Reach.** Only when the write log does not cover the frame: the first frame
with events after a quiet stretch, and the frame after a rewind or a snapshot
load.

**Fix.** Take the band's page from the same rule: fold the shortcut's page
into `state` when there is no band hook, or always paint the band through
`forEachBeamSegment(..., bandHook())` as the split path does. Pin it with the
frame above in `colour_burst_pipelines` (text cells lit in mono are lit in
every colour pipeline).
