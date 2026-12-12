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

// MainWindow_StoragePanels — the ImGui bodies for every storage window: the
// Disk II controller, the disk library, SmartPort, HDV, the 3.5" controller,
// the BMOW Floppy Emu, and the four file dialogs that feed them.
//
// Moved out of MainWindow.cpp verbatim. Two file-scope helpers came with
// them because nothing else used either: the `@PRODOS_HOST_FOLDER@:` sentinel
// that lets a library entry stand for a host folder rather than a file, and
// `freePoNameFor`, which picks the name for a 3.5" WOZ's writable twin.
//
// These are PANELS, not policy: mounting, ejecting and boot routing live in
// MainWindow_Media.cpp, and the snapshot-render-dispatch shape they all use
// is the LeChatMauve_ImGui pattern — read state under the lock, render from
// the snapshot, act under the lock again.

#include "FilePathPicker.h"
#include "MainWindow.h"

#include "Block512Backing.h"
#include "CffaCard.h"
#include "Disk35Controller_ImGui.h"
#include "Disk35Image.h"
#include "DiskController_ImGui.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "DiskLibrary_ImGui.h"
#include "DriveRackMount.h"
#include "EmulationController.h"
#include "FloppyEmuDevice.h"
#include "FloppyEmu_ImGui.h"
#include "HdvController_ImGui.h"
#include "IconsFontAwesome6.h"
#include "Logger.h"
#include "LironCard.h"
#include "MediaMount.h"
#include "MediaBoot.h"
#include "MediaSource.h"
#include "Memory.h"
#include "MountableMediaCard.h"
#include "Pom2Theme.h"
#include "ProDOSBlockCard.h"
#include "ProDOSHardDiskCard.h"
#include "ProDOSVolume.h"
#include "ProgramLoad.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "SmartPort35Unit.h"
#include "SmartPortCard.h"
#include "SmartPortHdvUnit.h"
#include "SmartPortUnit.h"
#include "SmartPort_ImGui.h"
#include "SystemProfile.h"
#include "StatusLed.h"
#include "StorageCoordinator.h"
#include "WozCompat.h"

#include "imgui.h"
#include "imgui_internal.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace {
// Sentinel prefix used in HdvController_ImGui::LibraryEntry::fullPath to
// flag the synthetic prodos_folder/ host-folder mount. The dispatcher in
// renderHdvPanelWindow detects this prefix and routes to the synthesiser
// instead of treating the path as a real .hdv file.
constexpr const char* kProDOSHostSentinel = "@PRODOS_HOST_FOLDER@:";
} // namespace

namespace {
// Where a 3.5" WOZ's writable twin should go: same directory, same stem,
// `.po`. Never overwrites — appends " (2)", " (3)" … until the name is free,
// and gives up rather than looping if a hundred already exist. Returns ""
// when no free name could be found, which greys the button out.
std::string freePoNameFor(const std::string& wozPath)
{
    if (wozPath.empty()) return {};
    namespace fs = std::filesystem;
    const fs::path src(pom2::fsPath(wozPath));
    const fs::path dir  = src.parent_path();
    const std::string stem = pom2::utf8(src.stem());
    std::error_code ec;
    for (int n = 1; n <= 99; ++n) {
        const std::string name =
            (n == 1) ? stem + ".po"
                     : stem + " (" + std::to_string(n) + ").po";
        const fs::path cand = dir / pom2::fsPath(name);
        if (!fs::exists(cand, ec)) return pom2::utf8(cand);
    }
    return {};
}
}  // namespace

void MainWindow::renderDiskPanelWindow()
{
    if (!show(pom2::PanelId::DiskII)) return;

    // Disk library is the same for every plugged DiskII (it's the
    // contents of disks_5.4/ on disk). Build it once and share via copy.
    std::vector<pom2::DiskController_ImGui::LibraryEntry> sharedLibrary;
    // Disk library — scan disks_5.4/ recursively for .dsk/.do/.po/.nib/.woz.
    // Sub-folders are honoured so users can shelve their library by
    // format (`disks_5.4/dsk/`, `disks_5.4/woz/`, …) or by collection
    // (`disks_5.4/games/`, `disks_5.4/dev/`, …) without losing the one-click
    // boot. Cheap (a few dirent reads per frame); sorted alphabetically
    // so the list doesn't reshuffle as the OS hands us a different
    // dirent order. `displayName` carries the path relative to the
    // scanned root so two files of the same name in different sub-
    // folders don't collide visually.
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        const char* dirCandidates[] = { "disks_5.4", "../disks_5.4", "../../disks_5.4" };
        for (const char* dir : dirCandidates) {
            if (!fs::is_directory(pom2::fsPath(dir), ec)) continue;
            const fs::path root(pom2::fsPath(dir));
            for (auto it = fs::recursive_directory_iterator(root,
                     fs::directory_options::skip_permission_denied, ec);
                 it != fs::recursive_directory_iterator(); it.increment(ec))
            {
                const auto& entry = *it;
                // Skip dotfiles AND dotdirs (.git, .DS_Store, …). On a
                // dotdir we disable_recursion_pending so we don't walk
                // into it on the next ++.
                const std::string name = pom2::utf8(entry.path().filename());
                if (!name.empty() && name.front() == '.') {
                    if (entry.is_directory(ec)) it.disable_recursion_pending();
                    continue;
                }
                if (!entry.is_regular_file(ec)) continue;
                const std::string ext = pom2::utf8(entry.path().extension());
                if (ext != ".dsk" && ext != ".do" && ext != ".po" &&
                    ext != ".nib" && ext != ".nb2" && ext != ".woz") continue;
                pom2::DiskController_ImGui::LibraryEntry e;
                e.displayName = pom2::utf8(fs::relative(entry.path(), root, ec));
                if (e.displayName.empty()) e.displayName = name;
                e.fullPath    = pom2::utf8(entry.path());
                sharedLibrary.push_back(std::move(e));
            }
            break;     // first existing candidate dir wins
        }
        std::sort(sharedLibrary.begin(), sharedLibrary.end(),
                  [](const auto& a, const auto& b) {
                      return a.displayName < b.displayName;
                  });
    }

    // (Auto-turbo lives in updateAutoTurbo(), called every frame from
    // render() — it must run even when this panel window is hidden, which is
    // the default. See MainWindow::updateAutoTurbo.)

    // ── Render one window per plugged DiskII ──────────────────────────
    // Title carries the slot number so ImGui assigns each card its own
    // window state (position, size, dock). The primary (lowest-slot) card
    // gets the curated default position; subsequent cards cascade slightly
    // down/right so they don't perfectly overlap on first show.
    // Hoisted: each call walks the bus, so re-reading it per iteration would
    // make this quadratic in slot count for no gain — the topology cannot
    // change inside one UI-thread loop.
    const auto diskCardList = diskIICards();
    for (size_t idx = 0; idx < diskCardList.size() && idx < diskPanels.size(); ++idx) {
        DiskIICard*                       card  = diskCardList[idx];
        pom2::DiskController_ImGui*       panel = diskPanels[idx].get();
        if (!card || !panel) continue;

        pom2::DiskController_ImGui::DriveSnapshot snap;
        {
            std::lock_guard<std::mutex> lk(controller->stateMutex());
            snap.bootRomLoaded     = card->hasBootRom();
            snap.diskLoaded        = card->isDiskLoaded();
            snap.motorOn           = card->isMotorOn();
            snap.track             = card->getCurrentTrack();
            snap.halfTrack         = card->getHalfTrack();
            snap.trackPos          = card->getTrackPosition();
            snap.diskPath          = card->getDiskPath();
            snap.lastError         = card->getLastError();
            snap.writeBackEnabled  = card->isWriteBackEnabled();
            snap.hasUnsavedChanges = card->hasUnsavedChanges();
            const auto persisted   = card->persistence();
            snap.persistenceState  = persisted.state;
            snap.persistenceError  = persisted.error;
            snap.fileWriteProtected = card->isFileWriteProtected();
            if (card->isDiskLoaded()) {
                const DiskImage& img = card->driveImage(0);
                snap.integrityWarning = img.integrityWarning();
                // What the image says it is for, against the machine it is
                // in (WozCompat.h). RAM: 64K with the language card, 128K
                // with the //e's and //c's auxiliary bank, plus RamWorks.
                const Memory& mem = controller->memory();   // stateMutex is held
                const unsigned ramK = mem.isIIE()
                    ? 128u + (mem.ramWorksBanks() > 1 ? (mem.ramWorksBanks() - 1) * 64u : 0u)
                    : 64u;
                snap.machineWarning = pom2::woz::machineWarning(
                    img.wozCompatibleHardware(), img.wozRequiredRamK(),
                    pom2::wozHardwareBit(activeProfile),
                    std::string(pom2::profileConfig(activeProfile).displayName), ramK);
                snap.prodosOrder = img.getSectorOrder() == DiskImage::SectorOrder::ProDOS;
                snap.sectorOrderChoosable = !img.isNib() && !img.isWoz() &&
                                            !img.is13Sector();
            }
            for (int d = 0; d < 2; ++d) {
                auto& flux = snap.flux[d];
                flux.loaded = card->isDiskLoaded(d);
                if (!flux.loaded) continue;
                flux.quarterTrack = card->getQuarterTrack(d);
                flux.period = card->driveImage(d).trackPeriod(flux.quarterTrack);
                flux.position = card->getFluxPosition(d);
                flux.transitions = card->driveImage(d).fluxEvents(flux.quarterTrack);
            }
        }
        if (snap.sectorOrderChoosable) {   // a 2IMG or odd size cannot be re-read raw
            std::error_code ec;
            snap.sectorOrderChoosable =
                std::filesystem::file_size(pom2::fsPath(snap.diskPath), ec) == 143360 && !ec;
        }
        snap.turboWhileMotor = diskTurboWhileMotor;
        snap.turboActive     = diskTurboActive;
        snap.library         = sharedLibrary;     // shared copy

        const float baseX = 1055.0f, baseY = 30.0f;
        ImGui::SetNextWindowPos (
            ImVec2(baseX - static_cast<float>(idx) * 30.0f,
                   baseY + static_cast<float>(idx) * 30.0f),
            ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(705, 960), ImGuiCond_FirstUseEver);

        char title[64];
        std::snprintf(title, sizeof(title),
                      "Disk II (slot %d)", card->getSlot());
        // Only the primary card honours `show(pom2::PanelId::DiskII)` (the menu toggle).
        // Secondary cards share the same toggle for simplicity — the user
        // sees them appear/disappear together. We feed the same flag to
        // each render() call.
        auto result = panel->render(title, show(pom2::PanelId::DiskII), snap);

        if (result.turboToggleChanged) {
            diskTurboWhileMotor = result.turboNewValue;
        }
        if (result.writeBackToggleChanged) {
            // The notch: the file's read-only bit, then the mounted image
            // (MediaNotch.h). It travels with the disk, so nothing to
            // persist here — and no per-card key to forget at restart.
            // Through the drive: a diverted disk is its copy, not the image.
            const bool protect = !result.writeBackNewValue;
            const auto n = storageCoordinator_->setDriveMediaNotch(
                *controller, snap.diskPath, protect);
            tapeStatusMessage = "slot " + std::to_string(card->getSlot()) +
                (n.ok ? (protect ? ": disk WRITE-PROTECTED"
                                 : ": disk WRITABLE (saved as it is written)")
                      : ": " + n.error);
            tapeStatusUntil = lastFrameTime + 4.0;
        }
        if (result.requestReload || result.requestSectorOrder >= 0) {
            std::string err;
            const bool prodos = result.requestSectorOrder == 1;
            if (result.requestReload)
                tapeStatusMessage = pom2::reloadDiskII(*controller, *card, 0, err)
                    ? "Updated disk image loaded" : err;
            else
                tapeStatusMessage = pom2::remountDiskIIWithOrder(*controller, *card, 0, prodos, err)
                    ? std::string("Disk re-read in ") + (prodos ? "ProDOS" : "DOS 3.3") + " sector order"
                    : "Sector order not changed: " + err;
            tapeStatusUntil = lastFrameTime + 4.0;
        }
        if (result.requestEject) {
            const auto r = storageCoordinator_->ejectDiskII(
                *controller, *settings, card->getSlot(), 0);
            tapeStatusMessage = r.ok
                ? ("Disk ejected (slot " + std::to_string(card->getSlot()) + ")")
                : ("Eject failed: " + r.error);
            tapeStatusUntil   = lastFrameTime + 4.0;
        }
        if (result.requestBoot) {
            std::string error;
            const bool booted = pom2::bootMountedMedia(*controller, card->getSlot(), 0, error);
            tapeStatusMessage = booted ? "Booting Disk II slot " + std::to_string(card->getSlot())
                                      : "Boot failed: " + error;
            tapeStatusUntil   = lastFrameTime + 3.0;
        }
        if (!result.requestInsertAndBoot.empty()) {
            const std::string path = result.requestInsertAndBoot;
            // Through the coordinator, as insert-only is: it alone writes
            // `disk_path_slot<N>`, and insert + boot is the DEFAULT click —
            // the disk was forgotten if POM2 died before a clean quit.
            const auto m = storageCoordinator_->mountDiskII(
                *controller, *settings, card->getSlot(), 0, path, /*seekTrackZero=*/true);
            std::string err = m.error;
            const bool ok = m.ok;
            if (ok) {
                const bool booted = pom2::bootMountedMedia(*controller, card->getSlot(), 0, err);
                pom2::log().info("Disk II",
                    "slot " + std::to_string(card->getSlot()) +
                    " Library click → insert + boot: " + path);
                tapeStatusMessage = booted ? "Booting: " + path : "Mounted, boot failed: " + err;
            } else {
                tapeStatusMessage = "Boot failed: " + err;
            }
            tapeStatusUntil = lastFrameTime + 4.0;
        }
        if (!result.requestInsertOnly.empty()) {
            const std::string path = result.requestInsertOnly;
            // Through the coordinator, not the raw two-phase helper: only the
            // coordinator writes `disk_path_slot<N>[_drive2]` (and `disk_path`
            // for the primary card), so an insert made from here used to be
            // lost on restart while the identical insert from the File menu
            // survived (bug hunt 4 #7).
            const auto r = storageCoordinator_->mountDiskII(
                *controller, *settings, card->getSlot(), 0, path,
                /*seekTrackZero=*/false);
            const bool ok = r.ok;
            const std::string err = r.error;
            if (ok) {
                pom2::log().info("Disk II",
                    "slot " + std::to_string(card->getSlot()) +
                    " Library right-click → insert only: " + path);
                tapeStatusMessage = "Inserted (no boot): " + path;
            } else {
                tapeStatusMessage = "Insert failed: " + err;
            }
            tapeStatusUntil = lastFrameTime + 4.0;
        }
    }
}

