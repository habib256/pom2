# Recording host input (`.pom2rec`)

How is host input recorded at its exact CPU cycle and replayed, and what ends or refuses a recording?

Files: `src/EmulationController_Input.cpp` (mechanics), `src/InputRecording.h/.cpp` (file and session), `src/InputEvent.h` (event type, limits), `Memory::setInputTap` (the hook), `src/HostClock.h`, `src/HostIoEpoch.h`, `src/EmulationController_Reset.cpp`.

File ▸ Record input keeps every input that reaches the machine from outside,
stamped with the CPU cycle it was **applied** at. File ▸ Play a recording (or a
drop, or `POM2 file.pom2rec`) re-runs it on the machine it started from. Not in
the browser build yet.

## Why the cycle is exact

The machine is deterministic; WHEN an input lands is not (the UI writes a key
while the worker is mid-slice). While recording, Memory's input forwarders (keys,
held keys, the three pastes, paddles, buttons, Apple keys, Shift/Control wires,
the Sirius joyport) and `routeHostMouseLocked` hand the input to the tap. The
worker applies it at the start of its next slice (`inputSliceLocked`, the first
line of `runCpuSlice` and of `stepBusMaster`), an instruction boundary, and
stamps it with that cycle. A key is up to one slice (4096 cycles) late. A
playback cuts its slices to end exactly on each entry's cycle. Level inputs (a
paddle written every frame) are recorded on change only.

## What is recorded

- **Keys.** A `Key` entry's `b` is its `pom2::KeySource` (`Keyboard.h`): 0 =
  typed by the host key just pressed, 1 = injected (on-screen //e keyboard, a
  gamepad's Space/Return buttons, the kiosk band). Only a held key's own
  character arms the encoder's auto-repeat: a key that typed nothing (a ][+
  Delete, a dead key) must not take the repeat of the next injected character.
  Older recordings carry 0. Pinned by `input_recording` and `paste_smoke`.
- **Pastes**: what the keyboard can take, at most 4 × `kPasteMaxChars` bytes, cut
  on a UTF-8 boundary (`pom2::recordedTextLength`), not the whole clipboard: the
  decoder refuses a text over 1 MiB, which would make the file unreadable.
- **The three resets** (each with a Locked body the playback calls) and **every
  CPU clock change** (`applyAcceleratorClock` → `applyClockLocked`): an
  accelerator or the speed menu changes what the Disk II's platter and the beam
  see. During a playback only the recorded changes apply.
