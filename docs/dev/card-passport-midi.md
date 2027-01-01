# Passport MIDI

How the MIDI card's timer and ACIA are modelled, and how its bytes reach a `.mid` file or the host's synthesiser.

Files: `src/PassportMidiCard.h`, `src/PassportMidiCard.cpp`, `src/Mc6840Ptm.h`, `src/Mc6840Ptm.cpp`, `src/Mc6850Acia.h`, `src/Mc6850Acia.cpp`, `src/SlotBusClock.h`, `src/MidiOutputCoordinator.h`, `src/MidiOutputCoordinator.cpp`, `src/MidiMessageAssembler.h`, `src/MidiMessageAssembler.cpp`, `src/MidiFileWriter.h`, `src/MidiFileWriter.cpp`, `src/MainWindow_Midi.cpp`, `src/HostMidiPort.h`, `src/HostMidiPort_mac.cpp`, `src/HostMidiPort_win.cpp`, `src/HostMidiPort_alsa.cpp`, `src/HostMidiPort_null.cpp`

Catalog key `passportmidi`, slot 2 by convention (Ultima V, Master Tracks, Passport's sequencers look there).
No ROM: an MC6840 timer at `$C0n0-$C0n7` and an MC6850 ACIA at `$C0n8-$C0n9`.

## Sources

| Grade | Source | Gives |
|---|---|---|
| B | Motorola data sheets (read 2026-11-18; scans in the 6800 catalogue at alshapton.github.io/MC6800Catalogue) | both chips |
| B | Passport's MH-02 manual (`PassportMidiCard.h`) | the card map, the ÷16 |
| A | board photos | the ACIA clock comes from phase 0: Passport's own card has no crystal, and phase 0 is the only clock Yamaha's version takes from the slot |
| F | inferred, `PassportMidiCard.h` (with what would settle it) | its division by 2 |
| D | MAME `a2midi.cpp` @ mame0289 | the 1 MHz timer clocks; RESET reaches the PTM and not the ACIA |

| Taken from `a2midi.cpp` | Deliberately not |
|---|---|
| `$C0nX` decode, unused registers read 0 | `ptm_irq_w` writes `m_acia_irq` (a copy of `acia_irq_w`): a timer IRQ is dropped by the ACIA's next transition. POM2 ORs both open-drain lines. |
| ACIA control and data at `$C0n8`/`$C0n9` | MAME's 6850 sends at once, from 500 kHz; POM2's transmitter is timed (below), from phase 0 / 2. |
| PTM C1-C3 at the bus 1 MHz | The 6840's three-E-cycle sync of an external clock (a constant offset). |

Both chips follow the MACHINE clock (`setMachineCpuClock`), not the speed menu's pacing.

## MC6840 (`Mc6840Ptm`)

- E clock = the slot bus's phase 0 through `SlotBusClock`, so an accelerator does not change the tempo. Time is
  skipped arithmetically, not tick by tick.
- A Time Out is the first clock after zero: N+1 clocks in 16-bit mode, (L+1)(M+1) in dual 8-bit (the data
  sheet's Figure 10: L=4, M=3 -> 20). Timer 3 has the ÷8 prescaler.
- Flags clear on a timer reset, on Write Timer Latches, on a Counter Initialization, and on a counter read that
  FOLLOWS a status read which saw the flag (the RS-RT sequence).
- [B] The [MC6840 register checks](../audits/sources-research-2026-12-28/decisions.md#mc6840-timer-registers)
  distinguish latch writes from counter loads. In measurement modes the new preset waits for a qualifying gate
  fall or reset (Motorola Table 8). POM2 holds the gates low, so those modes never time out. [A] Board photos
  show Passport G1/G2 tied low. [F] Passport G3 still needs a continuity test.
- [B] Passport MH-02 pp. 20, 24, 26, 28 reserves timer 3 for software. Offsets +6/+7 still reach it through the
  shared high-byte latch. Drum Sync SET/CLEAR use +E/+F. [F] The wiring of O1–O3 needs a schematic or
  continuity test.

## MC6850 (`Mc6850Acia`)

- [B] The [MH-02 control tables and MC6850](../audits/sources-research-2026-12-28/decisions.md#passport-midi-control-words)
  resolve the ambiguous example on p. 22: `$13` resets the ACIA, `$11` selects ÷16 8N2, `$15` selects ÷16 8N1
  with interrupts disabled. Data still flows under `$15` (`passport_midi`).
- **Double buffer.** A byte written with the shift register idle transfers at once ([F] the data sheet allows
  up to one bit time) and TDRE comes back; the next waits in the TDR until the frame ends: 10 bits × 32 bus
  ticks = 320 at 8N1, 313 µs NTSC. Passport's own programs set `$11`, 8 data + 2 stop bits: 11 bits = 352 ticks
  (User's Manual p. 17).
- **Each character leaves as an 8N1 receiver (a MIDI IN) assembles it**: the 7-bit formats put the parity bit
  in bit 7; the 8-bit-with-parity formats put it on the receiver's stop bit, so a 0 there is a framing error
  and the byte is lost.
- CTS/DCD wired active ([F]). Master reset drops the TDR and the shift register. A waiting byte starts on
  release of BREAK under the same idle-transfer assumption.
- **Receive.** [B] [Motorola pp. 8–9](../audits/sources-research-2026-12-28/decisions.md#passport-receive-overflow-and-break)
  defer OVRN until the valid RDR byte has been read; two completed frames via `receiveMidi` without an
  intervening read lose the second. [B] [MC6850 receive formats](../audits/sources-research-2026-12-28/decisions.md#passport-receive-parity-and-framing)
  determine data width, parity and the first stop sample. `receiveSamples` takes a completed word following a
  valid start bit; `receiveMidi` supplies an isolated 8N1 byte with [F] idle high after the stop. PE and FE
  follow the unread character across control changes, lost frames and snapshots. The separate
  `Mc6850Acia::receive` helper buffers unpaced host bursts. The desktop has no live MIDI input.

## Snapshot: exact to the cycle

- Flag bit 4 of the `ACI1` record says the chip's bus time and the character's end follow as IEEE doubles,
  restored bit for bit. TDRE, IRQ and the byte handed to the host land on the original's cycle at every capture
  offset (NTSC, PAL, under an accelerator: `passport_midi`).
- A record without them (time left as a truncated u32 of 1/16 bus tick) still loads, and is written back in its
  own form until the next character starts (canonical either way).
- At phase 0 / 2 a frame is a whole number of bus ticks; a clock that is not would lose its remainder in the u32.
- Under an accelerator the bus divider's own carry travels in the session's `BUSCLOCK` core section
  ([session format](../session-format.md)). The 6840 counts whole E clocks and saves timer 3's prescaler phase:
  no remainder to lose.

## Host side

**Time the output by the bus tick, never the cycle.** The card keeps every byte that finishes leaving, stamped
with its CPU cycle and its **slot-bus tick** (`drainMidiOut`, `MidiOutByte::busTick`). Under an accelerator a
cycle is worth a different time on each side of a change of speed (a Zip Chip slows slot 2 for 52 ms at every
`$C0A8/$C0A9` access, so a 200 ms rest is ~52k slow cycles plus ~592k fast ones), and no single clock converts
that stream. A bus tick is always `1 / busHz()` of the machine's time. The SDK hands the same stamp out
(`Core::MidiByte::busTick`, `Core::midiBusHz()`), and the libretro core times RetroArch's MIDI driver by it.

- `MainWindow::pumpMidiOut` drains the card each frame under the lock and hands it to `MidiOutputCoordinator`.
  `MidiMessageAssembler` (MIDI 1.0: running status, real-time inside a message, SysEx, system common) turns
  bytes into messages.
- **The `.mid`** (`MidiFileWriter`): format 0, timed **from the bus ticks only**, 960 ticks a second; a recording
  under x4 or a frozen window keeps the program's tempo and plays at x1 whatever k. It starts with the first
  recorded channel message or SysEx event; system real-time and system common do not start a take. A change of
  bus rate on the same card starts a new timing segment at the last observed tick. A card replug after an
  observed unplug starts at the replacement card's zero, even if it reused the address and reported a higher
  tick count.
- **Live output**: a sender thread plays messages through `HostMidiPort` at `anchor + ticks / (bus clock x k) +
  30 ms`, re-anchoring when a message is more than 500 ms early or 150 ms late (fast-forward, pause). When the
  card disappears or the port changes, every channel gets CC 123 + CC 120. Under host pacing k
  (docs/dev/clock-threading.md § Clock, worker thread and clock sources) the tempo is k times x1; the pitch cannot move, a note number is a note number.
- **Backends**: CoreMIDI destinations, a virtual source, and Apple's DLS synth AudioUnit on macOS; WinMM on
  Windows; the ALSA sequencer on Linux when CMake finds ALSA; none in the browser (the .mid still works).
  Setting `midi_out_port` (absent = the first output listed, `none` = silence); Audio Mixer > MIDI out.
- **A take is never lost.** One still running at quit is saved in the user data folder as
  `pom2-YYYYmmdd-HHMMSS.mid` (`-2`, `-3`… never replacing a file: each name is claimed by the exclusive publish
  itself, `publishNewFileAtomic`, so a second POM2 quitting in the same second cannot take it in between), in
  the system's temporary folder when that write fails, and the log names it
  (`MidiOutputCoordinator::saveRecordingInto`, `MainWindow::saveMidiTakeAtQuit`). When Stop and save fails, it
  leaves the take recording, every event kept, so it can be saved to another place.

## Not modelled

MIDI IN from the host (`receiveMidi` exists for tests); the SD MIDI ][+ clone's `$C0nC/$C0nD` alias (Apple2TS
answers it); the MH-02 drum-sync output ([B] Passport Designs manual §4.1, SET at $C0nE, CLEAR at $C0nF).

## Tests

- `passport_midi`: both chips' data-sheet numbers, a 6502 sending a Note On through slot 2 with 320 bus ticks
  between bytes, the OR'd IRQ, the assembler, the exact SMF bytes. Also `card_snapshot_contract`,
  `slot_configuration_coordinator` and the v7 session kind `PassportMidi`.
- Compiled, not run: the WinMM backend by the Windows CI job (MSVC), and the ALSA one by the Linux quick-compile
  job (GCC `-Werror`), which installs `libasound2-dev` and fails if `HostMidiPort_alsa.cpp` is absent from the
  build. CMake falls back to the null backend silently when it finds no ALSA; that check keeps the fallback
  from passing for coverage (first green run 2026-11-19). Only the macOS backend has been heard.
