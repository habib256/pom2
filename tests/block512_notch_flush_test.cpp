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

// The NOTCH must never strand blocks the guest already wrote.
//
// CLAUDE.md's media rule makes write-protect a property of the DISK, modelled
// as the image file's host read-only bit, and the media panels / Disk Library
// flip it on a MOUNTED image (`StorageCoordinator::setMediaNotch`: chmod the
// file, then `setHostWriteProtected(true)` on every mounted copy). That put a
// silent data-loss path in the middle of the write-back:
//
//   guest writes block 2  → dirty
//   user ticks "Write-protected"
//   `takeWriteBack()` refuses (it gated on `isWriteProtected()`)
//   `saveDirty()` returns TRUE with `hasUnsavedChanges()` still true
//   the card's eject guard (`!isWriteProtected()`) skips the flush
//   `eject()` drops the image — and the guest's 512 bytes with it.
//
// The refusal was never necessary: the commit writes a temp SIBLING and
// renames it, which a chmod-read-only file accepts (the rename needs the
// directory, and `syncFileContents` opens O_RDONLY for exactly this reason —
// AtomicFileReplace.h). And a medium protected at MOUNT time can hold no
// dirty block at all, because `writeBlock`/`writeByte` refuse from the first
// access — so gating the FLUSH on the medium's own lock (the 2IMG header bit,
// `isMediumLocked()`) rather than on the notch changes exactly the case above.
//
// Pins, in order:
//   1. an image protected at mount stays unwritable and never goes dirty
//      (the pre-existing behaviour, which must not regress);
//   2. a 2IMG whose header says locked is likewise unwritable;
//   3. a notch applied to a DIRTY mounted image still lets the write-back
//      land, through both `saveDirty()` and the card's eject path;
//   4. `saveDirty()` never reports success while changes remain unsaved.

#include "TestTempPath.h"
#include "Block512Backing.h"
#include "MediaNotch.h"
#include "ProDOSHardDiskCard.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr size_t kBlk = pom2::Block512Backing::kBlockBytes;

int failures = 0;

void check(bool ok, const std::string& what)
{
    if (!ok) { std::printf("FAIL: %s\n", what.c_str()); ++failures; }
}

fs::path scratchDir()
{
    const fs::path d = pom2test::tempDir() / "pom2_block512_notch_flush";
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d, ec);
    return d;
}

void writeRaw(const fs::path& p, size_t blocks, uint8_t fill)
{
    const std::vector<uint8_t> img(blocks * kBlk, fill);
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char*>(img.data()),
            static_cast<std::streamsize>(img.size()));
}

void writeLocked2mg(const fs::path& p, size_t blocks)
{
    std::vector<uint8_t> img(64 + blocks * kBlk, 0x00);
    std::memcpy(img.data(), "2IMG", 4);
    auto w32 = [&](size_t o, uint32_t v) {
        img[o + 0] = static_cast<uint8_t>(v);
        img[o + 1] = static_cast<uint8_t>(v >> 8);
        img[o + 2] = static_cast<uint8_t>(v >> 16);
        img[o + 3] = static_cast<uint8_t>(v >> 24);
    };
    w32(12, 1);                                  // ProDOS block order
    w32(16, 0x80000000u);                        // flags bit 31 = locked
    w32(24, 64);                                 // data offset
    w32(28, static_cast<uint32_t>(blocks * kBlk));
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char*>(img.data()),
            static_cast<std::streamsize>(img.size()));
}

uint8_t firstByteOfBlock(const fs::path& p, size_t block, size_t dataOffset = 0)
{
    std::ifstream f(p, std::ios::binary);
    f.seekg(static_cast<std::streamoff>(dataOffset + block * kBlk));
    char c = 0;
    f.read(&c, 1);
    return static_cast<uint8_t>(c);
}

void unprotect(const fs::path& p)
{
    std::error_code ec;
    fs::permissions(p, fs::perms::owner_write, fs::perm_options::add, ec);
}

}  // namespace

