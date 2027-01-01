# Beam view, slow motion, Beam Inspector

How can one see what the beam is drawing now, which switch was thrown where, and what each line's colour burst is?

Files: `src/MemoryBeamView.cpp`, `src/screeninspector/ScreenInspector_ImGui.h/.cpp`, `src/Pom2ScreenInspector.h/.cpp`, `src/ScreenProbe.h/.cpp`, `src/FetchedPagesFile.h/.cpp`, `src/SlowMotion.h`, `src/BeamPosition.h`

## Beam view (`Memory::setBeamView`)

A checkbox in the Beam Inspector, off by default, not persisted; `--beam-view` turns it on (pinned `cli_kiosk`).

The display normally paints the last PUBLISHED frame, which lags by up to a frame: twenty seconds at 0.1 %, and wrong for
someone stopped mid-frame. With the beam view on, Memory describes the tube at this cycle as one synthetic frame in the
display's own vocabulary: the frame in progress's start state and events; at the beam, the switches that turn the current
state into what the previous frame had there; then the previous frame's remaining events. The video write log is rolled
around the beam's line the same way (a cut becomes a key in scan order; a write the beam has not reached is kept out).

- The three accessors the display reads (`getDisplayStateAtFrameStart`, `takeVideoEvents`, `videoRewindBegin/To`) return
  the composite, so no painter or pipeline knows.
- While on, the write log stays armed, the idle soft-switch override is skipped and a single step keeps beam-time RAM.
- [F] Two approximations at the beam, both below one instruction: "now" is an instruction boundary, and RAM changes hands
  at the start of the beam's line rather than at its byte. Settled by a cycle-stepped core.

## Slow motion (`SlowMotion.h`)

50 %, 25 %, 10 %, 1 %, 0.25 %, 0.1 % in the toolbar's speed menu and the palette. A speed is a cycle budget per worker
tick: the 1x budget scaled, never below one cycle. It is host pacing: the whole machine slows, sound included
([conventions](../conventions.md), host pacing).

**POM2 is cycle-exact per instruction, not cycle-stepped**: each instruction costs its exact cycles and a video
soft-switch access lands on its own cycle inside it, but the machine advances by whole instructions; at 0.1 % a tick is
about 20 cycles, a few instructions.

## Beam Inspector (Tools menu)

The display's own picture, zoomed, with the beam drawn on it under the beam view and whenever the machine is stopped.

- **The state is per BYTE, not per line** (`Memory::displayFrame`, `DisplayFrame::at(y, column)`): French Touch's DIX flips
  TEXT, PAGE2 and HIRES inside scanlines and mixes text, lo-res, hi-res and the double modes in one frame (CC_2015 alone
  throws TEXT 198 times and PAGE2 150).
