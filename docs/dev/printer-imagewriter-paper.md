# ImageWriter: paper, form and tray

When does a sheet leave the printer, what does a form feed move, and what happens out of paper?

Files: `src/ImageWriter_Paper.cpp`, `ImageWriter.h/.cpp`, `imagewriter/ImageWriter_ImGui.*`

## The paper apart from the form

The PAPER is a strip of sheets of the host paper's length joined at perforations; a
sheet is what the tray, the PNG, the PDF and the print history hold. The FORM is the
guest's.

| | Set by |
|---|---|
| Form top (`formTopAbs_`, a position on the strip) | `ESC v` ([B] TR p. 69); power-on, to the head's position (Table A-1). `ESC c` leaves it (Table A-2) |
| Form length | `ESC H` (0001-9999/144 in, [B] TR p. 61), DIP SW1-4, or the paper (`imagewriter_form_follows_paper`) |

`curY_` is relative to the TOF; `sheetTopAbs_` is the top edge of the sheet under the
head.

- A form feed moves to the next TOF (`newPage`) and finishes the sheet it leaves if it
  crosses a perforation.
- A line feed with no perforation skip just moves on, across forms and perforations.
  The skip (switch B-3, the last and first half inch, TR p. 25) is measured from the TOF.
- **Sheets leave by paper motion only; no form length can eject one.** One-inch labels
  are eleven forms to a Letter sheet, a 20-inch form spans two, `ESC H 0001` + 200 LFs
  is three sheets.
- Page size = paper size (points/72) × page DPI; Letter at the default 144 dpi is
  1224×1584. `setPaperDimensions()` takes any size in 1/4" steps, clamps to the
  tractor's range, and writes back what it *committed*, so a caller cannot believe it
  got a size the printer refused.

## Fanfold and cut sheets

**Fanfold** (the default) keeps the sheet above the head attached (`prev_`) until the
head is an inch onto the next one ([F] `kAttachedIn`; TR p. 73 only says reverse
feeding is "not guaranteed once the bottom edge of a form has left the forms
tractor"). A reverse feed across a perforation therefore inks it, and a line printed
across a perforation lands on both sheets (`fillDots` splits it; the paper moves on
when the line under the head, 1/8 in, reaches past the edge).

**Cut sheets** (`imagewriter_paper_kind` = 1) have nothing above: a reverse feed stops
at the sheet's top, what hangs past its foot is printed on nothing, and the paper-out
sensor ends each sheet.

## Paper out

[B] TR p. 74: "when approximately 7/144 inch of paper remains, the Error Light comes
on and the printer is deselected"; Owner's Manual pp. 41-42. It applies to cut sheets
and to a finite fanfold stack (`imagewriter_paper_stack` sheets, 0 = endless, the
default). The printer:

- deselects (`online_` off, `paperOut()`) and holds its input buffer (`paperHolds()`:
  `advance` banks no credit and schedules no event);
- drops DTR on a serial cable and raises BUSY on a parallel one, with the handshake on;
- still takes the bytes in flight up to its 2 KB buffer ([F] what it does past that
  with no handshake: POM2 loses them).

*Load paper* puts in a fresh stack, its top edge at the head, or a fresh sheet, whose
top of form an ImageWriter II's Paper Load sets "1/6 inch below the top edge of the
paper" ([B] Owner's Manual p. 44 and glossary p. 115; [F] where the dot cell sits
against that print line). Ticking Select resumes; ticked with the paper still out it
prints one line and deselects again ("Each time you press the Select button, one line
will print", Owner's Manual p. 42).

`ESC O` turns the sensor off (Table 5-13, read on the page image; `ESC o` and both
resets turn it on): the head then prints on the bare platen and the ink goes nowhere.

## Deselected with SELECT

Paper or not, the printer holds its buffer the same way (`bufferHolds()`, BUSY up on a
parallel cable) and goes on when Select is ticked again. [B] Apple, Technical
Procedures ImageWriter II, Basics 1.2 (Aug 87), "Deselect Action": "At the most, 2
more lines are printed before the printer stops" (the ImageWriter I printed its whole
buffer first); POM2 stops at once ([F] how many lines, within that bound). The queued
backlog is never dropped; a byte that arrives while deselected is refused ([C] lead
against: the ROM's receive interrupt has no select test).

## Who may put a sheet in the tray

Pinned by `printer_paper_tray`.

- `clearAll()` wipes the platen *before* the `resetPrinter()` power cycle, which ejects
  whatever is still on it. So a cleared tray stays empty and nothing reaches the
  print history. The `sheetsEjected_` odometer stays monotonic on purpose: rewinding it
  would make the archiver skip real pages later.
- A form feed in the *data stream* is paper motion the guest asked for: the sheet it
  leaves goes to the tray even when blank, on every parser (C. Itoh, ESC/P and Diablo `$0C`;
  `imagewriter_smoke`'s `ESC R 999 <FF>` case). `formFeed()` is the host's **Tear
  off**, which does not keep a blank sheet; the printer's button is `pressFormFeed()`.
- The stack is capped at `kMaxPages` (32), older sheets rolled off and counted in
  `droppedPageCount()`: a guest that form-feeds in a loop must not exhaust host RAM.

**Tear off** (labelled "not on the printer") is what quit, the paper-tray tools and the
print history use: it sends the printed paper to the tray and brings fresh paper up
with its top edge at the head (an ImageWriter II's cut sheet: its top of form 1/6 inch
below that edge, as Paper Load sets it).

## How the panel draws it

- An ImageWriter II is fed 9.5" pin-feed stock: the printable body plus a 0.5" tractor
  strip each side, each perforated off along sprocket holes on 1/2" centres, sheets
  joined by a horizontal perforation. The panel draws strips, holes and perforations
  AROUND the page texture (`ImDrawList`), never into it, so the raster and "Save sheet
  as PNG" stay pure printable area.
- Every sheet on the stack, then the one in the printer, are joined top to bottom in one
  scrolling view. Only sheets in view hold a texture
  (`ImageWriter_ImGui::sheetTexture`, trimmed to the visible ones plus a couple; a
  completed sheet's key carries `droppedPageCount()`, the live sheet's follows the
  raster revision). A stored page from the history takes the canvas alone.
- It marks each top of form (blue, dashed) and the print line (red, in the pin-feed
  strips) on the sheets still in the printer.
- **Follow tracks the last inked sheet, not the sheet in the mechanism**: after a form
  feed the sheet under the head is blank, and following it would make a one-page job
  look like it printed nothing. While a sheet prints, Follow scrolls to keep the print
  head in view. It is dropped by the wheel or a click on the
  scrollbar; the arrows scroll a sheet to the top; with Follow off, the sheet the header
  names is the one the view is on.

Pinned by `imagewriter_paper` and the paper job of `imagewriter_soak`.
