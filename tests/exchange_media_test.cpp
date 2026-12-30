// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

// exchange_media — ShrinkIt archives and DiskCopy 4.2 images turned into
// mountable disks (NuFxArchive.h, DiskCopy42.h, ExchangeMedia.h).
//
// The oracle for NuFX is NuLib2 3.1 (Andy McFadden, BSD): the fixtures in
// tests/fixtures/nufx/ were written by it from POM2's own content
// (make_fixtures.sh), and what each holds is rebuilt here from the same
// recipe, so a decode is checked against the bytes that went IN, not against
// what this decoder made of them. Beyond the fixtures, the reader was run
// against NuLib2's own extraction of the 82 ShrinkIt archives of the local
// corpus on 2026-11-24 (724 LZW/1, 168 LZW/2 and 356 stored threads, the
// "bad Mac" ones and resource forks included): identical, byte for byte
// (CHANGELOG 2026-11-24).
//
// A2R: synthetic captures laid out from [B] the A2R 2 and 3 references; the
// track that comes out must be exactly one revolution of the flux that went
// in. The real-capture check (Wilderness side B, A2R 2: its converted WOZ
// boots to a screen identical to the WOZ Applesauce made of the same
// capture) needs a disk POM2 may not ship and is in the CHANGELOG.
//
// DiskCopy's checksum is checked against a value worked by hand from [B]
// File Type Note $E0/$0005; the real Apple image the converter was first run
// on (a 1991 developer CD disk) is not redistributable and stays out.

#include "A2rFlux.h"
#include "DiskBuilder.h"
#include "DiskCopy42.h"
#include "TwoImgHeader.h"
#include "ExchangeMedia.h"
#include "TrackstarImage.h"
#include "WozFluxPhase.h"
#include "NuFxArchive.h"
#include "ProDOSDiskFs.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <numeric>
#include <random>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    ++g_fail; } } while (0)

using Bytes = std::vector<uint8_t>;

Bytes readFixture(const char* name)
{
    std::ifstream f(std::string("tests/fixtures/nufx/") + name, std::ios::binary);
    return Bytes{std::istreambuf_iterator<char>(f), {}};
}

// What make_fixtures.sh put in HELLO.TXT.
Bytes helloText()
{
    std::string s;
    for (int i = 0; i < 400; ++i)
        s += "POM2 NUFX FIXTURE LINE " + std::to_string(i) + ": THE QUICK BROWN FOX JUMPS OVER THE LAZY DOG\n";
    return Bytes(s.begin(), s.end());
}

const pom2::nufx::Record* find(const std::vector<pom2::nufx::Record>& recs, const std::string& path)
{
    for (const auto& r : recs)
        if (r.path == path) return &r;
    return nullptr;
}

void testFilesArchive(const char* fixture)
{
    const Bytes archive = readFixture(fixture);
    CHECK(!archive.empty());
    CHECK(pom2::nufx::looksLikeNuFx(archive));
    std::vector<pom2::nufx::Record> recs;
    std::string error;
    CHECK(pom2::nufx::readArchive(archive, recs, error));
    CHECK(recs.size() == 3);
    const auto* hello = find(recs, "HELLO.TXT");
    const auto* data = find(recs, "DATA");
    const auto* note = find(recs, "SUB/NOTE.TXT");   // NuLib2 stores ':' as the separator
    CHECK(hello && data && note);
    if (!hello || !data || !note) return;
    CHECK(hello->data == helloText());   // 28 690 bytes: seven 4 KiB chunks
    CHECK(!hello->isDisk);
    // DATA#062000: BIN at $2000, a seeded random block (Python's MT19937 is
    // not std::mt19937's seeding, so the size and type are what is checked
    // here; the bytes are covered by the archive's v3 thread CRC).
    CHECK(data->data.size() == 5000);
    CHECK(data->fileType == 0x06 && data->auxType == 0x2000);
    const std::string noteText = "A NOTE IN A SUBDIRECTORY\r";
    CHECK(note->data == Bytes(noteText.begin(), noteText.end()));
}

void testBinary2Wrapper()
{
    const Bytes archive = readFixture("files.shk");
    Bytes wrapped(128, 0);
    wrapped[0] = 0x0A;
    wrapped[1] = 0x47;
    wrapped[2] = 0x4C;
    wrapped[18] = 0x02;
    wrapped.insert(wrapped.end(), archive.begin(), archive.end());
    CHECK(pom2::nufx::looksLikeNuFx(wrapped));
    std::vector<pom2::nufx::Record> records;
    std::string error;
    CHECK(pom2::nufx::readArchive(wrapped, records, error));
    wrapped[128 + 47] ^= 1;
    CHECK(!pom2::nufx::readArchive(wrapped, records, error));
    CHECK(error.find("master header") != std::string::npos);
    wrapped[128 + 47] ^= 1;
    wrapped[127] = 1;    // another member follows this archive
    CHECK(!pom2::nufx::looksLikeNuFx(wrapped));
}

void testLzw1Thread()
{
    // HELLO.TXT's first chunk of codes, framed as LZW/1 (make_fixtures.sh).
    const Bytes thread = readFixture("lzw1_thread.bin");
    CHECK(!thread.empty());
    Bytes out;
    std::string error;
    CHECK(pom2::nufx::expandLzw(2, thread.data(), thread.size(), 4096, out, error));
    const Bytes text = helloText();
    CHECK(out == Bytes(text.begin(), text.begin() + 4096));
    // A flipped CRC byte must be caught.
    Bytes bad = thread;
    bad[0] ^= 0x01;
    CHECK(!pom2::nufx::expandLzw(2, bad.data(), bad.size(), 4096, out, error));
    CHECK(error.find("CRC") != std::string::npos);
}

void testDiskArchive()
{
    const Bytes archive = readFixture("disk.sdk");
    std::vector<pom2::exchange::Image> images;
    std::string note, error;
    CHECK(pom2::exchange::convert("disk.sdk", archive, images, note, error));
    CHECK(images.size() == 1);
    if (images.size() != 1) return;
    CHECK(images[0].name == "vol.po");
    CHECK(images[0].bytes.size() == 143360);
    pom2::prodosfs::ProDOSDisk disk;
    CHECK(disk.open(images[0].bytes, error));
    CHECK(disk.volumeName() == "FIXTURE");
    Bytes hello;
    CHECK(disk.readFile("HELLO.TXT", hello, nullptr, error));
    // pom2_prodos put stores a text file with the Apple II's CR line ends.
    Bytes expected = helloText();
    for (auto& c : expected) if (c == '\n') c = '\r';
    CHECK(hello == expected);
}

