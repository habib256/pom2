// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "DiskBuilder.h"
#include "Dos33DiskFs.h"
#include "ProDOSDiskFs.h"
#include "ProDOSImageFile.h"
#include "diskcontents/DiskFileImport.h"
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

int main()
{
    const auto temp = fs::temp_directory_path() /
        ("pom2-import-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(temp);
    struct Cleanup {
        fs::path temp;
        ~Cleanup() { std::error_code ec; fs::remove_all(temp, ec); }
    } cleanup{temp};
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
    auto locked = withNotes;
    locked[19] = 0x80;
    put(proPath, locked);
    DiskFileImport rejected;
    if (!test(!rejected.prepare(pom2::utf8(proPath), "ProDOS", "SUB/", pom2::utf8(textPath), error) &&
              get(proPath) == locked, "Locked image remains intact")) return 1;
    put(proPath, withNotes);
    const auto tooLarge = temp / "large.bin";
    put(tooLarge, Bytes(volume.freeBlocks() * 512u, 42));
    if (!test(!rejected.prepare(pom2::utf8(proPath), "ProDOS", {}, pom2::utf8(tooLarge), error) &&
              get(proPath) == withNotes, "Full disk remains intact")) return 1;
    return 0;
}
