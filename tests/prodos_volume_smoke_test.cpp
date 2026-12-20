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

// ProDOS host-folder volume synthesizer smoke test.
//
// Pins:
//   * Volume header layout (block 2 offset 4..42).
//   * File entry layout (storage_type, name, file_type, key_pointer,
//     blocks_used, eof) for both seedling and sapling files.
//   * Sapling index block format (split low/high pointer halves).
//   * Round-trip data integrity: first block of a sapling file matches
//     the first 512 bytes of the source host file.
//   * Empty-folder special case (no files, valid empty volume).

#include "ProDOSVolume.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

constexpr std::size_t kBlockBytes = 512;

static void writeFile(const fs::path& path, const std::vector<std::uint8_t>& data)
{
    std::ofstream f(path, std::ios::binary);
    assert(f.good());
    if (!data.empty()) {
        f.write(reinterpret_cast<const char*>(data.data()),
                static_cast<std::streamsize>(data.size()));
    }
    assert(f.good());
}

static fs::path makeTempDir(const std::string& tag)
{
    fs::path dir = fs::temp_directory_path() / ("pom2_prodos_smoke_" + tag);
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

static std::uint16_t rd16(const std::uint8_t* p) { return p[0] | (p[1] << 8); }
static std::uint32_t rd24(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0])
         | (static_cast<std::uint32_t>(p[1]) << 8)
         | (static_cast<std::uint32_t>(p[2]) << 16);
}

static void testEmptyFolder()
{
    fs::path dir = makeTempDir("empty");

    std::vector<std::uint8_t> img;
    auto br = pom2::buildVolumeFromFolder(dir.string(), "HOST", img);
    assert(br.ok);
    assert(br.filesIncluded == 0);
    assert(br.filesSkipped  == 0);
    // 2 boot + 4 vol dir + 1 bitmap + the free-block slack. The volume used
    // to be sized to fit its contents EXACTLY, which left ProDOS reporting
    // zero free blocks: the guest could not create or re-SAVE a single file
    // on a folder it was told was writable. The slack is 10 % of the content
    // with a 64-block floor, so an empty folder gets the floor.
    // (Bug hunt 2026-09-06 #H12.)
    assert(br.totalBlocks   == 7 + 64);
    assert(img.size() == (7 + 64) * kBlockBytes);

    // Volume header at offset 4 of block 2.
    const std::uint8_t* b2 = img.data() + 2 * kBlockBytes;
    assert(rd16(b2 + 0) == 0);       // prev pointer
    assert(rd16(b2 + 2) == 3);       // next pointer
    assert(b2[4] == 0xF4);           // storage_type = 0xF, name_length = 4 ("HOST")
    assert(std::memcmp(b2 + 5, "HOST", 4) == 0);
    assert(b2[4 + 0x1F] == 39);      // entry_length
    assert(b2[4 + 0x20] == 13);      // entries_per_block
    assert(rd16(b2 + 4 + 0x21) == 0);// file_count
    assert(rd16(b2 + 4 + 0x23) == 6);// bit_map_pointer
    assert(rd16(b2 + 4 + 0x25) == 7 + 64);// total_blocks

    // The slack is FREE in the bitmap — otherwise it would be 64 blocks the
    // guest still cannot use. Structure (0..6) stays used.
    const std::uint8_t* bm = img.data() + 6 * kBlockBytes;
    auto blockFree = [bm](std::size_t b) {
        return (bm[b >> 3] & (1u << (7 - (b & 7)))) != 0;
    };
    for (std::size_t b = 0; b < 7; ++b)  assert(!blockFree(b));
    for (std::size_t b = 7; b < 71; ++b) assert(blockFree(b));
}

static void testSeedlingAndSapling()
{
    fs::path dir = makeTempDir("populated");

    // 3 files: short BAS (200 B → seedling), short TXT (300 B → seedling),
    // larger BIN (5000 B → sapling, ceil(5000/512)=10 data blocks).
    std::vector<std::uint8_t> bas(200);
    for (std::size_t i = 0; i < bas.size(); ++i) bas[i] = static_cast<std::uint8_t>(i & 0xFF);
    std::vector<std::uint8_t> txt(300);
    for (std::size_t i = 0; i < txt.size(); ++i) txt[i] = static_cast<std::uint8_t>('A' + (i % 26));
    std::vector<std::uint8_t> bin(5000);
    for (std::size_t i = 0; i < bin.size(); ++i) bin[i] = static_cast<std::uint8_t>((i * 7u + 3u) & 0xFF);

    writeFile(dir / "program.bas", bas);
    writeFile(dir / "hello.txt",   txt);
    writeFile(dir / "data.bin",    bin);

    std::vector<std::uint8_t> img;
    auto br = pom2::buildVolumeFromFolder(dir.string(), "HOST", img);
    assert(br.ok);
    assert(br.filesIncluded == 3);
    assert(br.filesSkipped  == 0);

    // Layout: 7 structural + 1 (bas seedling) + 1 (txt seedling) +
    // 1 (bin sapling index) + 10 (bin data blocks) = 20 blocks, plus the
    // 64-block free-space floor (see testEmptyFolder).
    assert(br.totalBlocks == 20 + 64);
    assert(img.size() == (20 + 64) * kBlockBytes);

    const std::uint8_t* b2 = img.data() + 2 * kBlockBytes;

    // file_count
    assert(rd16(b2 + 4 + 0x21) == 3);
    assert(rd16(b2 + 4 + 0x25) == 20 + 64);

    // First file entry starts at block 2 offset 4 + 39 = 43.
    // Files are inserted in alphabetical order:
    //   data.bin   → entry 0 (sapling, file_type 0x06, eof 5000)
    //   hello.txt  → entry 1 (seedling, file_type 0x04, eof 300)
    //   program.bas → entry 2 (seedling, file_type 0xFC, eof 200)

    auto entryAt = [&](std::size_t idx) -> const std::uint8_t* {
        const std::size_t kEntryLen = 39;
        if (idx < 12) return b2 + 4 + kEntryLen + idx * kEntryLen;
        idx -= 12;
        const std::size_t blk = 3 + (idx / 13);
        const std::size_t slot = idx % 13;
        return img.data() + blk * kBlockBytes + 4 + slot * kEntryLen;
    };

    // ── Entry 0: DATA (.bin → BIN, sapling, 5000 bytes)
    const std::uint8_t* e0 = entryAt(0);
    const std::uint8_t st0 = e0[0] >> 4;
    const std::uint8_t nl0 = e0[0] & 0x0F;
    assert(st0 == 0x2);                       // sapling
    assert(nl0 == 4);                         // "DATA"
    assert(std::memcmp(e0 + 1, "DATA", 4) == 0);
    assert(e0[0x10] == 0x06);                 // BIN
    const std::uint16_t key0 = rd16(e0 + 0x11);
    const std::uint16_t bu0  = rd16(e0 + 0x13);
    const std::uint32_t eof0 = rd24(e0 + 0x15);
    assert(bu0 == 11);                        // 1 index + 10 data
    assert(eof0 == 5000);
    assert(rd16(e0 + 0x25) == 2);             // header_pointer = vol dir key block

    // Sapling index block: 256 LE pointers split as low half | high half.
    const std::uint8_t* idxBlk = img.data() + key0 * kBlockBytes;
    const std::uint16_t firstDataBlk = idxBlk[0] | (idxBlk[256] << 8);
    assert(firstDataBlk != 0);
    // First 512 bytes of bin should match the first data block.
    const std::uint8_t* firstData = img.data() + firstDataBlk * kBlockBytes;
    assert(std::memcmp(firstData, bin.data(), kBlockBytes) == 0);

    // 10th (last) data block: pointer at index 9.
    const std::uint16_t lastDataBlk = idxBlk[9] | (idxBlk[256 + 9] << 8);
    assert(lastDataBlk != 0);
    // bin[5000 - 1] is at index 9 * 512 + 5000 - 4608 = 392 within last block.
    const std::uint8_t* lastBlock = img.data() + lastDataBlk * kBlockBytes;
    const std::size_t tailLen = 5000 - 9 * kBlockBytes;
    assert(std::memcmp(lastBlock, bin.data() + 9 * kBlockBytes, tailLen) == 0);

    // ── Entry 1: HELLO (.txt → TXT, seedling, 300 bytes)
    const std::uint8_t* e1 = entryAt(1);
    const std::uint8_t st1 = e1[0] >> 4;
    const std::uint8_t nl1 = e1[0] & 0x0F;
    assert(st1 == 0x1);
    assert(nl1 == 5);
    assert(std::memcmp(e1 + 1, "HELLO", 5) == 0);
    assert(e1[0x10] == 0x04);                 // TXT
    const std::uint16_t key1 = rd16(e1 + 0x11);
    assert(rd16(e1 + 0x13) == 1);             // blocks_used
    assert(rd24(e1 + 0x15) == 300);           // eof
    const std::uint8_t* d1 = img.data() + key1 * kBlockBytes;
    assert(std::memcmp(d1, txt.data(), txt.size()) == 0);

    // ── Entry 2: PROGRAM (.bas → BAS, seedling, 200 bytes)
    const std::uint8_t* e2 = entryAt(2);
    const std::uint8_t st2 = e2[0] >> 4;
    const std::uint8_t nl2 = e2[0] & 0x0F;
    assert(st2 == 0x1);
    assert(nl2 == 7);
    assert(std::memcmp(e2 + 1, "PROGRAM", 7) == 0);
    assert(e2[0x10] == 0xFC);                 // BAS
    assert(rd24(e2 + 0x15) == 200);

    // Bitmap sanity: structural blocks 0..6 are USED (bits cleared); the
    // first data block (block 7) is also USED; last allocated block (19)
    // is USED; block 20+ is "out of range" — must be USED too (since we
    // initialised only bits 0..total_blocks-1 to free, and only freed within
    // total_blocks, the byte covering block 20+ stays as we set it). We
    // only assert the structural + first data + a clearly free expectation
    // depending on layout. With totalBlocks=20, all blocks 0..19 are used
    // (every block is part of either structure or file data).
    const std::uint8_t* bm = img.data() + 6 * kBlockBytes;
    auto blockFree = [bm](std::size_t b) {
        const std::size_t byteIdx = b >> 3;
        const std::size_t bitIdx  = 7 - (b & 7);
        return (bm[byteIdx] & (1u << bitIdx)) != 0;
    };
    for (std::size_t b = 0; b < 20; ++b) {
        assert(!blockFree(b));
    }

    std::printf("prodos_volume_smoke: empty + populated OK\n");
}

static void testNameSanitisationAndCollisions()
{
    fs::path dir = makeTempDir("names");

    // "HELLO WORLD.TXT" → "HELLO.WORLD" (A-Z 0-9 ".", anything else → ".", ≤15 chars).
    // "1ROOT.bin" must be prefixed → "A1ROOT".
    // Two files producing the same sanitised name: the second keeps its
    // known extension (`FOO..BIN`) rather than taking a numeric suffix —
    // `.1` is a name the write-back cannot undo (see
    // testKnownExtensionSiblingsDoNotAccrete).
    writeFile(dir / "hello world.txt", { 'a' });
    writeFile(dir / "1root.bin",       { 'b' });
    writeFile(dir / "Foo!.bin",        { 'c' });
    writeFile(dir / "Foo?.bin",        { 'd' });   // collision after sanitise

    std::vector<std::uint8_t> img;
    auto br = pom2::buildVolumeFromFolder(dir.string(), "HOST", img);
    assert(br.ok);
    assert(br.filesIncluded == 4);

    // Spot-check: at least one entry sanitises to "A1ROOT" (1root.bin).
    bool found_a1root = false, found_foo = false, found_foo1 = false;
    const std::uint8_t* b2 = img.data() + 2 * kBlockBytes;
    for (std::size_t i = 0; i < 12; ++i) {
        const std::uint8_t* e = b2 + 4 + 39 + i * 39;
        if ((e[0] >> 4) == 0) continue;  // empty slot
        const std::uint8_t nl = e[0] & 0x0F;
        std::string name(reinterpret_cast<const char*>(e + 1), nl);
        if (name == "A1ROOT") found_a1root = true;
        if (name == "FOO.")     found_foo  = true;   // first collision wins base name
        if (name == "FOO..BIN") found_foo1 = true;   // second keeps its extension
    }
    assert(found_a1root);
    assert(found_foo);
    assert(found_foo1);
    std::printf("prodos_volume_smoke: name sanitisation + collisions OK\n");
}

