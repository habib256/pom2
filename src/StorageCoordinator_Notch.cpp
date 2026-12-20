// StorageCoordinator_Notch.cpp — the notch, as the coordinator applies it
//
// The write-protect half of StorageCoordinator, in its own translation unit
// (the file-size ratchet: StorageCoordinator.cpp is a god-object already).
// See MediaNotch.h for the model — the protection is the disk's, carried by
// the image file's host read-only bit — and DEV § The notch for the why.

#include "StorageCoordinator.h"

#include "CffaCard.h"
#include "Disk35Image.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "LironCard.h"
#include "Logger.h"
#include "MediaAutosave.h"
#include "MediaMount.h"
#include "MediaNotch.h"
#include "MediaWritePolicy.h"
#include "ServedMediaFiles.h"
#include "ProDOSBlockCard.h"
#include "ProDOSHardDiskCard.h"
#include "SlotBus.h"
#include "SmartPortCard.h"
#include "SmartPort35Unit.h"
#include "SmartPortUnit.h"

#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace pom2 {

namespace {
StorageCoordinator::MediaCommandResult notchError(std::string error)
{
    StorageCoordinator::MediaCommandResult r;
    r.ok = false;
    r.error = std::move(error);
    return r;
}

/// What the drive notch reads of a floppy before it picks the file to
/// notch: the image as its mount read it, and whether the guest made writes
/// a commit still has to take. `known` is false for every other medium.
struct FloppyFacts {
    bool           known = false;
    MediaFileStamp mounted;
    bool           owesWrites = false;
};

template <class Image>
FloppyFacts floppyFacts(const Image& img)
{
    FloppyFacts f;
    f.known      = !img.isSessionMedia();   // a session's copy names no file
    f.mounted    = img.fileStamp();
    f.owesWrites = img.isWriteBackEnabled() && img.persistence().pending;
    return f;
}

/// Every medium mounted on the machine, handed to `fn` as (the path its
/// drive shows, the file it saves into, a setter for its notch, its
/// `FloppyFacts`). The two paths differ only for a mount diverted to a copy
/// beside its image (MediaAutosave.h, "External change"): the copy is then
/// the disk, and the image another program's file. The caller holds the
/// state lock.
template <class Fn>
void forEachMountedMedium(const StorageCoordinator::Topology& cards, SlotBus& bus,
                          EmulationController& controller, Fn&& fn)
{
    for (auto* card : cards.diskIICards) {
        if (!card) continue;
        for (int d = 0; d < DiskIICard::kDriveCount; ++d)
            if (card->isDiskLoaded(d))
                fn(card->getDiskPath(d), card->driveImage(d).persistedPath(),
                   [card, d](bool on) { card->setDriveHostWriteProtected(d, on); },
                   floppyFacts(card->driveImage(d)));
    }
    // A block image moves its own path to the copy: shown and saved agree.
    for (auto* block : cards.blockCards)
        if (block && block->isImageLoaded())
            fn(block->getImagePath(), block->getImagePath(),
               [block](bool on) { block->setHostWriteProtected(on); }, FloppyFacts{});
    if (cards.primaryHdv && cards.primaryHdv->isImageLoaded()) {
        auto* hdv = cards.primaryHdv;
        fn(hdv->getImagePath(), hdv->getImagePath(),
           [hdv](bool on) { hdv->setHostWriteProtected(on); }, FloppyFacts{});
    }
    // Every bay of every card that carries a per-bay notch — the Liron's
    // units, the ProDOS HD card's drive 2, a SmartPort card's units. The
    // loops above did not reach them: a notch flipped on a mounted Liron
    // disk changed the file and left the mounted copy writable until the
    // next mount.
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot)
        if (auto* media = dynamic_cast<MountableMediaCard*>(bus.peripheral(slot))) {
            auto* liron = dynamic_cast<LironCard*>(media);
            for (int bay = 0; bay < media->bayCount(); ++bay) {
                const MediaBayInfo info = media->bayInfo(bay);
                if (!info.loaded) continue;
                // A Liron bay's 3.5" disk is its own Disk35Image; a SmartPort
                // card's units are met again by the loop below.
                const bool disk35 = liron && liron->sessionImage(bay).isLoaded();
                fn(info.path, info.remountPath(),
                   [media, bay](bool on) { media->setBayHostWriteProtected(bay, on); },
                   disk35 ? floppyFacts(liron->sessionImage(bay)) : FloppyFacts{});
            }
        }
    // Again by unit: a unit past the count a SmartPort card answers for is
    // no bay, and may still hold a disk.
    for (auto* card : cards.smartPortCards) {
        if (!card) continue;
        for (std::size_t u = 0; u < SmartPortCard::kMaxUnits; ++u) {
            auto* unit = card->unit(u);
            if (!unit || !unit->isLoaded()) continue;
            const auto* u35 = dynamic_cast<const SmartPort35Unit*>(unit);
            fn(unit->path(), u35 ? u35->image().persistedPath() : unit->path(),
               [unit](bool on) { unit->setHostWriteProtected(on); },
               u35 ? floppyFacts(u35->image()) : FloppyFacts{});
        }
    }
    for (Disk35Image* img : { &controller.disk35Internal(),
                              &controller.disk35External(), &controller.disk35(2) })
        if (img->isLoaded())
            fn(img->path(), img->persistedPath(),
               [img](bool on) { img->setHostWriteProtected(on); }, floppyFacts(*img));
}

