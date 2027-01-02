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

// The Disk Inspector's head trail and block map (HeadTrail.h,
// DiskInspectorView.h). What this pins:
//
//   1. A trail with no clock records nothing; a step stamps every position
//      it crosses (quarter-tracks on a 5.25" drive, track * 2 + side on a
//      3.5", stride 2); a write is stamped apart from a read pass.
//   2. Fading is in EMULATED time: the level depends on the trail's clock
//      only (a paused machine keeps it), is gone after ~3 s of machine
//      cycles, and a stamp a rewind left in the future is dropped.
//   3. A new medium starts a blank trail (HeadTrail::on, BlockTrail::fit),
//      and the Disk II card clears its own on a media change.
//   4. A 3.5" block maps to its track, side and sector and back, for the
//      400K, 800K and 1.44 MB payloads; the nominal sector arcs tile a turn.
//   5. The block map pools 65 536 blocks into fewer cells without losing one
//      access; a Block512Backing stamps blocks only while observed.
//   6. On a real DiskIICard: a seek with the motor on stamps the tracks it
//      crossed, a Q7 rise stamps a write, a new disk clears the trail.

#include "TestTempPath.h"
#include "Block512Backing.h"
#include "BlockVolumeMap.h"
#include "Disk35Image.h"
#include "DiskIICard.h"
#include "Disk35Mfm.h"
#include "diskinspector/DiskInspectorView.h"
#include "DiskSurface35.h"
#include "HeadTrail.h"
#include "ProDOSDiskFs.h"
#include "Memory.h"
#include "SlotBus.h"
#include "Sony35Drive.h"
#include "Sony35Gcr.h"
#include "Woz35Fixture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace {

int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace dv = pom2::diskview;
using pom2::HeadTrail;
using pom2::TrailClock;

/// A scratch image, removed when it goes out of scope — on every path out of
/// the test. Declare it BEFORE the object that mounts it: that one is then
/// destroyed first, and a medium written back at destruction cannot leave
/// the file behind.
struct TempImage {
    std::filesystem::path path;
    explicit TempImage(std::filesystem::path p) : path(std::move(p)) {}
    TempImage(const TempImage&) = delete;
    TempImage& operator=(const TempImage&) = delete;
    TempImage(TempImage&& o) noexcept : path(std::move(o.path)) { o.path.clear(); }
    ~TempImage()
    {
        std::error_code ec;
        if (!path.empty()) std::filesystem::remove(path, ec);
    }
    std::string string() const { return path.string(); }
};

TempImage tempFile(const std::string& name, std::size_t bytes, int seed)
{
    TempImage image(pom2test::tempDir() / name);
    std::ofstream f(image.path, std::ios::binary | std::ios::trunc);
    std::vector<char> data(bytes);
    for (std::size_t i = 0; i < data.size(); ++i) data[i] = static_cast<char>((i * 131 + seed) & 0xFF);
    f.write(data.data(), static_cast<std::streamsize>(data.size()));
    return image;
}

void trailModel()
{
    uint64_t cycles = 100'000;
    HeadTrail t;
    t.step(0, 8, true, false);
    CHECK(t.read[4] == 0);                       // no clock: nothing recorded

    t.clock = TrailClock::counter(&cycles);
    t.noteAccess(8, 2, false);
    CHECK(t.take(0).accesses.empty());
    t.observe(true);
    t.noteAccess(8, 2, false);
    t.noteAccess(8, 2, false);
    t.noteAccess(8, 2, true);
    CHECK(t.take(0).accesses.size() == 2);
    cycles = 50'000;
    CHECK(t.take(0).accesses.empty());
    cycles = 100'000;
    t.observe(false);
    t.step(0, 8, false, false);
    CHECK(t.read[4] == 0);                       // the disk is not turning: no pass
    t.step(8, 2, true, false);                   // backwards, both ends included
    for (int p = 0; p < HeadTrail::kPositions; ++p)
        CHECK((t.read[p] != 0) == (p >= 2 && p <= 8));
    CHECK(t.write[5] == 0);

    cycles += 50'000;
    t.step(20, 26, true, true, 2);              // a 3.5" step: side 0 only
    CHECK(t.read[22] != 0 && t.write[22] != 0);
    CHECK(t.read[21] == 0 && t.read[23] == 0);
    CHECK(t.read[22] > t.read[4]);              // later stamp

    // Fading in emulated cycles; the clock standing still is a pause.
    auto v = t.take(0);
    CHECK(dv::trailLevel(v.read[22], v.now) > 0.99f);
    const float before = dv::trailLevel(v.read[4], v.now);
    CHECK(before > 0.9f);
    CHECK(dv::trailLevel(t.take(0).read[4], t.take(0).now) == before);   // paused
    cycles += 1'530'000;                        // ~1.5 s
    v = t.take(0);
    const float half = dv::trailLevel(v.read[22], v.now);
    CHECK(half > 0.4f && half < 0.75f);
    cycles += 1'600'000;                        // past ~3 s
    v = t.take(0);
    CHECK(dv::trailLevel(v.read[22], v.now) == 0.0f);
    CHECK(dv::trailLevel(0, v.now) == 0.0f);

    // A rewind: the clock goes back, the stamps after it are dropped.
    cycles = 120'000;
    t.stamp(30, true, true);
    cycles = 110'000;
    v = t.take(0);
    CHECK(v.read[30] == 0 && v.write[30] == 0 && t.read[30] == 0);
    CHECK(v.read[4] != 0);                       // before the rewind point: kept

    // Another medium: a blank trail.
    t.on(7).stamp(40, true, false);
    CHECK(t.read[40] != 0 && t.read[4] == 0);
    v = t.take(8);
    CHECK(v.read[40] == 0);
}

