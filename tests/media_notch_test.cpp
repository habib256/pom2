// The notch is on the disk (MediaNotch.h) — 2026-09-08.
//
// A 5.25" is write-protected by a sticker over its sleeve's notch and a
// 3.5" by its tab: the protection belongs to the DISK and follows it into
// any drive. POM2 models it as the image file's host write permission.
// Pins: (1) the helper sets/clears the bit and the loader sees it; (2) two
// disks in ONE Disk II card carry different protections, and the
// protection follows the disk when it changes drive; (3) the coordinator's
// setMediaNotch flips the file AND every mounted copy live — 5.25", HDV
// and on-board 3.5"; (4) a legacy per-card `disk_writeback_slotN = false`
// becomes the notch on that card's disk, once, and the flag reverts.

#include "TestTempPath.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "Disk35Image.h"
#include "EmulationController.h"
#include "LironCard.h"
#include "MediaNotch.h"
#include "MediaWritePolicy.h"
#include "ProDOSHardDiskCard.h"
#include "Settings.h"
#include "SlotBus.h"
#include "StorageCoordinator.h"
#include "Utf8Path.h"

#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

fs::path scratch(const char* name, std::size_t bytes)
{
    const fs::path p = pom2test::tempDir() / name;
    std::error_code ec;
    fs::remove(p, ec);
    std::vector<char> zeros(bytes, 0);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
    f.close();
    // A leftover read-only scratch from an aborted run must not skew us.
    std::string err;
    (void)pom2::setMediaNotch(p.string(), false, err);
    return p;
}

void testHelperAndLoader()
{
    const fs::path dsk = scratch("pom2_notch_a.dsk", 143360);
    std::string err;
    assert(!pom2::mediaFileIsReadOnly(dsk.string()));
    assert(pom2::setMediaNotch(dsk.string(), true, err) && err.empty());
    assert(pom2::mediaFileIsReadOnly(dsk.string()));
    {
        DiskImage img;
        assert(img.loadFile(dsk.string()));
        assert(img.isFileWriteProtected() && "the loader must see the notch");
        assert(img.isHostWriteProtected());
        // ...and the write current is inhibited, not just reported: the
        // first cut kept the write gates on the header flag alone.
        img.setWriteBackEnabled(true);
        img.writeNibbleAt(0, 0, 0xD5);
        assert(!img.hasUnsavedChanges() && "a notched disk took a write");
    }
    assert(pom2::setMediaNotch(dsk.string(), false, err));
    assert(!pom2::mediaFileIsReadOnly(dsk.string()));
    {
        DiskImage img;
        assert(img.loadFile(dsk.string()));
        assert(!img.isFileWriteProtected());
    }
    std::error_code ec; fs::remove(dsk, ec);
    std::puts("  ok: the helper sets and clears the bit, the loader honours it");
}

void testPerDiskNotPerDrive()
{
    const fs::path a = scratch("pom2_notch_prot.dsk", 143360);
    const fs::path b = scratch("pom2_notch_free.dsk", 143360);
    std::string err;
    assert(pom2::setMediaNotch(a.string(), true, err));

    DiskIICard card(6);
    assert(card.insertDisk(0, a.string()));
    assert(card.insertDisk(1, b.string()));
    assert(card.isFileWriteProtected(0) && "the sticker is on disk A");
    assert(!card.isFileWriteProtected(1) && "disk B in the SAME card is writable");
    // Swap drives: the protection moves with the disk, not the drive.
    assert(card.insertDisk(1, a.string()));
    assert(card.insertDisk(0, b.string()));
    assert(!card.isFileWriteProtected(0));
    assert(card.isFileWriteProtected(1) && "the sticker followed disk A to drive 2");
    card.ejectDisk(0); card.ejectDisk(1);

    std::error_code ec;
    (void)pom2::setMediaNotch(a.string(), false, err);
    fs::remove(a, ec); fs::remove(b, ec);
    std::puts("  ok: two disks in one card, two protections; it follows the disk");
}

