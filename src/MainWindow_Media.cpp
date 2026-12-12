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

// MainWindow_Media — mount, eject and boot policy, plus the slot-bus queries
// the rest of the frontend asks its questions through.
//
// The split from MainWindow_StoragePanels is deliberate and is the one worth
// keeping: everything here decides WHAT happens to media (which slot an image
// belongs in, whether a card has to be auto-plugged to boot it, what an eject
// commits), and nothing here draws anything. The panels call in; nothing here
// calls back out to ImGui.
//
// Two rules govern the whole file, both learned the hard way and both
// documented in CLAUDE.md:
//
//   * Never hold `stateMutex` across file I/O. Every mount goes through the
//     two-phase form in MediaMount.h — read and decode unlocked, take the
//     lock only to swap the finished object in. A 32 MB image is 12.8 ms of
//     read against a 20 ms PAL frame, and the lock is held by the CPU worker
//     and the UI thread both.
//   * The `primaryX()` / `xCards()` queries walk SlotBus TOPOLOGY only, which
//     is UI-thread-confined, so they do not take the lock. They must stay
//     that way: adding a read of emulated state to one of them would make
//     every caller wrong at once.

#include "MainWindow.h"
#include "MediaSource.h"

#include "Block512Backing.h"
#include "CffaCard.h"
#include "Disk35Image.h"
#include "DiskBuilder.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "DriveRackMount.h"
#include "EmulationController.h"
#include "Logger.h"
#include "MediaMount.h"
#include "MediaBoot.h"
#include "Memory.h"
#include "MountableMediaCard.h"
#include "ProDOSBlockCard.h"
#include "ProDOSDiskFs.h"
#include "ProDOSHardDiskCard.h"
#include "ProDOSVolume.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "SlotCardCatalog.h"
#include "SlotProvisioningCoordinator.h"
#include "SmartPort35Unit.h"
#include "SmartPortCard.h"
#include "SmartPortHdvUnit.h"
#include "SmartPortUnit.h"
#include "StorageCoordinator.h"
#include "SuperSerialCard.h"
#include "SystemProfile.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cstdint>
#include <cctype>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

void MainWindow::bootHdvImage()
{
    pom2::ProDOSBlockCard* dev = hdvDevice();
    if (!dev || !dev->isImageLoaded()) {
        tapeStatusMessage = "HDV boot failed: no image loaded";
        tapeStatusUntil   = lastFrameTime + 4.0;
        return;
    }
    // Under the lock, same reason as kioskRescanDisks: this is a reference
    // into live card state that another thread can reassign.
    std::string p;
    {
        std::lock_guard<std::mutex> lk(controller->stateMutex());
        p = dev->getImagePath();
    }
    // Boot from the slot the HDV/CFFA card is actually plugged in — the user
    // can move it to slot 2 / 7 / etc. via Slot Configuration and the
    // boot path follows. The card's slot ROM bakes its slot number into
    // the ProDOS dispatcher trampolines, so `bootFromSlot(N)` lands on
    // the right $C(N)00 entry point automatically.
    std::string error;
    const bool booted = pom2::bootMountedMedia(*controller, dev->getSlot(), 0, error);
    tapeStatusMessage = booted ? "Booting HDV (slot " +
        std::to_string(dev->getSlot()) + "): " + p : "HDV boot failed: " + error;
    tapeStatusUntil   = lastFrameTime + 4.0;
}

void MainWindow::serviceGuestEjects()
{
    // Taken under the lock, carried out without it: `ejectMediaBay` takes the
    // lock itself (non-recursive) and splits the write-back off it. A refused
    // eject leaves the disk in, as a failed commit always does.
    // A request whose disk is no longer in the bay (one mounted there since)
    // is dropped: the guest ejected THAT disk, not this one.
    std::vector<std::pair<int, int>> todo;
    {
        auto state = controller->lockState();
        for (int slot = 1; slot <= 7; ++slot) {
            auto* media = dynamic_cast<pom2::MountableMediaCard*>(
                state.memory().slotBus().peripheral(slot));
            if (!media) continue;
            for (const auto& r : media->takeGuestEjectRequests()) {
                if (media->bayMediaIdentity(r.bay) == r.mediaId)
                    todo.emplace_back(slot, r.bay);
                else
                    media->cancelGuestEject(r.bay);
            }
        }
    }
    for (const auto& [slot, bay] : todo) {
        if (ejectMediaBay(slot, bay, false)) continue;
        // Refused (the write-back failed): the disk stays, and the guest
        // sees it again instead of an empty drive that never empties.
        auto state = controller->lockState();
        if (auto* media = dynamic_cast<pom2::MountableMediaCard*>(
                state.memory().slotBus().peripheral(slot)))
            media->cancelGuestEject(bay);
    }
}

