// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// MachineSnapshot — the single source of truth for "what a POM2 state
// snapshot contains" and how it is applied back.
//
// It serializes / restores exactly the CPU + RAM state that both the
// AI-control `/snapshot/save|load` HTTP handlers and the rewind ring buffer
// (RewindBuffer) need, so the two never drift. The byte layout is the
// SnapshotIO section roster (see SnapshotIO.h):
//
//   CPU   17 bytes  PC A X Y P SP cpuMode + cycle counter + halt code
//                   (0 running, 1 STP, 2 WAI waiting — M6502::haltCode;
//                   16 in v1.0 blobs, which predate it and are
//                   still accepted)
//   MEM   64 KiB    main RAM (restored through Memory::restoreMainRam, ROM
//                   mirror preserved)
//   MEX   v2 blob   aux RAM + Language-Card RAM + RamWorks banks + paging
//                   soft-switches + DisplayState
//   ENV   optional  versioned firmware/configuration identity, written when
//                   includeSlots=false and checked before a file load can
//                   touch live state. Older files load with a warning.
//   SLOTn optional  per-card volatile state (e.g. DiskIICard head/LSS), n =
//                   0-7 (0 = the //e aux slot's Premium SoftCard) — written
//                   ONLY when captureMachineState(includeSlots=true).
//   PACEn optional  same condition: the card's bus-clock fraction (8 bytes)
//                   and its processor's pacing (SlotPeripheral::
//                   appendReplayPacing), applied after every SLOTn; written
//                   only when the fraction is non-zero or the card has a
//                   pacing, and a rewind restore with none for a slot sets
//                   that slot's fraction to zero.
//   NMI / IRQP / NOP1  optional, 1 byte each, written LAST and only when
//                   set (the /NMI edge latch, the IRQ poll state, after a
//                   one-cycle NOP; see SnapshotIO.h).
//
// `includeSlots` is the dividing line: the rewind ring buffer passes true so
// a rewind during disk I/O restores the drive head and writable non-WOZ
// Disk II nibble buffers; irreversible writes invalidate the ring. The AI-control
// `/snapshot` path passes false, keeping its documented "disk/slot state
// deliberately excluded" (DEV.md § Snapshot) file contract — an archival snapshot
// can outlive a media swap, where a stale head position would mismatch.
// restoreMachineState applies SLOTn and PACEn only on its trusted rewind
// path; transactional external loads reject them to protect host-backed
// devices.
// The functions take a SnapshotWriter/Reader so the caller chooses the
// backend (file for /snapshot, in-memory vector for rewind).

#ifndef POM2_MACHINE_SNAPSHOT_H
#define POM2_MACHINE_SNAPSHOT_H

#include <functional>
#include <string>

class M6502;
class Memory;

namespace pom2 {

class SnapshotWriter;
class SnapshotReader;

/// Serialize CPU + MEM + MEX into `w`, plus ENV for file-style captures or
/// SLOTn / PACEn sections when `includeSlots` is true, and the optional
/// NMI / IRQP / NOP1 — see the header note.
void captureMachineState(SnapshotWriter& w, M6502& cpu, Memory& mem,
                         bool includeSlots = false);

struct RestoreResult {
    bool        ok = true;
    std::string error;   // populated only when ok == false
};

/// Apply the CPU / MEM / MEX sections found in `r` to `cpu` + `mem`.
/// Tolerant by design (mirrors the original AI-control loader):
///   • CPU: the transactional path refuses any length but 16 or 17, and a
///     duplicate; the rewind path (transactional=false) applies a section of
///     16 bytes or more and skips a shorter one (the "round 10 #3" over-read
///     hardening).
///   • MEM honoured only at exactly 0x10000 bytes, restored through
///     Memory::restoreMainRam so the ROM mirror is preserved.
///   • MEX bounded to 16 MiB; an oversized section aborts the restore with
///     ok == false so HTTP callers can surface a 400. RewindBuffer feeds its
///     own data and never hits this.
/// Unknown sections are skipped (forward compatibility). On the transactional
/// path a wrong-length or duplicate CPU / MEM section, or a wrong-length NMI, IRQP or NOP1,
/// refuses the load; on the rewind path a wrong-length one is skipped.
/// With `transactional=true` (the default for files/API input), ENV and CPU
/// compatibility are checked before live mutation, SLOT sections are refused,
/// and MEX is validated before applying CPU/memory. A defensive checkpoint
/// covers unexpected apply failures. Older files
/// without ENV cannot verify firmware/video compatibility and log a warning.
/// Rewind uses false for its trusted in-memory frames to avoid duplicating a
/// full snapshot on every scrub.
RestoreResult restoreMachineState(SnapshotReader& r, M6502& cpu, Memory& mem,
                                  bool transactional = true, bool logSuccess = true,
                                  const std::function<bool()>& beforeRestore = {});

}  // namespace pom2

#endif  // POM2_MACHINE_SNAPSHOT_H