- **Clocks the guest reads** (No-Slot Clock, ThunderClock, the Vs drive's ProDOS
  date) go through `pom2::hostLocalTimeNow()`. A recording or playback overrides
  it with the recording's start second and UTC offset plus the EMULATED time
  since, so a date replays the same bytes anywhere.
  - Emulated time is counted on the beam's clock (`Memory::videoNow`), not the
    CPU's cycle counter: under an accelerator the date would run up to 4x fast.
  - The decoder refuses a Start whose second is outside [0, 2^40) or whose offset
    is beyond ±18 h (`startClockIsSane`).
  - While that clock is in place its fields are the recording's local time
    carried as UTC. A clock the guest has set is kept against
    `pom2::hostClockInstant` (the recording's zone taken off) and read back as
    UTC fields, so it does not depend on the zone or daylight-saving rules of
    either host. Only a clock loaded from an older record still uses
    `hostClockToTime` / `hostClockFromTime`.

## The start

- **Levels.** The session holds no game port and no keyboard levels, and a level
  is only recorded when it changes, so the Start entry carries them in its text:
  `Memory::sdkPaddleState` (paddles, PB0-2, Apple / Shift / Ctrl wires) then
  `appendSdkKeyboard` (key latch and strobe, held keys), the bytes Step Back
  keeps per frame. The playback applies them before it checks the start's
  fingerprint; a Start without them is refused.
- **Wiring.** A `Wiring` entry follows Start: the //c's 40/80 key and the joyport
  mode, which neither the levels nor the session carry (`wiringEntryIsSane`). A
  recording without one plays on the playing host's wiring.
- **Mouse baseline.** A Mouse entry is the host's running counters, and a mouse
  turns the DIFFERENCE from the last ones into motion, so the first entry means
  something only against the counters held at the start.
  `beginInputRecordingLocked` seeds every mouse with the live counters and button
  (`lastHostMouseLocked`, `seedHostMiceLocked` → `SlotPeripheral::seedHostMouse`)
  and always keeps them in Start: `b` = x | y << 8 (`packMouseBaseline`), `c` =
  the button (a recording can start mid-drag). With no mouse on the bus they are
  the host pointer and no entry uses them. `beginInputPlaybackLocked` seeds the
  same baseline before the first entry. The AppleWin card's priming poll must not
  drop what a seeded mouse banks.
  - Why not delta entries: absolute counters are what the level filter
    deduplicates and every feeder sends, and one baseline makes them exact.
  - `lastHostMouse_` is the LIVE pointer, set by `routeHostMouseLocked` whatever
    becomes of the update (no mouse, deferred by a recording, dropped by a
    playback). The end of a playback seeds the mice with it, so the pointer
    resumes without a jump. During a playback the host's mouse is dropped like
    its keyboard (the tap answers "taken").

## What ends a recording

It ends at that cycle, says why, and the file is saved by itself.

| Cause | Where |
|---|---|
| Bytes coming IN from a peer: SSC receive, Uthernet, FujiNet, the ADTPro Server's cassette line | `pom2::noteHostExchange`, a counter apart from `noteHostIo` |
| A change by hand | `noteChangedByHand` |
| A disk change | `noteHostMediaSwap`; the StorageCoordinator commands through `invalidateRewindForMediaChange` |
| An external 3.5" drive connected or disconnected | |
| A time jump | `noteTimeJump` |
| A profile switch | |
| A change of the machine's cards: Slot Config's Apply, a card shortcut | the slot rebuild's `invalidateHistoricalState` hook, `MainWindow.cpp` |
| A wiring the guest reads, changed by hand: a Shift-key mod, the game port plugged, the //c 40/80 key, the joyport mode | `noteWiringChangedLocked` |
| The entry cap, 50 million | `kMaxRecordedEntries` |
| The file size, 256 MiB, what the reader reads back | `kMaxRecordingFileBytes` |
| `bootFromSlot` | |
| The CPU socket's accelerator (Zip Chip, FASTChip) installed or removed by hand | `EmulationController_Socket.cpp` |
| The cassette deck operated by hand | |
| Quitting POM2 (saved at quit) | `main.cpp` |

**Ended after the fact.** `noteTimeJump` runs AFTER the restore at every caller,
`noteChangedByHand` after the edit: the machine is no longer the recorded one,
and after a jump back its cycle is earlier than the last entry. Those two end
with `machineAlreadyChanged`: the End entry goes on the recording's last slice
boundary (or its last entry, whichever is later), with no closing fingerprint,
and the inputs still waiting reach the machine without being recorded.

**Refused at start:** a scrub, a card holding a host connection, a paste or a
cassette playing, a held key auto-repeating (the repeat's timing is not in the
start's levels), a 4play or SNES MAX card (they read the host's pads themselves).
Step Back is refused while a recording runs.

**Saving.** A save that cannot be written (full disk, read-only folder) keeps the
recording, held: File ▸ Save the last recording tries again, and so does quitting
(`putBackInputRecording`). Automatic saves publish a new file atomically; if the
timestamp is taken they use `-2`, `-3`, and so on before `.pom2rec`.

## Checking a playback

- Every 15 frames (and at the end) the recording stores the machine's fingerprint
  (`machineFingerprintLocked`: cycle, registers, the 64 KiB CPU view). The
  playback compares at the same cycle and stops at the first difference, or when
  no instruction ends on an entry's cycle, and says where
  (`inputPlaybackDiverged`).
- The host is not heard while a playback runs. The CPU worker is parked from the
  session load to the first entry (`playInputRecording`): a slice run in between
  leaves the machine off the recording's first cycle.
- Opening a recording while the input journal is active is refused.
- The entries are checked before the session load, including the Start entry and
  its levels. The Start's cycle and fingerprint can only be compared after the
  load: a file that fails there is refused with the recording's session left in
  place of the machine that was running.

## File

`POM2INPT`, version 2, the only one read: another version is refused with a
message asking for a new recording. The encoded session (`.pom2session` payload,
disks embedded), then fixed-layout entries (cycle, kind, three ints, four
doubles, hash, a second count, text). A POM2 from before the `Wiring` kind
refuses a file holding one as an entry it does not know. Written unlocked, at
stop, to `<user data>/recordings/rec-YYYYMMDD-HHMMSS.pom2rec`
(`pom2::newInputRecordingPath`).

The writer checks the 32 MiB session, 1 MiB per text field and 256 MiB file
limits before writing. A failed size check leaves the take available in memory.
The reader rejects bytes after the declared entries and returns no partial
session on error. File and in-memory replay both check device fields before
conversion. Key and mouse counters must fit a byte, held-key tokens fit 16 bits,
and switches and input source flags are 0 or 1. Paddle indices run from 0 to 3,
button indices from 0 to 2 and Joyport jacks from 0 to 1.

## Tests

`input_recording`: a real //e session with typing, a paddle and a Ctrl-Reset,
played on a fresh machine; one altered key, caught; a recording ended by a jump
back and one by a change by hand, both played to their end; the start's paddle
level, and a start without it refused; the start's wiring, a wiring change ending
the recording, a failed save kept; a 2 MiB paste; the zone-free clock arithmetic;
a guest polling the AppleWin Mouse Card through its PIA, recorded from mid-drag
and played under another, moving pointer on every fingerprint, and off the
recording once its baseline is the playing host's; the 68705 and //c IOU mice
seeded at both ends.
