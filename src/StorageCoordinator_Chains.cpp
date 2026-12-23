// POM2 — GPL-3.0-or-later
// StorageCoordinator_Chains.cpp — the storage chains grown on 2026-09-11:
// the length of a chain the user sizes (the Liron's 2/4/6/8 units on its
// SmartPort bus), and the ProDOS HD card's drive 2. Own translation unit for
// the file-size ratchet: StorageCoordinator.cpp is a god-object already, and
// what it keeps of these is one call per site.

#include "StorageCoordinator.h"

#include "EmulationController.h"
#include "LironCard.h"
#include "MediaNotch.h"
#include "MediaWritePolicy.h"
#include "MountableMediaCard.h"
#include "ProDOSHardDiskCard.h"
#include "SmartPortCard.h"
#include "Settings.h"
#include "RewindBuffer.h"
#include "SlotBus.h"
#include "Utf8Path.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace pom2 {

namespace {
StorageCoordinator::MediaCommandResult commandError(std::string error)
{
    StorageCoordinator::MediaCommandResult r;
    r.ok = false;
    r.error = std::move(error);
    return r;
}
}  // namespace

// ── Keys ─────────────────────────────────────────────────────────────────

std::string StorageCoordinator::bayCountKey(int slot)
{
    // The generic keyspace of the card's bays (`media_slotN_bayK_*`), so a
    // card never answers under two names.
    return "media_slot" + std::to_string(slot) + "_bays";
}

// ── The Liron as a boot target ───────────────────────────────────────────

int StorageCoordinator::lironSlot(const SlotBus& bus)
{
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot)
        if (dynamic_cast<const LironCard*>(bus.peripheral(slot))) return slot;
    return -1;
}

int StorageCoordinator::hardDiskBaySlot(SlotBus& bus)
{
    if (const int liron = lironSlot(bus); liron >= 0) return liron;
    // From slot 7 down, as the autostart scans; slot 3 last, its firmware being
    // masked at reset on a //e.
    for (int n = 0; n < SlotBus::kSlotCount - 1; ++n) {
        static constexpr int kOrder[SlotBus::kSlotCount - 1] = {7, 6, 5, 4, 2, 1, 3};
        const int slot = kOrder[n];
        auto* card = bus.peripheral(slot);
        if (card && !dynamic_cast<ProDOSBlockCard*>(card) && !dynamic_cast<SmartPortCard*>(card) &&
            dynamic_cast<MountableMediaCard*>(card) && !card->blockBackings().empty())
            return slot;
    }
    return -1;
}

std::optional<StorageCoordinator::RoutedMediaCommandResult>
StorageCoordinator::mountDisk35OnLiron(EmulationController& controller,
                                       Settings& settings, int drive,
                                       const std::string& path) const
{
    RoutedMediaCommandResult result;
    int slot = -1;
    {
        auto state = controller.lockState();
        const auto& bus = state.memory().slotBus();
        if (!topology(bus).primarySmartPort) slot = lironSlot(bus);
    }
    if (slot < 0) return std::nullopt;
    // The generic bay command does the rest: the outgoing medium's flush off
    // the lock, the mount, the `media_slotN_bayK_*` keys, the rewind ring.
    const auto mounted = mountMediaBay(controller, settings, slot, drive, path);
    result.ok = mounted.ok;
    result.error = mounted.error;
    result.bootSlot = slot;
    result.usesSmartPort = true;         // a SmartPort bus, booted by slot
    return result;
}

std::optional<StorageCoordinator::RoutedMediaCommandResult>
StorageCoordinator::mountHdvOnLiron(EmulationController& controller,
                                   Settings& settings, const std::string& path,
                                   bool smartPortOnly) const
{
    {
        auto state = controller.lockState();
        // Match provisioning's CFFA -> HDV -> SmartPort -> Liron choice.
        // An explicitly intelligent route ignores dedicated block cards.
        if (!smartPortOnly && topology(state.memory().slotBus()).preferredBlock())
            return std::nullopt;
    }
    return mountDisk35OnLiron(controller, settings, 0, path);
}

StorageCoordinator::MediaCommandResult StorageCoordinator::connectExternalSony35(
    EmulationController& controller, Settings& settings, int drive, bool connected) const
{
    if (drive < 1 || drive > 2) return commandError("invalid external Sony");
    bool first = false, second = false;
    {
        auto state = controller.lockState();
        if (!connected && (controller.disk35(drive).isLoaded() ||
            (drive == 1 && controller.disk35(2).isLoaded())))
            return commandError("eject the affected Sony disks before disconnecting");
        const bool firstBefore = controller.externalSony35Connected(1);
        const bool secondBefore = controller.externalSony35Connected(2);
        controller.connectExternalSony35(drive, connected);
        controller.rewind().clear();
        first = controller.externalSony35Connected(1);
        second = controller.externalSony35Connected(2);
        // The guest sees the chain change: a recording of host input cannot
        // replay it, and ends here, as it does for a disk change
        // (invalidateRewindForMediaChange; bug hunt 2026-12-17).
        if (first != firstBefore || second != secondBefore)
            controller.endInputJournalLocked("a 3.5\" drive was connected or disconnected");
    }
    // Prefix + suffix, the form the restore reads (check_settings_keys.sh).
    settings.setBool("disk35_connected_" + std::to_string(2), first);
    settings.setBool("disk35_connected_" + std::to_string(3), second);
    (void)settings.save();   // now, as its siblings: not only at a clean quit
    MediaCommandResult result;
    result.ok = true;
    return result;
}

