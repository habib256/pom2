# Memory heatmap: the window

How does the heatmap window lay out, pool and draw its bytes, and how does one locate and act on a byte?

Files: `src/memoryheatmap/MemoryHeatmapView.h/.cpp` (drawing rules, GL-free and pinned), `src/memoryheatmap/MemoryHeatmap_ImGui*.cpp`, `tests/heatmap_ui_probe.cpp`

What is recorded, and FT's original: [debugger-heatmap.md](debugger-heatmap.md).

| File | Holds |
|---|---|
| `MemoryHeatmap_ImGui.cpp` | the window and the map |
| `_Machine.cpp` | recording, snapshots, debugger changes |
| `_Paint.cpp` | the textures |
| `_Toolbar.cpp` | the toolbar, Go to, keys |
| `_Status.cpp` | status line, minimap, monitor bars |
| `_Panel.cpp` | the inspector and the rest |
| `_Grids.cpp` | the magnified grids |
| `_Show.cpp` | what is shown (the six choices, solo) |

Column removal and texture uploads run outside the machine lock. Frozen summaries use their private copy without locking.
Closing the window releases its textures.

## Toolbar

- Recent / Cumulative as a segmented control; the four kinds as coloured chips that are also the legend (Write red, Read
  blue, Exec green, DMA amber: click to hide); the six "what is shown" chips; the fade; Clear, Freeze, PNG; a **View** popup
  (banks, the RamWorks bank, regions, labels, rails, $0000 at the bottom, fill, minimap, loupe, inspector); Go to with Back
  / Forward, and Fit.
- **One row when the window is wide, as many as it needs when not** (a docked side column is ~490 pt).
  `heatview::wrapToolbar` (widths in, rows out; `memory_heatmap` § 12 from 344 to 2400 px at 100 % and 150 %) keeps seven
  groups whole and moves one that does not fit to the next row; the Go to field shrinks first (14.6 em → 8.5 em), also to
  keep Fit beside it; only a group wider than a whole row (the four chips at 150 % in 360 pt) splits between its items. Go to
  and Fit sit at the right edge of their row. Widths follow the UI scale; the map starts under the last row.
- In the footer the section / IRQ figures shorten by whole figures ("cycles · % of a frame · lines · scale", "cycles · % ·
  lines", "cycles · %", "cycles", then only the bar) and the hint by whole phrases, never a cut word.
- The loupe and the inspector are **off by default**, and there is no "Look" section (owner, 2026-11-28): the palette is
  POM2's, the background FT's bits set, trail and glow on; a saved choice is ignored on load
  (`MemoryHeatmap_ImGui::setOptionsText`).
- All persists as one settings value, `memory_heatmap_options` (`heatview::optionsText`; an absent word loads with its
  default, pinned; `io=` `zp=` `stack=` absent = on).

## Drawing below a pixel a byte: max-pooled, alias-free

At the fit a byte is ~1 × 2.5 px. Nearest sampling drops or doubles bytes and turns the `00 FF` power-on fill into a moiré.
`heatview::heatCells` → `maxPool` → `compose`:

- Each byte's per-kind level and background are computed once. Below 1 px the map is pooled to exactly one texel a screen
  pixel: **per kind the hottest byte of the pixel wins** (an integer partition: every byte lands in one pixel), while the
  background, texture and not heat, is box-filtered over at least two bytes (the Nyquist width). From 1 to 3 px a byte the
  texture is native and the background low-passed `[1 2 1]/4` (`smoothBackground`).
- Fresh accesses (the top fifth of the fade) **glow**: a quarter-resolution max-pooled texture sampled linear and added over
  the map (an ImGui draw callback sets `glBlendFunc(GL_SRC_ALPHA, GL_ONE)`, then `DrawCallback_ResetRenderState`).
- Trap: the map and minimap are drawn through the backend's `DrawCallback_SetSamplerNearest`. Since the 2026-04 OpenGL3
  backend binds a LINEAR sampler object, a texture's own `GL_NEAREST` is ignored on GL 3.3+.
- **Calm**: a dark neutral canvas; region names faint until the pointer is in the region (then its full name and outline);
  titles over the visible part of their own column; the empty rows of the ROM column say so once.

## What is shown

Six independent choices: the columns **MAIN, AUX, ROM & I/O** and the magnified pages **I/O, zero page, stack**, as chips
(`MAIN AUX ROM | I/O ZP Stack`; AUX greyed on a ][ / ][+) and boxes in the View popup. The last one shown refuses to go;
`shownPlanes` falls back to MAIN if the only choice is AUX on a machine without one.

- **What is ticked fills the window** (`heatview::layoutFor` → `makeLayout(planes, bottomUp, pages, view)`; `memory_heatmap`
  § 13 over all 64 combinations at three view sizes): columns side by side; the pages under the ROM & I/O column when it is
  shown, in **a column of their own** at the right when it is not; with **no column at all** over the whole canvas, which
  takes the view's shape (`width = 256 × w / h`) and `layoutMagGridsAlone` puts them side by side or stacked, whichever gives
  the larger cells, a cell never taller than wide and at most twice as wide as tall (beyond that
  the grid narrows and centres).
- Pages alone: zero page and stack cells show their value (`valueFits` / `drawCellValue`), the zero page the debugger's
  symbol over it when there is room, the I/O page each switch's short name (`ioName`; no value: a read would flip the
  switch). No minimap and no page axis.
