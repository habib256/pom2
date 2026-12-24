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

// WOZ2 optimal_bit_timing smoke test.
//
// Pins the INFO+39 read in DiskImage::loadWoz against the flux-event
// view: the spacing between two consecutive flux pulses must scale with
// `optimal_bit_timing` (in 125ns units) divided by 4 (LSS clock = 2 MHz
// → 1 LSS cycle = 500ns = 4 × 125ns). At the default value of 32 (= 4µs
// cells) a "1" bit is centred at LSS cycle `i*8 + 4`. With 40 (= 5µs
// cells) the same bit is centred at `i*10 + 5`.
//
// We build three minimal WOZ2 images differing only in INFO[39]:
//   - 32 (default 5.25" timing)
//   - 40 (a +25% slower master, the spec's example for slow disks)
//   - 28 (a -12.5% faster master, e.g. an experimental tightly-packed image)
//
// Each image carries the same bit pattern in track 0 (a single "1" bit
// followed by zeros), and we verify:
//   1. DiskImage::trackPeriod() scales linearly with the timing field.
//   2. The first flux event lands at the expected centre cycle.
//
// Building on the helpers in woz_load_smoke_test.cpp, but kept self-
// contained so this TU compiles independently in CI bisects.

#include "TestTempPath.h"
#include "DiskImage.h"
#include "WozBitTiming.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {
namespace fs = std::filesystem;

void putU32LE(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}
void putU16LE(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}

// Minimal WOZ2 with the same MSB-first bit pattern on each mapped track.
std::vector<uint8_t> buildWoz2WithBitTiming(uint8_t optimalBitTiming,
                                            const std::vector<uint8_t>& bitData,
                                            uint32_t bitCount, unsigned trackCount = 1,
                                            std::string_view creator = {})
{
    std::vector<uint8_t> woz;
    woz.insert(woz.end(),
        {'W', 'O', 'Z', '2', 0xFF, 0x0A, 0x0D, 0x0A});
    putU32LE(woz, 0);                       // CRC32 (unchecked)

    auto addChunk = [&](const char* id, const std::vector<uint8_t>& payload) {
        woz.insert(woz.end(), id, id + 4);
        putU32LE(woz, static_cast<uint32_t>(payload.size()));
        woz.insert(woz.end(), payload.begin(), payload.end());
    };

    // INFO (60 bytes; only the fields the loader inspects matter).
    std::vector<uint8_t> info(60, 0);
    info[0]  = 2;                           // info_version 2 (WOZ2)
    info[1]  = 1;                           // disk_type 5.25"
    info[2]  = 0;                           // write_protected
    std::fill_n(info.begin() + 5, 32, ' ');
    std::copy_n(creator.begin(), std::min<std::size_t>(creator.size(), 32), info.begin() + 5);
    info[37] = 1;                           // disk_sides
    info[38] = 0;                           // boot_sector_format (irrelevant)
    info[39] = optimalBitTiming;            // ← the field under test
    addChunk("INFO", info);

    std::vector<uint8_t> tmap(160, 0xFF);
    for (unsigned track = 0; track < trackCount; ++track) tmap[track * 4] = track;
    addChunk("TMAP", tmap);

    // TRKS — 160 × 8-byte descriptors, followed by bit data at block 3.
    std::vector<uint8_t> trks;
    const auto blocks = static_cast<uint16_t>(std::max<uint32_t>(1, (bitCount + 4095) / 4096));
    for (unsigned track = 0; track < trackCount; ++track) {
        putU16LE(trks, static_cast<uint16_t>(3 + track * blocks));
        putU16LE(trks, blocks);
        putU32LE(trks, bitCount);
    }
    trks.resize(160 * 8);
    std::vector<uint8_t> blockData(static_cast<size_t>(blocks) * 512, 0);
    const size_t copy = std::min<size_t>(bitData.size(), blockData.size());
    std::memcpy(blockData.data(), bitData.data(), copy);
    for (unsigned track = 0; track < trackCount; ++track)
        trks.insert(trks.end(), blockData.begin(), blockData.end());
    addChunk("TRKS", trks);
    return woz;
}

