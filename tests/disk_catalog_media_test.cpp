// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

// Disk Commander opens every disk medium POM2 mounts:
//
//   - 3.5" captures: WOZ and MOOF of 400K, 800K and 1.44M (CaptureBlocks.h),
//     the files that need an unreadable block listed as such;
//   - A2R and Trackstar .app dumps of 5.25" disks;
//   - ProDOS volumes on raw and 2IMG images of 400K, 800K, 1.44M and 32M;
//   - hard disks of several volumes, by each partition map and with none, more
//     than the 64 MiB a catalog holds included (PartitionTable.h);
//   - disks a standard reader refuses: a DOS VTOC with other numbers, an image
//     some bytes short or long, a hybrid disk with one half damaged. All open
//     to read only;
//   - any of them inside a zip or gzip file;
//   - a disk of any size with no known filesystem is refused, and says so.

#include "TestTempPath.h"
#include "DiskImage.h"
#include "Mfm35Fixture.h"
#include "Dos33DiskFs.h"
#include "ProDOSDiskFs.h"
#include "ProDOSImageFile.h"
#include "Utf8Path.h"
#include "Woz35Fixture.h"
#include "diskcommander/ArchiveCatalog.h"
#include "diskcommander/CommanderFormats.h"
#include "diskcommander/CopyRules.h"
#include "SevenZipFixtures.h"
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

