// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

// Disk Commander's reading of nibble and WOZ images DOS 3.3 itself would not
// read whole (DiskImage_Catalog.cpp, SectorFields.h, DiskCatalog::openIncomplete):
//
//   - a WOZ whose tracks start inside a data field, right before an FF FF of
//     that data: every sector is read (the reader used to cut the track at the
//     first FF FF, taking it for sync, and lost that sector and the disk);
//   - DOS 3.3 sectors behind other marks, 13-sector ones too;
//   - a disk with its own 6-and-2 table, kept on track 0;
//   - a track never formatted: the files that do not need it are read, the one
//     that does is listed as unreadable, and the disk has no whole image;
//   - the same with the catalog's own track: refused;
//   - SSG's and Nibbles Away II's 10-sector tracks: decoded and named, and
//     refused, for these disks have no catalog.
//
// The tracks are POM2's own encoder's (DiskImage), changed here; the 4-and-4
// ones are written from the layout in SectorFields.h.

#include "TestTempPath.h"
#include "Dos33DiskFs.h"
#include "DiskImage.h"
#include "SectorFields.h"
#include "Utf8Path.h"
#include "diskcommander/DiskCatalog.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;
using Mark = pom2::gcr::Mark;
constexpr int kTracks = 35;

int failures = 0;
void expect(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}

Bytes noise(std::size_t n, uint32_t x)
{
    Bytes out(n);
    for (auto& b : out) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; b = static_cast<uint8_t>(x); }
    return out;
}

fs::path dir() { return pom2test::tempDir() / "pom2_catalog_formats"; }

std::string save(const char* name, const Bytes& bytes)
{
    const auto path = dir() / name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return pom2::utf8(path);
}

const Bytes& bigFile() { static const Bytes b = noise(40000, 0x2545F491u); return b; }
const Bytes& smallFile() { static const Bytes b = noise(3000, 0x9E3779B9u); return b; }

// A DOS 3.3 volume as INIT lays it out: the VTOC on track 17, sector 0, and
// the catalog on its sectors 15 to 1. Two binary files on it.
Bytes dosVolume()
{
    Bytes image = noise(143360, 0x1234567u);   // what no file owns is not blank
    auto* vtoc = &image[17 * 16 * 256];
    std::fill_n(vtoc, 16 * 256, uint8_t(0));
    vtoc[1] = 17; vtoc[2] = 15; vtoc[3] = 3; vtoc[6] = 254; vtoc[0x27] = 122;
    vtoc[0x30] = 18; vtoc[0x31] = 1; vtoc[0x34] = kTracks; vtoc[0x35] = 16; vtoc[0x37] = 1;
    for (int t = 3; t < kTracks; ++t)
        if (t != 17) vtoc[0x38 + 4 * t] = vtoc[0x39 + 4 * t] = 0xFF;
    for (int s = 15; s > 1; --s) { vtoc[s * 256 + 1] = 17; vtoc[s * 256 + 2] = static_cast<uint8_t>(s - 1); }
    pom2::dos33fs::Dos33Disk disk;
    std::string error;
    expect(disk.open(image, pom2::dos33fs::SectorOrder::Dos, error), "the DOS 3.3 volume opens");
    expect(disk.writeFile("SMALL", pom2::dos33fs::FileType::Binary, smallFile(), 0x2000, error), "a small file");
    expect(disk.writeFile("BIG", pom2::dos33fs::FileType::Binary, bigFile(), 0x2000, error), "a big file");
    return disk.image();
}

// Every track of a sector image as the drive reads it.
std::vector<Bytes> tracksOf(const char* name, const Bytes& image)
{
    DiskImage disk;
    expect(disk.loadFile(save(name, image)), "the sector image loads");
    std::vector<Bytes> tracks(kTracks);
    for (int t = 0; t < kTracks; ++t)
        for (int i = 0; i < disk.trackNibbles(t); ++i) tracks[static_cast<std::size_t>(t)].push_back(disk.nibbleAt(t, i));
    return tracks;
}