void testFilesBecomeAVolume()
{
    const Bytes archive = readFixture("files.shk");
    std::vector<pom2::exchange::Image> images;
    std::string note, error;
    CHECK(pom2::exchange::convert("My Files.shk", archive, images, note, error));
    CHECK(images.size() == 1);
    if (images.size() != 1) return;
    CHECK(images[0].name == "My Files.po");
    CHECK(images[0].bytes.size() == 143360);   // fits on a 5.25" volume
    CHECK(note.find("3 files") != std::string::npos);
    pom2::prodosfs::ProDOSDisk disk;
    CHECK(disk.open(images[0].bytes, error));
    CHECK(disk.volumeName() == "MY.FILES");
    CHECK(disk.verify(error));
    Bytes hello, sub;
    pom2::prodosfs::Entry info;
    CHECK(disk.readFile("HELLO.TXT", hello, nullptr, error) && hello == helloText());
    CHECK(disk.readFile("DATA", sub, &info, error));
    CHECK(info.fileType == 0x06 && info.auxType == 0x2000 && sub.size() == 5000);
    CHECK(disk.readFile("SUB/NOTE.TXT", sub, nullptr, error));
    // Booted by mistake, the 5.25" volume says so: POM2's own sector.
    const Bytes sector = pom2::diskbuild::notBootableSector();
    CHECK(std::equal(sector.begin(), sector.end(), images[0].bytes.begin()));
}

void put16(Bytes& v, uint32_t x) { v.push_back(uint8_t(x)); v.push_back(uint8_t(x >> 8)); }
void put32le(Bytes& v, uint32_t x) { put16(v, x & 0xFFFF); put16(v, x >> 16); }

// A NuFX archive of stored files, laid out from [B] File Type Note
// $E0/$8002: version-0 records, the name in the record header, one
// uncompressed data thread each.
Bytes makeArchive(const std::vector<std::pair<std::string, Bytes>>& files)
{
    Bytes a = {0x4E, 0xF5, 0x46, 0xE9, 0x6C, 0xE5, 0, 0};   // "NuFile", master CRC below
    put32le(a, uint32_t(files.size()));
    a.resize(48, 0);
    const uint16_t masterCrc = pom2::nufx::crc16(0, a.data() + 8, 40);
    a[6] = uint8_t(masterCrc);
    a[7] = uint8_t(masterCrc >> 8);
    for (const auto& [name, data] : files) {
        Bytes h = {0x4E, 0xF5, 0x46, 0xD8, 0, 0};            // "NuFX", header CRC below
        put16(h, 58);                                        // attribCount: 56 + the name length word
        put16(h, 0);                                         // record version 0
        put32le(h, 1);                                       // one thread
        put16(h, 1);                                         // ProDOS
        put16(h, '/');                                       // separator
        put32le(h, 0xE3);                                    // access
        put32le(h, 0x04);                                    // TXT
        put32le(h, 0);                                       // aux
        put16(h, 1);                                         // seedling
        h.resize(h.size() + 24, 0);                          // three dates
        put16(h, uint32_t(name.size()));
        h.insert(h.end(), name.begin(), name.end());
        put16(h, 2); put16(h, 0); put16(h, 0); put16(h, 0);  // data fork, stored, no CRC
        put32le(h, uint32_t(data.size()));
        put32le(h, uint32_t(data.size()));
        const uint16_t crc = pom2::nufx::crc16(0, h.data() + 6, h.size() - 6);
        h[4] = uint8_t(crc);
        h[5] = uint8_t(crc >> 8);
        a.insert(a.end(), h.begin(), h.end());
        a.insert(a.end(), data.begin(), data.end());
    }
    return a;
}

void testProdosNames()
{
    // [B] ProDOS TRM § 2.1: a letter, then letters, digits, periods; 15 at most.
    CHECK(pom2::exchange::prodosName("a file name!") == "A.FILE.NAME");
    CHECK(pom2::exchange::prodosName("2nd") == "A2ND");
    CHECK(pom2::exchange::prodosName("averyveryverylongname") == "AVERYVERYVERYLO");
    CHECK(pom2::exchange::prodosName("...") == "A");
}

void testManyTopLevelNamesGoInAFolder()
{
    // [B] ProDOS TRM § B.2.2: the volume directory holds 51 entries and
    //     cannot grow. 60 files at the top of an archive go into one folder.
    std::vector<std::pair<std::string, Bytes>> files;
    for (int i = 0; i < 60; ++i) {
        const std::string text = "FILE " + std::to_string(i) + "\r";
        files.push_back({"F" + std::to_string(i), Bytes(text.begin(), text.end())});
    }
    // Two names that fold to the same ProDOS name keep both files.
    files.push_back({"same name", Bytes{1}});
    files.push_back({"SAME NAME", Bytes{2}});
    const Bytes archive = makeArchive(files);
    std::vector<pom2::exchange::Image> images;
    std::string note, error;
    CHECK(pom2::exchange::convert("Many.shk", archive, images, note, error));
    CHECK(images.size() == 1);
    if (images.size() != 1) return;
    pom2::prodosfs::ProDOSDisk disk;
    CHECK(disk.open(images[0].bytes, error));
    CHECK(disk.verify(error));
    std::vector<pom2::prodosfs::Entry> root, inside;
    CHECK(disk.list("", root, error));
    CHECK(root.size() == 1 && root[0].isDirectory && root[0].name == "MANY");
    CHECK(disk.list("MANY", inside, error));
    CHECK(inside.size() == 62);
    Bytes data;
    CHECK(disk.readFile("MANY/F59", data, nullptr, error));
    CHECK(std::string(data.begin(), data.end()) == "FILE 59\r");
    Bytes a, b;
    CHECK(disk.readFile("MANY/SAME.NAME", a, nullptr, error) && a == Bytes{1});
    CHECK(disk.readFile("MANY/SAME.NAME.2", b, nullptr, error) && b == Bytes{2});
}

void testBigArchiveGrowsTheVolume()
{
    // 300 KB of files do not fit 140 KB: the next size up, 800 KB, is used.
    std::vector<std::pair<std::string, Bytes>> files;
    for (int i = 0; i < 3; ++i) files.push_back({"BIG" + std::to_string(i), Bytes(100000, uint8_t(i))});
    std::vector<pom2::exchange::Image> images;
    std::string note, error;
    CHECK(pom2::exchange::convert("big.shk", makeArchive(files), images, note, error));
    CHECK(images.size() == 1 && images[0].bytes.size() == 819200 && images[0].name == "big.po");
}

void putBe32(Bytes& v, std::size_t at, uint32_t x)
{
    v[at] = uint8_t(x >> 24); v[at + 1] = uint8_t(x >> 16); v[at + 2] = uint8_t(x >> 8); v[at + 3] = uint8_t(x);
}

