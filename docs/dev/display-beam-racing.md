# Beam racing: replaying mid-frame soft switches and RAM writes

Answers: how a frame's soft-switch edges and video-RAM writes are logged, published and replayed by every display pipeline.

Files: `src/Memory.h` (video events, § Video write log), `src/MemoryVideoLog.cpp`, `src/MemoryWatch.cpp`, `src/Apple2Display_Beam.cpp`, `src/Apple2Display.cpp/.h`

At which byte column each switch lands, and the evidence:
[display-beam-columns](display-beam-columns.md).

## From switch to picture

1. `Memory` logs display soft-switch edges with CPU-cycle timestamps:
   `$C050-$C057`, `$C05E/$C05F`, //e `$C00C/$C00D` 80COL, `$C000/$C001` 80STORE,
   `$C00E/$C00F` ALTCHAR, `$C05C/$C05D` AN2 (dual-bank character ROM).
2. `Memory::advanceCycles` **publishes** the completed
   `{displayAtFrameStart_, events}` pair at each video-frame boundary (65 × 262
   NTSC / 312 PAL cycles).
3. `Apple2Display::render()` takes the log once (`takeVideoEvents()` returns a
   *copy* of the last published frame) and hands it to both the RGBA path
   (`renderBeamRacing`) and the composite signal (`fillCompositeSignal`). An empty
   log takes the fast single-state path.

**Why publication is per video frame, not per worker tick or UI vsync.** Under PAL
the worker runs at 50 Hz and the UI at 60 Hz: a log opened per tick and stolen at
vsync is empty about one render in six, and mid-scanline effects (French Touch *Mad
Effect*) flicker at the beat. The UI re-renders the same published frame when no
new one exists; the replay is deterministic and idempotent. One worker tick is one
video frame ending on the boundary (`CpuClock.h`). A reset purges both logs, so no
ghost replays against the wiped state. Pinned by `video_event_publish`.

The synchronous bracket (`beginVideoEventFrame`, where `takeVideoEvents` *moves* the
log, gated by `legacyEventBracket_`) is kept for the headless render tests.

## A stopped machine

It publishes no frames, so both paths run the frame-start state through
`Apple2Display::applyIdleSwitchOverride` (`Apple2Display_Beam.cpp`). While
`cpuIdle_`, it diffs the live `mem.getDisplayState()` against the snapshot of the
last run (`liveStateAtRun_`) and folds only the changed mode fields (`textMode,
mixedMode, page2, hiRes, eightyCol, an3, altChar, dhgr, eightyStore, an0, an2`) onto
the published state. Without it a `$C051` poked from the debugger or the memory
editor changes the content but never the mode.

**The idle gate is the published frame index, not the cycle counter.** A **Step**
(2 to 7 cycles) publishes nothing, so it must not refresh `liveStateAtRun_` and
switch the override off. The gate compares `frameCounter`
(`cycles / (65 × scanlinesPerFrame)`) with `lastRenderFrame_`: stepping keeps the
override, only real running drops it. Pinned by `display_persistence_smoke`.

`getDisplayState()` alone is the pre-first-frame fallback (`frameCounter == 0`), how
the display tests drive the class with no clock.

## One decomposition: `forEachBeamSegment`

`forEachBeamSegment(frameStart, events, paint)` builds, per visible scanline, the
ordered column segments `[col0, col1)` and the display state across each (an event
subdivides its line at its byte column; the end-of-line state carries down),
**merges vertically adjacent scanlines with identical segmentation into a band**,
and calls `paint(state, y0, y1, col0, col1)`. The RGBA path paints through
`renderInternalSegment`, the composite path through `paintSignalBand`: one
decomposition, so the two cannot diverge.

- The merge lets a program that re-flips `$C050/$C051` every scanline to hold a
  vertical strip render whole text/lo-res rows: a lone one-scanline segment would
  quantize away under `bandRows`.
