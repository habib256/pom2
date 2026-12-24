// SPDX-License-Identifier: GPL-3.0-or-later
#include "RebuiltDiskWatch.h"
#include "DriveRackMount.h"
#include "EmulationController.h"
#include "MediaBoot.h"
#include <algorithm>
#include <utility>

namespace pom2 {

RebuiltDiskWatch::RebuiltDiskWatch()
    : RebuiltDiskWatch([](const std::string& path) { return stampMediaFile(path, /*withHash=*/false); },
                       isOwnMediaWrite) {}

RebuiltDiskWatch::RebuiltDiskWatch(Stamp stamp, Own own)
    : stamp_(std::move(stamp)), own_(std::move(own)) {}

std::vector<MountedImageLocation>
RebuiltDiskWatch::poll(const std::vector<MountedImageLocation>& mounted)
{
    std::vector<Entry> next;
    std::vector<std::size_t> ready;
    bool writing = false;
    for (const auto& where : mounted) {
        const MediaFileStamp now = stamp_(where.path);
        const auto it = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& e) {
            return e.where.slot == where.slot && e.where.bay == where.bay && e.where.path == where.path;
        });
        if (it == entries_.end()) {
            // A host folder, a session's embedded copy: no file, nothing to watch.
            if (now.known) next.push_back({where, now, now});
            continue;
        }
        Entry e = *it;
        if (!now.known || now.size == 0) {
            writing = true;                       // between two versions
        } else if (now.sameTimeAndSize(e.taken)) {
            e.seen = now;
        } else if (own_(where.path, now)) {
            e.taken = e.seen = now;
        } else {
            if (now.sameTimeAndSize(e.seen)) ready.push_back(next.size());
            else writing = true;
            e.seen = now;
        }
        next.push_back(std::move(e));
    }
    entries_ = std::move(next);
    std::vector<MountedImageLocation> out;
    if (writing) return out;                      // one build, one restart
    for (const std::size_t i : ready) {
        entries_[i].taken = entries_[i].seen;     // offered once, mounted or not
        out.push_back(entries_[i].where);
    }
    return out;
}

bool restartOnRebuiltDisks(EmulationController& controller, Settings& settings,
                           StorageCoordinator& storage,
                           const std::vector<MountedImageLocation>& rebuilt, std::string& error)
{
    error.clear();
    if (rebuilt.empty()) return false;
    for (const auto& disk : rebuilt)
        if (!remountDrive(controller, settings, storage, disk.slot, disk.bay, disk.path, error)) return false;
    std::string refused;
    for (const auto& disk : rebuilt)
        if (bootMountedMedia(controller, disk.slot, disk.bay, refused)) return true;
    if (rebuilt.front().bay != 0 && bootMountedMedia(controller, rebuilt.front().slot, 0, refused)) return true;
    controller.coldBoot();
    controller.resumeAfterBoot();
    return true;
}
} // namespace pom2
