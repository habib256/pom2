# ImageWriter: C. Itoh command set

What does each escape or control code do on the ImageWriter family, and on what evidence?

Files: `src/ImageWriter.cpp`, `ImageWriter_CItoh.cpp`, `ImageWriter_LineBuffer.cpp`, `ImageWriter_CustomChars.cpp`

TR = *ImageWriter II Technical Reference*. "The ROM" = [C] a uPD7810 listing of a
32 KB ImageWriter II ROM, github.com/RealDeuce/iw2analysis @ d05862c0, read by a
third party. Epson and Diablo: [models](printer-imagewriter-models.md). LF after
CR: [line feed](printer-imagewriter-line-feed.md).

## Parsing rules

- An unknown `ESC x` is dropped with its letter, a control byte included ([B]
  TR p. 6, page image; [C] the ROM: the default handler is a bare RET).
- **A command the head lacks goes away with its ESC, and nothing more**: what
  follows prints, so `ESC K 2` leaves a 2 on an ImageWriter I or a DMP. [B] DMP
  manual p. 34 (page image), the ImageWriter manual and TR p. 6, in the same
  words; [C] the II's ROM returns at once (`$368B`).
- **Bit 7** is stripped by soft switch B-6, which is what makes Apple II `COUT`
  output (bit 7 always set) print as plain ASCII. It is **never** masked inside a
  bit image, where it is pin 8, nor in the `ESC D` / `ESC Z` pattern bytes.
- `ESC V` / `ESC U` raise `msb_` so their pattern byte survives parameter
  collection; `armRepeat` / `printRepeatUnit` then restore what switch B-6 asks
  for, not a constant 0, which would re-arm the 7-bit mask under a high-ASCII or
  MouseText driver. Pinned in `imagewriter_smoke`.

## Positions, tabs and spacing

[B] TR for the tab, margin, `US n`, perforation-skip, `ESC s`, `ESC 1`-`6` and `ESC v`
rows: the manual overrules the port on each.

