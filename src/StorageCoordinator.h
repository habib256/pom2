// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// Storage topology and lifecycle coordinator for the host application.
// Emulated media remains owned by its cards; this class owns cross-card
// discovery, safe flush policy and session-only auto-provisioning state.

#ifndef POM2_STORAGE_COORDINATOR_H
#define POM2_STORAGE_COORDINATOR_H

#include "MountableMediaCard.h"
#include "SmartPort_ImGui.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include <mutex>
#include "MediaWritePolicy.h"

class DiskIICard;
class EmulationController;
class ProDOSHardDiskCard;
class SlotBus;
class SlotPeripheral;

namespace pom2 {

class CffaCard;
class ProDOSBlockCard;
class Settings;
class SmartPortCard;

/// The ONE definition of a Disk II path settings key: `disk_path_slot<N>`
/// for drive 1, `disk_path_slot<N>_drive2` for drive 2. Exported for the
/// tests that write it; every hand-rolled copy of the "_drive2" rule so far
/// has been a bug.
std::string diskIIPathSettingKey(int slot, std::size_t drive);

class StorageCoordinator
{
public:
    /// Ephemeral view of the cards currently owned by SlotBus. The pointers
    /// are never retained by StorageCoordinator and are valid only while the
    /// caller keeps the machine topology stable (normally by holding the
    /// EmulationController state lock).
    struct Topology {
        std::vector<DiskIICard*> diskIICards;
        std::vector<ProDOSBlockCard*> blockCards;
        std::vector<SmartPortCard*> smartPortCards;
        DiskIICard* primaryDiskII = nullptr;
        ProDOSHardDiskCard* primaryHdv = nullptr;
        CffaCard* primaryCffa = nullptr;
        SmartPortCard* primarySmartPort = nullptr;

        DiskIICard* diskIIAt(int slot) const noexcept;
        /// Legacy single-target HDV policy: prefer CFFA, then synthetic HDV.
        ProDOSBlockCard* preferredBlock() const noexcept;
    };

    struct InventorySnapshot {
        std::vector<int> diskIISlots;
        std::vector<int> blockSlots;
        std::vector<int> smartPortSlots;
        int primaryDiskIISlot = -1;
        int primaryHdvSlot = -1;
        int primaryCffaSlot = -1;
        int primarySmartPortSlot = -1;

        bool hasBlockDevice() const noexcept
        {
            return primaryCffaSlot >= 0 || primaryHdvSlot >= 0;
        }
        bool hasSmartPort() const noexcept
        {
            return primarySmartPortSlot >= 0;
        }
    };

    /// Value-only single-medium state captured while SlotBus is stable.
    struct SlotMediumSnapshot {
        int slot = -1;
        bool loaded = false;
        std::string path;
        bool writeBackEnabled = true;
    };

    struct CffaSnapshot : SlotMediumSnapshot {
        std::string configKey;    ///< CffaCard::configAreaKey, empty with no firmware
        std::string configArea;   ///< empty: the dump's own settings, no key
    };

    static constexpr std::size_t kDiskIIDriveCount = 2;

    struct DiskIIDriveSnapshot {
        bool loaded = false;
        std::string path;
    };

    /// Disk II write-back is card-wide, while mounted media are per drive.
    struct DiskIISnapshot {
        int slot = -1;
        std::array<DiskIIDriveSnapshot, kDiskIIDriveCount> drives{};
        bool writeBackEnabled = true;
    };

    /// A SmartPort unit, or a bay of a card in the generic keyspace (the
    /// Liron, the DAN ][), whose mount saves to a file other than the one it
    /// opened (MediaBayInfo::divertedTo).
    struct DivertedBaySnapshot {
        int slot = -1;
        int bay = 0;
        bool smartPort = false;   ///< `smartport_slotN_unitK_path`, else `media_slotN_bayK_path`
        std::string path;         ///< the file a remount must open
    };

    struct RebuildSnapshot {
        /// Every Disk II card and both of its drives, including empty media.
        std::vector<DiskIISnapshot> diskII;
        /// The legacy HDV policy has one primary synthetic HDV target.
        std::optional<SlotMediumSnapshot> primaryHdv;
        /// Its drive 2 (2026-09-11), persisted under the `_drive2` keys.
        std::optional<SlotMediumSnapshot> primaryHdvDrive2;
        /// CFFA is multi-instance and therefore restored by slot.
        std::vector<CffaSnapshot> cffa;
        /// Only the diverted bays: every other bay's keys were written when
        /// its medium went in or out, and those are the keys the rebuild
        /// mounts from (`restoreMediaFromSettings`).
        std::vector<DivertedBaySnapshot> divertedBays;
    };

