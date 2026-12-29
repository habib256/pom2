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

// The Disk II write head's window, and the switches around it (bug hunt
// 2026-12-04, the 5.25" drive at the silicon level):
//
//  A. A write left on for 30 s (Q7 high, the motor on, a few transitions at
//     its start) then ended: the WOZ splice recursed once per revolution,
//     ~7 KB a level, and killed a 512 KiB thread — the CPU worker's stack on
//     macOS. Run here on such a thread; the track keeps the LAST revolution,
//     an erase.
//  B. A window with no transition at all ERASES a WOZ ([B] Sather p. 9-8);
//     it was dropped.
//  C. A head step with Q7 high splices the window on the track it was laid
//     on, empty or not.
//  D. Q7 (and Q6) set while the drive is off are still set at motor-on:
//     the LS259 latches feed the sequencer ROM whatever the drive does
//     ([B] Sather pp. 9-11/9-14). lssStart cleared them, so the sequencer
//     read with the write gate open — POM2's own sequencer wrote nothing,
//     Apple's P6 laid a garbage pattern. Both sequencers now write the latch.
//  E. RESET selects drive 1 ([B] Sather Table 9.1 note 1).
//  F. RESET splices the burst in flight before it clears it.
//  G. The legacy gate honours the phase-1 write inhibit.
//  H. A session whose selected drive is empty and whose sequencer clock is
//     2^41 cycles behind loads and reads at once (no endless catch-up under
//     the state lock); a negative stopped angle and an open write window
//     older than 2^30 cycles are refused; the genuine state loads.

#include "TestTempPath.h"
#include "TestTimeScale.h"
#include "DiskIICard.h"
#include "DiskImage.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#ifndef _WIN32
#include <pthread.h>
#else
#include <thread>
#endif

namespace fs = std::filesystem;

namespace {

int failures = 0;
void check(bool ok, const char* what)
{
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++failures;
}

void put32(std::vector<uint8_t>& v, size_t o, uint32_t x)
{
    for (int i = 0; i < 4; ++i) v[o + size_t(i)] = uint8_t(x >> (8 * i));
}
void put16(std::vector<uint8_t>& v, size_t o, uint16_t x)
{
    v[o] = uint8_t(x); v[o + 1] = uint8_t(x >> 8);
}

// A WOZ1 with one track (quarter-tracks 0 and 1): 6400 nibbles of $AA, so
// half its 51,200 cells are 1s. CRC 0 = "not computed" (WOZ reference).
fs::path writeWoz(const std::string& name)
{
    std::vector<uint8_t> f(12, 0);
    std::memcpy(f.data(), "WOZ1", 4);
    f[4] = 0xFF; f[5] = 0x0A; f[6] = 0x0D; f[7] = 0x0A;
    std::vector<uint8_t> info(8 + 60, 0);
    std::memcpy(info.data(), "INFO", 4); put32(info, 4, 60);
    info[8] = 1; info[9] = 1; info[8 + 39] = 32;
    f.insert(f.end(), info.begin(), info.end());
    std::vector<uint8_t> tmap(8 + 160, 0xFF);
    std::memcpy(tmap.data(), "TMAP", 4); put32(tmap, 4, 160);
    tmap[8] = 0; tmap[9] = 0;
    f.insert(f.end(), tmap.begin(), tmap.end());
    std::vector<uint8_t> trks(8 + 6656, 0);
    std::memcpy(trks.data(), "TRKS", 4); put32(trks, 4, 6656);
    for (int i = 0; i < 6400; ++i) trks[8 + size_t(i)] = 0xAA;
    put16(trks, 8 + 6646, 6400);
    put16(trks, 8 + 6648, 6400 * 8);
    put16(trks, 8 + 6650, 0xFFFF);
    f.insert(f.end(), trks.begin(), trks.end());
    const fs::path p = pom2test::tempDir() / name;
    std::ofstream o(p, std::ios::binary | std::ios::trunc);
    o.write(reinterpret_cast<const char*>(f.data()), std::streamsize(f.size()));
    return p;
}

fs::path writeDsk(const std::string& name)
{
    const fs::path p = pom2test::tempDir() / name;
    std::vector<char> zeros(DiskImage::kBytesPerImage, 0);
    std::ofstream o(p, std::ios::binary | std::ios::trunc);
    o.write(zeros.data(), std::streamsize(zeros.size()));
    return p;
}

std::string p6Path()
{
    for (const char* root : { "", "../", "../../" }) {
        const std::string p = std::string(root) + "roms/diskii_p6.rom";
        std::error_code ec;
        if (fs::exists(p, ec)) return p;
    }
    return {};
}

constexpr uint64_t kSecond = 1022727;

struct Rig {
    DiskIICard card{6};
    fs::path path;
    Rig(const std::string& tag, bool woz = true, const std::string& p6 = {})
    {
        card.setIwmHost(false);
        if (!p6.empty()) card.loadLssRom(p6);
        path = woz ? writeWoz("pom2_write_window_" + tag + ".woz")
                   : writeDsk("pom2_write_window_" + tag + ".dsk");
        card.setWriteBackEnabled(true);
        if (!card.insertDisk(0, path.string())) std::printf("  insert failed: %s\n", tag.c_str());
        card.setWriteBackEnabled(true);
    }
    ~Rig()
    {
        card.setWriteBackEnabled(false);   // a temp image: nothing to keep
        std::error_code ec;
        fs::remove(path, ec);
    }
    uint8_t rd(int r) { return card.deviceSelectRead(uint8_t(r)); }
    void wr(int r, uint8_t v) { card.deviceSelectWrite(uint8_t(r), v); }
    void run(uint64_t cycles)
    {
        while (cycles) {
            const int n = int(cycles < 64 ? cycles : 64);
            card.advanceCycles(n);
            cycles -= uint64_t(n);
        }
    }
    int ones(int qt)
    {
        const DiskImage& img = card.driveImage(0);
        int n = 0;
        for (int i = 0, len = img.trackBitLength(qt); i < len; ++i) n += img.bitAt(qt, i);
        return n;
    }
    void spinUp() { rd(0x9); rd(0xA); rd(0xE); rd(0xC); run(20000); }
};

// A: run on the thread with the small stack.
bool longWindow()
{
    Rig r("long");
    r.spinUp();
    r.rd(0xD);          // Q6 high
    r.wr(0xF, 0xFF);    // Q7 high, latch $FF
    r.rd(0xC);          // shift it out: eight 1s, then zeros
    r.run(30 * kSecond);
    r.rd(0xE);          // Q7 low: the 30 s window is spliced
    return r.ones(0) < 64 && r.card.hasUnsavedChanges(0);
}

#ifndef _WIN32
void* longWindowThread(void* out)
{
    *static_cast<bool*>(out) = longWindow();
    return nullptr;
}
#endif

void testLongWindow()
{
    std::printf("A. a 30 s write window on a 512 KiB stack\n");
    bool ok = false;
#ifndef _WIN32
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 512 * 1024);
    pthread_t th;
    pthread_create(&th, &attr, longWindowThread, &ok);
    pthread_attr_destroy(&attr);
    pthread_join(th, nullptr);
#else
    std::thread th([&ok] { ok = longWindow(); });
    th.join();
#endif
    check(ok, "the window ended without overflowing; the last revolution (an erase) stays");
}