std::string writeTempFile(const std::vector<uint8_t>& bytes, const char* tag) {
    const auto p = pom2test::tempDir()
        / (std::string("pom2_woz_bt_") + tag + ".woz");
    std::ofstream f(p, std::ios::binary);
    assert(f && "open temp WOZ for writing");
    f.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    f.close();
    return p.string();
}

// Verify that an image with `optimal_bit_timing = obt` produces:
//   trackPeriod = 32 cells × (obt/4) LSS cycles
//   first flux event at (obt/4)/2 + 0  (since bit 0 is the only "1")
bool checkTimingForObt(uint8_t obt, uint32_t bitCount = 32) {
    // MSB of byte 0 set, rest zero. Yields one flux event at cell index 0 —
    // easy to assert against. A fast `obt` (< 32) needs a track that fills a
    // revolution at that cell, or WozBitTiming.h slows it to one that does.
    std::vector<uint8_t> bitData = { 0x80, 0x00, 0x00, 0x00 };

    const auto woz = buildWoz2WithBitTiming(obt, bitData, bitCount);
    const std::string path = writeTempFile(
        woz, std::to_string(obt).c_str());

    DiskImage img;
    if (!img.loadFile(path)) {
        std::printf("FAIL: load WOZ2 obt=%u: %s\n",
                    static_cast<unsigned>(obt), img.getLastError().c_str());
        return false;
    }
    if (!img.isWoz()) {
        std::printf("FAIL: WOZ flag not set for obt=%u\n",
                    static_cast<unsigned>(obt));
        return false;
    }

    const int expectedCyc    = obt / 4;          // LSS cycles per cell
    const int expectedPeriod = static_cast<int>(bitCount) * expectedCyc;
    const int actualPeriod   = img.trackPeriod(0);
    if (actualPeriod != expectedPeriod) {
        std::printf("FAIL: obt=%u trackPeriod=%d expected=%d\n",
                    static_cast<unsigned>(obt), actualPeriod, expectedPeriod);
        return false;
    }

    const auto& flux = img.fluxEvents(0);
    if (flux.size() != 1) {
        std::printf("FAIL: obt=%u flux count=%zu (expected 1)\n",
                    static_cast<unsigned>(obt), flux.size());
        return false;
    }
    const int expectedCentre = expectedCyc / 2;  // i=0 cell centre
    if (flux[0] != expectedCentre) {
        std::printf("FAIL: obt=%u flux[0]=%d expected=%d\n",
                    static_cast<unsigned>(obt), flux[0], expectedCentre);
        return false;
    }

    std::printf("OK : obt=%u → cyc=%d, period=%d, flux[0]=%d\n",
                static_cast<unsigned>(obt), expectedCyc,
                actualPeriod, flux[0]);
    return true;
}

// A declared FAST cell one 125 ns step under the revolution's is a rounded
// value (WozBitTiming.h). Mr. Do (woz-a-day) declares 29 for tracks of
// 53,367 bits: 193.8 ms a turn at 3.625 µs. One revolution gives 30, and
// only at 30 does it boot. A 29 whose tracks do fill a revolution keeps it;
// 32 and 33 are never touched, nor is any other mismatch.
bool checkFastObtAgainstRevolution() {
    bool ok = true;
    auto expect = [&](uint8_t declared, std::vector<std::size_t> counts, uint8_t want) {
        const uint8_t got = pom2::effectiveWozBitTiming(declared, counts);
        if (got != want) {
            std::printf("FAIL: effectiveWozBitTiming(%u) = %u, expected %u\n",
                        unsigned(declared), unsigned(got), unsigned(want));
            ok = false;
        }
    };
    expect(29, {53367, 53461, 53400}, 30);  // Mr. Do
    expect(29, {55200}, 29);                // a real 3.625 µs track
    expect(31, {51200}, 32);                // one step rounded down: raised
    expect(28, {50003}, 28);                // four steps off: as declared
    expect(28, {32}, 28);                   // a synthetic test track: untouched
    expect(32, {40000}, 32);                // the standard cell: untouched
    expect(33, {50967}, 33);                // Prisoner 2 patched: untouched
    expect(29, {}, 29);                     // no bit-cell track to weigh

    // Through the loader: the track then lasts (bits * 30 + 2) / 4 cycles.
    const auto woz = buildWoz2WithBitTiming(29, { 0x80 }, 53367);
    const std::string path = writeTempFile(woz, "29rev");
    DiskImage img;
    if (!img.loadFile(path)) {
        std::printf("FAIL: load WOZ2 obt=29: %s\n", img.getLastError().c_str());
        return false;
    }
    const int want = (53367 * 30 + 2) / 4;
    if (img.trackPeriod(0) != want) {
        std::printf("FAIL: obt=29 over 53,367 bits: period %d, expected %d (a 30)\n",
                    img.trackPeriod(0), want);
        ok = false;
    }
    if (ok) std::printf("OK : a declared 29 over a full revolution plays at 30\n");
    return ok;
}

