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

#include "MediaRouting.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "Logger.h"
#include "MediaMount.h"
#include "Memory.h"
#include "SlotProvisioningCoordinator.h"
#include "SystemProfile.h"
#include "Utf8Path.h"

namespace pom2::mediaboot {

// Disk II boot loaders often hardcode slot 6. The primary card is the
// lowest numbered one, which can be a different card on a multi-drive setup.
DiskIICard* preferredDiskII(const pom2::StorageCoordinator::Topology& topology)
{
    for (auto* card : topology.diskIICards)
        if (card && card->getSlot() == 6) return card;
    return topology.primaryDiskII;
}

MountResult mountHdv(EmulationController& controller, StorageCoordinator& storage,
                     Settings& settings, SystemProfile profile, const std::string& path)
{
    // On compact machines INTCXROM masks physical slot ROMs. Only the
    // built-in SmartPort can boot an HDV there.
    const auto cards = storage.captureInventory(controller);
    const bool compact = profileConfig(profile).noPhysicalSlots;
    if (!compact && cards.hasBlockDevice()) {
        const int slot = cards.primaryCffaSlot >= 0 ? cards.primaryCffaSlot : cards.primaryHdvSlot;
        return {storage.mountMediaBay(controller, settings, slot, 0, path), slot, 0, true};
    }
    if (cards.hasSmartPort() && (!compact || cards.primarySmartPortSlot == 5)) {
        const auto mounted = storage.mountHdv(controller, settings, path, /*smartPortOnly=*/true);
        return {mounted, mounted.bootSlot};
    }
    if (!compact) {
        int slot;
        {
            auto state = controller.lockState();
            slot = StorageCoordinator::hardDiskBaySlot(state.memory().slotBus());
        }
        if (slot >= 0) return {storage.mountMediaBay(controller, settings, slot, 0, path), slot};
    }
    MountResult result;
    result.error = compact ? "this profile has no bootable SmartPort target"
                           : "no HDV, SmartPort, Liron or SCSI card plugged";
    return result;
}

namespace {
MountResult prepareSony(EmulationController& controller, StorageCoordinator& storage,
                        SlotProvisioningCoordinator& provision, Settings& settings,
                        SystemProfile profile, const std::string& path)
{
    // A restore or --35-disk may already have put this image in a drive.
    // Keep its physical address so bootMountedMedia can check firmware order.
    MountResult result;
    const bool onboard = profile == SystemProfile::AppleIIcPlus;
    for (const auto& location : mountedImageLocations(controller)) {
        if (!sameImageFile(location.path, path)) continue;
        if (result.ok) {
            result.ok = false;
            result.error = "This disk is already in more than one drive, so POM2 "
                     "cannot tell which one to start from.\n\nEject the "
                     "extra copies first.";
            return result;
        }
        result.ok = true;
        result.slot = location.slot;
        result.bay = location.bay;
    }
    if (result.ok) {
        if (result.slot < 0 && !onboard) {
            result.ok = false;
            result.error = "image is in a Sony drive unavailable on this profile";
        }
        return result;
    }

    if (!onboard) {
        auto& bus = controller.memory().slotBus();
        if (!storage.topology(bus).primarySmartPort && StorageCoordinator::lironSlot(bus) < 0) {
            const auto target = provision.ensureSmartPortBootTarget(controller, profile);
            if (!target) {
                if (!target.error.empty()) log().warn("Slots", target.error);
                result.error = "\"" + pom2::utf8(pom2::fsPath(path).filename()) +
                         "\" is a 3.5-inch disk, but this machine has no 3.5-inch "
                         "drive and no free slot to add one.\n\nFree a slot in Devices > "
                         "Slot Configuration for a SmartPort card, or pick the Apple //c "
                         "Plus, which has a 3.5-inch drive built in.";
                return result;
            }
        }
    }
    const auto mounted = storage.mountDisk35(controller, settings, 0, path, onboard);
    return {mounted, mounted.bootSlot};
}
} // namespace

MountResult prepareBoot(EmulationController& controller, StorageCoordinator& storage,
                        SlotProvisioningCoordinator& provision, Settings& settings,
                        SystemProfile profile, DiskSlotClass kind, const std::string& path)
{
    MountResult result;
    switch (kind) {
    case DiskSlotClass::Floppy525: {
        auto* target = preferredDiskII(storage.topology(controller.memory().slotBus()));
        if (!target) {
            result.error = "\"" + pom2::utf8(pom2::fsPath(path).filename()) +
                     "\" is a 5.25-inch floppy disk, but this machine has no "
                     "5.25-inch drive (no Disk II card is plugged in).\n\nAdd a "
                     "Disk II card in Devices > Slot Configuration, or pick another machine.";
            return result;
        }
        result.slot = target->getSlot();
        result.ok = mountDiskII(controller, *target, 0, path, result.error, /*seekTrack0=*/true);
        return result;
    }
    case DiskSlotClass::Sony35:
        return prepareSony(controller, storage, provision, settings, profile, path);
    case DiskSlotClass::Hdv: {
        const auto target = provision.ensureHdvBootTarget(controller, settings, profile);
        if (!target) {
            if (!target.error.empty()) log().warn("Slots", target.error);
            result.error = "\"" + pom2::utf8(pom2::fsPath(path).filename()) +
                     "\" is a hard disk, but this machine has no hard-disk "
                     "controller and no free slot to add one.\n\nFree a slot in "
                     "Devices > Slot Configuration: POM2 then adds the controller itself.";
            return result;
        }
        return mountHdv(controller, storage, settings, profile, path);
    }
    case DiskSlotClass::Unknown:
        result.error = "unknown disk image";
        return result;
    }
    return result;
}

} // namespace pom2::mediaboot
