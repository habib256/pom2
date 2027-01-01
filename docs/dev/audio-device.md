# Audio device, mixer and stereo bus

How sound reaches the host: device buffer size, start-up warm-up, re-opening, the one mix law, panning, meters.

Files: `src/AudioDevice.{h,cpp}`, `src/AudioCoordinator.{h,cpp}`, `src/AudioMix.h`, `src/AudioSource.h`, `src/AudioBufferPolicy.h`, `src/AudioBufferLadder.h`, `src/AudioWarmup.h`, `src/AudioDeviceWatch.h`

Related pages: [speaker](audio-speaker.md), [cassette](audio-cassette.md), [Mockingboard](audio-mockingboard.md), [AY synthesis](audio-ay-psg.md), [recording](audio-capture.md). Host pacing: docs/dev/clock-threading.md § Clock, worker thread and clock sources.

## Contract

- `AudioDevice` is miniaudio, **interleaved stereo** float32 (`kChannels = 2`).
- **The rate is the device's**, often 48 kHz on Apple Silicon. `initAudio` asks miniaudio for `sampleRate = 0` (it only adopts the hardware rate on that value, `miniaudio.h:42543`). `addSource` hands the rate to every `RateAware` source, and so does every re-open (`reopen`, `reconfigurePeriod`): the new device may negotiate another. Every source synthesises straight to `getActualSampleRate()` (contract in `AudioSource.h`); a cycle-driven source that ignores it drifts by the ratio.
- **Tear-down**: remove the `AudioSource` from `AudioDevice` BEFORE destroying its card.
- **Flush recursive filters below 1e-30.** A DC blocker's rounded recursion otherwise settles into a subnormal limit cycle after every sound, and each x86 operation on a subnormal costs about 100 cycles. Applies to the speaker (`speaker_audio_quality`) and to every AY card, the A.L.F. and the AY Keyboard (`mockingboard_audio_quality`).
- **A cycle-stamped source that needs a lead takes it from the producer's clock** (CPU now), never from its last write or first pending event. See [the lead](#the-speakers-lead).

## Device buffer: a ladder, climbed on late callbacks

