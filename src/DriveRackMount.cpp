// POM2 — GPL-3.0-or-later
#include "DriveRackMount.h"
#include "DriveRackInventory.h"
#include "MediaSource.h"
#include "Settings.h"
#include "SlotBus.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "EmulationController.h"
#include "Memory.h"
#include "MountableMediaCard.h"
#include "StorageCoordinator.h"
#include "Utf8Path.h"
#include <filesystem>

namespace pom2 {
namespace {
// The words a refusal is written in. Whoever reads them is not expected to
// know what a Disk II, a SmartPort or a 2IMG is: say what the FILE is, what
// the DRIVE takes, why that matters, and what to do instead.
std::string quotedName(const std::string& path)
{
    return "\"" + pom2::utf8(pom2::fsPath(path).filename()) + "\"";
}
const char* whatTheFileIs(DiskSlotClass k)
{
    switch (k) {
    case DiskSlotClass::Floppy525: return "a 5.25-inch floppy disk";
    case DiskSlotClass::Sony35:    return "a 3.5-inch disk";
    case DiskSlotClass::Hdv:       return "a hard disk";
    default:                       return "not an Apple II disk image";
    }
}
const char* whatTheDriveTakes(DrivePictureKind k)
{
    switch (k) {
    case DrivePictureKind::DiskII:   return "5.25-inch floppy disks only";
    case DrivePictureKind::Floppy35: return "3.5-inch disks only";
    case DrivePictureKind::HardDisk: return "hard disks only";
    default:                         return "3.5-inch disks and hard disks only";
    }
}
const char* whereItGoes(DiskSlotClass k)
{
    switch (k) {
    case DiskSlotClass::Floppy525: return "a 5.25-inch drive (Disk II)";
    case DiskSlotClass::Sony35:    return "a 3.5-inch drive";
    default:                       return "a hard-disk drive";
    }
}
constexpr const char* kDropOnScreen =
    "drop the file onto the emulator screen instead: POM2 then puts it in a "
    "drive that fits and starts it";
} // namespace

std::string explainUnknownDisk(const std::string& path)
{
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(pom2::fsPath(path), ec);
    std::string size = ec ? std::string() : " (" + std::to_string(bytes / 1024) + " KB)";
    return quotedName(path) + size + " is not a disk image POM2 can read: its "
           "name and size match no Apple II disk format.\n\n"
           "Apple II disk images end in .dsk, .do, .po, .d13, .nib, .nb2 or .woz "
           "(5.25-inch floppies), .po, .2mg, .woz or .moof (3.5-inch disks), or .hdv, "
           ".po or .2mg (hard disks); .2img is another name for .2mg. POM2 also opens "
           "one of those inside a .zip, a .7z or a .gz, ShrinkIt archives (.shk, .sdk, "
           ".bxy), DiskCopy 4.2 images (.dc, .dc42), Applesauce flux captures (.a2r) "
           "and Trackstar images (.app).";
}

bool driveTakes(DrivePictureKind drive, DiskSlotClass kind)
{
    return (drive == DrivePictureKind::DiskII && kind == DiskSlotClass::Floppy525) ||
           (drive == DrivePictureKind::Floppy35 && kind == DiskSlotClass::Sony35) ||
           (drive == DrivePictureKind::HardDisk && kind == DiskSlotClass::Hdv) ||
           (drive == DrivePictureKind::Generic && (kind == DiskSlotClass::Sony35 || kind == DiskSlotClass::Hdv));
}

const DrivePicture* emptyDriveFor(const std::vector<DrivePicture>& drives, DiskSlotClass kind)
{
    // `busy` is not a reason to skip: an empty Disk II spins while the boot
    // PROM waits for a disk, and that is the drive to offer (bug hunt
    // 2026-11-25). An empty drive has nothing to protect.
    for (const auto& d : drives)
        if (!d.loaded && driveTakes(d.kind, kind)) return &d;
    return nullptr;
}

namespace {
enum class MountMode { Empty, Named, Swap };

// Read the current mechanism and occupant after archive extraction. The
// picture that opened a file picker may be several frames old.
bool readDrive(EmulationController& controller, StorageCoordinator& storage,
               DrivePicture& drive, std::string& error)
{
    const int slot = drive.slot;
    const int bay = drive.bay;
    if (slot == -1) {
        if (bay < 0 || bay >= EmulationController::kSony35Drives) {
            error = "This drive is no longer available.";
            return false;
        }
        const auto snapshot = storage.captureDisk35(controller, true);
        const auto& info = snapshot.drives[bay];
        if (!info.connected) {
            error = "This drive is no longer connected.";
            return false;
        }
        drive.kind = DrivePictureKind::Floppy35;
        drive.loaded = info.loaded;
        drive.path = info.path;
        return true;
    }

    auto state = controller.lockState();
    auto* card = state.memory().slotBus().peripheral(slot);
    if (auto* disk = dynamic_cast<DiskIICard*>(card)) {
        if (bay < 0 || bay >= DiskIICard::kDriveCount) {
            error = drive.label + ": a Disk II has drives 1 and 2";
            return false;
        }
        drive.kind = DrivePictureKind::DiskII;
        drive.loaded = disk->isDiskLoaded(bay);
        drive.path = disk->getDiskPath(bay);
        return true;
    }
    if (auto* media = dynamic_cast<MountableMediaCard*>(card)) {
        if (bay < 0 || bay >= media->bayCount()) {
            error = drive.label + ": the card in slot " + std::to_string(slot) + " has " +
                    std::to_string(media->bayCount()) + " drive(s)";
            return false;
        }
        const auto info = media->bayInfo(bay);
        drive.kind = rackBayKind(info);
        if (drive.kind == DrivePictureKind::Generic && !info.acceptsSony35OrHdv) {
            error = "This drive is no longer available.";
            return false;
        }
        drive.loaded = info.loaded;
        drive.path = info.path;
        return true;
    }
    error = drive.label + ": no drive in slot " + std::to_string(slot);
    return false;
}

bool mountDrive(EmulationController& controller, Settings& settings, StorageCoordinator& storage,
                const DrivePicture& requested, const std::string& source, std::string& error,
                MountMode mode, const std::string& bootDisk, DiskSlotClass* fileKind)
{
    error.clear();
    if (fileKind) *fileKind = DiskSlotClass::Unknown;
    // A .zip, a .7z, a .gz or a URL becomes its local image first (MediaSource.h),
    // outside the machine lock; the drive then mounts that file.
    std::string path = source;
    if (needsMediaResolve(source)) {
        const auto got = resolveMediaSource(source, mediaCacheDir());
        if (!got.ok) { error = quotedName(source) + ": " + got.error; return false; }
        path = got.localPath;
    }
    DrivePicture target;
    target.slot = requested.slot;
    target.bay = requested.bay;
    target.label = requested.label;
    if (!readDrive(controller, storage, target, error)) return false;
    if (mode != MountMode::Named && target.kind != requested.kind) {
        error = "The drive type changed. Select the drive again.";
        return false;
    }
    if (mode == MountMode::Empty && target.loaded) {
        error = target.label + " already holds a disk" +
                (target.path.empty() ? std::string() : " (" + quotedName(target.path) + ")") +
                ", and a drive takes one disk at a time.\n\nEject it first "
                "(click the drive, then Eject), or drop your disk onto an empty drive.";
        return false;
    }
    if (mode == MountMode::Swap && (!target.loaded || requested.path != target.path)) {
        error = "The disk changed. Select the drive again.";
        return false;
    }
    if (target.loaded && !bootDisk.empty() && target.path == bootDisk) {
        error = target.label + " holds the disk that was just booted";
        return false;
    }
    // Classification does file I/O, outside the machine lock. Loaders validate
    // the actual payload; a bad image cannot be redirected to another drive.
    const auto kind = classifyDiskForSlot(path);
    if (fileKind) *fileKind = kind;
    if (kind == DiskSlotClass::Unknown) { error = explainUnknownDisk(path); return false; }
    if (!driveTakes(target.kind, kind)) {
        // Why, in the user's terms: a disk fits only a drive of its own kind,
        // as on the real machine.
        error = quotedName(path) + " is " + whatTheFileIs(kind) + ", but " +
                target.label + " takes " + whatTheDriveTakes(target.kind) +
                ". As on a real Apple II, a disk only goes into a drive made "
                "for it.\n\nWhat to do: " + kDropOnScreen + ", or drop it onto " +
                whereItGoes(kind) + ".";
        return false;
    }
    StorageCoordinator::MediaCommandResult result;
    if (target.slot < 0)
        result = storage.mountDisk35(controller, settings, target.bay, path, true);
    else if (target.kind == DrivePictureKind::DiskII)
        result = storage.mountDiskII(controller, settings, target.slot, target.bay, path, false);
    else
        result = storage.mountMediaBay(controller, settings, target.slot, target.bay, path);
    error = result.error;
    return result.ok;
}
} // namespace

bool mountEmptyDrive(EmulationController& controller, Settings& settings,
                     StorageCoordinator& storage, const DrivePicture& target,
                     const std::string& source, std::string& error, DiskSlotClass* fileKind) {
    return mountDrive(controller, settings, storage, target, source, error,
                      MountMode::Empty, {}, fileKind);
}

bool mountNamedDrive(EmulationController& controller, StorageCoordinator& storage,
                     int slot, int bay, const std::string& path, std::string& error,
                     const std::string& bootDisk)
{
    if (slot < 1 || slot >= SlotBus::kSlotCount) {
        error = "No drive in slot " + std::to_string(slot);
        return false;
    }
    DrivePicture target;
    target.slot = slot;
    target.bay = bay;
    target.label = "S" + std::to_string(slot) + ",D" + std::to_string(bay + 1);
    // Skip immediate settings writes. Normal shutdown still saves the
    // mounted paths, just as it does for the positional boot disk.
    Settings transient;
    transient.setReadOnly(true);
    return mountDrive(controller, transient, storage, target, path, error,
                      MountMode::Named, bootDisk, nullptr);
}

bool remountDrive(EmulationController& controller, Settings& settings,
                  StorageCoordinator& storage, int slot, int bay,
                  const std::string& held, const std::string& image,
                  std::string& error)
{
    DrivePicture target;
    target.slot = slot;
    target.bay = bay;
    target.label = slot < 0 ? "3.5-inch drive " + std::to_string(bay + 1)
                            : "S" + std::to_string(slot) + ",D" + std::to_string(bay + 1);
    if (!readDrive(controller, storage, target, error)) return false;
    // Swap: refused when the drive took another disk in the meantime.
    target.path = held;
    return swapRackDisk(controller, settings, storage, target, image, error);
}

bool swapRackDisk(EmulationController& controller, Settings& settings,
                  StorageCoordinator& storage, const DrivePicture& target,
                  const std::string& path, std::string& error)
{
    // Keep the existing persistence policy for slot cards. The //c Plus
    // stages the new image in mount35 before releasing the outgoing disk.
    Settings transient;
    transient.setReadOnly(true);
    return mountDrive(controller, target.slot < 0 ? settings : transient, storage,
                      target, path, error, MountMode::Swap, {}, nullptr);
}

} // namespace pom2
