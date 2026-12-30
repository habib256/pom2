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

// dos33_disk_fs — pom2_dos33's library (Dos33DiskFs.h) and the Applesoft
// listing (ApplesoftListing.h).
//
//  1. A blank DOS 3.3 volume built here (VTOC + catalog on track 17, as
//     INIT lays them out): put / get / rm round trips for T, B and A files,
//     a multi-list file (> 122 sectors), the free count coming back, a locked
//     file refused, disk full refused with the image untouched.
//  2. The same volume in ProDOS order reads the same.
//  3. Applesoft tokens back to text.
//  4. The DOS 3.3 System Master, when present: HELLO's first line.

#include "ApplesoftListing.h"
#include "Dos33DiskFs.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace pom2::dos33fs;

namespace {

int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    ++g_fail; } } while (0)

uint8_t* sec(std::vector<uint8_t>& img, int t, int s) { return img.data() + (t * 16 + s) * 256; }

// What INIT writes: VTOC at 17/0, catalog 17/15 down to 17/1, tracks 0-2
// (DOS) and 17 in use.
std::vector<uint8_t> blankVolume()
{
    std::vector<uint8_t> img(kImageBytes, 0);
    uint8_t* v = sec(img, 17, 0);
    v[0x01] = 17; v[0x02] = 15; v[0x03] = 3; v[0x06] = 254; v[0x27] = 122;
    v[0x30] = 17; v[0x31] = 1; v[0x34] = 35; v[0x35] = 16; v[0x36] = 0; v[0x37] = 1;
    for (int t = 0; t < 35; ++t) {
        const bool used = t <= 2 || t == 17;
        v[0x38 + t * 4] = used ? 0 : 0xFF;
        v[0x39 + t * 4] = used ? 0 : 0xFF;
    }
    for (int s = 15; s >= 1; --s) {
        uint8_t* c = sec(img, 17, s);
        if (s > 1) { c[0x01] = 17; c[0x02] = uint8_t(s - 1); }
    }
    return img;
}

std::vector<uint8_t> toProdos(const std::vector<uint8_t>& dos)
{
    static const uint8_t k[16] = { 0, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 15 };
    std::vector<uint8_t> out(dos.size());
    for (int t = 0; t < 35; ++t)
        for (int s = 0; s < 16; ++s)
            std::memcpy(out.data() + (t * 16 + k[s]) * 256, dos.data() + (t * 16 + s) * 256, 256);
    return out;
}

void testBrokenCatalogLink()
{
    auto volume = blankVolume();
    sec(volume, 17, 15)[0x0B] = 18;
    std::fill_n(sec(volume, 17, 15) + 0x0E, 30, 0xC1);
    // Every other entry deleted: an unused one would end the catalog before
    // the link.
    for (int s = 15; s >= 1; --s)
        for (int i = s == 15 ? 1 : 0; i < 7; ++i) sec(volume, 17, s)[0x0B + 35 * i] = 0xFF;
    auto* last = sec(volume, 17, 1);
    last[0x01] = 17;
    last[0x02] = 15;
    Dos33Disk disk;
    std::string err;
    CHECK(disk.open(std::move(volume), SectorOrder::Dos, err));
    CHECK(disk.list().size() == 1);
    CHECK(disk.list(&err).empty() && err.find("cyclic DOS 3.3 catalog") != std::string::npos);
}

// [C] DOS 3.3 $ADD4 and $B1EE: a track byte of $00 ends the catalog, in this
// sector and the next ones; one with bit 7 set is a deleted file.
void testCatalogEndMark()
{
    Dos33Disk disk;
    std::string error;
    CHECK(disk.open(blankVolume(), SectorOrder::Dos, error));
    for (const char* n : { "ONE", "TWO", "THREE", "FOUR", "FIVE", "SIX", "SEVEN", "EIGHT" })
        CHECK(disk.writeFile(n, FileType::Binary, std::vector<uint8_t>(10, uint8_t(n[0])), 0x2000, error));
    CHECK(disk.list().size() == 8);
    auto img = disk.image();
    sec(img, 17, 15)[0x0B + 35] = 0x92;       // TWO: bit 7 set, not $FF
    sec(img, 17, 15)[0x0B + 70] = 0;          // THREE: the end mark
    CHECK(disk.open(img, SectorOrder::Dos, error));
    CHECK(disk.list().size() == 1 && disk.list()[0].name == "ONE");
    CHECK(disk.list(&error).size() == 1 && error.empty());
    std::vector<uint8_t> raw;
    CHECK(disk.readFile("ONE", raw, error));
    for (const char* n : { "TWO", "FOUR", "EIGHT" }) CHECK(!disk.readFile(n, raw, error));
    CHECK(!disk.removeFile("FOUR", error));
    CHECK(disk.image() == img);               // reading never touches the image
    // A new file takes the deleted entry, the next one the end mark: the
    // files behind it are back, whole, as under DOS.
    CHECK(disk.writeFile("NINE", FileType::Binary, std::vector<uint8_t>(10, 9), 0x2000, error));
    CHECK(disk.list().size() == 2);
    CHECK(disk.writeFile("TEN", FileType::Binary, std::vector<uint8_t>(10, 10), 0x2000, error));
    CHECK(disk.list().size() == 8);
    CHECK(disk.readFile("EIGHT", raw, error) && raw[4] == 'E');
}

