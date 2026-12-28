// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

// Disk Commander opens every disk medium POM2 mounts:
//
//   - 3.5" captures: WOZ and MOOF of 400K, 800K and 1.44M (CaptureBlocks.h),
//     the files that need an unreadable block listed as such;
//   - A2R and Trackstar .app dumps of 5.25" disks;
//   - ProDOS volumes on raw and 2IMG images of 400K, 800K, 1.44M and 32M;
//   - a disk of any size with no known filesystem is refused, and says so.

#include "TestTempPath.h"
#include "DiskImage.h"
#include "Mfm35Fixture.h"
#include "ProDOSDiskFs.h"
#include "Utf8Path.h"
#include "Woz35Fixture.h"
#include "diskcommander/CommanderFormats.h"
#include "diskcommander/DiskCatalog.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;
constexpr std::size_t k400 = 409600, k800 = 819200, k1440 = 1474560;

int failures = 0;
bool expect(bool ok, const std::string& what)
{
    if (!ok) { std::printf("FAIL: %s\n", what.c_str()); ++failures; }
    return ok;
}

Bytes noise(std::size_t n, uint32_t x)
{
    Bytes out(n);
    for (auto& b : out) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; b = static_cast<uint8_t>(x); }
    return out;
}

fs::path dir() { return pom2test::tempDir() / "pom2_catalog_media"; }

std::string save(const std::string& name, const Bytes& bytes)
{
    const auto path = dir() / name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return pom2::utf8(path);
}

const Bytes& bigFile() { static const Bytes b = noise(60000, 0x2545F491u); return b; }
const Bytes& smallFile() { static const Bytes b = noise(3000, 0x9E3779B9u); return b; }

// [B] ProDOS 8 Technical Reference Manual § B.2: the volume directory is
// blocks 2 to 5, its header first, the bitmap from block 6.
Bytes volume(std::size_t bytes)
{
    Bytes image(bytes, 0);
    const std::size_t blocks = std::min<std::size_t>(bytes / 512, 65535), maps = (blocks + 4095) / 4096;
    for (std::size_t b = 2; b <= 5; ++b) {
        image[b * 512] = b > 2 ? static_cast<uint8_t>(b - 1) : 0;
        image[b * 512 + 2] = b < 5 ? static_cast<uint8_t>(b + 1) : 0;
    }
    auto* h = &image[2 * 512 + 4];
    h[0] = 0xF5;
    std::memcpy(h + 1, "MEDIA", 5);
    h[0x1E] = 0xC3; h[0x1F] = 0x27; h[0x20] = 13; h[0x23] = 6;
    h[0x25] = static_cast<uint8_t>(blocks); h[0x26] = static_cast<uint8_t>(blocks >> 8);
    for (std::size_t b = 6 + maps; b < blocks; ++b) image[6 * 512 + b / 8] |= static_cast<uint8_t>(0x80 >> (b % 8));
    pom2::prodosfs::ProDOSDisk disk;
    std::string error;
    if (!expect(disk.open(image, error), "the volume opens: " + error)) return image;
    expect(disk.writeFile("SMALL", 0x06, 0x2000, smallFile(), error), "a small file: " + error);
    expect(disk.writeFile("BIG", 0x06, 0x2000, bigFile(), error), "a big file: " + error);
    return disk.image();
}

// The cells of every side of a 3.5" disk, its blocks in ProDOS order.
std::vector<Bytes> cells35(const Bytes& image)
{
    std::vector<Bytes> tracks(160);
    std::size_t at = 0;
    const int sides = image.size() == k400 ? 1 : 2;
    for (int t = 0; t < 80; ++t)
        for (int h = 0; h < sides; ++h) {
            const bool mfm = image.size() == k1440;
            tracks[static_cast<std::size_t>(t * 2 + h)] = mfm ? pom2::test::encodeMfmTrack(t, h, &image[at])
                                                              : pom2::test::encodeTrack(t, h, &image[at]);
            at += static_cast<std::size_t>(mfm ? 18 : pom2::test::sectorsFor(t)) * 512;
        }
    return tracks;
}

