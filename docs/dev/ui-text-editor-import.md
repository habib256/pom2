# Text editor: import a picture

How a picture becomes a text page: the matcher, the character set matched
against, the codes allowed, and what Apply changes.

Files: `src/textpaint/TextEditor_Import.cpp`, `src/textpaint/TextArt.cpp`, `src/textpaint/TextArt.h`, `src/textpaint/TextPageModel.h`, `src/CharRomCatalog.cpp`, `src/Pom2HgrPaintHost.cpp`

Ported from POM1's *Image to Apple-1 Text* converter (same author, same licence;
credit to RDK Apple-1's Photo → ASCII kept in the header). Window:
[Text editor](ui-text-editor.md).

- **Matching**: SHAPE against the real glyphs (blurred, so near misses score) or a
  DENSITY ramp computed from them; Floyd-Steinberg over cells, invert, brightness /
  contrast / gamma, the 4:3 frame dragged and zoomed on the original.
- **For the Apple II**: any of the 256 codes the caller allows, the INVERSE glyphs
  too (on by default: the Apple II draws dark on lit, which doubles the shapes and
  lets a cell be fully lit), all 40 columns of the last row (the page is poked,
  nothing scrolls), and 80 columns over a 560-dot grid.
- POM1's BASIC / 6502 outputs are dropped; *Copy as text* stays and writes DEL
  ($FF) as `#`.
- Apply writes screen codes, one undo step.

## Character set

- The user picks the generator; the default is the running machine's. The list is
  `CharRomCatalog`'s rows (the toolbar's picker), each read with
  `Memory::loadCharRom` (CharRomDump.h's decoders) into a private `Memory`, its
  glyphs taken off the scratch display's own render
  (`Pom2HgrPaintHost::characterSetGlyphs`). Absent dumps are greyed, "not in
  roms/". The **preview** is drawn with the CHOSEN set (`renderTextPageInSet`).
- Two different mismatches are said apart:
  - the GENERATOR (a ROM) is beyond Apply's reach: when it is not the machine's, a
    warning says the page will look different there;
  - the HALF of it (ALTCHARSET, a soft switch) Apply can set: the tick "On Apply,
    switch the machine's ALTCHARSET on/off to match" (default on, greyed with the
    reason on a ][ / ][+), part of the SAME undo step (an `Edit` with
    `kAltCharSwitch` instead of an address: Undo puts the switch back with the
    bytes). Unticked, a differing ALTCHARSET is warned about with what it will show
    instead; the status names the switch only when it really happened.
- For the running machine's own set the ALTCHARSET half exists only on a
  //e-class machine (a //e dump on a ][+ has none to select). Its name is what is
  LOADED: the toolbar's pick becomes the machine's set only once the file loaded
  (`MainWindow.cpp`).
- Apply and *Copy as text* are disabled when the chosen set cannot be read (the
  page would be blanked). A failed set is not read again on every flash phase: the
  host remembers it until the dialog reopens.
- The dialog's textures are destroyed at the start of the frame AFTER it closed,
  never in the frame whose draw list uses them.

## Codes allowed (`textpaint::allowedCodes`, graded in `TextPageModel.h`)

| Codes | When |
|---|---|
| normal $A0-$DF | always; first in the list, so a tie goes to them |
| lower case $E0-$FF | only on a set that has it ([C] read off the dump: `charRomHasLowercase`) |
| inverse $00-$3F | option, on |
| inverse lower case $60-$7F | under ALTCHARSET |
| MouseText $40-$5F | under ALTCHARSET, on request, when the set has it ([C] `hasMouseText`: the alternate $40-$5F are not the inverse capitals) |
| flashing codes | **never**: the first phase IS the inverse twin on a //e (the normal one on a ][+), so they add no shape, and with the inverse glyphs off they would put blinking cells where inverse ones were refused |

Options: inverse glyphs, upper case only, ALTCHARSET, MouseText.
Pinned by `text_art` ([Tests](ui-text-editor.md#tests)).
