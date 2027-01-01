# Videx UltraTerm

How the UltraTerm's registers, memory and video switch work, and where POM2 departs from MAME.

Files: `src/VidexUltratermCard.h`, `src/VidexUltratermCard.cpp`, `src/Hd6845Crtc.h`, `src/Hd6845Crtc.cpp`

Catalog `ultraterm`, ROM-gated (RetroBIOS `a2ulttrm`, `a2ultrme`; the enhanced-//e set is preferred on a
//e). [D] MAME `a2ultraterm.cpp`, on the Videoterm's `Hd6845Crtc`.

| Item | Behaviour |
|---|---|
| VRAM | 4 KB in 512-byte blocks (Videoterm mode, A2-A3) or 256-byte pages (MCP bit 4, the page in bits 0-3) |
| Firmware | 4 KB: $CnXX the slot's copy, $C800-$CBFF, $CC00 firmware or VRAM by MCP bit 7 |
| Attributes | from control 2, or from the DIP switches as shipped when its bit 7 is set (as the firmware sets it in every mode) |
| Registers | A0-A1 choose, so `$C0n4-$C0nF` mirror `$C0n0-$C0n3` ([B] manual App. Y § Y.1, schematic). Against it, the manual's ch. 8 table, pp. 8-9/8-10, gives writes there "No Effect", and MAME decodes the four only |
| Video switch | `ownsScreen`: loaded from MCP bit 6, set by any CPU write to VRAM, cleared by RESET ([B] schematic, App. S; blob version 2 only while it differs from bit 6). RESET keeps the page latch |
| Cursor | inverts its cell ([B] same drawing); R8 `$C0` hides it |
| Picture | R1 × 9 by R6 × `rasterCount()` (R9 + 1, or R9 + 2 in interlace sync & video), at most 1440 × 1024; R8 = `$30` blanks it (HD6845S non-output) |
| Ninth dot | blank except for the line-drawing and block-graphics codes $00-$1F, which repeat bit 0 to join cell to cell: the manual's rule ([B] App. Y § Y.5) and izapple2's, against MAME's repeat on every glyph |

Test: `videx_ultraterm`: the ninth dot, the cursor, the video switch, the DIP attributes, and the real
firmware's PR#3 and INVERSE in slot 3 of a ][+.

## VidexUltratermCard: evidence for the registers, the video switch, the DIP switches and the ninth dot
Source: src/VidexUltratermCard.h (file comment; deviceSelectRead/Write, releasesC800At, ownsScreen, kDipAttributes, paintPicture)

"Schematic" below: [B] Videx UltraTerm manual, App. S p. S.1, page image, in the
scan apple2online.com/wp-content/uploads/Videx-UltraTerm-Manual-KB.pdf (PDF
p. 151; the page is blank in the asimov scan).

**`$C0n4-$C0nF` mirror `$C0n0-$C0n3`.**

- [B] App. Y § Y.1 (page image): "The device selected is determined by the two
  low-order address bits". [B] Schematic: A2-A3 reach U10 and U11 only, no
  decoder. Doubt: A1's pin is not visible in the drawing, so it is not
  complete, and the ch. 8 table gives `$C0n4-$C0nF` writes no function.
- [D] izapple2 cardVidexUltraterm.go:104-146 @ 9d8aafa5 mirrors too; MAME
  a2ultraterm.cpp:258-315 @ b2a182f0b7 decodes `$C0n0-$C0n3` only, not followed.
  `STA $C0n6` is control 1.
- [B] Manual ch. 8 pp. 8-9/8-10 (page image): W `$C0B0` CRTC address, `$C0B1`
  CRTC data, `$C0B2` MCP, `$C0B3` attributes; R `$C0B0/4/8/C` select block 0-3,
  R `$C0B2` "Select Apple 40-col. video signal"; every other cell "No Effect"
  ("no predictable effect").

**The block latch.** [B] App. Y § Y.4 (page image): the block bits "are latched
from Apple addresses A3 and A2 when the slot-dependent I/O locations are read" —
silent on writes; POM2 latches on both, and the firmware only reads. [F] The
write latch: settled by the PAL equations or a card. [B] Schematic: the page
latch U11 has no clear, so RESET leaves the window's block; [F] a clock from the
PAL U5 during RESET.

**Reads of `$C0n2`/`$C0n3` return control 1/2: open, [D] against [B].**

- [B] Manual p. 8-9 (page image): of the reads, "the data byte that you read has
  no significance"; p. 8-10 table: READ `$C0B1` and `$C0B3` "No Effect" — while
  App. C (text layer) says some CRTC registers "can also be read" (kept).
- [B] p. 8-10's "write $C0B0: Select UltraTerm video" / "read $C0B2: Select
  Apple 40-col. video" contradict its own bit table and § Y.7 (MCP bit 6,
  followed; [F] whether the two accesses also switch).
