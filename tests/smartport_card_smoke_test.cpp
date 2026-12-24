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

// SmartPortCard smoke test.
//
// Pins the //e Liron-class card's byte-stream protocol:
//   $C0n0 write = drive select (0 / 1)
//   $C0n1/n2    = block LO/HI of the active drive
//   $C0n3 read  = streaming data byte from the active drive
//   $C0n3 write = streaming data byte into the active drive
//   $C0n4 read  = status (bit7=no disk, bit6=write-protected)
//
// Test plan:
//   1. Plug the card with two synthetic Disk35Image objects pre-populated
//      with distinguishable block payloads.
//   2. Read block 5 of drive 1 — verify all 512 bytes match.
//   3. Switch to drive 2, read block 7 — verify it does NOT match drive 1
//      (drive selector actually picks the right image).
//   4. Read status with no disk → bit7 set; with disk → bit7 clear.
//   5. Enable write-back, write a 512 B pattern to drive 1 block 10,
//      eject + remount the image, read back — verifies the write path
//      reached Disk35Image and survived the disk-image internals (dirty
//      tracking, write commit on block-boundary).

#include "TestTempPath.h"
#include "Block512Backing.h"
#include "Disk35Image.h"
#include "FloppySoundSink.h"
#include "SmartPort35Unit.h"
#include "MediaWritePolicy.h"
#include "SmartPortCard.h"
#include "SmartPortHdvUnit.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr size_t kBlockBytes  = 512;
constexpr size_t kBlocks      = 1600;     // 800 K = 1600 × 512

// Build an 800 K .po image where block N is filled with byte `seed + N`.
// The seed lets the two drives have different content so a swapped
// drive-select returns wrong data we can detect.
std::string writeSyntheticPo(const char* tag, uint8_t seed)
{
    const auto p = pom2test::tempDir()
        / (std::string("pom2_spcard_") + tag + ".po");
    std::vector<uint8_t> img(kBlocks * kBlockBytes);
    for (size_t b = 0; b < kBlocks; ++b) {
        const uint8_t fill = static_cast<uint8_t>(seed + b);
        std::memset(img.data() + b * kBlockBytes, fill, kBlockBytes);
    }
    std::ofstream f(p, std::ios::binary);
    assert(f && "open temp .po for writing");
    f.write(reinterpret_cast<const char*>(img.data()),
            static_cast<std::streamsize>(img.size()));
    return p.string();
}

void writeReg(pom2::SmartPortCard& card, uint8_t low4, uint8_t v) {
    card.deviceSelectWrite(low4, v);
}
uint8_t readReg(pom2::SmartPortCard& card, uint8_t low4) {
    return card.deviceSelectRead(low4);
}

// Set up active drive + block, then stream 512 bytes out of $C0n3.
bool readBlockViaCard(pom2::SmartPortCard& card,
                      int drive, uint16_t block,
                      uint8_t out[kBlockBytes])
{
    writeReg(card, 0x0, static_cast<uint8_t>(drive));
    writeReg(card, 0x1, static_cast<uint8_t>(block & 0xFF));
    writeReg(card, 0x2, static_cast<uint8_t>((block >> 8) & 0xFF));
    for (size_t i = 0; i < kBlockBytes; ++i) {
        out[i] = readReg(card, 0x3);
    }
    return true;
}

// Same but for writes — drive + block setup then 512 stores at $C0n3.
void writeBlockViaCard(pom2::SmartPortCard& card,
                       int drive, uint16_t block,
                       const uint8_t in[kBlockBytes])
{
    writeReg(card, 0x0, static_cast<uint8_t>(drive));
    writeReg(card, 0x1, static_cast<uint8_t>(block & 0xFF));
    writeReg(card, 0x2, static_cast<uint8_t>((block >> 8) & 0xFF));
    for (size_t i = 0; i < kBlockBytes; ++i) {
        writeReg(card, 0x3, in[i]);
    }
}

