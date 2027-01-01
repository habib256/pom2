# ImageWriter printer: where it sits and who feeds it

How do bytes get from a card to the paper, and which printer page answers what?

Files: `src/ImageWriter.h/.cpp`, `ImageWriter_*.cpp`, `PrinterMechanism.*`, `PrinterCoordinator.*`, `PrinterFeedCursor.h`, `ImageWriterPdf.*`, `MainWindow_ImageWriter.cpp`, `MainWindow_Printer.cpp`, `imagewriter/ImageWriter_ImGui.*`

| Page | For |
|---|---|
| [commands](printer-imagewriter-commands.md) | C. Itoh escapes, tabs, VFU, CTRL-X, DC1/DC3, custom characters, deviations from the port |
| [line feed](printer-imagewriter-line-feed.md) | LF after CR, switch A-8, who obeys the guest |
| [fonts and dots](printer-imagewriter-fonts-dots.md) | Character ROMs, MouseText, colour raster, graphics, round dots |
| [models](printer-imagewriter-models.md) | The eleven heads: C. Itoh variants, Epson, Diablo, PostScript |
| [paper](printer-imagewriter-paper.md) | Sheet, form, fanfold, cut sheets, paper out, tray |
| [pacing](printer-imagewriter-pacing.md) | Speed, machine time, backlog, BUSY |
| [serial](printer-imagewriter-serial.md) | DTR, XON/XOFF, `ESC ?`, SSC tap, //c port |
| [panel](printer-imagewriter-panel.md) | Buttons, DIP switches, self-test, hex dump, status line |

Design notes and remaining phases: [printer_plan.md](../printer_plan.md),
[printer_plan_2.md](../printer_plan_2.md).

## Card, cable, printer

`ImageWriter` is the **printer**, not an interface card: it never appears in
the slot catalog. The plugged card (`PrinterCard`, `GrapplerCard`, or the
`CentronicsPrinter` behind a `grappler1` / `pic`) spools bytes. The printer's
mechanism (`PrinterMechanism.h`, a `MachineTimeDevice`) takes them through
`drainSpoolFrom(consumed, out)` on the CPU thread, in the machine's time.
`ImageWriter_ImGui` shows the page under the mechanism's lock. The UI's
per-frame `MainWindow::pumpImageWriter()` only archives ejected sheets, writes
the trace and hands the LaserWriter's PostScript to its interpreter.

## Six possible feeds, one printer

`PrinterCoordinator::drainLocked` arbitrates, on the CPU thread at each
mechanism advance (`drainImageWriter` only takes the lock). Highest rank first:

1. `PrinterCard`
2. `GrapplerCard`
3. `grappler1` / `pic` (`SourceKind::Parallel`)
4. the FujiNet printer unit
5. CCS 7710 (`SourceKind::Serial6850`)
6. the SSC tap ([serial](printer-imagewriter-serial.md#super-serial-card-feed))

The coordinator keeps ONE drain cursor; the handover is `printerFeedCursor()`
(`PrinterFeedCursor.h`, header-only and dependency-free so it can be pinned
without an ImGui context).

- **A changed source re-seats the cursor at the new source's current total,
  never at 0.** The SSC tap's spool outlives its source status (nothing clears
  it), so 0 would reprint the whole session after one frame with "Feed
  ImageWriter printer" unticked; on a //c, unticking slot 1 would print slot 2's
  whole modem transcript.
- Bytes spooled while a card is *not* the source never print: the cable was out.
- Slot Config lets a `PrinterCard` and a `Grappler+` coexist (different catalog
  keys, so its duplicate check does not object). The loser feeds nothing, so the
  panel's source line names it.

Pinned by `testSpoolSeam` (`imagewriter_smoke`).

## Origin and authority

Ported from greg-kennedy/ImageWriter ([D] `imagewriter.cpp`, the GSport / KEGS /
DOSBox lineage by Christopher G. Mason), itself written against Apple's
*ImageWriter II Technical Reference Manual* (ISBN 0-201-17766-8, "TR" in these
pages) and *ImageWriter LQ Reference Manual* (ISBN 0-201-17751-X). Command
dispatch, the soft-switch model, the density tables and the colour encoding are
line-for-line ports, with the reference's line ranges cited in the code. Where
the port and Apple's manual disagree, the manual ([B]) wins:
[deviations](printer-imagewriter-commands.md#deviations-from-the-port).

## Traps

- **Slot 3 on a //e is a trap**, on real hardware too: the internal 80-column
  firmware keeps `OURCH`/`OURCV` in the slot-3 screen holes (`$0578+3`,
  `$05F8+3`, …), where printer firmware keeps its column and line counters. A
  Grappler+ there reads the cursor position as its line width and emits `CR LF`
  after every character, plus a perforation skip every few. Slot Config warns;
  slots 1/2/4/5/7 print correctly (verified against the real 4 KB dump on both
  `apple2p.rom` and `apple2e.rom`).
- **Rewind and paper (accepted design).** The printer chain (card spools,
  `ImageWriter::pending_`, the paper stack) is outside `MachineSnapshot`: paper
  does not travel back in time. Rewinding across a print and replaying re-runs
  the guest's print code against the parser state the first pass left (a rewind
  mid-`ESC G` makes replayed text land as dot columns). Such a printout is
  best-effort; the panel's **Reset printer** re-arms a clean parser. A printout
  is irreversible, so it drops the rewind ring ([conventions](../conventions.md)).
- Nothing of the printer or its paper is in a session
  ([session-format.md](../session-format.md)).
- Headless hosts install no mechanism: no paper, no BUSY.

## Trace log

A printout that comes out as noise is a protocol disagreement, visible only in
the decoded byte stream. `startTrace(path)` writes an interleaved hex dump
(`RX`), completed escape sequences with their parameters (`CMD`), bit-image
setup (`GFX`), page ejects (`PAGE`) and host events (`HOST`: queue depth, BUSY
and DTR transitions, dropped input). Enable it from *Printer settings → Log the
printer stream to a file* (→ the per-user printouts directory), or set
`POM2_TRACE_PRINTER=1` (or `=<path>`) before launch to catch a printout that
happens during boot.

## PDF export

"Save PDF" (`ImageWriterPdf.h/.cpp`) writes every completed sheet, plus the
sheet on the platen if printed on, as one multi-page PDF. Each sheet embeds as
an 8-bit `/Indexed /DeviceRGB` image (the raster already is that), compressed
with `/FlateDecode` through stb's `stbi_zlib_compress` (a zlib stream is what
FlateDecode consumes), so there is no new dependency. `Page::dpi` records each
sheet's density at eject time, so `/MediaBox` stays at true physical size when
the host changes the printer DPI mid-session.