- Its bit 4 is printed the wrong way round ("0 = 256-Byte Pages"): [B] the
  firmware listing, App. F p. F.3 (page image), MPADDR = $10, "BLOCK ADDRESS
  MODE" for 0, "PAGE ADDRESS MODE" for 1; the schematic agrees (U9 /4Q is U11's
  word select).
- Returning ctrl1/ctrl2 is [D] MAME a2ultraterm.cpp:267-277 @ mame0289 and
  izapple2 cardVidexUltraterm.go:127-138 @ 9d8aafa5 only; [C] neither firmware
  dump (B537, B5C9) reads them, it only stores there.
- Settled by: a read of `$C0n2` on a real card (or the Videx1/2 PAL equations).

**The video switch is a flip-flop of its own.** Loaded from MCP bit 6 by a write
of control 1, SET by a CPU write to video RAM, cleared by RESET. [B] Schematic:
U24 has D = D6, clock = U9's, /CLR = RESET, and /PRE on the net of the VRAM /WE
and of U2's /OE (U16 pin 19). [F] That U16, a PAL, pulls the net low for a CPU
write only is read from what the net drives. A write that releases the window
(`$CFE0-$CFFF`) is left out: [C] the card's own SHUTUP routine (`$CB1E`, listing
p. F.19) is `STA $CFFF`, and a picture brought back by every other card's release
would not be usable. Settled by: the PAL equations or a card.

**The window is released by `$CFE0-$CFFF`, not `$CFFF` alone.**

- [B] Schematic (page image): the bus decoders are U4 (A5-A10) and U5 (A0,
  A10-A15; A1 must reach it too, but is not drawn). A2-A4 go to neither, so
  `$CFFF` cannot be told from `$CFE3`. [B] App. Y § Y.2 (page image): firmware
  bank 2 overlays "$CC00 to $CFE0". § Y.1 only says the PALs detect "$CF00 to
  $CFFF" and act "when $CFFF is addressed".
- [C] Two fuse dumps, ult_2a313.jed and ult_251c.jed (MAME's a2ulttrm / a2ultrme
  sets, RetroBIOS @ 441d4129), hold that term: A5-A10 all 1. [F] A0 or A1 joined
  to it in U5. Settled by: reads of `$CFE0` and `$CFFE` on a card.
- A lead, followed for the release only: read as a PAL14L8 with U4's pin names,
  the dumps decode video RAM at `$CC00-$CDFF` only, as Videx's OEM guide says of
  reads (`expansionRomRead`). [B] Videx's letter to owners of 27 March 1985 (page
  image): the 251C is the PAL of socket U4. [F] Some outputs read as stuck low,
  and pins 7-10 have no name.

**Control 2 and the DIP switches.** As shipped: characters with bit 7 clear
lowlight normal, with bit 7 set lowlight INVERSE, i.e. attributes $20
(`kDipAttributes`; the other positions are not offered).