void expectRefused(const std::string& path, const char* reason = "No readable filesystem")
{
    pom2::DiskCatalog c;
    std::string error;
    expect(!c.open(path, error) && error.rfind(reason, 0) == 0 && c.files().empty(),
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

void place(Bytes& disk, std::size_t block, const Bytes& part)
{
    if (disk.size() < block * 512 + part.size()) disk.resize(block * 512 + part.size());
    std::copy(part.begin(), part.end(), disk.begin() + static_cast<std::ptrdiff_t>(block * 512));
}

void le32(Bytes& b, std::size_t at, uint32_t v) { for (int i = 0; i < 4; ++i) b[at + std::size_t(i)] = uint8_t(v >> (8 * i)); }
void be32(Bytes& b, std::size_t at, uint32_t v) { for (int i = 0; i < 4; ++i) b[at + std::size_t(i)] = uint8_t(v >> (24 - 8 * i)); }

struct AppleEntry { const char *name, *type; uint32_t start, blocks; };

Bytes appleMap(const std::vector<AppleEntry>& entries)
{
    Bytes disk(64 * 512, 0);
    disk[0] = 'E'; disk[1] = 'R'; disk[2] = 2;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const std::size_t at = (i + 1) * 512;
        disk[at] = 'P'; disk[at + 1] = 'M';
        be32(disk, at + 4, uint32_t(entries.size()));
        be32(disk, at + 8, entries[i].start);
        be32(disk, at + 12, entries[i].blocks);
        std::strcpy(reinterpret_cast<char*>(&disk[at + 16]), entries[i].name);
        std::strcpy(reinterpret_cast<char*>(&disk[at + 48]), entries[i].type);
    }
    return disk;
}

// Opens the partition `name` of the disk as the panel does.
void expectPartition(const pom2::DiskCatalog& disk, const std::string& name, const std::string& what)
{
    const auto* file = find(disk, name);
    if (!expect(file && file->readable && disk.canOpen(*file), what + ": partition " + name)) return;
    Bytes bytes;
    std::string leaf, error;
    pom2::DiskCatalog inner;
    expect(disk.readForOpening(*file, bytes, leaf, error) && inner.openNested(std::move(bytes), leaf, error) &&
           inner.proDisk() && reads(inner, "BIG", bigFile()), what + ": files of " + name + ": " + error);
}

pom2::DiskCatalog opened(const std::string& path)
{
    pom2::DiskCatalog c;
    std::string error;
    expect(pom2::DiskCatalog::supportsPath(path) && c.open(path, error), path + ": " + error);
    return c;
}

void hardDisks()
{
    const auto part = volume(k400);   // 800 blocks
    {   // One volume, as Apple's SCSI card formats a disk: it is the disk.
        auto disk = appleMap({{"Apple", "Apple_partition_map", 1, 63}, {"", "Apple_PRODOS", 64, 800}});
        place(disk, 64, part);
        for (const bool wrapped : {false, true}) {
            const auto c = opened(save(wrapped ? "scsi.2mg" : "scsi.hdv", wrapped ? pom2::commander::twoImg(disk) : disk));
            expect(c.proDisk() && !c.readOnly() && c.place() && c.place()->at == 64 * 512 + (wrapped ? 64u : 0u) &&
                   c.place()->bytes == part.size() && reads(c, "BIG", bigFile()), "one Apple partition is the disk");
        }
    }
    {   // Two, a Macintosh volume that is only listed, and one past the end.
        auto disk = appleMap({{"Apple", "Apple_partition_map", 1, 63}, {"One", "Apple_PRODOS", 64, 800},
                              {"Mac", "Apple_HFS", 864, 100}, {"Two", "Apple_ProDOS", 964, 800},
                              {"Extra", "Apple_Free", 1764, 10}, {"Lost", "Apple_PRODOS", 9000, 800}});
        place(disk, 64, part);
        place(disk, 964, part);
        disk[866 * 512] = 0x42; disk[866 * 512 + 1] = 0x44;
        const auto c = opened(save("apple.hdv", disk));
        expect(c.files().size() == 4 && c.readOnly() && c.viewName(0) == "Partitions", "four partitions listed");
        expectPartition(c, "1 MEDIA", "Apple map");
        expectPartition(c, "3 MEDIA", "Apple map");
        // Where it may be written back; nowhere once the disk is a copy.
        pom2::DiskCatalog three, nested, inner;
        std::string error;
        const auto* file = find(c, "3 MEDIA");
        expect(file && three.openNested(part, "3 MEDIA.po", error) && !three.place(), "opened from a list");
        c.placeInside(*file, three);
        expect(three.place() && three.place()->at == 964 * 512 && c.isAt(*file, *three.place()), "with its place");
        expect(nested.openNested(disk, "apple.hdv", error) && inner.openNested(part, "3 MEDIA.po", error), "a disk in a disk");
        nested.placeInside(*find(nested, "3 MEDIA"), inner);
        expect(!inner.place() && nested.readOnly(), "has no place in a host file");
        const auto* mac = find(c, "2 Mac");
        const auto* lost = find(c, "4 Lost");
        expect(mac && !mac->readable && mac->note.find("HFS") != std::string::npos, "the HFS volume says what it is");
        expect(lost && !lost->readable, "a partition past the end is only listed");
    }
    {   // The ninth partition starts the second table.
        Bytes disk(256 * 512, 0);
        disk[0] = 0xCA; disk[1] = 0xCC; disk[0x0C] = 1; disk[0x0D] = 1;
        le32(disk, 0x20, 256); le32(disk, 0x40, 0x01000000u | 800);   // the high byte is no size
        le32(disk, 0x80, 1056); le32(disk, 0xA0, 800);
        place(disk, 256, part);
        place(disk, 1056, part);
        const auto c = opened(save("microdrive.po", disk));
        expect(c.files().size() == 2, "MicroDrive: two partitions");
        expectPartition(c, "1 MEDIA", "MicroDrive");
        expectPartition(c, "2 MEDIA", "MicroDrive");
    }
    {
        Bytes disk(3 * 512, 0);
        std::memcpy(disk.data(), "Parsons Engin.", 14);
        disk[15] = 2;
        le32(disk, 0x20, 3); le32(disk, 0x24, 800);
        le32(disk, 0x30, 803); le32(disk, 0x34, 800);
        std::memcpy(&disk[512 + 64], "SECOND", 6);
        place(disk, 3, part);
        disk.resize(1603 * 512);   // the second one was never formatted
        const auto c = opened(save("focus.hdv", disk));
        expectPartition(c, "1 MEDIA", "FocusDrive");
        const auto* empty = find(c, "2 SECOND");
        expect(empty && !empty->readable, "FocusDrive: an empty partition keeps its name");
    }
    {   // No map: a volume every 32 MB. 160 MB, written sparse.
        const auto path = dir() / "cffa.hdv";
        {
            std::ofstream out(path, std::ios::binary);
            for (const std::streamoff at : {0, 1, 3}) {
                out.seekp(at * (32 << 20));
                out.write(reinterpret_cast<const char*>(part.data()), std::streamsize(part.size()));
            }
        }
        std::error_code ec;
        fs::resize_file(path, std::uintmax_t{160} << 20, ec);
        if (!ec) {
            const auto c = opened(pom2::utf8(path));
            expect(c.files().size() == 3 && c.readOnly(), "CFFA: three volumes");
            expectPartition(c, "3 MEDIA", "CFFA");
        }
        fs::remove(path, ec);
    }
}

Bytes dosDisk()
{
    std::string error;
    Bytes image(143360, 0);
    auto* v = &image[17 * 4096];
    v[1] = 17; v[2] = 15; v[3] = 3; v[6] = 254; v[0x27] = 122; v[0x30] = 17; v[0x31] = 1;
    v[0x34] = 35; v[0x35] = 16; v[0x37] = 1;
    for (int t = 3; t < 35; ++t) if (t != 17) v[0x38 + t * 4] = v[0x39 + t * 4] = 0xFF;
    for (int s = 15; s > 1; --s) { image[(17 * 16 + std::size_t(s)) * 256 + 1] = 17; image[(17 * 16 + std::size_t(s)) * 256 + 2] = uint8_t(s - 1); }
    pom2::dos33fs::Dos33Disk disk;
    expect(disk.open(image, pom2::dos33fs::SectorOrder::Dos, error), "the DOS disk opens: " + error);
    expect(disk.writeFile("SMALL", pom2::dos33fs::FileType::Binary, smallFile(), 0x2000, error), "a DOS file: " + error);
    return disk.image();
}

void unusualDisks()
{
    const auto dos = dosDisk();
    expect(!opened(save("plain.dsk", dos)).readOnly(), "a standard DOS disk stays writable");
    // Numbers met on real disks: 32 or 40 tracks, the sector size with its
    // bytes swapped, a DOS 3.2 VTOC, no pair count.
    const std::vector<std::vector<std::pair<int, int>>> odd{
        {{0x34, 32}}, {{0x34, 40}}, {{0x36, 1}, {0x37, 0}}, {{0x35, 13}, {0x03, 2}}, {{0x27, 0xA1}}};
    for (const auto& change : odd) {
        auto image = dos;
        for (const auto& [at, value] : change) image[std::size_t(17 * 4096 + at)] = uint8_t(value);
        for (const bool blocks : {false, true}) {
            const auto c = opened(save(blocks ? "odd.po" : "odd.dsk",
                                       blocks ? pom2::prodosfs::dosOrderToBlockOrder(image) : image));
            expect(c.dosDisk() && c.readOnly() && !c.warning().empty() && reads(c, "SMALL", smallFile()),
                   "an unusual VTOC reads, to read only");
        }
        // The same numbers with no catalog behind them are no DOS disk.
        std::fill(image.begin() + 17 * 4096 + 256, image.begin() + 18 * 4096, uint8_t{0});
        expectRefused(save("odd.dsk", image));
    }

    // Short and long: what is there reads, what is not is listed as such.
    const auto pro = volume(143360);
    for (const auto& [ext, whole] : {std::pair<std::string, Bytes>{".dsk", dos}, {".po", pro}}) {
        for (const int by : {-2, -450, 128}) {
            auto image = whole;
            image.resize(std::size_t(int(image.size()) + by));
            const auto c = opened(save("odd_size" + ext, image));
            expect(c.readOnly() && reads(c, "SMALL", smallFile()), "an image " + std::to_string(by) + " bytes off reads");
            expect(c.warning().find(by < 0 ? "too short" : "too long") != std::string::npos, "and says so");
        }
    }
    {
        auto image = pro;   // BIG runs over the cut
        image.resize(100 * 512);
        const auto path = save("half.po", image);
        expectRefused(path);   // under half a disk
        image = volume(k800);
        image.resize(image.size() / 2 + 512);
        const auto c = opened(save("half800.po", image));
        expect(c.readOnly() && reads(c, "BIG", bigFile()), "a long 3.5\" image cut in its free space");
        auto cut = volume(143360);
        pom2::prodosfs::ProDOSDisk full;
        std::string error;
        expect(full.open(cut, error) && full.writeFile("LAST", 6, 0, bigFile(), error), "a last file: " + error);
        cut = full.image();
        cut.resize(200 * 512);
        const auto d = opened(save("cut.po", cut));
        const auto* last = find(d, "LAST");
        expect(reads(d, "BIG", bigFile()) && last && !last->readable && d.missingSectors() == 160,
               "a file past the cut is listed, not read");
    }

    // A hybrid: ProDOS on the first tracks, DOS on the rest (track 17 catalog).
    {
        auto image = dos;
        const auto blocks = pom2::prodosfs::dosOrderToBlockOrder(image);
        auto both = blocks;
        std::copy(pro.begin(), pro.begin() + 7 * 512, both.begin());
        both[2 * 512 + 4 + 0x25] = 0x18;
        both[2 * 512 + 4 + 0x26] = 1;
        auto* sub = &both[2 * 512 + 4 + 39];   // an entry that leads out of the volume
        std::memset(sub, 0, 39);
        sub[0] = 0xD3; std::memcpy(sub + 1, "SUB", 3); sub[0x10] = 0x0F; sub[0x11] = 0xDC; sub[0x12] = 0xDC;
        const auto c = opened(save("hybrid.dsk", pom2::prodosfs::blockOrderToDosOrder(both)));
        expect(c.dosDisk() && c.readOnly() && reads(c, "SMALL", smallFile()) &&
               c.warning().find("ProDOS: ") != std::string::npos, "the sound half of a hybrid disk reads");
    }
}

uint32_t crc32(const Bytes& data)
{
    uint32_t crc = ~0u;
    for (const auto b : data) {
        crc ^= b;
        for (int i = 0; i < 8; ++i) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0);
    }
    return ~crc;
}

