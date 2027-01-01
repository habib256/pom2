# Card and device state in a snapshot

What must a card's snapshot blob satisfy, what does each device record, and what is deliberately left out?

Files: `src/SlotPeripheral.h` (`append/loadSnapshotState`, `append/loadReplayPacing`), `src/MachineSnapshot.cpp` (`SLOTn`, `PACEn`), `src/MemorySnapshot.cpp` (IOU trailer), `src/DiskIICard.cpp`, `src/IWMDevice.*`, `src/LironCard.cpp`, `src/SmartPortBusDevice.cpp`, `src/Scc8530Device.cpp`, `src/TranswarpCard.cpp`, `src/ByteIO.h`.

Used by the [rewind ring](state-rewind.md), and by [sessions](state-sessions.md),
which add records of their own.

## Contract, for every card

Pinned by `card_snapshot_contract`, which loops the catalog (every `kCardTypes`
key must map to an entry; ROM-gated cards are also built through
`SlotCardFactory` with their firmware) over a long, `$C0nX`-heavy history on
eight seeds:

1. blob → fresh card → blob is a fixed point;
2. a foreign or junk blob leaves the card untouched (cross matrix): **identify
   the blob before resetting the card**;
3. a truncated or oversized blob never misparses. Decode into locals and commit
   only when the whole blob parses: a hybrid restoration fails the test;
4. the restored card answers the next 600 bus accesses byte for byte like the
   original, IRQ line included.

Objects nested in a card blob or in the MEX trailer are outside that sweep;
`snapshot_partial_apply` covers them. Every nested self-delimiting section
reports its exact length, and every `kSnapshotBytes` matches its writer.

## Sections

- `SLOTn` (n = 0-7; slot 0 is the //e aux slot, where the Premium SoftCard //e
  keeps its Z80) is written **only** when `captureMachineState(includeSlots=true)`:
  the rewind opts in, files refuse it. Restore routes each section to the card in
  that slot, which ignores a foreign or old blob through its own magic + version;
  absence is tolerated.
- `PACEn`, same condition: what a card carries between two slices of the 6502's
  time and its blob leaves out. Applied after every `SLOTn`. A slot with none had
  nothing to carry: its fraction goes back to zero.

`loadSnapshotState` starts pacing at zero, right for a file or a session (a
session keeps the values in its own records, `SessionCardsCpu.cpp`); a rewind
frame is the same run, so it records them beside the blob. Without them a replay
runs a card's processor up to an instruction ahead of the run it repeats.

| `PACEn` content | Card |
|---|---|
| the fraction of a bus tick its `SlotBusClock` owes under an accelerator (`busClockFraction`) | any |
| Z80 T-state debt | Premium SoftCard, Applicard, SoftCard II |
| accelerated-cycle carry | SoftCard |
| bus phase and carry | ALS CP/M |
| CPU debt, clock remainder, card-bus cycle counter | Workstation Card |
| next interrupt edge (else a frame just before the edge loses that interrupt, and off the beam the 60 Hz period restarts) | AppleWin mouse; `mouse_card_applewin_smoke` |
| last head step, which opposing magnets may still cancel, and the phase lines each drive last received (in a session: `D2STEP`) | Disk II; `rewind_slot_state`, `session_writable_media` |
| while a sector image is being written, the copy its unfinished sector would be restored from, a few hundred bytes (`appendPreWriteRecord`, [storage-disk2-write-cut.md](storage-disk2-write-cut.md)) | Disk II |

## What each device records

### Disk II (blob v6, `kDiskIISnapVersion`)

- Mechanical + LSS runtime state: head quarter-track, motor, phase magnets, data
  register, sequencer, rotational timing (`lssCycle`). Not the PROMs. Without it a rewind
  during disk I/O leaves an in-progress read on the wrong nibble. On load the
  card clamps `activeDrive` and re-points the IWM at the restored head.
- Since v2, the writable nibble track buffers
  (`DiskImage::append/loadMediaSnapshot`, for a loaded, physically writable,
  non-WOZ disk), so a disk WRITE is undone by a rewind. The delta codec keeps
  this near zero until a track is written; the read caches re-derive
  (`invalidateAllBitStreams`). Read-only, WOZ and empty drives cost one flag
  byte. Pinned by `rewind_disk_write`.
