// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
//
// Disk Commander: archives as catalogs, disks and archives opened inside a
// catalog, Save as, and AY tunes found on a disk.
//
// The squeezed streams are built here from a tree the test writes, encoded
// with the bit order [B] usq.c reads (Squeeze.h): no squeezer runs, so the
// expected bytes are the ones the test chose. The Binary II files are laid
// out from [B] File Type Note $E0/$8000 (BinaryII.h). files.shk and disk.sdk
// are NuLib2's (tests/fixtures/nufx/make_fixtures.sh).

#include "TestTempPath.h"
#include "AppleSingle.h"
#include "BinSCII.h"
#include "BinaryII.h"
#include "GuestNameText.h"
#include "NuFxArchive.h"
#include "ProDOSDiskFs.h"
#include "Squeeze.h"
#include "Utf8Path.h"
#include "diskcommander/ArchiveCatalog.h"
#include "diskcommander/CatalogOpenJob.h"
#include "diskcommander/CatalogTune.h"
#include "diskcommander/DiskCatalog.h"
#include "diskcommander/PreviewExport.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace {

using Bytes = std::vector<uint8_t>;
int failures = 0;

#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

Bytes readFixture(const std::string& name)
{
    std::ifstream f("tests/fixtures/nufx/" + name, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

void put16(Bytes& v, uint32_t x) { v.push_back(uint8_t(x)); v.push_back(uint8_t(x >> 8)); }

// ── Squeeze ──────────────────────────────────────────────────────────────

constexpr int kEnd = 256, kDle = 0x90;

// A tree over `symbols`, halved until one symbol is left: node i's children
// are a node index or -(value + 1), as sq.c writes them.
struct Tree {
    std::vector<std::pair<int, int>> nodes;
    std::map<int, std::vector<int>> codes;
    int build(const std::vector<int>& symbols, std::vector<int> path)
    {
        if (symbols.size() == 1) {
            codes[symbols[0]] = path;
            return -(symbols[0] + 1);
        }
        const int index = int(nodes.size());
        nodes.push_back({0, 0});
        const std::vector<int> left(symbols.begin(), symbols.begin() + long(symbols.size() / 2));
        const std::vector<int> right(symbols.begin() + long(symbols.size() / 2), symbols.end());
        auto l = path, r = path;
        l.push_back(0);
        r.push_back(1);
        const int a = build(left, l);
        const int b = build(right, r);
        nodes[size_t(index)] = {a, b};
        return index;
    }
};

// The tree and the coded symbols, without SQ's file header (a NuFX thread).
Bytes squeezeBody(const std::vector<int>& alphabet, const std::vector<int>& symbols)
{
    Tree tree;
    tree.build(alphabet, {});
    Bytes out;
    put16(out, uint32_t(tree.nodes.size()));
    for (const auto& [a, b] : tree.nodes) {
        put16(out, uint16_t(int16_t(a)));
        put16(out, uint16_t(int16_t(b)));
    }
    int bit = 0;
    uint8_t byte = 0;
    for (int s : symbols)
        for (int b : tree.codes.at(s)) {
            byte |= uint8_t(b << bit);   // [B] usq.c getuhuff: LSB first
            if (++bit == 8) { out.push_back(byte); byte = 0; bit = 0; }
        }
    if (bit) out.push_back(byte);
    return out;
}

Bytes squeezeFile(const std::string& name, unsigned checksum, const std::vector<int>& alphabet,
                  const std::vector<int>& symbols)
{
    Bytes out = {0x76, 0xFF};
    put16(out, checksum);
    out.insert(out.end(), name.begin(), name.end());
    out.push_back(0);
    const Bytes body = squeezeBody(alphabet, symbols);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

const std::vector<int> kAlphabet = {'A', 'B', 0, 5, kDle, kEnd};

void testSqueezeExpands()
{
    // "A DLE 5" is five A in all; "DLE 0" is the delimiter itself.
    const std::vector<int> symbols = {'A', kDle, 5, 'B', kDle, 0, 'B', kEnd};
    const Bytes expect = {'A', 'A', 'A', 'A', 'A', 'B', 0x90, 'B'};
    unsigned sum = 0;
    for (uint8_t b : expect) sum += b;
    pom2::squeeze::Result r;
    std::string error;
    CHECK(pom2::squeeze::expandFile(squeezeFile("FILE.TXT", sum, kAlphabet, symbols).data(),
                                    squeezeFile("FILE.TXT", sum, kAlphabet, symbols).size(), r, error));
    CHECK(r.data == expect);
    CHECK(r.storedName == "FILE.TXT");
    CHECK(r.checksumMatches);

    // usq.c never checked the sum (`&&` for `&`): reported, not refused.
    const Bytes wrong = squeezeFile("X", sum + 1, kAlphabet, symbols);
    CHECK(pom2::squeeze::expandFile(wrong.data(), wrong.size(), r, error));
    CHECK(!r.checksumMatches && r.data == expect);

    // An empty file: no node, no data ([B] sq.c wrt_head).
    const Bytes empty = {0x76, 0xFF, 0, 0, 'E', 0, 0, 0};
    CHECK(pom2::squeeze::expandFile(empty.data(), empty.size(), r, error));
    CHECK(r.data.empty());
}

void testSqueezeRefusesDamage()
{
    const std::vector<int> symbols = {'A', 'B', 'A', kEnd};
    Bytes file = squeezeFile("X", 'A' * 2 + 'B', kAlphabet, symbols);
    pom2::squeeze::Result r;
    std::string error;
    Bytes cut(file.begin(), file.end() - 1);         // the end mark is in the last byte
    CHECK(!pom2::squeeze::expandFile(cut.data(), cut.size(), r, error));
    Bytes badChild = file;
    badChild[8] = 0x40;                              // node 0's left child: node 64 of 5
    badChild[9] = 0x00;
    CHECK(!pom2::squeeze::expandFile(badChild.data(), badChild.size(), r, error));
    Bytes tooMany = file;
    tooMany[6] = 0x2C; tooMany[7] = 0x01;            // 300 nodes
    CHECK(!pom2::squeeze::expandFile(tooMany.data(), tooMany.size(), r, error));
    const Bytes repeatFirst = squeezeFile("X", 0, kAlphabet, {kDle, 5, kEnd});
    CHECK(!pom2::squeeze::expandFile(repeatFirst.data(), repeatFirst.size(), r, error));
    const Bytes runAtEnd = squeezeFile("X", 0, kAlphabet, {'A', kDle, kEnd});
    CHECK(!pom2::squeeze::expandFile(runAtEnd.data(), runAtEnd.size(), r, error));
    const Bytes noName = {0x76, 0xFF, 0, 0, 'A', 'B'};
    CHECK(!pom2::squeeze::expandFile(noName.data(), noName.size(), r, error));
    // The size limit holds against a run.
    const Bytes runs = squeezeFile("X", 0, kAlphabet, {'A', kDle, 5, kDle, 5, kEnd});
    CHECK(!pom2::squeeze::expandFile(runs.data(), runs.size(), r, error, 6));
}

// ── ShrinkIt thread format 1 ─────────────────────────────────────────────

void put32(Bytes& v, uint32_t x) { put16(v, x & 0xFFFF); put16(v, x >> 16); }

// One version-0 record, one data thread in `format` ([B] File Type Note
// $E0/$8002; the same layout as exchange_media_test's makeArchive).
Bytes nufxOneThread(const std::string& name, uint16_t format, uint32_t eof, const Bytes& stored,
                    uint16_t fileSysId = 1, uint16_t fileSysInfo = '/',
                    uint16_t threadClass = 2)
{
    Bytes a = {0x4E, 0xF5, 0x46, 0xE9, 0x6C, 0xE5, 0, 0};
    put32(a, 1);
    a.resize(48, 0);
    const uint16_t master = pom2::nufx::crc16(0, a.data() + 8, 40);
    a[6] = uint8_t(master);
    a[7] = uint8_t(master >> 8);
    Bytes h = {0x4E, 0xF5, 0x46, 0xD8, 0, 0};
    put16(h, 58); put16(h, 0); put32(h, 1); put16(h, fileSysId); put16(h, fileSysInfo);
    put32(h, 0xE3); put32(h, 0x04); put32(h, 0); put16(h, 1);
    h.resize(h.size() + 24, 0);
    put16(h, uint32_t(name.size()));
    h.insert(h.end(), name.begin(), name.end());
    put16(h, threadClass); put16(h, format); put16(h, 0); put16(h, 0);
    put32(h, eof); put32(h, uint32_t(stored.size()));
    const uint16_t crc = pom2::nufx::crc16(0, h.data() + 6, h.size() - 6);
    h[4] = uint8_t(crc);
    h[5] = uint8_t(crc >> 8);
    a.insert(a.end(), h.begin(), h.end());
    a.insert(a.end(), stored.begin(), stored.end());
    return a;
}

void testShrinkItSqueezeThread()
{
    const Bytes body = squeezeBody(kAlphabet, {'B', 'A', kDle, 5, kEnd});
    std::vector<pom2::nufx::Record> records;
    std::string error;
    CHECK(pom2::nufx::readArchive(nufxOneThread("SQ.TXT", 1, 6, body), records, error));
    CHECK(records.size() == 1 && records[0].data == Bytes({'B', 'A', 'A', 'A', 'A', 'A'}));
    // The thread says how long the file is: a stream that disagrees is refused.
    CHECK(!pom2::nufx::readArchive(nufxOneThread("SQ.TXT", 1, 9, body), records, error));
    CHECK(!pom2::nufx::readArchive(nufxOneThread("SQ.TXT", 1, 3, body), records, error));
}

// A "bad Mac" record (Mac MFS, separator '?') names its path with ':' —
// [D] NufxLib Record.c:1057-1066 (nulib2 @ 27bcfcc8) splits it there. POM2
// split it on '?' (bug hunt 2026-12-22).
void testShrinkItBadMacPath()
{
    const Bytes body = {'H', 'I'};
    std::vector<pom2::nufx::Record> records;
    std::string error;
    CHECK(pom2::nufx::readArchive(nufxOneThread("DISK:DOC?1", 0, 2, body, 6, '?'), records, error));
    CHECK(records.size() == 1 && records[0].path == "DISK/DOC?1");
    // Any other file system keeps its own separator.
    CHECK(pom2::nufx::readArchive(nufxOneThread("A:B", 0, 2, body, 1, '/'), records, error));
    CHECK(records.size() == 1 && records[0].path == "A:B");
}

// Records a real archiver could write that cost the whole archive, or a name.
void testShrinkItOddRecords()
{
    std::vector<pom2::nufx::Record> records;
    std::string error;
    // An empty file, in every format POM2 reads.
    for (const uint16_t format : {0, 1, 2, 3}) {
        CHECK(pom2::nufx::readArchive(nufxOneThread("EMPTY", format, 0, {}), records, error));
        CHECK(records.size() == 1 && records[0].path == "EMPTY" && records[0].data.empty());
    }
    // Lost data is still damage.
    CHECK(!pom2::nufx::readArchive(nufxOneThread("CUT", 3, 5, {}), records, error));
    // A slash inside a name is not a folder.
    const Bytes body = {'H', 'I'};
    CHECK(pom2::nufx::readArchive(nufxOneThread("FOLDER:AC/DC", 0, 2, body, 6, ':'), records, error));
    CHECK(records.size() == 1 && records[0].path == "FOLDER/AC_DC");
    CHECK(pom2::nufx::readArchive(nufxOneThread("AC/DC", 0, 2, body, 2, 0), records, error));
    CHECK(records.size() == 1 && records[0].path == "AC_DC");
    // "Create directory" (control thread, kind 0): its data is the path.
    const std::string dir = "SUB/DEEP";
    CHECK(pom2::nufx::readArchive(nufxOneThread("", 0, uint32_t(dir.size()), Bytes(dir.begin(), dir.end()),
                                                1, '/', 1), records, error));
    CHECK(records.size() == 1 && records[0].isDirectory && records[0].path == dir);
}

// ── Binary II ────────────────────────────────────────────────────────────

struct B2File {
    std::string name;
    uint8_t type = 0x04, storage = 1, flags = 0;
    bool phantom = false;
    uint32_t eof = 0;       // the header's EOF; data is what follows it
    Bytes data;
    bool pad = true;
};

Bytes binary2(const std::vector<B2File>& files)
{
    Bytes out;
    for (size_t i = 0; i < files.size(); ++i) {
        const auto& f = files[i];
        Bytes h(128, 0);
        h[0] = 0x0A; h[1] = 0x47; h[2] = 0x4C; h[18] = 0x02;
        h[3] = 0xE3; h[4] = f.type; h[5] = 0x00; h[6] = 0x20; h[7] = f.storage;
        h[20] = uint8_t(f.eof); h[21] = uint8_t(f.eof >> 8); h[22] = uint8_t(f.eof >> 16);
        h[23] = uint8_t(f.name.size());
        std::copy(f.name.begin(), f.name.end(), h.begin() + 24);
        h[124] = f.phantom ? 1 : 0;
        h[125] = f.flags;
        h[126] = 1;
        h[127] = uint8_t(files.size() - 1 - i);
        out.insert(out.end(), h.begin(), h.end());
        out.insert(out.end(), f.data.begin(), f.data.end());
        if (f.pad) out.resize((out.size() + 127) / 128 * 128, 0);
    }
    return out;
}

void testBinaryII()
{
    const Bytes note = {'H', 'E', 'L', 'L', 'O', '\r'};
    const std::vector<int> symbols = {'A', kDle, 5, kEnd};
    const Bytes squeezed = squeezeFile("PIC", 'A' * 5, kAlphabet, symbols);
    std::vector<B2File> files = {
        // BLU copies a directory's EOF from its entry and writes no data.
        {"SUB", 0x0F, 0x0D, 0, false, 512, {}, true},
        {"SUB/NOTE", 0x04, 1, 0, false, uint32_t(note.size()), note, true},
        {"README", 0x04, 1, 0, true, 3, {0, 0, 'X'}, true},                         // a phantom
        {"PIC.QQ", 0x06, 1, 0, false, uint32_t(squeezed.size()), squeezed, true},   // .QQ: BLU's rule
        {"SECRET", 0x06, 1, 0x40, false, 4, {1, 2, 3, 4}, true},
        {"LAST", 0x06, 1, 0, false, 3, {7, 8, 9}, false},                          // no padding
    };
    const Bytes archive = binary2(files);
    std::vector<pom2::binary2::Entry> entries;
    std::string error;
    CHECK(pom2::binary2::looksLikeBinaryII(archive.data(), archive.size()));
    CHECK(pom2::binary2::readArchive(archive, entries, error));
    CHECK(entries.size() == 5);
    if (entries.size() == 5) {
        CHECK(entries[0].path == "SUB" && entries[0].isDirectory && entries[0].data.empty());
        CHECK(entries[1].path == "SUB/NOTE" && entries[1].data == note && entries[1].auxType == 0x2000);
        CHECK(entries[2].path == "PIC.QQ" && entries[2].squeezed && entries[2].data == Bytes(5, 'A'));
        CHECK(entries[2].storedName == "PIC");
        CHECK(entries[3].encrypted);
        CHECK(entries[4].data == Bytes({7, 8, 9}));
    }
    // Files said to follow that are not there.
    Bytes cut(archive.begin(), archive.begin() + 128 * 3);
    CHECK(!pom2::binary2::readArchive(cut, entries, error));
    // Data cut inside a file that is not the last.
    Bytes inside(archive.begin(), archive.begin() + 128 * 2 + 3);
    CHECK(!pom2::binary2::readArchive(inside, entries, error));
    Bytes noName = archive;
    noName[23] = 0;
    CHECK(!pom2::binary2::readArchive(noName, entries, error));
    Bytes notOne = archive;
    notOne[18] = 0x03;
    CHECK(!pom2::binary2::looksLikeBinaryII(notOne.data(), notOne.size()));
}

// ── Archives as catalogs ─────────────────────────────────────────────────

const pom2::DiskCatalog::File* findFile(const pom2::DiskCatalog& c, const std::string& path)
{
    for (const auto& f : c.files())
        if (f.path == path) return &f;
    return nullptr;
}

void testArchiveCatalogs()
{
    std::string error;
    // A Binary II file whose path names a directory it never listed.
    const Bytes b2 = binary2({{"A/B/C", 0x04, 1, 0, false, 2, {'O', 'K'}, true}});
    pom2::ArchiveCatalog archive;
    CHECK(archive.open(b2, "x/stuff.bny", error));
    CHECK(archive.format == "Binary II" && archive.volume == "stuff.bny (Binary II, 1 file)");
    CHECK(archive.members.size() == 3);
    // Bit 0 of the data flags: the file "must be unpacked", so it is said.
    CHECK(archive.open(binary2({{"HOLES", 0x06, 1, 0x01, false, 2, {'O', 'K'}, true}}), "x/s.bny", error));
    CHECK(archive.members.size() == 1 && archive.members[0].note.find("sparse") != std::string::npos);

    pom2::DiskCatalog catalog;
    CHECK(catalog.openNested(b2, "stuff.bny", error));
    const auto* c = findFile(catalog, "A/B/C");
    CHECK(c && !c->directory && catalog.prodosTyped(*c) && catalog.hierarchical(*c));
    const auto* a = findFile(catalog, "A");
    CHECK(a && a->directory);
    Bytes data;
    CHECK(catalog.read("A/B/C", data, error) && data == Bytes({'O', 'K'}));

    // AppleSingle: one file, its name and ProDOS type from the header.
    pom2::applesingle::File single;
    single.data = {'H', 'I'};
    single.realName = "GREETING";
    single.hasProdosInfo = true;
    single.fileType = 0x04;
    CHECK(catalog.openNested(pom2::applesingle::encode(single), "greeting.as", error));
    CHECK(catalog.files().size() == 1 && catalog.files()[0].path == "GREETING" && catalog.files()[0].type == 0x04);
    CHECK(catalog.files()[0].note.empty());
    single.resource = {1, 2, 3};
    CHECK(catalog.openNested(pom2::applesingle::encode(single), "greeting.as", error));
    CHECK(catalog.files()[0].note.find("resource fork") != std::string::npos);
    single.resource.clear();
    // A Mac name: Mac OS Roman shown as UTF-8 ([B] Unicode ROMAN.TXT: $8E e
    // acute, $AA trade mark), a slash kept inside the one name.
    single.realName = "Caf\x8E/Menu\xAA";
    CHECK(catalog.openNested(pom2::applesingle::encode(single), "menu.as", error));
    CHECK(catalog.files().size() == 1 && catalog.files()[0].path == "Caf\xC3\xA9_Menu\xE2\x84\xA2");
    // A name already in UTF-8 stays as it is.
    single.realName = "Caf\xC3\xA9";
    CHECK(catalog.openNested(pom2::applesingle::encode(single), "cafe.as", error));
    CHECK(catalog.files().size() == 1 && catalog.files()[0].path == "Caf\xC3\xA9");

    // ShrinkIt, through the catalog: a subdirectory and its file.
    CHECK(catalog.open("tests/fixtures/nufx/files.shk", error));
    CHECK(catalog.volume() == "files.shk (ShrinkIt, 3 files)");
    CHECK(catalog.read("SUB/NOTE.TXT", data, error));
    CHECK(std::string(data.begin(), data.end()) == "A NOTE IN A SUBDIRECTORY\r");
    // A disk archive holding one disk is that disk.
    CHECK(catalog.open("tests/fixtures/nufx/disk.sdk", error));
    CHECK(catalog.volume().find("FIXTURE (ProDOS) in disk.sdk") == 0);
    CHECK(findFile(catalog, "HELLO.TXT") != nullptr);
    // Three members of one name: the first is read, the others numbered and
    // only listed; a directory keeps its name before a file of the same name.
    const Bytes same = binary2({{"A", 0x04, 1, 0, false, 1, {'1'}, true},
                                {"A", 0x04, 1, 0, false, 1, {'2'}, true},
                                {"A", 0x04, 1, 0, false, 1, {'3'}, true},
                                {"D", 0x04, 1, 0, false, 1, {'F'}, true},
                                {"D/X", 0x04, 1, 0, false, 1, {'X'}, true}});
    CHECK(catalog.openNested(same, "same.bny", error));
    const auto* a1 = findFile(catalog, "A");
    const auto* a2 = findFile(catalog, "A (2)");
    const auto* a3 = findFile(catalog, "A (3)");
    CHECK(a1 && a1->readable && a2 && !a2->readable && a3 && !a3->readable);
    CHECK(catalog.read("A", data, error) && data == Bytes({'1'}));
    const auto* d = findFile(catalog, "D");
    CHECK(d && d->directory && findFile(catalog, "D (2)") && !findFile(catalog, "D (2)")->readable);
    CHECK(catalog.read("D/X", data, error) && data == Bytes({'X'}));
    // What the archive says of a member: a squeezed file says so.
    const Bytes sq = squeezeFile("PIC", 'A' * 5 + 1, kAlphabet, {'A', kDle, 5, kEnd});
    CHECK(catalog.openNested(binary2({{"PIC.QQ", 0x06, 1, 0, false, uint32_t(sq.size()), sq, true}}), "s.bqy", error));
    CHECK(catalog.files().size() == 1 && catalog.files()[0].note.find("Squeezed as PIC") == 0 &&
          catalog.files()[0].note.find("checksum differs") != std::string::npos);
    // A ShrinkIt disk archive whose disk POM2 cannot read lists the record.
    {
        Bytes blank(143360, 0);
        Bytes rec = nufxOneThread("GAME", 0, 143360, blank);
        // Make it a disk record: thread kind 1, storage type 512, 280 blocks of aux.
        const size_t r = 48;
        rec[r + 26] = 0x18; rec[r + 27] = 0x01; rec[r + 28] = 0; rec[r + 29] = 0;   // aux = 280
        rec[r + 30] = 0x00; rec[r + 31] = 0x02;                                     // storage = 512
        const size_t thread = r + 58 + 4;                                           // after the name
        rec[thread + 4] = 1;                                                        // kind: disk image
        const uint16_t crc = pom2::nufx::crc16(0, rec.data() + r + 6, thread + 16 - (r + 6));
        rec[r + 4] = uint8_t(crc); rec[r + 5] = uint8_t(crc >> 8);
        CHECK(catalog.openNested(rec, "blank.sdk", error));
        CHECK(catalog.files().size() == 1 && catalog.files()[0].disk && catalog.files()[0].path == "GAME");
    }
    // A damaged archive says so; it is not "no filesystem".
    Bytes broken = readFixture("files.shk");
    broken[60] ^= 0xFF;
    CHECK(!catalog.openNested(broken, "broken.shk", error) && error.find("ShrinkIt archive") == 0);
}

void testOpenInsideAVolume()
{
    std::string error;
    auto volume = pom2::prodosfs::ProDOSDisk::format(280, "OUTER", error);
    pom2::prodosfs::ProDOSDisk disk;
    CHECK(disk.open(volume, error));
    // An archive with no extension: its ProDOS type says what it is.
    CHECK(disk.writeFile("STUFF", 0xE0, 0x8002, readFixture("files.shk"), error));
    CHECK(disk.writeFile("PLAIN", 0x06, 0x2000, {1, 2, 3}, error));
    pom2::DiskCatalog outer;
    CHECK(outer.openNested(disk.image(), "outer.po", error));
    const auto* stuff = findFile(outer, "STUFF");
    const auto* plain = findFile(outer, "PLAIN");
    CHECK(stuff && outer.canOpen(*stuff));
    CHECK(plain && !outer.canOpen(*plain));
    Bytes bytes;
    std::string name;
    CHECK(stuff && outer.readForOpening(*stuff, bytes, name, error));
    pom2::DiskCatalog inner;
    CHECK(inner.openNested(bytes, name, error));
    CHECK(findFile(inner, "HELLO.TXT") != nullptr);
    CHECK(!(plain && outer.readForOpening(*plain, bytes, name, error)));
    // A ShrinkIt archive filed as a binary: its bytes say what it is.
    CHECK(disk.writeFile("GAME.BIN", 0x06, 0x0800, readFixture("files.shk"), error));
    CHECK(outer.openNested(disk.image(), "outer.po", error));
    const auto* binary = findFile(outer, "GAME.BIN");
    CHECK(binary && !outer.canOpen(*binary));
    CHECK(binary && outer.readForOpening(*binary, bytes, name, error) && inner.openNested(bytes, name, error));
    CHECK(findFile(inner, "DATA") != nullptr);

    // A disk record of a multi-record archive opens as a disk.
    const Bytes record = readFixture("disk.sdk");
    pom2::ArchiveCatalog archive;
    CHECK(archive.open(record, "disk.sdk", error) && archive.members.size() == 1 && archive.members[0].disk);
}

// ── BinSCII ──────────────────────────────────────────────────────────────

const std::string kSymbols = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789()";

// [D] CiderPress II BinSCII.cs @ 3134148d EncodeBytes: three bytes to four symbols.
void encode3(const uint8_t* b, std::string& out)
{
    out += kSymbols[b[2] & 0x3F];
    out += kSymbols[((b[2] >> 6) | (b[1] << 2)) & 0x3F];
    out += kSymbols[((b[1] >> 4) | (b[0] << 4)) & 0x3F];
    out += kSymbols[b[0] >> 2];
}

// One segment of `file`, as BinSCII.cs EncodeChunk lays it out.
std::string binsciiSegment(const std::string& name, uint8_t type, uint16_t aux, const Bytes& file,
                           size_t offset, const char* eol = "\r\n")
{
    const size_t length = std::min<size_t>(12288, file.size() - offset);
    std::string out = std::string("FiLeStArTfIlEsTaRt") + eol + kSymbols + eol;
    out += char(0x40 + name.size());
    out += name + std::string(15 - name.size(), ' ');
    uint8_t a[27] = {};
    const auto u24 = [&](int at, uint32_t v) { a[at] = uint8_t(v); a[at + 1] = uint8_t(v >> 8); a[at + 2] = uint8_t(v >> 16); };
    u24(0, uint32_t(file.size()));
    u24(3, uint32_t(offset));
    a[6] = 0xE3; a[7] = type; a[8] = uint8_t(aux); a[9] = uint8_t(aux >> 8); a[10] = 1;
    u24(21, uint32_t(length));
    const uint16_t hc = pom2::binscii::crc16(0, a, 24);
    a[24] = uint8_t(hc); a[25] = uint8_t(hc >> 8);
    for (int i = 0; i < 27; i += 3) encode3(a + i, out);
    out += eol;
    uint16_t crc = 0;
    for (size_t at = 0; at < length; at += 48) {
        uint8_t line[48] = {};
        std::copy_n(file.begin() + long(offset + at), std::min<size_t>(48, length - at), line);
        crc = pom2::binscii::crc16(crc, line, 48);
        for (int i = 0; i < 48; i += 3) encode3(line + i, out);
        out += eol;
    }
    const uint8_t tail[3] = {uint8_t(crc), uint8_t(crc >> 8), 0};
    encode3(tail, out);
    out += eol;
    return out;
}

Bytes text(const std::string& s) { return Bytes(s.begin(), s.end()); }

void testBinSCII()
{
    Bytes file(13000);
    for (size_t i = 0; i < file.size(); ++i) file[i] = uint8_t(i * 7 + (i >> 8));
    // The second segment first, a note before, LF lines for it, blanks around a line.
    std::string second = binsciiSegment("DATA.BIN", 0x06, 0x2000, file, 12288, "\n");
    std::string all = "Posted to comp.binaries.apple2, part 2 of 2\r\n" + second +
                      "  " + binsciiSegment("DATA.BIN", 0x06, 0x2000, file, 0) + "\r\n-- \r\n";
    std::vector<pom2::binscii::File> files;
    std::string error;
    CHECK(pom2::binscii::looksLikeBinSCII(text(all)));
    CHECK(pom2::binscii::decode(text(all), files, error));
    CHECK(files.size() == 1);
    if (files.size() == 1) {
        CHECK(files[0].name == "DATA.BIN" && files[0].fileType == 0x06 && files[0].auxType == 0x2000);
        CHECK(files[0].segments == 2 && files[0].present == 2 && files[0].dataCrcMatches);
        CHECK(files[0].data == file);
    }
    // An Apple II text file: every high bit set.
    Bytes high = text(all);
    for (auto& b : high) b |= 0x80;
    CHECK(pom2::binscii::decode(high, files, error) && files.size() == 1 && files[0].data == file);
    // One part of two: listed, without data.
    CHECK(pom2::binscii::decode(text(second), files, error));
    CHECK(files.size() == 1 && files[0].present == 1 && files[0].segments == 2 && files[0].data.empty());
    // A damaged header is refused; damaged data is reported.
    std::string badHeader = second;
    badHeader[badHeader.find("DATA.BIN") + 20] ^= 1;
    CHECK(!pom2::binscii::decode(text(badHeader), files, error));
    std::string tiny = binsciiSegment("T", 0x04, 0, text("HELLO"), 0);
    const auto line = tiny.find("\r\n", tiny.find("T   ")) + 2;   // the data line
    tiny[line] = tiny[line] == 'A' ? 'B' : 'A';
    CHECK(pom2::binscii::decode(text(tiny), files, error) && files.size() == 1 && !files[0].dataCrcMatches);
    // The part posted again: the good copy counts, whichever comes first.
    const std::string fine = binsciiSegment("T", 0x04, 0, text("HELLO"), 0);
    for (const std::string& both : {tiny + fine, fine + tiny}) {
        CHECK(pom2::binscii::decode(text(both), files, error) && files.size() == 1);
        CHECK(files[0].dataCrcMatches && files[0].data == text("HELLO"));
    }
    std::string symbol = binsciiSegment("T", 0x04, 0, text("HELLO"), 0);
    symbol[symbol.find("\r\n", symbol.find("T   ")) + 3] = '!';
    CHECK(!pom2::binscii::decode(text(symbol), files, error));
    CHECK(!pom2::binscii::looksLikeBinSCII(text("No signature here")));

    // A .bsq: a ShrinkIt archive inside, opened from the BinSCII catalog.
    const Bytes shk = readFixture("files.shk");
    std::string bsq;
    for (size_t at = 0; at < shk.size(); at += 12288) bsq += binsciiSegment("FILES.SHK", 0xE0, 0x8002, shk, at);
    pom2::DiskCatalog catalog;
    CHECK(catalog.openNested(text(bsq), "files.bsq", error));
    const auto* member = findFile(catalog, "FILES.SHK");
    CHECK(member && catalog.canOpen(*member));
    Bytes bytes;
    std::string name;
    pom2::DiskCatalog inner;
    CHECK(member && catalog.readForOpening(*member, bytes, name, error) && inner.openNested(bytes, name, error));
    CHECK(findFile(inner, "SUB/NOTE.TXT") != nullptr);
    CHECK(catalog.openNested(text(second), "part2.bsc", error));
    CHECK(catalog.files().size() == 1 && catalog.files()[0].path == "DATA.BIN (1 of 2 parts)" && !catalog.files()[0].readable);
}

// ── Bounds on what a downloaded text or archive may cost ────────────────

// bug hunt 2026-12-22: BinSCII matched each segment to its file by a linear
// search (32 000 one-segment files: 9 s) and had no file cap; DiskCatalog
// read an archive member by a linear search, so every all-files action was
// quadratic; a chain of one-disk .sdk archives held 64 MiB a level.
void testCatalogBounds()
{
    std::string error;
    std::vector<pom2::binscii::File> files;
    // One more file than a catalog lists: refused by the decoder itself. Each
    // segment is its own file (the aux type differs). Before the cap this
    // decoded all of them, quadratically, past the test's timeout.
    {
        std::string many;
        many.reserve(size_t(65537) * 215);
        for (unsigned i = 0; i < 65537; ++i)
            many += binsciiSegment("F", uint8_t(0x06 + (i >> 16)), uint16_t(i), text("X"), 0, "\n");
        CHECK(!pom2::binscii::decode(text(many), files, error) && error.find("65 536") != std::string::npos);
    }
    // 20 000 files of their own names: each reads back its own bytes, through
    // the index (DiskCatalog::View::byName), and a name not there is not found.
    {
        std::string many;
        for (unsigned i = 0; i < 20000; ++i) {
            char name[16];
            std::snprintf(name, sizeof name, "F%05u", i);
            many += binsciiSegment(name, 0x06, 0, Bytes{uint8_t(i), uint8_t(i >> 8)}, 0, "\n");
        }
        pom2::DiskCatalog catalog;
        CHECK(catalog.openNested(text(many), "many.bsc", error));
        CHECK(catalog.files().size() == 20000);
        bool all = true;
        Bytes data;
        for (unsigned i = 0; i < 20000 && all; i += 7) {
            char name[16];
            std::snprintf(name, sizeof name, "F%05u", i);
            all = catalog.read(name, data, error) && data == Bytes{uint8_t(i), uint8_t(i >> 8)};
        }
        CHECK(all);
        CHECK(!catalog.read("F99999", data, error) && error == "File not found");
    }
    // What the members of one archive may expand to is a parameter: the
    // levels of a nested .sdk share one budget (DiskCatalog::openBytes).
    {
        const Bytes b2 = binary2({{"BIG", 0x06, 1, 0, false, 300, Bytes(300, 1), true}});
        pom2::ArchiveCatalog archive;
        CHECK(archive.open(b2, "big.bny", error));
        CHECK(!archive.open(b2, "big.bny", error, true, 200) && !error.empty());
    }
}

// GuestNameText.h: a guest name on a terminal and as a host file name.
void testGuestNameText()
{
    CHECK(pom2::printableGuestName(std::string("A\x1B[2JB\x7F\x08Z")) == "A?[2JB??Z");
    CHECK(pom2::printableGuestName("Caf\xC3\xA9") == "Caf\xC3\xA9");
    CHECK(pom2::hostSafeLeafName("A<B>C:\"|?*\x01") == "A_B_C:_____");   // ':' is the caller's
    CHECK(pom2::hostSafeLeafName("con.txt") == "_con.txt");
    CHECK(pom2::hostSafeLeafName("AUX") == "_AUX");
    CHECK(pom2::hostSafeLeafName("aux .bas") == "_aux .bas");
    CHECK(pom2::hostSafeLeafName("COM1#062000") == "COM1#062000");      // the stem is all of it
    CHECK(pom2::hostSafeLeafName("LPT9.TXT") == "_LPT9.TXT");
    CHECK(pom2::hostSafeLeafName("COM10") == "COM10");
    CHECK(pom2::hostSafeLeafName("CONSOLE") == "CONSOLE");
    CHECK(pom2::hostSafeLeafName("HELLO.bas") == "HELLO.bas");
}

// ── Save as ──────────────────────────────────────────────────────────────

void testSaveAs()
{
    pom2::DiskFilePreview sheet;
    sheet.worksheetColumns = 3;
    sheet.tableRows = 3;
    sheet.cells[{1, 0}] = {"Name", "", false};
    sheet.cells[{1, 2}] = {"a,b", "", false};
    sheet.cells[{3, 1}] = {"6", "+A2*2", true};
    sheet.cells[{3, 2}] = {"say \"hi\"", "", false};
    CHECK(pom2::worksheetCsv(sheet, false) == "Name,,\"a,b\"\r\n,,\r\n,6,\"say \"\"hi\"\"\"\r\n");
    CHECK(pom2::worksheetCsv(sheet, true) == "Name,,\"a,b\"\r\n,,\r\n,+A2*2,\"say \"\"hi\"\"\"\r\n");
    pom2::DiskFilePreview base;
    base.worksheetColumns = 2;
    base.fieldNames = {"NAME", "CITY"};
    base.cells[{0, 0}] = {"Ada", "", false};
    base.cells[{1, 1}] = {"Paris", "", false};
    CHECK(pom2::worksheetCsv(base, false) == "NAME,CITY\r\nAda,\r\n,Paris\r\n");
    CHECK(pom2::previewSaveKind(sheet, true) == pom2::PreviewSaveKind::Worksheet);

    // A 560 x 192 picture shown at 4:3 (no preview makes one; a double hi-res
    // page is 560 x 192 at 280:192 and also saves 560 x 384): each row saved twice.
    std::vector<uint32_t> page(560 * 192);
    for (int y = 0; y < 192; ++y) page[size_t(y) * 560] = uint32_t(y);
    std::vector<uint32_t> out;
    int height = 0;
    pom2::pictureForSaving(page.data(), 560, 192, 4.f / 3.f, out, height);
    CHECK(height == 384 && out.size() == size_t(560) * 384);
    CHECK(out[560 * 0] == 0 && out[560 * 1] == 0 && out[560 * 2] == 1 && out[560 * 383] == 191);
    pom2::pictureForSaving(page.data(), 280, 192, 0.f, out, height);
    CHECK(height == 192);
    CHECK(pom2::previewSaveName("PICS/HOUSE", pom2::PreviewSaveKind::Picture) == "HOUSE.png");
    CHECK(pom2::previewSaveName("0/READ:ME", pom2::PreviewSaveKind::Text) == "READ_ME.txt");
    pom2::DiskFilePreview text;
    text.text = "x";
    CHECK(pom2::previewSaveKind(text, false) == pom2::PreviewSaveKind::Text);
    CHECK(pom2::previewSaveKind(pom2::DiskFilePreview{}, false) == pom2::PreviewSaveKind::None);
}

// ── AY tunes ─────────────────────────────────────────────────────────────

void testTunes()
{
    // A YM3: the signature, then 50 frames of the 14 registers, register by
    // register ([D] the YM3 layout AyRegisterStream.cpp reads).
    Bytes ym = {'Y', 'M', '3', '!'};
    ym.resize(4 + 14 * 50, 0);
    std::string summary;
    CHECK(pom2::describeCatalogTune(ym, summary));
    CHECK(summary.find("Format: YM3") == 0);
    CHECK(summary.find("Length: 0:01") != std::string::npos);
    CHECK(!pom2::describeCatalogTune(Bytes{'Y', 'M', '3', '!'}, summary));
    CHECK(!pom2::describeCatalogTune(Bytes(100, 0x20), summary));
    CHECK(!pom2::describeCatalogTune(Bytes{}, summary));
    // Electric Duet is known by what the catalog says, not by its bytes.
    const Bytes song = {1, 8, 8, 100, 96, 192, 0, 0, 0};
    CHECK(pom2::catalogTuneName("JESU", 0xD5, 0xD0E7) == "JESU.ED");
    CHECK(pom2::catalogTuneName("M.CANON", 6, 0x2000) == "M.CANON.ED");
    CHECK(pom2::catalogTuneName("CODE", 6, 0x2000) == "CODE");
    CHECK(pom2::catalogTuneName("A.ED", 0xD5, 0xD0E7) == "A.ED");
    CHECK(!pom2::describeCatalogTune(song, summary, "CODE"));
    CHECK(pom2::describeCatalogTune(song, summary, "JESU.ED") && summary.find("one AY") != std::string::npos);
    const Bytes mb = {'M','B','1',0,0,0,0,0, 0x80,33, 50, 0xE0};
    CHECK(pom2::describeCatalogTune(mb, summary) && summary.find("Format: MB1") == 0 &&
          summary.find("two AY") != std::string::npos);
}

void testCommanderVolumes()
{
    std::string error;
    Bytes image(143360);
    image[1024+2]=6;
    image[1024+6]=1;
    image[1024+7]='P';
    image[1024+14]=24;
    image[1024+15]=1;
    pom2::LegacyCatalog pas;
    CHECK(pas.pascalVolume(image));
    CHECK(pas.appendPascal("CODE",Bytes(513,0xab),error));
    const auto saved=pas.data;
    CHECK(!pas.appendPascal("code",Bytes(1),error) && pas.data==saved);
    CHECK(!pas.appendPascal("BIG",Bytes(143360),error) && pas.data==saved);
    pom2::DiskCatalog catalog;
    Bytes bytes;
    CHECK(catalog.openNested(saved,"test.po",error));
    CHECK(catalog.read("CODE",bytes,error) && bytes==Bytes(513,0xab));
    pom2::cpmfs::CpmDisk cp;
    image.assign(143360,0);
    for (int i=0;i<8;++i)
        std::fill_n(image.begin()+(48+pom2::cpmfs::kSkew[i])*256,256,0xe5);
    CHECK(cp.open(image,pom2::cpmfs::SectorOrder::Dos,error));
    CHECK(cp.writeFile(2,"CODE.BIN",Bytes(129,0x68),error));
    CHECK(catalog.openNested(cp.imageInOrder(pom2::cpmfs::SectorOrder::Prodos),"copy.po",error));
    CHECK(catalog.cpmDisk() && catalog.read("2/CODE.BIN",bytes,error) &&
          bytes.size()==256 && bytes[128]==0x68 && bytes[129]==0x1a);
    for (unsigned track:{0u,34u}) {
        image.assign(143360,0);
        const auto start=track*4096+15*256;
        image[start]=6;
        auto at=image.begin()+start+96;
        at[0]=0xc2;at[1]=1;at[3]=4;
        std::fill_n(at+5,27,0xa0);
        at[5]=0xc1;
        image[start-4*256]=123;
        CHECK(catalog.openNested(image,"test.dsk",error));
        CHECK(catalog.viewCount()==1 && catalog.viewName(0)=="SmallDOS");
        CHECK(catalog.read("A",bytes,error) && bytes.size()==256 && bytes[0]==123);
        CHECK(catalog.openNested(pom2::prodosfs::dosOrderToBlockOrder(image),"test.po",error));
        CHECK(catalog.read("A",bytes,error) && bytes.size()==256 && bytes[0]==123);
        at[2]=35;
        CHECK(!pas.smallDos(image));
    }
}

// ── Legacy catalogs: Infocom, RDOS, Pascal, Gutenberg (LegacyCatalog.h) ──

void testLegacyCatalogs()
{
    std::string error;
    uint32_t seed = 0x1234567u;
    const auto noise = [&seed]() { seed = seed * 1103515245u + 12345u; return uint8_t(seed >> 16); };
    {
        // A v3 story of 177 sectors from T3S0 in plain order. Its header and
        // dictionary sit in sector 0, so every order that starts there and
        // ends on T14S0 also verifies (the checksum is a plain sum): the
        // first order, the plain one, is kept.
        Bytes image(143360), story(177*256);
        for (auto& b : image) b = noise();
        for (auto& b : story) b = noise();
        const auto put = [&story](size_t i, unsigned v) { story[i] = uint8_t(v >> 8); story[i+1] = uint8_t(v); };
        story[0] = 3;
        put(4, 0x2000); put(8, 0x40); put(10, 0x100); put(12, 0x200); put(14, 0x1000);
        put(24, 0x300); put(26, unsigned(story.size() / 2));
        story[0x40] = 3; story[0x44] = 7; put(0x45, 10);   // 3 separators, 7-byte entries, 10 words
        unsigned sum = 0;
        for (size_t i = 64; i < story.size(); ++i) sum += story[i];
        put(28, sum & 0xffff);
        std::copy(story.begin(), story.end(), image.begin() + 3*4096);
        pom2::LegacyCatalog infocom;
        CHECK(infocom.infocom(image) && infocom.data == story);
    }
    {
        // RDOS 3.3: a name with '/' is shown with '?', and a T file keeps its
        // whole catalog extent (the text's own end is its first $00).
        Bytes image(143360);
        const auto unit = [](unsigned logical) {
            return (logical/16)*16 + pom2::cpmfs::kDosToProdos[logical % 16];
        };
        const auto entry = [&](unsigned i, const char* name, char type, unsigned count,
                               unsigned length, unsigned first) {
            auto* p = image.data() + unit(16 + i/8)*256 + (i%8)*32;
            std::fill_n(p, 24, 0xa0);
            for (size_t k = 0; name[k]; ++k) p[k] = uint8_t(name[k] | 0x80);
            p[24] = uint8_t(type | 0x80); p[25] = uint8_t(count);
            p[28] = uint8_t(length); p[29] = uint8_t(length >> 8);
            p[30] = uint8_t(first); p[31] = uint8_t(first >> 8);
        };
        entry(0, "RDOS 3.3 COPYRIGHT 1986", 'S', 32, 0, 0);
        entry(1, "A/B", 'B', 1, 3, 32);
        entry(2, "TEXT", 'T', 2, 512, 33);
        const Bytes text = {0xc8, 0xc5, 0xcc, 0xcc, 0xcf, 0x8d};   // "HELLO" CR
        std::fill_n(image.begin() + unit(33)*256, 256, 0xaa);
        std::fill_n(image.begin() + unit(34)*256, 256, 0xbb);
        std::copy(text.begin(), text.end(), image.begin() + unit(33)*256);
        image[unit(33)*256 + 6] = 0;
        pom2::LegacyCatalog rdos;
        CHECK(rdos.rdos(image, {}) && rdos.entries.size() == 3);
        if (rdos.entries.size() == 3) {
            CHECK(rdos.entries[1].name == "A?B" && rdos.entries[1].readable);
            const auto& t = rdos.entries[2];
            CHECK(t.readable && t.length == 512 &&
                  Bytes(rdos.data.begin() + t.offset, rdos.data.begin() + t.offset + 6) == text);
        }
    }
    {
        // Pascal: an EOV past the image (Wizardry IV says 2048 on 280 blocks)
        // opens, and an added file stays inside the image.
        Bytes image(143360);
        image[1024+2] = 6; image[1024+6] = 1; image[1024+7] = 'W';
        image[1024+14] = 0; image[1024+15] = 8;   // EOV 2048
        pom2::LegacyCatalog pas;
        CHECK(pas.pascalVolume(image));
        CHECK(pas.appendPascal("FILL", Bytes(274*512, 0x5a), error) && pas.data.size() == 143360);
        const auto full = pas.data;
        CHECK(!pas.appendPascal("MORE", Bytes(1, 1), error) && pas.data == full);
        pom2::DiskCatalog catalog;
        Bytes bytes;
        CHECK(catalog.openNested(full, "wiz.po", error));
        CHECK(catalog.read("FILL", bytes, error) && bytes == Bytes(274*512, 0x5a));
        // An empty file is refused: dlastbyte is 1..512.
        image[1024+14] = 24; image[1024+15] = 1;   // EOV 280
        CHECK(pas.pascalVolume(image));
        const auto saved = pas.data;
        CHECK(!pas.appendPascal("EMPTY", Bytes{}, error) && pas.data == saved);
        {
            // Editing: the first gap that fits, entries kept in block order.
            pom2::LegacyCatalog v = pas;
            using L = pom2::LegacyCatalog;
            CHECK(v.writePascal("A", L::kPascalData, Bytes(1000, 1), false, 0, error));     // 6-7
            CHECK(v.writePascal("B.CODE", L::kPascalCode, Bytes(1536, 2), false, 0x1234, error));  // 8-10
            CHECK(v.writePascal("C", L::kPascalData, Bytes(512, 3), false, 0, error));      // 11
            CHECK(v.removePascal("B.CODE", error) && v.entries.size() == 2);
            CHECK(v.pascalRoom().blocks == 271 && v.pascalRoom().largest == 268 && v.pascalRoom().entries == 75);
            CHECK(v.writePascal("D", L::kPascalData, Bytes(2048, 4), false, 0, error));     // 12-15
            CHECK(v.writePascal("e.text", L::kPascalText, Bytes(1024, 5), false, 0, error)); // 8-9
            CHECK(v.entries.size() == 4 && v.entries[1].name == "E.TEXT" && v.entries[1].type == 3 &&
                  v.entries[1].offset == 8*512 && v.entries[3].name == "D" && v.entries[3].offset == 12*512);
            // Replacing one that grew moves it; the others keep their bytes.
            CHECK(!v.writePascal("A", L::kPascalData, Bytes(3000, 6), false, 0, error));
            CHECK(v.writePascal("a", L::kPascalData, Bytes(3000, 6), true, 0xabcd, error) && v.entries.size() == 4);
            CHECK(v.entries[3].name == "A" && v.entries[3].offset == 16*512 && v.entries[3].length == 3000);
            CHECK(v.data[1024 + 26*4 + 24] == 0xcd && v.data[1024 + 26*4 + 25] == 0xab);
            CHECK(std::all_of(v.data.begin() + 12*512, v.data.begin() + 16*512, [](uint8_t b) { return b == 4; }));
            CHECK(v.renamePascal("D", "new.name", error) && v.entries[2].name == "NEW.NAME" && v.entries[2].length == 2048);
            const auto kept = v.data;
            CHECK(!v.renamePascal("C", "A", error) && !v.renamePascal("C", "BAD NAME", error) &&
                  !v.renamePascal("C", "SIXTEENCHARACTER", error) && !v.renamePascal("Z", "Y", error) &&
                  !v.removePascal("Z", error) && v.data == kept);
            // 77 files fill the directory.
            v = pas;
            for (int i = 0; i < 77; ++i)
                CHECK(v.writePascal("F" + std::to_string(i), L::kPascalData, Bytes(1, 1), false, 0, error));
            CHECK(!v.writePascal("LAST", L::kPascalData, Bytes(1, 1), false, 0, error));
            CHECK(v.writePascal("F3", L::kPascalData, Bytes(2, 2), true, 0, error));
            CHECK(v.removePascal("F76", error) && v.removePascal("F0", error) && v.entries.size() == 75);
        }
        // Entry 1 all zero: listed as damaged, entry 2 still listed and read,
        // and nothing more may be written.
        image[1024+16] = 2;
        auto* two = image.data() + 1024 + 52;
        two[0] = 6; two[2] = 8; two[4] = 5; two[6] = 3;
        two[7] = 'T'; two[8] = 'W'; two[9] = 'O'; two[23] = 2;   // dlastbyte 512
        std::fill_n(image.begin() + 6*512, 1024, 0x33);
        CHECK(pas.pascalVolume(image) && pas.entries.size() == 2);
        if (pas.entries.size() == 2) {
            CHECK(!pas.entries[0].readable && pas.entries[0].name == "(entry 1)");
            CHECK(pas.entries[1].readable && pas.entries[1].name == "TWO" &&
                  pas.entries[1].offset == 6*512 && pas.entries[1].length == 1024);
        }
        const auto damaged = pas.data;
        CHECK(!pas.appendPascal("NEW", Bytes(1, 1), error) && pas.data == damaged);
    }
    {
        // Gutenberg: 29 files share one 542-sector chain, 3.9 MB in all.
        // The first ones are listed readable although together they outgrow
        // the disk; past 16 disks' worth the rest are listed unreadable.
        Bytes image(143360);
        const auto hop = [&image](unsigned unit, unsigned next, bool end) {
            auto* p = image.data() + unit*256;
            p[2] = uint8_t(unit / 16); p[3] = uint8_t(unit % 16);
            p[4] = uint8_t(next / 16 | (end ? 0x80 : 0)); p[5] = uint8_t(next % 16);
        };
        const unsigned dir0 = 17*16 + 7, dir1 = 17*16 + 8;
        hop(dir0, dir1, false);
        hop(dir1, 0, true);
        std::vector<unsigned> chain;
        for (unsigned u = 16; u < 560; ++u) if (u != dir0 && u != dir1) chain.push_back(u);
        for (size_t k = 0; k < chain.size(); ++k)
            hop(chain[k], k + 1 < chain.size() ? chain[k+1] : 0, k + 1 == chain.size());
        const auto name = [&image](unsigned unit, unsigned at, const std::string& text) {
            auto* p = image.data() + unit*256 + at;
            std::fill_n(p, 12, 0xa0);
            for (size_t k = 0; k < text.size(); ++k) p[k] = uint8_t(text[k] | 0x80);
        };
        for (unsigned unit : {dir0, dir1}) {
            for (unsigned i = 16; i < 256; i += 16) image[unit*256 + i] = 0xa0;
            for (unsigned i = 15; i < 256; i += 16) image[unit*256 + i] = 0x8d;
        }
        std::fill_n(image.begin() + dir0*256 + 6, 9, 0xa0);
        name(dir0, 16, "DIR");
        image[dir0*256 + 28] = 17; image[dir0*256 + 29] = 7;
        unsigned files = 0;
        for (unsigned unit : {dir0, dir1})
            for (unsigned i = unit == dir0 ? 32 : 16; i < 256; i += 16) {
                name(unit, i, "F" + std::to_string(++files));
                image[unit*256 + i + 12] = uint8_t(chain[0] / 16);
                image[unit*256 + i + 13] = uint8_t(chain[0] % 16);
            }
        pom2::LegacyCatalog g;
        CHECK(g.gutenberg(image) && g.entries.size() == 30);
        if (g.entries.size() == 30) {
            const auto readable = std::count_if(g.entries.begin(), g.entries.end(),
                                                [](const auto& e) { return e.readable; });
            CHECK(readable == 17);   // DIR + 16 files of 135 500 bytes
            CHECK(g.entries[2].readable && g.entries[2].length == 542*250);
            CHECK(!g.entries.back().readable && g.data.size() <= 16*image.size());
        }
    }
}

} // namespace

// ── An ambiguous CP/M directory, one name twice, and a catalog read off the UI thread ──

// A CP/M directory that reads the same in the DOS and the ProDOS sector
// orders refuses writes (CpmDiskFs.h, cpm_disk_fs's testOrderAmbiguity: the
// same image); the Commander shows the note in the catalog header
// (DiskCatalog::warning) instead of listing the disk with no word.
void testCpmAmbiguityWarning()
{
    Bytes amb(143360, 0xE5);
    uint8_t entry[32] = {};
    std::memcpy(entry + 1, "HELLO   TXT", 11);
    entry[15] = 1;                    // one record
    entry[16] = 2;                    // block 2
    std::memcpy(amb.data() + 3 * 16 * 256, entry, 32);
    for (const int pos : {2, 4, 7, 8, 11, 13})
        std::memset(amb.data() + (3 * 16 + pos) * 256, 'X', 256);
    std::string error;
    pom2::DiskCatalog catalog;
    CHECK(catalog.openNested(amb, "amb.dsk", error));
    CHECK(catalog.warning().rfind("CP/M: ", 0) == 0);
    CHECK(catalog.warning().find("--order") != std::string::npos);
    // FOO.TXT in slot 3 and another in slot 50, which CP/M does not read:
    // two rows, each with its own bytes. In a .cpm image slots follow on.
    Bytes twin(143360, 0xE5);
    std::memcpy(entry + 1, "FOO     TXT", 11);
    std::memcpy(twin.data() + 3 * 4096 + 3 * 32, entry, 32);
    std::memset(twin.data() + 3 * 4096 + 2 * 1024, 'N', 128);
    entry[16] = 40;
    std::memcpy(twin.data() + 3 * 4096 + 50 * 32, entry, 32);
    std::memset(twin.data() + 3 * 4096 + 40 * 1024, 'O', 128);
    pom2::DiskCatalog both;
    Bytes got;
    CHECK(both.openNested(twin, "twin.cpm", error) && both.files().size() == 2);
    CHECK(both.read("0/FOO.TXT", got, error) && got == Bytes(128, 'N'));
    CHECK(both.read("0-unseen/FOO.TXT", got, error) && got == Bytes(128, 'O'));
    CHECK(both.warning().find("--unseen") != std::string::npos);

    pom2::DiskCatalog plain;
    const auto volume = pom2::prodosfs::ProDOSDisk::format(280, "PLAIN", error);
    CHECK(plain.openNested(volume, "plain.po", error));
    CHECK(plain.warning().empty());
}

bool waitFor(pom2::CatalogOpenJob& job, pom2::CatalogOpenJob::Result& out)
{
    for (int i = 0; i < 1000; ++i) {
        if (job.take(out)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

void testCatalogOpenJob()
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = pom2test::tempDir() / "pom2_catalog_open_job";
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    std::string error;
    const auto writeVolume = [&](const char* leaf, const char* name) {
        const auto bytes = pom2::prodosfs::ProDOSDisk::format(280, name, error);
        std::ofstream out(dir / leaf, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return pom2::utf8(dir / leaf);
    };
    const auto first = writeVolume("first.po", "FIRST");
    const auto second = writeVolume("second.po", "SECOND");

    {   // The catalog, and the stamp a commit checks the file against.
        pom2::CatalogOpenJob job;
        job.start(first);
        CHECK(job.busy() && job.path() == first);
        pom2::CatalogOpenJob::Result r;
        CHECK(waitFor(job, r));
        CHECK(r.opened && r.error.empty() && r.path == first && r.catalog.proDisk() != nullptr);
        CHECK(r.catalog.volume().find("FIRST") != std::string::npos);
        CHECK(r.stamp.known && r.stamp.size == 280u * 512 && r.stamp.hash != 0);
        CHECK(!job.busy() && !job.take(r));   // once
    }
    {   // Opening something else drops the first: only the second is taken.
        pom2::CatalogOpenJob job;
        job.start(first);
        job.start(second);
        pom2::CatalogOpenJob::Result r;
        CHECK(waitFor(job, r));
        CHECK(r.opened && r.path == second && r.catalog.volume().find("SECOND") != std::string::npos);
        CHECK(!job.take(r));
    }
    {   // Cancelled: nothing to take, and destroying the job waits for nothing visible.
        pom2::CatalogOpenJob job;
        job.start(first);
        job.cancel();
        pom2::CatalogOpenJob::Result r;
        CHECK(!job.busy() && !job.take(r));
        job.start(second);   // destroyed while it may still run: it is joined
    }
    {   // The flag is looked at once the file is read.
        std::atomic<bool> cancelled{true};
        const auto r = pom2::CatalogOpenJob::openNow(first, &cancelled);
        CHECK(!r.opened && r.error == "Cancelled");
    }
    {   // A file that is not there: an error, and a stamp that checks nothing.
        pom2::CatalogOpenJob job;
        job.start(pom2::utf8(dir / "missing.po"));
        pom2::CatalogOpenJob::Result r;
        CHECK(waitFor(job, r));
        CHECK(!r.opened && !r.error.empty() && !r.stamp.known);
    }
    fs::remove_all(dir, ec);
}

int main()
{
    testSqueezeExpands();
    testSqueezeRefusesDamage();
    testShrinkItSqueezeThread();
    testShrinkItBadMacPath();
    testShrinkItOddRecords();
    testBinaryII();
    testArchiveCatalogs();
    testOpenInsideAVolume();
    testBinSCII();
    testCatalogBounds();
    testGuestNameText();
    testSaveAs();
    testTunes();
    testCommanderVolumes();
    testLegacyCatalogs();
    testCpmAmbiguityWarning();
    testCatalogOpenJob();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::puts("disk_archive: all checks passed");
    return 0;
}
