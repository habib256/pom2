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

// diskii_own_sequencer — POM2's own read sequencer (DiskIICard::
// ownSequencerStep), which reads WOZ media when there is no P6 table.
//
// Apple's 341-0028-A is the control throughout:
//   1. the read latch over 400 000 CPU cycles of a real WOZ: every nibble at
//      the same cycle with the same value (a hash of the whole stream), and
//      the same hold windows — 8 cycles for a data nibble, 16 for a sync
//      byte — which the guest's `LDA $C08C,X / BPL` loops are timed against;
//   2. a whole boot of that disk on the ][+: the same RAM, cycle for cycle,
//      at every checkpoint;
//   3. a writable WOZ senses writable without a P6, as with it;
//   4. writing: an RWTS-shaped burst — Q7H with the first byte, a load
//      (STA $C0nD) then a shift (ORA $C0nC) 4 CPU cycles later per byte, 40
//      cycles apart for self-sync $FFs and 32 for data — lays down the same
//      flux transitions as Apple's P6, for every phase of the burst against
//      the bit cell (8) and every Q7H-to-shift delay RWTS can have (4).

#include "TestTempPath.h"
#include "DiskIICard.h"
#include "DiskIIRoms.h"
#include "M6502.h"
#include "Memory.h"

#include <algorithm>
#include <iterator>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

// The field a write burst lays down.
constexpr uint8_t data[] = { 0xD5, 0xAA, 0xAD, 0x96, 0xFF, 0x9A, 0xB7, 0xEA,
                             0xCB, 0xDF, 0xF2, 0xA6, 0xDE, 0xAA, 0xEB, 0xFF };

int failures = 0;

void check(bool ok, const char* what)
{
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++failures;
}

std::string findFile(const std::string& rel)
{
    for (const char* root : { "", "../", "../../" }) {
        const std::string p = root + rel;
        std::error_code ec;
        if (std::filesystem::is_regular_file(p, ec)) return p;
    }
    std::fprintf(stderr, "missing %s — run tools/fetch_test_media.py\n", rel.c_str());
    std::exit(1);
}

uint64_t fnv(uint64_t h, uint64_t x) { h ^= x; return h * 1099511628211ULL; }

struct Stream {
    int nibbles = 0;
    uint64_t hash = 14695981039346656037ULL;
    std::map<int, int> holds;   // bit-7 run length (CPU cycles) -> count
};

