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

// served_media_mount — one image, one writer (2026-12-04). A file the Real
// hardware window's ADT server serves to a real Apple II is in no drive, so
// "one image, one drive" did not see it, and any mount path put it in a
// drive while the real Apple wrote into it. The server's claim
// (ServedMediaFiles.h, taken by AdtServer::claim) is now read by that rule:
//
//   1. a slot drive that took a served file back at a restore is emptied
//      again (`dropDuplicateMounts`), with a warning naming the server;
//   2. the raw helpers (`mountDiskII`, `mountBlockCard`) and the
//      coordinator's commands (`mountDiskII`, `mountMediaBay`) refuse it,
//      the error naming the server — whatever drive, its own bay included;
//   3. another spelling of the file is the same file;
//   4. the server stopped, the file is free again;
//   5. a file ANOTHER POM2 process serves is refused too, by its "served"
//      lock — taken here by hand, as a second process would hold it;
//   6. the //c+'s on-board 3.5" drives, which are not on the slot bus,
//      refuse a served file in `EmulationController::mount35` itself.
//
// The claim itself (what the server refuses at Start, the claim's life) is
// pinned by `adt_server`. A claim here is taken by hand: no serial port.

#include "TestTempPath.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "MediaMount.h"
#include "ProDOSHardDiskCard.h"
#include "ServedMediaFiles.h"
#include "Settings.h"
#include "SlotBus.h"
#include "StorageCoordinator.h"
#include "Utf8Path.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace {

int failures = 0;

void expect(bool ok, const std::string& what)
{
    std::cout << (ok ? "[ OK ] " : "FAIL: ") << what << "\n";
    if (!ok) ++failures;
}

bool has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

std::string writeImage(const std::string& name, std::size_t bytes, std::uint8_t fill)
{
    const auto path = pom2test::tempDir() / pom2::fsPath(name);
    const std::vector<std::uint8_t> contents(bytes, fill);
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(contents.data()),
                 static_cast<std::streamsize>(contents.size()));
    return pom2::utf8(path);
}

}  // namespace