    struct PanelCommandStatus {
        std::string message;
        double visibleSeconds = 0.0;
    };

    struct RestoreSettingsResult {
        std::vector<std::string> warnings;
        /// Path keys whose file was not found: the caller holds them
        /// (Settings::holdUnresolvedPath) so the empty bay is not saved as "".
        std::vector<std::string> unresolvedPathKeys;
        bool ok() const noexcept { return warnings.empty(); }
    };

    /// Result of one immediate frontend storage command. Commands resolve
    /// their target by slot while holding the machine lock; no card alias is
    /// retained across calls.
    struct MediaCommandResult {
        bool ok = false;
        std::string error;
        std::string notice;
    };

    struct EjectAllResult {
        bool changed = false;
        std::vector<std::string> failures;
        bool ok() const noexcept { return failures.empty(); }
    };

    struct RoutedMediaCommandResult : MediaCommandResult {
        /// Slot to boot after the mount; -1 means the //c+ on-board path.
        int bootSlot = -1;
        bool usesSmartPort = false;
        /// Filled by WOZ conversion with the newly-created writable image.
        std::string outputPath;
    };

    struct Disk35DriveSnapshot {
        bool connected = false;
        bool loaded = false;
        bool motorOn = false;
        int track = 0;
        bool side1 = false;
        bool writeProtected = false;
        std::string path;
        std::string lastError;
        bool hasUnsavedChanges = false;
        std::string persistenceState, persistenceError;   // MediaAutosave.h
        std::string integrityWarning;   ///< Disk35Image::integrityWarning(): loaded damaged
        bool writeBackEnabled = true;
        /// The disk's own protection (tab / 2IMG lock / WOZ), without the
        /// process default folded in — what the panel's notch tick shows.
        bool fileWriteProtected = false;
        bool isBitstream = false;
    };

    struct Disk35Snapshot {
        std::array<Disk35DriveSnapshot, 3> drives{};
        /// Non-negative when a SmartPort card owns the two logical drives;
        /// otherwise the EmulationController's three on-board Sony drives are.
        int smartPortSlot = -1;
        bool usesSmartPort() const noexcept { return smartPortSlot >= 0; }
    };

    Topology topology(const SlotBus& bus) const;
    InventorySnapshot captureInventory(EmulationController& controller) const;

    /// Caller must hold the emulation state lock. Every path is copied by
    /// value because card getters expose references into mutable live media.
    RebuildSnapshot captureRebuildSnapshot(const SlotBus& bus) const;

    /// Synchronize the settings consumed by a slot-config rebuild. This does
    /// not save the settings file. Session-only auto-provisioned HDV cards and
    /// synthetic host-folder volumes deliberately do not replace hdv_path.
    void persistRebuildSettings(Settings& settings,
                                const RebuildSnapshot& snapshot) const;

    /// Persist the complete shutdown-facing storage state:
    /// `persistRebuildSettings` plus the legacy primary Disk II aliases
    /// (`disk_path`, `disk_writeback`). The HDV keys follow the rebuild's one
    /// rule: an ejected image writes "", an auto-provisioned card or no HDV
    /// card leaves them alone. The caller is responsible for Settings::save().
    void persistSessionSettings(Settings& settings,
                                const RebuildSnapshot& snapshot) const;

    /// The path keys of the diverted bays alone, pointed at the files their
    /// saves go to. Part of `persistRebuildSettings`; a machine switch calls
    /// it by itself, because its cards are rebuilt from those keys and only
    /// the Disk II, HDV and CFFA media are put back from the snapshot.
    void persistDivertedBayPaths(Settings& settings,
                                 const RebuildSnapshot& snapshot) const;

