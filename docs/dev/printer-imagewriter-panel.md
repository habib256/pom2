# ImageWriter: front panel, DIP switches, self-test

What do the buttons, lights and switches do, and what does the panel tell the user?

Files: `src/ImageWriter_Panel.cpp`, `ImageWriterDip.h`, `ImageWriter.cpp`, `imagewriter/ImageWriter_ImGui.*`

"The ROM" = [C] the listing named in [commands](printer-imagewriter-commands.md).

## Power and Select

- `setOnline()` gates the input path and holds the mechanism, its buffer kept
  (`bufferHolds`; [paper](printer-imagewriter-paper.md#deselected-with-select)).
- `setPowered(false)` also drops the input buffer and the custom characters.
  `setPowered(true)` is a power-on (`resetPrinter(keepPaper)`: Table A-1, the DIP switches
  read).
- Neither ejects the sheet or wipes it, which distinguishes them from
  `resetPrinterHard()`.
- A power-on comes up selected (TR p. 193: "When the printer is turned on, it comes up in
  the selected state"; Owner's Manual p. 42, "When you start the ImageWriter II with paper
  loaded, the Select light comes on automatically"), so the self-test prints even after
  Select had been unticked.

## Buttons

[B] Owner's Manual pp. 42-43: "Only the On/Off button works when the Select light is on",
so Print Quality, Line Feed and Form Feed are live only deselected, in the panel too.

**Print Quality** walks draft → standard → NLQ ([B] Sams Computerfacts "Technical
ImageWriter II", General Operating Instructions; [C] the ROM, `$0784`: the button steps
one byte modulo 3) and selects the font now. Power-on is draft. TR p. 39, "the software
commands override the setting of the control-panel button": a later `ESC a` / `m` / `M`
wins until `ESC c`, which comes back to the button's choice (Table 4-1 "Default: The
setting of the Print Quality switch"); the lights show the button's. Open, for the owner
(2026-12-10): the ROM keeps ONE quality byte for the button and `ESC a/m/M` (`$3121`), so
the lights follow the escapes, and `ESC c` stores draft (`$39DB`, inferred path; Table A-2
"Font: Draft"); both readings in `pressPrintQuality`.

**Line Feed** is one line per press. Held, the panel repeats it every half second up to
four lines and then feeds a form ([B] Owner's Manual p. 43, page image: "repeated line
feeds up to four times. After the fourth line feed, the printer automatically performs a
form feed"; [F] the half second).

**Form Feed** (`pressFormFeed`) feeds to the next top of form like the guest's CTRL-L ([B]
TR p. 69: "The form feed (FF) command has the same effect as pressing the Form Feed
button"). The host's Tear off is a different thing:
[paper](printer-imagewriter-paper.md#who-may-put-a-sheet-in-the-tray).

## DIP switches

`ImageWriterDip.h`, ImageWriter II only (`applyDipDefaults`). Both banks as bits, factory
"DIPSW1(00000100) DIPSW2(1100)" ([B] TR p. 21; Table 2-1 pp. 22-23): Elite, American,
11 in, no perforation skip, 9600 baud, hardware handshake, no option card.

**Read at power-on** ("Be sure to turn the power off before adjusting the switches",
p. 21; SW2 "can be changed only by turning off the printer", p. 24): `setDip` is latched
by the next power-on, i.e. the panel's POWER (which also resets the settings to Table A-1,
keeping the sheet), a power cycle or a model change. `ESC c` applies the latched ones
(Table A-2 "Per DIP").

| Switch | Drives | POM2 |
|---|---|---|
| SW1-1..3 | Language (A-1..A-3) | |
| SW1-4 | Form length | Used only with "form follows the paper" off. That setting is on by default, so A4 or Legal is not cut at 11 in; off, the form is 11 or 12 in whatever the sheet, and drifts against the perforations when the two differ |
| SW1-5 | Perforation skip (B-3) | |
| SW1-6/7 | Pitch | |
| SW1-8 | LF after CR | The existing `imagewriter_autolf_mode` (On = closed, Off = open, Auto = [POM2 guesses](printer-imagewriter-line-feed.md)) |
| SW2-1/2 | Baud | Shown and stored, but the line's rate is the serial card's programmed one; a mismatch is not modelled |
| SW2-3 | Serial protocol | [serial](printer-imagewriter-serial.md) |
| SW2-4 | Option card | Closed with no option card (POM2 has none) is the Owner's Manual's p. 41 fault: the Error light, and the printer takes nothing (`dipError`) |
| SW2-5/6 | Hammer timing | Not modelled |

Settings: `imagewriter_dip_sw1`, `imagewriter_dip_sw2` (bitmasks, bit n = switch n+1
closed), `imagewriter_form_follows_paper`.

## Self-test and hex dump

`ImageWriter::powerOn`. The panel offers both while the printer is off.

**POWER on with FORM FEED held: the self-test** ([B] Owner's Manual p. 23: "a repeated
printing of the ImageWriter II character set", all the colours with the colour ribbon; TR
p. 21: the "DIPSW1(…) DIPSW2(…)" switch line).

- Contents: [B] Technical Procedures ImageWriter II 1.8 and the Service Source, page
  images: "the ROM revision number, the DIP switch settings, and whether an option card is
  installed. Then the printer prints the character set continuously", the colour changing
  every line.
- Header words: the ROM's own strings ([C]): "SELF TEST", "ROMREV(04)", the switch line
  with ",'1=ON,0=OFF'", "RAM= 0 KB  AT=OFF", each indented 20 columns.
- [F] the indent, the "04" of that one dump, the half-page length; settled by a real
  printout (none was found).
- Body: 30 lines, through the mechanism like any job. On the ImageWriter II a ripple
  through `$20-$7E` that fills the carriage, each line starting one character later; on
  the other heads the whole set, once a line. Sams calls it "the ripple pattern ...
  printed continuously", and the ROM (`$2358-$23A7`, [C]) starts each line one character
  later and ends it with a CR when the carriage is full (80 characters at 10 cpi).
- With the Error light POM2's printer takes nothing, the self-test included, and the
  status line says why ([F] whether a real one runs its self-test with SW2-4 closed and no
  card is not in the manuals).

**POWER on with SELECT held: the data dump** ([B] TR pp. 16-17: "ESC c prints out as
1B63"): every byte, controls included, as two capital hex digits, until the next
power-off. A full line feeds ([C] ROM `$221A`: the dump sets switch A-6). [A]
[Physical printout](https://i.sstatic.net/IHpoE.jpg): a photographed ImageWriter II dump
shows 20 pairs per line, each starting four columns after the previous one. POM2 uses two
spaces after each pair and 10 cpi, as selected at ROM `$2223`.

## What the panel says

One always-visible line under the buttons (`ImageWriter::panelStatus`), in the printer's
own terms; each state says whether the Apple II is held or its bytes are lost:

- POWER off;
- the Error light (SW2-4 closed with no option card: "open that switch in Printer settings
  > DIP switches, then POWER off and on");
- deselected by the panel or by the guest's DC3 (Select shows unticked, and ticking it
  reselects; TR p. 193: DTR "is set true whenever the printer is selected either by the
  front-panel switch or by sending it a CONTROL-Q");
- the Apple II waiting; the hex dump; printing;
- a printed sheet left on the platen, or a new job (`ESC c`) continuing on it: "Tear off
  sends it to the tray";
- out of paper (the Error light, "Load paper, then tick Select"), and no paper under the
  head with the sensor off. Endless fanfold, the default, never runs out.

The bar under the settings (`ImageWriter::panelActivity`) is that status in a few words
("waiting — out of paper, 171 B held", "Select off, 300 B held", "printing — 1480 B
queued, the Apple II waits"); the two must never disagree. "Print now" shows only while
the head can print. Labels must fit, wrap or move under their item at narrow widths, and
the browser-only note by Save PDF shows only in the browser build.

`imagewriter_ui_probe` renders every state at 760 and 460 pixels wide (scenes idle,
printing, sheet on platen, error light, deselected, waiting).