- The pages read their bytes from the column that holds them or, when it is hidden, from a **page source**: the same copy
  made for them alone under the same lock (`pageCols_`, $0000-$01FF, or up to $81FF under a Premium SoftCard's A15 flip),
  frozen with the rest.
- **Solo**: a click on a column's title or a grid's caption shows it alone; again brings back what was ticked. Not saved: the
  options text keeps the choice it will restore.
- **Jumps** (Go to, Back / Forward, the hottest bytes) to a byte whose column is hidden show that column, unless a page grid
  shows the byte: then it is selected there and the view centred on it.

## The magnified grids

The I/O page, the zero page and the stack, **16 × 16, a cell a byte**, in a hex dump's order (`$x00` top left, `+0..F`
across, `$00..$F0` down), as **part of the map**, not an overlay. They fill the three quarters of the ROM column that hold no
data; at the overview each of these pages is otherwise one row of pixels.

**Layout** (`heatview::layoutMagGrids`): stacked, I/O, zero page, stack, each the column's width, the cells ending on its
right edge. One arrangement only: choosing among five, with square cells, gave grids wider than the column, or none, depending
on the window. Hand-tuned sizes:

| Item | Value |
|---|---|
| `$x0` tick gutter | `ceil(0.72 em × 1.9) + 4` (22 px at 13 px) |
| Cell width | `floor((width − gutter) / 16)` |
| Caption line / `+0..F` row / gaps | `ceil(1 em) + 3` / `ceil(0.72 em) + 2` / `round(0.5 em)` (7 px) |
| Cell height | an equal share of the rest, whole pixels, **never taller than wide** |
| Cell floor | `max(4, floor(0.42 em))`: 5 px at 13 px, 8 px at 150 % |

Short of height the top tick row goes first, then the stack, then the zero page; the "no ROM or I/O" note shows only when
even the I/O grid cannot fit. A 330 × 510 box (1500 × 860 with the inspector) holds the three at 19 × 8 px, the side column's
~126 × 460 the three at 6 × 6, a quarter window's 185 × 150 the I/O page alone at 10 × 7. `memory_heatmap` § 11 sweeps
120-600 × 80-900 at 100 % and 150 %: inside the box, flush right, in order, apart, a taller box never fewer.

**In the map**: `layoutMagGridsOnMap` lays them out as the **fit** transform draws the box, in map units, again only when the
fit changes (a resize, a column shown or hidden, the UI scale, $0000 at the bottom), never on a zoom; each frame `magGridToScreen` takes them through the view's transform like every byte, so they
zoom, pan and clip. A grid drawn smaller than the floor is skipped. Pinned at the fit, zoomed ×4 on the I/O grid and panned
half out.

**Legibility**: captions "I/O  $C000-$C0FF", "Zero page  main", "Stack  aux bank 3  SP=$E7"; hairline seams from 6 px in that
direction, in a 1 px frame; ticks on every, every other or every fourth row as the height allows; the hovered row and column
lit. Each cell is `compose(liftForGrid(cell))`: a never-touched byte's background
raised to `52 + bg / 2`, every access level to `96 + level × 0.625` (0 stays 0, order kept, so the modes, filters and Freeze
read as on the map, pinned). Pointer, selection and SP are outlined **outside** the cell, 1.5 px over a dark 3 px halo,
visible on a 10 × 6 px cell. The minimap shows each grid in its place, from its own 16 × 16 texture; a click or drag there
moves the view.

**What they show**: the cells the CPU addresses now, `MemoryHeatmap::cellNow($0000)` and `($0100)` under the lock refresh()
takes, `heatview::aimMagGrids` pointing the grids there: aux `$8000-$81FF` while a Premium SoftCard //e inverts A15 with ALTZP
on; with ALTZP in aux, the bank the AUX column shows (RamWorks).

