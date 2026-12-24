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
//   * "the save fails, the folder is fine": a hard-disk image whose file was
//     deleted — refused by policy, as pinned by block_autosave.
// A floppy whose file was deleted is written again whole (2026-12-17), and
// one whose name now holds a directory is saved to the diverted sibling
// (2026-12-22): cases 2 and 4 pin that nothing is then owed at the end.
// Each rescue case fails without the fix: no rescue file, no notice.
// Case 7 fakes a volume that drops from its mount point (the folder stays,
// now on another file system): nothing is written into it, and the rescue
// goes to user data. Case 8 is its limit: with the image still there, the
// copy beside it is made whatever the folder's volume id says.

#include "TestTempPath.h"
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
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <map>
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

/// Case 7's fake volumes: the folder `mountPoint()` is on volume 1 until
/// `droppedVolume()`; then it reports volume 2 — an empty mount point on the
/// root file system. The files in it report 9 throughout, as on an overlay
/// file system: only the folder's id may be compared. Anything else: 3.
fs::path& mountPoint() { static fs::path p; return p; }
std::atomic<bool>& droppedVolume() { static std::atomic<bool> b{false}; return b; }
bool fakeVolume(const fs::path& p, std::uint64_t& id)
{
    std::error_code ec;
    const fs::path spelled = fs::weakly_canonical(p, ec);
    if (spelled == mountPoint())                    id = droppedVolume() ? 2 : 1;
    else if (spelled.parent_path() == mountPoint()) id = 9;
    else                                            id = 3;
    return true;
}

/// Case 8's: each folder has the id given here, its files the same.
std::map<fs::path, std::uint64_t>& folderVolumes()
{
    static std::map<fs::path, std::uint64_t> m;
    return m;
}
bool mappedVolume(const fs::path& p, std::uint64_t& id)
{
    std::error_code ec;
    const fs::path real = fs::weakly_canonical(p, ec);
    for (const fs::path& at : {real, real.parent_path()}) {
        const auto it = folderVolumes().find(at);
        if (it != folderVolumes().end()) { id = it->second; return true; }
    }
    id = 3;
    return true;
}