- **Beam marker**: a cross in two tones (dark edge, a core of the user's colour, `screen_inspector_beam_colour`), because
  any single colour is one an Apple II picture can be. In blanking, an arrow on the edge the beam is behind.
- **Edges**: the LEFT one gives every line its mode, its page and a mark when a switch is thrown inside it; the TOP one
  reads one line byte by byte (the line last under the mouse, or the first split line) with a mark where a switch lands.
  `splitInside` and `splitColumns` share `visibleSwitch` in `MemoryBeamView.cpp`.
  They exclude painter cuts, VBL events and synthetic frame joins. A real
  switch with an unknown PC still counts. An 80COL change at a join still
  determines the delay of a later AN3 access. The `grouik_beam` cases check
  this distinction in NTSC and PAL.
- **Under the mouse** (`ScreenProbe.*`, pure): position in that byte's own grid, mode and page of THAT byte, byte, bit or
  text cell, address (aux half named) and the value **the beam fetched** (`Memory::fetchedVideoByte`), as a character in
  text.
- **Switches**: the frame's soft-switch throws: V and H of each, the byte it takes effect from by the PAINTER's rule
  (`Apple2Display::eventByteColumn`; it differs by switch), and **the instruction that threw it**
  (`Memory::VideoEvent::pc`); a click sends the Debugger's listing there. The composite's seam event at the beam, which no
  instruction made (`kComposite`), is left out.
- **Finding that instruction**: the CPU keeps no "address of the instruction in progress" (a store per instruction on the
  hottest path), so `Memory::videoEventPc` works back from the PC during the access: three bytes when the operand's high
  byte is `$C0` / `$BF` (an absolute form), two otherwise (an indirect); when that byte is ambiguous (an indirect through a
  pointer at `$C0` / `$BF`) the opcode's addressing-mode bits decide.
- **Saves**: the PNG, and **the pages as fetched** (`Memory::captureFetchedPages`, `FetchedPagesFile.*`): every byte from
  the page its screen position displayed, holding what RAM held when the beam read it. Files in `screenshots/`, one per
  page used: `SCREEN-<stamp>-HGR#062000`, `-HGRAUX#062000`, `-TEXT#060400`, `-TEXTAUX#060400`, loadable by the Paint
  editor and any Apple II tool.
- **Views *Display + HBL* and *Full VBL*** plot raw switch accesses by cycle. The upper stripe shows mode, the lower one
  the PAGE2 latch even under 80STORE. The two rows above V0 wrap from the same capture. Recover V from `emuCycle`:
  `scanline` stores 192 for all blanking lines. Only `displayFrame(true)` follows the active beam into VBL; the CRT still
  receives the preceding blanking interval for burst history.
- **Toolbar**, one row: Beam view and its colour, *Zoom [Fit][factor]* (Fit by default: the factor is then greyed and shows the fitted one), Next
  line / Next frame / VBL, Switches, the two saves, view selector, colour key (hover a swatch for the legend), *Burst*.
  Under the picture, the Beam line with "top edge: line N", then Pixel and Memory on one line when the panel is wider than
  the longest line either can print, decided from the width, never from the mouse: the picture must not move when the
  pointer enters it.

The display is rendered once per UI frame by whoever shows it first (`MainWindow::uploadScreenTexture`): with the
inspector's tab in front, the Apple II Screen window is hidden and would otherwise freeze the picture.

## Colour burst per line

What each scanline's burst is and what the selected monitor does with it, read from the renderer's OWN record of the last
picture (`Apple2Display::burstReport`, filled by `computeBurstResponse` with its own inputs: frame-start switches,
TEXT/MIXED edges, the board's `BurstRules`, the PAL //e circuit or not, `pal_monitor`, the frame index), so the tool and
the picture cannot disagree (`BurstMonitor.h` § What the renderer decided). The common frame (no TEXT or MIXED edge, TEXT
off) is recorded as a flag, not copied.

1. **Readout** for the line under the mouse, else the top edge's line: the burst states ("full (H13-16)", "none: TEXT at
   H13-16", "2 of 4 (H15-16)"; H17-20 on a ][ before Revision 7); on a PAL //e whether the line's phase step happened
   (CLRGATE' falls 0/1/2) and whether the decoder is in step (`LineColour::relative`); the monitor's answer (colour, grey,
   R-Y inverted or cancelled, reduced, fading or returning by the next line's gain) and the line where colour comes back.
2. **Summary** for the frame: lines without a burst and how many are in VBL; the runs of burst-less lines taken CIRCULARLY
   (the monitor model runs the frame repeated, so a run holding line 0 starts in VBL), with their parity on PAL; the first
   visible line not in normal colour and where colour returns.
3. **Strip** beside the mode gutter, the *Burst* box (`screen_inspector_burst_strip`, off by default): blank on a line with
   a full burst in colour, otherwise drawn by SHAPE: a bar as wide as the missing states, a full / half block for grey /
   reduced, two ticks for R-Y inverted, one for cancelled, a right tick for a PAL decoder out of step.

Not applicable, and said so: a monochrome mode, an RGB card's picture, a card's own picture. The tooltips state that the
monitor's answer is a model with the grades of `BurstMonitor.h` ([A]/[F] for the JVC fitted on one unit, [D] for the
Philips and NTSC models); see [video-burst-monitors.md](video-burst-monitors.md).

## Tests

- `beam_view`: soft switches, video RAM, VBL, a switch inside a line, the fetched pages and their files, the probe, the
  slow budgets.
- `colour_burst_pipelines`: report = the picture's per-line code = an independent `computeColourBurst` +
  `monitorLineChroma`, over TEXT ending at H12-16 on a PAL //e, the OE CPU pipeline, the Philips model, NTSC, an NTSC-style
  signal on PAL timing, ][ Rev 0 and before Rev 7, a TEXT frame, monochrome; the circular runs on a synthetic frame.
- Keys and panel layout are checked by eye on DIX (menu, Unlimited Bobs, Crazy Cycles 1 and 2) through
  `$POM2_WINDOW_SHOT`, not by a test.
