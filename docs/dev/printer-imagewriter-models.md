# ImageWriter: the eleven heads

What differs from one printer model to the next, and which parser does each use?

Files: `src/ImageWriter.cpp` (`kModels`), `ImageWriter_CItoh.cpp`, `ImageWriter_EscP.cpp`, `ImageWriter_Diablo.cpp`

`IwModelProfile` has a row per `IwModel`; `setModel()` power-cycles into one.
`IwModelProfile::lineage` (`IwLineage`) picks the parser, over the same page, dot
plotter, ribbon, pacing and paper.

| Lineage | Heads |
|---|---|
| C. Itoh | ImageWriter II, ImageWriter I, Apple DMP, C. Itoh Prowriter 8510A, NEC PC-8023A |
| ESC/P | Epson FX-80, MX-80 Type II, MX-80 with Graftrax, RX-80 |
| Diablo | The LaserWriter's Diablo 630 mode |
| PostScript | The LaserWriter's PostScript mode, delegated to Ghostscript ([printer_plan_2.md](../printer_plan_2.md)) |

## C. Itoh heads

They share the 8510 command set (the II is a backward-compatible superset), so what
varies is DATA, not code paths: which ROM banks exist, whether there is a four-band
colour ribbon, which ESC codes the head has no hardware for, the power-on pitch (the
DMP comes up at Pica 10 cpi, the two ImageWriters at Elite 12) and the carriage rate.
Commands: [commands](printer-imagewriter-commands.md).

**Power-on switches** ([B] sources in `olderHeadSwitches`). A full line feeds the
paper on the ImageWriter I, the DMP, the 8510A and the NEC, and overprints on the
ImageWriter II. The 8510A and the NEC hear DC1 / DC3; the NEC has a slashed zero.
[F] The DMP's 1982 reference card marks no feed as its default, against the Grappler+
manual and its own 1983 manual; settled by 90 characters without a CR on a DMP as
shipped. The NEC ships with "CR only" (SW1-7 open); POM2 sets it as the Grappler+
manual asks.

**The ImageWriter I against its own ROM** ([C] 8510B-APL.bin, SHA-1 1602786a; not in
the repository):

- Graphics past the edge continue on the next line; DEL is dropped.
- `ESC L` moves the head either way on an empty line and not at all on another.
- A faulty `ESC (` or `ESC )` list clears every tab.
- `ESC R` with a control code does nothing.
- A refused `GS` load still sets the top of form.
- Its proportional widths are the ROM's.

Known and left: a bad digit in a count reads as 0 instead of ending the command,
`ESC s` before `ESC p` is lost, a second BOF or an empty line in a `GS` load refuses
it, two backspaces step back twice. Pinned by `imagewriter_residue`.

## Epson heads (ESC/P)

A different lineage, not another C. Itoh data variation: a SECOND PARSER
(`processEpsonChar` / `execEpsonEscape`). The grammars collide outright: `ESC G` is
graphics on C. Itoh and double-strike on ESC/P, `ESC A` is 1/6 in spacing on one and
n/72 in on the other. The test asserts that collision directly.

Sources are [B], page images cited in `ImageWriter_EscP.cpp` / `ImageWriter_Diablo.cpp`.

**Graphics** take two binary count bytes and **bit 7 as the top dot**, both the
opposite of C. Itoh (`bitGraph_.msbTop`). Backwards, every image is mirrored in
8-pixel stripes and still looks like a picture, so a round trip pins it, not the eye.

