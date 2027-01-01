# Machine snapshot (`.pom2snap`)

What does a CPU/RAM snapshot hold, what identifies its machine, and what is checked before it touches live state?

Files: `src/SnapshotIO.h/.cpp` (wire format), `src/MachineSnapshot.h/.cpp` (what a state contains), `src/MemorySnapshot.cpp` (`MEX` trailer), `src/MemorySnapshotValidation.cpp` (preflight), `src/MemorySnapshotEnvironment.cpp` (`ENV`).

`.pom2snap` and `.pom2session` are different formats: the restrictions here do
not describe sessions ([contract](../session-format.md),
[implementation](state-sessions.md)). What each card puts in its blob:
[state-card-blobs.md](state-card-blobs.md). The ring: [state-rewind.md](state-rewind.md).

## Contract

- `POM2SNAP` magic, named 8-byte sections, outer format v2, shared with POM1.
  The section roster is the header comment of `SnapshotIO.h`.
- It captures CPU + RAM + soft-switch display state. **Disk II is deliberately
  excluded**: it would need the mounted image's identity, the head position and
  dirty bits per track. Files refuse `SLOTn` and `PACEn` sections; only the
  rewind opts in (`captureMachineState(includeSlots=true)`), because an archival
  file can outlive a media swap.
- `MachineSnapshot.{h,cpp}` is the single source of truth for what a state
  contains: `captureMachineState` writes `CPU`/`MEM`/`MEX`, `restoreMachineState`
  applies them. The AI server's `/snapshot/save|load` and the rewind ring both
  call it, so they cannot drift.
- Hardening in the restore: the 16-byte CPU-section length gate (over-read by a
  crafted blob) and the 16 MiB MEX cap (`RestoreResult{false,…}`, HTTP 400).
- **Every** load path (`/snapshot/load`, `--snapshot-load`, the rewind scrub)
  calls `flushAudioForRewind()` and re-bases the cassette.

## Two backends, one wire format

A file (`SnapshotWriter(path)` / `SnapshotReader(path)`) or memory
(`SnapshotWriter(std::vector<uint8_t>&)` / `SnapshotReader(const uint8_t*, size_t)`).
The memory backend reads and writes the caller's bytes directly through two
small stream buffers (`VectorOutBuf`, `ArrayInBuf`, `SnapshotIO.cpp`), so the
section and length logic is shared; the writer replaces the vector's previous
contents. `snapshot_memory_roundtrip` pins byte parity.

## Machine identity (header word)

The 32-bit word after `version` holds `pom2::snapshotMachineId(profile)`, an
FNV-1a hash of the profile's canonical PERSISTENCE KEY. The key is stable by
contract (state.cfg and `--preset` carry it); the enum is appended to and its
order is not the display order.

- Why: CPU/MEM/MEX restore unconditionally and `Memory::loadSnapshotState` never
  checks `iieMode`, so a //e file loaded on a //c would land PC and 64 KB of RAM
  against another ROM and memory map, and freeze or run the wrong code silently.
- `EmulationController::machineId()` is set by `applyProfile` next to
  `setVideoStandard`. The CLI and AI-server loads compare it before touching any
  state and refuse a mismatch with a message naming both machines.
- **0 is legal on the wire** and means "not recorded": old files still load.
  Rewind frames record 0 on purpose: the ring is cleared on a profile switch, so
  the check would be dead weight on the hot capture path.
- The CPU-mode byte is read and deliberately discarded (`MachineSnapshot.cpp`):
  an NMOS blob forcing a //c's 65C02 ROM onto an NMOS core hits a KIL.

Pinned by `snapshot_io_smoke` (round trip, legacy 0, tampered word) and
`system_profile_smoke` (ids unique, non-zero, reversible).

## `ENV`: firmware and configuration preflight

An optional section with its own v1 payload, written by file-style captures and
omitted by the rewind. It records exact bytes, not a hash: canonical protected
motherboard ROM, internal I/O ROM, normalized character ROM, the alternate //c
firmware bank; also memory mode, character-generator flags, RamWorks geometry
and PAL/NTSC.

- Bus reads are never used: ROMBANK, paging, the selected aux bank and debugger
  watchpoints do not affect identity. TransWarp exposes the motherboard bytes it
  displaces through `peekDisplacedRom`, so engaging or releasing its shadow does
  not change identity either.
- The file restore stages the entire stream and checks ENV, CPU mode and MEX
  semantics before changing live state. Duplicate, oversized, unsupported or
  incompatible ENV sections are refused even when placed after CPU/MEM/MEX.
- A file without ENV loads with an explicit warning: its firmware and video
  compatibility cannot be established.
- ENV is identity metadata: not authentication, a whole-configuration manifest,
  card firmware identity or a complete session bundle.

`snapshot_environment` pins that a refusal preserves CPU/RAM/MEX, an active DMA
claimant and pending beam events.

## `MEX` validation before any commit

`MemorySnapshot.cpp` writes and applies the trailer (`appendSnapshotState` /
`loadSnapshotState`). `MemorySnapshotValidation.cpp` traverses the core layout,
bounds RamWorks to 128 coherent 80 KiB banks, validates the selected bank and
visits all nine optional device sections, skipping RAM payloads rather than
copying them.

- The IWM, Sony and No-Slot Clock loaders have a no-commit path; the mouse and
  the Zip expose shared validation gates.
- The //c profile validates its nested external port before resetting anything:
  the port decodes into a detached instance with no slot bus or host resources,
  which keeps the same parser semantics without touching the live transaction.
- Direct Memory and port loads preflight too. A rejected decode leaves RAM,
  IRQs, video edges, drive caches and in-flight port state untouched.
- A file-level checkpoint remains for unexpected implementation failures, not
  for validation.

`snapshot_preflight` (also in the portable CI subset) covers each nested
failure, truncated frames, geometry disagreement, repeated valid validation,
valid restore and atomic direct profile/port refusals.
