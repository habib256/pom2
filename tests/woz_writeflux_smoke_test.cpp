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

// WOZ2 writeFlux cell-width regression test.
//
// DiskImage::writeFlux converts incoming flux-transition timestamps (in
// LSS cycles) back into bit cells. That conversion MUST use the same cell
// width as the read path (expandTrackFlux: cell i is centred at
// `i*lssCyclesPerCell()`), i.e. `cell = t / lssCyclesPerCell()`.
//
// Regression: writeFlux hard-coded the divisor to 8. For a WOZ2 image
// whose `optimal_bit_timing` is the default 32 (cyc = 8) that happens to
// be correct, so the existing woz_writeback test (which fixes info[39]=32)
// never caught it. But for a slower master (obt=40 → cyc=10), `/8`
// scatters every written transition into the wrong cell, silently
// corrupting the track on write-back.
//
// This test builds a WOZ2 with obt=40, writes a single transition that
// should land in cell 100, and verifies the round-trip flux event comes
// back at cell 100's centre (1005) — not cell 125 (1255), which is where
// the `/8` bug parked it. An obt=32 control proves the default path is
// unchanged.

#include "TestTempPath.h"
#include "DiskImage.h"
#include "A2rFlux.h"
#include "WozFluxPhase.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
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

// Minimal WOZ2, track 0, all-zero bit cells, settable optimal_bit_timing
// and bit_count. (Same shape as woz_bit_timing_smoke_test, inlined so
// this TU is independent in CI bisects.)
std::vector<uint8_t> buildWoz2(uint8_t optimalBitTiming, uint32_t bitCount) {
    std::vector<uint8_t> woz;
    woz.insert(woz.end(), {'W', 'O', 'Z', '2', 0xFF, 0x0A, 0x0D, 0x0A});
    putU32LE(woz, 0);                                 // CRC32 (unchecked)

    auto addChunk = [&](const char* id, const std::vector<uint8_t>& payload) {
        woz.insert(woz.end(), id, id + 4);
        putU32LE(woz, static_cast<uint32_t>(payload.size()));
        woz.insert(woz.end(), payload.begin(), payload.end());
    };

    std::vector<uint8_t> info(60, 0);
    info[0]  = 2;                                     // info_version 2
    info[1]  = 1;                                     // disk_type 5.25"
    info[2]  = 0;                                     // write_protected = no
    for (int i = 5; i < 37; ++i) info[i] = ' ';
    info[37] = 1;                                     // disk_sides
    info[39] = optimalBitTiming;                      // ← field under test
    addChunk("INFO", info);

    std::vector<uint8_t> tmap(160, 0xFF);
    tmap[0] = 0;                                      // qt 0 → TRKS entry 0
    addChunk("TMAP", tmap);

    std::vector<uint8_t> trks;
    putU16LE(trks, 3);                               // starting_block
    putU16LE(trks, 1);                               // block_count
    putU32LE(trks, bitCount);                        // bit_count
    while (trks.size() < 160 * 8) trks.push_back(0);
    while (trks.size() < (1536 - 12 - 8 - 60 - 8 - 160 - 8)) trks.push_back(0);
    std::vector<uint8_t> blockData(512, 0);          // all-zero track
    trks.insert(trks.end(), blockData.begin(), blockData.end());
    addChunk("TRKS", trks);
    return woz;
}

std::string writeTemp(const std::vector<uint8_t>& bytes, const char* tag) {
    const auto p = pom2test::tempDir()
        / (std::string("pom2_woz_wf_") + tag + ".woz");
    std::ofstream f(p, std::ios::binary);
    assert(f && "open temp WOZ");
    f.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    return p.string();
}