void testPureErase()
{
    std::printf("B. a window with no transition erases a WOZ\n");
    Rig r("erase");
    r.spinUp();
    const int before = r.ones(0);
    r.rd(0xD);
    r.wr(0xF, 0x00);    // Q7 high with Q6 high: $00 loaded every cell
    r.run(50000);
    r.rd(0xE);
    const int after = r.ones(0);
    std::printf("  ones %d -> %d\n", before, after);
    check(before - after > 5000, "the arc under the head lost its flux");
}

void testStepSplices()
{
    std::printf("C. a step with Q7 high splices the window where it was laid\n");
    Rig r("step");
    r.spinUp();
    const int before = r.ones(0);
    r.rd(0xD);
    r.wr(0xF, 0x00);
    r.run(50000);
    r.rd(0x1);          // phase 0 on: no move
    r.rd(0x3);          // phase 1 on: head to quarter-track 1 (still track 0)
    r.rd(0x0);
    r.rd(0x2);
    r.rd(0xE);
    const int after = r.ones(0);
    std::printf("  quarter-track 0 ones %d -> %d\n", before, after);
    check(before - after > 5000, "the window laid before the step erased its own track");
}

void testQ7BeforeMotor(const std::string& p6)
{
    std::printf("D. Q7 set with the drive off, then motor on (%s)\n",
                p6.empty() ? "POM2's own sequencer" : "Apple's P6");
    Rig r(p6.empty() ? "q7own" : "q7p6", true, p6);
    r.rd(0xA);
    r.rd(0xD);          // Q6 high, drive off
    r.wr(0xF, 0xFF);    // Q7 high, drive off: latch $FF
    const int before = r.ones(0);
    r.rd(0x9);          // motor on
    r.run(50000);
    r.rd(0xE);
    const int after = r.ones(0);
    std::printf("  ones %d -> %d\n", before, after);
    check(after - before > 5000, "the latch's $FF was written: a reversal every cell");
}

void testResetSelectsDrive1()
{
    std::printf("E. RESET selects drive 1\n");
    Rig r("reset1");
    r.rd(0xB);
    check(r.card.getActiveDrive() == 1, "drive 2 selected");
    r.card.onReset();
    check(r.card.getActiveDrive() == 0, "after RESET: drive 1");
}

void testResetCommitsBurst()
{
    std::printf("F. RESET keeps what the head laid\n");
    Rig r("resetburst");
    r.spinUp();
    check(!r.card.hasUnsavedChanges(0), "clean before the write");
    r.rd(0xD);
    r.wr(0xF, 0xFF);
    r.rd(0xC);
    r.run(100);         // a few transitions, far from the 30 that flush
    r.card.onReset();
    check(r.card.hasUnsavedChanges(0), "the burst reached the disk");
}