    /// The media keys rewritten for the live machine, after a mounted disk
    /// began saving to a copy beside its image (`pom2::mediaDiversionEpoch`).
    /// The background autosave finds most of those, and the keys went on
    /// naming the other program's file until the next Apply or clean quit.
    /// The slot media as `persistRebuildSettings` writes them, plus the
    /// path key of each diverted //c+ on-board 3.5" drive. Takes the lock
    /// for the capture only and saves the settings file with it released.
    void persistMediaDiversions(EmulationController& controller,
                                Settings& settings) const;

    /// The //c+ on-board 3.5" drives' unsaved writes, committed now — the
    /// quit and the browser heartbeat (`MainWindow::persistSession`). A
    /// commit that finds the image changed by another program saves to a
    /// sibling, and the drive is told, so `persistedPath()` — read after
    /// this — names that sibling. A failed commit leaves the drive dirty.
    /// False, with `error` naming every failure, when one did not land.
    bool commitOnboardDisk35(EmulationController& controller,
                             std::string& error) const;

    /// A card with mountable bays and no keyspace of its own (the Liron, the
    /// DAN ][, the Apple SCSI card), whose bays live under `genericBayKey`; null for anything else.
    /// The SmartPort, CFFA and ProDOS HD cards keep the keys they always had.
    static MountableMediaCard* genericMediaCard(SlotPeripheral* peripheral);
    /// `media_slotN_bayK` — append `_path` / `_writeback`.
    static std::string genericBayKey(int slot, int bay);

    /// Write one live Disk II drive's keys (path as persistedPath, write-back,
    /// the primary card's legacy aliases). No production caller: mountDiskII /
    /// ejectDiskII build their updates through
    /// appendDiskIIDriveSettingUpdates; kept for storage_coordinator. Caller
    /// must hold the emulation state lock.
    bool persistDiskIIDrive(Settings& settings, const SlotBus& bus,
                            int slot, int drive) const;

    /// Immediate Disk II commands used by every frontend surface. Each
    /// operation resolves `(slot, drive)` under the state lock, updates the
    /// compatible per-slot/legacy settings keys on success, then saves the
    /// settings outside the machine critical section.
    MediaCommandResult mountDiskII(EmulationController& controller,
                                   Settings& settings, int slot, int drive,
                                   const std::string& path,
                                   bool seekTrackZero = false) const;
    MediaCommandResult ejectDiskII(EmulationController& controller,
                                   Settings& settings, int slot,
                                   int drive) const;
    MediaCommandResult setDiskIIWriteBack(
        EmulationController& controller, Settings& settings, int slot,
        bool enabled) const;

    /// Generic commands for MountableMediaCard bays (HDV, CFFA and
    /// SmartPort). Persistence routing is owned here rather than duplicated
    /// in MainWindow. Block bytes cover synthetic host-folder volumes.
    MediaCommandResult mountMediaBay(EmulationController& controller,
                                     Settings& settings, int slot, int bay,
                                     const std::string& path) const;
    /// `bay` != 0 needs a two-drive `ProDOSHardDiskCard`.
    MediaCommandResult mountBlockBytes(
        EmulationController& controller, Settings& settings, int slot,
        std::vector<std::uint8_t> bytes, const std::string& label,
        const std::string& hostFolder, int bay = 0,
        bool convertText = false) const;
    MediaCommandResult ejectMediaBay(EmulationController& controller,
                                     Settings& settings, int slot,
                                     int bay) const;
    MediaCommandResult setMediaBayWriteBack(
        EmulationController& controller, Settings& settings, int slot,
        int bay, bool enabled) const;
    MediaCommandResult setMediaBayType(EmulationController& controller,
                                       Settings& settings, int slot, int bay,
                                       const std::string& kind) const;
    /// "Sync to host folder": the user's choice (`prodos_folder_sync`, off by
    /// default) put on the folder just mounted as `label`, and recorded when
    /// its tick is changed. A bay's own flag is for image files.
    static void applyFolderSync(SlotPeripheral& card, const std::string& label, const Settings& settings);
    static void noteFolderSync(SlotPeripheral& card, const std::string& path, Settings& settings);
    /// Chain length of a card that lets the user pick it
    /// (`MountableMediaCard::bayCountChoices` — the Liron's 2 to 14 units, even counts).
    /// Refuses to shrink over a loaded bay rather than hiding a medium the
    /// guest can no longer reach; persisted as `media_slot<N>_bays`. The
    /// guest sees the new chain at its next INIT scan, i.e. the next boot.
    MediaCommandResult setMediaBayCount(EmulationController& controller,
                                        Settings& settings, int slot,
                                        int count) const;