// A legacy Applesauce export recorded a full 4 µs revolution but declares
// 3.5 µs. Exercise INFO creator parsing and the runtime track period.
bool checkLegacyApplesauceRevolution() {
    constexpr std::string_view legacy = "Applesauce v1.1b2";
    struct Case {
        const char* tag;
        std::string_view creator;
        uint32_t cells;
        unsigned tracks;
        uint8_t expectedTiming;
        bool aliased = false;
    };
    const Case cases[] = {
        {"legacy-full", legacy, 49959, 35, 32},
        {"legacy-partial", legacy, 49959, 34, 28},
        {"legacy-fast", legacy, 57143, 35, 28},
        {"legacy-nearby", legacy, 50500, 35, 28},
        {"legacy-aliased", legacy, 49959, 35, 28, true},
        {"modern-full", "Applesauce v1.48.1", 49959, 35, 28},
    };
    bool ok = true;
    for (const auto& test : cases) {
        auto woz = buildWoz2WithBitTiming(28, {0x80}, test.cells, test.tracks, test.creator);
        constexpr std::size_t tmapOffset = 12 + 8 + 60 + 8;
        if (test.aliased) woz[tmapOffset + 34 * 4] = 0;
        const auto path = writeTempFile(woz, test.tag);
        DiskImage img;
        const int want = static_cast<int>((test.cells * test.expectedTiming + 2) / 4);
        if (!img.loadFile(path) || img.trackPeriod(0) != want) {
            std::printf("FAIL: %s period %d, expected %d (%s)\n", test.tag,
                        img.trackPeriod(0), want, img.getLastError().c_str());
            ok = false;
        }
    }
    std::vector<std::size_t> uneven(35, 49959);
    uneven.back() += 100;
    if (pom2::effectiveWozBitTiming(28, uneven, legacy) != 28) {
        std::puts("FAIL: the legacy fallback altered a disk with uneven track lengths");
        ok = false;
    }
    return ok;
}

void checkMountIdentity()
{
    const auto path = writeTempFile(buildWoz2WithBitTiming(32, {0x80}, 32), "mount-id");
    DiskImage disk;
    assert(disk.loadFile(path));
    const auto first = disk.mountId();
    assert(first != 0);
    assert(disk.loadFile(path));
    assert(disk.mountId() != 0 && disk.mountId() != first);
    disk.eject();
    assert(disk.mountId() == 0);
    fs::remove(path);
}