/// The notch on `path` and on every mounted medium that saves into it,
/// once the caller has synced the floppies (see setMediaNotch).
StorageCoordinator::MediaCommandResult
notchFile(const StorageCoordinator& coordinator, EmulationController& controller,
          const std::string& path, bool protect)
{
    StorageCoordinator::MediaCommandResult result;
    if (path.empty()) return notchError("no image to write-protect");
    // A file an ADTPro server is serving as a VSDrive volume is being
    // written by that server, through a handle opened before the tick: the
    // notch would be shown as set while the Apple II went on changing the
    // file. Refused, naming who serves it; the notch is set once that
    // server is stopped. (Set from outside POM2 all the same, the server
    // stops writing into the file: VsDriveProtocol::commitBlock.) File I/O
    // — the "served" locks — with no lock held.
    if (protect) {
        if (std::string by; pom2::mediaFileServed(path, &by))
            return notchError(path + " is being served by " + by +
                              " — stop that server first, then write-protect the file");
        if (pom2::mediaFileServedElsewhere(path))
            return notchError(path + " is being served by another POM2 on this computer (its ADTPro "
                              "Server window, or pom2_adt) — stop that server first");
    }
    // Every mounted medium that saves into that file. The files are
    // compared with fs::equivalent, unlocked: the Disk Library names a disk
    // relative ("disks_5.4/x.dsk") while a file-dialog or CLI mount holds it
    // absolute, and a string compare left that mounted copy writable under a
    // protected file (bug hunt 2026-09-17). The lock then only does string
    // lookups.
    //
    // By the file a medium SAVES into, not the one its drive shows: a
    // diverted mount shows the image another program changed and saves
    // into its copy. Matched by the image, the tick protected the drive
    // while the copy stayed writable, and the copy came back writable at
    // the next rebuild or launch — which remounts the copy.
    std::vector<std::string> saved;
    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        forEachMountedMedium(coordinator.topology(bus), bus, controller,
            [&saved](const std::string&, const std::string& file, auto&&, const FloppyFacts&) {
                saved.push_back(file);
            });
    }
    std::set<std::string> same{path};
    bool savedInto = false;
    for (const std::string& p : saved)
        if (pom2::sameImageFile(p, path)) { same.insert(p); savedInto = true; }
    // A drive's copy, protected by POM2 itself together with that drive:
    // the writes it still owes from before the tick land in the copy, as a
    // notched image takes them. Read as a stranger's read-only file, they
    // went to a second copy, writable, which the settings then named.
    if (protect && savedInto) pom2::noteMediaSideFileNotch(path, true);
    // Phase 1: the file, unlocked. This is the whole of the persistence.
    std::string error;
    if (!pom2::setMediaNotch(path, protect, error)) {
        if (protect && savedInto) pom2::noteMediaSideFileNotch(path, false);
        return notchError(error);
    }
    if (!protect) pom2::noteMediaSideFileNotch(path, false);
    // Phase 2: those media, under the lock.
    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        forEachMountedMedium(coordinator.topology(bus), bus, controller,
            [&same, protect](const std::string&, const std::string& file, auto&& notch,
                             const FloppyFacts&) {
                if (same.count(file) != 0) notch(protect);
            });
    }
    pom2::log().info("Media", std::string(protect ? "Write-protected: "
                                                  : "Write-enabled: ") + path);
    result.ok = true;
    return result;
}

