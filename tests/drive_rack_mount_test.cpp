// POM2 — GPL-3.0-or-later
#include "TestTempPath.h"
#include "DriveRackMount.h"
#include "DriveRackInventory.h"
#include "SystemProfile.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "FloppySoundDevice.h"
#include "LironCard.h"
#include "Memory.h"
#include "ProDOSHardDiskCard.h"
#include "Settings.h"
#include "SmartPort35Unit.h"
#include "SmartPortCard.h"
#include "SmartPortHdvUnit.h"
#include "StorageCoordinator.h"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

int main() {
    namespace fs = std::filesystem;
    const auto scratch = pom2test::tempDir() / ("pom2_rack_mount_" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(scratch);
    auto image = [&](const char* name, std::size_t bytes) {
        const auto path = scratch / name;
        std::ofstream file(path, std::ios::binary);
        std::vector<char> contents(bytes, 0);
        file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        assert(file.good());
        return path.string();
    };
    const auto floppy = image("one.dsk", 143360), other = image("two.dsk", 143360);
    const auto floppy35 = image("disk35.po", 819200), hd = image("small.hdv", 16384);
    {
        EmulationController controller;
        pom2::Settings settings;
        settings.setReadOnly(true);
        pom2::StorageCoordinator storage;
        {
            auto state = controller.lockState();
            auto& bus = state.memory().slotBus();
            bus.plug(4, std::make_unique<DiskIICard>(4));
            bus.plug(6, std::make_unique<DiskIICard>(6));
            bus.plug(7, std::make_unique<ProDOSHardDiskCard>(7));
            auto smart = std::make_unique<pom2::SmartPortCard>(5);
            smart->setUnit(0, std::make_unique<pom2::SmartPort35Unit>());
            smart->setUnit(1, std::make_unique<pom2::SmartPortHdvUnit>());
            bus.plug(5, std::move(smart));
        }
        const auto mode = controller.getMode();
        pom2::DrivePicture target;
        target.slot = 4; target.bay = 1; target.kind = pom2::DrivePictureKind::DiskII;
        std::string error;
        DiskSlotClass fileKind = DiskSlotClass::Unknown;
        assert(!pom2::mountEmptyDrive(controller, settings, storage, target, hd, error, &fileKind));
        assert(!error.empty());
        // The refusal knows what the file is, and the drive that takes it.
        assert(fileKind == DiskSlotClass::Hdv);
        {
            std::vector<pom2::DrivePicture> drives(4);
            drives[0].kind = pom2::DrivePictureKind::DiskII;   drives[0].slot = 6;
            drives[1].kind = pom2::DrivePictureKind::Floppy35; drives[1].slot = 5;
            drives[2].kind = pom2::DrivePictureKind::HardDisk; drives[2].slot = 7; drives[2].loaded = true;
            drives[3].kind = pom2::DrivePictureKind::Generic;  drives[3].slot = 2;
            drives[0].busy = true;   // spinning empty, as the boot PROM leaves it: still offered
            assert(pom2::emptyDriveFor(drives, DiskSlotClass::Floppy525) == &drives[0]);
            assert(pom2::driveTakes(pom2::DrivePictureKind::DiskII, DiskSlotClass::Floppy525));
            assert(!pom2::driveTakes(pom2::DrivePictureKind::Floppy35, DiskSlotClass::Floppy525));
            assert(pom2::driveTakes(pom2::DrivePictureKind::Generic, DiskSlotClass::Hdv));
            assert(pom2::emptyDriveFor(drives, DiskSlotClass::Sony35) == &drives[1]);
            assert(pom2::emptyDriveFor(drives, DiskSlotClass::Hdv) == &drives[3]);   // the loaded one is skipped
            drives[3].loaded = true;
            assert(pom2::emptyDriveFor(drives, DiskSlotClass::Hdv) == nullptr);
            assert(pom2::emptyDriveFor(drives, DiskSlotClass::Unknown) == nullptr);
        }
        assert(pom2::mountEmptyDrive(controller, settings, storage, target, floppy, error));
        // Target the second drive on a non-primary card; no reboot or auto-route.
        assert(controller.getMode() == mode);
        {
            auto state = controller.lockState();
            auto& bus = state.memory().slotBus();
            auto* disk4 = dynamic_cast<DiskIICard*>(bus.peripheral(4));
            auto* disk6 = dynamic_cast<DiskIICard*>(bus.peripheral(6));
            assert(!disk4->isDiskLoaded(0) && disk4->getDiskPath(1) == floppy);
            assert(!disk6->isDiskLoaded(0) && !disk6->isDiskLoaded(1));
        }
        // A stale "empty" snapshot never permits replacing a now-loaded disk.
        assert(!pom2::mountEmptyDrive(controller, settings, storage, target, other, error));
        assert(settings.getString("disk_path_slot4_drive2", "") == floppy);
        // The refusal says why, in the user's words, and what to do instead.
        assert(error.find("already holds a disk") != std::string::npos &&
               error.find("Eject it first") != std::string::npos);
        assert(error.find("one.dsk") != std::string::npos); // current disk, not stale picker path
        const auto drives = pom2::captureDriveRack(controller, storage, pom2::SystemProfile::AppleIIe, true);
        // The 5.25" drives first, whatever slot a hard disk stands in.
        assert(drives.size() >= 6 && drives.front().slot == 6 && drives[4].slot == 7);
        for (std::size_t i = 0; i < drives.size(); ++i)
            assert((drives[i].kind == pom2::DrivePictureKind::DiskII) == (i < 4));
        const auto& last = drives[3];
        assert(last.slot == 4 && last.bay == 1 && last.path == floppy && last.loaded);
        assert(!pom2::mountNamedDrive(controller, storage, 4, 1, other, error, floppy));
        assert(error.find("just booted") != std::string::npos);
        assert(!pom2::mountNamedDrive(controller, storage, 4, 1, hd, error));
        assert(!pom2::mountNamedDrive(controller, storage, 4, 2, other, error));
        assert(!pom2::mountNamedDrive(controller, storage, -1, 0, floppy35, error));
        assert(pom2::mountNamedDrive(controller, storage, 4, 1, other, error));
        assert(!pom2::swapRackDisk(controller, settings, storage, last, floppy, error));
        assert(controller.getMode() == mode);
        assert(pom2::captureDriveRack(controller, storage, pom2::SystemProfile::AppleIIe)[3].path == other);

        target.slot = 5; target.bay = 0; target.kind = pom2::DrivePictureKind::Floppy35;
        target.label = "Slot 5,1 · UniDisk 3.5\"";
        assert(!pom2::mountEmptyDrive(controller, settings, storage, target, floppy, error));
        assert(error.find("\"one.dsk\" is a 5.25-inch floppy disk") != std::string::npos &&
               error.find("takes 3.5-inch disks only") != std::string::npos &&
               error.find("drop the file onto the emulator screen") != std::string::npos &&
               error.find("a 5.25-inch drive (Disk II)") != std::string::npos);
        const auto junk = image("notes.txt", 1000);
        assert(!pom2::mountEmptyDrive(controller, settings, storage, target, junk, error));
        assert(error.find("is not a disk image POM2 can read") != std::string::npos &&
               error.find(".zip") != std::string::npos);
        assert(pom2::mountEmptyDrive(controller, settings, storage, target, floppy35, error));
        target.bay = 1; target.kind = pom2::DrivePictureKind::HardDisk;
        assert(pom2::mountEmptyDrive(controller, settings, storage, target, hd, error));
        // Reconfigured mechanism: refuse to target the replacement as an old drive.
        target.slot = 7; target.bay = 0; target.kind = pom2::DrivePictureKind::DiskII;
        assert(!pom2::mountEmptyDrive(controller, settings, storage, target, other, error));
        target.kind = pom2::DrivePictureKind::HardDisk; target.bay = 1;
        assert(!pom2::mountEmptyDrive(controller, settings, storage, target, hd, error)); // image already mounted
        const auto hd2 = image("second.hdv", 16384);
        assert(pom2::mountEmptyDrive(controller, settings, storage, target, hd2, error));
        {
            auto state = controller.lockState();
            auto* card = dynamic_cast<ProDOSHardDiskCard*>(state.memory().slotBus().peripheral(7));
            assert(!card->bayInfo(0).loaded && card->bayInfo(1).path == hd2);
        }
    }
    // An empty Liron unit takes a 3.5" OR an HDV, chosen by the file. Its
    // label ("…or SmartPort HD") used to make the rack call it a hard disk
    // and refuse every 800K image.
    {
        EmulationController controller;
        pom2::Settings settings;
        settings.setReadOnly(true);
        pom2::StorageCoordinator storage;
        {
            auto state = controller.lockState();
            state.memory().slotBus().plug(2, std::make_unique<pom2::LironCard>(2));
            auto* liron = dynamic_cast<pom2::LironCard*>(state.memory().slotBus().peripheral(2));
            assert(liron->bayInfo(0).acceptsSony35OrHdv);
        }
        // The 3.5" click: a Liron bay had no sound path at all (bug hunt
        // 2026-10-16). Counted on the 3.5" source's queue. Needs the bundled
        // MAME samples to make a sound. A CI runner can open a real (or null)
        // audio device whose callback drains that queue under our feet, so
        // the source leaves the mixer first: `mixSources` holds the same
        // mutex for the whole callback, so nothing drains it after this.
        controller.audio().removeSource(&controller.floppySound35());
        std::string samples;
        for (const char* d : {"roms/floppy_samples", "../roms/floppy_samples",
                              "../../roms/floppy_samples"})
            if (fs::is_directory(d)) { samples = d; break; }
        const bool clicks = !samples.empty() &&
            controller.floppySound35().loadSamples(samples,
                FloppySoundDevice::FormFactor::FF35);
        const auto queued = [&] { return controller.floppySound35().queuedCommandCount(); };
        pom2::DrivePicture target;
        target.slot = 2; target.bay = 0; target.kind = pom2::DrivePictureKind::Generic;
        std::string error;
        assert(!pom2::mountEmptyDrive(controller, settings, storage, target, floppy, error));
        const int beforeInsert = queued();
        assert(pom2::mountEmptyDrive(controller, settings, storage, target, floppy35, error));
        if (clicks) assert(queued() == beforeInsert + 1 && "a 3.5\" insert in a Liron bay was silent");
        target.bay = 1;
        const auto hd3 = image("liron.hdv", 16384);
        const int beforeHd = queued();
        const bool hdOk = pom2::mountEmptyDrive(controller, settings, storage, target, hd3, error);
        if (!hdOk) std::fprintf(stderr, "liron hdv: %s\n", error.c_str());
        assert(hdOk);
        if (clicks) assert(queued() == beforeHd && "an HDV in a Liron bay clicked like a floppy");
        {
            auto state = controller.lockState();
            auto* liron = dynamic_cast<pom2::LironCard*>(state.memory().slotBus().peripheral(2));
            assert(liron->bayInfo(0).loaded && liron->bayInfo(0).path == floppy35);
            assert(!liron->bayInfo(0).acceptsSony35OrHdv);
            assert(liron->bayInfo(1).loaded && liron->bayInfo(1).path == hd3);
        }
        // A Liron bay's label changes when media is loaded. CLI and UI
        // must agree on the mechanism even without a SmartPort type key.
        const auto rack = pom2::captureDriveRack(controller, storage, pom2::SystemProfile::AppleIIe);
        assert(rack.size() >= 3 && rack[0].kind == pom2::DrivePictureKind::Floppy35);
        assert(pom2::disksOutsideSlots(rack) == 0);   // two disks loaded, in slot 2
        assert(rack[1].kind == pom2::DrivePictureKind::HardDisk);
        assert(rack[2].kind == pom2::DrivePictureKind::Generic);
        assert(!pom2::mountNamedDrive(controller, storage, 2, 0, hd, error));
        assert(!pom2::mountNamedDrive(controller, storage, 2, 1, floppy35, error));
        const int beforeEject = queued();
        assert(storage.ejectMediaBay(controller, settings, 2, 0).ok);
        if (clicks) assert(queued() == beforeEject + 1 && "a 3.5\" eject from a Liron bay was silent");
        if (!clicks) std::puts("note: no floppy samples, 3.5\" click not checked");
    }
    {
        EmulationController controller;
        pom2::Settings settings;
        settings.setReadOnly(true);
        pom2::StorageCoordinator storage;
        std::string error;
        const auto rack = [&] {
            return pom2::captureDriveRack(controller, storage, pom2::SystemProfile::AppleIIcPlus);
        };
        const auto empty = rack();
        assert(!empty.empty() && empty.front().slot == -1 && empty.front().bay == 0);
        assert(pom2::mountEmptyDrive(controller, settings, storage, empty.front(), floppy35, error));
        const auto original = rack().front();
        assert(original.loaded && original.path == floppy35);
        // A setup link names a drive by slot: File ▸ Copy link counts this
        // disk among those left out, and the empty drive before did not count.
        assert(pom2::disksOutsideSlots(empty) == 0 && pom2::disksOutsideSlots(rack()) == 1);
        assert(!pom2::swapRackDisk(controller, settings, storage, original, floppy, error));
        assert(!pom2::swapRackDisk(controller, settings, storage, original, "missing.zip", error));
        assert(rack().front().path == floppy35 && rack().front().loaded);
        const auto next = image("next35.po", 819200);
        assert(pom2::swapRackDisk(controller, settings, storage, original, next, error));
        assert(!pom2::swapRackDisk(controller, settings, storage, original, floppy35, error));
        assert(rack().front().path == next);
    }
    fs::remove_all(scratch);
}