void MainWindow::openDiskSwap()
{
    if (diskSwapHold_ || ImGui::GetTopMostPopupModal()) return;
    auto drives = collectDrivePictures(true);
    using Kind = pom2::DrivePictureKind;
    drives.erase(std::remove_if(drives.begin(), drives.end(), [](const auto& drive) {
        return drive.kind != Kind::DiskII && drive.kind != Kind::Floppy35;
    }), drives.end());
    if (drives.empty()) {
        showDiskRefusal({}, "This machine has no floppy drive.");
        return;
    }
    const auto active = std::min_element(drives.begin(), drives.end(), [](const auto& a, const auto& b) {
        if (a.busy != b.busy) return a.busy;
        if (a.lastUseAge != b.lastUseAge) return a.lastUseAge < b.lastUseAge;
        return a.loaded && !b.loaded;
    });
    const auto selected = static_cast<std::size_t>(active - drives.begin());
    driveRewindHold(false);
    if (kioskMenuOpen_) {
        kioskMenuOpen_ = false;
        kioskSetPaused(false);
    }
    diskSwapProfile_ = activeProfile;
    diskSwapRestoreGrab_ = mouseGrabbed_;
    setMouseGrab(false);
    diskSwapHold_ = std::make_unique<pom2::MachineHold>(*controller);
    diskSwapHold_->engage();
    controller->memory().releaseHeldKeys();
    diskLibrary->beginDiskSwap(std::move(drives), selected);
}

void MainWindow::renderDiskSwap()
{
    if (!diskSwapHold_) return;
    pom2::DrivePicture target;
    std::string path;
    if (!diskLibrary->renderDiskSwap(target, path, diskSwapProfile_ != activeProfile)) return;

    if (!path.empty() && path != target.path) {
        const auto drives = collectDrivePictures();
        const auto current = std::find_if(drives.begin(), drives.end(), [&](const auto& drive) {
            return drive.slot == target.slot && drive.bay == target.bay && drive.kind == target.kind;
        });
        bool mounted = false;
        if (current == drives.end() || current->path != target.path || current->loaded != target.loaded) {
            showDiskRefusal(path, "The selected drive changed. Press F2 to choose a disk again.");
        } else if (target.slot >= 0) {
            mounted = swapDriveDisk(target, path);
        } else {
            // The Sony mount flushes the outgoing medium before replacing it.
            const auto source = pom2::resolveMediaSource(path, pom2::mediaCacheDir());
            if (!source.ok) showDiskRefusal(path, source.error);
            else if (classifyDiskForSlot(source.localPath) != DiskSlotClass::Sony35)
                showDiskRefusal(path, "The selected drive takes 3.5-inch disk images.");
            else {
                const auto result = storageCoordinator_->mountDisk35(
                    *controller, *settings, target.bay, source.localPath, /*onboard=*/true);
                mounted = result.ok;
                if (!mounted) showDiskRefusal(path, result.error);
                else {
                    tapeStatusMessage = target.label + ": " + pom2::mediaDisplayName(path);
                    tapeStatusUntil = lastFrameTime + 5.0;
                }
            }
        }
        if (mounted) noteLibraryRecent(path);
    }
    if (diskSwapHold_->resumesRunning()) controller->speaker().reset();
    diskSwapHold_.reset();
    if (diskSwapRestoreGrab_ && inputWindowFocused_ && !diskRefusalPending_) setMouseGrab(true);
}