bool MainWindow::ejectMediaBay(int slot, int index, bool diskII)
{
    // Addressed by SLOT + bay rather than by a card pointer: the status bar
    // builds its rows from a value snapshot taken under the lock and released
    // before drawing, so by the time the user clicks, any pointer captured
    // back then could belong to a card a Slot-Config Apply has since deleted.
    // Re-resolving through the bus is what makes the click safe — and the
    // coordinator re-resolves under its OWN lock, which is why delegating
    // keeps that property instead of losing it.
    //
    // DELEGATED, not hand-rolled. The duplicate this replaces was the
    // most-clicked eject in the UI and got persistence wrong three ways the
    // coordinator already has covered:
    //   * it built `disk_path_slot<N>` for BOTH drives, so ejecting drive 2
    //     cleared drive 1's path and left `_drive2` set — after a crash or a
    //     kill, drive 1 came back empty and the disk the user had just
    //     ejected came back mounted (`diskIIPathSettingKey` appends
    //     `_drive2` for drive 1, and `restoreMediaFromSettings` reads both).
    //   * it had no `genericMediaCard` branch, so ejecting a Liron 3.5" left
    //     `media_slot<N>_bay<B>_path` set — verbatim the bug
    //     tests/storage_coordinator_test.cpp records as fixed in the
    //     coordinator.
    //   * it skipped the auto-provision / host-folder guards.
    // The eject itself is also a whole-file settings write plus a possible
    // write-back commit; the coordinator splits that into three critical
    // sections so neither runs under `stateMutex` (this file's own header
    // rule, and CLAUDE.md's).
    std::string label;
    if (slot < 0) {
        // A //c+ on-board Sony mechanism: no slot card owns it, the
        // controller's on-board pair does (the status bar lists them ahead
        // of the bus, as the Drives rack does).
        label = index == 0 ? std::string("the internal 3.5\" drive")
                           : "external 3.5\" drive " + std::to_string(index);
    } else if (diskII) {
        label = "slot " + std::to_string(slot) + " drive " +
                std::to_string(index + 1);
    } else {
        label = "slot " + std::to_string(slot);
        // Topology-only read for the label. Taken under the lock because the
        // card can be deleted by a Slot-Config Apply, released before the
        // command runs: `lockState()` is non-recursive and the coordinator
        // takes it itself.
        int bays = 1;
        {
            auto state = controller->lockState();
            auto* media = dynamic_cast<pom2::MountableMediaCard*>(
                state.memory().slotBus().peripheral(slot));
            if (!media) return false;
            bays = media->bayCount();
        }
        if (bays > 1) label += " bay " + std::to_string(index + 1);
    }

    const auto r =
        slot < 0 ? storageCoordinator_->ejectDisk35(*controller, *settings,
                                                    index, /*onboard=*/true)
        : diskII ? storageCoordinator_->ejectDiskII(*controller, *settings,
                                                    slot, index)
                 : storageCoordinator_->ejectMediaBay(*controller, *settings,
                                                      slot, index);

    // A refused eject leaves the medium MOUNTED on purpose: the write-back
    // failed, so dropping it would lose the only copy of the writes.
    tapeStatusMessage = r.ok
        ? ("Ejected " + label)
        : ("Eject refused for " + label + " — " +
           (r.error.empty() ? std::string("the image could not be saved")
                            : r.error) +
           ", so it stays mounted");
    tapeStatusUntil = lastFrameTime + (r.ok ? 3.0 : 8.0);
    if (!r.ok) pom2::log().warn("Media", tapeStatusMessage);
    return r.ok;
}