- [B] Manual § 5.d, pp. 5-6/5-7 (page image): "switches 1, 2 and 3 were set in
  the RIGHT position and switch 4 was set in the LEFT position ... This will give
  you the expected normal and inverse displays when you use the appropriate
  commands in BASIC."
- [B] Schematic: S1-S3 closed ground U17's highlight 0, inverse 0 and highlight 1
  inputs, S4 open leaves /inverse 1 low (R5): $20.
- [D] MAME a2ultraterm.cpp:71 @ mame0289 `CT2_USEDIPS`: bit 7 selects them (it
  then draws plain text, not followed).
- [C] Both firmware images need it: in every mode they write control 2 = $80 or
  $84 (table at +$9B5), and store INVERSE characters with bit 7 set.
- [B] Schematic: control 2 is U17 (D0, D1, D4, /D5; word select = D7, 1 = the
  switches) plus two latches of U8 (D2, D3); D6 goes nowhere, so p. 8-11's "bit 6
  = the character set of the bit-7 characters" is wrong. [B] Videx's OEM
  Programming Guidelines (Jan. 1984) PDF p. 5: bits 6 and 3 "Unused". [F] D3
  still enters the timing PAL (U16 pin 9).
- [F] App. Y § Y.5 (page image) loads the switches into this register "whenever
  the Apple RESET line is pulled low"; the schematic takes RESET to U9, U15 and
  U24 only, and POM2, as MAME, keeps control 2. Settled by the PAL equations or a
  card.
- [C] Software never meets the bit-6 account: Ctrl-W in both firmware images
  (+$E0A) keeps bits 0-2 of the first digit and puts two bits of the second in
  4-5; bit 6 is never written, and bit 2 serves both kinds of character, as § Y.8
  says. [B] Videx UltraTerm Quick Reference Guide, 1983 (page image): bit 0
  highlight, bit 1 inverse, bit 2 alternate set.

**The ninth dot.** OFF except for the codes $00-$1F (VRAM bit 7 ignored), where
bit 0 is repeated so those glyphs join cell to cell.

- [B] Manual, App. Y § Y.5 (PDF p. 148, page image): "The ninth dot is normally
  off, resulting in a space between characters. Sections of U27 and U28 and U34
  are used to select certain characters (the line drawing and graphics
  characters) which will have the eighth dot duplicated into the ninth dot
  position."
- [B] App. B § B.2 p. B-2 (page image): the set holds "sixteen block graphics
  characters and sixteen line-drawing characters", rows 0 and 1 of Fig. B.2, i.e.
  codes $00-$0F and $10-$1F (ch. 8, OCR: shown by the Ctrl-Z @..._ command).
- [B] Schematic: U28 is the NOR of character bits 5 and 6, NANDed in U27 with the
  character ROM's O0 into U22's serial input: $00-$1F, bit 7 unseen.
- [D] izapple2 cardVidexUltraterm.go:331-336 @ 9d8aafa5: `char&0x7f < 0x20`
  repeats, anything else blank — the rule taken. [D] MAME a2ultraterm.cpp @
  b2a182f0b7 repeats bit 0 for EVERY glyph: the manual says otherwise, so do not
  "align" back on it.

**Cursor and lowlight.** The cursor inverts its cell, ninth dot included; over an
inverse cell it shows the character normal. [B] Schematic: CURSOR XOR the inverse
attribute (U26 pins 9-10-8) XORs the serial dots (U26 pins 12-13-11). U19's
outputs 7 and 12 are exchanged in the drawing (inverse would clear U18 in
blanking, against App. B p. B-1's note); the cursor is an XOR either way. [D]
izapple2 inverts too; MAME paints `data = 0xFF`, not followed. Lowlight is 3/4 of
highlight: [B] schematic, computed, 0.73 above black with typical TTL levels (R5
1K, R6 220, R7 330, CR2-CR3), 0.58-0.85 over the parts' range ([D] izapple2 has
3/4; MAME's grey levels $55/$FF would make normal text a third as bright).