void geometry35()
{
    // 800K: 12 sectors a side on tracks 0-15, sides interleaved per track.
    auto p = pom2::placeOf35(0, 1600);
    CHECK(p.track == 0 && p.side == 0 && p.sector == 0);
    p = pom2::placeOf35(12, 1600);
    CHECK(p.track == 0 && p.side == 1 && p.sector == 0);
    p = pom2::placeOf35(24, 1600);
    CHECK(p.track == 1 && p.side == 0 && p.sector == 0);
    p = pom2::placeOf35(1599, 1600);
    CHECK(p.track == 79 && p.side == 1 && p.sector == 7);
    CHECK(pom2::placeOf35(1600, 1600).track < 0);
    // 400K: one side.
    p = pom2::placeOf35(12, 800);
    CHECK(p.track == 1 && p.side == 0 && p.sector == 0);
    p = pom2::placeOf35(799, 800);
    CHECK(p.track == 79 && p.side == 0 && p.sector == 7);
    // 1.44 MB: 18 a side.
    p = pom2::placeOf35(18, 2880);
    CHECK(p.track == 0 && p.side == 1 && p.sector == 0);
    p = pom2::placeOf35(37, 2880);
    CHECK(p.track == 1 && p.side == 0 && p.sector == 1);
    for (uint32_t count : {800u, 1600u, 2880u}) {
        bool inverse = true;
        for (uint32_t b = 0; b < count && inverse; ++b) {
            const auto q = pom2::placeOf35(b, count);
            inverse = pom2::blockOf35(q.track, q.side, q.sector, count) == static_cast<int>(b);
        }
        CHECK(inverse);                                   // blockOf35 inverts placeOf35
    }
    CHECK(pom2::blockOf35(0, 1, 0, 800) == -1);          // no side 1 on a 400K disk

    // The nominal arcs tile a turn without overlap, and the data field of a
    // sector reads back as that sector.
    for (uint32_t count : {800u, 1600u, 2880u})
        for (int il : {2, 4})
        for (int track : {0, 17, 40, 79}) {
            const int n = dv::sectorsOnTrack35(track, count);
            float covered = 0;
            for (int s = 0; s < n; ++s) {
                const auto arc = dv::sectorArc35(track, s, count, il);
                CHECK(arc.start >= 0 && arc.start + arc.length <= 1.0001f);
                covered += arc.length;
                const auto spot = dv::spotAt35(track, arc.start + arc.length * 0.6f, count, il);
                CHECK(spot.field == dv::Field35::Data && spot.sector == s);
            }
            CHECK(covered <= 1.0001f && covered > 0.9f);
        }
    CHECK(dv::sectorsOnTrack35(0, 1600) == 12 && dv::sectorsOnTrack35(79, 1600) == 8);

    // The physical order around a track, as Apple's formatters lay it down
    // (UniDisk 3.5 ROM $E3F0, //c Plus ROM $E54F; Tech Note UniDisk 3.5 #4:
    // 4:1 on an Apple II disk, 2:1 on a Mac one).
    const auto order = [](int n, int interleave) {
        std::vector<int> v;
        for (int slot = 0; slot < n; ++slot) v.push_back(pom2::sony35::sectorInSlot(slot, n, interleave));
        return v;
    };
    CHECK(order(12, 4) == (std::vector<int>{0, 3, 6, 9, 1, 4, 7, 10, 2, 5, 8, 11}));
    CHECK(order(11, 4) == (std::vector<int>{0, 3, 6, 9, 1, 4, 7, 10, 2, 5, 8}));
    CHECK(order(12, 2) == (std::vector<int>{0, 6, 1, 7, 2, 8, 3, 9, 4, 10, 5, 11}));
    CHECK(order(11, 2) == (std::vector<int>{0, 6, 1, 7, 2, 8, 3, 9, 4, 10, 5}));
    // The 1.44 MB format of the Apple II 3.5 Disk Controller (341-0438-A,
    // $F262 at 2:1): sector numbers 1 10 2 11 … 9 18 after the index.
    CHECK(order(18, 2) == (std::vector<int>{0, 9, 1, 10, 2, 11, 3, 12, 4, 13, 5, 14, 6, 15, 7, 16, 8, 17}));
    for (int n = 8; n <= 18; ++n)
        for (int il : {1, 2, 4}) {
            auto v = order(n, il);
            std::sort(v.begin(), v.end());
            bool permutation = true;
            for (int i = 0; i < n; ++i) permutation = permutation && v[static_cast<std::size_t>(i)] == i;
            CHECK(permutation);                           // every sector once
        }
    CHECK(pom2::sony35::sectorInSlot(12, 12, 4) == -1 && pom2::sony35::slotOfSector(1, 12, 4) == 4);
    for (int n = 8; n <= 18; ++n)
        for (int s = 0; s < n; ++s)
            CHECK(pom2::sony35::sectorInSlot(pom2::sony35::slotOfSector(s, n, 4), n, 4) == s);
    // The nominal layout puts logical 1 where the order says: slot 4 at 4:1,
    // slot 2 at 2:1 (track 0, 12 sectors).
    CHECK(dv::spotAt35(0, dv::sectorArc35(0, 1, 1600, 4).start + 0.01f, 1600, 4).sector == 1);
    CHECK(dv::sectorArc35(0, 1, 1600, 4).start > dv::sectorArc35(0, 3, 1600, 4).start);
    CHECK(dv::sectorArc35(0, 1, 1600, 2).start < dv::sectorArc35(0, 3, 1600, 2).start);
    // ECMA-125 § 10: 146 bytes of index gap, then 675 a sector (22 + 22 +
    // 530 + 101), of 12 500 a turn — sector 1 (logical 0) right after it.
    const auto mfm0 = dv::sectorArc35(0, 0, 2880, 2);
    CHECK(std::abs(mfm0.start - 146.0f / 12500.0f) < 1e-6f && std::abs(mfm0.length - 675.0f / 12500.0f) < 1e-6f);
    CHECK(dv::spotAt35(0, (146.0f + 13.0f) / 12500.0f, 2880, 2).field == dv::Field35::Address);
    CHECK(dv::spotAt35(0, (146.0f + 30.0f) / 12500.0f, 2880, 2).field == dv::Field35::Gap);
    CHECK(dv::spotAt35(0, (146.0f + 300.0f) / 12500.0f, 2880, 2).field == dv::Field35::Data);
    CHECK(dv::spotAt35(0, (146.0f + 620.0f) / 12500.0f, 2880, 2).field == dv::Field35::Gap);
    CHECK(dv::spotAt35(0, (146.0f + 675.0f + 300.0f) / 12500.0f, 2880, 2).sector == 9);
    CHECK(dv::spotAt35(0, (146.0f + 18 * 675.0f + 100.0f) / 12500.0f, 2880, 2).sector == -1);   // track gap
    // A block served by a unit with no head: the derived head.
    uint64_t cycles = 10'000;
    HeadTrail t{TrailClock::counter(&cycles)};
    t.block(13, 1600, false);                             // track 0, side 1, sector 1
    CHECK(t.lastPos == 1 && t.lastSector == 1 && t.read[1] != 0 && t.write[1] == 0);
    t.block(25, 1600, true);                              // track 1, side 0, sector 1
    CHECK(t.lastPos == 2 && t.write[2] != 0 && t.read[2] == 0);

    // The rings and the radius under the mouse agree.
    for (int slots : {80, 160})
        for (int s = 0; s < slots; s += 7)
            CHECK(dv::slotAtRadius(dv::ringRadius(s, slots), slots) == s);
    CHECK(dv::slotAtRadius(0.1f, 80) == -1);
}