// UniDisk TN #4: STATUS shows the last accessed geometry across a swap.
bool testLastAccessedGeometry()
{
    const auto full = writeSyntheticPo("last800", 0x40);
    const auto half = writeSyntheticPo("last400", 0x20);
    fs::resize_file(half, 800 * kBlockBytes);
    pom2::SmartPortCard card(5);
    auto drive = std::make_unique<pom2::SmartPort35Unit>();
    auto* media = drive.get();
    if (!media->loadImage(full)) return false;
    card.setUnit(0, std::move(drive));
    uint8_t bytes[kBlockBytes];
    auto count = [&] { return readReg(card, 5) | (readReg(card, 6) << 8); };
    readBlockViaCard(card, 0, 0, bytes);
    if (!media->loadImage(half) || count() != 1600) return false;
    readBlockViaCard(card, 0, 0, bytes);
    if (bytes[0] != 0x20 || count() != 800) return false;
    std::vector<uint8_t> saved;
    card.appendSnapshotState(saved);
    if (!media->loadImage(full) || count() != 800) return false;
    readBlockViaCard(card, 0, 0, bytes);
    if (count() != 1600) return false;
    card.loadSnapshotState(saved.data(), saved.size());
    const bool retained = count() == 800;
    fs::remove(half);
    fs::remove(full);
    return retained;
}

bool testDriveSelectAndRead()
{
    const std::string path0 = writeSyntheticPo("d1", 0x10);
    const std::string path1 = writeSyntheticPo("d2", 0xA0);

    auto u0 = std::make_unique<pom2::SmartPort35Unit>();
    auto u1 = std::make_unique<pom2::SmartPort35Unit>();
    if (!u0->loadImage(path0)) {
        std::printf("FAIL: load d1: %s\n", u0->lastError().c_str()); return false;
    }
    if (!u1->loadImage(path1)) {
        std::printf("FAIL: load d2: %s\n", u1->lastError().c_str()); return false;
    }
    pom2::SmartPortCard card(5);
    card.setUnit(0, std::move(u0));
    card.setUnit(1, std::move(u1));

    // Drive 1, block 5 — fill byte = 0x10 + 5 = 0x15.
    uint8_t buf[kBlockBytes];
    readBlockViaCard(card, 0, 5, buf);
    for (size_t i = 0; i < kBlockBytes; ++i) {
        if (buf[i] != 0x15) {
            std::printf("FAIL: d1 blk5 byte %zu = %02X (want 15)\n", i, buf[i]);
            return false;
        }
    }

    // Drive 2, block 7 — fill byte = 0xA0 + 7 = 0xA7.
    readBlockViaCard(card, 1, 7, buf);
    for (size_t i = 0; i < kBlockBytes; ++i) {
        if (buf[i] != 0xA7) {
            std::printf("FAIL: d2 blk7 byte %zu = %02X (want A7)\n", i, buf[i]);
            return false;
        }
    }

    // Sanity: read d1 again to make sure d2's setup didn't leak.
    readBlockViaCard(card, 0, 5, buf);
    if (buf[0] != 0x15) {
        std::printf("FAIL: d1 blk5 re-read = %02X (want 15)\n", buf[0]);
        return false;
    }
    std::printf("OK : drive select + streaming reads\n");
    return true;
}

