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

// StorageCoordinator topology contract.
//
// SlotBus owns every card. The coordinator may return an ephemeral view to a
// caller holding the machine lock, but must never cache it across a re-plug.

#include "SyncGapWrite.h"
#include "CffaCard.h"
#include "Disk35Image.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "LironCard.h"
#include "MediaMount.h"
#include "RewindBuffer.h"
#include "ProDOSHardDiskCard.h"
#include "ProDOSVolume.h"
#include "MediaWritePolicy.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "SlotBus.h"
#include "SmartPort35Unit.h"
#include "SmartPortCard.h"
#include "SmartPortHdvUnit.h"
#include "StorageCoordinator.h"
#include "Woz35Fixture.h"

#include <cassert>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace {

std::string writeImage(const std::string& name, std::size_t bytes,
                       std::uint8_t fill)
{
    const auto path = std::filesystem::temp_directory_path() / name;
    const std::vector<std::uint8_t> contents(bytes, fill);
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(contents.data()),
                 static_cast<std::streamsize>(contents.size()));
    assert(stream.good());
    return path.string();
}

} // namespace

// A host-folder volume must not overwrite the user's hdv_path, through the
// COMMAND path (moved here from storage_rebuild_persist, which no longer
// links the controller — TODO G5-4). The Slot Config media column wrote the
// bay keys itself, with none of the coordinator's guards: ticking
// "Write-back" on a synthesised `[host folder] …` volume replaced `hdv_path`
// with the sentinel, and the next launch tried to mount a path that is not a
// file. The guarded setters refuse to touch the key for exactly this case.
void testHostFolderLeavesHdvPathAlone()
{
    const std::string image =
        (std::filesystem::temp_directory_path() / "pom2_hostfolder_guard.hdv").string();
    {
        std::vector<char> bytes(2 * 512, 0);
        std::ofstream f(image, std::ios::binary);
        f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    EmulationController controller;
    pom2::StorageCoordinator coord;
    pom2::Settings settings;
    settings.setReadOnly(true);
    settings.setString("hdv_path", image);
    settings.setBool("hdv_writeback", false);
    {
        auto state = controller.lockState();
        state.memory().slotBus().plug(
            7, std::make_unique<ProDOSHardDiskCard>(7));
    }
    std::vector<std::uint8_t> bytes(2 * 512, 0);
    assert(coord.mountBlockBytes(controller, settings, 7, std::move(bytes),
                                 "[host folder] /tmp/pom2_host",
                                 "/tmp/pom2_host").ok);
    assert(settings.getString("hdv_path", "") == image &&
           "mounting a host folder leaves hdv_path alone");
    assert(coord.setMediaBayWriteBack(controller, settings, 7, 0, true).ok);
    assert(settings.getString("hdv_path", "") == image &&
           "toggling write-back on a host folder leaves hdv_path alone");
    assert(!settings.getBool("hdv_writeback", false) &&
           "…and leaves hdv_writeback alone too");
    std::error_code ec;
    std::filesystem::remove(image, ec);
    std::puts("  ok: a host-folder volume leaves hdv_path alone (commands)");
}

// `--prodos-folder` on the fresh-install //e: slot 5 holds a SmartPort card
// and no slot is free for an HDV card, so the folder takes an EMPTY unit of
// the SmartPort card as an HDV. It never replaces a disk there, and the
// synthetic label is never saved as that unit's path.
void testHostFolderOnSmartPortBay()
{
    EmulationController controller;
    pom2::StorageCoordinator coord;
    pom2::Settings settings;
    settings.setReadOnly(true);
    pom2::SmartPortCard* card = nullptr;
    {
        auto state = controller.lockState();
        auto made = std::make_unique<pom2::SmartPortCard>(5);
        card = made.get();
        state.memory().slotBus().plug(5, std::move(made));
    }
    std::vector<std::uint8_t> bytes(280 * 512, 0);
    const auto r = coord.mountBlockBytes(controller, settings, 5, bytes,
                                         "[host folder] /tmp/pom2_host_sp",
                                         "/tmp/pom2_host_sp", 1);
    assert(r.ok && "a host folder mounts on an empty SmartPort unit");
    {
        auto state = controller.lockState();
        const auto* unit = card->unit(1);
        assert(unit && unit->isLoaded() &&
               unit->kindKey() == pom2::SmartPortHdvUnit::kKindKey);
        assert(unit->blockCount() == 280);
    }
    assert(settings.getString("smartport_slot5_unit1_path", "").empty() &&
           "the synthetic label is not a path to restore");
    const auto again = coord.mountBlockBytes(controller, settings, 5, bytes,
                                             "[host folder] /tmp/other",
                                             "/tmp/other", 1);
    assert(!again.ok && "a host folder never replaces a disk in the unit");

    // An empty 3.5" unit (the fresh-install //e's slot 5) is only LENT to
    // the folder: the kind the settings keep stays 3.5", so ejecting the
    // folder can no longer save `_type=hdv` over the user's unit, and a
    // failed mount puts the 3.5" unit back instead of wiping the bay.
    const std::string k35(pom2::SmartPort35Unit::kKindKey);
    {
        auto state = controller.lockState();
        card->setBayType(2, k35);
        card->setBayType(3, k35);
    }
    const auto lent = coord.mountBlockBytes(controller, settings, 5, bytes,
                                            "[host folder] /tmp/pom2_lent",
                                            "/tmp/pom2_lent", 2);
    assert(lent.ok);
    {
        auto state = controller.lockState();
        assert(card->unit(2)->kindKey() == pom2::SmartPortHdvUnit::kKindKey);
        assert(card->persistedBayKind(2) == k35 &&
               "the settings keep the lent bay's own 3.5\" kind");
    }
    const auto bad = coord.mountBlockBytes(controller, settings, 5,
                                           std::vector<std::uint8_t>(100, 0),
                                           "[host folder] /tmp/pom2_bad",
                                           "/tmp/pom2_bad", 3);
    assert(!bad.ok && "a 100-byte volume is not mountable");
    {
        auto state = controller.lockState();
        assert(card->unit(3) && card->unit(3)->kindKey() == k35 &&
               "a failed host-folder mount restores the bay's 3.5\" unit");
        card->setBayType(2, k35);    // a user type change ends the loan
        assert(card->persistedBayKind(2) == k35 && !card->unit(2)->isLoaded());
    }
    std::puts("  ok: a host folder mounts on an empty SmartPort unit");
}

// ARCH-006: one rule for every bay kind. A relative path saved from the repo
// root is found again one or two levels down (build/, build/tests/); an
// absolute one is only ever itself.
void testResolvePersistedMediaPath()
{
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "pom2_resolve_persisted";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "build" / "tests");
    { std::ofstream(root / "disk.dsk") << 'x'; }
    const fs::path cwd = fs::current_path();
    fs::current_path(root / "build" / "tests");
    using SC = pom2::StorageCoordinator;
    assert(SC::resolvePersistedMediaPath("disk.dsk") == "../../disk.dsk");
    fs::current_path(root / "build");
    assert(SC::resolvePersistedMediaPath("disk.dsk") == "../disk.dsk");
    fs::current_path(root);
    assert(SC::resolvePersistedMediaPath("disk.dsk") == "disk.dsk");
    assert(SC::resolvePersistedMediaPath("gone.dsk").empty());
    assert(SC::resolvePersistedMediaPath("").empty());
    fs::current_path(root / "build");
    assert(SC::resolvePersistedMediaPath((root / "build" / "x.dsk").string()).empty() &&
           "an absolute path is never searched for elsewhere");
    fs::current_path(cwd);
    fs::remove_all(root, ec);
    std::printf("  ok: persisted media paths resolve one rule for every bay\n");
}