- An event-free run collapses to one full-width paint (composite, empty log:
  `paintSignalBand(0, 192, 0, 40)`).
- Text / lo-res painters bound their column loop. Hi-res decodes the whole scanline
  (the NTSC artifact window needs its neighbour bytes) and clips only the
  write-back. Mono graphics are painted at 560 dots (`renderMonoGraphics`) and
  windowed as below.

**Composite signal.** `fillCompositeSignal(mem, events)` zeroes `signalBuf`, starts
from the same frame-start state, and for each segment sets the mutable local `state`
(the per-mode paint helpers capture it by reference) and calls
`paintSignalBand(y0, y1, col0, col1)`, with the `bandRows`/`bandScanlines` clipping
of `renderInternalBand`: lo-res bands clip at block-row (4-scanline) granularity. So
mid-scanline switches reach the 14.318 MHz waveform of `ColorCompositeOE`,
`ColorCompositeOECpu` and `ColorAppleWin`. The phase is recorded per scanline
(`signalPhaseRow_`, DISPLAY-004); the GPU shader has one uniform, so a frame whose
rows differ in phase is demodulated on the CPU, row by row.

**560-wide modes** (80-column text, DHGR, DLGR, Chat Mauve) split mid-line in both
outputs:

- RGBA (`frame80`): the painters carry cross-column context across several
  sub-paths, so `renderInternalSegment` snapshots the band of `frame80` (+ the
  `persistenceL80` mono history), paints it **full width** through
  `renderInternalBand`, then restores the columns OUTSIDE `[col0·14, col1·14)`. This
  composes across several segments on one line: each restores what it does not own.
- Composite: the builders (`paintText80`, `paintDhgr`, `paintLoResDouble`) are
  per-column bit emitters and take `[col0,col1)` directly.

**Out of scope:** the exact transition cycle within a character clock.

## Invariants against previous-frame leaks

1. Events with `scanline >= kHeight` (VBL-stamped) belong to the next frame.
   `render()`, `renderBeamRacing` and `fillCompositeSignal` all skip them.
2. A beam-raced frame whose segments straddle the 280-wide (`frame`) and 560-wide
   (`frame80`) buffers sets `force560_` (`renderBeamRacing` probes the segmentation
   first), so `usesLegacyPath` sends every segment down the 560 path, as the Chat
   Mauve latch split does.
3. `renderInternalSegment` bounds `frame80` + `persistenceL80` per segment, so a mono
   per-line page split cannot ghost one segment's phosphor into the next.
4. **The mixed text band's gate is what the signal builder blanked, not the frame's
   end state.** `fillCompositeSignal` leaves scanlines [160,192) black in `signalBuf`
   for every band of mixed *graphics* (crisp mono text is composited after demod) and
   records it in `mixedBandLeftBlack_` (both mixed-band exits of `paintSignalBand`).
   The three patch gates read that, not `endsMixedGfx`, which is wrong for a frame
   that leaves mixed mode *inside* the band (`$C052` at scanline 170, the French Touch
   raster shape).
5. `patchMixedTextBand` takes the frame's events and evaluates `bandSplit` before the
   end state. When an event lands inside rows 160-191 it paints the band per segment
   through `renderInternalSegment` with `force560_` set (`frame80` holds the
   composite output).

Remaining divergence, visible but correct: in that band a segment that is not mixed
text is painted by the RGB painter, not the demodulator.

`state.an3` is read by no painter (the RGB card keeps its own latch); it is carried
only to snapshots and the SDK's display view (`Pom2Core.cpp`).

Pinned by `display_beam_regressions` and `mixed_band_beam_split` (HGR at five split
lines, lo-res, DHGR, the OE-GPU routing flag, two controls).

## Beam-time RAM: the video write log

