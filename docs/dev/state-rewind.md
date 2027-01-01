# Rewind / time-travel: ring, transport, policy

How does the rewind ring store and restore frames, who may touch it from which thread, and what may a rewind never cross?

Files: `src/RewindBuffer.h/.cpp` (storage), `src/Rewind_ImGui.h/.cpp` (panel), `src/EmulationController_TimeTravel.cpp` and `EmulationController` (transport), `src/Block512Backing.h` (`noteMediaWrite`).

MicroM8-style: continuous recording with scrub, step back and hold-to-rewind
live. The ring is a `std::deque<Frame>` indexed by `emuCycles`. What each card
records: [state-card-blobs.md](state-card-blobs.md).

## Storage: keyframes + XOR deltas

- A full `MachineSnapshot` blob is ~175 KB on a stock IIe. Every
  `keyframeInterval_` frame (default 120 ≈ 2 s) is a full *keyframe*; the rest
  are XOR *deltas* against the previous frame, stored as changed byte spans
  coalesced across gaps of up to 16 B. A 30 s ring drops from ~315 MB to ~10 MB.
- `reconstruct(i)` copies the nearest keyframe ≤ i and applies the deltas
  forward. A blob size change starts the delta with a resize record.
- **Eviction** keeps a keyframe at the front: it drops the oldest chain up to the
  next keyframe, or, if none exists, promotes the first delta to a keyframe
  before dropping its base. Two caps, whichever binds first: `maxFrames_`
  (default 1800) and `maxBytes_` (default 256 MiB). The byte budget bounds
  RamWorks (~10 MB keyframes); it buys fewer frames of history. One frame is
  always kept.
- `capture` **swaps** the scratch and the running blob instead of
  move-assigning, so the scratch keeps its capacity (`rewind_delta`).
- Re-enabling Record drops the ring (`rewind_roundtrip`).

## Capture points

- `EmulationController::workerLoop()` (threaded) and `tickFrame()` (WASM, single
  thread), both at the quiescent frame boundary *after* the CPU budget is spent.
  The IWM's drive-disable pulse runs inside `runCpuSlice`, on the 4096-cycle
  grid, not at the frame boundary.
- `rewind_.enabled()` is checked before taking `stateMtx`, so a disabled ring is
  zero-overhead.
- Three more sit off the frame boundary: the frame of the machine as it stands
  when host input or a peer exchange meets a Step or a resume
  (`reconcileOutsideBeforeExecuting` / `reconcileOutsideAfterStep`), and the
  present captured by Step Back / Run Back (`capturePresent`).
- A scrub left by ANY Play or Step (the panel's resume, the toolbar, Machine ▸
  Run, a Step) puts a replay barrier on the frame it leaves
  (`rebaseReplayBarriers`, called by `rewindEndAndResume` and by the queued cut
  `applyPendingRewindCutLocked`): the seek restored the frame's state but not its
  keyboard or pointer, so no replay may start on it.

## Transport and threading

- `enabled()` is atomic. Every other `RewindBuffer` method touches `frames_` and
  needs exclusive CPU + memory access.
- The UI restores while the worker is *parked*: `rewindBeginScrub()` sets
  `Mode::Stopped`, then `waitUntilParked()` spins (bounded) on `workerParked_`,
  set in the worker's Stopped CV wait, so the in-flight Running frame cannot
  overrun a restore. The Running branch re-checks the mode only between its
  4096-cycle chunks, so the chunk in flight finishes first.
- `rewindSeek` / `rewindSeekToCycle` restore under the lock.
  `rewindEndAndResume(i)` restores i, calls `truncateAfter(i)` to drop the
  abandoned future, then resumes.
- Every restore calls `flushAudioForRewind()` (speaker reset), so a time jump is
  silent instead of popping.
- The accelerator's multiplier is the controller's, in no section: the ring keeps
  it with each frame (`FrameInfo::clockMultiplier`).
  `EmulationController::restoreFrameLocked`, the one way any verb restores a
  frame, fans that clock out before the cards take their records, as a session
  does. Otherwise the next slice rescales what has just been restored
  (`rewind_transport` 13).
- The ring is cleared on `coldBoot` (RAM wipe: a different machine), on a profile
  switch, and on every coordinator mount or eject (a host-side media swap makes
  the recorded timeline a different machine).

### Stamps are strictly increasing, and that is enforced