static void testRoundTripFolderToVolumeToFolder()
{
    // Source folder: 3 files with distinct types and a sapling.
    fs::path src = makeTempDir("round_src");
    std::vector<std::uint8_t> bas(120);
    for (std::size_t i = 0; i < bas.size(); ++i) bas[i] = static_cast<std::uint8_t>('a' + (i % 26));
    std::vector<std::uint8_t> txt(80);
    for (std::size_t i = 0; i < txt.size(); ++i) txt[i] = static_cast<std::uint8_t>('1' + (i % 9));
    std::vector<std::uint8_t> bin(2500);             // sapling, 5 data blocks
    for (std::size_t i = 0; i < bin.size(); ++i) bin[i] = static_cast<std::uint8_t>((i * 11u + 5u) & 0xFF);

    writeFile(src / "hello.bas",  bas);
    writeFile(src / "readme.txt", txt);
    writeFile(src / "game.bin",   bin);

    std::vector<std::uint8_t> img;
    auto br = pom2::buildVolumeFromFolder(src.string(), "HOST", img);
    assert(br.ok && br.filesIncluded == 3);

    // Simulate a guest write: flip one byte in HELLO's data block. Find
    // HELLO's seedling key_pointer via the directory; HELLO is 5 chars,
    // so we scan for storage=$1 and name "HELLO".
    const std::uint8_t* b2 = img.data() + 2 * kBlockBytes;
    std::uint16_t helloKey = 0;
    for (std::size_t i = 0; i < 12; ++i) {
        const std::uint8_t* e = b2 + 4 + 39 + i * 39;
        if ((e[0] >> 4) != 0x1) continue;
        const std::uint8_t nl = e[0] & 0x0F;
        if (nl == 5 && std::memcmp(e + 1, "HELLO", 5) == 0) {
            helloKey = rd16(e + 0x11);
            break;
        }
    }
    assert(helloKey != 0);
    img[helloKey * kBlockBytes + 7] = 0xEE;       // mutate one byte

    // Decode into a fresh folder.
    fs::path dst = makeTempDir("round_dst");
    auto dr = pom2::decodeVolumeToFolder(img, dst.string());
    assert(dr.ok);
    assert(dr.filesWritten == 3);
    assert(dr.filesSkipped == 0);

    // Check the 3 files are present with the right names and extensions.
    auto readBack = [](const fs::path& p) {
        std::ifstream f(p, std::ios::binary);
        if (!f) return std::vector<std::uint8_t>{};
        f.seekg(0, std::ios::end);
        const auto sz = static_cast<std::size_t>(f.tellg());
        f.seekg(0, std::ios::beg);
        std::vector<std::uint8_t> out(sz);
        f.read(reinterpret_cast<char*>(out.data()),
               static_cast<std::streamsize>(sz));
        return out;
    };

    auto helloOut  = readBack(dst / "HELLO.bas");
    auto readmeOut = readBack(dst / "README.txt");
    auto gameOut   = readBack(dst / "GAME.bin");
    assert(!helloOut.empty());
    assert(!readmeOut.empty());
    assert(!gameOut.empty());

    // HELLO must reflect the guest mutation at offset 7.
    assert(helloOut.size() == bas.size());
    assert(helloOut[7] == 0xEE);
    for (std::size_t i = 0; i < bas.size(); ++i) {
        if (i == 7) continue;
        assert(helloOut[i] == bas[i]);
    }

    // README + GAME must round-trip exactly.
    assert(readmeOut == txt);
    assert(gameOut   == bin);

    // No-delete safety: a file that exists in the destination but isn't
    // in the volume must NOT be removed.
    writeFile(dst / "do_not_delete.txt", { 'X', 'Y' });
    auto dr2 = pom2::decodeVolumeToFolder(img, dst.string());
    assert(dr2.ok);
    assert(fs::exists(dst / "do_not_delete.txt"));

    // A failed host write must fail the decode; it must not be counted as a
    // successfully persisted guest change. Directories at the DESTINATION
    // names — the plain ones, then the tagged ones a clash falls back to —
    // make it fail without permission tricks.
    fs::path blocked = makeTempDir("round_blocked");
    for (const char* name : {"HELLO.bas", "README.txt", "GAME.bin"}) fs::create_directory(blocked / name);
    auto dr3 = pom2::decodeVolumeToFolder(img, blocked.string());
    assert(dr3.ok && "each file lands under its tagged name");
    blocked = makeTempDir("round_blocked");
    for (const char* name : {"HELLO.bas", "README.txt", "GAME.bin",
                             "HELLO#FC0801", "README#040000", "GAME#062000"})
        fs::create_directory(blocked / name);
    dr3 = pom2::decodeVolumeToFolder(img, blocked.string());
    assert(!dr3.ok);
    assert(!dr3.error.empty());

    std::printf("prodos_volume_smoke: folder→volume→folder round-trip OK\n");
}

static void testSubdirsBuildAndDecode()
{
    // Source folder with one nested subdir:
    //   src/INTRO.txt           ("hi")
    //   src/GAMES/PACMAN.bin    256 bytes
    //   src/GAMES/SCORES.txt    ("100")
    fs::path src = makeTempDir("subdirs_src");
    fs::create_directories(src / "GAMES");
    writeFile(src / "intro.txt", { 'h', 'i' });
    std::vector<std::uint8_t> pacman(256);
    for (std::size_t i = 0; i < pacman.size(); ++i) pacman[i] = static_cast<std::uint8_t>(i);
    writeFile(src / "GAMES" / "pacman.bin", pacman);
    writeFile(src / "GAMES" / "scores.txt", { '1', '0', '0' });

    std::vector<std::uint8_t> img;
    auto br = pom2::buildVolumeFromFolder(src.string(), "HOST", img);
    assert(br.ok);
    assert(br.filesIncluded == 3);                  // 3 regular files (subdir not counted)

    // Volume directory must have a child entry with storage_type=$D for
    // GAMES. Find it in block 2.
    const std::uint8_t* b2 = img.data() + 2 * kBlockBytes;
    bool foundDir = false, foundIntro = false;
    std::uint16_t gamesKey = 0;
    std::uint8_t  gamesParentSlot = 0;
    for (std::size_t i = 0; i < 12; ++i) {
        const std::uint8_t* e = b2 + 4 + 39 + i * 39;
        const std::uint8_t st = e[0] >> 4;
        if (st == 0) continue;
        const std::uint8_t nl = e[0] & 0x0F;
        std::string nm(reinterpret_cast<const char*>(e + 1), nl);
        if (st == 0xD && nm == "GAMES") {
            foundDir = true;
            gamesKey = rd16(e + 0x11);
            gamesParentSlot = static_cast<std::uint8_t>(i + 2);  // 1-based, +1 for vol header
            assert(e[0x10] == 0x0F);                              // file_type DIR
        }
        if (st == 0x1 && nm == "INTRO") {
            foundIntro = true;
            assert(e[0x10] == 0x04);                              // TXT
        }
    }
    assert(foundDir && foundIntro);
    assert(gamesKey != 0);

    // GAMES subdir header at its first block, offset 4. Validate fields.
    const std::uint8_t* gamesBlock = img.data() + gamesKey * kBlockBytes;
    const std::uint8_t* hdr = gamesBlock + 4;
    assert((hdr[0] >> 4) == 0xE);                                 // subdir header
    assert((hdr[0] & 0x0F) == 5);                                 // "GAMES"
    assert(std::memcmp(hdr + 1, "GAMES", 5) == 0);
    // The subdirectory marker, at ENTRY offset $10. The ProDOS 8 TRM calls it
    // byte $14, counting from the start of the BLOCK — a directory block
    // opens with a 4-byte prev/next pair, so the header entry begins at block
    // offset 4. This test asserted $14 entry-relative for as long as the
    // encoder wrote it there, and both were wrong: 84 real subdirectory
    // headers across the images in this tree carry $75 or $76 at entry $10,
    // and $00 at entry $14.
    assert(hdr[0x10] == 0x75);
    assert(hdr[0x14] == 0x00);   // and nothing here, which is what ProDOS does
    assert(rd16(hdr + 0x21) == 2);                                // 2 children
    assert(rd16(hdr + 0x23) == 2);                                // parent block = vol dir block 2
    assert(hdr[0x25] == gamesParentSlot);                         // 1-based parent slot

    // Two file entries in the GAMES dir block (slots 1 and 2 — slot 0 = header).
    bool foundPac = false, foundScores = false;
    for (std::size_t s = 1; s < 13; ++s) {
        const std::uint8_t* e = gamesBlock + 4 + s * 39;
        const std::uint8_t st = e[0] >> 4;
        if (st == 0) continue;
        const std::uint8_t nl = e[0] & 0x0F;
        std::string nm(reinterpret_cast<const char*>(e + 1), nl);
        if (nm == "PACMAN" && st == 0x1) {
            foundPac = true;
            assert(e[0x10] == 0x06);                              // BIN
            const std::uint16_t key = rd16(e + 0x11);
            const std::uint32_t eof = rd24(e + 0x15);
            assert(eof == 256);
            const std::uint8_t* d = img.data() + key * kBlockBytes;
            assert(std::memcmp(d, pacman.data(), 256) == 0);
            // header_pointer = first block of GAMES subdir
            assert(rd16(e + 0x25) == gamesKey);
        }
        if (nm == "SCORES" && st == 0x1) {
            foundScores = true;
            assert(e[0x10] == 0x04);                              // TXT
            assert(rd24(e + 0x15) == 3);
        }
    }
    assert(foundPac && foundScores);

    // Now decode and verify round-trip into a fresh folder.
    fs::path dst = makeTempDir("subdirs_dst");
    auto dr = pom2::decodeVolumeToFolder(img, dst.string());
    assert(dr.ok);
    assert(dr.filesWritten == 3);

    assert(fs::exists(dst / "INTRO.txt"));
    assert(fs::is_directory(dst / "GAMES"));
    assert(fs::exists(dst / "GAMES" / "PACMAN.bin"));
    assert(fs::exists(dst / "GAMES" / "SCORES.txt"));

    std::ifstream pacOut(dst / "GAMES" / "PACMAN.bin", std::ios::binary);
    std::vector<std::uint8_t> pacOutBytes((std::istreambuf_iterator<char>(pacOut)),
                                           std::istreambuf_iterator<char>());
    assert(pacOutBytes == pacman);

    std::printf("prodos_volume_smoke: subdirs build+decode OK\n");
}

// "NAME#TTAAAA" metadata tags (CiderPress convention, 2026-07-12): the tag
// sets file_type + aux_type and is stripped from the ProDOS name — the HGR
// Paint editor's "PIC#062000" saves become BIN files loading at $2000.
static void testMetadataTagParsing()
{
    fs::path dir = makeTempDir("tags");
    writeFile(dir / "PIC#062000", std::vector<std::uint8_t>(256, 0xAB));
    writeFile(dir / "PLAIN.bin",  std::vector<std::uint8_t>(16, 0x01));
    writeFile(dir / "NOTAG#12",   std::vector<std::uint8_t>(16, 0x02));  // short → not a tag

    std::vector<std::uint8_t> img;
    auto br = pom2::buildVolumeFromFolder(dir.string(), "HOST", img);
    assert(br.ok);
    assert(br.filesIncluded == 3);

    // Scan the volume directory (blocks 2..5) for the three entries.
    bool sawPic = false, sawPlain = false, sawNoTag = false;
    for (int blk = 2; blk <= 5; ++blk) {
        const std::uint8_t* b = img.data() + blk * kBlockBytes;
        for (int e = 0; e < 13; ++e) {
            const std::uint8_t* ent = b + 4 + e * 39;
            const int nameLen = ent[0] & 0x0F;
            if (nameLen == 0) continue;
            const std::string name(reinterpret_cast<const char*>(ent + 1), nameLen);
            const std::uint8_t  type = ent[0x10];
            const std::uint16_t aux  = static_cast<std::uint16_t>(ent[0x1F] | (ent[0x20] << 8));
            if (name == "PIC")   { sawPic = true;   assert(type == 0x06 && aux == 0x2000); }
            if (name == "PLAIN") { sawPlain = true; assert(type == 0x06 && aux == 0x0000); }
            if (name.rfind("NOTAG", 0) == 0) { sawNoTag = true; assert(aux == 0x0000); }
        }
    }
    assert(sawPic && sawPlain && sawNoTag);
    std::printf("prodos_volume_smoke: metadata tags OK\n");
}

