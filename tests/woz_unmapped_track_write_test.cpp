// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

// STORAGE-012: a write to a quarter-track the WOZ does not carry.
//
// Applesauce leaves a half-used disk's empty tracks out of TMAP ($FF). The
// WOZ branch of DiskImage::writeFlux used to `return` on such a track: no
// dirty flag, no error, and INIT / FORMAT failed its verify, so the disk
// could never be reformatted. Real media takes the write, and MAME creates
// the track on save. writeFlux now adds a TRKS slot (allocateWozTrack).
//
// Pinned here, for WOZ2 and WOZ1: the write lands, survives saveDirty and a
// reload (TMAP points at the new slot, the old track is untouched), a chunk
// after TRKS keeps its bytes, and a physically write-protected image is
// still never mutated. The new record is mapped at both neighbours too.

#include "TestTempPath.h"
#include "DiskImage.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

int failures = 0;
void expect(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}

void putU32(std::vector<uint8_t>& o, uint32_t v)
{
    for (int i = 0; i < 4; ++i) o.push_back(uint8_t(v >> (8 * i)));
}
void putU16(std::vector<uint8_t>& o, uint16_t v)
{
    o.push_back(uint8_t(v)); o.push_back(uint8_t(v >> 8));
}
void addChunk(std::vector<uint8_t>& woz, const char* id, const std::vector<uint8_t>& p)
{
    woz.insert(woz.end(), id, id + 4);
    putU32(woz, uint32_t(p.size()));
    woz.insert(woz.end(), p.begin(), p.end());
}

const std::vector<uint8_t> kMeta = {'t','i','t','l','e','\t','P','O','M','2','\n'};
constexpr uint32_t kBits = 200;

std::vector<uint8_t> header(const char* magic)
{
    std::vector<uint8_t> woz(magic, magic + 4);
    woz.insert(woz.end(), {0xFF, 0x0A, 0x0D, 0x0A});
    putU32(woz, 0);                                   // CRC unchecked
    return woz;
}

std::vector<uint8_t> info(uint8_t version, bool writeProtected)
{
    std::vector<uint8_t> i(60, 0);
    i[0] = version; i[1] = 1; i[2] = writeProtected ? 1 : 0;
    for (int k = 5; k < 37; ++k) i[k] = ' ';
    if (version >= 2) { i[37] = 1; i[39] = 32; i[44] = 1; }  // largest_track 1 block
    return i;
}

// WOZ2: track 0 only (one 512-byte block at block 3), META after TRKS.
std::vector<uint8_t> buildWoz2(bool writeProtected)
{
    auto woz = header("WOZ2");
    addChunk(woz, "INFO", info(2, writeProtected));
    std::vector<uint8_t> tmap(160, 0xFF);
    tmap[0] = 0;
    addChunk(woz, "TMAP", tmap);
    std::vector<uint8_t> trks;
    putU16(trks, 3); putU16(trks, 1); putU32(trks, kBits);
    trks.resize(160 * 8, 0);
    std::vector<uint8_t> block(512, 0);
    block[0] = 0x80;                                  // one flux event, cell 0
    trks.insert(trks.end(), block.begin(), block.end());
    addChunk(woz, "TRKS", trks);
    assert(woz.size() == 2048);                       // TRKS ends on a block
    addChunk(woz, "META", kMeta);
    return woz;
}

// WOZ1: one 6656-byte slot for track 0, META after TRKS.
std::vector<uint8_t> buildWoz1()
{
    auto woz = header("WOZ1");
    addChunk(woz, "INFO", info(1, false));
    std::vector<uint8_t> tmap(160, 0xFF);
    tmap[0] = 0;
    addChunk(woz, "TMAP", tmap);
    std::vector<uint8_t> slot(6656, 0);
    slot[0] = 0x80;
    slot[6646] = uint8_t((kBits + 7) / 8);
    slot[6648] = uint8_t(kBits);
    slot[6650] = 0xFF; slot[6651] = 0xFF;
    addChunk(woz, "TRKS", slot);
    addChunk(woz, "META", kMeta);
    return woz;
}