// The platter's speed drifts on each revolution (STORAGE-018,
// DiskImageWozFlux.cpp): Glutton's loader passes only when two revolutions
// differ. The drift is deterministic, keeps the order of events, stays within
// ±8 LSS cycles of the steady platter, starts each revolution at 0, and differs
// from one revolution to the next.
bool checkSpeedDrift() {
    const uint32_t bits = 51200;                        // a real track's length
    const auto woz = buildWoz2WithBitTiming(32, std::vector<uint8_t>(bits / 8, 0x92), bits);
    const std::string path = writeTempFile(woz, "drift");
    DiskImage a, b, steady;
    if (!a.loadFile(path) || !b.loadFile(path) || !steady.loadFile(path)) {
        std::printf("FAIL: load the drift fixture\n");
        return false;
    }
    steady.setSpeedDrift(false);
    const int64_t period = a.trackPeriod(0);
    auto walk = [&](const DiskImage& img) {
        std::vector<int64_t> out;
        for (int64_t t = 0; t < 3 * period;) {
            const int64_t e = img.getNextTransition(0, t, 0);
            if (e == DiskImage::kFluxNever || e >= 3 * period) break;
            out.push_back(e);
            t = e + 1;
        }
        return out;
    };
    const auto ea = walk(a), eb = walk(b), es = walk(steady);
    bool ok = true;
    auto fail = [&](const char* what) { std::printf("FAIL: speed drift: %s\n", what); ok = false; };
    if (ea != eb) fail("two loads of one image drift differently");
    if (ea.size() != es.size()) fail("the drift added or lost an event");
    for (size_t i = 0; ok && i < ea.size(); ++i) {
        if (i && ea[i] <= ea[i - 1]) fail("events out of order");
        if (ea[i] - es[i] > 8 || es[i] - ea[i] > 8) fail("an event moved by more than 8 cycles");
    }
    bool moved = false, differs = false;
    const size_t perRev = es.size() / 3;
    for (size_t i = 0; ok && i < perRev; ++i) {
        const int64_t d1 = ea[i + perRev] - es[i + perRev], d2 = ea[i + 2 * perRev] - es[i + 2 * perRev];
        if (d1 != 0) moved = true;
        if (d1 != d2) differs = true;
    }
    // Continuous: two neighbouring events never see offsets more than a
    // rounding step apart. The drift used to be one curve per revolution
    // number, and that number turned over at an angle other than 0, so the
    // offset jumped up to 16 cycles mid-turn and one byte a turn read wrong
    // (13 woz-a-day titles, 2026-11-24).
    for (size_t i = 1; ok && i < ea.size(); ++i) {
        const int64_t step = (ea[i] - es[i]) - (ea[i - 1] - es[i - 1]);
        if (step > 1 || step < -1) fail("the offset jumps between two neighbouring events");
    }
    if (ok && !moved) fail("the platter never drifted");
    if (ok && !differs) fail("two revolutions drifted alike");
    if (ok) std::printf("OK : the platter drifts, continuously, alike per load, differently per revolution\n");
    return ok;
}

// A value that is not a multiple of 4 (STORAGE-016). 33 quarter cycles =
// 8.25 LSS cycles a cell: Prisoner 2's WOZ boots only with it (its weak-bit
// check wants $C9 one 13-cycle loop later than 32 gives). Before 2026-11-18
// lssCyclesPerCell() truncated 33/4 to 8 and the image ran as a 32.
// Cell i is centred at (i*33 + 16)/4 and starts at ceil(i*33/4); the period
// is (bits*33 + 2)/4. A write at a cell's centre must land in that cell.
bool checkFractionalObt33() {
    // Bits at cells 0, 1 and 4: 1100 1000 ...
    const auto woz = buildWoz2WithBitTiming(33, { 0xC8, 0x00, 0x00, 0x00 }, 32);
    const std::string path = writeTempFile(woz, "33");
    DiskImage img;
    if (!img.loadFile(path)) {
        std::printf("FAIL: load WOZ2 obt=33: %s\n", img.getLastError().c_str());
        return false;
    }
    const int period = img.trackPeriod(0);
    if (period != 264) {                       // 32 × 8.25
        std::printf("FAIL: obt=33 trackPeriod=%d expected 264\n", period);
        return false;
    }
    const std::vector<int> want = { 4, 12, 37 };
    if (img.fluxEvents(0) != want) {
        std::printf("FAIL: obt=33 flux events are not (4, 12, 37)\n");
        return false;
    }
    // Write one transition at cell 7's centre over cells 6-8.
    const int64_t t = (7 * 33 + 16) / 4;       // 61
    const int64_t start = (6 * 33 + 3) / 4;    // 50, the start of cell 6
    const int64_t end   = (9 * 33 + 3) / 4;    // 75, the start of cell 9
    img.writeFlux(0, start, end, 1, &t, 0);
    const std::vector<int> after = { 4, 12, 37, 61 };
    if (img.fluxEvents(0) != after) {
        std::printf("FAIL: obt=33 write at cell 7 did not read back at 61\n");
        return false;
    }
    std::printf("OK : obt=33 → period=264, events 4/12/37, write splice at cell 7 reads back\n");
    return true;
}

