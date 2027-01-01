# Text editor: typing, and who gets the keys

What a key does in the Text editor, which keys reach the guest from a focused
editor window (Text and Paint), and when a host Alt is Open- / Solid-Apple.

Files: `src/textpaint/TextEditor.cpp`, `src/textpaint/TextPageModel.h`, `src/hgrpaint/PaintLayout.h`, `src/HostAltKeys.h`, `src/keyboard/KeyRouting.h`, `src/KeyChord.h`, `src/main.cpp`, `src/MainWindow_Input.cpp`

The window itself: [Text editor](ui-text-editor.md).

## The cursor (`Tool::Type`, "Text" on screen)

- Click a cell, then type; a full row goes on to the start of the next. Arrows
  move, Return goes to the next row at the column clicked, Backspace steps back
  and blanks, Delete blanks.
- **End of the page**: the page does not scroll. The last cell written leaves the
  cursor PAST it (`textpaint::TypingCursor::pastEnd`, a red bar after the cell);
  further keys write nothing and the status says "The page is full …". Return on
  the last row stays put with the same line; Backspace from past the end blanks
  the last cell; Left / Up step back in.
- **With the Text tool selected every key types**: a printable key with no cursor
  on (before any click, after Esc, a file dialog or a lost focus) places it: under
  the mouse when over the page, else where it last was, else the top-left cell
  (`textpaint::cursorForFirstKey`), and types there. The letters T P E F I S G and
  +/- are shortcuts only while another tool is selected.
- **Esc ends the typing; a second Esc leaves the Text tool** (back to the last
  other tool, Pencil at first; the status says the letters are shortcuts again).
- **The character grid types**: with the cursor on, a click types that code at the
  cursor and keeps the Text tool: the way to enter inverse, flashing or MouseText
  glyphs no key types. With the cursor off it makes the code the Pencil's.

What ends the typing: Esc, another tool, Ctrl+V (the floating paste takes the
arrows, Return and Esc), the window losing the focus, to another window or to one
of its own pop-ups (file browser, import dialog:
`ImGuiFocusedFlags_NoPopupHierarchy`, and `openFile` / `openImport` end it too),
or the window closed or hidden.

**A pop-up of the editor holds the keyboard but gives the page nothing**
(`ownFocus` in `handleKeys`): otherwise the first-key rule would turn the cursor
back on and poke the letters typed in the dialog.

**During a drag** (Pencil / Eraser, a secondary-colour drag) the editor takes no
key: one that closed the drag's open undo step would leave the rest of the drag
written with no step to undo it.

**Undo**: a run of typing is ONE step; each key merges into the step the previous
key opened. A click, an arrow, Esc, a tool change, a paste, a cut or a fill starts
a new one. A key that wrote nothing (a space over a space) starts no run
(`textpaint::typingRunAfterKey`), or the next key would merge into whatever step
came before (a Pencil stroke, a Clear page). A key that types, a click and picking
the Text tool clear the status line's last refusal.

## Accented letters

On a national //e character generator the editor reads the running set's variant
off the glyphs the machine DRAWS at the nine positions
(`textpaint::nationalSetFromGlyphs` over `characterSetGlyphs(0, …)`, on the
twice-a-second glyph refresh; reference shapes [C] read off the catalogued
dumps). All nine must match: a custom or unknown generator is None and only ASCII
is typed, at its own code, showing whatever the generator draws there. Never from
the toolbar's catalogue pick, which a session load (it restores the session's
character ROM) or a replaced `roms/apple2e_char.rom` leaves behind.

`textpaint::typedScreenCode` maps the typed letter to the code that draws it:

| Set | Letters | At |
|---|---|---|
| French | £ à ° ç § é ù è ¨ | # @ [ \ ] { \| } ~ |
| German | § Ä Ö Ü ä ö ü ß | @ [ \ ] { \| } ~ |
| UK | £ | # |

[C] Read off the catalogued dumps' glyphs, inverse and ALTCHARSET twins included.
[B] The ISO 646 national versions in the ISO-IR register, page images read:
ISO-IR 21 = DIN 66003, German; ISO-IR 25 = NF Z 62-010 (1973), French, the
backtick kept as the grave accent as the dumps keep it (ISO-IR 69, its 1982 edition, puts µ
there); ISO-IR 4 = BS 4730, UK, which also redraws ~ as an overline, which the UK
dumps do not. The table and its grades are in `TextPageModel.h`.

Refusals, by name:
- the ASCII character a national set redrew: "This character set draws '°' where
  '[' would be";