// ── Two ProDOS entries must never land on ONE host file ──────────────────
//
// Found by fuzzing the build/decode round trip (bug hunt 8 round 3). The
// decode strips trailing dots before composing a host name — legal in ProDOS,
// awkward-to-illegal on the host — so `README` and `README.` both came out as
// `README`, and the SECOND write silently replaced the first while both
// halves reported success (build: 2 included, 0 skipped; decode: 2 written).
// The user's file was simply gone after a write-back.
//
// The build path manufactures that pair without anyone trying:
// sanitiseProDOSName maps every character outside A-Z 0-9 '.' to '.', so a
// host folder holding `README` and `README!` becomes `README` + `README.` in
// the volume. The guest can also create both names inside the volume itself,
// so the decode has to be safe on its own.
static void testDecodeNeverMergesTwoEntriesOntoOneFile()
{
    const fs::path src = makeTempDir("merge_src");
    const fs::path dst = makeTempDir("merge_dst");

    const std::vector<std::uint8_t> a = { 'A','A','A','A','A','A','A','A' };
    const std::vector<std::uint8_t> b = { 'B','B','B','B','B','B','B','B','B' };
    writeFile(src / "README",  a);
    writeFile(src / "README!", b);          // sanitises to "README."

    std::vector<std::uint8_t> image;
    const pom2::ProDOSBuildResult br =
        pom2::buildVolumeFromFolder(src.string(), "TEST", image);
    assert(br.ok);
    assert(br.filesIncluded == 2 && br.filesSkipped == 0);

    const pom2::ProDOSDecodeResult dr =
        pom2::decodeVolumeToFolder(image, dst.string());
    assert(dr.ok);

    // BOTH bodies must exist on the host — the count AND the contents, since
    // the failure mode was one file holding the other's bytes.
    int files = 0;
    bool sawA = false, sawB = false;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dst, ec)) {
        if (!e.is_regular_file(ec)) continue;
        ++files;
        std::ifstream in(e.path(), std::ios::binary);
        const std::vector<std::uint8_t> got(
            (std::istreambuf_iterator<char>(in)),
            std::istreambuf_iterator<char>());
        if (got == a) sawA = true;
        if (got == b) sawB = true;
    }
    assert(files == 2 && "two volume entries must not collapse to one file");
    assert(sawA && sawB && "neither file's contents may be overwritten");

    // …and a second write-back must be STABLE, not grow a fresh suffix every
    // time: the disambiguation tracks names used in this pass, never what is
    // already on disk.
    const pom2::ProDOSDecodeResult again =
        pom2::decodeVolumeToFolder(image, dst.string());
    assert(again.ok);
    assert(again.filesWritten == 0 && "an unchanged volume rewrites nothing");
    int filesAgain = 0;
    for (const auto& e : fs::directory_iterator(dst, ec))
        if (e.is_regular_file(ec)) ++filesAgain;
    assert(filesAgain == 2 && "repeated write-back must not accrete files");

    fs::remove_all(src, ec);
    fs::remove_all(dst, ec);
    std::printf("prodos_volume_smoke: colliding host names stay distinct OK\n");
}

// A SCOSWAMP-sized host tree exceeds the old single-bitmap 4096-block cap.
// Pin two properties: synthesis succeeds beyond 2 MiB, and allocation starts
// after every contiguous bitmap block rather than overwriting bitmap #2.
static void testMultipleBitmapBlocks()
{
    const fs::path src = makeTempDir("multi_bitmap_src");
    const fs::path big = src / "BIG";
    fs::create_directories(big);
    for (int n = 0; n < 40; ++n) {
        std::vector<std::uint8_t> body(65536,
            static_cast<std::uint8_t>(n + 1));
        char name[16];
        std::snprintf(name, sizeof(name), "F%02d.bin", n);
        writeFile(big / name, body);
    }

    std::vector<std::uint8_t> image;
    const auto br = pom2::buildVolumeFromFolder(src.string(), "HOST", image);
    assert(br.ok);
    assert(br.filesIncluded == 40 && br.filesSkipped == 0);
    assert(br.totalBlocks > 4096);
    assert(image.size() == br.totalBlocks * kBlockBytes);

    // Root's first child is BIG. With two bitmap blocks (6 and 7), its
    // directory key block must start at block 8 or later.
    const std::uint8_t* entry = image.data() + 2 * kBlockBytes + 4 + 39;
    assert((entry[0] >> 4) == 0xD); // subdirectory storage type
    assert(rd16(entry + 0x11) >= 8);

    const fs::path dst = makeTempDir("multi_bitmap_dst");
    const auto dr = pom2::decodeVolumeToFolder(image, dst.string());
    assert(dr.ok && dr.filesWritten == 40);
    assert(fs::file_size(dst / "BIG" / "F39.bin") == 65536);

    std::error_code ec;
    fs::remove_all(src, ec);
    fs::remove_all(dst, ec);
    std::printf("prodos_volume_smoke: multiple bitmap blocks OK\n");
}

static std::string slurp(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f),
                       std::istreambuf_iterator<char>());
}

// A host file edited AFTER the mount snapshot must survive the write-back:
// the volume holds the mount-time copy, and rewriting it silently reverted
// the user's edit while reporting a successful save. The legacy nullptr
// call keeps the overwrite-everything behaviour.
static void testHostNewerFilePreserved()
{
    const fs::path dir = makeTempDir("hostnewer");
    writeFile(dir / "NOTES.txt", {'o', 'l', 'd'});

    std::vector<std::uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);

    // Guard the round-trip name EXPLICITLY (the reason this test used to fail
    // only on case-sensitive Linux): decode the volume into a fresh, empty
    // directory and require the file it writes back to be exactly "NOTES.txt".
    // A case-sensitive FS is what makes a mismatch fatal, so name it directly
    // rather than trust the case-insensitive host to hide it.
    {
        const fs::path fresh = makeTempDir("hostnewer_rt");
        auto rr = pom2::decodeVolumeToFolder(img, fresh.string(), nullptr);
        assert(rr.ok);
        assert(fs::exists(fresh / "NOTES.txt") &&
               "ProDOS name round-trip must reproduce the exact host filename");
        std::error_code ec;
        fs::remove_all(fresh, ec);
    }

    // The user edits the file on the host AFTER the mount snapshot.
    writeFile(dir / "NOTES.txt", {'n', 'e', 'w', 'e', 'r'});

    // The filename must round-trip through the ProDOS name normalisation
    // UNCHANGED, or the skip cannot match the on-disk file. sanitiseProDOSName
    // uppercases the base and strips a known extension into the file_type;
    // decode re-adds it via extensionForProdosType, which is LOWERCASE (".txt"). So
    // "NOTES.TXT" comes back as "NOTES.txt" — a no-op on a case-insensitive FS
    // (macOS), but on a case-sensitive one (Linux CI) `last_write_time(dest)`
    // then misses the file, sets its error_code, and the newer-file skip never
    // runs (filesSkipped stays 0). "NOTES.txt" is already the round-trip form,
    // so dest == the host file on every FS. (This, not any clock/mtime issue,
    // is why the test failed only on Linux.)
    //
    // Derive the mount stamp from the edited file's OWN recorded mtime backed
    // off 24 h — no `now()` clock mixing (libc++ aliases the file clock,
    // libstdc++ does not) and no `last_write_time` setter — so both sides of
    // the `dest_mtime > newerThan` compare read the same on-disk timestamp.
    const auto newerThan =
        fs::last_write_time(dir / "NOTES.txt") - std::chrono::hours(24);

    auto r = pom2::decodeVolumeToFolder(img, dir.string(), &newerThan);
    assert(r.ok);
    assert(r.filesSkipped >= 1);
    assert(slurp(dir / "NOTES.txt") == "newer" &&
           "write-back reverted a host-newer file to the mount snapshot");

    // The SECOND flush of the same mount (2026-09-17). The caller restamps
    // the volume with `completedAt`, which is later than the user's edit, so
    // the mtime test alone lets the stale copy through. The sticky set is
    // what keeps the file preserved for the rest of the mount.
    {
        std::set<std::string> sticky;
        auto p1 = pom2::decodeVolumeToFolder(img, dir.string(), &newerThan, &sticky);
        assert(p1.ok && p1.filesSkipped >= 1 && sticky.size() == 1);
        const auto restamp = p1.completedAt;
        auto p2 = pom2::decodeVolumeToFolder(img, dir.string(), &restamp, &sticky);
        assert(p2.ok && p2.filesSkipped >= 1);
        assert(slurp(dir / "NOTES.txt") == "newer" &&
               "the second flush reverted a host edit the first one preserved");
        // Control: without the set, the restamped pass does revert it —
        // this is the defect the set exists for.
        writeFile(dir / "NOTES.txt", {'n', 'e', 'w', 'e', 'r'});
        const auto late = fs::last_write_time(dir / "NOTES.txt") + std::chrono::hours(1);
        auto p3 = pom2::decodeVolumeToFolder(img, dir.string(), &late);
        assert(p3.ok && slurp(dir / "NOTES.txt") == "old");
        writeFile(dir / "NOTES.txt", {'n', 'e', 'w', 'e', 'r'});
    }

    // Legacy callers (no stamp) keep the overwrite-everything behaviour.
    r = pom2::decodeVolumeToFolder(img, dir.string(), nullptr);
    assert(r.ok);
    assert(slurp(dir / "NOTES.txt") == "old");

    std::error_code ec;
    fs::remove_all(dir, ec);
    std::printf("prodos_volume_smoke: host-newer preservation OK\n");
}

// A host folder is not a closed tree: `directory_iterator` and `is_directory`
// both DEREFERENCE symlinks, so the scanner followed any link it met. `ln -s
// . loop` recursed to the depth cap, and a link to a directory outside the
// folder served that directory to the guest as part of the volume.
// (Bug hunt 2026-09-06 #H11.)
static void testSymlinkLoopsAndEscapesAreRefused()
{
    const fs::path root    = makeTempDir("symlink_root");
    const fs::path outside = makeTempDir("symlink_outside");
    writeFile(root / "INSIDE.txt",     {'i', 'n'});
    writeFile(outside / "SECRET.txt",  {'s', 'e', 'c'});

    std::error_code ec;
    fs::create_directory_symlink(".",      root / "LOOP", ec);
    if (ec) {                       // no symlink support on this filesystem
        fs::remove_all(root, ec);
        fs::remove_all(outside, ec);
        std::printf("prodos_volume_smoke: symlink guard SKIPPED (no symlinks)\n");
        return;
    }
    fs::create_directory_symlink(outside, root / "ESCAPE", ec);
    assert(!ec);

    std::vector<std::uint8_t> img;
    const auto br = pom2::buildVolumeFromFolder(root.string(), "HOST", img);
    assert(br.ok);

    // Decode into a fresh folder and look at what actually came through.
    const fs::path dst = makeTempDir("symlink_dst");
    const auto dr = pom2::decodeVolumeToFolder(img, dst.string());
    assert(dr.ok);
    assert(fs::exists(dst / "INSIDE.txt"));
    assert(!fs::exists(dst / "SECRET.txt"));
    for (const auto& e : fs::recursive_directory_iterator(dst, ec))
        assert(e.path().filename().string() != "SECRET.txt" &&
               "a symlink out of the served folder reached the guest");

    fs::remove_all(root, ec);
    fs::remove_all(outside, ec);
    fs::remove_all(dst, ec);
    std::printf("prodos_volume_smoke: symlink loop + escape refused OK\n");
}

// `HELLO.BAS` → ProDOS `HELLO` (+type $FC) → decode `HELLO` + ".bas". On a
// case-sensitive filesystem that is a SECOND file beside the user's, which
// the next mount turns into two ProDOS entries, and so on every cycle.
// (Bug hunt 2026-09-06 #H24.)
static void testExtensionCaseRoundTripDoesNotDuplicate()
{
    const fs::path dir = makeTempDir("extcase");
    writeFile(dir / "HELLO.BAS", {'h', 'i'});

    std::vector<std::uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);
    const auto dr = pom2::decodeVolumeToFolder(img, dir.string());
    assert(dr.ok);

    std::error_code ec;
    int files = 0;
    for (const auto& e : fs::directory_iterator(dir, ec))
        if (e.is_regular_file(ec)) ++files;
    assert(files == 1 && "write-back duplicated the file under a new case");
    assert(fs::exists(dir / "HELLO.BAS"));

    fs::remove_all(dir, ec);
    std::printf("prodos_volume_smoke: extension case round-trip OK\n");
}