uint32_t be32At(const Bytes& b, size_t at)
{
    return uint32_t(b[at]) << 24 | uint32_t(b[at + 1]) << 16 | uint32_t(b[at + 2]) << 8 | b[at + 3];
}

void testDiskCopy()
{
    // [B] Worked by hand: $1234 -> ror -> $0000091A; + $5678 = $00005F92 -> ror -> $00002FC9.
    const uint8_t words[4] = {0x12, 0x34, 0x56, 0x78};
    CHECK(pom2::diskcopy42::checksum(words, 4) == 0x00002FC9u);

    // An 800 KB image: a header, the blocks, 12 tag bytes a block.
    Bytes blocks(819200);
    std::mt19937 rng(42);
    for (auto& b : blocks) b = uint8_t(rng());
    Bytes tags(1600 * 12);
    for (auto& b : tags) b = uint8_t(rng());
    Bytes file(pom2::diskcopy42::kHeaderBytes, 0);
    const std::string name = "Test Disk";
    file[0] = uint8_t(name.size());
    std::copy(name.begin(), name.end(), file.begin() + 1);
    putBe32(file, 64, 819200);
    putBe32(file, 68, uint32_t(tags.size()));
    putBe32(file, 72, pom2::diskcopy42::checksum(blocks.data(), blocks.size()));
    putBe32(file, 76, pom2::diskcopy42::checksum(tags.data() + 12, tags.size() - 12));
    file[80] = 1;      // 800 KB
    file[81] = 0x24;   // Apple II GCR format byte
    file[82] = 0x01;
    file[83] = 0x00;
    file.insert(file.end(), blocks.begin(), blocks.end());
    file.insert(file.end(), tags.begin(), tags.end());

    CHECK(pom2::diskcopy42::looksLikeDiskCopy42(file));
    CHECK(pom2::diskcopy42::diskName(file) == "Test Disk");
    CHECK(pom2::exchange::isExchangeFile("disk.image", file));
    CHECK(!pom2::exchange::isExchangeFile("disk.image", blocks));   // a raw .image is not converted
    std::vector<pom2::exchange::Image> images;
    std::string note, error;
    // Format byte $24, "800K Apple II disk": the blocks go into a 2IMG of
    // POM2's own whose creator chunk keeps the byte (TwoImgHeader.h).
    CHECK(pom2::exchange::convert("Disk.dc42", file, images, note, error));
    CHECK(images.size() == 1 && images[0].name == "Disk.2mg");
    CHECK(note.find("Test Disk") != std::string::npos);
    if (images.size() == 1 && images[0].bytes.size() > 64 + 819200) {
        const Bytes& img = images[0].bytes;
        CHECK(std::equal(img.begin(), img.begin() + 4, "2IMG") && std::equal(img.begin() + 4, img.begin() + 8, "POM2"));
        CHECK(Bytes(img.begin() + 64, img.begin() + 64 + 819200) == blocks);
        CHECK(pom2::twoImgDataLength(img.data()) == 819200);
        CHECK(pom2::twoImgDiskCopyFormatByte(img.data(), 64, img.data() + 64 + 819200,
                                             img.size() - 64 - 819200, 64 + 819200) == 0x24);
        const std::string comment(img.begin() + 64 + 819200, img.end() - 6);
        CHECK(comment.find("format byte $24") != std::string::npos);
    }
    // [B] Apple FTN $E0/$0005: some programs summed the first twelve tag bytes too.
    Bytes whole = file;
    putBe32(whole, 76, pom2::diskcopy42::checksum(tags.data(), tags.size()));
    CHECK(be32At(whole, 76) != be32At(file, 76));
    CHECK(pom2::exchange::convert("Whole.dc42", whole, images, note, error));
    whole[79] ^= 1;    // and a sum that is neither is still damage
    CHECK(!pom2::exchange::convert("Whole.dc42", whole, images, note, error));
    // $22 says nothing the volume does not: a plain .po, as before.
    Bytes mac = file;
    mac[81] = 0x22;
    CHECK(pom2::diskcopy42::formatByte(mac) == 0x22 && pom2::diskcopy42::diskFormat(mac) == 1);
    CHECK(pom2::exchange::convert("Mac.dc42", mac, images, note, error));
    CHECK(images.size() == 1 && images[0].name == "Mac.po" && images[0].bytes == blocks);

    constexpr uint32_t mfmBytes = 720 * 1024;
    Bytes tagless(file.begin(), file.begin() + pom2::diskcopy42::kHeaderBytes + mfmBytes);
    tagless[80] = 2;  // 720 KB MFM has no sector tags
    tagless[81] = 0x22;
    putBe32(tagless, 64, mfmBytes);
    putBe32(tagless, 68, 0);
    putBe32(tagless, 72, pom2::diskcopy42::checksum(blocks.data(), mfmBytes));
    putBe32(tagless, 76, 0);
    CHECK(pom2::exchange::convert("Disk.dc42", tagless, images, note, error));
    Bytes wrong = tagless;
    for (uint8_t format : {1, 4}) {
        wrong[80] = format;
        CHECK(!pom2::exchange::isExchangeFile("wrong.image", wrong));
        CHECK(!pom2::exchange::convert("wrong.dc42", wrong, images, note, error));
    }
    wrong = tagless;
    putBe32(wrong, 68, 12);
    wrong.resize(wrong.size() + 12);
    CHECK(!pom2::exchange::convert("mfm-tags.dc42", wrong, images, note, error));
    wrong = file;
    wrong.resize(wrong.size() - 12);
    putBe32(wrong, 68, uint32_t(tags.size() - 12));
    CHECK(!pom2::diskcopy42::looksLikeDiskCopy42(wrong));
    putBe32(tagless, 76, 1);
    CHECK(!pom2::exchange::convert("Disk.dc42", tagless, images, note, error));
    CHECK(error.find("checksum") != std::string::npos);

    // The first block's 12 tag bytes are outside the tag checksum.
    Bytes firstTag = file;
    firstTag[pom2::diskcopy42::kHeaderBytes + 819200] ^= 0xFF;
    CHECK(pom2::exchange::convert("Disk.dc42", firstTag, images, note, error));
    // Any other changed byte is caught.
    Bytes badData = file;
    badData[pom2::diskcopy42::kHeaderBytes + 1000] ^= 0x01;
    CHECK(!pom2::exchange::convert("Disk.dc42", badData, images, note, error));
    Bytes badTag = file;
    badTag[pom2::diskcopy42::kHeaderBytes + 819200 + 100] ^= 0x01;
    CHECK(!pom2::exchange::convert("Disk.dc42", badTag, images, note, error));
    Bytes truncated(file.begin(), file.end() - 1);
    CHECK(!pom2::diskcopy42::looksLikeDiskCopy42(truncated));
}