- Since v4, the in-flight **write burst** (`writeBuffer` / `writePosition` /
  `writeStartTime` / `writeLineActive`): header + `count` 8-byte flux stamps.
  Without it a rewind during a DOS SAVE punches a hole in the sector, which
  write-back carries to the `.dsk`. Older blobs restore with an idle controller.
- v6 adds the write framing.

### IWM, Liron, 3.5" drives

- **A restore is not a wiring event.** Re-pointing the IWM at a drive makes
  `setSony35` flush the write window just restored. `IWMDevice::setRestoring`
  makes the three rebind calls plain rebinds while a loader holds it: the IWM's
  own around its callbacks, the Liron's across its whole restore, the Disk II's
  around its last re-point (`iwm_mig_snapshot`: a //c+ rewound into a disk write
  from a moment when the other drive was selected).
- `IWMDevice::loadSnapshotState` puts the `revStart35_` anchor back after its
  devsel callbacks: the controller's retarget re-anchors it to `now_`, and a
  rewind mid-read would resume at the wrong angular position.
- The Liron's own emuCycles counter is in its blob: it is the only clock its IWM
  sees. Without it the IWM's clock jumps the whole rewind depth forward (9.1 ms of
  a 20 ms frame spent under `stateMutex`, the head position thrown away by the
  plausibility gate).
  After every access the Liron also syncs SEL into the enabled mechanism
  (`syncHeadSelect`).
- Liron writes `LIR2`, requiring its complete IWM, SmartPort bus, two mechanism,
  clock and full media-mask sections, all validated before reset, wiring
  callbacks or drive/cache changes. The IWM's `commit=false` parse validates
  without a 512 KiB scratch-device copy; detached bus and mechanism probes
  validate the other nested blobs. `LIR1` still accepts its known optional-tail
  boundaries; if its card clock is absent, the IWM's CPU-cycle anchor supplies it.
- `Sony35Drive` and `Disk35Image` have hooks: with only the IWM's FSM restored, a
  //c+ / Liron 3.5" transfer comes back mid-cell (I/O ERROR).
- Residual, by design: an `IWM2` blob two bytes short of its phase tail reads as
  the pre-tail layout, because tail-less `IWM2` blobs shipped between two commits.

### SmartPort

- `SmartPortCard` records the media identity with a primed 512-byte write block:
  otherwise swapping a bay and rewinding commits the old block to the new disk.
- `SmartPortBusDevice` ignores an INIT addressed to device **0**, the host's own
  number, which `unitFor` documents as never assigned: recorded, it is a state
  its own blob reads back as a truncated id table, and after a rewind the host's
  scan gets `$00` where it had got `$FF`.

### Sound chips

Registers and timers through the same hook, LE packing in `ByteIO.h`, for
`MockingboardCard` and `PhasorCard`; music *and* speech survive a rewind.
Pinned by `rewind_audio_state`.

| Chip | Bytes | Older |
|---|---|---|
| `Via6522` | 25 | v1: 24, `portAIn` absent |
| `Ay3_8910` | 34 | |
| `Ssi263` (Sound II variant) | 31 | v1: 30, 5 registers + phoneme playback cursor |

- The SSI263's phoneme cursor walks under every voice (`Ssi263::renderRecorded`,
  no output, after the formant and chip-model renders), so its blob is the same
  bytes with or without `ssi263a.bin` (`ssi263_voice_state`).
- **The AY's GENERATORS are not in a blob**: tone phase, the noise LFSR and the
  envelope step live in `ay::ChipSynthState`, audio-thread-only by construction.
  `invalidateAyTimeline(bool resetChips)` separates the two signals: a rewind
  re-anchors the cursor and keeps the generators running (re-seeding would put
  every envelope back at the top of its ramp); a card reset or a queue overflow
  re-seeds them. Pinned by `mockingboard_bus_edges`.
- `PhasorCard` accepts any mode the address decode can latch, including the five
  un-named values: a range check, `mode <= PH_EchoPlus`.

### Accelerators, clock, mice