void MainWindow::ejectAllDisks()
{
    // One locked pass over the whole topology — Disk II (BOTH drives), every
    // block device, every SmartPort unit and the on-board 3.5" pair — with the
    // settings writes applied after the lock is released.
    //
    // Two things the hand-rolled version got wrong. It called `ejectDisk()`
    // with the default argument, so it only ever ejected drive 1 and left
    // drive 2's medium mounted with its path still persisted. And it ignored
    // every eject's return value, so a medium whose write-back failed was
    // reported as ejected: the failure is exactly when the user needs to know,
    // because the card keeps that disk mounted so the write can be retried.
    const auto result = storageCoordinator_->ejectAllMedia(*controller, *settings);

    if (!result.ok()) {
        std::string msg = "Eject failed (media left mounted): ";
        for (size_t i = 0; i < result.failures.size(); ++i)
            msg += (i ? "; " : "") + result.failures[i];
        tapeStatusMessage = std::move(msg);
    } else {
        tapeStatusMessage = result.changed ? "Eject completed"
                                           : "Nothing was mounted";
    }
    tapeStatusUntil = lastFrameTime + 3.0;
}

void MainWindow::setHostFolderSync(int slot, int bay, bool on)
{
    const auto r = storageCoordinator_->setMediaBayWriteBack(*controller, *settings, slot, bay, on);
    tapeStatusMessage = !r.ok ? "Host folder: " + r.error
        : on ? "Host folder: guest changes are written to it on eject"
             : "Host folder: guest changes stay in memory";
    tapeStatusUntil = lastFrameTime + 4.0;
}

bool MainWindow::routeMount35(int driveIdx, const std::string& path,
                              std::string& errOut)
{
    // One routing rule for 3.5" media, in the coordinator: a plugged SmartPort
    // card's units own it (auto-creating a SmartPort35Unit on the target bay,
    // flushing whatever was there first so a failed write-back aborts the
    // mount rather than losing the writes), and only without one does it fall
    // through to the //c+ on-board hub. Callers keep this signature; the CLI
    // insert+boot path and the Library share it.
    const auto r = storageCoordinator_->mountDisk35(*controller, *settings,
                                                    driveIdx, path);
    if (!r.ok) errOut = r.error;
    return r.ok;
}

bool MainWindow::routeMountHdv(const std::string& path, int& bootSlotOut,
                               std::string& errOut, std::string* noticeOut)
{
    if (noticeOut) noticeOut->clear();
    // On //c-class the cffa/hdv slot cards are ROM-masked by the forced
    // INTCXROM and can't boot ($Cn00 reads internal ROM, not the card) —
    // the only bootable block device is the on-board SmartPort (slot 5),
    // so skip the dedicated-HDV-card branch there and route HDV to the
    // SmartPort unit. See project_iic_smartport_boot.
    const bool iicClass =
        (activeProfile == pom2::SystemProfile::AppleIIc ||
         activeProfile == pom2::SystemProfile::AppleIIcPlus ||
         activeProfile == pom2::SystemProfile::AppleIIcPAL);
    // Prefer a dedicated HDV-class card — the MAME-faithful CffaCard if
    // plugged, else the synthetic ProDOSHardDiskCard; else route to a
    // SmartPort card's unit 0 (auto-creating a SmartPortHdvUnit). Promoted
    // from a lambda in renderDiskLibraryWindow.
    if (!iicClass) {
        if (pom2::ProDOSBlockCard* dev = hdvDevice()) {
            // Two-phase: up to 32 MiB read with no lock held, then the lock
            // only for the 2IMG parse and the swap. This was the largest
            // single stall in the tree — 12.8 ms warm-cache, most of a PAL
            // frame with the machine and the window both stopped.
            // Same two-phase read, and the coordinator writes hdv_path with
            // the mount instead of leaving it for the next shutdown.
            const int slot = dev->getSlot();
            const auto r = storageCoordinator_->mountMediaBay(
                *controller, *settings, slot, 0, path);
            if (noticeOut) *noticeOut = r.notice;
            if (!r.ok) {
                errOut = r.error;
                hdvStatus = "no image mounted";
                return false;
            }
            hdvPath = path;
            hdvStatus = "loaded: " + path;
            bootSlotOut = slot;
            return true;
        }
    }
    if (primarySmartPortCard()) {
        // Through the coordinator: it flushes the outgoing unit before the
        // type swap destroys it, reads the image with no lock held, and
        // writes the unit keys through `appendMediaBaySettingUpdates` — which
        // is where the auto-provisioned-slot guard lives. The hand-rolled
        // block this replaces wrote `smartport_slotN_unit0_*` unconditionally,
        // so a card `ensureSmartPortCardForBoot` plugged for a one-shot
        // drag-and-drop boot — session-local by contract — persisted its
        // media over the user's real configuration.
        const auto mounted = storageCoordinator_->mountHdv(
            *controller, *settings, path, /*smartPortOnly=*/true);
        if (!mounted.ok) {
            errOut = mounted.error;
            return false;
        }
        bootSlotOut = mounted.bootSlot;
        return true;
    }
    // A Liron: its chain takes hard disks too (2026-09-11); a DAN ][ and a
    // SCSI card nothing else. Unit 0 is the one the firmware boots, so "mount
    // and boot" goes there.
    if (const int slot = pom2::StorageCoordinator::hardDiskBaySlot(
            controller->memory().slotBus()); slot >= 0) {
        const auto r = storageCoordinator_->mountMediaBay(
            *controller, *settings, slot, 0, path);
        if (!r.ok) { errOut = r.error; return false; }
        bootSlotOut = slot;
        return true;
    }
    errOut = "no HDV, SmartPort, Liron or SCSI card plugged";
    return false;
}