std::vector<uint32_t> randomRevolution(uint32_t seed, uint32_t ticksPerCell)
{
    // ~200 ms of 4, 8 and 12 µs intervals (1, 2 and 3 cells), in ticks.
    std::mt19937 rng(seed);
    std::vector<uint32_t> rev;
    uint64_t total = 0;
    const uint64_t target = 200000ull * ticksPerCell / 4;   // 200 ms: 4 µs is ticksPerCell ticks
    while (total < target) {
        const uint32_t d = ticksPerCell * (1 + rng() % 3);
        rev.push_back(d);
        total += d;
    }
    return rev;
}

// 1.25 turns of `rev`, starting `offset` transitions in, as A2R flux bytes.
Bytes captureBytes(const std::vector<uint32_t>& rev, std::size_t offset)
{
    Bytes out;
    const std::size_t count = rev.size() + rev.size() / 4;
    for (std::size_t i = 0; i < count; ++i) {
        uint32_t v = rev[(offset + i) % rev.size()];
        while (v >= 255) { out.push_back(255); v -= 255; }
        out.push_back(uint8_t(v));
    }
    return out;
}

void chunk(Bytes& f, const char* id, const Bytes& data)
{
    f.insert(f.end(), id, id + 4);
    put32le(f, uint32_t(data.size()));
    f.insert(f.end(), data.begin(), data.end());
}

// The WOZ flux track that quarter track `qt` maps to, as intervals in ticks.
bool wozFluxTrack(const Bytes& woz, int qt, std::vector<uint32_t>& deltas, int& index)
{
    auto rd16 = [&](std::size_t o) { return uint32_t(woz[o] | (woz[o + 1] << 8)); };
    auto rd32 = [&](std::size_t o) { return rd16(o) | (rd16(o + 2) << 16); };
    const std::size_t flux = std::size_t(rd16(66)) * 512;
    if (flux + 168 > woz.size() || std::memcmp(woz.data() + flux, "FLUX", 4) != 0) return false;
    // The map's 160 bytes and no more: [D] wozardry 2.2.0 refuses any other
    // length, MAME as_dsk.cpp save_tracks @ mame0289 writes that one.
    if (rd32(flux + 4) != 160) return false;
    index = woz[flux + 8 + qt];
    if (index == 0xFF) return true;
    const std::size_t at = std::size_t(rd16(256 + index * 8)) * 512, bytes = rd32(256 + index * 8 + 4);
    deltas.clear();
    uint32_t v = 0;
    for (std::size_t i = 0; i < bytes; ++i) {
        v += woz[at + i];
        if (woz[at + i] != 255) { deltas.push_back(v); v = 0; }
    }
    return true;
}

// `got` is `want` turned: the same intervals from some starting point.
bool isRotation(const std::vector<uint32_t>& got, const std::vector<uint32_t>& want)
{
    if (got.size() != want.size() || got.empty()) return false;
    for (std::size_t start = 0; start < want.size(); ++start) {
        bool same = true;
        for (std::size_t i = 0; i < got.size() && same; ++i) same = got[i] == want[(start + i) % want.size()];
        if (same) return true;
    }
    return false;
}

void testA2r2()
{
    // [B] A2R 2: "A2R2" FF 0A 0D 0A; INFO (36 bytes, disk type at +33);
    //     STRM: location, type, u32 length, u32 loop point, data; $FF ends.
    const auto rev0 = randomRevolution(7, 32), rev8 = randomRevolution(8, 32);
    Bytes f = {'A', '2', 'R', '2', 0xFF, 0x0A, 0x0D, 0x0A};
    Bytes info(36, 0);
    info[0] = 1;
    info[33] = 1;      // 5.25"
    info[34] = 1;      // write-protected
    chunk(f, "INFO", info);
    Bytes strm;
    for (auto [qt, rev, offset] : {std::tuple<int, const std::vector<uint32_t>*, std::size_t>{0, &rev0, 1234},
                                   {8, &rev8, 40000}}) {
        const Bytes data = captureBytes(*rev, offset);
        strm.push_back(uint8_t(qt));
        strm.push_back(1);                  // timing
        put32le(strm, uint32_t(data.size()));
        put32le(strm, 0);                   // no loop point: the nominal turn, refined
        strm.insert(strm.end(), data.begin(), data.end());
    }
    strm.push_back(0xFF);
    chunk(f, "STRM", strm);

    CHECK(pom2::exchange::isExchangeFile("Game.A2R", f));
    std::vector<pom2::exchange::Image> images;
    std::string note, error;
    CHECK(pom2::exchange::convert("Game.a2r", f, images, note, error));
    CHECK(images.size() == 1);
    if (images.size() != 1) return;
    const Bytes& woz = images[0].bytes;
    CHECK(images[0].name == "Game.woz");
    CHECK(std::memcmp(woz.data(), "WOZ2", 4) == 0);
    CHECK(woz[20] == 3 && woz[21] == 1 && woz[22] == 1);   // INFO v3, 5.25", the capture's notch
    CHECK(note.find("2 tracks") != std::string::npos && note.find("repeats") != std::string::npos);
    std::vector<uint32_t> d;
    int index = -1;
    CHECK(wozFluxTrack(woz, 0, d, index) && index == 0 && isRotation(d, rev0));
    CHECK(wozFluxTrack(woz, 8, d, index) && index == 1 && isRotation(d, rev8));
    // A whole track also answers the quarter tracks beside it; 2 is between none.
    CHECK(wozFluxTrack(woz, 1, d, index) && index == 0);
    CHECK(wozFluxTrack(woz, 7, d, index) && index == 1);
    CHECK(wozFluxTrack(woz, 9, d, index) && index == 1);
    CHECK(wozFluxTrack(woz, 2, d, index) && index == 0xFF);
    CHECK(wozFluxTrack(woz, 20, d, index) && index == 0xFF);
    // TMAP sends every quarter track to FLUX.
    CHECK(std::all_of(woz.begin() + 88, woz.begin() + 248, [](uint8_t v) { return v == 0xFF; }));

    // A 3.5" capture is refused by name.
    Bytes disk35 = f;
    disk35[8 + 8 + 33] = 2;
    CHECK(!pom2::exchange::convert("Game.a2r", disk35, images, note, error));
    CHECK(error.find("3.5") != std::string::npos);
}

