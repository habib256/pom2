// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "TestTempPath.h"
#include "DiskBuilder.h"
#include "Dos33DiskFs.h"
#include "ProDOSDiskFs.h"
#include "ProDOSImageFile.h"
#include "diskcommander/DiskFileImport.h"
#include "diskcommander/CommanderFormats.h"
#include "diskcommander/FlatVolume.h"
#include "diskcommander/DosDiskTools.h"
#include "Utf8Path.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;
using pom2::DiskFileImport;
using Bytes = std::vector<uint8_t>;

static void put(const fs::path& path, const Bytes& bytes)
{
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

static Bytes get(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// New empty disks, and the free blocks of a Pascal disk put in one piece.
static bool newFlatDisks(const fs::path& temp)
{
    using namespace pom2;
    std::string error;
    const auto test = [&](bool ok, const char* description) {
        if (!ok) std::fprintf(stderr, "%s: %s\n", description, error.c_str());
        return ok;
    };
    {   // The first file settles the sector order: the disk opens again, and is written again.
        const auto path = temp / "new.dsk";
        put(path, FlatVolume::blankCpm());
        for (int i = 0; i < 3; ++i) {
            cpmfs::CpmDisk disk;
            if (!test(disk.open(get(path), cpmfs::SectorOrder::Dos, error) && int(disk.list().size()) == i &&
                      FlatVolume::refusal(disk).empty(), "New CP/M disk")) return false;
            FlatVolume volume(disk);
            const auto before = volume.blocks();
            DiskFileImport pending;
            if (!test(volume.write("0/F" + std::to_string(i) + ".COM", 0, Bytes(100, 1), error) &&
                      pending.stageBlocks(utf8(path), before, volume.blocks(), volume.order(), error) &&
                      pending.commit(false, error), "First CP/M files")) return false;
        }
    }
    {   // A first file that begins with zeros, or an empty one, would leave the order unknown.
        for (const std::size_t size : {std::size_t(0), std::size_t(8192)}) {
            cpmfs::CpmDisk disk;
            if (!test(disk.open(FlatVolume::blankCpm(), cpmfs::SectorOrder::Dos, error), "Blank CP/M disk")) return false;
            FlatVolume volume(disk);
            if (!test(volume.write("0/BLANK.BIN", 0, Bytes(size, 0), error) && !volume.reopens() &&
                      volume.write("0/REAL.COM", 0, Bytes(100, 1), error), "Blank first file")) return false;
        }
        cpmfs::CpmDisk disk;
        if (!test(disk.open(FlatVolume::blankCpm(), cpmfs::SectorOrder::Dos, error), "Blank CP/M disk")) return false;
        FlatVolume volume(disk);
        if (!test(volume.write("0/REAL.COM", 0, Bytes(100, 1), error) && volume.reopens(),
                  "First file with data")) return false;
    }
    {   // Krunch leaves a .BAD file on its blocks.
        LegacyCatalog disk;
        if (!test(disk.pascalVolume(LegacyCatalog::blankPascal(280, "WORK", 0, error)) &&
                  disk.appendPascal("A", Bytes(1024, 1), error) && disk.appendPascal("B.BAD", Bytes(1024, 2), error) &&
                  disk.appendPascal("C", Bytes(1024, 3), error), "Pascal files")) return false;
        // Two blocks each from block 6; the second entry becomes kind 1.
        auto image = disk.data;
        image[1024 + 2 * 26 + 4] = uint8_t((image[1024 + 2 * 26 + 4] & 0xF0) | 1);
        const auto where = [&](const char* name) {
            for (const auto& e : disk.entries) if (e.name == name) return e.offset / 512;
            return uint32_t(0);
        };
        if (!test(disk.pascalVolume(image) && disk.appendPascal("D", Bytes(1024, 4), error) &&
                  disk.removePascal("A", error) && disk.removePascal("C", error) &&
                  where("B.BAD") == 8 && where("D") == 12, "Holes around a .BAD file")) return false;
        if (!test(disk.krunchPascal(error) && where("B.BAD") == 8 && where("D") == 10, "Krunch and .BAD")) return false;
        if (!test(!disk.krunchPascal(error), "Nothing left to krunch")) return false;
    }
    if (!test(FlatVolume::blankPascal(280, "TOOLONGNAME", error).empty() && !error.empty(), "Pascal volume name")) return false;
    for (const unsigned blocks : {280u, 1600u}) {
        LegacyCatalog disk;
        const auto image = LegacyCatalog::blankPascal(blocks, "work", 0x1234, error);
        if (!test(disk.pascalVolume(image) && disk.volume == "WORK" && disk.entries.empty() &&
                  disk.pascalRoom().blocks == blocks - 6 && image[1024 + 20] == 0x34, "New Pascal disk")) return false;
        const auto fill = [](int n) { Bytes b(std::size_t(700 + n * 600), uint8_t(n + 1)); return b; };
        for (int i = 0; i < 6; ++i)
            if (!test(disk.appendPascal("F" + std::to_string(i), fill(i), error), "Pascal files")) return false;
        if (!test(disk.removePascal("F0", error) && disk.removePascal("F3", error), "Pascal holes")) return false;
        const auto room = disk.pascalRoom();
        FlatVolume volume(disk);
        LegacyCatalog after;
        if (!test(room.largest < room.blocks && volume.krunch(error) && after.pascalVolume(volume.blocks()) &&
                  after.pascalRoom().largest == room.blocks && after.pascalRoom().blocks == room.blocks &&
                  after.entries.size() == 4 && !volume.krunch(error), "Krunch")) return false;
        for (const auto& e : after.entries)
            if (!test(Bytes(after.data.begin() + e.offset, after.data.begin() + e.offset + e.length) ==
                      fill(e.name[1] - '0'), "Krunched file")) return false;
    }
    return true;
}

// The map, the repair and the deleted files of a DOS 3.3 disk (DosDiskTools.h).
static bool dosTools()
{
    using namespace pom2::dos33fs;
    std::string error;
    const auto test = [&](bool ok, const char* description) {
        if (!ok) std::fprintf(stderr, "%s: %s\n", description, error.c_str());
        return ok;
    };
    const auto vtoc = [](Bytes& image, int track, int sector) -> uint8_t& {
        return image[17 * 4096 + 0x38 + std::size_t(track) * 4 + (sector < 8 ? 1 : 0)];
    };
    Dos33Disk disk;
    if (!test(disk.open(pom2::diskbuild::blankDos33(), SectorOrder::Dos, error) &&
              disk.writeFile("ONE", FileType::Binary, Bytes(1000, 1), 0x2000, error) &&
              disk.writeFile("TWO", FileType::Text, Bytes(600, 0xC1), 0, error) &&
              disk.writeFile("THIRTY LETTERS MAKE A NAME ABC", FileType::Binary, Bytes(300, 3), 0x300, error), "DOS files")) return false;
    const DiskSurvey clean(disk);
    if (!test(clean.complete && clean.problems.empty() && !clean.exposed && !clean.unclaimed && clean.files.size() == 3 &&
              clean.sectorsOf(0) == 5, "A sound DOS disk")) return false;

    // Deleted, then recovered; once its sectors are used again, no more.
    Bytes raw;
    auto deleted = disk;
    if (!test(deleted.removeFile("ONE", error) && deleted.removeFile("THIRTY LETTERS MAKE A NAME ABC", error), "Delete")) return false;
    auto files = DiskSurvey::deletedFiles(deleted);
    if (!test(files.size() == 2 && files[0].info.name == "ONE" && !files[0].reused && !files[0].doubtful && files[0].found == 5 &&
              files[1].info.name == "THIRTY LETTERS MAKE A NAME AB" &&
              DiskSurvey::readDeleted(deleted, files[0], raw, error) &&
              Dos33Disk::payload(files[0].info.type, raw) == Bytes(1000, 1), "Recover a deleted DOS file")) return false;
    auto reused = deleted;
    if (!test(reused.writeFile("NEW", FileType::Binary, Bytes(200, 9), 0, error), "Write again")) return false;
    // DOS takes the entry of the first deleted file, and its sectors.
    files = DiskSurvey::deletedFiles(reused);
    if (!test(files.size() == 1 && !files[0].reused, "The other deleted file stays")) return false;
    if (!test(reused.writeFile("MORE", FileType::Binary, Bytes(20000, 9), 0, error) &&
              DiskSurvey::deletedFiles(reused).empty(), "No entry left")) return false;
    {   // The entry stays, the sectors go to a file written over it.
        auto image = deleted.image();
        Dos33Disk other;
        const auto first = DiskSurvey::deletedFiles(deleted)[0];
        vtoc(image, first.track, first.sector) &= uint8_t(~(1u << (first.sector & 7)));
        if (!test(other.open(image, SectorOrder::Dos, error), "Reused sectors")) return false;
        const auto now = DiskSurvey::deletedFiles(other);
        if (!test(now.size() == 2 && now[0].reused && !now[1].reused && !DiskSurvey::readDeleted(other, now[0], raw, error),
                  "A reused sector loses the file")) return false;
    }

    // A map out of step: a file's sector marked free, and one marked used for nothing.
    auto image = disk.image();
    const auto at = std::size_t(std::find(clean.use.begin(), clean.use.end(), DiskSurvey::Use::Data) - clean.use.begin());
    vtoc(image, int(at) / 16, int(at) % 16) |= uint8_t(1u << (at % 8));
    vtoc(image, 30, 5) &= uint8_t(~(1u << 5));
    for (const bool prodosOrder : {false, true}) {
        Dos33Disk bad;
        const auto bytes = prodosOrder ? pom2::prodosfs::dosOrderToBlockOrder(image) : image;
        if (!test(bad.open(bytes, prodosOrder ? SectorOrder::Prodos : SectorOrder::Dos, error), "Damaged map")) return false;
        const DiskSurvey found(bad);
        if (!test(found.exposed == 1 && found.unclaimed == 1 && found.problems.size() == 1 && found.complete &&
                  DiskSurvey::dosOrder(bad) == image, "What is wrong with the map")) return false;
        auto partly = bad;
        if (!test(DiskSurvey::repairMap(partly, false, error) && DiskSurvey(partly).unclaimed == 1 &&
                  !DiskSurvey(partly).exposed, "Repair what is in danger only")) return false;
        if (!test(DiskSurvey::repairMap(bad, true, error) && DiskSurvey::dosOrder(bad) == disk.image(),
                  "Repair gives the sound disk back")) return false;
    }
    {   // A damaged file: nothing may be freed.
        const auto list = std::size_t(std::find(clean.use.begin(), clean.use.end(), DiskSurvey::Use::List) - clean.use.begin());
        image[list * 256 + 0x0E] = 99;
        Dos33Disk bad;
        if (!test(bad.open(image, SectorOrder::Dos, error), "Damaged list")) return false;
        const auto before = bad.image();
        if (!test(!DiskSurvey(bad).complete && !DiskSurvey::repairMap(bad, true, error) && bad.image() == before &&
                  DiskSurvey::repairMap(bad, false, error), "A damaged file keeps its sectors")) return false;
    }
    return true;
}

// Writing into one partition of a disk (DiskFileImport::place).
static bool partitionWrites(const fs::path& temp)
{
    using namespace pom2;
    using prodosfs::ProDOSDisk;
    std::string error;
    const auto test = [&](bool ok, const char* description) {
        if (!ok) std::fprintf(stderr, "%s: %s\n", description, error.c_str());
        return ok;
    };
    const auto one = ProDOSDisk::format(800, "ONE", error), two = ProDOSDisk::format(800, "TWO", error);
    const auto path = temp / "parts.hdv";
    Bytes disk(100 * 512, 0x5A);
    disk.insert(disk.end(), one.begin(), one.end());
    disk.insert(disk.end(), 77 * 512, 0xA5);
    disk.insert(disk.end(), two.begin(), two.end());
    disk.insert(disk.end(), 333, 0x77);
    put(path, disk);
    const VolumePlace first{100 * 512, one.size()}, second{977 * 512, two.size()};
    const auto write = [](const char* name) {
        return [name](ProDOSDisk* pro, dos33fs::Dos33Disk*, std::string& why) {
            return pro && pro->writeFile(name, 6, 0x2000, Bytes(5000, 7), why);
        };
    };
    const auto holds = [&](const VolumePlace& place, const char* name) {
        const auto now = get(path);
        ProDOSDisk volume;
        Bytes data;
        prodosfs::Entry info;
        std::string why;
        return volume.open(Bytes(now.begin() + long(place.at), now.begin() + long(place.at + place.bytes)), why) &&
               volume.readFile(name, data, &info, why) && data == Bytes(5000, 7);
    };
    DiskFileImport a, b;
    a.place = first;
    b.place = second;
    if (!test(a.stage(utf8(path), "ProDOS", write("A"), error) && b.stage(utf8(path), "ProDOS", write("B"), error) &&
              get(path) == disk && a.image.size() == one.size(), "Staged in memory only")) return false;
    // Each only asks that its own partition is as it was.
    if (!test(a.commit(false, error) && a.saved() && holds(first, "A") && b.commit(false, error) && b.saved() &&
              holds(second, "B") && holds(first, "A"), "Two partitions written")) return false;
    const auto written = get(path);
    if (!test(written.size() == disk.size() && std::equal(written.begin(), written.begin() + long(first.at), disk.begin()) &&
              std::equal(written.begin() + 900 * 512, written.begin() + long(second.at), disk.begin() + 900 * 512) &&
              std::equal(written.end() - 333, written.end(), disk.end() - 333), "Nothing written outside")) return false;
    if (!test(!a.commit(false, error) && get(path) == written, "A partition that changed is not written over")) return false;
    // Undone in the other order: each finds its own bytes.
    if (!test(a.inverse().commit(false, error) && b.inverse().commit(false, error) && get(path) == disk, "Undone")) return false;
    DiskFileImport past;
    past.place = VolumePlace{second.at + 100 * 512, second.bytes};
    if (!test(!past.stage(utf8(path), "ProDOS", write("C"), error) && get(path) == disk, "Past the end")) return false;
    for (const auto& left : fs::directory_iterator(temp))
        if (!test(utf8(left.path()).find(".pom2tmp") == std::string::npos, "A temporary file is left")) return false;
    return true;
}

// CP/M and Pascal volumes edited in their image file (FlatVolume.h and
// DiskFileImport::stageBlocks), in every container and sector order.
static bool flatVolumes(const fs::path& temp)
{
    using namespace pom2;
    using cpmfs::CpmDisk;
    using cpmfs::SectorOrder;
    std::string error;
    const auto test = [&](bool ok, const char* description) {
        if (!ok) std::fprintf(stderr, "%s: %s\n", description, error.c_str());
        return ok;
    };
    const auto bytes = [](const std::string& s) { return Bytes(s.begin(), s.end()); };

    Bytes blank(143360);
    for (int i = 0; i < 8; ++i)
        std::fill_n(blank.begin() + (48 + cpmfs::kSkew[i])*256, 256, uint8_t(0xe5));
    CpmDisk seed;
    if (!test(seed.open(blank, SectorOrder::Dos, error) &&
              seed.writeFile(0, "FIRST.COM", Bytes(3000, 0x11), error), "CP/M disk")) return false;
    // The name says one order, the bytes are in another: the catalog finds it,
    // and the file keeps it.
    struct Case { const char* name; SectorOrder order, named; };
    for (const Case c : {Case{"cpm.dsk", SectorOrder::Dos, SectorOrder::Dos},
                         Case{"cpm.po", SectorOrder::Prodos, SectorOrder::Prodos},
                         Case{"cpm.cpm", SectorOrder::Cpm, SectorOrder::Cpm},
                         Case{"wrong.dsk", SectorOrder::Prodos, SectorOrder::Dos},
                         Case{"wrong.po", SectorOrder::Cpm, SectorOrder::Prodos}}) {
        const auto path = temp / c.name;
        put(path, seed.imageInOrder(c.order));
        CpmDisk disk;
        if (!test(disk.open(get(path), c.named, error) && disk.order() == c.order, c.name)) return false;
        FlatVolume volume(disk);
        const auto before = volume.blocks();
        Bytes data = bytes("HELLO\nWORLD\n");
        std::string where;
        uint8_t kind = 0;
        FlatVolume::Source from;
        from.leaf = "my notes.asm.txt#040000";
        from.host = true;
        from.user = 2;
        DiskFileImport pending;
        CpmDisk after;
        Bytes read;
        if (!test(volume.place(from, data, where, kind, error) && where == "2/MYNOTES.ASM" &&
                  data == bytes("HELLO\r\nWORLD\r\n\x1a"), "CP/M name and text") ||
            !test(volume.write(where, kind, data, error) &&
                  pending.stageBlocks(utf8(path), before, volume.blocks(), volume.order(), error) &&
                  pending.commit(false, error), c.name) ||
            !test(after.open(get(path), c.named, error) && after.order() == c.order &&
                  after.readFile(2, "MYNOTES.ASM", read, error) && read.size() == 128 && read[14] == 0x1a &&
                  after.readFile(0, "FIRST.COM", read, error) && read[2999] == 0x11, "CP/M file on disk")) return false;
        // The panel's copy is now stale: nothing is written.
        const auto now = get(path);
        if (!test(!pending.stageBlocks(utf8(path), before, volume.blocks(), volume.order(), error) &&
                  get(path) == now, "Stale CP/M panel")) return false;
    }
    {
        FlatVolume volume(seed);
        std::string where;
        uint8_t kind = 0;
        FlatVolume::Source from;
        from.leaf = "LongProgramName.v2.data";
        from.host = true;
        Bytes data = {1, 2, 3};
        if (!test(volume.place(from, data, where, kind, error) && where == "0/LONGPROG.DAT" && data.size() == 3,
                  "8.3 name")) return false;
        from.leaf = "accent.txt";
        data = {0xc3, 0xa9};
        if (!test(volume.place(from, data, where, kind, error) && data == Bytes({0xc3, 0xa9}), "Not 7-bit: raw")) return false;
        if (!test(volume.rename("0/FIRST.COM", "4/SECOND.COM", error) && !volume.rename("4/SECOND.COM", "17/X", error) &&
                  volume.setAccess("4/SECOND.COM", 1, error) && !volume.remove("4/SECOND.COM", error) &&
                  !volume.empty(), "CP/M rename, read-only")) return false;
    }

    // Pascal: 140 KB in both orders, 2IMG, 800 KB.
    for (const char* name : {"p.dsk", "p.po", "p.2mg", "p800.po"}) {
        const auto path = temp / name;
        const bool large = std::string(name) == "p800.po";
        Bytes blocks(large ? 819200 : 143360);
        const unsigned end = unsigned(blocks.size() / 512);
        blocks[1024+2] = 6; blocks[1024+6] = 1; blocks[1024+7] = 'P';
        blocks[1024+14] = uint8_t(end); blocks[1024+15] = uint8_t(end >> 8);
        const std::string kind = name;
        put(path, kind == "p.dsk" ? prodosfs::blockOrderToDosOrder(blocks)
                  : kind == "p.2mg" ? commander::twoImg(blocks) : blocks);
        const auto container = get(path);
        LegacyCatalog disk;
        if (!test(disk.pascalVolume(blocks), "Pascal volume")) return false;
        FlatVolume volume(disk);
        std::string text;
        for (int i = 0; i < 100; ++i) text += "LINE " + std::to_string(i) + " OF A TEXT THAT FILLS PAGES\n";
        Bytes data = bytes(text);
        std::string where;
        uint8_t type = 0;
        FlatVolume::Source from;
        from.leaf = "a long file name.txt";
        from.host = true;
        if (!test(volume.place(from, data, where, type, error) && where == "ALONGFILEN.TEXT" && type == 3 &&
                  data.size() == 5*1024 && !data[0] && textFromPascal(data) == bytes(text), "Pascal text")) return false;
        for (size_t page = 1024; page < data.size(); page += 1024) {
            // Whole lines on every page, then NULs.
            size_t last = page + 1023;
            while (!data[last]) --last;
            if (!test(data[page] == 'L' && data[last] == '\r', "Pascal page")) return false;
        }
        DiskFileImport pending;
        LegacyCatalog after;
        prodosfs::ImageFile layout;
        Bytes check;
        if (!test(volume.write(where, type, data, error) &&
                  pending.stageBlocks(utf8(path), blocks, volume.blocks(), volume.order(), error) &&
                  pending.previous == container && pending.commit(false, error), name) ||
            !test(prodosfs::readImageFile(get(path), utf8(path.extension()), layout, check, error) &&
                  after.pascalVolume(check) && after.entries.size() == 1 && after.entries[0].name == where &&
                  after.entries[0].length == data.size() && (check[1024+26+24] || check[1024+26+25]),
                  "Pascal file on disk, dated")) return false;
    }
    {
        LegacyCatalog disk;
        Bytes blocks(143360);
        blocks[1024+2] = 6; blocks[1024+6] = 1; blocks[1024+7] = 'P'; blocks[1024+14] = 24; blocks[1024+15] = 1;
        disk.pascalVolume(blocks);
        FlatVolume volume(disk);
        std::string where;
        uint8_t type = 0;
        FlatVolume::Source code;
        code.leaf = "tool.code";
        code.host = true;
        Bytes data(1024, 0xaa);
        if (!test(volume.place(code, data, where, type, error) && where == "TOOL.CODE" && type == 2, "Pascal code")) return false;
        FlatVolume::Source raw;
        raw.leaf = "PICTURE";
        raw.prodosType = 6;
        if (!test(volume.place(raw, data, where, type, error) && where == "PICTURE" && type == 5 && data.size() == 1024,
                  "Pascal data")) return false;
        // A name the Filer cannot type, given by a program: kept, and edited in place.
        FlatVolume::Source odd;
        odd.leaf = "PR#1";
        odd.pascalKind = 3;
        for (int round = 0; round < 2; ++round)
            if (!test(volume.place(odd, data, where, type, error) && where == "PR#1" && type == 3 &&
                      volume.write(where, type, data, error), "Pascal name kept")) return false;
        LegacyCatalog after;
        if (!test(after.pascalVolume(volume.blocks()) && after.entries.size() == 1 && after.entries[0].name == "PR#1",
                  "one Pascal file of that name")) return false;
        odd.pascalKind = -1;
        odd.host = true;
        if (!test(volume.place(odd, data, where, type, error) && where == "PR1", "a host name made typeable")) return false;
        FlatVolume::Source cpm;
        cpm.leaf = "PROG.ASM";
        cpm.cpm = true;
        data = bytes("NOP\r\n\x1a\x1a\x1a");
        if (!test(volume.place(cpm, data, where, type, error) && where == "PROG.ASM.TEXT" && type == 3 &&
                  textFromPascal(data) == bytes("NOP\n"), "CP/M text to Pascal")) return false;
        // And back: Pascal's indentation code becomes blanks.
        FlatVolume target(seed);
        FlatVolume::Source pas;
        pas.leaf = "UNIT.TEXT";
        pas.pascalKind = 3;
        data.assign(2048, 0);
        const Bytes line = {0x10, 32+3, 'X', '\r'};
        std::copy(line.begin(), line.end(), data.begin() + 1024);
        if (!test(target.place(pas, data, where, type, error) && where == "0/UNIT.TXT" &&
                  data == bytes("   X\r\n\x1a"), "Pascal text to CP/M")) return false;
        data = Bytes(1024, 'A');
        FlatVolume::Source wide;
        wide.leaf = "WIDE.TXT";
        if (!test(!volume.place(wide, data, where, type, error), "A line longer than a page")) return false;
    }
    return true;
}

int main()
{
    const auto temp = pom2test::tempDir() /
        ("pom2-import-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(temp);
    struct Cleanup {
        fs::path temp;
        ~Cleanup() { std::error_code ec; fs::remove_all(temp, ec); }
    } cleanup{temp};
    if (!flatVolumes(temp)) return 1;
    if (!newFlatDisks(temp) || !dosTools() || !partitionWrites(temp)) return 1;
    std::string error;
    const auto test = [&](bool ok, const char* description) {
        if (!ok) std::fprintf(stderr, "%s: %s\n", description, error.c_str());
        return ok;
    };

    const auto dosPath = temp / "disk.do";
    const auto hello = temp / "hello.bas";
    const std::string listing = "10 PRINT \"POM2\"\n";
    put(dosPath, pom2::diskbuild::blankDos33());
    put(hello, Bytes(listing.begin(), listing.end()));
    DiskFileImport dosImport;
    if (!test(dosImport.prepare(pom2::utf8(dosPath), "DOS", {}, pom2::utf8(hello), error) &&
              !dosImport.replacesFile && dosImport.commit(false, error), "DOS import")) return 1;
    const auto withHello = get(dosPath);
    pom2::dos33fs::Dos33Disk dos;
    Bytes data;
    pom2::dos33fs::FileInfo entry;
    if (!test(dos.open(withHello, pom2::dos33fs::SectorOrder::Dos, error) &&
              dos.readFile("HELLO", data, error, &entry) && entry.type == 2 &&
              data.size() > 6 && data[6] == 0xBA, "DOS file is tokenized Applesoft")) return 1;
    DiskFileImport replacement;
    if (!test(replacement.prepare(pom2::utf8(dosPath), "DOS", {}, pom2::utf8(hello), error) &&
              replacement.replacesFile && !replacement.commit(false, error) &&
              get(dosPath) == withHello, "Refused replacement preserves disk bytes")) return 1;
    auto externallyChanged = withHello;
    externallyChanged[100] ^= 0xFF;
    put(dosPath, externallyChanged);
    if (!test(!replacement.commit(true, error) && get(dosPath) == externallyChanged,
              "Concurrent disk change survives a confirmed replacement")) return 1;
    if (!test(replacement.prepare(pom2::utf8(dosPath), "DOS", {}, pom2::utf8(hello), error) &&
              replacement.replacesFile && replacement.commit(true, error),
              "Replacement works after reopening the current version")) return 1;
    const auto alias = temp / "alias.do";
    const auto other = temp / "other.do";
    const auto sameContents = get(dosPath);
    put(other, sameContents);
    std::error_code symlinkError;
    fs::create_symlink(dosPath, alias, symlinkError);
#ifndef _WIN32
    if (!test(!symlinkError, "Create test symlink")) return 1;
#endif
    if (!symlinkError) {
        DiskFileImport throughAlias;
        if (!test(throughAlias.prepare(pom2::utf8(alias), "DOS", {}, pom2::utf8(hello), error),
                  "Prepare import through a symlink")) return 1;
        fs::remove(alias);
        fs::create_symlink(other, alias);
        if (!test(!throughAlias.commit(true, error) && get(other) == sameContents &&
                  get(dosPath) == sameContents, "Retargeted symlink leaves both disks intact")) return 1;
    }

    // A 140 KB DOS 3.3 disk named `.img` whose catalog chain does not step
    // down (17/15 -> 17/14 -> 17/12): Dos33Disk::open keeps the extension's
    // order, and the import took the ProDOS layout's (block order) where the
    // catalog had listed it in DOS order — it wrote LAST's sectors and left
    // BIG unreadable (bug hunt 2026-12-16).
    {
        using namespace pom2::dos33fs;
        Dos33Disk built;
        if (!test(built.open(pom2::diskbuild::blankDos33(), SectorOrder::Dos, error), "DOS order setup")) return 1;
        for (int i = 0; i < 9; ++i)
            if (!test(built.writeFile("FILE" + std::to_string(i), FileType::Binary,
                                      Bytes(15 * 256 - 4, uint8_t(i)), 0x2000, error), "DOS order files")) return 1;
        if (!test(built.writeFile("LAST", FileType::Binary, Bytes(3 * 256 - 4, 0x5A), 0x2000, error),
                  "DOS order last file")) return 1;
        Bytes image = built.image();
        image[(17 * 16 + 14) * 256 + 2] = 12;
        const auto imgPath = temp / "dos.img";
        const auto big = temp / "BIG#062000";
        put(imgPath, image);
        put(big, Bytes(2800, 0xC3));
        DiskFileImport orderImport;
        Dos33Disk after;
        Bytes raw;
        if (!test(orderImport.prepare(pom2::utf8(imgPath), "DOS", {}, pom2::utf8(big), error) &&
                  orderImport.commit(false, error) && after.open(get(imgPath), SectorOrder::Dos, error) &&
                  after.readFile("LAST", raw, error) &&
                  Dos33Disk::payload(4, raw) == Bytes(3 * 256 - 4, 0x5A) &&
                  after.readFile("BIG", raw, error) && Dos33Disk::payload(4, raw) == Bytes(2800, 0xC3),
                  "DOS import into a .img keeps the catalog's sector order")) return 1;
    }

    using namespace pom2::prodosfs;
    const auto proPath = temp / "disk.2mg";
    const auto textPath = temp / "notes.txt";
    const Bytes text{'A', '\r', '\n', 'B', '\n'};
    auto blocks = ProDOSDisk::format(280, "TEST", error);
    ProDOSDisk volume;
    if (!test(volume.open(std::move(blocks), error) && volume.makeDirectory("SUB", error),
              "Test volume setup")) return 1;
    ImageFile container;
    container.kind = ImageFile::Kind::TwoImg;
    container.dataOffset = 64;
    container.dataLength = volume.image().size();
    container.container.resize(container.dataOffset + container.dataLength + 1);
    auto& header = container.container;
    header[0] = '2'; header[1] = 'I'; header[2] = 'M'; header[3] = 'G';
    header[8] = 64; header[10] = 1; header[12] = 1;
    header[20] = 24; header[21] = 1;
    header[24] = 64; header[29] = 48; header[30] = 2;
    header.back() = 0xA5;
    put(proPath, writeImageFile(container, volume.image()));
    put(textPath, text);
    DiskFileImport proImport;
    if (!test(proImport.prepare(pom2::utf8(proPath), "ProDOS", "SUB/", pom2::utf8(textPath), error) &&
              proImport.commit(false, error), "ProDOS 2IMG import into directory")) return 1;
    const auto withNotes = get(proPath);
    Entry info;
    if (!test(withNotes.back() == 0xA5 && readImageFile(withNotes, ".2mg", container, blocks, error) &&
              volume.open(std::move(blocks), error) && volume.readFile("SUB/NOTES", data, &info, error) &&
              info.fileType == 4 && data == Bytes{'A', '\r', 'B', '\r'},
              "ProDOS file and container trailer survive")) return 1;
    // Dated as `pom2_prodos put` dates it, not "<NO DATE>".
    if (!test(info.createDate != 0 && info.modDate != 0, "Imported ProDOS file is dated")) return 1;
    const auto freeWithNotes = volume.freeBlocks();
    // Commander stages every selected file before publishing the image.
    pom2::ImportedFile title, code;
    title.name = "TITLE";
    title.type = 6;
    title.aux = 0x2000;
    title.data = {0, 0x80, 0xff};
    code = title;
    code.name = "CODE";
    code.aux = 0x6000;
    DiskFileImport batch;
    const auto image = pom2::utf8(proPath);
    if (!test(batch.prepareFiles(image, "ProDOS", "SUB/", {title, code}, error) &&
              batch.destinations == std::vector<std::string>{"SUB/TITLE", "SUB/CODE"} &&
              !batch.replacesFile && get(proPath) == withNotes && batch.commit(false, error) &&
              readImageFile(get(proPath), ".2mg", container, blocks, error) &&
              volume.open(std::move(blocks), error) &&
              volume.readFile("SUB/TITLE", data, &info, error) && info.auxType == 0x2000 && data == title.data &&
              volume.readFile("SUB/CODE", data, &info, error) && info.auxType == 0x6000 && data == code.data,
              "Two binary files retain their addresses and bytes")) return 1;
    const auto committed = get(proPath);
    code.name = "EXTRA";
    if (!test(batch.prepareFiles(image, "ProDOS", "SUB/", {title, code}, error) &&
              batch.replacesFile && !batch.commit(false, error) && get(proPath) == committed,
              "Earlier collision blocks the whole batch")) return 1;
    code.name = "title";
    if (!test(!batch.prepareFiles(image, "ProDOS", "SUB/", {title, code}, error) &&
              !batch.commit(true, error) && get(proPath) == committed,
              "Case-folded collisions cannot leave a committable image")) return 1;
    pom2::ImportedFile records;
    records.type = 4;
    records.name = "RECORDS";
    records.data = {0xC1, 0, 0xC2, 0x8D, 0x0A};
    if (!test(batch.prepareFiles(pom2::utf8(dosPath), "DOS", {}, {title, records}, error, true) &&
              batch.commit(false, error) && dos.open(get(dosPath), pom2::dos33fs::SectorOrder::Dos, error) &&
              dos.readFile("RECORDS", data, error, &entry) &&
              pom2::dos33fs::Dos33Disk::payload(entry.type, data) == records.data &&
              dos.readFile("TITLE", data, error, &entry) &&
              pom2::dos33fs::Dos33Disk::payload(entry.type, data) == title.data,
              "DOS batch preserves native records and binary payload")) return 1;
    if (!test(batch.prepareDirectory(image, "SUB/", "games", error) &&
              batch.guestPath == "SUB/GAMES" && get(proPath) == committed &&
              batch.commit(false, error) && readImageFile(get(proPath), ".2mg", container, blocks, error) &&
              volume.open(std::move(blocks), error) && volume.verify(error),
              "F7 stages a valid subdirectory in a wrapped ProDOS volume")) return 1;
    std::vector<Entry> children;
    const auto withFolder = get(proPath);
    if (!test(volume.list("SUB/GAMES", children, error) && children.empty() &&
              !batch.prepareDirectory(image, "SUB/", "GAMES", error) &&
              !batch.prepareDirectory(image, "SUB/", "GAMES/OTHER", error) &&
              !batch.commit(true, error) && get(proPath) == withFolder,
              "F7 refuses duplicates and paths without touching the image")) return 1;
    auto locked = withNotes;
    locked[19] = 0x80;
    put(proPath, locked);
    if (!test(!batch.prepareDirectory(image, "SUB/", "GAMES", error) && get(proPath) == locked,
              "F7 respects 2IMG write protection")) return 1;
    DiskFileImport rejected;
    if (!test(!rejected.prepare(pom2::utf8(proPath), "ProDOS", "SUB/", pom2::utf8(textPath), error) &&
              get(proPath) == locked, "Locked image remains intact")) return 1;
    put(proPath, withNotes);
    const auto tooLarge = temp / "large.bin";
    put(tooLarge, Bytes(freeWithNotes * 512u, 42));
    if (!test(!rejected.prepare(pom2::utf8(proPath), "ProDOS", {}, pom2::utf8(tooLarge), error) &&
              get(proPath) == withNotes, "Full disk remains intact")) return 1;
    if (!test(dos.editEntry("TITLE", "PICTURE", true, error) &&
              dos.readFile("PICTURE", data, error, &entry) && entry.locked &&
              !dos.removeFile("PICTURE", error) &&
              dos.editEntry("PICTURE", "PICTURE", false, error) &&
              dos.removeFile("PICTURE", error), "DOS rename, lock and unlock")) return 1;

    std::vector<uint32_t> lost;
    ProDOSDisk tools;
    if (!test(tools.open(ProDOSDisk::format(800, "OLD", error), error) &&
              tools.renameVolume("NEW", error) && tools.volumeName() == "NEW" &&
              tools.makeDirectory("GAMES", error) &&
              tools.writeFile("GAMES/CODE", 6, 0x2000, title.data, error) &&
              tools.writeFile("START.SYSTEM", 0xff, 0, code.data, error) &&
              tools.reorder("", {"START.SYSTEM", "GAMES"}, error) &&
              tools.list("", children, error) && children.front().name == "START.SYSTEM" &&
              tools.audit(lost, error) && lost.empty() &&
              tools.readFile("GAMES/CODE", data, &info, error),
              "Physical order preserves child pointers and allocation")) return 1;
    info.name = "GAME";
    info.auxType = 0x6000;
    info.access = 1;
    info.modDate = 0x3421;
    if (!test(tools.editEntry("GAMES/CODE", info, error) &&
              tools.readFile("GAMES/GAME", data, &info, error) && data == title.data &&
              info.modDate == 0x3421 && info.auxType == 0x6000 && info.access == 1 &&
              !tools.removeFile("GAMES/GAME", error), "ProDOS metadata and destroy protection")) return 1;
    std::vector<DeletedFile> deleted;
    for (size_t length : {200u, 4096u, 133000u}) {
        const Bytes original(length, 0x5a);
        if (!test(tools.writeFile("LOST", 6, 0x800, original, error) && tools.removeFile("LOST", error) &&
                  tools.deletedFiles("", deleted, error) && deleted.size() == 1 && !deleted.front().doubtful &&
                  tools.readDeleted(deleted.front(), data, error) && data == original &&
                  tools.audit(lost, error) && lost.empty(), "Export deleted seedling, sapling and tree")) return 1;
    }
    const auto candidate = deleted.front();
    if (!test(tools.writeFile("OTHER", 6, 0, Bytes(133000, 42), error) &&
              !tools.readDeleted(candidate, data, error), "Never recover reallocated blocks")) return 1;
    // A file just deleted on the blocks of an older one: both offered, doubtful.
    ProDOSDisk twice;
    if (!test(twice.open(ProDOSDisk::format(800, "TWICE", error), error) &&
              twice.writeFile("KEEP", 6, 0, Bytes(10, 1), error) && twice.writeFile("OLD", 6, 0, Bytes(300, 2), error) &&
              twice.removeFile("KEEP", error) && twice.removeFile("OLD", error) &&
              twice.writeFile("NEW", 6, 0, Bytes(3000, 3), error) && twice.removeFile("NEW", error) &&
              twice.deletedFiles("", deleted, error) && deleted.size() == 2 && deleted.front().name == "NEW" &&
              twice.readDeleted(deleted.front(), data, error) && data == Bytes(3000, 3),
              "Reused blocks of an older deleted file")) return 1;
    for (const auto& one : deleted)
        if (!test(one.doubtful, "Shared blocks are doubtful")) return 1;
    // What ProDOS 1.3 and later leave: the two pages of every discarded index
    // block exchanged ([B] ProDOSDiskFs.cpp, removeFileImpl). A large volume
    // has room for the wrong reading too, so there both are offered, doubtful.
    for (unsigned size : {800u, 65535u}) for (size_t length : {3000u, 133000u}) {
        Bytes original(length);
        for (size_t i = 0; i < length; ++i) original[i] = uint8_t(i / 512 + 1);
        ProDOSDisk gone;
        Entry saved;
        if (!test(gone.open(ProDOSDisk::format(size, "GONE", error), error) &&
                  gone.writeFile("SAP", 6, 0x2000, original, error) &&
                  gone.readFile("SAP", data, &saved, error) && gone.removeFile("SAP", error),
                  "ProDOS-deleted file setup")) return 1;
        auto bytes = gone.image();
        const auto exchange = [&](unsigned b) {
            std::swap_ranges(bytes.begin() + b * 512, bytes.begin() + b * 512 + 256,
                             bytes.begin() + b * 512 + 256);
        };
        const unsigned key = saved.keyPointer;
        const unsigned firstData = length > 131072 ? 0 : bytes[key * 512] | bytes[key * 512 + 256] << 8;
        if (length > 131072)                       // a tree: both sub-indexes, then the master
            for (unsigned g : {0u, 1u}) exchange(bytes[key * 512 + g] | bytes[key * 512 + 256 + g] << 8);
        exchange(key);
        if (!test(gone.open(bytes, error) && gone.deletedFiles("", deleted, error) && !deleted.empty() &&
                  deleted.front().swappedIndex && deleted.front().doubtful == (deleted.size() > 1) &&
                  (size == 65535 || deleted.size() == 1) &&
                  gone.readDeleted(deleted.front(), data, error) && data == original,
                  "Recover a file ProDOS deleted")) return 1;
        if (size != 65535 || !firstData) continue;
        if (!test(deleted.size() == 2 && !deleted[1].swappedIndex && deleted[1].doubtful,
                  "Two readings fit a large volume: both doubtful")) return 1;
        // One data block taken since: the right reading is gone, and the wrong
        // one, which still fits, must not pass for a sound file.
        bytes[6 * 512 + firstData / 8] &= uint8_t(~(0x80 >> (firstData % 8)));
        if (!test(gone.open(bytes, error) && gone.deletedFiles("", deleted, error) &&
                  deleted.size() == 1 && !deleted[0].swappedIndex && deleted[0].doubtful,
                  "The wrong reading alone stays doubtful")) return 1;
    }
    const auto beforeOrder = tools.image();
    if (!test(!tools.reorder("", {"OTHER", "OTHER", "GAMES"}, error) && tools.image() == beforeOrder,
              "Rejected reorder leaves volume untouched")) return 1;
    // A standard 800-block volume uses bitmap block 6. The low bit in
    // byte 99 corresponds to block 799, far beyond our allocations.
    auto orphan = beforeOrder;
    orphan[6*512+99] &= 0xfe;
    ProDOSDisk repair;
    if (!test(repair.open(orphan, error) && repair.audit(lost, error) &&
              lost == std::vector<uint32_t>{799} && repair.reclaimLost(error) &&
              repair.image() == beforeOrder && orphan != beforeOrder,
              "Repair changes only the unclaimed bitmap bit on the copy")) return 1;
    auto damaged = beforeOrder;
    damaged[3*512] = 0;
    if (!test(repair.open(damaged, error) && !repair.audit(lost, error) &&
              !repair.reclaimLost(error) && repair.image() == damaged,
              "A broken directory backlink prevents automatic repair")) return 1;
    const auto editPath = temp / "edit.po";
    put(editPath, beforeOrder);
    DiskFileImport staged;
    if (!test(staged.stage(pom2::utf8(editPath), "ProDOS",
                           [](auto* pro, auto*, auto& why) { return pro && pro->renameVolume("STAGED", why); },
                           error) && get(editPath) == beforeOrder, "Staging does not modify the source")) return 1;
    put(editPath, orphan);
    if (!test(!staged.commit(false, error) && get(editPath) == orphan,
              "A concurrent change blocks a staged metadata edit")) return 1;
    ProDOSDisk move;
    if (!test(move.open(ProDOSDisk::format(280,"MOVE",error),error) &&
              move.makeDirectory("A",error) && move.makeDirectory("B",error) &&
              move.makeDirectory("A/SUB",error) &&
              move.writeFile("A/SUB/CODE",6,0x6000,Bytes(70000,0x56),error) &&
              move.readFile("A/SUB/CODE",data,&info,error),"Move setup")) return 1;
    const auto key=info.keyPointer;
    const auto freeBefore=move.freeBlocks();
    const auto snapshot=move.image();
    if (!test(!move.relocate("A","a/SUB",error) && move.image()==snapshot &&
              move.relocate("A/SUB","B/",error) && move.audit(lost,error) && lost.empty() &&
              move.readFile("B/SUB/CODE",data,&info,error) && info.keyPointer==key &&
              move.relocate("B/SUB/CODE","A",error) && move.freeBlocks()==freeBefore &&
              move.readFile("A/CODE",data,&info,error) && info.keyPointer==key &&
              data==Bytes(70000,0x56),"Move keeps file allocation and updates directory links")) return 1;
    using namespace pom2::commander;
    if (!test(readImageFile(twoImg(move.image(),true),".2mg",container,blocks,error) &&
              container.locked && blocks==move.image(),"Create 2MG wrapping identical blocks")) return 1;
    std::string sourceText;
    std::vector<pom2::applesoft::TokenizeError> issues;
    if (!test(pom2::applesoft::tokenize("10 PRINT 123",data,issues) &&
              basicListing(data,0x801,sourceText) && sourceText.find("PRINT")!=std::string::npos,
              "Editable Applesoft round trip")) return 1;
    data.push_back(1);
    if (!test(!basicListing(data,0x801,sourceText) &&
              convertText({0xc3,0xa9,13,10,9,'A'},0,true,true,true)==Bytes({0xe5,0x8d,0xa0,0xa0,0xa0,0xa0,0xc1}) &&
              batchName("X.*.#","DIR/file",12)=="X.FILE.12" &&
              validDate(2000,2,29,23,59) && !validDate(2001,2,29,23,59),
              "Preserve non-listing tails, convert text and validate batch input")) return 1;
    auto loader=ProDOSDisk::format(280,"SOURCE",error);
    loader[0]=1;
    ProDOSDisk system;
    auto target=ProDOSDisk::format(800,"TARGET",error);
    const auto emptyTarget=target;
    if (!test(system.open(loader,error) && system.writeFile("PRODOS",0xff,0,Bytes(800,1),error) &&
              !installSystem(system,target,error) && target==emptyTarget &&
              system.writeFile("BASIC.SYSTEM",0xff,0,Bytes(900,2),error) &&
              installSystem(system,target,error) && target[0]==1 &&
              move.open(target,error) && move.volumeName()=="TARGET" &&
              move.readFile("BASIC.SYSTEM",data,&info,error) && info.fileType==0xff && data==Bytes(900,2),
              "Template copies loader and both SYS files together")) return 1;
    return 0;
}