pom2::ProDOSBlockCard* MainWindow::hdvDevice() const
{
    // The CFFA-outranks-HDV preference is the coordinator's rule now, so the
    // menus, the AI server and the boot path cannot drift apart on it.
    return storageCoordinator_->topology(controller->memory().slotBus())
        .preferredBlock();
}

// Bus *topology* reads (which slot holds which card) are UI-thread-confined:
// every writer — plugSlotsFromSettings, applyProfile, the slot-config
// rebuild — runs on this thread, and the worker only ever reads the table.
// A lock here would protect nothing while reading as though it did; per-card
// *state* is a different matter and does go through lockState().
std::vector<pom2::ProDOSBlockCard*> MainWindow::blockCards() const
{
    // Walk the bus (slots 1..7) and cross-cast each plugged peripheral to
    // the ProDOSBlockCard mix-in. Both implementers (ProDOSHardDiskCard,
    // CffaCard) inherit SlotPeripheral *and* ProDOSBlockCard, so the
    // dynamic_cast side-cast succeeds for exactly those and yields nullptr
    // for everything else. Slot order is ascending, matching the "lowest
    // slot is primary" convention used for primaryDiskII()/primaryHdvCard().
    return storageCoordinator_->topology(controller->memory().slotBus())
        .blockCards;
}

std::vector<pom2::SmartPortCard*> MainWindow::smartPortCards() const
{
    return storageCoordinator_->topology(controller->memory().slotBus())
        .smartPortCards;
}

std::vector<DiskIICard*> MainWindow::diskIICards() const
{
    return storageCoordinator_->topology(controller->memory().slotBus())
        .diskIICards;
}

std::vector<SuperSerialCard*> MainWindow::serialCards() const
{
    // Slot-ascending, which is what makes "the primary is the first" true.
    std::vector<SuperSerialCard*> out;
    SlotBus& bus = controller->memory().slotBus();
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot)
        if (auto* ssc = dynamic_cast<SuperSerialCard*>(bus.peripheral(slot)))
            out.push_back(ssc);
    return out;
}

SuperSerialCard* MainWindow::primarySerialCard() const
{
    const auto cards = serialCards();
    return cards.empty() ? nullptr : cards.front();
}

DiskIICard* MainWindow::primaryDiskII() const
{
    return storageCoordinator_->topology(controller->memory().slotBus())
        .primaryDiskII;
}

ProDOSHardDiskCard* MainWindow::primaryHdvCard() const
{
    return storageCoordinator_->topology(controller->memory().slotBus())
        .primaryHdv;
}

pom2::SmartPortCard* MainWindow::primarySmartPortCard() const
{
    return storageCoordinator_->topology(controller->memory().slotBus())
        .primarySmartPort;
}