Bytes capture35(const std::vector<Bytes>& tracks, std::size_t size, bool moof)
{
    auto bytes = pom2::test::buildWoz(tracks, 2, '2', size == k400 ? 1 : 2);
    if (!moof) return bytes;
    std::memcpy(bytes.data(), "MOOF", 4);
    bytes[20] = 1;
    bytes[21] = size == k400 ? 1 : size == k800 ? 2 : 3;
    bytes[24] = size == k1440 ? 8 : 16;
    return bytes;
}

bool reads(const pom2::DiskCatalog& c, const std::string& name, const Bytes& expected)
{
    Bytes got;
    std::string error;
    return c.read(name, got, error) && got == expected;
}

const pom2::DiskCatalog::File* find(const pom2::DiskCatalog& c, const std::string& name)
{
    for (const auto& f : c.files()) if (f.path == name) return &f;
    return nullptr;
}

void expectVolume(const std::string& path)
{
    pom2::DiskCatalog c;
    std::string error;
    if (!expect(pom2::DiskCatalog::supportsPath(path) && c.open(path, error), path + ": " + error)) return;
    expect(c.missingSectors() == 0 && c.volume() == "MEDIA (ProDOS)", path + " is a ProDOS volume, whole: " + c.volume() + ", " + std::to_string(c.missingSectors()) + " missing");
    expect(reads(c, "BIG", bigFile()) && reads(c, "SMALL", smallFile()), path + ": its files are the ones written");
}

void expectRefused(const std::string& path)
{
    pom2::DiskCatalog c;
    std::string error;
    expect(!c.open(path, error) && error.rfind("No readable filesystem", 0) == 0 && c.files().empty(),
           path + " has no filesystem: " + error);
}

void volumes()
{
    for (const auto size : {k400, k800, k1440}) {
        const auto image = volume(size);
        const auto n = std::to_string(size / 1024);
        for (const char* ext : {".po", ".dsk", ".image", ".hdv"}) expectVolume(save(n + ext, image));
        expectVolume(save(n + ".2mg", pom2::commander::twoImg(image)));
        const auto cells = cells35(image);
        expectVolume(save(n + ".moof", capture35(cells, size, true)));
        if (size != k1440) expectVolume(save(n + ".woz", capture35(cells, size, false)));
    }
    expectVolume(save("hard.hdv", volume(std::size_t{32} << 20)));
}

void damaged()
{
    auto cells = cells35(volume(k800));
    int lost = 0;
    for (std::size_t t = 1; t < 12; ++t) {
        auto cut = cells;
        cut[t].clear();
        pom2::DiskCatalog c;
        std::string error;
        const auto path = save("cut.woz", capture35(cut, k800, false));
        if (!expect(c.open(path, error), "a disk without one side of a track opens: " + error)) continue;
        expect(c.missingSectors() == 12 && c.warning().rfind("12 of 1600 sectors", 0) == 0, "it counts the missing blocks");
        const auto* big = find(c, "BIG");
        if (!expect(big, "the file is listed")) continue;
        expect(big->readable == reads(c, "BIG", bigFile()), "and readable only if its bytes are the ones written");
        lost += !big->readable;
    }
    expect(lost > 0, "some side holds a part of the file");
    // The directory's own track.
    cells[0].clear();
    pom2::DiskCatalog c;
    std::string error;
    expect(!c.open(save("cut.moof", capture35(cells, k800, true)), error), "a disk without its directory is refused");
}