void testLiveToggleThroughTheCoordinator()
{
    const fs::path dsk = scratch("pom2_notch_live.dsk", 143360);
    const fs::path hdv = scratch("pom2_notch_live.hdv", 512 * 64);
    const fs::path po  = scratch("pom2_notch_live.po",  819200);

    EmulationController controller;
    pom2::StorageCoordinator storage;
    DiskIICard* disk = nullptr;
    ProDOSHardDiskCard* block = nullptr;
    {
        auto st = controller.lockState();
        auto d = std::make_unique<DiskIICard>(6);  disk  = d.get();
        auto h = std::make_unique<ProDOSHardDiskCard>(7); block = h.get();
        st.memory().slotBus().plug(6, std::move(d));
        st.memory().slotBus().plug(7, std::move(h));
        assert(disk->insertDisk(0, dsk.string()));
        assert(block->loadImage(hdv.string()));
    }
    assert(controller.mount35(0, po.string()));
    assert(!disk->isFileWriteProtected(0));
    assert(!block->isWriteProtected());
    assert(!controller.disk35Internal().isFileWriteProtected());

    for (const fs::path* p : { &dsk, &hdv, &po }) {
        const auto r = storage.setMediaNotch(controller, p->string(), true);
        assert(r.ok && "setMediaNotch(protect) failed");
        assert(pom2::mediaFileIsReadOnly(p->string()) && "the file must carry it");
    }
    assert(disk->isFileWriteProtected(0) && "the mounted 5.25\" did not follow the file");
    assert(block->isWriteProtected() && "the mounted HDV did not follow the file");
    assert(controller.disk35Internal().isFileWriteProtected() && "the mounted 3.5\" did not follow");

    for (const fs::path* p : { &dsk, &hdv, &po }) {
        const auto r = storage.setMediaNotch(controller, p->string(), false);
        assert(r.ok);
        assert(!pom2::mediaFileIsReadOnly(p->string()));
    }
    assert(!disk->isFileWriteProtected(0));
    assert(!block->isWriteProtected());
    assert(!controller.disk35Internal().isFileWriteProtected());

    // A path that is not a file is refused, and nothing changes.
    assert(!storage.setMediaNotch(controller, "/nonexistent/pom2_notch.dsk", true).ok);
    assert(!storage.setMediaNotch(controller, "", true).ok);

    {
        auto st = controller.lockState();
        disk->ejectDisk(0);
        block->ejectImage();
    }
    controller.disk35Internal().eject();
    std::error_code ec;
    fs::remove(dsk, ec); fs::remove(hdv, ec); fs::remove(po, ec);
    std::puts("  ok: setMediaNotch flips the file and every mounted copy, both ways");
}

void testLegacyCardKeyBecomesTheNotch()
{
    // Product default (writable) — the migration is a no-op under the
    // suite's protected default, and this case is about the product.
    assert(pom2::mediaWritableByDefault());
    const fs::path dsk = scratch("pom2_notch_legacy.dsk", 143360);

    pom2::Settings settings;
    settings.setReadOnly(true);
    settings.setString("disk_path_slot6", dsk.string());
    settings.setBool("disk_writeback_slot6", false);   // the pre-notch opt-out

    SlotBus bus;
    bus.plug(6, std::make_unique<DiskIICard>(6));
    auto* card = dynamic_cast<DiskIICard*>(bus.peripheral(6));
    pom2::StorageCoordinator storage;
    const auto r = storage.restoreMediaFromSettings(bus, settings);
    for (const auto& w : r.warnings) std::printf("    warning: %s\n", w.c_str());
    assert(r.ok());
    assert(card->isDiskLoaded(0));
    assert(pom2::mediaFileIsReadOnly(dsk.string()) && "the old key must become the sticker");
    assert(card->isFileWriteProtected(0));
    assert(card->isWriteBackEnabled() && "the per-card flag reverts to the default");

    card->ejectDisk(0);
    std::string err; std::error_code ec;
    (void)pom2::setMediaNotch(dsk.string(), false, err);

    // ONCE: the user unprotects the disk, then a profile switch or Slot
    // Apply restores again from a store that still says `false` (nothing is
    // written until quit). That re-notched the disk silently (bug hunt
    // 2026-10-16).
    {
        SlotBus again;
        again.plug(6, std::make_unique<DiskIICard>(6));
        (void)storage.restoreMediaFromSettings(again, settings);
        auto* card2 = dynamic_cast<DiskIICard*>(again.peripheral(6));
        assert(card2->isDiskLoaded(0));
        assert(!pom2::mediaFileIsReadOnly(dsk.string()) &&
               "a second restore re-protected a disk the user unprotected");
        assert(card2->isWriteBackEnabled());
        card2->ejectDisk(0);
    }
    fs::remove(dsk, ec);
    std::puts("  ok: a legacy disk_writeback_slotN=false became the notch on its disk, once");
}

