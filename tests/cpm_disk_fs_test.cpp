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

// cpm_disk_fs — the CP/M 2.2 file system of an Apple II 140 KB image
// (CpmDiskFs.h), on a synthesised blank disk and on the two tracked
// SoftCard masters. In memory only: the tracked images are never written.

#include "CpmDiskFs.h"

#include <cstdio>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace pom2::cpmfs;

namespace {

int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    ++g_fail; } } while (0)

// A freshly formatted disk: the directory blocks (track 3, DOS sectors
// kSkew[0..7]) all $E5, everything else zero.
std::vector<uint8_t> blankImage()
{
    std::vector<uint8_t> img(kImageBytes, 0);
    for (int n = 0; n < 8; ++n)
        std::memset(img.data() + (3 * 16 + kSkew[n]) * 256, 0xE5, 256);
    return img;
}

std::vector<uint8_t> pattern(size_t n, uint8_t seed)
{
    std::vector<uint8_t> v(n);
    uint32_t x = seed * 2654435761u + 1;
    for (auto& b : v) { x = x * 1103515245u + 12345u; b = uint8_t(x >> 16); }
    return v;
}

// CP/M keeps whole 128-byte records: what comes back is the data, then ^Z.
bool roundTrips(const std::vector<uint8_t>& in, const std::vector<uint8_t>& out)
{
    if (out.size() != (in.size() + 127) / 128 * 128) return false;
    // An empty vector's data() may be null, and memcmp on null is UB even
    // for a zero length (UBSan's nonnull check, nightly asan-ubsan).
    if (!in.empty() && std::memcmp(in.data(), out.data(), in.size()) != 0) return false;
    for (size_t i = in.size(); i < out.size(); ++i) if (out[i] != 0x1A) return false;
    return true;
}