// Write one transition that belongs in `targetCell`, then confirm the
// round-trip flux event comes back at that cell's centre.
bool checkRoundTrip(uint8_t obt, int targetCell) {
    const uint32_t bitCount = 200;                   // 200 cells
    const auto woz  = buildWoz2(obt, bitCount);
    const auto path = writeTemp(woz, std::to_string(obt).c_str());

    DiskImage img;
    if (!img.loadFile(path)) {
        std::printf("FAIL: load obt=%u: %s\n",
                    static_cast<unsigned>(obt), img.getLastError().c_str());
        return false;
    }
    const int cyc    = obt / 4;                       // LSS cycles per cell
    const int period = img.trackPeriod(0);            // = bitCount * cyc
    assert(period == static_cast<int>(bitCount) * cyc);

    // A transition at the centre of `targetCell`.
    const int64_t ts = static_cast<int64_t>(targetCell) * cyc + cyc / 2;
    int64_t transitions[1] = { ts };
    img.writeFlux(0, /*start*/ 0, /*end*/ period, /*count*/ 1, transitions);

    // writeFlux invalidates the flux cache; fluxEvents regenerates it from
    // the bit stream we just spliced. The single set cell must reappear.
    const auto& flux = img.fluxEvents(0);
    const int expected = targetCell * cyc + cyc / 2;
    if (flux.size() != 1 || flux[0] != expected) {
        std::printf("FAIL: obt=%u cell=%d → flux.size=%zu flux[0]=%d "
                    "(expected exactly {%d})\n",
                    static_cast<unsigned>(obt), targetCell, flux.size(),
                    flux.empty() ? -1 : flux[0], expected);
        return false;
    }
    // Direct bit-stream check: the right cell is set, the /8-bug cell isn't.
    if (img.bitAt(0, targetCell) != 1) {
        std::printf("FAIL: obt=%u bitAt(cell %d)=0\n",
                    static_cast<unsigned>(obt), targetCell);
        return false;
    }
    std::printf("OK : obt=%u cyc=%d → cell %d round-trips to flux %d\n",
                static_cast<unsigned>(obt), cyc, targetCell, flux[0]);
    return true;
}

// Anchored splice into the WOZ branch. MAME write_flux maps the window
// through find_position anchored on m_revolution_start_time
// ([D] floppy.cpp:1067-1089 @ mame0289); writeFlux's `revolutionStart`
// parameter is the same anchor. A non-period-multiple anchor several
// revolutions in must still land the transition in `targetCell` — the
// old raw `start % period` reduction parked it `anchor % period` cells
// away.
bool checkAnchoredSplice(uint8_t obt, int targetCell) {
    const uint32_t bitCount = 200;
    const auto woz  = buildWoz2(obt, bitCount);
    const auto path = writeTemp(woz, "anchored");

    DiskImage img;
    if (!img.loadFile(path)) {
        std::printf("FAIL: load anchored: %s\n", img.getLastError().c_str());
        return false;
    }
    const int     cyc    = obt / 4;
    const int     period = img.trackPeriod(0);
    const int64_t anchor = 98'765;                  // not a period multiple
    assert(anchor % period != 0);
    const int64_t base   = anchor + int64_t{5} * period;

    const int64_t ts = base + static_cast<int64_t>(targetCell) * cyc + cyc / 2;
    int64_t transitions[1] = { ts };
    img.writeFlux(0, base, base + period, 1, transitions, anchor);

    const auto& flux = img.fluxEvents(0);
    const int expected = targetCell * cyc + cyc / 2;
    if (flux.size() != 1 || flux[0] != expected) {
        std::printf("FAIL: anchored obt=%u cell=%d → flux.size=%zu flux[0]=%d "
                    "(expected exactly {%d}; anchor%%period would park it at "
                    "cell %lld)\n",
                    static_cast<unsigned>(obt), targetCell, flux.size(),
                    flux.empty() ? -1 : flux[0], expected,
                    static_cast<long long>(((targetCell * cyc + anchor % period)
                                            % period) / cyc));
        return false;
    }
    std::printf("OK : anchored obt=%u cell %d splices through anchor %lld\n",
                static_cast<unsigned>(obt), targetCell,
                static_cast<long long>(anchor));
    return true;
}

