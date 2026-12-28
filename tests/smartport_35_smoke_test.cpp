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

// Smoke test for the Phase 1 SmartPort 3.5" plumbing — Disk35Image,
// Sony35Drive, SmartPortHub. Verifies the surface the //c+ alt
// firmware sees on its cold-boot probe path:
//
//   1. Disk35Image refuses non-800K images and accepts ProDOS-ordered
//      819 200-byte raw payloads + 2IMG-wrapped variants.
//   2. Sony35Drive.senseR() returns the expected protocol bits for a
//      drive with NO disk inserted (port of MAME mac_floppy.cpp's
//      WP / SENSE register table, MAME `apple2e.cpp:625-679`).
//   3. SmartPortHub.recalc_active_device matches MAME apple2e.cpp:638-679
//      for the four interesting MIG state combinations.
//   4. The IWM forwards phase strobes to the active 3.5" drive (MAME
//      `iwm.cpp:177-182 @ mame0289 update_phases` → `phases_cb` → `seek_phase_w`).
//
// Bit-cell read / write paths are NOT covered here — they need the
// Phase 2 Sony zoned GCR encoder.

#include "TestTempPath.h"
#include "CpuClock.h"
#include "Disk35Image.h"
#include "IWMDevice.h"
#include "SmartPortHub.h"
#include "Sony35Drive.h"
#include "Sony35Gcr.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static std::string makeRaw800k(uint8_t fillKey)
{
    // Synthesize a "looks-ProDOS" 800K image: block 2 = volume key
    // block with the canonical ProDOS header sniff bytes that
    // Disk35Image::loadFile checks for. Filler is `fillKey` so each
    // test gets a distinguishable payload.
    const fs::path p =
        pom2test::tempDir() /
        ("pom2_disk35_smoke_" + std::to_string(fillKey) + ".po");
    std::vector<uint8_t> buf(pom2::Disk35Image::kBytesPerImage, fillKey);
    // Block 2 header (offset 0x400):
    //   bytes 0..1 = $00 $00 (prev block)
    //   byte 4     = $Fn (storage_type=F, name_length=n)
    //   bytes 5..  = volume name (uppercase A-Z / 0-9 / '.')
    buf[0x400 + 0] = 0x00;
    buf[0x400 + 1] = 0x00;
    buf[0x400 + 4] = 0xF5;            // storage_type=F, name_length=5
    buf[0x400 + 5] = 'P';
    buf[0x400 + 6] = 'O';
    buf[0x400 + 7] = 'M';
    buf[0x400 + 8] = '2';
    buf[0x400 + 9] = '5';
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(buf.data()),
            static_cast<std::streamsize>(buf.size()));
    return p.string();
}

void testImageLoadRaw()
{
    const std::string p = makeRaw800k(0xE5);
    pom2::Disk35Image img;
    const bool ok = img.loadFile(p);
    assert(ok && img.isLoaded());
    assert(img.kind() == pom2::Disk35Image::ImageKind::Raw800k);

    uint8_t block[512]{};
    assert(img.readBlock(0, block));
    assert(block[0] == 0xE5);
    assert(!img.readBlock(1600, block));      // out of range
    fs::remove(p);
    std::printf("  ok: Disk35Image loads 800K .po image, exposes blocks\n");
}

void testImageRefusesWrongSize()
{
    const fs::path p =
        pom2test::tempDir() / "pom2_disk35_smoke_bad.po";
    std::vector<uint8_t> buf(143360, 0);      // 5.25" size
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(buf.data()),
            static_cast<std::streamsize>(buf.size()));
    f.close();

    pom2::Disk35Image img;
    const bool ok = img.loadFile(p.string());
    assert(!ok && !img.isLoaded());
    assert(img.lastError().find("800K") != std::string::npos);
    fs::remove(p);
    std::printf("  ok: Disk35Image refuses non-800K payload\n");
}

// [A] robertrico/a2m2053_controller @ 9eb1d0f7, M1 STATUS captures,
// 2026-10-10. Preserve the probe's order (CA2,CA1,CA0,SEL) and present
// the four pins to POM2, rather than translating the expected answers.
void testSony35CapturedSenseLines()
{
    const auto path = makeRaw800k(0x42);
    pom2::Disk35Image img;
    pom2::Sony35Drive drv;
    const auto checkStatus = [&](uint16_t observed) {
        uint16_t status = 0;
        for (unsigned pin = 0; pin < 16; ++pin) {
            drv.ssW((pin & 1) != 0);
            drv.seekPhaseW(static_cast<uint8_t>(pin >> 1)); // LSTRB low
            if (drv.senseR()) status |= static_cast<uint16_t>(1u << pin);
        }
        // Address 7, stopped /TACH, rested at either level on this unit.
        // POM2 returns zero. Check all fifteen stable levels.
        assert(((status ^ observed) & 0xFF7F) == 0);
    };
    checkStatus(0xB016);                         // empty, /TK0 low
    assert(img.loadFile(path));
    drv.setImage(&img);
    drv.notifyMediaChange();
    // Both loaded captures have /TK0 high. Set up that position without
    // assuming insertion itself moves the head or tells us its cylinder.
    drv.ssW(false);
    drv.seekPhaseW(1);
    drv.seekPhaseW(9);
    assert(drv.track() == 1);
    img.setWriteBackEnabled(true);
    checkStatus(0xB03C);                         // writable
    img.setWriteBackEnabled(false);
    checkStatus(0xB0B4);                         // protected
    fs::remove(path);
    std::printf("  ok: Sony 800K — 15 stable sense lines in each of three M1 captures\n");
}

void testSony35SenseEmptySlot()
{
    // MAME mac_floppy register map: bit 3 of the register address is the
    // HEAD-SELECT line (ssW), not the IWM drive select. "Disk present"
    // is sense reg 0x8 and reads 1 when NO disk is in (wpt_r:
    // `m_image.get() == nullptr`).
    pom2::Sony35Drive drv;
    drv.ssW(true);                             // HDSEL=1 → registers 8-15
    drv.seekPhaseW(0x00);                      // CA=000 → reg 0x8
    assert(drv.senseR() == true);              // 1 = no disk
    // A2M2053 M1: /WRTPRT low with no disk, REVISED high.
    drv.seekPhaseW(0x01);
    assert(!drv.senseR());
    drv.seekPhaseW(0x07);
    assert(drv.senseR());
    drv.ssW(false);
    drv.seekPhaseW(0x05);
    assert(!drv.senseR()); // SUPERDRIVE
    std::printf("  ok: Sony35Drive sense — empty slot (MAME reg map)\n");
}