bool testStatusByte()
{
    pom2::SmartPortCard card(5);
    auto u0 = std::make_unique<pom2::SmartPort35Unit>();
    auto u1 = std::make_unique<pom2::SmartPort35Unit>();
    pom2::SmartPort35Unit* u0raw = u0.get();
    card.setUnit(0, std::move(u0));
    card.setUnit(1, std::move(u1));

    // Both empty → status bit7 = 1 on both drives.
    writeReg(card, 0x0, 0);
    if ((readReg(card, 0x4) & 0x80) == 0) {
        std::printf("FAIL: empty d1 status bit7 not set\n"); return false;
    }
    writeReg(card, 0x0, 1);
    if ((readReg(card, 0x4) & 0x80) == 0) {
        std::printf("FAIL: empty d2 status bit7 not set\n"); return false;
    }

    // Mount d1 → bit7 clears.
    const std::string p = writeSyntheticPo("st", 0x33);
    if (!u0raw->loadImage(p)) {
        std::printf("FAIL: load: %s\n", u0raw->lastError().c_str()); return false;
    }
    writeReg(card, 0x0, 0);
    if ((readReg(card, 0x4) & 0x80) != 0) {
        std::printf("FAIL: mounted d1 status bit7 still set\n"); return false;
    }
    // A fresh mount follows the policy default (MediaWritePolicy.h: writable
    // in the product, protected under the suite's environment) → bit6 = !policy.
    const bool wpDefault = ((readReg(card, 0x4) & 0x40) != 0);
    if (wpDefault == pom2::mediaWritableByDefault()) {
        std::printf("FAIL: default-mounted d1 WP bit does not follow the policy\n"); return false;
    }
    // The user's write-protect → bit6 set.
    u0raw->setWriteBackEnabled(false);
    if ((readReg(card, 0x4) & 0x40) == 0) {
        std::printf("FAIL: WP bit not set after write-protecting d1\n"); return false;
    }
    // Lift it → bit6 clears again.
    u0raw->setWriteBackEnabled(true);
    if ((readReg(card, 0x4) & 0x40) != 0) {
        std::printf("FAIL: WP bit still set after lifting the write-protect\n");
        return false;
    }
    std::printf("OK : status byte (no-disk / WP)\n");
    return true;
}

bool testWriteBackRoundtrip()
{
    const std::string p = writeSyntheticPo("wb", 0x00);
    pom2::SmartPortCard card(5);
    auto u0 = std::make_unique<pom2::SmartPort35Unit>();
    pom2::SmartPort35Unit* u0raw = u0.get();
    if (!u0->loadImage(p)) {
        std::printf("FAIL: load: %s\n", u0->lastError().c_str()); return false;
    }
    u0->setWriteBackEnabled(true);
    card.setUnit(0, std::move(u0));
    card.setUnit(1, std::make_unique<pom2::SmartPort35Unit>());

    // Write a recognisable pattern into block 10.
    uint8_t pattern[kBlockBytes];
    for (size_t i = 0; i < kBlockBytes; ++i)
        pattern[i] = static_cast<uint8_t>((i * 31) ^ 0x5A);
    writeBlockViaCard(card, 0, 10, pattern);

    // Read it back via the card → must match.
    uint8_t roundtrip[kBlockBytes];
    readBlockViaCard(card, 0, 10, roundtrip);
    if (std::memcmp(pattern, roundtrip, kBlockBytes) != 0) {
        for (size_t i = 0; i < kBlockBytes; ++i) {
            if (pattern[i] != roundtrip[i]) {
                std::printf("FAIL: byte %zu pattern=%02X read=%02X\n",
                            i, pattern[i], roundtrip[i]);
                return false;
            }
        }
    }

    // Unit-level read should agree too — verifies the card's write
    // actually reached the underlying Disk35Image (via the unit), not
    // just an internal cache invisible to the rest of the emulator.
    uint8_t direct[kBlockBytes];
    if (!u0raw->readBlock(10, direct)) {
        std::printf("FAIL: unit readBlock(10)\n"); return false;
    }
    if (std::memcmp(pattern, direct, kBlockBytes) != 0) {
        std::printf("FAIL: pattern didn't reach Disk35Image\n"); return false;
    }
    std::printf("OK : write-back roundtrip\n");
    return true;
}