void MainWindow::renderDiskLibraryWindow()
{
    if (!show(pom2::PanelId::DiskLibrary)) return;
    // Default position: right column of the curated 1568×850 layout,
    // flush against the screen window. 435 px wide × 745 px tall =
    // enough for the 3-tab table + the search/sort header without
    // scroll overflow on a typical 800+ disk library.
    ImGui::SetNextWindowPos (ImVec2(1125, 90),  ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(435,  745), ImGuiCond_FirstUseEver);

    pom2::DiskLibrary_ImGui::CurrentlyMounted mounted;
    // Build the mount snapshot under stateMutex, copying every path BY
    // VALUE — same rule as renderDiskPanelWindow / renderSmartPortPanelWindow
    // / renderFloppyEmuWindow. getDiskPath() & friends return a reference
    // into the card's live DiskImage, and the AI control server's HTTP
    // thread reassigns it from /disk insert + eject. The lock is released
    // before diskLibrary->render() below: that path re-locks.
    {
        std::lock_guard<std::mutex> lk(controller->stateMutex());
        // Currently-inserted Disk II images (per plugged card). The library
        // tags rows with `* ` when their path matches any of these — gives
        // the user a visual cue across all plugged cards at once.
        for (auto* c : diskIICards()) {
            if (!c) continue;
            pom2::DiskLibrary_ImGui::CurrentlyMounted::DiskIICardInfo info;
            info.slot = c->getSlot();
            if (c->isDiskLoaded(0)) {
                info.drive1 = c->getDiskPath(0);
                info.drive1Protected = c->isFileWriteProtected(0);
                mounted.diskII.push_back(info.drive1);
            }
            if (c->isDiskLoaded(1)) {
                info.drive2 = c->getDiskPath(1);
                info.drive2Protected = c->isFileWriteProtected(1);
                mounted.diskII.push_back(info.drive2);
            }
            mounted.diskIICards.push_back(info);
        }
        // 3.5" mount sources: the //c+ on-board hub OR a slot-plugged
        // SmartPort card's unit 0/1 (one or the other, never both on the
        // same profile). The library marks rows mounted on either, so the
        // user sees the `* ` cue regardless of which path is active.
        for (int drive = 0; drive < 3; ++drive)
            mounted.sony35[drive] = controller->disk35(drive).isLoaded();
        mounted.disk35Internal = controller->disk35Internal().isLoaded()
            ? controller->disk35Internal().path() : std::string();
        mounted.disk35InternalProtected = controller->disk35Internal().isFileWriteProtected();
        mounted.disk35External = controller->disk35External().isLoaded()
            ? controller->disk35External().path() : std::string();
        mounted.disk35ExternalProtected = controller->disk35External().isFileWriteProtected();
        mounted.disk35ExternalSecond = controller->disk35(2).isLoaded()
            ? controller->disk35(2).path() : std::string();
        mounted.disk35ExternalSecondProtected = controller->disk35(2).isFileWriteProtected();
        if (primarySmartPortCard()) {
            const pom2::SmartPortUnit* u0 = primarySmartPortCard()->unit(0);
            const pom2::SmartPortUnit* u1 = primarySmartPortCard()->unit(1);
            if (u0 && u0->isLoaded() &&
                u0->kindKey() == pom2::SmartPort35Unit::kKindKey &&
                mounted.disk35Internal.empty()) {
                mounted.disk35Internal = u0->path();
                mounted.disk35InternalProtected = u0->isFileWriteProtected();
            }
            if (u1 && u1->isLoaded() &&
                u1->kindKey() == pom2::SmartPort35Unit::kKindKey &&
                mounted.disk35External.empty()) {
                mounted.disk35External = u1->path();
                mounted.disk35ExternalProtected = u1->isFileWriteProtected();
            }
        }
        // Every hard-disk volume: the dedicated block card's, then each
        // SmartPort card's bays of HDV kind (up to fourteen per card), so the
        // header lists them all and the HDV tab marks them all.
        // Every bay of it: a ProDOS HD card has a drive 2 (2026-09-11).
        if (pom2::ProDOSBlockCard* dev = hdvDevice()) {
            for (int b = 0; b < dev->bayCount(); ++b) {
                const pom2::MediaBayInfo info = dev->bayInfo(b);
                if (info.loaded)
                    mounted.hdvs.push_back({ dev->getSlot(), b, info.path,
                                             info.writeProtected });
            }
        }
        for (int s = 1; s < SlotBus::kSlotCount; ++s) {
            auto* sp = dynamic_cast<pom2::SmartPortCard*>(
                controller->memory().slotBus().peripheral(s));
            if (!sp) continue;
            for (int b = 0; b < sp->unitCount(); ++b) {
                const pom2::SmartPortUnit* u = sp->unit(static_cast<std::size_t>(b));
                // HDV units, and the 3.5" units past the two the header's
                // 3.5" rows show (bug hunt 2026-12-09: they were invisible).
                const bool listed = u && u->isLoaded() &&
                    (u->kindKey() == pom2::SmartPortHdvUnit::kKindKey ||
                     (b >= 2 && u->kindKey() == pom2::SmartPort35Unit::kKindKey));
                if (listed)
                    mounted.hdvs.push_back({ s, b, u->path(), u->isFileWriteProtected() });
            }
        }
        // Every other card with media bays: a Liron's (3.5" or HDV), a second
        // block card beside the preferred one. The header listed none, Eject
        // All stayed disabled and the rows had no mark (bug hunt 2026-12-09).
        for (int s = 1; s < SlotBus::kSlotCount; ++s) {
            auto* p = controller->memory().slotBus().peripheral(s);
            if (!p || dynamic_cast<pom2::SmartPortCard*>(p)) continue;
            auto* card = dynamic_cast<pom2::MountableMediaCard*>(p);
            if (!card) continue;
            for (int b = 0; b < card->bayCount(); ++b) {
                const pom2::MediaBayInfo info = card->bayInfo(b);
                if (!info.loaded) continue;
                const bool known = std::any_of(mounted.hdvs.begin(), mounted.hdvs.end(),
                    [&](const auto& h) { return h.slot == s && h.bay == b; });
                if (!known) mounted.hdvs.push_back({ s, b, info.path, info.writeProtected });
            }
        }
    }

    // Favourites + recents are host state (persisted to state.cfg); the panel
    // only renders them and reports a toggle.
    pom2::DiskLibrary_ImGui::Lists lists;
    lists.favourites   = libraryFavourites_;
    lists.recents      = libraryRecents_;

    if (floppyEmu) diskLibrary->setFloppyEmuRoot(floppyEmu->sdRoot());
    const auto r = diskLibrary->render("Disk Library", show(pom2::PanelId::DiskLibrary),
                                       mounted, lists);

    if (!r.toggleFavourite.empty()) {
        auto it = std::find(libraryFavourites_.begin(),
                            libraryFavourites_.end(), r.toggleFavourite);
        if (it != libraryFavourites_.end()) libraryFavourites_.erase(it);
        else libraryFavourites_.push_back(r.toggleFavourite);
    }

    // Anything the user actually mounted this frame becomes the newest recent.
    // Driven off the panel's requests rather than off the cards, so a mount
    // that came from the CLI or a drag-and-drop doesn't silently reorder the
    // list behind the user's back.
    for (const std::string* p : { &r.request525InsertAndBoot,
                                  &r.request525InsertOnly,
                                  &r.request35MountAndBoot,
                                  &r.request35MountOnly,
                                  &r.requestHdvMountAndBoot,
                                  &r.requestHdvMountOnly,
                                  &r.requestFloppyEmuMountAndBoot,
                                  &r.requestFloppyEmuMountOnly }) {
        if (p->empty()) continue;
        noteLibraryRecent(*p);
    }

    // ── Eject-all (header-row button, moved here from the toolbar) ─────
    if (r.requestEjectAllDisks) ejectAllDisks();

    // ── New blank diskette (header-row button) ─────────────────────────
    // The host picks the file, not the panel: the name has to be one that
    // cannot land on a disk the user already owns, and only this side knows
    // the library root. A rescan afterwards so the new disk appears in the
    // list the user is looking at.
    if (r.requestNewBlankDisk && r.requestNewBlankFormat != 0) {
        std::string made, err;
        if (insertFormattedDiskette(r.requestNewBlankDrive, r.requestNewBlankFormat, made, err)) {
            noteLibraryRecent(made);
            diskLibrary->requestRescan();
            tapeStatusMessage = std::string("New ") +
                (r.requestNewBlankFormat == 2 ? "ProDOS" : "DOS 3.3") +
                " data disk in drive " + std::to_string(r.requestNewBlankDrive + 1) +
                " (no operating system on it): " + made;
        } else {
            tapeStatusMessage = "New disk failed: " + err;
        }
        tapeStatusUntil = lastFrameTime + 6.0;
    } else if (r.requestNewBlankDisk) {
        std::string made, err;
        if (insertBlankDiskette(r.requestNewBlankDrive, {}, made, err)) {
            noteLibraryRecent(made);
            diskLibrary->requestRescan();
            tapeStatusMessage =
                "New UNFORMATTED diskette in drive " +
                std::to_string(r.requestNewBlankDrive + 1) +
                " — it reads as I/O ERROR until you INIT it: " + made;
        } else {
            tapeStatusMessage = "New blank disk failed: " + err;
        }
        tapeStatusUntil = lastFrameTime + 6.0;
    }

    // ── 5.25" actions → the DiskII card/drive the right-click menu picked ──
    // request525Slot = -1 means "primary card" (left-click default); a real
    // slot routes to that specific DiskII card. drive 0 = drive 1, 1 = drive 2.
    auto resolve525 = [&](int slot) -> DiskIICard* {
        if (slot < 0) return primaryDiskII();
        for (auto* c : diskIICards()) if (c && c->getSlot() == slot) return c;
        return primaryDiskII();
    };
    if (!r.request525InsertAndBoot.empty()) {
        DiskIICard* target = resolve525(r.request525Slot);
        const int   drive  = (r.request525Drive == 1) ? 1 : 0;
        const std::string path = r.request525InsertAndBoot;
        // Coordinator, not the raw helper — see the Disk II panel's insert +
        // boot: only it persists `disk_path_slot<N>[_drive2]`.
        std::string err = "no DiskII card";
        bool ok = false;
        if (target) {
            const auto m = storageCoordinator_->mountDiskII(
                *controller, *settings, target->getSlot(), drive, path,
                /*seekTrackZero=*/true);
            ok = m.ok; err = m.error;
        }
        if (ok && target) {
            // Boot the target card's slot (its boot PROM boots drive 1).
            const bool booted = pom2::bootMountedMedia(*controller, target->getSlot(), drive, err);
            tapeStatusMessage = std::string("Library: inserted") +
                (booted ? " + booted" : " (did not boot: " + err + ")") +
                " (slot " + std::to_string(target->getSlot()) + " drive " +
                std::to_string(drive + 1) + "): " + path;
        } else {
            tapeStatusMessage = "Library: boot failed: " + err;
        }
        tapeStatusUntil = lastFrameTime + 4.0;
    }
    if (!r.request525InsertOnly.empty()) {
        DiskIICard* target = resolve525(r.request525Slot);
        const int   drive  = (r.request525Drive == 1) ? 1 : 0;
        // Coordinator, not the raw helper: this is the one Library action
        // that can address DRIVE 2, and only the coordinator persists
        // `disk_path_slot<N>_drive2`. A drive-2 insert from here was silently
        // session-only (bug hunt 4 #7).
        std::string err = "no DiskII card";
        bool inserted = false;
        if (target) {
            // `res`, not `mounted`: the function already has a
            // `CurrentlyMounted mounted` in scope and -Wshadow is an error.
            const auto res = storageCoordinator_->mountDiskII(
                *controller, *settings, target->getSlot(), drive,
                r.request525InsertOnly, /*seekTrackZero=*/false);
            inserted = res.ok;
            err      = res.error;
        }
        if (inserted) {
            tapeStatusMessage = "Library: inserted (slot " +
                std::to_string(target->getSlot()) + " drive " +
                std::to_string(drive + 1) + ", no boot): " +
                r.request525InsertOnly;
        } else {
            tapeStatusMessage = "Library: insert failed: " + err;
        }
        tapeStatusUntil = lastFrameTime + 4.0;
    }

    // ── 3.5" actions ─────────────────────────────────────────────────
    // Routing: on //c+ profile the on-board hub owns 3.5" media; on any
    // other profile with a SmartPort card plugged, the card's units do.
    // The Library click is explicit user intent to mount 3.5" here, so
    // we auto-create a SmartPort35Unit on the target index if the slot
    // is empty or holds a different kind (HDV) — the user can re-pick
    // the type later from the SmartPort Configuration panel.
    // routeMount35 / routeMountHdv are now member methods (shared with the
    // CLI insert+boot path) — see their definitions above.

    if (!r.request35MountAndBoot.empty()) {
        std::string err;
        const auto mountResult = storageCoordinator_->mountDisk35(*controller, *settings,
            r.request35BootDrive, r.request35MountAndBoot);
        if (mountResult.ok) {
            // Preserve the actual mount route, including a Liron in a
            // non-default slot. Recomputing from primarySmartPort loses it.
            const bool booted = pom2::bootMountedMedia(*controller, mountResult.bootSlot,
                                                     r.request35BootDrive, err);
            tapeStatusMessage = "Library: 3.5\" drive "
                + std::string(r.request35BootDrive == 0 ? "1" : "2")
                + (booted ? " booted: " : " mounted (did not boot): ")
                + (booted ? r.request35MountAndBoot : err);
        } else {
            tapeStatusMessage = "Library: 3.5\" boot failed: " + mountResult.error;
        }
        tapeStatusUntil = lastFrameTime + 4.0;
    }
    if (!r.request35MountOnly.empty()) {
        std::string err;
        if (routeMount35(r.request35MountDrive,
                         r.request35MountOnly, err)) {
            tapeStatusMessage = "Library: 3.5\" drive "
                + std::string(r.request35MountDrive == 0 ? "1" : "2")
                + " mounted: " + r.request35MountOnly;
        } else {
            tapeStatusMessage = "Library: 3.5\" mount failed: " + err;
        }
        tapeStatusUntil = lastFrameTime + 4.0;
    }

    // ── HDV actions ──────────────────────────────────────────────────
    // Two routing targets: the legacy `ProDOSHardDiskCard` slot (if
    // plugged) OR a SmartPort card's unit 0 (if a SmartPort is plugged
    // but no HDV card is). The Library click is explicit intent to
    // mount HDV; on a SmartPort-only config, auto-create / replace
    // unit 0 with a SmartPortHdvUnit so users don't have to detour
    // through the SmartPort Configuration panel.
    if (!r.requestHdvMountAndBoot.empty()) {
        const std::string path = r.requestHdvMountAndBoot;
        int bootSlot = 0;
        std::string err;
        std::string notice;
        if (routeMountHdv(path, bootSlot, err, &notice)) {
            const bool booted = pom2::bootMountedMedia(*controller, bootSlot, 0, err);
            tapeStatusMessage = "Library: HDV (slot " +
                std::to_string(bootSlot) +
                (booted ? ") booted: " : ") mounted, did not boot: ") + (booted ? path : err);
            if (!notice.empty()) tapeStatusMessage += " " + notice;
        } else {
            tapeStatusMessage = "Library: HDV mount failed: " + err;
        }
        tapeStatusUntil = lastFrameTime + (notice.empty() ? 4.0 : 10.0);
    }
    if (!r.requestHdvMountOnly.empty()) {
        // ADDS the volume into the first free bay (2026-09-08); the old
        // route replaced whatever unit 0 held.
        const auto m = storageCoordinator_->mountHdvIntoFreeBay(
            *controller, *settings, r.requestHdvMountOnly);
        tapeStatusMessage = m.ok
            ? "Library: HDV mounted in slot " + std::to_string(m.bootSlot) + ": " +
              r.requestHdvMountOnly
            : "Library: HDV mount failed: " + m.error;
        tapeStatusUntil = lastFrameTime + 4.0;
    }

    // ── Floppy Emu SD card (floppyemu/) ───────────────────────────────
    // The SD card is not a bay: it holds 5.25", 3.5" and Smartport images
    // side by side, because the device emulates all of them. So a click
    // here is FILE-driven and goes through the same helper the CLI
    // positional disk uses — which also auto-plugs an HDV card when the
    // saved config has none. (The OLED panel stays MODE-driven: that is
    // what a Floppy Emu *is*. See DiskLibrary_ImGui.h.)
    if (!r.requestFloppyEmuMountAndBoot.empty()) {
        const std::string path = r.requestFloppyEmuMountAndBoot;
        std::string err;
        tapeStatusMessage = insertAndBootImage(path, err)
            ? ("Library: Floppy Emu booted: " + path)
            : ("Library: Floppy Emu boot failed: " + err);
        tapeStatusUntil = lastFrameTime + 4.0;
    }
    if (!r.requestFloppyEmuMountOnly.empty()) {
        const std::string path = r.requestFloppyEmuMountOnly;
        std::string err;
        bool ok = false;
        switch (classifyDiskForSlot(path)) {
            case DiskSlotClass::Floppy525:
                if (primaryDiskII()) {
                    // Coordinator so the path is persisted — see the note on
                    // the Library insert above (bug hunt 4 #7).
                    const auto m = storageCoordinator_->mountDiskII(
                        *controller, *settings, primaryDiskII()->getSlot(), 0,
                        path, /*seekTrackZero=*/false);
                    ok  = m.ok;
                    err = m.error;
                } else {
                    err = "no Disk II card in the current config";
                }
                break;
            case DiskSlotClass::Sony35:
                ok = routeMount35(0, path, err);
                break;
            case DiskSlotClass::Hdv: {
                int bootSlot = 0;
                ok = routeMountHdv(path, bootSlot, err);
                break;
            }
            case DiskSlotClass::Unknown:
            default:
                err = "unrecognised disk image (extension/size)";
                break;
        }
        tapeStatusMessage = ok
            ? ("Library: Floppy Emu mounted: " + path)
            : ("Library: Floppy Emu mount failed: " + err);
        tapeStatusUntil = lastFrameTime + 4.0;
    }

    // ── Eject actions ─────────────────────────────────────────────────
    // 5.25": eject from whichever plugged DiskII holds the clicked
    // image. Match by path so multi-instance DiskII setups (the same
    // image plugged into two slots) all clear together.
    if (!r.request525EjectPath.empty()) {
        // Two phases, for the same reason the 3.5" branch below delegates:
        // match under the lock, then eject through the coordinator with the
        // lock RELEASED. The hand-rolled loop this replaces ejected the
        // medium but cleared no settings key at all, so the image was
        // remounted on the next launch unless a clean quit happened to
        // rewrite the key from live state first. It also held `stateMutex`
        // across an eject that can commit a write-back to disk.
        std::vector<std::pair<int, int>> targets;   // (slot, drive)
        {
            std::lock_guard<std::mutex> lk(controller->stateMutex());
            for (auto* c : diskIICards()) {
                if (!c) continue;
                for (int d = 0; d < DiskIICard::kDriveCount; ++d) {
                    if (r.request525EjectSlot >= 0 &&
                        (c->getSlot() != r.request525EjectSlot ||
                         d != r.request525EjectDrive))
                        continue;   // a header row names one drive
                    if (c->isDiskLoaded(d) &&
                        c->getDiskPath(d) == r.request525EjectPath)
                        targets.emplace_back(c->getSlot(), d);
                }
            }
        }
        bool ok = true;
        std::string err;
        for (const auto& [slot, drive] : targets) {
            const auto e = storageCoordinator_->ejectDiskII(
                *controller, *settings, slot, drive);
            if (!e.ok) {
                ok  = false;
                err = e.error;
            }
        }
        tapeStatusMessage = ok ? "Library: 5.25\" disk ejected"
                               : "Library: 5.25\" eject failed: " + err;
        tapeStatusUntil   = lastFrameTime + 4.0;
    }
    if (r.request35EjectDrive >= 0) {
        // Through the coordinator so the eject follows the SAME routing the
        // mount did. This called controller->eject35() unconditionally, which
        // only ever touches the on-board pair — so with a SmartPort card
        // owning the media the button silently did nothing while the panel
        // went on showing the disk.
        const auto e = storageCoordinator_->ejectDisk35(
            *controller, *settings, r.request35EjectDrive, mounted.sony35[r.request35EjectDrive]);
        tapeStatusMessage = e.ok
            ? ("Library: 3.5\" drive " +
               std::to_string(r.request35EjectDrive + 1) + " ejected")
            : ("Library: 3.5\" eject failed: " + e.error);
        tapeStatusUntil   = lastFrameTime + 3.0;
    }
    // ── The notch (right-click on any image) ──────────────────────────
    // The disk's own write-protect (MediaNotch.h): the file's read-only bit,
    // plus every mounted copy of it. Nothing to persist; the file carries it.
    if (!r.toggleNotchPath.empty()) {
        const auto n = storageCoordinator_->setMediaNotch(
            *controller, r.toggleNotchPath, r.toggleNotchProtect);
        if (n.ok) diskLibrary->noteNotch(r.toggleNotchPath, r.toggleNotchProtect);
        const std::string name =
            pom2::utf8(pom2::fsPath(r.toggleNotchPath).filename());
        tapeStatusMessage = "Library: " + name +
            (n.ok ? (r.toggleNotchProtect ? " WRITE-PROTECTED" : " WRITABLE")
                  : ": " + n.error);
        tapeStatusUntil = lastFrameTime + 4.0;
    }
    if (r.requestHdvEject >= 0 &&
        static_cast<size_t>(r.requestHdvEject) < mounted.hdvs.size()) {
        // Whichever card and bay holds it — the dedicated card, or any of a
        // SmartPort card's HDV units; the old handler knew the dedicated card
        // only, so an HDV on a SmartPort unit could not be ejected from here
        // and stayed in the header. Through the coordinator, like every
        // other eject on this panel (unlocked write-back, settings key).
        const auto& h = mounted.hdvs[static_cast<size_t>(r.requestHdvEject)];
        const auto e = storageCoordinator_->ejectMediaBay(
            *controller, *settings, h.slot, h.bay);
        if (e.ok && hdvDevice() && hdvDevice()->getSlot() == h.slot && h.bay == 0) {
            hdvPath.clear();
            hdvStatus = "no image mounted";
        }
        tapeStatusMessage = e.ok
            ? "Library: HDV ejected (slot " + std::to_string(h.slot) + ", unit " +
              std::to_string(h.bay + 1) + ")"
            : "Library: HDV eject failed: " + e.error;
        tapeStatusUntil   = lastFrameTime + 3.0;
    }
}

