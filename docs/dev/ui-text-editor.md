# Text editor: page, tools, files

How the Text Editor window edits a TEXT page of the running machine: which page,
how it is drawn, the tools, the file formats, the settings and the tests.

Files: `src/textpaint/TextEditor.cpp`, `src/textpaint/TextEditor_Layout.cpp`, `src/textpaint/TextPageModel.h`, `src/textpaint/TextPageFiles.h`, `src/MainWindow_TextEditor.cpp`, `src/Pom2HgrPaintHost.cpp`, `src/hgrpaint/IHgrPaintHost.h`, `src/hgrpaint/HgrPaintModel.h`

Companion pages: [typing and key ownership](ui-text-editor-typing.md),
[import a picture](ui-text-editor-import.md),
[Keep on screen](ui-editor-page-hold.md) (shared with the Paint editor).

Tools → Creative tools → *Text Editor* (palette `panel.texteditor`). Requested by
Grouik (French Touch, 2026-12-02): edit a TEXT screen in real time. Owner ruling:
a window of its own, not a fifth Paint mode, whose tools (lines, patterns,
palette bits) mean nothing on a character grid. The window is
`<catalog title>###TextEditor`; the layouts dock it as `TextEditor` in the side
group.

## Which page

- TEXT ($0400) or TEXT2 ($0800); 40 columns, or 80 (the aux byte left of the main
  one) when the host has an aux bank.
- Picking a page or width edits it and **writes no switch**: a program that sets
  its mode once would keep what the editor set. It clears the history, whose
  addresses are absolute.
- **A true open follows the screen**: typing into a page that is not displayed
  (or at the wrong width) changes nothing visible, silently. A true open is the
  window's open flag going false → true (`TextEditor::noteWindowOpen`, called
  every frame by `MainWindow_TextEditor.cpp`), never a docked tab coming back to
  the front or a collapsed window expanded: a frame without a draw is not an
  open, and treating it as one would switch the page and wipe the undo history.
  - `render()` then takes the page and width shown (`textpaint::pageToOpenOn`,
    from `hgrpaint::scannedVideoPage`; 80STORE accounted for; mixed graphics
    counts, its rows 20-23 being text). Status: "Opened on the page on screen: …".
  - Not when a page / width button or "Keep on screen" was pressed since POM2
    started (`pickedByHand`, never saved, not cleared by a reset, a profile
    switch or a session load), and never over an undo history.
  - The page opened on is transient (`openedOn`): the saved preference stays the
    last pick. With graphics or a card's picture on screen the saved pick stays.

## When the program takes the page back

The guest may turn 80STORE on (the 80-column firmware does), flip PAGE2 or change
the mode. The editors do not fight it: no switch is re-applied behind the
program's back, and editing keeps targeting the picked page in memory. The Paint
editor says nothing (a notice would blink with every page flip). The Text editor
says it in its top bar (`textpaint::pageOnScreen` / `pageOnScreenNote`):

- "Not the page on screen: the Apple II shows page 2 in 80 columns"
- "The screen shows graphics: this page is in memory only"
- "Mixed graphics: only rows 20-23 …"
- "The screen shows a card's own picture …": a Videx Videoterm under TEXT + AN0
  on a ][ / ][+, an UltraTerm, a VidHD. `LiveVideo::cardPicture`, from
  `Apple2Display::cardVideoOnScreen` of the last frame, handed over with
  `setLiveDisplay`.

It reads the live switches every frame, no pick needed, but speaks only once the
page has been off the screen for 30 UI frames (0.5 s at a 60 Hz UI, longer at a
lower rate), so a page-flipping program does not blink it.

## Canvas

- Drawn by the host's own text pipeline (`renderTextPage`, the Page Inspector's
  seam) with the machine's current character generator and ALTCHARSET.