The sources' own jitter buffers (the speaker's 100 ms lead, the Mockingboard's two frames + callback span) cover a late *producer*. They cannot cover a late *consumer*: the host's audio thread (in the browser, the main thread's ScriptProcessorNode) not scheduled before the device buffer runs dry. The symptom is a crackle while the per-source click meters read 0. The desktop's 3 × 256 frames = 16 ms at 48 kHz (`ma_performance_profile_low_latency`) underruns on every hitch of a Raspberry Pi (four cores shared by the audio, CPU, GL and compositor threads, under PipeWire's 1024-frame, 21 ms quantum) or of a phone's browser (a whole emulated frame between two callbacks).

`AudioBufferPolicy.h` (pure, pinned by `audio_buffer_policy`), `kPeriods` = 3:

| Platform (`AudioDevice::detectPlatform`: compile-time + browser user agent) | First rung, frames | Top rung |
|---|---|---|
| Desktop | 256 (5.3 ms a period) | 2048 (128 ms) |
| Linux ARM | 1024 (above PipeWire's quantum) | 2048 |
| Browser | 2048 (measured 2026-10-23) | 8192 |
| Phone | 4096 | 8192 |

- Rungs are powers of two from 256: the browser's ScriptProcessorNode accepts nothing else.
- **A late callback** is the underrun detector, with no help from the backend (miniaudio logs ALSA's EPIPE at DEBUG only; Pulse and CoreAudio say nothing): a wall-clock gap between two data callbacks longer than `1.25 ×` the whole buffer. A gap past one second is a lid or a background tab and does not count. Counted in `audioDataCallback` (`lateCallbacks()`), shown in the Audio panel.
- **The climb**: `AudioCoordinator::tick()` (once per UI frame, from `MainWindow::render`) feeds the counters to `AudioBufferLadder.h` (window, learned rung, pin, the browser's one climb per load; no device and no clock in it, pinned by `audio_buffer_ladder`). Three late callbacks inside ten seconds move one rung through `AudioDevice::reconfigurePeriod`, a hot re-open that keeps the source list (`initAudio` does not clear it; `shutdownAudio` does). Logged at debug level: a report carries `Audio: device buffer: 256 -> 512 frames …` only with `POM2_LOG=debug`.
- **Settings**: `audio_buffer_learned` is the rung reached, applied at the next launch when above the platform default. `audio_buffer_frames` (Audio panel ▸ Device buffer; 0 = automatic) pins a rung that never moves.
- **Trap: the browser never re-opens the device mid-session** (`AudioDevice::appliesAtNextLoad()`). miniaudio's WebAudio re-open deletes `window.miniaudio`, closes the AudioContext and builds a new one under the autoplay policy, which kills the page's main loop. There `reconfigurePeriod` only remembers the rung in `localStorage` key `pom2.audio_buffer_frames`, read by the `AudioDevice` constructor before the first open (the device opens in `EmulationController`'s constructor, before the settings are restored). One climb per session, since later late callbacks are still the old buffer's. The panel says "(N frames at the next load)".
- **Not fixed by it**: a host that cannot keep real time (the counter keeps growing at the top rung; the panel says so), and audio on the browser's main thread. An `AudioWorklet` (`-sAUDIO_WORKLET` + pthreads, hence cross-origin isolation, which GitHub Pages cannot serve without a service-worker shim) is WASM-003's territory.

## Start-up warm-up

The first seconds (shaders, textures, the boot disk) are when POM2 can least keep audio fed: the worker can stall longer than the speaker's lead, and the device can underrun at its smallest rung. `AudioWarmup.h` starts wide, then adjusts. [F] Every constant is judgement.

| Phase | Rule |
|---|---|
| Wide: device | `AudioCoordinator::restore` opens one rung above where it belongs, at least 1024 frames (`warmPeriodFrames`). Not in the browser, nor on a pinned rung |
| Wide: speaker lead | 300 ms at every start (power-on, profile switch: `beginWarmup`) |
| Ladder | does not climb meanwhile, or a start-up hiccup would be learned for good; held 15 s at most (`kMaxHoldSec`), for a host that is never steady |
| Lead back to 100 ms | after 3 s of steady UI frames (none over 50 ms) and no late callback |
| Device back to its rung | at the first quiet moment: master peak under 0.002 for 0.25 s. The threshold doubles every 5 s up to 0.1; after 30 s it comes down regardless (DIX plays from the first second): one short hole rather than 64 ms more latency for the session |

### The speaker's lead

- **A lead change applies only in silence** (`SpeakerDevice::setRealtimeLead`, which also turns this on). When no toggle has played for 50 ms and the lead is under half the target or over one and a half times it, the cursor is set back to the target by inserting or skipping silence; inside a sound it never moves. This also repairs the lead after a stall the worker resynced.
- The forward catch-up threshold is lead + max(lead, 0.25 s), so lowering the lead never purges a sound playing with the old one.
- **The lead is the CPU's NOW minus the cursor, never a toggle's distance.** The worker publishes its cycle as every slice ends (`noteProducerNow`, from `EmulationController::runCpuSlice`). "First pending toggle − cursor" after a silence measures how short the REST was: on music with short rests (Micro Sokoban) every note is pushed back and the backlog purged in lumps, heard as the tempo slowing then jumping (measured in the GUI: each note read as 2-5 ms of lead and was pushed back 95 ms, a re-timing every 1-2 s, ~6000 toggles dropped every 4 s; paced against CPU-now, none). The Mockingboard has the same rule (`Mockingboard.cpp`, Digidream 1): *pace against CPU-now, never against the last write*.
- **The invariant, counted**: `droppedToggleCount()` (toggles not played) and `cursorMoveCount()` (cursor moves other than by playing) both stand still while a tune plays right. The Audio panel shows them.
- The synchronous SDK (libretro) never calls `setRealtimeLead`: its speaker keeps the fixed 100 ms and its thresholds to the cycle.

Pinned by `audio_warmup`: the policy with a fake clock, the re-timing in silence, no purge when the lead comes down mid-tone; § 6 sweeps rests of 5-300 ms × device buffers of 256-2048 frames with a worker that makes a 20 ms frame at once, and requires zero of each counter after the first second and every note on time to the millisecond (pacing on the first pending toggle fails it 40 times).

## A lost or changed output device

`AudioCoordinator::tick` asks `AudioDeviceWatch` once per frame. It re-opens through `AudioDevice::reopen` (keeps the source list, re-announces the rate) on three signals:

1. the backend rerouted the output: re-opened so the sources synthesise at the NEW device's rate instead of through miniaudio's linear resampler;
2. the backend reported a stop POM2 did not ask for;
3. no data callback for 2 s, the catch-all for backends that say nothing.

A machine with no output is retried on a 2 → 30 s back-off. Never in the browser. Policy pinned by `audio_device_watch`; [F] the thresholds, and no backend was unplug-tested.

## One mix law, two call sites (`AudioMix.h`)

`AudioDevice::mixSources` (the emulator) and `Pom2Core::pullAudio` (the public C++ API, `include/pom2/core.hpp`) run the same law, each over its own `MixBusState` (scratch + gain ramp + trace + meters) with its own `MixParams` (resolved master gain, mono, suspend, rate). `AudioDevice` keeps the user-facing atomics and resolves them per buffer. Do not write a second mixer: an embedder would lose pan, master volume, mute, downmix, suspend, meters and the extra sound cards.

A mixer **walks the bus**: `SlotPeripheral::audioSource()` is on the base class, so nothing has to know card names to find their audio. Pinned by `audio_mix_law` (control: a Disk II offers no audio source).

Volume and mute are persisted per instance, same shape for every sound card: `mockingboard_slot<N>_volume` / `_muted` (`AudioCoordinator.cpp` `slotSettingsKey`). The legacy `mockingboard_volume` / `mockingboard_muted` are still written and are what restore falls back to.

## Stereo bus

The AY cards are stereo in hardware. MAME references, all in `bus/a2bus/a2mockingboard.cpp`:

| Device | Routing | Lines |
|---|---|---|
| Mockingboard / ayboard | one 2-channel speaker, AY1 → ch 0 (L) @0.5, AY2 → ch 1 (R) @0.5 | `:159-165 @ mame0289` |
| Mockingboard speech (Votrax SC-01) | **both** channels @1.0 → centred | `:186-189 @ mame0289` |
| Phasor | second 2-channel speaker; audible result L = ay1+ay2 (VIA1 pair), R = ay3+ay4 (VIA2 pair) | `:192-208 @ mame0289` |
| Echo+ (TMS5220) | `front_center` (MAME; POM2 follows the schematic: stereo, 68k own side / 200k other side) | `:210-220 @ mame0289` |

Two contracts:

- **Mono**, `fillAudioBuffer(out, n)`. The mixer places the result with `AudioSource::pan` (-1 L … 0 centre … +1 R). The law is a **balance**, not constant power: centre is unity on *both* channels. Used by the speaker, the cassette, both floppy-sound devices and the printer sound, with a UI pan knob persisted as `speaker_pan`, `cassette_pan`, `floppy_sound_pan[_35]`, `printer_sound_pan`.
- **Stereo**, `fillAudioBufferStereo(l, r, n)` returns true when the source filled two planes itself; `pan` is then ignored, because the card's wiring is the authority. Implemented by the Mockingboard, Phasor, Echo+ (TMS5220), A.L.F., the MEGA Audio's four DACs and the AY Keyboard. The first two keep the mono path as `0.5 * (L + R)`, bit-for-bit the mono render (`/3` per side folds to `/6`, `/6` per side to `/12`).

`AudioDevice::setMonoDownmix` folds the whole bus to `0.5 * (L + R)` on both channels, for mono gear or a single-AY tune that would come from the left only (DD2 never touches chip 2). Off by default; persisted as `audio_mono_downmix`. Metering is per channel (`getMasterPeakL/R`); `getMasterPeak()` is the louder side.

Pinned by `audio_stereo` (`tests/audio_stereo_test.cpp`): pan law, stereo passthrough, downmix, per-chip placement on both cards, the mono fold-down identity, a card mixed next to a centred source.

## The crackle detector

- `AudioSource::clicksPerSecond`: `pom2::mixSourcesInto` counts, in each source's OWN output before it is summed, the frame-to-frame jumps larger than `kClickThreshold` (0.10 full-scale, the previous buffer's last frame included) and publishes the rate once a second. The Audio panel prints it next to the row's meter. A sampled or synthesised source should read nothing; the 1-bit speaker legitimately steps on every toggle. Pinned by `floppy_sound_crackle`, `printer_sound_crackle`.
- That tally is pre-sum, pre-pan, pre-gain, so it cannot show a crackle the *mixer* makes (clipping, a pan flip, a source removed mid-stream). `AudioDevice::getMasterClicksPerSecond` counts on the clamped bus; the Master row prints it.
- `PrinterSoundDevice::schedule` drops a grain with `>=` on the `kMaxAheadSeconds` cap, so its cursor is strictly increasing (`printer_grain_pileup`).