void testSony35SenseWithDisk()
{
    const std::string p = makeRaw800k(0x42);
    pom2::Disk35Image img;
    assert(img.loadFile(p));

    pom2::Sony35Drive drv;
    drv.setImage(&img);
    drv.notifyMediaChange();
    assert(drv.isInserted());

    // Disk present (reg 0x8) → 0 with a disk in.
    drv.ssW(true);
    drv.seekPhaseW(0x00);
    assert(drv.senseR() == false);

    drv.seekPhaseW(0x01);
    img.setWriteBackEnabled(true);
    assert(drv.senseR());
    img.setWriteBackEnabled(false);
    assert(!drv.senseR());

    // NOT-track-0 (reg 0xA) → 0 at track 0 (reset position).
    drv.seekPhaseW(0x02);                      // CA1 → reg 0xA
    assert(drv.senseR() == false);

    // Register 3, the EJECT latch. [B] ERS 699-0452-A § 3.2.4.4: high from
    // the strobe to the rising edge of /CSTIN, or 2 s at most; low at
    // power-on. [A] a2m2053_controller: 0 with a disk in and with none.
    drv.ssW(false);
    drv.seekPhaseW(0x03);                      // reg 0x3
    assert(drv.senseR() == false);
    drv.seekPhaseW(0x07);                      // CA2|CA1|CA0, LSTRB low
    drv.seekPhaseW(0x0F);                      // + LSTRB → EjectOn strobe
    drv.seekPhaseW(0x03);
    assert(!drv.isInserted() && drv.senseR() == false);   // the disk left
    // Nothing to eject: the latch stays up for 2 s, across a reset.
    const uint64_t at = 5000, twoSeconds = 2 * 1022727;
    drv.seekPhaseW(0x07, at);
    drv.seekPhaseW(0x0F, at);
    drv.seekPhaseW(0x03, at);
    drv.reset();
    drv.seekPhaseW(0x03, at);
    assert(drv.senseR(at) && drv.senseR(at + twoSeconds - 10) && !drv.senseR(at + twoSeconds + 10));
    // In the snapshot while it is up, as a tail v1.3.3 ignores: its reader
    // takes 18 bytes, then an angle it drops when out of bounds.
    std::vector<uint8_t> up, down;
    drv.appendSnapshotState(up);
    assert(up.size() == 18 + 16 && up[4] == 1 && up[5] == 0);
    pom2::Sony35Drive back;
    assert(back.loadSnapshotState(up.data(), up.size()) && !back.hasRevolutionAnchor());
    assert(back.senseR(at + 10) && !back.senseR(at + twoSeconds + 10));
    drv.seekPhaseW(0x03, at + twoSeconds + 10);
    drv.appendSnapshotState(down);
    assert(down.size() == 18);
    assert(back.loadSnapshotState(down.data(), down.size()) && !back.senseR(at + 10));
    // Flag bit 5, v1.3.3's disk-switched sense: any value of it comes back.
    for (uint8_t bit : {0x00, 0x20}) {
        std::vector<uint8_t> old = down, again;
        old[6] = static_cast<uint8_t>((old[6] & ~0x20) | bit);
        assert(back.loadSnapshotState(old.data(), old.size()) && !back.senseR(at));
        back.appendSnapshotState(again);
        assert(again == old);
    }
    drv.reset(/*newMechanism=*/true);
    for (uint8_t reg : {0, 1}) {               // DirNext, Step
        drv.seekPhaseW(reg);
        drv.seekPhaseW(reg | 8);
    }
    assert(drv.track() == 1);
    drv.reset();
    assert(drv.track() == 1);

    fs::remove(p);
    std::printf("  ok: Sony35Drive sense — MAME map (present/track0/eject latch)\n");
}

void testSony35MotorStrobe()
{
    const std::string p = makeRaw800k(0x99);
    pom2::Disk35Image img;
    assert(img.loadFile(p));

    pom2::Sony35Drive drv;
    drv.setImage(&img);
    drv.notifyMediaChange();

    // Strobe write-reg 0x2 (MotorOn): set CA1 high with LSTRB low, then
    // pulse LSTRB. Register address = { HDSEL, CA2, CA1, CA0 }.
    // /READY (sense reg 0xE = HDSEL|CA2|CA1) follows the spindle: [B] Apple
    // 699-0452-A 800K Double-Sided ERS (1986) § 3.2.4.12 — "/READY is a
    // zero when the head position is settled on desired track, motor is at
    // the desired speed, and a diskette is in the drive". A medium alone
    // read READY until 2026-12-10.
    const auto ready = [&drv] {
        drv.ssW(true); drv.seekPhaseW(0x06);   // reg 0xE, LSTRB low
        const bool notReady = drv.senseR();
        drv.ssW(false);
        return !notReady;
    };
    assert(!ready());                          // medium in, motor off

    drv.ssW(false);
    drv.seekPhaseW(0x02);                      // CA1, LSTRB low
    drv.seekPhaseW(0x0A);                      // CA1 + LSTRB → rising edge
    assert(drv.isMotorOn());
    assert(ready());                           // spinning (no spin-up time)

    // MAME: reg 0x3 is EjectOff (a no-op) — strobing it must NOT stop
    // the motor (the old boot-tuned map put MotorOff there).
    drv.seekPhaseW(0x03);
    drv.seekPhaseW(0x0B);
    assert(drv.isMotorOn());

    // Real MotorOff is strobe reg 0x6 (CA1|CA2).
    drv.seekPhaseW(0x06);
    drv.seekPhaseW(0x0E);
    assert(!drv.isMotorOn());
    drv.seekPhaseW(0x06);                      // LSTRB low again
    assert(!ready());                          // stopped → /READY high

    fs::remove(p);
    std::printf("  ok: Sony35Drive motor-on/off command strobes, /READY follows the motor\n");
}

void testHubRecalcIntDrive()
{
    pom2::IWMDevice    iwm;
    pom2::Sony35Drive  intDrv, extDrv;
    pom2::SmartPortHub hub;
    hub.attach(&iwm);
    hub.setSony35(&intDrv, &extDrv);

    // Cold state: nothing active.
    assert(hub.active35() == nullptr);

    // MAME line 657: devsel=2, intdrive=true → m_floppy[2] = internal 3.5".
    // Replicate by pumping the hub state.
    hub.setMig35Sel(false);
    hub.setMigIntDrive(true);
    // devsel transitions on IWM motor-on. Simulate by writing $C0E9
    // (motor enable bit, control bit 4 set), then $C0EB (drive 2,
    // control bit 5 set).
    iwm.write(0x9, 0);                         // motor enable → MODE_ACTIVE
    iwm.write(0xB, 0);                         // drive 2 select → devsel = 2
    assert(hub.active35Selected());
    assert(hub.active35() == &intDrv);
    std::printf("  ok: SmartPortHub routes devsel=2+intdrive → internal 3.5\"\n");
}

