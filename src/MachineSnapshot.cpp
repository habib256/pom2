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

// MachineSnapshot — see MachineSnapshot.h. Extracted verbatim from the
// AiControlServer `/snapshot/save|load` handlers so the rewind ring buffer
// and the HTTP API serialize the exact same bytes.

#include "MachineSnapshot.h"
#include "RomErrata.h"

#include "Logger.h"

#include "M6502.h"
#include "Memory.h"
#include "SlotBus.h"
#include "SlotPeripheral.h"
#include "SnapshotIO.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {

void captureMachineState(SnapshotWriter& w, M6502& cpu, Memory& mem,
                         bool includeSlots)
{
    // A durable capture can outlive a ROM or machine-configuration change.
    // Rewind stays lean: its ring is cleared on configuration changes.
    if (!includeSlots) {
        std::vector<uint8_t> environment;
        mem.appendSnapshotEnvironment(environment);
        w.writeSection("ENV", environment.data(), environment.size());
    }
    // CPU: PC(2) A X Y P SP cpuMode (6) + absolute cycle counter (8) +
    // halt code (1: 0 running / 1 STP / 2 WAI, M6502::haltCode) = 17 B. The IRQ line is a level and is not
    // persisted here: each source drives it again at restore (a card's
    // loader, e.g. MockingboardCard's updateIrq(); the //c VBL source in
    // MemorySnapshot.cpp's setIrqLine). The /NMI edge latch is persisted, in
    // its own section below (see SnapshotIO.h); `halted` is NOT transient — only RESET clears it.
    {
        SnapshotWriter::SectionHandle h = w.beginSection("CPU");
        w.writeU16(cpu.getProgramCounter());
        w.writeU8 (cpu.getAccumulator());
        w.writeU8 (cpu.getXRegister());
        w.writeU8 (cpu.getYRegister());
        w.writeU8 (cpu.getStatusRegister());
        w.writeU8 (cpu.getStackPointer());
        w.writeU8 (cpu.getCpuMode() == M6502::CpuMode::CMOS ? 1 : 0);
        w.writeU64(mem.getCycleCounter());
        w.writeU8 (cpu.haltCode());   // 2 = WAI waiting (older readers: halted)
        w.endSection(h);
    }
    w.writeSection("MEM", mem.data(), 0x10000);
    // MEX (v2): aux RAM + Language-Card RAM + RamWorks banks + paging soft-
    // switches + DisplayState — everything the MEM main-64K misses.
    {
        // Scratch, not a fresh vector per call. `appendSnapshotState` grows
        // this to the whole aux/LC/RamWorks payload — 10.5 MB with
        // `ramworks_banks = 128` — and the rewind ring calls captureMachineState
        // ONCE PER FRAME with `stateMutex` held. A local vector meant a 10.5 MB
        // malloc, a first-touch page fault storm over 2560 fresh pages, and a
        // free, 60 times a second, inside the lock the CPU worker and the UI
        // painter both need. Reusing the buffer keeps the capacity hot; the
        // bytes written are identical, so the wire format is untouched.
        //
        // thread_local because a file snapshot is written from the UI thread
        // while the ring captures on the worker — one buffer each, no lock,
        // and each thread pays the retention only if it ever captured.
        static thread_local std::vector<uint8_t> mexScratch;
        mexScratch.clear();
        mem.appendSnapshotState(mexScratch);
        w.writeSection("MEX", mexScratch.data(), mexScratch.size());
    }
    // SLOT0..SLOT7: per-card volatile runtime state (e.g. DiskIICard's head
    // position + LSS). Slot 0 is the //e auxiliary slot: the Premium
    // SoftCard //e sits there (PremiumSoftCard::kAuxSlot), and leaving it out
    // rolled the aux RAM back under a Z80 that kept its live PC, its $C07E
    // register and the DRAM under the text page (bug hunt 2026-10-31). Opt-in: only the rewind path wants these (the
    // AI-control file snapshot keeps disk/slot state excluded — see header).
    // Cards with nothing rewindable append nothing → no section.
    if (includeSlots) {
        SlotBus& bus = mem.slotBus();
        // Reused for the reason mexScratch is: a writable Disk II's blob is
        // hundreds of KB, allocated and freed 60 times a second in the lock.
        static thread_local std::vector<uint8_t> blob;
        for (int slot = 0; slot < SlotBus::kSlotCount; ++slot) {
            SlotPeripheral* card = bus.peripheral(slot);
            if (!card) continue;
            blob.clear();
            card->appendSnapshotState(blob);
            if (blob.empty()) continue;
            const char name[6] = { 'S', 'L', 'O', 'T',
                                   static_cast<char>('0' + slot), '\0' };
            w.writeSection(name, blob.data(), blob.size());
        }
        // PACE0..PACE7: what a card carries between two slices of the 6502's
        // time and its blob leaves out — the fraction of a bus tick its
        // SlotBusClock owes under an accelerator, and a processor's own
        // pacing (SlotPeripheral::appendReplayPacing). A session keeps the
        // first in its BUSCLOCK section and the second in the cards' records
        // (the SSI263 anchors in SSIPACE); the ring keeps them here, so a frame
        // replays as the run it was captured from. Written only when there
        // is something to carry: a missing section means none.
        for (int slot = 0; slot < SlotBus::kSlotCount; ++slot) {
            SlotPeripheral* card = bus.peripheral(slot);
            if (!card) continue;
            const double fraction = card->busClockFraction();
            const uint64_t fractionBits = pacingBits(fraction);
            blob.clear();
            for (int i = 0; i < 8; ++i)
                blob.push_back(static_cast<uint8_t>(fractionBits >> (8 * i)));
            card->appendReplayPacing(blob);
            if (fraction == 0.0 && blob.size() == 8) continue;
            const char name[6] = { 'P', 'A', 'C', 'E',
                                   static_cast<char>('0' + slot), '\0' };
            w.writeSection(name, blob.data(), blob.size());
        }
    }
    // The optional CPU sections come LAST. The rewind ring stores a frame as
    // its difference from the last one, byte by byte at the same offset: ahead
    // of MEM (until 2026-12-14) one of them moved every byte after it, and two
    // frames in a row were stored whole (10.5 MB each with 128 RamWorks banks).
    // The loader applies them after its loop, wherever they stand.
    // NMI: the /NMI edge latch, 1 byte, written ONLY while an edge is pending
    // (bug hunt 2026-11-17). /IRQ is a level and the cards re-assert it, but
    // /NMI fires once on its falling edge: a capture taken between the edge
    // and its service (the E-Z Color's VDP holds /INT low until the guest
    // reads its status) restored without it lost the NMI for good, and a
    // restore that left the LIVE latch set took one its timeline never
    // raised. Absent = no edge pending, so the usual capture is byte-identical
    // to before and older readers skip the section.
    // 2 = held for one more instruction (M6502::setNMI); older readers take it
    // as pending.
    if (cpu.nmiPending()) {
        const uint8_t pending = cpu.nmiHeld() ? 2 : 1;
        w.writeSection("NMI", &pending, 1);
    }
    if (cpu.irqPoll() != M6502::IrqPoll::Live) {
        const auto poll = static_cast<uint8_t>(cpu.irqPoll());
        w.writeSection("IRQP", &poll, 1);
    }
    // NOP1: the capture falls right after a one-cycle NOP, where no interrupt
    // may begin. Written only there; older readers skip it.
    if (cpu.afterOneCycleNop()) {
        const uint8_t one = 1;
        w.writeSection("NOP1", &one, 1);
    }
}