    /// Authoritative 3.5-inch routing. With no SmartPort card and a Liron
    /// plugged, a mount goes to the Liron's chain (mountDisk35OnLiron, mount
    /// only). If a SmartPort card exists its first two units own the drives;
    /// otherwise commands target the controller's on-board Sony drives
    /// (internal + two external, kSony35Drives = 3). A mount safely flushes and replaces a unit of another
    /// kind before loading the requested 3.5-inch image.
    /// `onboard` explicitly selects the Sony pair even with a SmartPort
    /// card present (//c+ CLI / positional boot). Caller validates profile.
    MediaCommandResult connectExternalSony35(EmulationController& controller,
        Settings& settings, int drive, bool connected) const;
    /// Filesystem lookup for conversion only. Keep per-frame snapshots free of path probes.
    static std::string freePoNameFor(const std::string& wozPath);
    Disk35Snapshot captureDisk35(EmulationController& controller, bool onboard = false) const;
    RoutedMediaCommandResult mountDisk35(
        EmulationController& controller, Settings& settings, int drive,
        const std::string& path, bool onboard = false) const;
    MediaCommandResult ejectDisk35(EmulationController& controller,
                                   Settings& settings, int drive, bool onboard = false) const;
    MediaCommandResult setDisk35WriteBack(
        EmulationController& controller, Settings& settings, int drive,
        bool enabled, bool onboard = false) const;

    /// The notch (MediaNotch.h): write-protect as a property of the DISK.
    /// Phase 1, unlocked, sets or clears the image file's read-only bit;
    /// phase 2, under the lock, re-applies it to every mounted medium that
    /// saves into `path` — any Disk II drive, either 3.5" drive (on-board or
    /// SmartPort), any block card or SmartPort unit; a diverted mount saves
    /// into its copy, not the image it shows. Nothing to persist:
    /// the file carries it. Fails, with nothing changed, when the host
    /// refuses the permission change. Protecting syncs the floppies first;
    /// writes a copy's drive still owes after that land in the copy all the
    /// same, as a notched image takes them (`pom2::noteMediaSideFileNotch`).
    MediaCommandResult setMediaNotch(EmulationController& controller,
                                     const std::string& path,
                                     bool protect) const;
    /// The notch on the disk IN A DRIVE, named as the drive shows it
    /// (`DiskImage::getPath`, `MediaBayInfo::path`) — what every drive-level
    /// "Write-protected" tick calls. A mount diverted to a copy beside its
    /// image (MediaAutosave.h, "External change") shows the image but saves
    /// into the copy: the copy is the guest's disk, and the one notched. The
    /// image belongs to the other program, and a rebuild remounts the copy.
    /// A path no drive shows is notched as it is. The drive's file is looked
    /// up after the floppies are synced (that sync may be what diverts it);
    /// protecting is refused, with nothing changed, while the drive owes
    /// writes that will go to a copy not made yet.
    MediaCommandResult setDriveMediaNotch(EmulationController& controller,
                                          const std::string& shownPath,
                                          bool protect) const;
    /// A persisted media path as the restore finds it: the path itself, or —
    /// when it is relative — the same path one or two directories up, since a
    /// relative path saved from the repo root is reloaded from `build/` or
    /// `build/tests/` (POM2 run from the IDE, a test binary). Empty when none
    /// is a regular file. Every bay kind resolves through this one rule; the
    /// Disk II, HDV and CFFA restores used to skip the `../` probes the
    /// SmartPort and generic bays made (ARCH-006).
    static std::string resolvePersistedMediaPath(const std::string& path);
    /// A legacy `*_writeback = false` key (the pre-notch per-drive opt-out)
    /// becomes the notch on the disk(s) it protected, once; returns the
    /// flag to keep — the default when every file took the notch, the old
    /// `false` when the host refused (with a warning). No-op under a
    /// protected process default. Shared with the on-board 3.5" restore.
    /// `key` (the settings key read) makes it once PER PROCESS: the restore
    /// re-runs on every profile switch and Slot Apply, the store still says
    /// `false` until quit, and re-notching a disk the user had unprotected
    /// meanwhile was silent (bug hunt 2026-10-16).
    /// The keys migrated in this process. The quit rewrites the Disk II, HDV
    /// and CFFA flags from the live cards; a SmartPort unit's and a generic
    /// bay's have no such writer, so their `false` stayed in the store and
    /// re-notched the disk at EVERY launch (bug hunt 2026-12-20):
    /// persistRebuildSettings writes these back `true`.
    static std::vector<std::string> migratedLegacyWriteBackKeys()
    {
        auto& m = pom2::legacyWriteBackMigration();   // MediaWritePolicy.h
        std::lock_guard<std::mutex> lk(m.mutex);
        return { m.keys.begin(), m.keys.end() };
    }
    static bool migrateLegacyWriteBack(bool keyValue,
                                       const std::vector<std::string>& paths,
                                       std::vector<std::string>& warnings,
                                       const std::string& key = std::string());
    RoutedMediaCommandResult convertDisk35WozToPo(
        EmulationController& controller, Settings& settings,
        int drive, bool onboard = false) const;

