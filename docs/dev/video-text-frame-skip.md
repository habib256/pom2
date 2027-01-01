# Static-text frame skip

When may `Apple2Display::render()` return without painting, and what must the key that decides it contain?

Files: `src/Apple2Display.h` (`TextFrameKey`), `src/Apple2Display.cpp`. Test: `display_dirty_skip`.

`render()` returns without painting when the frame is full-screen TEXT,
byte-identical to the one already in the framebuffer. Measured **93.4 → 15.0
µs/frame (−84 %)** on booted DOS; the worst case (text churning every frame)
is a wash.

## Key terms

- `DisplayState`, `isIIE`, the FLASH phase, OE `textSharp`, the MIXED text choice,
  `hiResMode`, and AppleWin's sub-mode under `ColorAppleWin` (its TV text is
  decoded).
- The character ROM **by value**.
- `$0400-$0BFF` from main *and* aux **by value**: the union of text/lo-res
  pages 1 and 2. Page routing is deliberately not resolved, so no routing rule
  can be got wrong.
- The **Le Chat Mauve** card identity + its `renderStateKey()` (variant, latch,
  the Eve's switch byte, invertBit7, the RVB Graph register generation).
  `Memory::DisplayState` is not sufficient: `$C0B0-$C0BF` are guest writes that
  select the colour-TEXT renderer (and the 560-wide `frame80`), reach the card
  via `SlotBus::broadcastVideoSwitch`, and push **no video event**. Without
  these terms the skip serves a stale screen at the wrong geometry (the //c PAL
  profile's built-in slot 7).
- A signature of a VidHD's per-line text colours
  (`Apple2Display::cardTintSignature`, [VidHD](card-vidhd.md)).

PAL is automatic: FLASH derives from emulated time
(`Apple2Display::textFlashPhase`, kept in the key as `flashPhase_`). On a //e it
is the video-frame index `videoNow() / (65 × scanlinesPerFrame)`; on a ][ / ][+
it is a 2.18 Hz 555. So 312-line/50 Hz and 262-line/60 Hz each advance the key
at their own rate.

## Exclusions, all load-bearing

| Excluded | Why |
|---|---|
| Beam-raced frames (`!events.empty()`) | Painted as bands with different `DisplayState`s + a column-bounded save/restore; corresponds to no single whole-frame state. Key invalidated. |
| Graphics / MIXED | Painters write phosphor persistence (`max(target, prev × decay)`), so output changes every frame from identical inputs. `renderText`/`renderText80` write none. |
| CPU demod (`cpuDemodGfx`) | AppleWin / OE-CPU overwrite `frame80` from the composite signal. Key invalidated. |

## Rules and tests

- `invalidateTextFrameCache()` is public: any caller that mutates the
  framebuffer behind `render()`'s back must call it.
- `display_dirty_skip` runs two machines in lockstep (one skipping, one
  forced-full) under both standards and requires bit-identical output; its
  header records which key terms are mutation-proven load-bearing and which are
  defensive.
- Its section 9 pins the Chat Mauve terms. It only bites when the card is
  actually **plugged into the SlotBus**: handing it to the display alone makes
  the section vacuous.