/// Case 8: the image is THERE, so a copy beside it is never refused, whatever
/// the folder's volume id says (2026-12-23: refused for ever, the guest's
/// writes in RAM alone). `image` is the name mounted, `real` the file itself.
void divertedHardDiskIsSaved(const fs::path& image, const fs::path& real,
                             const fs::path& copyFolder, const std::function<void()>& meanwhile)
{
    const std::string stem = pom2::utf8(image.stem());
    std::vector<uint8_t> block(512, 0xB7);
    writeFile(real, std::vector<uint8_t>(64 * 512, 0x00));
    auto card = std::make_unique<ProDOSHardDiskCard>(7);
    assert(card->loadImage(pom2::utf8(image)));
    card->blockBacking()->setWriteBackEnabled(true);
    assert(card->blockBacking()->writeBlock(2, block.data()));
    writeFile(real, std::vector<uint8_t>(64 * 512, 0x5E));       // another program's
    meanwhile();
    assert(card->saveDirty());
    auto found = rescuesIn(copyFolder, stem);
    assert(found.size() == 1 && readFile(found[0])[2 * 512] == 0xB7);
    assert(!pom2::mediaFolderIsOffVolume(copyFolder));
    // The copy deleted: a fresh, whole one at the next save.
    fs::remove(found[0]);
    block.assign(512, 0xB8);
    assert(card->blockBacking()->writeBlock(3, block.data()));
    if (!card->saveDirty()) assert(card->saveDirty());
    found = rescuesIn(copyFolder, stem);
    assert(found.size() == 1);
    const auto whole = readFile(found[0]);
    assert(whole[2 * 512] == 0xB7 && whole[3 * 512] == 0xB8);
    assert(readFile(real) == std::vector<uint8_t>(64 * 512, 0x5E));   // left alone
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
        dir = pom2test::tempDir() / ("pom2_media_rescue_" + std::to_string(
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

/// A take that died between its rename and its remove left `<notice>.taking`
/// (the single name used until 2026-12-22) or `<notice>.taking-<pid>-<n>`:
/// the next take reads it, never renames over it (bug hunt 2026-12-22).
bool staleTakingsAreRead(const fs::path& dir)
{
    fs::create_directory(dir);
    const fs::path notice = dir / "notice.txt";
    const std::string noticePath = pom2::utf8(notice);
    const auto stale = [&](const char* suffix, const char* rescue, const char* image) {
        fs::path p = notice;
        p += suffix;
        std::ofstream(p, std::ios::binary) << rescue << '\t' << image << '\n';
    };
    // 1. A stale `.taking` and no notice file at all.
    stale(".taking", "old.guest.dsk", "old.dsk");
    const auto alone = pom2::takeMediaRescueNotices(noticePath);
    const bool aloneOk = alone.size() == 1 && alone[0].rescue == "old.guest.dsk" &&
        alone[0].image == "old.dsk" && fs::is_empty(dir);
    // 2. Stale takings of both forms AND a notice file: every entry, once.
    stale(".taking", "a.guest.dsk", "a.dsk");
    stale(".taking-99999-1", "b.guest.po", "b.po");
    pom2::setMediaRescueNoticeFile(noticePath);
    const bool recorded = pom2::recordMediaRescueNotice({"c.guest.woz", "c.woz"});
    pom2::setMediaRescueNoticeFile({});
    const auto all = pom2::takeMediaRescueNotices(noticePath);
    const bool allOk = recorded && all.size() == 3 && all[0].rescue == "a.guest.dsk" &&
        all[1].rescue == "b.guest.po" && all[2].rescue == "c.guest.woz" && fs::is_empty(dir);
    const bool emptyAfter = pom2::takeMediaRescueNotices(noticePath).empty();
    std::fprintf(stderr, "Stale takings: %zu alone, %zu with a notice\n", alone.size(), all.size());
    return aloneOk && allOk && emptyAfter;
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
    const bool takingsRead = staleTakingsAreRead(root.dir / "stale-takings");
    if (!takingsRead) std::fprintf(stderr, "FAIL: a stale .taking notice was lost or not read\n");
    assert(pathsPreserved);
    assert(copiesPreserved);
    assert(takingsRead);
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

    // ── 2. Disk II: a directory where the image was → the sibling ─────────
    // Since 2026-12-22 the save itself DIVERTS there (MediaAutosave.h,
    // mediaFileIsGone: a name holding something that is not a regular file
    // is not "gone" and is never replaced), so nothing is owed at the end:
    // the guest's whole disk is in `work.guest-<time>.dsk` and no rescue, no
    // notice. Until then the save tried to rename over the directory, failed,
    // and the rescue wrote the same sibling.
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
        // A directory in its place (a file merely removed is written again
        // whole, 2026-12-17).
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
        assert(pom2::takeMediaRescueNotices(pom2::utf8(notice)).empty());   // saved: no rescue
        std::printf("media_rescue: Disk II .dsk, a directory in its place -> diverted sibling OK\n");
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
    // The unit's image replaced by a directory: as in case 2, its save
    // diverts to the sibling (2026-12-22) and nothing is owed at the end.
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
            // A directory in its place: never replaced, the folder still
            // takes a new file.
            fs::remove(image);
            fs::create_directory(image);
            unit.reset();
        }
        auto found = rescuesIn(folder, "unidisk");
        assert(found.size() == 1);
        auto rescued = readFile(found[0]);
        assert(rescued.size() == pom2::Disk35Image::kBytesPerImage);
        assert(rescued[10 * 512] == 0x35 && rescued[11 * 512] == 0);
        assert(fs::is_directory(image));
        assert(pom2::takeMediaRescueNotices(pom2::utf8(notice)).empty());   // saved: no rescue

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
        std::printf("media_rescue: 3.5\" SmartPort unit -> diverted sibling, //c+ drive -> user data OK\n");
    }

    // ── 4c. The end of a Windows session: rescued with nothing destroyed ──
    // A card and a //c+ drive, their folder gone; once rescued, neither a
    // second call nor the destructors make another copy.
    {
        const fs::path folder = root.dir / "case4c";
        fs::create_directories(folder);
        const fs::path hdv = folder / "session.hdv", po = folder / "onboard.po";
        writeFile(hdv, std::vector<uint8_t>(64 * 512, 0));
        writeFile(po, std::vector<uint8_t>(pom2::Disk35Image::kBytesPerImage, 0));
        std::vector<uint8_t> block(512, 0x4C);
        {
            EmulationController c;
            c.stop();
            {
                auto st = c.lockState();
                auto card = std::make_unique<ProDOSHardDiskCard>(7);
                assert(card->loadImage(pom2::utf8(hdv)));
                card->setWriteBackEnabled(true);
                assert(card->blockBackings()[0]->writeBlock(3, block.data()));
                st.memory().slotBus().plug(7, std::move(card));
                auto& img = c.disk35Internal();
                img.setWriteBackEnabled(true);
                assert(img.loadFile(pom2::utf8(po)));
                assert(img.writeBlock(2, block.data()));
            }
            folderBecomesAFile(folder);
            c.rescueUnsavedMedia();
            const auto card = rescuesIn(unsaved, "session"), drive = rescuesIn(unsaved, "onboard");
            assert(card.size() == 1 && readFile(card[0])[3 * 512] == 0x4C);
            assert(drive.size() == 1 && readFile(drive[0])[2 * 512] == 0x4C);
            c.rescueUnsavedMedia();
        }
        assert(rescuesIn(unsaved, "session").size() == 1 && rescuesIn(unsaved, "onboard").size() == 1);
        assert(pom2::takeMediaRescueNotices(pom2::utf8(notice)).size() == 2);
        fs::remove(rescuesIn(unsaved, "session")[0]);
        fs::remove(rescuesIn(unsaved, "onboard")[0]);
        std::printf("media_rescue: end of a session, nothing destroyed -> one copy each OK\n");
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

    // ── 7. An empty mount point: the volume dropped, its directory stayed ──
    // A Linux static mount point (`/mnt/usb` from fstab): the image is gone,
    // the folder is still there, now on the root file system. The "gone"
    // rule (2026-12-17) wrote the floppy again there and called it saved,
    // and a hard disk's rescue (or its diverted copy) went beside it — on
    // the wrong disk, hidden under the volume once mounted again (bug hunt
    // 2026-12-22). The volume is faked through mediaVolumeProbeOverride: the
    // folder reports another file system once `droppedVolume` is set.
    {
        const fs::path folder = root.dir / "case7";
        fs::create_directories(folder);
        mountPoint() = fs::weakly_canonical(folder);
        droppedVolume() = false;
        pom2::mediaVolumeProbeOverride().store(&fakeVolume);

        // Floppy, control: the folder still on the image's volume → the
        // gone rule writes it again, whole.
        const fs::path kept = folder / "kept.dsk";
        writeFile(kept, dskPattern(0x71));
        {
            auto card = std::make_unique<DiskIICard>(6);
            assert(card->insertDisk(0, pom2::utf8(kept)));
            card->driveImage(0).setWriteBackEnabled(true);
            for (int n = 0; n < DiskImage::kNibblesPerTrack; ++n)
                card->driveImage(0).writeNibbleAt(7, n, donor.nibbleAt(7, n));
            fs::remove(kept);
            card.reset();
        }
        assert(fs::exists(kept) && trackBytes(readFile(kept), 7) == trackBytes(donorBytes, 7));
        assert(pom2::takeMediaRescueNotices(pom2::utf8(notice)).empty());

        // Floppy, the volume dropped: not written there; rescued under user data.
        const fs::path image = folder / "stick.dsk";
        writeFile(image, dskPattern(0x72));
        {
            auto card = std::make_unique<DiskIICard>(6);
            assert(card->insertDisk(0, pom2::utf8(image)));
            card->driveImage(0).setWriteBackEnabled(true);
            for (int n = 0; n < DiskImage::kNibblesPerTrack; ++n)
                card->driveImage(0).writeNibbleAt(8, n, donor.nibbleAt(8, n));
            fs::remove(image);
            droppedVolume() = true;
            assert(!card->driveImage(0).saveDirty());   // refused, still owed
            assert(card->driveImage(0).hasUnsavedChanges());
            card.reset();
        }
        assert(!fs::exists(image));                          // not recreated on the wrong disk
        assert(rescuesIn(folder, "stick").empty());          // nor a copy beside it
        auto found = rescuesIn(unsaved, "stick");
        assert(found.size() == 1 && trackBytes(readFile(found[0]), 8) == trackBytes(donorBytes, 8));
        assert(pom2::takeMediaRescueNotices(pom2::utf8(notice)).size() == 1);
        fs::remove(found[0]);

        // Hard disk: a diversion (the image changed by another program) whose
        // copy would be made after the volume dropped — refused, then made
        // once it is back.
        droppedVolume() = false;
        const fs::path hdv = folder / "drive.hdv";
        writeFile(hdv, std::vector<uint8_t>(64 * 512, 0x00));
        std::vector<uint8_t> block(512, 0xC4);
        {
            auto card = std::make_unique<ProDOSHardDiskCard>(7);
            assert(card->loadImage(pom2::utf8(hdv)));
            card->blockBacking()->setWriteBackEnabled(true);
            assert(card->blockBacking()->writeBlock(2, block.data()));
            const std::vector<uint8_t> foreign(64 * 512, 0x5E);
            writeFile(hdv, foreign);                     // another program's
            {
                // A save that finds the change; the copy is the next one's.
                auto pending = card->blockBacking()->takeWriteBack();
                const auto owed = pending.dirtyIndices;
                std::string error;
                assert(!pom2::Block512Backing::commitWriteBack(std::move(pending), error));
                card->blockBacking()->restoreDirty(owed);
            }
            // The volume drops, and the image with it: an empty mount point
            // holds no file. The copy is refused off-volume.
            fs::remove(hdv);
            droppedVolume() = true;
            assert(!card->saveDirty());
            assert(rescuesIn(folder, "drive").empty());
            assert(pom2::mediaFolderIsOffVolume(folder));
            droppedVolume() = false;
            writeFile(hdv, foreign);
            assert(card->saveDirty());                   // back: the copy is made
            found = rescuesIn(folder, "drive");
            assert(found.size() == 1 && readFile(found[0])[2 * 512] == 0xC4);
            fs::remove(found[0]);
            card.reset();
        }

        // Hard disk gone with the volume: the rescue goes to user data.
        const fs::path hdv2 = folder / "second.hdv";
        writeFile(hdv2, std::vector<uint8_t>(64 * 512, 0x00));
        {
            auto card = std::make_unique<ProDOSHardDiskCard>(7);
            assert(card->loadImage(pom2::utf8(hdv2)));
            card->blockBacking()->setWriteBackEnabled(true);
            assert(card->blockBacking()->writeBlock(4, block.data()));
            fs::remove(hdv2);
            droppedVolume() = true;
            assert(!card->saveDirty());
            card.reset();
        }
        assert(rescuesIn(folder, "second").empty());
        found = rescuesIn(unsaved, "second");
        assert(found.size() == 1 && readFile(found[0])[4 * 512] == 0xC4);
        assert(pom2::takeMediaRescueNotices(pom2::utf8(notice)).size() == 1);
        fs::remove(found[0]);

        pom2::mediaVolumeProbeOverride().store(nullptr);
        std::printf("media_rescue: an empty mount point is neither written nor rescued into OK\n");
    }

    // ── 8. The image is there: its volume needs no other proof ────────────
    {
        const fs::path home = root.dir / "case8home", nas = root.dir / "case8nas";
        fs::create_directories(home);
        fs::create_directories(nas);
        const fs::path homeKey = fs::weakly_canonical(home), nasKey = fs::weakly_canonical(nas);
        folderVolumes() = {{homeKey, 5}, {nasKey, 6}};
        pom2::mediaVolumeProbeOverride().store(&mappedVolume);

        // Mounted through a link to another volume: the copy goes beside the link.
        const fs::path link = home / "link.hdv";
        std::error_code linkEc;
        fs::create_symlink(nas / "d1.hdv", link, linkEc);
        if (!linkEc) divertedHardDiskIsSaved(link, nas / "d1.hdv", home, [] {});

        // The volume mounted again under a new id, the image rewritten.
        divertedHardDiskIsSaved(nas / "d2.hdv", nas / "d2.hdv", nas,
                                [&] { folderVolumes()[nasKey] = 7; });

        // A floppy already diverted, its sibling deleted, the id new.
        const fs::path floppy = nas / "disk.dsk";
        writeFile(floppy, dskPattern(0x81));
        {
            DiskImage img;
            assert(img.loadFile(pom2::utf8(floppy)));
            img.setWriteBackEnabled(true);
            for (int n = 0; n < DiskImage::kNibblesPerTrack; ++n) img.writeNibbleAt(5, n, donor.nibbleAt(5, n));
            writeFile(floppy, dskPattern(0x82));                 // another program's
            assert(img.saveDirty());
            auto copies = rescuesIn(nas, "disk");
            assert(copies.size() == 1);
            fs::remove(copies[0]);
            folderVolumes()[nasKey] = 8;
            for (int n = 0; n < DiskImage::kNibblesPerTrack; ++n) img.writeNibbleAt(6, n, donor.nibbleAt(6, n));
            assert(img.saveDirty());
            copies = rescuesIn(nas, "disk");
            assert(copies.size() == 1);
            const auto saved = readFile(copies[0]);
            assert(trackBytes(saved, 5) == trackBytes(donorBytes, 5) &&
                   trackBytes(saved, 6) == trackBytes(donorBytes, 6));
            assert(readFile(floppy) == dskPattern(0x82));
        }

        // A rescue: the folder an earlier save found off its volume is used
        // again once the image is back in it, and only then.
        const fs::path back = nas / "back.hdv";
        pom2::noteMediaFolderOffVolume(nas, true);
        const std::vector<uint8_t> bytes(512, 0x99);
        auto r = pom2::rescueMediumBytes(pom2::utf8(back), bytes, "", "", "test", "");
        assert(r.written && rescuesIn(nas, "back").empty() && rescuesIn(unsaved, "back").size() == 1);
        fs::remove(pom2::fsPath(r.path));
        writeFile(back, bytes);
        r = pom2::rescueMediumBytes(pom2::utf8(back), bytes, "", "", "test", "");
        assert(r.written && rescuesIn(nas, "back").size() == 1 && rescuesIn(unsaved, "back").empty());
        pom2::noteMediaFolderOffVolume(nas, false);
        (void)pom2::takeMediaRescueNotices(pom2::utf8(notice));

        pom2::mediaVolumeProbeOverride().store(nullptr);
        std::printf("media_rescue: an image that is there is enough for a copy beside it OK\n");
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
