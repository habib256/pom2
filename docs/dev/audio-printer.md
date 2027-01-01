# Printer sound (`PrinterSoundDevice`)

Which of the three printer voices plays, how the synthesised grains are scheduled, and how they follow host pacing.

Files: `src/PrinterSoundDevice.h/.cpp`, `src/PrinterSoundSink.h`

## Voices, in order of precedence

| # | Voice | When |
|---|---|---|
| 1 | Virtual ][ "Matrix Printer" loop | `mechanical_sound_bank = virtual2` and it decoded (`loadSample` / `sampleReady`, `setSampled(true)`): the user's explicit choice |
| 2 | Recorded ImageWriter II takes (`loadRecordedBank`) | the default whenever `roms/printer_samples/` is present; setting `printer_sound_recorded` (default true), Mixer ▸ "Recorded ImageWriter II sounds" |
| 3 | Synthesised noise grains: head buzz, carriage-return sweep, platen motor | otherwise |

- Voice 1 holds its loop running on strikes, feeds and returns (`armLoop`: ~80 ms per strike, a feed's or sweep's
  length) instead of scheduling grains. The recording is commercial, installed locally into `roms/virtual_ii_sons/`,
  never tracked, deny-listed from packages (docs/dev/audio-floppy-sounds.md § Floppy mechanical sounds).
- Voice 2 ships: CC BY, Scott Lawrence's ImageWriterIISimulator recordings, `roms/printer_samples/README.txt`.
- Voice 3 is ported from mikedaley/web-a2e `printer-sound.js` (MIT, Shawn Bullock).

## Grains

Each impact is a short burst of filtered noise: one grain per printed character (11 ms, ~1500 Hz) or line feed
(40 ms, ~950 Hz), **spaced along the audio timeline** instead of all starting when the event arrived. At print rate
they overlap into the continuous buzz; a lone character is one tick. Print density drives the texture.

- [A] The [bundled ImageWriter II passes](../audits/sources-research-2026-12-28/decisions.md#imagewriter-ii-recordings)
  have 0.05–0.09% of decoded power at 900–1000 Hz and 81.90–85.75% at or above 5 kHz across three window lengths. They
  include carriage motion.
- [F] The filter settings for isolated impacts and feeds still need separate recordings.
- `strike(pins)` is louder with more needles, following Backes et al. (USENIX Security 2010, Fig. 3) on an Epson
  LQ-300+II.

## Scheduling

- The reference schedules on a Web Audio `AudioContext` timeline; POM2's mixer pulls a mono float buffer. The timeline
  is an audio FRAME COUNTER the audio thread advances and the mechanism (the CPU thread) reads when it stamps a grain,
  as `FloppySoundDevice` does for its step cadence.
- **The cursor may run at most `kMaxAheadSeconds` (0.2 s) ahead, and that cap is load-bearing.** A full-black screen
  dump is tens of thousands of strikes in one UI frame; at 5 ms spacing, *100 seconds* of buzz after the page is
  finished. With the cap the burst THINS.
- **The cursor is strictly increasing**: `schedule()` drops a grain once the cursor sits *on* the cap (`>=`, not `>`).
  Otherwise the clamp parks it there and every later grain shares one frame, a line's worth of attacks summed after
  each carriage return (docs/dev/audio-device.md § The crackle detector).

## Time and pacing

**No `emuCycles` here, unlike the floppy.** `FloppySoundSink::step` needs a cycle stamp because the guest drives the
stepper directly and disk turbo collapses the wall-clock gaps. Printer events come out of the mechanism: `ImageWriter`
consumes its queue at the head's own rate (250 cps draft / 45 cps NLQ on the ImageWriter II), in the machine's time,
whatever speed the job was sent at.

Under host pacing k (the law: docs/dev/printer-imagewriter.md § ImageWriter printer: where it sits and who feeds it) the grains come k times
faster and higher, and stop while the machine is paused. The device renders every time it holds (a grain's length, spacing and band, the platen's clack gap, the recorded loops' and takes' read
rate) at the host rate over k (`renderRate`, `pacedRenderRate`). k arrives as `setHostPacing`, from the controller's
clock fan-out through the mechanism.

## Tests

| Test | Covers |
|---|---|
| `printer_sound` | 20 000 strikes, and the noise is over in under 100 buffers (~0.58 s), not 17 000 |
| `host_pacing_law` | a strike's grain is half as long at x2, twice at 50 % |
| `printer_grain_pileup` | no two grains on one start frame: the single-frame step stays below `AudioSource::kClickThreshold` |
| `printer_sound_crackle` | no discontinuity or clipping on a page of text or a screen dump; an idle printer is silent |
