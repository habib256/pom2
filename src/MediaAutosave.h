// POM2 — GPL-3.0-or-later
//
// MediaAutosave — background persistence for WHOLE-IMAGE removable media:
// the 5.25" `DiskImage` and the 3.5" `Disk35Image`, wherever they are mounted
// (Disk II drives, the //c+ Sony drives, SmartPort / Liron 3.5" units).
//
// Block devices already autosave (`Block512Backing_WriteBack.cpp`); a floppy
// only reached its host file on eject, swap, quit or profile switch, so
// anything that inspected the file while the disk was in the drive — a test,
// a script, a second program, a user's backup — saw the stale bytes, and a
// crash lost the whole session's writes. This is the same policy for them:
//
//   * a guest write bumps the medium's write serial;
//   * once the medium has been QUIET for `kQuiet` (a DOS SAVE is one burst
//     of sectors, and each capture costs the rewind history — see below), the
//     poll captures the complete payload under `stateMutex` (a memcpy) and
//     hands it to the injected `MediaCommitExecutor` — on the desktop ONE
//     worker thread, owned by the runtime layer — which writes it unlocked;
//   * dirty state stays set until the commit lands, and is retired only if
//     nothing was written since the capture — a failure keeps everything and
//     retries after `kRetry`, backing off to `kRetryMax` while it keeps
//     failing.
//
// Ordering. The explicit paths (eject, swap, flushAll, the //c+ firmware
// eject queue) commit on their own threads, so two captures of the same mount
// can race. Every capture takes a process-wide sequence number, and
// `commitMediaInOrder` refuses to let an OLDER capture replace a file a newer
// capture of the same mount already reached: the newest capture always
// carries every unconfirmed write (dirty flags are kept until confirmation),
// so "newest wins" is exactly right. The same mutex serialises every media
// commit, which is also what a sector format's read-modify-write needs.
//
// External change. A mounted image is a FILE, and the user's other tools
// (a file utility, a script, a second emulator, a sync client restoring an
// older copy) can rewrite it while it sits in the drive. Every commit used to
// replace the file with the mount's view of it, so whatever the other program
// wrote was lost without a word — and for a sector format, whose commit lays
// the guest's dirty tracks over the file's current bytes, the result was a
// disk made of two unrelated states (a catalog track from one, the data it
// names from the other). So a commit first checks that the file is still the
// one this process knows (`MediaFileStamp`): the bytes the mount read, or the
// bytes a commit of ours left there. When it is not, the file is LEFT ALONE
// and the guest's complete version goes to a sibling
// (`<name>.guest-<timestamp><ext>`), for this commit and every later one of
// that mount — the mount is *diverted*. Nothing is merged: two programs that
// both wrote a volume cannot be reconciled below the file system, and the
// user is the only one who knows which half they want.
// [D] Casso `ExternalChangePolicy.cpp` @ 2d899adf — the same policy (the
//     guest's version to a timestamped sibling, the external file untouched),
//     which is where the idea was taken from; the mechanism here is POM2's.
//
// A file that is GONE (nothing at its name) is nobody else's, and is written
// again whole — but only while its folder is still on the file system the
// image was read from (`MediaFileStamp::volume`, `mediaFolderOnItsVolume`).
// A volume that dropped from a static mount point leaves an empty directory
// on the root file system; a save there is refused and retried instead.
//
// Header-only on purpose: `DiskImage.cpp` and `Disk35Image.cpp` are linked by
// well over a hundred targets, and none of them should need a new source.
// Media layer: no threads here (cmake/Pom2Architecture.cmake) — the worker
// lives beside the block executor in BlockWriteBackExecutor.cpp.

#ifndef POM2_MEDIA_AUTOSAVE_H
#define POM2_MEDIA_AUTOSAVE_H

#include "AtomicFileReplace.h"
#include "Logger.h"
#include "MediaFileLock.h"
#include "MediaNotch.h"
#include "MediaRescue.h"
#include "ServedMediaFiles.h"
#include "Utf8Path.h"

#include <algorithm>
#include <chrono>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <sys/stat.h>   // mediaVolumeId: st_dev (POSIX), _wstat64 (Windows)

namespace pom2 {

struct MediaCommitResult {
    bool        ok = false;
    std::string error;
    /// Non-empty when the image file was changed by another program and the
    /// guest's version went to this sibling instead (see the file comment).
    /// `ok` is true then: the guest's writes ARE on disk, just not in the
    /// file the mount names.
    std::string divertedTo;
};

/// What a media file looked like when this process last knew its contents:
/// at mount, or after one of its own commits. Size can rule out a match.
/// When available, `hash` (FNV-1a 64 of the bytes, 0 = not taken) decides
/// whether the contents match even if the modification times are equal.
struct MediaFileStamp {
    bool           known = false;   ///< false: no check is made against it
    std::uintmax_t size  = 0;
    std::int64_t   mtime = 0;       ///< file_time_type ticks
    std::uint64_t  hash  = 0;
    /// The file system of the FOLDER the file was in (`mediaVolumeId` of
    /// `mediaFolderOf`), because that is what is compared later. Not the
    /// file's own: the two can differ with nothing wrong. [B] Linux
    /// v6.12 Documentation/filesystems/overlayfs.rst: "While directories will
    /// report an st_dev from the overlay-filesystem, non-directory objects
    /// may report an st_dev from the lower filesystem or upper filesystem".
    /// Until 2026-12-23 it was the file's, and there a file that was gone
    /// was never written again. Meaningful even
    /// when `known` is false: a diverted hard disk keeps its image's volume
    /// for the copy it writes beside it (`volumeOnly`).
    bool           volumeKnown = false;
    std::uint64_t  volume      = 0;

