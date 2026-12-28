// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "TestTempPath.h"
#include "DiskBuilder.h"
#include "Dos33DiskFs.h"
#include "ProDOSDiskFs.h"
#include "ProDOSImageFile.h"
#include "diskcommander/DiskFileImport.h"
#include "diskcommander/CommanderFormats.h"
#include "diskcommander/FlatVolume.h"
#include "Utf8Path.h"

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