bool checkIndexedA2r(bool version3) {
    constexpr int turn = 1'600'000;  // 200 ms at 125 ns per tick
    std::array<std::vector<int>, 2> expected;
    std::mt19937 rng(1109);
    for (int tick = 19; tick < turn; tick += 32 * (1 + static_cast<int>(rng() % 3))) {
        expected[0].push_back(tick);
        expected[1].push_back((tick + 123'457) % turn);
    }
    std::sort(expected[1].begin(), expected[1].end());

    using Bytes = std::vector<uint8_t>;
    Bytes a2r{'A', '2', 'R', static_cast<uint8_t>(version3 ? '3' : '2'), 0xff, 10, 13, 10};
    const auto addChunk = [&](const char* id, const Bytes& payload) {
        a2r.insert(a2r.end(), id, id + 4);
        putU32LE(a2r, static_cast<uint32_t>(payload.size()));
        a2r.insert(a2r.end(), payload.begin(), payload.end());
    };
    const auto appendDelta = [](Bytes& bytes, int delta) {
        while (delta >= 255) { bytes.push_back(255); delta -= 255; }
        bytes.push_back(static_cast<uint8_t>(delta));
    };
    Bytes info(version3 ? 37 : 36, 0);
    info[0] = info[33] = info[35] = 1;    // 5.25-inch, synchronized
    addChunk("INFO", info);
    Bytes captures;
    if (version3) {
        captures.push_back(1);
        putU32LE(captures, 125'000);
        captures.resize(16, 0);
    }
    for (unsigned track = 0; track < expected.size(); ++track) {
        Bytes capture;
        int previous = 0;
        for (int revolution = 0; revolution < 2; ++revolution) {
            for (const int tick : expected[track]) {
                const int at = tick + revolution * turn;
                appendDelta(capture, at - previous);
                previous = at;
            }
        }
        if (version3) {
            captures.insert(captures.end(), {'C', 3});
            putU16LE(captures, static_cast<uint16_t>(track * 4));
            captures.push_back(1);
            putU32LE(captures, turn);
            putU32LE(captures, static_cast<uint32_t>(capture.size()));
        } else {
            captures.insert(captures.end(), {static_cast<uint8_t>(track * 4), 3});
            putU32LE(captures, static_cast<uint32_t>(capture.size()));
            putU32LE(captures, turn);
        }
        captures.insert(captures.end(), capture.begin(), capture.end());
    }
    captures.push_back(version3 ? 'X' : 0xff);
    addChunk(version3 ? "RWCP" : "STRM", captures);
    if (version3) {
        Bytes solved{2};
        putU32LE(solved, 125'000);
        solved.resize(16, 0);
        solved.push_back('T');
        putU16LE(solved, 8);
        solved.insert(solved.end(), 8, 0);
        solved.push_back(1);
        putU32LE(solved, turn - 517);
        Bytes flux;
        appendDelta(flux, 125);
        appendDelta(flux, turn - 125);
        putU32LE(solved, static_cast<uint32_t>(flux.size()));
        solved.insert(solved.end(), flux.begin(), flux.end());
        solved.push_back('X');
        addChunk("SLVD", solved);
    }

    Bytes woz;
    std::string note, error;
    if (!pom2::a2r::toWoz(a2r, woz, note, error) || !pom2::wozphase::find(woz)) {
        std::printf("FAIL: A2R indexed conversion: %s\n", error.c_str());
        return false;
    }
    a2r[16 + 35] = 0;
    Bytes unindexed;
    if (!pom2::a2r::toWoz(a2r, unindexed, note, error) || pom2::wozphase::find(unindexed)) {
        std::printf("FAIL: A2R without a shared index: %s\n", error.c_str());
        return false;
    }
    const auto path = writeTemp(woz, version3 ? "a2r3_indexed" : "a2r2_indexed");
    DiskImage disk;
    const auto matches = [&](int qt, const std::vector<int>& ticks) {
        const auto actual = disk.rawFluxTrack(qt);
        return actual.periodTicks == turn && actual.positions && *actual.positions == ticks;
    };
    if (!disk.loadFile(path) || !matches(0, expected[0]) || !matches(1, expected[0]) ||
        !matches(4, expected[1]) || (version3 && !matches(8, {517, 642}))) {
        std::printf("FAIL: A2R %d lost captured angular positions\n", version3 ? 3 : 2);
        return false;
    }
    disk.setWriteBackEnabled(true);
    disk.writeFlux(0, 0, 5000, 0, nullptr);
    const auto edited = *disk.rawFluxTrack(0).positions;
    if (edited.empty() || edited.front() == expected[0].front() || !disk.saveDirty() ||
        !disk.loadFile(path) || !matches(0, edited) || !matches(1, edited) || !matches(4, expected[1])) {
        std::printf("FAIL: saving a track moved its indexed flux: %s\n", disk.getLastError().c_str());
        return false;
    }
    std::error_code ec;
    fs::remove(path, ec);
    std::printf("OK : A2R %d keeps the relative angles, including after WOZ write-back\n", version3 ? 3 : 2);
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok &= checkRoundTrip(32, 100);   // control: default timing (cyc=8)
    ok &= checkRoundTrip(40, 100);   // the regression: cyc=10 (was /8 → cell 125)
    ok &= checkRoundTrip(28, 100);   // faster master: cyc=7
    ok &= checkAnchoredSplice(32, 100);  // MAME find_position anchor (WOZ branch)
    ok &= checkIndexedA2r(false);
    ok &= checkIndexedA2r(true);
    if (ok) std::printf("OK woz_writeflux_smoke\n");
    return ok ? 0 : 1;
}