- **Flashing codes flash in step with the screen.**
  `Apple2Display::textFlashPhase(const Memory&)` is the one rule, also used by
  `render()`: the //e's emulated frame count / 16 (MAME's `frame_number() & 0x10`,
  [D] as `Apple2Display.cpp` cites it), the ][ / ][+'s 2.18 Hz 555 in emulated
  time. The host reads it off the LIVE machine (`IHgrPaintHost::textFlashPhase`)
  and hands it to the never-clocked scratch display
  (`Apple2Display::setFlashPhaseOverride`). Emulated time: a paused machine
  freezes the blink, the speed menu scales it.
- The character grid, the import preview (`textpaint::shownGlyph`) and the Page
  Inspector's TEXT panes blink with it. Second phase of a flashing code: on a //e
  generator the glyph at `$80 | (code & $3F)` ([B] Sather, *Understanding the
  Apple IIe*, p. 8-13: flash switches the ROM address); on a 2 KB part the first
  with every row XOR $7F. FIRST phase, which the glyph table and the matcher
  hold: the inverse look on a //e generator (code & $3F), the dump's own
  normal-looking glyphs on a ][ / ][+ part.
- A dual-bank generator (an 8 KB international or French Touch part) is drawn in
  the bank the machine's AN2 selects.
- On a PAL //e the colours come out of its encoder like the screen's: the scratch
  display takes the live machine's answer (`Apple2Display::setPalEncoderOverride`
  fed `palEncoderFor(live)`, under the lock, in `renderScratch`, so the Paint
  editor's canvases and the Page Inspector too). The scratch Memory itself stays
  NTSC.
- Zoom ladder + Fit, which follows the window; zooming a scrolled canvas keeps the
  point under the wheel in place (`hgrpaint::zoomAnchorScroll`, shared with Paint).

## Attribute and ALTCHARSET

Bottom bar: Normal, Inverse, Flash. Under ALTCHARSET the third reads
**MouseText**: codes $40-$5F are MouseText there and nothing flashes ([B] Apple
IIe Technical Reference, display character sets). MouseText takes
`@ A-Z [ \ ] ^ _` (the glyph's index); a 1983 //e shows inverse capitals at those
codes, which the tooltip says.

The **ALTCHARSET** checkbox shows the machine's switch and sets it ($C00F / $C00E,
`IHgrPaintHost::setAltCharSet`; greyed on a ][ / ][+). It is a switch, not an
edit: Undo leaves it alone. A character the set cannot show in the chosen
attribute is refused with a status line, never folded silently, except lower case
on a set without it, which folds to capitals as the firmware does.

## Tools

| Tool | Does |
|---|---|
| Text | types: [its page](ui-text-editor-typing.md) |
| Pencil | stamps the current character |
| Eraser, right drag | blanks: spaces $A0 |
| Fill | the 4-connected run of equal codes |
| Eyedropper, Alt+click | picks the code |
| Select | copy / cut / paste a block of cells, Fill or Blank it; the floating paste is drawn by rendering the page with the block in place |
| Clear page | spaces |

The **character grid** draws all 256 screen codes with the machine's glyphs
(`characterSetGlyphs(0, ALTCHARSET)`, refreshed twice a second so a character ROM
swapped from the toolbar shows up); a click makes the code current or, while
typing, types it. The status line gives x (column), y (row), byte=$addr (aux /
main in 80 columns), the screen code, its character (a national set's letter
where it redrew one) and attribute.

**Screen holes are never written**: only the 960 cells are addressed
(`textpaint::cellOffset`, largest offset $77 in its 128-byte group), and `poke`
refuses a hole address anyway. `everyByteIsACellOrAHole` pins it against the row
table: 960 cells + 64 holes = 1 KB.

## Files

- Load / Save a raw binary named `NAME#06AAAA` (`HostFileTag.h`: type $06 BIN, aux
  = the load address $0400 / $0800), re-tagged with the CURRENT page's address
  whatever name it was loaded under.
- **80 columns are TWO 1 KB files**, each a BIN that BLOADs at the page:
  `NAME#06AAAA`, the main half (odd columns), and `NAME.AUX#06AAAA`, the aux half
  (even columns). A ProDOS user BLOADs the aux half with 80STORE and PAGE2 on, so
  it lands in aux memory; page 1 only, since 80STORE does not switch $0800-$0BFF.
  One 2 KB file under that tag would BLOAD over $0800-$0BFF.
- Load still reads the old single 2 KB form when there is no companion beside the
  chosen file. With a companion, both files must be 1 KB. Load takes either half
  and reads the other beside it under the PICKED file's tag, so a pair saved from
  page 1 loads into page 2 (`TextPageFiles.h`, pinned by `text_art`).
- A load is one undo step and writes no hole. A save whose tag retargets the typed
  name, or whose `.AUX` half exists, asks before replacing.
- Both 80-column outputs come from the two RAM banks copied for the editor frame.
  Save stages both files before publication; if the second commit fails it
  restores the previous main half or removes the newly created one. Each
  publication is its own filesystem operation.
- Native picker, else a small built-in browser (the browser build).

## Undo and restarts

A machine restart **empties the undo history** in both editors: its bytes describe
the machine that was, and an Undo after a session load would poke them into the
new one (over a program at $0801, say). What counts as a restart:
[Keep on screen § Release](ui-editor-page-hold.md#release).

## Host seam

`hgrpaint::IHgrPaintHost`, the Paint editor's, with a "Text editor" block of
defaulted virtuals so a host without them still links: `characterSets`,
`characterSetGlyphs`, `renderTextPageInSet`, `textFlashPhase`, `setAltCharSet`,
`machineRestarts`, `holdShownPage`, `releaseShownPage`, `holdOwner` /
`setHoldOwner`. `Pom2HgrPaintHost` implements them. `MainWindow_TextEditor.cpp`
tells it what the machine's set is CALLED (`setRunningCharSet`: the toolbar's
catalogue pick, or the profile's file; the import dialog's first row; never the
national letters, which are read off the glyphs) and which display is the screen
(`setLiveDisplay`).

## Settings

| Key | Value |
|---|---|
| `show_text_editor` | the catalog's |
| `text_editor_page2`, `text_editor_col80` | the PREFERENCES: the last pick, never the page a true open followed. Kept as saved; the live view is 40 columns on a machine without an aux bank and widens again on one that has it (settings are restored before the profile is applied) |
| `text_editor_zoom`, `text_editor_fit`, `text_editor_char`, `text_editor_dir` | view, current character, folder |
| `text_editor_attr` | 0 normal, 1 inverse, 2 flashing / MouseText; anything else is normal |

## Tests

- `text_art`: the page and its holes, the screen codes both ways, the flash rule
  (which codes blink, the second phase the first inverted), the allowed-code lists
  (no lower case on a ][+ list, never a flashing code, MouseText only on request),
  every allowed glyph recovered from a picture of itself in 40 and 80 columns, a
  ][+ part's repeats coming back as the canonical codes, a flashing glyph as its
  steady twin, the tones, the framing, the page bytes, DEL as `#`, the national
  set read off the glyphs, a card's picture on screen, the typing-run rule.
- `text_editor_keys`: the editor driven through an ImGui context with no backend
  and a fake host. Keys in its own modals reach nothing, a no-op key starts no
  run, a hidden tab keeps its page and history while a true open follows the
  screen, Ctrl+V ends the typing, a key mid-drag is ignored, stale status lines go.
- `page_monitor_policy`: page 2 under 80STORE, the page-left-the-screen notice
  (exactly when the shown page differs from the picked one, per cause, never
  blaming 80STORE on a ][ / ][+), `zoomAnchorScroll` whatever the scroll, and the
  [page hold](ui-editor-page-hold.md#tests).
- `paint_ui_probe` (manual) draws the `text_*` PNGs: the cursor, a clip with a long
  status, zoomed, 80 columns page 2, the import dialog, ALTCHARSET on while typing
  and in the import. It also checks the REAL host, which a ctest cannot build (it
  links GL and the native file dialog): `characterSetGlyphs` /
  `renderTextPageInSet` on the built-in glyphs (no ROM is tracked),
  `holdShownPage` writing no switch while the page is shown nor while suspended,
  and a reset moving the restart count so a hold armed before it is refused.