void testLegacyPhase1Inhibit()
{
    std::printf("G. the legacy gate writes nothing with phase 1 on\n");
    Rig r("legacy", /*woz=*/false);
    check(!r.card.usingBitLss(), "a .dsk without the P6: the legacy gate");
    r.rd(0x9); r.rd(0xA);
    r.rd(0x1);          // phase 0
    r.rd(0x3);          // phase 1: quarter-track 1, still track 0
    check(r.card.getQuarterTrack(0) == 1, "head on quarter-track 1");
    r.rd(0xD);
    r.wr(0xF, 0x96);
    r.run(20000);
    r.rd(0xE);
    check(!r.card.hasUnsavedChanges(0), "phase 1 energised: the write current is off");
}

size_t findMagic(const std::vector<uint8_t>& v)
{
    for (size_t i = 0; i + 4 <= v.size(); ++i)
        if (std::memcmp(v.data() + i, "D2S1", 4) == 0) return i;
    return std::string::npos;
}
void put64(std::vector<uint8_t>& v, size_t o, uint64_t x)
{
    for (int i = 0; i < 8; ++i) v[o + size_t(i)] = uint8_t(x >> (8 * i));
}

void testSessionClocks()
{
    std::printf("H. session clocks\n");
    Rig r("session");
    r.spinUp();
    r.rd(0xB);          // the empty drive 2, motor still on
    r.run(1000);
    std::vector<uint8_t> blob;
    std::string error;
    check(r.card.appendSessionState(blob, error), "captured");
    const size_t k = findMagic(blob);
    check(k != std::string::npos, "runtime found");
    if (k == std::string::npos) return;
    // D2S1 offsets (DiskIICard.h, kSnapFixedBytes): writeMode 15,
    // lssCycle 51, cpuCycleTotal 59, stoppedPosition 83/91; the write
    // window's start at 106 (99 + two capture flags + count + level).
    const auto prepare = [&](const std::vector<uint8_t>& b, DiskIICard::SessionRestore& out) {
        DiskIICard fresh(6);
        fresh.setIwmHost(false);
        std::string err;
        const bool ok = fresh.prepareSessionState(b.data(), b.size(), out, err, true, true);
        if (!ok) std::printf("  refused: %s\n", err.c_str());
        return ok;
    };
    {
        DiskIICard::SessionRestore out;
        check(prepare(blob, out), "the genuine state loads");
    }
    {
        std::vector<uint8_t> b = blob;
        put64(b, k + 51, 0);                       // the sequencer clock...
        put64(b, k + 59, uint64_t{1} << 40);       // ...2^41 cycles behind
        DiskIICard::SessionRestore out;
        const bool ok = prepare(b, out);
        check(ok, "an empty drive's stale clock loads (stepEmptyDrive bounds it)");
        if (ok) {
            DiskIICard card(6);
            card.setIwmHost(false);
            card.applySessionState(std::move(out));
            const auto t0 = std::chrono::steady_clock::now();
            card.deviceSelectRead(0xC);
            card.deviceSelectRead(0xA);            // the loaded drive
            card.advanceCycles(64);
            card.deviceSelectRead(0xC);
            const double s = std::chrono::duration<double>(
                std::chrono::steady_clock::now() - t0).count();
            std::printf("  catch-up took %.3f s\n", s);
            // Unbounded, the 2^41 cycles take hours.
            check(s < 10.0 * pom2test::timeScale(), "the catch-up is a few hundred cycles of work");
            card.setWriteBackEnabled(false);
        }
    }
    {
        std::vector<uint8_t> b = blob;
        put64(b, k + 83, uint64_t(int64_t{-5}));
        DiskIICard::SessionRestore out;
        check(!prepare(b, out), "a negative stopped angle is refused");
    }
    {
        std::vector<uint8_t> b = blob;
        b[k + 15] = 1;                             // Q7 high...
        put64(b, k + 59, uint64_t{1} << 40);
        put64(b, k + 51, uint64_t{1} << 41);
        put64(b, k + 106, 0);                      // ...since cycle 0
        DiskIICard::SessionRestore out;
        check(!prepare(b, out), "a write window open for 2^41 cycles is refused");
    }
}

}  // namespace

int main()
{
    testLongWindow();
    testPureErase();
    testStepSplices();
    testQ7BeforeMotor({});
    const std::string p6 = p6Path();
    if (!p6.empty()) testQ7BeforeMotor(p6);
    else std::printf("D (P6): roms/diskii_p6.rom absent, skipped\n");
    testResetSelectsDrive1();
    testResetCommitsBurst();
    testLegacyPhase1Inhibit();
    testSessionClocks();
    if (failures) {
        std::printf("diskii_write_window: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("diskii_write_window: OK\n");
    return 0;
}