// [B] PKWARE APPNOTE § 4.3: local headers and data, central directory, its end;
// every member stored.
Bytes zip(const std::vector<std::pair<std::string, Bytes>>& files, bool damaged = false)
{
    const auto put = [](Bytes& b, uint32_t v, int n) { for (int i = 0; i < n; ++i) b.push_back(uint8_t(v >> (8 * i))); };
    Bytes out, directory;
    for (const auto& file : files) {
        const std::string& name = file.first;
        const Bytes& data = file.second;   // no structured binding: C++17 lambdas cannot capture one
        const auto offset = uint32_t(out.size());
        const auto common = [&](Bytes& b) {
            put(b, 20, 2); put(b, 0, 2); put(b, 0, 2); put(b, 0, 4);
            put(b, crc32(data) ^ (damaged ? 1u : 0u), 4);
            put(b, uint32_t(data.size()), 4); put(b, uint32_t(data.size()), 4);
            put(b, uint32_t(name.size()), 2); put(b, 0, 2);
        };
        put(out, 0x04034B50, 4);
        common(out);
        out.insert(out.end(), name.begin(), name.end());
        out.insert(out.end(), data.begin(), data.end());
        put(directory, 0x02014B50, 4); put(directory, 20, 2);
        common(directory);
        put(directory, 0, 2); put(directory, 0, 2); put(directory, 0, 2); put(directory, 0, 4); put(directory, offset, 4);
        directory.insert(directory.end(), name.begin(), name.end());
    }
    const auto at = uint32_t(out.size());
    out.insert(out.end(), directory.begin(), directory.end());
    put(out, 0x06054B50, 4); put(out, 0, 4); put(out, uint32_t(files.size()), 2); put(out, uint32_t(files.size()), 2);
    put(out, uint32_t(directory.size()), 4); put(out, at, 4); put(out, 0, 2);
    return out;
}

