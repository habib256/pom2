# Printer emulation — plan 1: what is open, and why it is built this way

**Status: all six phases shipped** (character ROMs, screen dump, printer
models, paper / power / online, print history, printer sound). The living
description is [DEV § ImageWriter](dev/printer-imagewriter.md#imagewriter-printer-where-it-sits-and-who-feeds-it),
[§ Print history](dev/printer-history.md#print-history-printerhistory),
[§ Screen dump](dev/printer-screen-dump.md#screen-dump-printerscreendump) and
[§ Printer sound](dev/audio-printer.md#printer-sound-printersounddevice). Round two (Epson
generations, C. Itoh cousins, LaserWriter) is in
[`printer_plan_2.md`](printer_plan_2.md).

This page keeps the provenance, the design decisions, the options left out,
the open questions and the page that settles them. Code and docs cite its
section numbers, so they have gaps.

**Open:** [§ 12](#12-what-implementation-changed) (per-model paper ranges, an
API for model / ribbon / paper), [§ 13](#13-continuous-form--built) (what
remains), [§ 15](#15-real-software-run-locally) (software not run) and
[§ 16](#16-for-a-volunteer-with-a-real-imagewriter-ii) (the [F]s only a real
printer settles).

**Sources.** [`mikedaley/web-a2e`](https://github.com/mikedaley/web-a2e) (MIT,
C++/JS Apple //e emulator), read at commit-of-2026-08-08. The C. Itoh parser
is ported from greg-kennedy/ImageWriter's `imagewriter.cpp` (= GSport
`efcba1b4`, the GSport / KEGS / DOSBox lineage — not AppleWin, which has no
ImageWriter; see `docs/archive/parite-imagewriter-2026-11-01.md`). Apple's
*ImageWriter II Technical Reference* (archive.org
`AppleImageWriterIITechnicalReferenceManual`, page images read where it
mattered) and *Owner's Manual* Table C-1: audited command by command
2026-12-09, pinned by `imagewriter_techref`, `imagewriter_serial` and
`imagewriter_soak` (stability).

## 3. Licensing and provenance

**web-a2e is MIT** (`Copyright (c) 2025 Mike Daley`). MIT is GPLv3-compatible:
POM2 may incorporate it provided the MIT notice travels with the derived files.
Every ported file must carry the attribution the way POM2 already cites MAME
and AppleWin.

**The font data needs its own paragraph.** The ROM headers state:

> *Source: Apple ImageWriter II Technical Reference Manual, Appendix C.
> Transcribed via rom-editor.html.*

So these are **not chip dumps** — they are the dot patterns Apple *published*
in the printer's own technical reference, transcribed by hand. That is a
weaker claim than a ROM image but it is still Apple-authored typeface data,
and Mike Daley's MIT grant covers his transcription, not Apple's underlying
design. This is the same category POM2 already accepted for the SSI263 phoneme
blob (AppleWin, "the only extant reference"), and it should be recorded the
same way: in `docs/lle_vs_hle.md` and in the file header, stating the source
manual and the transcription, so the provenance is visible rather than
implied.

**DECIDED (2026-08-10): keep the web-a2e tables, under MIT.** The provenance is
recorded in `src/ImageWriterRom.h`, in `tools/import_printer_roms.py` and in
`docs/lle_vs_hle.md`; the MIT notice travels with the derived files. The CP437
fallback stays regardless: it is the graceful degradation for codes no bank
carries, and deleting the generated header and the `IwRomBank` selector would
fall back to it alone.

## 4. Phase A — real character ROMs ✅ SHIPPED

→ [DEV § ImageWriter](dev/printer-imagewriter.md#imagewriter-printer-where-it-sits-and-who-feeds-it), "Character
ROMs". `tools/import_printer_roms.py` is the provenance record: re-running it is
how a locale is added (10 code points, `$23 $40 $5B-$5D $60 $7B-$7E`, over 7
locales). The correspondence proportional bank reaches 19 columns (`$5B`), so
`MAX_COLS` is 20; the fixed NLQ bank is 16. Pinned by `printer_glyph`.

## 5. Phase B — screen dump ✅ SHIPPED

→ [DEV § Screen dump](dev/printer-screen-dump.md#screen-dump-printerscreendump). The dump
synthesises the bytes the period software would have sent and pushes them
through the printer's real parser; it never paints pixels onto the page.

## 6. Phase C — more printer models ✅ SHIPPED

**Why a table and not a class hierarchy.** web-a2e's ImageWriter I and DMP
classes are almost entirely overrides that return data (ROM banks, ribbon, ESC
codes with no hardware behind them, power-on pitch, carriage rate). So the
C. Itoh heads are rows of `IwModelProfile`: a difference is a member, not a code
path.

**The Epson FX-80** is there because much period software targets it
specifically. It is another lineage (ESC/P), so it is a second parser over the
same page, plotter, ribbon, pacing and paper; the collisions, the two binary
count bytes and the consumed parameters are in
[DEV § ImageWriter](dev/printer-imagewriter.md#imagewriter-printer-where-it-sits-and-who-feeds-it). It also prints
[nine-wire graphics](audits/sources-research-2026-12-28/decisions.md#fx-80-nine-pin-graphics)
with `ESC ^` at 60 or 120 dpi. Consumed without rendering: user-defined
characters (`ESC &`, `%`, `:`) and extra vertical forms channels (`b`, `/`).

The FX-80 serves the FujiNet path too: the FujiNet firmware's own printer
emulation is `epson80` (`lib/device/iwm/printer.cpp`), so a guest printing
through a FujiNet speaks ESC/P.

## 7. Phase D — paper geometry, power and online ✅ SHIPPED

→ [DEV § ImageWriter](dev/printer-imagewriter.md#imagewriter-printer-where-it-sits-and-who-feeds-it), "Front
panel". Power off ignores incoming bytes and keeps the paper, unlike the power
cycle. Not done: per-model paper ranges (§ 12). web-a2e's figures for them: the
ImageWriter II bottoms out at a 3.5" tractor (≈4.0" outer) where the DMP and
ImageWriter I stop at 4.5", and its `ESC H` reaches ~69" in 1/144" steps.

## 8. Phase E — print history ✅ SHIPPED

→ [DEV § Print history](dev/printer-history.md#print-history-printerhistory). There is no
re-export on purpose: the stored page IS a PNG, and decoding it back into the
ink+band page format would be lossy.

## 9. Phase F — printer sound ✅ SHIPPED

→ [DEV § Printer sound](dev/audio-printer.md#printer-sound-printersounddevice): the grains,
the 0.2 s cap and the machine's time.

- web-a2e ships no audio assets; its `printer-sound.js` synthesises, and POM2's
  synthesised voice is ported from it. Its figure for an impact — head energy
  near ~900-1000 Hz with a skirt to ~5 kHz, no clean fundamental — is [F]: the
  Backes et al. paper it cites measured an Epson and puts its features above
  20 kHz. DEV § Printer sound has the [A] measurement of the recorded passes,
  which disagrees with it.
- The recorded voice is Scott Lawrence's
  (`github.com/BleuLlama/ImageWriterIISimulator`, `Sounds/`, **Creative Commons
  Attribution**; its README names no version): carriage loops per print quality,
  line feeds, page feeds, paper tear, power-up.

## 10. What NOT to take from web-a2e

- **Its rendering of dots.** POM2's `fillDots` paints the page-pixel interval a
  dot covers, so adjacent dots abut at any page DPI and graphics dumps have no
  seams.
- **Its pacing.** POM2's head runs on the machine's time (owner's ruling,
  2026-11-30): k times faster under the speed menu, stopped on pause, untouched
  by an accelerator. `ImageWriter::advance(cycles)` is driven by
  `PrinterMechanism` from the CPU's slices; DEV § Clock & threading, the
  host-pacing law.
- **The agent/tool layer** (`printer-tools.js`): the equivalent is the AI
  control API, where the commands should be added in POM2's own idiom.
- **`printer-window.js`** (144 KB), web-a2e's whole UI: take the *feature list*,
  not the code.

## 12. What implementation changed

**Not done** from the phases marked shipped (rechecked 2026-10-06):

- **Per-model paper ranges.** The `IwModel` values share one set of class
  constants, `ImageWriter::kMin/kMaxPaperWidthIn` / `…LengthIn`. web-a2e's
  per-model figures are in § 7.
- **`printerSetup`-style AI control commands.** The API has the card-side
  `/printer-port`, `/slot-log` and `/printer/spool`
  ([printer-detection § 12](printer-detection.md#12-pom2s-controls-cli-http-library)),
  but nothing that selects the printer model, ribbon or paper.

The screen dump is a command (`printer.dumpscreen`), like `saveScreenshot`, not
a menu item. The two generator traps of the ROM importer are in
[DEV § ImageWriter](dev/printer-imagewriter.md#imagewriter-printer-where-it-sits-and-who-feeds-it).

## 13. Continuous form — built

The PAPER (a strip of sheets, `src/ImageWriter_Paper.cpp`) is separate from the
FORM (the guest's top of form and length, `ESC v` / `ESC H`), so no form length
can eject a sheet. The model, its sources and its tests (`imagewriter_paper`,
`imagewriter_smoke` `testCommandBoundsAndTabs`, `imagewriter_soak`) are in
[DEV § ImageWriter](dev/printer-imagewriter.md#imagewriter-printer-where-it-sits-and-who-feeds-it), "The paper apart
from the form".

**What remains.**

1. Backspace under a proportional pitch by the width of the character that
   follows ([C] lead only). DEV § ImageWriter, "What the documents settled",
   reads the ROM listing as a fixed table per pitch instead; § 16 part E
   settles it.
2. The [F]s that need the iron — `kAttachedIn` (the head-to-tractor distance is
   not in the manual; settled by measuring a reverse feed across a perforation
   on a real ImageWriter II), where a hand-loaded sheet's first line falls, what
   a full buffer does with more bytes when no handshake holds the computer, a
   real self-test printout, the over-long graphics line: § 16 is the page that
   settles them.

## 14. Out of scope: the ImageWriter II's options

Not modelled, by decision (2026-12-09), each with its reason:

- **SheetFeeder** ([B] TR ch. 9 pp. 127-129): a paper mechanism (sheet pick,
  the paper-out sensor's three roles, reverse feed limited to 1/2 in, `ESC v`
  ignored). POM2's paper is fanfold or hand-fed cut sheets (`imagewriter_paper_kind`), never a feeder; the only guest-visible traces would be
  the "F" of the `ESC ?` answer and the sheet timing, and no Apple II program
  is known to depend on either. `ESC ?` therefore never answers "F".
- **32K Memory option** (p. 129): a larger input buffer (16-20 pages) and a
  2-s RAM test at power-on. POM2's back-pressure model keeps the 2 KB buffer of
  a stock printer; the option would only move the DTR thresholds. SW2-4 closed
  without it is the manual's fault state (the Error light), which POM2 models.
- **AppleTalk option** (p. 131): LocalTalk printing, where `ESC ?` is the one
  unusable command. An Apple II reaches a LocalTalk ImageWriter through the
  Apple II Workstation Card — that is the Workstation Card's side
  (`WorkstationCard`, docs/printer_plan_2.md § 5), not the printer's.

## 15. Real software, run locally

*(2026-12-09.)* Third-party disks are never committed or packaged; these were
run from the untracked folders and the bundled system disks, each from a COPY.

**Run, and read.** The DOS 3.3 System Master on a //e enhanced, through the
real firmware of each card (a scratch harness over `pom2_core_test`; the
headless runner has no printer):

- Grappler+ (`roms/grappler_plus.bin`), `PR#1`: `CATALOG`, `LOAD HELLO` +
  `LIST`, and the card's own hi-res screen dump (`PRINT CHR$(9);"G"` after an
  `HGR` drawing): text, Applesoft listing and the dump all came out right,
  sheets and positions as expected.
- Super Serial Card (`roms/ssc_341-0065-a.bin`), `PR#2`: `CATALOG` — Apple's
  firmware's CR-only lines with bit 7 set, the line feed supplied by Auto.
- `tools/imagewriter_testpage.bas` (§ 16) through the SSC's 6551 directly.

Nothing wrong was found in the printer. A trap for a harness: DOS pauses a
listing on a key press, so a command typed during a `CATALOG` hangs it.

**On this machine, not driven.** `A2DeskTop-1.5-en_800k.2mg` (disks_3.5/) has
two real ImageWriter II programs in `EXTRAS/`: `PRINT.SCREEN` (sends `ESC
G0560` graphics) and `PRINT.CATALOG`. Both look for a Pascal 1.1 serial card in
slot 1 (they compare $C105/$C107/$C10B/$C10C with $38/$18/$01/$31, the SSC's
signature) and print through its firmware. Running them needs DeskTop's
mouse: copy one into `APPLE.MENU`, plug `ssc` in slot 1 (Slot Config, or
`--slot 1=ssc`), boot the disk, pick it from the Apple menu. Not done here: the
DeskTop pointer could not be placed reliably through `/mouse` from a script.
The CP/M disks (`disks_5.4/dsk/`) print through the Z80's `LST:` (`^P`, `PIP
LST:=FILE`) — the SoftCard BIOS's own printer driver; not run.

**What to drop in locally to go further** (none is on this machine; do not
download them into the repository):

| Disk image | What it would test |
|---|---|
| AppleWorks 2.x / 3.0 + its ImageWriter driver | the commonest Apple II text driver: `ESC N/E/q/Q` pitches, `ESC X/Y` underline, `ESC !`/`"` bold, `ESC L` margin, `ESC T`/`ESC A` spacing, `ESC Z`/`D` switches, its page length with FF |
| The Print Shop (Brøderbund), with "Apple Imagewriter II (C)" | colour bit images: `ESC K` bands, three passes separated by bare CRs, `ESC G`, the auto-LF detector |
| Publish It! / Springboard Publisher / The Newsroom | 144 x 144 interleaved graphics: `ESC T01`/`ESC f`/`ESC r` half-line moves, `ESC G` at 144-160 dpi, long pages, perforation handling |
| MousePaint / Dazzle Draw / Triple-Dump (Beagle Bros) | screen dumps at every density, double width, the right margin |
| GEOS (Apple II) with its ImageWriter driver | its own NLQ-by-graphics, form length and FF |
| Apple Writer II / Bank Street Writer | `ESC H`, `ESC v`, `US n`, headers and page breaks — the paper/form model |

## 16. For a volunteer with a real ImageWriter II

*(2026-12-09.)* One program prints the pages that settle what only the
printer can: `tools/imagewriter_testpage.bas`, an Applesoft listing (the
owner's own, GPL). It sends every byte itself to a 6551 at $C098 (a Super
Serial Card in slot 1, or the //c printer port), so bit 7 and the line ends
are exactly what the listing says, whatever the firmware.

**Run it.** Put the listing on a DOS 3.3 disk — `pom2_dos33 disk.dsk put
imagewriter_testpage.bas TESTPAGE` tokenizes it (or paste it at the `]`
prompt). Fanfold paper; switch the printer on with the top of a sheet at the
print line (that is the top of form); `RUN TESTPAGE`. It prints three sheets.
Then `RUN 2000` with a single sheet loaded by hand. Photograph the sheets flat,
square on, with a ruler in the picture; and separately the first three lines
of a self-test (POWER on with FORM FEED held).

**What each part answers, and what POM2 predicts** (POM2's own rendering:
§ 15's harness, at 144 dpi — see the report of 2026-12-09):

| Part | The [F] it settles | POM2 prints |
|---|---|---|
| A — rulers | the scale for every other measurement (text at 10/in, graphics ticks every 0.1 in) | — |
| C — `ESC G0700` at 80/in, the last 60 columns solid | the over-long graphics line: wrapped to the margin, overprinted, or dropped | no solid block anywhere: dropped at the right margin |
| D — codes $80-$BF and $E0-$FF with bit 7 included | what an unassigned high-ASCII code prints | $80-$9F: POM2's fallback font (CP437 accented letters); $A0-$BF: the ASCII glyphs of $20-$3F; $E0-$FF: those of $60-$7F |
| E — `ESC P`, four letters, BS, a bar; then the same at pica | how far a backspace goes back under a proportional pitch | one pitch cell whatever the letter: 1/12 in under `ESC P` (its 12 cpi), 1/10 in at pica |
| F — MouseText in draft, correspondence, NLQ, and proportional | the glyph shape per quality and the proportional advance | the fixed glyph of each tier; 16 columns of the pitch under `ESC p` |
| B — 67 line feeds into sheet 3, then R1-R12 printed going up 1/6 in apart | `kAttachedIn`: how far a reverse feed reaches back across a perforation | R1-R3 on sheet 3, R4-R12 at the foot of sheet 2, all on their 1/6-in steps |
| H (`RUN 2000`) — a line on a hand-loaded sheet | where a hand-loaded sheet's first line falls against the 1/6-inch top of form ([B] Owner's Manual p. 44) | its top 1/6 in below the sheet's top edge |
| Self-test photo | the header: indent, `ROMREV`, the switch line, `RAM=`; the body: 95 characters a line, or the ripple Sams describes (each line one character later, ended when the carriage is full, [C] ROM `$2358`) | `SELF TEST`, `ROMREV(04)`, `DIPSW1(00000100) DIPSW2(1100),'1=ON,0=OFF'`, `RAM= 0 KB  AT=OFF`, 20 columns in; then 30 lines of the ripple: each starts one character later and ends when the carriage is full (the other heads: the whole $20-$7E set a line) |

**Mapping back.** Each answer replaces an [F] by an [A] in the code comment
named in DEV § ImageWriter: C → `printBitGraph`; D → `romGlyph`'s fallback;
E → the BS case; F → `romGlyph` / `glyphAdvance`; B → `kAttachedIn`
(ImageWriter_Paper.cpp); H → `loadPaper`; self-test → `selfTestStream`.

