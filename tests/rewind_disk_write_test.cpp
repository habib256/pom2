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

// Rewind disk-write test (Phase 6 — writes are undone on a rewind).
//
// DiskIICard's snapshot (v2) carries the writable nibble track buffers for
// loaded, non-write-protected, non-WOZ disks, so a rewind reverts a disk
// write. This pins:
//   1. DiskImage media COW: writeNibbleAt then loadMediaSnapshot reverts the
//      nibble (the underlying mechanism);
//   2. end-to-end through the card + MachineSnapshot: write to the disk via
//      the controller, then restoring an earlier full-machine snapshot undoes
//      the write (re-capture is byte-identical to the pre-write capture);
//   3. an empty / no-disk drive adds no media (just a 1-byte present flag);
//   6. a frame taken inside a sector write brings the copy that write is cut
//      back to, and lays it on no other disk; 7. so does a very long write's.

#include "TestTempPath.h"
#include "Block512Backing.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "M6502.h"
#include "MachineSnapshot.h"
#include "Memory.h"
#include "SnapshotIO.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <vector>

namespace {

// A raw 143360-byte DOS 3.3 sector image loads (and nibblizes) regardless of
// content — we only need structurally-loadable, writable bytes.
std::string writeSyntheticDsk(const char* name)
{
    std::vector<uint8_t> buf(143360);
    for (size_t i = 0; i < buf.size(); ++i)
        buf[i] = static_cast<uint8_t>((i * 7 + 0x11) & 0xFF);
    const auto path = pom2test::tempDir() / name;
    std::FILE* f = std::fopen(path.string().c_str(), "wb");
    assert(f);
    std::fwrite(buf.data(), 1, buf.size(), f);
    std::fclose(f);
    return path.string();
}

std::vector<uint8_t> fullCapture(M6502& cpu, Memory& mem)
{
    std::vector<uint8_t> blob;
    pom2::SnapshotWriter w(blob);
    pom2::captureMachineState(w, cpu, mem, /*includeSlots=*/true);
    return blob;
}

// Drive a short write burst through the controller at the current head: motor
// on, drive 0, write mode, then a run of Q6H data stores paced by cycles.
void driveWrite(SlotPeripheral* c)
{
    c->deviceSelectRead(0x9);    // motor on
    c->deviceSelectRead(0xA);    // select drive 0
    c->deviceSelectRead(0xF);    // Q7H — write mode
    for (int i = 0; i < 64; ++i) {
        c->deviceSelectWrite(0x0D, static_cast<uint8_t>(0x80 | (i & 0x7F)));  // Q6H store
        c->advanceCycles(32);
    }
    c->deviceSelectRead(0xE);    // back to read mode
    c->deviceSelectRead(0xC);
}

void restore(const std::vector<uint8_t>& frame, M6502& cpu, Memory& mem)
{
    pom2::SnapshotReader r(frame.data(), frame.size());
    assert(r.good());
    assert(pom2::restoreMachineState(r, cpu, mem, /*transactional=*/false).ok);
}

std::vector<uint8_t> trackOf(const DiskIICard& card, int drive, int track)
{
    std::vector<uint8_t> t;
    for (int i = 0; i < DiskImage::kNibblesPerTrack; ++i)
        t.push_back(card.driveImage(drive).nibbleAt(track, i));
    return t;
}

// (6) A frame taken in the middle of a sector write, resumed after ANOTHER
// write has started on that drive, then cut: the drive deselected with Q7
// high, or the spindle stopping. The unfinished sector must come back as the
// write found it (DiskIICard::cutPreWrite). Its copy was in no frame until
// 2026-12-24 and the card only keeps the last write's, so the sector stayed
// torn and the track was refused at the save. The write goes in the middle of
// a data field, where RWTS's would be.
void cutAfterRewind(bool deselect)
{
    const std::string dsk = writeSyntheticDsk("pom2_rewind_cut.dsk");
    const std::string other = writeSyntheticDsk("pom2_rewind_cut_other.dsk");
    {   // another disk altogether: every byte differs
        std::vector<uint8_t> buf(143360, 0x5A);
        std::FILE* f = std::fopen(other.c_str(), "wb");
        assert(f && std::fwrite(buf.data(), 1, buf.size(), f) == buf.size());
        std::fclose(f);
    }
    Memory mem;
    M6502  cpu(&mem);
    mem.slotBus().plug(6, std::make_unique<DiskIICard>(6));
    auto* card = static_cast<DiskIICard*>(mem.slotBus().peripheral(6));
    card->setWriteBackEnabled(true);
    assert(card->insertDisk(0, dsk));
    const std::vector<uint8_t> before = trackOf(*card, 0, 0);
    int data = 0;                                    // a data field's prologue
    while (!(before[data] == 0xD5 && before[data + 1] == 0xAA && before[data + 2] == 0xAD)) ++data;

    card->deviceSelectRead(0x9);                     // motor on
    card->deviceSelectRead(0xA);
    for (int i = 0; i < data + 40; ++i) card->advanceCycles(32);
    const std::vector<uint8_t> idle = fullCapture(cpu, mem);
    card->deviceSelectRead(0xF);                     // Q7 high
    for (int i = 0; i < 60; ++i) {
        card->deviceSelectWrite(0xD, 0x96);
        card->advanceCycles(32);
    }
    assert(!card->driveImage(0).trackHoldsEverySector(0) && "the sector is not torn");
    const std::vector<uint8_t> frame = fullCapture(cpu, mem);
    // The copy is only its difference from the track: a sector's worth.
    assert(frame.size() < idle.size() + 512);

    // The machine goes on: that write ends, and another one starts, whose
    // copy replaces the first one's.
    card->deviceSelectRead(0xE);
    card->advanceCycles(4000);
    card->deviceSelectRead(0xF);
    card->advanceCycles(320);
    card->deviceSelectRead(0xE);

    restore(frame, cpu, mem);
    assert(fullCapture(cpu, mem) == frame && "the frame did not come back whole");
    if (deselect) {
        card->deviceSelectRead(0xB);                 // drive 2, Q7 still high
    } else {
        card->deviceSelectRead(0x8);                 // motor off, and the coast
        for (int i = 0; i < 1200; ++i) card->advanceCycles(1000);
        assert(!card->isMotorOn());
    }
    assert(card->driveImage(0).trackHoldsEverySector(0) &&
           "a write cut after a rewind left its sector torn");
    assert(trackOf(*card, 0, 0) == before);
    assert(card->flushPendingWrites() && "the track was refused at the save");

    // The same frame over ANOTHER disk: its tracks are not applied, and
    // neither is the copy, which would lay the old disk's bytes on this one.
    assert(card->insertDisk(0, other));
    const std::vector<uint8_t> otherTrack = trackOf(*card, 0, 0);
    assert(otherTrack != before);
    restore(frame, cpu, mem);
    card->deviceSelectRead(0xB);
    assert(trackOf(*card, 0, 0) == otherTrack && "one disk's sector went onto another");
    card->setWriteBackEnabled(false);
    std::filesystem::remove(dsk);
    std::filesystem::remove(other);
}

// (7) The same, over a write that crossed every track: the largest record a
// frame can hold comes back too (MachineSnapshot caps what it reads).
void longWriteFrame()
{
    const std::string dsk = writeSyntheticDsk("pom2_rewind_long.dsk");
    Memory mem;
    M6502  cpu(&mem);
    mem.slotBus().plug(6, std::make_unique<DiskIICard>(6));
    auto* card = static_cast<DiskIICard*>(mem.slotBus().peripheral(6));
    card->setWriteBackEnabled(true);
    assert(card->insertDisk(0, dsk));
    card->deviceSelectRead(0x9);
    card->deviceSelectRead(0xF);
    for (int half = 0; half < 2 * DiskImage::kTracks - 1; ++half) {
        for (int i = 0; i < DiskImage::kNibblesPerTrack / 2 + 100; ++i) {
            card->deviceSelectWrite(0xD, 0x96);
            card->advanceCycles(32);
        }
        const int phase = (card->getQuarterTrack(0) / 2 + 1) & 3;
        if (half == 2 * DiskImage::kTracks - 2) break;
        card->deviceSelectRead(uint8_t(phase * 2 + 1)); card->advanceCycles(2000);
        card->deviceSelectRead(uint8_t(phase * 2));     card->advanceCycles(2000);
    }
    std::vector<uint8_t> record;
    card->appendPreWriteRecord(record);
    assert(record.size() > 100000 && record[1] == DiskImage::kTracks);
    const std::vector<uint8_t> frame = fullCapture(cpu, mem);
    card->deviceSelectRead(0xE);
    card->deviceSelectRead(0xF);                     // another write: its own copy
    restore(frame, cpu, mem);
    std::vector<uint8_t> back;
    card->appendPreWriteRecord(back);
    assert(back == record && "a long write's copies did not come back with the frame");
    card->setWriteBackEnabled(false);
    std::filesystem::remove(dsk);
}

}  // namespace