std::string writeTemp(const std::vector<uint8_t>& bytes, const std::string& tag)
{
    const auto p = pom2test::tempDir() / ("pom2_woz_unmapped_" + tag + ".woz");
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    return p.string();
}

std::vector<uint8_t> readFile(const std::string& path)
{
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

void checkFormat(const char* name, const std::vector<uint8_t>& woz)
{
    std::printf("-- %s\n", name);
    const auto path = writeTemp(woz, name);
    constexpr int kQt = 8;                            // track 2: TMAP $FF
    const int cyc = 8;
    {
        DiskImage img;
        expect(img.loadFile(path), "load");
        img.setWriteBackEnabled(true);
        expect(img.trackPeriod(kQt) == 0, "track 2 starts absent");
        const int64_t ts = 100 * cyc + cyc / 2;
        int64_t transitions[1] = { ts };
        img.writeFlux(kQt, 0, int64_t(kBits) * cyc, 1, transitions);
        expect(img.trackPeriod(kQt) == int(kBits) * cyc,
               "the new track takes the image's track length");
        const auto& flux = img.fluxEvents(kQt);
        expect(flux.size() == 1 && flux[0] == ts, "the write landed on track 2");
        expect(img.hasUnsavedChanges(), "the write marks the image dirty");
        expect(img.saveDirty(), "saveDirty");
    }
    DiskImage back;
    expect(back.loadFile(path), "reload");
    const auto& flux = back.fluxEvents(kQt);
    expect(flux.size() == 1 && flux[0] == 100 * cyc + cyc / 2,
           "track 2 survives save + reload");
    const auto& t0 = back.fluxEvents(0);
    expect(back.trackPeriod(0) == int(kBits) * cyc && t0.size() == 1 && t0[0] == cyc / 2,
           "track 0 untouched");
    expect(back.trackPeriod(kQt + 4) == 0, "track 3 still absent");
    const auto bytes = readFile(path);
    const auto it = std::search(bytes.begin(), bytes.end(), kMeta.begin(), kMeta.end());
    expect(it != bytes.end() && std::equal(it - 8, it - 4, "META"),
           "the chunk after TRKS kept its bytes");
}

void checkWriteProtected()
{
    std::printf("-- write-protected WOZ2\n");
    const auto path = writeTemp(buildWoz2(true), "wp");
    const auto before = readFile(path);
    DiskImage img;
    expect(img.loadFile(path), "load wp");
    img.setWriteBackEnabled(true);
    int64_t transitions[1] = { 804 };
    img.writeFlux(8, 0, int64_t(kBits) * 8, 1, transitions);
    expect(img.trackPeriod(8) == 0, "a protected disk gains no track");
    expect(!img.hasUnsavedChanges(), "a protected disk stays clean");
    expect(readFile(path) == before, "a protected file is untouched");
}

}  // namespace