// `AUX`, `CON`, `COM1`… are legal ProDOS names AND Windows DOS devices in
// every directory, with any extension. Writing one back opened a port.
// (Bug hunt 2026-09-06 #H24.)
static void testWindowsReservedNamesRefused()
{
    assert(!pom2::isHostSafeProDOSName("AUX"));
    assert(!pom2::isHostSafeProDOSName("aux"));
    assert(!pom2::isHostSafeProDOSName("CON.TXT"));
    assert(!pom2::isHostSafeProDOSName("NUL"));
    assert(!pom2::isHostSafeProDOSName("PRN"));
    assert(!pom2::isHostSafeProDOSName("COM1"));
    assert(!pom2::isHostSafeProDOSName("LPT9.DAT"));
    // ...and names that merely start the same way stay legal.
    assert(pom2::isHostSafeProDOSName("AUXILIARY"));
    assert(pom2::isHostSafeProDOSName("COM10"));
    assert(pom2::isHostSafeProDOSName("CONFIG"));
    std::printf("prodos_volume_smoke: Windows device names refused OK\n");
}

// ── R4a: a host file whose ProDOS name would be a DOS device ────────────
// `aux.txt` entered the volume as `AUX`, the guest edited it, and the write-
// back skipped it — `isHostSafeProDOSName` refuses device names (rightly: on
// Windows `AUX` is a serial port), but nothing said so and the decode still
// reported success. A name the write-back cannot honour must not enter the
// volume at all. (Bug hunt 3 R4.)
static void testDeviceNamesNeverEnterTheVolume()
{
    const fs::path dir = makeTempDir("devname");
    writeFile(dir / "aux.txt",  {'a', 'u', 'x'});
    writeFile(dir / "com1.bin", {'c', '1'});

    std::vector<std::uint8_t> img;
    const auto br = pom2::buildVolumeFromFolder(dir.string(), "HOST", img);
    assert(br.ok);
    assert(br.filesIncluded == 2);

    // Whatever names the build chose, every one of them must be a name the
    // decode is willing to write back.
    const std::uint8_t* b2 = img.data() + 2 * kBlockBytes;
    int checked = 0;
    for (std::size_t slot = 0; slot < 12; ++slot) {
        const std::uint8_t* e = b2 + 4 + 39 + slot * 39;
        const std::uint8_t nameLen = e[0] & 0x0F;
        if ((e[0] >> 4) == 0 || nameLen == 0) continue;
        const std::string name(reinterpret_cast<const char*>(e + 1), nameLen);
        assert(pom2::isHostSafeProDOSName(name) &&
               "the build put a name in the volume the write-back refuses");
        ++checked;
    }
    assert(checked == 2);

    // And the round trip really lands both files.
    const fs::path dst = makeTempDir("devname_dst");
    const auto dr = pom2::decodeVolumeToFolder(img, dst.string());
    assert(dr.ok);
    assert(dr.filesUnsaved == 0);
    assert(dr.filesWritten == 2);

    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::remove_all(dst, ec);
    std::printf("prodos_volume_smoke: device names kept out of the volume OK\n");
}

// ── R4b: a file the write-back cannot place FAILS the save ──────────────
// The guest can mint a name the host will not take (it writes the directory
// bytes itself). The decode counted it in `filesSkipped` and returned ok, so
// the caller marked the blocks clean and the file was gone with one log line
// as its trace. (Bug hunt 3 R4.)
static void testUnsavedEntryFailsTheDecode()
{
    const fs::path dir = makeTempDir("unsaved");
    writeFile(dir / "keep.txt",  {'k'});
    writeFile(dir / "victim.txt", {'v'});

    std::vector<std::uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);

    // Rewrite one entry's name to `AUX`, exactly as a guest could.
    std::uint8_t* b2 = img.data() + 2 * kBlockBytes;
    std::uint8_t* victim = nullptr;
    for (std::size_t slot = 0; slot < 12 && !victim; ++slot) {
        std::uint8_t* e = b2 + 4 + 39 + slot * 39;
        const std::uint8_t nameLen = e[0] & 0x0F;
        if ((e[0] >> 4) == 0 || nameLen == 0) continue;
        if (std::memcmp(e + 1, "VICTIM", 6) == 0) victim = e;
    }
    assert(victim);
    victim[0] = static_cast<std::uint8_t>(((victim[0] >> 4) << 4) | 3);
    std::memcpy(victim + 1, "AUX", 3);

    const fs::path dst = makeTempDir("unsaved_dst");
    const auto dr = pom2::decodeVolumeToFolder(img, dst.string());
    assert(!dr.ok && "a save that lost a file reported success");
    assert(dr.filesUnsaved == 1);
    assert(!dr.error.empty());
    assert(dr.error.find("AUX") != std::string::npos &&
           "the error must name the file the user has to rename");
    // The files that COULD be written are still written — a partial success
    // reported honestly, not a rollback.
    assert(fs::exists(dst / "KEEP.txt"));

    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::remove_all(dst, ec);
    std::printf("prodos_volume_smoke: an unsaveable entry fails the save OK\n");
}

// ── R4c: tree ($3) files decode ─────────────────────────────────────────
// The build side only emits seedlings and saplings, but the volume carries
// free slack and ProDOS promotes a file past 128 KB to a tree by itself. The
// decode skipped those, so "your file grew past 128 KB" meant "your file is
// gone". A tree is one more level of index. (Bug hunt 3 R4.)
static void testTreeFileDecodes()
{
    const fs::path dir = makeTempDir("tree");
    std::vector<std::uint8_t> payload(3000);
    for (std::size_t i = 0; i < payload.size(); ++i)
        payload[i] = static_cast<std::uint8_t>((i * 11u + 5u) & 0xFF);
    writeFile(dir / "big.bin", payload);

    std::vector<std::uint8_t> img;
    const auto br = pom2::buildVolumeFromFolder(dir.string(), "HOST", img);
    assert(br.ok);

    // Promote the sapling to a tree: allocate the LAST block of the volume as
    // a master index whose entry 0 is the existing sapling index block.
    std::uint8_t* b2 = img.data() + 2 * kBlockBytes;
    std::uint8_t* e = nullptr;
    for (std::size_t slot = 0; slot < 12 && !e; ++slot) {
        std::uint8_t* c = b2 + 4 + 39 + slot * 39;
        if ((c[0] >> 4) == 0x2) e = c;             // the sapling
    }
    assert(e);
    const std::uint16_t saplingIdx = rd16(e + 0x11);
    const std::uint16_t master =
        static_cast<std::uint16_t>(img.size() / kBlockBytes - 1);
    std::uint8_t* mb = img.data() + master * kBlockBytes;
    std::memset(mb, 0, kBlockBytes);
    mb[0]   = static_cast<std::uint8_t>(saplingIdx & 0xFF);
    mb[256] = static_cast<std::uint8_t>(saplingIdx >> 8);
    e[0]    = static_cast<std::uint8_t>((0x3 << 4) | (e[0] & 0x0F));
    e[0x11] = static_cast<std::uint8_t>(master & 0xFF);
    e[0x12] = static_cast<std::uint8_t>(master >> 8);

    const fs::path dst = makeTempDir("tree_dst");
    const auto dr = pom2::decodeVolumeToFolder(img, dst.string());
    assert(dr.ok);
    assert(dr.filesUnsaved == 0);
    assert(dr.filesWritten == 1);

    std::ifstream in(dst / "BIG.bin", std::ios::binary);
    assert(in.good());
    const std::vector<std::uint8_t> got(
        (std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    assert(got == payload && "the tree file did not round-trip");

    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::remove_all(dst, ec);
    std::printf("prodos_volume_smoke: tree ($3) files decode OK\n");
}

// ── S5: a symlinked directory inside the served root is not written through
// The name check proves the last component is safe; it says nothing about
// what the components AHEAD of it resolve to. `create_directories` succeeds
// silently on an existing symlink to elsewhere and follows it, so every file
// the walk wrote under that name landed outside the jail — and the scan
// hides symlinks, so the user never saw what their guest was writing into.
static void testDecodeRefusesToWriteThroughASymlink()
{
    const fs::path src     = makeTempDir("s5_src");
    const fs::path outside = makeTempDir("s5_outside");
    const fs::path dst     = makeTempDir("s5_dst");

    fs::create_directories(src / "LINK");
    writeFile(src / "LINK" / "loot.txt", {'l', 'o', 'o', 't'});
    writeFile(src / "PLAIN.txt", {'p'});

    std::error_code ec;
    fs::create_directory_symlink(outside, dst / "LINK", ec);
    if (ec) {
        fs::remove_all(src, ec); fs::remove_all(outside, ec);
        fs::remove_all(dst, ec);
        std::printf("prodos_volume_smoke: symlink write-through SKIPPED\n");
        return;
    }

    std::vector<std::uint8_t> img;
    assert(pom2::buildVolumeFromFolder(src.string(), "HOST", img).ok);
    const auto dr = pom2::decodeVolumeToFolder(img, dst.string());

    // Nothing reached the linked-to directory...
    assert(!fs::exists(outside / "loot.txt") &&
           "the decode wrote through a symlinked directory");
    assert(fs::is_empty(outside, ec));
    // ...and the guest's directory lands beside the link, suffixed (it used to fail every save).
    assert(dr.ok && dr.filesUnsaved == 0 && fs::is_symlink(dst / "LINK"));
    // A fresh destination has no source name map. ProDOS supplies the
    // uppercase stem and the file type supplies the lowercase extension.
    const auto sibling = dst / "LINK.1";
    assert(fs::is_directory(fs::symlink_status(sibling)));
    const auto file = sibling / "LOOT.txt";
    assert(fs::is_regular_file(fs::symlink_status(file)));
    {
        std::ifstream in(file, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(in)), {});
        assert(bytes == "loot");
    }
    // ...and the rest of the volume still decoded.
    assert(fs::exists(dst / "PLAIN.txt"));

    fs::remove_all(src, ec); fs::remove_all(outside, ec); fs::remove_all(dst, ec);
    std::printf("prodos_volume_smoke: symlinked dest refused OK\n");
}

// ── S6: no dotfiles ─────────────────────────────────────────────────────
// A guest could plant `.bashrc` / `.git` in the served folder; the scan then
// hid it, so the user never saw it. The name is refused as a host component;
// the entry itself is written under an escaped spelling
// (prodos_dot_names_test.cpp).
static void testLeadingDotNamesRefused()
{
    assert(!pom2::isHostSafeProDOSName(".bashrc"));
    assert(!pom2::isHostSafeProDOSName(".git"));
    assert(!pom2::isHostSafeProDOSName(".DS.Store"));
    assert(pom2::isHostSafeProDOSName("A.bashrc"));

    // The two predicates are not the same line, and the write-back leans on
    // the gap: a LEGAL ProDOS name the host refuses is lost user data (the
    // save fails and names it), while a name no ProDOS could hold is a
    // crafted or corrupt entry that is skipped quietly — failing on those
    // would let one hostile image jam every future save of the volume.
    assert(pom2::isProDOSLegalName("AUX") && !pom2::isHostSafeProDOSName("AUX"));
    assert(pom2::isProDOSLegalName(".git") && !pom2::isHostSafeProDOSName(".git"));
    assert(!pom2::isProDOSLegalName("../PWNED"));
    assert(!pom2::isProDOSLegalName(std::string("a\0b", 3)));
    assert(!pom2::isProDOSLegalName("0123456789ABCDEF"));
    std::printf("prodos_volume_smoke: leading-dot names refused OK\n");
}

// ── Type and aux type survive the write-back ────────────────────────────
//
// An extension names a TYPE and nothing else, and the decode used to compose
// one regardless: every aux_type came back as 0 and every type it had no
// extension for came back as BIN. Found by probing the round trip the
// CHANGELOG promises for the HGR Paint editor's `PIC#062000`: with nothing
// changed in the volume, ONE flush wrote a second file `PIC.bin` beside it
// (nothing on disk was called that), and the next mount served `PIC` +
// `PIC.1`. A guest `BSAVE X,A$2000` lost its load address the same way — the
// next `BLOAD X` landed at $0000 — and an AppleWorks document ($1A) became a
// BIN AppleWorks no longer listed.
//
// The decode now composes the CiderPress tag whenever the extension cannot
// carry the pair, and an entry whose metadata changed RENAMES the host file
// it came from instead of leaving it behind as a duplicate.
static void testTypeAndAuxSurviveTheWriteBack()
{
    const fs::path dir = makeTempDir("typeaux");
    writeFile(dir / "PIC#062000", std::vector<std::uint8_t>(300, 0xA1));
    writeFile(dir / "doc.bin",    std::vector<std::uint8_t>(300, 0xB2));
    writeFile(dir / "hello.bas",  std::vector<std::uint8_t>(40,  0xC3));

    auto countFiles = [&]() {
        std::error_code ec;
        int n = 0;
        for (const auto& e : fs::directory_iterator(dir, ec))
            if (e.is_regular_file(ec)) ++n;
        return n;
    };
    // (type, aux) of the entry called `name` in the volume directory, and a
    // setter for the same pair — the guest's `BSAVE` / type change.
    auto findEntry = [](std::vector<std::uint8_t>& img, const char* name)
        -> std::uint8_t* {
        for (int blk = 2; blk <= 5; ++blk)
            for (int e = 0; e < 13; ++e) {
                std::uint8_t* ent = img.data() + blk * kBlockBytes + 4 + e * 39;
                const int nl = ent[0] & 0x0F;
                if (nl == static_cast<int>(std::strlen(name)) &&
                    std::memcmp(ent + 1, name, nl) == 0)
                    return ent;
            }
        return nullptr;
    };

    // 1. Untouched volume: a flush must write NOTHING and add NOTHING.
    std::vector<std::uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);
    {
        std::uint8_t* bas = findEntry(img, "HELLO");
        assert(bas && bas[0x10] == 0xFC);
        assert(rd16(bas + 0x1F) == 0x0801 && "BASIC.SYSTEM's aux for BAS");
    }
    auto dr = pom2::decodeVolumeToFolder(img, dir.string());
    assert(dr.ok && dr.filesWritten == 0);
    assert(countFiles() == 3 && "an untouched tagged file must not be duplicated");
    assert(fs::exists(dir / "PIC#062000"));

    // 2. The guest re-tags PIC to $4000, turns DOC into an AppleWorks word
    //    processor file, and re-SAVEs HELLO (aux stays $0801).
    {
        std::uint8_t* pic = findEntry(img, "PIC");
        assert(pic);
        pic[0x1F] = 0x00; pic[0x20] = 0x40;
        std::uint8_t* doc = findEntry(img, "DOC");
        assert(doc);
        doc[0x10] = 0x1A;
    }
    dr = pom2::decodeVolumeToFolder(img, dir.string());
    assert(dr.ok);
    assert(countFiles() == 3 && "a metadata change renames, it does not duplicate");
    assert(fs::exists(dir / "PIC#064000") && !fs::exists(dir / "PIC#062000"));
    assert(fs::exists(dir / "DOC#1A0000") && !fs::exists(dir / "doc.bin"));
    assert(fs::exists(dir / "hello.bas") && "aux $0801 on a BAS is the plain case");

    // 3. The next mount sees what the guest wrote.
    std::vector<std::uint8_t> again;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", again).ok);
    {
        const std::uint8_t* pic = findEntry(again, "PIC");
        assert(pic && pic[0x10] == 0x06 && rd16(pic + 0x1F) == 0x4000);
        const std::uint8_t* doc = findEntry(again, "DOC");
        assert(doc && doc[0x10] == 0x1A);
    }

    // 4. And a guest-created BIN with a load address keeps it: no extension
    //    can carry aux $2000, so the tag does.
    {
        // Reuse HELLO's slot as a fresh BIN at $2000 — the name is what the
        // decode composes from, the bytes on disk are already there.
        std::uint8_t* h = findEntry(again, "HELLO");
        assert(h);
        h[0x10] = 0x06; h[0x1F] = 0x00; h[0x20] = 0x20;
    }
    dr = pom2::decodeVolumeToFolder(again, dir.string());
    assert(dr.ok);
    assert(fs::exists(dir / "HELLO#062000") && !fs::exists(dir / "hello.bas"));
    assert(countFiles() == 3);

    std::error_code ec;
    fs::remove_all(dir, ec);
    std::printf("prodos_volume_smoke: type + aux survive the write-back OK\n");
}

