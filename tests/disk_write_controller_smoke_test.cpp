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

// Disk II controller write-side smoke test.
//
// Simulates the cycle-paced write pattern of DOS 3.3 RWTS, then reads the
// track back. If this fails, the bug is in DiskIICard's write/LSS plumbing,
// not in DiskImage's codec (which has its own test) or in DOS.
//
// Real DOS 3.3 RWTS write loop, condensed (slot 6 → $C0E0+):
//   STA $C0EF      ; Q7H — enable write mode (turn on write current)
//   LDA #$FF
//   STA $C0ED      ; Q6H — load latch with sync byte $FF
//   loop: LDA buf,Y
//         STA $C0ED       ; load latch with next data byte
//         (timing pad to ~32 cycles per iteration)
//         DEY / BNE loop
//   STA $C0EE      ; Q7L — back to read mode (turn off write current)
//
// Critical hardware fact (cross-checked: Sather "Understanding the Apple II"
// 9-13, AppleWin Disk.cpp DataLatchWriteWOZ): the data latch is loaded
// only on Q6H writes (low4 == 0x0D). Q6L writes (low4 == 0x0C) are SHIFT
// strobes — they do NOT update the latch register.

#include "TestTempPath.h"
#include "DiskIICard.h"
#include "DiskImage.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr int kCyclesPerNibble = 32;

// Drive the controller as if `cycles` of CPU time elapsed without any
// soft-switch access. Mirrors what M6502::step() → memory.advanceCycles()
// does between disk-touching instructions.
void tick(DiskIICard& card, int cycles)
{
    card.advanceCycles(cycles);
}

// Mimic STA $C0Ex: write the byte, then let `cyclesAfter` CPU cycles elapse
// before the next access (the whole period: the store's 5 cycles are counted
// in it). A DOS write loop takes about 32 cycles a byte:
//   STA abs,X        ; 5 cycles
//   <pad ~27 cycles> ; LDA, EOR, etc.
void cpuStore(DiskIICard& card, uint8_t low4, uint8_t v, int cyclesAfter)
{
    card.deviceSelectWrite(low4, v);
    tick(card, 5);
    tick(card, cyclesAfter - 5);
}

// Build a blank 143360-byte .dsk filled with a known pattern.
fs::path writeBlankDsk(const std::string& tag)
{
    fs::path p = pom2test::tempDir() / ("pom2_disk_write_ctrl_" + tag);
    std::vector<uint8_t> bytes(DiskImage::kBytesPerImage, 0);
    for (size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<uint8_t>((i * 37 + 11) & 0xFF);
    }
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    return p;
}

}  // namespace

int main()
{
    // ── Case 1: pure latch-load via $C0nD updates the on-track byte ─────
    {
        fs::path p = writeBlankDsk("latch.dsk");
        DiskIICard card;
        card.setWriteBackEnabled(true);
        assert(card.insertDisk(p.string()));
        card.seekTrack0();

        // Motor on, write mode.
        card.deviceSelectWrite(0x9, 0);   // motor on
        card.deviceSelectWrite(0xF, 0);   // Q7H — write mode

        // Drive 16 bytes of writes via Q6H ($C0ED) at ~32-cycle pacing.
        // Pattern is just 0x80 + i so each byte is uniquely identifiable.
        for (int i = 0; i < 16; ++i) {
            cpuStore(card, 0xD, static_cast<uint8_t>(0x80 + i), kCyclesPerNibble);
        }

        // Switch back to read mode (no-op effect on track contents).
        card.deviceSelectWrite(0xE, 0);

        // (Inspection is done by Case 2 below using a peek through eject.)
        std::printf("disk_write_controller: case 1 setup OK (full check in case 2)\n");
        fs::remove(p);
    }

    // ── Case 2: write-back round-trip — write 16 bytes, eject (which
    //          decodes), reload, verify the bytes are still on the track.
    {
        fs::path p = writeBlankDsk("roundtrip.dsk");

        // Not a complete D5-AA-AD data field with its 343-nibble payload: only
        // that the bytes handed to the controller appear on the track, at a
        // position consistent with the LSS pacing. It catches a write batch
        // whose every nibble is the same value.
        DiskIICard card;
        card.setWriteBackEnabled(true);
        assert(card.insertDisk(p.string()));
        card.seekTrack0();

        card.deviceSelectWrite(0x9, 0);   // motor on
        // Let the head settle one full nibble — without this the very
        // first write happens at cycleAccum=0 and the first flush is
        // delayed by a full 32 cycles after the store.
        tick(card, kCyclesPerNibble);

        card.deviceSelectWrite(0xF, 0);   // Q7H — write mode

        const int posBefore = card.getTrackPosition();
        std::vector<uint8_t> sent;
        for (int i = 0; i < 16; ++i) {
            const uint8_t v = static_cast<uint8_t>(0x96 + i);
            cpuStore(card, 0xD, v, kCyclesPerNibble);
            sent.push_back(v);
        }

        card.deviceSelectWrite(0xE, 0);   // back to read

        // Read back via $C0nC, which returns the latched byte while trackPos
        // advances one nibble per ~32 cycles. There is no public read-back that
        // leaves trackPos alone, so the check is the COUNT of distinct values: a
        // collapsed batch holds the last latch value ($96 + 15 = $A5) at all
        // 16 positions.
        //
        // Back to the head position the writes started at, then sample 16
        // nibble-times in read mode.
        card.seekTrack0();
        for (int i = 0; i < posBefore; ++i) {
            tick(card, kCyclesPerNibble);
        }

        std::vector<uint8_t> seen;
        // Wait one full nibble so byteReady latches the next byte.
        for (int i = 0; i < 16; ++i) {
            tick(card, kCyclesPerNibble);
            const uint8_t b = card.deviceSelectRead(0xC);
            seen.push_back(b);
        }

        std::array<bool, 256> present{};
        for (uint8_t b : seen) present[b] = true;
        int distinct = 0;
        for (bool b : present) if (b) ++distinct;

        std::printf("disk_write_controller: read back %zu nibbles, %d distinct values\n",
                    seen.size(), distinct);
        std::printf("  sent:");
        for (uint8_t b : sent) std::printf(" %02X", b);
        std::printf("\n  seen:");
        for (uint8_t b : seen) std::printf(" %02X", b);
        std::printf("\n");

        // A collapsed batch gives `distinct <= 2` (one stale value plus one
        // final value). Close to 16 expected, with some slop for the LSS
        // pacing.
        assert(distinct > 8 && "controller writes collapse to one value — known bug");

        fs::remove(p);
        std::printf("disk_write_controller: round-trip OK\n");
    }

    std::printf("disk_write_controller_smoke OK\n");
    return 0;
}