namespace {
// "SLOTn" → n in 0..7, else -1 (not a per-slot section).
int parseSlotSection(const std::string& name)
{
    if (name.size() == 5 && name.compare(0, 4, "SLOT") == 0 &&
        name[4] >= '0' && name[4] <= '7')
        return name[4] - '0';
    return -1;
}
// "PACEn" → n in 0..7, else -1.
int parsePaceSection(const std::string& name)
{
    if (name.size() == 5 && name.compare(0, 4, "PACE") == 0 &&
        name[4] >= '0' && name[4] <= '7')
        return name[4] - '0';
    return -1;
}
}  // namespace

namespace {

RestoreResult applyMachineState(SnapshotReader& r, M6502& cpu, Memory& mem,
                                bool allowSlots)
{
    // Disarm any live DMA bus master (SoftCard Z80) BEFORE restoring.
    // File snapshots are captured with includeSlots=false, so the incoming
    // blob usually has no SLOTn section to overwrite a claimant's state —
    // without this, loading a snapshot while CP/M runs left the Z80
    // enabled and executing over the freshly restored RAM at a stale PC,
    // and the restored 6502 never ran (2026-07-12 bug hunt). onReset is
    // the bus-accurate verb (MAME reset_from_bus). Snapshots that DO
    // carry a SLOTn blob (rewind ring) re-arm the card right below.
    // LAZY: run this only once we are about to apply a section that
    // actually mutates the machine. A file that turns out to be empty,
    // foreign or truncated-at-the-first-header used to kick a live bus
    // master off the bus before anything was even read.
    bool dmaDisarmed = false;
    auto disarmDmaOnce = [&]() {
        if (dmaDisarmed) return;
        dmaDisarmed = true;
        for (int s = 0; s < SlotBus::kSlotCount; ++s) {
            SlotPeripheral* card = mem.slotBus().peripheral(s);
            if (card && card->dmaActive())
                card->onReset();
        }
    };

    std::string name;
    uint32_t len = 0;
    bool appliedCore = false;   // CPU or MEM actually restored
    auto irqPoll = M6502::IrqPoll::Live;
    bool    afterNop = false;   // "NOP1" section
    uint8_t nmiPending = 0;     // "NMI" section: absent = no edge pending
    // "PACEn" sections, applied after every card's blob: absent = none.
    std::array<std::vector<uint8_t>, SlotBus::kSlotCount> pace;
    while (r.nextSection(name, len)) {
        // Require the FULL 16-byte CPU section. The block below consumes 16
        // bytes unconditionally; a gate of `>= 9` let a crafted/truncated
        // section (9..15 B) read up to 7 bytes past it → garbage cycle
        // counter / CPU mode. A normal save writes 17 (16 before the halt code).
        if (name == "CPU" && len >= 16) {
            const uint16_t pc      = r.readU16();
            const uint8_t  a       = r.readU8();
            const uint8_t  x       = r.readU8();
            const uint8_t  y       = r.readU8();
            const uint8_t  p       = r.readU8();
            const uint8_t  sp      = r.readU8();
            const uint8_t  cpuMode = r.readU8();
            const uint64_t cycles  = r.readU64();
            // v1.1 tail: STP halt latch. Legacy 16-byte blobs predate the
            // halted capture and were (almost) always taken while running
            // — clearing is the correct default AND fixes the common
            // rewind-out-of-a-crash case, where the live `halted` used to
            // survive the restore and keep the machine frozen.
            const uint8_t halted = (len >= 17) ? r.readU8() : 0;
            // REFUSE a core mismatch instead of restoring onto it. cpuMode is
            // machine CONFIGURATION (profile + cpu_mode_override, with
            // resolveCpuMode's soldered-65C02 clamp on //c-class), so it is
            // deliberately NOT applied — but a 65C02 snapshot restored onto an
            // NMOS core resumes at a PC pointing into 65C02-only opcodes,
            // several of which are KIL on NMOS: the machine freezes with no
            // message. snapshotMachineId only hashes the profile key, so the
            // caller-side identity guards let this through. Refuse BEFORE any
            // register is touched (the transactional wrapper would roll it
            // back, but this way there is nothing to roll back).
            const bool snapCmos = cpuMode != 0;
            const bool liveCmos = cpu.getCpuMode() == M6502::CpuMode::CMOS;
            if (snapCmos != liveCmos) {
                return { false,
                         snapCmos
                             ? "snapshot was taken on a 65C02 machine; this one "
                               "runs an NMOS 6502 (65C02 opcodes would halt it)"
                             : "snapshot was taken on an NMOS 6502 machine; "
                               "this one runs a 65C02" };
            }
            disarmDmaOnce();
            appliedCore = true;
            cpu.setProgramCounter(pc);
            // cpuMode is compared (above) but never APPLIED: CPU mode is
            // machine CONFIGURATION (profile + cpu_mode_override, with
            // resolveCpuMode's soldered-65C02 clamp on //c-class), not
            // machine state. Applying a foreign snapshot's byte bypassed that
            // clamp — an NMOS-mode blob loaded on a //c forced its 65C02 ROM
            // onto an NMOS core (KIL freeze), and the override persisted
            // across resets. Same precedent as MEX's iieMode field
            // (Memory.cpp).
            cpu.setAccumulator(a);
            cpu.setXRegister(x);
            cpu.setYRegister(y);
            cpu.setStatusRegister(p);
            cpu.setStackPointer(sp);
            cpu.setHaltCode(halted);
            mem.setCycleCounter(cycles);
        } else if (name == "NMI" && len == 1) {
            nmiPending = r.readU8();
        } else if (name == "IRQP" && len == 1) {
            const auto code = r.readU8();
            if (code <= static_cast<uint8_t>(M6502::IrqPoll::Accepted))
                irqPoll = static_cast<M6502::IrqPoll>(code);
        } else if (name == "NOP1" && len == 1) {
            afterNop = r.readU8() != 0;
        } else if (name == "MEM" && len == 0x10000) {
            // Restore the main 64 KB through writable[] so the ROM mirror in
            // $C000-$FFFF isn't clobbered (LC RAM is restored via MEX).
            disarmDmaOnce();
            appliedCore = true;
            std::vector<uint8_t> buf(0x10000);
            r.readBytes(buf.data(), buf.size());
            mem.restoreMainRam(buf.data(), buf.size());
        } else if (name == "MEX") {
            // Bound the allocation. nextSection() already rejects len > blob
            // size; cap here too (a legit MEX is ≤ ~11 MB: aux + LC + 128
            // RamWorks banks) so even a large crafted file can't OOM us.
            constexpr uint32_t kMaxMexBytes = 16u * 1024u * 1024u;
            if (len > kMaxMexBytes) {
                return { false, "snapshot MEX section too large" };
            }
            disarmDmaOnce();
            std::vector<uint8_t> buf(len);
            if (len) r.readBytes(buf.data(), len);
            // Surface a malformed MEX honestly. The public wrapper restores
            // its pre-load checkpoint if any section fails after mutation.
            if (!mem.loadSnapshotState(buf.data(), len)) {
                return { false, "snapshot MEX section truncated or malformed" };
            }
        } else if (const int slot = parseSlotSection(name); slot >= 0) {
            if (!allowSlots)
                return { false, "snapshot SLOT sections are rewind-only" };
            // Per-card state. Bound the alloc (nextSection already rejects
            // len > blob size; cap again so a crafted file can't OOM us).
            // NOT 1 MiB: a Slinky with every page written serialises to
            // 1 056 801 bytes, and that cap skipped its section and reported
            // success — main RAM rolled back, the RAM disk did not (bug hunt
            // 2026-11-01). The largest is the Apple SCSI card's: it carries its
            // whole transfer buffer, up to 65 535 blocks (about 32 MiB) in a
            // long READ/WRITE(10). At 4 MiB its section was skipped and a
            // rewind into the transfer left the card in the present — a
            // write then committed a duplicated range (bug hunt 2026-12-20).
            // The ring is never fed from a file; past the cap is an error
            // now, so the wrapper puts its checkpoint back.
            constexpr uint32_t kMaxSlotBytes = 40u * 1024u * 1024u;
            if (len > kMaxSlotBytes) return { false, "snapshot SLOT section too large" };
            disarmDmaOnce();
            std::vector<uint8_t> buf(len);
            if (len) r.readBytes(buf.data(), len);
            // Apply only if a card sits there now; a card type mismatch is
            // handled by each card ignoring foreign (magic-tagged) blobs.
            if (SlotPeripheral* card = mem.slotBus().peripheral(slot))
                card->loadSnapshotState(buf.data(), len);
        } else if (const int paced = parsePaceSection(name); paced >= 0) {
            if (!allowSlots)
                return { false, "snapshot PACE sections are rewind-only" };
            // A few words, or a Disk II's copies of the tracks a write in
            // progress reached (35 of 6.5 KB at the most, in practice one
            // sector). Anything larger is not one this build wrote.
            if (len < 8 || len > 256 * 1024) { r.skipCurrentSection(); continue; }
            pace[std::size_t(paced)].resize(len);
            r.readBytes(pace[std::size_t(paced)].data(), len);
        } else {
            r.skipCurrentSection();
        }
    }
    // The section loop exits on BOTH clean EOF and mid-file truncation
    // (nextSection returns false either way). Distinguish them: a section
    // whose declared length runs past EOF sets ok=false + errorMsg, and a
    // stream failbit means a torn header — both left the machine
    // HALF-restored while this function reported success. good() is
    // `ok && !fail()`, so a normal EOF (eofbit only) still passes.
    if (!r.good()) {
        return { false,
                 r.error().empty() ? "snapshot truncated or corrupt"
                                   : r.error() };
    }
    if (!appliedCore) {
        // Well-formed but carrying neither CPU nor MEM: nothing was
        // restored, so reporting success would leave the caller (and the
        // user) believing a load happened.
        return { false, "snapshot contains no restorable CPU/MEM sections" };
    }
    // The /NMI latch is the saved one, whatever the live CPU had pending:
    // section order is the file's, so it is applied here, after the loop.
    cpu.setNmiPending(nmiPending != 0, nmiPending == 2);
    cpu.setAfterOneCycleNop(afterNop);
    cpu.setIrqPoll(irqPoll);
    // A card's pacing goes back over whatever its blob's load left (the
    // load starts it at zero), as a session's own records do
    // (SessionSnapshot.cpp). Only a rewind frame carries any; there, a slot
    // with no PACE section had none to carry, and a bus-clock fraction the
    // live card still holds is from another moment.
    if (allowSlots) {
        for (int s = 0; s < SlotBus::kSlotCount; ++s) {
            SlotPeripheral* card = mem.slotBus().peripheral(s);
            if (!card) continue;
            const std::vector<uint8_t>& p = pace[std::size_t(s)];
            uint64_t bits = 0;
            for (std::size_t i = 0; i < 8 && i < p.size(); ++i)
                bits |= static_cast<uint64_t>(p[i]) << (8 * i);
            card->setBusClockFraction(pacingValue(bits));
            if (p.size() > 8) card->loadReplayPacing(p.data() + 8, p.size() - 8);
        }
    }
    // The clock has just moved, possibly backwards, so the beam-race event
    // log is stale by construction. MEX's own restore does this — but SECTION
    // ORDER COMES FROM THE FILE and is not constrained, so a file that puts
    // CPU last applied `setCycleCounter` after that cleanup and left the log
    // holding future-stamped events. Doing it here, once, after everything
    // has been applied, is order-independent. Idempotent, so the MEX path
    // doing it too costs nothing.
    mem.resetVideoEventLogForClockJump();
    return {};
}

}  // namespace

