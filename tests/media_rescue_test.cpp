// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// media_rescue — a disk whose last save fails when its owner is destroyed
// (the quit, a headless run's end, a libretro unload, an SDK Core going) is
// written to a RESCUE COPY instead of dying with the process (MediaRescue.h):
// beside the image when that folder takes it, under the host's fallback
// folder when it does not, and the next launch is told where.
//
// The saves are made to fail without chmod, so the test means the same as
// root, in a container and on Windows:
//   * "the folder cannot take a file": the image's folder is replaced by a
//     regular FILE of the same name — every write under it fails;
//   * "the save fails, the folder is fine": a sector image (or a hard-disk
//     image) whose file was deleted — refused by policy, as pinned by
//     disk_writeback_smoke / block_autosave — or a 3.5" image whose path is
//     now a directory, which no rename can replace.
// Each case fails without the fix: no rescue file, no notice.

#include "Block512Backing.h"
#include "Disk35Image.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "EmulationController.h"
#include "MediaRescue.h"
#include "ProDOSHardDiskCard.h"
#include "SmartPort35Unit.h"
#include "Utf8Path.h"

#include <cassert>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

void writeFile(const fs::path& p, const std::vector<uint8_t>& data)
{
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    assert(f.good());
}

std::vector<uint8_t> readFile(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

std::vector<uint8_t> dskPattern(uint8_t seed)
{
    std::vector<uint8_t> bytes(DiskImage::kBytesPerImage);
    for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<uint8_t>(i * 13 + seed);
    return bytes;
}

std::vector<uint8_t> trackBytes(const std::vector<uint8_t>& dsk, int t)
{
    const size_t off = static_cast<size_t>(t) * 16 * 256;
    if (dsk.size() < off + 16 * 256) return {};
    return {dsk.begin() + static_cast<std::ptrdiff_t>(off),
            dsk.begin() + static_cast<std::ptrdiff_t>(off + 16 * 256)};
}

/// The rescue copies in `dir` whose name starts with `stem` + ".guest-".
std::vector<fs::path> rescuesIn(const fs::path& dir, const std::string& stem)
{
    std::vector<fs::path> out;
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return out;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        const std::string name = pom2::utf8(e.path().filename());
        if (name.rfind(stem + ".guest-", 0) == 0) out.push_back(e.path());
    }
    return out;
}

/// The image's folder becomes a regular file: nothing can be written under it.
void folderBecomesAFile(const fs::path& folder)
{
    fs::remove_all(folder);
    writeFile(folder, {'n', 'o', 't', ' ', 'a', ' ', 'd', 'i', 'r'});
}

struct TempRoot {
    fs::path dir;
    TempRoot() {
        dir = fs::temp_directory_path() / ("pom2_media_rescue_" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
    }
    ~TempRoot() {
        std::error_code ec;
        fs::remove_all(dir, ec);
        pom2::setMediaRescueFallbackDir({});
        pom2::setMediaRescueNoticeFile({});
    }
};

bool noticePathsRoundTrip(const fs::path& notice)
{
    const std::string noticePath = pom2::utf8(notice);
    pom2::setMediaRescueNoticeFile(noticePath);
    std::ofstream(notice, std::ios::binary)
        << "legacy.guest.dsk\tlegacy.dsk\r\n";
    const pom2::MediaRescueEntry expected{
        u8"écran\t2\nretour\r\\copie.guest.dsk", u8"source\t\n\r\\original.é"};
    assert(pom2::recordMediaRescueNotice(expected));
    const auto entries = pom2::takeMediaRescueNotices(noticePath);
    pom2::setMediaRescueNoticeFile({});
    std::fprintf(stderr, "Rescue notices: %zu records for 2 disks\n", entries.size());
    return entries.size() == 2 &&
        entries[0].rescue == "legacy.guest.dsk" && entries[0].image == "legacy.dsk" &&
        entries[1].rescue == expected.rescue && entries[1].image == expected.image &&
        !fs::exists(notice);
}

bool concurrentRescuesKeepEveryCopy(const fs::path& dir)
{
    fs::create_directory(dir);
    const auto image = dir / "concurrent.dsk";
    const auto original = dskPattern(0);
    writeFile(image, original);
    constexpr size_t count = 8;
    std::array<std::thread, count> workers;
    std::array<pom2::MediaRescueResult, count> results;
    std::promise<void> start;
    const auto ready = start.get_future().share();
    for (size_t i = 0; i < count; ++i) {
        workers[i] = std::thread([&, i, ready] {
            const auto payload = dskPattern(static_cast<uint8_t>(i + 1));
            ready.wait();
            results[i] = pom2::rescueMediumBytes(pom2::utf8(image), payload, {}, {},
                                                 "test", "final save failed");
        });
    }
    start.set_value();
    for (auto& worker : workers) worker.join();

    size_t written = 0;
    for (const auto& result : results)
        if (result.written) ++written;
    std::fprintf(stderr, "Concurrent rescues: %zu success(es) out of %zu\n", written, count);
    if (written != count || readFile(image) != original ||
        rescuesIn(dir, "concurrent").size() != count) return false;
    for (size_t i = 0; i < count; ++i)
        if (readFile(pom2::fsPath(results[i].path)) != dskPattern(static_cast<uint8_t>(i + 1)))
            return false;
    return true;
}

}  // namespace

