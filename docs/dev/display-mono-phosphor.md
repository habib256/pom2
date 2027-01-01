# Monochrome phosphor rules

How the monochrome modes tint text and fade their persistence history.

Files: `src/Apple2Display.cpp`, `src/Apple2Display.h`

The CRT stack's own `persistence` is a different thing: [glass pass](display-crt-glass.md).

- **Text wears the phosphor**: `textLitColor()` gives the crisp text painters the
  mode's tint. Text has no persistence history — `staticTextFrameUnchanged` skips
  static text repaints, which a decaying history would contradict.
- **No lowercase fold**: `lookupCsbitsGlyph` draws what the dump holds (a 2513
  shows `$E1`'s glyph at `$21` — the Videx manual's "80-BF == C0-FF" rule).
- **Zero persistence has no history**: `decayPhosphor` clears it even at frame
  delta 0, so a never-clocked canvas or a paused machine can darken.
- **The whole history fades, once per `render()`**, not only the rows a graphics
  painter drew: otherwise the old picture comes back after a spell of text or a
  hidden window.
- **A clock that goes back** (rewind, session load) clears the history; a load
  that lands later in the very same frame keeps it, to fade from the next frame.

Pinned by `mono_text_phosphor`, `phosphor_decay_zero`,
`display_persistence_smoke`, `videx_lowercase_char_rom`.