void MainWindow::renderSmartPortPanelWindow()
{
    if (!show(pom2::PanelId::SmartPort)) return;

    // One acquisition for every unit row, with the card resolved from the live
    // bus inside it. The old code fetched a SmartPortUnit* and then reused it
    // across several INDEPENDENT lock acquisitions — snapshot, then type swap,
    // then write-back, then mount, then eject — so a slot rebuild between any
    // two of them left the rest writing through a freed unit.
    const auto snap = storageCoordinator_->captureSmartPortPanel(*controller);

    char title[64];
    if (snap.plugged) {
        std::snprintf(title, sizeof(title),
                      "SmartPort Configuration (slot %d)", snap.slot);
    } else {
        std::snprintf(title, sizeof(title),
                      "SmartPort Configuration");
    }

    auto r = smartPortPanel->render(title, show(pom2::PanelId::SmartPort), snap);

    if (!snap.plugged) return;

    // Notch toggles first, unlocked (they chmod the file), and taken out of
    // the request so applySmartPortPanel's write-back branch — kept for the
    // AI server — does not also flip the process flag.
    for (std::size_t i = 0; i < r.units.size() && i < snap.units.size(); ++i) {
        if (!r.units[i].writeBackChanged) continue;
        r.units[i].writeBackChanged = false;
        const bool protect = !r.units[i].writeBackOn;
        const auto n = storageCoordinator_->setDriveMediaNotch(
            *controller, snap.units[i].path, protect);
        tapeStatusMessage = "SmartPort unit " + std::to_string(i + 1) +
            (n.ok ? (protect ? ": WRITE-PROTECTED" : ": WRITABLE") : ": " + n.error);
        tapeStatusUntil = lastFrameTime + 4.0;
    }

    // Re-resolves the card under the lock, applies the whole frame's request
    // in one critical section, and saves settings after unlocking. Unit-type
    // replacement flushes the outgoing unit first, so a failed write-back
    // aborts the swap instead of destroying the dirty medium with it — which
    // is what this comment claimed for a year before it was true (the flush
    // was the destructor's `(void)saveDirty()`, result discarded; bug hunt 4
    // #3). A type change, a clear and an eject each also drop the rewind ring
    // now, because none of them can be rewound across.
    const auto status =
        storageCoordinator_->applySmartPortPanel(*controller, *settings,
                                                 snap.slot, r);
    if (!status.message.empty()) {
        tapeStatusMessage = status.message;
        tapeStatusUntil   = lastFrameTime + status.visibleSeconds;
    }
}