// [B] RFC 1952 § 2.3, one member; RFC 1951 § 3.2.4, stored blocks.
Bytes gzip(const Bytes& data)
{
    Bytes out{0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 3};
    for (std::size_t at = 0; at < data.size();) {
        const auto n = std::min<std::size_t>(data.size() - at, 65535);
        out.push_back(at + n == data.size());
        for (const auto v : {uint32_t(n), uint32_t(~n)}) { out.push_back(uint8_t(v)); out.push_back(uint8_t(v >> 8)); }
        out.insert(out.end(), data.begin() + std::ptrdiff_t(at), data.begin() + std::ptrdiff_t(at + n));
        at += n;
    }
    for (const auto v : {crc32(data), uint32_t(data.size())})
        for (int i = 0; i < 4; ++i) out.push_back(uint8_t(v >> (8 * i)));
    return out;
}

// CommanderTransfer.cpp's rules, held without a panel.
void copyRules()
{
    using namespace pom2::copyrules;
    expect(denseBlocks(0) == 1 && denseBlocks(512) == 1 && denseBlocks(513) == 3 &&
           denseBlocks(131072) == 257 && denseBlocks(131073) == 260, "a dense file's blocks");
    pom2::DiskCatalog::File row;
    row.size = 0xFFFFFF; row.storage = 3; row.blocks = 5;
    expect(isSparse(row), "five blocks for 16 MB is a sparse file");
    row.size = 513; row.storage = 2; row.blocks = 3;
    expect(!isSparse(row), "a dense sapling is not");
    row.storage = 0; row.blocks = 1;
    expect(!isSparse(row), "nor a file of another system");
    // DOS 3.3 gives a relocatable file back by sectors, and a text without its last $00s.
    Bytes rel(300, 7), stored = rel, text{'A', 'B', 0, 0};
    stored.resize(512, 0);
    expect(sameOnDos33(stored, rel) && sameOnDos33({'A', 'B'}, text), "only zeros are added or lost");
    stored[400] = 1;
    expect(!sameOnDos33(stored, rel) && !sameOnDos33({'A'}, text), "anything else is a failed copy");
}