void testDamagedFileAllocation()
{
    Dos33Disk disk;
    std::string error;
    CHECK(disk.open(blankVolume(), SectorOrder::Dos, error));
    CHECK(disk.writeFile("MULTI", FileType::Text, std::vector<uint8_t>(123 * 256, 0xC1), 0, error));
    const auto original = disk.image();
    for (int scenario = 0; scenario < 4; ++scenario) {
        auto damaged = original;
        const auto* entry = sec(damaged, 17, 15) + 0x0B;
        auto* first = sec(damaged, entry[0], entry[1]);
        auto* second = sec(damaged, first[1], first[2]);
        switch (scenario) {
        case 0: // Two logical sectors point at the same physical sector.
            std::copy_n(first + 0x0C, 2, first + 0x0E);
            break;
        case 1: // The file claims its next T/S list as data.
            std::copy_n(first + 1, 2, first + 0x0C);
            break;
        case 2: // Deleting this file would mark the VTOC free.
            first[0x0C] = 17;
            first[0x0D] = 0;
            break;
        case 3: // Two list sectors assign different data to logical sector zero.
            second[5] = second[6] = 0;
            break;
        }
        CHECK(disk.open(damaged, SectorOrder::Dos, error));
        std::vector<uint8_t> raw;
        CHECK(!disk.readFile("MULTI", raw, error) && error.find("damaged T/S list") != std::string::npos);
        CHECK(!disk.removeFile("MULTI", error));
        CHECK(disk.image() == damaged);
    }
}

