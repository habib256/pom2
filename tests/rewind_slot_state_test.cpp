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

// Rewind slot-state test (Phase 4).
//
// Pins that per-slot card state rides along in a machine snapshot, so a
// rewind during disk I/O restores the drive head/LSS instead of leaving an
// in-progress read on the wrong nibble. Covers:
//   1. DiskIICard::appendSnapshotState captures mutated state (the driven
//      blob differs from a fresh card) and round-trips through
//      loadSnapshotState bit-for-bit;
//   2. MachineSnapshot writes/reads the "SLOT6" section: a full-machine
//      capture → restore (into a second machine with a fresh card) →
//      re-capture is byte-identical;
//   3. restoring into a machine with NO card in that slot is a safe no-op;
//   4. a card ignores a foreign / truncated blob (magic + version guard);
//   5. a frame taken inside a head step's cancel window replays the step's
//      cancellation (PACE6), and a card with no step pending writes none.

#include "DiskIICard.h"
#include "M6502.h"
#include "MachineSnapshot.h"
#include "Memory.h"
#include "SnapshotIO.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>

namespace {

// Drive a Disk II controller into a clearly non-default mechanical/LSS state:
// motor on, read mode, and step the head across several quarter-tracks.
void driveCard(SlotPeripheral* c)
{
    c->deviceSelectRead(0x9);   // motor on
    c->deviceSelectRead(0xA);   // select drive 1
    c->deviceSelectRead(0xE);   // Q7L — read mode
    c->deviceSelectRead(0xC);   // Q6L — shift/read
    for (int i = 0; i < 10; ++i) {
        const int phase = i % 4;
        c->deviceSelectRead(static_cast<uint8_t>(phase * 2 + 1));  // phase ON
        c->advanceCycles(1500);
        c->deviceSelectRead(static_cast<uint8_t>(phase * 2));      // phase OFF
        c->advanceCycles(1500);
        c->deviceSelectRead(0xC);                                  // read a nibble
    }
    c->advanceCycles(8000);
}

std::vector<uint8_t> fullCapture(M6502& cpu, Memory& mem)
{
    std::vector<uint8_t> blob;
    pom2::SnapshotWriter w(blob);
    pom2::captureMachineState(w, cpu, mem, /*includeSlots=*/true);
    return blob;
}

}  // namespace

int main()
{
    // ── Source machine with a driven Disk II in slot 6 ────────────────────
    Memory mem;
    M6502  cpu(&mem);
    mem.slotBus().plug(6, std::make_unique<DiskIICard>(6));
    SlotPeripheral* card = mem.slotBus().peripheral(6);
    assert(card);
    driveCard(card);

    // (1) Card serialization is non-trivial and round-trips exactly.
    std::vector<uint8_t> drivenBlob;
    card->appendSnapshotState(drivenBlob);
    assert(!drivenBlob.empty());
    {
        DiskIICard fresh(6);
        std::vector<uint8_t> freshBlob;
        fresh.appendSnapshotState(freshBlob);
        assert(drivenBlob != freshBlob && "driveCard did not change any captured state");
    }
    {
        DiskIICard cardB(6);
        cardB.loadSnapshotState(drivenBlob.data(), drivenBlob.size());
        std::vector<uint8_t> blobB;
        cardB.appendSnapshotState(blobB);
        assert(blobB == drivenBlob && "card state did not round-trip");
    }

    // (2) Full-machine snapshot carries SLOT6 and restores bit-exact.
    const std::vector<uint8_t> full1 = fullCapture(cpu, mem);
    {
        Memory mem2;
        M6502  cpu2(&mem2);
        mem2.slotBus().plug(6, std::make_unique<DiskIICard>(6));

        pom2::SnapshotReader r(full1.data(), full1.size());
        assert(r.good());
        const auto res = pom2::restoreMachineState(r, cpu2, mem2,
                                                   /*transactional=*/false);
        assert(res.ok);

        // The restored card must match the source card …
        std::vector<uint8_t> restoredCardBlob;
        mem2.slotBus().peripheral(6)->appendSnapshotState(restoredCardBlob);
        assert(restoredCardBlob == drivenBlob);

        // … and the whole machine re-serializes identically.
        const std::vector<uint8_t> full2 = fullCapture(cpu2, mem2);
        assert(full2 == full1 && "full machine (incl. SLOT6) did not round-trip");
    }

    // (3) Restoring into a machine with no card in slot 6 is a safe no-op.
    {
        Memory mem3;
        M6502  cpu3(&mem3);
        pom2::SnapshotReader r(full1.data(), full1.size());
        assert(r.good());
        const auto res = pom2::restoreMachineState(r, cpu3, mem3,
                                                   /*transactional=*/false);
        assert(res.ok);   // SLOT6 simply skipped
    }

    // (4) A card ignores a foreign / truncated blob (magic + version guard).
    {
        DiskIICard cardC(6);
        std::vector<uint8_t> before;
        cardC.appendSnapshotState(before);
        const uint8_t junk[4] = { 'X', 'X', 0x01, 0x02 };
        cardC.loadSnapshotState(junk, sizeof(junk));     // wrong magic + too short
        std::vector<uint8_t> after;
        cardC.appendSnapshotState(after);
        assert(after == before && "card mutated on a foreign blob");
    }

    // (5) A frame inside a step's cancel window. The //c firmware raises PH1
    // and, four cycles later, PH3: opposing magnets, the step never happened
    // (DiskIICard::seekPhaseW). The pending step is not in the blob; a frame
    // taken between the two used to replay with the head moved (bug hunt
    // 2026-12-23).
    {
        Memory m;
        M6502  c(&m);
        m.slotBus().plug(6, std::make_unique<DiskIICard>(6));
        SlotPeripheral* disk = m.slotBus().peripheral(6);
        std::vector<uint8_t> pacing;
        disk->appendReplayPacing(pacing);
        assert(pacing.empty() && "a card with no step pending has nothing to carry");
        disk->deviceSelectRead(0x9);                 // motor on
        disk->advanceCycles(1000);
        std::vector<uint8_t> before;
        disk->appendReplayWitness(before);           // where the heads stand
        disk->deviceSelectRead(0x3);                 // PH1 on: a step, pending
        disk->advanceCycles(2);
        std::vector<uint8_t> moved;
        disk->appendReplayWitness(moved);
        assert(moved != before && "PH1 did not move the head");

        const std::vector<uint8_t> frame = fullCapture(c, m);
        std::vector<uint8_t> ran[2];
        for (int replay = 0; replay < 2; ++replay) {
            if (replay) {
                pom2::SnapshotReader r(frame.data(), frame.size());
                assert(pom2::restoreMachineState(r, c, m, /*transactional=*/false).ok);
                assert(fullCapture(c, m) == frame);
                // Not this card's, short, or out of range: ignored.
                std::vector<uint8_t> bad{'D', '2', 'P', 0};
                bad.resize(20, 0xFF);
                disk->loadReplayPacing(bad.data(), bad.size());
                disk->loadReplayPacing(bad.data(), 5);
                disk->loadReplayPacing(nullptr, 0);
            }
            disk->advanceCycles(2);
            disk->deviceSelectRead(0x7);             // PH3 on: opposing, cancelled
            disk->appendReplayWitness(ran[replay]);
            assert(ran[replay] == before && "the step was not cancelled");
            disk->appendSnapshotState(ran[replay]);
        }
        assert(ran[1] == ran[0] && "the replay took another path");
    }

    std::printf("Rewind slot state: OK (DiskII round-trip + SLOT6 wiring + guards + pending step)\n");
    return 0;
}
