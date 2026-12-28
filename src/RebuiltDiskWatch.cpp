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

RebuiltDiskWatch::RebuiltDiskWatch(Stamp stamp, Own own, Readable readable)
    : stamp_(std::move(stamp)), own_(std::move(own)), readable_(std::move(readable)) {}

std::vector<MountedImageLocation>
RebuiltDiskWatch::poll(const std::vector<MountedImageLocation>& mounted, bool offer)
{
    std::vector<Entry> next;
    std::vector<std::size_t> ready;
    bool writing = false;
    for (const auto& where : mounted) {
        const std::string& file = where.image();
        const MediaFileStamp now = stamp_(file);
        const auto it = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& e) {
            return e.where.slot == where.slot && e.where.bay == where.bay && e.where.image() == file;
        });
        if (it == entries_.end()) {
            // No file at the first look (a host folder, a file being replaced):
            // it holds nobody up, and counts as rebuilt if it appears.
            next.push_back({where, now, now, 0, now.known ? 0 : kMissingPolls});
            continue;
        }
        Entry e = *it;
        e.where = where;                          // `path` may have moved to the copy
        if (!now.known || now.size == 0) {
            if (e.missing < kMissingPolls) { ++e.missing; writing = true; }
        } else if (now.sameTimeAndSize(e.taken)) {
            e.seen = now;
            e.quiet = e.missing = 0;
        } else if (own_(file, now)) {
            e.taken = e.seen = now;
            e.quiet = e.missing = 0;
        } else {
            e.missing = 0;
            e.quiet = now.sameTimeAndSize(e.seen) ? e.quiet + 1 : 1;
            e.seen = now;
            if (e.quiet >= kQuietPolls && (e.quiet >= kLockedPolls || readable_(file)))
                ready.push_back(next.size());
            else
                writing = true;
        }
        next.push_back(std::move(e));
    }
    entries_ = std::move(next);
    std::vector<MountedImageLocation> out;
    if (writing || !offer) return out;            // one build, one restart
    for (const std::size_t i : ready) {
        entries_[i].taken = entries_[i].seen;     // offered once, mounted or not
        entries_[i].quiet = 0;
        out.push_back(entries_[i].where);
    }
    return out;
}

std::vector<MountedImageLocation>
RebuiltDiskWatch::changed(const std::vector<MountedImageLocation>& mounted)
{
    poll(mounted, /*offer=*/false);
    std::vector<MountedImageLocation> out;
    for (const Entry& e : entries_)
        if (!e.missing && e.seen.known && e.seen.size && !e.seen.sameTimeAndSize(e.taken))
            out.push_back(e.where);
    return out;
}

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