void replaceMark(Bytes& track, const Mark& from, const Mark& to)
{
    for (auto it = track.begin(); (it = std::search(it, track.end(), from.begin(), from.end())) != track.end();)
        it = std::copy(to.begin(), to.end(), it);
}

Bytes nib(const std::vector<Bytes>& tracks)
{
    Bytes out;
    for (const auto& t : tracks) {
        out.insert(out.end(), t.begin(), t.end());
        out.resize((out.size() + 6655) / 6656 * 6656, 0xFF);
    }
    return out;
}

// A WOZ2 of the tracks, every sync byte of 8 cells, each track starting where
// its first FF FF inside a data field is (`least`: how many must have one).
Bytes woz(const std::vector<Bytes>& tracks, int least = 0)
{
    Bytes out(1536);
    const auto put = [&](std::size_t at, uint32_t v, int n) {
        for (int i = 0; i < n; ++i) out[at + static_cast<std::size_t>(i)] = static_cast<uint8_t>(v >> (8 * i));
    };
    const auto text = [&](std::size_t at, const char* s) { std::copy_n(s, 4, out.begin() + static_cast<std::ptrdiff_t>(at)); };
    text(0, "WOZ2");
    out[4] = 0xFF; out[5] = 0x0A; out[6] = 0x0D; out[7] = 0x0A;
    text(12, "INFO"); put(16, 60, 4);
    out[20] = 2; out[21] = 1; out[57] = 1; out[59] = 32; put(64, 13, 2);
    text(80, "TMAP"); put(84, 160, 4);
    std::fill_n(out.begin() + 88, 160, uint8_t(0xFF));
    text(248, "TRKS"); put(252, 1280 + kTracks * 13 * 512, 4);
    int seams = 0;
    for (int t = 0; t < kTracks; ++t) {
        for (int q = std::max(0, t * 4 - 1); q <= t * 4 + 1; ++q) out[88 + static_cast<std::size_t>(q)] = static_cast<uint8_t>(t);
        Bytes track = tracks[static_cast<std::size_t>(t)];
        for (auto it = track.begin();
             (it = std::search(it, track.end(), pom2::gcr::kDosData.begin(), pom2::gcr::kDosData.end())) != track.end(); ++it) {
            if (track.end() - it < 350) break;
            const auto sync = std::adjacent_find(it + 10, it + 340, [](uint8_t a, uint8_t b) { return a == 0xFF && b == 0xFF; });
            if (sync == it + 340) continue;
            std::rotate(track.begin(), sync, track.end());
            ++seams;
            break;
        }
        const std::size_t entry = 256 + static_cast<std::size_t>(t) * 8;
        put(entry, static_cast<uint32_t>(3 + t * 13), 2);
        put(entry + 2, 13, 2);
        put(entry + 4, static_cast<uint32_t>(track.size() * 8), 4);
        track.resize(13 * 512);
        out.insert(out.end(), track.begin(), track.end());
    }
    expect(seams >= least, "most tracks of the WOZ start on an FF FF of a sector's data");
    return out;
}

bool reads(const pom2::DiskCatalog& c, const char* name, const Bytes& expected)
{
    Bytes got;
    std::string error;
    return c.read(name, got, error) && got.size() >= expected.size() &&
           std::equal(expected.begin(), expected.end(), got.begin());
}

const pom2::DiskCatalog::File* find(const pom2::DiskCatalog& c, const std::string& name)
{
    for (const auto& f : c.files()) if (f.path == name) return &f;
    return nullptr;
}

void expectWhole(const std::string& path, const char* layout, const char* what)
{
    pom2::DiskCatalog c;
    std::string error;
    const bool open = c.open(path, error);
    if (!open) std::printf("  %s\n", error.c_str());
    expect(open, what);
    if (!open) return;
    expect(c.missingSectors() == 0 && c.warning().empty(), "every sector of it is read");
    expect(reads(c, "BIG", bigFile()) && reads(c, "SMALL", smallFile()), "its files are the ones written");
    expect(*layout ? c.volume().find(layout) != std::string::npos : c.volume() == "DOS 3.3 volume 254",
           "the volume says how the disk is written");
}

