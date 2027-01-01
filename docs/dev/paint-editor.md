# Paint editor: architecture, machine access, window

How the HGR / GR / DHGR / DLGR Paint editor is built, when it touches the machine, and how its window is laid out.

Files: `src/hgrpaint/`, `src/Pom2HgrPaintHost.*`, `src/PaintDisplayHold.h`, `src/PaintCardBatcher.h`,
`src/MainWindow_HgrEditors.cpp`

Tools → *Paint Editor* / *HGR Sprite Editor*. Other pages: [canvas tools, clips, fill](paint-canvas-tools.md),
[patterns](paint-patterns.md), [shades](paint-shades.md), [text and fonts](paint-text-fonts.md),
[DHGR / DLGR and image import](paint-dhgr.md), [sprite editor](paint-sprite-editor.md),
[Page Inspector](inspector-page.md) (a separate window; nothing passes between it and the editor).

## Module boundary

- `src/hgrpaint/` (canvas, tools, undo, clipboard, and the ii-pix-style image importer with CAM16-UCS perceptual
  dithering) is **the portable module shared verbatim with POM1**. It talks to the emulator only through
  `hgrpaint::IHgrPaintHost`; POM2's side is `Pom2HgrPaintHost`.
- > **Changes to `hgrpaint/` and `hgrsprite/` must be mirrored into POM1's copies**: a fix that lands only here makes
  > the two diverge silently.
- **Window identity**: titled "Paint Editor" but its id stays `HGR Paint Editor` (`Paint Editor###HGR Paint Editor`).
  `imgui.ini` and `applyDockLayout`'s `DockBuilderDockWindow` look the id up, and POM2's ImGui hashes only what follows
  `###`, so saved layouts still find it.
- Eight pages: HGR, GR, DHGR, DLGR, each page 1 or 2, from the list shared with the Page Inspector
  (`hgrpaint::kVideoPages`, `PageMonitor.h`). The double modes show only if `host->supportsDhgr()` (IIe-class).

## The machine's display belongs to the program