bool MainWindow::flushSlotMedia(std::string& err)
{
    // The coordinator walks the same three families (Disk II pending writes,
    // block devices, SmartPort units) and aggregates the same failure text.
    // It is the flush half of the rebuild transaction — only a successful one
    // may prepare a teardown — so it has to be the same code as the one the
    // rebuild path uses, not a second copy that can drift.
    //
    // Two-phase for the bays that offer it (a Liron's 800 KB 3.5" images):
    // captured under the lock, written with it released. Everything else still
    // writes inline, which makes this one of the documented exceptions to
    // CLAUDE.md's "never hold stateMutex across file I/O" — so, precisely,
    // why it is allowed here:
    //
    //   * The three desktop callers — quit (`MainWindow.cpp`), the profile
    //     switch and the slot-rebuild Apply (`MainWindow_Slots.cpp`) — all
    //     call `controller->stop()` FIRST. There is no CPU worker to stall
    //     and no frame being painted behind it.
    //   * The fourth is the WASM session heartbeat (`MainWindow_Session.cpp`),
    //     which does run mid-session — but the browser build has no worker
    //     thread at all (`EmulationController` guards its `std::thread` with
    //     `#ifndef __EMSCRIPTEN__`; the CPU is driven from the RAF loop on
    //     this very thread), so the lock is uncontended and the cost is main
    //     loop time, not a stolen frame. Its writes land in IDBFS, i.e. in
    //     memory.
    //
    // The day a card without a capture path is flushed from a running desktop
    // machine, that card needs a `prepare*` half — not a comment.
    std::vector<pom2::StorageCoordinator::DeferredFlush> deferred;
    bool ok;
    {
        std::lock_guard<std::mutex> lk(controller->stateMutex());
        ok = storageCoordinator_->flushAll(controller->memory().slotBus(), err,
                                           &deferred);
    }
    if (!storageCoordinator_->commitDeferredFlushes(*controller, deferred, err))
        ok = false;
    return ok;
}

int MainWindow::ensureHdvCardForBoot()
{
    // Preference order and the session-only marking both live in the
    // coordinator, so the CLI, drag-and-drop and Floppy Emu paths cannot
    // disagree about which target a boot should use.
    //
    // Behaviour change, deliberate: on a //c-class profile this now REFUSES
    // when no SmartPort target exists, instead of falling through to plug an
    // HDV card. Slot cards there are ROM-masked by the forced INTCXROM and
    // cannot boot ($Cn00 reads internal ROM, not the card), so the old
    // fallback conjured a card that could never be booted from and then
    // reported success.
    const auto r = slotProvisioningCoordinator_->ensureHdvBootTarget(
        *controller, *settings, activeProfile);
    if (!r && !r.error.empty()) pom2::log().warn("Slots", r.error);
    return r.slot;
}

int MainWindow::ensureSmartPortCardForBoot()
{
    const auto r = slotProvisioningCoordinator_->ensureSmartPortBootTarget(
        *controller, activeProfile);
    if (!r && !r.error.empty()) pom2::log().warn("Slots", r.error);
    return r.slot;
}

/// Where New Blank writes: the tree's disks_5.4 when there is one, else the
/// user's own. Relative to the working directory it wrote INSIDE the macOS
/// bundle (GLFW's chdir to Contents/Resources) or failed in an install
/// folder (bug hunt 2026-12-09). The Library scans both.
static std::string blankDiskRoot()
{
    std::error_code ec;
    for (const char* r : { "disks_5.4", "../disks_5.4", "../../disks_5.4" })
        if (std::filesystem::is_directory(pom2::fsPath(r), ec)) return r;
    return pom2::utf8(pom2::userDataDir() / "disks_5.4");
}