// Sanity: WOZ1 (no INFO+39 field) must fall back to the 32-default.
bool checkWoz1FallsBackTo32() {
    // Build a minimal WOZ1: same shape as woz_load_smoke_test::buildMinimalWoz1
    // but inlined here so this TU is independent.
    std::vector<uint8_t> woz;
    woz.insert(woz.end(), {'W', 'O', 'Z', '1', 0xFF, 0x0A, 0x0D, 0x0A});
    putU32LE(woz, 0);
    auto addChunk = [&](const char* id, const std::vector<uint8_t>& payload) {
        woz.insert(woz.end(), id, id + 4);
        putU32LE(woz, static_cast<uint32_t>(payload.size()));
        woz.insert(woz.end(), payload.begin(), payload.end());
    };
    std::vector<uint8_t> info(60, 0);
    info[0] = 1; info[1] = 1; info[2] = 0;
    for (int i = 5; i < 37; ++i) info[i] = ' ';
    addChunk("INFO", info);
    std::vector<uint8_t> tmap(160, 0xFF); tmap[0] = 0;
    addChunk("TMAP", tmap);
    std::vector<uint8_t> trks(6656, 0);
    trks[0]    = 0x80;                       // bit 0 = 1, rest = 0
    trks[6646] = 1;                          // bytes_used LE u16 = 1
    trks[6648] = 32; trks[6649] = 0;         // bit_count LE u16 = 32
    trks[6650] = 0xFF; trks[6651] = 0xFF;    // splice_point = none
    addChunk("TRKS", trks);
    const std::string path = writeTempFile(woz, "v1_default");

    DiskImage img;
    if (!img.loadFile(path)) {
        std::printf("FAIL: WOZ1 load: %s\n", img.getLastError().c_str());
        return false;
    }
    // WOZ1 → optimalBitTiming stays at the constructor default (32) →
    // cyc = 8 → period = 32*8 = 256, flux[0] = 4.
    const int actualPeriod = img.trackPeriod(0);
    if (actualPeriod != 32 * 8) {
        std::printf("FAIL: WOZ1 trackPeriod=%d expected=%d\n",
                    actualPeriod, 32 * 8);
        return false;
    }
    const auto& flux = img.fluxEvents(0);
    if (flux.size() != 1 || flux[0] != 4) {
        std::printf("FAIL: WOZ1 flux size=%zu flux[0]=%d expected (1, 4)\n",
                    flux.size(), flux.empty() ? -1 : flux[0]);
        return false;
    }
    std::printf("OK : WOZ1 default → period=%d flux[0]=%d\n",
                actualPeriod, flux[0]);
    return true;
}

