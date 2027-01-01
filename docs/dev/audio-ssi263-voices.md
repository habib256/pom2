# SSI 263 voices: native, recorded, formant

How is SSI 263 sound made, which voice is chosen, and where do its data and constants come from?

Files: `src/Ssi263Native.h/.cpp`, `src/Ssi263Formant.h/.cpp`, `src/Ssi263PhonemeData.h/.cpp`, `src/Ssi263.cpp` (`fillAudio`, `fillAudioTimed`), `src/Ssi263Voice_ImGui.h`. The protocol, the same code for all three: [audio-ssi263.md](audio-ssi263.md).

`ssi263_voice` (Audio Mixer ▸ Speech chip voice) picks one for every SSI 263 in the
machine.

| Voice | What it is | Needs |
|---|---|---|
| `native` | the chip model | `roms/ssi263a.bin` |
| `recorded` | 62 takes (AppleWin `6c579da5bd94`): real chip output, but at one register setting each, so pitch, rate, articulation and filter change nothing | nothing |
| `formant` | the older register-driven model, a port of Casso's synthesiser (constants [F]) | nothing |

**Default: `native` when the ROM is present, `recorded` otherwise** (the key absent or
`auto`). The native model is the only voice anyone has measured against real chips, and
AppleWin replaced its recordings with it; the recordings stay the fallback because they
need nothing.

## `native`, the chip model

A port of AppleWin's `SSI263Synth` @ `3f2fe6612d` (© 2026 Henri Asseily,
GPL-2.0-or-later, from his GPL-3.0 Appletini ONE; both compatible with POM2's GPL-3.0):
the ROM scan, the transition DDAs, the glottal and noise sources, five charge-transfer
formant sections with the prototype schematic's capacitances, clocked at XCK.