void hostArchives()
{
    const auto disk = volume(143360);
    for (const auto& path : {save("one.zip", zip({{"games/One.po", disk}, {"__MACOSX/games/._One.po", Bytes(9)}})),
                             save("two.po.gz", gzip(disk)),
                             save("three.zip", zip({{"three.po.gz", gzip(disk)}}))}) {
        const auto c = opened(path);
        expect(c.proDisk() && c.readOnly() && reads(c, "BIG", bigFile()), path + " is the disk in it");
    }
    {
        const auto c = opened(save("several.zip", zip({{"A.po", disk}, {"B.dsk", dosDisk()}, {"docs/READ.TXT", smallFile()},
                                                       {"PIC#062000", smallFile()}})));
        expect(c.files().size() == 5 && c.viewName(0) == "Zip", "every member of a zip is listed");
        const auto* b = find(c, "B.dsk");
        const auto* text = find(c, "docs/READ.TXT");
        const auto* pic = find(c, "PIC");
        expect(b && c.canOpen(*b) && text && text->type == 4 && pic && pic->type == 6 && pic->aux == 0x2000 &&
               reads(c, "PIC", smallFile()), "with its type, by its tag or its extension");
        expect(text->access == 0xE3 && pic->access == 0xE3 && text->hostFile,
               "a zip's files are unlocked, and their text is the host's");
        expectPartition(c, "A.po", "zip");
    }
    {
        const auto c = opened(save("bad.zip", zip({{"A.po", disk}}, true)));
        const auto* a = find(c, "A.po");
        expect(a && !a->readable && !a->note.empty(), "a member that fails its CRC is only listed");
    }
    {   // One that fails is charged too, or each member could ask for the whole budget again.
        pom2::ArchiveCatalog archive;
        std::string error;
        const Bytes b(300, 1);
        const bool open = archive.open(zip({{"A", b}, {"B", b}, {"C", Bytes(50, 1)}}, true), "x.zip", error, true, 400);
        expect(open && archive.members.size() == 3 && archive.members[1].note.find("too large") != std::string::npos &&
               archive.members[2].note.find("too large") == std::string::npos, "a failed member spends its declared size");
    }
    for (const auto* archive : {&pom2test::kSevenZipLzma, &pom2test::kSevenZipLzma2, &pom2test::kSevenZipPpmd}) {
        const auto c = opened(save("game.7z", *archive));
        const auto* text = find(c, "GAME/README.TXT");
        const auto* folder = find(c, "GAME");
        expect(c.viewName(0) == "7z" && c.files().size() == 4 && folder && folder->directory && text && text->type == 4 &&
               reads(c, "GAME/README.TXT", {'h', 'e', 'l', 'l', 'o'}) &&
               reads(c, "GAME/Side B.dsk", pom2test::sevenZipFixtureDisk('B')), "a 7z is listed and read");
    }
    {
        const auto c = opened(save("bzip2.7z", pom2test::kSevenZipBzip2));
        const auto* side = find(c, "GAME/Side A.dsk");
        expect(side && !side->readable && !side->note.empty(), "a 7z method that is not read is only listed");
    }
    {   // An empty CP/M disk, as New image makes it, whatever its name says.
        const auto c = opened(save("empty.dsk", Bytes(143360, 0xE5)));
        expect(c.cpmDisk() && c.files().empty() && c.freeSpace(0) == "126 KB free", "a new CP/M disk: " + c.freeSpace(0));
    }
    auto cut = gzip(disk);
    cut.resize(cut.size() / 2);
    expectRefused(save("cut.gz", cut), "Gzip");
}

}  // namespace