void testNotchOnDirtyFloppyStillFlushes()
{
    // The Block512Backing half is pinned by block512_notch_flush. The same
    // gate lived on DiskImage::saveDirty (isFileWriteProtected, which
    // includes the notch) and Disk35Image::takeWriteBack (isWriteProtected).
    // Guest SAVE → user ticks Write-protected → eject dropped the only copy.
    std::string err;

    {
        const fs::path dsk = scratch("pom2_notch_dirty.dsk", 143360);
        DiskImage img;
        img.setWriteBackEnabled(true);
        assert(img.loadFile(dsk.string()));
        img.writeNibbleAt(0, 0, 0xD5);
        assert(img.hasUnsavedChanges());
        assert(pom2::setMediaNotch(dsk.string(), true, err) && err.empty());
        img.setHostWriteProtected(true);
        assert(img.isFileWriteProtected());
        assert(img.saveDirty() && "saveDirty must succeed with the notch on");
        assert(!img.hasUnsavedChanges() &&
               "must not report success while the nibble is still only in RAM");
        (void)pom2::setMediaNotch(dsk.string(), false, err);
        std::error_code ec; fs::remove(dsk, ec);
        std::puts("  ok: a 5.25\" notched while dirty still flushes");
    }

    {
        const fs::path po = scratch("pom2_notch_dirty.po", 819200);
        pom2::Disk35Image img;
        img.setWriteBackEnabled(true);
        assert(img.loadFile(po.string()));
        uint8_t blk[pom2::Disk35Image::kBlockBytes];
        std::memset(blk, 0xEE, sizeof(blk));
        assert(img.writeBlock(2, blk));
        assert(img.hasUnsavedChanges());
        assert(pom2::setMediaNotch(po.string(), true, err) && err.empty());
        img.setHostWriteProtected(true);
        assert(img.isWriteProtected());
        assert(img.saveDirty());
        assert(!img.hasUnsavedChanges());
        pom2::Disk35Image reload;
        reload.setWriteBackEnabled(true);
        assert(reload.loadFile(po.string()));
        uint8_t got[pom2::Disk35Image::kBlockBytes];
        assert(reload.readBlock(2, got));
        assert(got[0] == 0xEE && "block 2 reached the file");
        (void)pom2::setMediaNotch(po.string(), false, err);
        std::error_code ec; fs::remove(po, ec);
        std::puts("  ok: a 3.5\" notched while dirty still flushes");
    }
}

// A legacy `*_writeback = false` on a bay that is EMPTY, or whose file has
// moved, is migrated too. The generic-bay restore skipped the migration on
// those paths, so the Liron bay stayed write-back-off for good and every disk
// mounted there later came up write-protected (bug hunt 2026-09-29).
void testLegacyKeyOnEmptyBayIsMigrated()
{
    pom2::Settings s;
    s.setReadOnly(true);
    s.setBool("media_slot5_bay0_writeback", false);                // empty bay
    s.setBool("media_slot5_bay1_writeback", false);
    s.setString("media_slot5_bay1_path", "/nonexistent/moved.po");  // moved file
    SlotBus bus;
    bus.plug(5, std::make_unique<pom2::LironCard>(5));
    auto* liron = dynamic_cast<pom2::LironCard*>(bus.peripheral(5));
    pom2::StorageCoordinator sc;
    (void)sc.restoreMediaFromSettings(bus, s);
    assert(liron->bayInfo(0).writeBackEnabled &&
           "a legacy false on an empty Liron bay was not migrated");
    assert(liron->bayInfo(1).writeBackEnabled &&
           "a legacy false on a Liron bay whose file moved was not migrated");
    std::puts("  ok: a legacy write-back key on an empty bay is migrated");

    // With its file there, the key becomes the notch AFTER the mount read the
    // file's: the mounted copy must be protected too, not only the next one.
    const fs::path po = scratch("pom2_notch_liron.po", 819200);
    s.setBool("media_slot5_bay2_writeback", false);
    s.setString("media_slot5_bay2_path", po.string());
    SlotBus again;
    again.plug(5, std::make_unique<pom2::LironCard>(5));
    auto* card = dynamic_cast<pom2::LironCard*>(again.peripheral(5));
    (void)sc.restoreMediaFromSettings(again, s);
    assert(card->bayInfo(2).loaded && pom2::mediaFileIsReadOnly(po.string()));
    assert(card->bayInfo(2).fileWriteProtected &&
           "the mounted Liron disk ignored the notch its legacy key became");
    (void)card->ejectBay(2);
    std::string err; std::error_code ec;
    (void)pom2::setMediaNotch(po.string(), false, err);
    fs::remove(po, ec);
    std::puts("  ok: a legacy write-back key protects the mounted Liron disk at once");
}