void testHubRecalc35External()
{
    pom2::IWMDevice    iwm;
    pom2::Sony35Drive  intDrv, extDrv;
    pom2::SmartPortHub hub;
    hub.attach(&iwm);
    hub.setSony35(&intDrv, &extDrv);

    // MAME line 650: devsel=1, m_35sel=true → m_floppy[3] (external 3.5"
    // #2). POM2 stores that in the hub as drive35External_.
    hub.setMig35Sel(true);
    iwm.write(0x9, 0);                         // motor on → devsel = 1
    assert(hub.active35Selected());
    assert(hub.active35() == &extDrv);
    std::printf("  ok: SmartPortHub routes devsel=1+35sel → external 3.5\"\n");
}

// Phase 2: encoder validation. Pulls the bit-cell stream that
// Sony35Drive.nextTransition would clock out and verifies it carries
// the expected Sony 800K track structure (MAME `flopimg.cpp:2019 @ mame0289
// build_mac_track_gcr`).

static std::vector<uint8_t> dumpTrackCells(pom2::Sony35Drive& drv)
{
    // Use the test backdoor — equivalent to what nextTransition()
    // produces but byte-exact (the lossy reverse-mapping from cycle
    // back to cell index in cycleForCell rounding is a side effect
    // of the IWM walker's coarse cycle granularity, not an encoder
    // bug).
    return drv.debugCellStream();
}

// Repack bits into bytes for marker scanning. Cells are MSB-first
// (raw_w writes high-bit first, per MAME `raw_w` loop direction).
static int countMarker(const std::vector<uint8_t>& cells,
                       uint32_t markerBits, int markerLen)
{
    // Sliding window through the cells, looking for the marker bit
    // sequence. Wraps modulo cells.size() so markers straddling the
    // revolution boundary still count.
    const int n = static_cast<int>(cells.size());
    int hits = 0;
    for (int i = 0; i < n; ++i) {
        bool ok = true;
        for (int j = 0; j < markerLen; ++j) {
            const int idx = (i + j) % n;
            const uint8_t want = static_cast<uint8_t>(
                (markerBits >> (markerLen - 1 - j)) & 1);
            if (cells[idx] != want) { ok = false; break; }
        }
        if (ok) ++hits;
    }
    return hits;
}

void testGcrEncoderShape()
{
    const std::string p = makeRaw800k(0xAA);
    pom2::Disk35Image img;
    assert(img.loadFile(p));

    pom2::Sony35Drive drv;
    drv.setImage(&img);
    drv.notifyMediaChange();

    // Outer zone (track 0): 12 sectors × 6096 cells + pregap = 74558.
    assert(drv.track() == 0);
    assert(drv.cellsPerRev() == 74558);

    const auto cells = dumpTrackCells(drv);
    assert(static_cast<int>(cells.size()) == 74558);

    // Each sector emits one D5 AA 96 (address prologue) and one
    // D5 AA AD (data prologue). MAME 2057 / 2071. For a 12-sector
    // track we expect 12 of each. The markers are stored MSB-first
    // as 24-bit raw values 0xD5AA96 / 0xD5AAAD.
    const int addrCnt = countMarker(cells, 0xD5AA96u, 24);
    const int dataCnt = countMarker(cells, 0xD5AAADu, 24);
    std::printf("    address markers: %d (want 12)\n", addrCnt);
    std::printf("    data    markers: %d (want 12)\n", dataCnt);
    assert(addrCnt == 12);
    assert(dataCnt == 12);
    // [A] A UniDisk's own disk: data mark 160 cells after the address mark.
    // [B] Apple's 1988 memo: 762 nybbles a sector (Sony35Drive.cpp).
    std::vector<int> addr, data;
    uint32_t w = 0;
    for (size_t i = 0; i < cells.size(); ++i) {
        w = ((w << 1) | cells[i]) & 0xFFFFFF;
        if (w == 0xD5AA96) addr.push_back(int(i));
        if (w == 0xD5AAAD) data.push_back(int(i));
    }
    for (size_t s = 0; s < 12; ++s) {
        assert(data[s] - addr[s] == 160);
        assert(s == 0 || addr[s] - addr[s - 1] == 762 * 8);
    }

    fs::remove(p);
    std::printf("  ok: Sony GCR encoder lays 12× D5 AA 96 + 12× D5 AA AD on track 0\n");
}

static void stepOut(pom2::Sony35Drive& drv, int track, uint64_t at = 0)
{
    auto strobe = [&](uint8_t reg) {
        drv.seekPhaseW(static_cast<uint8_t>(reg & 0x07), at);
        drv.seekPhaseW(static_cast<uint8_t>((reg & 0x07) | 0x08), at);
        drv.seekPhaseW(static_cast<uint8_t>(reg & 0x07), at);
    };
    drv.ssW(false);                     // side 0 first: HDSEL is register bit 3
    strobe(0x0);                        // DirNext — toward track 79
    for (int guard = 0; drv.track() < track && guard < 100; ++guard) strobe(0x1);
    assert(drv.track() == track);
}

void testGcrEncoderZones()
{
    // Walk through all 5 zones; each zone has 16 tracks and one
    // fewer sector than the previous. Verify cellsPerRev matches
    // 60 x 489600 / RPM (Sony35Drive.cpp, kSonyCellNumerator) and that
    // the address-marker count matches the zone's sector count.
    const std::string p = makeRaw800k(0x55);
    pom2::Disk35Image img;
    assert(img.loadFile(p));

    pom2::Sony35Drive drv;
    drv.setImage(&img);
    drv.notifyMediaChange();

    struct ZoneCheck { int track; int cells; int sectors; };
    static constexpr ZoneCheck kZones[] = {
        {  0, 74558, 12 }, { 16, 68475, 11 }, { 32, 62237, 10 },
        { 48, 55954,  9 }, { 64, 49789,  8 },
    };

    // [B] Apple 699-0452-A sheets 17, 20. /TACH is SEL=1, CA=3.
    // 60 pulses per revolution with nominally equal periods, including
    // the period straddling the revolution boundary.
    uint64_t now = 5000;
    auto tach = [&] {
        drv.ssW(true);
        drv.seekPhaseW(3, now);
        return drv.senseR(now);
    };
    assert(!tach());
    drv.ssW(false);
    drv.seekPhaseW(2, now);
    drv.seekPhaseW(0xA, now);        // MotorOn, deliberately away from cycle 0
    drv.seekPhaseW(2, now);
    now += drv.cyclesPerRev() / 240;   // away from an edge for the step checks
    for (const auto& z : kZones) {
        const bool before = tach();
        stepOut(drv, z.track, now);
        assert(drv.cellsPerRev() == z.cells);
        assert(pom2::Disk35Image::sectorsForTrack(z.track) == z.sectors);
        const auto cells = dumpTrackCells(drv);
        assert(countMarker(cells, 0xD5AA96u, 24) == z.sectors);
        assert(countMarker(cells, 0xD5AAADu, 24) == z.sectors);
        bool prev = tach();
        assert(prev == before && "a zone step must not jump to another tach phase");
        const int64_t rev = drv.cyclesPerRev();
        int edges = 0;
        int64_t last = 0;
        for (int64_t dt = 1; dt <= 2 * rev; ++dt) {
            const bool high = drv.senseR(now + dt);
            if (high && !prev) {
                if (edges > 0) {
                    const auto gap = dt - last;
                    assert(gap == rev / 60 || gap == (rev + 59) / 60);
                }
                last = dt;
                ++edges;
            }
            prev = high;
            if (dt == rev) assert(edges == 60);
        }
        assert(edges == 120);
        now += 2 * rev;
    }

    fs::remove(p);
    std::printf("  ok: Sony GCR and 60 evenly spaced tach pulses in all five zones\n");
}

