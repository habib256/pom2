# Video domain — applied (2026-12-10)

What the pass after [video_report.md](video_report.md) changed and left. The
raised citations (16 places) are in the code comments.

## Behaviour changed

**UltraTerm ninth dot** (`src/VidexUltratermCard.cpp` `paintPicture`): blank, except
for codes $00-$1F (VRAM bit 7 ignored), which repeat bit 0; the cursor cell stays
all lit (9 dots).

- [B] Videx UltraTerm Installation and Operation Manual, App. Y § Y.5 (PDF p. 148):
  "The ninth dot is normally off ... Sections of U27 and U28 and U34 are used to
  select certain characters (the line drawing and graphics characters) which will
  have the eighth dot duplicated into the ninth dot position."
- Which codes: [B] same manual App. B § B.2 ("sixteen block graphics characters and
  sixteen line-drawing characters") + ch. 8 (Ctrl-Z @.._ displays them = $00-$1F),
  OCR; [D] izapple2 cardVidexUltraterm.go:331-336 @ 9d8aafa596bb
  (`char&0x7f < 0x20`). [F] the exact decode of U27/U28/U34 (schematic page blank
  in the scan).
- The char ROM agrees (`roms/videx_ultraterm_chs_7859.bin`): $00-$1F are the
  block/line glyphs with full-width rows; 'A' ($41, rows like $63) has bit 0 lit,
  so MAME's rule joins ordinary letters.
- Pinned: `videx_ultraterm` `testNinthDot()`. No corpus title uses this card.

## Not changed, and why

**Owner's decision**
- Green phosphor tint #33FF33 and decay 0.85 are a look, not P31's (~#3DFF6F,
  ~0.03/frame). The UI label "Monochrome — Green (P31)" (`src/CrtPanelPolicy.h`)
  names the monitor type; "Green (P31 look)" was proposed.
- TMS9918 border collisions: both readings are in the comment, behaviour unchanged.

**Needs a real-hardware measurement**
- UltraTerm: the exact code set U27/U28/U34 decode (schematic or a card photo);
  the $C0n4-$C0nF mirror and whether a write latches the 512-byte block (Videx1/2
  PAL equations or a card). Videoterm: same write-latch question.
- TMS9918 border collision (a pair overlapping only in the border).
- LS175 VOH at 1-2 mA, Q9 V_CE(sat) (scope on a PAL //e). [B] ST 2N3906 sheet:
  ≤ 0.25 V at 10 mA.

**Not re-read**: the LS175 figures come from the report's page image (no text layer).