// A VTOC out of step with the catalog: AAA is catalogued, but its sectors
// are marked free. DOS's own allocator would hand them out; this tool
// promised not to damage a file, and `put BBB` overwrote AAA (bug hunt
// 2026-12-09). Same for two files cross-linked on one sector, one removed.
void testBitmapOutOfStep()
{
    const auto setFreeBit = [](std::vector<uint8_t>& img, int t, int s) {
        sec(img, 17, 0)[0x38 + t * 4 + (s >= 8 ? 0 : 1)] |= uint8_t(1u << (s & 7));
    };
    Dos33Disk disk;
    std::string error;
    CHECK(disk.open(blankVolume(), SectorOrder::Dos, error));
    CHECK(disk.writeFile("AAA", FileType::Binary, std::vector<uint8_t>(600, 0xAA), 0x2000, error));
    auto img = disk.image();
    const uint8_t* entry = sec(img, 17, 15) + 0x0B;
    const int lt = entry[0], ls = entry[1];
    setFreeBit(img, lt, ls);
    const uint8_t* list = sec(img, lt, ls);
    for (int i = 0; i < 3; ++i) setFreeBit(img, list[0x0C + 2 * i], list[0x0D + 2 * i]);
    CHECK(disk.open(img, SectorOrder::Dos, error));
    CHECK(disk.writeFile("BBB", FileType::Binary, std::vector<uint8_t>(600, 0xBB), 0x2000, error));
    std::vector<uint8_t> raw;
    CHECK(disk.readFile("AAA", raw, error));
    CHECK(raw.size() >= 604 && raw[4] == 0xAA && raw[603] == 0xAA);
    CHECK(disk.readFile("BBB", raw, error) && raw.size() >= 604 && raw[4] == 0xBB);

    // Cross-linked: CCC's first data sector is also AAA's. Removing CCC
    // frees it; a put after must not take it from AAA.
    CHECK(disk.open(blankVolume(), SectorOrder::Dos, error));
    CHECK(disk.writeFile("AAA", FileType::Binary, std::vector<uint8_t>(600, 0xAA), 0x2000, error));
    CHECK(disk.writeFile("CCC", FileType::Binary, std::vector<uint8_t>(600, 0xCC), 0x2000, error));
    img = disk.image();
    const uint8_t* a = sec(img, 17, 15) + 0x0B;
    const uint8_t* c = sec(img, 17, 15) + 0x0B + 35;
    const uint8_t* aList = sec(img, a[0], a[1]);
    uint8_t* cList = sec(img, c[0], c[1]);
    cList[0x0C] = aList[0x0C];
    cList[0x0D] = aList[0x0D];
    CHECK(disk.open(img, SectorOrder::Dos, error));
    CHECK(disk.removeFile("CCC", error));
    CHECK(disk.writeFile("DDD", FileType::Binary, std::vector<uint8_t>(600, 0xDD), 0x2000, error));
    CHECK(disk.readFile("AAA", raw, error) && raw.size() >= 604 && raw[4] == 0xAA);

    // A catalogued file whose T/S list is damaged: its sectors are unknown,
    // so a put refuses rather than guess, and the image is untouched.
    CHECK(disk.open(blankVolume(), SectorOrder::Dos, error));
    CHECK(disk.writeFile("AAA", FileType::Binary, std::vector<uint8_t>(600, 0xAA), 0x2000, error));
    img = disk.image();
    const uint8_t* e = sec(img, 17, 15) + 0x0B;
    uint8_t* l = sec(img, e[0], e[1]);
    l[0x0E] = l[0x0C]; l[0x0F] = l[0x0D];                // two entries, one sector
    CHECK(disk.open(img, SectorOrder::Dos, error));
    CHECK(!disk.writeFile("EEE", FileType::Binary, std::vector<uint8_t>(10, 1), 0x2000, error));
    CHECK(error.find("cannot be trusted") != std::string::npos);
    CHECK(disk.image() == img);

    // The same entry after the catalog's end (track byte 0), which DOS never
    // reads: the disk is sound and takes files, one after the other.
    uint8_t* first = sec(img, 17, 15) + 0x0B;
    std::copy_n(first, 35, first + 35);
    std::fill_n(first, 35, 0);
    CHECK(disk.open(img, SectorOrder::Dos, error));
    CHECK(disk.writeFile("EEE", FileType::Binary, std::vector<uint8_t>(10, 1), 0x2000, error));
    CHECK(disk.writeFile("FFF", FileType::Binary, std::vector<uint8_t>(10, 2), 0x2000, error));
    CHECK(disk.readFile("EEE", raw, error) && raw.size() > 4 && raw[4] == 1);
    CHECK(disk.readFile("FFF", raw, error) && raw.size() > 4 && raw[4] == 2);
    // A whole file there keeps its sectors, whatever the bitmap says.
    CHECK(disk.open(blankVolume(), SectorOrder::Dos, error));
    CHECK(disk.writeFile("AAA", FileType::Binary, std::vector<uint8_t>(600, 0xAA), 0x2000, error));
    const auto freeMap = blankVolume();
    img = disk.image();
    std::copy_n(freeMap.begin() + 17 * 16 * 256 + 0x38, 140, sec(img, 17, 0) + 0x38);
    first = sec(img, 17, 15) + 0x0B;
    std::copy_n(first, 35, first + 35);
    std::fill_n(first, 35, 0);
    CHECK(disk.open(img, SectorOrder::Dos, error));
    CHECK(disk.writeFile("EEE", FileType::Binary, std::vector<uint8_t>(600, 0xEE), 0x2000, error));
    CHECK(disk.readFile("AAA", raw, error) && raw.size() >= 604 && raw[4] == 0xAA);
}

// GAME and Game are two files for DOS: each is reached by its own spelling,
// and a third one names neither.
void testCaseOfNames()
{
    Dos33Disk disk;
    std::string error;
    CHECK(disk.open(blankVolume(), SectorOrder::Dos, error));
    CHECK(disk.writeFile("GAME", FileType::Binary, std::vector<uint8_t>(300, 0x11), 0x2000, error));
    CHECK(disk.writeFile("OTHER", FileType::Binary, std::vector<uint8_t>(300, 0x22), 0x2000, error));
    auto img = disk.image();
    uint8_t* second = sec(img, 17, 15) + 0x0B + 35;
    const char* name = "Game ";
    for (int i = 0; i < 5; ++i) second[3 + i] = uint8_t(name[i] | 0x80);
    CHECK(disk.open(img, SectorOrder::Dos, error));
    std::vector<uint8_t> raw;
    CHECK(disk.readFile("Game", raw, error) && raw.size() > 4 && raw[4] == 0x22);
    CHECK(disk.readFile("GAME", raw, error) && raw.size() > 4 && raw[4] == 0x11);
    CHECK(!disk.readFile("game", raw, error));
    CHECK(disk.removeFile("Game", error));
    CHECK(disk.list().size() == 1 && disk.list()[0].name == "GAME");
    CHECK(disk.readFile("game", raw, error) && raw[4] == 0x11);   // one spelling: any case
}

