# Floppy mechanical sounds

Which drive event makes which sound, from which recordings, and how does the sound stay right under turbo and the speed menu?

Files: `src/FloppySoundDevice.h/.cpp`, `src/FloppySoundSink.h`, `src/DriveSoundPolicy.h`, `src/VirtualIISoundCatalog.h`, `src/VirtualIISoundLoader.h`, hooks in `src/DiskIICard*.cpp`, `tools/install_drive_extras.py`.

`FloppySoundDevice` is a port of MAME `imagedev/floppy.cpp::floppy_sound_device`, owned by
`EmulationController` (audio shutdown drains its thread).

## Recordings

| Bank | Where | Licence / origin |
|---|---|---|
| MAME, 20 WAVs (10 × 5.25" + 10 × 3.5") | `roms/floppy_samples/` | CC0 1.0 (MAME's `samples/LICENSE` @ mame0289) |
| Optional extras: a 5.25" door open/close, a track-0 head stop (`loadExtras`) | `roms/floppy_extras/`, fetched by `tools/install_drive_extras.py`, never packaged | OpenEmulator's recordings, licence not stated. Without them both hooks are silent |
| Virtual ][ | the folder chosen with Audio Mixer ▸ Import sounds... (`mechanical_sound_path`), `roms/virtual_ii_sons/`, or on macOS an installed Virtual ][.app (`virtualIISoundDirectories`) | Gerard Putter's commercial takes, for local listening only: gitignored, and `deny virtual_ii_sons` so `dir roms` cannot ship them |

## The seam: `FloppySoundSink` (header-only)

`DiskIICard` calls `sound_->motor(on, withDisk)/step()` through it so smoke tests don't drag
miniaudio.

| Call | Made by |
|---|---|
| `latch(inserting)` (default `click()`), insert/eject | `Sony35Drive::emitInsertClick`; for 5.25", `EmulationController::noteFloppyLatch` from the user mount/eject paths. `FloppySoundDevice::latch` is silent for a 5.25" on the bare MAME bank, and plays a door when the extras are installed |
| `ioError()` (default no-op) | `SmartPortCard` on a block error |
| `bump(emuCycles)` | `DiskIICard` when the head is driven past track 0 |

An explicit mount is audible immediately; saved-path restoration and resets do not play the
lid. Optional MAME door extras use the same controller event as Virtual ][.
`floppy_latch_events` drives the public mount helper and all three controller resets with
distinct synthetic door recordings in both banks.

**CPU ↔ audio**: mutex-guarded `std::vector<Cmd>` queue, capped at `kMaxCommands` (4096). The
CPU pushes `MotorOn/MotorOff/Step/Click/Latch/IoError/Chassis/Door/Bump`; the audio thread
drains at the top of `fillAudioBuffer` (into a reused `cmdScratch_`, no per-buffer allocation).

## Hook points in `DiskIICard`

- `seekPhaseW` records the step and the NEXT phase write confirms it (`confirmLastStep` →
  `step(head/4)`, stamped with the step's own cycle). An opposing magnet, or every magnet
  released, within `kStepperResponseCycles` (256) cancels it, and it never clicks (the release
  is what leaves a head on a quarter track: Sather IIe p. 9-13).
- `control()` `$C0E9` MODE_IDLE→ACTIVE → `motor(true)`; `advanceCycles()` when
  `motorOffDelay` expires → `motor(false)`.
- `switchAccess()` (the legacy 32-cycle gate, reached through `handleSwitchAccess()`): `$C0E9`
  → `motor(true)` at once; `$C0E8` arms the same `motorOffDelay`, so `motor(false)` comes from
  `stopSpindle()` when it expires.

## Step or seek

After MAME's decision, with own thresholds. `step(newTrack, emuCycles)` measures the gap in
emulated CPU cycles ([D] MAME `floppy.cpp:1516-1600` @ mame0287 infers the same rate from how
far its previous step sample has played, `m_step_samplepos`, on its emulated-time sound
stream). **Trap**: wall-clock audio frames would be wrong under disk turbo (~60×): the PROM's
full phase sweep lands in one audio buffer → gap=0 → buzz.

| Gap | Result |
|---|---|
| > 50 ms (`kSeekJoinMs`) | single-step click |
| ≤ 50 ms | seek mode: the seek sample whose nominal cadence is closest (2/6/12/20 ms), pitch-scaled (`pitch = nominal_ms / gap_ms`), looped |
| no step for `kSeekTimeoutMs` | exit, final `step_1_1` |

The 1 ms floor on the gap defends `mixLoop` against an `INF` rate; pitch is in [2/3, 2] for
`SEEK_2MS` (2 ms over a 1-3 ms gap).

**No crackle.** The step voice crossfades: an outgoing voice moves to a fade slot
(`retireStepVoice`, a 96-frame linear ramp) while the new one starts, and a freshly started
seek loop ramps in over the same window. `applyLoopCrossfade` drops the head so the loop runs
`[window, n)` and the wrap lands on the frame that naturally follows the blended tail. Pinned
by `floppy_sound_crackle` (a frame-to-frame jump above twice the samples' own largest internal
step).

The motor loop starts on the frame where the spin-up one-shot ends; a muted drive runs at gain
0; a backwards cycle stamp (a rewind) is the first step of a new timeline: a click, not a seek
buzz.

## Motor-off delay

`DiskIICard::motorOffCycles` uses the Disk II's 556: R5 47 kΩ × C2 22 µF × ln 3 = 1.136 s, on
Apple's 050-0005-01 schematic and Sather's Fig. 9.8. On IWM hosts it shares `iwmDisableCycles`
with `IWMDevice`: the
[rev B bench results](../audits/sources-research-2026-12-28/README.md#drive-enable-after-motor-off)
give ~1.163 s with LATCH clear and ~568 µs with LATCH set; MOTIM bypasses both.

**Wall-clock hold-off.** At ~60× turbo that ~1.1 s lasts only ~19 ms of wall time, so the
device defers the audible transition by `kMotorOffHoldMs` (default 800 ms) in **audio output
frames**, not cycles; a fresh `motor(true)` cancels.

## Clocks and the speed menu

- **Clock fan-out.** `EmulationController::applyAcceleratorClock(mul)` re-derives
  `emulatedCpuClockHz()` from the accelerator multiplier the chunk loop sampled at the start of
  every CPU slice, so a TransWarp's 3.3× reaches the speaker, the 3.5" drives' bank and every
  card; the deck and the 5.25" bank take the stock clock (the crystal, and the Disk II stamps
  stock time). Pinned in `device_clock_fanout`.
- **Host pacing.** The drive is part of the machine, so its noise obeys the host-pacing law
  (docs/dev/clock-threading.md § Clock, worker thread and clock sources). `setHostPacing(k)`, handed by the controller's clock fan-out
  beside `setCpuClock`, makes every sample play k times faster (motor hum, spin-up, seek, click,
  the extras and the Virtual ][ bank: an octave up at x2) and classifies the step cadence in the
  MACHINE's milliseconds (the paced-clock gap times k), so a seek at x2 is the x1 seek played
  fast, not another seek class. The seek timeout is `kSeekTimeoutMs / k` of audio frames. The
  motor-off hold-off stays 800 ms of host audio: it exists for the disk turbo, whose k is 1.
  Pinned by `floppy_sound_smoke` (`testHostPacingSpeedsTheDriveUp`).

## Virtual ][ bank

Selected in the mixer ("Drive sounds"), stored as `mechanical_sound_bank` = `auto` | `mame` |
`virtual2`. Absent means `auto`: the MAME bank on a Disk II machine; the Virtual ][ recordings
(when present) for the 5.25" drive of a //c, //c PAL or //c+, MAME for the 3.5"
(`MainWindow::updateDriveSoundBank`, `pom2::useVirtualIIDriveSounds` in `DriveSoundPolicy.h`).
Quitting never writes `auto`, so it leaves the key absent.

Playback is not the MAME seek classifier pointed at different WAVs. The set is one revolution of
the motor (`Disk Rotation`, looped), one arm take that a phase burst does not restart
(`Move arm`, joined for 120 ms), separate lid close / open, a boot chirp on motor-on, the
I/O-error grunt on a SmartPort block failure, the matrix-printer loop while the head is moving,
and PopOn / PopOff on cold boot (the first boot of a process is PopOn only; a later cold boot is
a power cycle). Pinned by `virtual_ii_sound` with synthesised WAVs, so the suite does not need
the commercial files.

## Settings

`floppy_sound_volume`, `floppy_sound_muted`, `floppy_sound_pan` (5.25");
`floppy_sound_volume_35`, `floppy_sound_muted_35`, `floppy_sound_pan_35` (3.5": volume and mute
default to the 5.25" values, pan to centre). `AudioCoordinator::restore` puts the browser
attenuation in the DEFAULT rather than the restored value, so restore→persist is idempotent on
WASM (`audio_coordinator`). Pinned: `floppy_sound_smoke`.