void blockMap()
{
    CHECK(dv::blockMapColumns(280) == 32);
    CHECK(dv::blockMapColumns(1600) == 64);
    CHECK(dv::blockMapColumns(65536) == 256);
    const uint32_t n = 65536;
    std::vector<uint32_t> read(n, 0), write(n, 0);
    const uint32_t now = 50'000;
    read[12345] = now;                                    // one fresh read
    write[777] = now - 10;                                // one fresh write
    read[40000] = now - pom2::kTrailHorizon - 1;          // faded away
    std::vector<dv::BlockCell> cells;
    dv::poolBlocks(read, write, dv::TrailTime::at(now), 256, 64, 64, cells);
    CHECK(cells.size() == 64u * 64u);
    int lit = 0, written = 0;
    for (const auto& c : cells) {
        CHECK(c.used);
        lit += c.read > 0;
        written += c.write > 0;
    }
    CHECK(lit == 1 && written == 1);                      // pooled, not averaged away
    const auto& hot = cells[static_cast<std::size_t>((12345 / 256) * 64 / 256) * 64 + (12345 % 256) * 64 / 256];
    CHECK(hot.read == 255);
    // A volume that does not fill its last row: those cells are not used.
    std::vector<uint32_t> small(280, 0);
    dv::poolBlocks(small, small, dv::TrailTime::at(now), 32, 32, 9, cells);
    CHECK(cells.size() == 32u * 9u && cells[8 * 32 + 23].used && !cells[8 * 32 + 24].used);
    // What a block holds shows through until an access lights it.
    const dv::Rgb under{90, 100, 60}, blue{40, 136, 255}, red{255, 56, 48};
    CHECK(dv::blockColour(cells[0], under, blue, red) == 0xFF3C645Au);
    dv::BlockCell lit1;
    lit1.read = 255;
    const auto hotRead = dv::blockColour(lit1, under, blue, red);
    CHECK(((hotRead >> 16) & 0xFF) > 200 && (hotRead & 0xFF) < 80);   // blue, whatever is under it
}

// What a hard disk's blocks hold (BlockVolumeMap.h): a ProDOS volume built by
// the library, scanned the way the window scans it.
void volumeMap()
{
    using U = dv::BlockUse;
    std::string error;
    pom2::prodosfs::ProDOSDisk disk;
    CHECK(disk.open(pom2::prodosfs::ProDOSDisk::format(4096 * 2 + 10, "HD", error), error));
    CHECK(disk.makeDirectory("SUB", error));
    std::vector<uint8_t> code(40 * 512);
    for (std::size_t i = 0; i < code.size(); ++i) code[i] = static_cast<uint8_t>(i * 7);
    CHECK(disk.writeFile("SUB/PROG", 0xFF, 0x2000, code, error));
    CHECK(disk.writeFile("NOTE", 0x04, 0, std::vector<uint8_t>(100, 'A'), error));
    CHECK(disk.writeFile("PIC", 0x06, 0x2000, std::vector<uint8_t>(8192, 0x55), error));
    CHECK(disk.writeFile("BIG", 0xD6, 0, std::vector<uint8_t>(300 * 512, 0x11), error));   // a tree
    std::vector<uint8_t> image = disk.image();
    const auto n = static_cast<uint32_t>(image.size() / 512);
    int peeks = 0;
    const dv::BlockVolumeScan::Peek peek = [&](uint32_t b) {
        ++peeks;
        return b < image.size() / 512 ? &image[std::size_t{b} * 512] : nullptr;
    };
    dv::BlockVolumeScan scan;
    const auto finish = [&](uint64_t media, uint32_t blocks, uint64_t writes) {
        for (int i = 0; i < 400; ++i) {
            scan.advance(media, blocks, writes, peek);
            scan.digest();
            if (scan.finished() && !scan.scanning()) return i + 1;
        }
        return -1;
    };
    scan.advance(7, n, 0, peek);
    CHECK(peeks < 3000);                                  // a step is bounded: the machine lock is held
    CHECK(scan.digest() && !scan.finished() && scan.map().variety[5] != 0);   // shown as it is built
    CHECK(finish(7, n, 0) > 1);
    const auto& m = scan.map();
    CHECK(m.prodos && m.totalBlocks == n && m.path(0) == "/HD");
    CHECK(m.use[0] == U::Boot && m.use[2] == U::Directory && m.use[6] == U::Bitmap && m.use[8] == U::Bitmap);
    const auto count = [&](U u) { return m.counts[static_cast<std::size_t>(u)]; };
    CHECK(count(U::Bitmap) == 3 && count(U::Directory) == 5);
    CHECK(count(U::Program) == 40 && count(U::Text) == 1 && count(U::Picture) == 16 && count(U::Data) == 300);
    CHECK(count(U::Index) == 1 + 1 + 3);                  // two saplings; a tree's master and two indexes
    CHECK(count(U::Unowned) == 0 && count(U::Unknown) == 0);
    CHECK(count(U::Free) == disk.freeBlocks());
    for (uint32_t b = 0; b < n; ++b)
        if (m.use[b] == U::Program) {
            CHECK(m.path(m.owner[b]) == "/HD/SUB/PROG" && m.variety[b] == 255);
            CHECK(std::equal(code.begin() + m.ordinal[b] * 512, code.begin() + (m.ordinal[b] + 1) * 512,
                             &image[std::size_t{b} * 512]));
        }
    // The picture: a hard disk nobody read shows its structure, free space included.
    std::vector<dv::Rgb> base;
    dv::poolVolume(m, 128, 128, 65, true, base);
    const auto at = [&](U u) {
        const auto b = static_cast<std::size_t>(std::find(m.use.begin(), m.use.end(), u) - m.use.begin());
        return std::array<int, 3>{base[b].r, base[b].g, base[b].b};
    };
    const U kinds[] = {U::Boot, U::Directory, U::Bitmap, U::Index, U::Program, U::Picture, U::Free};
    for (const U a : kinds)
        for (const U b : kinds) CHECK(a == b || at(a) != at(b));
    // Nothing written: no new scan. A write: one, the finished map on show.
    const auto generation = scan.generation();
    for (int i = 0; i < 200; ++i) { scan.advance(7, n, 0, peek); CHECK(!scan.digest()); }
    CHECK(disk.removeFile("NOTE", error));
    image = disk.image();
    scan.advance(7, n, 1, peek);
    scan.digest();
    CHECK(scan.finished() && scan.generation() == generation);
    CHECK(finish(7, n, 1) >= 1 && scan.map().counts[static_cast<std::size_t>(U::Text)] == 0);
    CHECK(scan.generation() > generation);
    // Another medium: a fresh start. No ProDOS volume: contents only.
    std::fill(image.begin(), image.end(), uint8_t{0});
    image[512 * 100] = 9;
    CHECK(finish(8, n, 0) > 0 && !scan.map().prodos);
    CHECK(scan.map().variety[99] == 1 && scan.map().variety[100] == 2);
    // Hostile: random bytes behind a valid header — every pointer anywhere,
    // chains that loop. The scan ends, inside the image (the sanitizer runs).
    uint32_t seed = 12345;
    for (uint64_t round = 0; round < 16; ++round) {
        image = disk.image();
        for (std::size_t i = 512 * 2; i < 512 * 400; ++i) {
            seed = seed * 1103515245u + 12345u;
            if (i < 512 * 2 + 4 + 0x27 ? false : (seed >> 24) < 200) image[i] = static_cast<uint8_t>(seed >> 16);
        }
        if (round % 2) image.resize(512 * 500);           // and truncated
        image[512 * 2 + 4 + 0x23] = static_cast<uint8_t>(seed >> 8);   // the bit map's pointer
        image[512 * 2 + 4 + 0x24] = static_cast<uint8_t>(seed >> 16);
        CHECK(finish(100 + round, static_cast<uint32_t>(image.size() / 512), 0) > 0);
        for (std::size_t o = 0; o < scan.map().owners.size(); ++o) (void)scan.map().path(static_cast<int32_t>(o));
    }
}