// A drive whose image another program rewrote saves the guest's disk to a
// copy beside it (MediaAutosave.h), and a rebuild or the next launch remounts
// that copy. The drive's "Write-protected" tick notched the IMAGE — the other
// program's file, which could then no longer save it — and the copy stayed
// writable, so the disk the user protected came back writable. It notches the
// copy now, and a notch on the image (a Disk Library row) leaves the drive.
void testDivertedDriveNotchesItsCopy()
{
    const fs::path dsk = scratch("pom2_notch_divert.dsk", 143360);
    const fs::path po  = scratch("pom2_notch_divert.po", 819200);
    EmulationController controller;
    pom2::StorageCoordinator storage;
    DiskIICard* disk = nullptr;
    {
        auto st = controller.lockState();
        auto d = std::make_unique<DiskIICard>(6); disk = d.get();
        st.memory().slotBus().plug(6, std::move(d));
        disk->setWriteBackEnabled(true);
        assert(disk->insertDisk(0, dsk.string()));
    }
    assert(controller.mount35(0, po.string()));
    {
        auto st = controller.lockState();
        disk->driveImage(0).writeNibbleAt(0, 0, 0xD5);   // in the sync gap
        pom2::Disk35Image& img = controller.disk35Internal();
        img.setWriteBackEnabled(true);
        uint8_t blk[pom2::Disk35Image::kBlockBytes];
        std::memset(blk, 0xEE, sizeof(blk));
        assert(img.writeBlock(2, blk));
    }
    // Another program rewrites both images while they are mounted.
    for (const fs::path* p : { &dsk, &po }) {
        std::fstream f(*p, std::ios::binary | std::ios::in | std::ios::out);
        f.seekp(100); f.put('\x77'); f.close();
        fs::last_write_time(*p, fs::last_write_time(*p) + std::chrono::seconds(5));
    }
    std::string dskCopy, poCopy;
    {
        auto st = controller.lockState();
        assert(disk->driveImage(0).saveDirty());
        assert(controller.disk35Internal().saveDirty());
        dskCopy = disk->driveImage(0).persistedPath();
        poCopy  = controller.disk35Internal().persistedPath();
    }
    assert(dskCopy != dsk.string() && fs::exists(dskCopy) && "the 5.25\" was not diverted");
    assert(poCopy != po.string() && fs::exists(poCopy) && "the 3.5\" was not diverted");

    // The tick, as the drive panels call it: with the path the drive SHOWS.
    assert(storage.setDriveMediaNotch(controller, dsk.string(), true).ok);
    assert(storage.setDriveMediaNotch(controller, po.string(), true).ok);
    assert(pom2::mediaFileIsReadOnly(dskCopy) && pom2::mediaFileIsReadOnly(poCopy) &&
           "the guest's disk is the copy, and it must carry the notch");
    assert(!pom2::mediaFileIsReadOnly(dsk.string()) && !pom2::mediaFileIsReadOnly(po.string()) &&
           "the other program's file was write-protected");
    assert(disk->isFileWriteProtected(0));
    assert(controller.disk35Internal().isFileWriteProtected());

    // A rebuild remounts the copy (the key names it): still protected.
    {
        SlotBus rebuilt;
        rebuilt.plug(6, std::make_unique<DiskIICard>(6));
        pom2::Settings settings;
        settings.setReadOnly(true);
        settings.setString(pom2::diskIIPathSettingKey(6, 0), dskCopy);
        (void)storage.restoreMediaFromSettings(rebuilt, settings);
        auto* card = dynamic_cast<DiskIICard*>(rebuilt.peripheral(6));
        assert(card->isDiskLoaded(0));
        assert(card->isFileWriteProtected(0) && "the protected disk came back writable");
        card->ejectDisk(0);
    }

    // Off again through the drive, then the Disk Library notches the IMAGE:
    // that file is not the drive's disk any more, and the drive stays as it is.
    assert(storage.setDriveMediaNotch(controller, dsk.string(), false).ok);
    assert(storage.setDriveMediaNotch(controller, po.string(), false).ok);
    assert(!pom2::mediaFileIsReadOnly(dskCopy) && !pom2::mediaFileIsReadOnly(poCopy));
    assert(!disk->isFileWriteProtected(0) && !controller.disk35Internal().isFileWriteProtected());
    assert(storage.setMediaNotch(controller, dsk.string(), true).ok);
    assert(storage.setMediaNotch(controller, po.string(), true).ok);
    assert(pom2::mediaFileIsReadOnly(dsk.string()) && pom2::mediaFileIsReadOnly(po.string()));
    assert(!disk->isFileWriteProtected(0) && "a notch on the image protected the copy's drive");
    assert(!controller.disk35Internal().isFileWriteProtected());

    {
        auto st = controller.lockState();
        disk->ejectDisk(0);
    }
    controller.disk35Internal().eject();
    std::string err; std::error_code ec;
    for (const std::string& p : { dsk.string(), po.string(), dskCopy, poCopy }) {
        (void)pom2::setMediaNotch(p, false, err);
        fs::remove(pom2::fsPath(p), ec);
    }
    std::puts("  ok: a diverted drive's tick notches its copy, not the other program's image");
}

