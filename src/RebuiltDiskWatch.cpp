// SPDX-License-Identifier: GPL-3.0-or-later
#include "RebuiltDiskWatch.h"
#include "Block512Backing.h"
#include "Debugger.h"
#include "Disk35Image.h"
#include "DiskImage.h"
#include "DriveRackMount.h"
#include "EmulationController.h"
#include "MediaBoot.h"
#include "Utf8Path.h"
#include <algorithm>
#include <cstdio>
#include <memory>
#include <utility>

namespace pom2 {

namespace {
bool canOpen(const std::string& path)
{
    std::FILE* f = fopenUtf8(path, "rb");
    if (f) std::fclose(f);
    return f != nullptr;
}

/// Read the whole image as its drive would, into a drive nobody uses.
bool loads(const std::string& path, std::string& error)
{
    switch (classifyDiskForSlot(path)) {
    case DiskSlotClass::Floppy525: {
        const auto image = std::make_unique<DiskImage>();
        if (image->loadFile(path)) return true;
        error = image->getLastError();
        return false;
    }
    case DiskSlotClass::Sony35: {
        const auto image = std::make_unique<Disk35Image>();
        if (image->loadFile(path)) return true;
        error = image->lastError();
        return false;
    }
    case DiskSlotClass::Hdv: {
        const auto image = std::make_unique<Block512Backing>();
        if (image->loadImage(path)) return true;
        error = image->lastError();
        return false;
    }
    default:
        error = explainUnknownDisk(path);
        return false;
    }
}
}  // namespace

RebuiltDiskWatch::RebuiltDiskWatch()
    : RebuiltDiskWatch([](const std::string& path) { return stampMediaFile(path, /*withHash=*/false); },
                       isOwnMediaWrite, canOpen) {}

bool restartOnRebuiltDisks(EmulationController& controller, Settings& settings,
                           StorageCoordinator& storage,
                           const std::vector<MountedImageLocation>& rebuilt, std::string& error,
                           const std::function<void()>& beforeBoot)
{
    error.clear();
    // One disk needs no rehearsal: its mount refuses it and changes nothing.
    if (rebuilt.size() > 1)
        for (const auto& disk : rebuilt)
            if (!loads(disk.image(), error)) return false;
    const int startedFrom = controller.lastBootSlot();
    for (const auto& disk : rebuilt)
        if (!remountDrive(controller, settings, storage, disk.slot, disk.bay, disk.path, disk.image(), error))
            return false;
    {
        // "Let the first N passes" counts from the start of the program.
        auto state = controller.lockState();
        controller.debugger().resetPassCounts();
    }
    if (beforeBoot) beforeBoot();
    std::string refused;
    if (startedFrom > 0 && bootMountedMedia(controller, startedFrom, 0, refused)) return true;
    auto order = rebuilt;
    std::stable_sort(order.begin(), order.end(),
                     [](const auto& a, const auto& b) { return a.slot > b.slot; });
    for (const auto& disk : order)
        if (bootMountedMedia(controller, disk.slot, disk.bay, refused)) return true;
    if (!order.empty() && order.front().bay != 0 && bootMountedMedia(controller, order.front().slot, 0, refused)) return true;
    controller.coldBoot();
    controller.resumeAfterBoot();
    return true;
}
} // namespace pom2