// The track a block image is synthesised as takes its sector order and
// its format byte from the image (Disk35Image::gcrFormat): an Apple II disk
// at 4:1 with $24, a Macintosh one at 2:1 with $22 — [B] Apple II Tech Note
// UniDisk 3.5 #4; [C] UniDisk 3.5 ROM $E3F0-$E460, //c Plus ROM $E54F.
struct AddressField { int track, sector, side, format; };

static std::vector<AddressField> addressFields(const std::vector<uint8_t>& cells)
{
    static constexpr uint8_t kFw[64] = {
        0x96, 0x97, 0x9a, 0x9b, 0x9d, 0x9e, 0x9f, 0xa6, 0xa7, 0xab, 0xac, 0xad, 0xae, 0xaf, 0xb2, 0xb3,
        0xb4, 0xb5, 0xb6, 0xb7, 0xb9, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf, 0xcb, 0xcd, 0xce, 0xcf, 0xd3,
        0xd6, 0xd7, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde, 0xdf, 0xe5, 0xe6, 0xe7, 0xe9, 0xea, 0xeb, 0xec,
        0xed, 0xee, 0xef, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff,
    };
    int bw[256];
    for (int& v : bw) v = -1;
    for (int i = 0; i < 64; ++i) bw[kFw[i]] = i;
    // The stream starts at the index (the pregap first), so the fields come
    // out in physical order.
    const auto nib = pom2::sony35::nibblesFromCells(cells);
    std::vector<AddressField> out;
    for (std::size_t i = 0; i + 8 < nib.size(); ++i) {
        if (nib[i] != 0xD5 || nib[i + 1] != 0xAA || nib[i + 2] != 0x96) continue;
        int v[5];
        for (int k = 0; k < 5; ++k) v[k] = bw[nib[i + 3 + k]];
        assert(v[0] >= 0 && v[1] >= 0 && v[2] >= 0 && v[3] >= 0 && v[4] >= 0);
        assert(((v[0] ^ v[1] ^ v[2] ^ v[3]) & 0x3F) == v[4]);          // checksum
        out.push_back({v[0] | ((v[2] & 1) << 6), v[1], (v[2] & 0x20) ? 1 : 0, v[3]});
    }
    return out;
}

void testGcrInterleaveAndFormatByte()
{
    struct Case { const char* name; uint8_t sig0, sig1; int interleave; int format; };
    static constexpr Case kCases[] = {
        { "ProDOS 800K", 0x00, 0x00, 4, 0x24 },   // makeRaw800k's ProDOS header stays
        { "HFS 800K",    0x42, 0x44, 2, 0x22 },
    };
    for (const auto& c : kCases) {
        const std::string p = makeRaw800k(0x5A);
        {
            // Sign block 2 as an HFS master directory block when asked.
            std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);
            if (c.sig0 || c.sig1) {
                f.seekp(0x400);
                const char sig[2] = {static_cast<char>(c.sig0), static_cast<char>(c.sig1)};
                f.write(sig, 2);
            }
        }
        pom2::Disk35Image img;
        assert(img.loadFile(p));
        assert(img.gcrFormat().interleave == c.interleave && img.gcrFormat().formatByte == c.format);
        pom2::Sony35Drive drv;
        drv.setImage(&img);
        drv.notifyMediaChange();
        for (int track : {0, 16, 32, 48, 64}) {
            stepOut(drv, track);
            const int n = pom2::Disk35Image::sectorsForTrack(track);
            for (int side = 0; side < 2; ++side) {
                drv.ssW(side == 1);
                const auto fields = addressFields(drv.debugCellStream());
                assert(static_cast<int>(fields.size()) == n);
                for (int slot = 0; slot < n; ++slot) {
                    const auto& f = fields[static_cast<std::size_t>(slot)];
                    assert(f.track == track && f.side == side && f.format == c.format);
                    assert(f.sector == pom2::sony35::sectorInSlot(slot, n, c.interleave));
                }
                static constexpr int kRomOrder[12] = {0, 3, 6, 9, 1, 4, 7, 10, 2, 5, 8, 11};
                if (c.interleave == 4 && n == 12)   // the ROMs' own order
                    for (int slot = 0; slot < 12; ++slot)
                        assert(fields[static_cast<std::size_t>(slot)].sector == kRomOrder[slot]);
            }
            drv.ssW(false);
        }
        fs::remove(p);
        std::printf("  ok: %s synthesised at %d:1, format byte $%02X, every zone and side\n",
                    c.name, c.interleave, c.format);
    }
}