// ── FLUX-chunk revolution period ────────────────────────────────────────
//
// A WOZ 2.1 FLUX track's revolution period is the SUM of its tick
// deltas (1 tick = 125 ns; MAME `as_dsk.cpp:81-102 @ mame0289` accumulates the same
// stream) — it is NOT a bit-count × optimal_bit_timing product.
// Regression: loadFluxTrack sized a synthetic bit stream at a hard-coded
// 8 LSS cycles/cell while trackPeriod multiplied the bit length by
// optimal_bit_timing/4, so for obt ≠ 32 the reported period was scaled
// by obt/32 (and even at obt = 32 it was ceil-rounded up to a cell
// boundary) — the flux timeline slipped against the angular wrap every
// revolution. trackPeriod must return the true tick-sum period for
// flux-loaded quarter-tracks.
bool checkFluxTrackPeriod(uint8_t obt) {
    // Layout (all offsets fixed):
    //   0     magic + CRC                (12 B)
    //   12    INFO chunk  (8 + 60)       → 80
    //   80    TMAP chunk  (8 + 160)      → 248  (all $FF — no bit tracks)
    //   248   TRKS chunk  (8 + 1280)     → 1536 (header table only)
    //   1536  FLUX chunk at block 3 (8 + 160 FIDX) → 1864
    //   2048  flux delta stream at block 4
    const std::vector<uint8_t> deltas = { 100, 100, 0xFF, 55, 100, 45 };
    // totalTicks = 655. A tick is 125 ns and an LSS cycle half a bus cycle —
    // 488.9 ns on the NTSC machine a bare image assumes, 176/45 ticks, not 4
    // (DiskImage.h, fluxBusHz_; until 2026-11-06 this pinned the flat /4:
    // period 164, events 25, 50, 127, 152). So the period is
    // ceil(655 × 45/176) = 168, and the events at cumulative ticks 100, 200,
    // 510, 610 fall in LSS cycles 25, 51, 130, 155
    // (0xFF = no-flux continuation), PLUS the final byte: [B] WOZ 2.1
    // reference, TRKS — "Each byte represents a single flux transition";
    // the last one closes the loop at 655 ≡ 0. Five transitions, not four
    // (audit parite-flopimg-as_dsk-wozfdc-2026-11-01, constat 1).
    const int expectedPeriod = 168;
    const std::vector<int> expectedFlux = { 0, 25, 51, 130, 155 };

    std::vector<uint8_t> woz;
    woz.insert(woz.end(), {'W', 'O', 'Z', '2', 0xFF, 0x0A, 0x0D, 0x0A});
    putU32LE(woz, 0);                       // CRC32 (unchecked)
    auto addChunk = [&](const char* id, const std::vector<uint8_t>& payload) {
        woz.insert(woz.end(), id, id + 4);
        putU32LE(woz, static_cast<uint32_t>(payload.size()));
        woz.insert(woz.end(), payload.begin(), payload.end());
    };

    std::vector<uint8_t> info(60, 0);
    info[0]  = 3;                           // info_version 3 (v2.1+: FLUX)
    info[1]  = 1;                           // disk_type 5.25"
    for (int i = 5; i < 37; ++i) info[i] = ' ';
    info[37] = 1;                           // disk_sides
    info[39] = obt;                         // optimal_bit_timing
    info[46] = 3; info[47] = 0;             // flux_block = 3
    info[48] = 1; info[49] = 0;             // largest_flux_track ≠ 0
    addChunk("INFO", info);

    std::vector<uint8_t> tmap(160, 0xFF);   // no bit-cell tracks
    addChunk("TMAP", tmap);

    std::vector<uint8_t> trks(1280, 0);     // TRK header table only
    // fidx 0 header: starting_block = 4, block_count = 1, track_size =
    // delta byte count.
    trks[0] = 4; trks[1] = 0;
    trks[2] = 1; trks[3] = 0;
    trks[4] = static_cast<uint8_t>(deltas.size());
    addChunk("TRKS", trks);
    assert(woz.size() == 1536 && "FLUX chunk must start at block 3");

    std::vector<uint8_t> fidx(160, 0xFF);
    fidx[0] = 0;                            // qt 0 → TRK header 0
    addChunk("FLUX", fidx);

    while (woz.size() < 2048) woz.push_back(0);   // pad to block 4
    woz.insert(woz.end(), deltas.begin(), deltas.end());

    const std::string path = writeTempFile(
        woz, (std::string("flux_") + std::to_string(obt)).c_str());

    DiskImage img;
    if (!img.loadFile(path)) {
        std::printf("FAIL: FLUX load obt=%u: %s\n",
                    static_cast<unsigned>(obt), img.getLastError().c_str());
        return false;
    }
    // Writable FLUX tracks can now be encoded back into the WOZ container.
    // The separate write-back test covers persistence; this timing test also
    // guards against mistakenly marking them protected on load.
    img.setWriteBackEnabled(true);
    if (img.isWriteProtected()) {
        std::printf("FAIL: writable FLUX image loaded as protected\n");
        return false;
    }
    const int period = img.trackPeriod(0);
    if (period != expectedPeriod) {
        std::printf("FAIL: FLUX obt=%u trackPeriod=%d expected=%d "
                    "(tick-sum), the obt-scaled synthetic-cell product "
                    "desyncs every revolution\n",
                    static_cast<unsigned>(obt), period, expectedPeriod);
        return false;
    }
    const auto& flux = img.fluxEvents(0);
    if (flux.size() != expectedFlux.size() ||
        !std::equal(flux.begin(), flux.end(), expectedFlux.begin())) {
        std::printf("FAIL: FLUX obt=%u event list mismatch (%zu events)\n",
                    static_cast<unsigned>(obt), flux.size());
        return false;
    }
    // Wrap math runs through the same period: past the last event the
    // next transition is the first event of the NEXT revolution. The
    // platter's drift (checkSpeedDrift) would move it a cycle or two: this
    // checks the period arithmetic, so the platter is held steady.
    img.setSpeedDrift(false);
    const int64_t wrapped = img.getNextTransition(0, expectedFlux.back() + 1);
    if (wrapped != expectedPeriod + expectedFlux.front()) {
        std::printf("FAIL: FLUX obt=%u wrap → %lld, expected %d\n",
                    static_cast<unsigned>(obt),
                    static_cast<long long>(wrapped),
                    expectedPeriod + expectedFlux.front());
        return false;
    }
    std::printf("OK : FLUX obt=%u → period=%d (tick-sum), %zu events, "
                "wrap=%lld\n",
                static_cast<unsigned>(obt), period, flux.size(),
                static_cast<long long>(wrapped));
    return true;
}