int main()
{
    const fs::path dir = scratchDir();

    // ── 1. Protected AT MOUNT: unwritable, and never dirty ───────────────
    {
        const fs::path p = dir / "mounted-protected.hdv";
        writeRaw(p, 8, 0x11);
        std::string err;
        check(pom2::setMediaNotch(p.string(), true, err),
              "the notch could be put on the file: " + err);

        pom2::Block512Backing b;
        b.setWriteBackEnabled(true);
        check(b.loadImage(p.string()), "a protected image still mounts");
        check(b.isWriteProtected(),
              "a host read-only image mounts write-protected");

        uint8_t blk[kBlk];
        std::memset(blk, 0xEE, kBlk);
        check(!b.writeBlock(2, blk), "a write to it is refused");
        check(!b.hasUnsavedChanges(), "and leaves nothing dirty");
        check(b.saveDirty(), "saveDirty() is a clean no-op");
        check(firstByteOfBlock(p, 2) == 0x11, "the file is untouched");
        unprotect(p);

        // mountId is per LOAD, not per file (eject-all's phase-3 check).
        const uint64_t first = b.mountId();
        check(first != 0, "a mounted backing has a mount id");
        check(b.loadImage(p.string()), "the same file mounts again");
        check(b.mountId() != 0 && b.mountId() != first,
              "a re-mount of the same file is a new mount");
        b.eject();
        check(b.mountId() == 0, "an empty backing has no mount id");
    }

    // ── 2. A 2IMG the header itself locks ────────────────────────────────
    {
        const fs::path p = dir / "header-locked.2mg";
        writeLocked2mg(p, 5);
        pom2::Block512Backing b;
        b.setWriteBackEnabled(true);
        check(b.loadImage(p.string()), "a locked 2IMG mounts");
        check(b.isWriteProtected(), "and reports write-protected");
        uint8_t blk[kBlk];
        std::memset(blk, 0xEE, kBlk);
        check(!b.writeBlock(1, blk), "a write to it is refused");
        check(!b.hasUnsavedChanges(), "and leaves nothing dirty");
        check(firstByteOfBlock(p, 1, 64) == 0x00, "the file is untouched");
    }

    // ── 3. The notch put on a DIRTY mounted image ────────────────────────
    // This is the regression. `saveDirty()` must still land the blocks the
    // guest wrote BEFORE the notch, and must not claim success while they
    // are still only in RAM.
    {
        const fs::path p = dir / "notched-while-dirty.hdv";
        writeRaw(p, 8, 0x11);

        pom2::Block512Backing b;
        b.setWriteBackEnabled(true);
        check(b.loadImage(p.string()), "image mounts writable");
        check(!b.isWriteProtected(), "and is not protected");

        uint8_t blk[kBlk];
        std::memset(blk, 0xEE, kBlk);
        check(b.writeBlock(2, blk), "the guest writes block 2");
        check(b.hasUnsavedChanges(), "block 2 is dirty");

        // What StorageCoordinator::setMediaNotch does, in its order.
        std::string err;
        check(pom2::setMediaNotch(p.string(), true, err),
              "the file takes the notch: " + err);
        b.setHostWriteProtected(true);
        check(b.isWriteProtected(),
              "the mounted copy now reports write-protected");

        // New writes are refused — the notch is doing its job.
        uint8_t other[kBlk];
        std::memset(other, 0x77, kBlk);
        check(!b.writeBlock(3, other),
              "a write AFTER the notch is refused");

        const bool saved = b.saveDirty();
        check(saved, "saveDirty() succeeds");
        check(!b.hasUnsavedChanges(),
              "saveDirty() must not report success while block 2 is still "
              "only in RAM");
        check(firstByteOfBlock(p, 2) == 0xEE,
              "block 2 reached the file (the guest's write was not lost)");
        check(firstByteOfBlock(p, 3) == 0x11,
              "the refused write did NOT reach the file");
        unprotect(p);
    }

    // ── 4. The same through the card's eject path ────────────────────────
    // `ProDOSHardDiskCard::ejectImage` owns the save-on-eject policy; its
    // guard used to be `!isWriteProtected()`, so a notched-while-dirty image
    // was dropped without a flush and without an error.
    {
        const fs::path p = dir / "eject-after-notch.hdv";
        writeRaw(p, 8, 0x11);

        ProDOSHardDiskCard card(5);
        check(card.loadImage(p.string()), "card mounts the image");
        card.setWriteBackEnabled(true);
        uint8_t written[kBlk];
        std::memset(written, 0xAB, kBlk);
        check(card.backing().writeBlock(4, written),
              "the guest writes block 4 through the card");
        check(card.hasUnsavedChanges(), "the card reports unsaved changes");

        std::string err;
        check(pom2::setMediaNotch(p.string(), true, err),
              "the file takes the notch: " + err);
        card.setHostWriteProtected(true);

        check(card.ejectImage(), "eject succeeds");
        check(!card.isImageLoaded(), "the bay is empty");
        check(firstByteOfBlock(p, 4) == 0xAB,
              "the eject flushed block 4 instead of discarding it");
        unprotect(p);
    }

    // ── 5. Two-phase eject (detachImage) sees the same payload ───────────
    {
        const fs::path p = dir / "detach-after-notch.hdv";
        writeRaw(p, 8, 0x11);

        ProDOSHardDiskCard card(5);
        check(card.loadImage(p.string()), "card mounts the image");
        card.setWriteBackEnabled(true);
        uint8_t v[kBlk];
        std::memset(v, 0x5C, kBlk);
        check(card.backing().writeBlock(6, v), "the guest writes block 6");

        std::string err;
        check(pom2::setMediaNotch(p.string(), true, err),
              "the file takes the notch: " + err);
        card.setHostWriteProtected(true);

        pom2::Block512Backing::PendingWriteBack pending;
        check(card.detachImage(pending), "detachImage succeeds");
        check(pending.valid,
              "detachImage captured a payload (it used to report 'nothing to "
              "write' and the caller then ejected the block away)");
        std::string commitError;
        check(pom2::Block512Backing::commitWriteBack(std::move(pending),
                                                     commitError),
              "the unlocked commit lands: " + commitError);
        check(firstByteOfBlock(p, 6) == 0x5C, "block 6 reached the file");
        unprotect(p);
    }

    // 5. An image another program replaced while mounted (a sync tool) is
    //    never patched: the first save is refused, the next one goes to a
    //    copy beside it, whole, and the mount can then be saved and ejected
    //    (bug hunt 2026-11-25; before, the guest's blocks were merged into
    //    the foreign volume).
    {
        const fs::path p = dir / "synced.hdv";
        writeRaw(p, 16, 0x11);
        pom2::Block512Backing b;
        b.setWriteBackEnabled(true);
        check(b.loadImage(p.string()), "the image mounts");
        // Its own saves are recognised, save after save.
        std::vector<uint8_t> blk(kBlk, 0xA1);
        check(b.writeBlock(2, blk.data()) && b.saveDirty() && firstByteOfBlock(p, 2) == 0xA1, "a first save lands");
        blk.assign(kBlk, 0xA2);
        check(b.writeBlock(3, blk.data()) && b.saveDirty() && firstByteOfBlock(p, 3) == 0xA2, "and a second");
        // A sync tool can replace bytes while keeping both size and mtime.
        const auto sourceTime = fs::last_write_time(p);
        writeRaw(p, 16, 0x77);
        fs::last_write_time(p, sourceTime);
        check(fs::last_write_time(p) == sourceTime, "replacement keeps the source mtime");
        blk.assign(kBlk, 0xB1);
        check(b.writeBlock(4, blk.data()), "the guest writes on");
        // One save call does both steps (refuse, then divert): a quit or a
        // card destructor saves once.
        check(b.saveDirty() && !b.hasUnsavedChanges(), "the save lands, in a copy");
        check(firstByteOfBlock(p, 4) == 0x77 && fs::file_size(p) == 16 * kBlk, "the foreign file is untouched");
        const fs::path copy = b.path();
        check(copy != p && copy.filename().string().find("synced.guest-") == 0 && fs::file_size(copy) == 16 * kBlk,
              "the copy sits beside the image, the whole volume");
        check(b.divertedFrom() == p.string() && std::string(b.persistenceState()) == "diverted",
              "the mount says where it was diverted from");
        check(firstByteOfBlock(copy, 2) == 0xA1 && firstByteOfBlock(copy, 4) == 0xB1 && firstByteOfBlock(copy, 5) == 0x11,
              "it holds the guest's disk");
        blk.assign(kBlk, 0xB2);
        check(b.writeBlock(5, blk.data()) && b.saveDirty() && firstByteOfBlock(copy, 5) == 0xB2,
              "later saves patch the copy");
        check(firstByteOfBlock(p, 5) == 0x77, "and never the foreign file");

        // The copy is a file too, and another program can rewrite it. It is
        // then left alone and the guest's disk goes, whole, to a fresh copy
        // (bug hunt 2026-12-01; before, its blocks were merged into whatever
        // had been put there: the copy carried no stamp to check against).
        const auto copyTime = fs::last_write_time(copy);
        writeRaw(copy, 16, 0x66);
        fs::last_write_time(copy, copyTime);
        check(fs::last_write_time(copy) == copyTime, "replacement keeps the copy mtime");
        blk.assign(kBlk, 0xB3);
        check(b.writeBlock(6, blk.data()) && b.saveDirty() && !b.hasUnsavedChanges(),
              "the save lands, in a new copy");
        const fs::path copy2 = b.path();
        check(copy2 != copy && copy2 != p &&
                  copy2.filename().string().find("synced.guest-") == 0,
              "a fresh copy beside the image");
        check(fs::file_size(copy) == 16 * kBlk && firstByteOfBlock(copy, 6) == 0x66,
              "the rewritten copy is left as the other program wrote it");
        check(fs::exists(copy2) && fs::file_size(copy2) == 16 * kBlk &&
                  firstByteOfBlock(copy2, 2) == 0xA1 && firstByteOfBlock(copy2, 5) == 0xB2 &&
                  firstByteOfBlock(copy2, 6) == 0xB3,
              "the new copy holds the guest's whole disk");
        check(b.divertedFrom() == p.string(), "still diverted from the image");
        blk.assign(kBlk, 0xB4);
        check(b.writeBlock(7, blk.data()) && b.saveDirty() && b.path() == copy2.string() &&
                  firstByteOfBlock(copy2, 7) == 0xB4,
              "and its later saves patch the new copy");

        // The copy deleted (it looks like junk beside the image): only the
        // dirty blocks travel, so patching it again could never work — every
        // later save failed, the quit included. The save starts a fresh copy
        // and sends it the whole volume.
        std::error_code rmEc;
        fs::remove(copy2, rmEc);
        blk.assign(kBlk, 0xB5);
        check(b.writeBlock(8, blk.data()) && b.saveDirty() && !b.hasUnsavedChanges(),
              "a save after the copy was deleted lands");
        const fs::path copy3 = b.path();
        check(copy3 != copy2 && copy3 != copy && copy3 != p &&
                  copy3.filename().string().find("synced.guest-") == 0,
              "in a fresh copy beside the image");
        check(fs::exists(copy3) && fs::file_size(copy3) == 16 * kBlk &&
                  firstByteOfBlock(copy3, 2) == 0xA1 && firstByteOfBlock(copy3, 7) == 0xB4 &&
                  firstByteOfBlock(copy3, 8) == 0xB5,
              "which holds the guest's whole disk");

        // The image mounted again (the user took the other program's
        // version) is an ordinary mount: its saves go to it, not to a copy.
        pom2::Block512Backing again;
        again.setWriteBackEnabled(true);
        check(again.loadImage(p.string()), "the replaced image mounts again");
        blk.assign(kBlk, 0xC3);
        check(again.writeBlock(3, blk.data()) && again.saveDirty() && firstByteOfBlock(p, 3) == 0xC3 &&
                  again.path() == p.string() && again.divertedFrom().empty(),
              "a fresh mount of the image saves into it");
    }
    // 6. A 2IMG diverts to a bare volume and keeps its base offset for states.
    {
        const fs::path p = dir / "enveloped.2mg";
        writeLocked2mg(p, 8);
        {   // unlock it: clear the flags word
            std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);
            f.seekp(16);
            const char zero[4] = {0, 0, 0, 0};
            f.write(zero, 4);
        }
        pom2::Block512Backing b;
        b.setWriteBackEnabled(true);
        check(b.loadImage(p.string()) && b.imageDataOffset() == 64, "the 2IMG mounts");
        writeRaw(p, 40, 0x55);   // replaced by something else entirely
        std::vector<uint8_t> blk(kBlk, 0xE1);
        check(b.writeBlock(1, blk.data()) && b.saveDirty(), "the save diverts");
        check(b.lastError().empty(), "a save that worked leaves no refusal behind");
        const fs::path copy = b.path();
        check(copy.extension() == ".hdv" && fs::file_size(copy) == 8 * kBlk && firstByteOfBlock(copy, 1) == 0xE1,
              "to a bare .hdv volume");
        check(b.imageDataOffset() == 64, "the base image's offset is unchanged");
    }

    // 7. Two captures of the image in flight when it is replaced (a sync or
    //    an eject during a background save): the late one's verdict about
    //    the image must not touch the copy made since. It re-armed the
    //    whole-volume capture for good, over a copy that already existed.
    {
        const fs::path p = dir / "late.hdv";
        writeRaw(p, 16, 0x11);
        pom2::Block512Backing b;
        b.setWriteBackEnabled(true);
        check(b.loadImage(p.string()), "the image mounts");
        std::vector<uint8_t> blk(kBlk, 0xD1);
        check(b.writeBlock(2, blk.data()), "a first write");
        auto first = b.takeWriteBack();
        check(b.writeBlock(3, blk.data()), "a second write");
        auto second = b.takeWriteBack();
        check(first.valid && second.valid && first.path == p.string() &&
                  second.path == p.string(),
              "two captures of the image");
        writeRaw(p, 32, 0x77);                   // another program replaces it
        std::string error;
        check(!pom2::Block512Backing::commitWriteBack(std::move(first), error),
              "the first commit refuses the replaced image");
        b.restoreDirty({2});
        check(b.writeBlock(4, blk.data()), "the guest writes on");
        auto divert = b.takeWriteBack();
        check(divert.valid && divert.path != p.string() && !divert.wholeVolume.empty(),
              "the next capture diverts, whole");
        const std::string copy = divert.path;
        check(pom2::Block512Backing::commitWriteBack(std::move(divert), error) && fs::exists(copy),
              "and creates the copy");
        check(!pom2::Block512Backing::commitWriteBack(std::move(second), error),
              "the late commit refuses the image too");
        check(b.writeBlock(5, blk.data()), "the guest writes again");
        auto next = b.takeWriteBack();
        check(next.valid && next.path == copy && next.wholeVolume.empty(),
              "the copy stands, and only the dirty blocks travel");
        check(pom2::Block512Backing::commitWriteBack(std::move(next), error) &&
                  firstByteOfBlock(copy, 5) == 0xD1 && firstByteOfBlock(p, 5) == 0x77,
              "the save patches the copy");
    }

    std::error_code ec;
    fs::remove_all(dir, ec);

    if (failures) {
        std::printf("block512_notch_flush: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("block512_notch_flush: OK\n");
    return 0;
}