int main()
{
    const std::string dsk = writeSyntheticDsk("pom2_rewind_diskwrite.dsk");

    // (1) DiskImage media COW reverts a nibble write.
    {
        DiskImage img;
        assert(img.loadFile(dsk));
        assert(!img.isFileWriteProtected() && !img.isWoz());   // can be written in-memory

        std::vector<uint8_t> mediaA;
        img.appendMediaSnapshot(mediaA);
        assert(mediaA.size() == DiskImage::kMediaSnapshotBytes);

        const uint8_t orig = img.nibbleAt(5, 100);
        img.writeNibbleAt(5, 100, static_cast<uint8_t>(orig ^ 0x55));
        assert(img.nibbleAt(5, 100) == static_cast<uint8_t>(orig ^ 0x55));  // write took

        img.loadMediaSnapshot(mediaA.data(), mediaA.size());
        assert(img.nibbleAt(5, 100) == orig);                               // write undone
    }

    // (2) End-to-end: write via the card, then rewind undoes it.
    {
        Memory mem;
        M6502  cpu(&mem);
        mem.slotBus().plug(6, std::make_unique<DiskIICard>(6));
        auto* card = static_cast<DiskIICard*>(mem.slotBus().peripheral(6));
        assert(card->insertDisk(0, dsk));

        const std::vector<uint8_t> fullPre = fullCapture(cpu, mem);
        // The v2 blob must actually carry the media (≫ the ~80-byte mechanical
        // state) for a writable disk.
        assert(fullPre.size() > DiskImage::kMediaSnapshotBytes);

        driveWrite(card);
        const std::vector<uint8_t> fullPost = fullCapture(cpu, mem);
        assert(fullPost != fullPre && "disk write did not change the captured media");

        // Rewind: restore the pre-write snapshot, re-capture — the write is gone.
        pom2::SnapshotReader r(fullPre.data(), fullPre.size());
        assert(r.good());
        assert(pom2::restoreMachineState(r, cpu, mem,
                                         /*transactional=*/false).ok);
        const std::vector<uint8_t> fullAfter = fullCapture(cpu, mem);
        assert(fullAfter == fullPre && "rewind did not undo the disk write");
    }

    // (3) S2: the IN-FLIGHT write burst travels with the card.
    //
    // `lssCycle` (the timing anchor) was already serialised while the flux
    // edges accumulated in `writeBuffer[32]` were not, so a rewind landing
    // INSIDE a sector write resumed with the anchor restored and the burst
    // gone: the splice flushed short and left a hole in the sector, which
    // reached the .dsk once write-back committed.
    //
    // Driving a real burst needs the bit-level LSS and a WOZ/13-sector
    // medium; the serialisation is pinned directly instead, by writing a
    // burst into the v4 tail and requiring it back out unchanged.
    {
        Memory mem;
        M6502  cpu(&mem);
        (void)cpu;
        mem.slotBus().plug(6, std::make_unique<DiskIICard>(6));
        auto* card = static_cast<DiskIICard*>(mem.slotBus().peripheral(6));
        assert(card->insertDisk(0, dsk));

        std::vector<uint8_t> blob;
        card->appendSnapshotState(blob);
        // A quiescent controller's v4 tail is 13 bytes: count(4) = 0,
        // lineActive(1), startTime(8). v5 follows it with POM2's own
        // sequencer state (2 bytes), so the burst is not the last thing.
        // v6 then appends the write framing: drive 0 (captured) flag +
        // 35 x 32 bytes, drive 1 (empty) flag.
        constexpr size_t kTail = 4 + 1 + 8;
        constexpr size_t kSeq  = 2;
        constexpr size_t kFraming = 1 + DiskImage::kWriteFramingBytes + 1;
        assert(blob.size() > kTail + kSeq + kFraming);
        assert(blob[blob.size() - kFraming] == 1 && blob.back() == 0);
        for (int i = 0; i < 4; ++i)
            assert(blob[blob.size() - kFraming - kSeq - kTail + i] == 0);
        const std::vector<uint8_t> seqTail(blob.end() - kFraming - kSeq, blob.end() - kFraming);
        const std::vector<uint8_t> idleFraming(blob.end() - kFraming, blob.end());
        // A burst stands mid-nibble on track 0: three bits framed, cell 12
        // next. Encoded as DiskImage::appendWriteFraming writes it.
        std::vector<uint8_t> midFraming = idleFraming;
        {
            uint8_t* f = midFraming.data() + 1;            // track 0's 32 bytes
            const uint64_t next = 1000, origin = 900;
            for (int i = 0; i < 8; ++i) f[i] = static_cast<uint8_t>(next >> (8 * i));
            f[8] = 5; f[9] = f[10] = f[11] = 0;            // nibbleIdx
            f[12] = 0x05; f[13] = 3;                       // acc, accBits
            for (int i = 0; i < 8; ++i) f[14 + i] = static_cast<uint8_t>(origin >> (8 * i));
            f[22] = 12; f[23] = f[24] = f[25] = 0;         // nextCell
        }

        // Rewrite it as a burst of three flux stamps with the write line high.
        auto put64 = [](std::vector<uint8_t>& v, uint64_t x) {
            for (int i = 0; i < 8; ++i)
                v.push_back(static_cast<uint8_t>(x >> (8 * i)));
        };
        std::vector<uint8_t> burst(blob.begin(), blob.end() - kFraming - kSeq - kTail);
        burst.push_back(3); burst.push_back(0); burst.push_back(0); burst.push_back(0);
        burst.push_back(1);                       // writeLineActive
        put64(burst, 0x0011223344556677ULL);      // writeStartTime
        put64(burst, 111); put64(burst, 222); put64(burst, 333);
        burst.insert(burst.end(), seqTail.begin(), seqTail.end());
        burst.insert(burst.end(), midFraming.begin(), midFraming.end());

        Memory mem2;
        M6502  cpu2(&mem2);
        (void)cpu2;
        mem2.slotBus().plug(6, std::make_unique<DiskIICard>(6));
        auto* card2 = static_cast<DiskIICard*>(mem2.slotBus().peripheral(6));
        assert(card2->insertDisk(0, dsk));
        card2->loadSnapshotState(burst.data(), burst.size());
        std::vector<uint8_t> back;
        card2->appendSnapshotState(back);
        assert(back == burst && "the in-flight write burst did not round-trip");
        assert(std::equal(back.end() - kFraming, back.end(), midFraming.begin()) &&
               "the burst's mid-nibble framing travels with it (D2S1 v6)");

        // A count past the 32-entry buffer is refused WHOLE (framing check),
        // leaving the card as it was rather than half-restored.
        std::vector<uint8_t> huge = burst;
        huge[burst.size() - kFraming - kSeq - 3 * 8 - 8 - 1 - 4] = 99;   // count = 99
        Memory mem3;
        M6502  cpu3(&mem3);
        (void)cpu3;
        mem3.slotBus().plug(6, std::make_unique<DiskIICard>(6));
        auto* card3 = static_cast<DiskIICard*>(mem3.slotBus().peripheral(6));
        assert(card3->insertDisk(0, dsk));
        std::vector<uint8_t> fresh3;
        card3->appendSnapshotState(fresh3);
        card3->loadSnapshotState(huge.data(), huge.size());
        std::vector<uint8_t> after3;
        card3->appendSnapshotState(after3);
        assert(after3 == fresh3 && "an out-of-range burst count was accepted");

        // A pre-v4 blob (no burst tail at all) must still load, and leave the
        // restored controller on a CLEAN splice.
        std::vector<uint8_t> v3(blob.begin(), blob.end() - kFraming - kSeq - kTail);
        v3[4] = 3;                                   // version 4 → 3
        Memory mem4;
        M6502  cpu4(&mem4);
        (void)cpu4;
        mem4.slotBus().plug(6, std::make_unique<DiskIICard>(6));
        auto* card4 = static_cast<DiskIICard*>(mem4.slotBus().peripheral(6));
        assert(card4->insertDisk(0, dsk));
        card4->loadSnapshotState(burst.data(), burst.size());   // arm a burst
        card4->loadSnapshotState(v3.data(), v3.size());         // then a v3 blob
        std::vector<uint8_t> back4;
        card4->appendSnapshotState(back4);
        assert(back4.size() == v3.size() + kTail + kSeq + kFraming);
        assert(std::equal(back4.end() - kFraming, back4.end(), idleFraming.begin()) &&
               "an older blob resets the restored drive's framing");
        for (int i = 0; i < 4; ++i) assert(back4[v3.size() + i] == 0);
        assert(back4[v3.size() + 4] == 0);           // writeLineActive cleared
    }

    // (5) A COMMIT is irreversible, so it bumps the media epoch. A nibble
    //     write in memory does not (the ring captures it and a rewind is meant
    //     to undo it), but a rewind across the save restored the old tracks
    //     with their dirty flags CLEARED: the next save wrote only later
    //     tracks and the file mixed two timelines. The WASM heartbeat commits
    //     mid-session (bug hunt 2026-09-16).
    {
        const std::string copy = writeSyntheticDsk("pom2_rewind_commit_epoch.dsk");
        DiskImage img;
        assert(img.loadFile(copy));
        img.setWriteBackEnabled(true);
        const uint64_t e0 = pom2::mediaWriteEpoch().load();
        img.writeNibbleAt(5, 100, static_cast<uint8_t>(img.nibbleAt(5, 100) ^ 0x01));
        assert(pom2::mediaWriteEpoch().load() == e0 &&
               "a nibble write in memory must stay rewindable");
        // Restore a decodable track before saving: a flipped nibble may not
        // decode, and this case is about the epoch, not the decoder.
        img.writeNibbleAt(5, 100, static_cast<uint8_t>(img.nibbleAt(5, 100) ^ 0x01));
        img.writeNibbleAt(5, 100, img.nibbleAt(5, 100));   // no-op, still dirty from above
        const bool dirty = img.hasUnsavedChanges();
        const bool saved = img.saveDirty();
        assert(saved);
        if (dirty)
            assert(pom2::mediaWriteEpoch().load() > e0 &&
                   "a commit to the file did not bump the media epoch");
        const uint64_t e1 = pom2::mediaWriteEpoch().load();
        assert(img.saveDirty());                           // nothing left to write
        assert(pom2::mediaWriteEpoch().load() == e1 &&
               "a save with nothing to write bumped the epoch");
        std::filesystem::remove(copy);
    }

    // (4) No disk → no media (cheap blob).
    {
        Memory mem;
        M6502  cpu(&mem);
        mem.slotBus().plug(6, std::make_unique<DiskIICard>(6));
        std::vector<uint8_t> blob;
        mem.slotBus().peripheral(6)->appendSnapshotState(blob);
        assert(blob.size() < 256 && "empty drive should not append media");
    }

    cutAfterRewind(/*deselect=*/true);
    cutAfterRewind(/*deselect=*/false);
    longWriteFrame();

    std::filesystem::remove(dsk);
    std::printf("Rewind disk write: OK (media COW + card write-undo + empty-drive guard + cut write)\n");
    return 0;
}