// Leftover pairs past a binary's length (Beagle Bros' Extra K) and a title
// line pointing at the catalog: the file reads, and a put goes through.
// A sector beside track 0 is nothing: the list ends, the pair is a hole.
void testTrackZeroEndsAList()
{
    Dos33Disk disk;
    std::string error;
    CHECK(disk.open(blankVolume(), SectorOrder::Dos, error));
    CHECK(disk.writeFile("NOTE", FileType::Text, std::vector<uint8_t>(600, 0xC1), 0, error));
    auto img = disk.image();
    const uint8_t* entry = sec(img, 17, 15) + 0x0B;
    uint8_t* list = sec(img, entry[0], entry[1]);
    list[1] = 0; list[2] = 5;                    // next list "0/5"
    list[0x0C + 2 * 40 + 1] = 7;                 // pair 40 "0/7"
    CHECK(disk.open(img, SectorOrder::Dos, error));
    const std::vector<uint8_t> track0Map(sec(img, 17, 0) + 0x38, sec(img, 17, 0) + 0x3C);
    std::vector<uint8_t> raw;
    CHECK(disk.readFile("NOTE", raw, error) && raw.size() == 768);
    CHECK(disk.removeFile("NOTE", error));
    img = disk.image();
    CHECK(std::equal(track0Map.begin(), track0Map.end(), sec(img, 17, 0) + 0x38));
}

void testLeftoverPairs()
{
    Dos33Disk disk;
    std::string error;
    CHECK(disk.open(blankVolume(), SectorOrder::Dos, error));
    CHECK(disk.writeFile("SCREENS", FileType::Binary, std::vector<uint8_t>(600, 0x33), 0x4000, error));
    CHECK(disk.writeFile("TITLE", FileType::Binary, std::vector<uint8_t>(1, 0), 0x4000, error));
    auto img = disk.image();
    uint8_t* entry = sec(img, 17, 15) + 0x0B;
    uint8_t* list = sec(img, entry[0], entry[1]);
    for (int i = 60; i < 70; ++i) { list[0x0C + 2 * i] = 0xC1; list[0x0D + 2 * i] = 0xD2; }
    entry[35] = 17; entry[36] = 15;
    CHECK(disk.open(img, SectorOrder::Dos, error));
    std::vector<uint8_t> raw;
    CHECK(disk.readFile("SCREENS", raw, error));
    CHECK(Dos33Disk::payload(4, raw) == std::vector<uint8_t>(600, 0x33));
    CHECK(disk.writeFile("NEW", FileType::Binary, std::vector<uint8_t>(600, 0x44), 0x2000, error));
    CHECK(disk.readFile("SCREENS", raw, error) && Dos33Disk::payload(4, raw) == std::vector<uint8_t>(600, 0x33));
    // Pairs that do not cover the length are still damage.
    img = disk.image();
    entry = sec(img, 17, 15) + 0x0B;
    sec(img, entry[0], entry[1])[0x0C + 2] = 0xC1;
    CHECK(disk.open(img, SectorOrder::Dos, error));
    CHECK(!disk.readFile("SCREENS", raw, error));
    CHECK(!disk.writeFile("MORE", FileType::Binary, std::vector<uint8_t>(600, 0x55), 0x2000, error));
}