- **A page pick never writes a switch**: it edits the page and leaves the screen, and every switch the program reads
  back, to the program (a program that sets its mode once would otherwise keep the editor's). The editor says nothing
  when the program takes the page off the screen (owner; the Text editor too): a notice would blink with a program
  flipping its pages (HGR/HGR2, DHGR/DHGR2).
- Only the opt-in View ▸ **Keep this page on screen** writes switches (off at every launch, never saved). It acts on a
  loss only, and only while the machine runs freely. One hold per host: released by a reset, a profile switch, a session
  load, any time jump, hiding or closing the window, or the Text editor taking it.
- `PaintDisplayHold.h` (header-only, so `paint_editor_display` runs it over a real controller without GL) writes only
  the switches `hgrpaint::pickSwitches` names that differ from the live ones, as a change by hand. Before each write it
  keeps what the program set (`hgrpaint::HeldDisplay`), and puts that back when it lets go
  (`IHgrPaintHost::releaseShownPage`). `pickSwitches` is pinned by `page_monitor_policy`.
- **Page 2 under 80STORE**: PAGE2 then switches page 1 between main and aux RAM instead of picking the displayed page
  ([B] Sather, *Understanding the Apple IIe*, Table 8.7). So when the hold shows page 2 (HGR2, GR2, DHGR2, DLGR2) with
  80STORE on, it switches 80STORE off first. Page 1 and a ][ / ][+ are untouched.
  See docs/dev/ui-text-editor.md § Text editor: page, tools, files.

## Writes to the machine

- `PaintCardBatcher` coalesces bulk edits (fill, paste, undo, import) into one `stateMutex` hold. Freehand strokes stay
  unbatched, so they appear live on screen.
- Bytes land through `Memory::writeRamUnchecked` (main) or the raw aux bank (DHGR), deliberately bypassing
  80STORE / RAMWRT: the editor always edits the plane it says it does.
- **Strokes nest exactly, by a counter, not a bool** (`beginStroke` / `commitStroke`): a second stroke can
  open during a batched shape drag (Ctrl+X / Ctrl+C), and with a bool the outer `commitStroke` would skip `endBatch()`,
  leaving the batcher stuck at depth 1: every later poke queued, the canvas updating while the Apple screen stays frozen.
  Copy, Cut and Paste also flush an open drag first.
- An editor action that writes nothing (an empty batch, a page pick) is not a "change by hand": it ends no input
  recording and adds no replay barrier (pinned by `paint_editor_display`, and by `paint_ui_probe` against a real
  recording).
- **Undo history**: a machine restart (reset, profile switch, session or snapshot load, rewind, Step Back) empties it:
  its bytes belong to the machine that was. Undo and redo repeat until the history runs out or a conflicting change needs
  a new keypress. On that press, group repeated edits by the full address
  in `ByteEdit`, including bit 16 for auxiliary memory. Compare each plane
  independently with the final stroke value for undo or the initial value for redo.
- A double mode left selected on a machine without one falls back to HGR, and its pick writes nothing.

## Canvas rendering

- A private, never-clocked IIe `Memory` + `Apple2Display` pair (`renderScratch`): page bytes staged at $2000 / $0400
  plus the soft switches of the regime (HGR, GR, DHGR, DLGR, TEXT 40 and 80), rendered with the picked canvas pipeline
  (ColorNTSC by default) or MonoWhite (mono preview, decay 0, so no ghosting). The scratch's cycle counter never
  advances, so its video-event log never publishes: always the fast `renderInternal` path, pixel-identical to the live
  screen.
- Pipeline selector (host `canvasPipelines()`): NTSC, Medium, 4-bit, Chat Mauve RGB, and the two composite demods
  (AppleWin Monitor, OE-CPU), which is how the NTSC-8-px import is previewed faithfully. ChatMauve HGR's native 560-wide
  frame80 output is pair-averaged to the 280 canvas.
- **PAL //e**: the canvas shows the PAL encoder's colours, like the screen, and so do the 16 GR / DHGR swatches and the
  DHGR fringing overlay's block colours (`IHgrPaintHost::canvasBlockColours`, the encoder's palette for the three LUT
  pipelines; against the NTSC table the overlay would outline every coloured pixel). Pinned by `dhgr_paint_model` § 3b.
- **Mono lo-res**: `renderLoRes` / `renderLoResDouble` render nibbles as their repeating 14 MHz bit patterns through the
  phosphor in the Mono* modes (absolute-sample indexing, the same rule as `fillCompositeSignal`); pinned in
  `dhgr_paint_model`.

## Keys

A focused Paint editor owns its own keys (Ctrl+Z/C/X/V and the tool letters do not reach the guest); click the Apple II
screen to type to it. The status line says where the keys go. The rule for both editors is in
docs/dev/ui-text-editor.md § Text editor: page, tools, files, Typing.

## Window layout