The scanner fetches RAM during the scan (Sather, *Understanding the Apple II* ch. 3 /
*IIe* ch. 5): 40 bytes per line, from cycle 25 of each 65-cycle line. A byte written
after the beam passed its line shows next frame. A game that flips pages and redraws
mid-frame (pom2games' DIRTBIKE, DROL) needs that.

- **Logging** (`MemoryVideoLog.cpp`): while armed, every CPU write to `$0400-$0BFF` /
  `$2000-$5FFF` is logged {cycle, old, new}: main RAM, the aux bank the scanner reads
  (`videoAuxData`; RamWorks banks other than 0 are skipped) and the Eve's CPREG
  auto-write. No cost on the fast path: arming clears `writable[]` over those pages,
  the diversion the write watch and the aux shadow use. `MemoryWatch.cpp` keeps them,
  and a TransWarp's write-through, from re-enabling each other's pages.
- **Arming:** a published frame with any soft-switch event arms the log;
  `kVideoLogQuietFrames` (600) frames without one disarm it. Each publication trims
  the entries older than the published frame.
- **Painting:** `Apple2Display::BeamTimeRam` wraps one `render()`, under the state
  lock the paint already holds. `videoRewindBegin` validates the log (armed before the
  frame started; the newest byte per address still matches RAM; no clock rollback),
  undoes every write since the frame start and gives each its *cut*: the first line
  whose fetch sees it, by line, and by byte column on the line where the write
  happened. A `Cut` video event per such line makes `forEachBeamSegment` start a band
  there. Its `beforeBand` hook (`videoRewindTo`) moves RAM to each band, both
  directions, for the RGBA, composite and mixed-band replays. The destructor
  re-applies everything: RAM comes back bit-exact.
- **Pause:** beam-time RAM is kept if the CPU stops with no host edit. While the log is
  armed the display keeps 36 KiB of live main/aux video inputs to tell a pause from a
  debugger edit; changed RAM, changed switches or a single step use live RAM at once.
  Pausing OLDSKOOL on the //c changes zero pixels of the last published picture
  (924 without this).
- **Frames with no soft-switch event** stay on the full-frame paths
  (`renderInternalBeamTime`, and the composite full-frame band), cut into `beamCuts_`
  bands. Only writes into a page the frame shows cut a band. **Trap:** a Cut *event*
  would send them down the replay, which under Le Chat Mauve paints plain 40-column
  text in the 560 domain: same picture, but the buffer alternates per frame (caught by
  `purplesoft_eve_screens`, on the //e ROM's cursor blink).

Pinned by `drol_pageflip_render`: the DIRTBIKE flip-then-redraw case, a write into the
visible page racing the beam, host edits while paused.

**Fallback without a valid log.** RAM is then read at *render* time, and the band above
a mid-frame flip would come from the page the game is already redrawing (half-erased
sprites). `forEachBeamSegment` tells the two uses apart:

- a frame whose PAGE2 events all go ONE direction is a buffer flip (DROL flips
  `$C054/$C055` every ~4 frames, unsynced): the final page applies **frame-wide** and
  the events are dropped. **Limit:** a game that flips more than once per frame
  (DIRTBIKE) defeats it and flickers;
- a frame that flips BOTH directions (DIX MODPAGE: page 1 left, page 2 right of the
  same line) keeps the exact replay.

With the log valid this shortcut stands down, and a lone mid-frame flip shows the tear
a real Apple II shows. Pinned by `drol_pageflip_render`, `dix_modpage_split`.

## Tests

| Test | What |
|---|---|
| `horizontal_split` | RGBA column split: lower band re-flips every scanline, left window == HGR reference, right == TEXT |
| `horizontal_split_composite` | the same split in the signal |
| `horizontal_split_560` | //e "DHGR left, 80-column text right", RGBA and composite |
| `beam_race_composite` | vertical TEXT/HGR split at scanline 96 |
| `raster_switch_kind_offset`, `beam_view` | per-switch column |
| `display_golden_hash`, `oe_demod_gpu_cpu_parity` | no change for event-free frames |