void testVolume()
{
    Dos33Disk d;
    std::string err;
    CHECK(d.open(blankVolume(), SectorOrder::Dos, err));
    CHECK(typeLetter(0x20) == 'A' && typeLetter(0x40) == 'B');
    CHECK(typeLetter(0xA0) == 'A' && typeLetter(0xC0) == 'B');  // locked
    const int free0 = d.freeSectors();
    CHECK(free0 == 31 * 16);
    CHECK(d.list().empty());

    // Text: host lines in, DOS text on disk, host lines back.
    const std::string note = "HELLO WORLD\nSECOND LINE\n";
    CHECK(d.writeFile("note", FileType::Text,
                      Dos33Disk::textToDos({ note.begin(), note.end() }), 0, err));
    std::vector<uint8_t> raw;
    CHECK(d.readFile("NOTE", raw, err));
    CHECK(raw.size() == 256 && raw[0] == ('H' | 0x80) && raw[11] == 0x8D);
    const auto back = Dos33Disk::textFromDos(Dos33Disk::payload(0x00, raw));
    CHECK(std::string(back.begin(), back.end()) == note);

    // Binary: address + length header, a 40 KB payload over two T/S lists.
    std::vector<uint8_t> big(40000);
    for (std::size_t i = 0; i < big.size(); ++i) big[i] = uint8_t(i * 7);
    CHECK(d.writeFile("BIG.BIN", FileType::Binary, big, 0x0803, err));
    CHECK(d.readFile("big.bin", raw, err));
    uint16_t addr = 0;
    CHECK(Dos33Disk::payload(0x04, raw, &addr) == big && addr == 0x0803);
    const auto files = d.list();
    CHECK(files.size() == 2 && files[1].name == "BIG.BIN" && files[1].sectors == 157 + 2);

    // Replace keeps one entry; remove gives every sector back.
    CHECK(d.writeFile("NOTE", FileType::Text, Dos33Disk::textToDos({ 'X', '\n' }), 0, err));
    CHECK(d.list().size() == 2);
    CHECK(d.removeFile("BIG.BIN", err) && d.removeFile("note", err));
    CHECK(d.freeSectors() == free0 && d.list().empty());
    CHECK(!d.removeFile("NOTE", err));

    // Locked: refused to replace and to remove.
    CHECK(d.writeFile("KEEP", FileType::Applesoft, { 1, 2, 3 }, 0, err));
    std::vector<uint8_t> img = d.image();
    sec(img, 17, 15)[0x0B + 2] |= 0x80;
    CHECK(d.open(img, SectorOrder::Dos, err));
    CHECK(d.list()[0].locked);
    CHECK(!d.removeFile("KEEP", err));
    CHECK(!d.writeFile("KEEP", FileType::Text, {}, 0, err));

    // Disk full: refused, nothing changed.
    const std::vector<uint8_t> before = d.image();
    std::vector<uint8_t> giant(std::size_t(d.freeSectors()) * 256 + 1000);
    CHECK(!d.writeFile("GIANT", FileType::Text, giant, 0, err));
    CHECK(err == "disk full");
    CHECK(d.image() == before);

    // Names DOS cannot hold.
    CHECK(!d.writeFile("1ABC", FileType::Text, {}, 0, err));
    CHECK(!d.writeFile("A,B", FileType::Text, {}, 0, err));
    CHECK(!d.writeFile(std::string(31, 'A'), FileType::Text, {}, 0, err));
    // Bug hunt 2026-11-17: a byte the 7-bit catalog cannot hold. "CAFé"
    // was stored as "CAFC)" — a second put added a second entry DOS never
    // reaches, and the typed name found neither. Refused, nothing changed.
    const std::vector<uint8_t> clean = d.image();
    const std::size_t entries = d.list().size();
    CHECK(!d.writeFile("CAF\xC3\xA9", FileType::Text, { 'X' }, 0, err));
    CHECK(!d.writeFile("TAB\tNAME", FileType::Text, { 'X' }, 0, err));
    CHECK(d.image() == clean && d.list().size() == entries);
}

void testProdosOrder()
{
    Dos33Disk a;
    std::string err;
    CHECK(a.open(blankVolume(), SectorOrder::Dos, err));
    CHECK(a.writeFile("F", FileType::Binary, { 9, 8, 7 }, 0x2000, err));
    Dos33Disk b;
    CHECK(b.open(toProdos(a.image()), SectorOrder::Prodos, err));
    std::vector<uint8_t> raw;
    CHECK(b.readFile("F", raw, err) && Dos33Disk::payload(0x04, raw) == std::vector<uint8_t>({ 9, 8, 7 }));
    CHECK(orderForPath("x.po") == SectorOrder::Prodos && orderForPath("x.DSK") == SectorOrder::Dos);
}

// A DOS-order disk named `.po` (and a ProDOS-order one named `.dsk`): the
// VTOC passes in both orders, so only the catalog chain can tell, and the
// extension's order used to lose every entry past catalog sector 17/14 and
// WRITE each sector to the wrong place (bug hunt 2026-11-07).
void testWrongExtension()
{
    Dos33Disk a;
    std::string err;
    CHECK(a.open(blankVolume(), SectorOrder::Dos, err));
    CHECK(!a.orderOverridden());
    for (int i = 0; i < 9; ++i)   // 7 entries a catalog sector: two sectors used
        CHECK(a.writeFile(std::string("F") + char('A' + i), FileType::Binary,
                          { uint8_t(i), 1, 2 }, uint16_t(0x2000 + i), err));
    const std::vector<uint8_t> dosImage = a.image();

    Dos33Disk b;   // the same bytes, opened as if named GAME.po
    CHECK(b.open(dosImage, SectorOrder::Prodos, err));
    CHECK(b.orderOverridden() && b.order() == SectorOrder::Dos);
    CHECK(b.list().size() == 9);
    CHECK(b.writeFile("NEW", FileType::Binary, { 7, 7, 7 }, 0x4000, err));
    Dos33Disk c;   // read back in the order the disk really has
    CHECK(c.open(b.image(), SectorOrder::Dos, err));
    std::vector<uint8_t> raw;
    for (int i = 0; i < 9; ++i) {
        CHECK(c.readFile(std::string("F") + char('A' + i), raw, err));
        CHECK(Dos33Disk::payload(0x04, raw) == std::vector<uint8_t>({ uint8_t(i), 1, 2 }));
    }
    uint16_t addr = 0;
    CHECK(c.readFile("NEW", raw, err) && Dos33Disk::payload(0x04, raw, &addr) == std::vector<uint8_t>({ 7, 7, 7 }));
    CHECK(addr == 0x4000);

    Dos33Disk p;   // ProDOS-order bytes named `.dsk`
    CHECK(p.open(toProdos(dosImage), SectorOrder::Dos, err));
    CHECK(p.orderOverridden() && p.order() == SectorOrder::Prodos && p.list().size() == 9);
}