// Another program's rewrite of a mounted image, as it lands: new bytes and a
// later time.
void rewriteFromOutside(const fs::path& p)
{
    std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);
    f.seekp(100); f.put('\x77'); f.close();
    fs::last_write_time(p, fs::last_write_time(p) + std::chrono::seconds(5));
}

// The `.guest-…` copies POM2 made beside `image`.
std::vector<std::string> guestCopiesOf(const fs::path& image)
{
    std::vector<std::string> out;
    const std::string prefix = pom2::utf8(image.stem()) + ".guest-";
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(image.parent_path(), ec)) {
        const std::string name = pom2::utf8(e.path().filename());
        if (name.compare(0, prefix.size(), prefix) == 0) out.push_back(pom2::utf8(e.path()));
    }
    return out;
}

// Write-enabled first: Windows refuses to delete a read-only file.
void removeCopiesOf(const fs::path& image)
{
    std::string err; std::error_code ec;
    for (const std::string& p : guestCopiesOf(image)) {
        (void)pom2::setMediaNotch(p, false, err);
        fs::remove(pom2::fsPath(p), ec);
    }
}

void removeWithCopies(const fs::path& image)
{
    removeCopiesOf(image);
    std::string err; std::error_code ec;
    (void)pom2::setMediaNotch(image.string(), false, err);
    fs::remove(image, ec);
}

// The tick on a drive already saving to its copy, while the program is in
// the middle of a sector write: the sync cannot take those writes, so they
// are committed AFTER the copy took the notch. The commit read the read-only
// copy as somebody else's file and saved the disk to a second copy, writable
// — the one the drive, and then the settings, named from there on.
void testNotchWhileWritingKeepsTheCopy()
{
    const fs::path dsk = scratch("pom2_notch_writing.dsk", 143360);
    removeCopiesOf(dsk);   // an aborted run's
    EmulationController controller;
    pom2::StorageCoordinator storage;
    DiskIICard* disk = nullptr;
    std::string copy;
    {
        auto st = controller.lockState();
        auto d = std::make_unique<DiskIICard>(6); disk = d.get();
        st.memory().slotBus().plug(6, std::move(d));
        disk->setWriteBackEnabled(true);
        assert(disk->insertDisk(0, dsk.string()));
        disk->driveImage(0).writeNibbleAt(0, 0, 0xD5);   // in the sync gap
    }
    rewriteFromOutside(dsk);
    {
        auto st = controller.lockState();
        assert(disk->driveImage(0).saveDirty());
        copy = disk->driveImage(0).persistedPath();
        assert(copy != dsk.string() && "the drive was not diverted");
        // The program writes again, and is still writing at the tick.
        disk->driveImage(0).writeNibbleAt(1, 0, 0xD5);
        (void)disk->deviceSelectRead(0x9);   // motor on
        (void)disk->deviceSelectRead(0xF);   // Q7 high: write mode
        assert(disk->writeSessionOpen(0));
    }
    assert(storage.setDriveMediaNotch(controller, dsk.string(), true).ok);
    assert(pom2::mediaFileIsReadOnly(copy) && disk->isFileWriteProtected(0));
    {
        auto st = controller.lockState();
        assert(disk->hasUnsavedChanges(0) && "the sync took writes it must leave");
        (void)disk->deviceSelectRead(0xE);   // Q7 low: the write is over
        assert(disk->driveImage(0).saveDirty());
        assert(!disk->hasUnsavedChanges(0));
        assert(disk->driveImage(0).persistedPath() == copy &&
               "the writes owed at the tick moved the disk to a second copy");
    }
    assert(guestCopiesOf(dsk).size() == 1);
    assert(pom2::mediaFileIsReadOnly(copy) && "the copy lost its notch");
    assert(!pom2::mediaFileIsReadOnly(dsk.string()));

    // Taken off through the drive: the copy is the drive's, writable again.
    assert(storage.setDriveMediaNotch(controller, dsk.string(), false).ok);
    assert(!pom2::mediaFileIsReadOnly(copy) && !disk->isFileWriteProtected(0));
    {
        auto st = controller.lockState();
        disk->ejectDisk(0);
    }
    removeWithCopies(dsk);
    std::puts("  ok: writes owed at the tick land in the protected copy, not in a second one");
}