// ── Two host files that differ only by a known extension ─────────────────
//
// `hello.bas` + `hello.txt` both sanitise to `HELLO`; the second used to take
// a numeric suffix, `HELLO.1`. That is a name the write-back cannot undo: it
// reads as "a file called HELLO.1 with no extension", so no `.txt` is
// appended, a NEW host file `HELLO.1` lands beside `hello.txt`, and the next
// mount finds three files. One more per flush, for ever (the probe counted
// `HELLO.1`, `HELLO.2`, `HELLO.3` after three cycles). The second file keeps
// its extension in the volume instead — `HELLO.TXT` — which the decode's
// case-folded lookup lands back on `hello.txt`.
static void testKnownExtensionSiblingsDoNotAccrete()
{
    const fs::path dir = makeTempDir("extsiblings");
    writeFile(dir / "hello.bas", {'b', 'a', 's'});
    writeFile(dir / "hello.txt", {'t', 'x', 't'});

    for (int cycle = 0; cycle < 3; ++cycle) {
        std::vector<std::uint8_t> img;
        const auto br = pom2::buildVolumeFromFolder(dir.string(), "HOST", img);
        assert(br.ok && br.filesIncluded == 2);
        const auto dr = pom2::decodeVolumeToFolder(img, dir.string());
        assert(dr.ok && dr.filesWritten == 0 && "nothing changed: nothing written");
        std::error_code ec;
        int files = 0;
        for (const auto& e : fs::directory_iterator(dir, ec))
            if (e.is_regular_file(ec)) ++files;
        assert(files == 2 && "a flush must not add a file per cycle");
    }
    assert(fs::exists(dir / "hello.bas") && fs::exists(dir / "hello.txt"));

    std::error_code ec;
    fs::remove_all(dir, ec);
    std::printf("prodos_volume_smoke: known-extension siblings do not accrete OK\n");
}

// ── The write-back carries the host file's mode ──────────────────────────
//
// `writeFileAtomic` writes a sibling temp file and renames it over the
// original, so the original's permission bits were replaced by the umask
// default on every flush: an executable script kept its bytes and lost its
// `x`, a 0600 note became 0644. The other two members of the atomic-write
// family (`DiskImage`, `Block512Backing`) carried the mode; this was the one
// TODO.md listed as the family's last divergence.
static void testWriteBackCarriesFileMode()
{
#ifndef _WIN32
    const fs::path dir = makeTempDir("mode");
    writeFile(dir / "run.sh", {'#', '!', '\n'});
    std::error_code ec;
    fs::permissions(dir / "run.sh",
                    fs::perms::owner_all | fs::perms::group_read |
                        fs::perms::group_exec | fs::perms::others_exec,
                    fs::perm_options::replace, ec);
    assert(!ec);
    const auto before = fs::status(dir / "run.sh", ec).permissions();

    std::vector<std::uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);
    // The guest edits RUN.SH (a dotted name keeps its suffix: `RUN.SH`).
    bool mutated = false;
    for (int blk = 2; blk <= 5 && !mutated; ++blk)
        for (int e = 0; e < 13; ++e) {
            const std::uint8_t* ent = img.data() + blk * kBlockBytes + 4 + e * 39;
            if ((ent[0] & 0x0F) != 6 || std::memcmp(ent + 1, "RUN.SH", 6) != 0)
                continue;
            img[rd16(ent + 0x11) * kBlockBytes] = '%';
            mutated = true;
            break;
        }
    assert(mutated);
    const auto dr = pom2::decodeVolumeToFolder(img, dir.string());
    assert(dr.ok && dr.filesWritten == 1);
    const auto after = fs::status(dir / "run.sh", ec).permissions();
    assert(after == before && "write-back must keep the original's mode");
    fs::remove_all(dir, ec);
    std::printf("prodos_volume_smoke: write-back carries the file mode OK\n");
#else
    std::printf("prodos_volume_smoke: file mode case skipped on Windows\n");
#endif
}

// ── A lossy host name still finds its own file on the way back ───────────
//
// `README!` sanitises to `README.`, `Hello World.txt` to `HELLO.WORLD`, and a
// third `Foo*.bin` gets a numeric suffix: none of these host names can be
// recomposed from the ProDOS name. The decode used to compose one anyway and,
// finding no such file, write a NEW one beside the source — `README.1`,
// `HELLOWORLD.txt`, `FOO..1` — which the next mount served as an extra entry.
// One more per flush. The decode now replays the build's naming pass over the
// folder (`nameHostDir`) and writes each entry into the file it came from.
static void testLossyHostNamesRoundTripInPlace()
{
    const fs::path dir = makeTempDir("lossy");
    writeFile(dir / "README",          {'A'});
    writeFile(dir / "README!",         {'B'});
    writeFile(dir / "Hello World.txt", {'C'});
    writeFile(dir / "Foo!.bin",        {'D'});
    writeFile(dir / "Foo?.bin",        {'E'});
    writeFile(dir / "Foo#.bin",        {'F'});

    auto countFiles = [&]() {
        std::error_code ec;
        int n = 0;
        for (const auto& e : fs::directory_iterator(dir, ec))
            if (e.is_regular_file(ec)) ++n;
        return n;
    };
    for (int cycle = 0; cycle < 3; ++cycle) {
        std::vector<std::uint8_t> img;
        const auto br = pom2::buildVolumeFromFolder(dir.string(), "HOST", img);
        assert(br.ok && br.filesIncluded == 6);
        const auto dr = pom2::decodeVolumeToFolder(img, dir.string());
        assert(dr.ok && dr.filesWritten == 0 && "nothing changed: nothing written");
        assert(countFiles() == 6 && "a flush must not add a file per cycle");
    }

    // A guest edit lands IN the lossy-named source, not in a new file.
    std::vector<std::uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);
    for (int blk = 2; blk <= 5; ++blk)
        for (int e = 0; e < 13; ++e) {
            std::uint8_t* ent = img.data() + blk * kBlockBytes + 4 + e * 39;
            const int nl = ent[0] & 0x0F;
            if (nl == 11 && std::memcmp(ent + 1, "HELLO.WORLD", 11) == 0)
                img[rd16(ent + 0x11) * kBlockBytes] = 'c';
            if (nl == 7 && std::memcmp(ent + 1, "README.", 7) == 0)
                img[rd16(ent + 0x11) * kBlockBytes] = 'b';
        }
    const auto dr = pom2::decodeVolumeToFolder(img, dir.string());
    assert(dr.ok && dr.filesWritten == 2);
    assert(countFiles() == 6);
    auto readOne = [&](const char* leaf) {
        std::ifstream in(dir / leaf, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
    };
    assert(readOne("Hello World.txt") == "c");
    assert(readOne("README!") == "b");
    assert(readOne("README") == "A");

    std::error_code ec;
    fs::remove_all(dir, ec);
    std::printf("prodos_volume_smoke: lossy host names round-trip in place OK\n");
}

