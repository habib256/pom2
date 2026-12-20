// MediaWritePolicy.h — the one place that says whether a freshly mounted
// medium writes. Part of POM2 (GPL-3.0-or-later).
//
// Media write by default (policy since 2026-09-08): a peripheral writes
// unless the user protects it, and that protection is a visible, editable
// tick in every media panel. Every storage leaf's `writeBackEnabled`
// initialiser and every `*_writeback` settings reader take their default
// from here, so the rule has one spelling.
//
// `POM2_MEDIA_WRITE_DEFAULT=protected` (or `0`) flips the default back to
// write-protected for the process. The test suite sets it for every ctest
// entry (tests/CMakeLists.txt): dozens of tests and probes boot the TRACKED
// images under disks_5.4/, disks_3.5/ and hdv/, and `DiskIICard`,
// `SmartPort35Unit` and `SmartPortHdvUnit` commit dirty media in their
// destructors — under a writable default the first full run rewrote
// disks_3.5/A2DeskTop-1.5-en_800k.2mg with a ProDOS boot's block updates.
// `media_write_default` clears the variable and pins the production default.
#pragma once

#include <string>
#include <set>
#include <mutex>
#include <atomic>
#include <cstdlib>

namespace pom2 {

/// TEST SEAM: -1 = the environment decides (always, in the product); 0 or 1
/// = a test's pass under the other policy, inside ONE process that ctest
/// still runs protected (`session_catalog` walks both). Set it only through
/// `ScopedMediaWriteDefault`, around media of the test's own making: nothing
/// tracked may be mounted while it says "writable".
inline std::atomic<int>& mediaWriteDefaultOverride()
{
    static std::atomic<int> value{-1};
    return value;
}

inline bool mediaWritableByDefault()
{
    if (const int forced = mediaWriteDefaultOverride().load(std::memory_order_relaxed); forced >= 0)
        return forced != 0;
    static const bool writable = [] {
        const char* e = std::getenv("POM2_MEDIA_WRITE_DEFAULT");
        if (!e || !*e) return true;
        return !(e[0] == 'p' || e[0] == 'P' || e[0] == '0' ||
                 e[0] == 'n' || e[0] == 'N' || e[0] == 'f' || e[0] == 'F');
    }();
    return writable;
}

/// The `*_writeback` value to PERSIST for a drive whose live flag is `live`.
/// `false` there is the legacy opt-out that the next launch migrates into a
/// notch on the disk file (StorageCoordinator::migrateLegacyWriteBack). A
/// process protected by DEFAULT (POM2_MEDIA_WRITE_DEFAULT=protected) has every
/// flag off without the user opting out of anything, and used to save those
/// `false`s: the next normal launch then chmod'ed every mounted image
/// read-only. Such a process records the default, never an opt-out.
inline bool persistedWriteBack(bool live)
{
    return live || !mediaWritableByDefault();
}

/// The test seam's only door: the policy `writable` until the scope ends,
/// then whatever it was.
class ScopedMediaWriteDefault
{
public:
    explicit ScopedMediaWriteDefault(bool writable)
        : previous_(mediaWriteDefaultOverride().exchange(writable ? 1 : 0)) {}
    ~ScopedMediaWriteDefault() { mediaWriteDefaultOverride().store(previous_); }
    ScopedMediaWriteDefault(const ScopedMediaWriteDefault&) = delete;
    ScopedMediaWriteDefault& operator=(const ScopedMediaWriteDefault&) = delete;

private:
    int previous_;
};

/// The legacy `*_writeback = false` keys migrated to a notch in this process
/// (StorageCoordinator::migrateLegacyWriteBack), so the quit can write them
/// back `true` whichever family of bays they belong to. Header-only: the
/// migration and the persistence live in two translation units that the
/// tests do not always link together.
struct LegacyWriteBackMigration {
    std::mutex            mutex;
    std::set<std::string> keys;
};
inline LegacyWriteBackMigration& legacyWriteBackMigration()
{
    static LegacyWriteBackMigration m;
    return m;
}

} // namespace pom2