// The revolution anchor is the disk's (Sony35Drive::revolutionAnchor): taken
// at spin-up, kept while the controller looks at another drive, re-based so
// the angle is continuous across a speed-zone step, dropped at MotorOff and
// on a medium change, and carried by the mechanism snapshot (v2) — a v1 one
// adopts the IWM's seed as before.
void testRevolutionAnchorBelongsToTheDisk()
{
    const std::string p = makeRaw800k(0x3C);
    pom2::Disk35Image img;
    assert(img.loadFile(p));
    pom2::Sony35Drive drv;
    drv.setImage(&img);
    drv.notifyMediaChange();
    auto strobe = [&](uint8_t reg, uint64_t at) {
        drv.seekPhaseW(static_cast<uint8_t>(reg & 0x07), at);
        drv.seekPhaseW(static_cast<uint8_t>((reg & 0x07) | 0x08), at);
        drv.seekPhaseW(static_cast<uint8_t>(reg & 0x07), at);
    };
    drv.ssW(false);
    assert(!drv.hasRevolutionAnchor());
    strobe(0x2, 5000);                                  // MotorOn: spin-up at 5000
    assert(drv.hasRevolutionAnchor() && drv.revolutionAnchor(99) == 5000);
    strobe(0x2, 7000);                                  // already turning: unchanged
    assert(drv.revolutionAnchor(99) == 5000);

    // The IWM looks away and back: the disk did not stop.
    pom2::IWMDevice iwm;
    iwm.tick(10'000);
    iwm.setSony35(&drv);
    iwm.tick(20'000);
    iwm.releaseSony35();
    iwm.tick(900'000);
    iwm.setSony35(&drv);
    assert(drv.revolutionAnchor(99) == 5000);
    iwm.releaseSony35();

    // A step into the next speed zone keeps the angle: the fraction of the
    // turn done at the step is the same on both sides of it.
    strobe(0x0, 8000);                                  // DirNext: toward track 79
    for (int t = 0; t < 15; ++t) strobe(0x1, 8000);
    assert(drv.track() == 15 && drv.revolutionAnchor(99) == 5000);
    const uint64_t at = 1'234'567;
    strobe(0x1, at);                                    // track 16: zone 1
    assert(drv.track() == 16);
    const double p0 = double(drv.cyclesPerRev());       // zone 1 now
    const double p15 = double(1022727LL * 60 / 394);      // zone 0, as the drive counts it
    const double before = std::fmod(double(at - 5000), p15) / p15;
    const double after  = std::fmod(double(int64_t(at) - drv.revolutionAnchor(99)), p0) / p0;
    assert(std::fabs(before - after) < 1e-4);

    // The snapshot carries it — and stays a record v1.3.0 reads: version 1,
    // the 18 bytes it knows, the anchor as an 8-byte tail it ignores (its
    // reader: magic, 1 <= version <= 1, at least 18 bytes; nothing after).
    // A version 2 made 1.3.0 refuse every session and snapshot.
    auto v130Accepts = [](const std::vector<uint8_t>& r) {
        return r.size() >= 18 && r[0] == 'S' && r[1] == 'O' && r[2] == 'N' && r[3] == 'Y' &&
               (r[4] | (r[5] << 8)) >= 1 && (r[4] | (r[5] << 8)) <= 1;
    };
    std::vector<uint8_t> snap;
    drv.appendSnapshotState(snap);
    assert(v130Accepts(snap) && snap.size() == 18 + 8);
    pom2::Sony35Drive back;
    back.setImage(&img);
    assert(back.loadSnapshotState(snap.data(), snap.size()));
    assert(back.revolutionAnchor(99) == drv.revolutionAnchor(99));
    // The record of a build that wrote version 2 (the anchor always there).
    std::vector<uint8_t> v2 = snap;
    v2[4] = 2;
    pom2::Sony35Drive fromV2;
    fromV2.setImage(&img);
    assert(fromV2.loadSnapshotState(v2.data(), v2.size()) && fromV2.revolutionAnchor(99) == drv.revolutionAnchor(99));
    // The record of an older build, no tail: no anchor, the seed is adopted.
    std::vector<uint8_t> v1(snap.begin(), snap.end() - 8);
    pom2::Sony35Drive old;
    old.setImage(&img);
    assert(old.loadSnapshotState(v1.data(), v1.size()));
    old.ssW(true);
    old.seekPhaseW(3, 4000);
    (void)old.senseR(4000);  // polling /TACH must leave the IWM's seed available
    assert(!old.hasRevolutionAnchor() && old.revolutionAnchor(4242) == 4242);

    strobe(0x6, 2'000'000);                             // MotorOff: the disk coasts down
    assert(!drv.hasRevolutionAnchor());
    std::vector<uint8_t> still;
    drv.appendSnapshotState(still);
    assert(v130Accepts(still) && still.size() == 18);   // byte for byte what 1.3.0 wrote

    // No tail for an EMPTY drive that turns — what a firmware's probe of an
    // empty port leaves (a Liron's at every boot scan): its angle is never
    // read and the next medium change drops it, and 1.3.0 compares a Liron's
    // record byte for byte. Nor when the host says the angle is not its own
    // (withAngle false: a Liron with its bus responder on).
    {
        pom2::Disk35Image none;
        pom2::Sony35Drive empty;
        empty.setImage(&none);
        empty.ssW(false);
        empty.seekPhaseW(0x2, 100); empty.seekPhaseW(0xA, 100); empty.seekPhaseW(0x2, 100);
        assert(empty.isMotorOn() && empty.hasRevolutionAnchor());
        std::vector<uint8_t> rec;
        empty.appendSnapshotState(rec);
        assert(v130Accepts(rec) && rec.size() == 18);
        strobe(0x2, 4'000'000);
        rec.clear();
        drv.appendSnapshotState(rec, /*withAngle=*/false);
        assert(v130Accepts(rec) && rec.size() == 18);
        strobe(0x6, 4'100'000);
    }
    // A negative anchor (a zone step re-based it before cycle 0) round-trips.
    {
        std::vector<uint8_t> neg = snap;
        const int64_t a = -12345;
        for (int k = 0; k < 8; ++k) neg[18 + k] = static_cast<uint8_t>(static_cast<uint64_t>(a) >> (8 * k));
        pom2::Sony35Drive back2;
        back2.setImage(&img);
        assert(back2.loadSnapshotState(neg.data(), neg.size()) && back2.revolutionAnchor(99) == a);
        back2.ssW(true);
        back2.seekPhaseW(3, 1);
        const auto turn = back2.cyclesPerRev();
        assert(!back2.senseR(turn + a - 1));
        assert(back2.senseR(turn + a));
    }

    // A write aimed with one anchor lands with it, whatever the anchor does
    // before the controller flushes (writeStart latches it with the track).
    {
        pom2::Sony35Drive a, b;
        pom2::Disk35Image ia, ib;
        assert(ia.loadFile(p) && ib.loadFile(p));
        ia.setWriteBackEnabled(true);
        ib.setWriteBackEnabled(true);
        for (auto* d : {&a, &b}) {
            d->setImage(d == &a ? &ia : &ib);
            d->notifyMediaChange();
            d->ssW(false);
            d->seekPhaseW(0x2, 1000); d->seekPhaseW(0xA, 1000); d->seekPhaseW(0x2, 1000);   // MotorOn at 1000
            d->writeStart();
        }
        // b's disk stops and spins up again before the flush: a new anchor.
        b.seekPhaseW(0x6, 50'000); b.seekPhaseW(0xE, 50'000); b.seekPhaseW(0x6, 50'000);
        b.seekPhaseW(0x2, 60'001); b.seekPhaseW(0xA, 60'001); b.seekPhaseW(0x2, 60'001);
        assert(b.revolutionAnchor(0) == 60'001 && a.revolutionAnchor(0) == 1000);
        const auto cellsA = a.debugCellStream();
        const int64_t start = 200'000 * POM2_IWM_TICKS_PER_CPU_CYCLE;
        std::vector<int64_t> flux;
        for (int k = 0; k < 400; ++k) flux.push_back(start + 14 + 28 * k);
        a.writeFlux(start, start + 28 * 400, flux.data(), int(flux.size()), int64_t(1000) * POM2_IWM_TICKS_PER_CPU_CYCLE, 28);
        b.writeFlux(start, start + 28 * 400, flux.data(), int(flux.size()), int64_t(60'001) * POM2_IWM_TICKS_PER_CPU_CYCLE, 28);
        assert(a.debugCellStream() == b.debugCellStream() && a.debugCellStream() != cellsA);
    }
    // A write restored in progress (a session, an SDK state: mechanism record
    // then the write state) is aimed with the RESTORED disk's angle, not with
    // the one the live drive latched at its own last writeStart — another
    // timeline's, which spliced the rest of the field elsewhere on the track.
    {
        pom2::Sony35Drive saved, live;
        pom2::Disk35Image is, il;
        assert(is.loadFile(p) && il.loadFile(p));
        is.setWriteBackEnabled(true);
        il.setWriteBackEnabled(true);
        for (auto* d : {&saved, &live}) {
            d->setImage(d == &saved ? &is : &il);
            d->notifyMediaChange();
            d->ssW(false);
        }
        saved.seekPhaseW(0x2, 1000); saved.seekPhaseW(0xA, 1000); saved.seekPhaseW(0x2, 1000);
        live.seekPhaseW(0x2, 77'777); live.seekPhaseW(0xA, 77'777); live.seekPhaseW(0x2, 77'777);
        saved.writeStart();
        live.writeStart();                        // latches 77'777, another timeline
        (void)saved.debugCellStream();            // the cache the write state carries
        std::vector<uint8_t> mech, sws;
        saved.appendSnapshotState(mech);
        saved.appendSessionWriteState(sws);
        assert(live.loadSnapshotState(mech.data(), mech.size()));
        assert(live.loadSessionWriteState(sws.data(), sws.size()));
        assert(live.revolutionAnchor(0) == 1000);
        const int64_t start = 300'000 * POM2_IWM_TICKS_PER_CPU_CYCLE;
        std::vector<int64_t> flux;
        for (int k = 0; k < 400; ++k) flux.push_back(start + 14 + 28 * k);
        const int64_t aim = int64_t(1000) * POM2_IWM_TICKS_PER_CPU_CYCLE;
        saved.writeFlux(start, start + 28 * 400, flux.data(), int(flux.size()), aim, 28);
        live.writeFlux(start, start + 28 * 400, flux.data(), int(flux.size()), aim, 28);
        assert(saved.debugCellStream() == live.debugCellStream());
    }
    strobe(0x2, 3'000'000);
    assert(drv.revolutionAnchor(99) == 3'000'000);
    drv.notifyMediaChange();                            // another disk: its own angle
    assert(!drv.hasRevolutionAnchor());
    fs::remove(p);
    std::printf("  ok: the revolution anchor is the disk's (spin-up, deselect, zone step, snapshot)\n");
}

void testIwmForwardsPhases()
{
    pom2::IWMDevice iwm;
    pom2::Sony35Drive drv;
    pom2::SmartPortHub hub;
    hub.attach(&iwm);
    hub.setSony35(&drv, nullptr);
    hub.setMigIntDrive(true);
    iwm.write(0x9, 0);                         // motor on (devsel=1)
    iwm.write(0xB, 0);                         // drive 2 → devsel=2 → active

    // Now phases on $C0E0-$C0E7 must reach drv.
    // $C0E1 = set PH0, $C0E3 = set PH1.
    iwm.write(0x1, 0);                         // PH0 (CA0) high
    iwm.write(0x3, 0);                         // PH1 (CA1) high
    // Drive should see register-select address bits CA0=1, CA1=1.
    // Without LSTRB strobe nothing changes inside the drive, but its
    // `senseR()` honours the current phase bits.
    drv.setSel(false);                          // SEL=0; reg = {0, 0, 1, 1} = 0x3
    // Reg 0x3 is the EJECT latch, low here. Reg 0x2 (/MOTORON, high with
    // the motor stopped) then shows which register the phase bits select.
    assert(drv.senseR() == false);
    iwm.write(0x0, 0);                          // PH0 low: reg 0x2
    assert(drv.senseR() == true);
    std::printf("  ok: IWM forwards phase bits to active 3.5\" drive\n");
}

// End-to-end: clock the IWM bit-cell walker across enough Sony 3.5"
// flux events to populate the data register, then read $C0EC and
// expect a GCR sync byte (top bit = 1, since every $kGcr6fw[] entry
// has bit 7 set). Validates that:
//   * IWM.setSony35 routes nextTransition() through Sony35Drive
//   * The cycle-per-cell timing produces transitions the IWM walker's
//     bit-window can latch
//   * The flux events follow the Sony zone schedule (constant ~505
//     kHz cell rate → window size = 2 CPU cycles)
void testIwmReadsGcrSyncByte()
{
    const std::string p = makeRaw800k(0x33);
    pom2::Disk35Image img;
    assert(img.loadFile(p));

    pom2::Sony35Drive drv;
    drv.setImage(&img);
    drv.notifyMediaChange();

    pom2::IWMDevice iwm;
    // Mode bits 0x1A — sync mode (bit1=0), 2µs windows (bits 4:3
    // = 11) — what the //c+ firmware sets when talking to the 3.5"
    // drive. The IWM's `windowSize()` returns 2 CPU cycles for this
    // mode, matching the Sony zone cell time (~2.024 cycles).
    // Mode-register write sequence: drive Q6+Q7 high while inactive
    // so the odd-offset write at $C0EF lands in mode_w (MAME
    // `iwm.cpp:287-293 @ mame0289`). Then clear Q6/Q7 before turning the motor on
    // so we enter MODE_ACTIVE in READ mode (control = $10) rather
    // than WRITE mode (control = $90) — otherwise the IWM tries to
    // pump host-loaded bytes onto the disk and reports an underrun.
    iwm.write(0xD, 0);                         // Q6 set
    iwm.write(0xF, 0x1A);                      // mode_w → sync + 2µs windows
    iwm.write(0xC, 0);                         // Q6 clear
    iwm.write(0xE, 0);                         // Q7 clear
    iwm.setSony35(&drv);
    iwm.write(0x9, 0);                         // motor enable → MODE_ACTIVE (READ)
    // Pump cycles: each Sony cell = ~2 CPU cycles, a $FF self-sync
    // byte = 10 cells = 20 cycles, so 1000 cycles covers ~50 bytes
    // — more than enough to capture at least one full byte in m_data.
    bool sawHighBit = false;
    uint8_t lastNonZero = 0;
    for (uint64_t cy = 0; cy < 4000; cy += 4) {
        iwm.tick(cy);
        const uint8_t d = iwm.data();
        if (d & 0x80) sawHighBit = true;
        if (d) lastNonZero = d;
    }
    std::printf("    last non-zero data byte: $%02X (top-bit-1 seen = %s)\n",
                lastNonZero, sawHighBit ? "yes" : "no");
    assert(sawHighBit);
    // GCR bytes never have two adjacent 0-cells, so the only valid
    // 8-cell shifts that latch into m_data have the form 1xxxxxxx
    // with no two consecutive 0s. $FF = 11111111 is the most common
    // sync read.
    fs::remove(p);
    std::printf("  ok: IWM reads GCR bytes from Sony 3.5\" stream (top bit asserted)\n");
}

// Phase 4: flux write-back round trip. Encodes a source image's
// track-0 cell stream, converts cells → flux events (cycle stamps),
// hands them to a *different* image's Sony35Drive via writeFlux(),
// and verifies the destination image now matches the source on
// sector 0. Port of MAME `flopimg.cpp:2109 @ mame0289 extract_sectors_from_track_mac_gcr6`
// is exercised end-to-end with the encoder from
// `flopimg.cpp:2019 @ mame0289 build_mac_track_gcr`.
void testFluxWriteBackRoundTrip()
{
    // ── Source: image whose block 0 carries a distinctive pattern ──
    const std::string srcPath = makeRaw800k(0xC1);
    pom2::Disk35Image src;
    assert(src.loadFile(srcPath));
    {
        uint8_t pattern[pom2::Disk35Image::kBlockBytes];
        for (int i = 0; i < pom2::Disk35Image::kBlockBytes; ++i) {
            pattern[i] = static_cast<uint8_t>(0xA0 + (i & 0x0F));
        }
        src.setWriteBackEnabled(true);
        assert(src.writeBlock(0, pattern));
    }
    pom2::Sony35Drive srcDrv;
    srcDrv.setImage(&src);
    srcDrv.notifyMediaChange();
    const auto cells  = srcDrv.debugCellStream();
    const int  ncells = srcDrv.cellsPerRev();
    // IWM TICKS, not CPU cycles (2026-09-01). The drive's flux timeline moved
    // to the controller's own 7.16 MHz clock because a 2 µs Sony cell is only
    // 2.02 CPU cycles wide and the IWM's window walker could not place an
    // edge inside one — see CpuClock.h and `sony35_iwm_read_path`. The write
    // side has to speak the same unit as the read side or a write lands on a
    // different cell than the read that verifies it.
    const int64_t per = srcDrv.ticksPerRev();
    assert(static_cast<int>(cells.size()) == ncells);

    // ── Build flux event list: every "1" cell → tick timestamp ──
    std::vector<int64_t> flux;
    flux.reserve(static_cast<size_t>(ncells) / 4);
    for (int i = 0; i < ncells; ++i) {
        if (cells[i]) flux.push_back((static_cast<int64_t>(i) * per) / ncells);
    }

    // ── Destination: same image-shape but with block 0 zeroed ──
    const std::string dstPath = makeRaw800k(0x00);
    pom2::Disk35Image dst;
    assert(dst.loadFile(dstPath));
    dst.setWriteBackEnabled(true);
    pom2::Sony35Drive dstDrv;
    dstDrv.setImage(&dst);
    dstDrv.notifyMediaChange();
    uint8_t before[pom2::Disk35Image::kBlockBytes];
    assert(dst.readBlock(0, before));

    // Sanity: source/dest block 0 differ before writeFlux.
    uint8_t srcBlock0[pom2::Disk35Image::kBlockBytes];
    assert(src.readBlock(0, srcBlock0));
    assert(std::memcmp(srcBlock0, before, pom2::Disk35Image::kBlockBytes) != 0);

    // ── Splice the source flux into the destination drive ──
    // bitPeriodTicks = 0: this harness generates its stamps on the MEDIUM's
    // cell grid, not through a controller, so writeFlux keeps its exact
    // grid-anchored mapping. The controller-driven shape is exercised by
    // testWriteFluxAtControllerBitPeriod below.
    dstDrv.writeFlux(/*startTick*/ 0,
                     /*endTick  */ per,
                     flux.data(),
                     static_cast<int>(flux.size()),
                     /*revStartTick*/ 0,
                     /*bitPeriodTicks*/ 0);

    // ── Verify the destination image now mirrors the source on
    //    block 0 (and the rest of the encoded track too). The
    //    decoder runs over all 12 sector slots; any logical sector
    //    that validates writes its 512-byte payload back. ──
    uint8_t after[pom2::Disk35Image::kBlockBytes];
    assert(dst.readBlock(0, after));
    if (std::memcmp(after, srcBlock0, pom2::Disk35Image::kBlockBytes) != 0) {
        std::printf("    after[0..7] = %02X %02X %02X %02X %02X %02X %02X %02X\n",
                    after[0], after[1], after[2], after[3],
                    after[4], after[5], after[6], after[7]);
        std::printf("    want [0..7] = %02X %02X %02X %02X %02X %02X %02X %02X\n",
                    srcBlock0[0], srcBlock0[1], srcBlock0[2], srcBlock0[3],
                    srcBlock0[4], srcBlock0[5], srcBlock0[6], srcBlock0[7]);
    }
    assert(std::memcmp(after, srcBlock0, pom2::Disk35Image::kBlockBytes) == 0);
    assert(dst.hasUnsavedChanges());

    fs::remove(srcPath);
    fs::remove(dstPath);
    std::printf("  ok: writeFlux round-trips one 512-byte block end-to-end\n");
}

// Same setup as the round-trip test, but the destination image has
// write-back disabled — the splice must NOT mutate the underlying
// blocks. Confirms the gating in `Sony35Drive::writeFlux` honours
// the host's write-protect opt-out.
// ─────────────────────────────────────────────────────────────────────────
// Bug hunt #4 · #1 — a write laid down at the CONTROLLER's bit period must
// survive, and it must not eat every ~23rd bit.
//
// `Sony35Drive::writeFlux` used to quantise every flux stamp onto the
// ENCODER's cell grid: cell = round((t - revStart) * n / period). That grid
// is 14.6224 IWM ticks wide on track 0 (74558 cells over 1090215 ticks),
// while the IWM lays one bit every `2 * half_window_size()` ticks — 14 in
// the mode the read path decodes, 28/32/16 otherwise (MAME iwm.cpp:335-347 @ mame0289).
// 14 != 14.6224, so two consecutive written bits collided into one cell
// roughly every 23 bits and 4 % of the stream was silently deleted: no
// sector on the track decoded afterwards, and the sector aimed at was
// destroyed. The read path never showed it because its window walker
// re-syncs on every transition.
//
// The regression this pins is exactly the one the round-trip test above
// could not see: that test generates its flux AT the cell period, the one
// rate the broken mapping inverted cleanly.
void testWriteFluxAtControllerBitPeriod()
{
    const std::string srcPath = makeRaw800k(0xC1);
    pom2::Disk35Image src;
    assert(src.loadFile(srcPath));
    {
        uint8_t pattern[pom2::Disk35Image::kBlockBytes];
        for (int i = 0; i < pom2::Disk35Image::kBlockBytes; ++i) {
            pattern[i] = static_cast<uint8_t>(0x5A + (i & 0x1F));
        }
        src.setWriteBackEnabled(true);
        assert(src.writeBlock(0, pattern));
    }
    pom2::Sony35Drive srcDrv;
    srcDrv.setImage(&src);
    srcDrv.notifyMediaChange();
    const auto cells  = srcDrv.debugCellStream();
    const int  ncells = srcDrv.cellsPerRev();
    assert(static_cast<int>(cells.size()) == ncells);

    // The controller's own bit period, not the medium's cell period. 14 is
    // what `IWMDevice::halfWindowSize()` doubles to in the mode the //c+
    // firmware uses; the deleted-bit failure appears at every value.
    for (int64_t bitTicks : { int64_t{14}, int64_t{16}, int64_t{28} }) {
        // At 16 and 28 ticks a turn holds fewer bits than the source track:
        // what does not fit is not written, as a head writing on would lay it
        // over its own first sectors (`iicplus_format35`).
        const int bits = static_cast<int>(
            std::min<int64_t>(ncells, srcDrv.ticksPerRev() / bitTicks));
        std::vector<int64_t> flux;
        flux.reserve(static_cast<size_t>(ncells) / 4);
        for (int i = 0; i < bits; ++i) {
            if (cells[i]) flux.push_back(static_cast<int64_t>(i) * bitTicks);
        }

        const std::string dstPath = makeRaw800k(0x00);
        pom2::Disk35Image dst;
        assert(dst.loadFile(dstPath));
        dst.setWriteBackEnabled(true);
        pom2::Sony35Drive dstDrv;
        dstDrv.setImage(&dst);
        dstDrv.notifyMediaChange();

        uint8_t srcBlock0[pom2::Disk35Image::kBlockBytes];
        uint8_t before[pom2::Disk35Image::kBlockBytes];
        assert(src.readBlock(0, srcBlock0));
        assert(dst.readBlock(0, before));
        assert(std::memcmp(srcBlock0, before,
                           pom2::Disk35Image::kBlockBytes) != 0);

        dstDrv.writeFlux(/*startTick*/ 0,
                         /*endTick  */ static_cast<int64_t>(bits) * bitTicks,
                         flux.data(),
                         static_cast<int>(flux.size()),
                         /*revStartTick*/ 0,
                         bitTicks);

        // Every block whose sector fits has to land, not just block 0 —
        // the old code left 11 of 12 sectors readable and destroyed one, so
        // a block-0-only assertion would have passed 11 times out of 12.
        // The others keep the image's own contents.
        pom2::Disk35Image old;
        assert(old.loadFile(dstPath));
        int landed = 0;
        for (int blk = 0; blk < 12; ++blk) {
            uint8_t want[pom2::Disk35Image::kBlockBytes];
            uint8_t got [pom2::Disk35Image::kBlockBytes];
            assert(src.readBlock(blk, want));
            assert(dst.readBlock(blk, got));
            if (std::memcmp(want, got, sizeof(want)) == 0) { ++landed; continue; }
            assert(old.readBlock(blk, want));
            assert(std::memcmp(want, got, sizeof(want)) == 0);
        }
        const int fits = (bits - (ncells - 12 * 6096)) / 6096;   // after the pregap
        if (landed != fits) {
            std::printf("    bitTicks=%lld: %d of the %d sectors that fit\n",
                        static_cast<long long>(bitTicks), landed, fits);
            assert(false && "a write at the controller bit period was "
                            "corrupted on its way to the medium");
        }
        fs::remove(dstPath);
    }
    fs::remove(srcPath);
    std::printf("  ok: writeFlux round-trips at the controller's bit period "
                "(14/16/28 ticks)\n");
}

void testFluxWriteBackWriteProtect()
{
    const std::string srcPath = makeRaw800k(0xD2);
    pom2::Disk35Image src;
    assert(src.loadFile(srcPath));
    src.setWriteBackEnabled(true);
    {
        uint8_t pattern[pom2::Disk35Image::kBlockBytes];
        std::memset(pattern, 0x77, sizeof(pattern));
        assert(src.writeBlock(0, pattern));
    }
    pom2::Sony35Drive srcDrv;
    srcDrv.setImage(&src);
    srcDrv.notifyMediaChange();
    const auto cells  = srcDrv.debugCellStream();
    const int  ncells = srcDrv.cellsPerRev();
    const int64_t per = srcDrv.ticksPerRev();   // ticks, like the read side
    std::vector<int64_t> flux;
    for (int i = 0; i < ncells; ++i) {
        if (cells[i]) flux.push_back((static_cast<int64_t>(i) * per) / ncells);
    }

    const std::string dstPath = makeRaw800k(0x33);
    pom2::Disk35Image dst;
    assert(dst.loadFile(dstPath));
    // Intentionally leave write-back DISABLED. isWriteProtected()
    // will return true → writeFlux must be a no-op.
    pom2::Sony35Drive dstDrv;
    dstDrv.setImage(&dst);
    dstDrv.notifyMediaChange();
    uint8_t before[pom2::Disk35Image::kBlockBytes];
    assert(dst.readBlock(0, before));

    dstDrv.writeFlux(0, per, flux.data(),
                     static_cast<int>(flux.size()), 0, /*bitPeriodTicks*/ 0);

    uint8_t after[pom2::Disk35Image::kBlockBytes];
    assert(dst.readBlock(0, after));
    assert(std::memcmp(before, after, sizeof(before)) == 0);
    assert(!dst.hasUnsavedChanges());

    fs::remove(srcPath);
    fs::remove(dstPath);
    std::printf("  ok: writeFlux honours write-protect (no image mutation)\n");
}

int main()
{
    std::printf("\n[SmartPort 3.5\" Phase 1 smoke]\n");
    testImageLoadRaw();
    testImageRefusesWrongSize();
    testSony35CapturedSenseLines();
    testSony35SenseEmptySlot();
    testSony35SenseWithDisk();
    testSony35MotorStrobe();
    testHubRecalcIntDrive();
    testHubRecalc35External();
    testIwmForwardsPhases();
    testGcrEncoderShape();
    testGcrEncoderZones();
    testGcrInterleaveAndFormatByte();
    testRevolutionAnchorBelongsToTheDisk();
    testIwmReadsGcrSyncByte();
    testFluxWriteBackRoundTrip();
    testWriteFluxAtControllerBitPeriod();
    testFluxWriteBackWriteProtect();
    std::printf("[SmartPort 3.5\" Phase 1 smoke] ALL PASS\n");
    return 0;
}