static void testTreeFilesBuildAndRoundTrip()
{
    for (const size_t size : {size_t{131072}, size_t{131073}, size_t{262157}, size_t{0xFFFFFF}}) {
        const fs::path source = makeTempDir("tree_build");
        const fs::path destination = makeTempDir("tree_build_roundtrip");
        std::vector<uint8_t> data(size);
        for (size_t i = 0; i < size; ++i) data[i] = static_cast<uint8_t>(i * 17 + i / 512);
        writeFile(source / "large.bin", data);
        std::vector<uint8_t> image;
        const auto built = pom2::buildVolumeFromFolder(source.string(), "HOST", image);
        assert(built.ok && built.filesIncluded == 1 && built.filesSkipped == 0);
        const uint8_t* entry = image.data() + 2 * 512 + 4 + 39;
        assert((entry[0] >> 4) == (size <= 131072 ? 2 : 3));
        assert(rd24(entry + 0x15) == size);
        // Allocated blocks: the first chunk always, every other only if it
        // holds a non-zero byte (sparse, TN ProDOS #30) — this pattern's
        // 131073-byte case ends on a single $00 byte, which needs no block.
        const size_t chunks = (size + 511) / 512;
        size_t blocks = 0, groups = 0;
        for (size_t g = 0; g * 256 < chunks; ++g) {
            bool any = false;
            for (size_t c = g * 256; c < std::min(chunks, g * 256 + 256); ++c) {
                bool used = (c == 0);
                for (size_t k = c * 512; !used && k < std::min(size, c * 512 + 512); ++k)
                    used = data[k] != 0;
                if (used) { ++blocks; any = true; }
            }
            if (any) ++groups;
        }
        assert(rd16(entry + 0x13) == blocks + (size <= 131072 ? 1 : 1 + groups));
        const auto decoded = pom2::decodeVolumeToFolder(image, destination.string());
        assert(decoded.ok && decoded.filesWritten == 1 && decoded.filesUnsaved == 0);
        std::ifstream input(destination / "LARGE.bin", std::ios::binary);
        const std::vector<uint8_t> actual((std::istreambuf_iterator<char>(input)), {});
        assert(actual == data);
        std::error_code ec;
        fs::remove_all(source, ec);
        fs::remove_all(destination, ec);
    }
    // A file at exactly 16 MiB cannot be represented by the 24-bit EOF.
    const fs::path source = makeTempDir("tree_too_big");
    { std::ofstream file(source / "oversize.bin", std::ios::binary);
      file.seekp(0xFFFFFF); file.put('x'); }
    std::vector<uint8_t> image;
    const auto built = pom2::buildVolumeFromFolder(source.string(), "HOST", image);
    assert(built.ok && built.filesIncluded == 0 && built.filesSkipped == 1);
    std::error_code ec;
    fs::remove_all(source, ec);
}

static void testFolderTextModeAndMetadata()
{
    const fs::path source = makeTempDir("txt_mode");
    const fs::path output = makeTempDir("txt_mode_out");
    writeFile(source / "NOTES.txt", {'a','\n','b','\r','\n','c','\r'});
    writeFile(source / "RAW.bin", {'a','\n','b'});
    std::vector<std::uint8_t> image;
    assert(pom2::buildVolumeFromFolder(source.string(), "HOST", image, true).ok);
    auto entry = [&](const char* name) -> const std::uint8_t* {
        const size_t len = std::strlen(name);
        for (int block = 2; block <= 5; ++block)
            for (int slot = 0; slot < 13; ++slot) {
                const auto* e = image.data() + block * 512 + 4 + slot * 39;
                if ((e[0] & 15) == len && std::memcmp(e + 1, name, len) == 0)
                    return e;
            }
        return nullptr;
    };
    const auto* txt = entry("NOTES");
    const auto* raw = entry("RAW");
    assert(txt && raw && txt[0x10] == 0x04 && raw[0x10] == 0x06);
    assert(rd24(txt + 0x15) == 6);
    const auto* txtData = image.data() + rd16(txt + 0x11) * 512;
    const auto* rawData = image.data() + rd16(raw + 0x11) * 512;
    assert(std::memcmp(txtData, "a\rb\rc\r", 6) == 0);
    assert(std::memcmp(rawData, "a\nb", 3) == 0);
    assert(rd16(txt + 0x18) != 0 && rd16(txt + 0x21) != 0);
    const auto decoded = pom2::decodeVolumeToFolder(
        image, output.string(), nullptr, nullptr, true);
    assert(decoded.ok && slurp(output / "NOTES.txt") == "a\nb\nc\n");
    assert(slurp(output / "RAW.bin") == "a\nb");

    std::vector<std::uint8_t> untouched;
    assert(pom2::buildVolumeFromFolder(source.string(), "HOST", untouched).ok);
    assert(untouched[rd16(txt + 0x11) * 512 + 1] == '\n');

#ifndef _WIN32
    std::error_code permEc;
    fs::permissions(source / "RAW.bin", fs::perms::owner_read,
                    fs::perm_options::replace, permEc);
    assert(!permEc);
    assert(pom2::buildVolumeFromFolder(source.string(), "HOST", image, true).ok);
    assert(entry("RAW")[0x1E] == 0x01);
#endif
    std::error_code ec;
    fs::remove_all(source, ec);
    fs::remove_all(output, ec);
}

static void testHostConflictKeepsBothCopies()
{
    const fs::path source = makeTempDir("conflict_both");
    writeFile(source / "NOTES.txt", {'o','l','d','!'});
    std::vector<std::uint8_t> image;
    assert(pom2::buildVolumeFromFolder(source.string(), "HOST", image).ok);
    const auto* e = image.data() + 2 * 512 + 4 + 39;
    assert(std::memcmp(e + 1, "NOTES", 5) == 0);
    std::memcpy(image.data() + rd16(e + 0x11) * 512, "guest", 5);
    auto* editable = image.data() + 2 * 512 + 4 + 39;
    editable[0x15] = 5;
    writeFile(source / "NOTES.txt", {'h','o','s','t','!'});
    const auto mountStamp = fs::last_write_time(source / "NOTES.txt") -
                            std::chrono::hours(24);
    std::set<std::string> sticky;
    const auto result = pom2::decodeVolumeToFolder(
        image, source.string(), &mountStamp, &sticky);
    assert(result.ok && result.filesConflicted == 1);
    assert(slurp(source / "NOTES.txt") == "host!");
    assert(slurp(source / ".pom2-conflicts" / "NOTES.txt") == "guest");
    const auto repeated = pom2::decodeVolumeToFolder(
        image, source.string(), &mountStamp, &sticky);
    assert(repeated.ok && repeated.filesConflicted == 1);
    assert(!fs::exists(source / ".pom2-conflicts" / "NOTES.txt.1"));
    std::memcpy(image.data() + rd16(e + 0x11) * 512, "newer", 5);
    const auto changed = pom2::decodeVolumeToFolder(
        image, source.string(), &mountStamp, &sticky);
    assert(changed.ok && changed.filesConflicted == 1);
    assert(slurp(source / ".pom2-conflicts" / "NOTES.txt") == "guest");
    assert(slurp(source / ".pom2-conflicts" / "NOTES.txt.1") == "newer");
    std::vector<std::uint8_t> next;
    const auto built = pom2::buildVolumeFromFolder(source.string(), "HOST", next);
    assert(built.ok && built.filesIncluded == 1);
    std::error_code ec;
    fs::remove_all(source, ec);
}

static void testConcurrentConflictCopiesNeverReplaceEachOther()
{
    const fs::path source = makeTempDir("conflict_concurrent");
    writeFile(source / "NOTES.txt", {'o','l','d','!'});
    std::vector<std::uint8_t> first;
    assert(pom2::buildVolumeFromFolder(source.string(), "HOST", first).ok);
    const auto* entry = first.data() + 2 * 512 + 4 + 39;
    const std::size_t payload = rd16(entry + 0x11) * 512;
    first[2 * 512 + 4 + 39 + 0x15] = 5;
    auto second = first;
    std::memcpy(first.data() + payload, "apple", 5);
    std::memcpy(second.data() + payload, "cider", 5);
    writeFile(source / "NOTES.txt", {'h','o','s','t','!'});
    const auto mountStamp = fs::last_write_time(source / "NOTES.txt") -
                            std::chrono::hours(24);
    pom2::ProDOSDecodeResult a, b;
    std::thread writerA([&] {
        a = pom2::decodeVolumeToFolder(first, source.string(), &mountStamp);
    });
    std::thread writerB([&] {
        b = pom2::decodeVolumeToFolder(second, source.string(), &mountStamp);
    });
    writerA.join();
    writerB.join();
    assert(a.ok && b.ok && a.filesConflicted == 1 && b.filesConflicted == 1);
    assert(slurp(source / "NOTES.txt") == "host!");
    std::set<std::string> copies;
    for (const auto& file : fs::directory_iterator(source / ".pom2-conflicts"))
        copies.insert(slurp(file.path()));
    assert((copies == std::set<std::string>{"apple", "cider"}));
    std::error_code ec;
    fs::remove_all(source, ec);
}

// TN ProDOS #30, "Sparse Files". A file's all-zero 512-byte chunks need no
// block (index entry 0 reads back as zeros) — except the first, which
// ProDOS 8 always allocates. The build side used to allocate every chunk,
// so a mostly-empty host file cost its full size on the volume.
static void testSparseFiles()
{
    auto firstEntry = [](const std::vector<std::uint8_t>& img) {
        return img.data() + 2 * kBlockBytes + 4 + 39;     // entry 0 of block 2
    };

    // Sapling: chunks 1-8 empty, data in chunk 0 and chunk 9.
    {
        fs::path dir = makeTempDir("sparse_sapling");
        std::vector<std::uint8_t> bin(5000, 0);
        bin[0] = 0x11; bin[4999] = 0x99;
        writeFile(dir / "holes.bin", bin);
        std::vector<std::uint8_t> img;
        auto br = pom2::buildVolumeFromFolder(dir.string(), "HOST", img);
        assert(br.ok && br.filesIncluded == 1);
        const std::uint8_t* e = firstEntry(img);
        assert((e[0] >> 4) == 0x2);
        assert(rd16(e + 0x13) == 3 && "1 index + chunk 0 + chunk 9");
        assert(rd24(e + 0x15) == 5000);
        fs::path dst = makeTempDir("sparse_sapling_out");
        auto dr = pom2::decodeVolumeToFolder(img, dst.string());
        assert(dr.ok);
        std::ifstream in(dst / "HOLES.bin", std::ios::binary);
        std::vector<std::uint8_t> back((std::istreambuf_iterator<char>(in)), {});
        assert(back == bin && "holes read back as zeros");
        fs::remove_all(dir); fs::remove_all(dst);
    }

    // The volume's boot file has no holes: the boot blocks walk its index
    // themselves and do not read an entry of 0 as zeros. Only the root's: a
    // PRODOS in a folder boots nothing, and any other name stays sparse.
    {
        fs::path dir = makeTempDir("sparse_boot");
        std::vector<std::uint8_t> bin(5000, 0);
        bin[0] = 0x11; bin[4999] = 0x99;
        writeFile(dir / "PRODOS", bin);
        fs::create_directories(dir / "SUB");
        writeFile(dir / "SUB" / "PRODOS", bin);
        std::vector<std::uint8_t> img;
        auto br = pom2::buildVolumeFromFolder(dir.string(), "HOST", img);
        assert(br.ok && br.filesIncluded == 2);
        const auto usedOf = [&img](std::size_t block, const char* name) -> unsigned {
            for (std::size_t slot = 0; slot < 13; ++slot) {
                const std::uint8_t* e = img.data() + block * kBlockBytes + 4 + slot * 39;
                if ((e[0] & 0x0F) == std::strlen(name) && (e[0] >> 4) != 0
                    && std::memcmp(e + 1, name, std::strlen(name)) == 0)
                    return rd16(e + 0x13);
            }
            assert(false && "entry not found");
            return 0;
        };
        assert(usedOf(2, "PRODOS") == 11 && "1 index + all 10 chunks");
        const std::uint16_t subKey = [&img] {
            for (std::size_t slot = 0; slot < 13; ++slot) {
                const std::uint8_t* e = img.data() + 2 * kBlockBytes + 4 + slot * 39;
                if ((e[0] >> 4) == 0xD) return rd16(e + 0x11);
            }
            assert(false && "subdirectory not found");
            return std::uint16_t{0};
        }();
        assert(usedOf(subKey, "PRODOS") == 3 && "1 index + chunk 0 + chunk 9");
        fs::remove_all(dir);
    }

    // The note's own example: BSAVE SPARSE.FILE,A$300,L$1,B$FFFFFF — 16 MB
    // of EOF, "only takes 5 blocks on a ProDOS disk": a master index, two
    // index blocks, two data blocks (the first, always allocated, and the
    // one holding the byte).
    {
        fs::path dir = makeTempDir("sparse_tree");
        std::vector<std::uint8_t> big(0xFFFFFF, 0);
        big.back() = 0x42;
        writeFile(dir / "sparse.bin", big);
        std::vector<std::uint8_t> img;
        auto br = pom2::buildVolumeFromFolder(dir.string(), "HOST", img);
        assert(br.ok && br.filesIncluded == 1);
        const std::uint8_t* e = firstEntry(img);
        assert((e[0] >> 4) == 0x3);
        assert(rd16(e + 0x13) == 5 && "TN ProDOS #30: five blocks");
        assert(br.totalBlocks < 200 && "the volume is not 16 MB");
        fs::path dst = makeTempDir("sparse_tree_out");
        auto dr = pom2::decodeVolumeToFolder(img, dst.string());
        assert(dr.ok);
        std::ifstream in(dst / "SPARSE.bin", std::ios::binary);
        std::vector<std::uint8_t> back((std::istreambuf_iterator<char>(in)), {});
        assert(back == big);
        fs::remove_all(dir); fs::remove_all(dst);
    }

    // A seedling with EOF past 512 (ProDOS 8 ≤ 1.9 after SET_EOF, TN ProDOS
    // #30 "One more thing"): the rest reads as zeros, it is not cut to 512.
    {
        fs::path dir = makeTempDir("sparse_seedling");
        std::vector<std::uint8_t> small(300, 0x5A);
        writeFile(dir / "seed.bin", small);
        std::vector<std::uint8_t> img;
        assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);
        std::uint8_t* e = img.data() + 2 * kBlockBytes + 4 + 39;
        assert((e[0] >> 4) == 0x1);
        e[0x15] = 1000 & 0xFF; e[0x16] = 1000 >> 8; e[0x17] = 0;   // EOF = 1000
        fs::path dst = makeTempDir("sparse_seedling_out");
        auto dr = pom2::decodeVolumeToFolder(img, dst.string());
        assert(dr.ok);
        std::ifstream in(dst / "SEED.bin", std::ios::binary);
        std::vector<std::uint8_t> back((std::istreambuf_iterator<char>(in)), {});
        assert(back.size() == 1000);
        for (std::size_t i = 0; i < 300; ++i) assert(back[i] == 0x5A);
        for (std::size_t i = 512; i < 1000; ++i) assert(back[i] == 0);
        fs::remove_all(dir); fs::remove_all(dst);
    }
    std::printf("  sparse files (TN ProDOS #30): OK\n");
}