// The tick right after a save the autosave has not taken yet, on an image
// another program has rewritten since: the tick's own sync is the commit
// that moves the disk to its copy. Looked up before that sync, the drive's
// file was the image — the other program's file got the notch, the drive
// (saving into the copy by then) stayed writable, and so did the copy.
void testDriveNotchLooksUpTheFileAfterItsSync()
{
    const fs::path dsk = scratch("pom2_notch_late.dsk", 143360);
    const fs::path po  = scratch("pom2_notch_late.po", 819200);
    removeCopiesOf(dsk);   // an aborted run's
    removeCopiesOf(po);
    EmulationController controller;
    pom2::StorageCoordinator storage;
    DiskIICard* disk = nullptr;
    {
        auto st = controller.lockState();
        auto d = std::make_unique<DiskIICard>(6); disk = d.get();
        st.memory().slotBus().plug(6, std::move(d));
        disk->setWriteBackEnabled(true);
        assert(disk->insertDisk(0, dsk.string()));
    }
    assert(controller.mount35(0, po.string()));
    {
        auto st = controller.lockState();
        disk->driveImage(0).writeNibbleAt(0, 0, 0xD5);   // in the sync gap
        pom2::Disk35Image& img = controller.disk35Internal();
        img.setWriteBackEnabled(true);
        uint8_t blk[pom2::Disk35Image::kBlockBytes];
        std::memset(blk, 0xEE, sizeof(blk));
        assert(img.writeBlock(2, blk));
    }
    rewriteFromOutside(dsk);
    rewriteFromOutside(po);

    assert(storage.setDriveMediaNotch(controller, dsk.string(), true).ok);
    assert(storage.setDriveMediaNotch(controller, po.string(), true).ok);
    std::string dskCopy, poCopy;
    {
        auto st = controller.lockState();
        dskCopy = disk->driveImage(0).persistedPath();
        poCopy  = controller.disk35Internal().persistedPath();
    }
    assert(dskCopy != dsk.string() && poCopy != po.string() && "the sync did not divert");
    assert(pom2::mediaFileIsReadOnly(dskCopy) && pom2::mediaFileIsReadOnly(poCopy) &&
           "the guest's disk is the copy, and it must carry the notch");
    assert(!pom2::mediaFileIsReadOnly(dsk.string()) && !pom2::mediaFileIsReadOnly(po.string()) &&
           "the other program's file was write-protected");
    assert(disk->isFileWriteProtected(0) && controller.disk35Internal().isFileWriteProtected() &&
           "the drive was left writable");

    {
        auto st = controller.lockState();
        disk->ejectDisk(0);
    }
    controller.disk35Internal().eject();
    removeWithCopies(dsk);
    removeWithCopies(po);
    std::puts("  ok: the drive's tick finds its copy after its own sync made it");
}