**A cell is its byte**: hover, click, shift-drag, double-click and right click do what they do on the map, in the byte's
bank, at any zoom. Go to, Back / Forward and the hottest bytes land on the byte's own row. The tooltip names the switch
(`AppleIoNames.h`; `$C0nX` named for the card in slot n, else the card's name and register), the zero page's symbol (labelled
bytes carry the map's blue corner tag) and, on the stack, SP, the first free byte `$0100 + SP`, read under the same lock,
kept while frozen, drawn only in the bank the CPU uses. The PNG includes the cells.

## Locating a byte

- Wheel zoom about the pointer (to 64 px a byte), drag to pan, Home / the expand button to fit. With **Fill** (default) a row
  fills the window's height at the fit. Address axes, the hovered page highlighted, a crosshair; the hex value from ~19 px.
- **Debugger labels** from 12 px, no value hidden: a blue marker in the byte's corner, the name in the cell's top margin when
  there is room, the whole name on a flag only for the byte under the pointer or the selection (looked up when the view
  moves, cached otherwise). Once the values show, region names move to a wider left gutter beside the page axis.
- A **loupe** in the tooltip below 16 px. A **minimap** while zoomed in: translucent, anything touched since Clear lifted,
  the view a bright rectangle; click or drag moves it, "-" folds it to a pill; it jumps to the upper corner while the
  selection, a Go to's byte or a dragging pointer would be under it.
- **The status line, always**: the byte under the pointer or the selection as `MAIN › HGR1 › $2A13`, its bank, label, value
  hex / decimal / ASCII, its last access of each kind, and **where it shows on the screen** (`heatview::screenSpot` /
  `describeSpot`, the inverse of `Memory::textRowOffset` / `hiResLineOffset`, pinned over every row, line and column, the 64 /
  512 screen holes included): text page, row and column, the 80-column column (AUX holds the even ones), the two lo-res rows;
  hi-res page, line 0-191, byte 0-39 and its dots, the DHGR dots (AUX the first 7 of 14).
- **Go to** an address, `bank:$addr` or a label (Ctrl+G, Cmd on macOS), or a click in the hottest list: the bank is shown, the
  view zooms until the value is readable, centres, selects and rings the byte.

## Inspecting and acting

- The inspector: CPU address and bank, where bank 1 really sits, region, screen spot, label, soft-switch name or slot, value,
  and per kind how long ago, how often and by which instruction (a button to the listing).
- Shift-drag selects a range: its summary and **Break on write / read** over it in the bank each byte answers in. Right click:
  BP / BPMR / BPMW / read-or-write by bank, Watch, the listing (also double-click / Enter), the Memory viewer, zoom, copy.
- Keys (window focused; listed in *Legend and controls*): arrows and Page Up/Down (move the selection), Esc, Enter, Ctrl+G, Alt+Left/Right, Home,
  + / -, **F** freeze, **C** clear.
- **PNG** of the map with its rails, 2 px a byte, `screenshots/`.

## Cost of the open window

`heatmap_ui_probe`, the real window (GL included) at 1500 × 860, three columns: **3.0-3.9 ms at the fit, 3.1-3.8 ms zoomed
in**, of which the copy under the lock + the paint is 2.8-3.5 ms (2026-11-28, M1, load average 5-13; an earlier unpooled
window measured 1.3 ms at 1180 × 720 on a quiet machine).

| Per 64 KB plane (GL-free, same conditions; the ROM column is a quarter) | ms |
|---|---|
| `heatCells` | 0.22 |
| `compose` | 0.35 |
| `smoothBackground` | 0.11 |
| `maxPool` to 230 × 256 | 0.54 |
| the glow's 64 × 64 pool | 0.13 |

What keeps it there: the fade is a table over the horizon, kept while the style holds; `compose` is integer tables; the glow
pools heat only; a column scrolled out of the view keeps its texture.

## Tests

- `memory_heatmap`: FT's colours bit for bit, background, fade and trail, POM2's palette, the glow, the fade table; the shown
  pages; regions; hit test, zoom; the options' round trip, old strings included; max-pooling at every width 1-256, per kind,
  the background filtered; the screen spot of every text and hi-res byte; § 11-13 above.
- `heatmap_ui_probe` (`make probes`): the app's fonts (`UiFonts.cpp`, shared with `main.cpp`) and theme, a //e program that
  clears HGR1 and loops between French Touch's markers, real contents (the //e ROM when `roms/apple2e.rom` is there, a text
  page 2, a picture on HGR2, pseudo-random code-like bytes at $6000, a zeroed buffer). It drives the window with its own mouse
  and keys and saves a PNG of each step, the FT palette last, checking: the three grids (hover `$C066`, click `$0010`, wheel
  on the I/O grid, click on the minimap over the zero page); the overview at 490 × 800, 700 × 400 and 380 × 700 (how many
  grids show, none past the column's edge, every toolbar control inside the window, the map under the toolbar, the View popup
  whole at 380); the zero page alone at 1500 × 860 and 490 × 800; a solo on the Stack caption and back; ROM & I/O hidden
  giving a pages column; hover, wheel, click, shift-drag, right click, Home, Go to a label, the minimap's drag, collapse and
  back, Alt+Left.