- a letter the set does not draw: "This character set has no 'é'";
- a letter at a lower-case position is never folded onto another letter (é inverse
  needs ALTCHARSET; folded it would be °).

## A focused editor window owns its own keys

ONE rule for both editors. The keys it handles (typed text, Ctrl+Z / Y / C / X / V,
Del, Backspace, the tool letters) never also reach the guest: Ctrl+C would break a
running BASIC program and Ctrl+V paste the host clipboard into it.

- While the window or one of its pop-ups has the focus it calls
  `layout::holdKeyboard` (`PaintLayout.h`), which calls
  `ImGui::SetNextFrameWantCaptureKeyboard(true)` (the Memory Viewer's mechanism)
  AND sets `io.WantCaptureKeyboard` directly. The override alone lands one frame
  late: the GLFW callbacks run in `glfwPollEvents` at the start of the next
  iteration (`main.cpp`), before the `NewFrame` that applies it (`imgui.cpp`
  `UpdateHoveredWindowAndCaptureFlags`).
- `main.cpp` gives a character to the guest only while ImGui does not capture the
  keyboard (`glfw_char_callback`) and sends every key to `MainWindow::onKey`, whose
  `keyrouting::route` (`keyboard/KeyRouting.h`) applies `keychord::routeHostKey` /
  `routeFunctionKey` to `WantCaptureKeyboard`. F11 / F12, Ctrl+Alt+F / G and the
  quick slots stop only for `WantTextInput`, left false, so they keep working.
- **To type to the Apple II, click its screen.** The status line always says where
  the keys go: "Keys: this editor (click the Apple II screen to type to it)",
  "Keys: the Apple II", "Typing … — Esc ends".
- A Ctrl chord is Ctrl WITHOUT Alt: Ctrl+Alt is Windows' AltGr, a typing key (an
  `@` on AZERTY types, as in ImGui's own InputText). On a Mac ImGui maps Cmd to
  Ctrl (`ConfigMacOSXBehaviors`).

## Alt while typing text (`HostAltKeys.h`)

Left / Right Alt reach `MainWindow::onKey` whatever the focus, so it always knows
which Alt is physically held; while the user is **typing text** a held Alt is not
shown to the guest as Open- / Solid-Apple. On a macOS AZERTY layout Option types
`[ ] { } | \ ~`, and each would press $C061 / $C062, the PB0 / PB1 fire buttons, in
the running program.

[B] Apple IIe Technical Reference Manual, 1985 ed., archive.org item
Apple_IIe_Technical_Reference_Manual, ch. 2 "Switch Inputs", about p. 41 by the
OCR page markers, OCR text, page image not checked: "Switch 0 and switch 1 are
permanently connected to the [Open-Apple] and [Solid-Apple] keys"; Table 2-12:
switch inputs 0 / 1 at $C061 / $C062.

- "Typing text" is `hostalt::typingText(io.WantTextInput, editorKeysAreText)`, set
  once a frame in `MainWindow::pollJoystickAndPushToMemory`: an ImGui text field is
  active, or an editor called `layout::keysAreText()` during the last frame. The
  Paint editor's Text tool is an InputText, so WantTextInput covers it; the Text
  editor calls `keysAreText()` from `handleKeys` every frame its window itself
  (not a pop-up) has the focus with the Text tool selected, and on the click that
  places the cursor.
- It is **not** `WantCaptureKeyboard`, which is also true while the left mouse
  button is held on any ImGui window (a click on no item goes through
  `StartMouseMovingWindow`, which sets `ActiveId` even on a NoMove window): a mouse
  program's Open-Apple + click would see the key released under the click, and
  Alt + F12 from a focused Debugger would be an ordinary reset. The Apple II Screen
  gives the keyboard back itself (`screenPressHeld_`).
- The state is a level: typing ending with an Alt still held shows it again on the
  next frame (macOS sends no auto-repeat for a modifier).
- A reset by F11 / F12 publishes the physical Alts BEFORE the reset is issued
  (`HostAltKeys::onReset`, held until the Alt is released), so Open-Apple +
  Ctrl-Reset (cold boot) and Solid-Apple + Ctrl-Reset (self-test) work from any
  panel.
- The host window losing the focus releases both; Windows AltGr and a Right Alt
  proven to be Linux AltGr never press one.

## Tests

`key_chord_policy` (the Alt orderings, and a source check of the wiring),
`text_editor_keys`, `text_art`: see [Text editor § Tests](ui-text-editor.md#tests).