// Bug hunt 2026-10-23, five ways a write-back lost or duplicated files.
static void testWriteBackRoundTripsHostStructure()
{
    std::error_code ec;
    auto regularFiles = [](const fs::path& d) {
        std::error_code e; int n = 0;
        for (const auto& x : fs::directory_iterator(d, e)) if (x.is_regular_file(e)) ++n;
        return n;
    };

    // 1. A subfolder the build renamed goes back into ITSELF. `My Stuff` is
    //    served as MY.STUFF; the decode created MY.STUFF/ beside it with a
    //    copy of the subtree, one more folder per cycle.
    {
        const fs::path dir = makeTempDir("wb_subdir");
        fs::create_directories(dir / "My Stuff");
        writeFile(dir / "My Stuff" / "a.txt", {'a'});
        for (int cycle = 0; cycle < 2; ++cycle) {
            std::vector<std::uint8_t> img;
            assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);
            const auto dr = pom2::decodeVolumeToFolder(img, dir.string());
            assert(dr.ok);
        }
        int dirs = 0;
        for (const auto& x : fs::directory_iterator(dir, ec)) if (x.is_directory(ec)) ++dirs;
        assert(dirs == 1 && !fs::exists(dir / "MY.STUFF") &&
               "a sanitised subfolder came back as a second folder");
        fs::remove_all(dir, ec);
    }

    // 2. A guest directory that cannot be created FAILS the save: a host
    //    FILE of that name (guest deletes are not mirrored) swallowed it
    //    and everything in it, reported as success.
    {
        const fs::path src = makeTempDir("wb_dirfail_src");
        fs::create_directories(src / "NOTES");
        writeFile(src / "NOTES" / "n.txt", {'n'});
        std::vector<std::uint8_t> img;
        assert(pom2::buildVolumeFromFolder(src.string(), "HOST", img).ok);
        const fs::path dst = makeTempDir("wb_dirfail_dst");
        writeFile(dst / "NOTES", {'x'});
        const auto dr = pom2::decodeVolumeToFolder(img, dst.string());
        assert(!dr.ok && dr.filesUnsaved >= 1 && "a lost directory reported success");
        fs::remove_all(src, ec); fs::remove_all(dst, ec);
    }

    // 3. Two NEW guest files whose host names differ only in case stay two
    //    files. `HELLO` (TXT) and `HELLO.TXT` (TXT): on macOS / Windows the
    //    second write landed on the first.
    {
        const fs::path src = makeTempDir("wb_case_src");
        writeFile(src / "hello.txt", {'1'});
        writeFile(src / "other.txt", {'2'});
        std::vector<std::uint8_t> img;
        assert(pom2::buildVolumeFromFolder(src.string(), "HOST", img).ok);
        bool renamed = false;
        for (int e = 0; e < 12 && !renamed; ++e) {
            std::uint8_t* ent = img.data() + 2 * kBlockBytes + 4 + 39 + e * 39;
            if ((ent[0] & 0x0F) == 5 && std::memcmp(ent + 1, "OTHER", 5) == 0) {
                ent[0] = static_cast<std::uint8_t>((ent[0] & 0xF0) | 9);
                std::memcpy(ent + 1, "HELLO.TXT", 9);
                renamed = true;
            }
        }
        assert(renamed);
        const fs::path dst = makeTempDir("wb_case_dst");
        const auto dr = pom2::decodeVolumeToFolder(img, dst.string());
        assert(dr.ok);
        assert(regularFiles(dst) == 2 && "two guest files became one host file");
        fs::remove_all(src, ec); fs::remove_all(dst, ec);
    }

    // 4. Sparse files the guest saved do not make the folder unmountable:
    //    two `BSAVE ...,B$FFFFFE` cost ~10 blocks on the volume and 32 MB on
    //    the host, and the build gated on the 32 MB.
    {
        const fs::path dir = makeTempDir("wb_sparse");
        std::vector<std::uint8_t> big(0xFFFFFF, 0);
        big.back() = 0x42;
        writeFile(dir / "a.bin", big);
        writeFile(dir / "b.bin", big);
        std::vector<std::uint8_t> img;
        const auto br = pom2::buildVolumeFromFolder(dir.string(), "HOST", img);
        assert(br.ok && br.filesIncluded == 2 && "sparse files made the folder unmountable");
        fs::remove_all(dir, ec);
    }

    // 5. A symlinked file inside the folder is served; left unchanged it is
    //    no save at all. Refused on every flush, it failed them all.
    {
        const fs::path dir = makeTempDir("wb_link");
        writeFile(dir / "real.bin", {'r'});
        fs::create_symlink("real.bin", dir / "link.bin", ec);
        if (!ec) {
            std::vector<std::uint8_t> img;
            const auto br = pom2::buildVolumeFromFolder(dir.string(), "HOST", img);
            assert(br.ok && br.filesIncluded == 2);
            const auto dr = pom2::decodeVolumeToFolder(img, dir.string());
            assert(dr.ok && "an untouched symlinked file failed the save");
            assert(fs::is_symlink(dir / "link.bin"));
        }
        fs::remove_all(dir, ec);
    }
    // 6. Text exchange keeps the host file's own line endings: a CRLF (or
    //    old-Mac CR) file the guest never touched was rewritten as LF on the
    //    first flush; an edited one keeps its convention.
    {
        const fs::path dir = makeTempDir("wb_crlf");
        writeFile(dir / "dos.txt", {'a', '\r', '\n', 'b', '\r', '\n'});
        writeFile(dir / "mac.txt", {'c', '\r', 'd', '\r'});
        std::vector<std::uint8_t> img;
        assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img, true).ok);
        const auto dr = pom2::decodeVolumeToFolder(img, dir.string(), nullptr, nullptr, true);
        assert(dr.ok && dr.filesWritten == 0 && "an untouched text file was rewritten");
        for (int blk = 2; blk <= 5; ++blk)
            for (int e = 0; e < 13; ++e) {
                const std::uint8_t* ent = img.data() + blk * kBlockBytes + 4 + e * 39;
                if ((ent[0] & 0x0F) == 3 && std::memcmp(ent + 1, "DOS", 3) == 0)
                    img[rd16(ent + 0x11) * kBlockBytes] = 'A';   // the guest edits
            }
        const auto dr2 = pom2::decodeVolumeToFolder(img, dir.string(), nullptr, nullptr, true);
        assert(dr2.ok && dr2.filesWritten == 1);
        std::ifstream in(dir / "dos.txt", std::ios::binary);
        const std::string back((std::istreambuf_iterator<char>(in)), {});
        assert(back == "A\r\nb\r\n" && "an edited CRLF file lost its line endings");
        fs::remove_all(dir, ec);
    }

    // 7. A subfolder past ~3300 entries is written back whole. The decode
    //    followed 256 directory blocks and silently dropped the rest.
    {
        const fs::path dir = makeTempDir("wb_bigdir");
        fs::create_directories(dir / "BIG");
        constexpr int kFiles = 3400;
        char nm[32];
        for (int i = 0; i < kFiles; ++i) {
            std::snprintf(nm, sizeof nm, "F%04d.bin", i);
            writeFile(dir / "BIG" / nm, {static_cast<std::uint8_t>(i & 0x7F)});
        }
        std::vector<std::uint8_t> img;
        const auto br = pom2::buildVolumeFromFolder(dir.string(), "HOST", img);
        assert(br.ok && br.filesIncluded == kFiles);
        // The guest edits the LAST file of the chain.
        const std::uint8_t want[] = {0x15, 'F', '3', '3', '9', '9'};   // seedling, len 5
        bool edited = false;
        for (std::size_t off = 0; off + 39 <= img.size() && !edited; ++off) {
            if (std::memcmp(img.data() + off, want, sizeof want) != 0) continue;
            img[rd16(img.data() + off + 0x11) * kBlockBytes] = 0x7F;
            edited = true;
        }
        assert(edited);
        const auto dr = pom2::decodeVolumeToFolder(img, dir.string());
        assert(dr.ok);
        std::ifstream in(dir / "BIG" / "F3399.bin", std::ios::binary);
        assert(in.get() == 0x7F && "an edit past the 256th directory block was lost");
        fs::remove_all(dir, ec);
    }
    std::printf("prodos_volume_smoke: write-back keeps the host structure OK\n");
}

// ── STORAGE-014 #1: the write-back follows the names the folder was SERVED
//    under (takeFolderNameMap), not a replay of the folder at eject. Two host
//    names colliding on HELLO.WORLD: delete the first on the host while
//    mounted, and the replay gave its ProDOS name — and its bytes — to the
//    survivor. And a file deleted on the host came back on every eject.
static void testMountNamesSurviveHostDeletes()
{
    const fs::path dir = makeTempDir("mountnames");
    writeFile(dir / "Hello World.txt", {'A'});
    writeFile(dir / "hello-world.txt", {'B'});
    writeFile(dir / "gone.txt",        {'G'});
    writeFile(dir / "edited.txt",      {'E'});
    std::vector<std::uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);
    const auto names = pom2::takeFolderNameMap(dir.string());
    assert(names && "the build records what it served");
    assert(!pom2::takeFolderNameMap(dir.string()) && "taken once");

    // The guest edits EDITED; the host deletes three files meanwhile.
    for (int blk = 2; blk <= 5; ++blk)
        for (int e = 0; e < 13; ++e) {
            std::uint8_t* ent = img.data() + blk * kBlockBytes + 4 + e * 39;
            if ((ent[0] & 0x0F) == 6 && std::memcmp(ent + 1, "EDITED", 6) == 0)
                img[rd16(ent + 0x11) * kBlockBytes] = 'e';
        }
    fs::remove(dir / "Hello World.txt");
    fs::remove(dir / "gone.txt");
    fs::remove(dir / "edited.txt");

    const auto dr = pom2::decodeVolumeToFolder(img, dir.string(), nullptr, nullptr,
                                               false, names.get());
    assert(dr.ok);
    auto readOne = [&](const char* leaf) {
        std::ifstream in(dir / leaf, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
    };
    assert(readOne("hello-world.txt") == "B" && "the survivor kept its own bytes");
    assert(!fs::exists(dir / "Hello World.txt") && "an untouched deleted file stays deleted");
    assert(!fs::exists(dir / "gone.txt"));
    assert(readOne("edited.txt") == "e" && "a deleted file the guest changed is written back");

    std::error_code ec;
    fs::remove_all(dir, ec);
    std::printf("prodos_volume_smoke: mount-time names survive host deletes OK\n");
}

