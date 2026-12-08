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

// seven_zip_archive — the .7z reader (SevenZipArchive.h) on archives another
// writer made (bsdtar / libarchive, tests/SevenZipFixtures.h):
//
//  1. LZMA, LZMA2 and PPMd: every member, byte for byte, names in UTF-8
//  2. BZip2: every member refused as UNSUPPORTED — the second one too (the
//     SDK's block cache used to turn it into a CRC failure)
//  3. the ceilings: a block larger than allowed, too many names, a member
//     larger than the caller takes
//  4. damage: every single byte of an archive flipped in turn, and every
//     truncation — refused or read, never a crash (run it under ASan)
//  5. the decoding in all: every block decoded counts, each time, against
//     the open's ceiling; an empty file does not drop the decoded block
//     (blocks of MiB of zeros from SevenZipFixtures.h's writer)
//  6. damage inside a block: a member that fails its own CRC leaves the
//     block decoded for the others; a block that fails to decode is not
//     decoded again; a block taken out of the reader (takeBlock) serves its
//     members with nothing decoded or counted

#include "SevenZipArchive.h"
#include "SevenZipFixtures.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace {

int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    ++g_fail; } } while (0)

constexpr std::size_t kBlock = 1u << 20;
constexpr std::size_t kMember = 1u << 20;

// What every fixture holds, in its own order (bsdtar writes the folder last).
struct Expected {
    const char* name;
    bool directory;
    std::vector<std::uint8_t> bytes;
};

std::vector<Expected> expected()
{
    return { { "GAME/README.TXT", false, { 'h', 'e', 'l', 'l', 'o' } },
             { "GAME/Side A.dsk", false, pom2test::sevenZipFixtureDisk('A') },
             { "GAME/Side B.dsk", false, pom2test::sevenZipFixtureDisk('B') },
             { "GAME", true, {} } };
}

void readsEverything(const char* method, const std::vector<std::uint8_t>& archive)
{
    pom2::SevenZipArchive z;
    std::string err;
    CHECK(pom2::isSevenZip(archive));
    if (!z.open(archive, err, kBlock)) {
        std::fprintf(stderr, "FAIL %s: open: %s\n", method, err.c_str());
        ++g_fail;
        return;
    }
    const auto want = expected();
    CHECK(z.entries().size() == want.size());
    for (std::size_t i = 0; i < want.size() && i < z.entries().size(); ++i) {
        const auto& e = z.entries()[i];
        CHECK(e.name == want[i].name);
        CHECK(e.directory == want[i].directory);
        CHECK(e.size == want[i].bytes.size());
        std::vector<std::uint8_t> out;
        bool unsupported = true;
        const bool ok = z.extract(i, out, err, kMember, &unsupported);
        if (!ok || out != want[i].bytes)
            std::fprintf(stderr, "FAIL %s: member %s: %s\n", method, want[i].name, ok ? "wrong bytes" : err.c_str());
        CHECK(ok && out == want[i].bytes && !unsupported);
    }
    // Out of order, and twice: the block cache serves any member again.
    std::vector<std::uint8_t> again;
    CHECK(z.extract(2, again, err, kMember) && again == want[2].bytes);
    CHECK(z.extract(0, again, err, kMember) && again == want[0].bytes);
    CHECK(!z.extract(want.size(), again, err, kMember));
}

} // namespace

