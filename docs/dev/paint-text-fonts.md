# Paint editor: Text tool and fonts

How the Paint editor's Text tool takes keys, loads TrueType / BDF / picture fonts, and turns glyphs into dots.

Files: `src/hgrpaint/HgrPaintEditor_Text.cpp` (keys, stamp, ghost), `src/hgrpaint/HgrPaintEditor_Font.cpp` (font list,
settings, popups), `src/hgrpaint/PaintFont.*`, `src/hgrpaint/TrueTypeFace.*`, `src/hgrpaint/FontLibrary.*`,
`src/hgrpaint/TextToolPolicy.h`, `src/MainWindow_HgrEditors.cpp`

## Font sources

The built-in 8x8, the running machine's characters, or a loaded font: TrueType, BDF, or a picture cut into cells. Text
works on HGR and DHGR pages (fat 140-px glyphs on DHGR); on GR / DLGR the panel says "Text needs an HGR or DHGR page".

- `PaintFont` makes one-bit glyphs of any of them and lays a string out. `drawTextPreview` ghosts exactly what Stamp will
  draw, through the same `layoutText` and the same column snap. A BDF cut short loads what it has, and the panel says how
  many of its characters were read.
- **`TrueTypeFace` is POM2's own reader, not stb_truetype** (which ImGui carries): stb says of itself that it must not be
  given an untrusted file, and a damaged download would take the running machine down. Every read is bounded; a composite
  has a depth and a budget (every component met counts, past the depth limit too); points are capped; a glyph whose scan
  would visit too many edges or whose box exceeds 16 em² (`kMaxBoxEm2`, grade F, the survey is in the comment) stays
  blank, its advance kept.
- Glyphs are cut from 8x8-sample coverage at the Weight slider's threshold. No hinting, no kerning, no CFF: an `.otf` with
  PostScript outlines is refused by name, one with TrueType outlines loads.
- Typed text is UTF-8: the built-in font reaches its CP437 half by code point.
- **Picture sheets**: `SheetLayout::codePage`, Latin-1 or CP437 (the built-in font's); a 256-cell sheet from code 0
  guesses CP437.
- **Apple II characters**: `PaintFont::fromAppleCharset` over `IHgrPaintHost::characterSetGlyphs(0)`: ASCII from the
  normal codes `$A0-$FE`, 7 x 8; absent when the host has no character sets.
- **Bundled**: `IHgrPaintHost::bundledFonts()` (default empty); POM2 offers `fonts/DejaVuSans.ttf` and
  `DejaVuSansMono.ttf`, never the icon font.
- **One fallback** (`PaintFont::glyph`): the character, else the other case of the letter, else a BDF `DEFAULT_CHAR`, else
  "?", else a blank. A space is never "?", and a TrueType font's `.notdef` box is never drawn. The panel counts the
  characters the font lacks (`missingCount`).

## Keys (`routeTextKey`, pure, tested)

- With a caret placed, every typing key goes to the text whether the box has the focus or not: after a click on Stamp, a
  colour, a slider or the list, the next letters must not become tool shortcuts (L = Line).
- Enter stamps, or on an empty box moves the caret a line down. Esc empties the text, a second Esc lifts the caret.
  Ctrl+Z / Ctrl+Y undo and redo the stamps while the box is empty.
- **Trap**: ImGui trickles a character one frame behind its key, so the editor blocks the tool letter on the KEY
  (`typingKeyPressed`) and types the character from `InputQueueCharacters` when the box is not focused. The refocused box
  puts its cursor at the end (ImGui would select all).
- Ordinary carets rescale on width changes (HGR 280 / DHGR 140 / DLGR 560).
  **Fit to page** can place the pen outside the canvas. Keep that fit through GR and DLGR,
  then recompute it on a change to another text width. Stamp, a new line, a manual placement
  or a font change ends the fit. The `grouik_type` test checks the resulting page bytes.

## Colours

Every lit point is plotted, and the model's `snapColumn` moves it to the colour's parity (`textStampColumn`). Skipping the
points on the other parity would lose 1-point stems ("l", "i", "!" in violet). The snap only adds points.

## Finding fonts (`FontLibrary`)

- `isFontFileName`; the settings string (`v2 source px threshold cellW cellH first invert proportional codepage path`; the
  form without `v2` still parses, its sheets as Latin-1); the recent list (8, de-duplicated by path, each with its
  settings); `fontFolderCandidates` (macOS, Windows, Linux; empty in the browser, where "System fonts..." is not built).
- `scanFontFolders` lists FILE NAMES only, when the popup opens (4000 files, 5 levels, no folder link followed);
  `fontNameMatches` takes every word, case ignored.
- `peekFontOutline` reads the first 16 bytes (and a collection's first font tag) for the rows on screen only, to grey a
  CFF font. The sample line of the selected font is read on a selection change, for a file up to 8 MiB.
- **Drop** (`MainWindow::routePaintFontDrop`): a font file dropped anywhere opens the editor on the Text tool
  (`HgrPaintEditor::offerFontFile`); a picture only when dropped on the editor showing its Text tool
  (`takesFontPictureDrop`).

## Settings and tests

`hgr_paint_font`, `hgr_paint_font_recent`, `hgr_paint_font_dir` (fonts keep their own folder, D4), read at the tool's
first use; nothing in a session file. A remembered font whose file moved is said once under the list and forgotten.
Pinned by `paint_font`; the window and the keys end to end by `paint_ui_probe`.