// STATUS block-count registers ($C0n5/$C0n6) for an exactly-32 MiB
// (65536-block) HDV unit must clamp to $FFFF, not truncate to 0 —
// Block512Backing::kMaxBlocks deliberately admits 65536 blocks (block
// INDEXES stay 16-bit) and a 0-block STATUS makes ProDOS treat the
// volume as empty/offline. Also pins the exact pass-through for an
// 800 K unit (1600 = $0640).
bool testBlockCountClamp()
{
    // Sparse 32 MiB .hdv (only the logical size matters; reads as zeros).
    const auto p = pom2test::tempDir() / "pom2_spcard_32mib.hdv";
    {
        std::ofstream f(p, std::ios::binary);
        assert(f && "open temp .hdv");
        f.seekp(static_cast<std::streamoff>(65536ull * kBlockBytes) - 1);
        const char z = 0;
        f.write(&z, 1);
        assert(f.good());
    }

    pom2::SmartPortCard card(5);
    auto hdv = std::make_unique<pom2::SmartPortHdvUnit>();
    if (!hdv->loadImage(p.string())) {
        std::printf("FAIL: load 32 MiB hdv: %s\n", hdv->lastError().c_str());
        return false;
    }
    if (hdv->blockCount() != 65536u) {
        std::printf("FAIL: 32 MiB unit blockCount = %u\n", hdv->blockCount());
        return false;
    }
    card.setUnit(0, std::move(hdv));

    auto u35 = std::make_unique<pom2::SmartPort35Unit>();
    if (!u35->loadImage(writeSyntheticPo("clamp35", 0x10))) {
        std::printf("FAIL: load 800K unit\n"); return false;
    }
    card.setUnit(1, std::move(u35));

    writeReg(card, 0x0, 0);                  // select the 32 MiB unit
    const uint8_t lo = readReg(card, 0x5);
    const uint8_t hi = readReg(card, 0x6);
    if (lo != 0xFF || hi != 0xFF) {
        std::printf("FAIL: 65536-block STATUS count = %02X%02X, want FFFF "
                    "(truncated to 0?)\n", hi, lo);
        return false;
    }

    writeReg(card, 0x0, 1);                  // 800 K unit: exact count
    const uint8_t lo35 = readReg(card, 0x5);
    const uint8_t hi35 = readReg(card, 0x6);
    if (lo35 != 0x40 || hi35 != 0x06) {
        std::printf("FAIL: 800K STATUS count = %02X%02X, want 0640\n",
                    hi35, lo35);
        return false;
    }
    std::printf("OK : STATUS block count (clamp at $FFFF + exact 800K)\n");
    return true;
}

bool testRomSignature()
{
    pom2::SmartPortCard card(5);
    // ProDOS / SmartPort signature bytes — see SmartPortCard.cpp::buildRom.
    if (card.slotRomRead(0x01) != 0x20) { std::printf("FAIL: $Cn01\n"); return false; }
    if (card.slotRomRead(0x03) != 0x00) { std::printf("FAIL: $Cn03\n"); return false; }
    if (card.slotRomRead(0x05) != 0x03) { std::printf("FAIL: $Cn05\n"); return false; }
    if (card.slotRomRead(0x07) == 0x00) { std::printf("FAIL: $Cn07 zero\n"); return false; }
    if (card.slotRomRead(0xFF) == 0x00) { std::printf("FAIL: $CnFF zero\n"); return false; }
    // In a slot of a machine that has them, the SmartPort class of the real
    // card, dump or no dump: OzDOS reads both bytes (AppleWin GH#88).
    card.setSmartPortClass(true);
    if (card.slotRomRead(0x07) != 0x00 || card.slotRomRead(0xFB) != 0x00 ||
        (card.slotRomRead(0xFE) & 0x0F) != 0x0F || card.slotRomRead(0x01) != 0x20 ||
        card.slotRomRead(0xFF) != 0x0A ||      // + 3 = $Cn0D, the SmartPort entry
        card.slotRomRead(0x0D) != 0x2C) {
        std::printf("FAIL: SmartPort class on POM2's own page\n");
        return false;
    }
    std::printf("OK : ROM signature\n");
    return true;
}

