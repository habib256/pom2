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
///  - A file is taken as finished after `kQuietPolls` consecutive polls with the same nonempty stamp:
///    a build is often several tools, each writing the image in its turn.
///  - Several disks written by one build come out together, once.
///  - A file that is gone, empty or locked is a build in progress: waited for.
///    The other disks wait with it for `kMissingPolls` at most.
///  - The file followed is the image the user mounted, also once the guest's
///    saves have moved to a copy beside it.
///  - POM2's own saves are not a rebuild (`isOwnMediaWrite`).
///  - A file rewritten with the same bytes IS one: the build was run again.
/// Only the date and the size are read: a tool that restores the old date, or
/// two builds inside one tick of a coarse clock (2 s on FAT), are not seen.
class RebuiltDiskWatch {
public:
    using Stamp = std::function<MediaFileStamp(const std::string&)>;
    /// True: this process wrote the file as it stands.
    using Own = std::function<bool(const std::string&, const MediaFileStamp&)>;

    /// False: the file cannot be opened now (its writer or a scanner holds it).
    using Readable = std::function<bool(const std::string&)>;

    static constexpr int kQuietPolls = 4;      ///< at the caller's 4 Hz, a second
    static constexpr int kMissingPolls = 8;
    static constexpr int kLockedPolls = 40;    ///< then offered, so that the refusal is shown

    RebuiltDiskWatch();                                          ///< the real files
    RebuiltDiskWatch(Stamp stamp, Own own, Readable readable);   ///< tests

    /// The images to put back in their drives now. A disk seen for the first
    /// time is only noted, as it stands.
    /// `offer` false: only keep up with the files; what changed stays to offer.
    std::vector<MountedImageLocation> poll(const std::vector<MountedImageLocation>& mounted, bool offer = true);
    /// Every image that is no longer the version in its drive, without waiting
    /// for its writer: the user has asked for a restart now.
    std::vector<MountedImageLocation> changed(const std::vector<MountedImageLocation>& mounted);
    /// Start again from the files as they stand at the next poll.
    void reset() { entries_.clear(); }

private:
    struct Entry {
        MountedImageLocation where;
        MediaFileStamp taken;   ///< the version in the drive
        MediaFileStamp seen;    ///< the version of the last poll
        int quiet = 0;          ///< consecutive sightings of the pending nonempty version
        int missing = 0;        ///< polls in a row without a file
    };
    std::vector<Entry> entries_;
    Stamp stamp_;
    Own own_;
    Readable readable_;
};

/// Put each rebuilt image back in its own drive, then restart the machine as it
/// was last started: on the slot booted by hand if any, else on the rebuilt disk
/// in the highest slot (the ROM's order) that its controller can boot, else on
/// that controller's drive 1, else through the ROM's own scan. What the guest had written to
/// the old version goes to a copy beside the image, as for any image changed
/// under a mount (MediaAutosave.h). False, with no restart, when an image is
/// refused: `error` says which and why. All are read before the first is
/// mounted, so an unfinished one changes no drive. `rebuilt` may be empty: the
/// restart alone. `beforeBoot` is called once the disks are in and before the
/// machine starts on them, without the lock. UI thread only.
bool restartOnRebuiltDisks(EmulationController& controller, Settings& settings,
                           StorageCoordinator& storage,
                           const std::vector<MountedImageLocation>& rebuilt,
                           std::string& error, const std::function<void()>& beforeBoot = {});
} // namespace pom2
