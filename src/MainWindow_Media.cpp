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

// Host bindings for storage operations and SlotBus queries. MediaRouting
// selects boot devices. StorageCoordinator owns write-back and persistence.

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
#include "DriveActivity.h"
#include "MediaSource.h"

#include "NewDiskette.h"
#include "DiskIICard.h"
#include "DriveRackMount.h"
#include "EmulationController.h"
#include "Logger.h"
#include "MediaMount.h"
#include "MediaBoot.h"
#include "mediaboot/MediaRouting.h"
#include "Memory.h"
#include "MountableMediaCard.h"
#include "ProDOSBlockCard.h"
#include "ProDOSHardDiskCard.h"
#include "ProDOSVolume.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "SlotProvisioningCoordinator.h"
#include "SmartPortCard.h"
#include "SmartPortUnit.h"
#include "StorageCoordinator.h"
#include "SuperSerialCard.h"
#include "SystemProfile.h"
#include "Utf8Path.h"

#include <cstdint>
#include <ctime>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

void MainWindow::bootHdvImage()
{
    int slot = -1;
    std::string path;
    {
        auto state = controller->lockState();
        auto* dev = storageCoordinator_->topology(state.memory().slotBus()).preferredBlock();
        if (dev && dev->isImageLoaded()) {
            slot = dev->getSlot();
            path = dev->getImagePath();
        }
    }
    std::string error = "no image loaded";
    const bool booted = slot >= 0 && pom2::bootMountedMedia(*controller, slot, 0, error);
    tapeStatusMessage = booted ? "Booting HDV (slot " + std::to_string(slot) + "): " + path
                               : "HDV boot failed: " + error;
    tapeStatusUntil = lastFrameTime + 4.0;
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
    // A slot rebuild may have destroyed the card since the status bar was
    // drawn. Resolve by address, and let the coordinator handle write-back,
    // the drive-2 suffix and the session-only and host-folder exceptions.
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
    const auto mounted = pom2::mediaboot::mountHdv(*controller, *storageCoordinator_,
                                                    *settings, activeProfile, path);
    if (noticeOut) *noticeOut = mounted.notice;
    if (!mounted.ok) {
        errOut = mounted.error;
        return false;
    }
    if (mounted.dedicatedBlock) {
        hdvPath = path;
        hdvStatus = "loaded: " + path;
    }
    bootSlotOut = mounted.slot;
    return true;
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
    //     switch (`pom2::switchProfile`, ProfileSwitch.cpp) and the slot
    //     rebuild (`pom2::restartSlots`, SlotRestart.cpp) — all stop the CPU
    //     worker FIRST (`stopMachineForShutdown`, `stopForRebuild`). There is no CPU worker to stall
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
        std::lock_guard<pom2::StateMutex> lk(controller->stateMutex());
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

static bool insertNewDiskette(EmulationController& controller, pom2::StorageCoordinator& storage,
                              pom2::Settings& settings, int drive, pom2::DisketteFormat format,
                              const std::string& path, std::string& pathUsed, std::string& errOut)
{
    pathUsed.clear();
    auto* target = pom2::mediaboot::preferredDiskII(storage.topology(controller.memory().slotBus()));
    if (!target) { errOut = "no Disk II card in the current config"; return false; }
    const auto file = pom2::createDiskette(format, path, path.empty() ? blankDiskRoot() : "",
                                           std::time(nullptr), errOut);
    if (file.empty()) return false;

    const int bay = drive == 1 ? 1 : 0;
    const int slot = target->getSlot();
    // Only the unformatted medium needs its nibblized surface erased.
    // DOS and ProDOS already have their sector layout in the file.
    bool ok;
    if (format == pom2::DisketteFormat::Unformatted) {
        ok = pom2::mountBlankDiskII(controller, *target, bay, file, errOut);
    } else {
        const auto mounted = storage.mountDiskII(controller, settings, slot, bay, file,
                                                 /*seekTrackZero=*/false);
        ok = mounted.ok;
        if (!ok) errOut = mounted.error;
    }
    if (!ok) {
        std::error_code ec;
        std::filesystem::remove(pom2::fsPath(file), ec);
        if (ec) errOut += " (cannot remove " + file + ": " + ec.message() + ")";
        return false;
    }
    pathUsed = file;
    pom2::log().info("Disk II", "new diskette in slot " + std::to_string(slot) +
                     " drive " + std::to_string(bay + 1) + ": " + file);
    return true;
}

bool MainWindow::insertBlankDiskette(int drive, const std::string& path,
                                    std::string& pathUsed, std::string& errOut)
{
    return insertNewDiskette(*controller, *storageCoordinator_, *settings, drive,
                             pom2::DisketteFormat::Unformatted, path, pathUsed, errOut);
}

bool MainWindow::insertFormattedDiskette(int drive, int format,
                                         std::string& pathUsed, std::string& errOut)
{
    const auto kind = format == 2 ? pom2::DisketteFormat::ProDOS : pom2::DisketteFormat::Dos33;
    return insertNewDiskette(*controller, *storageCoordinator_, *settings, drive,
                             kind, {}, pathUsed, errOut);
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
    else noteLibraryRecent(path);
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
    const auto kind = classifyDiskForSlot(path);
    if (kind == DiskSlotClass::Unknown) {
        errOut = pom2::explainUnknownDisk(path);
        return false;
    }
    // No ROM means no Monitor and no Applesoft: the boot PROM would still
    // pull sector 0 and jump into a loader that calls firmware entry points
    // backed by nothing, hanging on a garbage screen. Say so instead of
    // mounting and then reporting a boot that cannot happen.
    if (!romLoaded_) {
        diskWaitingForRom_.hold(source);   // boots when a ROM arrives
        errOut = "This machine has no Apple II ROM, so nothing can start on it.\n\n"
                 "Help > ROM Status > Download missing ROMs installs it, or shows where to put your own. "
                 "The disk starts once the ROM is installed.";
        return false;
    }
    diskWaitingForRom_.forget();
    const auto mounted = pom2::mediaboot::prepareBoot(*controller, *storageCoordinator_,
        *slotProvisioningCoordinator_, *settings, activeProfile, kind, path);
    if (!mounted.ok) {
        errOut = mounted.error;
        return false;
    }
    if (mounted.dedicatedBlock) {
        hdvPath = path;
        hdvStatus = "loaded: " + path;
    }
    if (!pom2::bootMountedMedia(*controller, mounted.slot, mounted.bay, errOut)) return false;
    noteLibraryRecent(source);
    kiosk_.rememberBoot(path, mounted.slot);
    // No setMode(Running): bootMountedMedia ran the machine, or left the run
    // to the hold that parks it (a disk dropped while the F2 swap overlay is
    // open started the machine under the overlay's hold).
    return true;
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

void MainWindow::updateAutoTurbo()
{
    // Advance the activity lamps even when auto-turbo is off or all panels are hidden.
    const bool busy = pom2::tickDriveActivity(controller->memory().slotBus());
    const bool turbo = diskTurboWhileMotor && busy;
    if (turbo == diskTurboActive) return;

    // The controller keeps the current base speed across a profile or speed change.
    constexpr int kDiskTurboCyclesPerFrame = 1'000'000;
    if (turbo) controller->setTurboOverride(kDiskTurboCyclesPerFrame);
    else controller->clearTurboOverride();
    diskTurboActive = turbo;
}