// A formatted revolution, one interval a transition: `sectors` sectors, 16 as
// DOS 3.3 writes them (D5 AA 96, 343 nibbles) or 13 as DOS 3.2 (D5 AA B5,
// 411), the data any nibbles that check. `damaged` moves one transition in
// that sector's data field, which is what a speck does to one pass.
std::vector<uint32_t> formattedRevolution(int sectors, int damaged, int alsoDamaged = -1,
                                          int alternate = -1, uint8_t addressTail = 0xEB)
{
    static const uint8_t six[64] = {
        0x96,0x97,0x9A,0x9B,0x9D,0x9E,0x9F,0xA6,0xA7,0xAB,0xAC,0xAD,0xAE,0xAF,0xB2,0xB3,
        0xB4,0xB5,0xB6,0xB7,0xB9,0xBA,0xBB,0xBC,0xBD,0xBE,0xBF,0xCB,0xCD,0xCE,0xCF,0xD3,
        0xD6,0xD7,0xD9,0xDA,0xDB,0xDC,0xDD,0xDE,0xDF,0xE5,0xE6,0xE7,0xE9,0xEA,0xEB,0xEC,
        0xED,0xEE,0xEF,0xF2,0xF3,0xF4,0xF5,0xF6,0xF7,0xF9,0xFA,0xFB,0xFC,0xFD,0xFE,0xFF};
    static const uint8_t five[32] = {
        0xAB,0xAD,0xAE,0xAF,0xB5,0xB6,0xB7,0xBA,0xBB,0xBD,0xBE,0xBF,0xD6,0xD7,0xDA,0xDB,
        0xDD,0xDE,0xDF,0xEA,0xEB,0xED,0xEE,0xEF,0xF5,0xF6,0xF7,0xFA,0xFB,0xFD,0xFE,0xFF};
    const bool dos33 = sectors == 16;
    std::vector<uint32_t> rev;
    uint32_t gap = 0;
    auto bit = [&](int one) { gap += 32; if (one) { rev.push_back(gap); gap = 0; } };
    auto nibble = [&](uint8_t v) { for (int b = 7; b >= 0; --b) bit((v >> b) & 1); };
    auto sync = [&](int count) { for (int i = 0; i < count; ++i) { nibble(0xFF); bit(0); bit(0); } };
    auto pair = [&](int v) { nibble(uint8_t((v >> 1) | 0xAA)); nibble(uint8_t(v | 0xAA)); };
    uint32_t seed = 12345;
    for (int s = 0; s < sectors; ++s) {
        sync(dos33 ? 20 : 14);
        nibble(0xD5); nibble(0xAA); nibble(dos33 ? 0x96 : 0xB5);
        pair(254); pair(3); pair(s); pair(254 ^ 3 ^ s);
        nibble(0xDE); nibble(0xAA); nibble(addressTail);
        sync(5);
        nibble(0xD5); nibble(0xAA); nibble(0xAD);
        const std::size_t data = rev.size();
        uint8_t sum = 0;
        for (int i = 0, n = dos33 ? 342 : 410; i < n; ++i) {
            seed = seed * 1103515245u + 12345u;
            const uint8_t v = uint8_t(((seed >> 16) & (dos33 ? 63 : 31)) ^ (s == alternate && i == 0));
            sum ^= v;
            nibble(dos33 ? six[v] : five[v]);
        }
        nibble(dos33 ? six[sum] : five[sum]);
        if (s == damaged || s == alsoDamaged) {
            // Two cells then one becomes one then two: one 1 moved by a cell.
            std::size_t i = data + 300;
            while (!(rev[i] == 64 && rev[i + 1] == 32)) ++i;
            std::swap(rev[i], rev[i + 1]);
        }
        nibble(0xDE); nibble(0xAA); nibble(0xEB);
    }
    sync(10);
    return rev;
}