std::vector<uint8_t> loadTracked(const char* rel)
{
    for (const char* pre : { "", "../", "../../" }) {
        std::ifstream f(std::string(pre) + rel, std::ios::binary);
        if (f) return { std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
    }
    return {};
}

void testBlank()
{
    CpmDisk d;
    std::string err;
    CHECK(d.open(blankImage(), SectorOrder::Dos, err));
    CHECK(d.list().empty());
    CHECK(d.freeBlocks() == 126);   // 128 - the two directory blocks

    // Sizes either side of a record, a block and an extent (16 KB).
    const size_t sizes[] = { 0, 1, 127, 128, 129, 1024, 1025, 16384, 16385, 40000 };
    int k = 0;
    for (size_t n : sizes) {
        const auto data = pattern(n, uint8_t(k));
        const std::string name = "F" + std::to_string(k++) + ".BIN";
        CHECK(d.writeFile(0, name, data, err));
        std::vector<uint8_t> back;
        CHECK(d.readFile(0, name, back, err));
        CHECK(roundTrips(data, back));
    }
    const auto files = d.list();
    CHECK(files.size() == 10);
    CHECK(files.back().name == "F9.BIN" && files.back().bytes == 40064 && files.back().blocks == 40);

    // Replace keeps one file, frees the old blocks first.
    const int before = d.freeBlocks();
    CHECK(d.writeFile(0, "f9.bin", pattern(1000, 99), err));
    CHECK(d.list().size() == 10);
    CHECK(d.freeBlocks() == before + 40 - 1);

    // User areas are separate name spaces.
    CHECK(d.writeFile(3, "F0.BIN", pattern(300, 7), err));
    std::vector<uint8_t> a, b;
    CHECK(d.readFile(0, "F0.BIN", a, err) && a.empty());
    CHECK(d.readFile(3, "F0.BIN", b, err) && b.size() == 384);

    CHECK(d.removeFile(0, "F8.BIN", err));
    CHECK(!d.readFile(0, "F8.BIN", a, err));
    CHECK(!d.removeFile(0, "F8.BIN", err));

    // Disk full: refused, and nothing changed.
    const auto snapshot = d.image();
    CHECK(!d.writeFile(0, "HUGE.BIN", pattern(200 * 1024, 1), err));
    CHECK(err.find("disk full") != std::string::npos);
    CHECK(d.image() == snapshot);

    // Names CP/M cannot hold or the CCP cannot type.
    for (const char* bad : { "", ".COM", "TOOLONGNAME.COM", "A.LONG", "A B.COM",
                             "A*.COM", "A:B", "A,B" })
        CHECK(!d.writeFile(0, bad, {}, err));
}

// MED-3 (bug hunt 2026-11-01 round 2): a file carrying CP/M's R/O attribute
// (t1', bit 7 of directory byte 9) is refused by ERA and by a write in CP/M,
// and the tool removed and replaced it. Set the bit in the image the way CP/M's
// STAT does, reopen, and both must be refused with the image untouched.
void testReadOnlyAttribute()
{
    CpmDisk d;
    std::string err;
    CHECK(d.open(blankImage(), SectorOrder::Dos, err));
    CHECK(d.writeFile(0, "KEEP.TXT", pattern(300, 5), err));
    auto img = d.image();
    const std::string n11 = "KEEP    TXT";
    int marked = 0;
    for (size_t i = 0; i + 12 <= img.size(); ++i)
        if (img[i] == 0 && std::memcmp(img.data() + i + 1, n11.data(), 11) == 0) {
            img[i + 9] |= 0x80;   // t1' = R/O
            ++marked;
        }
    CHECK(marked == 1);
    CpmDisk ro;
    CHECK(ro.open(img, SectorOrder::Dos, err));
    CHECK(ro.list().size() == 1 && ro.list()[0].readOnly);
    const auto before = ro.image();
    CHECK(!ro.removeFile(0, "KEEP.TXT", err) && err.find("read-only") != std::string::npos);
    CHECK(!ro.writeFile(0, "keep.txt", pattern(10, 1), err) && err.find("read-only") != std::string::npos);
    CHECK(ro.image() == before);
    std::vector<uint8_t> back;
    CHECK(ro.readFile(0, "KEEP.TXT", back, err) && roundTrips(pattern(300, 5), back));
    // Another user area's file of the same name is not the R/O one.
    CHECK(ro.writeFile(1, "KEEP.TXT", pattern(10, 1), err));
}

// A name differing only in case is another file (bug hunt 2026-12-09): a
// lower-case entry alone is found by its upper-case request, but FOO.BAS
// and foo.BAS side by side are two files, never merged.
void testCaseOfNames()
{
    CpmDisk d;
    std::string err;
    CHECK(d.open(blankImage(), SectorOrder::Dos, err));
    CHECK(d.writeFile(0, "FOO.BAS", pattern(300, 1), err));
    CHECK(d.writeFile(0, "BAR.BAS", pattern(200, 2), err));
    auto img = d.image();
    // Lower-case the second entry's name bytes: "bar     bas".
    const std::string upper = "BAR     BAS";
    for (size_t i = 0; i + 12 <= img.size(); ++i)
        if (img[i] == 0 && std::memcmp(img.data() + i + 1, upper.data(), 11) == 0)
            for (int k = 1; k <= 11; ++k)
                img[i + static_cast<size_t>(k)] = static_cast<uint8_t>(std::tolower(img[i + static_cast<size_t>(k)]));
    CpmDisk lc;
    CHECK(lc.open(img, SectorOrder::Dos, err));
    std::vector<uint8_t> back;
    CHECK(lc.readFile(0, "BAR.BAS", back, err) && roundTrips(pattern(200, 2), back));
    // Now an upper-case FOO.BAS beside a lower-case foo.BAS.
    CpmDisk two;
    CHECK(two.open(blankImage(), SectorOrder::Dos, err));
    CHECK(two.writeFile(0, "FOO.BAS", pattern(300, 1), err));
    CHECK(two.writeFile(0, "QQQ.BAS", pattern(250, 4), err));
    img = two.image();
    const std::string q = "QQQ     BAS";
    for (size_t i = 0; i + 12 <= img.size(); ++i)
        if (img[i] == 0 && std::memcmp(img.data() + i + 1, q.data(), 11) == 0) {
            const char* lower = "foo     bas";
            for (int k = 0; k < 11; ++k) img[i + 1 + static_cast<size_t>(k)] = static_cast<uint8_t>(lower[k]);
        }
    CpmDisk both;
    CHECK(both.open(img, SectorOrder::Dos, err));
    CHECK(both.readFile(0, "FOO.BAS", back, err) && roundTrips(pattern(300, 1), back));
    CHECK(both.removeFile(0, "FOO.BAS", err));
    CHECK(both.list().size() == 1);                       // foo.BAS survives
}

void testDirectoryBoundaries()
{
    CpmDisk disk;
    CHECK(disk.freeBlocks() == 0);
    std::string err;
    CHECK(disk.open(blankImage(), SectorOrder::Dos, err));
    CHECK(disk.writeFile(0, "SYSTEM.COM", pattern(17000, 7), err));
    auto img = disk.image();
    auto* directory = img.data() + (3 * 16 + kSkew[0]) * 256;
    directory[32 + 9] |= 0x80;    // only the second extent has the attributes
    directory[32 + 10] |= 0x80;
    CHECK(disk.open(img, SectorOrder::Dos, err));
    const auto files = disk.list();
    CHECK(files.size() == 1 && files.front().readOnly);
    CHECK(files.size() == 1 && files.front().system);
    directory[32 + 9] &= 0x7F;
    CHECK(disk.open(img, SectorOrder::Dos, err));
    CHECK(disk.writeFile(0, "SYSTEM.COM", {42}, err));
    CHECK(disk.list().front().system);

    // Label entries share the filename fields, but belong to CP/M itself.
    auto* label = directory + 64;
    std::memset(label, 0, 32);
    label[0] = 0x20;
    std::memcpy(label + 1, "VOLUME     ", 11);
    CHECK(disk.open(img, SectorOrder::Dos, err));
    std::vector<uint8_t> data;
    CHECK(!disk.readFile(32, "VOLUME", data, err));
    CHECK(!disk.removeFile(32, "VOLUME", err));
    CHECK(disk.image() == img);
    CHECK(!disk.open({}, SectorOrder::Dos, err));
    CHECK(disk.image().empty() && disk.list().empty());
    CHECK(disk.freeBlocks() == 0 && disk.imageInOrder(SectorOrder::Prodos).empty());
    CHECK(!disk.writeFile(0, "NOFILE", {}, err));
    CHECK(!disk.readFile(0, "SYSTEM.COM", data, err));
    CHECK(disk.open(blankImage(), SectorOrder::Dos, err));

    const std::vector<uint8_t> ended = {'A', 0x1A};
    CHECK(CpmDisk::textToCpm(ended) == ended);
}

void testDirectoryFull()
{
    CpmDisk d;
    std::string err;
    CHECK(d.open(blankImage(), SectorOrder::Dos, err));
    for (int i = 0; i < 48; ++i)                    // STAT DSK: 48 entries
        CHECK(d.writeFile(0, "E" + std::to_string(i), {}, err));
    const auto snapshot = d.image();
    CHECK(!d.writeFile(0, "ONEMORE", pattern(10, 1), err));
    CHECK(err.find("directory full") != std::string::npos);
    CHECK(d.image() == snapshot);
    CHECK(d.strandedNote().empty());
}

// Slots 48-63 of blocks 0-1: CP/M never reads them. A file found there is
// listed, read and keeps its blocks, but nothing new goes there, and garbage
// there is not a reason to refuse the disk.
void testEntriesPastFortyEight()
{
    CpmDisk d;
    std::string err;
    std::vector<uint8_t> back;
    CHECK(d.open(blankImage(), SectorOrder::Dos, err));
    CHECK(d.writeFile(0, "SEEN.BIN", pattern(3000, 1), err));
    CHECK(d.writeFile(0, "LOST.BIN", pattern(3000, 2), err));
    auto img = d.image();
    auto slot = [&img](int n) {                     // 8 entries a sector, track 3
        return img.data() + (3 * 16 + kSkew[n / 8]) * 256 + (n % 8) * 32;
    };
    std::memcpy(slot(50), slot(1), 32);             // LOST.BIN moves to slot 50
    std::memset(slot(1), 0xE5, 32);
    CHECK(d.open(img, SectorOrder::Dos, err));
    const auto files = d.list();
    CHECK(files.size() == 2 && !files[0].stranded && files[1].stranded && !files[1].overwritten);
    CHECK(d.strandedNote().find("0:LOST.BIN") != std::string::npos);
    CHECK(d.freeBlocks() == 126 - 6);
    CHECK(d.writeFile(0, "BIG.BIN", pattern(120 * 1024, 3), err));   // every free block
    CHECK(!d.readFile(0, "LOST.BIN", back, err) && err.find("--unseen") != std::string::npos);
    CHECK(d.readFile(0, "LOST.BIN", back, err, true) && roundTrips(pattern(3000, 2), back));
    CHECK(d.removeFile(0, "BIG.BIN", err));
    // The way back, as the note gives it: out, away, and in again.
    CHECK(!d.removeFile(0, "LOST.BIN", err) && d.removeFile(0, "LOST.BIN", err, true));
    CHECK(d.writeFile(0, "LOST.BIN", pattern(3000, 2), err));
    CHECK(d.strandedNote().empty() && d.list().size() == 2);
    // CP/M gave its blocks to another file: said, not hidden.
    std::memcpy(slot(1), slot(0), 32);
    std::memcpy(slot(1) + 1, "OTHER   ", 8);
    std::memcpy(slot(1) + 16, slot(50) + 16, 16);
    CHECK(d.open(img, SectorOrder::Dos, err));
    CHECK(d.list().size() == 3 && d.list().back().stranded && d.list().back().overwritten);
    // Garbage past slot 47 beside real files, in the order the user names.
    std::memset(slot(56), 0xFF, 256);
    CHECK(d.open(img, SectorOrder::Dos, err, true) && d.list().size() == 3);
    CHECK(d.writeFile(0, "MORE.BIN", pattern(100, 4), err));
    // And with no order named, when no other one reads a written file.
    CHECK(d.open(blankImage(), SectorOrder::Dos, err));
    CHECK(d.writeFile(0, "ONE.BIN", pattern(100, 5), err));
    auto one = d.image();
    std::memset(one.data() + (3 * 16 + kSkew[7]) * 256, 0xFF, 256);
    CHECK(d.open(one, SectorOrder::Dos, err) && !d.orderOverridden() && !d.orderAmbiguous());
    CHECK(d.writeFile(0, "MORE.BIN", pattern(100, 4), err) && d.list().size() == 2);
    // With no file at all in the first 48, it is not taken for a CP/M disk.
    for (int n = 0; n < 48; ++n) std::memset(slot(n), 0xE5, 32);
    CHECK(!d.open(img, SectorOrder::Dos, err));
    CHECK(!d.open(img, SectorOrder::Dos, err, true));
}

// One name in both halves of the directory: the file CP/M sees is made of slots
// 0-47 only, and nothing done to the other one reaches it.
void testSameNameSeenAndUnseen()
{
    CpmDisk d;
    std::string err;
    std::vector<uint8_t> back;
    const auto newer = pattern(3000, 1), older = pattern(2000, 2);
    CHECK(d.open(blankImage(), SectorOrder::Dos, err));
    CHECK(d.writeFile(0, "FOO.TXT", newer, err));
    CHECK(d.writeFile(0, "BAR.TXT", older, err));
    auto img = d.image();
    auto slot = [&img](int n) {
        return img.data() + (3 * 16 + kSkew[n / 8]) * 256 + (n % 8) * 32;
    };
    std::memcpy(slot(50), slot(1), 32);             // BAR's blocks, as an old FOO.TXT
    std::memcpy(slot(50) + 1, slot(0) + 1, 11);
    std::memset(slot(1), 0xE5, 32);
    slot(50)[9] |= 0x80;                            // R/O: CP/M cannot clear it there
    auto open = [&] { CHECK(d.open(img, SectorOrder::Dos, err, true)); };
    open();
    auto files = d.list();
    CHECK(files.size() == 2 && !files[0].stranded && files[0].bytes == 3072 && !files[0].readOnly);
    CHECK(files.size() == 2 && files[1].stranded && files[1].bytes == 2048 && files[1].firstByte == 0);
    CHECK(d.readFile(0, "FOO.TXT", back, err) && roundTrips(newer, back));
    CHECK(d.readFile(0, "FOO.TXT", back, err, true) && roundTrips(older, back));
    CHECK(d.removeFile(0, "FOO.TXT", err, true));   // the old one alone goes
    CHECK(d.strandedNote().empty() && d.readFile(0, "FOO.TXT", back, err) && roundTrips(newer, back));
    CHECK(!d.removeFile(0, "FOO.TXT", err, true));  // and never the live one instead
    open();
    CHECK(d.removeFile(0, "FOO.TXT", err));         // the live one alone goes
    CHECK(d.readFile(0, "FOO.TXT", back, err, true) && roundTrips(older, back));
    open();
    CHECK(d.writeFile(0, "FOO.TXT", pattern(500, 3), err));
    CHECK(d.readFile(0, "FOO.TXT", back, err, true) && roundTrips(older, back));

    // A file split between the halves: 40000 bytes, extents 0 1 2. CP/M sees
    // the first; the rest is kept apart and the two together are all of it.
    const auto whole = pattern(40000, 4);
    CHECK(d.open(blankImage(), SectorOrder::Dos, err) && d.writeFile(0, "FOO.TXT", whole, err));
    img = d.image();
    std::memcpy(slot(48), slot(1), 64);
    std::memset(slot(1), 0xE5, 64);
    open();
    files = d.list();
    CHECK(files.size() == 2 && files[0].bytes == 16384 && files[1].firstByte == 16384);
    CHECK(files.size() == 2 && files[0].bytes + files[1].bytes == 40064);
    CHECK(d.strandedNote().find("from byte 16384") != std::string::npos);
    std::vector<uint8_t> rest;
    CHECK(d.readFile(0, "FOO.TXT", back, err) && back.size() == 16384);
    CHECK(d.readFile(0, "FOO.TXT", rest, err, true));
    back.insert(back.end(), rest.begin(), rest.end());
    CHECK(roundTrips(whole, back));
    CHECK(d.removeFile(0, "FOO.TXT", err));
    CHECK(d.readFile(0, "FOO.TXT", back, err, true) && back == rest);
}

// A directory sector the formatter never wrote (zeros, not $E5) — ALS 3.01C
// Disks 2 and 3 end in one: its entries are free, not a reason to refuse.
void testZeroFilledDirectorySector()
{
    auto img = blankImage();
    for (int n : { 5, 7 })                          // slots 40-47 and 56-63
        std::memset(img.data() + (3 * 16 + kSkew[n]) * 256, 0x00, 256);
    CpmDisk d;
    std::string err;
    CHECK(d.open(img, SectorOrder::Dos, err));
    CHECK(d.list().empty());
    CHECK(d.freeBlocks() == 126);
    for (int i = 0; i < 48; ++i)
        CHECK(d.writeFile(0, "Z" + std::to_string(i), {}, err));
    CHECK(d.list().size() == 48);
}

// An all-zero track 3 reads as an all-free CP/M directory, and it is also
// what a lightly used DOS 3.3 disk and a fresh 140 KB ProDOS volume hold
// there: `pom2_cpm put` used to accept both and write a CP/M directory over
// them. Their own structure now refuses the open; a disk CP/M formatted
// ($E5 directory) still opens empty.
void testForeignDiskRefused()
{
    // DOS 3.3 after INIT: the VTOC on track 17 sector 0, track 3 untouched.
    std::vector<uint8_t> dos(kImageBytes, 0);
    {
        uint8_t* v = dos.data() + (17 * 16 + 0) * 256;
        v[0x01] = 17; v[0x02] = 15; v[0x03] = 3; v[0x06] = 254;
        v[0x27] = 122; v[0x34] = 35; v[0x35] = 16; v[0x36] = 0x00; v[0x37] = 0x01;
    }
    // An empty ProDOS volume: the volume directory header at block 2 (byte 4).
    auto prodosHeader = [](uint8_t* blk) {
        blk[4] = 0xF5;                                   // storage $F, name length 5
        std::memcpy(blk + 5, "BLANK", 5);
        blk[0x23] = 0x27; blk[0x24] = 0x0D;              // entry_length, entries_per_block
        blk[0x27] = 6;    blk[0x29] = 0x18; blk[0x2A] = 0x01;   // bit map at 6, 280 blocks
    };
    std::vector<uint8_t> po(kImageBytes, 0);
    prodosHeader(po.data() + 2 * 512);
    // The same volume as a `.dsk`: block 2's first half is ProDOS position 4,
    // DOS sector 11.
    std::vector<uint8_t> podsk(kImageBytes, 0);
    prodosHeader(podsk.data() + 11 * 256);

    std::string err;
    for (const SectorOrder o : { SectorOrder::Dos, SectorOrder::Prodos }) {
        CpmDisk d;
        CHECK(!d.open(dos, o, err));
        CHECK(err.find("DOS 3.3") != std::string::npos);
        CpmDisk p;
        CHECK(!p.open(po, o, err));
        CHECK(err.find("ProDOS") != std::string::npos);
        CpmDisk q;
        CHECK(!q.open(podsk, o, err));
        CHECK(err.find("ProDOS") != std::string::npos);
    }
    // A disk CP/M formatted is $E5 everywhere and still opens, empty.
    std::vector<uint8_t> formatted(kImageBytes, 0xE5);
    CpmDisk f;
    CHECK(f.open(formatted, SectorOrder::Dos, err));
    CHECK(f.list().empty());
    CHECK(f.writeFile(0, "NEW.COM", pattern(100, 2), err));
    // So does the synthesised blank (an $E5 directory, zeros elsewhere).
    CpmDisk b;
    CHECK(b.open(blankImage(), SectorOrder::Dos, err));
}

// CP/M 3 (the ALS card's CP/M Plus) writes two entries that are not files:
// the directory label (user $20: SET [NAME=...], INITDIR) and, after INITDIR,
// an SFCB (user $21) every fourth entry, whose bytes 1-31 are date stamps,
// not block numbers. open() used to refuse such a disk outright.
void testCpm3LabelAndStamps()
{
    auto img = blankImage();
    uint8_t* dir = img.data() + (3 * 16 + kSkew[0]) * 256;
    const uint8_t label[32] = { 0x20, 'A', 'L', 'S', 'D', 'I', 'S', 'K', '1', ' ', ' ', ' ',
                                0x31, 0, 0, 0 };
    std::memcpy(dir, label, 32);
    std::memset(dir + 3 * 32, 0xC8, 32);            // an SFCB full of stamps
    dir[3 * 32] = 0x21;
    // ALS's SET TYPE.COM [PASSWORD=...]: an XFCB, user $10 + 0, whose last
    // sixteen bytes are an encrypted password and no block numbers.
    const uint8_t xfcb[32] = { 0x10, 'T', 'Y', 'P', 'E', ' ', ' ', ' ', ' ', 'C', 'O', 'M',
                               0x80, 0x41, 0, 0,
                               0xE1, 0xF2, 0xD3, 0xC4, 0xB5, 0xA6, 0x97, 0x88, 0xFF, 0xFE };
    std::memcpy(dir + 2 * 32, xfcb, 32);
    const std::vector<uint8_t> before(dir, dir + 4 * 32);
    CpmDisk d;
    std::string err;
    CHECK(d.open(img, SectorOrder::Dos, err));
    CHECK(d.list().empty());
    CHECK(d.freeBlocks() == 126);                   // stamps are not blocks
    const auto data = pattern(40000, 5);
    CHECK(d.writeFile(0, "BIG.DAT", data, err));
    std::vector<uint8_t> back;
    CHECK(d.readFile(0, "BIG.DAT", back, err) && roundTrips(data, back));
    CHECK(d.list().size() == 1);
    CHECK(d.removeFile(0, "BIG.DAT", err));
    const uint8_t* after = d.image().data() + (3 * 16 + kSkew[0]) * 256;
    CHECK(std::memcmp(after, before.data(), 32) == 0);           // label kept
    // Entry 1 was the file's: its ten SFCB bytes are cleared, its neighbours' kept.
    for (int i = 0; i < 32; ++i)
        CHECK(after[96 + i] == (i >= 11 && i <= 20 ? 0 : before[96 + size_t(i)]));

    // The password entry follows its file: renamed with it, deleted with it.
    CHECK(d.writeFile(0, "TYPE.COM", data, err));
    CHECK(d.renameFile(0, "TYPE.COM", 3, "SHOW.COM", err));
    after = d.image().data() + (3 * 16 + kSkew[0]) * 256;
    CHECK(after[64] == 0x13 && std::memcmp(after + 65, "SHOW    COM", 11) == 0);
    CHECK(d.removeFile(3, "SHOW.COM", err));
    after = d.image().data() + (3 * 16 + kSkew[0]) * 256;
    CHECK(after[64] == 0xE5);
}

// The same disk in ProDOS order reads the same files.
void testProdosOrder()
{
    CpmDisk d;
    std::string err;
    CHECK(d.open(blankImage(), SectorOrder::Dos, err));
    const auto data = pattern(5000, 42);
    CHECK(d.writeFile(0, "PO.TXT", data, err));
    std::vector<uint8_t> po(kImageBytes);
    for (int t = 0; t < 35; ++t)
        for (int s = 0; s < 16; ++s)
            std::memcpy(po.data() + (t * 16 + kDosToProdos[s]) * 256,
                        d.image().data() + (t * 16 + s) * 256, 256);
    CpmDisk p;
    CHECK(p.open(po, SectorOrder::Prodos, err));
    std::vector<uint8_t> back;
    CHECK(p.readFile(0, "PO.TXT", back, err));
    CHECK(roundTrips(data, back));
    // Named in the wrong order (a `.dsk` holding a ProDOS-order CP/M disk),
    // the directory is found in the right one (bug hunt 2026-11-07); it was
    // refused, or read as empty.
    CpmDisk wrong;
    CHECK(wrong.open(po, SectorOrder::Dos, err));
    CHECK(wrong.orderOverridden() && wrong.order() == SectorOrder::Prodos);
    back.clear();
    CHECK(wrong.readFile(0, "PO.TXT", back, err));
    CHECK(roundTrips(data, back));
    // An empty directory proves nothing: the extension's order stands.
    CpmDisk empty;
    CHECK(empty.open(blankImage(), SectorOrder::Prodos, err));
    CHECK(!empty.orderOverridden() && empty.order() == SectorOrder::Prodos);
    for (int n = 0; n < 16; ++n) CHECK(kDosToCpm[kSkew[n]] == n);
    // CP/M order (.cpm): the de-skewed layout, convertible to DOS order.
    std::vector<uint8_t> cpm(kImageBytes);
    for (int t = 0; t < 35; ++t)
        for (int s = 0; s < 16; ++s)
            std::memcpy(cpm.data() + (t * 16 + kDosToCpm[s]) * 256,
                        d.image().data() + (t * 16 + s) * 256, 256);
    CpmDisk c;
    CHECK(c.open(cpm, SectorOrder::Cpm, err));
    back.clear();
    CHECK(c.readFile(0, "PO.TXT", back, err));
    CHECK(roundTrips(data, back));
    CHECK(c.imageInOrder(SectorOrder::Dos) == d.image());
    CHECK(orderForPath("a/b.cpm") == SectorOrder::Cpm);
    CHECK(orderForPath("x/DISK.PO") == SectorOrder::Prodos);
    CHECK(orderForPath("disk.dsk") == SectorOrder::Dos);
}

// A nearly empty disk reads as a CP/M directory in more than one order
// (sectors 0 and 15 are fixed points of every skew; the rest hold $E5), so
// the extension's order used to win: a DOS-order disk named .po took a
// `put` in ProDOS order, over the one sector of its only file (bug hunt
// 2026-12-22, repro: one 128-byte file in block 2, $E5 everywhere else).
void testOrderAmbiguity()
{
    // CP/M logical sector n of track t, written into a DOS-order image.
    auto at = [](std::vector<uint8_t>& img, int t, int n) {
        return img.data() + (size_t(t) * 16 + kSkew[n]) * 256;
    };
    std::vector<uint8_t> img(kImageBytes, 0xE5);
    uint8_t entry[32] = {};
    std::memcpy(entry + 1, "HELLO   TXT", 11);
    entry[15] = 1;                    // one record
    entry[16] = 2;                    // block 2
    std::memcpy(at(img, 3, 0), entry, 32);
    uint8_t rec[128];
    std::memset(rec, 0x1A, sizeof rec);
    std::memcpy(rec, "HELLO WORLD\r\n", 13);
    std::memcpy(at(img, 3, 8), rec, 128);   // block 2 = CP/M sectors 8-11

    // Named .po: the ProDOS reading lists HELLO.TXT too, but its first record
    // reads as never written; the DOS reading wins and a write is safe.
    CpmDisk misnamed;
    std::string err;
    CHECK(misnamed.open(img, SectorOrder::Prodos, err));
    CHECK(misnamed.order() == SectorOrder::Dos && misnamed.orderOverridden());
    CHECK(!misnamed.orderAmbiguous());
    std::vector<uint8_t> back;
    CHECK(misnamed.readFile(0, "HELLO.TXT", back, err));
    CHECK(back.size() == 128 && std::memcmp(back.data(), rec, 128) == 0);
    CHECK(misnamed.writeFile(0, "BIG.COM", pattern(6000, 7), err));
    back.clear();
    CHECK(misnamed.readFile(0, "HELLO.TXT", back, err));
    CHECK(back.size() == 128 && std::memcmp(back.data(), rec, 128) == 0);

    // A file that begins with zeros does not rule out the order the name gives
    // (bug hunt 2026-12-30): one 1 KB file, 512 zeros, 256 bytes of data, 256
    // zeros, in a DOS-order .dsk. Read in CP/M order its first record is data;
    // that order was taken without a word, and a write destroyed the file.
    std::vector<uint8_t> zero(kImageBytes, 0xE5);
    entry[15] = 8;                    // eight records
    std::memcpy(at(zero, 3, 0), entry, 32);
    for (const int n : { 8, 9, 11 }) std::memset(at(zero, 3, n), 0, 256);
    std::memset(at(zero, 3, 10), 'Z', 256);
    entry[15] = 1;
    CpmDisk zeros;
    CHECK(zeros.open(zero, SectorOrder::Dos, err));
    CHECK(zeros.order() == SectorOrder::Dos);
    back.clear();
    CHECK(zeros.readFile(0, "HELLO.TXT", back, err));
    CHECK(back.size() == 1024 && back[0] == 0 && back[512] == 'Z' && back[768] == 0);
    if (zeros.orderAmbiguous()) CHECK(!zeros.writeFile(0, "NEW.COM", pattern(100, 3), err));

    // Truly ambiguous: every track-3 sector that neither the DOS nor the
    // ProDOS reading takes as directory holds data, so HELLO.TXT's first
    // record is written in both readings. Writes are refused, the image is
    // left byte-identical, and the note names the way out.
    std::vector<uint8_t> amb(kImageBytes, 0xE5);
    std::memcpy(amb.data() + 3 * 16 * 256, entry, 32);   // position 0, both orders
    for (const int pos : { 2, 4, 7, 8, 11, 13 })
        std::memset(amb.data() + (3 * 16 + pos) * 256, 'X', 256);
    CpmDisk both;
    CHECK(both.open(amb, SectorOrder::Prodos, err));
    CHECK(both.orderAmbiguous() && both.order() == SectorOrder::Prodos);
    CHECK(both.ambiguityNote().find("--order") != std::string::npos);
    back.clear();
    CHECK(both.readFile(0, "HELLO.TXT", back, err));   // reading still works
    err.clear();
    CHECK(!both.writeFile(0, "NEW.COM", pattern(100, 3), err));
    CHECK(err.find("ProDOS") != std::string::npos && err.find("DOS,") != std::string::npos);
    CHECK(!both.removeFile(0, "HELLO.TXT", err));
    CHECK(both.image() == amb);
    // An order the user names settles it.
    CpmDisk named;
    CHECK(named.open(amb, SectorOrder::Dos, err, /*orderKnown=*/true));
    CHECK(!named.orderAmbiguous() && named.order() == SectorOrder::Dos);
    CHECK(named.writeFile(0, "NEW.COM", pattern(100, 3), err));

    // Real masters are never ambiguous, and each opens in its own order
    // (those not on this machine are skipped).
    int seen = 0;
    for (const char* rel : { "disks_5.4/dsk/cpm22.dsk", "disks_5.4/dsk/cpm60k.dsk",
                             "disks_5.4/dsk/als_cpm3_disk1.dsk",
                             "disks_5.4/dsk/als_cpm3_prodos_disk_301c.cpm",
                             "disks_5.4/dsk/applicard_cpm22.dsk",
                             "disks_5.4/dsk/premium_softcard_cpm225.dsk",
                             "disks_5.4/dsk/premium_softcard_cpm226.po",
                             "disks_5.4/dsk/softcard2_cpm228b.dsk" }) {
        const auto real = loadTracked(rel);
        if (real.empty()) continue;
        ++seen;
        CpmDisk m;
        const bool ok = m.open(real, orderForPath(rel), err);
        if (!ok || m.orderAmbiguous() || m.orderOverridden())
            std::fprintf(stderr, "  %s: open %d ambiguous %d overridden %d (%s)\n", rel, ok,
                         m.orderAmbiguous(), m.orderOverridden(), m.ambiguityNote().c_str());
        CHECK(ok && !m.orderAmbiguous() && !m.orderOverridden());
    }
    std::printf("cpm_disk_fs: %d CP/M master(s) checked for order ambiguity\n", seen);
}

void testTracked()
{
    const auto img22 = loadTracked("disks_5.4/dsk/cpm22.dsk");
    const auto img60 = loadTracked("disks_5.4/dsk/cpm60k.dsk");
    if (img22.empty() || img60.empty()) {
        std::fprintf(stderr, "FAIL: tracked CP/M masters not found\n");
        ++g_fail;
        return;
    }
    std::string err;
    CpmDisk d22;
    CHECK(d22.open(img22, SectorOrder::Dos, err));
    std::vector<uint8_t> dump;
    CHECK(d22.readFile(0, "DUMP.ASM", dump, err));
    CHECK(dump.size() == 4224);
    CHECK(dump.size() > 26 && std::memcmp(dump.data(), ";\tFILE DUMP PROGRAM, READS", 26) == 0);
    bool mbasic = false;
    for (const auto& f : d22.list())
        if (f.name == "MBASIC.COM") mbasic = f.blocks > 16;   // two extents, one file
    CHECK(mbasic);

    // The 60K sysgen: the user-31 "cp/m.sys" entry maps blocks 128-139
    // onto tracks 0-2. Not listed, never freed, never overwritten.
    CpmDisk d60;
    CHECK(d60.open(img60, SectorOrder::Dos, err));
    for (const auto& f : d60.list()) CHECK(f.user <= 15);
    CHECK(d60.freeBlocks() == 0);
    CHECK(!d60.writeFile(0, "X.COM", pattern(2000, 3), err));
    CHECK(d60.removeFile(0, "DUMP.ASM", err));
    CHECK(d60.writeFile(0, "X.COM", pattern(2000, 3), err));
    CHECK(std::memcmp(d60.image().data(), img60.data(), 3 * 16 * 256) == 0);
}


// ---- Text exchange (2026-11-01). CP/M text is CR LF, ends at a ^Z and is
// stored in whole 128-byte records; pom2_cpm used to copy bytes both ways,
// so a `get` of a source file handed the host CR LF, a ^Z and the record
// padding, and a `put` left CP/M bare LF with no end marker.
void testTextExchange()
{
    const std::string host = "LDA 1\nSTA 2\nEND\n";
    const std::vector<uint8_t> hostBytes(host.begin(), host.end());

    const auto cpm = CpmDisk::textToCpm(hostBytes);
    // CR LF line ends, and a ^Z where the text stops.
    CHECK(cpm.size() == host.size() + 3 + 1);          // 3 LFs gain a CR, + ^Z
    CHECK(cpm[5] == '\r' && cpm[6] == '\n');
    CHECK(cpm.back() == 0x1A);
    // Every LF is preceded by a CR: no bare LF reaches a CP/M file.
    for (std::size_t i = 0; i < cpm.size(); ++i)
        CHECK(cpm[i] != '\n' || (i > 0 && cpm[i - 1] == '\r'));

    // And back, byte for byte.
    const auto back = CpmDisk::textFromCpm(cpm);
    CHECK(std::string(back.begin(), back.end()) == host);

    // The record padding goes with the end marker: what a real CP/M file
    // looks like after `writeFile` pads it.
    std::vector<uint8_t> padded = cpm;
    padded.resize(128, 0x1A);
    const auto unpadded = CpmDisk::textFromCpm(padded);
    CHECK(std::string(unpadded.begin(), unpadded.end()) == host);

    // CRLF in, and a lone CR (old Mac), both normalise.
    for (const char* src : { "A\r\nB\r\n", "A\rB\r", "A\nB\n" }) {
        const std::string s = src;
        const auto round = CpmDisk::textFromCpm(
            CpmDisk::textToCpm({ s.begin(), s.end() }));
        CHECK(std::string(round.begin(), round.end()) == "A\nB\n");
    }

    // Empty text is a lone ^Z, and comes back empty.
    CHECK(CpmDisk::textToCpm({}).size() == 1);
    CHECK(CpmDisk::textFromCpm(CpmDisk::textToCpm({})).empty());

    // A ^Z inside the text truncates there — CP/M 2.2 has no byte count, so
    // this is a property of the format, not a choice.
    const std::vector<uint8_t> cut = { 'A', 0x1A, 'B' };
    CHECK(CpmDisk::textFromCpm(cut).size() == 1);
}

// Which files are text, and the host name that says so.
void testTextNaming()
{
    CHECK(extensionMeansText("PROG.ASM"));
    CHECK(extensionMeansText("read.me"));              // case-insensitive
    CHECK(extensionMeansText("NOTES.TXT"));
    CHECK(extensionMeansText("HELLO.C") && extensionMeansText("HELLO.H"));
    CHECK(extensionMeansText("OLD.BAK"));
    CHECK(!extensionMeansText("BTERM.COM"));
    CHECK(!extensionMeansText("NOTES"));               // no extension at all
    // BASIC-80 tokenizes unless told `,A`, so BAS is NOT text by default.
    CHECK(!extensionMeansText("GAME.BAS"));

    // Export: `.TXT` marks a converted file, and is never doubled.
    CHECK(hostNameForCpm("PROG.ASM", true)  == "PROG.ASM.TXT");
    CHECK(hostNameForCpm("READ.ME",  true)  == "READ.ME.TXT");
    CHECK(hostNameForCpm("README.TXT", true) == "README.TXT");
    CHECK(hostNameForCpm("BTERM.COM", false) == "BTERM.COM");

    // Import: the marker comes off when what is left has its own extension.
    bool isText = false;
    CHECK(cpmNameFromHost("PROG.ASM.TXT", isText) == "PROG.ASM" && isText);
    CHECK(cpmNameFromHost("README.TXT", isText) == "README.TXT" && isText);
    CHECK(cpmNameFromHost("BTERM.COM", isText) == "BTERM.COM" && !isText);
    CHECK(cpmNameFromHost("PROG.ASM", isText) == "PROG.ASM" && isText);
    CHECK(cpmNameFromHost("GAME.BAS", isText) == "GAME.BAS" && !isText);
    // A path is accepted; only the leaf is the name.
    CHECK(cpmNameFromHost("some/dir/PROG.ASM.TXT", isText) == "PROG.ASM");

    // Every CP/M name that round-trips must come back as itself.
    for (const char* n : { "PROG.ASM", "READ.ME", "README.TXT", "BTERM.COM",
                           "GAME.BAS", "LETTER.DOC" }) {
        const bool text = extensionMeansText(n);
        bool backText = false;
        CHECK(cpmNameFromHost(hostNameForCpm(n, text), backText) == n);
        CHECK(backText == text);
    }

    // The one documented loss: an extensionless file taken off AS TEXT by
    // override cannot say it was extensionless.
    bool t2 = false;
    CHECK(hostNameForCpm("NOTES", true) == "NOTES.TXT");
    CHECK(cpmNameFromHost("NOTES.TXT", t2) == "NOTES.TXT");   // not "NOTES"
}

// Disk Commander renames a file, moves it to another user area and keeps its
// attributes; the blocks stay where they are.
void testRenameAndAttributes()
{
    CpmDisk d;
    std::string err;
    CHECK(d.open(blankImage(), SectorOrder::Dos, err));
    const auto big = pattern(20000, 3);          // two extents
    CHECK(d.writeFile(0, "BIG.DAT", big, err) && d.writeFile(3, "TAKEN.DAT", pattern(10, 1), err));
    const int room = d.freeBlocks();
    CHECK(d.setAttributes(0, "BIG.DAT", false, true, err));
    CHECK(d.renameFile(0, "BIG.DAT", 3, "other.bin", err) && d.freeBlocks() == room);
    std::vector<uint8_t> out;
    CHECK(!d.readFile(0, "BIG.DAT", out, err));
    CHECK(d.readFile(3, "OTHER.BIN", out, err) && roundTrips(big, out));
    const auto files = d.list();
    CHECK(files.size() == 2);
    for (const auto& f : files) if (f.name == "OTHER.BIN") CHECK(f.system && !f.readOnly && f.user == 3);

    const auto before = d.image();
    CHECK(!d.renameFile(3, "OTHER.BIN", 3, "TAKEN.DAT", err) && err.find("already") != std::string::npos);
    CHECK(!d.renameFile(3, "OTHER.BIN", 16, "A", err));
    CHECK(!d.renameFile(3, "OTHER.BIN", 3, "TOOLONGNAME.X", err));
    CHECK(!d.renameFile(3, "ABSENT", 3, "B", err));
    CHECK(d.image() == before);
    CHECK(d.renameFile(3, "OTHER.BIN", 3, "OTHER.BIN", err) && d.image() == before);   // its own name

    CHECK(d.setAttributes(3, "OTHER.BIN", true, false, err));
    CHECK(!d.renameFile(3, "OTHER.BIN", 3, "FREE", err) && err.find("read-only") != std::string::npos);
    CHECK(d.setAttributes(3, "OTHER.BIN", false, false, err) && d.renameFile(3, "OTHER.BIN", 3, "FREE", err));
}

} // namespace

int main()
{
    testRenameAndAttributes();
    testBlank();
    testCaseOfNames();
    testDirectoryBoundaries();
    testReadOnlyAttribute();
    testDirectoryFull();
    testEntriesPastFortyEight();
    testSameNameSeenAndUnseen();
    testZeroFilledDirectorySector();
    testForeignDiskRefused();
    testCpm3LabelAndStamps();
    testProdosOrder();
    testOrderAmbiguity();
    testTracked();
    testTextExchange();
    testTextNaming();
    if (g_fail) { std::fprintf(stderr, "cpm_disk_fs: %d failure(s)\n", g_fail); return 1; }
    std::printf("cpm_disk_fs: PASS\n");
    return 0;
}