// A random-access text file: fixed-length records, $00 between them and
// 0/0 holes for sectors never written. `payload` used to stop at the first
// $00 and keep record 0 alone (bug hunt 2026-11-07).
void testRandomAccessText()
{
    Dos33Disk d;
    std::string err;
    CHECK(d.open(blankVolume(), SectorOrder::Dos, err));
    const char* r0 = "ALPHA\n"; const char* r3 = "OMEGA\n";
    const auto t0 = Dos33Disk::textToDos({ r0, r0 + 6 });
    const auto t3 = Dos33Disk::textToDos({ r3, r3 + 6 });
    std::vector<uint8_t> recs(768 + t3.size(), 0);  // record length 256
    std::copy(t0.begin(), t0.end(), recs.begin());
    std::copy(t3.begin(), t3.end(), recs.begin() + 768);
    CHECK(d.writeFile("RAND", FileType::Text, recs, 0, err));
    std::vector<uint8_t> img = d.image();
    // Records 1 and 2 were never written: make their sectors holes.
    uint8_t* list = sec(img, 18, 15);
    CHECK(list[0x0C + 2] != 0);
    list[0x0C + 2] = 0; list[0x0D + 2] = 0;
    list[0x0C + 4] = 0; list[0x0D + 4] = 0;
    CHECK(d.open(img, SectorOrder::Dos, err));
    std::vector<uint8_t> raw;
    CHECK(d.readFile("RAND", raw, err));
    CHECK(Dos33Disk::payload(0x00, raw) == recs);
    // $00 survives the host trip both ways.
    CHECK(Dos33Disk::textToDos({ 'A', 0, 'B' }) == std::vector<uint8_t>({ 0xC1, 0x00, 0xC2 }));
    // A sequential file still ends at its $00.
    CHECK(Dos33Disk::payload(0x00, { 0xC1, 0xC2, 0x00, 0x00 }) == std::vector<uint8_t>({ 0xC1, 0xC2 }));
}

// "FOO " is FOO: the catalog's names are right-trimmed, so the asked-for
// one must be too, or `put` added a second FOO that DOS never sees.
void testTrailingBlank()
{
    Dos33Disk d;
    std::string err;
    CHECK(d.open(blankVolume(), SectorOrder::Dos, err));
    CHECK(d.writeFile("FOO", FileType::Binary, { 1 }, 0x2000, err));
    CHECK(d.writeFile("FOO  ", FileType::Binary, { 2 }, 0x2000, err));
    CHECK(d.list().size() == 1);
    std::vector<uint8_t> raw;
    CHECK(d.readFile("FOO ", raw, err) && Dos33Disk::payload(0x04, raw) == std::vector<uint8_t>({ 2 }));
}

