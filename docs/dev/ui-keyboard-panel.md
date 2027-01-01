# Apple keyboard panel

The clickable photo of the Apple keyboard: where its hotspots come from, how its
latches behave, and how its Apple keys share the wire with the host's Alt keys.

Files: `src/Keyboard_ImGui.cpp`, `src/Keyboard_ImGui.h`, `src/AppleIIeKeyboardLayout.cpp`, `src/KeyboardSkin.cpp`, `src/AppleKeyLatch.h`, `src/KeyChord.h`, `src/MainWindow_Keyboard.cpp`, `tools/gen_keyboard_layout.py`

Devices → Input → Apple Keyboard, setting `show_keyboard`, palette
`panel.keyboard`. Point: the keys a host keyboard has nowhere to put (Open-Apple,
Solid-Apple, the //e's own Reset) are reachable with the real legends on them.

## Photos and hotspots

`KeyboardSkin` chooses the photo and hotspot table from the machine profile. Both
tables hold fractions of the source image and share the presented rectangle.

| Profiles | Photo | Notes |
|---|---|---|
| //c, //c PAL, //c+ | `pic/Keyboard_AppleIIc.png` | 1774×887, but `displayAspect` uses 2578:908 to match the //e's displayed height at equal width. Horizontal Return, backslash at the end of row 2, a different bottom row, separate Reset and Option controls above |
| others | `pic/Keyboard_AppleIIe.jpeg` | a real //e, shipped via `packaging/bundle.manifest` |

**The //e hotspots are measured, not drawn.** `tools/gen_keyboard_layout.py` takes a
**75th-percentile** column profile through the middle of each key row and cuts at
the dark valleys between caps. The percentile matters: this European //e's caps carry
two legends (French over US), whose glyphs split one key into two under a median.
Rects are **fractions of the 2578×908 image**, so they track the picture at any
window size; a re-crop means re-running the script, which generates
`AppleIIeKeyboardLayout.{h,cpp}`. `Show hitboxes` is the visual check.

- The **L-shaped Return** is two rects sharing one `id`: hover tests per rect,
  highlights per id.
- The extra **ISO key** at the left of row 4 (legends `> |` / `< \`) is the US
  backslash; **Reset** has an absolute rect, because it sits in its own recess
  lower than the row-1 caps.
- The photo draws **both** horizontal arrow caps pointing left, an error in the
  picture: the table follows the hardware (← then →) and the tooltips name each.

## Latches, not chords

A mouse has one pointer, so Ctrl+Reset cannot be clicked simultaneously.

- Shift and Control are one-shot (cleared by the next character); Caps Lock and the
  two Apple keys stay down until clicked again.
- Caps Lock defaults **on**, like the real mechanical latch, and uppercases only A-Z:
  the number row still needs Shift for its symbols.
- The Apple keys are *levels*: `renderKeyboardPanel` pushes them to `$C061`/`$C062`
  every frame while latched and releases them when the window closes, so a latch
  cannot outlive the window that shows it.

**Two sources on one wire (`AppleKeyLatch.h`).** Bit 7 of `$C061`/`$C062` is pressed
by the host's Left/Right Alt (`onKey`) and by this panel, so the two halves are
stored apart and OR'd in `pushAppleKeys()`; no writer can express "…and release the
other one". Trap: the panel republishes every frame and `keyboardPanel` is never
destroyed once built, so a shared latch cleared by its *closed* branch disables the
host's Alt keys for the rest of the session, and hides as an emulator fault because
`Memory::memRead` ORs the paddle buttons into the same case. The close-time release
is edge-triggered on `kbPanelWasOpen_`. Pinned by `apple_key_latch`.

## Keys

- **Reset refuses to fire without Control**, as the hardware does: RESET is wired
  through the encoder's Ctrl line, so a stray knock cannot reboot the machine.
  Ctrl+Reset → `softReset()`,
  Open-Apple+Ctrl+Reset → `hardReset()`, the same verbs as F11 / F12.
- The Del cap sends **$7F**, the //e's DELETE key, not the $08 the host Backspace
  injects (the left arrow's code, which a II/II+ had instead). The host keyboard
  reaches $7F through its forward-Delete key on a //e-class profile.
- Only keys the Apple keyboard has raise any-key-down ($C010 bit 7): Insert, Home,
  End and Page Up/Down do not, the ISO `<>` key does.
- Open/Solid-Apple + key is typed from `onKey` (`KeyChord.h` `appleChordChar`),
  because GLFW sends no character for an Alt chord.
