# Page Inspector

What the read-only live view of the video pages shows, what it may not do, and its settings.

Files: `src/hgrpaint/PageMonitorView.*` (window body), `src/hgrpaint/PageMonitor.h` (rules),
`src/MainWindow_PageMonitor.cpp` (POM2's glue: draw, snapshot, settings)

Tools → *Page Inspector* (Debugging heading, under the Beam Inspector; palette `panel.pagemonitor`).
**It writes no byte and no soft switch**: a monitor that drove the display would break the double buffering it is there to
watch. A window of its own (owner); nothing passes between it and the [Paint editor](paint-editor.md). The idea is
fenarinarsa's page monitor, from French Touch's AppleWin fork (v1.29.15v100FT).

- **Panes**: Split (A and B side by side, at the same scale so their rows line up) or one. Each has ONE combo above its
  picture: the **page on screen**, the **page not displayed** (the same mode on the other page, where a double-buffered
  program draws its next frame), or a picked page: HGR / GR / DHGR / DLGR / TEXT, page 1 or 2 (TEXT in 40 or 80 columns
  from the machine's 80COL, with its own character generator; the double modes only with an aux bank).
- **Page on screen** is `hgrpaint::scannedVideoPage`: PAGE2 picks the scanned page only with 80STORE off ([B] Sather,
  *Understanding the Apple IIe*, Table 8.7). A status line says what the machine shows (mode, page, MIXED's four text
  lines, 80STORE) and what each pane shows.
- **Defaults** (owner, 2026-11-29): **split**, A on the page on screen, B on the page not displayed: the
  double-buffering pair. A user who unticks Split keeps it unticked.
- **Toolbar**: Split, Stack vertically (split only), Colour (off = monochrome), Zoom (Fit, or 1x-4x of 280 x 192, the
  panes then scrolling).
- **Hover** (`monitorCellAt`): the byte under the mouse in either pane (address, main or aux, value, x / y in that mode's
  own grid, and the byte column) in a tooltip. Grids: 280x192 HGR, 40x48 GR, 560x192 DHGR, 80x48 DLGR, 40/80x24 TEXT. In
  split view a cross marks the same point on both pages and the tooltip gives both bytes; a single page is left unmarked.
- **Lock discipline**: each frame the window is visible it copies 64 KB of main RAM (+ the //e's aux bank) under one
  `lockState()` into the snapshot buffers the editors also use, and reads the video switches under another
  (`Pom2HgrPaintHost::liveVideo`). Decoding and rendering run on the copies, unlocked. A tab hidden behind another takes no
  copy.
- **Code**: `PageMonitorView` is portable (ImGui + `IHgrPaintHost`: the host's render pipelines and textures, so its
  pictures are the screen's). `PageMonitor.h` holds the page list both windows share (`kVideoPages`), `PaneChoice` /
  `followPane` / `pickPage`, the defaults, the settings form (`encodePane` / `decodePane`) and `monitorCellAt`. Rendering
  goes through `Pom2HgrPaintHost`'s scratch display, the only part in common with the editor; it takes the live machine's
  FLASH phase and, on a PAL //e, its PAL colour encoder (`setFlashPhaseOverride` / `setPalEncoderOverride`), so a pane
  blinks and colours like the screen (docs/dev/ui-text-editor.md § Text editor: page, tools, files, Canvas).
- **Identity**: the display name is the `PanelCatalog.h` row's title and nothing else. The window is
  `<title>###PageMonitor`, docked and selected by the layouts as `PageMonitor` (ImGui hashes only what follows `###`), so a
  rename is one string and keeps the docked place.
- **Settings**: `show_page_monitor` (the catalog's), `page_monitor_split`, `page_monitor_a` / `page_monitor_b` (follow x
  100 + mode x 10 + page: 100 = on screen, 201 = not displayed, 41 = TEXT page 2 picked; a value the host cannot draw falls
  back to the default), `page_monitor_zoom`, `page_monitor_vertical`, `page_monitor_colour`.
- **Layouts**: Basic Dev docks it as a tab behind the Apple II Screen; the other presets in the side group.
- **Pinned** by `page_monitor_policy` (the page list, the defaults, what a pane follows incl. TEXT and 80STORE, the
  settings form and its fallbacks) and `dhgr_paint_model` (`scannedVideoPage`, `monitorCellAt`); drawn by
  `paint_ui_probe`.