void MainWindow::renderFloppyEmuWindow()
{
    if (!show(pom2::PanelId::FloppyEmu)) return;
    namespace fs = std::filesystem;
    using Mode = pom2::FloppyEmuMode;
    const Mode mode = floppyEmu->mode();

    auto baseName = [](const std::string& p) {
        return pom2::utf8(pom2::fsPath(p).filename());
    };
    auto human = [](uint64_t b) -> std::string {
        if (b == 0)              return std::string();
        if (b >= 1024 * 1024)    return std::to_string(b / (1024 * 1024)) + "M";
        if (b >= 1024)           return std::to_string(b / 1024) + "K";
        return std::to_string(b) + "B";
    };
    auto intelligentSlot = [&]() -> int {
        if (auto* card = primarySmartPortCard()) return card->getSlot();
        for (int slot = 1; slot < 8; ++slot)
            if (dynamic_cast<pom2::LironCard*>(controller->memory().slotBus().peripheral(slot)))
                return slot;
        return -1;
    };
    auto controllerReady = [&](Mode m) -> bool {
        switch (m) {
            case Mode::Disk525:   return primaryDiskII() != nullptr;
            case Mode::Disk35: return activeProfile == pom2::SystemProfile::AppleIIcPlus;
            case Mode::Unidisk35:
            case Mode::SmartportHD: return intelligentSlot() >= 0;
        }
        return false;
    };
    auto controllerHint = [&](Mode m) -> std::string {
        switch (m) {
            case Mode::Disk525:
                return "No Disk II controller — add 'Disk II' in the Slot Manager.";
            case Mode::Disk35:
                return "Apple 3.5 / Sony requires the //c+ IWM; Liron requires UniDisk mode.";
            case Mode::Unidisk35:
            case Mode::SmartportHD:
                return "Intelligent UniDisk / HD requires a SmartPort or Liron controller.";
        }
        return std::string();
    };
    auto insertedLabel = [&](Mode m) -> std::string {
        // Snapshot-under-lock: load state / paths are worker-mutable
        // (inserts can come from soft-switch-triggered write-back paths
        // and other panels). Lock released before any rendering.
        std::lock_guard<std::mutex> lk(controller->stateMutex());
        switch (m) {
            case Mode::Disk525:
                return (primaryDiskII() && primaryDiskII()->isDiskLoaded())
                           ? baseName(primaryDiskII()->getDiskPath()) : std::string();
            case Mode::Disk35:
                return controller->disk35External().isLoaded()
                    ? baseName(controller->disk35External().path()) : std::string();
            case Mode::Unidisk35:
            case Mode::SmartportHD:
                if (const int slot = intelligentSlot(); slot >= 0) {
                    auto* media = dynamic_cast<pom2::MountableMediaCard*>(
                        controller->memory().slotBus().peripheral(slot));
                    if (media) return baseName(media->bayInfo(0).path);
                }
                return std::string();
        }
        return std::string();
    };
    auto mountImage = [&](const std::string& path, Mode m) {
        std::string err;
        // Selecting an image BOOTS it, like a left-click in the Disk Library
        // ("left-click = insert + boot"). Mounting alone left the user
        // staring at whatever was already on screen with a status line
        // telling them to go and reboot the machine themselves — the image
        // was in the drive and nothing had happened, which reads as "the
        // click did nothing". Routing stays MODE-driven, not
        // extension-driven: the Floppy Emu emulates the device its mode
        // says, so a .2mg selected in Smartport mode must boot from the
        // SmartPort slot even though insertAndBootImage would classify the
        // same file by its extension. -1 = mount succeeded but no explicit
        // boot slot (cold-boot instead); -2 = nothing mounted.
        constexpr int kNoMount   = -2;
        constexpr int kColdBoot  = -1;
        int bootTarget = kNoMount;
        switch (m) {
            case Mode::Disk525: {
                if (!primaryDiskII()) { floppyEmuStatus = controllerHint(m); break; }
                // Two-phase (MediaMount): the decode runs unlocked, and the
                // lock is taken only to swap the track buffers the worker's
                // LSS streams from. seekTrack0 parks the head before the boot
                // PROM reads — the same step insertAndBootImage does.
                std::string mountErr;
                const bool ok = pom2::mountDiskII(*controller, *primaryDiskII(), 0,
                                                  path, mountErr,
                                                  /*seekTrack0=*/true);
                if (ok) bootTarget = primaryDiskII()->getSlot();
                floppyEmuStatus = ok
                    ? ("Booting " + baseName(path))
                    : ("5.25 mount failed: " + baseName(path) +
                       (mountErr.empty() ? "" : " — " + mountErr));
                break;
            }
            case Mode::Disk35:
                if (!controllerReady(m)) { floppyEmuStatus = controllerHint(m); break; }
                if (mountOnboard35(1, path, err)) {
                    bootTarget = kColdBoot;
                    floppyEmuStatus = "External Sony mounted; resetting " + baseName(path);
                } else floppyEmuStatus = "Sony mount failed: " + err;
                break;
            case Mode::Unidisk35:
            case Mode::SmartportHD: {
                if (!controllerReady(m)) ensureSmartPortCardForBoot();
                const auto mounted = m == Mode::Unidisk35
                    ? storageCoordinator_->mountDisk35(*controller, *settings, 0, path)
                    : storageCoordinator_->mountHdv(*controller, *settings, path, true);
                if (mounted.ok) {
                    bootTarget = mounted.bootSlot;
                    floppyEmuStatus = "Booting " + baseName(path);
                } else floppyEmuStatus = "Intelligent SmartPort mount failed: " + mounted.error;
                break;
            }
        }
        if (bootTarget != kNoMount) {
            if (!pom2::bootMountedMedia(*controller, bootTarget,
                                       m == Mode::Disk35 ? 1 : 0, err))
                floppyEmuStatus = "Mounted, boot failed: " + err;
        }
    };
    auto ejectCurrent = [&](Mode m) {
        bool ok = false;
        std::string err;
        switch (m) {
            case Mode::Disk525: {
                // Through the coordinator, like the 3.5" cases below: the
                // direct `ejectDisk()` this replaces cleared no settings key,
                // so the ejected image came back on the next launch. Note the
                // default argument was drive 1 only, which is the drive this
                // button means.
                if (auto* d2 = primaryDiskII()) {
                    // A session's disk with no file: refused, as the other
                    // panels do (bug hunt 2026-12-09).
                    std::string current;
                    {
                        auto st = controller->lockState();
                        current = d2->isDiskLoaded(0) ? d2->getDiskPath(0) : std::string();
                    }
                    if (current == "(session disk)") {
                        err = "this session's disk has no file: save the session to keep it";
                        break;
                    }
                    const auto e = storageCoordinator_->ejectDiskII(
                        *controller, *settings, d2->getSlot(), 0);
                    ok = e.ok;
                    if (!ok) err = e.error;
                }
                break;
            }
            case Mode::Disk35: {
                const auto e = storageCoordinator_->ejectDisk35(*controller, *settings, 1, true);
                ok = e.ok;
                err = e.error;
                break;
            }
            case Mode::Unidisk35:
            case Mode::SmartportHD: {
                const int slot = intelligentSlot();
                if (slot < 0) { err = "no SmartPort or Liron controller"; break; }
                const auto e = storageCoordinator_->ejectMediaBay(*controller, *settings, slot, 0);
                ok = e.ok;
                err = e.error;
                break;
            }
        }
        floppyEmuStatus = ok ? "Ejected" : "Eject failed: " + err;
    };

    // ── Build the snapshot. ──────────────────────────────────────────────
    pom2::FloppyEmu_ImGui::Snapshot snap;
    snap.modeLabel = pom2::FloppyEmuDevice::modeLabel(mode);
    snap.sdPresent = floppyEmu->sdPresent();
    snap.sdRootDisplay = floppyEmu->sdRoot();
    {
        const std::string cur = floppyEmu->currentDir();
        const std::string root = floppyEmu->sdRoot();
        snap.dirLabel = (cur.size() >= root.size() &&
                         cur.compare(0, root.size(), root) == 0)
                            ? cur.substr(root.size()) : cur;
    }
    // The folder and favdisks.txt, read at most every kMediaDirRescanSeconds
    // or when the folder or mode changes — not every frame (a directory walk
    // and two canonicalisations per favourite, 60 times a second) — and the
    // ONE listing that both the rows and SELECT use: SELECT re-listed, and a
    // file copied in meanwhile booted another image than the one highlighted
    // (bug hunt 2026-12-09).
    static struct {
        std::string dir;
        int mode = -1;
        double stamp = -1e9;
        std::vector<pom2::FloppyEmuDevice::Entry> listing;
        pom2::FloppyEmuDevice::Favorites fav;
    } feCache;
    {
        const std::string dirNow = floppyEmu->currentDir();
        if (feCache.dir != dirNow || feCache.mode != static_cast<int>(mode) ||
            lastFrameTime - feCache.stamp >= kMediaDirRescanSeconds) {
            feCache.dir = dirNow;
            feCache.mode = static_cast<int>(mode);
            feCache.stamp = lastFrameTime;
            feCache.listing = floppyEmu->listing();
            feCache.fav = floppyEmu->favorites();
        }
    }
    const auto& fav = feCache.fav;
    snap.favoritesAvailable = fav.present;
    snap.favoritesActive    = floppyEmuFavActive_ && fav.present;
    if (snap.favoritesActive) {
        for (const auto& e : fav.entries) {
            pom2::FloppyEmu_ImGui::Item it;
            it.label = e.name; it.sublabel = human(e.sizeBytes);
            snap.items.push_back(std::move(it));
        }
    } else {
        for (const auto& e : feCache.listing) {
            pom2::FloppyEmu_ImGui::Item it;
            it.label = e.name; it.isDir = e.isDir; it.isUp = e.isUp;
            it.sublabel = e.isDir ? "DIR" : human(e.sizeBytes);
            snap.items.push_back(std::move(it));
        }
    }
    snap.controllerReady = controllerReady(mode);
    snap.controllerHint  = controllerHint(mode);
    snap.insertedLabel   = insertedLabel(mode);
    snap.statusLine      = floppyEmuStatus;
    for (Mode m : pom2::FloppyEmuDevice::allModes()) {
        snap.modeOptions.push_back(pom2::FloppyEmuDevice::modeLabel(m));
        if (m == mode) snap.currentModeIndex =
            static_cast<int>(snap.modeOptions.size()) - 1;
    }

    const auto r = floppyEmuPanel->render("Floppy Emu (BMOW)", show(pom2::PanelId::FloppyEmu), snap);

    // ── Apply actions. ───────────────────────────────────────────────────
    if (r.setModeIndex >= 0) {
        const auto modes = pom2::FloppyEmuDevice::allModes();
        if (r.setModeIndex < static_cast<int>(modes.size())) {
            floppyEmu->setMode(modes[r.setModeIndex]);
            floppyEmuFavActive_ = false;
            floppyEmuStatus = std::string("Mode: ") +
                pom2::FloppyEmuDevice::modeLabel(modes[r.setModeIndex]);
        }
    }
    if (r.toggleFavorites) floppyEmuFavActive_ = !floppyEmuFavActive_;
    if (r.requestConfigureController) {
        if (mode == Mode::Disk525)
            floppyEmuStatus = "Add a Disk II card via the Slot Manager (Apply restarts).";
        else {
            const int s = ensureSmartPortCardForBoot();
            floppyEmuStatus = (s >= 0)
                ? ("Added SmartPort card in slot " + std::to_string(s))
                : "No free slot for a SmartPort card.";
        }
    }
    if (r.requestEject) ejectCurrent(mode);
    if (r.activateIndex >= 0) {
        if (snap.favoritesActive) {
            if (r.activateIndex < static_cast<int>(fav.entries.size())) {
                const std::string chosen = fav.entries[static_cast<std::size_t>(r.activateIndex)].fullPath;
                mountImage(chosen, mode);
            }
        } else {
            const auto items = feCache.listing;   // the rows the user saw
            if (r.activateIndex < static_cast<int>(items.size())) {
                const auto& e = items[static_cast<std::size_t>(r.activateIndex)];
                if (e.isDir || e.isUp) floppyEmu->enterDir(e);
                else                   mountImage(e.fullPath, mode);
                feCache.stamp = -1e9;   // read again next frame
            }
        }
    }
}