Stream readStream(const std::string& woz, bool appleP6, bool drift = true)
{
    Stream s;
    DiskIICard c(6);
    c.setWriteBackEnabled(false);
    if (appleP6) c.loadLssRom(pom2test::diskIIRomPath("diskii_p6.rom"));
    if (!c.insertDisk(0, woz)) { std::fprintf(stderr, "insert %s failed\n", woz.c_str()); std::exit(1); }
    c.driveImage(0).setSpeedDrift(drift);
    c.deviceSelectRead(0x9);                     // motor on
    c.deviceSelectRead(0xE);                     // Q7L
    for (int i = 0; i < 200'000; ++i) c.advanceCycles(1);
    uint8_t last = 0;
    int run = 0;
    for (int i = 0; i < 400'000; ++i) {
        c.advanceCycles(1);
        const uint8_t v = c.deviceSelectRead(0xC);
        if (v & 0x80) {
            if (!(last & 0x80)) { ++s.nibbles; s.hash = fnv(fnv(s.hash, uint64_t(i)), v); }
            ++run;
        } else if (run) {
            ++s.holds[run];
            run = 0;
        }
        last = v;
    }
    return s;
}

// RAM hashes at checkpoints of a ][+ boot through Apple's boot PROM (so only
// the sequencer differs between the two runs).
std::vector<uint64_t> bootHashes(const std::string& woz, bool appleP6)
{
    Memory mem;
    if (!mem.loadAppleIIRom(findFile("roms/apple2p.rom").c_str())) std::exit(1);
    auto card = std::make_unique<DiskIICard>(6);
    card->setWriteBackEnabled(false);
    card->loadBootRom(pom2test::diskIIRomPath("disk2.rom"));
    if (appleP6) card->loadLssRom(pom2test::diskIIRomPath("diskii_p6.rom"));
    if (!card->insertDisk(0, woz)) std::exit(1);
    mem.slotBus().plug(6, std::move(card));
    M6502 cpu(&mem);
    cpu.hardReset();
    mem.slotBus().reset();
    cpu.setProgramCounter(0xC600);
    std::vector<uint64_t> out;
    for (int checkpoint = 0; checkpoint < 12; ++checkpoint) {
        for (long c = 0; c < 1'000'000;) c += cpu.run(4096);
        uint64_t h = 14695981039346656037ULL;
        for (int a = 0; a < 0xC000; ++a) h = fnv(h, mem.data()[a]);
        out.push_back(fnv(h, cpu.getProgramCounter()));
    }
    return out;
}

// The nibbles read after `$C08D,X` has held Q6 up for `hold` cycles in the
// middle of a track: the sequencer restarts there (the E7 protection's trick).
std::vector<uint8_t> afterSense(const std::string& woz, bool appleP6, int lead, int hold)
{
    DiskIICard c(6);
    c.setWriteBackEnabled(false);
    if (appleP6) c.loadLssRom(pom2test::diskIIRomPath("diskii_p6.rom"));
    if (!c.insertDisk(0, woz)) std::exit(1);
    c.driveImage(0).setSpeedDrift(false);
    c.deviceSelectRead(0x9); c.deviceSelectRead(0xE); c.deviceSelectRead(0xC);
    c.advanceCycles(30000 + lead);
    c.deviceSelectRead(0xD);
    c.advanceCycles(hold);
    c.deviceSelectRead(0xC);
    std::vector<uint8_t> out;
    uint8_t last = 0;
    for (int i = 0; i < 300; ++i) {
        c.advanceCycles(1);
        const uint8_t v = c.deviceSelectRead(0xC);
        if ((v & 0x80) && !(last & 0x80)) out.push_back(v);
        last = v;
    }
    return out;
}

// An RWTS-shaped write burst on a writable copy of `woz`; the flux the track
// holds after it. `lead` moves the burst against the bit cell, `entry` is
// the Q7H-to-shift delay.
// With `falseRead`, each store reads its switch one cycle before it writes,
// as STA $C08D,X and STA $C08F,X do: Q6 is then high for five cycles.
std::vector<int> writeBurst(const std::string& woz, bool appleP6, int lead, int entry,
                            bool falseRead = false)
{
    const auto tmp = pom2test::tempDir() / "pom2_own_sequencer_write.woz";
    std::filesystem::copy_file(woz, tmp, std::filesystem::copy_options::overwrite_existing);
    DiskIICard c(6);
    c.setWriteBackEnabled(true);
    if (appleP6) c.loadLssRom(pom2test::diskIIRomPath("diskii_p6.rom"));
    if (!c.insertDisk(0, tmp.string())) std::exit(1);
    c.driveImage(0).setWriteBackEnabled(true);
    c.driveImage(0).setSpeedDrift(false);        // the write phase against a steady read
    long now = 0;
    auto at = [&](long t) { if (t > now) { c.advanceCycles(int(t - now)); now = t; } };
    auto rd = [&](long t, uint8_t sw) { at(t); c.deviceSelectRead(sw); };
    auto wr = [&](long t, uint8_t sw, uint8_t v) {
        if (falseRead) rd(t - 1, sw);
        at(t); c.deviceSelectWrite(sw, v);
    };
    rd(0, 0x9);
    long t = 100000 + lead;
    rd(t, 0xD); rd(t + 4, 0xE);                  // sense
    wr(t + 8, 0xF, 0xFF);                        // Q7H, the first byte
    rd(t + 8 + entry, 0xC);                      // Q6L
    t += 40;
    for (int i = 0; i < 6; ++i) { wr(t, 0xD, 0xFF); rd(t + 4, 0xC); t += 40; }
    for (uint8_t b : data)      { wr(t, 0xD, b);    rd(t + 4, 0xC); t += 32; }
    rd(t, 0xE);                                  // Q7L: the splice
    rd(t + 4, 0xC);
    at(t + 1000);
    std::vector<int> ev = c.driveImage(0).fluxEvents(c.getHalfTrack() * 2);
    c.deviceSelectRead(0x8);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    return ev;
}

// Whether the burst's field reads back off the track, through a shift
// register framed by the sync before it. Where in a cell a transition falls
// is not compared: the two sequencers differ there at some phases.
bool fieldReads(const std::vector<int>& flux)
{
    std::vector<uint8_t> bytes;
    uint8_t latch = 0;
    const auto shift = [&](int bit) {
        latch = uint8_t(latch << 1 | bit);
        if (latch & 0x80) { bytes.push_back(latch); latch = 0; }
    };
    for (size_t i = 1; i < flux.size(); ++i) {
        for (int k = (flux[i] - flux[i - 1] + 4) / 8; k > 1; --k) shift(0);
        shift(1);
    }
    return std::search(bytes.begin(), bytes.end(), std::begin(data), std::end(data) - 1) != bytes.end();
}

// The own sequencer's "the CPU wrote" flag must not outlive its Q6, nor exist
// with Apple's P6: the record bit it sets is one POM2 1.3.2 refuses.
bool flagStaysDown(bool appleP6)
{
    DiskIICard c(6);
    if (appleP6) c.loadLssRom(pom2test::diskIIRomPath("diskii_p6.rom"));
    std::vector<uint8_t> before, after;
    c.deviceSelectRead(0xC);
    c.deviceSelectWrite(0xC, 0x55);
    c.appendSnapshotState(before);
    c.deviceSelectWrite(0xD, 0x55);
    if (!appleP6) c.deviceSelectRead(0xC);
    else {
        std::vector<uint8_t> high;               // Q6 high: the mode byte alone
        c.appendSnapshotState(high);
        int differing = 0;
        for (size_t i = 0; i < high.size() && i < before.size(); ++i) differing += high[i] != before[i];
        if (high.size() != before.size() || differing != 1) return false;
        c.deviceSelectRead(0xC);
    }
    c.appendSnapshotState(after);
    return before == after;
}

} // namespace