int main()
{
    testResolvePersistedMediaPath();
    testHostFolderLeavesHdvPathAlone();
    testHostFolderOnSmartPortBay();
    // The whole run lives in a sandboxed HOME (and XDG_CONFIG_HOME, which
    // userConfigDir() prefers on Linux): this test drives coordinator
    // commands that persist, and a Settings that is not read-only saves to
    // the REAL per-user state.cfg — which is exactly what happened until
    // 2026-09-08. A sentinel config is written first and compared at the
    // end, so any future non-read-only Settings here fails the test instead
    // of wiping a developer's profile.
    const std::filesystem::path sandboxHome =
        std::filesystem::temp_directory_path() / "pom2_storage_coordinator_home";
    {
        std::error_code ec;
        std::filesystem::remove_all(sandboxHome, ec);
        std::filesystem::create_directories(sandboxHome, ec);
#ifndef _WIN32
        ::setenv("HOME", sandboxHome.string().c_str(), 1);
        ::setenv("XDG_CONFIG_HOME", (sandboxHome / "config").string().c_str(), 1);
#endif
    }
    const std::filesystem::path sentinelCfg = pom2::userConfigDir() / "state.cfg";
    const std::string sentinel =
        "system_profile=iie-pal\nslot_2_card=mockingboard\nmaster_volume=0.8\n"
        "disk_path_slot6=/x/y.dsk\n";
    {
        std::error_code ec;
        std::filesystem::create_directories(sentinelCfg.parent_path(), ec);
        std::ofstream f(sentinelCfg, std::ios::binary | std::ios::trunc);
        f << sentinel;
    }

    EmulationController controller;
    pom2::StorageCoordinator storage;

    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        bus.plug(6, std::make_unique<DiskIICard>(6));
        bus.plug(4, std::make_unique<DiskIICard>(4));
        bus.plug(5, std::make_unique<ProDOSHardDiskCard>(5));
        bus.plug(7, std::make_unique<pom2::CffaCard>(7));
        bus.plug(3, std::make_unique<pom2::SmartPortCard>(3));

        const auto topology = storage.topology(bus);
        assert(topology.diskIICards.size() == 2);
        assert(topology.diskIICards[0]->getSlot() == 4);
        assert(topology.diskIICards[1]->getSlot() == 6);
        assert(topology.primaryDiskII == topology.diskIIAt(4));
        assert(topology.diskIIAt(6) != nullptr);
        assert(topology.primaryHdv != nullptr);
        assert(topology.primaryHdv->getSlot() == 5);
        assert(topology.primaryCffa != nullptr);
        assert(topology.primaryCffa->getSlot() == 7);
        assert(topology.preferredBlock() == topology.primaryCffa);
        assert(topology.primarySmartPort != nullptr);
        assert(topology.primarySmartPort->getSlot() == 3);
    }

    const auto initial = storage.captureInventory(controller);
    assert(initial.diskIISlots == std::vector<int>({4, 6}));
    assert(initial.blockSlots == std::vector<int>({5, 7}));
    assert(initial.smartPortSlots == std::vector<int>({3}));
    assert(initial.primaryDiskIISlot == 4);
    assert(initial.primaryHdvSlot == 5);
    assert(initial.primaryCffaSlot == 7);
    assert(initial.primarySmartPortSlot == 3);

    // Destroy the old primary cards and reuse their slots for different card
    // types. A cached alias would now either report stale data or trip ASan.
    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        (void)bus.unplug(4);
        (void)bus.unplug(5);
        (void)bus.unplug(7);
        bus.plug(4, std::make_unique<pom2::SmartPortCard>(4));
        bus.plug(7, std::make_unique<ProDOSHardDiskCard>(7));
    }

    const auto rebuilt = storage.captureInventory(controller);
    assert(rebuilt.diskIISlots == std::vector<int>({6}));
    assert(rebuilt.blockSlots == std::vector<int>({7}));
    assert(rebuilt.smartPortSlots == std::vector<int>({3, 4}));
    assert(rebuilt.primaryDiskIISlot == 6);
    assert(rebuilt.primaryHdvSlot == 7);
    assert(rebuilt.primaryCffaSlot == -1);
    assert(rebuilt.primarySmartPortSlot == 3);

    std::string flushError;
    {
        auto state = controller.lockState();
        assert(storage.flushAll(state.memory().slotBus(), flushError));
    }
    assert(flushError.empty());

    const std::string diskPath = writeImage(
        "pom2_storage_rebuild.dsk", 35u * 16u * 256u, 0x00);
    const std::string disk2Path = writeImage(
        "pom2_storage_rebuild_drive2.dsk", 35u * 16u * 256u, 0x44);
    // Slot 2's own pair: one image may be mounted in one drive only, so the
    // Disk II added later cannot reuse slot 4's.
    const std::string slot2DiskPath = writeImage(
        "pom2_storage_rebuild_slot2.dsk", 35u * 16u * 256u, 0x55);
    const std::string slot2Disk2Path = writeImage(
        "pom2_storage_rebuild_slot2_drive2.dsk", 35u * 16u * 256u, 0x66);
    const std::string hdvPath = writeImage(
        "pom2_storage_rebuild_hdv.hdv", 8u * 512u, 0x11);
    const std::string cffaPath = writeImage(
        "pom2_storage_rebuild_cffa.hdv", 8u * 512u, 0x22);
    const std::string stalePath = writeImage(
        "pom2_storage_rebuild_stale.hdv", 8u * 512u, 0x33);
    const std::string invalidDiskPath = writeImage(
        "pom2_storage_rebuild_invalid.dsk", 3u, 0x55);
    const std::string invalidBlockPath = writeImage(
        "pom2_storage_rebuild_invalid.hdv", 3u, 0x66);
    const std::string disk35Path = writeImage(
        "pom2_storage_disk35.po", pom2::Disk35Image::kBytesPerImage, 0x77);

    // A rebuild snapshot contains values, never aliases into the old cards.
    // Destroy the complete topology, then prove the copied media state can be
    // applied to replacement cards (including an HDV which moved slots).
    {
        EmulationController mediaController;
        pom2::StorageCoordinator mediaStorage;

        {
            auto state = mediaController.lockState();
            auto& bus = state.memory().slotBus();

            auto disk4 = std::make_unique<DiskIICard>(4);
            disk4->setWriteBackEnabled(true);
            assert(disk4->insertDisk(0, diskPath));
            assert(disk4->insertDisk(1, disk2Path));
            bus.plug(4, std::move(disk4));

            auto disk6 = std::make_unique<DiskIICard>(6);
            disk6->setWriteBackEnabled(true);
            bus.plug(6, std::move(disk6));

            auto hdv5 = std::make_unique<ProDOSHardDiskCard>(5);
            assert(hdv5->loadImage(hdvPath));
            hdv5->setWriteBackEnabled(true);
            bus.plug(5, std::move(hdv5));

            auto cffa7 = std::make_unique<pom2::CffaCard>(7);
            assert(cffa7->loadImage(cffaPath));
            cffa7->setWriteBackEnabled(true);
            bus.plug(7, std::move(cffa7));
        }

        pom2::StorageCoordinator::RebuildSnapshot mediaSnapshot;
        {
            auto state = mediaController.lockState();
            mediaSnapshot = mediaStorage.captureRebuildSnapshot(
                state.memory().slotBus());
        }
        assert(mediaSnapshot.diskII.size() == 2);
        assert(mediaSnapshot.diskII[0].slot == 4);
        assert(mediaSnapshot.diskII[0].drives[0].loaded);
        assert(mediaSnapshot.diskII[0].drives[0].path == diskPath);
        assert(mediaSnapshot.diskII[0].drives[1].loaded);
        assert(mediaSnapshot.diskII[0].drives[1].path == disk2Path);
        assert(mediaSnapshot.diskII[0].writeBackEnabled);
        assert(mediaSnapshot.diskII[1].slot == 6);
        assert(!mediaSnapshot.diskII[1].drives[0].loaded);
        assert(!mediaSnapshot.diskII[1].drives[1].loaded);
        assert(mediaSnapshot.diskII[1].writeBackEnabled);
        assert(mediaSnapshot.primaryHdv.has_value());
        assert(mediaSnapshot.primaryHdv->slot == 5);
        assert(mediaSnapshot.primaryHdv->path == hdvPath);
        assert(mediaSnapshot.cffa.size() == 1);
        assert(mediaSnapshot.cffa[0].slot == 7);
        assert(mediaSnapshot.cffa[0].path == cffaPath);
        assert(mediaSnapshot.cffa[0].writeBackEnabled);

        // Slot-configuration persistence keeps per-slot Disk II/CFFA state,
        // while a session-only HDV must not overwrite the configured image.
        pom2::Settings settings;
        settings.setString("hdv_path", "configured.hdv");
        settings.setBool("hdv_writeback", true);
        mediaStorage.markAutoProvisionedHdv(5);
        mediaStorage.persistRebuildSettings(settings, mediaSnapshot);
        assert(settings.getString("hdv_path") == "configured.hdv");
        assert(settings.getString("disk_path_slot4") == diskPath);
        assert(settings.getString("disk_path_slot4_drive2") == disk2Path);
        assert(settings.getBool("disk_writeback_slot4"));
        assert(settings.getString("disk_path_slot6").empty());
        assert(settings.getBool("disk_writeback_slot6"));
        assert(settings.getString("cffa_slot7_path") == cffaPath);
        assert(settings.getBool("cffa_slot7_writeback"));

        mediaStorage.clearAutoProvisioned();
        mediaStorage.persistRebuildSettings(settings, mediaSnapshot);
        assert(settings.getString("hdv_path") == hdvPath);

        // A process protected by DEFAULT (ctest runs this one so) has every
        // live write-back flag off without the user opting out of anything.
        // Persisting those `false`s wrote the legacy opt-out keys, which the
        // next normal launch migrated into a chmod of every mounted image.
        {
            assert(!pom2::mediaWritableByDefault());
            auto protectedSnap = mediaSnapshot;
            for (auto& d : protectedSnap.diskII) d.writeBackEnabled = false;
            protectedSnap.primaryHdv->writeBackEnabled = false;
            for (auto& c : protectedSnap.cffa) c.writeBackEnabled = false;
            pom2::Settings fresh;
            mediaStorage.persistRebuildSettings(fresh, protectedSnap);
            assert(fresh.getBool("disk_writeback_slot4"));
            assert(fresh.getBool("disk_writeback_slot6"));
            assert(fresh.getBool("hdv_writeback"));
            assert(fresh.getBool("cffa_slot7_writeback"));
        }

        // `--prodos-folder` borrows an HDV drive for a host folder. The
        // rebuild / quit writer cleared hdv_path for it, so the configured
        // image was gone at the next launch; it must leave both keys alone,
        // as the per-mount writer always did.
        {
            auto folderSnap = mediaSnapshot;
            folderSnap.primaryHdv->path = "[host folder] /tmp/pom2_host";
            folderSnap.primaryHdvDrive2 = *folderSnap.primaryHdv;
            pom2::Settings kept;
            kept.setString("hdv_path", "configured.hdv");
            kept.setString("hdv_path_drive2", "configured2.hdv");
            mediaStorage.persistRebuildSettings(kept, folderSnap);
            assert(kept.getString("hdv_path") == "configured.hdv");
            assert(kept.getString("hdv_path_drive2") == "configured2.hdv");
        }

        // Shutdown persistence adds legacy primary aliases to the same
        // per-slot/two-drive values, under the SAME HDV rule as the rebuild:
        // an auto-provisioned card is skipped, so the configured image and
        // opt-in survive the quit. This case used to pin the opposite (the
        // path was cleared), which wiped the configured disk after any
        // one-shot `POM2 image.hdv` boot (TODO G5-8).
        pom2::Settings sessionSettings;
        sessionSettings.setString("hdv_path", "configured.hdv");
        sessionSettings.setString("hdv_path_drive2", "configured2.hdv");
        sessionSettings.setBool("hdv_writeback", false);
        mediaStorage.markAutoProvisionedHdv(5);
        mediaStorage.persistSessionSettings(sessionSettings, mediaSnapshot);
        assert(sessionSettings.getString("hdv_path") == "configured.hdv");
        assert(sessionSettings.getString("hdv_path_drive2") == "configured2.hdv");
        assert(!sessionSettings.getBool("hdv_writeback"));
        // …and NO HDV card at all (the default map, both //c profiles) is not
        // "nothing mounted": the configured path waits for the card.
        {
            auto noHdv = mediaSnapshot;
            noHdv.primaryHdv.reset();
            noHdv.primaryHdvDrive2.reset();
            pom2::Settings quiet;
            quiet.setString("hdv_path", "configured.hdv");
            mediaStorage.clearAutoProvisioned();
            mediaStorage.persistSessionSettings(quiet, noHdv);
            assert(quiet.getString("hdv_path") == "configured.hdv" &&
                   "a quit with no HDV card wiped the configured path");
        }
        mediaStorage.clearAutoProvisioned();
        mediaStorage.persistSessionSettings(sessionSettings, mediaSnapshot);
        assert(sessionSettings.getString("hdv_path") == hdvPath);
        assert(sessionSettings.getBool("hdv_writeback"));
        assert(sessionSettings.getString("disk_path") == diskPath);
        assert(sessionSettings.getBool("disk_writeback"));
        assert(sessionSettings.getString("disk_path_slot4_drive2") ==
               disk2Path);
        assert(sessionSettings.getString("cffa_slot7_path") == cffaPath);

        {
            auto state = mediaController.lockState();
            auto& bus = state.memory().slotBus();
            bus.clear();
            bus.plug(4, std::make_unique<DiskIICard>(4));
            bus.plug(6, std::make_unique<DiskIICard>(6));
            bus.plug(3, std::make_unique<ProDOSHardDiskCard>(3));
            bus.plug(7, std::make_unique<pom2::CffaCard>(7));

            // Simulate the settings phase resurrecting an image which was
            // ejected during the live session. The following live snapshot
            // overlay must make the old card's empty drive authoritative.
            auto* staleDisk6 =
                dynamic_cast<DiskIICard*>(bus.peripheral(6));
            assert(staleDisk6 && staleDisk6->insertDisk(diskPath));

            mediaStorage.restoreRebuildSnapshot(bus, mediaSnapshot);

            auto* rebuiltDisk4 = dynamic_cast<DiskIICard*>(bus.peripheral(4));
            auto* rebuiltDisk6 = dynamic_cast<DiskIICard*>(bus.peripheral(6));
            auto* rebuiltHdv =
                dynamic_cast<ProDOSHardDiskCard*>(bus.peripheral(3));
            auto* rebuiltCffa =
                dynamic_cast<pom2::CffaCard*>(bus.peripheral(7));
            assert(rebuiltDisk4 && rebuiltDisk4->isDiskLoaded());
            assert(rebuiltDisk4->getDiskPath() == diskPath);
            assert(rebuiltDisk4->isDiskLoaded(1));
            assert(rebuiltDisk4->getDiskPath(1) == disk2Path);
            assert(rebuiltDisk4->isWriteBackEnabled());
            assert(rebuiltDisk6 && !rebuiltDisk6->isDiskLoaded());
            assert(rebuiltDisk6->isWriteBackEnabled());
            assert(rebuiltHdv && rebuiltHdv->isImageLoaded());
            assert(rebuiltHdv->getImagePath() == hdvPath);
            assert(rebuiltCffa && rebuiltCffa->isImageLoaded());
            assert(rebuiltCffa->getImagePath() == cffaPath);
            assert(rebuiltCffa->isWriteBackEnabled());

            // Empty live block-card state is authoritative too. This prevents
            // settings saved before an in-session eject from resurrecting an
            // HDV/CFFA during a profile switch.
            auto emptyBlocks = mediaSnapshot;
            emptyBlocks.primaryHdv->loaded = false;
            emptyBlocks.primaryHdv->path.clear();
            emptyBlocks.primaryHdv->writeBackEnabled = false;
            emptyBlocks.cffa[0].loaded = false;
            emptyBlocks.cffa[0].path.clear();
            emptyBlocks.cffa[0].writeBackEnabled = false;
            mediaStorage.restoreRebuildSnapshot(bus, emptyBlocks);
            assert(!rebuiltHdv->isImageLoaded());
            assert(!rebuiltHdv->isWriteBackEnabled());
            assert(!rebuiltCffa->isImageLoaded());
            assert(!rebuiltCffa->isWriteBackEnabled());
            mediaStorage.restoreRebuildSnapshot(bus, mediaSnapshot);
            assert(rebuiltHdv->getImagePath() == hdvPath);
            assert(rebuiltCffa->getImagePath() == cffaPath);

            // Eager drive-2 persistence must clear only drive 2; the old
            // implementation accidentally cleared drive 1's key here.
            assert(rebuiltDisk4->ejectDisk(1));
            assert(mediaStorage.persistDiskIIDrive(
                settings, bus, 4, 1));
            assert(settings.getString("disk_path_slot4") == diskPath);
            assert(settings.getString("disk_path_slot4_drive2").empty());
            mediaStorage.persistRebuildSettings(settings, mediaSnapshot);

            // Settings restoration is one coordinator operation performed
            // only after every replacement card exists.
            assert(rebuiltDisk4->ejectDisk());
            rebuiltDisk4->setWriteBackEnabled(false);
            assert(rebuiltHdv->loadImage(stalePath));
            assert(rebuiltCffa->loadImage(stalePath));
            rebuiltCffa->setWriteBackEnabled(false);
            const auto restored =
                mediaStorage.restoreMediaFromSettings(bus, settings);
            assert(restored.ok());
            assert(rebuiltDisk4->isDiskLoaded());
            assert(rebuiltDisk4->getDiskPath() == diskPath);
            assert(rebuiltDisk4->isDiskLoaded(1));
            assert(rebuiltDisk4->getDiskPath(1) == disk2Path);
            assert(rebuiltDisk4->isWriteBackEnabled());
            assert(rebuiltHdv->getImagePath() == hdvPath);
            assert(rebuiltHdv->isWriteBackEnabled());
            assert(rebuiltCffa->getImagePath() == cffaPath);
            assert(rebuiltCffa->isWriteBackEnabled());

            // A newly-added Disk II did not exist in the live snapshot. It
            // must still honour an older persisted image for its new slot.
            settings.setString("disk_path_slot2", slot2DiskPath);
            settings.setString("disk_path_slot2_drive2", slot2Disk2Path);
            settings.setBool("disk_writeback_slot2", true);
            bus.plug(2, std::make_unique<DiskIICard>(2));
            assert(mediaStorage.restoreMediaFromSettings(bus, settings).ok());
            auto* newDisk2 = dynamic_cast<DiskIICard*>(bus.peripheral(2));
            assert(newDisk2 && newDisk2->isDiskLoaded());
            assert(newDisk2->getDiskPath() == slot2DiskPath);
            assert(newDisk2->isDiskLoaded(1));
            assert(newDisk2->getDiskPath(1) == slot2Disk2Path);
            assert(newDisk2->isWriteBackEnabled());

            // One image, one drive — at restore too (bug hunt 2026-09-16).
            // Settings naming slot 4's drive-1 image for slot 2's drive 2
            // (a hand edit, or a build without the rule) must not mount a
            // second copy: slot order decides, slot 2 comes first, so slot 2
            // keeps it, slot 4's drive 1 is left empty, and the user is told.
            settings.setString("disk_path_slot2_drive2", diskPath);
            {
                const auto dup = mediaStorage.restoreMediaFromSettings(bus, settings);
                assert(!dup.ok() && "a duplicate mount was restored silently");
                bool told = false;
                for (const auto& w : dup.warnings)
                    if (w.find("one image, one drive") != std::string::npos) told = true;
                assert(told && "the duplicate was dropped without saying why");
                int holders = 0;
                for (int sl : { 2, 4 }) {
                    auto* d = dynamic_cast<DiskIICard*>(bus.peripheral(sl));
                    for (int dr = 0; dr < DiskIICard::kDriveCount; ++dr)
                        if (d && d->isDiskLoaded(dr) &&
                            std::filesystem::equivalent(d->getDiskPath(dr), diskPath))
                            ++holders;
                }
                assert(holders == 1 && "the same image is mounted in two drives");
                assert(newDisk2->getDiskPath(1) == diskPath);
                assert(!rebuiltDisk4->isDiskLoaded(0));
            }
            settings.setString("disk_path_slot2_drive2", slot2Disk2Path);

            // A rejected image is diagnostic, not transactional: continue
            // restoring every other card and report each concrete target.
            settings.setString("disk_path_slot2", invalidDiskPath);
            settings.setString("hdv_path", invalidBlockPath);
            settings.setString("cffa_slot7_path", invalidBlockPath);
            const auto rejected =
                mediaStorage.restoreMediaFromSettings(bus, settings);
            assert(!rejected.ok());
            const auto hasWarning = [&](const std::string& prefix) {
                for (const auto& warning : rejected.warnings) {
                    if (warning.rfind(prefix, 0) == 0) return true;
                }
                return false;
            };
            assert(hasWarning("Disk II slot 2 drive 1:"));
            assert(hasWarning("HDV slot 3:"));
            assert(hasWarning("CFFA slot 7:"));
        }

        // Immediate frontend commands are addressed by slot/drive or
        // slot/bay. They own locking, mutation and persistence routing, so a
        // caller never needs to retain a concrete card alias. Read-only keeps
        // this deterministic test from touching the user's state.cfg.
        pom2::Settings commandSettings;
        commandSettings.setReadOnly(true);

        auto command = mediaStorage.mountDiskII(
            mediaController, commandSettings, 4, 1, disk2Path, true);
        assert(command.ok);
        assert(commandSettings.getString("disk_path_slot4_drive2") ==
               disk2Path);
        command = mediaStorage.setDiskIIWriteBack(
            mediaController, commandSettings, 4, true);
        assert(command.ok);
        assert(commandSettings.getBool("disk_writeback_slot4"));
        // Ejecting drive 2 clears drive 2's key AND LEAVES DRIVE 1's ALONE.
        // The second half is the regression that matters: every hand-rolled
        // eject in the frontend built `disk_path_slot<N>` for both drives, so
        // ejecting drive 2 cleared the path of the disk still sitting in
        // drive 1 while leaving `_drive2` set — after a crash or a kill (a
        // clean quit rewrites both keys from live state and hides it), drive 1
        // came back empty and the disk the user had just ejected came back
        // mounted. Those call sites now delegate here; this asserts the
        // contract they depend on.
        command = mediaStorage.mountDiskII(
            mediaController, commandSettings, 4, 0, diskPath, true);
        assert(command.ok);
        assert(commandSettings.getString("disk_path_slot4") == diskPath);
        command = mediaStorage.ejectDiskII(
            mediaController, commandSettings, 4, 1);
        assert(command.ok);
        assert(commandSettings.getString("disk_path_slot4_drive2").empty());
        assert(commandSettings.getString("disk_path_slot4") == diskPath);
        command = mediaStorage.ejectDiskII(
            mediaController, commandSettings, 4, 0);
        assert(command.ok);
        assert(commandSettings.getString("disk_path_slot4").empty());
        command = mediaStorage.mountDiskII(
            mediaController, commandSettings, 1, 0, diskPath);
        assert(!command.ok);
        assert(!command.error.empty());

        // ── STORAGE-006: re-read a disk in the other sector order ───────
        // Each file sector holds its own index, so the two orders lay a
        // track down differently; going back must restore the first layout.
        {
            const auto orderPath = std::filesystem::temp_directory_path() / "pom2_sector_order.dsk";
            {
                std::vector<std::uint8_t> img(35u * 16u * 256u);
                for (std::size_t i = 0; i < img.size(); ++i)
                    img[i] = static_cast<std::uint8_t>((i / 256u) % 16u);
                std::ofstream f(orderPath, std::ios::binary | std::ios::trunc);
                f.write(reinterpret_cast<const char*>(img.data()), std::streamsize(img.size()));
            }
            command = mediaStorage.mountDiskII(
                mediaController, commandSettings, 4, 0, orderPath.string());
            assert(command.ok);
            DiskIICard* card = nullptr;
            auto trackNibbles = [&] {
                auto st = mediaController.lockState();
                card = dynamic_cast<DiskIICard*>(st.memory().slotBus().peripheral(4));
                std::vector<std::uint8_t> t;
                for (int n = 0; n < 6656; ++n) t.push_back(card->driveImage(0).nibbleAt(1, n));
                return t;
            };
            auto order = [&] {
                auto st = mediaController.lockState();
                return card->driveImage(0).getSectorOrder();
            };
            const auto dosTrack = trackNibbles();
            assert(order() == DiskImage::SectorOrder::Dos33);
            std::string err;
            assert(pom2::remountDiskIIWithOrder(mediaController, *card, 0, true, err));
            assert(order() == DiskImage::SectorOrder::ProDOS);
            assert(trackNibbles() != dosTrack && "the ProDOS order lays the track out differently");
            assert(pom2::remountDiskIIWithOrder(mediaController, *card, 0, false, err));
            assert(order() == DiskImage::SectorOrder::Dos33);
            assert(trackNibbles() == dosTrack && "back to DOS order: the first layout");
            command = mediaStorage.ejectDiskII(mediaController, commandSettings, 4, 0);
            assert(command.ok);
            std::error_code ec;
            std::filesystem::remove(orderPath, ec);
        }

        // ── Two-phase Disk II eject (bug hunt 2026-09-06 #13) ───────────
        // `ejectDisk` re-encodes the dirty tracks, rewrites the image and
        // fsyncs twice; doing that under `stateMutex` froze the CPU worker
        // and the window together. The split mirrors `prepareDisk` +
        // `installDisk` on the mount side: phase 1 lifts the medium out
        // (a move, no syscall), phase 2 writes it with the lock released,
        // phase 3 puts it back when the write failed.
        {
            // A DiskImage is ~242 KB: heap it, never a stack local (macOS
            // gives a thread 512 KB — see DiskIICard::prepareDisk).
            const auto stageDirty = [&](int track, int nibble) {
                auto staged = std::make_unique<DiskImage>();
                std::string err;
                assert(DiskIICard::prepareDisk(diskPath, true, *staged, err));
                // In a sync gap at or after `nibble` (SyncGapWrite.h): a bit
                // flipped inside a field made the track unsaveable.
                assert(pom2test::writeInSyncGap(*staged, track, nibble) >= 0);
                assert(staged->hasUnsavedChanges());
                return staged;
            };

            std::shared_ptr<DiskImage> pending;
            {
                auto state = mediaController.lockState();
                auto* card = dynamic_cast<DiskIICard*>(
                    state.memory().slotBus().peripheral(4));
                assert(card);
                card->setWriteBackEnabled(true);
                assert(card->installDisk(0, std::move(*stageDirty(6, 80))));
                assert(card->hasUnsavedChanges(0));

                pending = card->takeEjectWriteBack(0);
                assert(pending && "phase 1 hands out the dirty medium");
                assert(!card->isDiskLoaded(0) &&
                       "phase 1 empties the bay with no file I/O");
            }
            std::string error;
            assert(DiskIICard::commitEjectWriteBack(*pending, error));
            assert(error.empty());
            pending.reset();   // committed: the drive's reservation ends

            // Phase 3: a failed commit re-mounts the medium so the writes
            // are not lost — what the inline path did by never ejecting.
            {
                auto state = mediaController.lockState();
                auto* card = dynamic_cast<DiskIICard*>(
                    state.memory().slotBus().peripheral(4));
                assert(card);
                assert(card->installDisk(0, std::move(*stageDirty(7, 90))));
                std::shared_ptr<DiskImage> doomed = card->takeEjectWriteBack(0);
                assert(doomed);
                assert(!card->isDiskLoaded(0));
                auto intruder = stageDirty(8, 20);   // before the removal
                // A directory in the source's place is the deterministic,
                // portable save failure: no rename replaces it. (A file
                // merely removed is written again whole since 2026-12-17; a
                // truncated one, no longer what the mount read, is an
                // external change, which SUCCEEDS into a sibling:
                // MediaAutosave.h, pinned by media_external_change.)
                std::error_code ec;
                std::filesystem::remove(diskPath, ec);
                assert(!ec);
                std::filesystem::create_directory(diskPath, ec);
                assert(!ec);
                std::string err2;
                assert(!DiskIICard::commitEjectWriteBack(*doomed, err2));
                assert(!err2.empty());
                // While the outgoing payload lives, the drive is reserved: a
                // disk mounted meanwhile (the AI server inserts from its own
                // thread) would make the restore below refuse, and the
                // caller would then destroy the only copy of the writes.
                {
                    assert(!card->installDisk(0, std::move(*intruder)) &&
                           "an eject still being saved reserves its drive");
                    assert(!card->isDiskLoaded(0));
                }
                assert(card->restoreEjected(0, std::move(doomed)));
                assert(card->isDiskLoaded(0) &&
                       "a failed commit puts the medium back for a retry");
                assert(card->hasUnsavedChanges(0));
            }
            // Put the image back so the rest of the suite still has it.
            {
                std::error_code ec;
                std::filesystem::remove(diskPath, ec);   // the directory
            }
            (void)writeImage("pom2_storage_rebuild.dsk", 35u * 16u * 256u,
                             0x00);
            command = mediaStorage.ejectDiskII(
                mediaController, commandSettings, 4, 0);
            assert(command.ok);
        }

        command = mediaStorage.mountMediaBay(
            mediaController, commandSettings, 3, 0, hdvPath);
        assert(command.ok);
        assert(commandSettings.getString("hdv_path") == hdvPath);
        command = mediaStorage.setMediaBayWriteBack(
            mediaController, commandSettings, 3, 0, true);
        assert(command.ok);
        assert(commandSettings.getBool("hdv_writeback"));

        // ── The ProDOS HD card's drive 2 (2026-09-11) ─────────────────
        // Its own `_drive2` keys, written with the mount and cleared with
        // the eject, never touching drive 1's `hdv_path`; and a slot rebuild
        // brings it back through the rebuild snapshot.
        {
            const std::string hdv2Path =
                writeImage("pom2_storage_hdv_drive2.hdv", 8u * 512u, 0x00);
            command = mediaStorage.mountMediaBay(
                mediaController, commandSettings, 3, 1, hdv2Path);
            assert(command.ok);
            assert(commandSettings.getString("hdv_path_drive2") == hdv2Path);
            assert(commandSettings.getString("hdv_path") == hdvPath &&
                   "drive 2's mount must not rewrite drive 1's key");
            {
                auto state = mediaController.lockState();
                auto& bus = state.memory().slotBus();
                const auto snap = mediaStorage.captureRebuildSnapshot(bus);
                assert(snap.primaryHdvDrive2 && snap.primaryHdvDrive2->loaded);
                (void)bus.unplug(3);
                bus.plug(3, std::make_unique<ProDOSHardDiskCard>(3));
                mediaStorage.restoreRebuildSnapshot(bus, snap);
                auto* card = dynamic_cast<ProDOSHardDiskCard*>(bus.peripheral(3));
                assert(card);
                assert(card->bayInfo(0).loaded && card->bayInfo(0).path == hdvPath);
                assert(card->bayInfo(1).loaded && card->bayInfo(1).path == hdv2Path &&
                       "drive 2 came back across a slot rebuild");
            }
            command = mediaStorage.ejectMediaBay(
                mediaController, commandSettings, 3, 1);
            assert(command.ok);
            assert(commandSettings.getString("hdv_path_drive2").empty());
            assert(commandSettings.getString("hdv_path") == hdvPath);
            {
                auto state = mediaController.lockState();
                auto* card = dynamic_cast<ProDOSHardDiskCard*>(
                    state.memory().slotBus().peripheral(3));
                assert(card && card->isImageLoaded() && !card->bayInfo(1).loaded);
                // The rebuild above made a fresh card: put drive 1's opt-in
                // back the way this suite set it.
                card->setWriteBackEnabled(true);
            }
        }

        command = mediaStorage.mountMediaBay(
            mediaController, commandSettings, 7, 0, cffaPath);
        assert(command.ok);
        assert(commandSettings.getString("cffa_slot7_path") == cffaPath);
        command = mediaStorage.setMediaBayWriteBack(
            mediaController, commandSettings, 7, 0, true);
        assert(command.ok);
        assert(commandSettings.getBool("cffa_slot7_writeback"));

        // Auto-provisioned and synthetic HDV media are deliberately
        // session-only: mounting either must preserve the configured path.
        commandSettings.setString("hdv_path", "configured-command.hdv");
        mediaStorage.markAutoProvisionedHdv(3);
        command = mediaStorage.mountMediaBay(
            mediaController, commandSettings, 3, 0, hdvPath);
        assert(command.ok);
        assert(commandSettings.getString("hdv_path") ==
               "configured-command.hdv");
        mediaStorage.clearAutoProvisioned();
        std::vector<std::uint8_t> syntheticBytes(2u * 512u, 0);
        command = mediaStorage.mountBlockBytes(
            mediaController, commandSettings, 3, std::move(syntheticBytes),
            "[host folder] deterministic", "deterministic");
        assert(command.ok);
        assert(commandSettings.getString("hdv_path") ==
               "configured-command.hdv");

        // Generic SmartPort bay commands share the same persistence seam.
        {
            auto state = mediaController.lockState();
            state.memory().slotBus().plug(
                5, std::make_unique<pom2::SmartPortCard>(5));
        }
        command = mediaStorage.setMediaBayType(
            mediaController, commandSettings, 5, 0, "hdv");
        assert(command.ok);
        assert(commandSettings.getString("smartport_slot5_unit0_type") ==
               "hdv");

        // ── A type change must not destroy a dirty unit ────────────────
        // `setBayType` drops the unit's unique_ptr, and the destructor
        // flushes with `(void)backing_.saveDirty()` — result DISCARDED. So a
        // write-back that could not be written took the guest's only copy
        // with it, and the command still reported success (bug hunt 4 #3).
        // Forced here by making the image's PARENT DIRECTORY read-only: the
        // write-back rewrites a sibling temp file and renames it over the
        // target, which needs a writable directory.
        {
            const auto dirtyDir = std::filesystem::temp_directory_path() /
                                  "pom2_storage_baytype";
            {
                std::error_code ec;
                std::filesystem::permissions(
                    dirtyDir, std::filesystem::perms::owner_all,
                    std::filesystem::perm_options::replace, ec);   // last run
                ec.clear();
                std::filesystem::remove_all(dirtyDir, ec);
                ec.clear();
                std::filesystem::create_directories(dirtyDir, ec);
            }
            const std::string dirtyPath =
                writeImage("pom2_storage_baytype/unit.hdv", 8u * 512u, 0x00);
            command = mediaStorage.mountMediaBay(
                mediaController, commandSettings, 5, 0, dirtyPath);
            assert(command.ok);
            command = mediaStorage.setMediaBayWriteBack(
                mediaController, commandSettings, 5, 0, true);
            assert(command.ok);

            // The guest writes a block.
            {
                auto state = mediaController.lockState();
                auto* card = dynamic_cast<pom2::SmartPortCard*>(
                    state.memory().slotBus().peripheral(5));
                assert(card && card->unit(0));
                const std::vector<std::uint8_t> block(512u, 0xA7);
                assert(card->unit(0)->writeBlock(2, block.data()));
                assert(card->unit(0)->hasUnsavedChanges());
            }

            std::error_code permEc;
            std::filesystem::permissions(
                dirtyDir,
                std::filesystem::perms::owner_read |
                    std::filesystem::perms::owner_exec,
                std::filesystem::perm_options::replace, permEc);
            const bool parentIsReadOnly = !permEc;

            if (parentIsReadOnly) {
                command = mediaStorage.setMediaBayType(
                    mediaController, commandSettings, 5, 0, "35");
                if (command.ok) {
                    std::cout << "FAIL: a type change over a dirty unit whose "
                                 "write-back cannot be written reported "
                                 "success — the medium was destroyed with the "
                                 "guest's only copy in it\n";
                    return 1;
                }
                // The medium is still there, still dirty, still an HDV: the
                // user can fix the permission problem and retry.
                auto state = mediaController.lockState();
                auto* card = dynamic_cast<pom2::SmartPortCard*>(
                    state.memory().slotBus().peripheral(5));
                if (!card || !card->unit(0) ||
                    card->unit(0)->kindKey() != "hdv" ||
                    !card->unit(0)->hasUnsavedChanges()) {
                    std::cout << "FAIL: the refused type change did not leave "
                                 "the dirty medium mounted for a retry\n";
                    return 1;
                }
            }

            std::error_code restoreEc;
            std::filesystem::permissions(
                dirtyDir, std::filesystem::perms::owner_all,
                std::filesystem::perm_options::replace, restoreEc);
            // With the directory writable again the same command succeeds,
            // and the guest's block reached the file.
            command = mediaStorage.setMediaBayType(
                mediaController, commandSettings, 5, 0, "35");
            assert(command.ok);
            {
                std::ifstream check(dirtyPath, std::ios::binary);
                check.seekg(2 * 512);
                char byte = 0;
                check.read(&byte, 1);
                assert(static_cast<unsigned char>(byte) == 0xA7);
            }
            std::error_code cleanupEc;
            std::filesystem::remove_all(dirtyDir, cleanupEc);
            // Put slot 5 unit 0 back the way the rest of the file expects.
            command = mediaStorage.setMediaBayType(
                mediaController, commandSettings, 5, 0, "hdv");
            assert(command.ok);
        }
        command = mediaStorage.mountMediaBay(
            mediaController, commandSettings, 5, 0, stalePath);
        assert(command.ok);
        assert(commandSettings.getString("smartport_slot5_unit0_path") ==
               stalePath);

        // Eject-all visits both Disk II drives and every block/SmartPort
        // image. One command saves the cleared settings after releasing the
        // machine lock.
        // A card with bays but no keyspace of its own — the Liron — goes
        // through the generic media_slotN_bayK_* keys, so what the user
        // mounted is back on the next launch (bug hunt 3 left this open).
        {
            // In its OWN directory: one of the cases below makes the parent
            // read-only to force a save failure, which must not touch the
            // other fixtures sharing the temp directory.
            const auto lironDir =
                std::filesystem::temp_directory_path() / "pom2_storage_liron";
            {
                std::error_code ec;
                std::filesystem::permissions(
                    lironDir, std::filesystem::perms::owner_all,
                    std::filesystem::perm_options::replace, ec);   // last run
                ec.clear();
                std::filesystem::create_directories(lironDir, ec);
            }
            std::error_code lironDirEc;
            const bool lironDirWritable =
                std::filesystem::is_directory(lironDir, lironDirEc);
            const std::string lironPath =
                writeImage("pom2_storage_liron/pom2_storage_liron.po",
                           1600u * 512u, 0x00);
            bool lironPresent = false;
            {
                auto state = mediaController.lockState();
                auto& bus = state.memory().slotBus();
                (void)bus.unplug(1);
                auto liron = std::make_unique<pom2::LironCard>(1);
                lironPresent = liron->romLoaded();
                if (lironPresent) bus.plug(1, std::move(liron));
            }
            if (lironPresent) {
                command = mediaStorage.mountMediaBay(
                    mediaController, commandSettings, 1, 0, lironPath);
                assert(command.ok);
                assert(commandSettings.getString("media_slot1_bay0_path") ==
                       lironPath);
                command = mediaStorage.setMediaBayWriteBack(
                    mediaController, commandSettings, 1, 0, true);
                assert(command.ok);
                assert(commandSettings.getBool("media_slot1_bay0_writeback"));
                command = mediaStorage.ejectMediaBay(
                    mediaController, commandSettings, 1, 0);
                assert(command.ok);
                assert(commandSettings.getString("media_slot1_bay0_path").empty());

                commandSettings.setString("media_slot1_bay0_path", lironPath);
                {
                    auto state = mediaController.lockState();
                    auto& bus = state.memory().slotBus();
                    // `hdv_path` in commandSettings names a file that does
                    // not exist ("configured-command.hdv"); since bug hunt
                    // #15 every card kind says so instead of skipping the
                    // mount silently, so the only warnings allowed here are
                    // those.
                    const auto restored = mediaStorage.restoreMediaFromSettings(
                        bus, commandSettings);
                    for (const auto& w : restored.warnings)
                        assert(w.find("persisted path not found") != std::string::npos);
                    auto* card = dynamic_cast<pom2::LironCard*>(bus.peripheral(1));
                    assert(card);
                    const auto info = card->bayInfo(0);
                    assert(info.loaded && "the Liron's bay came back from settings");
                    assert(info.path == lironPath);
                    assert(info.writeBackEnabled);
                    assert(card->ejectBay(0));
                    (void)bus.unplug(1);
                }
                commandSettings.setString("media_slot1_bay0_path", "");

                // ── The chain length (2026-09-11) ───────────────────────
                // A Liron carries 2, 4, 6 or 8 units. The count persists in
                // the generic keyspace, is restored BEFORE the bays (it
                // decides how many there are), and is never shrunk over a
                // loaded bay — that would hide a medium the guest cannot
                // reach and the panels no longer list.
                {
                    {
                        auto state = mediaController.lockState();
                        state.memory().slotBus().plug(
                            1, std::make_unique<pom2::LironCard>(1));
                    }
                    {
                        auto state = mediaController.lockState();
                        auto* card = dynamic_cast<pom2::LironCard*>(
                            state.memory().slotBus().peripheral(1));
                        assert(card && card->bayCount() == pom2::LironCard::kMaxUnits &&
                               "a fresh Liron carries the whole chain");
                    }
                    command = mediaStorage.setMediaBayCount(
                        mediaController, commandSettings, 1, 5);
                    assert(!command.ok && "5 is not one of the card's choices");
                    command = mediaStorage.setMediaBayCount(
                        mediaController, commandSettings, 1, 2);
                    assert(command.ok);
                    assert(commandSettings.getInt("media_slot1_bays") == 2);
                    command = mediaStorage.mountMediaBay(
                        mediaController, commandSettings, 1, 7, lironPath);
                    assert(!command.ok && "bay 7 does not exist on a two-unit chain");
                    command = mediaStorage.setMediaBayCount(
                        mediaController, commandSettings, 1, 8);
                    assert(command.ok);
                    assert(commandSettings.getInt("media_slot1_bays") == 8);
                    command = mediaStorage.mountMediaBay(
                        mediaController, commandSettings, 1, 7, lironPath);
                    assert(command.ok && "bay 7 exists on an eight-unit chain");
                    assert(commandSettings.getString("media_slot1_bay7_path") ==
                           lironPath);
                    command = mediaStorage.setMediaBayCount(
                        mediaController, commandSettings, 1, 2);
                    assert(!command.ok && "no shrink over a loaded bay");
                    assert(command.error.find("bay 7") != std::string::npos && "named as the panel names it");
                    assert(commandSettings.getInt("media_slot1_bays") == 8);
                    {
                        auto state = mediaController.lockState();
                        auto& bus = state.memory().slotBus();
                        (void)bus.unplug(1);
                        bus.plug(1, std::make_unique<pom2::LironCard>(1));
                        const auto restored = mediaStorage.restoreMediaFromSettings(
                            bus, commandSettings);
                        for (const auto& w : restored.warnings)
                            assert(w.find("persisted path not found") != std::string::npos);
                        auto* card = dynamic_cast<pom2::LironCard*>(bus.peripheral(1));
                        assert(card);
                        assert(card->bayCount() == 8 &&
                               "the chain length came back from settings");
                        const auto info = card->bayInfo(7);
                        assert(info.loaded && info.path == lironPath &&
                               "unit 7's medium came back behind it");
                    }
                    command = mediaStorage.ejectMediaBay(
                        mediaController, commandSettings, 1, 7);
                    assert(command.ok);
                    assert(commandSettings.getString("media_slot1_bay7_path").empty());
                    command = mediaStorage.setMediaBayCount(
                        mediaController, commandSettings, 1, 2);
                    assert(command.ok);
                    assert(commandSettings.getInt("media_slot1_bays") == 2);
                    {
                        auto state = mediaController.lockState();
                        auto& bus = state.memory().slotBus();
                        auto* card = dynamic_cast<pom2::LironCard*>(bus.peripheral(1));
                        assert(card && card->bayCount() == 2);
                        (void)bus.unplug(1);
                    }
                }

                // ── flushAll reaches a generic media bay (bug hunt #1) ──
                // `flushAll` walked Disk II / block / SmartPort cards only,
                // so the Liron — a MountableMediaCard outside all three —
                // was flushed by nothing: quit and profile switch destroyed
                // the card with the session's writes still in RAM, and the
                // remount read the untouched file back.
                {
                    {   // the persistence case above unplugged it
                        auto state = mediaController.lockState();
                        state.memory().slotBus().plug(
                            1, std::make_unique<pom2::LironCard>(1));
                    }
                    command = mediaStorage.mountMediaBay(
                        mediaController, commandSettings, 1, 0, lironPath);
                    assert(command.ok);
                    command = mediaStorage.setMediaBayWriteBack(
                        mediaController, commandSettings, 1, 0, true);
                    assert(command.ok);

                    std::vector<std::uint8_t> block(512, 0xC7);
                    {
                        auto state = mediaController.lockState();
                        auto& bus = state.memory().slotBus();
                        auto* card =
                            dynamic_cast<pom2::LironCard*>(bus.peripheral(1));
                        assert(card);
                        auto* image = card->drive(0).image();
                        assert(image && image->isLoaded());
                        assert(image->writeBlock(11, block.data()));
                        assert(card->bayInfo(0).hasUnsavedChanges);

                        std::string flushErr;
                        assert(mediaStorage.flushAll(bus, flushErr));
                        assert(flushErr.empty());
                        assert(!card->bayInfo(0).hasUnsavedChanges);
                    }
                    std::ifstream reread(lironPath, std::ios::binary);
                    reread.seekg(11 * 512);
                    std::vector<char> got(512, 0);
                    reread.read(got.data(), 512);
                    assert(std::memcmp(got.data(), block.data(), 512) == 0 &&
                           "flushAll must reach every mountable media bay");
                }

                // ── …and it does it OFF the lock (bug hunt #2 R4) ───────
                // `flushBay` writes 800 KB plus two fsyncs inline, and
                // `flushAll` is called under `stateMutex` by every quit,
                // profile switch and Slot Config Apply — the machine and the
                // window froze behind it. The two-phase form captures under
                // the lock and commits outside: nothing may reach the file
                // until `commitDeferredFlushes` runs.
                {
                    std::vector<std::uint8_t> block(512, 0x5A);
                    std::vector<pom2::StorageCoordinator::DeferredFlush>
                        deferred;
                    {
                        auto state = mediaController.lockState();
                        auto& bus = state.memory().slotBus();
                        auto* card =
                            dynamic_cast<pom2::LironCard*>(bus.peripheral(1));
                        assert(card);
                        auto* image = card->drive(0).image();
                        assert(image && image->isLoaded());
                        assert(image->writeBlock(13, block.data()));
                        assert(card->bayInfo(0).hasUnsavedChanges);

                        std::string flushErr;
                        assert(mediaStorage.flushAll(bus, flushErr, &deferred));
                        assert(flushErr.empty());
                        assert(deferred.size() == 1 &&
                               "the 3.5\" bay is captured, not written");
                        assert(deferred[0].payload.valid);
                        assert(deferred[0].payload.bytes.size() ==
                               pom2::Disk35Image::kBytesPerImage);
                        assert(!card->bayInfo(0).hasUnsavedChanges &&
                               "phase 1 retires the dirty flag with the "
                               "capture");
                    }
                    {   // nothing on disk yet
                        std::ifstream probe(lironPath, std::ios::binary);
                        probe.seekg(13 * 512);
                        std::vector<char> got(512, 0);
                        probe.read(got.data(), 512);
                        assert(std::memcmp(got.data(), block.data(), 512) != 0
                               && "phase 1 must not touch the file");
                    }
                    std::string commitErr;
                    assert(mediaStorage.commitDeferredFlushes(
                        mediaController, deferred, commitErr));
                    assert(commitErr.empty());
                    assert(deferred.empty());
                    std::ifstream reread(lironPath, std::ios::binary);
                    reread.seekg(13 * 512);
                    std::vector<char> got(512, 0);
                    reread.read(got.data(), 512);
                    assert(std::memcmp(got.data(), block.data(), 512) == 0 &&
                           "phase 2 writes what phase 1 captured");
                }

                // ── a failed save must refuse the eject (bug hunt #2) ────
                // `LironCard::ejectBay` discarded saveDirty()'s return and
                // ejected anyway; `Disk35Image::eject()` then dropped the
                // ONLY copy of everything written since the mount, with a
                // success return.
                //
                // The sabotage is a read-only PARENT directory: the temp
                // sibling cannot be created there, whatever name the writer
                // picks. It used to plant a directory at the fixed
                // `<image>.pom2tmp`, which stopped being the name once temp
                // siblings became unique per process (AtomicFileReplace.h).
                // Skipped when the process can write through it anyway (root
                // in a container), where nothing would fail.
                if (lironDirWritable) {
                    std::error_code ec;
                    std::filesystem::permissions(
                        lironDir,
                        std::filesystem::perms::owner_read |
                            std::filesystem::perms::owner_exec,
                        std::filesystem::perm_options::replace, ec);
                    assert(!ec);
                    const bool stillWritable = [&] {
                        const auto probe = lironDir / "pom2_probe.tmp";
                        std::ofstream f(probe);
                        const bool ok = f.good();
                        f.close();
                        std::error_code rm;
                        std::filesystem::remove(probe, rm);
                        return ok;
                    }();

                    std::vector<std::uint8_t> block(512, 0x3E);
                    auto state = mediaController.lockState();
                    auto& bus = state.memory().slotBus();
                    auto* card =
                        dynamic_cast<pom2::LironCard*>(bus.peripheral(1));
                    assert(card);
                    auto* image = card->drive(0).image();
                    assert(image && image->isLoaded());
                    assert(image->writeBlock(12, block.data()));

                    if (!stillWritable) {
                        assert(!card->ejectBay(0) &&
                               "a failed save must refuse the eject");
                        assert(card->bayInfo(0).loaded &&
                               "the medium stays mounted so the user can retry");
                        assert(card->bayInfo(0).hasUnsavedChanges);
                    }

                    // …and the retry, once the obstacle is gone, works.
                    std::filesystem::permissions(
                        lironDir,
                        std::filesystem::perms::owner_all,
                        std::filesystem::perm_options::replace, ec);
                    assert(card->ejectBay(0));
                    assert(!card->bayInfo(0).loaded);
                    (void)bus.unplug(1);
                }
                commandSettings.setString("media_slot1_bay0_path", "");
            } else {
                std::cout << "  (no roms/liron.rom — Liron persistence case skipped)\n";
            }
            std::error_code cleanupError;
            std::filesystem::permissions(
                lironDir, std::filesystem::perms::owner_all,
                std::filesystem::perm_options::replace, cleanupError);
            cleanupError.clear();
            std::filesystem::remove_all(lironDir, cleanupError);
        }

        assert(mediaStorage.mountDiskII(
            mediaController, commandSettings, 4, 0, diskPath).ok);
        assert(mediaStorage.mountDiskII(
            mediaController, commandSettings, 4, 1, disk2Path).ok);
        assert(mediaStorage.mountMediaBay(
            mediaController, commandSettings, 3, 0, hdvPath).ok);
        assert(mediaStorage.mountMediaBay(
            mediaController, commandSettings, 7, 0, cffaPath).ok);
        // Eject-all is three-phase now (bug hunt #2 L5): the write-backs are
        // captured under the lock, committed without it, and only then does
        // the medium go. A commit that fails must leave that medium MOUNTED
        // and report it without aborting the others — the aggregated-failure
        // contract the inline version had.
        {
            auto state = mediaController.lockState();
            auto* card = dynamic_cast<ProDOSHardDiskCard*>(
                state.memory().slotBus().peripheral(3));
            assert(card);
            card->setWriteBackEnabled(true);
        }
        const auto ejected = mediaStorage.ejectAllMedia(
            mediaController, commandSettings);
        assert(ejected.ok());
        assert(ejected.changed);
        assert(commandSettings.getString("disk_path_slot4").empty());
        assert(commandSettings.getString("disk_path_slot4_drive2").empty());
        assert(commandSettings.getString("hdv_path").empty());
        assert(commandSettings.getString("cffa_slot7_path").empty());
        assert(commandSettings.getString(
            "smartport_slot5_unit0_path").empty());
        {
            auto state = mediaController.lockState();
            const auto topology = mediaStorage.topology(
                state.memory().slotBus());
            assert(!topology.diskIIAt(4)->isDiskLoaded(0));
            assert(!topology.diskIIAt(4)->isDiskLoaded(1));
            assert(!topology.primaryHdv->isImageLoaded());
            assert(!topology.primaryCffa->isImageLoaded());
            assert(!topology.primarySmartPort->unit(0)->isLoaded());
        }
    }

    // //c+ has BOTH three Sony mechanisms and an external SmartPort chain. Explicit
    // Sony mounts must not be redirected to slot 5, and resolving their
    // physical location must not reopen the image or discard guest writes.
    {
        EmulationController c;
        pom2::StorageCoordinator sonyStorage;
        pom2::Settings settings;
        settings.setReadOnly(true);
        {
            auto state = c.lockState();
            state.memory().slotBus().plug(5, std::make_unique<pom2::SmartPortCard>(5));
        }
        const auto mounted = sonyStorage.mountDisk35(c, settings, 0, disk35Path, true);
        assert(mounted.ok && !mounted.usesSmartPort && mounted.bootSlot == -1);
        assert(settings.getString("disk35_path_1") == disk35Path);
        c.disk35Internal().setWriteBackEnabled(true);
        std::uint8_t changed[512];
        std::memset(changed, 0xAB, sizeof changed);
        assert(c.disk35Internal().writeBlock(10, changed));
        const auto locations = pom2::mountedImageLocations(c);
        assert(locations.size() == 1);
        assert(locations[0].slot == -1 && locations[0].bay == 0);
        assert(pom2::sameImageFile(locations[0].path, disk35Path));
        assert(c.disk35Internal().hasUnsavedChanges());
        const auto duplicate = sonyStorage.mountDisk35(c, settings, 0, disk35Path);
        assert(!duplicate.ok);
        assert(duplicate.error.find("already mounted") != std::string::npos);
        const auto secondSony = sonyStorage.mountDisk35(c, settings, 1, disk35Path, true);
        assert(!secondSony.ok);
        std::uint8_t read[512];
        assert(c.disk35Internal().readBlock(10, read));
        assert(std::memcmp(read, changed, sizeof read) == 0);
        assert(!c.disk35External().isLoaded());
        const auto thirdDuplicate = sonyStorage.mountDisk35(c, settings, 2, disk35Path, true);
        assert(!thirdDuplicate.ok);
        const auto thirdPath = disk35Path + ".third.po";
        std::filesystem::copy_file(disk35Path, thirdPath,
                                  std::filesystem::copy_options::overwrite_existing);
        assert(sonyStorage.mountDisk35(c, settings, 2, thirdPath, true).ok);
        assert(settings.getString("disk35_path_3") == thirdPath);
        assert(c.externalSony35Connected(1) && c.externalSony35Connected(2));
        assert(!sonyStorage.connectExternalSony35(c, settings, 2, false).ok);
        assert(sonyStorage.captureDisk35(c, true).drives[2].loaded);
        assert(pom2::mountedImageLocations(c).size() == 2);
        assert(sonyStorage.ejectDisk35(c, settings, 2, true).ok);
        assert(settings.getString("disk35_path_3").empty());
        assert(c.externalSony35Connected(2)); // eject leaves the mechanism connected
        assert(sonyStorage.connectExternalSony35(c, settings, 2, false).ok);
        assert(!c.externalSony35Connected(2));
        assert(!settings.getBool("disk35_connected_3", true));
        std::filesystem::remove(thirdPath);
        // Restore the scratch block so the other coordinator fixtures retain
        // their original payload even if the destructor flushes it.
        std::memset(changed, 0x77, sizeof changed);
        assert(c.disk35Internal().writeBlock(10, changed));
    }

    // 3.5-inch commands have one authoritative target. With no SmartPort
    // card they operate on the on-board pair; once a card exists they create
    // and persist SmartPort35Unit media instead.
    {
        EmulationController disk35Controller;
        pom2::StorageCoordinator disk35Storage;
        pom2::Settings disk35Settings;
        disk35Settings.setReadOnly(true);

        auto disk35 = disk35Storage.captureDisk35(disk35Controller);
        assert(!disk35.usesSmartPort());
        assert(!disk35.drives[0].loaded);

        auto mounted35 = disk35Storage.mountDisk35(
            disk35Controller, disk35Settings, 0, disk35Path);
        assert(mounted35.ok);
        assert(!mounted35.usesSmartPort);
        assert(mounted35.bootSlot == -1);
        disk35 = disk35Storage.captureDisk35(disk35Controller);
        assert(disk35.drives[0].loaded);
        assert(disk35.drives[0].path == disk35Path);
        // The on-board pair persists on the COMMAND, like every other medium
        // (bug hunt #2 L10). Only the shutdown path wrote `disk35_path_N`, so
        // a mid-session mount survived only a clean quit — and there was no
        // `disk35_writeback_N` key at all, so a drive the user had opted in
        // came back write-protected on the next launch and dropped the next
        // session's writes at eject.
        assert(disk35Settings.getString("disk35_path_1") == disk35Path);
        // The mount persists the drive's write-back as whatever the policy
        // default is (MediaWritePolicy.h — writable in the product, protected
        // under the suite's environment), and the toggle round-trips.
        const bool policy = pom2::mediaWritableByDefault();
        assert(disk35Settings.getBool("disk35_writeback_1", !policy) == policy);
        assert(disk35Storage.setDisk35WriteBack(
            disk35Controller, disk35Settings, 0, false).ok);
        assert(!disk35Settings.getBool("disk35_writeback_1", true));
        assert(disk35Storage.setDisk35WriteBack(
            disk35Controller, disk35Settings, 0, true).ok);
        assert(disk35Settings.getBool("disk35_writeback_1"));
        assert(disk35Storage.captureDisk35(
            disk35Controller).drives[0].writeBackEnabled);
        const auto refusedConversion = disk35Storage.convertDisk35WozToPo(
            disk35Controller, disk35Settings, 0);
        assert(!refusedConversion.ok);
        assert(!refusedConversion.error.empty());
        assert(disk35Storage.ejectDisk35(
            disk35Controller, disk35Settings, 0).ok);
        assert(!disk35Storage.captureDisk35(
            disk35Controller).drives[0].loaded);
        assert(disk35Settings.getString("disk35_path_1").empty() &&
               "an ejected on-board 3.5\" must not come back next launch");

        // ...and "Eject all" is an eject like any other. It ran the on-board
        // pair AFTER `settings.save()` and appended no keys of its own, so
        // `disk35_path_1` still named the image that had just left the drive
        // and the next launch mounted it again — Eject All undone by a
        // restart, for the one pair of drives that is not a slot card.
        // (Bug hunt 3 R13.)
        assert(disk35Storage.mountDisk35(
            disk35Controller, disk35Settings, 0, disk35Path).ok);
        assert(disk35Storage.setDisk35WriteBack(
            disk35Controller, disk35Settings, 0, true).ok);
        assert(disk35Settings.getString("disk35_path_1") == disk35Path);
        const auto ejectedAll35 = disk35Storage.ejectAllMedia(
            disk35Controller, disk35Settings);
        assert(ejectedAll35.ok());
        assert(ejectedAll35.changed);
        assert(!disk35Storage.captureDisk35(
            disk35Controller).drives[0].loaded);
        assert(disk35Settings.getString("disk35_path_1").empty() &&
               "eject-all left the on-board 3.5\" path in the settings");
        // The write-back flag is a per-DRIVE preference, not the medium's:
        // like `ejectDisk35`, eject-all persists it as it stands rather than
        // clearing it, so the next disk in that bay keeps the user's choice.
        assert(disk35Settings.getBool("disk35_writeback_1"));

        // Exercise the complete WOZ -> writable PO transaction on a SYNTHETIC
        // 800K WOZ2. It used to copy `disks_3.5/The Oregon Trail 800K.woz`;
        // that disk is commercial and left the repository on 2026-09-05
        // (TODO.md § G1), and its absence aborted this test rather than
        // skipping it. A core test must not rest on a disk POM2 is not
        // allowed to redistribute — and the fixture is strictly better here,
        // because it pins the transaction against a known payload instead of
        // whatever one particular image happens to contain.
        const auto tempWoz =
            pom2::test::writeSyntheticWoz35("pom2_storage_convert.woz");
        const auto tempPo = std::filesystem::temp_directory_path() /
            "pom2_storage_convert.po";
        std::error_code fileError;
        std::filesystem::remove(tempPo, fileError);
        fileError.clear();
        assert(disk35Storage.mountDisk35(
            disk35Controller, disk35Settings, 0, tempWoz.string()).ok);
        disk35 = disk35Storage.captureDisk35(disk35Controller);
        assert(disk35.drives[0].isBitstream);
        assert(disk35.drives[0].convertTargetPath == tempPo.string());
        const auto converted = disk35Storage.convertDisk35WozToPo(
            disk35Controller, disk35Settings, 0);
        assert(converted.ok);
        assert(converted.outputPath == tempPo.string());
        assert(std::filesystem::file_size(tempPo) ==
               pom2::Disk35Image::kBytesPerImage);
        disk35 = disk35Storage.captureDisk35(disk35Controller);
        assert(disk35.drives[0].path == tempPo.string());
        assert(disk35.drives[0].writeBackEnabled);
        std::filesystem::remove(tempWoz, fileError);
        std::filesystem::remove(tempPo, fileError);

        {
            auto state = disk35Controller.lockState();
            state.memory().slotBus().plug(
                5, std::make_unique<pom2::SmartPortCard>(5));
        }
        mounted35 = disk35Storage.mountDisk35(
            disk35Controller, disk35Settings, 1, disk35Path);
        assert(mounted35.ok);
        assert(mounted35.usesSmartPort);
        assert(mounted35.bootSlot == 5);
        assert(disk35Settings.getString(
            "smartport_slot5_unit1_type") == "35");
        assert(disk35Settings.getString(
            "smartport_slot5_unit1_path") == disk35Path);
        disk35 = disk35Storage.captureDisk35(disk35Controller);
        assert(disk35.usesSmartPort());
        assert(disk35.smartPortSlot == 5);
        assert(disk35.drives[1].loaded);
        assert(disk35Storage.setDisk35WriteBack(
            disk35Controller, disk35Settings, 1, true).ok);
        assert(disk35Settings.getBool(
            "smartport_slot5_unit1_writeback"));
        assert(disk35Storage.ejectDisk35(
            disk35Controller, disk35Settings, 1).ok);
        assert(disk35Settings.getString(
            "smartport_slot5_unit1_path").empty());

        const auto smartPortHdv = disk35Storage.mountHdv(
            disk35Controller, disk35Settings, hdvPath, true);
        assert(smartPortHdv.ok);
        assert(smartPortHdv.usesSmartPort);
        assert(smartPortHdv.bootSlot == 5);
        assert(disk35Settings.getString(
            "smartport_slot5_unit0_type") == "hdv");
        assert(disk35Settings.getString(
            "smartport_slot5_unit0_path") == hdvPath);

        // Settings restoration constructs SmartPort units only after the
        // card exists and reports every invalid type/path through one result.
        EmulationController restoreController;
        pom2::StorageCoordinator restoreStorage;
        pom2::Settings restoreSettings;
        restoreSettings.setReadOnly(true);
        restoreSettings.setString("smartport_slot5_unit0_type", "35");
        restoreSettings.setString(
            "smartport_slot5_unit0_path", disk35Path);
        restoreSettings.setBool(
            "smartport_slot5_unit0_writeback", true);
        {
            auto state = restoreController.lockState();
            auto& bus = state.memory().slotBus();
            bus.plug(5, std::make_unique<pom2::SmartPortCard>(5));
            const auto restored = restoreStorage.restoreMediaFromSettings(
                bus, restoreSettings);
            assert(restored.ok());
            const auto* card = dynamic_cast<const pom2::SmartPortCard*>(
                bus.peripheral(5));
            const auto* unit = dynamic_cast<const pom2::SmartPort35Unit*>(
                card ? card->unit(0) : nullptr);
            assert(unit && unit->isLoaded());
            assert(unit->path() == disk35Path);
            assert(unit->isWriteBackEnabled());
        }
    }

    // ── A media swap must drop the rewind ring ────────────────────────────
    // CLAUDE.md: a rewind may never cross a media change. Restoring a frame
    // captured before the swap puts the OLD disk's in-flight controller state
    // on top of whatever is in the bay now, and the next commit writes it
    // into the new image. `StorageCoordinator::mountDiskII` has always
    // cleared the ring; the RAW helper `pom2::mountDiskII` — which the AI
    // control server, the CLI and eleven GUI buttons call — did not
    // (bug hunt 4 #7). Same for `pom2::mountBlockCard` (#8's mount arm).
    {
        EmulationController rewindController;
        pom2::StorageCoordinator rewindStorage;
        {
            auto state = rewindController.lockState();
            state.memory().slotBus().plug(6, std::make_unique<DiskIICard>(6));
            state.memory().slotBus().plug(
                5, std::make_unique<ProDOSHardDiskCard>(5));
        }
        rewindController.rewind().setEnabled(true);

        auto captureOneFrame = [&] {
            auto state = rewindController.lockState();
            rewindController.rewind().capture(state.cpu(), state.memory());
        };
        auto ringSize = [&] {
            auto state = rewindController.lockState();
            return rewindController.rewind().size();
        };

        captureOneFrame();
        assert(ringSize() == 1);

        {
            // The helper takes the lock itself (twice), so nothing may be
            // held here.
            DiskIICard* card = nullptr;
            {
                auto state = rewindController.lockState();
                card = dynamic_cast<DiskIICard*>(
                    state.memory().slotBus().peripheral(6));
            }
            std::string mountError;
            const bool mounted = pom2::mountDiskII(
                rewindController, *card, 0, diskPath, mountError);
            assert(mounted);
        }
        if (ringSize() != 0) {
            std::cout << "FAIL: pom2::mountDiskII left " << ringSize()
                      << " rewind frame(s) spanning the media swap\n";
            return 1;
        }

        // Same rule for a block device through the other raw helper.
        captureOneFrame();
        assert(ringSize() == 1);
        {
            ProDOSHardDiskCard* hdv = nullptr;
            {
                auto state = rewindController.lockState();
                hdv = dynamic_cast<ProDOSHardDiskCard*>(
                    state.memory().slotBus().peripheral(5));
            }
            std::string mountError;
            const bool mounted = pom2::mountBlockCard(
                rewindController, *hdv, hdvPath, mountError);
            assert(mounted);
        }
        if (ringSize() != 0) {
            std::cout << "FAIL: pom2::mountBlockCard left " << ringSize()
                      << " rewind frame(s) spanning the media swap\n";
            return 1;
        }

        // ── One image, one drive ───────────────────────────────────────
        // Two mounted copies of one file each keep their own view of the
        // disk and write their own blocks back into it — a file neither copy
        // ever held (bug hunt 2026-09-16). The raw helpers are the funnel the
        // GUI, the CLI and the Library use, so they refuse; putting a disk
        // back into the drive it is already in stays allowed.
        {
            DiskIICard* card = nullptr;
            ProDOSHardDiskCard* hdv = nullptr;
            {
                auto state = rewindController.lockState();
                card = dynamic_cast<DiskIICard*>(state.memory().slotBus().peripheral(6));
                hdv  = dynamic_cast<ProDOSHardDiskCard*>(state.memory().slotBus().peripheral(5));
            }
            std::string err;
            if (pom2::mountDiskII(rewindController, *card, 1, diskPath, err)) {
                std::cout << "FAIL: the image in drive 1 was mounted again in drive 2\n";
                return 1;
            }
            if (err.find("already mounted") == std::string::npos) {
                std::cout << "FAIL: the refusal does not say why: " << err << "\n";
                return 1;
            }
            err.clear();
            if (!pom2::mountDiskII(rewindController, *card, 0, diskPath, err)) {
                std::cout << "FAIL: re-inserting a disk into its own drive was refused: "
                          << err << "\n";
                return 1;
            }
            err.clear();
            if (!pom2::mountBlockCard(rewindController, *hdv, hdvPath, err)) {
                std::cout << "FAIL: re-mounting an HDV on its own card was refused: "
                          << err << "\n";
                return 1;
            }
#ifndef _WIN32
            // Another spelling of the same file is the same file.
            const auto alias = std::filesystem::temp_directory_path() / "pom2_same_disk_alias.dsk";
            std::error_code aec;
            std::filesystem::remove(alias, aec);
            std::filesystem::create_symlink(diskPath, alias, aec);
            if (!aec) {
                err.clear();
                if (pom2::mountDiskII(rewindController, *card, 1, alias.string(), err)) {
                    std::cout << "FAIL: a symlink to the mounted image was mounted in drive 2\n";
                    return 1;
                }
                std::filesystem::remove(alias, aec);
            }
#endif
            // The coordinator's own mount commands obey the same rule
            // (2026-09-17): the Disk Library's "insert only" and "mount into
            // the next free unit" go through them, not the raw helpers.
            pom2::Settings dupSettings;
            dupSettings.setReadOnly(true);
            auto dup = rewindStorage.mountDiskII(
                rewindController, dupSettings, 6, 1, diskPath, false);
            if (dup.ok || dup.error.find("already mounted") == std::string::npos) {
                std::cout << "FAIL: StorageCoordinator::mountDiskII mounted the image "
                             "of drive 1 into drive 2 (" << dup.error << ")\n";
                return 1;
            }
            dup = rewindStorage.mountMediaBay(
                rewindController, dupSettings, 5, 1, hdvPath);
            if (dup.ok || dup.error.find("already mounted") == std::string::npos) {
                std::cout << "FAIL: StorageCoordinator::mountMediaBay mounted the HDV "
                             "of drive 1 into drive 2 (" << dup.error << ")\n";
                return 1;
            }
            // The notch reaches a mounted copy named by another spelling of
            // the same file (the Library's relative paths vs an absolute
            // mount) — 2026-09-17.
            {
                std::error_code rec;
                const std::string rel =
                    std::filesystem::relative(diskPath, rec).string();
                if (!rec && !rel.empty() && rel != diskPath) {
                    if (!rewindStorage.setMediaNotch(rewindController, rel, true).ok) {
                        std::cout << "FAIL: could not notch " << rel << "\n";
                        return 1;
                    }
                    const bool wp = card->driveImage(0).isHostWriteProtected();
                    (void)rewindStorage.setMediaNotch(rewindController, rel, false);
                    if (!wp) {
                        std::cout << "FAIL: notching " << rel << " left the copy "
                                     "mounted as " << diskPath << " writable\n";
                        return 1;
                    }
                }
            }
            dup = rewindStorage.mountMediaBay(
                rewindController, dupSettings, 5, 0, hdvPath);
            if (!dup.ok) {
                std::cout << "FAIL: re-mounting an HDV into its own bay through the "
                             "coordinator was refused: " << dup.error << "\n";
                return 1;
            }
        }
    }

    // ── Re-mounting the SAME host folder with unsaved guest writes ──────
    // `mountBlockBytes` takes bytes the caller synthesised from the folder
    // BEFORE the command flushes the outgoing volume into that folder. It
    // used to install them as they were: the flush landed the guest's save
    // on disk, and the machine then mounted the pre-save snapshot over it.
    // The stale volume's next flush rewrote every file whose bytes differed
    // from its copy — the guest's first save, reverted by its second, with
    // both reported as written. Same hazard the file-image path closes in
    // `Block512Backing::adoptImage`; the synth path must re-synthesise.
    {
        const auto folder = std::filesystem::temp_directory_path() /
                            "pom2_storage_samefolder";
        {
            std::error_code ec;
            std::filesystem::remove_all(folder, ec);
            ec.clear();
            std::filesystem::create_directories(folder, ec);
            std::ofstream note(folder / "note.txt", std::ios::binary);
            note << "one";
        }
        EmulationController folderController;
        // Read-only, like every other Settings in this file: the host-folder
        // commands below persist, and Settings::save() writes the REAL
        // per-user state.cfg. Without this, `ctest -R storage_coordinator`
        // replaced the developer's whole config with the two keys this block
        // happens to set (hdv_path + hdv_writeback) — profile, slot map,
        // volumes and mounted media all gone, silently, on every run (bug
        // hunt #11).
        pom2::Settings folderSettings;
        folderSettings.setReadOnly(true);
        pom2::StorageCoordinator folderStorage;
        {
            auto state = folderController.lockState();
            state.memory().slotBus().plug(
                5, std::make_unique<ProDOSHardDiskCard>(5));
        }
        auto synth = [&]() {
            std::vector<std::uint8_t> bytes;
            const auto built =
                pom2::buildVolumeFromFolder(folder.string(), "HOST", bytes);
            assert(built.ok && built.filesIncluded == 1);
            return bytes;
        };
        auto mount = [&](std::vector<std::uint8_t> bytes) {
            const auto r = folderStorage.mountBlockBytes(
                folderController, folderSettings, 5, std::move(bytes),
                "[host folder] " + folder.string(), folder.string());
            assert(r.ok);
        };
        // NOTE's data block, read through the card the way the guest does.
        auto noteDataOffset = [&]() -> std::size_t {
            auto state = folderController.lockState();
            auto* card = dynamic_cast<ProDOSHardDiskCard*>(
                state.memory().slotBus().peripheral(5));
            assert(card);
            for (std::size_t e = 1; e < 13; ++e) {
                const std::size_t ent = 2u * 512u + 4u + e * 39u;
                const unsigned nl = card->backing().readByte(ent) & 0x0Fu;
                if (nl != 4) continue;
                if (card->backing().readByte(ent + 1) != 'N') continue;
                const std::size_t key =
                    card->backing().readByte(ent + 0x11) |
                    (card->backing().readByte(ent + 0x12) << 8);
                return key * 512u;
            }
            assert(!"NOTE not found in the mounted volume");
            return 0;
        };
        auto readNote = [&]() {
            std::ifstream in(folder / "note.txt", std::ios::binary);
            std::string got((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
            return got;
        };

        mount(synth());
        assert(folderStorage.setMediaBayWriteBack(
            folderController, folderSettings, 5, 0, true).ok);

        // The guest edits NOTE: "one" → "Xne" (dirty, unflushed).
        {
            const std::size_t off = noteDataOffset();
            auto state = folderController.lockState();
            auto* card = dynamic_cast<ProDOSHardDiskCard*>(
                state.memory().slotBus().peripheral(5));
            card->backing().writeByte(off, 'X');
            assert(card->hasUnsavedChanges());
        }
        // The user re-mounts the same folder. The caller synthesises from
        // the folder as it is NOW (still "one"), then the command flushes.
        const std::vector<std::uint8_t> stale = synth();
        mount(stale);
        assert(readNote() == "Xne" && "the flush must land the guest's save");
        {
            const std::size_t off = noteDataOffset();
            auto state = folderController.lockState();
            auto* card = dynamic_cast<ProDOSHardDiskCard*>(
                state.memory().slotBus().peripheral(5));
            if (card->backing().readByte(off) != 'X') {
                std::cout << "FAIL: re-mounting a dirty host folder installed "
                             "the pre-flush snapshot\n";
                return 1;
            }
            // Second round: "Xne" → "XYe", then flush through the eject.
            card->backing().writeByte(off + 1, 'Y');
        }
        assert(folderStorage.ejectMediaBay(
            folderController, folderSettings, 5, 0).ok);
        if (readNote() != "XYe") {
            std::cout << "FAIL: the second save reverted the first — "
                         "note.txt holds '" << readNote() << "'\n";
            return 1;
        }
        std::error_code ec;
        std::filesystem::remove_all(folder, ec);
    }

    std::error_code removeError;
    std::filesystem::remove(diskPath, removeError);
    std::filesystem::remove(disk2Path, removeError);
    std::filesystem::remove(hdvPath, removeError);
    std::filesystem::remove(cffaPath, removeError);
    std::filesystem::remove(stalePath, removeError);
    std::filesystem::remove(invalidDiskPath, removeError);
    std::filesystem::remove(invalidBlockPath, removeError);
    std::filesystem::remove(disk35Path, removeError);

    // Absent settings keys restore the POLICY default (MediaWritePolicy.h:
    // writable in the product, so a user who never touched the write-protect
    // gets a drive that saves; protected under the suite's environment), on
    // every card the settings phase rebuilds. media_write_default pins the
    // product value itself.
    {
        const bool policy = pom2::mediaWritableByDefault();
        EmulationController freshController;
        pom2::StorageCoordinator freshStorage;
        pom2::Settings noKeys;
        auto state = freshController.lockState();
        auto& bus = state.memory().slotBus();
        bus.clear();
        bus.plug(4, std::make_unique<DiskIICard>(4));
        bus.plug(6, std::make_unique<DiskIICard>(6));
        bus.plug(5, std::make_unique<ProDOSHardDiskCard>(5));
        bus.plug(7, std::make_unique<pom2::CffaCard>(7));
        assert(freshStorage.restoreMediaFromSettings(bus, noKeys).ok());
        for (int s : {4, 6}) {
            auto* d = dynamic_cast<DiskIICard*>(bus.peripheral(s));
            assert(d && d->isWriteBackEnabled() == policy &&
                   "a Disk II with no settings key did not follow the policy default");
        }
        auto* h = dynamic_cast<ProDOSHardDiskCard*>(bus.peripheral(5));
        assert(h && h->isWriteBackEnabled() == policy && "an HDV with no key did not follow the policy");
        auto* c = dynamic_cast<pom2::CffaCard*>(bus.peripheral(7));
        assert(c && c->isWriteBackEnabled() == policy && "a CFFA with no key did not follow the policy");
    }

    // A dirty host folder re-mounted under ANOTHER SPELLING of its path
    // (a trailing '/', a relative path, /tmp vs /private/tmp) must be
    // re-synthesised after the flush, like the exact spelling. It was a
    // string compare: the pre-flush snapshot was mounted, and the guest's
    // next save reverted its first one (bug hunt 2026-09-29).
    {
        namespace fs = std::filesystem;
        const auto folder = fs::temp_directory_path() / "pom2_samefolder_remount";
        std::error_code ec;
        fs::remove_all(folder, ec);
        fs::create_directories(folder);
        { std::ofstream n(folder / "note.txt", std::ios::binary); n << "one"; }
        EmulationController ctl;
        pom2::Settings st;
        st.setReadOnly(true);
        pom2::StorageCoordinator sc;
        {
            auto s = ctl.lockState();
            s.memory().slotBus().plug(5, std::make_unique<ProDOSHardDiskCard>(5));
        }
        auto synth = [&] {
            std::vector<std::uint8_t> b;
            const auto r = pom2::buildVolumeFromFolder(folder.string(), "HOST", b);
            assert(r.ok);
            return b;
        };
        auto mount = [&](std::vector<std::uint8_t> b, const std::string& hf) {
            const auto r = sc.mountBlockBytes(ctl, st, 5, std::move(b),
                                              "[host folder] " + hf, hf);
            assert(r.ok);
        };
        // Offset of note.txt's data: the one file in the root directory.
        auto noteOffset = [&]() -> size_t {
            auto s = ctl.lockState();
            auto* c = dynamic_cast<ProDOSHardDiskCard*>(s.memory().slotBus().peripheral(5));
            for (size_t e = 1; e < 13; ++e) {
                const size_t ent = 2 * 512 + 4 + e * 39;
                if ((c->backing().readByte(ent) & 0x0F) != 4) continue;
                return (c->backing().readByte(ent + 0x11) |
                        (c->backing().readByte(ent + 0x12) << 8)) * 512u;
            }
            return 0;
        };
        mount(synth(), folder.string());
        assert(sc.setMediaBayWriteBack(ctl, st, 5, 0, true).ok);
        const size_t off = noteOffset();
        assert(off != 0);
        {
            auto s = ctl.lockState();
            auto* c = dynamic_cast<ProDOSHardDiskCard*>(s.memory().slotBus().peripheral(5));
            c->backing().writeByte(off, 'X');
        }
        mount(synth(), folder.string() + "/");      // same folder, other spelling
        const size_t after = noteOffset();
        {
            auto s = ctl.lockState();
            auto* c = dynamic_cast<ProDOSHardDiskCard*>(s.memory().slotBus().peripheral(5));
            assert(c->backing().readByte(after) == 'X' &&
                   "re-mount under another spelling installed the pre-save volume");
        }
        fs::remove_all(folder, ec);
        std::cout << "host folder re-mounted under another spelling keeps its save: OK\n";
    }

    // The sentinel config must be byte-identical: nothing in this run may have
    // saved to the user's config directory.
    {
        std::ifstream f(sentinelCfg, std::ios::binary);
        const std::string after((std::istreambuf_iterator<char>(f)), {});
        if (after != sentinel) {
            std::cout << "FAIL: the test wrote the per-user state.cfg:\n" << after << "\n";
            assert(false && "a coordinator command persisted into the user's config");
        }
    }

    std::cout << "storage coordinator: OK\n";
    return 0;
}