bool MainWindow::insertBlankDiskette(int drive, const std::string& path,
                                    std::string& pathUsed, std::string& errOut)
{
    pathUsed.clear();
    errOut.clear();
    DiskIICard* target = nullptr;
    for (auto* c : diskIICards()) if (c && c->getSlot() == 6) { target = c; break; }
    if (!target) target = primaryDiskII();
    if (!target) { errOut = "no Disk II card in the current config"; return false; }
    const int bay = (drive == 1) ? 1 : 0;

    std::string file = path;
    if (!file.empty()) {
        // The file is always a raw 143 360-byte 16-sector image, whatever it
        // is called, so a name that promises another container is a lie the
        // user finds later: another tool rejects the "WOZ", a `.d13` comes
        // up 16-sector, a `.hdv` is routed to the hard-disk card by every
        // classifier (bug hunt 2026-09-16). Only the names that ARE this.
        std::string ext = pom2::utf8(pom2::fsPath(file).extension());
        for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext != ".dsk" && ext != ".do" && ext != ".po") {
            errOut = file + ": a blank diskette is a 16-sector image — name it "
                            ".dsk, .do or .po";
            return false;
        }
    }
    const bool generated = file.empty();
    if (file.empty()) {
        // A generated name, in the folder the Library scans, so the new disk
        // shows up in the list where the user is already looking. Stamped to
        // the second and then probed: two clicks inside one second must not
        // make the second one fail, and createBlankDiskFile refuses to
        // overwrite (which is the behaviour that protects real disks).
        namespace fs = std::filesystem;
        std::error_code ec;
        const std::string root = blankDiskRoot();
        const std::time_t now = std::time(nullptr);
        std::tm tmv{};
#if defined(_WIN32)
        localtime_s(&tmv, &now);
#else
        localtime_r(&now, &tmv);
#endif
        char stamp[32];
        std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tmv);
        // Create-or-next, never check-then-create: the create is exclusive,
        // so a name another process took between two lines here is simply
        // the next candidate, not a file we replace.
        for (int n = 0; n < 100 && file.empty(); ++n) {
            const std::string cand = root + "/blank-" + stamp +
                (n ? ("-" + std::to_string(n)) : std::string()) + ".dsk";
            std::string err;
            if (DiskImage::createBlankFile(cand, err)) { file = cand; break; }
            if (!fs::exists(pom2::fsPath(cand), ec)) { errOut = err; return false; }   // a real failure
        }
        if (file.empty()) { errOut = "could not find a free name in " + root; return false; }
    }

    if (!generated && !DiskImage::createBlankFile(file, errOut)) return false;
    if (!pom2::mountBlankDiskII(*controller, *target, bay, file, errOut)) {
        // The file was created moments ago and nothing has used it, so the
        // failed mount leaves no orphan behind.
        std::error_code ec;
        std::filesystem::remove(pom2::fsPath(file), ec);
        return false;
    }
    pathUsed = file;
    pom2::log().info("Disk II",
        "new blank diskette (unformatted) in slot " +
        std::to_string(target->getSlot()) + " drive " +
        std::to_string(bay + 1) + ": " + file);
    return true;
}

bool MainWindow::insertFormattedDiskette(int drive, int format,
                                         std::string& pathUsed, std::string& errOut)
{
    pathUsed.clear();
    errOut.clear();
    DiskIICard* target = nullptr;
    for (auto* c : diskIICards()) if (c && c->getSlot() == 6) { target = c; break; }
    if (!target) target = primaryDiskII();
    if (!target) { errOut = "no Disk II card in the current config"; return false; }
    const int bay = (drive == 1) ? 1 : 0;

    // The bytes first: nothing is created on disk for a format that fails.
    const bool prodos = format == 2;
    std::vector<uint8_t> bytes;
    if (prodos) {
        bytes = pom2::prodosfs::ProDOSDisk::format(280, "BLANK", errOut);
        if (bytes.empty()) return false;
        const std::vector<uint8_t> boot = pom2::diskbuild::notBootableSector();
        std::copy(boot.begin(), boot.end(), bytes.begin());
    } else {
        bytes = pom2::diskbuild::blankDos33();
    }
    if (bytes.size() != static_cast<std::size_t>(DiskImage::kBytesPerImage)) {
        errOut = "could not build the disk";
        return false;
    }

    // The same create-or-next as the unformatted diskette: `createBlankFile`
    // is an exclusive create, so the name is ours before a byte is written
    // and a file that got there first is never replaced.
    namespace fs = std::filesystem;
    std::error_code ec;
    const std::string root = blankDiskRoot();
    const std::time_t now = std::time(nullptr);
    std::tm tmv{};
#if defined(_WIN32)
    localtime_s(&tmv, &now);
#else
    localtime_r(&now, &tmv);
#endif
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tmv);
    std::string file;
    for (int n = 0; n < 100 && file.empty(); ++n) {
        const std::string cand = root + (prodos ? "/prodos-" : "/dos33-") + stamp +
            (n ? ("-" + std::to_string(n)) : std::string()) + (prodos ? ".po" : ".dsk");
        std::string err;
        if (DiskImage::createBlankFile(cand, err)) { file = cand; break; }
        if (!fs::exists(pom2::fsPath(cand), ec)) { errOut = err; return false; }   // a real failure
    }
    if (file.empty()) { errOut = "could not find a free name in " + root; return false; }

    bool written = false;
    {
        std::fstream f(pom2::fsPath(file), std::ios::binary | std::ios::in | std::ios::out);
        f.write(reinterpret_cast<const char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
        f.flush();
        written = static_cast<bool>(f);
    }
    if (!written) {
        fs::remove(pom2::fsPath(file), ec);
        errOut = "cannot write " + file;
        return false;
    }
    const auto mounted = storageCoordinator_->mountDiskII(
        *controller, *settings, target->getSlot(), bay, file, /*seekTrackZero=*/false);
    if (!mounted.ok) {
        fs::remove(pom2::fsPath(file), ec);                 // made moments ago, used by nothing
        errOut = mounted.error;
        return false;
    }
    pathUsed = file;
    pom2::log().info("Disk II", std::string("new ") + (prodos ? "ProDOS" : "DOS 3.3") +
        " data disk in slot " + std::to_string(target->getSlot()) + " drive " +
        std::to_string(bay + 1) + ": " + file);
    return true;
}

