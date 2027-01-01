# HGR Sprite Editor

How the sprite editor stores frames, its project file format, its exports and its responsive layout.

Files: `src/hgrsprite/` (`HgrSpriteEditor.*`, `HgrSpriteStudio.cpp`, `HgrSpriteSheet.cpp`, `HgrSpriteBlit.*`,
`HgrSpriteAsmExport.*`, `HgrSpriteLayout.h`)

A POM1 port behind the same host seam as the [Paint editor](paint-editor.md); changes must be mirrored into POM1's copy.
It draws on a scratch page, grabs from and stamps to the live screen, and exports ca65.

- `HgrSpriteStudio.cpp` owns the frame strip and the advanced HGR table exporter. The editor holds the active frame in
  scratch, parking both history stacks with its page on switches.
- `HgrSpriteSheet.cpp` slices decoded RGBA into one-bit shapes and caches the proposed frames until a grid or threshold
  setting changes.
- `hgrsprite::floodFillMono` floods by raw bits: `colorAt` calls a dot lit alone Violet/Green, and a fill by colour would
  stop there.
- The export path shares `rasterize()` with the colour view. `shiftSprite()` (`HgrSpriteAsmExport.cpp`) moves seven-bit
  dots across byte boundaries, keeping palette bits out of the shift.
- **DHGR target** (POM2): the mono shape stamps, grabs, previews and exports as 140-px 16-colour pixels on the DHGR pair
  (transparent background; export = `name_aux` / `name_main` byte-pair tables).
- The dev sprite library section exists only when the host serves a non-empty library (`IHgrPaintHost::devSprites`,
  POM1's; POM2 serves none, so no header).

## Project format

| Part | Content |
|---|---|
| Magic | ASCII `P2SPR2` |
| Set header, one byte each | frame count, zero-based selection, FPS, playback flags (loop bit 0, bounce bit 1) |
| Frame header, 6 bytes | byte width, rows, ticks, DHGR index, HGR ink, flags (doubling bit 0, palette bit 1, DHGR bit 2) |
| Frame shape, 6 unsigned 16-bit little-endian | pivot X, Y; box X, Y, W, H |
| Frame data | width × rows bytes, row-major |

The reader accepts `P2SPR1`, without the six words, and defaults them to zero. It stages every frame before replacing the
current set.

## Layout (`HgrSpriteLayout.h`, pure, no ImGui)

- The cell size defaults to **Fit** (the shape and colour canvases fill the window; the Zoom slider or a pinch takes over,
  Fit or a smart magnify gives it back).
- The left bar is as wide as its captions: "×2 colour" (the whole sprite's one colour, live at ×2 only) and "×1 palette"
  (bit 7 of every byte, Violet/Green vs Blue/Orange, live at ×1 only). The toolbar rows, the files row and the placement
  pane flow (`hgrpaint::layout::Flow`); a slider narrows or puts its label above it rather than lose it; a long status is
  elided in the middle.
- **WIDE** (the Stamp pane beside the canvases) only when the column left beside it holds both canvases side by side at a
  useful cell (16/14 of the font, i.e. 16 px at scale 1.0) and both titles; else **NARROW**: the canvases on the full
  width, the Stamp pane under them, the files row under that. Decided from widths only (monotonic in the width, so no
  flicker).
- The canvases go side by side or one above the other, whichever gives the larger Fit cell (never side by side when the
  titles would overlap; short titles "Shape" / "Colour" when the long ones do not fit the column).
- Fit never drops below 8/14 of the font while the width allows more (less for a canvas already 12 font sizes long): the
  column scrolls instead. The scroll bar's width is always kept free, so its appearing cannot change the cell.
- Docked at ~465 px (scale 1.0) the 2×16 default sprite gets 11 px cells, two 154×176 canvases side by side.

## Tests

- `hgr_sprite_undo`: project round trips, histories, invalid input, shifted masks, phase parity, exact binary lengths; the
  layout with the measures POM2's fonts give at 380-1340 px and scales 1.0 / 1.5.
- `hgr_sprite_blit`: the byte layer, and the raw-bit flood fill.
- Drawn by `paint_ui_probe`, which sets its state through the friend `HgrSpriteEditorTestAccess` (`sprite_<W>x750_s10|s15_*`).