// The name says DOS order, a Pascal volume header at ProDOS's block 2 says not.
void pascalOrder()
{
    using Order = DiskImage::SectorOrder;
    const auto orderOf = [](const std::string& name, std::size_t at, uint8_t next) {
        Bytes image(143360, 0);
        const Bytes header{0, 0, next, 0, 0, 0, 6, 'A', 'P', 'P', 'L', 'E', '1', 0, 0x18, 1};
        if (at) std::copy(header.begin(), header.end(), image.begin() + std::ptrdiff_t(at));
        DiskImage disk;
        expect(disk.loadFile(save(name, image)), "the Pascal image loads");
        return disk.getSectorOrder();
    };
    expect(orderOf("pascal1.dsk", 0x400, 6) == Order::ProDOS, "a ProDOS-order Pascal .dsk");
    expect(orderOf("pascal2.po", 0xB00, 6) == Order::Dos33, "a DOS-order Pascal .po");
    expect(orderOf("pascal3.dsk", 0xB00, 6) == Order::Dos33 && orderOf("pascal4.po", 0x400, 6) == Order::ProDOS,
           "honest names stay");
    expect(orderOf("pascal5.dsk", 0x400, 7) == Order::Dos33 && orderOf("pascal6.dsk", 0, 6) == Order::Dos33,
           "no such header: the name decides");
}

int main()
{
    std::error_code ec;
    fs::remove_all(dir(), ec);
    fs::create_directories(dir(), ec);
    volumes();
    damaged();
    noFilesystem();
    trackDumps();
    hardDisks();
    unusualDisks();
    copyRules();
    pascalOrder();
    hostArchives();
    if (failures) {
        std::printf("disk_catalog_media: %d failure(s)\n", failures);
        return 1;
    }
    fs::remove_all(dir(), ec);
    std::printf("disk_catalog_media: OK\n");
    return 0;
}