void dosDisks()
{
    using namespace pom2::gcr;
    const auto image = dosVolume();
    const auto tracks = tracksOf("volume.do", image);
    expectWhole(save("plain.nib", nib(tracks)), "", "a standard nibble image opens");
    expectWhole(save("seam.woz", woz(tracks, 20)), "", "a WOZ whose tracks start inside a data field opens");

    // [C] Marks met on the woz-a-day images (SectorFields.h).
    for (const auto& [address, data] : {std::pair<Mark, Mark>{{0xAA, 0xD5, 0xAD}, {0xD5, 0x96, 0xAA}},
                                        std::pair<Mark, Mark>{{0xD4, 0xAA, 0x96}, {0xD5, 0xAA, 0xAD}},
                                        std::pair<Mark, Mark>{{0xD5, 0xAA, 0x96}, {0xD5, 0xAA, 0xBC}}}) {
        auto altered = tracks;
        for (std::size_t t = 1; t < altered.size(); ++t) {
            replaceMark(altered[t], kAddress16, address);
            replaceMark(altered[t], kDosData, data);
        }
        expectWhole(save("altered.woz", woz(altered)), "altered sector marks", "a disk with altered marks opens");
    }

    // The disk's own table: DOS's in reverse, on every track but the first,
    // which holds it where DOS 3.3 keeps its own.
    {
        auto own = kSixAndTwo;
        std::reverse(own.begin(), own.end());
        auto withTable = image;
        std::copy(own.begin(), own.end(), withTable.begin() + 4 * 256 + 0x29);
        auto recoded = tracksOf("table.do", withTable);
        for (std::size_t t = 1; t < recoded.size(); ++t) {
            auto& track = recoded[t];
            for (std::size_t i = 0; i + 346 < track.size(); ++i) {
                if (!std::equal(kDosData.begin(), kDosData.end(), track.begin() + static_cast<std::ptrdiff_t>(i))) continue;
                for (std::size_t k = i + 3; k < i + 346; ++k) track[k] = own[kSixInverse[track[k]]];
                i += 345;
            }
        }
        expectWhole(save("table.nib", nib(recoded)), "own nibble table", "a disk with its own 6-and-2 table opens");
    }

    // A track never formatted.
    const auto without = [&](int t) {
        auto cut = tracks;
        cut[static_cast<std::size_t>(t)].assign(6656, 0xFF);
        return save("cut.nib", nib(cut));
    };
    pom2::dos33fs::Dos33Disk volume;
    std::string error;
    expect(volume.open(image, pom2::dos33fs::SectorOrder::Dos, error), "the volume opens again");
    // SMALL was written first, next to the catalog; BIG fills whole tracks
    // further on. The track whose loss costs BIG only, and one no file is on.
    int bigOnly = 0, unused = 0;
    for (int t = 3; t < kTracks; ++t) {
        if (t == 17) continue;
        pom2::DiskCatalog c;
        if (!c.open(without(t), error)) { std::printf("  track %d: %s\n", t, error.c_str()); expect(false, "a disk missing one track opens"); continue; }
        expect(c.missingSectors() == 16 && c.warning().rfind("16 of 560 sectors", 0) == 0, "it says how many sectors are missing");
        const auto* big = find(c, "BIG");
        const auto* small = find(c, "SMALL");
        if (!big || !small) { expect(false, "both files are listed"); continue; }
        expect(big->readable == reads(c, "BIG", bigFile()), "a file is readable only if its bytes are the ones written");
        expect(small->readable == reads(c, "SMALL", smallFile()), "the small one too");
        expect(big->readable || !big->note.empty(), "an unreadable file says why");
        expect(c.freeSpace(0).empty(), "no free space is claimed");
        bigOnly += !big->readable && small->readable;
        unused += big->readable && small->readable;
    }
    expect(bigOnly > 0, "some track costs the big file only");
    expect(unused > 10, "most tracks cost no file");
    pom2::DiskCatalog c;
    expect(!c.open(without(17), error), "a disk missing its catalog track is refused");
}

