// POM2 — GPL-3.0-or-later
#include "DriveRackInventory.h"

#include "Disk35Image.h"
#include "DiskIICard.h"
#include "DiskInspectorDevices.h"
#include "EmulationController.h"
#include "Memory.h"
#include "MountableMediaCard.h"
#include "SlotBus.h"
#include "Sony35Drive.h"
#include "StorageCoordinator.h"
#include "SystemProfile.h"

#include <algorithm>
#include <utility>

namespace pom2 {
namespace {
void measureDriveUse(DrivePicture& drive, const HeadTrail::View& trail)
{
    const auto read = *std::max_element(trail.read.begin(), trail.read.end());
    const auto write = *std::max_element(trail.write.begin(), trail.write.end());
    const auto last = std::max({read, write, trail.lastAt});
    if (last && last <= trail.now)
        drive.lastUseAge = std::min(drive.lastUseAge, trail.now - last);
}
} // namespace

DrivePictureKind rackBayKind(const MediaBayInfo& info)
{
    // An empty Liron bay mentions HD in its label but accepts both media.
    if (info.acceptsSony35OrHdv) return DrivePictureKind::Generic;
    if (info.typeKey == "35" || info.kindLabel.find("3.5") != std::string::npos)
        return DrivePictureKind::Floppy35;
    if (info.typeKey == "hdv" || info.blockCount > 1600 ||
        info.kindLabel.find("HD") != std::string::npos)
        return DrivePictureKind::HardDisk;
    return DrivePictureKind::Generic;
}

int disksOutsideSlots(const std::vector<DrivePicture>& drives)
{
    int count = 0;
    for (const auto& drive : drives) count += drive.slot < 0 && drive.loaded;
    return count;
}

std::vector<DrivePicture> captureDriveRack(EmulationController& controller,
                                           StorageCoordinator& storage,
                                           SystemProfile profile, bool measureUsage)
{
    using Kind = DrivePictureKind;
    const bool compact = profileConfig(profile).noPhysicalSlots;
    std::vector<DrivePicture> drives;
    // Physical Sony drives aren't slot-card bays. Include only connected
    // mechanisms, so //c+ external connection changes update the stack live.
    if (profile == SystemProfile::AppleIIcPlus) {
        const auto sony = storage.captureDisk35(controller, true);
        for (int bay = 0; bay < EmulationController::kSony35Drives; ++bay) {
            const auto& info = sony.drives[bay];
            if (!info.connected) continue;
            DrivePicture row;
            row.kind = Kind::Floppy35; row.slot = -1; row.bay = bay;
            row.pictureAspect = 0.45f;
            row.label = bay == 0 ? "Apple 3.5\" · Internal" : "Apple 3.5\" · External " + std::to_string(bay);
            row.loaded = info.loaded; row.busy = info.motorOn; row.path = info.path;
            row.writeProtected = info.fileWriteProtected;
            drives.push_back(std::move(row));
        }
    }
    // Physical mechanisms, then slots in descending order and drives in
    // ascending order; the 5.25" drives go in front at the end. This is display order, not boot priority.
    // Copy values under the machine lock. Card pointers never survive it;
    // artwork decode/upload and drawing take place afterwards.
    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        for (int slot = SlotBus::kSlotCount - 1; slot >= 0; --slot) {
            auto* card = bus.peripheral(slot);
            if (auto* disk = dynamic_cast<DiskIICard*>(card)) {
                for (int bay = 0; bay < DiskIICard::kDriveCount; ++bay) {
                    DrivePicture row;
                    row.kind = Kind::DiskII; row.slot = slot; row.bay = bay;
                    row.label = "Slot " + std::to_string(slot) + "," + std::to_string(bay + 1) + " · Disk II";
                    if (compact) {
                        row.label = "Slot " + std::to_string(slot) + "," + std::to_string(bay + 1) + " · Disk //c 5.25\"";
                        row.pictureAspect = 0.43f;
                    }
                    row.loaded = disk->isDiskLoaded(bay);
                    row.writeProtected = disk->isFileWriteProtected(bay);
                    row.busy = disk->isMotorOn() && disk->getActiveDrive() == bay;
                    row.path = disk->getDiskPath(bay);
                    drives.push_back(std::move(row));
                }
            } else if (auto* media = dynamic_cast<MountableMediaCard*>(card)) {
                for (int bay = 0; bay < media->bayCount(); ++bay) {
                    const auto info = media->bayInfo(bay);
                    // SmartPort's unassigned unit positions have no drive
                    // yet; configured mechanisms still appear when empty.
                    if (info.kindLabel.empty() && info.typeKey.empty() && !info.loaded) continue;
                    DrivePicture row;
                    row.slot = slot; row.bay = bay;
                    row.kind = rackBayKind(info);
                    if (row.kind == Kind::Floppy35) row.pictureAspect = 0.45f;
                    if (row.kind == Kind::HardDisk) row.pictureAspect = 0.40f;
                    const char* name = row.kind == Kind::Floppy35 ? "UniDisk 3.5\"" :
                                       row.kind == Kind::HardDisk ? "ProDOS HD" : "Drive";
                    // Slot,drive the way ProDOS names a device (S6,D1 → "Slot 6,1").
                    row.label = "Slot " + std::to_string(slot) + "," + std::to_string(bay + 1) + " · " + name;
                    row.loaded = info.loaded; row.busy = info.busy; row.path = info.path;
                    row.writeProtected = info.fileWriteProtected;
                    drives.push_back(std::move(row));
                }
            }
        }
    }
    // The 5.25" drives first (owner, 2026-12-24): what most disks are, and a
    // hard disk or a 3.5" drive in a higher slot used to push them out of view.
    std::stable_partition(drives.begin(), drives.end(),
                          [](const DrivePicture& d) { return d.kind == Kind::DiskII; });
    if (measureUsage) {
        auto state = controller.lockState();
        for (const auto& dev : inspector::devices(state, controller)) {
            if (!dev.loaded() || (!dev.card && !dev.image35)) continue;
            const int slot = dev.card ? dev.card->getSlot() : dev.id >= 500 ? -1 : (dev.id - 100) / 20;
            const int bay = dev.card ? dev.drive : dev.id >= 500 ? dev.id - 500 : (dev.id - 100) % 20;
            const auto path = dev.path();
            const auto row = std::find_if(drives.begin(), drives.end(), [&](const auto& drive) {
                return drive.slot == slot && drive.bay == bay && drive.path == path;
            });
            if (row == drives.end()) continue;
            if (dev.card) measureDriveUse(*row, dev.card->headTrail(bay).take(0));
            if (dev.image35) {
                const auto mountId = dev.image35->mountId();
                measureDriveUse(*row, dev.image35->headTrail().take(mountId));
                if (dev.sony) measureDriveUse(*row, dev.sony->headTrail().take(mountId));
            }
        }
    }
    return drives;
}

} // namespace pom2