// Per-unit access LED. Three properties, each of which was broken or
// absent before: the light comes on for the unit that was actually read
// (not card-wide), it does so with NO FloppySoundDevice attached (the
// bump used to sit behind `noteAccess`'s `sound_` early-out), and it
// bleeds off on its own so it cannot latch on forever — which is what
// would have happened had the SmartPort simply reported the
// `Block512Backing` counter nothing decays for it.
bool testAccessLed()
{
    pom2::SmartPortCard card(5);          // no sound sink attached
    auto u0 = std::make_unique<pom2::SmartPort35Unit>();
    auto u1 = std::make_unique<pom2::SmartPort35Unit>();
    if (!u0->loadImage(writeSyntheticPo("led0", 0x30)) ||
        !u1->loadImage(writeSyntheticPo("led1", 0x70))) {
        std::printf("FAIL: LED test image load\n"); return false;
    }
    card.setUnit(0, std::move(u0));
    card.setUnit(1, std::move(u1));

    if (card.bayInfo(0).busy || card.bayInfo(1).busy) {
        std::printf("FAIL: a bay reported busy before any access\n");
        return false;
    }

    uint8_t buf[kBlockBytes];
    if (!readBlockViaCard(card, 0, 5, buf)) {
        std::printf("FAIL: LED test block read\n"); return false;
    }
    if (!card.bayInfo(0).busy) {
        std::printf("FAIL: unit 0 read left its access LED dark\n");
        return false;
    }
    if (card.bayInfo(1).busy) {
        std::printf("FAIL: unit 0 read lit unit 1's LED too\n");
        return false;
    }

    // Decay is driven by the host, one step per frame. It must reach zero
    // in a bounded number of steps; 64 is far past the 8-frame hysteresis
    // and still catches a counter that never moves.
    int frames = 0;
    for (; frames < 64 && card.bayInfo(0).busy; ++frames)
        for (size_t u = 0; u < pom2::SmartPortCard::kMaxUnits; ++u)
            if (auto* unit = card.unit(u)) unit->tickActivityDecay();
    if (card.bayInfo(0).busy) {
        std::printf("FAIL: access LED never decayed (stuck on)\n");
        return false;
    }
    std::printf("OK : per-unit access LED (lit unit 0 only, decayed in %d "
                "frames, no sound device)\n", frames);
    return true;
}

// A failed block is one I/O-error edge, not one per streamed byte. The
// Virtual ][ grunt hangs off that edge.
struct CountingIoError : FloppySoundSink
{
    int errors = 0;
    void motor(bool, bool) override {}
    void step(int, uint64_t) override {}
    void click() override {}
    void ioError() override { ++errors; }
};

bool testIoErrorSoundsOnce()
{
    auto unit = std::make_unique<pom2::SmartPort35Unit>();
    if (!unit->loadImage(writeSyntheticPo("ioerr", 0x11))) {
        std::printf("FAIL: I/O-error image load\n");
        return false;
    }
    pom2::SmartPortCard card(5);
    CountingIoError snd;
    card.setFloppySound(&snd);
    card.setUnit(0, std::move(unit));

    uint8_t buf[kBlockBytes];
    readBlockViaCard(card, 0, 1600, buf);   // 800 K image: blocks are 0..1599
    if (snd.errors != 1) {
        std::printf("FAIL: out-of-range read sounded %d times, want 1\n",
                    snd.errors);
        return false;
    }
    readBlockViaCard(card, 0, 1601, buf);
    if (snd.errors != 2) {
        std::printf("FAIL: second failed block sounded %d times, want 2\n",
                    snd.errors);
        return false;
    }
    std::printf("OK : SmartPort I/O error is one sound per failed block\n");
    return true;
}

bool testShrinkHidesSelectedUnit()
{
    const std::string path = writeSyntheticPo("hidden", 0x73);
    auto unit = std::make_unique<pom2::SmartPort35Unit>();
    if (!unit->loadImage(path)) return false;
    unit->setWriteBackEnabled(true);
    auto* mounted = unit.get();
    pom2::SmartPortCard card(5);
    card.setUnitCount(4);
    card.setUnit(3, std::move(unit));
    // Bays 0-2 hold no drive: on the cable this one is the first (chain
    // position 0, SmartPortCard::chainLength).
    writeReg(card, 0x0, 0);
    if (card.activeUnit() != 3) { std::puts("FAIL: chain position 0 is not bay 3"); return false; }
    writeReg(card, 0x1, 0);
    writeReg(card, 0x2, 0);
    if (readReg(card, 0x3) != 0x73) return false;

    card.setUnitCount(2);
    if ((readReg(card, 0x4) & 0x80) == 0 ||
        readReg(card, 0x5) != 0 || readReg(card, 0x6) != 0 ||
        readReg(card, 0x3) != 0xFF) {
        std::puts("FAIL: selected unit remains readable after count shrinks");
        return false;
    }
    if ((readReg(card, 0x4) & 0x01) == 0) {
        std::puts("FAIL: hidden unit read did not report an I/O error");
        return false;
    }
    for (size_t i = 0; i < kBlockBytes; ++i) writeReg(card, 0x3, 0xCC);
    uint8_t block[kBlockBytes];
    if (!mounted->readBlock(0, block) || block[0] != 0x73) {
        std::puts("FAIL: hidden unit accepted a streamed write");
        return false;
    }
    fs::remove(path);
    return true;
}

} // anon namespace