// 13 sectors behind other marks: the sectors are the image's own.
void thirteenSectors()
{
    using namespace pom2::gcr;
    const auto image = noise(kTracks * 13 * 256, 0xDEADBEEFu);
    auto tracks = tracksOf("thirteen.d13", image);
    for (std::size_t t = 1; t < tracks.size(); ++t) replaceMark(tracks[t], kAddress13, {0xBB, 0xAA, 0xB5});
    Bytes sectors;
    std::vector<bool> present;
    std::string error, layout;
    expect(DiskImage::catalogSectors(nib(tracks), "thirteen.nib", true, sectors, present, error, &layout),
           "a 13-sector disk with altered marks is read");
    expect(present == std::vector<bool>(kTracks * 13, true) && sectors == image, "every sector, byte for byte");
    expect(layout == "altered sector marks", "and said to have altered marks");
}

void tenSectors(bool nibblesAway)
{
    using namespace pom2::gcr;
    const auto image = noise(kTracks * 10 * 256, 0xCAFE1234u);
    std::vector<Bytes> tracks(kTracks);
    for (int t = 0; t < kTracks; ++t) {
        auto& n = tracks[static_cast<std::size_t>(t)];
        const auto pair = [&](uint8_t v) { n.push_back(static_cast<uint8_t>((v >> 1) | 0xAA)); n.push_back(v | 0xAA); };
        const auto put = [&](const Mark& m) { n.insert(n.end(), m.begin(), m.end()); };
        for (int s = 0; s < 10; ++s) {
            // SSG's boot sector lies over the data of track 0, sector 9.
            const bool lost = !nibblesAway && t == 0 && s == 9;
            const uint8_t volume = nibblesAway ? 0xFE : 0;
            n.insert(n.end(), 12, 0xFF);
            put(nibblesAway ? kNibblesAwayAddress : kAddress13);
            pair(volume); pair(uint8_t(t)); pair(uint8_t(s)); pair(uint8_t(volume ^ t ^ s));
            put({0xDE, 0xAA, 0xEB});
            n.insert(n.end(), 6, 0xFF);
            if (lost) { n.insert(n.end(), 515, 0xFF); continue; }
            put(nibblesAway ? kNibblesAwayData : kDosData);
            uint8_t sum = 0;
            for (int k = 0; k < 256; ++k) {
                const uint8_t v = image[static_cast<std::size_t>((t * 10 + s) * 256 + k)];
                sum = static_cast<uint8_t>(sum ^ v);
                pair(v);
            }
            if (!nibblesAway) pair(sum);
            put({0xDE, nibblesAway ? uint8_t(0xFF) : uint8_t(0xAA), 0xEB});
        }
    }
    const auto dump = nib(tracks);
    Bytes sectors;
    std::vector<bool> present;
    std::string error, layout;
    expect(DiskImage::catalogSectors(dump, "ten.nib", true, sectors, present, error, &layout), "a 10-sector disk is read");
    // SSG's boot sector is where the data of track 0, sector 9 would be.
    std::vector<bool> expected(kTracks * 10, true);
    auto bytes = image;
    if (!nibblesAway) {
        expected[9] = false;
        std::fill_n(bytes.begin() + 9 * 256, 256, uint8_t(0));
    }
    expect(present == expected && sectors == bytes, "its sectors, byte for byte");
    const std::string name = nibblesAway ? "Nibbles Away II" : "SSG";
    expect(layout == name, "and it is named");
    pom2::DiskCatalog c;
    expect(!c.open(save("ten.nib", dump), error) && error.find(name) != std::string::npos,
           "it has no catalog to open, and the message says whose format it is");
}

}  // namespace

int main()
{
    std::error_code ec;
    fs::remove_all(dir(), ec);
    fs::create_directories(dir(), ec);
    dosDisks();
    thirteenSectors();
    tenSectors(false);
    tenSectors(true);
    if (failures) {
        std::printf("disk_catalog_formats: %d failure(s)\n", failures);
        return 1;
    }
    fs::remove_all(dir(), ec);
    std::printf("disk_catalog_formats: OK\n");
    return 0;
}