int main()
{
    const std::string disk = writeImage("pom2_served_mount.dsk", 35u * 16u * 256u, 0x77);
    const std::string hdv = writeImage("pom2_served_mount.hdv", 8u * 512u, 0x78);
    const std::string ownHdv = writeImage("pom2_served_mount_own.hdv", 8u * 512u, 0x79);
    const std::string by = "the Real hardware server (Tools > Real hardware)";

    EmulationController ctrl;
    pom2::StorageCoordinator storage;
    pom2::Settings settings;
    settings.setReadOnly(true);   // the coordinator persists: never the real state.cfg
    DiskIICard* card = nullptr;
    ProDOSHardDiskCard* hdvCard = nullptr;
    {
        auto state = ctrl.lockState();
        state.memory().slotBus().plug(6, std::make_unique<DiskIICard>(6));
        state.memory().slotBus().plug(5, std::make_unique<ProDOSHardDiskCard>(5));
        card = dynamic_cast<DiskIICard*>(state.memory().slotBus().peripheral(6));
        hdvCard = dynamic_cast<ProDOSHardDiskCard*>(state.memory().slotBus().peripheral(5));
    }
    if (!card || !hdvCard) { std::cout << "FAIL: the cards did not plug\n"; return 1; }

    std::string err;
    expect(pom2::mountBlockCard(ctrl, *hdvCard, ownHdv, err), "an HDV of its own in bay 1 (" + err + ")");
    // Mounted BEFORE it is served, as a slot rebuild's restore would put it
    // back in its remembered drive.
    err.clear();
    expect(pom2::mountDiskII(ctrl, *card, 1, disk, err), "the disk mounts while not served (" + err + ")");

    pom2::ServedMediaFileHold servedDisk, servedHdv;
    servedDisk.hold(disk, by);
    servedHdv.hold(hdv, by);

    // 1. The restore-time half.
    std::vector<std::string> warnings;
    bool stillThere = true;
    {
        auto state = ctrl.lockState();
        pom2::dropDuplicateMounts(state.memory().slotBus(), &warnings);
        stillThere = card->isDiskLoaded(1);
    }
    expect(!stillThere, "a restore that took a served file back empties the drive");
    expect(warnings.size() == 1 && has(warnings[0], "Real hardware"),
           "...and says why (" + (warnings.empty() ? std::string("no warning") : warnings[0]) + ")");
    {
        auto state = ctrl.lockState();
        expect(hdvCard->isImageLoaded(), "...leaving a drive that holds another file alone");
    }

    // 2. Every mount refuses it, naming the server.
    err.clear();
    expect(!pom2::mountDiskII(ctrl, *card, 1, disk, err) && has(err, "Real hardware"),
           "mountDiskII refuses a served file (" + err + ")");
    auto dup = storage.mountDiskII(ctrl, settings, 6, 1, disk, false);
    expect(!dup.ok && has(dup.error, "Real hardware"),
           "StorageCoordinator::mountDiskII refuses it (" + dup.error + ")");
    dup = storage.mountMediaBay(ctrl, settings, 5, 1, hdv);
    expect(!dup.ok && has(dup.error, "Real hardware"),
           "StorageCoordinator::mountMediaBay refuses it (" + dup.error + ")");
    err.clear();
    expect(!pom2::mountBlockCard(ctrl, *hdvCard, hdv, err) && has(err, "Real hardware"),
           "mountBlockCard refuses it in place of its bay's own medium (" + err + ")");
    {
        auto state = ctrl.lockState();
        expect(!card->isDiskLoaded(1), "...and the refusals mounted nothing");
    }

    // 3. Another spelling.
    const std::string dotted = pom2::utf8(pom2::fsPath(disk).parent_path() / "." /
                                          pom2::fsPath(disk).filename());
    err.clear();
    expect(pom2::imageMountedElsewhere(ctrl, dotted, "", err) && has(err, "Real hardware"),
           "another spelling of the served file is the same file");

    // 4. The server stops.
    servedDisk.release();
    servedHdv.release();
    err.clear();
    expect(!pom2::imageMountedElsewhere(ctrl, disk, "", err) &&
               !pom2::imageMountedElsewhere(ctrl, hdv, "", err),
           "the server stopped, the files are free again (" + err + ")");
    err.clear();
    expect(pom2::mountDiskII(ctrl, *card, 1, disk, err), "...and the disk mounts (" + err + ")");

    // 5. Served by another POM2: only the "served" lock says so.
    {
        const std::string other = writeImage("pom2_served_mount_other.hdv", 8u * 512u, 0x7A);
        auto lock = std::make_unique<pom2::MediaFileLock>(other + pom2::kServedLockSuffix);
        if (!lock->locked()) {
            std::cout << "note: no lock folder here, the cross-process refusal is skipped\n";
        } else {
            err.clear();
            expect(pom2::imageMountedElsewhere(ctrl, other, "", err) && has(err, "another POM2"),
                   "a file another POM2 serves is refused (" + err + ")");
            err.clear();
            expect(!pom2::mountBlockCard(ctrl, *hdvCard, other, err) && has(err, "another POM2"),
                   "...by a mount too (" + err + ")");
            lock.reset();
            err.clear();
            expect(!pom2::imageMountedElsewhere(ctrl, other, "", err),
                   "...and free once that server stopped (" + err + ")");
        }
        // A plain mount elsewhere is NOT a refusal: two windows may share an image.
        pom2::MediaFileLock plain(other);
        err.clear();
        expect(!pom2::imageMountedElsewhere(ctrl, other, "", err),
               "a file another POM2 merely mounts is not refused (" + err + ")");
        std::error_code ec2;
        std::filesystem::remove(pom2::fsPath(other), ec2);
    }

    // 5b. Served by another POM2 that took its lock on the image's canonical
    //     form (ServedMediaFileHold::hold does, beside the name it was
    //     given): a mount through a link, or in another case on a
    //     case-insensitive volume, is the same file (bug hunt 2026-12-22 —
    //     the lock name "x.pom2-served" is no file, so canonicalising it
    //     never resolved the link or the case).
    {
        const std::string other = writeImage("pom2_served_mount_canon.hdv", 8u * 512u, 0x7C);
        std::error_code ec2;
        const std::string real = pom2::utf8(std::filesystem::weakly_canonical(pom2::fsPath(other), ec2));
        auto lock = std::make_unique<pom2::MediaFileLock>(real + pom2::kServedLockSuffix);
        if (!lock->locked()) {
            std::cout << "note: no lock folder here, the canonical-form refusals are skipped\n";
        } else {
            err.clear();
            expect(pom2::imageMountedElsewhere(ctrl, other, "", err) && has(err, "another POM2"),
                   "the file itself is refused (" + err + ")");
            const auto link = pom2::fsPath(other).parent_path() / "pom2_served_mount_link.hdv";
            std::filesystem::remove(link, ec2);
            std::filesystem::create_symlink(pom2::fsPath(other).filename(), link, ec2);
            if (ec2) {
                std::cout << "note: skipped: no symbolic link here (" << ec2.message() << ")\n";
            } else {
                err.clear();
                expect(pom2::imageMountedElsewhere(ctrl, pom2::utf8(link), "", err) &&
                           has(err, "another POM2"),
                       "a link to it is refused (" + err + ")");
                std::filesystem::remove(link, ec2);
            }
            // Case-insensitive volume? The flipped name of a file that exists.
            std::string flipped = other;
            const auto at = flipped.rfind("pom2_served_mount_canon");
            for (std::size_t i = at; i < flipped.size(); ++i)
                if (flipped[i] >= 'a' && flipped[i] <= 'z') flipped[i] = static_cast<char>(flipped[i] - 32);
            const bool caseless = std::filesystem::exists(pom2::fsPath(flipped), ec2);
            const bool folds = caseless &&
                pom2::utf8(std::filesystem::weakly_canonical(pom2::fsPath(flipped), ec2)) == real;
            if (!caseless) {
                std::cout << "note: skipped: this volume tells cases apart\n";
            } else if (!folds) {
                // A known limit, not a pass: where the library's canonical
                // form keeps the spelling it was given, the lock cannot be
                // found by name. Said, so a reader of the log knows.
                std::cout << "note: skipped: weakly_canonical keeps the case here, "
                             "a case-flipped mount is NOT seen as served\n";
            } else {
                err.clear();
                expect(pom2::imageMountedElsewhere(ctrl, flipped, "", err) && has(err, "another POM2"),
                       "the case-flipped name is refused (" + err + ")");
            }

            // A restore that put the file back into a drive empties it.
            {
                auto state = ctrl.lockState();
                (void)hdvCard->ejectImage();
                expect(hdvCard->loadImage(other), "a restore loads the remembered path into bay 1");
            }
            std::vector<std::string> restoreWarnings;
            bool kept = true;
            {
                auto state = ctrl.lockState();
                pom2::dropDuplicateMounts(state.memory().slotBus(), &restoreWarnings);
                kept = hdvCard->isImageLoaded();
            }
            expect(!kept, "dropDuplicateMounts empties a drive another POM2 serves the file of");
            expect(restoreWarnings.size() == 1 && has(restoreWarnings[0], "another POM2"),
                   "...and says why (" +
                       (restoreWarnings.empty() ? std::string("no warning") : restoreWarnings[0]) + ")");
        }
        lock.reset();
        std::filesystem::remove(pom2::fsPath(other), ec2);
    }

    // 6. The on-board 3.5" drives.
    {
        const std::string po = writeImage("pom2_served_mount_35.po", 1600u * 512u, 0x00);
        pom2::ServedMediaFileHold served35;
        served35.hold(po, by);
        expect(!ctrl.mount35(0, po, /*click=*/false), "mount35 refuses a served file");
        {
            auto state = ctrl.lockState();
            expect(!ctrl.disk35(0).isLoaded(), "...and the bay stays empty");
        }
        served35.release();
        expect(ctrl.mount35(0, po, /*click=*/false), "...and takes it once the server stopped");
        (void)ctrl.eject35(0);
        std::error_code ec2;
        std::filesystem::remove(pom2::fsPath(po), ec2);
    }

    {
        // The cards save nothing (no guest write); empty them before the
        // files go, so no claim outlives its file.
        auto state = ctrl.lockState();
        (void)card->ejectDisk(1);
        (void)hdvCard->ejectImage();
    }
    std::error_code ec;
    std::filesystem::remove(pom2::fsPath(disk), ec);
    std::filesystem::remove(pom2::fsPath(hdv), ec);
    std::filesystem::remove(pom2::fsPath(ownHdv), ec);
    if (failures) { std::cout << "FAILED: " << failures << "\n"; return 1; }
    std::cout << "PASS: served_media_mount\n";
    return 0;
}