int main()
{
    TempRoot root;
    const fs::path directoryNotice = root.dir / "notice-directory";
    fs::create_directory(directoryNotice);
    const auto noNotice = pom2::takeMediaRescueNotices(pom2::utf8(directoryNotice));
    const bool keptDirectory = noNotice.empty() && fs::is_directory(directoryNotice);
    const fs::path anonymousFolder = root.dir / "anonymous" / "copies";
    const std::vector<uint8_t> anonymous{0x42, 0x17};
    pom2::setMediaRescueFallbackDir(pom2::utf8(anonymousFolder));
    const auto savedAnonymous = pom2::rescueMediumBytes({}, anonymous, ".po", {}, "test", "no source path");
    const bool wroteAnonymous = savedAnonymous.written &&
        pom2::fsPath(savedAnonymous.path).parent_path() == anonymousFolder &&
        readFile(pom2::fsPath(savedAnonymous.path)) == anonymous;
    if (!keptDirectory) std::fprintf(stderr, "FAIL: a directory was removed as a notice file\n");
    if (!wroteAnonymous) std::fprintf(stderr, "FAIL: the fallback folder was not made for an unnamed image\n");
    assert(keptDirectory && wroteAnonymous);
    const bool pathsPreserved = noticePathsRoundTrip(root.dir / "format-test.txt");
    const bool copiesPreserved = concurrentRescuesKeepEveryCopy(root.dir / "concurrent");
    assert(pathsPreserved);
    assert(copiesPreserved);
    {   // A name the file system has no room to add `.guest-<date>` to: the
        // copy is made all the same, its name cut between two characters.
        std::string longName;
        while (longName.size() < 240) longName += "\xE3\x82\xB2";          // "ge", 3 bytes
        const auto kept = pom2::rescueMediumBytes(pom2::utf8(root.dir / pom2::fsPath(longName + ".po")), anonymous,
                                                  ".po", {}, "test", "the disk is gone");
        assert(kept.written && readFile(pom2::fsPath(kept.path)) == anonymous);
        assert(pom2::utf8(pom2::fsPath(kept.path).filename()).rfind(longName.substr(0, 180) + ".guest-", 0) == 0);
    }
    const fs::path unsaved = root.dir / "userdata" / "unsaved-media";
    const fs::path notice  = unsaved / "pending-notice.txt";
    pom2::setMediaRescueFallbackDir(pom2::utf8(unsaved));
    pom2::setMediaRescueNoticeFile(pom2::utf8(notice));

    DiskImage donor;
    const fs::path donorPath = root.dir / "donor.dsk";
    const auto donorBytes = dskPattern(0x5A);
    writeFile(donorPath, donorBytes);
    assert(donor.loadFile(pom2::utf8(donorPath)));

    // ── 1. Disk II sector image, its folder now unwritable → fallback ──────
    {
        const fs::path folder = root.dir / "case1";
        fs::create_directories(folder);
        const fs::path image = folder / "games.dsk";
        const auto original = dskPattern(0x11);
        writeFile(image, original);
        auto card = std::make_unique<DiskIICard>(6);
        assert(card->insertDisk(0, pom2::utf8(image)));
        card->driveImage(0).setWriteBackEnabled(true);
        for (int n = 0; n < DiskImage::kNibblesPerTrack; ++n)
            card->driveImage(0).writeNibbleAt(5, n, donor.nibbleAt(5, n));
        assert(card->driveImage(0).hasUnsavedChanges());
        folderBecomesAFile(folder);
        card.reset();   // the last owner: its save fails, the rescue runs

        const auto found = rescuesIn(unsaved, "games");
        assert(found.size() == 1);
        assert(pom2::utf8(found[0].extension()) == ".dsk");
        const auto rescued = readFile(found[0]);
        assert(rescued.size() == DiskImage::kBytesPerImage);
        // The guest's disk: track 5 as the guest wrote it, the rest as read.
        assert(trackBytes(rescued, 5) == trackBytes(donorBytes, 5));
        for (int t : {0, 4, 6, 17, 34}) assert(trackBytes(rescued, t) == trackBytes(original, t));
        // The notice for the next launch names it, once.
        const auto entries = pom2::takeMediaRescueNotices(pom2::utf8(notice));
        assert(entries.size() == 1);
        assert(entries[0].rescue == pom2::utf8(found[0]));
        assert(entries[0].image == pom2::utf8(image));
        assert(!fs::exists(notice));
        assert(pom2::takeMediaRescueNotices(pom2::utf8(notice)).empty());
        fs::remove(found[0]);
        std::printf("media_rescue: Disk II .dsk, folder unwritable -> user-data copy OK\n");
    }

    // ── 2. Disk II sector image deleted (refused by policy) → sibling ──────
    {
        const fs::path folder = root.dir / "case2";
        fs::create_directories(folder);
        const fs::path image = folder / "work.dsk";
        writeFile(image, dskPattern(0x22));
        auto card = std::make_unique<DiskIICard>(6);
        assert(card->insertDisk(0, pom2::utf8(image)));
        card->driveImage(0).setWriteBackEnabled(true);
        for (int n = 0; n < DiskImage::kNibblesPerTrack; ++n)
            card->driveImage(0).writeNibbleAt(9, n, donor.nibbleAt(9, n));
        // A directory in its place: no rename replaces it, so the final save
        // fails (a file merely removed is written again whole, 2026-12-17).
        fs::remove(image);
        fs::create_directory(image);
        card.reset();

        const auto found = rescuesIn(folder, "work");
        assert(found.size() == 1);
        assert(pom2::utf8(found[0].extension()) == ".dsk");
        const auto rescued = readFile(found[0]);
        // Decoded from the whole surface: the file it would have been laid
        // over is gone.
        assert(trackBytes(rescued, 9) == trackBytes(donorBytes, 9));
        assert(trackBytes(rescued, 0) == trackBytes(dskPattern(0x22), 0));
        assert(fs::is_directory(image));               // the image is not recreated
        assert(rescuesIn(unsaved, "work").empty());     // nothing under user data
        assert(pom2::takeMediaRescueNotices(pom2::utf8(notice)).size() == 1);
        std::printf("media_rescue: Disk II .dsk unsaveable -> sibling copy OK\n");
    }

    // ── 3. Hard-disk image (HDV card) gone → sibling; folder gone → user data
    {
        const fs::path folder = root.dir / "case3";
        fs::create_directories(folder);
        const fs::path image = folder / "volume.hdv";
        writeFile(image, std::vector<uint8_t>(64 * 512, 0x00));
        std::vector<uint8_t> block(512, 0xB7);
        {
            auto card = std::make_unique<ProDOSHardDiskCard>(7);
            assert(card->loadImage(pom2::utf8(image)));
            card->blockBacking()->setWriteBackEnabled(true);
            assert(card->blockBacking()->writeBlock(3, block.data()));
            fs::remove(image);
            assert(!card->saveDirty());   // as the host's quit flush finds it
            card.reset();
        }
        auto found = rescuesIn(folder, "volume");
        assert(found.size() == 1);
        auto rescued = readFile(found[0]);
        assert(rescued.size() == 64 * 512);
        assert(rescued[3 * 512] == 0xB7 && rescued[3 * 512 + 511] == 0xB7 && rescued[0] == 0);
        assert(pom2::takeMediaRescueNotices(pom2::utf8(notice)).size() == 1);

        const fs::path folder2 = root.dir / "case3b";
        fs::create_directories(folder2);
        const fs::path image2 = folder2 / "big.2mg";
        // A 2IMG: the copy is the bare volume (as a diverted save writes it).
        std::vector<uint8_t> twoImg(64, 0);
        const char magic[] = "2IMGPOM2";
        for (int i = 0; i < 8; ++i) twoImg[static_cast<size_t>(i)] = static_cast<uint8_t>(magic[i]);
        twoImg[8]  = 64;                        // header size
        twoImg[10] = 1;                         // version
        twoImg[12] = 1;                         // ProDOS order
        twoImg[20] = 64;                        // block count
        twoImg[24] = 64;                        // data offset
        twoImg[29] = 0x80;                      // data length = 0x8000
        twoImg.resize(64 + 64 * 512, 0);
        writeFile(image2, twoImg);
        {
            auto card = std::make_unique<ProDOSHardDiskCard>(7);
            assert(card->loadImage(pom2::utf8(image2)));
            card->blockBacking()->setWriteBackEnabled(true);
            assert(card->blockBacking()->writeBlock(1, block.data()));
            folderBecomesAFile(folder2);
            card.reset();
        }
        found = rescuesIn(unsaved, "big");
        assert(found.size() == 1);
        assert(pom2::utf8(found[0].extension()) == ".hdv");
        rescued = readFile(found[0]);
        assert(rescued.size() == 64 * 512 && rescued[512] == 0xB7 && rescued[0] == 0);
        assert(pom2::takeMediaRescueNotices(pom2::utf8(notice)).size() == 1);
        fs::remove(found[0]);
        std::printf("media_rescue: HDV gone -> sibling, 2IMG folder gone -> bare volume under user data OK\n");
    }

    // ── 4. 3.5": a SmartPort unit (sibling) and the //c+ drive (user data) ─
    {
        const fs::path folder = root.dir / "case4";
        fs::create_directories(folder);
        const fs::path image = folder / "unidisk.po";
        writeFile(image, std::vector<uint8_t>(pom2::Disk35Image::kBytesPerImage, 0));
        std::vector<uint8_t> block(512, 0x35);
        {
            auto unit = std::make_unique<pom2::SmartPort35Unit>();
            assert(unit->loadImage(pom2::utf8(image)));
            unit->image().setWriteBackEnabled(true);
            assert(unit->writeBlock(10, block.data()));
            // No rename can replace a directory: the save fails, the folder
            // still takes a new file.
            fs::remove(image);
            fs::create_directory(image);
            unit.reset();
        }
        auto found = rescuesIn(folder, "unidisk");
        assert(found.size() == 1);
        auto rescued = readFile(found[0]);
        assert(rescued.size() == pom2::Disk35Image::kBytesPerImage);
        assert(rescued[10 * 512] == 0x35 && rescued[11 * 512] == 0);
        assert(pom2::takeMediaRescueNotices(pom2::utf8(notice)).size() == 1);

        const fs::path folder2 = root.dir / "case4b";
        fs::create_directories(folder2);
        const fs::path image2 = folder2 / "internal.po";
        writeFile(image2, std::vector<uint8_t>(pom2::Disk35Image::kBytesPerImage, 0));
        {
            EmulationController c;
            auto& img = c.disk35Internal();
            img.setWriteBackEnabled(true);
            assert(img.loadFile(pom2::utf8(image2)));
            assert(img.writeBlock(2, block.data()));
            folderBecomesAFile(folder2);
        }   // ~EmulationController: the onboard drives' last owner
        found = rescuesIn(unsaved, "internal");
        assert(found.size() == 1);
        rescued = readFile(found[0]);
        assert(rescued.size() == pom2::Disk35Image::kBytesPerImage && rescued[2 * 512] == 0x35);
        assert(pom2::takeMediaRescueNotices(pom2::utf8(notice)).size() == 1);
        fs::remove(found[0]);
        std::printf("media_rescue: 3.5\" SmartPort unit -> sibling, //c+ drive -> user data OK\n");
    }

    // ── 5. The last save succeeds: no copy, no notice ─────────────────────
    {
        const fs::path folder = root.dir / "case5";
        fs::create_directories(folder);
        const fs::path image = folder / "fine.dsk";
        writeFile(image, dskPattern(0x33));
        auto card = std::make_unique<DiskIICard>(6);
        assert(card->insertDisk(0, pom2::utf8(image)));
        card->driveImage(0).setWriteBackEnabled(true);
        for (int n = 0; n < DiskImage::kNibblesPerTrack; ++n)
            card->driveImage(0).writeNibbleAt(12, n, donor.nibbleAt(12, n));
        card.reset();
        assert(trackBytes(readFile(image), 12) == trackBytes(donorBytes, 12));   // saved
        assert(rescuesIn(folder, "fine").empty());
        assert(!fs::exists(notice));
        std::size_t inUserData = 0;
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(unsaved, ec)) { (void)e; ++inUserData; }
        assert(inUserData == 0);
        std::printf("media_rescue: a save that lands leaves no copy and no notice OK\n");
    }

    // ── 6. Nowhere to write: said, and nothing recorded ───────────────────
    {
        pom2::setMediaRescueFallbackDir({});
        const fs::path folder = root.dir / "case6";
        fs::create_directories(folder);
        const fs::path image = folder / "lost.dsk";
        writeFile(image, dskPattern(0x44));
        DiskImage img;
        assert(img.loadFile(pom2::utf8(image)));
        img.setWriteBackEnabled(true);
        for (int n = 0; n < DiskImage::kNibblesPerTrack; ++n) img.writeNibbleAt(1, n, donor.nibbleAt(1, n));
        folderBecomesAFile(folder);
        assert(!img.saveDirty());
        assert(img.rescueUnsaved("test").empty());
        assert(img.hasUnsavedChanges());              // nothing retired
        assert(!fs::exists(notice));
        std::printf("media_rescue: no folder to write into -> nothing recorded OK\n");
    }

    std::printf("media_rescue: all OK\n");
    return 0;
}
