# Paint editor: pens, clips, fill, edge scroll

How the Paint editor's drawing tools decide which dots to light: white pen, paste, flips, fill, symmetry.

Files: `src/hgrpaint/HgrPaintEditor.cpp`, `src/hgrpaint/HgrPaintEditor.h`, `src/hgrpaint/HgrPaintModel.*`

Patterns have [their own page](paint-patterns.md); 16-colour pages and import are in [DHGR](paint-dhgr.md).

## White on a lone dot

White is two lit dots side by side; a lit dot between two dark ones is a colour (`$2000 = $88`, one orange dot). The
model's `colorAt` reads by that rule ([B] Blazing Paddles manual p. 26-27): white with one lit neighbour, a hue only when
alone. `plotPage` under a white pen lights the dot and nothing else, which on that orange dot changes nothing. So:

- `applyPlot` (brush, line, rectangle, ellipse, mirrors; not a paste, the Text tool or a pattern's white cell) sends
  white through `applyWhiteDot`: a dot lit **before this stroke**, with both neighbours dark, also gets its pair partner
  (`x ^ 1`, the pair a hue occupies) and turns white.
- An unlit dot still takes exactly one dot. A dot the stroke lit itself is never thickened when the drag passes it again
  (`paintLine` restamps each segment's first point): the stroke's own record of the byte says it was dark.

## Clips and paste

- **A clip replaces what is under it, black included.** HGR goes through `placeHgrClip` (`HgrPaintModel.cpp`): dot for
  dot, bit 7 voted by the clip's lit dots in each byte. (Skipping black and moving hues to their own column would make
  blue over orange light both dots of a pair: white.)
- Only sprites keep see-through holes: an HGR one through `placeSprite` and its blend, a DHGR one through
  `PaintClip::seeThrough`.
- A copied white run keeps its dots at any offset (a hue snaps to its column). `PaintClip::pal` carries bit 7 of the
  source bytes, which white cannot imply: a white paste sets it, as a hue does, and a sprite made from a selection takes
  its palette from it.
- FlipH and Rot put hue dots back on columns of the parity the clip had them on (`flipClipH`, `turnClipCW`): dot for dot,
  turned blue would be white.
- `Clip::sixteen` tags 16-colour clips (copy / cut / paste in GR, DHGR, DLGR, with FlipH / V / Rot90). `Clip::blockMode`
  is recorded at copy time, must match in `clipUsableHere()`, and is passed to `rotateClipCW`, block-aware for GR / DLGR
  clips (stored at canvas-pixel resolution, one sample per 7×4 block). GR, DLGR and DHGR are all `sixteen`, so the
  current mode cannot stand in for the clip's. `clipUsableHere` is compile-verified only: the headless
  `hgr_paint_editor` does not exercise it yet.

## Fill

- `fillRegionMix` classifies the unchanged HGR page before writing any dot: a horizontal run of lit dots is white; a dark
  dot between isolated lit dots of equal hue belongs to their field; at the canvas edge both samples come from inside the
  row. This avoids composite fringes on outlined lettering while keeping solid dithered fields connected. Pinned by
  `hgr_paint_fill_edge`.
- `hgrpaint::fillRegion` takes the fill pattern (`hgr_paint_fill_pattern`).

## Shapes, mirrors, edge scroll

- The status line's size and the shape drawn share `constrainedEnd`, which makes squares of the screen, not of the
  mode's points.
- X / Y mirror symmetry is offered for the brush tools only: `applyPlot` mirrors (and, for patterns and
  shades, `applyPlotPat` / `applyShadePlot`: [patterns](paint-patterns.md#where-it-is-applied)); region operations use
  `applyPlotRaw`, which does not.
- A drag held at the edge of a zoomed canvas scrolls it. A floating paste or sprite, which rides the pointer with no
  button, scrolls the same way while the pointer is over the canvas, and follows the pointer when the view moves under it
  (`pasteEdgeScrolled_`).

Pinned by `hgr_paint_editor` (white pen, paste, edge scroll), `hgr_paint_fill_pattern`, `hgr_sprite_blit`.
