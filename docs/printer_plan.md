# Printer emulation — gap analysis and implementation plan

**Status: COMPLETE (2026-08-10).** Round two — the Epson generations, the
C. Itoh cousins and the LaserWriter — is in
[`printer_plan_2.md`](printer_plan_2.md).
 All six phases shipped. POM2 now prints with the
real ImageWriter faces, can dump the screen through the printer's own graphics
parser, has a power switch and custom paper, and models three C. Itoh heads
(ImageWriter II / I / Apple DMP) plus the Epson FX-80 with its own ESC/P
parser. What implementation
changed is recorded in [§ 12](#12-what-implementation-changed). The living
description of the printer is [DEV § ImageWriter](../DEV.md#imagewriter-ii-printer-host-side)
(and [§ Print history](../DEV.md#print-history-printerhistory),
[§ Screen dump](../DEV.md#screen-dump-printerscreendump),
[§ Printer sound](../DEV.md#printer-sound-printersounddevice)); this file is
the plan's record.

Reference:
[`mikedaley/web-a2e`](https://github.com/mikedaley/web-a2e) (MIT, C++/JS Apple
//e emulator whose printer subsystem is the most complete open implementation
of this hardware family available), read at commit-of-2026-08-08.

POM2 already has a strong ImageWriter II: a full C. Itoh command parser ported
from greg-kennedy/ImageWriter's `imagewriter.cpp` (= GSport `efcba1b4`, the
GSport / KEGS / DOSBox lineage — not AppleWin, which has no ImageWriter; see
`docs/audits/parite-imagewriter-2026-11-01.md`), a subtractive four-band colour
ribbon model, cycle-accurate draft/NLQ pacing, a paper tray and PDF export.
The gaps are not in the *command set* — they are in **what the head puts on
paper**, in **how many heads there are**, and in a handful of host-side
features POM2 never grew.

## Table of contents

- [1. Where POM2 was (pre-plan, 2026-08)](#1-where-pom2-was-pre-plan-2026-08)
- [2. The gaps, ranked (pre-plan)](#2-the-gaps-ranked-pre-plan)
- [3. Licensing and provenance](#3-licensing-and-provenance)
- [4. Phase A — real character ROMs](#4-phase-a--real-character-roms--shipped)
- [5. Phase B — screen dump](#5-phase-b--screen-dump--shipped)
- [6. Phase C — more printer models](#6-phase-c--more-printer-models--shipped)
- [7. Phase D — paper geometry, power and online](#7-phase-d--paper-geometry-power-and-online--shipped)
- [8. Phase E — print history](#8-phase-e--print-history--shipped)
- [9. Phase F — printer sound](#9-phase-f--printer-sound--shipped)
- [10. What NOT to take from web-a2e](#10-what-not-to-take-from-web-a2e)
- [11. Effort and ordering](#11-effort-and-ordering)
- [12. What implementation changed](#12-what-implementation-changed)
- [13. Continuous form — built](#13-continuous-form--built)
- [14. Out of scope: the ImageWriter II's options](#14-out-of-scope-the-imagewriter-iis-options)
- [15. Real software, run locally](#15-real-software-run-locally)
- [16. For a volunteer with a real ImageWriter II](#16-for-a-volunteer-with-a-real-imagewriter-ii)

## 1. Where POM2 was (pre-plan, 2026-08)

Historical inventory — every row below has since shipped (§ 4-§ 9).
From `src/ImageWriter.h/.cpp` (719 + 2141 lines then):

| Area | State |
|---|---|
| Command parser | **Strong.** ESC C/D/F/G/H/I/K/L/R/S/T/U/V/Z/a/g/h/l/s/t/u/'/(/) …, soft switches, user-defined characters, tabs, margins — ported from greg-kennedy/ImageWriter `imagewriter.cpp` (GSport lineage; the original row said AppleWin, which has none) with cited line ranges |
| Colour ribbon | **Strong.** Four-band subtractive model, one byte per page pixel (`yyyxxxxx`: 5 bits ink, 3 bits band) |
| Pacing | **Better than the reference.** Draft/NLQ cps from Apple's published figures, with a catch-up model. *(Corrected: never `emuCycles`-driven — host time as built, § 9; the machine's time since the 2026-11-30 ruling — `ImageWriter::advance` in beam cycles, `PrinterMechanism.h`; DEV § ImageWriter II printer.)* |
| Paper | Fixed `PaperSize` enum (Letter/…); auto-feed DIP modelled with a latch |
| Export | PDF (`ImageWriterPdf`), completed-sheet stack |
| **Glyphs** | **Substitute.** `hgrpaint::kBBFontCp437`, an 8×8 CP437 bitmap font — the header says so plainly |
| **NLQ** | **Pacing only.** `Speed::NLQ` changes cps; the glyph rendered is identical to draft |
| **Proportional** | **Nominal.** `ESC p` selects the pitch but keeps a fixed 7-dot cell — "the font has no per-glyph advance table" |
| International charsets | Remapped into the nearest CP437 glyph |
| Models | ImageWriter II only |
| Screen dump | None |
| Power / online switch | None (there is a power-cycle *reset*, not a switch) |
| Print history | None beyond the in-session sheet stack |
| Printer sound | None |

## 2. The gaps, ranked (pre-plan)

The pre-plan ranking — all six gaps have since shipped (§ 4-§ 9).
Ranked by visible fidelity per unit of work, not by size.

1. **Character ROMs.** Everything POM2 prints as text is drawn with a generic
   bitmap font. This is the difference between "a dot-matrix-ish printout" and
   "an ImageWriter printout", and it is on every single page.
2. **Screen dump.** "Print what is on screen" is a headline period feature
   (Grappler ROM, `PR#1` + Ctrl-I G) and POM2 has no path to it at all.
3. **More heads.** ImageWriter I, Apple DMP (C. Itoh 8510), Epson FX-80. Much
   period software targets the FX-80 specifically.
4. **Paper geometry / power / online.** Small, cheap, and each removes a
   "why does nothing print?" confusion.
5. **Print history.** POM2 exports PDFs but forgets everything between runs.
6. **Printer sound.** Pure delight; POM2 already has the machinery
   (`FloppySoundDevice` + the `emuCycles`-stamped audio bus).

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
fallback stays regardless — it is the graceful degradation for codes no bank
carries, not just an escape hatch.

## 4. Phase A — real character ROMs ✅ SHIPPED

The headline change. Two glyph tiers, from web-a2e's data:

| Bank | Shape | Notes |
|---|---|---|
| Draft | 12 columns × 9 wires (bit 0 = wire 1 … bit 8 = wire 9, so values exceed `0xFF`) | col 11 is the trailing blank spacer |
| NLQ fixed | 16 columns × up to 18 rows | the second head pass is what makes it "letter quality" |
| NLQ proportional | 16 columns + per-glyph advance | this is what makes `ESC p` mean something |
| Locale overrides | 10 code points (`$23 $40 $5B-$5D $60 $7B-$7E`) × 7 locales (UK/FR/DE/IT/SE/ES/DK) | replaces POM2's CP437 approximation |

**Work.**

1. `tools/import_printer_roms.py` — transcode the JS tables to a generated
   C++ header (`src/ImageWriterRom.h`, `constexpr uint16_t[]`). The
   data is a plain `{code: [12 numbers]}` map, so this is a 40-line script.
   Keep the script in-repo: it is the provenance record, and re-running it is
   how a future locale gets added.
2. Teach `ImageWriter` a **glyph source**: draft vs NLQ vs proportional,
   selected by the existing `Speed`/`ESC a`/`ESC p` state that is *already
   parsed and currently ignored for rendering*.
3. Per-glyph advance for proportional mode — the one structural change, since
   the current plotter assumes a fixed 7-dot cell.
4. NLQ as a genuine second pass at half-dot vertical offset, not just slower
   cps.

**Do not remove the CP437 fallback.** It is the graceful degradation for any
code point the ROM tables do not carry, and it keeps the printer working if a
future licensing decision drops the tables.

**Test.** `printer_glyph_test`: render a known string at draft, NLQ and
proportional, and compare the ink raster against a checked-in golden. web-a2e
ships snapshot tests (`tests/js/printer/__snapshots__/`) whose expectations can
seed POM2's goldens — the same trick the project used for the Klaus 6502 suite.

## 5. Phase B — screen dump ✅ SHIPPED

The cheapest big win, because **POM2 already owns both ends**: a framebuffer
(`Apple2Display::pixels()`) and a graphics parser (`ESC G` / `ESC C` / `ESC S`).

web-a2e's design is the one to copy, and its own header states the insight:
the dump must *synthesise the wire format the period software would have sent*
and push it through the printer's real parser, never paint pixels onto the
page directly. One framebuffer scanner (pack 8 vertical pixels into a column
byte) plus a small frozen per-printer protocol descriptor covering the only
four things that actually differ between heads:

| | C. Itoh / ImageWriter / DMP | Epson FX-80 |
|---|---|---|
| Graphics command | `ESC G` | `ESC *` |
| Column count | 4 ASCII digits | 2 binary bytes (nL nH) |
| Top-dot bit | bit 0 (LSB) | bit 7 (MSB) |
| Band line feed | `ESC T 16/144"` | `ESC 3 24/216"` |

**Work.** `src/PrinterScreenDump.h/.cpp` (~250 lines): framebuffer → column
bytes → `imageWriter->queueBytes()`. Threshold + invert options, auto-picking
invert by lit density as web-a2e does. UI: a button in the ImageWriter panel
and a `printer.dumpscreen` command-palette entry.

**Test.** `printer_screen_dump_test`: a synthetic 560×192 buffer with a known
pattern → assert the emitted stream is a well-formed `ESC G` sequence and that
running it back through `ImageWriter` reproduces the pattern. That round trip
is the real assertion — it pins scanner and parser against each other.

## 6. Phase C — more printer models ✅ SHIPPED

POM2's parser **is** the C. Itoh core already, so the family splits cheaply:

- **ImageWriter I** — the same core minus draft/NLQ tiers, colour ribbon and
  selectable form lengths, plus its own 7×8 charset. Mostly a feature-mask and
  a second ROM bank. *~0.5 d once Phase A lands.*
- **Apple DMP** (rebadged C. Itoh 8510) — same core, pica/elite/proportional,
  black only, its own ROM. *~0.5 d.*
- **Epson FX-80** — **a different lineage (ESC/P), and the real work.** Its own
  parser, Roman + Italic faces, international charsets, its own proportional
  handling. web-a2e's `epson-fx80.js` is 35 KB plus 23 KB of ROM. *~3 d.*

### What was actually built, and why not a class hierarchy

The plan called for splitting `ImageWriter` into a `DotMatrixPrinter` base plus
per-model subclasses, mirroring web-a2e's `CItohPrinter` → `ImageWriterII`.
Reading the two model classes settled it differently: `imagewriter-i.js` and
`apple-dmp.js` are almost entirely **overrides that return data** — which ROM
banks exist, whether there is a colour ribbon, which ESC codes have no hardware
behind them, the power-on pitch, the carriage rate. That is capability DATA,
not divergent behaviour.

So POM2 has `IwModelProfile`: one struct, one table of three. Adding a
difference is adding a member; it is not adding a code path. That kept a
2141-line, heavily-tested class intact — the whole 174-test suite stayed green
through the change — where a hierarchy refactor would have touched every
method to gain nothing the table does not give.

**The FX-80 is the case that WOULD justify a base class**, and that is exactly
why it is not in the table: it is a different lineage, not a capability mask.

### A finding worth recording

The ImageWriter I and Apple DMP correspondence banks are **byte-identical to
the ImageWriter II's** — verified against the source data, not inferred.
web-a2e seeds them from the II and falls back to it for anything not yet
transcribed (its own comments say so). POM2 still carries them as separate
banks so a future upstream divergence lands automatically rather than silently
keeping the II's face, and `printer_glyph` explicitly does NOT assert that the
three faces differ, with the reason written down next to it.

What genuinely differs today, and is pinned: power-on pitch (the DMP comes up
at Pica 10 cpi, so the same text is visibly wider), the ESC set each head has
no hardware for, the colour ribbon, and the carriage rate.

### C3 — the Epson FX-80 ✅

Shipped as a **second parser over the same mechanism**. The page, dot plotter,
ribbon, pacing and paper below the command layer are the ones the C. Itoh heads
use; only the byte grammar differs — and it differs enough that sharing a
dispatch is impossible, which the test pins directly: `ESC G` is *graphics* on
the C. Itoh family and *double-strike* on the Epson, so the same four bytes
produce 0 dots on one head and 86 on the other.

Implemented: `ESC @`, the style set (`E/F`, `G/H`, `4/5`, `S/T`, `- n`, `W n`,
`! n` master select), pitch (`M`, `P`, SI/DC2 condensed, SO/DC4 expanded), line
spacing (`0/1/2`, `3 n` at n/216, `A n` at n/72, `J n`, `j n`), form length
(`C n`, `N n`, `O`), `R n` international sets, and graphics — `ESC K/L/Y/Z` and
the generic `ESC * m n1 n2`, with **two binary count bytes and bit 7 as the top
dot**, both the opposite of the C. Itoh spelling.
The FX-80 also prints [nine-wire graphics](audits/sources-research-2026-12-28/decisions.md#fx-80-nine-pin-graphics)
with `ESC ^` at 60 or 120 dpi.

The parser consumes parameters for user-defined characters (`ESC &`, `%`,
`:`) and extra vertical forms channels (`b`, `/`) without rendering them. Tab lists
(`D`, `B`), margins (`l`, `Q`) and graphics-letter reassignment (`?`) were on
this list and are implemented since. That
consumption is the difference between "a missing feature" and "gibberish on the
page".

One trap: `resetPrinter()` has to clear the ESC/P parameter collector as well,
or a reset arriving mid-command leaves the parser expecting parameters and it
eats the start of the next job.

Worth noting: the FX-80 unlocks the FujiNet path too — the FujiNet firmware's
own printer emulation is `epson80` (`lib/device/iwm/printer.cpp`), so a guest
printing through a FujiNet is speaking ESC/P.

## 7. Phase D — paper geometry, power and online ✅ SHIPPED

- **Custom paper in ¼-inch increments**, with *per-model* clamping: web-a2e's
  ImageWriter II bottoms out at a 3.5" tractor (≈4.0" outer) where the DMP and
  IW I stop at 4.5", and its `ESC H` reaches ~69" in 1/144" steps. Replace
  POM2's `PaperSize` enum with a range + presets.
- **Power switch** — off ignores incoming bytes *and preserves the paper*
  (distinct from POM2's existing power-cycle reset, which clears it).
- **Online / offline** — offline stops accepting; this is what the front-panel
  button does and what "select" means to the software.

Each is small, and each removes a class of "nothing is printing" confusion.
*~1 d together.*

## 8. Phase E — print history ✅ SHIPPED

web-a2e persists every completed page (IndexedDB) with metadata (model,
ribbon, form size, timestamp) and can re-preview a past job onto the paper.

Shipped as `printouts/history/` — one PNG per ejected sheet plus an index —
with a "Print history" section in the ImageWriter panel: the stored pages
listed newest first with their printer, ribbon and paper, click a row to put
that sheet back on the canvas, delete one or all.

**The index is NOT JSON**, which the plan asked for. POM2 has no JSON *parser*
— the AI control server only ever writes it — and pulling one in to read a few
dozen index lines would be the tail wagging the dog. It is tab-separated text:
trivial to write, trivial to parse, survives a truncated final line, and a user
can read it in a terminal when something looks wrong.

**Nor is there re-export**, and that is not an omission: the stored page IS a
PNG. Re-exporting it would mean decoding back into the printer's ink+band page
format and out again, which is lossy and pointless when the file is already the
artefact. The panel says where the folder is.

Four things the implementation had to get right, each pinned:

- **The eject counter must be the monotonic one.** `ImageWriter`'s page stack
  is capped at 32 and reused, so an archiver comparing `completedPageCount()`
  between frames silently misses pages that fell off it during a form-feed
  burst. `sheetsEjected()` was exposed for this, and when the archiver cannot
  reach everything it *says so* rather than pretending.
- **Archiving does not depend on a source**: `pumpImageWriter` archives every
  frame, so a job already inside the printer's buffer is kept after its card
  is unplugged.
- **The filename counter resumes across sessions**, or a reload would clobber
  an existing page's PNG and the history would show two rows of one image.
- **The index is written to a temp file and renamed.** A crash mid-write then
  leaves the previous index intact instead of a truncated one, and a foreign
  or unrecognised index yields an EMPTY history rather than rows pointing at
  files whose meaning POM2 cannot vouch for.

## 9. Phase F — printer sound ✅ SHIPPED

**Two things in this section were wrong, and implementing it is what showed
that.**

*Wrong 1: `emuCycles`.* The floppy needs an emulated-cycle stamp because the
GUEST drives the stepper directly, so disk turbo collapses the wall-clock gaps.
The printer is not like that: `ImageWriter` consumes its queue on its OWN
wall-clock pacing (`tick(double dt)`, at the head's cps), so the guest can fire
a job in at any speed and the head still moves at 180 cps. The events are
already in real time when they are emitted, and stamping them would add
nothing. `PrinterSoundSink` says so where someone would otherwise wonder.
*(Superseded 2026-11-30: the owner ruled that the printer follows the
machine's time like every peripheral — the head, and so its grains, k times
faster under the speed menu and stopped on pause; DEV § Printer sound. Built
the same day: `ImageWriter::advance` in beam cycles, driven from the CPU's
slices by `PrinterMechanism`, the sound device rendering at the host rate
over k.)*

*Wrong 2: `FloppySoundDevice` as the model.* The floppy plays MAME's WAV set.
The plan assumed there was no equivalent free ImageWriter sample set — and,
checked rather than assumed, **web-a2e ships no audio assets at all**; its
`printer-sound.js` synthesises. So this is synthesis, ported from that model.
*Corrected 2026-11-05:* a free set does exist — Scott Lawrence's recordings of
a real ImageWriter II (`github.com/BleuLlama/ImageWriterIISimulator`,
`Sounds/`, **Creative Commons Attribution** (its README names no version): carriage loops per print quality, line feeds, page
feeds, paper tear, power-up). *Built since:* that bank ships in `roms/printer_samples/` beside the
synthesiser and is the default when present (setting `printer_sound_recorded`).

**The model.** A dot-matrix impact is a short broadband NOISE click, not a tone
(head energy near ~900-1000 Hz with a skirt to ~5 kHz, no clean fundamental:
web-a2e's figure, [F] — the Backes et al. paper it cites measured an Epson and
puts its features above 20 kHz) —
using an oscillator is what makes a printer emulation "sing" instead of clack.
One GRAIN per printed character (11 ms) or line feed (40 ms), bandpassed noise
with a wide Q, **spaced along the audio timeline** rather than all starting at
the instant the event arrived. That spacing is the whole trick: at print rate
the grains overlap into the continuous buzz, while a lone character is one
tick, so print density drives the texture for free.

**Adapting a Web Audio design to a pull mixer.** The reference schedules on an
`AudioContext` timeline; POM2's mixer pulls a mono float buffer, so the
timeline becomes an audio FRAME COUNTER the audio thread advances and the CPU
thread reads when it stamps a grain — the arrangement `FloppySoundDevice`
already documents for its step cadence.

**The load-bearing detail** is the cap on how far ahead the scheduling cursor
may run (0.2 s). A full-black screen dump is tens of thousands of strikes in
one UI frame; scheduled naively at 5 ms apart that is *100 seconds* of buzz
still playing long after the page is done. With the cap the burst simply
THINS. The test fires 20 000 strikes and asserts the noise is over in under
100 buffers (~0.58 s) rather than 17 000.

Pinned by `printer_sound`, which has no ears and therefore asserts structure:
the cap, that dense print sustains where one character ticks, that pin count
scales level, that power-off is immediate and buffers nothing, and that a
sample-rate change drops grains built for the old rate.

## 10. What NOT to take from web-a2e

- **Its rendering of dots.** POM2's `fillDots` (dots painted as the page-pixel
  interval they cover) is deliberately *better* than the reference's scaling
  heuristic — adjacent dots abut exactly at any page DPI, so graphics dumps
  have no seams. Keep it.
- **Its pacing.** POM2's is `emuCycles`-driven and tied to the emulated clock;
  a browser emulator's is not. Keep POM2's. *(As built, 2026-10-06: the head
  paces itself on host time, `ImageWriter::tick(double dt)` at the model's
  cps — see § 9 "Wrong 1". Ruled and built 2026-11-30: the head runs on
  the machine's time — k times faster under the speed menu, stopped on
  pause, untouched by an accelerator: `ImageWriter::advance(cycles)` driven
  by `PrinterMechanism` from the CPU's slices; DEV § Clock & threading, the
  host-pacing law.)*
- **The agent/tool layer** (`printer-tools.js`) — POM2's equivalent is the AI
  control API, and the commands should be added there, in POM2's own idiom,
  not ported.
- **`printer-window.js`** (144 KB) — that is web-a2e's whole UI. POM2 has
  `ImageWriter_ImGui`; take the *feature list*, not the code.

## 11. Effort and ordering

| Phase | Deliverable | Estimate |
|---|---|---|
| A | Character ROMs: import script, draft + NLQ + proportional banks, locales, glyph test ✅ | 3.5 d |
| B | Screen dump + round-trip test ✅ | 1 d |
| D | Paper geometry, power, online ✅ | 1 d |
| C1 | ~~`DotMatrixPrinter` base extraction~~ → `IwModelProfile` table ✅ | 0.5 d (was 1.5) |
| C2 | ImageWriter I + Apple DMP ✅ | 1 d |
| C3 | Epson FX-80 (own ESC/P parser + ROM) ✅ | 3 d |
| E | Print history ✅ | 1.5 d |
| F | Printer sound ✅ | 1 d |
| | **Total** | **~13.5 d** |

**Ordering rationale.** A first: it improves *every* page POM2 already prints,
and it is independent of everything else. B next because it is a day's work
for a headline feature and it exercises the graphics parser hard. D is cheap
and removes user confusion. Only then C, whose first step is a refactor that
must land in one piece. E and F are polish and can slip.

**A good stopping point is after B+D** (~5.5 d): at that point POM2 prints
authentic ImageWriter text, can dump the screen, and behaves like a printer
with a power switch. C onwards is about *breadth of models*, which matters
much less if the user only ever prints from Apple software targeting the
ImageWriter.


---

## 12. What implementation changed

**The provenance question was NOT settled by me.** The ROM tables are in the
tree with their source stated in `src/ImageWriterRom.h`, in
`tools/import_printer_roms.py` and in `docs/lle_vs_hle.md`. If the answer is
"no", deleting the generated header and the `IwRomBank` selector restores the
old behaviour — the CP437 fallback was kept precisely so that stays a one-file
revert.

**Two generator bugs worth remembering**, both of which produced code that
compiled clean and printed wrong:

1. **A backslash at the end of a `//` comment continues it onto the next
   line.** The importer annotates each row with the character it draws, and
   `$5C` is `\`. That swallowed the following row, so every bank held 94
   initialisers for a 95-element array — no diagnostic, because the array is
   fixed-size and the tail simply zero-fills. The symptom was one blank glyph
   (`~`) per bank, three layers away from the cause.
2. **Comment text is not brace-free.** The first attempt walked braces to find
   the object body, and the row comments `// {` and `// }` were counted. Fixed
   by stripping comments first.

**`MAX_COLS` is 20, not 18.** The correspondence proportional bank reaches 19
columns (`$5B`). The plan's table said "16 columns" for NLQ, which is true of
the *fixed* bank only.

**One existing test asserted the old bug.** `imagewriter_smoke`'s `ESC 1..6`
case pinned a proportional advance of `0.1 + 3/120`, i.e. the fixed cell that
proportional mode was wrongly using. It now measures the baseline advance and
asserts `ESC 3` *added* 3/120" to it — which is what that test's own comment
always said it was about, and it no longer pins font data.

**Power off does not clear the sheet.** POM2 already had `powerCycle()`, which
resets everything and wipes the paper. The front-panel switch is a different
thing and had to be, or "power off" would lose the user's page — so it gates
the input path and touches nothing else.

**The screen dump is a palette command, not a menu item.** POM2 exposes
`saveScreenshot` the same way (F9 / palette / toolbar), so `printer.dumpscreen`
follows that rather than inventing a menu.

Not done from the phases marked shipped (rechecked 2026-10-06): per-model
paper ranges (eleven `IwModel` values exist now in `ImageWriter.h`, but
the paper range is still one set of class constants,
`ImageWriter::kMin/kMaxPaperWidthIn` / `…LengthIn`,
shared by all of them), and the `printerSetup`-style AI control commands —
the AI control API has since grown the card-side `/printer-port`,
`/slot-log` and `/printer/spool` ([printer-detection § 12](printer-detection.md#12-pom2s-controls-cli-http-library)),
but still nothing that selects the printer model, ribbon or paper.

**Audited against Apple's documents (2026-12-09).** Command by command against
the *ImageWriter II Technical Reference* (archive.org
`AppleImageWriterIITechnicalReferenceManual`, page images read where it
mattered) and the *Owner's Manual* Table C-1. Fixed and pinned by
`imagewriter_techref`: `ESC D` / `ESC Z` read their pattern bytes 8-bit (A-8,
Table 5-15); `ESC c` moves no paper (Table A-2); A-5 / A-7 come up closed and
A-7 open is honoured; `ESC -` / `ESC +` no longer open switch B-6; the face
substitutions (draft → correspondence under bold, double width, half-height,
scripts, proportional; NLQ → correspondence under half-height and scripts);
the 144-dpi half-height / script cell; double-width and bold bit images;
MouseText (`ESC &` and $C0-$DF); the carriage rate quoted at 10 cpi and paper
at 4 in/s. Then, the same day: the serial cable's way back (DTR at 30/100
bytes free, XON/XOFF at 266/337, the `ESC ?` answer, through the SSC and the
//c printer port — `imagewriter_serial`); the print rate of the face that
fires, half in bold; the Print Quality and Line Feed buttons; the DIP
switches, read at power-on; CTRL-X and DC1/DC3 with A-5; the self-test and the
hex dump. The continuous form, missing then, was built the same day (§ 13);
the options stay out of scope (§ 14). A user-side review of the two passes the same night
fixed what a person printing meets: the guest's switch A-8 obeyed only once
the user has set the line-feed switch (Auto keeps deciding), the panel's
always-visible status line (off, Error light, deselected, the Apple II
waiting, a printed sheet on the platen), the old "NLQ" speed migrated, the
handshake checkbox for every card that has one, and the printer port given
back after the ADTPro server. `imagewriter_soak` is the stability check.

## 13. Continuous form — built

*(Designed 2026-12-09, built the same day: `src/ImageWriter_Paper.cpp`; the
mechanics in DEV § ImageWriter, "The paper apart from the form".)*

**What was wrong.** A page was a sheet raster of the host paper's length and
the top of form was that sheet's top edge: `ESC v` ([B] TR Table 5-9 p. 69)
was parsed and dropped; `ESC H nnnn` ([B] TR Table 5-3 p. 61, 0001-9999 in
1/144 in) was clamped to 1 in ... the sheet, each form a whole sheet raster;
reverse feeding stopped at the top of the current sheet; the perforation skip
was measured from the sheet's top; and the FORM FEED button worked while
selected.

**The model, as built.** The PAPER is separate from the FORM.

1. *Paper*: sheets of the host paper's length, perforation to perforation —
   what the tray shows, the PDF holds and the history archives
   (`ImageWriter::Page`, unchanged). Fanfold (default) or cut sheets
   (`imagewriter_paper_kind`), endless or a finite stack
   (`imagewriter_paper_stack`).
2. *Form*: the guest's TOF, an absolute position on the strip
   (`formTopAbs_`), set by `ESC v` and at power-on to the head (Table A-1),
   unchanged by `ESC c` (Table A-2); its length is `ESC H`, DIP SW1-4 or the
   paper. A form feed moves the paper to the next TOF; a sheet leaves the
   platen when the paper moves past its bottom perforation.
3. *Head*: `curY_` relative to the TOF (every parser unchanged), the sheet
   under it at `sheetTopAbs_`. Fanfold keeps the sheet above attached
   (`prev_`) until the head is an inch onto the next ([F] `kAttachedIn`:
   the head-to-tractor distance is not in the manual; settled by measuring a
   reverse feed across a perforation on a real ImageWriter II).

**Why the old failures cannot come back.** "`ESC H 0000` set a zero-length
page so every line feed ejected — a real job rolled the whole 32-page stack
away in blanks": sheets are cut by the PAPER's length only, so no form
length, however small, can eject a sheet; `ESC H 0000` is outside the TR's
range and is ignored; a form feed with a 1/144-in form moves the paper
1/144 in. "`ESC L 999` put the left margin 83 in out": unchanged, margins
are not part of this. Both pinned (`imagewriter_paper`, `imagewriter_smoke`
`testCommandBoundsAndTabs`).

**What came with it.** The front-panel FORM FEED acts only deselected
([B] Owner's Manual p. 42) and feeds to the next TOF; the host's **Tear off**
("not on the printer") is what quit and the history use. The paper-out
sensor ([B] TR p. 74; `ESC O` off, `ESC o` on, Table 5-13): the Error light,
the printer deselected, the input buffer held and the guest held by DTR /
BUSY, *Load paper* and Select resume, Select alone prints one line ([B]
Owner's Manual p. 42). `ESC >` / `ESC <` (TR pp. 63-64) cost a return pass
on every line or none. The panel draws the tops of form and the print line
on the sheets in the printer.

**Tests.** `imagewriter_paper` (labels: eleven forms per Letter sheet; `ESC H
0000` / `0001`; `ESC v`; TOF at power-on and `ESC c`; a 20-in form; a reverse
feed onto the sheet above; a line across a perforation on both sheets; cut
sheets and paper out; Select's one line; `ESC O`; the FORM FEED button;
`ESC >`), and the paper job of `imagewriter_soak` on three kinds of paper
through the Grappler+ and the SSC. The cases pinned before still pass
(`printer_paper_tray`, `printer_history`, `imagewriter_pdf`).

**What remains.** (1) The round dot is built (DEV § ImageWriter, "Round
dots"). (2) Backspace under a proportional pitch by the width of the
character that follows ([C] lead only). (3) The [F]s that need the iron —
`kAttachedIn`, where a hand-loaded sheet's first line falls, what a full
buffer does with more bytes when no handshake holds the computer, a real
self-test printout, the over-long graphics line: § 16 is the page that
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

Nothing wrong was found in the printer. One false alarm worth recording: a
`CATALOG` "hung" in the harness because DOS pauses a listing on a key press,
and the harness typed its next command during it.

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

