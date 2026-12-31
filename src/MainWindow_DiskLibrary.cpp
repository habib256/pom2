// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
// Translate the library's requests into drive operations or a Commander window.
#include "MainWindow.h"
#include "diskcommander/DiskCommander_ImGui.h"
#include "diskcommander/DiskCatalog.h"

#include "Block512Backing.h"
#include "CffaCard.h"
#include "Disk35Image.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "disklibrary/DiskLibrary_ImGui.h"
#include "LibretroPreview.h"
#include "Pom2Theme.h"
#include "DriveRackMount.h"
#include "EmulationController.h"
#include "FloppyEmuDevice.h"
#include "LironCard.h"
#include "MediaMount.h"
#include "MediaNotch.h"
#include "MediaBoot.h"
#include "MediaSource.h"
#include "Memory.h"
#include "MountableMediaCard.h"
#include "ProDOSBlockCard.h"
#include "ProDOSHardDiskCard.h"
#include "ProDOSVolume.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "SmartPort35Unit.h"
#include "SmartPortCard.h"
#include "SmartPortHdvUnit.h"
#include "SmartPortUnit.h"
#include "SystemProfile.h"
#include "StorageCoordinator.h"

#include "imgui.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

std::unique_ptr<pom2::DiskLibrary_ImGui> MainWindow::createDiskLibrary()
{
    pom2::DiskLibraryHost host;
    host.classify = classifyDiskForSlot;
    host.accepts = pom2::driveTakes;
    host.roots = [] {
        // Search the install tree first and the user's New Blank folder last.
        const auto user = pom2::utf8(pom2::userDataDir() / "disks_5.4");
        return pom2::DiskLibraryHost::Roots{
            {"disks_5.4", "../disks_5.4", "../../disks_5.4", user},
            {"disks_3.5", "../disks_3.5", "../../disks_3.5",
             "disks_5.4", "../disks_5.4", "../../disks_5.4", user},
            {"hdv", "../hdv", "../../hdv"},
            {"floppyemu", "../floppyemu", "../../floppyemu"},
            pom2::findFirstResource({"bundled_disks", "packaging/disks"})
        };
    };
    host.mountedColour = [] { return pom2::palette().warn; };
    host.favouriteColour = [] { return pom2::palette().accent; };
#ifndef __EMSCRIPTEN__
    host.thumbnailLoader = pom2::thumbnail::load;
#endif
    return std::make_unique<pom2::DiskLibrary_ImGui>(std::move(host));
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
        std::lock_guard<pom2::StateMutex> lk(controller->stateMutex());
        // Currently-inserted Disk II images (per plugged card). The library
        // marks rows with a dot when their path matches any of these — gives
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
        // user sees the mounted mark regardless of which path is active.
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
                // fileWriteProtected: the disk's own, never the process default.
                if (info.loaded)
                    mounted.hdvs.push_back({ dev->getSlot(), b, info.path,
                                             info.fileWriteProtected });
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
                if (!known) mounted.hdvs.push_back({ s, b, info.path, info.fileWriteProtected });
            }
        }
    }

    // Favourites + recents are host state (persisted to state.cfg); the panel
    // only renders them and reports a toggle.
    pom2::DiskLibrary_ImGui::Lists lists;
    lists.supportsCatalog = pom2::DiskCatalog::supportsPath;
    lists.favourites   = libraryFavourites_;
    lists.recents      = libraryRecents_;

    if (floppyEmu) diskLibrary->setFloppyEmuRoot(floppyEmu->sdRoot());
    auto r = diskLibrary->render("Disk Library", show(pom2::PanelId::DiskLibrary),
                                       mounted, lists);
    if (!r.viewContentsPath.empty()) diskCommander_->open(r.viewContentsPath);

    if (!r.capturePreview.empty()) saveScreenshot(r.capturePreview);
    if (!r.toggleFavourite.empty()) {
        auto it = std::find(libraryFavourites_.begin(),
                            libraryFavourites_.end(), r.toggleFavourite);
        if (it != libraryFavourites_.end()) libraryFavourites_.erase(it);
        else libraryFavourites_.push_back(r.toggleFavourite);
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

    // Insert + boot with no ROM: nothing can start, so the disk waits for one
    // like a dropped image, and replaces the one already waiting. The slot or
    // drive picked is not kept: the ROM brings another machine, other cards.
    if (!romLoaded_)
        for (std::string* wanted : { &r.request525InsertAndBoot, &r.request35MountAndBoot,
                                     &r.requestHdvMountAndBoot }) {
            if (wanted->empty()) continue;
            std::string err;
            if (!insertAndBootImage(*wanted, err)) showDiskRefusal(*wanted, err);
            wanted->clear();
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
            noteLibraryRecent(path);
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
            noteLibraryRecent(r.request525InsertOnly);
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
    // routeMount35 / routeMountHdv are MainWindow members shared with the
    // CLI insert+boot path, defined in MainWindow_Media.cpp; the routing
    // rules themselves are StorageCoordinator's (mountDisk35) and
    // mediaboot::mountHdv's (mediaboot/MediaRouting.cpp).

    if (!r.request35MountAndBoot.empty()) {
        std::string err;
        const auto mountResult = storageCoordinator_->mountDisk35(*controller, *settings,
            r.request35BootDrive, r.request35MountAndBoot);
        if (mountResult.ok) {
            noteLibraryRecent(r.request35MountAndBoot);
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
            noteLibraryRecent(r.request35MountOnly);
            tapeStatusMessage = "Library: 3.5\" drive "
                + std::string(r.request35MountDrive == 0 ? "1" : "2")
                + " mounted: " + r.request35MountOnly;
        } else {
            tapeStatusMessage = "Library: 3.5\" mount failed: " + err;
        }
        tapeStatusUntil = lastFrameTime + 4.0;
    }

    // ── HDV actions ──────────────────────────────────────────────────
    // Routing is mediaboot::mountHdv's (MediaRouting.cpp), in this order:
    // a dedicated block card — a CFFA first, else a ProDOS HD card — in
    // its bay 0; else a SmartPort card's bay 0 (StorageCoordinator::
    // mountHdv: retyped HDV when needed, the medium it held saved first);
    // else bay 0 of a Liron, SCSI or DAN ][ card (StorageCoordinator::
    // hardDiskBaySlot). A //c-class
    // profile only takes it on its built-in slot-5 SmartPort. The Library
    // click is explicit intent to mount an HDV, so no detour through the
    // SmartPort Configuration panel is needed.
    if (!r.requestHdvMountAndBoot.empty()) {
        const std::string path = r.requestHdvMountAndBoot;
        int bootSlot = 0;
        std::string err;
        std::string notice;
        if (routeMountHdv(path, bootSlot, err, &notice)) {
            noteLibraryRecent(path);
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
        if (m.ok) noteLibraryRecent(r.requestHdvMountOnly);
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
        if (ok) noteLibraryRecent(path);
        tapeStatusMessage = ok
            ? ("Library: Floppy Emu mounted: " + path)
            : ("Library: Floppy Emu mount failed: " + err);
        tapeStatusUntil = lastFrameTime + 4.0;
    }

    // ── Eject actions ─────────────────────────────────────────────────
    // 5.25": eject from whichever plugged Disk II holds the clicked image,
    // matched by path (a header row names its one drive). "One image, one
    // drive" (MediaMount.h, imageMountedElsewhereAt) refuses a second
    // mount of an image, so a match is one drive; the loop takes every
    // match all the same.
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
            std::lock_guard<pom2::StateMutex> lk(controller->stateMutex());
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
    // ── The notch (MediaNotch.h): a right-click names an image FILE
    // (setMediaNotch), the header's lock a DRIVE's disk (setDriveMediaNotch:
    // a diverted mount's copy); the row takes the file's own bit.
    if (!r.toggleNotchPath.empty()) {
        const auto n = r.toggleNotchThroughDrive
            ? storageCoordinator_->setDriveMediaNotch(*controller, r.toggleNotchPath, r.toggleNotchProtect)
            : storageCoordinator_->setMediaNotch(*controller, r.toggleNotchPath, r.toggleNotchProtect);
        if (n.ok) diskLibrary->noteNotch(r.toggleNotchPath, pom2::mediaFileIsReadOnly(r.toggleNotchPath));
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
