# Porte Parole speech card

How the MEA8000 speech card is emulated, what its engine leaves out, and what its own software was seen to do.

Files: `src/PorteParoleCard.h`, `src/PorteParoleCard.cpp`, `src/Mea8000.h`, `src/Mea8000.cpp`, `third_party/porteparole-mea8000/src/Mea8000.h`

Catalog `porteparole`, slot 4 by default (`--slot 4=porteparole`). The synthesis is **Sébastien Pourcel's MEA8000
engine**, imported unchanged at `0984c9ef`, credited, GPL-2.0-or-later. The author has validated his engine in
practice against his card; POM2's integration is checked against that engine, with no new claim of independent
hardware validation. His AppleWin-specific DirectSound wrapper is not compiled.

## Engine

`Mea8000.cpp` is a copyable adapter plus binary snapshots. The core owns all synthesis and quartz timing:
4 MHz, 480 clocks per native sample, 48 kHz output, 12-clock REQ turnaround, busy-write rejection, pitch and
noise, floating-point resonators (including decay while stopped), FM2 code 16 = 1110, and its analogue
LP4 3 kHz / HP2 120 Hz output profile.

[B] Philips Technical publication 101 (13 May 1983, page images) specifies three things this engine leaves out:

- Exact pitch and pitch increment are the table values times 1.024 (p. 7): the engine's pitch is 2.34 % below
  the document's.
- After the starting pitch REQ waits up to 8 ms, then 8 to 64 ms before the first frame sounds (pp. 10-11;
  Signetics' MEA8000 sheet, September 1985, Fig. 7 p. 5-279, also gives "<8ms").
- The samples are interpolated to 64 kHz into an 8-bit DAC (pp. 5, 12).

[F] Which a real card does: settled by a recording of one, with REQ timed.

## Card

- **Clock.** CPU cycles convert to quartz clocks independently of the host audio rate. The accumulator keeps
  the undivided numerator modulo CPU Hz: adding divided clock fractions loses a quartz clock at exact PAL/NTSC
  boundaries depending on instruction slicing.
- **Rebasing.** On restore, attach and power the cursor uses the completed Memory bus counter (the CPU's
  absolute counter minus its instruction scratch), or the previous opcode is skipped. `onTimeJump` rebases it
  too, so a CPU-only jump synthesizes no elapsed time from the abandoned timeline.
- **Mixer.** The 48 kHz stream is linearly resampled; at 48 kHz the queued PCM equals the reference sample for
  sample. Under the speed menu's pacing k it is resampled to the host rate over k (`pushSample`,
  `HostPacing.h`; k from the card's paced and machine clocks): x2 is twice as fast and an octave up. For k > 1
  a host sample is the average (a box) of the 48 kHz steps it spans, not an interpolation between two.
- Temporary and host queues are bounded; silence still advances the core so resonators settle between
  utterances.
- **Bus.** A0 register mirrors, floating bus in D0-D6 (the data sheet leaves these pins floating), no slot ROM
  or IRQ. Ctrl-Reset leaves speech running, power resets it.
- **Not modelled**: optional socket Z7 memory, J2 speaker pass-through, the write synchroniser.

## Snapshots

`PPA` v3 / `MEA` v2: all 51 reference state fields (noise, output filter histories and output scheduling phase
included) and the quartz conversion remainder with its CPU frequency. v2 card blobs remain readable. v1 blobs,
from an earlier synthesis engine, are rejected without changing the card: they cannot resume speech in this
one. The host audio queue and resampler reset on load.

**Trap.** Integer fields are checked before calling upstream `LoadState`: its native exceptions cannot be caught
by the standard WASM build, where a corrupt buffered-byte count aborts the module.

## Tests

| Test | Checks |
|---|---|
| `mea8000_upstream` | the original 187 checks |
| `porte_parole_reference` | byte acceptance, REQ, states and exact PCM through adapter and card, across all frame durations, noise, STOP, CONT, busy writes, snapshots and chunk boundaries |
| `porte_parole_card` | slot bus, host resampling, reset, snapshots, the manual's polling driver running on the 6502 |
| `mea8000_snapshot_validation` | 26 invalid field values, atomically; the same standalone test runs in WASM CI and release builds without enabling exceptions globally |
| `porte_parole_probe` (manual) | boots Ediciel's disk, exports WAV; `--disk2 PATH` mounts a copied second disk; logs screens before input |

## Original software (exercised 2026-11-08)

With the ][+ ROM, Disk II in slot 6 and Porte Parole in slot 4; all 51 scheduled audio windows are nonzero.
The logs and WAVs were not kept; `porte_parole_probe` makes them again.

- `CLAVIERPARLE`: nonzero PCM for every A-Z / 0-9 key (36 separately paced keys).
- The text synthesizer translates `IL FAIT BEAU` to `- I L- FAI- BAU.` and speaks it three times (~0.92 s of
  chip activity per reading).
- The original $0300 Ediciel driver plays all four `LOGO0.R` messages.
- EdiLogo boots, loads the manual's `LOGO.PARLE` procedures, runs `PARLER`, reloads the procedures, executes
  `ESSAI` (square, spiral, circle; messages 1/2/4), then `PARLE 3` and `SILENCE`, returning to its prompt. Its
  support binaries and bank were copied byte for byte onto a working copy of its disk, as the manual instructs.
- The graphic editor loads and plays `BRUIT1.U` and `MUSIQUE.U` with both P (current) and O (original).

These are software compatibility / PCM checks; the user also confirmed the live keyboard's letters and digits
by ear. They do not establish phonetic correctness of every message or analogue parity. PICOLO was not in the
acquired EdiLogo disk images and is untested. One initial GUI boot showed an I/O error after selecting `/speed`
preset `max`; it was not reproduced identically.

The MAX preset (the 1,000,000-cycle bucket) is fast-forward at the nominal clock, times any installed
accelerator, which preserves the Disk II bus/CPU ratio; overclocking the CPU alone stalls the boot in the Disk
II ROM. `device_clock_fanout` verifies MAX under NTSC/PAL and boots an actual Disk II PROM from a synthetic
marker disk. Every budget has the same split (STORAGE-015): docs/dev/clock-threading.md § Clock, worker thread and clock sources.