**Evidence** ([A], Appletini's capture as reported): steady pitch within 0.02 Hz over
65-280 Hz, the level of 55 sounding phonemes within 1.27 dB RMS, CTL mute and resume, HFC
suppression. Known residuals from the same capture: voiced TH much too rich above 4 kHz,
frication up to 15-17 dB too strong against vowels (before a 2026-10-07 balance change),
tone that does not darken with AMP. POM2 measures that the voice sounds at the data-sheet
pitch XCK / (8 x (4096 - I)) to 0.1 %, and sets its output gain [F] so a sustained AH at
AMP $C matches the recording (+0.2 dB).

**Cost**: ~4 % of a core per speaking chip (M1). A chip powered down, settled and done
gliding (in any function: the glide runs in all of them) stops being clocked
(`kNativeDormantSamples`).

**Stores.** On the SSI263 card (untimed path) the voice gets every store since the last
buffer, in order, at the buffer's start (`Ssi263::untimed_`): the end state alone loses
CTL pulses. Sound II and Phasor hand it every store at its cycle.

### The parameter ROM

`roms/ssi263a.bin`: 2048 bytes, CRC32 `CC0A72EE`, SHA-256
`9c3bba73319e1ed3652c85dac19874df04cbb72e62fdd63d6cbd7b34ff81f941` (the first 512 bytes
are the table, the rest zero); refused unless the SHA-256 matches. It holds the chip's own
data, so it is not in the repository: catalogued in `RomCatalog.h` (Degraded when absent)
and in the fetch catalogue (POM2's archive, RetroBIOS too). "Download missing ROMs" turns
the `auto` voice native.

- **Origin**: transcribed by Henri Asseily from photos of the chip die ([D] Appletini ONE,
  `docs/SSI263_SC02_ROM_FORMAT.md` @ `eb4bf97dfb`; the photos are not published there).
  Two independent SSI-263P die reads (Casso, tgeczy) agree with it on every bit but 16
  amplitude nibbles, and the real AP recording favours this file there (1.27 dB RMS
  against 3.64 dB).
- **Import**: Appletini serves it only as text (`hdl/apple/ssi263_sc02_rom.mem`, 512
  bytes). Import takes that file as it is, alone or in a ZIP, pads it and checks the
  SHA-256 (`RomImport.cpp`).
- **Looked for again on every ROM refresh**: start-up, an import (ROM Status ▸ Import, a
  drop on the window), a finished download, Rescan. `MainWindow::romsMayHaveChanged` →
  `AudioCoordinator::refreshSsi263Voice` → `Ssi263::refreshVoice`, which installs the table
  and re-resolves `ssi263_voice` (`auto` turns native at once).
- **Live and lock-free for the audio thread**: the 512 bytes are written before the
  release-store that publishes them, never rewritten after (installs serialised by a
  mutex). A chip whose voice turns native re-primes its model from the registers on its
  next buffer (`nativeStale_`), which is where it reads the table.

Pinned by `ssi263_rom_refresh` (a made-up image whose own SHA-256 is handed to the gate)
and `ssi263_native` (its ROM half skips without the dump; CI fetches the dump through
`tools/test_firmware.sha256`, so it may not skip there, `tools/check_ctest_skips.sh`).

## `recorded`: the PCM grid

The ~313 KB blob in `Ssi263PhonemeData.cpp` is ported verbatim from AppleWin
`source/SSI263Phonemes.h`, which has no licence header of its own; AppleWin is
GPL-2.0-or-later, compatible with GPL-3.0.

Reference: AppleWin
[`SSI263.cpp` at `6c579da5bd94`](https://github.com/AppleWin/AppleWin/blob/6c579da5bd9460ebf7c6051a6d635efbd1375c85/source/SSI263.cpp),
the primary `Update()` PCM loop, not the `SSI_Output()` logging formula nor the different
DUR+1 debugger/full-speed fallback. If the latched function is frame mode, the effective
DUR is 3; otherwise it is the current DURPHON high two bits. For N source samples, the
native 22050 Hz output-frame count F is:

| Effective DUR | PCM operation | F |
|---|---|---|
| 0 | One source sample per frame | N |
| 1 | Skip source offsets 3, 8, 13, ... | N - floor((N+1)/5) |
| 2 | Average pairs | ceil(N/2) |
| 3 | Average groups of four | ceil(N/4) |

- DUR=1 follows the literal upstream counter: skipped samples do not increment its mod-4
  read counter, so it is 5 source samples per 4 output frames, not 4/3.
- AMP scaling is truncated per source sample before integer averaging, as upstream. A
  final incomplete group outputs silence.
- PA ($00) renders silence and leaves the PCM cursor where it is.
- This grid is the SOUND only: the IRQ period is the data sheet's
  ([Period](audio-ssi263.md#period)). Playback repeats on the native frame grid.
- Host resampling is sample-and-hold at x1 and below (`resampleAccum_`). RATEINF
  pitch/inflection and articulation are not synthesized.
- **Silence preserves the PCM position.** AMP=0 and FILFREQ=$FF suppress the output
  without pausing or rewinding playback, on both the immediate and cycle-stamped paths
  (AppleWin's `Update()`, lines 605-654 at the revision above). Host-card mute is
  separately ramped over 5 ms and also leaves playback running.

`ssi263_phoneme_map` compares all 64 codes × 4 DUR values × frame/phoneme functions × 3
clocks against an independent transcription of upstream's read/average/skip loop, plus all
15 nonzero amplitudes, and each silent interval against an audible twin, including a
phoneme wrap at 22.05/44.1/48 kHz.

## `formant`

Computes the sound from the registers: the inflection value is the pitch (a glide toward
I10-I6 in the transitioned mode, at the native voice's speed) and FILFREQ moves the vocal
tract. Constants [F] (`Ssi263Formant.h`).

## Under the speed menu

`fillAudio` and `fillAudioTimed` take the pacing k (`HostPacing.h`; the card derives it
from its two clocks). Each voice renders emulated time at the host rate over k: the
recorded phonemes step `22050 · k / host rate` native frames a sample, the native voice
clocks `XCK · k / host rate` ticks, the formant voice runs its filters at that rate. So x2
is the x1 voice twice as fast and an octave up, as the speaker is. For k > 1 a host sample
spans more than the x1 render puts in one, and the recorded and native voices average what
it spans (a box) instead of picking one value; at x1 neither path is reached.
