# Debugger: Step Back and Run Back

How does POM2 go backwards, and when does it refuse to?

Files: `src/EmulationController_TimeTravel.cpp`, `src/EmulationController.h`, `src/Debugger.h/.cpp` (`setReplaying`, `probeInstruction`), `src/HostIoEpoch.h`, `src/HeatReplayMute.h`

There is no undo log: the verbs use the [rewind ring](state-rewind.md) (the whole machine once per video frame) and
re-execute. The check that makes a landing trustworthy, and what a replay may not touch:
[debugger-replay-witness.md](debugger-replay-witness.md).

## The two verbs

- **Step Back** (Shift+F7) restores the newest frame before now and re-executes to the instruction before this one,
  counted, not timed: run to the present counting instructions, restore again, run one fewer. It takes one entry off the
  execution history and keeps the profile; a time jump from anywhere else clears both.
- **Run Back** (Ctrl+F7) replays the frames newest first, each up to where the next begins, and lands on the LAST boundary
  a breakpoint (PC or memory, with its conditions) would have stopped at; with none, on the oldest point. It works for
  0.8 s at most (it holds the state lock on the UI thread, and a RamWorks frame is megabytes to restore;
  `setRunBackBudget` is the tests' seam), then lands where it got to and says so (`Reason::RunBackPaused`): Run Back
  again goes on.
- Not Backspace: it corrects a value typed in a panel field.
- The debugger is told it reads the past (`Debugger::setReplaying`, `probeInstruction`): no pass is counted, "ignore N"
  does not apply, and none of the hook's methods is called, so a trace file, the profile and the OS-call traces see
  nothing. Cards' trace lines and a card Z80's BDOS trace are muted (`OsCallTrace::setMuted`).
- The frames after the one replayed from leave the ring, as with the Rewind panel's "resume here".
- The rewind is off by default; a "Rec" box beside the buttons shows and toggles it (owner's ruling, 2026-11-27:
  recording is the user's to turn on).
- Both buttons are greyed, with the reason in the tooltip (`debugCanStepBack`), when the machine runs, the rewind is not
  recording, no frame is older than now, or a write a rewind cannot undo has landed.

## How the replay runs

- **The CPU hook stays ATTACHED** (none of its methods called): `M6502::step` splits an interrupt entry from the handler's
  first instruction only when a hook is present, and a breakpoint on a handler's first instruction would otherwise sit
  inside a step no replay could see.
- **The present is captured as a rewind frame first** (`capturePresent`), so a replay given up puts the machine back
  exactly, the stop being shown included, not by a second replay that would fail the same way. Reusing a frame already
  stamped on the present, it records that frame's input again, so an abandon does not revert a key or a pointer given
  while stopped.
- **The landing's run-up.** A landing first re-executes the two frames before the one it restores, so the video
  soft-switch log and the published frame are rebuilt (`Memory::setKeepVideoLogOnRestore`); without it the Beam Inspector
  has no page flip to show. The run-up is abandoned like the main replay when it reaches the outside (`outsideEpoch()`
  moved). The caller reads the frame's phase as it restores it, and `landAfterReplay` keeps the log only if the run-up
  stands on that cycle AND that phase.
  Aiming at the cycle alone was never seen to cost an instruction, but the landing does not rest on that: no frame a run-up
  can reach stands past the first boundary of its cycle (a tick's capture follows a slice, which ends on the first boundary
  at or past its target; captures made between two Steps carry a replay barrier on their own cycle), and at stock speed or
  faster an instruction that touches the Apple advances the cycle, so the ones sharing a cycle never reach the log.
- A replay that stalls, overshoots, reaches the outside or fails the check is abandoned; the ring is emptied only if a
  medium was written.

## When a card's processor holds the bus

The parked 6502's PC is not probed; the unit of Step, Step Back and Run Back is one instruction of that processor
(`SlotPeripheral::dmaStepOne`, a DD/FD prefix with its opcode). The ALS card's 6 MHz Z80 retires several in one CPU
cycle, so "the present" is the cycle AND the bus masters' place in it (`dmaPhase`, summed by `dmaPhaseNow`): the replay
stops there, a Run Back limit is reached there, and the present is captured afresh rather than taken from a frame stamped
on its cycle.

Pinned by `card_snapshot_contract` (Step Back and Run Back with the ALS on its RAM; after each of 40 Step Backs over a
program toggling PAGE2 and writing the text page between NOPs, the video log (events, published frame, write log) equals
the forward run's) and by `als_cpm_card` / `softcard_toggle` (N Steps advance the bus exactly as one run of the same N
instructions).

## Replay barriers: what no replay crosses

`replayBarriers_`, an ascending list of cycles (`markReplayBarrier`, `replayBarrierFor`). Back is open down to a barrier,
not across it, and the buttons say so.

| Barrier | Why |
|---|---|
| A change of an accelerator's speed (Zip Chip, TransWarp, FASTChip, the //c+) | the worker samples it every 4096 cycles, a replay keeps its frame's ratio: the beam would end up elsewhere |
| A reset verb | the ring keeps its frames across a soft or hard reset; a replay from before would run the old program past it |
| A change by hand while stopped (`noteChangedByHand`): Memory Viewer byte, the PC, the paint editor, the AI control server's register and memory writes | a Step Back from an older frame would silently undo it |
| A byte exchanged with the outside (`HostIoEpoch.h`) | a serial peer, a network or a MIDI port cannot be rewound |

Also refused: while a paste is being typed (the replay would swallow it), while a cassette plays (the tape would run
ahead), and while a card holds a host connection a restore would close (`SlotPeripheral::holdsHostConnection`: an open
Uthernet II socket, frames an Uthernet I received and the guest has not read, bytes a Super Serial Card received).

**What counts as an exchange**: `SuperSerialCard` (a byte sent, a received byte taken), `PassportMidiCard`, the
Uthernet I's CS8900A (a frame sent or taken), the Uthernet II's W5100 (a socket command, or a frame a raw socket takes
off the backend), a FujiNet call. Not a register poll, which a network driver does every frame. A rewind capture that
sees the count moved puts the barrier on itself. It is not the media-write epoch: an ordinary rewind scrub over a serial
session stays the user's call.

**Host INPUT goes through the same counter**: `Keyboard` (a key latched, a held key changing, a pasted character taken),
`PaddleInputs` (a value or a button changing; Shift and Control only when a wiring carries them) and the three mouse
devices report a CHANGE, never a state being restored. Three rules (comment on `hostIoSeen_` in
`EmulationController.h`):

1. While the machine RUNS, the capture ending each frame puts a barrier on itself if something arrived during the frame.
2. When it STOPS inside a frame, something that arrived since the last capture lies in a span no frame covers: the way
   back is closed until it has run on.
3. What arrives while it STANDS STILL closes nothing (the pointer crossing the screen on its way to the Debugger changed
   no past). When the machine then executes with it, a frame is captured right there, new input included, with the barrier
   on it (`reconcileOutsideBeforeExecuting`), so back stays open down to that point. A step that itself sends a byte is
   reconciled the same way as it ends.

**Known and left**: the floppy autosave, about a second after a write, empties the ring even under a stopped machine;
a rewind never spans a capture.

## What a replay leaves alone

- The Memory Heatmap and the `$C066-$C069` cycle monitor record nothing (`pom2::HeatReplayMute`, thread-local, held for
  the whole verb: the replay steps the CPU on the caller's thread with the worker parked). After an abandon the map is
  untouched; after a landing it restarts at the next real access, as after any rewind.
- A Mockingboard music capture (VGM / YM) and its AY inspector trace take no replayed write and no frame restore's
  register dump (`HostReplayMute`). Once the verb is over, `SlotPeripheral::onReplayEnded` has the capture record the
  registers where the machine now stands, once.

## Measured

- Mockingboard T1 IRQ every 1000 cycles: 3000 forward steps then back, every boundary identical (64 KiB as the CPU sees
  them, registers, cycle); five frames replayed back and forward land on the same cycle and state.
- A Step Back took 0.4 ms, measured before the present was captured and witnessed on the way in.

Pinned by `debugger` (`tests/debugger_gates_cases.h`).