void testListing()
{
    // 10 HOME : PRINT "HI"   20 IF A=<1 THEN 10   (links as if at $0801)
    const std::vector<uint8_t> prog = {
        0x0D, 0x08, 0x0A, 0x00, 0x97, ':', 0xBA, '"', 'H', 'I', '"', 0x00,
        0x00,
    };
    // The second line, tokenised: IF A = < 1 THEN 10.
    std::vector<uint8_t> p2 = { 0x1A, 0x08, 0x14, 0x00, 0xAD, 'A', 0xD0, 0xD1, '1', 0xC4, '1', '0', 0x00,
                                0x00, 0x00 };
    std::vector<uint8_t> all(prog.begin(), prog.end() - 1);
    all.insert(all.end(), p2.begin(), p2.end());
    const std::string text = pom2::applesoft::list(0, [&](uint16_t a) {
        return a < all.size() ? all[a] : uint8_t(0);
    }, all.size());
    CHECK(text == "10 HOME : PRINT \"HI\"\n20 IF A=<1 THEN 10\n");
    if (g_fail) std::fprintf(stderr, "listing was:\n%s", text.c_str());
    CHECK(std::string(pom2::applesoft::keyword(0x80)) == "END");
    CHECK(std::string(pom2::applesoft::keyword(0xEA)) == "MID$");
    CHECK(pom2::applesoft::keyword(0xEB) == nullptr);

    // A control character inside a string is part of the program: DOS 3.3's
    // PRINT "<Ctrl-D>CATALOG" idiom. LIST types it as it is; it used to come
    // out as '?', and the listing typed back was another program. Only CR and
    // LF, which would cut the line in two, keep the '?'.
    const std::vector<uint8_t> ctl = {
        0x0D, 0x08, 0x1E, 0x00, 0xBA, '"', 0x04, 'C', 'A', 'T', 0x07, 0x0D, '"', 0x00,
        0x00, 0x00 };
    const std::string t2 = pom2::applesoft::list(0, [&](uint16_t a) {
        return a < ctl.size() ? ctl[a] : uint8_t(0);
    }, ctl.size());
    CHECK(t2 == "30 PRINT \"\x04" "CAT\x07?\"\n");

    // ── A listing typed back must rebuild the program (2026-11-05) ──────
    // The tokeniser STORES the spaces of a REM and of a DATA statement
    // (Applesoft ROM $D559: blanks are only eaten outside them), so the
    // bytes below are what `10 REM HELLO`, `20 DATA 1, 2 ` and the rest
    // become. The listing used to write a space after EVERY keyword, REM and
    // DATA included — one more stored space per trip — and to strip every
    // trailing space, the program's own with it.
    const auto listOf = [](const std::vector<uint8_t>& body,
                           pom2::applesoft::ListReport* report = nullptr) {
        std::vector<uint8_t> bytes = { 0x01, 0x08, 0x0A, 0x00 };   // link, line 10
        bytes.insert(bytes.end(), body.begin(), body.end());
        bytes.insert(bytes.end(), { 0x00, 0x00, 0x00 });
        return pom2::applesoft::list(0, [&](uint16_t a) {
            return a < bytes.size() ? bytes[a] : uint8_t(0);
        }, bytes.size(), report);
    };
    // REM: the payload as stored, the typed space and no other.
    CHECK(listOf({ 0xB2, ' ', 'H', 'E', 'L', 'L', 'O' }) == "10 REM HELLO\n");
    CHECK(listOf({ 0xB2, 'H', 'I' }) == "10 REMHI\n");          // typed `REMHI`
    CHECK(listOf({ 0xB2, ' ', 'A', ' ', ' ' }) == "10 REM A  \n");   // its trailing spaces
    // DATA: the same, up to the ':' that closes the statement.
    CHECK(listOf({ 0x83, ' ', '1', ',', ' ', '2', ' ' }) == "10 DATA 1, 2 \n");
    CHECK(listOf({ 0x83, ' ', '1', ':', 0xBA, 'A' }) == "10 DATA 1: PRINT A\n");
    CHECK(listOf({ 0x83, '"', 'A', ':', 'B', '"', ':', 0x80 }) == "10 DATA\"A:B\": END\n");
    // A string left open keeps the space it ends on.
    CHECK(listOf({ 0xBA, '"', 'A', ' ' }) == "10 PRINT \"A \n");
    // The space this listing adds after a last keyword still goes.
    CHECK(listOf({ 0x80 }) == "10 END\n");
    CHECK(listOf({ 0xB1 }) == "10 RETURN\n");
    // What text cannot hold is REPORTED: a byte past the last token, a token
    // inside a string, a CR. None of them changes what an ordinary program
    // lists as.
    pom2::applesoft::ListReport report;
    (void)listOf({ 0xBA, '"', 'A', '"' }, &report);
    CHECK(report.untypable == 0 && report.firstLine == -1);
    (void)listOf({ 0xBA, 0xEB }, &report);
    CHECK(report.untypable == 1 && report.firstLine == 10);
    (void)listOf({ 0xBA, '"', 0x80, 0x0D, '"' }, &report);
    CHECK(report.untypable == 2 && report.firstLine == 10);
}

int testMaster()
{
    const char* path = "disks_5.4/dsk/dos33_master.dsk";
    std::ifstream f(path, std::ios::binary);
    if (!f) return 77;
    std::vector<uint8_t> img{ std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
    Dos33Disk d;
    std::string err;
    CHECK(d.open(img, SectorOrder::Dos, err));
    std::vector<uint8_t> raw;
    CHECK(d.readFile("HELLO", raw, err));
    const auto prog = Dos33Disk::payload(0x02, raw);
    const std::string text = pom2::applesoft::list(0, [&](uint16_t a) {
        return a < prog.size() ? prog[a] : uint8_t(0);
    }, prog.size());
    CHECK(text.rfind("10 TEXT : HOME\n", 0) == 0);
    // COPYA line 70: PRINT "<Ctrl-D>BLOAD COPY.OBJ0".
    CHECK(d.readFile("COPYA", raw, err));
    const auto copya = Dos33Disk::payload(0x02, raw);
    const std::string t3 = pom2::applesoft::list(0, [&](uint16_t a) {
        return a < copya.size() ? copya[a] : uint8_t(0);
    }, copya.size());
    CHECK(t3.find("70 PRINT \"\x04" "BLOAD COPY.OBJ0\"") != std::string::npos);
    return 0;
}

} // namespace