// The same, but the program is still writing at the tick: the writes go to
// a copy that does not exist yet, so there is nothing right to notch. The
// tick is refused with nothing changed, and works once the drive is quiet.
void testDriveNotchRefusedWhileItsCopyIsNotMade()
{
    const fs::path dsk = scratch("pom2_notch_pending.dsk", 143360);
    removeCopiesOf(dsk);   // an aborted run's
    EmulationController controller;
    pom2::StorageCoordinator storage;
    DiskIICard* disk = nullptr;
    {
        auto st = controller.lockState();
        auto d = std::make_unique<DiskIICard>(6); disk = d.get();
        st.memory().slotBus().plug(6, std::move(d));
        disk->setWriteBackEnabled(true);
        assert(disk->insertDisk(0, dsk.string()));
        disk->driveImage(0).writeNibbleAt(0, 0, 0xD5);   // in the sync gap
        (void)disk->deviceSelectRead(0x9);   // motor on
        (void)disk->deviceSelectRead(0xF);   // Q7 high: write mode
    }
    rewriteFromOutside(dsk);
    const auto refused = storage.setDriveMediaNotch(controller, dsk.string(), true);
    assert(!refused.ok && !refused.error.empty());
    assert(!pom2::mediaFileIsReadOnly(dsk.string()) && "the other program's file was notched");
    assert(!disk->isFileWriteProtected(0));
    assert(guestCopiesOf(dsk).empty());

    {
        auto st = controller.lockState();
        (void)disk->deviceSelectRead(0xE);   // Q7 low: the write is over
    }
    assert(storage.setDriveMediaNotch(controller, dsk.string(), true).ok);
    std::string copy;
    {
        auto st = controller.lockState();
        copy = disk->driveImage(0).persistedPath();
    }
    assert(copy != dsk.string() && pom2::mediaFileIsReadOnly(copy));
    assert(!pom2::mediaFileIsReadOnly(dsk.string()) && disk->isFileWriteProtected(0));
    {
        auto st = controller.lockState();
        disk->ejectDisk(0);
    }
    removeWithCopies(dsk);
    std::puts("  ok: a tick while the disk's copy is not made yet is refused, then works");
}

}  // namespace

// A configured disk whose file is not there at launch (an external drive not
// plugged in yet) leaves its bay empty; the quit-time writer used to record
// that empty bay as "", so the configured disk was gone for good. The restore
// reports the key, the caller holds it, and the writers keep the path.
void testUnresolvedPathSurvivesQuit()
{
    const std::string gone = "/nonexistent-pom2-volume/game.dsk";
    const std::string goneHdv = "/nonexistent-pom2-volume/big.hdv";
    pom2::StorageCoordinator coord;
    pom2::Settings settings;
    settings.setReadOnly(true);
    const std::string key = pom2::diskIIPathSettingKey(6, 0);
    settings.setString(key, gone);
    settings.setString("disk_path", gone);
    settings.setString("hdv_path", goneHdv);
    SlotBus bus;
    bus.plug(6, std::make_unique<DiskIICard>(6));
    bus.plug(5, std::make_unique<ProDOSHardDiskCard>(5));
    const auto restored = coord.restoreMediaFromSettings(bus, settings);
    assert(restored.unresolvedPathKeys.size() == 3);
    for (const auto& k : restored.unresolvedPathKeys)
        settings.holdUnresolvedPath(k);
    coord.persistSessionSettings(settings, coord.captureRebuildSnapshot(bus));
    assert(settings.getString(key, "") == gone &&
           "an unreachable Disk II path survives the quit writer");
    assert(settings.getString("disk_path", "") == gone);
    assert(settings.getString("hdv_path", "") == goneHdv &&
           "an unreachable HDV path survives the quit writer");
    // A real mount releases the hold; a later eject may then clear it.
    settings.setString(key, "/elsewhere/new.dsk");
    settings.setString(key, "");
    assert(settings.getString(key, "x").empty());
    std::puts("  ok: a path not found at launch is kept at quit");
}

int main()
{
#ifdef _WIN32
    _putenv_s("POM2_MEDIA_WRITE_DEFAULT", "");
#else
    unsetenv("POM2_MEDIA_WRITE_DEFAULT");
#endif
    testHelperAndLoader();
    testUnresolvedPathSurvivesQuit();
    testPerDiskNotPerDrive();
    testLiveToggleThroughTheCoordinator();
    testLegacyCardKeyBecomesTheNotch();
    testNotchOnDirtyFloppyStillFlushes();
    testLegacyKeyOnEmptyBayIsMigrated();
    testDivertedDriveNotchesItsCopy();
    testNotchWhileWritingKeepsTheCopy();
    testDriveNotchLooksUpTheFileAfterItsSync();
    testDriveNotchRefusedWhileItsCopyIsNotMade();
    std::puts("media_notch OK");
    return 0;
}