RestoreResult restoreMachineState(SnapshotReader& r, M6502& cpu, Memory& mem,
                                  bool transactional, bool logSuccess,
                                  const std::function<bool()>& beforeRestore)
{
    if (!transactional)
        return applyMachineState(r, cpu, mem, /*allowSlots=*/true);

    // First consume and frame-check the ENTIRE untrusted stream without
    // touching the machine. File/API snapshots never write SLOT sections;
    // rejecting them here keeps host-backed cards (TCP sockets, FujiNet link)
    // out of rollback entirely — those external sessions cannot be replayed.
    constexpr uint32_t kMaxMexBytes = 16u * 1024u * 1024u;
    std::vector<uint8_t> staged;
    SnapshotWriter stagedWriter(staged);
    std::string name;
    uint32_t len = 0;
    bool haveCpu = false;
    bool haveMem = false;
    bool haveMex = false;
    bool haveEnvironment = false;
    std::vector<uint8_t> environment;
    std::vector<uint8_t> cpuPayload;
    while (r.nextSection(name, len)) {
        if (parseSlotSection(name) >= 0)
            return { false, "snapshot SLOT sections are rewind-only" };
        if (parsePaceSection(name) >= 0)
            return { false, "snapshot PACE sections are rewind-only" };
        if (name == "ENV") {
            if (haveEnvironment)
                return { false, "snapshot contains duplicate ENV sections" };
            // Largest supported environment is under 54 KiB (dual-bank
            // character ROM + both //c firmware banks). Bound before alloc.
            if (len < 8 || len > 64u * 1024u)
                return { false, "snapshot ENV section has an invalid length" };
            haveEnvironment = true;
            environment.resize(len);
            r.readBytes(environment.data(), len);
            continue;
        }
        if (name == "CPU") {
            if (haveCpu) return { false, "snapshot contains duplicate CPU sections" };
            if (len != 16 && len != 17)
                return { false, "snapshot CPU section has an invalid length" };
            haveCpu = true;
        } else if (name == "MEM") {
            if (haveMem) return { false, "snapshot contains duplicate MEM sections" };
            if (len != 0x10000)
                return { false, "snapshot MEM section has an invalid length" };
            haveMem = true;
        } else if (name == "MEX") {
            if (haveMex) return { false, "snapshot contains duplicate MEX sections" };
            if (len > kMaxMexBytes)
                return { false, "snapshot MEX section too large" };
            haveMex = true;
        } else if (name == "NMI" || name == "NOP1" || name == "IRQP") {
            if (len != 1)
                return { false, "snapshot " + name + " section has an invalid length" };
        }

        const bool keep = name == "CPU" || name == "MEM" ||
                          name == "MEX" || name == "NMI" || name == "NOP1" || name == "IRQP";
        if (!keep) {
            r.skipCurrentSection();
            continue;
        }
        std::vector<uint8_t> payload(len);
        if (len) r.readBytes(payload.data(), payload.size());
        if (name == "CPU") cpuPayload = payload;
        stagedWriter.writeSection(name, payload.data(), payload.size());
    }
    if (!r.good()) {
        return { false, r.error().empty() ? "snapshot truncated or corrupt"
                                          : r.error() };
    }
    if (!haveCpu || !haveMem)
        return { false, "snapshot must contain one valid CPU and MEM section" };
    // These checks, like the MEX preflight below, precede live mutation:
    // an incompatible file must not reset video events, IRQs or DMA state.
    if (cpuPayload[7] > 1)
        return { false, "snapshot CPU mode is invalid" };
    const bool savedCmos = cpuPayload[7] != 0;
    if (savedCmos != (cpu.getCpuMode() == M6502::CpuMode::CMOS))
        return { false, savedCmos
            ? "snapshot was taken on a 65C02 machine; this one runs an NMOS 6502"
            : "snapshot was taken on an NMOS 6502 machine; this one runs a 65C02" };
    if (haveEnvironment) {
        std::vector<uint8_t> live;
        mem.appendSnapshotEnvironment(live);
        if (environment[0] != live[0])
            return { false, "snapshot ENV version is unsupported" };
        if (environment[1] != live[1] || environment[3] != 0)
            return { false, "snapshot memory/character-ROM configuration differs from this machine" };
        if (environment[2] != live[2])
            return { false, "snapshot PAL/NTSC video standard differs from this machine" };
        uint32_t banks = 0;
        for (int i = 0; i < 4; ++i)
            banks |= static_cast<uint32_t>(environment[4 + i]) << (i * 8);
        if (banks != mem.ramWorksBanks())
            return { false, "snapshot RamWorks geometry differs; set ramworks_banks=" +
                            std::to_string(banks) + " and restart before loading it" };
        // Known dump errata normalised first (RomErrata.h): an ENV saved
        // before one was applied still names this machine's firmware.
        std::vector<uint8_t> normalised = environment;
        pom2::applyRomErrataToEnvironment(normalised);
        if (normalised != live)
            return { false, "snapshot firmware differs from this machine (system, internal I/O, character ROM or alternate bank); load the matching ROMs first" };
    } else {
        pom2::log().warn("Snapshot",
            "legacy snapshot has no ENV section: firmware and PAL/NTSC compatibility cannot be verified");
    }
    // MEX is the ONLY carrier of the IIe paging mode, the language-card
    // latches, all 64 KB of aux RAM, the RamWorks banks and the display state.
    // Without it, restore replaces main RAM, the CPU and the clock while every
    // soft switch keeps whatever the LIVE session had — and it used to report
    // success. On the default //e profile with ALTZP set, zero page and the
    // stack then resolve to the wrong 64 KB and the machine dies at once, with
    // nothing anywhere to explain why.
    //
    // v1 files predate the section, so they still load — but say so, because
    // the same half-restore applies to them.
    if (!haveMex) {
        if (r.version() >= 2)
            return { false, "snapshot has no MEX section: paging, aux RAM and "
                            "the language card would keep the live machine's "
                            "values while main RAM and the CPU are replaced" };
        pom2::log().warn("Snapshot",
            "v1 snapshot has no MEX section — paging, aux RAM, the language "
            "card and the display mode keep their CURRENT values; only main "
            "RAM and the CPU are restored");
    }
    if (!stagedWriter.finish())
        return { false, "cannot stage snapshot for validation" };

    // Semantically validate MEX without applying it. A live apply/rollback
    // discarded pending video edges, drive caches and SmartPort transactions
    // even when the caller was told that loading the file failed.
    if (haveMex) {
        std::vector<uint8_t> candidateMex;
        SnapshotReader mexReader(staged.data(), staged.size());
        while (mexReader.nextSection(name, len)) {
            if (name != "MEX") { mexReader.skipCurrentSection(); continue; }
            candidateMex.resize(len);
            if (len) mexReader.readBytes(candidateMex.data(), len);
            break;
        }
        uint32_t snapBanks = 1;
        const bool valid = mem.validateSnapshotState(candidateMex.data(),
                                                     candidateMex.size(),
                                                     &snapBanks);
        if (!valid)
            return { false, "snapshot MEX section truncated or malformed" };
        // RamWorks geometry is machine CONFIGURATION, not state, and nothing
        // upstream checks it: snapshotMachineId hashes the profile key alone,
        // so a 128-bank capture (8 MB of guest aux) restored into a stock
        // 64 KB aux passed every identity guard and then had Memory's
        // best-effort branch keep ONE bank and drop the rest — silently, and
        // reporting success. A file load is the one path where the user can
        // fix it (set `ramworks_banks` and relaunch), so say so and refuse.
        // The rewind ring never reaches here (transactional=false): it
        // restores the machine that captured it.
        const uint32_t liveBanks = mem.ramWorksBanks();
        if (snapBanks != liveBanks) {
            return { false,
                     "snapshot was taken with " + std::to_string(snapBanks) +
                     " RamWorks aux bank(s); this machine has " +
                     std::to_string(liveBanks) +
                     " — set ramworks_banks=" + std::to_string(snapBanks) +
                     " and restart before loading it" };
        }
    }

    // Preflight should make apply infallible. Retain a defensive checkpoint
    // for unexpected implementation failures, without involving host-backed
    // SLOT state or replaying a live NIC connection.
    std::vector<uint8_t> rollback;
    {
        SnapshotWriter w(rollback);
        captureMachineState(w, cpu, mem, /*includeSlots=*/false);
        if (!w.finish())
            return { false, "cannot create snapshot rollback checkpoint" };
    }

    if (beforeRestore && !beforeRestore())
        return { false, "snapshot restore commit was declined" };
    SnapshotReader stagedReader(staged.data(), staged.size());
    RestoreResult result = applyMachineState(stagedReader, cpu, mem,
                                             /*allowSlots=*/false);
    if (result.ok) {
        // Say it out loud (2026-09-06). `allowSlots=false` is the documented
        // FILE contract — an archival snapshot can outlive a media swap, so a
        // stale head position or a primed write block must not come back with
        // it — but nothing ever told the user, and the visible symptom is a
        // restored machine whose disk I/O, printer and sound cards are simply
        // where the live session left them. Logged on the file path only; the
        // rewind ring restores slots and never reaches here.
        if (logSuccess)
            pom2::log().info("Snapshot",
                "restored CPU + RAM snapshot core. Standalone .pom2snap files "
                "exclude card state; a session loader restores supported cards separately.");
        return result;
    }

    SnapshotReader before(rollback.data(), rollback.size());
    const RestoreResult rolledBack = applyMachineState(before, cpu, mem,
                                                       /*allowSlots=*/false);
    if (!rolledBack.ok) {
        return { false, result.error + "; rollback failed: " +
                        rolledBack.error };
    }
    return result;
}

}  // namespace pom2