- Page row and toolbar (file, undo / redo / clear, zoom, a **View** menu with grid, seams, NTSC colour and its pipeline),
  side panel (tools, the current tool's options, navigator), canvas, palette, status line. The DLGR status line names the
  byte's bank (aux for the even block columns).
- Every row wraps to the window (`PaintLayout.h`: `layout::Flow`, groups kept together; `elideMiddle` for paths and
  messages, whole in a tooltip). Every size is in font units, so a UI zoom scales it; the side panel's width is computed
  from the font, and the bottom strip's height is measured each frame.
- Code: `HgrPaintEditor_Layout.cpp` (the window and page row), `HgrPaintEditor_Dialogs.cpp` (file browser, import
  preview: font units, never larger than the screen, the import buttons outside its scrolling body),
  `HgrPaintEditorTables.h` (zoom ladder, colours, patterns, tool icons).
- **Zoom**: **Fit** is a mode, not a rung: the page fills the canvas area at whatever scale that takes and follows the
  window; a zoom step leaves it for the ladder (`fitToWindow`, `zoomStep`; setting `hgr_paint_fit`). Wheel and pinch zoom
  of an already scrolled canvas keep their anchor (`zoomAnchorScroll`, pinned by `page_monitor_policy`).
- **Magnifier** (`HgrPaintEditor_Magnifier.cpp`): `renderCanvasArea` splits the area between `renderCanvas` (the only view
  that takes a tool) and the page at a whole number of points a dot, below 1x when it does not fit. Both show the one
  texture uploaded this frame. `pageOverview` draws the frame and moves the canvas; the Navigator uses it too, and hides
  while the magnifier shows. Side by side from 40 em of width, else stacked, else the canvas alone. Settings
  `hgr_paint_magnifier`, `hgr_paint_magnifier_split` (percent). Pinned by `hgr_paint_editor` (testMagnifier); pictures
  from `paint_ui_probe` (`b2_magnifier`).

## Files

- Raw page dumps and PNGs are committed by the host's `publishBytes` and `savePng` (`prepareTempPath`, temp file, then
  `replaceFileAtomic`); sprite, ASM and 80-column text files by `saveBytes()` (`writeFileAtomic`). Never `fopen("wb")` in
  place: a full disk would truncate the file and still report success.
- PNG encoding uses `stb_image_write`. `Pom2HgrPaintHost.cpp` exports the stb implementation shared by
  `HgrImageDecode.cpp` and `PanelTexture.cpp`.
- `browseDir()` homes to `prodos_folder/`, and `buildVolumeFromFolder` parses `NAME#TTAAAA` tags (type and aux / load
  address, pinned in `prodos_volume_smoke`): the tagged default save names make pictures BLOAD-able by name in the
  synthesised ProDOS volume. The default name always takes the CURRENT page's tag (a name loaded in another mode loses
  its own). Only a suffix recognized by `hostFileTagLength` counts as a
  tag. Embedded hashes in the drawing name survive a page change.
- `lastImageName` holds just the basename and changes only after success.
  The file browser keeps a provisional choice in `browserSaveName`.
  Both pickers use `resolvedSaveTarget` before overwrite confirmation.
  A selected existing file keeps its name. The next raw suggestion
  strips a PNG extension regardless of case. See `grouik_save`.
- DLGR is a 2 KB aux + main pair, tagged typeless, `NAME#000400`: one 2 KB BLOAD at $0400 would spread aux and main over
  both text pages and their screen holes, and BLOAD refuses a typeless file.
- **Screen holes**: GR / DLGR bulk operations mask $x78-$x7F per 128-byte group (peripheral scratch); text-page loads go
  through hole-skipping pokes.
- Settings `hgr_paint_*`: mode, page, zoom, fit, NTSC, pipeline, dir, fonts, pen and patterns.

## Tests and probe

- `hgr_paint_editor` drives the real editor headless (ImGui with no renderer, through `HgrPaintEditorTestAccess`, a
  friend), so the canvas code runs in ctest. Not driven yet: the three DLGR shadow sites ([DHGR](paint-dhgr.md)) and
  `clipUsableHere`: `docs/backlog/architecture-tooling.md` § ARCH-008.
- `paint_ui_probe` (`probes` target): the editor with POM2's real host at 1500x900, 1180x760, 960x640 and 800x560, UI
  zoom 1.0 and 1.5, in every layout state (tools, DHGR, GR, the View menu, both dialogs), then the Page Inspector at the
  same sizes (`monitor_*`: one pane on TEXT, one following the screen, the split with and without the mouse over pane A,
  the split at 2x). PNGs under `probeOutDir()/paint_ui`. It fails when one of the editor's windows clips its content,
  needs a horizontal bar (the canvas excepted) or hangs off the screen.