int main()
{
    check(flagStaysDown(true), "with Apple's P6 a write leaves no own-sequencer flag");
    check(flagStaysDown(false), "without it, the flag falls with Q6");
    const std::string woz = findFile("disks_5.4/demo/fastloader/fastloader.woz");
    int senseSame = 0, senseRuns = 0;
    for (int hold : { 4, 5, 6, 7, 8, 9, 10, 12 })
        for (int lead = 0; lead < 200; lead += 10, ++senseRuns)
            senseSame += afterSense(woz, true, lead, hold) == afterSense(woz, false, lead, hold);
    std::printf("after $C08D: %d of %d streams are the P6's\n", senseSame, senseRuns);
    // Not all: where a pulse falls beside a decision the two still differ. Frozen
    // counters gave about a third (bug hunt 2026-12-30).
    check(senseSame * 3 >= senseRuns * 2, "$C08D restarts the sequencer as Apple's P6 does");

    // 1. The read latch, nibble for nibble.
    const Stream apple = readStream(woz, true);
    const Stream own   = readStream(woz, false);
    std::printf("Apple P6: %d nibbles, hash %016llx\n", apple.nibbles,
                static_cast<unsigned long long>(apple.hash));
    std::printf("POM2    : %d nibbles, hash %016llx\n", own.nibbles,
                static_cast<unsigned long long>(own.hash));
    check(apple.nibbles > 10000, "the control reads a stream");
    check(own.nibbles == apple.nibbles && own.hash == apple.hash,
          "the same nibbles at the same cycles as Apple's P6, on a drifting platter");
    // Hold windows on the steady platter. Under the speed drift
    // (DiskImageWozFlux.cpp) the P6 holds a nibble 7 or 9 cycles where the
    // own sequencer still holds 8: the nibbles stay the same, the windows are
    // where it is only a stand-in.
    const Stream appleSteady = readStream(woz, true, false);
    const Stream ownSteady   = readStream(woz, false, false);
    check(ownSteady.holds == appleSteady.holds, "the same hold windows as Apple's P6 (steady platter)");
    check(ownSteady.holds.count(8) && ownSteady.holds.count(16),
          "data nibbles held 8 cycles, sync bytes 16");

    // 2. A whole boot, the same RAM at every checkpoint.
    const std::vector<uint64_t> a = bootHashes(woz, true), b = bootHashes(woz, false);
    int firstDiff = -1;
    for (size_t i = 0; i < a.size(); ++i) if (a[i] != b[i]) { firstDiff = int(i); break; }
    if (firstDiff >= 0) std::fprintf(stderr, "RAM differs from %d M cycles\n", firstDiff + 1);
    check(firstDiff < 0, "the boot runs the same 12 M cycles as with Apple's P6");

    // 3. A writable WOZ senses writable, with or without the P6.
    {
        const auto tmp = pom2test::tempDir() / "pom2_own_sequencer.woz";
        std::filesystem::copy_file(woz, tmp, std::filesystem::copy_options::overwrite_existing);
        for (bool appleP6 : { false, true }) {
            DiskIICard c(6);
            c.setWriteBackEnabled(true);
            if (appleP6) c.loadLssRom(pom2test::diskIIRomPath("diskii_p6.rom"));
            c.insertDisk(0, tmp.string());
            c.driveImage(0).setWriteBackEnabled(true);
            check(!c.driveImage(0).isWriteProtected(), "the copy is writable (precondition)");
            c.deviceSelectRead(0x9);             // motor on
            c.deviceSelectRead(0xD);             // Q6H
            uint8_t v = 0xFF;
            for (int i = 0; i < 64; ++i) { c.advanceCycles(1); v = c.deviceSelectRead(0xE); }
            check(!(v & 0x80), appleP6 ? "the P6 senses the copy writable"
                                       : "POM2's sequencer senses the copy writable");
            c.deviceSelectRead(0x8);
        }
        std::error_code ec;
        std::filesystem::remove(tmp, ec);
    }

    // 4. Writing, against Apple's P6.
    {
        int same = 0, cases = 0;
        for (int lead = 0; lead < 8; ++lead)
            for (int entry = 4; entry < 8; ++entry) {
                ++cases;
                same += writeBurst(woz, true, lead, entry) == writeBurst(woz, false, lead, entry);
            }
        std::printf("write bursts: %d of %d lay down Apple's flux\n", same, cases);
        check(same == cases, "RWTS-shaped writes lay down the same flux as Apple's P6");

        // The stores with their false read, as the CPU makes them: one phase
        // in four lost the last bit of every byte, and the sector with it.
        for (bool appleP6 : {true, false}) {
            int reads = cases = 0;
            for (int lead = 0; lead < 8; ++lead)
                for (int entry = 4; entry < 8; ++entry) {
                    ++cases;
                    reads += fieldReads(writeBurst(woz, appleP6, lead, entry, true));
                }
            std::printf("with STA abs,X's false read, %s: %d of %d fields read back\n",
                        appleP6 ? "Apple's P6" : "POM2", reads, cases);
            check(reads == cases, "a store that reads its switch first writes a readable field");
        }
    }

    if (failures) {
        std::fprintf(stderr, "diskii_own_sequencer: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("diskii_own_sequencer OK\n");
    return 0;
}