bool MainWindow::mountOnboard35(int drive, const std::string& path, std::string& errOut)
{
    if (activeProfile != pom2::SystemProfile::AppleIIcPlus) {
        errOut = "Sony 3.5-inch drives require the //c+ profile";
        return false;
    }
    const auto result = storageCoordinator_->mountDisk35(
        *controller, *settings, drive, path, true);
    if (!result.ok) errOut = result.error;
    return result.ok;
}

bool MainWindow::insertAndBootImage(const std::string& source, std::string& errOut)
{
    // A .zip, a .7z, a .gz or a URL: its local image (MediaSource.h). A URL from the
    // File menu arrives already resolved — its download ran off this thread.
    std::string path = source;
    if (pom2::needsMediaResolve(source)) {
        const auto got = pom2::resolveMediaSource(source, pom2::mediaCacheDir());
        if (!got.ok) { errOut = got.error; return false; }
        path = got.localPath;
    }
    // Classify by extension + size, route into the matching slot under the
    // active profile/slot config, then cold-boot. Shared by the CLI
    // positional-disk / --kiosk launcher and (potentially) any future
    // single-call boot entry point. Mirrors the Disk Library "insert +
    // boot" buttons but with no UI surface.
    //
    // No ROM means no Monitor and no Applesoft: the boot PROM would still
    // pull sector 0 and jump into a loader that calls firmware entry points
    // backed by nothing, hanging on a garbage screen. Say so instead of
    // mounting and then reporting a boot that cannot happen.
    if (!romLoaded_) {
        errOut = "This machine has no Apple II ROM, so nothing can start on it.\n\n"
                 "Help > ROM Status shows which ROM file is missing and where to put it.";
        return false;
    }
    switch (classifyDiskForSlot(path)) {
        case DiskSlotClass::Floppy525: {
            // Prefer the Disk II in the conventional boot slot 6; fall back
            // to the primary (lowest-slot) card. Booting a single floppy
            // from a non-6 slot is unconventional and breaks software that
            // hardcodes slot 6 for its loader — matters when the config has
            // Disk II in several slots (primary = lowest = e.g. slot 5).
            DiskIICard* target = nullptr;
            for (auto* c : diskIICards()) if (c && c->getSlot() == 6) { target = c; break; }
            if (!target) target = primaryDiskII();
            if (!target) {
                errOut = "\"" + pom2::utf8(pom2::fsPath(path).filename()) +
                         "\" is a 5.25-inch floppy disk, but this machine has no "
                         "5.25-inch drive (no Disk II card is plugged in).\n\nAdd a "
                         "Disk II card in Devices > Slot Configuration, or pick another machine.";
                return false;
            }
            const bool ok = pom2::mountDiskII(*controller, *target, 0, path,
                                              errOut, /*seekTrack0=*/true);
            if (!ok) return false;
            if (!pom2::bootMountedMedia(*controller, target->getSlot(), 0, errOut)) return false;
            kioskBootSlot_ = target->getSlot(); kioskBootPath_ = path;
            controller->setMode(EmulationController::Mode::Running);
            return true;
        }
        case DiskSlotClass::Sony35: {
            // CLI --35-disk1/2 and restored media may have mounted this
            // image already. Boot its actual device; a second mount on the
            // external SmartPort chain would correctly be refused.
            int slot = -1;
            int bay = 0;
            bool mounted = false;
            for (const auto& location : pom2::mountedImageLocations(*controller)) {
                if (!pom2::sameImageFile(location.path, path)) continue;
                if (mounted) {
                    errOut = "This disk is already in more than one drive, so POM2 "
                             "cannot tell which one to start from.\n\nEject the "
                             "extra copies first.";
                    return false;
                }
                mounted = true;
                slot = location.slot;
                bay = location.bay;
            }
            const bool onboard = activeProfile == pom2::SystemProfile::AppleIIcPlus;
            if (mounted && slot < 0 && !onboard) {
                errOut = "image is in a Sony drive unavailable on this profile";
                return false;
            }
            if (!mounted) {
                // On //c+ a new 800K boot image belongs in the internal
                // Sony drive. Other profiles use their SmartPort / Liron.
                const int liron = pom2::StorageCoordinator::lironSlot(
                    controller->memory().slotBus());
                if (!onboard && !primarySmartPortCard() && liron < 0 &&
                    ensureSmartPortCardForBoot() < 0) {
                    errOut = "\"" + pom2::utf8(pom2::fsPath(path).filename()) +
                             "\" is a 3.5-inch disk, but this machine has no 3.5-inch "
                             "drive and no free slot to add one.\n\nFree a slot in Devices > "
                             "Slot Configuration for a SmartPort card, or pick the Apple //c "
                             "Plus, which has a 3.5-inch drive built in.";
                    return false;
                }
                const auto result = storageCoordinator_->mountDisk35(
                    *controller, *settings, 0, path, onboard);
                if (!result.ok) { errOut = result.error; return false; }
                slot = result.bootSlot;
            }
            if (!pom2::bootMountedMedia(*controller, slot, bay, errOut)) return false;
            kioskBootSlot_ = slot > 0 ? slot : -1; kioskBootPath_ = path;
            controller->setMode(EmulationController::Mode::Running);
            return true;
        }
        case DiskSlotClass::Hdv: {
            // Make sure a card exists to host the HDV (auto-plug one if the
            // saved config has none), then route + boot.
            if (ensureHdvCardForBoot() < 0) {
                errOut = "\"" + pom2::utf8(pom2::fsPath(path).filename()) +
                         "\" is a hard disk, but this machine has no hard-disk "
                         "controller and no free slot to add one.\n\nFree a slot in "
                         "Devices > Slot Configuration: POM2 then adds the controller itself.";
                return false;
            }
            int bootSlot = 0;
            if (!routeMountHdv(path, bootSlot, errOut)) return false;
            if (!pom2::bootMountedMedia(*controller, bootSlot, 0, errOut)) return false;
            kioskBootSlot_ = bootSlot; kioskBootPath_ = path;
            controller->setMode(EmulationController::Mode::Running);
            return true;
        }
        case DiskSlotClass::Unknown:
        default:
            errOut = pom2::explainUnknownDisk(path);
            return false;
    }
}

