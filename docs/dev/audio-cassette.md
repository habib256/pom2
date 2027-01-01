# Cassette deck and tape files

How the cassette port, the deck's transport keys and the `.aci` / `.wav` files behave.

Files: `src/CassetteDevice.{h,cpp}`, `src/CassetteRecords.{h,cpp}`, `src/cassettedeck/`

## Port and panel

- `$C020` toggles the output; `$C060` reads the input comparator's sign. Separate `AudioSource`.
- `$C060`/`$C068` never reach the deck on a //c-class machine: the 80/40-column switch on a //c, reserved (bit 7 reads 0) on a //c Plus, which has no such switch.
- `Pom2CassetteDeck.cpp` copies the deck state under the controller lock; the ImGui panel draws from that copy and returns ordered commands, which the host applies after drawing. The host also handles the file dialogs. `CassetteDeck_ImGui` uses Font Awesome (`fonts/fa-solid-900.ttf`) and falls back to `?` if missing.
- Counter and reels read the tape position (`CassetteDevice::tapePositionSeconds` / `recordedSeconds`, `DeckCounter.h`), never the UI's frame time: they stand still while the machine is paused, run k times faster under the speed menu's xk, wind back on a rewind, and do not move for FF on a program tape, which has no seek (`cassette_hostile`).

## Transport

| Key | Behaviour |
|---|---|
| PLAY | Arms only: the tape moves at the Monitor's first `$C060` read (`startPlaybackHere`). Continues from where the tape stands, so STOP then PLAY reaches the next program of a multi-program tape; at the end of the tape it moves nothing |
| STOP | Keeps the half-cycle under the head |
| REW | Goes back to the start, as loading the tape does (`--tape`, an insert then PLAY). Takes machine time (20x). PLAY releases it: on the desktop deck the tape plays from where the REW had got to. A second REW during the first changes nothing |
| Auto-rewind (opt-in, default off) | The first `$C060` read after more than 500 ms without one goes to the start, whatever PLAY did |

- The SDK's `playCassette()` and `--rewind` have no time between the two keys, so they finish the REW first (`finishRewind`). `rewindCassette()` releases a pause, which would hold the tape still.
- A REW let go part-way leaves the head inside the half-cycle it reached (`haltRewind`). With STOP's rule, the input keeps its phase either way; otherwise a resumed tape could play the rest inverted.
- The resume rule is one constant, `kPlayResumesWhereStopped` in `CassetteDevice::playTape` (false = PLAY from the start every time).

Pinned by `cassette_hostile` case 8, `pom2_core_api`, `cli_runner`.

## Round trip through the real ROM

Monitor `WRITE` on one machine, `READ` on a fresh one: 16/16 bytes back through `.aci` and `.wav`, 11025-48000 Hz, 8- and 16-bit, NTSC and PAL.

| Quantity | Value |
|---|---|
| Header half-cycle, measured | 652 cycles (784 Hz for a nominal 770) |
| READ's sync window for header tone | ~497 to ~2162 cycles a half ([C] the ROM dump: `RD2` $FF0A, `LDY #$24`, a 13-cycle `RDBIT` whose taken `BPL` crosses a page; past 164 samples Y wraps and a half reads short again) |
| ROM's 0/1 boundary | ~812 cycles of a full cycle (~0.79 ms); `CassetteRecords` uses the same |

## Loader rules (pinned by `cassette_hostile`)

- `WAVE_FORMAT_EXTENSIBLE` (tag `$FFFE`) takes its real tag from the SubFormat GUID's first two bytes.
- A `data` chunk longer than the file is clamped to what is there.
- The zero-crossing threshold is the signal mean (a linear pre-pass, clamped to ±0.9 × peak), so a line-in rip riding on a DC bias decodes.
- 24-bit PCM is accepted, including 24-bit samples in 32-bit containers.

## Recording and saving

- A capture auto-started inside `toggleOutput()` records its baseline post-toggle, in phase with real hardware and `--rec`.
- A machine rewind across a live capture cuts `recordedDurations` to the rewound frame's `recordMark()`; the cut tail waits in a redo buffer until the next toggle (CASSETTE-002). Cassette output never bumps the media epoch.
- **Suffix** (`resolveSaveTapePath`): an existing `.aci`/`.wav` suffix (case-insensitive) is kept and wins over `--save-tape-format`; otherwise the format hint, or `.aci`, is appended. `--save-tape out.mp3` produces `out.mp3.aci`; it does not encode MP3. Direct `CassetteDevice::saveTape` callers must supply the suffix: that method writes WAV only for `.wav`, ACI otherwise.
- ACI and WAV exports each stage under a unique temporary name beside the resolved destination, and check flush and close before replacing it. Two exports to the same file can each complete; the last replacement decides which is kept. `cassette_wav_tail` checks concurrent ACI exports, and both formats with a fixed temporary path (`.pom2tmp`) already occupied.