    /// Route an HDV either to the preferred dedicated block card or, when
    /// `smartPortOnly` is true/no block card exists, to SmartPort unit 0 —
    /// or, with no SmartPort card, to the first Liron's unit 0
    /// (mountHdvOnLiron).
    /// The SmartPort unit-type replacement follows the same flush-before-
    /// destroy rule as the 3.5-inch command.
    /// An HDV mounted from the library ADDS a volume (2026-09-08): the
    /// dedicated block card while it has a free drive (a ProDOS HD card has
    /// two), else the SmartPort card's first free bay among the units it
    /// answers for (an empty bay is given the HDV type first; with nothing
    /// loaded on the chain, an empty non-HDV unit 1 is retyped and takes it;
    /// with no SmartPort card, the first empty unit of a Liron, DAN ][ or
    /// SCSI card — hardDiskBaySlot). Fails, mounting nothing, when every unit holds
    /// an image — the message says how many and what to do. Defined in
    /// StorageCoordinator_HdvBays.cpp.
    RoutedMediaCommandResult mountHdvIntoFreeBay(EmulationController& controller,
                                                 Settings& settings,
                                                 const std::string& path) const;

    RoutedMediaCommandResult mountHdv(
        EmulationController& controller, Settings& settings,
        const std::string& path, bool smartPortOnly) const;

    /// Eject every medium: both drives of every Disk II card, every loaded
    /// bay of every MountableMediaCard (HDV/CFFA, SmartPort units, Liron,
    /// DAN ][, SCSI), then the on-board 3.5" drives. Failed write-back leaves the affected medium
    /// mounted and is reported without aborting the other targets.
    EjectAllResult ejectAllMedia(EmulationController& controller,
                                 Settings& settings) const;

    /// Restore all newly-built Disk II, HDV (both drives), CFFA, SmartPort and
    /// generic-bay (Liron, DAN ][, SCSI) media from settings.
    /// The lowest-slot Disk II accepts the legacy unsuffixed fallback. A
    /// missing file is reported (a warning, and its key in unresolvedPathKeys
    /// for the caller to hold); valid files rejected by a card are reported
    /// without aborting restoration of the remaining media. Caller must hold
    /// the emulation state lock.
    RestoreSettingsResult restoreMediaFromSettings(
        SlotBus& bus, const Settings& settings) const;

    /// Caller must hold the emulation state lock. Missing files and card-type
    /// changes are ignored, matching the startup/profile restoration policy.
    void restoreRebuildSnapshot(SlotBus& bus,
                                const RebuildSnapshot& snapshot) const;

    /// One bay's flush payload, lifted out under the lock and committed
    /// without it. See `flushAll`.
    struct DeferredFlush {
        int         slot = -1;
        int         bay  = 0;
        std::string label;      ///< how the failure names the bay
        MountableMediaCard::PendingBayFlush payload;
    };

    /// Caller must hold the emulation state lock. Failure leaves every card
    /// alive and reports all media which remain dirty/retryable.
    ///
    /// `deferred` non-null opts into the two-phase form: bays that support it
    /// (a `LironCard`'s 800 KB 3.5" images) are CAPTURED here instead of
    /// written, and the caller must hand the vector to `commitDeferredFlushes`
    /// once it has released the lock. Null keeps the inline behaviour, which
    /// is what a single-threaded caller wants.
    bool flushAll(const SlotBus& bus, std::string& error,
                  std::vector<DeferredFlush>* deferred = nullptr) const;