const MainWindow::MediaDirListing& MainWindow::mediaDirListing(
    const std::string& cacheKey,
    std::initializer_list<const char*> candidates,
    std::initializer_list<const char*> extensions,
    bool recursive)
{
    namespace fs = std::filesystem;
    MediaDirListing& cache = mediaDirCaches_[cacheKey];
    if (lastFrameTime - cache.stamp < kMediaDirRescanSeconds) return cache;
    cache.stamp = lastFrameTime;
    cache.dir.clear();
    cache.entries.clear();

    // error_code on EVERY call, including the per-entry `is_regular_file` /
    // `is_directory` probes: those are the ones that throw, because they stat
    // a path the walk found a moment ago and that can be gone by now.
    std::error_code ec;
    for (const char* dir : candidates) {
        if (!fs::is_directory(pom2::fsPath(dir), ec)) { ec.clear(); continue; }
        cache.dir = dir;
        break;
    }
    if (cache.dir.empty()) return cache;

    const auto matches = [&](const fs::path& file) {
        if (extensions.size() == 0) return true;
        const std::string ext = pom2::utf8(file.extension());
        for (const char* candidate : extensions)
            if (ext == candidate) return true;
        return false;
    };

    const fs::path root(pom2::fsPath(cache.dir));
    if (recursive) {
        // Users shelve images by collection / OS / target machine, so the
        // deep walk is what makes one-click mount usable; dot-directories are
        // skipped whole.
        ec.clear();
        for (auto it = fs::recursive_directory_iterator(
                 root, fs::directory_options::skip_permission_denied, ec);
             it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            const auto& entry = *it;
            const std::string name = pom2::utf8(entry.path().filename());
            if (!name.empty() && name.front() == '.') {
                if (entry.is_directory(ec)) it.disable_recursion_pending();
                ec.clear();
                continue;
            }
            const bool regular = entry.is_regular_file(ec);
            ec.clear();
            if (!regular || !matches(entry.path())) continue;
            MediaDirEntry row;
            row.name = pom2::utf8(fs::relative(entry.path(), root, ec));
            ec.clear();
            if (row.name.empty()) row.name = name;
            row.path = pom2::utf8(entry.path());
            cache.entries.push_back(std::move(row));
        }
    } else {
        ec.clear();
        for (const auto& entry : fs::directory_iterator(root, ec)) {
            const bool regular = entry.is_regular_file(ec);
            ec.clear();
            if (!regular || !matches(entry.path())) continue;
            MediaDirEntry row;
            row.name = pom2::utf8(entry.path().filename());
            row.path = pom2::utf8(entry.path());
            cache.entries.push_back(std::move(row));
        }
        ec.clear();
    }
    // Sorted so the list is stable across frames whatever order dirent
    // returns.
    std::sort(cache.entries.begin(), cache.entries.end(),
              [](const MediaDirEntry& a, const MediaDirEntry& b) {
                  return a.name < b.name;
              });
    return cache;
}

void MainWindow::renderHdvPanelWindow()
{
    if (!show(pom2::PanelId::Hdv)) return;

    pom2::HdvController_ImGui::DriveSnapshot snap;
    if (primaryHdvCard()) {
        std::lock_guard<std::mutex> lk(controller->stateMutex());
        snap.imageLoaded       = primaryHdvCard()->isImageLoaded();
        snap.imagePath         = primaryHdvCard()->getImagePath();
        snap.blockCount        = primaryHdvCard()->getBlockCount();
        snap.writeBackEnabled  = primaryHdvCard()->isWriteBackEnabled();
        snap.writeProtected    = primaryHdvCard()->isWriteProtected();
        snap.hasUnsavedChanges = primaryHdvCard()->hasUnsavedChanges();
        snap.supportsWriteBack = primaryHdvCard()->canWriteBack();
        snap.isSynthVolume     = primaryHdvCard()->isSynthVolumeMounted();
        snap.textConversion    = primaryHdvCard()->backing().hostFolderTextConversion();
        snap.persistenceState  = primaryHdvCard()->backing().persistenceState();
        snap.persistenceError  = primaryHdvCard()->backing().persistenceError();
    }

    // Library scan — hdv/ for .hdv and .2mg, sorted alphabetically so the
    // list stays stable across frames regardless of dirent order. Plus a
    // synthetic entry for prodos_folder/ if that folder exists (host-folder
    // mount: contents are synthesised into a read-only ProDOS volume on
    // click, see kProDOSHostSentinel below).
    {
        // Cached and non-throwing — this ran a RECURSIVE walk of hdv/ on
        // every frame the panel was open, with the throwing overloads. See
        // MainWindow::mediaDirListing.
        const auto& library = mediaDirListing(
            "hdv:panel", { "hdv", "../hdv", "../../hdv" },
            { ".hdv", ".2mg", ".2img" }, /*recursive=*/true);
        for (const auto& row : library.entries) {
            pom2::HdvController_ImGui::LibraryEntry e;
            e.displayName = row.name;
            e.fullPath    = row.path;
            snap.library.push_back(std::move(e));
        }

        // Synthetic entry for the host-folder mount. Its file count is the
        // same cached listing (every regular file, no extension filter).
        const auto& hostFolder = mediaDirListing(
            "prodos_folder",
            { "prodos_folder", "../prodos_folder", "../../prodos_folder" },
            {}, /*recursive=*/false);
        if (!hostFolder.dir.empty()) {
            pom2::HdvController_ImGui::LibraryEntry e;
            e.displayName = "[host folder] " + hostFolder.dir + "/  ("
                          + std::to_string(hostFolder.entries.size())
                          + " files)";
            e.fullPath    = std::string(kProDOSHostSentinel) + hostFolder.dir;
            snap.library.push_back(std::move(e));
        }
    }

    // HDV = bottom-left panel in the curated layout (under the Screen).
    ImGui::SetNextWindowPos (ImVec2(5,    600), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(1040, 390), ImGuiCond_FirstUseEver);
    // Title reflects the actual slot the HDV card is plugged in.
    char hdvTitle[48];
    std::snprintf(hdvTitle, sizeof(hdvTitle), "HDV (slot %d)",
                  primaryHdvCard() ? primaryHdvCard()->getSlot() : 5);
    auto result = hdvPanel->render(hdvTitle, show(pom2::PanelId::Hdv), snap);

    if (result.writeBackToggleChanged && primaryHdvCard()) {
        // The notch on the image file (MediaNotch.h) — travels with it.
        const bool protect = !result.writeBackNewValue;
        const auto n = storageCoordinator_->setMediaNotch(
            *controller, snap.imagePath, protect);
        tapeStatusMessage = n.ok
            ? (protect ? "HDV: image WRITE-PROTECTED"
                       : "HDV: image WRITABLE (saves on eject)")
            : "HDV: " + n.error;
        tapeStatusUntil   = lastFrameTime + 4.0;
    }
    if (result.requestEject && primaryHdvCard()) {
        const auto r = storageCoordinator_->ejectMediaBay(
            *controller, *settings, primaryHdvCard()->getSlot(), 0);
        if (r.ok) hdvStatus = "no image mounted";
        tapeStatusMessage = r.ok
            ? (r.notice.empty() ? "HDV ejected" : "HDV ejected: " + r.notice)
            : "HDV eject failed: " + r.error;
        tapeStatusUntil   = lastFrameTime + (r.notice.empty() ? 4.0 : 10.0);
    }
    if (result.requestBoot && primaryHdvCard()) {
        bootHdvImage();
    }
    if (!result.requestMountAndBoot.empty() && primaryHdvCard()) {
        const std::string path = result.requestMountAndBoot;
        const std::string sentinel(kProDOSHostSentinel);

        if (path.rfind(sentinel, 0) == 0) {
            // Host-folder mount: synthesise a ProDOS volume from
            // the folder contents and load it into the slot 5 card. We do
            // NOT auto-boot — block 0 is zero, so the volume isn't
            // bootable. The user boots ProDOS from elsewhere (Disk II or
            // an HDV) and ProDOS then sees /HOST/ as a second drive.
            const std::string hostDir = path.substr(sentinel.size());
            std::vector<std::uint8_t> bytes;
            auto br = pom2::buildVolumeFromFolder(
                hostDir, "HOST", bytes, hdvPanel->convertHostFolderText);
            if (!br.ok) {
                tapeStatusMessage = "ProDOS synth failed: " + br.error;
                tapeStatusUntil   = lastFrameTime + 5.0;
                return;
            }
            // Through the coordinator: `loadImageFromBytes` SAVES whatever
            // is mounted before replacing it, and this held `stateMutex`
            // across that write — up to 30 ms for a 32 MiB HDV, against a
            // 20 ms PAL frame. The coordinator flushes the outgoing image
            // two-phase and refuses the mount if it could not be saved.
            const auto mounted = storageCoordinator_->mountBlockBytes(
                *controller, *settings, primaryHdvCard()->getSlot(),
                std::move(bytes), std::string("[host folder] ") + hostDir,
                hostDir, 0, hdvPanel->convertHostFolderText);
            const bool ok = mounted.ok;
            if (ok) {
                hdvPath   = path;
                hdvStatus = std::string("synth from ") + hostDir +
                            " (" + std::to_string(br.filesIncluded) + " files)";
            } else {
                hdvStatus = mounted.error.empty() ? "synth load failed"
                                                  : mounted.error;
            }
            if (ok) {
                char msg[200];
                std::snprintf(msg, sizeof(msg),
                    "/HOST/ mounted from %s (%zu files, %zu skipped, %zu blocks). Boot ProDOS from another drive.",
                    hostDir.c_str(), br.filesIncluded, br.filesSkipped, br.totalBlocks);
                tapeStatusMessage = msg;
                if (!mounted.notice.empty()) tapeStatusMessage += " " + mounted.notice;
                pom2::log().info("HDV",
                    std::string("Synthesised volume from ") + hostDir +
                    " (" + std::to_string(br.filesIncluded) + " files, " +
                    std::to_string(br.totalBlocks) + " blocks)");
            } else {
                tapeStatusMessage = "Synth load failed";
            }
            tapeStatusUntil = lastFrameTime + (mounted.notice.empty() ? 8.0 : 12.0);
            return;
        }

        // Real .hdv / .2mg / .po file: load under the lock so the card
        // has the right blocks before bootFromSlot wipes RAM and jumps
        // PC = $C(N)00 (where N is the slot the card actually lives in).
        // Two-step lock is safe — the CPU worker only resumes when
        // bootFromSlot flips mode to Running.
        bool ok = false;
        std::string err;
        std::string notice;
        {
            // Through the coordinator: same two-phase read (32 MiB off the
            // lock), plus the hdv_path key written with the mount. The bare
            // helper left the key stale, so the panel and settings disagreed
            // until the next shutdown.
            {
                const auto r = storageCoordinator_->mountMediaBay(
                    *controller, *settings, primaryHdvCard()->getSlot(), 0,
                    path);
                ok  = r.ok;
                err = r.error;
                notice = r.notice;
            }
            if (ok) {
                hdvPath   = path;
                hdvStatus = std::string("loaded: ") + path;
            } else {
                hdvStatus = "no image mounted";
            }
        }
        if (ok) {
            const bool booted = pom2::bootMountedMedia(*controller, primaryHdvCard()->getSlot(), 0, err);
            pom2::log().info("HDV",
                "slot " + std::to_string(primaryHdvCard()->getSlot()) +
                " library click → mount + boot: " + path);
            tapeStatusMessage = booted ? "Mounting + booting HDV (slot " +
                std::to_string(primaryHdvCard()->getSlot()) + "): " + path
                : "Mounted, boot failed: " + err;
            if (!notice.empty()) tapeStatusMessage += " " + notice;
        } else {
            tapeStatusMessage = "Boot failed: " + err;
        }
        tapeStatusUntil = lastFrameTime + (notice.empty() ? 4.0 : 10.0);
    }
    if (!result.requestMountOnly.empty() && primaryHdvCard()) {
        // Right-click "mount only": swap the image without booting.
        // Host-folder sentinel is handled the same as mount-and-boot
        // above (it never auto-boots anyway), so funnel both branches
        // here when no Apple II reset is wanted.
        const std::string path = result.requestMountOnly;
        const std::string sentinel(kProDOSHostSentinel);

        bool ok = false;
        std::string err;
        std::string notice;
        if (path.rfind(sentinel, 0) == 0) {
            const std::string hostDir = path.substr(sentinel.size());
            std::vector<std::uint8_t> bytes;
            auto br = pom2::buildVolumeFromFolder(
                hostDir, "HOST", bytes, hdvPanel->convertHostFolderText);
            if (!br.ok) {
                tapeStatusMessage = "ProDOS synth failed: " + br.error;
                tapeStatusUntil   = lastFrameTime + 5.0;
                return;
            }
            // Same as the mount-and-boot branch above: the coordinator
            // flushes the outgoing image off the lock and refuses the mount
            // when that write fails.
            const auto mounted = storageCoordinator_->mountBlockBytes(
                *controller, *settings, primaryHdvCard()->getSlot(),
                std::move(bytes), std::string("[host folder] ") + hostDir,
                hostDir, 0, hdvPanel->convertHostFolderText);
            ok = mounted.ok;
            notice = mounted.notice;
            if (ok) {
                hdvPath   = path;
                hdvStatus = std::string("synth from ") + hostDir;
            } else {
                err = mounted.error.empty() ? "synth load failed"
                                            : mounted.error;
                hdvStatus = err;
            }
        } else {
            // Through the coordinator: same two-phase read (32 MiB off the
            // lock), plus the hdv_path key written with the mount. The bare
            // helper left the key stale, so the panel and settings disagreed
            // until the next shutdown.
            {
                const auto r = storageCoordinator_->mountMediaBay(
                    *controller, *settings, primaryHdvCard()->getSlot(), 0,
                    path);
                ok  = r.ok;
                err = r.error;
                notice = r.notice;
            }
            if (ok) {
                hdvPath   = path;
                hdvStatus = std::string("loaded: ") + path;
            } else {
                hdvStatus = "no image mounted";
            }
        }
        if (ok) {
            pom2::log().info("HDV",
                std::string("Library right-click → mount only: ") + path);
            tapeStatusMessage = "Mounted (no boot): " + path;
            if (!notice.empty()) tapeStatusMessage += " " + notice;
        } else {
            tapeStatusMessage = "Mount failed: " + err;
        }
        tapeStatusUntil = lastFrameTime + (notice.empty() ? 4.0 : 10.0);
    }
}