// Several captures of one track: the longest is kept unless a sector in it does
// not check and another reads better (Accolade's Comics, 2026-12-12).
void testA2rBestCapture()
{
    auto convertTrack = [](const std::vector<std::vector<uint32_t>>& revs, std::string& note,
                           std::vector<uint32_t>& track, bool oneCapture = false,
                           std::size_t offset = 700, uint32_t* phase = nullptr,
                           bool useNeighbor = false, std::size_t neighborShift = 0) {
        Bytes f = {'A', '2', 'R', '2', 0xFF, 0x0A, 0x0D, 0x0A};
        Bytes info(36, 0);
        info[0] = 1;
        info[33] = 1;
        info[35] = phase != nullptr;
        chunk(f, "INFO", info);
        Bytes strm;
        std::size_t extra = 100 * revs.size();   // the first capture is the longest
        bool first = true;
        for (const auto& rev : revs) {
            const bool neighbor = useNeighbor && !first;
            const auto start = offset + (neighbor ? neighborShift : 0);
            Bytes data;
            if (oneCapture) {
                for (const auto& pass : revs) data.insert(data.end(), pass.begin(), pass.end());
                data.insert(data.end(), revs.back().begin(), revs.back().begin() + 1000);
            } else {
                data = captureBytes(rev, start);
                for (std::size_t i = 0; i < extra; ++i)
                    data.push_back(uint8_t(rev[(start + rev.size() + rev.size() / 4 + i) % rev.size()]));
                extra -= 100;
            }
            strm.push_back(neighbor ? 13 : 12);
            strm.push_back(oneCapture ? 3 : 1);
            put32le(strm, uint32_t(data.size()));
            uint32_t turn = 0;
            for (uint32_t v : rev) turn += v;
            put32le(strm, turn);
            strm.insert(strm.end(), data.begin(), data.end());
            if (oneCapture) break;
            first = false;
        }
        strm.push_back(0xFF);
        chunk(f, "STRM", strm);
        std::vector<pom2::exchange::Image> images;
        std::string error;
        int index = -1;
        if (!pom2::exchange::convert("Disk.a2r", f, images, note, error) || images.size() != 1 ||
            !wozFluxTrack(images[0].bytes, 12, track, index) || index == 0xFF) return false;
        if (phase) {
            const auto& woz = images[0].bytes;
            const auto table = pom2::wozphase::find(woz);
            if (!table) return false;
            *phase = pom2::wozphase::read(woz.data() + table + 12 * 4);
        }
        return true;
    };
    // Exercise the file and projection limits independently. Whole tracks
    // also take up projection space in their two neighbouring slots.
    const auto rejectedFlux = [](uint32_t resolution, int tracks, uint32_t length,
                                 uint8_t delta, const char* diagnostic) {
        Bytes f = {'A', '2', 'R', '3', 0xFF, 0x0A, 0x0D, 0x0A};
        Bytes info(37, 0);
        info[0] = 1;
        info[33] = 1;
        chunk(f, "INFO", info);
        Bytes slvd = {1};
        put32le(slvd, resolution);
        slvd.resize(16, 0);
        for (int track = 0; track < tracks; ++track) {
            slvd.push_back('T');
            put16(slvd, 4 * track);
            slvd.resize(slvd.size() + 9, 0);
            put32le(slvd, length);
            slvd.insert(slvd.end(), length, delta);
        }
        slvd.push_back('X');
        chunk(f, "SLVD", slvd);
        std::vector<pom2::exchange::Image> images;
        std::string note, error;
        CHECK(!pom2::exchange::convert("Oversized.a2r", f, images, note, error));
        CHECK(images.empty());
        CHECK(error.find(diagnostic) != std::string::npos);
    };
    rejectedFlux(0xFFFFFFFFu, 1, 1000, 254, "longer than a disk track");
    rejectedFlux(33000000, 32, 2000, 254, "WOZ file size limit");
    rejectedFlux(33000000, 1, 2000, 254, "longer than a disk track");
    rejectedFlux(31250, 35, 80000, 128, "WOZ decoded track limit");
    for (const int sectors : {16, 13}) {
        const auto clean = formattedRevolution(sectors, -1), hurt = formattedRevolution(sectors, 4);
        CHECK(clean != hurt);
        std::vector<uint32_t> got;
        std::string note;
        CHECK(convertTrack({hurt, clean, clean}, note, got));
        CHECK(isRotation(got, clean));
        CHECK(note.find("1 from a capture that reads cleaner") != std::string::npos);
        // Clean already: the longest, as before.
        CHECK(convertTrack({clean, hurt}, note, got));
        CHECK(isRotation(got, clean) && note.find("cleaner") == std::string::npos);
        // A sector bad in every capture is the disk's own (a protection).
        CHECK(convertTrack({hurt, hurt}, note, got));
        CHECK(isRotation(got, hurt) && note.find("cleaner") == std::string::npos);

        const auto other = formattedRevolution(sectors, 7);
        CHECK(convertTrack({hurt, other}, note, got));
        CHECK(isRotation(got, clean) && note.find("1 sector data field recovered") != std::string::npos);
        CHECK(convertTrack({hurt, other}, note, got, true));
        CHECK(isRotation(got, clean) && note.find("1 sector data field recovered") != std::string::npos);

        // Put both the capture index and the output seam inside the field
        // being repaired. Its transitions must retain their absolute angles.
        const auto affected = std::mismatch(clean.begin(), clean.end(), hurt.begin()).first - clean.begin();
        const auto offset = static_cast<std::size_t>(affected - 200);
        uint32_t phase = 0;
        CHECK(convertTrack({hurt, other}, note, got, false, offset, &phase));
        const auto period = std::accumulate(clean.begin(), clean.end(), uint32_t{0});
        const auto absolute = [&](const std::vector<uint32_t>& gaps, std::size_t from, uint32_t time) {
            std::vector<uint32_t> ticks;
            for (std::size_t i = 0; i < gaps.size(); ++i) {
                time = (time + gaps[(i + from) % gaps.size()]) % period;
                ticks.push_back(time);
            }
            std::sort(ticks.begin(), ticks.end());
            return ticks;
        };
        CHECK(absolute(got, 0, phase) == absolute(clean, offset, 0));

        // Wizardry: a bad data field flanked by recognizable marks at
        // track center can be read one quarter track off center. An
        // epilogue's third address nibble can blend into its sync gap.
        const auto worn = formattedRevolution(sectors, 4, -1, -1, 0xEA);
        const auto intact = formattedRevolution(sectors, -1, -1, -1, 0xEA);
        CHECK(convertTrack({worn, intact}, note, got, false, 700, &phase, true));
        CHECK(absolute(got, 0, phase) == absolute(intact, 700, 0));
        CHECK(note.find("1 sector data field recovered") != std::string::npos);
        CHECK(convertTrack({worn, intact}, note, got, false, 700, &phase, true, intact.size() / 10));
        CHECK(absolute(got, 0, phase) == absolute(worn, 700, 0));
        CHECK(note.find("recovered") == std::string::npos);

        // Keep a persistent defect even when another field can be repaired.
        CHECK(convertTrack({formattedRevolution(sectors, 4, 8), formattedRevolution(sectors, 7, 8)}, note, got));
        CHECK(isRotation(got, formattedRevolution(sectors, 8)));

        // Two different checksum-valid answers for sector 4 are ambiguous.
        const auto conflicting = formattedRevolution(sectors, 7, -1, 4);
        CHECK(convertTrack({hurt, other, conflicting}, note, got));
        CHECK(isRotation(got, hurt) && note.find("recovered") == std::string::npos);
    }
}