// A blank disk: a map with no entry. It was refused ("no usable whole
// tracks"), so nothing could ever format it (AppleWin GH#1086).
void checkBlank()
{
    std::vector<uint8_t> woz = header("WOZ2");
    addChunk(woz, "INFO", info(2, false));
    addChunk(woz, "TMAP", std::vector<uint8_t>(160, 0xFF));
    addChunk(woz, "TRKS", std::vector<uint8_t>(160 * 8, 0));
    expect(woz.size() % 512 == 0, "blank: TRKS ends on a block");
    const std::string path = writeTemp(woz, "blank");
    {
        DiskImage img;
        img.setWriteBackEnabled(true);
        expect(img.loadFile(path), "blank: mounts");
        expect(img.trackPeriod(17 * 4) == 0, "blank: no track under the head");
        const int64_t pulses[3] = {80, 160, 240};
        img.writeFlux(17 * 4, 0, 320, 3, pulses, 0);
        expect(img.trackPeriod(17 * 4) == DiskImage::kTurnLssCycles, "blank: the written track is one turn");
        expect(img.saveDirty(), "blank: saves");
    }
    DiskImage again;
    expect(again.loadFile(path) && again.trackPeriod(17 * 4) == DiskImage::kTurnLssCycles &&
           again.trackPeriod(0) == 0, "blank: and reloads with that track only");
    // The first write off a whole track: POM2 saved that disk and then refused
    // to mount it (2026-12-14).
    {
        const std::string quarter = writeTemp(woz, "quarter");
        DiskImage img;
        img.setWriteBackEnabled(true);
        expect(img.loadFile(quarter), "quarter: mounts");
        const int64_t pulses[3] = {80, 160, 240};
        img.writeFlux(2, 0, 320, 3, pulses, 0);
        expect(img.saveDirty(), "quarter: saves");
        DiskImage reloaded;
        expect(reloaded.loadFile(quarter) && reloaded.trackPeriod(2) == DiskImage::kTurnLssCycles,
               "quarter: a disk with a half track alone mounts again");
    }
    // A map that names a record which is not there is damage, not a blank.
    std::vector<uint8_t> bad = header("WOZ2");
    addChunk(bad, "INFO", info(2, false));
    addChunk(bad, "TMAP", std::vector<uint8_t>(160, 0x00));
    addChunk(bad, "TRKS", std::vector<uint8_t>(160 * 8, 0));
    DiskImage damaged;
    expect(!damaged.loadFile(writeTemp(bad, "nowhere")), "a map to empty records is still refused");
}

// A quarter-track mapped to an all-zero TRK record mounts as absent. A write
// to ANOTHER absent quarter-track took that record as free, and after the
// save both map entries named it: the blank track came back holding the new
// track's data (bug hunt 2026-12-19).
void checkEmptyRecordStaysWithItsOwner()
{
    std::vector<uint8_t> f(1536 + 13 * 512, 0);
    auto w16 = [&](size_t o, uint32_t v) { f[o] = uint8_t(v); f[o + 1] = uint8_t(v >> 8); };
    auto w32 = [&](size_t o, uint32_t v) { w16(o, v & 0xFFFF); w16(o + 2, v >> 16); };
    std::memcpy(f.data(), "WOZ2\xFF\x0A\x0D\x0A", 8);
    std::memcpy(f.data() + 12, "INFO", 4); w32(16, 60);
    f[20] = 2; f[21] = 1; std::memset(f.data() + 25, ' ', 32); f[57] = 1; f[59] = 32; w16(64, 13);
    std::memcpy(f.data() + 80, "TMAP", 4); w32(84, 160); std::memset(f.data() + 88, 0xFF, 160);
    f[88 + 0] = 0; f[88 + 20] = 1;            // quarter-track 20 -> record 1, all zeros
    std::memcpy(f.data() + 248, "TRKS", 4); w32(252, uint32_t(f.size() - 256));
    w16(256, 3); w16(258, 13); w32(260, 51200);
    std::memset(f.data() + 1536, 0xFF, 6400);
    const std::string path = writeTemp(f, "alias");
    {
        DiskImage img;
        img.setWriteBackEnabled(true);
        expect(img.loadFile(path), "alias: mounts");
        expect(img.trackBitLength(20) == 0 && img.trackBitLength(40) == 0, "alias: both tracks absent");
        const int64_t pulses[3] = {1000, 1016, 1032};
        img.writeFlux(40, 1000, 1048, 3, pulses, 0);
        expect(img.trackBitLength(40) != 0, "alias: the write made the track");
        expect(img.saveDirty(), "alias: saves");
    }
    DiskImage again;
    expect(again.loadFile(path), "alias: mounts again");
    expect(again.trackBitLength(40) != 0, "alias: the written track is there");
    expect(again.trackBitLength(20) == 0, "alias: the other quarter-track is still blank");
}