// ── A chain the user sizes ───────────────────────────────────────────────

void StorageCoordinator::restoreBayCount(MountableMediaCard& media, int slot,
                                         const Settings& settings)
{
    // Before the bays: the count decides how many there are to restore. A
    // card that does not offer the choice keeps its own; one with no saved
    // count keeps the default it was built with (the whole chain).
    if (!media.bayCountChoices().empty())
        media.setBayCount(settings.getInt(bayCountKey(slot), media.bayCount()));
}

StorageCoordinator::MediaCommandResult StorageCoordinator::setMediaBayCount(
    EmulationController& controller, Settings& settings, int slot,
    int count) const
{
    MediaCommandResult result;
    {
        auto state = controller.lockState();
        auto* media = dynamic_cast<MountableMediaCard*>(
            state.memory().slotBus().peripheral(slot));
        if (!media)
            return commandError("slot " + std::to_string(slot) +
                                " has no mountable media");
        const auto choices = media->bayCountChoices();
        if (std::find(choices.begin(), choices.end(), count) == choices.end())
            return commandError("slot " + std::to_string(slot) +
                                " cannot carry " + std::to_string(count) +
                                " units");
        // A shrink never ejects on its own: the medium would have to be
        // flushed (a whole-file rewrite, not under this lock) and the user
        // did not ask for its bay to go. Name the bay to empty instead — by
        // the number the media panel shows it under ("Bay 0" on the Liron,
        // the one card offering the choice: its chain numbers are not bays).
        for (int bay = count; bay < media->bayCount(); ++bay)
            if (media->bayInfo(bay).loaded)
                return commandError("eject bay " + std::to_string(bay) +
                                    " of slot " + std::to_string(slot) +
                                    " before shrinking the chain to " +
                                    std::to_string(count));
        media->setBayCount(count);
        result.ok = true;
    }
    settings.setInt(bayCountKey(slot), count);
    (void)settings.save();
    return result;
}

// ── The ProDOS HD card's drive 2 ─────────────────────────────────────────
// Drive 1 keeps every one of its historical paths (`primaryHdv`, `hdv_path`);
// these run beside each of them for drive 2, under the same rules.

void StorageCoordinator::restoreHdvDrive2(ProDOSHardDiskCard& hdv,
                                          const Settings& settings,
                                          RestoreSettingsResult& result)
{
    auto& warnings = result.warnings;
    const std::string saved = settings.getString(hdvDriveKey("hdv_path", 1), "");
    const std::string path = resolvePersistedMediaPath(saved);
    const std::string where = "HDV slot " + std::to_string(hdv.getSlot()) + " drive 2";
    if (!saved.empty() && path.empty()) {
        warnings.push_back(where + ": persisted path not found: " + saved);
        result.unresolvedPathKeys.push_back(hdvDriveKey("hdv_path", 1));
    }
    else if (!path.empty() && !hdv.loadDrive(1, path))
        warnings.push_back(where + ": " + hdv.getLastError());
    const bool legacy = settings.getBool(hdvDriveKey("hdv_writeback", 1),
                                         pom2::mediaWritableByDefault());
    hdv.setBayWriteBack(1, migrateLegacyWriteBack(
        legacy, { hdv.backing(1).path() }, warnings,
        hdvDriveKey("hdv_writeback", 1)));
    if (hdv.backing(1).isLoaded())
        hdv.setDriveHostWriteProtected(
            1, pom2::mediaFileIsReadOnly(hdv.backing(1).path()));
}

void StorageCoordinator::restoreHdvDrive2(ProDOSHardDiskCard& hdv,
                                          const RebuildSnapshot& snapshot)
{
    if (!snapshot.primaryHdvDrive2) return;
    const auto& medium = *snapshot.primaryHdvDrive2;
    bool restored = false;
    if (medium.loaded && !medium.path.empty()) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(pom2::fsPath(medium.path), ec))
            restored = hdv.loadDrive(1, medium.path);
    }
    if (!restored && hdv.backing(1).isLoaded())
        (void)hdv.ejectDrive(1);
    hdv.setBayWriteBack(1, medium.writeBackEnabled);
}

}  // namespace pom2