void MainWindow::renderDiskFileDialog()
{
    // Find the panel that currently has its insertDialogOpen flag set.
    // With option C (multi-instance DiskII), any of the per-card panels
    // could have triggered the popup via its "Insert .dsk..." button —
    // we route the eventual insertDisk() to the corresponding card.
    pom2::DiskController_ImGui* triggeredPanel = nullptr;
    DiskIICard*                 triggeredCard  = nullptr;
    const auto diskCardList = diskIICards();
    for (size_t i = 0; i < diskPanels.size() && i < diskCardList.size(); ++i) {
        if (diskPanels[i] && diskPanels[i]->insertDialogOpen) {
            triggeredPanel = diskPanels[i].get();
            triggeredCard  = diskCardList[i];
            break;
        }
    }
    // Top-level "Insert disk image..." menu (no per-panel context) routes
    // to the primary card by convention.
    if (!triggeredPanel && diskPanel && diskPanel->insertDialogOpen) {
        triggeredPanel = diskPanel;
        triggeredCard  = primaryDiskII();
    }

    if (triggeredPanel) {
        ImGui::OpenPopup("Insert disk image");
        triggeredPanel->insertDialogOpen = false;
        // Remember which card the popup routes to until the user clicks
        // Insert / Cancel. ImGui modal state survives between frames so
        // the pointer needs to survive too.
        diskDialogTargetSlot = triggeredCard ? triggeredCard->getSlot() : -1;
    }
    if (!ImGui::BeginPopupModal("Insert disk image", nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize)) return;

    // Resolve the target card via the saved slot — the panel pointer may
    // have moved (rare profile-switch races), but the slot number is
    // stable until plugSlotsFromSettings rebuilds.
    DiskIICard*                 popupCard  = nullptr;
    pom2::DiskController_ImGui* popupPanel = nullptr;
    const auto popupCardList = diskIICards();
    for (size_t i = 0; i < popupCardList.size(); ++i) {
        if (popupCardList[i] && popupCardList[i]->getSlot() == diskDialogTargetSlot) {
            popupCard  = popupCardList[i];
            popupPanel = (i < diskPanels.size()) ? diskPanels[i].get() : nullptr;
            break;
        }
    }
    if (!popupPanel) popupPanel = diskPanel;
    if (!popupCard)  popupCard  = primaryDiskII();

    if (popupCard) {
        ImGui::Text("Target: Disk II slot %d", popupCard->getSlot());
    }
    ImGui::TextUnformatted("Path to a 5.25\" image —"
                           " .dsk / .do / .d13 / .po / .nib / .nb2 / .woz."
                           " Images are writable by default unless the file"
                           " or image container is write-protected.");
    if (popupPanel) {
        pom2::filePathInput("##DiskPath", popupPanel->dialogPath);
    }

    if (popupPanel) pom2::browseFilePath(false, "Choose Disk II image", "dsk,do,po,nib,nb2,woz,d13", popupPanel->dialogPath);

    // Quick list of disk images in disks_5.4/ (mirrors the cassette dialog).
    // Cached: a modal is re-rendered every frame, and this walked the folder
    // each time, with the throwing filesystem overloads.
    {
        const auto& listing = mediaDirListing(
            "disks_5.4",
            { "disks_5.4", "../disks_5.4", "../../disks_5.4" },
            { ".dsk", ".do", ".po", ".nib", ".nb2", ".woz" }, /*recursive=*/false);
        if (!listing.dir.empty()) {
            ImGui::Separator();
            ImGui::TextDisabled("%s/", listing.dir.c_str());
            for (const auto& row : listing.entries) {
                if (ImGui::Selectable(row.name.c_str()) && popupPanel)
                    popupPanel->dialogPath = row.path;
            }
        }
    }

    ImGui::Separator();
    if (ImGui::Button("Insert", ImVec2(120, 0))) {
        if (popupCard && popupPanel && !popupPanel->dialogPath.empty()) {
            // Coordinator so the path is persisted — see the note on the
            // Library insert above (bug hunt 4 #7).
            const auto m = storageCoordinator_->mountDiskII(
                *controller, *settings, popupCard->getSlot(), 0,
                popupPanel->dialogPath, /*seekTrackZero=*/false);
            const std::string err = m.error;
            if (m.ok) {
                tapeStatusMessage = "Disk inserted (slot " +
                    std::to_string(popupCard->getSlot()) + "): " +
                    popupPanel->dialogPath;
            } else {
                tapeStatusMessage = "Insert failed: " + err;
            }
            tapeStatusUntil = lastFrameTime + 5.0;
        }
        diskDialogTargetSlot = -1;   // popup closed — clear the latched slot
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(120, 0))) {
        diskDialogTargetSlot = -1;   // popup closed — clear the latched slot
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void MainWindow::renderHdvFileDialog()
{
    if (hdvPanel->mountDialogOpen) {
        ImGui::OpenPopup("Mount HDV image");
        hdvPanel->mountDialogOpen = false;
    }
    if (!ImGui::BeginPopupModal("Mount HDV image", nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize)) return;

    ImGui::TextUnformatted("ProDOS block-device image — .hdv (raw blocks)"
                           " or .2mg (with 2IMG header, ProDOS order)");
    pom2::filePathInput("##HdvPath", hdvPanel->dialogPath);

    pom2::browseFilePath(false, "Choose hard disk image", "hdv,po,2mg,2img", hdvPanel->dialogPath);

    {
        const auto& listing = mediaDirListing(
            "hdv:dialog", { "hdv", "../hdv", "../../hdv" },
            { ".hdv", ".2mg", ".2img" }, /*recursive=*/false);
        if (!listing.dir.empty()) {
            ImGui::Separator();
            ImGui::TextDisabled("%s/", listing.dir.c_str());
            for (const auto& row : listing.entries) {
                if (ImGui::Selectable(row.name.c_str()))
                    hdvPanel->dialogPath = row.path;
            }
        }
    }

    ImGui::Separator();
    const bool canMount = primaryHdvCard() && !hdvPanel->dialogPath.empty();
    ImGui::BeginDisabled(!canMount);
    if (ImGui::Button("Mount", ImVec2(120, 0))) {
        std::string mountErr;
        const auto r = storageCoordinator_->mountMediaBay(
            *controller, *settings, primaryHdvCard()->getSlot(), 0,
            hdvPanel->dialogPath);
        mountErr = r.error;
        if (r.ok) {
            hdvPath   = hdvPanel->dialogPath;
            hdvStatus = std::string("loaded: ") + hdvPanel->dialogPath;
            tapeStatusMessage = "HDV mounted: " + hdvPanel->dialogPath;
        } else {
            hdvStatus = "no image mounted";
            tapeStatusMessage = "HDV mount failed: " + mountErr;
        }
        tapeStatusUntil = lastFrameTime + 5.0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Mount and Boot", ImVec2(160, 0))) {
        bool ok = false;
        {
            std::string mountErr;
            const auto r = storageCoordinator_->mountMediaBay(
                *controller, *settings, primaryHdvCard()->getSlot(), 0,
                hdvPanel->dialogPath);
            ok = r.ok;
            mountErr = r.error;
            if (ok) {
                hdvPath   = hdvPanel->dialogPath;
                hdvStatus = std::string("loaded: ") + hdvPanel->dialogPath;
            } else {
                hdvStatus = "no image mounted";
                tapeStatusMessage = "HDV mount failed: " + mountErr;
                tapeStatusUntil   = lastFrameTime + 5.0;
            }
        }
        if (ok) bootHdvImage();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

bool MainWindow::convertWoz35ToPo(int drive, bool useSmartPort35)
{
    // The way out of a read-only 3.5" WOZ, and the reason it exists: POM2
    // decodes Sony GCR but cannot encode it, so a `.woz` mounted at 800K can
    // never take a guest write — which breaks any program that keeps its
    // configuration on its own program disk (The New Print Shop's printer
    // setup is the canonical case). The decode already produced the exact
    // 1600 blocks a `.po` holds, so the conversion is a file write and
    // nothing more. The WOZ is never touched: it stays the archival master.
    //
    // The coordinator picks the source image by the same routing rule as
    // mount and eject, writes the `.po`, re-mounts it in place of the WOZ and
    // persists the new path — so the drive the panel is showing is the drive
    // that gets converted. The routing argument is ignored and kept only so
    // the call sites need not change.
    const auto r = storageCoordinator_->convertDisk35WozToPo(*controller,
                                                             *settings, drive, !useSmartPort35);
    if (!r.ok) {
        tapeStatusMessage = "3.5\" convert failed: " + r.error;
        tapeStatusUntil   = lastFrameTime + 6.0;
        return false;
    }
    // The memoised convert-target name is stale the moment the medium
    // changes: the drive now holds the .po, not the WOZ it was computed from.
    convertSrc_[drive].clear();
    convertDst_[drive].clear();
    tapeStatusMessage = "3.5\" drive " + std::string(drive == 0 ? "1" : "2") +
                        " converted to " + r.outputPath + " (now writable)";
    tapeStatusUntil   = lastFrameTime + 6.0;
    return true;
}

void MainWindow::renderDisk35PanelWindow()
{
    if (!show(pom2::PanelId::Disk35)) return;

    pom2::Disk35Controller_ImGui::PanelSnapshot snap;
    // This panel always names the physical Sony mechanisms. Intelligent
    // UniDisk/HD devices have their own SmartPort or Liron media panel.
    snap.supportedByProfile = activeProfile == pom2::SystemProfile::AppleIIcPlus;
    const auto d35 = storageCoordinator_->captureDisk35(*controller, true);
    for (int i = 0; i < 3; ++i) {
        const auto& src = d35.drives[i];
        auto& dst = snap.drives[i];
        dst.connected         = src.connected;
        dst.diskLoaded        = src.loaded;
        dst.motorOn           = src.motorOn;
        dst.track             = src.track;
        dst.side1             = src.side1;
        dst.writeProtected    = src.writeProtected;
        dst.diskPath          = src.path;
        dst.lastError         = src.lastError;
        dst.hasUnsavedChanges = src.hasUnsavedChanges;
        dst.persistenceState  = src.persistenceState;
        dst.persistenceError  = src.persistenceError;
        dst.writeBackEnabled  = src.writeBackEnabled;
        dst.fileWriteProtected = src.fileWriteProtected;
        dst.isBitstream       = src.isBitstream;
    }

    // Convert-target names stay memoised HERE rather than taken from the
    // snapshot. The coordinator computes them outside its lock (so they never
    // block the CPU worker), but it recomputes on every capture, and
    // `freePoNameFor` stats the filesystem up to 99 times when earlier
    // candidates are taken — this panel re-snapshots every frame. The answer
    // only changes when the medium changes, so the path is the whole key.
    for (int i = 0; i < 3; ++i) {
        auto& s = snap.drives[i];
        if (!s.isBitstream) { convertSrc_[i].clear(); convertDst_[i].clear(); continue; }
        if (convertSrc_[i] != s.diskPath) {
            convertSrc_[i] = s.diskPath;
            convertDst_[i] = freePoNameFor(s.diskPath);
        }
        s.convertTargetPath = convertDst_[i];
    }

    // Library scan — mirrors the Disk II library scan but only picks
    // up files large enough to be 800K (size sniff via filesystem).
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        for (const char* dir : { "disks_3.5", "../disks_3.5", "../../disks_3.5",
                                 "disks_5.4",   "../disks_5.4",   "../../disks_5.4" }) {
            if (!fs::is_directory(pom2::fsPath(dir), ec)) continue;
            const fs::path root(pom2::fsPath(dir));
            for (auto it = fs::recursive_directory_iterator(root,
                     fs::directory_options::skip_permission_denied, ec);
                 it != fs::recursive_directory_iterator(); it.increment(ec))
            {
                const auto& entry = *it;
                const std::string name = pom2::utf8(entry.path().filename());
                if (!name.empty() && name.front() == '.') {
                    if (entry.is_directory(ec)) it.disable_recursion_pending();
                    continue;
                }
                if (!entry.is_regular_file(ec)) continue;
                const std::string ext = pom2::utf8(entry.path().extension());
                if (ext != ".po" && ext != ".2mg" && ext != ".2img" && ext != ".woz" && ext != ".moof") continue;
                const auto sz = entry.file_size(ec);
                if (ec) continue;
                // 800K raw or 2IMG-wrapped (header + 819 200). A `.woz` is
                // FLUX, so its size says nothing about the payload — the
                // 3.5" loader decodes it and refuses a 5.25" one by name.
                if (ext != ".woz" && ext != ".moof" &&
                    sz != 819200 && sz != 819200 + 64 &&
                    !(sz > 819200 && sz < 819200 + 4096) &&
                    sz != 409600 && sz != 409600 + 64 &&
                    !(sz > 409600 && sz < 409600 + 4096) &&
                    sz != 1474560 && sz != 1474560 + 64 &&
                    !(sz > 1474560 && sz < 1474560 + 4096)) continue;
                pom2::Disk35Controller_ImGui::LibraryEntry e;
                e.displayName = pom2::utf8(fs::relative(entry.path(), root, ec));
                if (e.displayName.empty()) e.displayName = name;
                e.fullPath = pom2::utf8(entry.path());
                snap.library.push_back(std::move(e));
            }
            if (!snap.library.empty()) break;
        }
        std::sort(snap.library.begin(), snap.library.end(),
                  [](const auto& a, const auto& b) {
                      return a.displayName < b.displayName;
                  });
    }

    ImGui::SetNextWindowPos (ImVec2(1055, 30),  ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(705,  600), ImGuiCond_FirstUseEver);
    char disk35Title[64];
    std::snprintf(disk35Title, sizeof(disk35Title), "Apple 3.5 / Sony (//c+ IWM)");
    auto result = disk35Panel->render(
        disk35Title, show(pom2::PanelId::Disk35), snap);

    if (result.requestConnectionDrive >= 0) {
        const auto command = storageCoordinator_->connectExternalSony35(
            *controller, *settings, result.requestConnectionDrive, result.newConnected);
        tapeStatusMessage = command.ok ? "Sony connection updated" : command.error;
        tapeStatusUntil = lastFrameTime + 4.0;
    }

    if (result.requestConvertDrive >= 0)
        convertWoz35ToPo(result.requestConvertDrive, d35.usesSmartPort());

    for (int d = 0; d < 3; ++d) {
        if (result.requestEject[d]) {
            // Routed like the mount: the coordinator decides whether the
            // medium lives in a SmartPort unit or the on-board pair, ejects
            // there and clears the matching settings key. The two branches
            // here duplicated that decision and only the SmartPort one
            // persisted, so an on-board eject came back on the next launch.
            const auto e = storageCoordinator_->ejectDisk35(*controller,
                                                            *settings, d, true);
            tapeStatusMessage = e.ok
                ? (std::string("3.5\" drive ") +
                   std::to_string(d + 1) + " ejected")
                : ("3.5\" eject failed: " + e.error);
            tapeStatusUntil = lastFrameTime + 4.0;
        }
        // Per-drive write-back toggle. The coordinator applies it under the
        // machine lock — a save-on-eject race against the worker must not
        // half-flip the flag — and persists after unlocking. The on-board
        // branch here never wrote a settings key at all, so that toggle was
        // forgotten every launch.
        if (result.requestWriteBackToggle[d]) {
            // The tab on the disk (MediaNotch.h): the file's read-only bit.
            const bool protect = !result.newWriteBack[d];
            const auto n = storageCoordinator_->setDriveMediaNotch(
                *controller, snap.drives[d].diskPath, protect);
            tapeStatusMessage = std::string("3.5\" drive ")
                + std::to_string(d + 1)
                + (n.ok ? (protect ? ": disk WRITE-PROTECTED"
                                   : ": disk WRITABLE (saved as it is written)")
                        : ": " + n.error);
            tapeStatusUntil = lastFrameTime + 4.0;
        }
    }
    if (result.openMountDialog) {
        disk35Panel->mountDialogOpen     = true;
        disk35Panel->mountDialogForDrive = result.openMountDialogForDrive;
        if (disk35Panel->dialogPath.empty()) disk35Panel->dialogPath = "disks_3.5/";
    }
    if (!result.requestMountPath.empty()) {
        std::string err;
        if (mountOnboard35(result.requestMountDrive, result.requestMountPath, err)) {
            tapeStatusMessage = "3.5\" mounted: " + result.requestMountPath;
        } else {
            tapeStatusMessage = "3.5\" mount failed: " + err;
        }
        tapeStatusUntil = lastFrameTime + 4.0;
    }
    // The reset firmware must be able to reach the requested Sony first.
    if (!result.requestInsertAndBoot.empty()) {
        const int d = result.insertAndBootDrive;
        std::string err;
        if (mountOnboard35(d, result.requestInsertAndBoot, err)) {
            const bool booted = pom2::bootMountedMedia(*controller, -1, d, err);
            tapeStatusMessage = booted ? "Booting Sony drive " + std::to_string(d + 1)
                + ": " + result.requestInsertAndBoot : "Mounted, boot failed: " + err;
        } else {
            tapeStatusMessage = "3.5\" boot failed: " + err;
        }
        tapeStatusUntil = lastFrameTime + 4.0;
    }
}

void MainWindow::renderDisk35FileDialog()
{
    if (disk35Panel->mountDialogOpen) {
        ImGui::OpenPopup("Mount 3.5\" image");
        disk35Panel->mountDialogOpen = false;
    }
    if (!ImGui::BeginPopupModal("Mount 3.5\" image", nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize)) return;

    ImGui::Text("Target drive: %s",
                disk35Panel->mountDialogForDrive == 0
                    ? "1 (internal, //c+ on-board)"
                    : "2 (external, SmartPort daisy-chain)");
    ImGui::TextUnformatted("800K Sony 3.5\" image — .po (raw ProDOS blocks,"
                           " 819 200 B) or .2mg (with 2IMG header).");
    pom2::filePathInput("##Disk35Path", disk35Panel->dialogPath);

    pom2::browseFilePath(false, "Choose 3.5-inch image", "po,2mg,2img,woz,moof", disk35Panel->dialogPath);

    {
        const auto& listing = mediaDirListing(
            "disks_3.5",
            { "disks_3.5", "../disks_3.5", "../../disks_3.5" },
            { ".po", ".2mg", ".2img", ".woz", ".moof" }, /*recursive=*/false);
        if (!listing.dir.empty()) {
            ImGui::Separator();
            ImGui::TextDisabled("%s/", listing.dir.c_str());
            for (const auto& row : listing.entries) {
                if (ImGui::Selectable(row.name.c_str()))
                    disk35Panel->dialogPath = row.path;
            }
        }
    }

    ImGui::Separator();
    if (ImGui::Button("Mount", ImVec2(120, 0))) {
        if (!disk35Panel->dialogPath.empty()) {
            // routeMount35 dispatches to the SmartPort card unit (non-//c+)
            // or the on-board hub (//c+), matching the panel's read source.
            std::string err;
            if (mountOnboard35(disk35Panel->mountDialogForDrive,
                             disk35Panel->dialogPath, err)) {
                tapeStatusMessage = "3.5\" mounted: " + disk35Panel->dialogPath;
            } else {
                tapeStatusMessage = "3.5\" mount failed: " + err;
            }
            tapeStatusUntil = lastFrameTime + 5.0;
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}