// A two-phase mount of a 3.5" unit: the file read happens in phase 1, off
// the machine lock (Block512Backing::readImageFile), and phase 2 only parses.
// SmartPort35Unit used to answer "unsupported" and the caller fell back to
// loadImage — 800 KB read with stateMutex held.
bool testUnitAdoptsPreparedImage()
{
    const std::string p = writeSyntheticPo("adopt", 0x5A);
    pom2::Block512Backing::PreparedImage prepared;
    std::string err;
    assert(pom2::Block512Backing::readImageFile(p, prepared, err));
    pom2::SmartPort35Unit unit;
    assert(unit.adoptImage(std::move(prepared)) && "a 3.5-inch unit adopts phase 1's bytes");
    assert(unit.isLoaded() && unit.blockCount() == 1600 && unit.path() == p);
    uint8_t block[512]{};
    assert(unit.readBlock(0, block) && block[0] == 0x5A);
    // A bad payload is an ERROR (non-empty), never the "unsupported" answer
    // that would send the caller back to the locked inline read.
    pom2::Block512Backing::PreparedImage junk;
    junk.bytes.assign(1000, 0);
    // Another file's name: the SAME file is re-read from disk instead of
    // trusting phase 1's bytes (testUnitAdoptSameFileKeepsGuestWrites).
    junk.path = p + ".junk";
    junk.valid = true;
    assert(!unit.adoptImage(std::move(junk)) && !unit.lastError().empty());
    assert(unit.isLoaded() && "a refused image leaves the mounted disk alone");
    fs::remove(p);
    std::printf("  ok: SmartPort35Unit adopts a phase-1 image (no locked read)\n");
    return true;
}

// The 3.5" unit's two-phase mount carries phase 1's claim on the file
// (MediaAutosave.h) into the Disk35Image instead of taking one under the
// lock, and hands the outgoing disk's back to the caller (2026-12-02).
bool testUnitAdoptCarriesPhaseOneClaim()
{
    const std::string a = writeSyntheticPo("claim_a", 0x11);
    const std::string c = writeSyntheticPo("claim_b", 0x22);
    const auto claims = [](const std::string& p) {
        int n = 0;
        for (const std::string& held : pom2::mountedMediaFiles()) n += held == p;
        return n;
    };
    std::string err;
    pom2::SmartPort35Unit unit;
    {
        pom2::Block512Backing::PreparedImage first;
        assert(pom2::Block512Backing::readImageFile(a, first, err));
        assert(unit.adoptImage(std::move(first)) && claims(a) == 1);
    }
    {
        pom2::Block512Backing::PreparedImage prepared;
        assert(pom2::Block512Backing::readImageFile(c, prepared, err));
        assert(prepared.hold.holds(c) && claims(c) == 1);
        assert(unit.adoptImage(std::move(prepared)));
        // Taken by reference: the outgoing claim is handed back in it.
        assert(claims(c) == 1 && prepared.hold.holds(a) && claims(a) == 1);
    }
    assert(claims(a) == 0 && claims(c) == 1 && unit.path() == c);
    fs::remove(a);
    fs::remove(c);
    std::printf("  ok: a 3.5-inch unit's claim is phase 1's, moved in\n");
    return true;
}