// The window's time: the disk turbo's frames count at the machine's normal
// rate, so a mark made during a burst lasts ~3 s on screen.
void trailTime()
{
    dv::TrailTime t;
    t.advance(1000);
    t.advance(1080);                                      // a normal frame: 80 stamps
    CHECK(t.age(1000) == 80);
    t.advance(5080, 80.0 / 4000.0);                       // a turbo frame: 4000 stamps count 80
    CHECK(t.age(1080) == 80 && t.age(1000) == 160);
    CHECK(t.age(3080) == 40);                             // part of a turbo frame: in proportion
    for (int i = 0; i < 20; ++i) t.advance(t.now() + 4000, 80.0 / 4000.0);   // 20 s of machine time
    CHECK(t.level(5080) > 0.5f);                          // ~0.4 s shown: still bright
    CHECK(dv::trailLevel(5080, t.now()) == 0.0f);         // by machine time alone, long gone
    const float before = t.level(5080);
    t.advance(t.now());                                   // paused: nothing moves
    CHECK(t.level(5080) == before);
    t.advance(2000);                                      // a rewind
    CHECK(t.age(2500) == dv::kNeverAccessed && t.age(1500) == 500);
    // Bounded: a paused machine drawn for 100 000 frames (half an hour at
    // 60 Hz) must not keep a knot a frame — the drop counts shown time only.
    dv::TrailTime held;
    held.advance(7000);
    for (int i = 0; i < 100'000; ++i) held.advance(7000);
    CHECK(held.knotCount() == 1);
    for (int i = 0; i < 100'000; ++i) held.advance(held.now() + 66);   // running: one segment
    CHECK(held.knotCount() <= 3 && held.age(held.now() - 660) == 660);
    for (int i = 0; i < 10'000; ++i)                      // turbo on and off every frame
        held.advance(held.now() + 4000, i % 2 ? 1.0 : 80.0 / 4000.0);
    CHECK(held.knotCount() < 512);                        // two of the longest fades' worth
    // The shown time runs ahead of the clock after a rewind and may pass
    // 2^32: shownNow wraps like a stamp (a double above UINT32_MAX does not
    // convert to uint32_t).
    dv::TrailTime wrap;
    wrap.advance(0xFFFFFF00u);
    wrap.advance(0xFFFFFFF0u);
    wrap.advance(100);                                    // the clock went back (or wrapped)
    wrap.advance(1000);
    CHECK(wrap.shownNow() == 884u);                       // 0xFFFFFFF0 + 900, modulo 2^32
    // The Fade slider: how long a mark takes to fade, not when it was made.
    dv::TrailTime faded = dv::TrailTime::at(1'000'000);
    const uint32_t fiveSeconds = 5u * 1020000u / 256u;
    CHECK(faded.level(1'000'000 - fiveSeconds) == 0.0f);  // 3 s by default
    faded.setFadeSeconds(10.0);
    CHECK(faded.level(1'000'000 - fiveSeconds) > 0.5f && faded.age(1'000'000 - fiveSeconds) == fiveSeconds);
    faded.setFadeSeconds(1.0);
    CHECK(faded.level(1'000'000 - fiveSeconds / 4) == 0.0f);
    CHECK(dv::clampFade(0.0f) == dv::kMinFadeSeconds && dv::clampFade(1e9f) == dv::kMaxFadeSeconds);
    CHECK(dv::clampFade(std::nanf("")) == dv::kDefaultFadeSeconds);
    // A slider pulled up finds the turbo frames it needs: 10 s after a burst
    // under the turbo, the burst's mark is 10 s old, not minutes.
    dv::TrailTime burst;
    burst.advance(1000);
    for (int i = 0; i < 20; ++i) burst.advance(burst.now() + 4000, 80.0 / 4000.0);
    const uint32_t mark = burst.now() - 40'000;           // 10 turbo frames back
    for (int i = 0; i < 600; ++i) burst.advance(burst.now() + 66);
    CHECK(burst.age(mark) == 600u * 66u + 800u);
    std::vector<uint32_t> r(32, 0), w(32, 0);
    r[3] = 1;                                             // read long ago
    std::vector<dv::BlockCell> cells;
    dv::poolBlocks(r, w, dv::TrailTime::at(1'000'000), 16, 16, 2, cells, 0.16f);
    CHECK(cells[3].read == 41 && cells[4].read == 0);     // touched: a faint tint stays
}

// "Drive in use": the shown device follows the device accessed, without
// flapping between two used in turn.
void followRule()
{
    using dv::Activity;
    constexpr uint32_t never = dv::kNeverAccessed;
    dv::Follow f;
    uint32_t now = 1000;
    CHECK(dv::follow(f, {{1, never}, {2, never}}, now) == -1);   // nothing read yet
    CHECK(dv::follow(f, {{1, never}, {2, 0}}, ++now) == 2);      // the boot device, at once
    CHECK(dv::follow(f, {{1, never}, {2, 5000}}, now += 5000) == 2);  // idle: it stays
    // Device 1 becomes the busy one: held until it has been for ~0.25 s.
    const uint32_t start = now;
    int shown = 2;
    while (now - start < dv::kHoldStamps - 10) shown = dv::follow(f, {{1, 0}, {2, 40}}, now += 20);
    CHECK(shown == 2);
    while (now - start < dv::kHoldStamps + 40) shown = dv::follow(f, {{1, 0}, {2, 40}}, now += 20);
    CHECK(shown == 1);
    // A copy between 1 and 2: the busiest flips every frame, both stay busy —
    // the pane does not flap.
    for (int i = 0; i < 400; ++i) {
        const bool one = i % 2 == 0;
        shown = dv::follow(f, {{1, one ? 0u : 30u}, {2, one ? 30u : 0u}}, now += 20);
        CHECK(shown == 1);
    }
    // The shown device goes quiet while two others take turns: after ~1 s of
    // quiet it lets go, though neither other was busiest for 0.25 s straight.
    uint32_t quiet = 0;
    for (int i = 0; i < 400 && shown == 1; ++i) {
        quiet += 20;
        const bool two = i % 2 == 0;
        shown = dv::follow(f, {{1, quiet}, {2, two ? 0u : 30u}, {3, two ? 30u : 0u}}, now += 20);
    }
    CHECK(shown == 2 || shown == 3);
    CHECK(quiet >= dv::kQuietStamps);
    // A short read on another device, then silence: once it has stayed the
    // device accessed last for the hold, the pane moves there.
    {
        dv::Follow h;
        uint32_t clock = 50'000;
        CHECK(dv::follow(h, {{1, 0}, {2, never}}, clock) == 1);
        uint32_t idle1 = 0, idle2 = 0;
        CHECK(dv::follow(h, {{1, idle1 += 100}, {2, idle2}}, clock += 100) == 1);   // 2 read once
        int s = 1;
        while (s == 1 && idle2 < dv::kHoldStamps + 200)
            s = dv::follow(h, {{1, idle1 += 60}, {2, idle2 += 60}}, clock += 60);
        CHECK(s == 2 && idle2 >= dv::kHoldStamps);
    }
    // A device gone from the inventory is let go; the next busy one is taken.
    CHECK(dv::follow(f, {{1, never}}, now += 20) == -1);
    CHECK(dv::follow(f, {{1, 0}}, now += 20) == 1);
    // A rewind (the clock going back) restarts the hold, it does not switch.
    dv::Follow g;
    CHECK(dv::follow(g, {{1, 0}, {2, never}}, 10000) == 1);
    CHECK(dv::follow(g, {{1, 900}, {2, 0}}, 10010) == 1);
    CHECK(dv::follow(g, {{1, 900}, {2, 0}}, 500) == 1);
}

void blockBacking()
{
    const auto a = tempFile("pom2_head_trail_a.po", 280 * 512, 1);
    const auto b = tempFile("pom2_head_trail_b.po", 280 * 512, 2);
    pom2::Block512Backing backing;
    CHECK(backing.loadImage(a.string()));
    uint8_t buf[512];
    pom2::BlockTrail::View v;
    CHECK(backing.readBlock(5, buf));
    backing.takeBlockTrail(v);
    CHECK(v.read.empty() && !backing.blocksObserved());   // not observed: nothing kept

    uint64_t cycles = 1'000'000;
    backing.observeBlocks(TrailClock::counter(&cycles));
    backing.takeBlockTrail(v);
    CHECK(v.read.size() == 280 && v.read[5] == 0);
    CHECK(backing.readBlock(5, buf));
    (void)backing.readByte(7 * 512 + 3);                  // the HDV card's byte port
    backing.takeBlockTrail(v);
    CHECK(v.read[5] != 0 && v.read[7] != 0 && v.write[5] == 0 && v.last == 7);

    CHECK(backing.loadImage(b.string()));                 // a new medium: blank
    backing.takeBlockTrail(v);
    CHECK(v.read.size() == 280 && v.read[5] == 0);

    backing.stopObservingBlocks();
    CHECK(!backing.blocksObserved());
    CHECK(backing.readBlock(5, buf));

    // An eject drops the map: an empty backing leaves the window's inventory,
    // so the window cannot let it go, and the next medium in the bay would be
    // recorded with the window closed.
    backing.observeBlocks(TrailClock::counter(&cycles));
    backing.eject();
    CHECK(!backing.blocksObserved());
    CHECK(backing.loadImage(a.string()));
    CHECK(!backing.blocksObserved());
    backing.eject();
}

void disk35Image()
{
    const auto path = tempFile("pom2_head_trail_35a.po", 1600 * 512, 3);
    const auto other = tempFile("pom2_head_trail_35b.po", 1600 * 512, 6);
    pom2::Disk35Image image;
    CHECK(image.loadFile(path.string()));
    uint64_t cycles = 5'000;
    image.headTrail().clock = TrailClock::counter(&cycles);
    uint8_t buf[512];
    CHECK(image.readBlock(12, buf));                      // track 0, side 1, sector 0
    auto v = image.headTrail().take(image.mountId());
    CHECK(v.read[1] != 0 && v.lastPos == 1 && v.lastSector == 0);
    const auto stampBefore = image.headTrail().read;
    CHECK(image.gcrFormat().interleave == 4);             // no Mac signature: Apple II
    CHECK(image.headTrail().read == stampBefore);          // asking stamps nothing
    CHECK(image.loadFile(other.string()));                // another disk: a new medium
    v = image.headTrail().take(image.mountId());
    CHECK(v.read[1] == 0 && v.lastPos == -1);
    image.eject();
}

// The one decision the Sony drive's encoder and the nominal picture share
// (sony35::formatFor; sources in Sony35Gcr.h).
void gcrFormatDecision()
{
    using pom2::sony35::formatFor;
    uint8_t prodos[512] = {};
    prodos[4] = 0xF5;                                     // a ProDOS volume header
    uint8_t hfs[512] = {0x42, 0x44};                      // "BD": an HFS MDB
    uint8_t mfs[512] = {0xD2, 0xD7};                      // an MFS MDB
    auto is = [](pom2::sony35::GcrFormat f, int il, uint8_t fmt) { return f.interleave == il && f.formatByte == fmt; };
    CHECK(is(formatFor(1600, nullptr, prodos), 4, 0x24));          // Apple II 800K
    CHECK(is(formatFor(1600, nullptr, nullptr), 4, 0x24));         // nothing Mac about it
    CHECK(is(formatFor(1600, nullptr, hfs), 2, 0x22));             // Macintosh 800K
    CHECK(is(formatFor(1600, nullptr, mfs), 2, 0x22));
    CHECK(is(formatFor(800, nullptr, prodos), 2, 0x02));           // 400K: the Mac's single-sided disk
    CHECK(is(formatFor(800, nullptr, mfs), 2, 0x02));
    // 1.44 MB: the Apple II 3.5 Disk Controller's ProDOS default is 2:1; a
    // FAT boot sector or a Mac volume, 1:1.
    uint8_t fat[512] = {};
    fat[11] = 0x00; fat[12] = 0x02; fat[510] = 0x55; fat[511] = 0xAA;
    CHECK(is(formatFor(2880, nullptr, prodos), 2, 0x00));
    CHECK(is(formatFor(2880, fat, prodos), 1, 0x00));
    CHECK(is(formatFor(2880, nullptr, hfs), 1, 0x00));
    // DiskCopy 4.2's own byte (File Type Note $E0/$0005): $24 is an Apple II
    // 800K disk even on an HFS volume (a IIgs formatted it); $12 a 400K one;
    // $22 is used "even for some" Apple II disks, so the volume decides.
    CHECK(is(formatFor(1600, nullptr, hfs, 0x24), 4, 0x24));
    CHECK(is(formatFor(800, nullptr, nullptr, 0x12), 2, 0x02));
    CHECK(is(formatFor(1600, nullptr, prodos, 0x22), 4, 0x24));
    CHECK(is(formatFor(1600, nullptr, hfs, 0x22), 2, 0x22));
}

void surface35()
{
    using dv::Field35;
    std::vector<uint8_t> blocks(1600 * 512);
    for (std::size_t i = 0; i < blocks.size(); ++i) blocks[i] = static_cast<uint8_t>(i * 2654435761u >> 13);

    // The cells of a block image decode back to its blocks, and their fields
    // are found where the nominal layout says.
    const pom2::sony35::GcrFormat format{4, 0x24};
    std::vector<uint8_t> cells;
    for (int track : {0, 17, 40, 63, 79})
        for (int head : {0, 1}) {
            pom2::Sony35Drive::synthesiseTrack(track, head, format, blocks, cells);
            const int n = pom2::sony35::sectorsForTrack(track);
            int good = 0;
            pom2::sony35::decodeSectors(pom2::sony35::nibblesFromCells(cells), track,
                [&](int t, int h, int s, const uint8_t* data) {
                    good += h == head && std::memcmp(data, &blocks[static_cast<std::size_t>(
                        pom2::blockOf35(t, h, s, 1600)) * 512], 512) == 0;
                });
            CHECK(good == n);
            const auto spans = pom2::sony35::locateSectors(cells);
            CHECK(static_cast<int>(spans.size()) == n);
            for (const auto& s : spans) {
                const auto arc = dv::sectorArc35(track, s.sector, 1600, 4);
                const auto start = static_cast<std::size_t>(arc.start * static_cast<float>(cells.size()) + 0.5f);
                CHECK(s.track == track && s.head == head && s.end > s.data && s.data > s.address);
                CHECK(std::llabs(static_cast<long long>(s.address) - static_cast<long long>(start + 248)) <= 16);
                CHECK(std::llabs(static_cast<long long>(s.end) - static_cast<long long>(start + 6096)) <= 24);
            }
            // Turned: the same sectors, moved — one of them across cell 0.
            std::vector<uint8_t> turned = cells;
            std::rotate(turned.begin(), turned.begin() + 5000, turned.end());
            CHECK(static_cast<int>(pom2::sony35::locateSectors(turned).size()) == n);
        }
    CHECK(pom2::sony35::locateSectors(std::vector<uint8_t>(70000, 0)).empty());
    CHECK(pom2::sony35::locateSectors(std::vector<uint8_t>(70000, 1)).empty());
    pom2::Sony35Drive::synthesiseTrack(0, 1, {2, 0x02}, std::vector<uint8_t>(800 * 512), cells);
    CHECK(cells.empty());                                 // a 400K disk has no side 1

    // 1.44 MB: 18 sectors whose CRCs check, each with its block's bytes.
    std::vector<uint8_t> hd(2880 * 512);
    for (std::size_t i = 0; i < hd.size(); ++i) hd[i] = static_cast<uint8_t>(i * 2654435761u >> 11);
    cells = dv::mfmTrackCells(41, 1, 2, hd);
    CHECK(cells.size() == 12500u * 16u);
    int sectors = 0;
    pom2::mfm35::decodeMfmTrack(cells, 41, 1, [&](int s, const uint8_t* data, std::size_t at) {
        ++sectors;
        CHECK(std::memcmp(data, &hd[static_cast<std::size_t>(pom2::blockOf35(41, 1, s - 1, 2880)) * 512], 512) == 0);
        const auto spot = dv::spotAt35(41, (static_cast<float>(at) + 4000.f) / 200000.f, 2880, 2);
        CHECK(spot.field == Field35::Data && spot.sector == s - 1);
    });
    CHECK(sectors == 18);

    // The window's scan of a mounted block image: a bounded step, no stamp.
    const auto path = tempFile("pom2_head_trail_surface.po", 1600 * 512, 5);
    pom2::Disk35Image image;
    CHECK(image.loadFile(path.string()));
    image.setWriteBackEnabled(true);
    uint64_t cycles = 5'000;
    image.headTrail().clock = TrailClock::counter(&cycles);
    dv::Surface35Scan scan;
    const auto finish = [&](const pom2::Disk35Image& img) {
        for (int i = 1; i < 200; ++i) {
            scan.advance(img);
            scan.digest();
            if (scan.finished()) return i;
        }
        return -1;
    };
    CHECK(finish(image) == 20);                           // 160 track-sides, 8 a call
    const auto& s = scan.surface();
    CHECK(s.nominal && s.sides == 2 && s.full == 50 && s.slices[1].size() == 80u * 1024u);
    for (int side : {0, 1}) {
        std::vector<int> seen(1600, 0);
        for (const auto& slice : s.slices[static_cast<std::size_t>(side)])
            if (slice.field == Field35::Data) ++seen[static_cast<std::size_t>(slice.block)];
        for (uint32_t b = 0; b < 1600; ++b) CHECK((seen[b] > 0) == (pom2::placeOf35(b, 1600).side == side));
    }
    CHECK(image.headTrail().lastPos == -1 && !image.hasUnsavedChanges());
    // The flux is the data's: a block written changes its arc, once the
    // writes stop — and nothing is scanned again before that.
    const auto before = s.counts[0];
    const auto generation = scan.generation();
    for (int i = 0; i < 200; ++i) { scan.advance(image); CHECK(!scan.digest()); }
    uint8_t buf[512];
    std::memset(buf, 0xFF, sizeof buf);
    CHECK(image.writeBlock(0, buf));
    for (int i = 0; i < dv::Surface35Scan::kQuietCalls; ++i) { scan.advance(image); CHECK(!scan.digest()); }
    for (int i = 0; i < 40; ++i) { scan.advance(image); scan.digest(); }
    CHECK(scan.generation() == generation + 1 && scan.surface().counts[0] != before);
    // Contents and flux are two pictures of the same disc.
    dv::BlockVolumeScan volume;
    for (int i = 0; i < 20 && !volume.finished(); ++i) {
        volume.advance(image.mountId(), image.blockCount(), image.contentSerial(),
                       [&](uint32_t b) { return image.peekBlock(b); });
        volume.digest();
    }
    const auto flux = dv::rasterFlux35(scan.surface(), 0, 256, true);
    const auto contents = dv::rasterContents35(scan.surface(), 0, volume.map(), 256, true);
    CHECK(flux.size() == 256u * 256u * 4u && contents.size() == flux.size() && flux != contents);
    CHECK(flux[3] == 0 && flux[(20 * 256 + 100) * 4 + 3] == 255);   // clear off the disc
    image.discardDirty();
    image.eject();
    scan.advance(image);
    CHECK(!scan.finished() && scan.surface().sides == 0);

    // A capture: its sectors where they ARE, from the tests' own encoder; a
    // track it has not stays a gap.
    std::vector<std::vector<uint8_t>> tracks(160);
    std::vector<uint8_t> payload(12 * 512, 0x5A);
    tracks[0] = pom2::test::encodeTrack(0, 0, payload.data());
    std::rotate(tracks[0].begin(), tracks[0].begin() + 9000, tracks[0].end());
    const auto woz = pom2::test::writeTemp("pom2_head_trail_surface.woz", pom2::test::buildWoz(tracks));
    TempImage wozFile(woz);
    pom2::Disk35Image capture;
    CHECK(capture.loadFile(wozFile.string()));
    CHECK(finish(capture) > 0);
    const auto& w = scan.surface();
    CHECK(!w.nominal);
    const auto field = [&](int track, int bin) {
        return w.slices[0][static_cast<std::size_t>(track * 1024 + bin)];
    };
    std::vector<int> bins(12, 0);
    for (int b = 0; b < 1024; ++b)
        if (field(0, b).field == Field35::Data) ++bins[static_cast<std::size_t>(field(0, b).block)];
    for (const int n : bins) CHECK(n > 70 && n < 82);     // 5688 of 76 950 cells: 75 slices
    const auto spans = pom2::sony35::locateSectors(tracks[0]);
    CHECK(spans.size() == 12u);
    for (const auto& span : spans) {
        const auto mid = static_cast<int>((span.data + span.end) / 2 * 1024 / tracks[0].size()) % 1024;
        CHECK(field(0, mid).block == span.sector && field(0, mid).field == Field35::Data);
    }
    for (int b = 0; b < 1024; ++b) CHECK(field(5, b).block == -1);
    // A flux write leaves its track to decode: the peek follows, a bounded
    // number of tracks at a time.
    capture.setWriteBackEnabled(true);
    const int64_t tick[] = {500};
    const auto period = capture.trackPeriod125ns(0, 0);
    CHECK(capture.writeFlux125ns(0, 0, 0, static_cast<int64_t>(period), tick, 1, period));
    CHECK(capture.peekBlock(0)[0] == 0x5A && !capture.refreshDecoded(0));
    CHECK(capture.refreshDecoded(2) && capture.peekBlock(0)[0] == 0);
    capture.discardDirty();
}

void diskIICard()
{
    const auto a = tempFile("pom2_head_trail_a.dsk", 143'360, 4);
    const auto b = tempFile("pom2_head_trail_b.dsk", 143'360, 5);
    Memory mem;
    auto owned = std::make_unique<DiskIICard>();
    DiskIICard* card = owned.get();
    card->setIwmHost(false);                              // a plain Disk II: $C0EF is Q7H
    CHECK(card->insertDisk(a.string()));
    card->setWriteBackEnabled(true);
    mem.slotBus().plug(6, std::move(owned));
    auto phase = [&](int p, bool on) {
        (void)mem.memRead(static_cast<uint16_t>(0xC0E0 + p * 2 + (on ? 1 : 0)));
        card->advanceCycles(4'000);
    };
    card->advanceCycles(10'000);

    // Phases with the motor off: the stepper is not powered (the card only
    // steps an enabled drive), so the head stays and nothing is stamped.
    phase(1, true);
    phase(1, false);
    CHECK(card->getQuarterTrack(0) == 0);
    CHECK(card->headTrail(0).take(0).read[1] == 0);

    (void)mem.memRead(0xC0E9);                            // motor on
    card->advanceCycles(10'000);
    card->headTrail(0).observe(true);
    for (int i = 0; i < 2048; ++i) {
        card->advanceCycles(8);
        (void)mem.memRead(0xC0EC);
    }
    CHECK(!card->headTrail(0).take(0).accesses.empty());
    for (int p : {1, 2, 3, 0, 1}) {                       // out to quarter-track 10
        phase(p, true);
        phase(p, false);
    }
    CHECK(card->getQuarterTrack(0) == 10);
    auto v = card->headTrail(0).take(0);
    for (int q = 0; q < 20; ++q)
        if (q != 0)                                       // 0 is where it started
            CHECK((v.read[static_cast<std::size_t>(q)] != 0) == (q <= 10));
    CHECK(v.write[10] == 0);

    // Q7 rise over a writable disk: a write on the track under the head.
    (void)mem.memRead(0xC0EF);
    v = card->headTrail(0).take(0);
    CHECK(v.write[10] != 0);
    mem.memWrite(0xC0ED, 0xFF);
    v = card->headTrail(0).take(0);
    CHECK(!v.accesses.empty() && v.accesses.back().writing);
    (void)mem.memRead(0xC0EC);
    (void)mem.memRead(0xC0EE);

    // A new disk in the drive: the trail was the old disk's.
    CHECK(card->insertDisk(0, b.string()));
    v = card->headTrail(0).take(0);
    CHECK(v.read[6] == 0 && v.write[10] == 0);
}

void inspectorBoundaries()
{
    uint64_t cycles = uint64_t{0xFFFFFFFFu} << pom2::TrailClock::kStampShift;
    const auto clock = pom2::TrailClock::counter(&cycles);
    CHECK(clock.stamp() == UINT32_MAX);
    cycles += uint64_t{1} << pom2::TrailClock::kStampShift;
    CHECK(clock.stamp() == 1);

    cycles = 4096;
    pom2::BlockTrail trail;
    trail.clock = clock;
    trail.note(1, 8, 3, true);
    cycles = 2048;
    pom2::BlockTrail::View view;
    trail.take(1, 8, view);
    CHECK(view.last == -1 && !view.lastWrite && view.write[3] == 0);
    trail.note(1, 8, 2, true);
    trail.take(2, 8, view);
    CHECK(view.last == -1 && !view.lastWrite && view.writes == 0);
    trail.note(2, 8, 1, true);
    trail.take(2, 8, view);
    CHECK(view.last == 1 && view.lastWrite && view.writes == 1);

    CHECK(pom2::placeOf35(0, 0).track == -1 &&
          pom2::blockOf35(0, 0, 0, 0) == -1 && dv::sectorsOnTrack35(0, 0) == 0);
    bool arcsAgree = true;
    for (const uint32_t blocks : {800u, 1600u, 2880u})
        for (int track = 0; track < dv::kTracks35; ++track)
            for (int sector = 0; sector < dv::sectorsOnTrack35(track, blocks); ++sector) {
                const auto arc = dv::sectorArc35(track, sector, blocks, 2);
                arcsAgree &= dv::spotAt35(track, arc.start, blocks, 2).sector == sector;
                arcsAgree &= dv::spotAt35(track, std::nextafter(arc.start, 0.0f), blocks, 2).sector != sector;
            }
    CHECK(arcsAgree);

    CHECK(dv::TrailTime::at(4'100'000'000u).age(10) == 4'099'999'990u);
    CHECK(dv::TrailTime::at(UINT32_MAX).age(1) == UINT32_MAX - 1);
    auto fade = dv::TrailTime::at(100'000);
    fade.setFadeSeconds(std::numeric_limits<double>::max());
    CHECK(fade.level(50'000) > 0.0f);

    dv::BlockVolumeScan scan;
    const std::array<uint8_t, 512> blank{};
    const auto peek = [&](uint32_t) { return blank.data(); };
    scan.refresh();
    scan.advance(0, 0, 0, peek);
    CHECK(!scan.digest() && !scan.finished() && !scan.scanning());
    constexpr uint32_t count = dv::BlockVolumeScan::kSliceBlocks + 1;
    scan.advance(1, count, 0, peek);
    scan.advance(1, count, 0, peek);
    scan.digest();
    scan.advance(1, count, 0, peek);
    scan.digest();
    CHECK(scan.finished() && scan.map().variety.front() == 1 && scan.map().variety.back() == 1);
}

}  // namespace

int main()
{
    // Raw 125 ns intervals of 4 µs and 8 µs; the remaining gap crosses index.
    const auto timing = dv::fluxTiming({20, 52, 116}, 260);
    CHECK(timing.transitions == 3 && timing.periodTicks == 260);
    CHECK(timing.counts[32] == 1 && timing.counts[64] == 1 && timing.longer == 1);
    const auto wrap = dv::fluxTiming({20, 52, 84}, 96);
    CHECK(wrap.counts[32] == 3 && wrap.longer == 0);
    CHECK(dv::fluxTiming({}, 96).transitions == 0);
    trailModel();
    geometry35();
    gcrFormatDecision();
    blockMap();
    volumeMap();
    trailTime();
    inspectorBoundaries();
    followRule();
    blockBacking();
    disk35Image();
    surface35();
    diskIICard();
    if (failures) {
        std::fprintf(stderr, "disk_head_trail: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("disk_head_trail: OK\n");
    return 0;
}