// INFO+46/+48 are FLUX fields only from INFO version 3 ([B] WOZ 2.1
// reference, INFO). On a v2 INFO, junk there was read as a FLUX map — here one
// that names all 160 records, so no record was free and the write to an
// unmapped track was dropped — and was moved by a grow as a block number.
void checkReservedFluxFieldOnV2(uint8_t fluxBlock)
{
    auto woz = buildWoz2(false);
    woz[20 + 46] = fluxBlock; woz[20 + 47] = 0;       // INFO v2: reserved
    woz[20 + 48] = 1;         woz[20 + 49] = 0;
    for (int q = 0; q < 160; ++q) woz[1544 + size_t(q)] = uint8_t(q);   // block 3 + 8
    const std::string path = writeTemp(woz, "v2flux" + std::to_string(fluxBlock));
    {
        DiskImage img;
        expect(img.loadFile(path), "v2 +46: mounts");
        img.setWriteBackEnabled(true);
        int64_t transitions[1] = { 804 };
        img.writeFlux(8, 0, int64_t(kBits) * 8, 1, transitions);
        expect(img.trackPeriod(8) == int(kBits) * 8, "v2 +46: the unmapped track is added");
        expect(img.saveDirty(), "v2 +46: saves");
    }
    const auto bytes = readFile(path);
    expect(bytes.size() > 70 && std::equal(woz.begin() + 66, woz.begin() + 70, bytes.begin() + 66),
           "v2 +46: the reserved INFO bytes are left as they were");
    DiskImage back;
    expect(back.loadFile(path) && back.fluxEvents(8).size() == 1, "v2 +46: the track reloads");
}

// [B] WOZ 2.1 reference, TMAP: "the data of track 1.00 is actually visible while
// reading from track 0.75 or 1.25". An added track goes to both neighbours,
// unless one has data already; tracks 3/4 apart keep a record each.
void checkNeighbours()
{
    const std::string path = writeTemp(buildWoz2(false), "neighbours");
    const int at[3] = {8, 11, 14};                    // tracks 2, 2.75, 3.5
    {
        DiskImage img;
        img.setWriteBackEnabled(true);
        expect(img.loadFile(path), "neighbours: mounts");
        for (int k = 0; k < 3; ++k) {
            int64_t t[1] = { (20 + 10 * k) * 8 + 4 };
            img.writeFlux(at[k], 0, int64_t(kBits) * 8, 1, t);
        }
        int64_t t[1] = { 90 * 8 + 4 };
        img.writeFlux(1, 0, int64_t(kBits) * 8, 1, t);   // 0.25: track 0 is not its to take
        expect(img.saveDirty(), "neighbours: saves");
    }
    DiskImage back;
    expect(back.loadFile(path), "neighbours: reloads");
    for (int k = 0; k < 3; ++k)
        for (int q = at[k] - 1; q <= at[k] + 1; ++q) {
            const auto& f = back.fluxEvents(q);
            expect(f.size() == 1 && f[0] == (20 + 10 * k) * 8 + 4, "neighbours: a quarter-track off reads the same");
        }
    expect(back.fluxEvents(0).size() == 1 && back.fluxEvents(0)[0] == 4, "neighbours: a track with data is kept");
    expect(back.fluxEvents(1).size() == 1 && back.fluxEvents(2).size() == 1, "neighbours: 0.25 and 0.5 read the write");
    const auto b = readFile(path);
    const uint8_t* m = b.data() + 88;
    expect(m[0] == 0 && m[1] == m[2] && m[1] != 0 && m[7] == m[8] && m[8] == m[9] && m[10] == m[11] &&
           m[11] == m[12] && m[13] == m[14] && m[14] == m[15] && m[8] != m[11] && m[11] != m[14] &&
           m[3] == 0xFF && m[6] == 0xFF && m[16] == 0xFF, "neighbours: the map says so");
}

int main()
{
    checkNeighbours();
    checkFormat("woz2", buildWoz2(false));
    checkFormat("woz1", buildWoz1());
    checkWriteProtected();
    checkBlank();
    checkEmptyRecordStaysWithItsOwner();
    checkReservedFluxFieldOnV2(3);   // read as a map
    checkReservedFluxFieldOnV2(4);   // moved as a block
    std::printf("woz_unmapped_track_write: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