/// Writes the guest made before a protecting tick reach their file first:
/// the commit that finds an image changed by another program is what moves
/// the disk to its copy, so the files are matched after it. Best effort — a
/// sector write in progress or a rewind scrub leaves writes owed, and those
/// still land after the notch (noteMediaSideFileNotch).
void syncBeforeNotch(EmulationController& controller, bool protect)
{
    if (!protect) return;
    std::string ignored;
    (void)controller.syncFloppyMedia(ignored);
}
}  // namespace

StorageCoordinator::MediaCommandResult
StorageCoordinator::setMediaNotch(EmulationController& controller,
                                  const std::string& path, bool protect) const
{
    if (path.empty()) return notchError("no image to write-protect");
    syncBeforeNotch(controller, protect);
    return notchFile(*this, controller, path, protect);
}

StorageCoordinator::MediaCommandResult
StorageCoordinator::setDriveMediaNotch(EmulationController& controller,
                                       const std::string& shownPath, bool protect) const
{
    // "One image, one drive" (MediaMount.h) leaves at most one mount showing
    // a given path, and the panels hand back exactly the string they showed.
    // A medium the walk meets twice (a block card is also a bay) reports the
    // same pair both times.
    //
    // The sync comes BEFORE the drive's file is looked up, and once: looked
    // up first, the sync's own diversion sent the notch to the other
    // program's file — which it could then no longer save — and the drive,
    // saving into the copy by then, stayed writable.
    if (shownPath.empty()) return notchError("no image to write-protect");
    syncBeforeNotch(controller, protect);
    std::string file = shownPath;
    FloppyFacts facts;
    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        forEachMountedMedium(topology(bus), bus, controller,
            [&](const std::string& shown, const std::string& saved, auto&&,
                const FloppyFacts& f) {
                if (shown != shownPath) return;
                if (!saved.empty() && saved != shown) file = saved;
                if (f.known) facts = f;
            });
    }
    // Writes still owed after that sync (a sector write in progress, a
    // rewind scrub, a save that keeps failing) to an image another program
    // has changed will go to a copy that does not exist yet. Notched now,
    // the image would be the other program's file, and the copy made later
    // writable. Nothing is changed; once the drive is quiet the copy exists
    // and the tick protects it.
    if (protect && file == shownPath && facts.known && facts.owesWrites &&
        !pom2::mediaFileIsOurs(file, facts.mounted))
        return notchError(shownPath + " was changed by another program and the "
                          "disk's latest writes are not saved yet; they go to a "
                          "copy beside it. Let the program run until the drive "
                          "is quiet, then write-protect the disk again");
    return notchFile(*this, controller, file, protect);
}

/// A `*_writeback = false` key is the pre-notch per-drive opt-out
/// (2026-09-08 and earlier). The protection it expressed now lives on the
/// disk (MediaNotch.h), so it is applied ONCE to the file(s) that key was
/// protecting, and the flag reverts to the process default — the key is
/// rewritten `true` at the next save. When the host refuses the chmod the
/// old flag is kept for this session, so nothing becomes writable by
/// accident; the warning says so. A process running protected by default
/// (the test suite, a kiosk) has nothing to migrate.
bool StorageCoordinator::migrateLegacyWriteBack(
    bool keyValue, const std::vector<std::string>& paths,
    std::vector<std::string>& warnings, const std::string& key)
{
    if (keyValue || !pom2::mediaWritableByDefault()) return keyValue;
    std::mutex& migratedMutex = pom2::legacyWriteBackMigration().mutex;
    std::set<std::string>& migrated = pom2::legacyWriteBackMigration().keys;   // keys whose disk took the notch
    if (!key.empty()) {
        std::lock_guard<std::mutex> lk(migratedMutex);
        if (migrated.count(key)) return true;    // done; the flag reverts
    }
    bool allNotched = true;
    bool anyPath = false;
    for (const auto& p : paths) {
        if (p.empty()) continue;
        anyPath = true;
        if (pom2::mediaFileIsReadOnly(p)) continue;
        std::string err;
        if (pom2::setMediaNotch(p, true, err)) {
            pom2::log().info("Media",
                "write-back was off in settings — the disk is now "
                "write-protected itself: " + p);
        } else {
            allNotched = false;
            warnings.push_back("could not write-protect " + p + " (" + err +
                               "); keeping write-back off for this session");
        }
    }
    // Only a migration that reached a disk counts: an empty bay keeps the key
    // live for the disk a later restore finds there.
    if (!key.empty() && anyPath && allNotched) {
        std::lock_guard<std::mutex> lk(migratedMutex);
        migrated.insert(key);
    }
    return allNotched;
}

}  // namespace pom2