- The [FX-80 nine-wire mode](../audits/sources-research-2026-12-28/decisions.md#fx-80-nine-pin-graphics)
  takes two bytes per column; D7 of the second drives wire nine. The RX-80 and MX
  profiles skip the body.
- `ESC K` / `ESC L` take n2 modulo 8 on the MX and the RX, not on the FX.
- `ESC ?` reassigns K / L / Y / Z. FX graphics run at 16, 12 or 8 in/s by density, and
  Emphasized, Double-Strike and Proportional text at half speed.
- [B] [FX-80 Fig. 13-1 and ESC/P R-67–68](../audits/sources-research-2026-12-28/decisions.md#epson-consecutive-dots)
  restrict modes 2 and 3: a pin that fired skips the next column, even if requested
  again. Mode 1 allows consecutive strikes at the same horizontal resolution as
  mode 2. Both raster and sound use the fired pins.

**Parser rules**

- Commands POM2 does not implement (user-defined characters, VFU channels 1-7) are
  CONSUMED WITH THEIR PARAMETERS: the difference between a missing feature and
  gibberish on the page.
- `resetPrinter()` clears the ESC/P collector, or a reset mid-command leaves the
  parser eating the start of the next job.
- `headLacks` lists what each Epson head refuses. The bare MX-80 is the **Type II**
  (`ESC K` and `ESC L`), the closest documented model.

**Commands**

- `ESC @` moves no paper: the head's line becomes the top of form
  (`resetPrinter(keepPaper)`). `ESC C` sets the top of form there too, and `ESC j`
  can go above it.
- `ESC !` is Elite, Compressed, Emphasized, Double-Strike and Expanded only. Bits 2,
  64 and 128 are unused; italic, underline and scripts stay.
- Elite masks Proportional, which masks Emphasized, which masks Compressed. `style_`
  keeps what was asked, `effectiveStyle()` is what prints.
- `ESC p n` engages proportional (`kEscPProportional`).
- A script is always printed in Double-Strike. On the MX with Graftrax-Plus `ESC H`
  ends it, `ESC T` leaves Double-Strike on, any n but 0 is a subscript, and Expanded
  or Emphasized masks it.
- `ESC A` starts again at n = 128.
- `ESC l` and `ESC Q` set the margins, in columns of the current pitch, and reset the
  tab stops.
- `ESC R n` (charset) runs the C. Itoh `updateSwitch()` but keeps the margins: an
  FX-80 spells skip-over-perforation `ESC N` / `ESC O`, not switch B-3.

**Codes 160-254 are italics** on the FX-80, the RX-80 and the Graftrax-Plus ([B] their
manuals), if the card sends bit 7. Applesoft sets it on every character, and a listing
still came out upright as shipped: the Grappler+ and the 1981 Grappler clear it in
firmware until `CTRL-I H` ([C]); on Apple's Parallel Interface Card the MX-80's pin
"may require grounding", and Epson's own card has a jumper grounding D8 ([B]). So
`FeedBatch::eighthBit` is true for the two Grapplers with their ROM only (POM2's
stand-in ROM does not clear bit 7). [F] A serial card or FujiNet into an Epson stays
masked.

`ESC >` / `ESC =` / `ESC #` force bit 7 on, off, or as sent on the FX and
Graftrax-Plus, including binary parameters, column counts and graphics bytes ([B]
[Epson manuals](../audits/sources-research-2026-12-28/supplement.md#epson-eighth-bit)).
With `ESC >` active the FX recognises escape codes; on Graftrax-Plus `ESC D` and
`ESC K` are invalid. [F] POM2 ignores these commands until recovery can be checked on
a printer. Pinned by `imagewriter_escape`, `parallel_cards`, `grappler_printer_state`.

**Not modelled**: `CAN`, `DEL` and the Type II's `BS` (it deletes the character before
it, [B] its manual p. 66), which edit a line buffer this head has not.

## Diablo 630

The LaserWriter's subset (*Apple LaserWriter Reference*, 1988, Table 3-5 p. 67):
`ESC W` strikes twice 1/120" apart, `ESC .` takes no parameter, `ESC CR P` /
`ESC SUB I` move no paper (as `ESC @` above). `ESC =` and `ESC M` are in that table
and are not decoded.

Epson and Diablo behaviour is pinned by `imagewriter_escape`, `imagewriter_smoke`
and `printer_screen_dump`.