void testA2r3()
{
    // [B] A2R 3: RWCP with a resolution in ps (62.5 ns here, Applesauce's
    //     default) and index signals; SLVD holds one solved revolution.
    const auto rev = randomRevolution(9, 64);   // 4 µs = 64 ticks of 62.5 ns
    const auto solved = randomRevolution(10, 64);
    Bytes f = {'A', '2', 'R', '3', 0xFF, 0x0A, 0x0D, 0x0A};
    Bytes info(37, 0);
    info[0] = 1;
    info[33] = 1;      // 5.25" SS at 0.25 step
    chunk(f, "INFO", info);
    Bytes rwcp = {1};
    put32le(rwcp, 62500);
    rwcp.resize(16, 0);
    {
        const Bytes data = captureBytes(rev, 500);
        uint64_t turn = 0;
        for (uint32_t v : rev) turn += v;
        rwcp.push_back('C');
        rwcp.push_back(3);                 // xtiming
        put16(rwcp, 4);                    // track 1
        rwcp.push_back(1);                 // one index signal: the end of the first turn
        put32le(rwcp, uint32_t(turn));
        put32le(rwcp, uint32_t(data.size()));
        rwcp.insert(rwcp.end(), data.begin(), data.end());
    }
    rwcp.push_back('X');
    chunk(f, "RWCP", rwcp);
    Bytes slvd = {2};
    put32le(slvd, 62500);
    slvd.resize(16, 0);
    {
        Bytes data;
        for (uint32_t v : solved) {
            while (v >= 255) { data.push_back(255); v -= 255; }
            data.push_back(uint8_t(v));
        }
        slvd.push_back('T');
        put16(slvd, 12);                   // track 3
        slvd.insert(slvd.end(), 8, 0);     // mirror distances, reserved
        slvd.push_back(0);                 // no index signal
        put32le(slvd, uint32_t(data.size()));
        slvd.insert(slvd.end(), data.begin(), data.end());
    }
    slvd.push_back('X');
    chunk(f, "SLVD", slvd);

    std::vector<pom2::exchange::Image> images;
    std::string note, error;
    CHECK(pom2::exchange::convert("Disk.a2r", f, images, note, error));
    if (images.size() != 1) { CHECK(false); return; }
    CHECK(note.find("1 solved") != std::string::npos);
    // 62.5 ns ticks become 125 ns ones: every interval halves.
    auto halved = [](std::vector<uint32_t> v) { for (auto& x : v) x /= 2; return v; };
    std::vector<uint32_t> d;
    int index = -1;
    CHECK(wozFluxTrack(images[0].bytes, 4, d, index) && index != 0xFF && isRotation(d, halved(rev)));
    CHECK(wozFluxTrack(images[0].bytes, 12, d, index) && index != 0xFF && d == halved(solved));
    {   // [B] SLVD Track Entry +3/+4, Mirror Distance Outward/Inward: the same
        //     flux reaches 2 Locations down and 2 up (a fat track): qt 10-14.
        Bytes fat = f;
        const auto at = std::search(fat.begin(), fat.end(), std::begin("SLVD"), std::end("SLVD") - 1);
        const std::size_t entry = std::size_t(at - fat.begin()) + 8 + 16;
        CHECK(fat[entry] == 'T');
        fat[entry + 3] = 2;                // outward: qt 11, 10
        fat[entry + 4] = 2;                // inward: qt 13, 14
        std::vector<pom2::exchange::Image> fatImages;
        CHECK(pom2::exchange::convert("Fat.a2r", fat, fatImages, note, error) && fatImages.size() == 1);
        int own = -1, other = -1;
        if (fatImages.size() == 1 && wozFluxTrack(fatImages[0].bytes, 12, d, own)) {
            for (int qt : {10, 11, 13, 14})
                CHECK(wozFluxTrack(fatImages[0].bytes, qt, d, other) && other == own && own != 0xFF);
            for (int qt : {9, 15})
                CHECK(wozFluxTrack(fatImages[0].bytes, qt, d, other) && other == 0xFF);
        } else {
            CHECK(false);
        }
    }
    // A PC drive's capture is not an Apple 5.25" one.
    Bytes pc = f;
    pc[8 + 8 + 33] = 3;
    CHECK(!pom2::exchange::convert("Disk.a2r", pc, images, note, error));

    // A corrupt timing resolution multiplied by a long continuation stream
    // must not wrap absolute timestamps or appear to be a short missing track.
    Bytes range = {1};
    put32le(range, UINT32_MAX);
    range.resize(16, 0);
    range.insert(range.end(), {'C', 1, 0, 0, 0});
    constexpr uint32_t length = 4'300'000;
    put32le(range, length);
    range.insert(range.end(), length, 0xFF);
    range.push_back('X');
    chunk(f, "RWCP", range);
    CHECK(!pom2::exchange::convert("Disk.a2r", f, images, note, error));
    CHECK(error.find("capture duration") != std::string::npos);
}

// [B] A2R 3 reference, RWCP: a capture an index signal started leaves that
// signal out, so its first entry is a turn. One started `lead` ticks before
// the index is not: its turn is between two signals.
void testA2r3IndexStart()
{
    const auto revolution = [](uint32_t turn) {
        std::vector<uint32_t> rev;
        std::mt19937 rng(77);
        uint32_t total = 0;
        while (total < turn - 64 * 4) { rev.push_back(64 * (1 + rng() % 3)); total += rev.back(); }
        rev.push_back(turn - total);
        return rev;
    };
    uint32_t turn = 3200000;                // 200 ms of 62.5 ns
    int percent = 260;                      // of a turn captured
    auto rev = revolution(turn);
    // The disk's angle 0 (rev[0] starts there) passes at `lead`.
    const auto convert = [&](uint32_t lead, const std::vector<uint32_t>& signals, Bytes& woz, std::string& note) {
        Bytes f = {'A', '2', 'R', '3', 0xFF, 0x0A, 0x0D, 0x0A};
        Bytes info(37, 0);
        info[0] = info[33] = info[35] = 1;  // 5.25", synchronized
        chunk(f, "INFO", info);
        std::vector<uint64_t> marks;        // absolute, from the capture start
        for (int k = -1; k < 3; ++k) {
            int64_t at = int64_t(lead) + int64_t(k) * turn;
            for (uint32_t v : rev) if ((at += v) > 0 && at < int64_t(turn) * percent / 100) marks.push_back(uint64_t(at));
        }
        Bytes data;
        uint64_t before = 0;
        for (uint64_t at : marks) {
            uint64_t v = at - before;
            before = at;
            while (v >= 255) { data.push_back(255); v -= 255; }
            data.push_back(uint8_t(v));
        }
        Bytes rwcp = {1};
        put32le(rwcp, 62500);
        rwcp.resize(16, 0);
        rwcp.insert(rwcp.end(), {'C', 3, 0, 0, uint8_t(signals.size())});
        for (uint32_t s : signals) put32le(rwcp, s);
        put32le(rwcp, uint32_t(data.size()));
        rwcp.insert(rwcp.end(), data.begin(), data.end());
        rwcp.push_back('X');
        chunk(f, "RWCP", rwcp);
        std::vector<pom2::exchange::Image> images;
        std::string error;
        if (!pom2::exchange::convert("Disk.a2r", f, images, note, error) || images.size() != 1) return false;
        woz = images[0].bytes;
        return true;
    };
    // The track's transitions as angles from the index, in 125 ns ticks.
    const auto angles = [](const Bytes& woz) {
        std::vector<uint32_t> d, out;
        int index = -1;
        const auto table = pom2::wozphase::find(woz);
        if (!table || !wozFluxTrack(woz, 0, d, index) || index == 0xFF) return out;
        const uint32_t period = std::accumulate(d.begin(), d.end(), uint32_t{0});
        uint32_t at = pom2::wozphase::read(woz.data() + table);
        for (uint32_t v : d) out.push_back(at = (at + v) % period);
        std::sort(out.begin(), out.end());
        return out;
    };
    const auto turnOf = [](const Bytes& woz) {
        std::vector<uint32_t> d;
        int index = -1;
        return wozFluxTrack(woz, 0, d, index) ? std::accumulate(d.begin(), d.end(), uint32_t{0}) : 0u;
    };
    Bytes atIndex, woz;
    std::string note;
    CHECK(convert(0, {turn, 2 * turn}, atIndex, note));
    CHECK(turnOf(atIndex) == turn / 2 && note.find("warning") == std::string::npos);
    const auto want = angles(atIndex);
    CHECK(want.size() == rev.size());
    // Junk after a good first signal changes nothing, byte for byte.
    for (const std::vector<uint32_t>& s : std::vector<std::vector<uint32_t>>{
            {turn}, {turn, turn}, {turn, 5}, {turn, UINT32_MAX}, {turn, turn + turn * 85 / 100}}) {
        CHECK(convert(0, s, woz, note));
        CHECK(woz == atIndex);
    }
    // Started off the index: the same turn, and the same angles.
    for (uint32_t ms : {20u, 50u, 100u, 190u}) {
        const uint32_t lead = ms * 16000;
        CHECK(convert(lead, {lead, lead + turn}, woz, note));
        CHECK(turnOf(woz) == turn / 2);
        CHECK(angles(woz) == want);
        CHECK(note.find("warning") == std::string::npos);
    }
    // No two signals a turn apart: looped near 300 rpm, no angle, and it says so.
    const uint32_t lead = 50 * 16000;
    for (const std::vector<uint32_t>& s : std::vector<std::vector<uint32_t>>{
            {lead}, {0}, {lead, lead}, {lead + turn, lead}, {lead, UINT32_MAX},
            {UINT32_MAX, UINT32_MAX}, {lead, lead + 2 * turn},
            {2 * turn, 3 * turn}}) {        // the second is past the flux
        CHECK(convert(lead, s, woz, note));
        CHECK(turnOf(woz) == turn / 2);
        CHECK(pom2::wozphase::find(woz) == 0);
        CHECK(note.find("warning: 1 with index signals") != std::string::npos);
    }
    // [B] Same reference: a timing capture is 1.25 turns with "a single entry
    // in the array", the turn as this drive made it, off speed or not.
    percent = 125;
    for (int rpm : {280, 285, 288, 300, 315}) {
        turn = (960000000u / unsigned(rpm)) / 128 * 128;
        rev = revolution(turn);
        CHECK(convert(0, {turn}, woz, note));
        CHECK(turnOf(woz) == turn / 2);
        CHECK(note.find("warning") == std::string::npos);
        const auto got = angles(woz);
        CHECK(got.size() == rev.size());
        uint32_t at = 0;
        std::vector<uint32_t> own;
        for (uint32_t v : rev) own.push_back((at += v / 2) % (turn / 2));
        std::sort(own.begin(), own.end());
        CHECK(got == own);
    }
    // A lone signal that is the wait for the index, near a turn or not.
    turn = 3200000;
    rev = revolution(turn);
    for (uint32_t ms : {20u, 50u, 100u, 165u, 190u, 193u, 207u, 215u}) {
        CHECK(convert(ms * 16000, {ms * 16000}, woz, note));
        CHECK(turnOf(woz) == turn / 2);
        CHECK(pom2::wozphase::find(woz) == 0);
        CHECK(note.find("warning: 1 with index signals") != std::string::npos);
    }
}