bool MainWindow::mountProDOSFolder(const std::string& path, std::string& errOut,
                                   int bay)
{
    // An HDV card's drive if there is one; otherwise the boot target the
    // coordinator picked is a SmartPort card (the fresh-install //e's slot 5,
    // the //c's on-board one), and the folder takes its first EMPTY unit —
    // after a boot HDV routed into unit 1, that is unit 2. Requiring an HDV
    // card made `--prodos-folder` fail on the default slot map, which has
    // no free slot for one.
    const int target = ensureHdvCardForBoot();
    int slot = primaryHdvCard() ? primaryHdvCard()->getSlot() : -1;
    if (slot < 0 && target >= 0) {
        auto state = controller->lockState();
        if (auto* sp = dynamic_cast<pom2::SmartPortCard*>(
                state.memory().slotBus().peripheral(target))) {
            bay = -1;
            for (int u = 0; u < sp->unitCount(); ++u) {
                const auto* unit = sp->unit(static_cast<std::size_t>(u));
                if (!unit || !unit->isLoaded()) { bay = u; break; }
            }
            if (bay < 0) {
                errOut = "every unit of the SmartPort card in slot " +
                         std::to_string(target) + " holds a disk";
                return false;
            }
            slot = target;
        }
    }
    if (slot < 0) {
        errOut = "no HDV card or SmartPort unit to mount the folder on";
        return false;
    }

    std::vector<std::uint8_t> bytes;
    const auto built = pom2::buildVolumeFromFolder(path, "HOST", bytes);
    if (!built.ok) {
        errOut = built.error;
        return false;
    }

    const auto mounted = storageCoordinator_->mountBlockBytes(
        *controller, *settings, slot, std::move(bytes),
        std::string("[host folder] ") + path, path, bay);
    if (!mounted.ok) {
        errOut = mounted.error;
        return false;
    }

    pom2::log().info("CLI", "mounted /HOST/ from " + path + " (" +
        std::to_string(built.filesIncluded) + " files, " +
        std::to_string(built.totalBlocks) + " blocks)");
    return true;
}