// Bug hunt 2026-11-01 #1. Re-mounting the image ALREADY in a 3.5" unit
// through the two-phase path: phase 1 read the file before the guest's
// unsaved blocks reached it, phase 2 flushed them and then installed the
// stale copy — RAM behind the file, and the next autosave wrote that copy
// back. Block512Backing::adoptImage, DiskIICard::installDisk and mount35
// re-read the file after the flush; Disk35Image::loadPrepared did not.
bool testUnitAdoptSameFileKeepsGuestWrites()
{
    const std::string p = writeSyntheticPo("same", 0x5A);
    const std::string other = (fs::path(p).parent_path() / "." /
                               fs::path(p).filename()).string();
    for (const std::string& spelling : { p, other }) {
        { std::ofstream f(p, std::ios::binary | std::ios::in | std::ios::out); }
        pom2::SmartPort35Unit unit;
        unit.setWriteBackEnabled(true);
        assert(unit.loadImage(p));
        uint8_t mine[512];
        std::memset(mine, 0xA5, sizeof mine);
        assert(unit.writeBlock(3, mine) && unit.hasUnsavedChanges());
        pom2::Block512Backing::PreparedImage prepared;   // read BEFORE the flush
        std::string err;
        assert(pom2::Block512Backing::readImageFile(spelling, prepared, err));
        assert(unit.adoptImage(std::move(prepared)));
        uint8_t back[512]{};
        assert(unit.readBlock(3, back));
        if (back[0] != 0xA5 || back[511] != 0xA5) {
            std::printf("FAIL: same-file remount (%s) installed the pre-flush "
                        "bytes: block 3 reads $%02X, the guest wrote $A5\n",
                        spelling.c_str(), back[0]);
            return false;
        }
        std::ifstream f(p, std::ios::binary);
        f.seekg(3 * 512);
        char c = 0;
        f.read(&c, 1);
        assert(static_cast<uint8_t>(c) == 0xA5 && "the flush reached the file");
        // Restore the file for the next spelling.
        std::fstream w(p, std::ios::binary | std::ios::in | std::ios::out);
        w.seekp(3 * 512);
        std::vector<char> orig(512, static_cast<char>(0x5A + 3));
        w.write(orig.data(), 512);
    }
    fs::remove(p);
    std::printf("  ok: same-file 3.5\" remount keeps the guest's writes\n");
    return true;
}

// Bug hunt 2026-11-01 #2. A mount in a bay while a 512-byte write stream is
// half-way through it: the primed buffer (pre-filled from the OUTGOING disk)
// was committed into the INCOMING one at the old block number when the
// stream wrapped. ProDOSHardDiskCard::mediumChanged and CffaCard::adoptImage
// reset their transfer state on a media change; this card only did it in
// setUnit() and in its snapshot loader.
bool testMountMidWriteDoesNotTouchNewDisk()
{
    const std::string a = writeSyntheticPo("midA", 0x10);
    const std::string b = writeSyntheticPo("midB", 0x40);
    for (int how = 0; how < 3; ++how) {          // adoptBay, mountBay, eject+mount
        pom2::SmartPortCard card(5);
        auto u0 = std::make_unique<pom2::SmartPort35Unit>();
        assert(u0->loadImage(a));
        u0->setWriteBackEnabled(true);
        card.setUnit(0, std::move(u0));
        card.setUnit(1, std::make_unique<pom2::SmartPort35Unit>());
        writeReg(card, 0x0, 0);
        writeReg(card, 0x1, 5);
        writeReg(card, 0x2, 0);
        for (int i = 0; i < 200; ++i) writeReg(card, 0x3, 0x77);
        std::string err;
        if (how == 0) {
            pom2::Block512Backing::PreparedImage prepared;
            assert(pom2::Block512Backing::readImageFile(b, prepared, err));
            assert(card.adoptBay(0, std::move(prepared), err));
        } else if (how == 1) {
            assert(card.mountBay(0, b, err));
        } else {
            assert(card.ejectBay(0));
            assert(card.mountBay(0, b, err));
        }
        for (int i = 0; i < 312; ++i) writeReg(card, 0x3, 0x77);
        uint8_t blk[512]{};
        assert(card.unit(0)->readBlock(5, blk));
        for (size_t i = 0; i < 512; ++i) {
            if (blk[i] != static_cast<uint8_t>(0x40 + 5)) {
                std::printf("FAIL: case %d — the outgoing disk's half-written "
                            "block landed in the new disk (byte %zu = $%02X)\n",
                            how, i, blk[i]);
                return false;
            }
        }
    }
    fs::remove(a);
    fs::remove(b);
    std::printf("  ok: a media change mid-stream leaves the new disk alone\n");
    return true;
}