    /// Phase 2 of `flushAll`, with NO lock held: write what it captured. A
    /// failed payload re-marks its bay dirty (phase 3, which re-takes the
    /// lock through `controller`) so the next flush tries again, and is
    /// appended to `error` with the same aggregation as phase 1.
    bool commitDeferredFlushes(EmulationController& controller,
                               std::vector<DeferredFlush>& deferred,
                               std::string& error) const;

    /// Frontend boundary for the slot SmartPort panel. Both operations
    /// resolve the card from SlotBus while the machine lock is held; callers
    /// never retain SmartPortCard/SmartPortUnit aliases between frames.
    SmartPort_ImGui::CardSnapshot
    captureSmartPortPanel(EmulationController& controller) const;
    PanelCommandStatus applySmartPortPanel(
        EmulationController& controller, Settings& settings, int slot,
        const SmartPort_ImGui::Result& command) const;

    int autoProvisionedHdvSlot() const noexcept { return autoHdvSlot_; }
    int autoProvisionedSmartPortSlot() const noexcept { return autoSmartPortSlot_; }
    void markAutoProvisionedHdv(int slot) noexcept { autoHdvSlot_ = slot; }
    void markAutoProvisionedSmartPort(int slot) noexcept { autoSmartPortSlot_ = slot; }
    void clearAutoProvisioned() noexcept
    {
        autoHdvSlot_ = -1;
        autoSmartPortSlot_ = -1;
    }

    /// Settings keys of the 2026-09-11 chains: drive 1 / drive 2 of the
    /// ProDOS HD card (`hdv_path`, `hdv_path_drive2`, …), and the length of
    /// a user-sized chain (`media_slotN_bays`).
    static std::string hdvDriveKey(const char* base, int drive);
    static std::string bayCountKey(int slot);

    /// The lowest slot holding a Liron card, or -1. A boot target for HDV and
    /// 3.5" images alike (2026-09-11: its chain carries both), after the
    /// dedicated cards and the SmartPort card. Topology only: the caller holds
    /// the lock or is the UI thread, like every topology read.
    static int lironSlot(const SlotBus& bus);
    /// The first card whose bays take a hard disk and that `topology()` does
    /// not list: a Liron, else a DAN ][ or an Apple SCSI card. -1 = none.
    static int hardDiskBaySlot(SlotBus& bus);
    /// `mountDisk35`'s first step, for a //e whose 3.5" device is a Liron:
    /// with no SmartPort card and a Liron plugged, mounts `drive`'s image into
    /// that unit of the chain and returns the result (boot slot = the Liron's);
    /// otherwise returns nothing and touches nothing.
    std::optional<RoutedMediaCommandResult> mountDisk35OnLiron(
        EmulationController& controller, Settings& settings, int drive,
        const std::string& path) const;

private:
    // StorageCoordinator_Chains.cpp — one call per historical site.
    std::optional<RoutedMediaCommandResult> mountHdvOnLiron(
        EmulationController& controller, Settings& settings,
        const std::string& path, bool smartPortOnly) const;
    static void restoreBayCount(MountableMediaCard& media, int slot,
                                const Settings& settings);
    static void restoreHdvDrive2(ProDOSHardDiskCard& hdv,
                                 const Settings& settings,
                                 RestoreSettingsResult& result);
    static void captureHdvDrive2(const ProDOSHardDiskCard& hdv,
                                 RebuildSnapshot& snapshot);
    void persistHdvDrive2(Settings& settings,
                          const RebuildSnapshot& snapshot) const;
    static void restoreHdvDrive2(ProDOSHardDiskCard& hdv,
                                 const RebuildSnapshot& snapshot);
    // StorageCoordinator_HdvBays.cpp — `mountBlockBytes` on a SmartPort
    // card; "" on success, else the error. Caller holds `stateMutex`.
    static std::string mountHostFolderOnSmartPort(
        SmartPortCard& card, int bay, std::vector<std::uint8_t>&& bytes,
        const std::string& label, const std::string& hostFolder, bool convertText);

    int autoHdvSlot_ = -1;
    int autoSmartPortSlot_ = -1;
};

} // namespace pom2

#endif // POM2_STORAGE_COORDINATOR_H