int main()
{
    // 1. The methods the LZMA SDK decodes.
    readsEverything("LZMA", pom2test::kSevenZipLzma);
    readsEverything("LZMA2", pom2test::kSevenZipLzma2);
    readsEverything("PPMd", pom2test::kSevenZipPpmd);

    // The signature, and only it.
    CHECK(!pom2::isSevenZip({ '7', 'z', 0xBC, 0xAF, 0x27 }));
    CHECK(!pom2::isSevenZip({ 'P', 'K', 3, 4, 0, 0, 0, 0 }));
    {
        pom2::SevenZipArchive z;
        std::string err;
        CHECK(!z.open({ 'P', 'K', 3, 4, 0, 0, 0, 0 }, err, kBlock) && !err.empty());
        CHECK(z.entries().empty());
    }

    // 2. A method it does not: the directory reads, every member is
    //    refused as unsupported — not as damaged, which would send the
    //    player to download a good archive again.
    {
        pom2::SevenZipArchive z;
        std::string err;
        CHECK(z.open(pom2test::kSevenZipBzip2, err, kBlock));
        for (std::size_t i = 0; i < 3 && i < z.entries().size(); ++i) {
            std::vector<std::uint8_t> out;
            bool unsupported = false;
            CHECK(!z.extract(i, out, err, kMember, &unsupported));
            CHECK(unsupported);
            CHECK(err.find("method") != std::string::npos);
            CHECK(out.empty());
        }
    }

    // 3. The ceilings, each refused before anything is decoded.
    {
        pom2::SevenZipArchive z;
        std::string err;
        // The solid block holds 286 725 bytes: a 100 000-byte ceiling refuses it.
        CHECK(!z.open(pom2test::kSevenZipLzma2, err, 100000));
        CHECK(err.find("more than") != std::string::npos);
        CHECK(z.entries().empty());
        // A 716-byte archive whose (LZMA-packed) header names 32 000 000
        // empty files: the SDK sized four arrays by that count — about
        // 530 MB — before open() could refuse it as "too many files". The
        // directory's allocations now share a budget, so it runs out of
        // memory allowance instead (bug hunt 2026-12-08; written by
        // hand from 7zFormat.txt's header layout).
        {
            const std::vector<std::uint8_t> manyFiles = {
            0x37, 0x7A, 0xBC, 0xAF, 0x27, 0x1C, 0x00, 0x04, 0xAE, 0x81, 0x02, 0xA4, 0x8E, 0x02, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x1E, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xF8, 0x9E, 0x27, 0x30,
            0x00, 0x00, 0x81, 0x9A, 0x39, 0x9A, 0xCB, 0x27, 0x74, 0x96, 0xC4, 0x8E, 0x96, 0x06, 0xC0, 0xC2,
            0xA6, 0x78, 0x91, 0x36, 0x3B, 0x8B, 0xB4, 0xA9, 0x22, 0x3F, 0x5B, 0x51, 0x0D, 0xC8, 0x58, 0xC7,
            0x36, 0xFF, 0x7B, 0xE2, 0x86, 0x13, 0x01, 0x5C, 0x70, 0x3F, 0xBA, 0x30, 0xA5, 0x22, 0x97, 0x61,
            0x2A, 0x49, 0x9D, 0x72, 0xC0, 0x73, 0xE1, 0xB8, 0x4C, 0xB7, 0x64, 0x54, 0x8E, 0x3C, 0x7D, 0x8B,
            0xA3, 0x9C, 0x08, 0x10, 0x10, 0x32, 0x65, 0xC9, 0x98, 0xDA, 0x2C, 0x74, 0x5F, 0x18, 0x11, 0xE1,
            0xC6, 0x63, 0x14, 0x60, 0x73, 0xA5, 0xA1, 0x65, 0x35, 0x82, 0x0E, 0x56, 0xA9, 0x7F, 0x04, 0x1A,
            0x02, 0x5A, 0x7C, 0x18, 0xA9, 0x64, 0x2B, 0x27, 0x2E, 0xB7, 0xF9, 0x44, 0xB6, 0x60, 0xED, 0xA6,
            0x70, 0xDE, 0x4E, 0x5E, 0x77, 0x28, 0x9A, 0x0A, 0x98, 0x54, 0x6E, 0xD7, 0x8B, 0xCA, 0x88, 0x3F,
            0x5F, 0x31, 0xFB, 0xC8, 0x4F, 0xE8, 0x13, 0x3D, 0xB7, 0xE3, 0x80, 0xBA, 0x23, 0xA8, 0xF8, 0x06,
            0x8B, 0xD9, 0xF5, 0x7F, 0xD6, 0x0D, 0x1B, 0x3F, 0x7D, 0x77, 0xAB, 0x83, 0x14, 0x21, 0x6E, 0xD1,
            0xD5, 0x7A, 0xF3, 0x3E, 0x14, 0x53, 0x62, 0x76, 0xAC, 0x59, 0xE4, 0xE5, 0x5B, 0x05, 0x08, 0xF9,
            0xC7, 0xDA, 0xAD, 0xFC, 0xFB, 0x52, 0x2B, 0x74, 0xCD, 0x1E, 0x5B, 0x20, 0x42, 0xF9, 0xDD, 0x53,
            0x3D, 0xF8, 0x29, 0x64, 0x09, 0x3B, 0x80, 0xCB, 0x2A, 0x6C, 0xDF, 0xB5, 0x3B, 0xF0, 0xC4, 0xBD,
            0x2E, 0x5F, 0xAA, 0x0F, 0x3E, 0x4B, 0x66, 0x42, 0x90, 0x13, 0x0E, 0xFF, 0x10, 0x93, 0xF8, 0x71,
            0x78, 0x59, 0xF8, 0x0B, 0xCD, 0xFF, 0x95, 0x28, 0x46, 0x0F, 0xA9, 0xFC, 0x7C, 0xDE, 0xFB, 0x9A,
            0x30, 0x2E, 0x56, 0xC0, 0x8F, 0x85, 0xF3, 0x83, 0x81, 0xC0, 0x65, 0xC4, 0x25, 0x53, 0xF8, 0xF5,
            0x91, 0x36, 0x31, 0x05, 0xA5, 0xB0, 0xEE, 0x6F, 0xC1, 0x70, 0x4D, 0x47, 0x0C, 0xD1, 0x91, 0x11,
            0xAA, 0xAD, 0x60, 0x1D, 0xBA, 0xCE, 0xB1, 0x27, 0x18, 0x5C, 0x59, 0x86, 0xE9, 0x66, 0x52, 0x58,
            0xBE, 0xE9, 0x76, 0xAC, 0x59, 0xE4, 0xE5, 0x5B, 0x05, 0x08, 0xF9, 0xC7, 0xDA, 0xAD, 0xFC, 0xFB,
            0x52, 0x2B, 0x74, 0xCD, 0x1E, 0x5B, 0x20, 0x42, 0xF9, 0xDD, 0x53, 0x3D, 0xF8, 0x29, 0x64, 0x09,
            0x3B, 0x80, 0xCB, 0x2A, 0x6C, 0xDF, 0xB5, 0x3B, 0xF0, 0xC4, 0xBD, 0x2E, 0x5F, 0xAA, 0x0F, 0x3E,
            0x4B, 0x66, 0x42, 0x90, 0x13, 0x0E, 0xFF, 0x10, 0x93, 0xF8, 0x71, 0x78, 0x59, 0xF8, 0x0B, 0xCD,
            0xFF, 0x95, 0x28, 0x46, 0x0F, 0xA9, 0xFC, 0x7C, 0xDE, 0xFB, 0x9A, 0x30, 0x2E, 0x56, 0xC0, 0x8F,
            0x85, 0xF3, 0x83, 0x81, 0xC0, 0x65, 0xC4, 0x25, 0x53, 0xF8, 0xF5, 0x91, 0x36, 0x31, 0x05, 0xA5,
            0xB0, 0xEE, 0x6F, 0xC1, 0x70, 0x4D, 0x47, 0x0C, 0xD1, 0x91, 0x11, 0xAA, 0xAD, 0x60, 0x1D, 0xBA,
            0xCE, 0xB1, 0x27, 0x18, 0x5C, 0x59, 0x86, 0xE9, 0x66, 0x52, 0x58, 0xBE, 0xE9, 0x76, 0xAC, 0x59,
            0xE4, 0xE5, 0x5B, 0x05, 0x08, 0xF9, 0xC7, 0xDA, 0xAD, 0xFC, 0xFB, 0x52, 0x2B, 0x74, 0xCD, 0x1E,
            0x5B, 0x20, 0x42, 0xF9, 0xDD, 0x53, 0x3D, 0xF8, 0x29, 0x64, 0x09, 0x3B, 0x80, 0xCB, 0x2A, 0x6C,
            0xDF, 0xB5, 0x3B, 0xF0, 0xC4, 0xBD, 0x2E, 0x5F, 0xAA, 0x0F, 0x3E, 0x4B, 0x66, 0x42, 0x90, 0x13,
            0x0E, 0xFF, 0x10, 0x93, 0xF8, 0x71, 0x78, 0x59, 0xF8, 0x0B, 0xCD, 0xFF, 0x95, 0x28, 0x46, 0x0F,
            0xA9, 0xFC, 0x7C, 0xDE, 0xFB, 0x9A, 0x30, 0x2E, 0x56, 0xC0, 0x8F, 0x85, 0xF3, 0x83, 0x81, 0xC0,
            0x65, 0xC4, 0x25, 0x53, 0xF8, 0xF5, 0x91, 0x36, 0x31, 0x05, 0xA5, 0xB0, 0xEE, 0x6F, 0xC1, 0x70,
            0x4D, 0x47, 0x0C, 0xD1, 0x91, 0x11, 0xAA, 0xAD, 0x60, 0x1D, 0xBA, 0xCE, 0xB1, 0x27, 0x18, 0x5C,
            0x59, 0x86, 0xE9, 0x66, 0x52, 0x58, 0xBE, 0xE9, 0x76, 0xAC, 0x59, 0xE4, 0xE5, 0x5B, 0x05, 0x08,
            0xF9, 0xC7, 0xDA, 0xAD, 0xFC, 0xFB, 0x52, 0x2B, 0x74, 0xCD, 0x1E, 0x5B, 0x20, 0x42, 0xF9, 0xDD,
            0x53, 0x3D, 0xF8, 0x29, 0x64, 0x09, 0x3B, 0x80, 0xCB, 0x2A, 0x6C, 0xDF, 0xB5, 0x3B, 0xF0, 0xC4,
            0xBD, 0x2E, 0x5F, 0xAA, 0x0F, 0x3E, 0x4B, 0x66, 0x42, 0x90, 0x13, 0x0E, 0xFF, 0x10, 0x93, 0xF8,
            0x71, 0x78, 0x59, 0xF8, 0x0B, 0xCD, 0xFF, 0x95, 0x28, 0x46, 0x0F, 0xA9, 0xFC, 0x7C, 0xDE, 0xFB,
            0x9A, 0x30, 0x2E, 0x56, 0xC0, 0x8F, 0x85, 0xF3, 0x83, 0x81, 0xC0, 0x65, 0xC4, 0x25, 0x53, 0xF8,
            0xF5, 0x91, 0x36, 0x31, 0x05, 0xA5, 0xB0, 0xEE, 0x6F, 0xC1, 0x70, 0x4D, 0x47, 0x0C, 0xD1, 0x91,
            0x11, 0xA4, 0xFA, 0xF4, 0xA9, 0x06, 0xA1, 0xB5, 0xFF, 0xFF, 0xFC, 0xC8, 0xE0, 0x00, 0x17, 0x06,
            0x00, 0x01, 0x09, 0x82, 0x8E, 0x00, 0x07, 0x0B, 0x01, 0x00, 0x01, 0x23, 0x03, 0x01, 0x01, 0x05,
            0x5D, 0x00, 0x00, 0x10, 0x00, 0x0C, 0xE0, 0x0D, 0x09, 0x3D, 0x00, 0x00,
            };
            pom2::SevenZipArchive big;
            std::string bigErr;
            CHECK(!big.open(manyFiles, bigErr, kBlock));
            CHECK(!bigErr.empty() && bigErr.find("too many") == std::string::npos);
            CHECK(big.entries().empty());
        }
        // Four names, three allowed.
        CHECK(!z.open(pom2test::kSevenZipLzma2, err, kBlock, 3));
        CHECK(err.find("too many") != std::string::npos);
        // A member above what the caller takes.
        CHECK(z.open(pom2test::kSevenZipLzma2, err, kBlock));
        std::vector<std::uint8_t> out;
        CHECK(!z.extract(1, out, err, 1000));
        CHECK(err.find("too large") != std::string::npos);
        CHECK(z.extract(0, out, err, 1000) && out.size() == 5);
        // Each member names the block reading it decodes, and that block's
        // whole size: the three files share the one solid block, the
        // folder has none.
        const auto& e = z.entries();
        CHECK(e.size() == 4);
        for (std::size_t i = 0; i < 3 && i < e.size(); ++i)
            CHECK(e[i].block == 0 && e[i].blockBytes == 286725);
        CHECK(e.size() == 4 && e[3].block == pom2::SevenZipArchive::kNoBlock && e[3].blockBytes == 0);
    }

    // 4. Damage. A flip in the packed data, the header or the signature
    //    header must come back as a refusal (or, where the byte is slack, as
    //    the right bytes) — never a crash or a read past the buffer.
    //    Every byte of the LZMA2 archive; every fifth of the PPMd one, whose
    //    16 MiB model is built afresh for each try (seconds under ASan).
    for (const auto* fixture : { &pom2test::kSevenZipLzma2, &pom2test::kSevenZipPpmd }) {
        const auto want = expected();
        const std::size_t stride = fixture == &pom2test::kSevenZipPpmd ? 5 : 1;
        std::size_t refused = 0, tried = 0;
        for (std::size_t at = 0; at < fixture->size(); at += stride) {
            ++tried;
            auto bad = *fixture;
            bad[at] ^= 0x5A;
            pom2::SevenZipArchive z;
            std::string err;
            if (!z.open(bad, err, kBlock)) { ++refused; continue; }
            for (std::size_t i = 0; i < z.entries().size(); ++i) {
                std::vector<std::uint8_t> out;
                if (!z.extract(i, out, err, kMember)) { ++refused; continue; }
                // Read without complaint: then it is what was packed.
                if (i < want.size() && z.entries()[i].name == want[i].name) CHECK(out == want[i].bytes);
            }
        }
        CHECK(refused > tried / 2);
        for (std::size_t cut = 0; cut < fixture->size(); cut += 7) {
            const std::vector<std::uint8_t> shorter(fixture->begin(), fixture->begin() + long(cut));
            pom2::SevenZipArchive z;
            std::string err;
            CHECK(!z.open(shorter, err, kBlock));
        }
    }

    // 5. What the reader decodes, in all. It keeps one decoded block, so
    //    going back to a block decodes it again: that counts, each time,
    //    against the ceiling, and the read that would pass it is refused.
    //    An empty file between two reads of one block leaves it decoded.
    {
        constexpr std::uint64_t kMiB = 1u << 20;
        const std::vector<std::uint8_t> a(1000, 'A'), a2(10, 'a'), b(70000, 'B');
        const std::vector<std::uint8_t> tail = { 't', 'a', 'i', 'l' };
        const auto archive = pom2test::sevenZipBlocks({
            { "pad0.txt", 0, 2, {} }, { "a.dsk", 0, 0, a }, { "a2.dsk", 0, 0, a2 },
            { "e.dsk", -1, 0, {} },
            { "b.dsk", 1, 0, b },
            { "pad2.txt", 2, 3, tail } });
        const std::uint64_t block0 = 2 * kMiB + a.size() + a2.size(), block1 = b.size(), block2 = 3 * kMiB + 4;
        pom2::SevenZipArchive z;
        std::string err;
        CHECK(z.open(archive, err, 8 * kMiB));
        const auto& e = z.entries();
        CHECK(e.size() == 6);
        if (e.size() == 6) {
            CHECK(e[0].block == 0 && e[1].block == 0 && e[2].block == 0 && e[0].blockBytes == block0);
            CHECK(e[3].block == pom2::SevenZipArchive::kNoBlock && !e[3].directory && e[3].size == 0);
            CHECK(e[4].block == 1 && e[4].blockBytes == block1);
            CHECK(e[5].block == 2 && e[5].blockBytes == block2);
            CHECK(z.decodedBytes() == 0 && z.cachedBlock() == pom2::SevenZipArchive::kNoBlock);
            CHECK(z.decodeLimit() == 8 * kMiB);
            std::vector<std::uint8_t> out;
            CHECK(z.extract(1, out, err, kMember) && out == a);
            CHECK(z.decodedBytes() == block0 && z.cachedBlock() == 0);
            // The empty file in no block: read, and the block stays.
            CHECK(z.extract(3, out, err, kMember) && out.empty());
            CHECK(z.extract(2, out, err, kMember) && out == a2);
            CHECK(z.decodedBytes() == block0 && z.cachedBlock() == 0);
            // The run of zeros the writer packs, decoded whole.
            CHECK(z.extract(0, out, err, 4 * kMiB) && out.size() == 2 * kMiB
                  && std::all_of(out.begin(), out.end(), [](std::uint8_t v) { return v == 0; }));
            // Back and forth: every return to a block is a decode.
            CHECK(z.extract(4, out, err, kMember) && out == b);
            CHECK(z.extract(1, out, err, kMember) && out == a);
            CHECK(z.decodedBytes() == 2 * block0 + block1);
            CHECK(z.extract(5, out, err, 4 * kMiB) && out.size() == block2
                  && std::equal(tail.begin(), tail.end(), out.end() - 4));
            CHECK(z.extract(4, out, err, kMember) && out == b);
            CHECK(z.decodedBytes() == 2 * block0 + 2 * block1 + block2);
            // A third decode of block 0 would pass 8 MiB: refused, as over the
            // limit and not as unsupported, and nothing counted or dropped.
            bool unsupported = true;
            CHECK(!z.extract(1, out, err, kMember, &unsupported) && out.empty() && !unsupported);
            CHECK(err.find("more than") != std::string::npos);
            CHECK(z.decodedBytes() == 2 * block0 + 2 * block1 + block2 && z.cachedBlock() == 1);
            CHECK(z.extract(4, out, err, kMember) && out == b);
            CHECK(z.extract(3, out, err, kMember) && out.empty());
        }
        // The ceiling is the open's: one block of exactly that size reads,
        // and then nothing more decodes.
        CHECK(z.open(archive, err, block2));
        if (z.entries().size() == 6) {
            std::vector<std::uint8_t> out;
            CHECK(z.extract(5, out, err, 4 * kMiB) && out.size() == block2);
            CHECK(!z.extract(4, out, err, kMember) && err.find("more than") != std::string::npos);
            CHECK(z.extract(5, out, err, 4 * kMiB) && out.size() == block2);   // still decoded
        }
    }

    // 6. Damage inside one block. A member whose own CRC fails is refused
    //    and leaves its block decoded: the block passed its decode, and
    //    dropping it made each later member of that block decode it again —
    //    counted, and so refused past the ceiling. A block that fails to
    //    decode fails again: refused without being decoded and counted twice.
    {
        constexpr std::uint64_t kMiB = 1u << 20;
        const std::vector<std::uint8_t> g1(3000, 0x11), bad(2000, 0x22), g2(1000, 0x33), o(500, 0x44);
        const auto archive = pom2test::sevenZipBlocks({
            { "pad.txt", 0, 1, {} }, { "g1.dsk", 0, 0, g1 }, { "bad.dsk", 0, 0, bad }, { "g2.dsk", 0, 0, g2 },
            { "o.dsk", 1, 0, o } }, { 1, 1, -1, 1, 1 });
        const std::uint64_t block0 = kMiB + g1.size() + bad.size() + g2.size(), block1 = o.size();
        pom2::SevenZipArchive z;
        std::string err;
        // Room for each block once, not for block 0 twice.
        CHECK(z.open(archive, err, block0 + block1));
        if (z.entries().size() == 5) {
            std::vector<std::uint8_t> out;
            CHECK(z.extract(1, out, err, kMember) && out == g1);
            bool unsupported = true;
            CHECK(!z.extract(2, out, err, kMember, &unsupported) && out.empty() && !unsupported);
            CHECK(err.find("CRC") != std::string::npos);
            CHECK(z.cachedBlock() == 0 && z.decodedBytes() == block0);
            CHECK(z.extract(3, out, err, kMember) && out == g2);
            CHECK(!z.extract(2, out, err, kMember) && err.find("CRC") != std::string::npos);
            CHECK(z.extract(4, out, err, kMember) && out == o);
            CHECK(z.decodedBytes() == block0 + block1);
        }

        // A block taken out of the reader: the reader decodes the next one,
        // the members still to come are read from the block taken — not
        // decoded again, not counted, their CRCs still checked.
        CHECK(z.open(archive, err, block0 + block1));
        if (z.entries().size() == 5) {
            std::vector<std::uint8_t> out;
            CHECK(z.takeBlock() == nullptr);
            CHECK(z.extract(1, out, err, kMember) && out == g1);
            auto kept = z.takeBlock();
            CHECK(kept && kept->index() == 0);
            CHECK(z.cachedBlock() == pom2::SevenZipArchive::kNoBlock && z.decodedBytes() == block0);
            CHECK(z.extract(4, out, err, kMember) && out == o);
            CHECK(z.decodedBytes() == block0 + block1 && z.cachedBlock() == 1);
            if (kept) {
                CHECK(z.extract(*kept, 3, out, err, kMember) && out == g2);
                CHECK(z.extract(*kept, 1, out, err, kMember) && out == g1);
                CHECK(!z.extract(*kept, 2, out, err, kMember) && out.empty() && err.find("CRC") != std::string::npos);
                CHECK(!z.extract(*kept, 3, out, err, 999) && err.find("too large") != std::string::npos);
                CHECK(!z.extract(*kept, 4, out, err, kMember) && out.empty());   // block 1's
                CHECK(!z.extract(*kept, 5, out, err, kMember));
            }
            CHECK(z.decodedBytes() == block0 + block1 && z.cachedBlock() == 1);
            // Block 0 again from the reader: a decode, past the ceiling.
            CHECK(!z.extract(3, out, err, kMember) && err.find("more than") != std::string::npos);
            // The handle outlives the reader's next open.
            CHECK(z.open(archive, err, block0 + block1));
        }

        // Block 0's LZMA2 stream damaged at its first control byte (the
        // packed data starts after the 32-byte signature header): its first
        // read fails, and so does its second, with nothing decoded again;
        // block 1 still reads.
        auto broken = archive;
        CHECK(broken.size() > 32 && broken[32] == 0xEF);   // the zero chunk's: LZMA, full reset
        if (broken.size() > 32) broken[32] = 0x03;
        CHECK(z.open(broken, err, 8 * kMiB));
        if (z.entries().size() == 5) {
            std::vector<std::uint8_t> out;
            bool unsupported = true;
            CHECK(!z.extract(1, out, err, kMember, &unsupported) && !unsupported && out.empty());
            CHECK(err.find("damaged") != std::string::npos);
            CHECK(z.decodedBytes() == block0 && z.cachedBlock() == pom2::SevenZipArchive::kNoBlock);
            CHECK(!z.extract(3, out, err, kMember, &unsupported) && !unsupported);
            CHECK(err.find("damaged") != std::string::npos);
            CHECK(z.decodedBytes() == block0);
            CHECK(z.extract(4, out, err, kMember) && out == o);
        }
    }

    if (g_fail) {
        std::fprintf(stderr, "seven_zip_archive: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("seven_zip_archive: PASS\n");
    return 0;
}