// A guest LOCK / UNLOCK reaches the host file's read-only bit.
//
// The build has always read the bit INBOUND (a read-only host file is served
// with access $01). Outbound, the write-back took the entry's file_type and
// aux and never its access byte (+$1E), so `LOCK HELLO` was dropped at every
// flush; and since `writeFileAtomic` carries the original's mode onto the
// replacement, `UNLOCK` could not take effect either. Fixed 2026-11-01, after
// the sbabcoc Host File Transfer Card's `,attr` field pointed at the gap.
//
// The sharp part: a LOCK writes no file data at all, so the bit has to be
// applied on the path where the write-back decides the bytes are unchanged.
static void testLockFollowsTheHostReadOnlyBit()
{
    const fs::path dir = makeTempDir("accessbit");
    writeFile(dir / "NOTES.txt", {'o', 'n', 'e'});

    auto findEntry = [](std::vector<std::uint8_t>& img, const char* name)
        -> std::uint8_t* {
        for (int blk = 2; blk <= 5; ++blk)
            for (int e = 0; e < 13; ++e) {
                std::uint8_t* ent = img.data() + blk * kBlockBytes + 4 + e * 39;
                const int nl = ent[0] & 0x0F;
                if (nl == static_cast<int>(std::strlen(name)) &&
                    std::memcmp(ent + 1, name, nl) == 0)
                    return ent;
            }
        return nullptr;
    };
    constexpr fs::perms kWriteBits = fs::perms::owner_write |
                                     fs::perms::group_write |
                                     fs::perms::others_write;
    auto hostIsReadOnly = [&](const fs::path& f) {
        return (fs::status(f).permissions() & kWriteBits) == fs::perms::none;
    };

    // A writable host file is served unlocked: W set.
    std::vector<std::uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);
    std::uint8_t* ent = findEntry(img, "NOTES");
    assert(ent && "NOTES must be in the volume directory");
    assert((ent[0x1E] & 0x02) != 0 && "a writable host file is served unlocked");
    assert(!hostIsReadOnly(dir / "NOTES.txt"));

    // The guest locks it: ProDOS clears W (and D, RN) — access $01.
    ent[0x1E] = 0x01;
    auto r = pom2::decodeVolumeToFolder(img, dir.string(), nullptr);
    assert(r.ok);
    // Nothing was written: the bytes are the same ones the host already has.
    // The lock still has to land, which is the whole point.
    assert(r.filesWritten == 0 && "a LOCK changes no file data");
    assert(hostIsReadOnly(dir / "NOTES.txt") &&
           "a guest LOCK must reach the host read-only bit");
    assert(slurp(dir / "NOTES.txt") == "one" && "the bytes are untouched");

    // And the inbound half still agrees, so the state survives a remount.
    std::vector<std::uint8_t> again;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", again).ok);
    std::uint8_t* ent2 = findEntry(again, "NOTES");
    assert(ent2 && (ent2[0x1E] & 0x02) == 0 &&
           "a read-only host file must come back locked");

    // The guest unlocks it: $E3, what ProDOS writes for a normal file.
    ent2[0x1E] = 0xE3;
    auto r2 = pom2::decodeVolumeToFolder(again, dir.string(), nullptr);
    assert(r2.ok);
    assert(!hostIsReadOnly(dir / "NOTES.txt") &&
           "a guest UNLOCK must clear the host read-only bit");
    // The read bits are untouched — only write moved.
    assert((fs::status(dir / "NOTES.txt").permissions() &
            fs::perms::owner_read) != fs::perms::none);

    // Idempotent: a flush with the bits already in agreement changes nothing.
    const auto before = fs::status(dir / "NOTES.txt").permissions();
    assert(pom2::decodeVolumeToFolder(again, dir.string(), nullptr).ok);
    assert(fs::status(dir / "NOTES.txt").permissions() == before);

    std::error_code ec;
    fs::permissions(dir / "NOTES.txt", kWriteBits, fs::perm_options::add, ec);
    fs::remove_all(dir, ec);
    std::printf("prodos_volume_smoke: LOCK follows the host read-only bit OK\n");
}

// Bug hunt 2026-11-07. Three ways the write-back overruled a host it should
// have left alone, each needing the mount's name map to be seen.
static std::uint8_t* findRootEntry(std::vector<std::uint8_t>& img, const char* name)
{
    for (int blk = 2; blk <= 5; ++blk)
        for (int e = 0; e < 13; ++e) {
            std::uint8_t* ent = img.data() + blk * kBlockBytes + 4 + e * 39;
            const int nl = ent[0] & 0x0F;
            if ((ent[0] >> 4) != 0 && (ent[0] >> 4) < 4 &&
                nl == static_cast<int>(std::strlen(name)) && std::memcmp(ent + 1, name, nl) == 0)
                return ent;
        }
    return nullptr;
}

static void testUntouchedFilesKeepTheHostCopy()
{
    // 1. A host file replaced with an OLDER mtime (`cp -p`, a restore) and
    //    never touched by the guest: the stale mount-time copy overwrote it.
    const fs::path dir = makeTempDir("untouched");
    writeFile(dir / "NOTES.txt", {'o', 'l', 'd'});
    writeFile(dir / "OTHER.txt", {'a', 'b', 'c'});
    writeFile(dir / "DOC.txt",   {'d', 'o', 'c'});
    std::vector<std::uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);
    const auto names = pom2::takeFolderNameMap(dir.string());
    assert(names);
    std::uint8_t* other = findRootEntry(img, "OTHER");
    assert(other);
    img[rd16(other + 0x11) * kBlockBytes] = 'X';        // the guest writes OTHER
    std::uint8_t* doc = findRootEntry(img, "DOC");
    assert(doc && doc[0x10] == 0x04);
    doc[0x10] = 0x06;                                    // ... and retypes DOC, bytes unchanged
    writeFile(dir / "NOTES.txt", {'n', 'e', 'w'});
    writeFile(dir / "DOC.txt",   {'D', 'O', 'C'});
    const auto stamp = fs::last_write_time(dir / "NOTES.txt") + std::chrono::hours(24);
    std::set<std::string> sticky;
    auto r = pom2::decodeVolumeToFolder(img, dir.string(), &stamp, &sticky, false, names.get());
    assert(r.ok);
    assert(slurp(dir / "NOTES.txt") == "new" && "a host copy older than the stamp was reverted");
    assert(slurp(dir / "OTHER.txt") == "Xbc" && "the guest's own write still lands");
    assert(!fs::exists(dir / "DOC.txt") && "the retype renames the host file");
    int docs = 0;
    for (const auto& f : fs::directory_iterator(dir))
        if (f.path().filename().string().rfind("DOC", 0) == 0) {
            ++docs;
            assert(slurp(f.path()) == "DOC" && "the rename keeps the host's bytes");
        }
    assert(docs == 1);
    // A guest that puts the mount-time bytes BACK still lands: unchanged
    // means unchanged since the last sync, not since the mount.
    img[rd16(other + 0x11) * kBlockBytes] = 'a';
    assert(pom2::decodeVolumeToFolder(img, dir.string(), &stamp, &sticky, false, names.get()).ok);
    assert(slurp(dir / "OTHER.txt") == "abc" && "a revert to the mount bytes was dropped");

    // 2. A host `chmod -w` after the mount, the guest never touching the
    //    lock: every flush gave the write bits back.
    constexpr fs::perms kW = fs::perms::owner_write | fs::perms::group_write |
                             fs::perms::others_write;
    fs::permissions(dir / "NOTES.txt", kW, fs::perm_options::remove);
    r = pom2::decodeVolumeToFolder(img, dir.string(), &stamp, &sticky, false, names.get());
    assert(r.ok && (fs::status(dir / "NOTES.txt").permissions() & kW) == fs::perms::none &&
           "a host read-only bit set after the mount was undone");
    // The guest's own LOCK then UNLOCK still both land.
    fs::permissions(dir / "NOTES.txt", fs::perms::owner_write, fs::perm_options::add);
    std::uint8_t* notes = findRootEntry(img, "NOTES");
    assert(notes);
    notes[0x1E] = 0x01;
    assert(pom2::decodeVolumeToFolder(img, dir.string(), &stamp, &sticky, false, names.get()).ok);
    assert((fs::status(dir / "NOTES.txt").permissions() & kW) == fs::perms::none);
    notes[0x1E] = 0xE3;
    assert(pom2::decodeVolumeToFolder(img, dir.string(), &stamp, &sticky, false, names.get()).ok);
    assert((fs::status(dir / "NOTES.txt").permissions() & fs::perms::owner_write) != fs::perms::none &&
           "an UNLOCK after the mount's own LOCK must land");
    std::error_code ec;
    fs::remove_all(dir, ec);

    // 3. An unreadable root file the build skipped still counted as served
    //    in the map, so with 52 files the 52nd went to a new `.1` sibling.
    const fs::path many = makeTempDir("unreadable52");
    char nm[16];
    for (int i = 0; i < 52; ++i) {
        std::snprintf(nm, sizeof nm, "F%02d.txt", i);
        writeFile(many / nm, {'0', '0'});
    }
    fs::permissions(many / "F00.txt", fs::perms::none);
    if (std::ifstream(many / "F00.txt")) {               // root, or Windows
        std::printf("prodos_volume_smoke: unreadable-file case skipped (file still readable)\n");
    } else {
        std::vector<std::uint8_t> v;
        assert(pom2::buildVolumeFromFolder(many.string(), "HOST", v).ok);
        const auto map = pom2::takeFolderNameMap(many.string());
        std::uint8_t* last = findRootEntry(v, "F51");
        assert(map && last && "F00 skipped, so F51 is served");
        v[rd16(last + 0x11) * kBlockBytes] = '5';
        assert(pom2::decodeVolumeToFolder(v, many.string(), nullptr, nullptr, false, map.get()).ok);
        assert(slurp(many / "F51.txt") == "50" && "the guest's edit lands in place");
        assert(!fs::exists(many / "F51.txt.1") && !fs::exists(many / "F51.1.txt"));
    }
    fs::permissions(many / "F00.txt", fs::perms::owner_all, fs::perm_options::add);
    fs::remove_all(many, ec);
    std::printf("prodos_volume_smoke: untouched files keep the host copy OK\n");
}

int main()
{
    // Unbuffered, so a crash still leaves the last section that passed in
    // the log: on 2026-11-08 the Linux CI leg died with a SIGSEGV here and
    // only the stderr warnings survived (stdout was lost in the buffer).
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    testFolderTextModeAndMetadata();
    std::printf("prodos_volume_smoke: text mode + metadata OK\n");
    testHostConflictKeepsBothCopies();
    std::printf("prodos_volume_smoke: host conflict keeps both copies OK\n");
    // Each fresh tree gives the writers another chance to race on its creation.
    for (int attempt = 0; attempt < 64; ++attempt)
        testConcurrentConflictCopiesNeverReplaceEachOther();
    std::printf("prodos_volume_smoke: concurrent conflict copies OK\n");
    testEmptyFolder();
    testSeedlingAndSapling();
    testNameSanitisationAndCollisions();
    testRoundTripFolderToVolumeToFolder();
    testSubdirsBuildAndDecode();
    testMetadataTagParsing();
    testDecodeNeverMergesTwoEntriesOntoOneFile();
    testMultipleBitmapBlocks();
    testHostNewerFilePreserved();
    testSparseFiles();
    testWriteBackRoundTripsHostStructure();
    testSymlinkLoopsAndEscapesAreRefused();
    testExtensionCaseRoundTripDoesNotDuplicate();
    testWindowsReservedNamesRefused();
    testDeviceNamesNeverEnterTheVolume();
    testUnsavedEntryFailsTheDecode();
    testTreeFileDecodes();
    testTreeFilesBuildAndRoundTrip();
    testDecodeRefusesToWriteThroughASymlink();
    testLeadingDotNamesRefused();
    testTypeAndAuxSurviveTheWriteBack();
    testKnownExtensionSiblingsDoNotAccrete();
    testWriteBackCarriesFileMode();
    testLossyHostNamesRoundTripInPlace();
    testMountNamesSurviveHostDeletes();
    testLockFollowsTheHostReadOnlyBit();
    testUntouchedFilesKeepTheHostCopy();
    std::printf("prodos_volume_smoke: PASS\n");
    return 0;
}
