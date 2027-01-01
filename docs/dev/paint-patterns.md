# Paint editor: two-colour patterns, Rows, Greys, Recent

How a pattern mixes the primary and secondary colour, and which cell one pattern bit covers.

Files: `src/hgrpaint/HgrPaintModel.*` (`hgrMixCell`, `hgrMixYields`, `hgrMixStrip`, `fillRegionMix`),
`src/hgrpaint/HgrPaintEditor_Pattern.cpp`, `src/hgrpaint/HgrPaintEditorTables.h` (`kPatterns`)

MacPaint-style 8×8 patterns, page-anchored: brush, filled shapes, and fills. The four-ink shade levels are in
[shades](paint-shades.md).

## The two colours

A pattern MIXES two colours, as Blazing Paddles' colour menu does ([B] Baudville manual for the Apple II, 1984,
pp. 9-10 and the Hi-Res Color Primer pp. 26-27, archive.org OCR text of `BlazingPaddlesBaudvilleAppleII`):

- a set bit paints the **primary** (left button), a clear bit the **secondary** (the right button's colour, right-click a
  swatch; black by default), or nothing with **None** (the page shows through);
- **Shift** moves the pattern one cell left (a cell reads the pattern bit of the next one). Why it exists: read per DOT,
  the 25 % pattern's set bits (`$88` / `$22`) all fall on ODD dots, and a lone lit dot is the colour of its column (odd =
  green / orange, even = violet / blue, by the byte's bit 7), so a "white 25 %" can only be green or orange. Shifted, it
  lights even dots: its blue (or violet) twin;
- the swap button exchanges the pair of the palette shown (the 16-colour indexes on a 16-colour page, where `color` only
  tells the eraser from a pen; a session restored there never gives back a black `color`, as `switchPage`);
- the Eraser and the right button paint their colour solid.

## The cell one pattern bit covers (`hgrMixCell`)

| Mix | Cell |
|---|---|
| black / white | a dot (a dot PAIR with Greys) |
| a hue in the mix | a colour pair |
| two hues of different groups (violet/green vs blue/orange) | a whole BYTE |
| 16-colour pages | a GR / DLGR block, a DHGR colour pixel; a clear bit takes the secondary index |

- **Why whole bytes**: a byte has one bit 7, so a pair-level mix would force one hue into the other group, the "clashing"
  the Blazing Paddles manual tells users to dodge by mixing in the other order. POM2 dithers bytes, so both colours stay
  true in any order; the panel says "Mixed by whole bytes" then. (Blazing Paddles itself mixes by lines: **Rows**.)
- White mixed with a hue takes the hue's bit 7 in the bytes it writes.
- Where cells of two hues of opposite columns meet (green then violet, or a byte seam), their dots would be neighbours,
  which a monitor shows white: the secondary's dot stays dark and the primary wins (`hgrMixYields`). A byte seam still
  shows the half-dot shift of bit 7 as a dark sliver: the hardware's, visible in the strip.
- On the 16-colour pages the brush reads the pattern once a cell, as the fills do: read per canvas pixel, a block would
  take the bit of the last of its 28 pixels a shape visited.
- A pattern's white cell is one dot, as Fill writes it. The white pen's partner for a lone dot
  ([canvas tools](paint-canvas-tools.md)) is the Solid pen's only: on a 25 % or 50 % pattern it would turn the same mix,
  painted again in a new stroke, into white pairs.

## Where it is applied

Brush and shapes go through `applyPlotPat`; a byte cell places its hue inside its own byte (`applyHueInByte`). Under
Mirror X / Y a byte-cell mix and Rows take, at each mirrored dot, the cell where it lands: with the source dot's colour a
mirrored hue would go into a byte of the other group. Fill goes through `fillRegionMix` (per dot, `hgrSetDot`). The strip
draws each pattern in the two colours through the module's NTSC decode (`hgrMixStrip` + `hgrDecodeScanlineRgb`; a lone
white dot by the bit 7 under the pointer).

## Rows, Greys, Shades row, Recent

Inspired by Blazing Paddles (Baudville). The manual ([B] pp. 9-10, 26-27, above) says the program mixes "any two primary
colors" and offers "textured hues". What it DOES was observed running it in POM2: a 4am crack of rev. 0
(`BlazingPaddles_rev0_4amCrack` on archive.org; kept outside the repo, never redistributed), booted on an enhanced //e
through the SDK, the joystick on the paddles, black-box only: screenshots and HGR page dumps, no disassembly, none of its
tables copied.

What was observed: eight primaries (black, green, violet, white, then black, orange, blue, white: both tints of black and
white), six "textured hues" and a MIX box. MIX, then two primaries, sets the colour: five clicks from the main menu
(COLOR, MIX, first, second, COLOR), a sixth for a shade. For **all 64 ordered pairs** the mix is the first colour on the
even scanlines and the second on the odd ones, each line solid with its own bit 7, so two hues of opposite groups never
share a line and never clash; swapping the order swaps the lines. Boxes, Fill and the sketch brush paint it anchored to
the screen (a box at an odd x or y continues the same lines; a one-dot brush on an odd line paints only the second
colour). The six shades follow each pick: textures repeating every eight dots and four lines, each line of a mix textured
from its own colour. The tint of black or white matters there: black (violet/green tint) mixed with orange gives shades
with green dots on its lines, black of the orange tint pure dark orange, the clash the manual warns about.

What POM2 has:

- **Rows** (`kPatterns[8]`, shown next to 50 %): one line each, the primary on the even lines. Byte-identical to Blazing
  Paddles' mix inside a filled box (897 interior bytes compared) and to its Fill, apart from the bytes under its cursor.
  With the byte rule above, the two hues of a line never split.
- **Greys** (`HgrMix::pairCells`, `greys_`): a black/white mix reads the pattern per dot PAIR, giving "##.." greys instead
  of violet/green stripes. The box appears only for a black/white mix.
- **Shades** (`penShades`): six swatches built from the primary, with white at 25/50/75 % then black at 75/50/25 %; three
  greys for a white or black primary. A click takes the shade whole (secondary, pattern, Greys); the primary and Shift
  stay. With Rows on an HGR page the row offers the [four-ink shades](paint-shades.md) instead.
- **Recent**: the last eight mixes painted with (left button, not Solid); one click gives them back, per palette (HGR / 16
  colours).
- Not taken: its two tints of black and white (POM2 gives white the hue's bit 7 in a mix), and the clash itself.

## Settings and tests

`hgr_paint_color`, `hgr_paint_color16`, `hgr_paint_secondary`, `hgr_paint_secondary16`, `hgr_paint_pattern`,
`hgr_paint_pattern_shift`, `hgr_paint_pattern_none`, `hgr_paint_pattern_greys`, `hgr_paint_pattern_shade`,
`hgr_paint_recent_mixes` (`formatPenMixes`, `HgrPaintModel.h`).

- `hgr_paint_fill_pattern`: the opaque one-colour fill as oracle; 672 mixes (bits and bit 7 true, two hues decode to two
  hues and never light neighbouring dots); both phases; Rows (one colour a line for every pair and "none"); Greys (no
  lone dot, bit 7 kept, no change to a hue mix); the recent list and its string.
- `hgr_paint_editor`: the one-colour brush gate as oracle in all four modes; brushed mix = filled mix (Rows and Greys
  included); undo / redo; 16 colours; the pattern table and panel order; Rows violet/orange in both orders; the shades;
  Recent; the session.
