// SPDX-License-Identifier: GPL-3.0-or-later
#include "RebuiltDiskWatch.h"
#include <algorithm>
#include <utility>

namespace pom2 {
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
            // The writer can recreate the same stamp, especially on FAT.
            // Neither the quiet interval nor the lock timeout spans a gap.
            e.quiet = 0;
            if (e.missing < kMissingPolls) { ++e.missing; writing = true; }
        } else if (now.sameTimeAndSize(e.taken)) {
            e.seen = now;
            e.quiet = e.missing = 0;
        } else if (own_(file, now)) {
            e.taken = e.seen = now;
            e.quiet = e.missing = 0;
        } else {
            e.missing = 0;
            if (!now.sameTimeAndSize(e.seen)) e.quiet = 0;
            if (e.quiet < kLockedPolls) ++e.quiet;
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

} // namespace pom2