    bool sameTimeAndSize(const MediaFileStamp& o) const {
        return known && o.known && size == o.size && mtime == o.mtime;
    }
    static MediaFileStamp volumeOnly(const MediaFileStamp& s) {
        MediaFileStamp v;
        v.volumeKnown = s.volumeKnown;
        v.volume      = s.volume;
        return v;
    }
};

/// The id of the file system holding `p`, links followed: `st_dev`. On
/// Windows `_wstat64` gives the DRIVE number there, so a volume mounted
/// into an NTFS folder and then removed is not told apart from the drive
/// its empty folder is on; a removed drive letter takes the whole path with
/// it, and the save fails there anyway. False when `p` cannot be looked at.
using MediaVolumeProbe = bool (*)(const std::filesystem::path&, std::uint64_t&);
/// Tests only: replaces the stat call, to fake a volume that drops.
inline std::atomic<MediaVolumeProbe>& mediaVolumeProbeOverride()
{
    static std::atomic<MediaVolumeProbe> probe{nullptr};
    return probe;
}
inline bool mediaVolumeId(const std::filesystem::path& p, std::uint64_t& id)
{
    if (const MediaVolumeProbe probe = mediaVolumeProbeOverride().load()) return probe(p, id);
#ifdef _WIN32
    struct _stat64 st{};
    if (_wstat64(p.c_str(), &st) != 0) return false;
#else
    struct stat st{};
    if (::stat(p.c_str(), &st) != 0) return false;
#endif
    id = static_cast<std::uint64_t>(st.st_dev);
    return true;
}

/// Whether the folder that holds (or held) `path` is still on the file system
/// the file was on (`was`). The case it exists for (bug hunt 2026-12-22): a
/// Linux static mount point (`/mnt/usb` from fstab) whose volume dropped —
/// the image is gone, the empty directory stays, and it now belongs to the
/// ROOT file system. A save that recreated the image there, or a copy
/// beside it, landed on the wrong disk, was reported saved, and was hidden
/// under the volume once it came back. False too when the folder cannot be
/// looked at; true when `was` names no volume (a payload assembled by hand).
/// Asked only about an image that is GONE: a volume mounted again can come
/// back under another id, and an image that is there needs no other proof
/// (`mediaCopyFolderUsable`).
/// The verdict is recorded for the rescue at quit (`noteMediaFolderOffVolume`,
/// MediaRescue.h), which then writes its copy elsewhere.
inline std::filesystem::path mediaFolderOf(const std::string& path)
{
    const std::filesystem::path real = resolveReplaceTarget(pom2::fsPath(path));
    return real.has_parent_path() ? real.parent_path() : std::filesystem::path(".");
}
inline bool mediaFolderOnItsVolume(const std::string& path, const MediaFileStamp& was)
{
    if (!was.volumeKnown) return true;
    const std::filesystem::path folder = mediaFolderOf(path);
    std::uint64_t now = 0;
    const bool same = mediaVolumeId(folder, now) && now == was.volume;
    noteMediaFolderOffVolume(folder, !same);
    return same;
}

/// Whether `copy` — a diverted mount's `.guest-` file, not there (yet) — may
/// be made in its folder. Yes when `image`, the file the mount was diverted
/// from, can still be found under its own name: whatever holds it is mounted,
/// and the copy goes beside that name. The folder's volume alone refused such
/// a copy for ever (2026-12-23): an image mounted through a link to another
/// volume (the copy goes beside the LINK), or a volume mounted again under a
/// new id. With the image gone too, the volume decides, as for the image
/// (so a copy beside a link to another volume, deleted along with the image, is
/// refused there and left to the rescue).
inline bool mediaCopyFolderUsable(const std::string& copy, const std::string& image,
                                  const MediaFileStamp& was)
{
    if (!mediaImageIsThere(pom2::fsPath(image))) return mediaFolderOnItsVolume(copy, was);
    noteMediaFolderOffVolume(mediaFolderOf(copy), false);
    return true;
}

/// The sentence a refused save gives when `mediaFolderOnItsVolume` is false.
inline std::string mediaVolumeGoneError(const std::string& path)
{
    return "the volume that held " + path + " is no longer mounted (its folder "
           "is now on another disk, or cannot be read); nothing was written, and "
           "the save is retried until the volume is back";
}

inline std::uint64_t hashMediaBytes(const std::uint8_t* data, std::size_t n,
                                    std::uint64_t h = 0xcbf29ce484222325ull)
{
    for (std::size_t i = 0; i < n; ++i) { h ^= data[i]; h *= 0x100000001b3ull; }
    return h ? h : 1;   // 0 is "not taken"
}

/// Stat `path`; with `withHash`, read it too. Not `known` when the file is
/// missing or unreadable. Never called with `stateMutex` held.
inline MediaFileStamp stampMediaFile(const std::string& path, bool withHash)
{
    namespace fs = std::filesystem;
    MediaFileStamp s;
    std::error_code ec;
    if (!fs::is_regular_file(pom2::fsPath(path), ec) || ec) return s;
    const auto size = fs::file_size(pom2::fsPath(path), ec);
    if (ec) return s;
    const auto time = fs::last_write_time(pom2::fsPath(path), ec);
    if (ec) return s;
    s.size  = size;
    s.mtime = static_cast<std::int64_t>(time.time_since_epoch().count());
    s.volumeKnown = mediaVolumeId(mediaFolderOf(path), s.volume);
    if (withHash) {
        std::ifstream f(pom2::fsPath(path), std::ios::binary);
        if (!f) return s;
        std::uint64_t h = 0xcbf29ce484222325ull;
        char buf[65536];
        for (auto remaining = s.size; remaining != 0;) {
            const auto chunk = static_cast<std::size_t>(
                std::min<std::uintmax_t>(remaining, sizeof(buf)));
            if (!f.read(buf, static_cast<std::streamsize>(chunk))) return s;
            for (std::size_t i = 0; i < chunk; ++i) {
                h ^= static_cast<std::uint8_t>(buf[i]);
                h *= 0x100000001b3ull;
            }
            remaining -= chunk;
        }
        if (f.peek() != std::char_traits<char>::eof() || f.bad()) return s;
        s.hash = h ? h : 1;
    }
    s.known = true;
    return s;
}

/// The stamp of a file whose bytes the caller has just read: stat FIRST, then
/// read, then call this with the bytes — a writer that slips in between is
/// then seen as a change at the next commit instead of being missed.
inline MediaFileStamp stampMediaFile(const std::string& path,
                                     const std::uint8_t* data, std::size_t n)
{
    MediaFileStamp s = stampMediaFile(path, /*withHash=*/false);
    if (s.known) s.hash = hashMediaBytes(data, n);
    return s;
}

/// The image file is GONE: nothing at all at its name — for a link, at the
/// last name the save would write through (`resolveReplaceTarget`), so a
/// dangling link to a missing file is gone too. NOT gone: a name that holds
/// something other than a regular file (a FIFO, a socket, a directory) or
/// that could not be looked at (ELOOP, EACCES): `stampMediaFile` says "not
/// known" for all of them alike, but only a vanished file may be written
/// again whole; the others are no file this process recognises and are
/// never replaced (bug hunt 2026-12-22).
inline bool mediaFileIsGone(const std::string& path)
{
    namespace fs = std::filesystem;
    std::error_code ec;   // set for not_found too: the TYPE decides
    const fs::path real = resolveReplaceTarget(pom2::fsPath(path));
    return fs::symlink_status(real, ec).type() == fs::file_type::not_found;
}

inline bool matchesMediaVersion(const MediaFileStamp& actual, const MediaFileStamp& expected)
{
    if (expected.hash == 0) return actual.sameTimeAndSize(expected);
    return actual.known && expected.known && actual.size == expected.size &&
        actual.hash == expected.hash;
}

/// Read the file at most once to compare it against the eligible versions.
/// A metadata-only stamp is used by VSDrive after each small in-place write.
inline bool fileMatchesMediaVersion(const std::string& path, MediaFileStamp actual,
                                    const MediaFileStamp& expected,
                                    const MediaFileStamp& alternate = {})
{
    auto matches = [&] {
        return matchesMediaVersion(actual, expected) || matchesMediaVersion(actual, alternate);
    };
    if (matches()) return true;
    auto canMatchHash = [&](const MediaFileStamp& candidate) {
        return candidate.known && candidate.hash != 0 && candidate.size == actual.size;
    };
    if (!actual.known || actual.hash != 0 ||
        (!canMatchHash(expected) && !canMatchHash(alternate))) return false;
    actual = stampMediaFile(path, /*withHash=*/true);
    return matches();
}

/// One commit handed to the executor. `wait()` may block; `ready()` never
/// does. Dropping the handle must not block either: an image is dropped under
/// `stateMutex` (eject, remount) while its commit may still be running.
class MediaCommitOperation {
public:
    virtual ~MediaCommitOperation() = default;
    virtual bool ready() const = 0;
    virtual MediaCommitResult wait() = 0;
};

/// The runtime transport that runs a commit off the machine lock — injected,
/// like `Block512Backing::WriteBackExecutor`, because the media layer owns no
/// threads. The desktop one is `pom2::mediaCommitExecutor()`
/// (BlockWriteBackExecutor.h): one worker, commits in submission order.
class MediaCommitExecutor {
public:
    virtual ~MediaCommitExecutor() = default;
    /// Must not block: it is called with `stateMutex` held.
    virtual std::shared_ptr<MediaCommitOperation>
    submit(std::function<MediaCommitResult()> work) = 0;
};

namespace detail {
struct MediaCommitOrder {
    struct Mount {
        uint64_t    landed = 0;   ///< newest capture sequence that reached disk
        std::string divertedTo;   ///< where this mount writes since a conflict
    };
    /// A file POM2 made BESIDE an image — a diverted mount's `.guest-…`
    /// copy, a refused save's `.recovered.woz` — and what it left there.
    /// Unlike `own`, the record belongs to ONE mount (its lineage): such a
    /// file is that mount's alone, and a commit of any other mount that
    /// finds it must treat it as a stranger's.
    struct SideFile {
        uint64_t       lineage = 0;
        MediaFileStamp stamp;
        /// Write-protected by this process's own notch, which protects the
        /// mount saving into it at the same moment (`noteMediaSideFileNotch`).
        bool           notched = false;
    };
    std::mutex                                      m;
    std::unordered_map<std::string, Mount>          mounts;  ///< path + lineage
    /// What a commit of THIS process last left at a path, whichever mount
    /// made it: two drives holding one image must not take each other's
    /// saves for a stranger's.
    std::unordered_map<std::string, MediaFileStamp> own;     ///< path
    std::unordered_map<std::string, SideFile>       sideFiles;   ///< path
    static MediaCommitOrder& instance() {
        // Leaked: a commit may still be finishing while statics are torn down.
        static MediaCommitOrder* o = new MediaCommitOrder;
        return *o;
    }
};

/// The side files a LIVE mount writes to, each with a token the mount owns
/// (`MediaAutosave::holdToken`): the token dies with the mount, and the file
/// is free again. Raw path strings only — registering runs under
/// `stateMutex`, where a `stat` has no business; the comparison is made by
/// the caller, unlocked (`pom2::imageMountedElsewhere`).
struct MediaSideFileHolds {
    struct Entry {
        std::string               path;
        std::weak_ptr<const void> holder;
    };
    std::mutex         m;
    std::vector<Entry> entries;
    static MediaSideFileHolds& instance() {
        static MediaSideFileHolds* h = new MediaSideFileHolds;   // leaked, as above
        return *h;
    }
};

/// `<dir>/<stem>.guest-YYYYMMDD-HHMMSS<ext>`, never an existing file. The
/// extension is kept last so the copy mounts as what it is.
inline std::string divertedSiblingFor(const std::string& path)
{
    namespace fs = std::filesystem;
    const fs::path p(pom2::fsPath(path));
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
    const std::string base = pom2::stemWithRoom(pom2::utf8(p.stem())) + ".guest-" + stamp;
    // A million names: the directory runs out of room long before the loop
    // does, so the unchecked `-x` name below is not reached in practice (it
    // was after 999, and a diverted commit then replaced an existing file).
    for (int n = 1; n < 1000000; ++n) {
        fs::path candidate = p.parent_path() /
            pom2::fsPath(base + (n > 1 ? "-" + std::to_string(n) : std::string()) +
             pom2::utf8(p.extension()));
        std::error_code ec;
        if (!fs::exists(candidate, ec)) return pom2::utf8(candidate);
    }
    return pom2::utf8(p.parent_path() / pom2::fsPath(base + "-x" + pom2::utf8(p.extension())));
}
}  // namespace detail

/// Mark `path` — a diverted mount's sibling, a refused save's recovery copy —
/// as written by the mount that owns `holder`, for as long as that mount
/// lives. "One image, one drive" then refuses to mount it elsewhere: a second
/// drive saving into the file its first mount also writes is the two-views
/// hazard that rule exists for, and the first mount's next save replaced
/// whatever the second had written (bug hunt 2026-12-01). No file I/O: safe
/// under `stateMutex`. An expired or empty `holder` holds nothing.
inline void holdMediaSideFile(const std::string& path, const std::weak_ptr<const void>& holder)
{
    if (path.empty() || holder.expired()) return;
    auto& h = detail::MediaSideFileHolds::instance();
    std::lock_guard<std::mutex> lk(h.m);
    auto& e = h.entries;
    e.erase(std::remove_if(e.begin(), e.end(),
                           [](const detail::MediaSideFileHolds::Entry& x) { return x.holder.expired(); }),
            e.end());
    for (const auto& x : e)
        if (x.path == path && !x.holder.owner_before(holder) && !holder.owner_before(x.holder))
            return;
    e.push_back({path, holder});
}

/// The reverse of `holdMediaSideFile`, for a side file its mount ABANDONS:
/// another program rewrote it, so the mount carries on under a fresh name
/// and never writes this one again. Left held, it stayed refused by "one
/// image, one drive" — as a mount's own copy — until that mount died,
/// although it is now the other program's file (bug hunt 2026-12-01).
/// Only `holder`'s hold goes; an empty `holder` (a commit that was given
/// none, whose hold was taken at collect time by `noteDiversion`) releases
/// every hold on `path`: a side file belongs to one mount (its lineage).
inline void unholdMediaSideFile(const std::string& path, const std::weak_ptr<const void>& holder)
{
    if (path.empty()) return;
    const std::weak_ptr<const void> none;
    const bool any = !holder.owner_before(none) && !none.owner_before(holder);
    auto& h = detail::MediaSideFileHolds::instance();
    std::lock_guard<std::mutex> lk(h.m);
    auto& e = h.entries;
    e.erase(std::remove_if(e.begin(), e.end(),
                           [&](const detail::MediaSideFileHolds::Entry& x) {
                               return x.path == path &&
                                      (any || (!x.holder.owner_before(holder) &&
                                               !holder.owner_before(x.holder)));
                           }),
            e.end());
}

/// Every side file a live mount holds, as registered (compare them as files,
/// unlocked — `pom2::sameImageFile`).
inline std::vector<std::string> heldMediaSideFiles()
{
    auto& h = detail::MediaSideFileHolds::instance();
    std::lock_guard<std::mutex> lk(h.m);
    std::vector<std::string> out;
    for (const auto& x : h.entries)
        if (!x.holder.expired()) out.push_back(x.path);
    return out;
}

/// A fresh capture sequence number (see the file comment), also used to name
/// a mount's lineage. Never 0.
inline uint64_t nextMediaCaptureSeq()
{
    static std::atomic<uint64_t> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

/// Counts the moments a mounted medium began saving into a file other than
/// the one its settings key names: a floppy's first `.guest-…` sibling
/// (`MediaAutosave::noteDiversion`), a hard disk's copy once it exists
/// (Block512Backing.cpp). The keys used to learn of it only at the next
/// Apply, machine switch or clean quit, so a crash in between relaunched on
/// the other program's file. The host compares it once a frame and rewrites
/// the media keys when it moved (`StorageCoordinator::persistMediaDiversions`).
inline std::atomic<uint64_t>& mediaDiversionEpoch()
{
    static std::atomic<uint64_t> epoch{0};
    return epoch;
}

/// The file work of one commit. `target` is where to write: the image, or
/// the sibling a diverted mount writes to. `wholeSurface` is true for the
/// sibling — the callee must then write the medium's COMPLETE contents and
/// take nothing from the file at the mount's own path, which belongs to
/// somebody else now — and for an image whose file is gone, which is written
/// again whole (there is no file left to keep untouched tracks from).
using MediaCommitWrite =
    std::function<bool(const std::string& target, bool wholeSurface, std::string& error)>;

/// One key per FILE, whatever its spelling: a symlink, "a/../b", a relative
/// path. What this process wrote (`own`) is found again under another
/// spelling of the same copy (bug hunt 2026-11-25). A relative path still
/// resolves against the working directory of the moment: an SDK host passes
/// absolute paths (docs/SDK.md).
inline std::string mediaPathKey(const std::string& path)
{
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(pom2::fsPath(path), ec);
    if (ec) return path;
    std::string key = pom2::utf8(std::filesystem::weakly_canonical(absolute, ec));
    return ec || key.empty() ? pom2::utf8(absolute.lexically_normal()) : key;
}

namespace detail {
/// The image files live mounts were read from (`MountedMediaFileHold`): one
/// table for the process, so code with no machine at hand — the media cache
/// tidying its own files (MediaSource.cpp) — can ask whether a drive uses a
/// file, whichever host (desktop, libretro core, headless) did the mount.
/// The table is this process's; each entry's token is also a `MediaFileLock`
/// (MediaFileLock.h), which another POM2 process on this computer tests when
/// its own table says no (`mediaFileIsMounted`).
struct MountedMediaFiles {
    struct Entry {
        std::string                        path;
        std::weak_ptr<const MediaFileLock> holder;
    };
    std::mutex         m;
    std::vector<Entry> entries;
    static MountedMediaFiles& instance() {
        static MountedMediaFiles* t = new MountedMediaFiles;   // leaked, as above
        return *t;
    }
};
}  // namespace detail

/// A medium's claim on the image file it was read from, for as long as the
/// medium lives: `DiskImage`, `Disk35Image` and `Block512Backing` hold one,
/// taken when a file is mounted and dropped at eject. It moves with the
/// medium — a two-phase mount builds the image off the lock and moves it
/// into the drive; an eject moves it out to be saved, so the file stays
/// held until that save is done — and a copy shares it.
///
/// Its lock (MediaFileLock.h) is file I/O on the local temporary folder, so
/// neither end of it belongs under `stateMutex`: `hold` is called in phase 1
/// of a mount, with no lock held (`Block512Backing::readImageFile` carries
/// the claim in its `PreparedImage`), and phase 2 only MOVES it in
/// (`adopt`); a claim dropped under the lock goes to the thread's
/// `DeferMediaFileReleases`, which releases it after the lock is let go.
class MountedMediaFileHold {
public:
    MountedMediaFileHold() = default;
    MountedMediaFileHold(const MountedMediaFileHold&) = default;
    MountedMediaFileHold& operator=(const MountedMediaFileHold&) = default;
    MountedMediaFileHold(MountedMediaFileHold&& other) noexcept
        : token_(std::move(other.token_)), path_(std::move(other.path_))
    {
        other.path_.clear();
    }
    MountedMediaFileHold& operator=(MountedMediaFileHold&& other) noexcept
    {
        if (this != &other) {
            token_ = std::move(other.token_);
            path_  = std::move(other.path_);
            other.path_.clear();
        }
        return *this;
    }
    friend void swap(MountedMediaFileHold& a, MountedMediaFileHold& b) noexcept
    {
        a.token_.swap(b.token_);
        a.path_.swap(b.path_);
    }

    /// Take a claim on `path` (file I/O: the cross-process lock).
    void hold(const std::string& path) {
        token_.reset();
        path_.clear();
        if (path.empty()) return;
        token_ = std::shared_ptr<const MediaFileLock>(new MediaFileLock(path),
                                                      detail::MediaFileLockRelease{});
        path_ = path;
        auto& t = detail::MountedMediaFiles::instance();
        std::lock_guard<std::mutex> lk(t.m);
        auto& e = t.entries;
        e.erase(std::remove_if(e.begin(), e.end(),
                               [](const detail::MountedMediaFiles::Entry& x) { return x.holder.expired(); }),
                e.end());
        e.push_back({path, token_});
    }
    void release() { token_.reset(); path_.clear(); }

    /// Whether this is a claim on `path`, spelt exactly so (the lock's key is
    /// the spelling: another spelling of the same file is another claim).
    bool holds(const std::string& path) const { return token_ && !path.empty() && path_ == path; }

    /// Become the claim on `path` without taking a new one when one exists:
    /// `incoming`'s (phase 1's, taken with no lock held) is swapped in, and
    /// the claim given up goes back into `incoming` for its owner to drop;
    /// failing that, this claim stays when it already names `path`. Only
    /// when neither does is a claim taken here — the caller is then on an
    /// inline route (a hand-built image, a same-file re-read).
    void adopt(const std::string& path, MountedMediaFileHold* incoming = nullptr) {
        if (incoming && incoming->holds(path)) { swap(*this, *incoming); return; }
        if (holds(path)) return;
        hold(path);
    }

private:
    std::shared_ptr<const MediaFileLock> token_;
    std::string path_;
};

/// Every image file a live medium holds, as each mount spelt it.
inline std::vector<std::string> mountedMediaFiles()
{
    auto& t = detail::MountedMediaFiles::instance();
    std::lock_guard<std::mutex> lk(t.m);
    std::vector<std::string> out;
    for (const auto& x : t.entries)
        if (!x.holder.expired()) out.push_back(x.path);
    return out;
}

/// Keep every live claim's lock file seen (`MediaFileLock::refresh`): its
/// times set to now, and the file made again if a temporary-folder cleaner
/// removed it — macOS's `tmp_cleaner` deletes what has not been touched for
/// three days, open or locked (MediaFileLock.h). At most once per `every`;
/// zero forces it. Call it from a periodic place on a thread that holds no
/// `stateMutex` and is not the CPU worker: the desktop's frame loop
/// (main.cpp, between two frames), the libretro core's `retro_run`. The
/// last copy of a claim dropped meanwhile is released on this thread.
/// Returns how many claims were looked at.
inline std::size_t refreshMountedMediaFiles(
    std::chrono::steady_clock::duration every = std::chrono::hours(1))
{
    static std::atomic<std::int64_t> last{std::numeric_limits<std::int64_t>::min()};
    const std::int64_t now = std::chrono::steady_clock::now().time_since_epoch().count();
    std::int64_t before = last.load(std::memory_order_relaxed);
    if (before != std::numeric_limits<std::int64_t>::min() && now - before < every.count())
        return 0;
    if (!last.compare_exchange_strong(before, now, std::memory_order_relaxed)) return 0;
    std::vector<std::shared_ptr<const MediaFileLock>> live;
    {
        auto& t = detail::MountedMediaFiles::instance();
        std::lock_guard<std::mutex> lk(t.m);
        for (const auto& x : t.entries)
            if (auto lock = x.holder.lock()) live.push_back(std::move(lock));
    }
    for (const auto& lock : live) (void)lock->refresh();   // the I/O, out of the table's mutex
    return live.size();
}

/// Whether a live medium of THIS process holds `path` — the FILE, whatever
/// its spelling: a symlink, a relative path, or another case on a
/// case-insensitive host (`equivalent` asks the file system), and the same
/// key as `mediaPathKey` when the file is gone. The table only: no lock file
/// is asked, so a holder that also took one (the ADT server's claim,
/// ServedMediaFiles.h) can ask it after its own claim. Stats: never call it
/// with `stateMutex` held.
inline bool mediaFileHeldByDrive(const std::string& path)
{
    if (path.empty()) return false;
    const std::string key = mediaPathKey(path);
    for (const std::string& held : mountedMediaFiles()) {
        std::error_code ec;
        if (std::filesystem::equivalent(pom2::fsPath(held), pom2::fsPath(path), ec) && !ec) return true;
        if (mediaPathKey(held) == key) return true;
    }
    return false;
}

/// `mediaFileHeldByDrive`, or a file this process's ADT server serves
/// (`mediaFileServed`, ServedMediaFiles.h), then whether ANOTHER POM2
/// process on this computer holds it — a drive, or a file its ADT server
/// serves (`mediaFileLockedElsewhere`, by the path's text and its canonical
/// form; "no" whenever that cannot be told). Stats: never call it with
/// `stateMutex` held.
inline bool mediaFileIsMounted(const std::string& path)
{
    if (path.empty()) return false;
    return mediaFileHeldByDrive(path) || mediaFileServed(path) || mediaFileLockedElsewhere(path);
}

/// What a commit finds at a side file it is about to write (see
/// `MediaCommitOrder::SideFile`).
enum class MediaSideFileState {
    Absent,     ///< nothing there: writing it loses nothing
    Ours,       ///< exactly what THIS mount (`lineage`) last wrote there
    Stranger,   ///< anything else — another program's, another mount's, a
                ///< leftover of an earlier run: never replaced
};

/// With the commit-order lock held — inside `commitMediaInOrder` or a
/// `MediaCommitWrite` callback, which runs under it. `hash`, when given,
/// receives the content hash of an `Ours` file (0 when not known).
inline MediaSideFileState mediaSideFileStateLocked(const std::string& path, uint64_t lineage,
                                                   std::uint64_t* hash = nullptr)
{
    namespace fs = std::filesystem;
    if (hash) *hash = 0;
    std::error_code ec;
    const auto st = fs::symlink_status(pom2::fsPath(path), ec);
    if (ec || !fs::exists(st)) return MediaSideFileState::Absent;
    MediaFileStamp now = stampMediaFile(path, /*withHash=*/false);
    auto& order = detail::MediaCommitOrder::instance();
    const auto it = order.sideFiles.find(mediaPathKey(path));
    // A link, a directory, a file no mount of ours wrote: not ours to replace.
    if (!fs::is_regular_file(st) || !now.known ||
        it == order.sideFiles.end() || it->second.lineage != lineage ||
        !it->second.stamp.known)
        return MediaSideFileState::Stranger;
    // Write-protected since this mount wrote it by something other than
    // POM2's own notch (a chmod, another tool): the file is not ours to
    // replace either. A chmod moves neither the time nor the size, so the
    // test below read it as untouched, and the atomic replace carried the
    // read-only mode over onto new contents (a rename does not ask the
    // target). POM2's notch is different: it protects the drive in the same
    // step, so what still arrives are writes the guest made BEFORE the tick
    // — the ones a notched image takes too (pinned by media_notch). Read as
    // a stranger's, they went to a fresh copy, writable, which the settings
    // then named: the disk the user had just protected came back writable
    // at the next rebuild or launch.
    if (!it->second.notched && pom2::mediaFileIsReadOnly(path))
        return MediaSideFileState::Stranger;
    const MediaFileStamp& mine = it->second.stamp;
    if (!fileMatchesMediaVersion(path, now, mine)) return MediaSideFileState::Stranger;
    if (hash) *hash = mine.hash;
    return MediaSideFileState::Ours;
}

/// With the commit-order lock held: `path`, a side file, was just written by
/// the mount `lineage` — with `data` when the caller has the bytes (the file
/// is then not read back).
inline void noteMediaSideFileLocked(const std::string& path, uint64_t lineage,
                                    const std::uint8_t* data = nullptr, std::size_t n = 0)
{
    auto& order = detail::MediaCommitOrder::instance();
    auto& entry = order.sideFiles[mediaPathKey(path)];
    // A commit into a file this mount's notch protects keeps it protected.
    const bool notched = entry.notched && entry.lineage == lineage;
    entry = {lineage,
             data ? stampMediaFile(path, data, n) : stampMediaFile(path, /*withHash=*/true),
             notched};
}

/// POM2's own notch was put on (`notched`) or taken off a side file that a
/// mount saves into — and that the same notch protects in that drive — so
/// the mount's remaining commits still land there (`mediaSideFileStateLocked`).
/// Only for such a file: a recovery copy no drive saves into, notched, must
/// stay a stranger's, or the drive's next failed save would rewrite it. Call
/// it BEFORE the chmod that protects and AFTER the one that unprotects, so no
/// commit finds the file read-only and unmarked in between. No effect on a
/// file no commit wrote. Stats: never with `stateMutex` held.
inline void noteMediaSideFileNotch(const std::string& path, bool notched)
{
    if (path.empty()) return;
    const std::string key = mediaPathKey(path);
    auto& order = detail::MediaCommitOrder::instance();
    std::lock_guard<std::mutex> lk(order.m);
    const auto it = order.sideFiles.find(key);
    if (it != order.sideFiles.end()) it->second.notched = notched;
}

/// A mount read `path` and found `mounted`. If this process wrote that file
/// EARLIER and it no longer looks like what was written, the record of that
/// write describes a file that is gone: forgotten, so that mediaFileIsOurs's
/// "has this process written since the mount?" is not answered from another
/// mount's history (a backup put back with an older date, then remounted,
/// had every save diverted — bug hunt 2026-12-03, second pass).
inline void forgetStaleOwnMediaStamp(const std::string& path, const MediaFileStamp& mounted)
{
    if (!mounted.known) return;
    auto& order = detail::MediaCommitOrder::instance();
    std::lock_guard<std::mutex> lk(order.m);
    const auto it = order.own.find(mediaPathKey(path));
    if (it != order.own.end() && !matchesMediaVersion(mounted, it->second))
        order.own.erase(it);
}

/// Whether the file at `path` is still the one a mount read (`mounted`) or
/// the one this process last wrote there: false means another program
/// replaced it. A hard disk's commit asks this (Block512Backing.cpp); a
/// floppy's is inside commitMediaInOrder.
inline bool mediaFileIsOurs(const std::string& path, const MediaFileStamp& mounted)
{
    if (!mounted.known) return true;
    MediaFileStamp now = stampMediaFile(path, /*withHash=*/false);
    if (!now.known) return true;
    auto& order = detail::MediaCommitOrder::instance();
    MediaFileStamp own;
    {
        std::lock_guard<std::mutex> lk(order.m);
        const auto it = order.own.find(mediaPathKey(path));
        if (it != order.own.end()) own = it->second;
    }
    // The file as it was AT MOUNT stops being ours once this process has
    // written it since: found like that again, it was put back from outside
    // (a backup restored with its date, a sync client's older version), and
    // patching the guest's dirty blocks onto it cross-links the volume —
    // the very case this test exists for, accepted for the whole life of
    // the mount until 2026-12-03 (commitMediaInOrder has the floppies'
    // half). "Since" is read off the two dates: this function is not told
    // which mount wrote.
    const bool atMount = !own.known || own.mtime < mounted.mtime;
    return fileMatchesMediaVersion(path, now, own, atMount ? mounted : MediaFileStamp{});
}

/// After a commit this process made outside commitMediaInOrder (a hard
/// disk), with the bytes it wrote: the file is not read back.
inline void noteOwnMediaWrite(const std::string& path, const std::uint8_t* data, std::size_t n)
{
    auto& order = detail::MediaCommitOrder::instance();
    const auto stamp = stampMediaFile(path, data, n);
    std::lock_guard<std::mutex> lk(order.m);
    order.own[mediaPathKey(path)] = stamp;
}

/// Whether `now`, the date and size just read from `path`, is what this
/// process last wrote there. No content is read. Waits for a commit under way,
/// whose file lands before it is recorded. Never with `stateMutex` held.
inline bool isOwnMediaWrite(const std::string& path, const MediaFileStamp& now)
{
    auto& order = detail::MediaCommitOrder::instance();
    std::lock_guard<std::mutex> lk(order.m);
    const auto it = order.own.find(mediaPathKey(path));
    return it != order.own.end() && now.sameTimeAndSize(it->second);
}

/// For a file POM2 CREATED (a diverted hard disk's copy): whether it is still
/// exactly what a commit of this process last wrote there. There is no
/// mount-time stamp to fall back on — `mediaFileIsOurs` with an unknown
/// `mounted` waves everything through, which let a diverted HDV merge its
/// blocks into whatever another program had put at the copy's path (bug
/// hunt 2026-12-01). A missing file is "ours" (the caller decides what to do
/// with a copy that is gone); one this process never wrote is not.
inline bool mediaFileIsOurOwnWrite(const std::string& path)
{
    MediaFileStamp now = stampMediaFile(path, /*withHash=*/false);
    if (!now.known) {
        std::error_code ec;
        return !std::filesystem::exists(
            std::filesystem::symlink_status(pom2::fsPath(path), ec));
    }
    auto& order = detail::MediaCommitOrder::instance();
    MediaFileStamp own;
    {
        std::lock_guard<std::mutex> lk(order.m);
        const auto it = order.own.find(mediaPathKey(path));
        if (it != order.own.end()) own = it->second;
    }
    return fileMatchesMediaVersion(path, now, own);
}

/// Commit one whole-image capture of `path` taken at `seq` from the mount
/// `lineage`, in order: when a NEWER capture of the same mount has already
/// landed, this one is superseded and succeeds without writing. Ordering is
/// per mount, not per file — two drives holding the same image each save
/// their own tracks (a sector format merges them through its read-modify-
/// write), and one must never discard the other's. `seq == 0` (a payload
/// assembled by hand) is treated as the newest capture. The file work is
/// serialised against every other media commit.
///
/// `mounted` is the file as the mount read it (`known == false` skips the
/// external-change check: a payload assembled by hand, a test). When the
/// file is neither that nor what a commit of this process left there, the
/// mount is diverted — see the file comment — and `divertedTo`, when given,
/// receives the sibling's path (also on every later commit of that mount).
/// A file that is gone (`mediaFileIsGone`: nothing at its name) is no
/// stranger's: it is written again, whole (`wholeSurface`), whatever the
/// format. A name holding something not a regular file is diverted.
///
/// `holder`: the mount's hold token (`MediaAutosave::holdToken`), so the
/// sibling a diversion creates is held by that mount from before its first
/// byte is written (`holdMediaSideFile`). Empty: held only once the result
/// is collected (`MediaAutosave::noteDiversion`).
inline bool commitMediaInOrder(const std::string& path, uint64_t lineage,
                               uint64_t seq, const MediaFileStamp& mounted,
                               std::string& error, std::string* divertedTo,
                               const MediaCommitWrite& write,
                               const std::weak_ptr<const void>& holder = {})
{
    if (seq == 0) seq = nextMediaCaptureSeq();
    if (divertedTo) divertedTo->clear();
    const std::string pathKey = mediaPathKey(path);   // one key per file
    const std::string key = pathKey + '\n' + std::to_string(lineage);
    auto& order = detail::MediaCommitOrder::instance();
    // Another POM2's save of this image waits, or this one for it: the check
    // below, the write and the stamp are one step for both. Taken BEFORE the
    // commit-order mutex, as a hard disk's commit takes it (Block512Backing.cpp:
    // the file lock, then `mediaFileIsOurs`, which takes that mutex): taken
    // after it, a floppy commit waited for the file lock with the mutex held
    // while a hard-disk commit of the same file waited for the mutex with the
    // file lock held, for `kWait` (10 s), then wrote without the lock (bug
    // hunt 2026-12-16, pass 2; pinned by media_file_lock).
    const MediaCommitLock turn(pathKey);
    std::lock_guard<std::mutex> lk(order.m);
    auto& mount = order.mounts[key];
    if (mount.landed > seq) {
        error.clear();
        if (divertedTo) *divertedTo = mount.divertedTo;
        return true;
    }

    std::string target   = path;
    bool        diverted = !mount.divertedTo.empty();
    bool        gone     = false;   // the image file is no longer there
    // A name with nothing at it, in a folder that is no longer on the volume
    // the image was read from (mediaFolderOnItsVolume: an empty mount point):
    // nothing is written — neither the image again nor a copy beside it —
    // the commit fails, the medium stays dirty and the save is retried until
    // the volume is back (bug hunt 2026-12-22). The rescue at quit skips the
    // folder meanwhile (noteMediaFolderOffVolume). A sibling that is gone
    // while the image is there is no such case (mediaCopyFolderUsable).
    const auto refusedOffVolume = [&](const std::string& name) {
        if (!mediaFileIsGone(name) || mediaCopyFolderUsable(name, path, mounted)) return false;
        error = mediaVolumeGoneError(path);
        return true;
    };
    if (diverted) {
        target = mount.divertedTo;
        if (refusedOffVolume(target)) return false;
        // The sibling is a file like any other: another program can rewrite
        // it while this mount still saves there. It was replaced whole on
        // every commit, unchecked (bug hunt 2026-12-01). Changed from
        // outside → leave it, and carry on in a fresh sibling. A sibling that
        // is gone is simply written again: recreating it loses nothing.
        if (mediaSideFileStateLocked(target, lineage) == MediaSideFileState::Stranger) {
            // Abandoned for good (the new name is chosen below, before the
            // write): no longer this mount's, so no longer held by it.
            unholdMediaSideFile(mount.divertedTo, holder);
            target = detail::divertedSiblingFor(path);
            log().warn("Media", mount.divertedTo + " was changed by another program "
                       "or write-protected; it was left as it is, and the disk as "
                       "the guest sees it is saved to " + target + " from now on.");
        }
    } else if (mounted.known) {
        const auto now = stampMediaFile(path, /*withHash=*/false);
        const auto ownIt = order.own.find(pathKey);
        const auto own = ownIt != order.own.end() ? ownIt->second : MediaFileStamp{};
        // The file as it was AT MOUNT is ours only until this mount has
        // written it once. After that, a file that looks like the mount-time
        // one again was put back from outside (a backup restored with its
        // date, a sync client's older version) — exactly the case this check
        // exists for — and until 2026-12-03 it was taken as ours for the
        // whole life of the mount: the next commit laid the guest's dirty
        // tracks over the restored base (a sector image: catalog from now,
        // data from then), or replaced the restore whole.
        const bool atMount = mount.landed == 0 || !own.known;
        // Gone: nobody else's, so no diversion, and written again whole. A
        // sector image used to pre-fill from the missing file and fail every
        // retry until the rescue copy at quit, where a WOZ, a .nib and a 3.5"
        // were recreated (owner, 2026-12-17: "comme les woz et les 3,5"). A
        // hard disk still refuses (Block512Backing: an unplugged stick).
        // Gone means NOTHING there (mediaFileIsGone): a FIFO, a socket or a
        // stat error is "not known" too, and is diverted like a stranger's
        // file — a commit never replaces a file it does not recognise.
        gone = !now.known && mediaFileIsGone(path);
        if (gone && refusedOffVolume(path)) return false;
        const bool ours = gone ||
            fileMatchesMediaVersion(path, now, own, atMount ? mounted : MediaFileStamp{});
        if (!ours) {
            target   = detail::divertedSiblingFor(path);
            diverted = true;
        }
    }

    if (diverted) {
        if (mount.divertedTo.empty())
            log().warn("Media", path + " was changed by another program while "
                       "it was mounted. It was left as that program wrote it; "
                       "the disk as the guest sees it is saved to " + target +
                       " from now on. Eject and re-insert to load the changed file.");
        // Chosen once, before the write: a retry after a failed one (a full
        // disk, a track that no longer decodes) goes to the same name, not to
        // a new sibling — with a new recovery copy beside it — every time.
        mount.divertedTo = target;
        // Held by this mount before the first byte lands: from here on,
        // nothing else may mount the sibling while this mount saves into it.
        holdMediaSideFile(target, holder);
    }
    if (!write(target, diverted || gone, error)) return false;
    noteMediaFolderOffVolume(mediaFolderOf(target), false);
    mount.landed = seq;
    if (diverted) {
        // What this mount left there: the next commit tells it from a
        // stranger's rewrite (above).
        noteMediaSideFileLocked(target, lineage);
        if (divertedTo) *divertedTo = target;
    } else {
        order.own[pathKey] = stampMediaFile(path, /*withHash=*/true);
    }
    return true;
}

/// The sentence the host shows for a diverted mount (status, tooltip, sync).
inline std::string describeDiversion(const std::string& divertedTo)
{
    return "the image file was changed by another program and was left "
           "untouched; this disk is being saved to " + divertedTo;
}

/// What the host reports about one mounted medium (Slot Config, /status).
struct MediumPersistence {
    bool        loaded = false;
    bool        pending = false;      ///< guest writes not yet in the file
    std::string path;
    std::string state = "unmounted";  ///< saved/pending/saving/error/disabled/diverted
    std::string error;
};

/// A medium the controller's poll can autosave. Implemented by `DiskImage`
/// and `Disk35Image`; cards hand theirs out through
/// `SlotPeripheral::autosavedMedia()`.
class AutosavedMedium {
public:
    /// With `stateMutex` held. Collects a finished commit, then captures and
    /// submits to `executor` when the medium is due (or at once with `force`,
    /// which the sync API uses). Returns the in-flight commit, if any.
    virtual std::shared_ptr<MediaCommitOperation>
    pollAutosave(MediaCommitExecutor& executor, bool force) = 0;
    virtual MediumPersistence persistence() const = 0;
protected:
    ~AutosavedMedium() = default;
};

/// The per-medium state machine. Embedded in the image, so it moves with it
/// (an eject moves the image out to be saved) and dies with its mount.
class MediaAutosave {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::chrono::milliseconds kQuiet{1000};
    /// First retry after a failure; doubles per consecutive failure up to
    /// kRetryMax. A track that no longer decodes fails the same way until
    /// the guest rewrites it, and should not log every five seconds.
    static constexpr std::chrono::milliseconds kRetry{5000};
    static constexpr std::chrono::milliseconds kRetryMax{60000};

    /// Every guest write (and anything else that changes what the file owes).
    void noteWrite() { ++writeSerial_; }
    uint64_t writeSerial() const { return writeSerial_; }
    /// A successful inline commit can divert too. Preserve that notice
    /// without retiring or replacing any outstanding background operation.
    void noteDiversion(const std::string& path) {
        if (path.empty()) return;
        if (path != divertedTo_)
            mediaDiversionEpoch().fetch_add(1, std::memory_order_release);
        divertedTo_ = path;
        holdMediaSideFile(path, holdToken());
    }
    /// The token by which this mount holds its side files (`holdMediaSideFile`):
    /// it moves with the medium (an eject moves the image out to be saved, a
    /// failed one moves it back) and dies with the mount or at `reset()`,
    /// which frees every file it held.
    std::weak_ptr<const void> holdToken() {
        if (!hold_) hold_ = std::make_shared<const int>(0);
        return hold_;
    }
    /// A different medium, or none: forget the in-flight commit and errors.
    void reset() { *this = MediaAutosave{}; }

    /// Collect a finished commit. True when it landed AND nothing was written
    /// since its capture — the caller may then retire its dirty state.
    bool collect(const char* tag) {
        if (!inFlight_ || !inFlight_->ready()) return false;
        const MediaCommitResult r = inFlight_->wait();
        inFlight_.reset();
        if (r.ok) {
            error_.clear();
            retryAt_  = {};
            failures_ = 0;
            noteDiversion(r.divertedTo);
            return writeSerial_ == capturedSerial_;
        }
        // Log each distinct failure once; the retries would otherwise repeat
        // the same line for as long as the cause lasts.
        if (r.error != error_)
            log().warn(tag, "Background save failed: " + r.error);
        refuse(r.error);
        return false;
    }

    /// True when the caller should capture now. `pending` = the medium holds
    /// writes the file lacks AND write-back is allowed.
    bool due(bool pending, bool force) {
        if (!pending) {
            observedSerial_ = writeSerial_;
            // Nothing owed and nothing in flight: whatever saved the medium
            // (an explicit flush, a Liron flushAll, saveDirty) settled the
            // old failure. Only a successful AUTOSAVE collect used to clear
            // it, so the medium read "error" and /disk/sync failed for a
            // disk that was fully saved (bug hunt 2026-09-29).
            if (!inFlight_) { error_.clear(); retryAt_ = {}; failures_ = 0; }
            return false;
        }
        const auto now = Clock::now();
        if (writeSerial_ != observedSerial_) {
            observedSerial_ = writeSerial_;
            quietUntil_     = now + kQuiet;
        }
        if (force) return true;
        if (inFlight_) return false;
        return now >= quietUntil_ && now >= retryAt_;
    }

    /// Submit the captured payload.
    std::shared_ptr<MediaCommitOperation>
    start(MediaCommitExecutor& executor, std::function<MediaCommitResult()> work) {
        capturedSerial_ = writeSerial_;
        try {
            inFlight_ = executor.submit(std::move(work));
        } catch (const std::exception& e) {
            refuse(e.what());
        }
        return inFlight_;
    }

    /// The capture itself was refused (a track that no longer decodes, …).
    void refuse(const std::string& error) {
        error_ = error;
        auto delay = kRetry;
        for (int i = 0; i < failures_ && delay < kRetryMax; ++i) delay *= 2;
        if (delay > kRetryMax) delay = kRetryMax;
        ++failures_;
        retryAt_ = Clock::now() + delay;
    }

    std::shared_ptr<MediaCommitOperation> inFlight() const { return inFlight_; }
    const std::string& error() const { return error_; }
    /// Where this mount's saves go since its file was changed from outside
    /// (empty: into the file). Sticky for the life of the mount.
    const std::string& divertedTo() const { return divertedTo_; }

    /// `state`/`error` for the host, with a diversion folded in: it is not a
    /// failure (the writes are on disk) but it must not read as "saved".
    void describe(MediumPersistence& p, bool loaded, bool dirty, bool enabled) const {
        p.state = state(loaded, dirty, enabled);
        p.error = error_;
        if (loaded && error_.empty() && !divertedTo_.empty()) {
            p.state = "diverted";
            p.error = describeDiversion(divertedTo_);
        }
    }

    const char* state(bool loaded, bool dirty, bool enabled) const {
        if (!loaded) return "unmounted";
        if (!error_.empty()) return "error";
        if (inFlight_) return "saving";
        if (dirty) return enabled ? "pending" : "disabled";
        return "saved";
    }

private:
    std::shared_ptr<MediaCommitOperation> inFlight_;
    uint64_t          writeSerial_ = 0, observedSerial_ = 0, capturedSerial_ = 0;
    int               failures_ = 0;   // consecutive, for the retry backoff
    Clock::time_point quietUntil_{}, retryAt_{};
    std::string       error_;
    std::string       divertedTo_;
    std::shared_ptr<const int> hold_;   // see holdToken()
};

}  // namespace pom2

#endif // POM2_MEDIA_AUTOSAVE_H
