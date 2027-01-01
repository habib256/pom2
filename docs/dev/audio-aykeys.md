# AY Keyboard window

How does the AY Keyboard play notes and tunes, on which clock, on which thread, and how is its window built?

Files: `src/aykeys/` (below), `src/Pom2AyKeysHost.h/.cpp`, `src/AyKeysAudio.h`, `src/MainWindow_AyKeys.cpp`. Readers (PT3, VGM, YM, MB1, Electric Duet, LHA) and `tools/midi2ym.py`: [audio-aykeys-formats.md](audio-aykeys-formats.md).

Tools ▸ **AY Keyboard** (panel `panel.aykeys`, settings key `show_ay_keys`): a
piano that plays an AY-3-8910, and a tune player, on three **private** AY chips
(two for a tune, one for the keyboard) rendered by `AyPsgSynth.h`, the code the
Mockingboard card renders through. It pokes no card: it works with no card
plugged, on a //c, with the machine paused, in the browser. It exports nothing
(the VGM / YM capture is the Mockingboard card's, `AyMusicExport`).

| File in `src/aykeys/` | Concern |
|---|---|
| `AyTimeline.h` | a tune as tick-stamped register writes, and the clock it was written for |
| `Pt3Player` + `Pt3Tables`, `AyRegisterStream`, `Mb1Player`, `ElectricDuet` | the readers |
| `AyTuneLoader` | format by CONTENT; `.vgz` inflated through the host; an LHA-packed YM unpacked first; a commented slot for a further format |
| `LhaArchive` | one-member -lh5- / -lh0- archives |
| `AyKeysVoice.h` | note ↔ period, source → target rescaling, the keyboard's instrument |
| `AyKeysEngine` | the audio-thread side |
| `AyKeysEditor` | the window: which control goes where, what it does |
| `AySynthPanel` | how a control looks: the drawing primitives; knows nothing of the AY chip |
| `IAyKeysHost.h` | the seam |

Only `AyKeysEditor` and `AySynthPanel` link ImGui.

## Time is audio samples, not emulated time

A loader renders the WHOLE tune to an immutable `AyTimeline` on the UI thread: a
PT3's pointer-chasing never runs on the audio thread. The engine plays event *k*
at device sample `floor((tick_k − passStart) × rate / tickRate)`, recomputed from
the absolute tick, so a 50 Hz tune at 48 kHz (960 samples a frame) has no drift
whatever the emulator's speed, and a loop lands on its sample, not one late
(`ay_keys`: frame edges still exact after 100 loops).

## Thread contract (`AyKeysEngine.h`)

- **UI → audio, commands**: a single-producer / single-consumer ring
  (acquire/release indices, no lock, no allocation on the audio side), drained at
  the top of each buffer. Every UI-side call comes from the one UI thread.
- **Tunes**: the UI thread owns them. A command carries a raw pointer and a
  generation; a tune is freed only after the audio thread acknowledged a LATER
  generation (`ackGen_`), so never on the audio thread nor under its feet.
- **Audio → UI, status**: relaxed atomics (playing, ended, tick, 3 × 14
  registers). A frame may show two adjacent tune frames mixed: display only.
- **Device rate**: one atomic.

## The clock: a source per tune, a target per choice

f = clock / (16·TP) ([B] GI AY-3-8910 data sheet), so a register dump means
nothing without the clock it was written for. Every loader sets the timeline's
`clockHz`, its `clockSource` (**Header** or **Convention**), the machine it names
and one phrase of origin, printed under the title. Source clocks per format, with
evidence: [formats page](audio-aykeys-formats.md#source-clocks).

What the tool is FOR: load a tune written for a Spectrum or an Atari ST and hear
what it gives once converted to an Apple II's Mockingboard, to judge whether it is
worth taking (owner's decision, 2026-11-29).

| Target | Clock |
|---|---|
| **Mockingboard**, the default (`kDefaultChipTarget`) | the Apple bus clock of the profile being emulated (`pom2VideoTiming(...).cpuClockHz`, never an accelerated CPU clock: the value `EmulationController::setVideoStandard` hands a Mockingboard through `setStandardClock`) |
| **Atari ST** | 2 000 000 Hz |
| **Spectrum** | 1 773 400 Hz |
| **As written** | the tune's own source clock, whatever it is; registers byte for byte, the reference a conversion is compared with |

- The choice is kept for the session, not saved: a fresh start plays on the Mockingboard.
- With no tune loaded "As written" is greyed out (its tooltip says why), and
  `targetClockHz` falls back to the Mockingboard's clock for the piano.
- No Pentagon choice: 1.75 against 1.7734 MHz is 23 cents, graded in `Pt3Player.h`
  and nowhere in the UI.
- The tune is ALWAYS rescaled from source to target (`rescaleRegisters`): tone
  (12-bit), noise (5-bit) and envelope (16-bit) periods × target / source, rounded,
  clamped; the bits above a period's width are kept. **Source = target passes the
  registers through byte for byte.** Each target's tooltip and the line under the
  title say what is done ("its own clock" or "× 0.5114, rounded"); nothing is silent.
- The piano is in tune on every target (`periodForNote` at the target clock; every
  key whose period fits 12 bits reads back as itself). C0-G#0 at 1.7734 MHz and
  C0-A#0 at 2 MHz are below the chip's range and sit at period 4095.
- A4 = 440 Hz written on any of five clocks lands within one period step of exact
  on any other (`ay_keys`).

What cannot follow exactly: small periods (TP 3 → 1.73 → 2 is 2.5 semitones off);
the floor at 1; the ceilings going to a faster clock (a Mockingboard tune on 2 MHz:
× 1.96, tone past 4095, noise past 31); the 5-bit noise (31 values → 18 from
Spectrum to Mockingboard); period 0 (kept 0: each chip has its own rule for it); a
buzzer's envelope-to-tone ratio (rounded separately, so it beats).

[C] An Apple II player does a cruder version: Vince Weaver's `pt3_lib`
(dos33fsprogs @ aa67034e) multiplies by 9/16 and truncates, about 43 cents sharp on
NTSC, 31 on PAL.

## In POM2

- `Pom2AyKeysHost`; its `AyKeysAudio` is the `AudioSource`, with the native-stereo
  path: a two-chip tune left / right as on a Mockingboard, the keyboard centred; the
  card's /3, 20 Hz DC blocker and 0.35 gain. Registered while the window is open and
  renewed each frame (a profile switch unregisters every source).
- Closing the window pauses the tune; a tab hidden behind another keeps it playing.
- **Keys**: while the window is focused and no text field is active, the editor calls
  `ImGui::SetNextFrameWantCaptureKeyboard`, so the key routing
  (`keyboard/KeyRouting.h`, through `KeyChord.h` `routeHostKey`) keeps the piano keys
  from the Apple II and still routes the global function keys, Ctrl+Alt+F/G and
  Ctrl+Shift+P.
- **Drops**: a dropped `.pt3/.vgm/.vgz/.ym/.mb/.ed` opens the window and loads there
  (`routeAyTuneDrop`, before the recording, disk and ROM routes).

Pinned by `ay_keys`.

## The window (`AySynthPanel.h/.cpp`)

Drawn as an instrument, the front panel of an early-1980s synthesiser. An original
panel: no maker's name, logo or artwork. All procedural `ImDrawList`, no image and no
font; every size is a multiple of the font size (`panel::em`), so it follows the UI
scale and the DPI. The primitives keep no state but a knob's value at the start of its
drag (ImGui's state storage) and allocate nothing.

| Section, in order | Holds |
|---|---|
| TUNE | title, position (seven segments), seek bar (click or drag), format, the chips' clock |
| PLAYER | transport |
| CHIP | 8910 / 8913 |
| TARGET CLOCK | the four targets |
| KEYS VOICE | channel, tone, noise, envelope |
| NOISE / LEVEL / ENVELOPE | three knobs and the shape, greyed while their switch is off |
| KEYBOARD | octave, layout, panic |
| CHANNEL MONITOR | each chip decoded: level bar, E, note, period, T N, then noise and envelope |
| REGISTERS | the fourteen registers each chip RECEIVES, raw, frame by frame |
| INFORMATION | the source clock and its origin, the rescale, the loader's notes, the status line |

Notes sounding light up on the piano in their channel's colour: A red, B green, C
blue; the tune's second chip lighter, the keyboard amber.

**Layout.** `AyKeysEditor::renderPanel` packs the sections into rows that wrap with
the width: a row's spare width goes to its flexible sections, to all when it has none;
the monitor splits into a section per channel when its wide form does not fit; what
height is left goes to the last row (INFORMATION), after the keys took theirs. `render`
sizes the piano from the height the sections needed the frame before (`panelNeed_`), up
to six key widths or 12 em. Each section is a child window (it clips;
`ImGuiChildFlags_NavFlattened`, so keyboard navigation crosses them). The piano keeps
the bottom of the window; the panel is a child above it that scrolls when the window is
too short, sideways too.

**Knobs.** Drag up or right (Shift = fine); double-click = default; right-click or
Ctrl+click = type the value (`ImGuiItemFlags_LiveEditOnInputScalar`: applied as typed,
so a click elsewhere keeps it; Enter closes, Escape gives the old value back); the
keypad's + / - with the keyboard focus. The envelope period's is on a cube law (0-65535
on one turn). Every knob's tooltip ends with its gestures (`panel::knob` appends them).
Two rules keep a value from changing by accident:

- **the wheel steps a knob only while it is held** (`SetItemKeyOwner` then, so the
  panel stays put), never on a hover: the panel scrolls under the pointer;
- **no main-row key turns a knob**: `-` is the 6 key of a PC AZERTY layout, a note of
  the upper octave.

**A failed load** takes the TUNE display's title line in red (flashing two seconds,
until the next load or a click) and is the first line of INFORMATION; a title or an
error too long for the display scrolls (`panel::marqueeText`).

**Trap**: Dear ImGui 1.92.8 swapped `thickness` and `flags` in `AddRect` /
`AddPolyline` / `PathStroke`, and the old argument order still compiles.

**To look at it**: `aykeys_ui_probe` (target `probes`) draws the window off screen at
five sizes (one at UI scale 1.5), idle and playing, pumping the engine itself.