`indexForCycle` walks the deque and breaks at the first frame past its target, so
one out-of-order frame breaks every seek beyond it and makes `newest - oldest`
(the panel's span) meaningless. The toolbar Play button, Machine ▸ Run, the
`machine.run` palette command and the kiosk menu all call
`setMode(Mode::Running)` directly, so two layers protect the timeline:

- `RewindBuffer::capture` drops every frame stamped at or after the incoming one
  before appending (`dropAbandonedFuture`, one compare on the hot path). A jump
  back past the oldest frame clears the ring, so the restart is a keyframe, never
  a delta against a dead timeline. Every capture goes through it, so it also
  covers a snapshot load that forgot its `rewind().clear()`.
- `EmulationController` owns the scrub (`rewindScrubbing()`). Leaving Stopped
  through Play or Step queues a cut at the scrubbed frame's cycle, because
  callers can already hold `stateMutex` when they set the mode. The controller
  applies the cut under that lock before executing from the scrub, capturing,
  seeking, opening another scrub or starting a debugger replay. The cut stays
  valid if the history cap evicts frames and shifts their indices.

Pinned by `rewind_roundtrip` case 5 (a jump back drops the future, survivors
still reconstruct, a full abandon restarts on a keyframe) and `rewind_transport`
(a bare `setMode(Running)` ends the scrub, cuts the old branch before another
scrub can use it, keeps later captures monotonic).

## Writes a rewind may not cross

The rule is in [conventions.md](../conventions.md) ("A rewind may never cross an
irreversible write"). The ring never captures a block device (up to 32 MiB), a
3.5" image (800 KB) or a writable WOZ (its authoritative bits are in `wozRaw`,
not the nibble buffers). Rolling RAM back over a ProDOS SAVE while the volume
stays written corrupts it: the restored directory and bitmap disagree with the
blocks, and the next allocation cross-links them.

- Each such path bumps `pom2::mediaWriteEpoch()` at the storage leaf
  (`pom2::noteMediaWrite`, `Block512Backing.h`), so paths that do not exist yet
  are covered: `Block512Backing`'s block writes, `Disk35Image` /
  `Disk35Image_Bitstream.cpp`, the writable-WOZ paths in `DiskImage.cpp` /
  `DiskImageWozFlux.cpp`, `VsDriveProtocol.cpp`, the FujiNet block writes, and
  every printer path (`PrinterCoordinator`, `PrinterCard`, `GrapplerCard`,
  `CentronicsPrinter`, the SSC and CCS 7710 taps, FujiNet's printer unit):
  printed output is irreversible too.
- `EmulationController::noteMediaWrite` compares the epoch at the capture point
  and clears the history when it moved, so the timeline restarts *after* the
  write. One atomic load per captured frame: acquire, pairing with the release on
  the bump, which can come from the 3.5" write-back thread or the UI.
- **The seek and the resume consult it too**: nothing captures while the worker
  is parked, so `rewindSeek`, `rewindSeekToCycle` and `rewindEndAndResume` call
  `noteMediaWrite()` first. An eject, a printed page or a deferred 3.5"
  write-back between two slider drags must drop the ring (`rewind_transport`
  case 11).
- **Non-WOZ Disk II nibble writes deliberately do not bump**: they are captured
  and a rewind undoes them. The floppy autosave's **capture** does bump
  (docs/dev/storage-autosave.md § Floppies): once a track is on
  its way to the file, the ring restarts after it.

**Known gap**: writable-WOZ writes are not *undone*, only made un-crossable. WOZ
originals are typically write-protected anyway; a follow-up if a writable-WOZ
workflow needs it.

## The cassette recording follows the rewind (CASSETTE-002)

A SAVE in progress lives in memory until the tape file is written, so the ring
keeps time-travel during one instead of clearing on every edge. Each frame
carries an opaque 64-bit `sideMark` (`RewindBuffer::capture`,
`FrameInfo::sideMark`), here `CassetteDevice::recordMark()`: recorded-duration
count, cycles since the last toggle, output level, recording-started.

Every restore (`rewindSeek`, `rewindSeekToCycle`, `rewindEndAndResume`) calls
`rewindTapeTo` after `flushAudioForRewind`, and `rewindRecordingTo` cuts the
recording to that count. The cut tail goes to a redo buffer, so a scrub back and
forward loses nothing; the first new `$C020` edge drops it. The next duration
counts the silence the frame was already in. A tape FILE already written is left
alone. Pinned by `cassette_hostile` (device) and `rewind_transport` (controller,
a `LDA $C020` loop).

## Panel

Machine ▸ "Rewind (time-travel)".

- Record toggle, timeline slider, |< / << hold / <| / |> / resume transport,
  history-length slider (5–120 seconds). `F6` = hold-to-rewind in the window or
  during kiosk play (polled in `MainWindow::render`, survives ImGui capture,
  needs recording enabled).
- PC trace: the 6502 PC of each frame (`FrameInfo::pc`), copied under the lock
  once per visible frame. Hover reads the copy; a click, a drag and the PC-prefix
  Previous/Next seek by the frame's cycle stamp (`rewindSeekToCycle`), so a
  keyframe group evicted while the worker parks cannot shift the target. Disabled
  while Record is off. Pinned by `rewind_trace`.
- The cursor is the panel's own; the scrub flag is a *view* of
  `EmulationController::rewindScrubbing()`, resynced (`syncScrub`) on entry to
  `render` / `beginScrubIfNeeded` / `releaseHold`. A panel keeping its own answer
  believes it is scrubbing after a toolbar Play: its next drag seeks a running
  machine, and a released `F6` resumes from a stale cursor.
- Recording is off by default (`RewindBuffer::enabled_`, the `rewind_enabled`
  startup fallback). Desktop persistence stores `rewind_enabled` and
  `rewind_history_seconds`, converted to frames with the active profile's refresh
  rate. The 256 MiB payload budget can retain less than asked.

## Tests

`rewind_roundtrip`, `rewind_delta`, `rewind_transport` (a real worker thread
*and* the `tickFrame` path), `rewind_trace`; the card side (`rewind_slot_state`,
`rewind_audio_state`, `rewind_disk_write`) is in
[state-card-blobs.md](state-card-blobs.md#tests).
