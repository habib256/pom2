// StorageCoordinator_Diversions.cpp — the settings keys follow a disk that
// began saving to a copy beside its image.
//
// A mounted image another program rewrites is left alone, and the guest's
// disk goes to a `.guest-…` sibling from then on (MediaAutosave.h, "External
// change"). Every remount — a slot rebuild, a machine switch, the next
// launch — must open that sibling, and the next launch opens what the
// settings keys name. Two writers missed it: the quit-time commit of the
// //c+ on-board 3.5" drives read the drive's path before its own commit
// diverted it, and a diversion the background autosave found reached no key
// until the next Apply or clean quit, so a crash relaunched on the other
// program's file and the guest's next saves went into it. Own translation
// unit for the file-size ratchet: StorageCoordinator.cpp is a god-object
// already.

#include "StorageCoordinator.h"

#include "Disk35Image.h"
#include "EmulationController.h"
#include "Memory.h"
#include "Settings.h"

#include <array>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>

namespace pom2 {

void StorageCoordinator::persistMediaDiversions(EmulationController& controller,
                                                Settings& settings) const
{
    RebuildSnapshot snapshot;
    std::array<std::string, EmulationController::kSony35Drives> onboard{};
    {
        auto state = controller.lockState();
        snapshot = captureRebuildSnapshot(state.memory().slotBus());
        for (int drive = 0; drive < EmulationController::kSony35Drives; ++drive) {
            const Disk35Image& image = controller.disk35(drive);
            // A diverted drive only: the mount and the eject write the key of
            // every other one, and a session's own copy names no file.
            if (image.isLoaded() && !image.isSessionMedia() &&
                image.persistedPath() != image.path())
                onboard[static_cast<std::size_t>(drive)] = image.persistedPath();
        }
    }
    // The keys an Apply writes, from the same snapshot, with the same
    // exclusions (an auto-plugged card, a host folder).
    persistRebuildSettings(settings, snapshot);
    for (int drive = 0; drive < EmulationController::kSony35Drives; ++drive) {
        const std::string& copy = onboard[static_cast<std::size_t>(drive)];
        // The prefix the restore reads (MainWindow.cpp), so the key guard
        // sees one key on both sides.
        if (!copy.empty())
            settings.setString("disk35_path_" + std::to_string(drive + 1), copy);
    }
    (void)settings.save();
}

bool StorageCoordinator::commitOnboardDisk35(EmulationController& controller,
                                             std::string& error) const
{
    error.clear();
    // Two-phase, as every 3.5" save: the capture is a memcpy under the lock,
    // the 800 KB write and its fsyncs happen with it released.
    std::array<Disk35Image::PendingWriteBack, EmulationController::kSony35Drives> pending{};
    {
        std::lock_guard<pom2::StateMutex> lk(controller.stateMutex());
        for (int drive = 0; drive < EmulationController::kSony35Drives; ++drive)
            pending[static_cast<std::size_t>(drive)] = controller.disk35(drive).takeWriteBack();
    }
    for (int drive = 0; drive < EmulationController::kSony35Drives; ++drive) {
        auto& capture = pending[static_cast<std::size_t>(drive)];
        if (!capture.valid) continue;
        const std::string path = capture.path;
        const std::uint64_t lineage = capture.lineage;
        std::string commitError, divertedTo;
        const bool ok = Disk35Image::commitWriteBack(std::move(capture), commitError, &divertedTo);
        std::lock_guard<pom2::StateMutex> lk(controller.stateMutex());
        Disk35Image& image = controller.disk35(drive);
        if (ok) {
            // The commit that found the image changed is often this one (a
            // quit within a second of the guest's last write, before the
            // autosave ran). Told nothing, the drive went on naming the image,
            // and the quit wrote that into `disk35_path_N`.
            image.noteDiversionFor(lineage, divertedTo);
            continue;
        }
        // The file is untouched (atomic replace); the writes stay in the
        // drive for a later save — only on the mount they came from.
        (void)image.restoreDirtyFor(lineage);
        if (!error.empty()) error += "; ";
        error += path + ": " + commitError;
    }
    return error.empty();
}

}  // namespace pom2