- **TransWarp v3** serialises `displaced_`, the 4 KB of `$F000` ROM it holds while
  it shadows: the only copy of Applesoft + Monitor at that moment, which a later
  `$C072` writes back. v3 adds where its last 1 MHz access ended.
- **`NoSlotClock`**: its bit-serial key matcher and readout cursor are walked over
  many accesses, so half a match is a real state.
- 68705 mouse: the timer divisor field is a shift exponent (0 = ÷1, the mouse's
  mask option). A `0 → 1` guard halves the timer.
- AppleWin mouse: the restored position is not clamped. POSMOUSE may park it
  outside the window, as in AppleWin.

### Memory's IOU trailer

Grows at the end only (`MemorySnapshot.cpp`). An older blob stops early: the
missing field then takes the value in the last column.

| Field | Why | Absent |
|---|---|---|
| `vblWasActive` | edge detector of the //c VBL IRQ, defaults to true: a restore inside the blanking interval would re-arm the edge and fire one spurious IRQ, the frame sync a //c PAL French Touch demo races against | the live value is kept |
| `iicCardWindow_` | partner latch of the already-saved `iicSmartPortArmed_` | the live value is kept |
| tenth byte: the `$C800-$CFFE` window OWNER, `SlotBus::activeExpansionSlot` | slot-side partner of `intC8Rom`; no `SLOTn` carries the bus latch. Without it a restore whose PC is inside a card's expansion ROM (a SmartPort/Liron driver, the SSC firmware) fetches the floating bus across the whole 2 KB | the live owner is kept |
| bytes 84-85 (last, but for the optional conflicting-card suffix): the //c's open interrupts, and which of the first four owe the armed SmartPort stub its `$C800` window at their RTI (`noteInterruptEntry`) | a restore inside such a handler would return into the internal ROM | none owed |

- `SlotBus::restoreExpansionOwner` validates: a blob naming an empty slot, or a
  card whose `takesC800()` is false, restores as unclaimed. Pinned by
  `mem_paging_latch_snapshot`; the interrupt bytes by
  `iic_onboard_smartport_smoke`.
- `SlotBus::reset()` keeps the owner unless the owner's latch takes RESET, a
  per-card fact read off each schematic (`SlotPeripheral::releasesC800OnReset`).
  - [B] Apple II Reference Manual 1979, p. 85, Fig. 8: the recommended latch has
    no RESET input.
  - [D] MAME unclaims it at machine start (`apple2e.cpp:1057` @ mame0289) and, on
    the ][ / ][+, at machine reset (`apple2.cpp:328` @ mame0289); the //e's
    `machine_reset` (`apple2e.cpp:1208`) clears only `m_intc8rom`.
  - See [machine-reference § Memory map](../machine-reference.md#memory-map),
    `c800_release`.

### Values clamped or refused on load

A restored value must not stall or spin a device: TransWarp `slowCycles_`,
WorkstationCard `timerAcc_` / `sccAcc_`, SSC `statusErrors_` / `irqState_`, M68705
`reg.S`, the W5100's CLOSED-demoted sockets still advertising RSR/FSR.
`Scc8530Device::restoreSnapshot` lets the per-channel budget refuse the blob
before it writes its device-wide header into the members.

## Deliberately not recorded

- `Ay3_8910::busOut`: consumed within one `applyControl`; the VIA's `portAIn`,
  which *is* saved, carries what survives the call.
- The keyboard latch and paste FIFO: host input in flight, in another lock domain
  (`Keyboard::mtx_`, not `stateMutex`).
- The W5100's `virtualDns_`: a user setting, not machine state.

## Tests

`card_snapshot_contract`, `snapshot_partial_apply`, `rewind_slot_state`,
`rewind_audio_state`, `rewind_disk_write`, `mem_paging_latch_snapshot`,
`iwm_mig_snapshot`. Also checked in the 2026-09-09 pass: a 100 KB MEX
round-trips on a //c+ with MIG + external port + No-Slot Clock; a rewind across a
DOS 3.3 boot and across a Disk II write burst replays byte-identically at 1 M
cycles; the media-epoch rule, the SoftCard DMA, the Uthernet sockets and
`SnapshotIO`'s bounds hold.