// `payload` must not form an out-of-range iterator on a file with no data.
// A catalog entry whose T/S list is 122 all-zero pairs leaves `raw` EMPTY;
// `raw.begin() + 4` is then undefined — harmless in a release build, an abort
// under _LIBCPP_HARDENING_MODE / _GLIBCXX_ASSERTIONS / UBSan, which is what
// the nightly sanitizer job runs. Reachable from `pom2_dos33 get` on a
// corrupt image.
void testEmptyPayload()
{
    uint16_t addr = 0xFFFF;
    const std::vector<uint8_t> empty;
    CHECK(pom2::dos33fs::Dos33Disk::payload(0x04, empty, &addr).empty());   // B
    CHECK(pom2::dos33fs::Dos33Disk::payload(0x02, empty, nullptr).empty()); // A
    CHECK(pom2::dos33fs::Dos33Disk::payload(0x01, empty, nullptr).empty()); // I
    CHECK(pom2::dos33fs::Dos33Disk::payload(0x00, empty, nullptr).empty()); // T
    // A one-byte and a three-byte file are the other side of the bound: the
    // length word itself is incomplete, so there is no payload either.
    CHECK(pom2::dos33fs::Dos33Disk::payload(0x02, std::vector<uint8_t>{0x01}, nullptr).empty());
    CHECK(pom2::dos33fs::Dos33Disk::payload(0x04, std::vector<uint8_t>{0, 0x20, 0x01}, &addr).empty());

    // A LENGTH THAT LIES — the case the clamp is for, and the one a test can
    // really observe. A B file declaring $FFFF bytes with three on the disk
    // must yield those three, not read past the sectors that were read.
    // (The empty-vector guards above remove undefined `begin() + 4`
    // arithmetic that a release build happens to survive; only the nightly
    // sanitizer job can see that half, the way it saw TMS9918's `~regs[3]`.)
    {
        const std::vector<uint8_t> liar{ 0x00, 0x20, 0xFF, 0xFF, 1, 2, 3 };
        const auto got = pom2::dos33fs::Dos33Disk::payload(0x04, liar, &addr);
        CHECK(addr == 0x2000);
        CHECK(got.size() == 3);
        CHECK(got.size() == 3 && got[0] == 1 && got[1] == 2 && got[2] == 3);
        // And an A/I file the same way: length word $FFFF, two bytes present.
        const std::vector<uint8_t> liarA{ 0xFF, 0xFF, 0x41, 0x42 };
        const auto gotA = pom2::dos33fs::Dos33Disk::payload(0x02, liarA, nullptr);
        CHECK(gotA.size() == 2);
        CHECK(gotA.size() == 2 && gotA[0] == 0x41 && gotA[1] == 0x42);
    }
}

void testTaggedHgrFile()
{
    std::ifstream input("disks_5.4/A2FILECMD-DOS3.3-1.0.dsk", std::ios::binary);
    std::vector<uint8_t> image{std::istreambuf_iterator<char>(input), {}};
    Dos33Disk disk;
    std::string error;
    CHECK(disk.open(std::move(image), SectorOrder::Dos, error));

    std::vector<uint8_t> raw;
    CHECK(disk.readFile("TIGER", raw, error));
    CHECK(raw.size() == 8192);
    uint16_t address = 0xFFFF;
    CHECK(Dos33Disk::payload(0x04, raw, &address) == raw);
    CHECK(address == 0);

    if (raw.size() == 8192) {
        raw.back() = 0xFF;
        CHECK(Dos33Disk::payload(0x04, raw).empty());
    }
}

int main()
{
    testBrokenCatalogLink();
    testCatalogEndMark();
    testDamagedFileAllocation();
    testBitmapOutOfStep();
    testCaseOfNames();
    testTrackZeroEndsAList();
    testLeftoverPairs();
    testEmptyPayload();
    testTaggedHgrFile();
    testVolume();
    testProdosOrder();
    testWrongExtension();
    testRandomAccessText();
    testTrailingBlank();
    testListing();
    const int master = testMaster();
    if (g_fail) {
        std::fprintf(stderr, "dos33_disk_fs: %d failure(s)\n", g_fail);
        return 1;
    }
    if (master == 77) {
        // RETURN it: the skip code used to decorate a string and the test
        // exited 0, so a missing System Master read as a full pass — and the
        // word was lowercase and mid-line, so neither half of
        // tools/check_ctest_skips.sh could see it either. The fixture is in
        // tools/test_media.sha256, so on CI this is never taken.
        std::printf("SKIP dos33_disk_fs: disks_5.4/dsk/dos33_master.dsk absent\n");
        return 77;
    }
    std::printf("dos33_disk_fs: PASS\n");
    return 0;
}