void noFilesystem()
{
    // Block 2 of noise is no volume header; a real disk of the kind is DIX.
    const auto n800 = noise(k800, 0xD1Fu), n400 = noise(k400, 0xD2Fu), n1440 = noise(k1440, 0xD3Fu),
               n140 = noise(143360, 0xD4Fu), hard = noise(3000 * 512, 0xD5Fu);
    expectRefused(save("none800.po", n800));
    expectRefused(save("none800.2mg", pom2::commander::twoImg(n800)));
    expectRefused(save("none800.woz", capture35(cells35(n800), k800, false)));
    expectRefused(save("none400.moof", capture35(cells35(n400), k400, true)));
    expectRefused(save("none1440.dsk", n1440));
    expectRefused(save("none140.dsk", n140));
    expectRefused(save("none.hdv", hard));
}

// Both hold a 5.25" disk's tracks; the image they become is read as any WOZ.
void trackDumps()
{
    DiskImage disk;
    expect(disk.loadFile(save("source.po", volume(143360))), "the source loads");
    Bytes app(80 * 6656, 0);
    for (std::size_t r = 0; r < 80; ++r) app[r * 6656 + 128] = 1;
    Bytes a2r{'A', '2', 'R', '2', 0xFF, 10, 13, 10}, strm;
    const auto put32 = [](Bytes& b, std::size_t v) { pom2::test::put32(b, static_cast<uint32_t>(v)); };
    for (int t = 0; t < 35; ++t) {
        Bytes track;
        for (int i = 0; i < disk.trackNibbles(t); ++i) track.push_back(disk.nibbleAt(t, i));
        while (track.size() > 6400 && track[0] == 0xFF && track[1] == 0xFF) track.erase(track.begin());
        // Trackstar: a record a half track, the nibbles last to first.
        const std::size_t record = static_cast<std::size_t>(t) * 2 * 6656;
        std::reverse_copy(track.begin(), track.end(), app.begin() + static_cast<std::ptrdiff_t>(record + 129));
        app[record + 6654] = static_cast<uint8_t>(track.size());
        app[record + 6655] = static_cast<uint8_t>(track.size() >> 8);
        // A2R 2: two turns of 125 ns ticks between transitions, cells of 4 us.
        // The sync bytes of a gap have ten cells, or a reader never finds the
        // byte boundaries ([B] Beneath Apple DOS, ch. 3, self-sync bytes).
        Bytes capture;
        std::size_t since = 0, ticks = 0;
        for (int turn = 0; turn < 2; ++turn)
            for (std::size_t i = 0; i < track.size(); ++i) {
                for (int bit = 7; bit >= 0; --bit) {
                    since += 32;
                    ticks += 32;
                    if (!((track[i] >> bit) & 1)) continue;
                    for (; since >= 255; since -= 255) capture.push_back(255);
                    capture.push_back(static_cast<uint8_t>(since));
                    since = 0;
                }
                const auto run = track.begin() + static_cast<std::ptrdiff_t>(i);
                if (track.end() - run < 5 || std::count(run, run + 5, 0xFF) != 5) continue;
                since += 64;
                ticks += 64;
            }
        strm.push_back(static_cast<uint8_t>(t * 4));
        strm.push_back(3);
        put32(strm, capture.size());
        put32(strm, ticks / 2);
        strm.insert(strm.end(), capture.begin(), capture.end());
    }
    strm.push_back(0xFF);
    a2r.insert(a2r.end(), {'I', 'N', 'F', 'O'});
    put32(a2r, 36);
    a2r.resize(a2r.size() + 36, 0);
    a2r[16] = a2r[16 + 33] = 1;
    a2r.insert(a2r.end(), {'S', 'T', 'R', 'M'});
    put32(a2r, strm.size());
    a2r.insert(a2r.end(), strm.begin(), strm.end());
    expectVolume(save("dump.app", app));
    expectVolume(save("dump.a2r", a2r));
}

}  // namespace

int main()
{
    std::error_code ec;
    fs::remove_all(dir(), ec);
    fs::create_directories(dir(), ec);
    volumes();
    damaged();
    noFilesystem();
    trackDumps();
    if (failures) {
        std::printf("disk_catalog_media: %d failure(s)\n", failures);
        return 1;
    }
    fs::remove_all(dir(), ec);
    std::printf("disk_catalog_media: OK\n");
    return 0;
}