LaserWriter PostScript goes to a host Ghostscript.
`findPostScriptInterpreter` relies on `ChildProcess::findOnPath`, which on macOS
accepts a directory writable only by the `admin` (gid 80) or `wheel` (gid 0)
group, because Homebrew's `/opt/homebrew/bin` is group-writable by `admin`; any
other group, and the world bit, are refused.

## Tests

| Test | Pins |
|---|---|
| `imagewriter_smoke` | Paper geometry, glyph ink and bit-7 strip, CR/LF and `ESC A/B` spacing, `ESC K` bands, subtractive overprint and palette, `ESC G`/`ESC C` bit images, `ESC R` framing and the byte odometer, form feed and page cap, RGBA export, the `PrinterCard::drainSpoolFrom` streaming/resync seam, mechanism pacing (draft/NLQ rates, `flushPending`, power-cycle drops the buffer) |
| `imagewriter_techref` | The Technical Reference behaviours (Table A-2, CTRL-X, DC1/DC3, switches) |
| `imagewriter_escape` | Epson and Diablo commands, form limits |
| `imagewriter_residue` | ImageWriter I against its ROM |
| `imagewriter_paper` | Paper against form, cut sheets, paper out, round dots |
| `imagewriter_serial` | DTR, XON/XOFF, `ESC ?`, the handshake checkbox, guest A-8 |
| `imagewriter_soak` | A whole job, below |
| `imagewriter_pdf` | PDF serialiser: xref byte accounting, per-sheet MediaBox, Flate round trip |
| `imagewriter_ui_probe` | Renders every panel state at 760 and 460 pixels wide |
| `printer_paper_tray`, `printer_glyph`, `printer_screen_dump` | Tray rules, glyph banks, screen-dump round trip |
| `grappler_card_smoke` | BUSY → ACK handshake, MAME register/bank parity (docs/dev/card-grappler.md § Grappler+ (Orange Micro)) |
| `ssc_acia_smoke` | The printer tap and the PR#/IN# ACIA init |
| `iic_printer_port` | The //c route end to end ([serial](printer-imagewriter-serial.md#an-armed-tap-is-a-device-on-the-pins)) |
| `pacing_invisible`, `host_pacing_law` | Handshake at every host speed; associativity |

**Soak** (`imagewriter_soak`): one generated job of 30 pages (1020 numbered
lines, ~48 KB, every command class) straight in, through a Grappler+ and an SSC
at instant speed; a 4-page one at real speed in machine time straight in (slices
x1 / x8), through an SSC and a //c port with DTR and a Grappler+ with ACK (a
simulated guest polling the card), x1 = x8. It reads the printout back through
`ImageWriter::setGlyphTap` (a CTRL-X removes the cancelled line's records too;
the tap records the sheet a glyph lands on and its Y there) and asserts every
numbered line once and in order, nothing cancelled or DC3-dropped printed, one
sheet per form feed, the bytes received, the Table A-2 state after the closing
`ESC c`, and equal pages and finishing cycle at x1 and x8. Its paper job runs
labels, `ESC v`, reverse feeds across perforations, a 20-inch form and
`ESC H 0000` on endless fanfold, a two-sheet stack and cut sheets, through the
Grappler+ and the SSC with DTR. Its direct paths and `imagewriter_techref` ran
clean under ASan + UBSan in a scratch build (2026-12-09); the card paths need the
whole core and were not sanitized.
