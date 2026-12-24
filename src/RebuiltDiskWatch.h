// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "MediaAutosave.h"
#include "MediaMount.h"
#include <functional>
#include <string>
#include <vector>

class EmulationController;

namespace pom2 {
class Settings;
class StorageCoordinator;

/// Which mounted images another program has just rewritten: the assembler
/// that rebuilds the disk you are testing. Requested for GROUiK (French
/// Touch), who assembles in an editor and wants each build started at once.
///
/// Policy only: no thread, no clock, no lock. The caller polls it a few
/// times a second with `mountedImageLocations`.
///  - A file is taken as finished when two polls in a row find the same date
///    and size, so an image still being written is not mounted half made.
///  - Several disks written by one build come out together, once.
///  - A file that is gone or empty is a build in progress: waited for.
///  - POM2's own saves are not a rebuild (`isOwnMediaWrite`).
///  - A file rewritten with the same bytes IS one: the build was run again.
class RebuiltDiskWatch {
public:
    using Stamp = std::function<MediaFileStamp(const std::string&)>;
    /// True: this process wrote the file as it stands.
    using Own = std::function<bool(const std::string&, const MediaFileStamp&)>;

    RebuiltDiskWatch();                        ///< the real files
    RebuiltDiskWatch(Stamp stamp, Own own);    ///< tests

    /// The images to put back in their drives now. A disk seen for the first
    /// time is only noted, as it stands.
    std::vector<MountedImageLocation> poll(const std::vector<MountedImageLocation>& mounted);
    /// Start again from the files as they stand at the next poll.
    void reset() { entries_.clear(); }

private:
    struct Entry {
        MountedImageLocation where;
        MediaFileStamp taken;   ///< the version in the drive
        MediaFileStamp seen;    ///< the version of the last poll
    };
    std::vector<Entry> entries_;
    Stamp stamp_;
    Own own_;
};

/// Put each rebuilt image back in its own drive, then restart the machine:
/// on the first rebuilt disk its controller can boot, else on drive 1 of that
/// controller, else through the ROM's own scan. What the guest had written to
/// the old version goes to a copy beside the image, as for any image changed
/// under a mount (MediaAutosave.h). False, the machine left as it was, when
/// an image cannot be mounted: `error` says which and why. UI thread only.
bool restartOnRebuiltDisks(EmulationController& controller, Settings& settings,
                           StorageCoordinator& storage,
                           const std::vector<MountedImageLocation>& rebuilt,
                           std::string& error);
} // namespace pom2