// Bug hunt 2026-11-17: a guest that selected a chain position with no drive
// and hit its error latch, captured there, came back selecting BAY 0 — status
// $C0 instead of $C1, and the next $C0n1-$C0n3 reached drive 1's volume.
bool testAbsentSelectionSurvivesSnapshot()
{
    pom2::SmartPortCard card(5);
    card.setUnit(0, std::make_unique<pom2::SmartPort35Unit>());
    card.setUnit(1, std::make_unique<pom2::SmartPort35Unit>());
    writeReg(card, 0x0, 13);                 // past the chain: no drive
    (void)readReg(card, 0x3);                // a data access latches the error
    if (readReg(card, 0x4) != 0xC1) {
        std::printf("FAIL: absent position status $%02X, expected $C1 (setup)\n",
                    readReg(card, 0x4));
        return false;
    }
    std::vector<uint8_t> blob;
    card.appendSnapshotState(blob);
    writeReg(card, 0x0, 0);                  // the live machine moves on: bay 0
    card.loadSnapshotState(blob.data(), blob.size());
    const uint8_t st = readReg(card, 0x4);
    if (st != 0xC1) {
        std::printf("FAIL: restored absent selection reads status $%02X, expected $C1\n", st);
        return false;
    }
    std::vector<uint8_t> again;
    card.appendSnapshotState(again);
    if (again != blob) {
        std::printf("FAIL: absent selection does not round-trip byte for byte\n");
        return false;
    }
    std::printf("OK : absent selection survives a snapshot\n");
    return true;
}

// Bug hunt 2026-12-23: a transfer failed over (a session whose disk was
// swapped mid-block) and never finished left its abort armed, and the next
// SmartPort WRITE BLOCK lost its 512 bytes with an I/O error.
bool testWriteBlockAfterFailedTransfer()
{
    const std::string path = writeSyntheticPo("after_abort", 0x40);
    pom2::SmartPortCard card(5);
    card.setUnit(0, std::make_unique<pom2::SmartPort35Unit>());
    card.unit(0)->setWriteBackEnabled(true);
    assert(card.unit(0)->loadImage(path));
    card.failInterruptedTransfer(0, 100);    // ... and the guest gives it up
    writeReg(card, 0xE, 0);                  // begin a SmartPort call
    // WRITE BLOCK, 3 parameters, unit 1, buffer $2000, block 10
    for (const int v : {0x02, 0x03, 0x01, 0x00, 0x20, 0x0A, 0x00, 0x00, 0x00, 0x00})
        writeReg(card, 0x7, static_cast<uint8_t>(v));
    const uint8_t armed = readReg(card, 0xE);
    for (int i = 0; i < 512; ++i) writeReg(card, 0x3, 0xA5);
    const uint8_t result = readReg(card, 0xF);
    uint8_t blk[512]{};
    assert(card.unit(0)->readBlock(10, blk));
    card.unit(0)->eject();
    fs::remove(path);
    if (armed != 0 || result != 0 || blk[0] != 0xA5 || blk[511] != 0xA5) {
        std::printf("FAIL: WRITE BLOCK after a failed transfer: execute $%02X, "
                    "result $%02X, block $%02X..$%02X\n",
                    armed, result, blk[0], blk[511]);
        return false;
    }
    std::printf("OK : WRITE BLOCK after a failed transfer\n");
    return true;
}

int main() {
    bool ok = true;
    ok &= testRomSignature();
    ok &= testDriveSelectAndRead();
    ok &= testStatusByte();
    ok &= testWriteBackRoundtrip();
    ok &= testBlockCountClamp();
    ok &= testLastAccessedGeometry();
    ok &= testAccessLed();
    ok &= testIoErrorSoundsOnce();
    ok &= testShrinkHidesSelectedUnit();
    ok &= testUnitAdoptsPreparedImage();
    ok &= testUnitAdoptCarriesPhaseOneClaim();
    ok &= testUnitAdoptSameFileKeepsGuestWrites();
    ok &= testMountMidWriteDoesNotTouchNewDisk();
    ok &= testAbsentSelectionSurvivesSnapshot();
    ok &= testWriteBlockAfterFailedTransfer();
    return ok ? 0 : 1;
}