bool checkHostileFluxExpansionRejected()
{
    // 40 KiB of maximum deltas describes >2.5 million synthetic cells at
    // obt=8. The source is tiny, but the old loader allocated from the delta
    // sum and could multiply it through 160 duplicate FIDX entries.
    const std::vector<uint8_t> deltas(40u * 1024u, 0xFF);
    std::vector<uint8_t> woz;
    woz.insert(woz.end(), {'W','O','Z','2',0xFF,0x0A,0x0D,0x0A});
    putU32LE(woz, 0);
    auto addChunk = [&](const char* id, const std::vector<uint8_t>& payload) {
        woz.insert(woz.end(), id, id + 4);
        putU32LE(woz, static_cast<uint32_t>(payload.size()));
        woz.insert(woz.end(), payload.begin(), payload.end());
    };
    std::vector<uint8_t> info(60, 0);
    info[0] = 3; info[1] = 1; info[37] = 1; info[39] = 8;
    info[46] = 3; info[48] = 1;
    addChunk("INFO", info);
    addChunk("TMAP", std::vector<uint8_t>(160, 0xFF));
    std::vector<uint8_t> trks(1280, 0);
    trks[0] = 4; trks[2] = 80; // enough blocks; exact byte length is below
    const uint32_t n = static_cast<uint32_t>(deltas.size());
    trks[4] = static_cast<uint8_t>(n);
    trks[5] = static_cast<uint8_t>(n >> 8);
    trks[6] = static_cast<uint8_t>(n >> 16);
    trks[7] = static_cast<uint8_t>(n >> 24);
    addChunk("TRKS", trks);
    assert(woz.size() == 1536);
    std::vector<uint8_t> fidx(160, 0); // repeat the hostile track 160 times
    addChunk("FLUX", fidx);
    while (woz.size() < 2048) woz.push_back(0);
    woz.insert(woz.end(), deltas.begin(), deltas.end());

    const std::string path = writeTempFile(woz, "hostile_flux");
    DiskImage img;
    if (img.loadFile(path)) {
        std::printf("FAIL: hostile FLUX expansion was accepted\n");
        return false;
    }
    std::printf("OK : hostile FLUX expansion rejected before allocation\n");
    return true;
}

}  // namespace

int main() {
    bool allOk = true;
    allOk &= checkWoz1FallsBackTo32();   // baseline: no INFO+39 → 32
    allOk &= checkTimingForObt(32);      // explicit default
    allOk &= checkTimingForObt(40);      // 5 µs cells (slower master)
    allOk &= checkTimingForObt(28, 57143); // 3.5 µs cells: one revolution's worth
    allOk &= checkFastObtAgainstRevolution();
    allOk &= checkLegacyApplesauceRevolution();
    checkMountIdentity();
    allOk &= checkSpeedDrift();
    allOk &= checkFractionalObt33();     // 4.125 µs: not a whole LSS cycle count
    allOk &= checkFluxTrackPeriod(32);   // FLUX period = tick sum (default)
    allOk &= checkFluxTrackPeriod(40);   // FLUX period independent of obt
    allOk &= checkHostileFluxExpansionRejected();
    return allOk ? 0 : 1;
}