| Code | Behaviour |
|---|---|
| Tab stops | Numbered from the **left margin**, starting at 1; HT goes to the nearest stop (VT: [vertical format unit](#vertical-format-unit)) |
| Margins | Numbered from the **paper edge**, starting at 0 ("a margin setting of 5 starts each line at the same position as a tab setting of 6") |
| `ESC L` | Left margin. A margin off the sheet is a garbled parameter: back to column 000 |
| `ESC (` *nnn*`,` | Keeps following its chain once the 32-stop rack is full, rather than printing the remaining stops as text |
| `ESC 1`..`ESC 6` (the TR's "ESC m", m = 1-6, p. 48) | *Insert* that many dot spaces once, at the point they sit, in the pitch's own dot, under a proportional pitch only; no persistent pad, not an absolute head position |
| `ESC s n` | Proportional intercharacter spacing in the pitch's own dot (144 dpi pica-proportional, 160 elite-proportional) |
| `US n`, bit 4 set | Feeds 1-15 blank lines; the count follows `US` *directly* (`n` = `'1'`…`'9'`, `':'`…`'?'`) |
| `ESC H` | Form length, `0001`-`9999` /144 in; `0000` is outside the TR's range and ignored |
| `ESC v` | Top of form = current position ([paper](printer-imagewriter-paper.md)) |
| `ESC >` / `ESC <` | Unidirectional / bidirectional printing ([pacing](printer-imagewriter-pacing.md)) |
| `ESC R nnn c` | Repeats a character; a space stays a space |
| `ESC a n` | Font: 0 correspondence, 1 draft, 2 NLQ (Table 4-1). The letter `ESC m` = `ESC a 0`, `ESC M` = `ESC a 2` ([B] TR Table 4-1 p. 39) |
| `ESC c` | Initialise (Table A-2); keeps the sheet and moves no paper, below |

**Perforation skip** is switch **B-3**, `ESC Z` enabling and `ESC D` disabling
it, **half an inch** top and bottom. Switch A bit 4 is A-5, *soft-select
response*, not this: a driver restating a default with `ESC D CTRL-P CTRL-@`
must not touch the perforation skip.

**The carriage stops at the right margin, in graphics too.** A graphics column
starting at or past `rightMargin_` is discarded, the head parks against the stop
and `byteCost` charges nothing for a carriage that is not moving; otherwise
`ESC V 9060 <col>` at 80 dpi parks the head 113 inches out on an 8.5-inch page
and costs 22 emulated seconds of BUSY printing nothing. The text advance wraps on
`rightMargin_`; `ESC F` / `ESC '` refuse to cross it. `rightMargin_` is only ever
the paper width, so the ink is what the raster clip would leave; an over-long run
must produce the byte-identical page of an exactly fitting one
(`imagewriter_smoke`). On the II the evidence is [F], both readings in
`printBitGraph`: the TR's "a carriage return is always executed automatically"
when text or graphics fill a line (pp. 63, 79) against the ROM's apparent
discard. The ImageWriter I's ROM continues on the next line of its 8 inches.

## Bit images

`ESC G/S/g nnnn`: 8-pin columns, 72-160 dpi. `ESC C nnnn`: 24-pin LQ columns over
3 bytes, 216 dpi vertical. `ESC V` / `ESC U`: the repeat-column forms. Double
width prints two columns a byte and bold widens each dot, set before the graphics
command ([B] TR p. 107).

## Deviations from the port

Line numbers are the reference's `imagewriter.cpp`. The first two are cosmetic;
the others are reference bugs that put visibly wrong ink on paper, checked against
the TR and pinned by `testCommandBoundsAndTabs`.

- `resetPrinter()` leaves bold off. The reference sets `STYLE_BOLD` (`:289`) to
  fatten a thin TrueType face; on a dot-matrix cell that smears.
- `spacesToZeros` normalises only the *digit* positions of a parameter string, so
  `ESC R nnn ' '` repeats a space instead of printing zeros.
- HT/VT: the reference (`:1131-1141`) goes to the farthest stop, which turns a
  table into one ragged column.
- `ESC 1`..`ESC 6`: the reference assigns `curX_ = n/unit` (`:665-678`), which
  throws the head left of the margin and destroys justified lines.
- **`ESC c` keeps the sheet on the platen and moves no paper.** The reference
  discards it (`:315`). [B] TR p. 87 / Table A-2, "Top of form: Unchanged": the
  head goes home ([D] web-a2e agrees). Nothing is lost: a short report with no
  trailing form feed stays on the platen, the next job prints below it, and the
  sheet reaches the tray and the history at the next form feed that crosses its
  perforation, at Tear off, after a POWER off/on (which keeps the paper) and at
  quit (MainWindow tears a printed platen off to the history). The host's "Reset
  printer" power cycle does eject a printed sheet. Pinned by
  `imagewriter_techref` (`testShortReportIsNotLost`).
- `ESC L` off the sheet and `ESC H` as in the table above: `ESC L 999` would put
  the margin 83″ out (blank pages), `ESC L 000` must not give a negative margin.
  No `ESC H` value can eject a sheet, because the paper is separate from the form
  ([printer_plan.md § 13](../printer_plan.md#13-continuous-form--built)).

Options left out (SheetFeeder, 32K, AppleTalk):
[printer_plan.md § 14](../printer_plan.md#14-out-of-scope-the-imagewriter-iis-options).

## CTRL-X, without a print buffer

POM2 inks each byte as it arrives, so the line buffer's observable effects are
produced backwards (`ImageWriter_LineBuffer.cpp`). CTRL-X (CAN, `$18`) "cancels all text and
unexecuted commands in the next line of text to be printed" ([B] TR p. 84). At
every line start (after CR, LF, FF, VT, US n, a full line) the state a command in
the line can change is noted (`LineState`), and the band of paper the line can ink
(12/72 in) is copied before its first dot. CAN puts both back and returns the head
to the line's start; an earlier line overprinted by the cancelled one survives.

- That is the ImageWriter II. The other C. Itoh heads cancel the text alone and
  keep the settings ([B] ImageWriter User's Manual p. 56, 8510A p. 42, NEC p. 39;
  the DMP's reference card). The 8510A and NEC ignore CAN and obey BS only in
  incremental mode (`ESC [`).
- A custom-character load inside the cancelled line is kept ([C] ROM `$318F`:
  `ESC I` writes its RAM as it parses; CAN's `$275D` does not touch it).
- Open, for the owner (2026-12-10): in the ROM, CAN restores only the line's
  queued records and the head's position, and every setting command stores its
  state as it parses ([C], medium). Read so, a pitch or quality change inside a
  cancelled line would survive it; both readings in `ImageWriter_LineBuffer.cpp`.

## DC1 and DC3

[B] TR p. 88, Table 6-6: they deselect (DC3) and reselect (DC1) only with switch
A-5 open (`ESC Z DLE NUL`; Table A-5 default closed = deaf). Deselected,
`selected()` is false (DTR false, or an XOFF, through `ImageWriterSerialLink`) and
every byte but the DC1 is dropped ([C] ROM `$3C40-$3C49`: the consumer dequeues
and loops until `$11`; [D] web-a2e drops them too). Pinned by `imagewriter_techref`.

## Vertical format unit

`ImageWriter_CItoh.cpp` has the sources. `GS`, two bytes a form line, `RS` load a
form on the ImageWriter I, the DMP, the 8510A and the NEC: its length, its bottom
line (a line feed from there goes to the next form) and tab channels 2-6.

| Point | Behaviour |
|---|---|
| VT / `US 1`-`US 6` | Next channel-2 stop / next stop of that channel. Default: a channel-2 stop every six lines |
| No stop left | Paper goes to the next top of form (ImageWriter I and DMP: the bottom line) |
| `GS 0` on the ImageWriter I | Restores the default and sets the top of form |
| ImageWriter II ([C]) | Takes the same load for the length and the bottom skip only; VT feeds 2/144 inch, `US 1`-`6` feed 1 to 32/144 |
| Form counted in lines ([B] ImageWriter I, DMP, 8510A) | `ESC B` makes 66 lines 8.25 inches, and FF feeds that |
| NEC | Keeps its top of form through a change of spacing |
| A load | Sets the top of form at the current line ([A] the printout in the NEC manual for Apple users, PDF pp. 55-56; [B] ImageWriter manual p. 90; [F] 8510A, DMP) |
| DMP | [B] its manual pp. 59, 61 confirms programmable tabs. SW1-4 selects a limit of 66 or 72 lines; POM2 uses the default form length as a proxy for it |

`imagewriter_escape` checks both limits at eight lines per inch.

## Custom characters

Both ImageWriters (TR ch. 7; [B] the I's manual, Part I pp. 65-68):

- `ESC -` / `ESC +`: 8- or 16-dot maximum, erases the set, 8-bit mode.
- `ESC I KEY WIDTH DATA… CTRL-D`: width `A`-`P` on wires 1-8, `a`-`p` on 2-9.
- `ESC '` / `ESC *` (high ASCII by key − 128) / `ESC $`.

Kept across `ESC c`, lost at power-off; an undefined key prints its standard
character. The ImageWriter I starts at the 16-dot maximum ([C] its ROM). The DMP
consumes the commands as no-ops ([F]); the 8510A and the NEC ignore them, with some
thirty other letters their manuals do not list.

## Still [F]

- The glyph printed for an unassigned high-ASCII code with the eighth bit included
  (TR p. 148 assigns $C0-$DF to MouseText and $A0-$EF to custom characters,
  nothing else).
- Backspace under a proportional pitch or in double width. The ROM (`$368C`, [C])
  steps back by a fixed table at `$46BE` indexed by the pitch alone: 1/10, 1/12,
  1/17, 1/20 (`ESC P`), 1/9, 1/13.4, 1/15, 1/18 inch (`ESC p`), never past the left
  margin; neither the next character nor double width enters into it. POM2 steps
  1/10 for `ESC p`, 1/12 for `ESC P` and a double cell in double width.
- No real self-test printout was found ([panel](printer-imagewriter-panel.md)).

What settles these on a real printer: `tools/imagewriter_testpage.bas`
([printer_plan.md § 16](../printer_plan.md#16-for-a-volunteer-with-a-real-imagewriter-ii),
with what POM2 predicts for each).