void testHostileInput()
{
    // A damaged archive is refused with a reason, never read past its end.
    Bytes archive = readFixture("files.shk");
    for (std::size_t cut : {std::size_t(10), std::size_t(60), std::size_t(200), archive.size() / 2, archive.size() - 3}) {
        Bytes part(archive.begin(), archive.begin() + std::min(cut, archive.size()));
        std::vector<pom2::nufx::Record> recs;
        std::string error;
        CHECK(!pom2::nufx::readArchive(part, recs, error));
        CHECK(!error.empty());
    }
    Bytes flipped = archive;
    flipped[48 + 20] ^= 0x40;   // inside the first record header: its CRC fails
    std::vector<pom2::nufx::Record> recs;
    std::string error;
    CHECK(!pom2::nufx::readArchive(flipped, recs, error));
    CHECK(error.find("CRC") != std::string::npos);
    flipped = archive;
    flipped[8] = 0;   // makes this nonempty archive look empty without the master CRC
    CHECK(!pom2::nufx::readArchive(flipped, recs, error));
    CHECK(error.find("master header") != std::string::npos);
    std::vector<pom2::exchange::Image> images;
    std::string note;
    CHECK(!pom2::exchange::convert("x.shk", Bytes(100, 0), images, note, error));
}

void testTrackstar()
{
    constexpr std::size_t record = 6656;
    Bytes source(80 * record);
    for (std::size_t i = 0; i < 80; ++i) source[i * record + 128] = 1;
    source[129] = 0x96;
    source[130] = 0xaa;
    source[131] = 0xd5;
    source[record - 2] = 3;
    source[record + 129] = 0xba;
    source[2 * record - 2] = 1;

    std::vector<pom2::exchange::Image> images;
    std::string note, error;
    CHECK(pom2::exchange::hasExchangeExtension(".app"));
    CHECK(pom2::exchange::convert("tracks.APP", source, images, note, error));
    CHECK(images.size() == 1);
    if (images.size() != 1) return;
    CHECK(images[0].name == "tracks.woz");
    const auto& woz = images[0].bytes;
    CHECK(woz.size() == 2560);
    if (woz.size() != 2560) return;
    CHECK(std::memcmp(woz.data(), "WOZ2", 4) == 0);
    CHECK(woz[22] == 1);
    CHECK(woz[88] == 0 && woz[90] == 1 && woz[92] == 0xff);
    CHECK(woz[260] == 24 && woz[268] == 8);
    CHECK(woz[1536] == 0xd5 && woz[1537] == 0xaa && woz[1538] == 0x96);
    CHECK(woz[2048] == 0xba);
    // Failed TrackStore analysis left actual nibble bytes in a half-track.
    // Automatic mounting skips it. Explicit recovery retains the buffer at
    // the same half-track, including its out-of-order bytes.
    source[3 * record + 129] = 0xdd;
    source[3 * record + 130] = 0xee;
    Bytes recovered;
    CHECK(pom2::trackstar::toWoz(source, recovered, note, error, true));
    CHECK(recovered.size() == 2560 + 13 * 512);
    if (recovered.size() > 9000) {
        CHECK(recovered[92] == 0xff && recovered[94] == 2);
        CHECK((recovered[276] | recovered[277] << 8) == 6525 * 8);
        CHECK(recovered[2560 + 6523] == 0xee && recovered[2560 + 6524] == 0xdd);
    }
    CHECK(note.find("retained 1 unanalysed") != std::string::npos);
    source[record - 2] = 0xff;
    source[record - 1] = 0xff;
    CHECK(!pom2::exchange::convert("tracks.APP", source, images, note, error));
    source.resize(source.size() - 1);
    CHECK(!pom2::exchange::convert("tracks.APP", source, images, note, error));
}

} // namespace

int main()
{
    testFilesArchive("files.shk");
    testFilesArchive("stored.shk");
    testBinary2Wrapper();
    testLzw1Thread();
    testDiskArchive();
    testFilesBecomeAVolume();
    testProdosNames();
    testManyTopLevelNamesGoInAFolder();
    testBigArchiveGrowsTheVolume();
    testDiskCopy();
    testA2r2();
    testA2rBestCapture();
    testA2r3();
    testA2r3IndexStart();
    testTrackstar();
    testHostileInput();
    if (g_fail) {
        std::fprintf(stderr, "exchange_media: %d check(s) failed\n", g_fail);
        return 1;
    }
    std::puts("exchange_media: all checks passed");
    return 0;
}
