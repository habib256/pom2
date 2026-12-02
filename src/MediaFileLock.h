// POM2 — GPL-3.0-or-later
//
// MediaFileLock — a mounted image file's claim, as OTHER POM2 processes see it.
//
// `MountedMediaFileHold` (MediaAutosave.h) records the image files the drives
// of this process hold, so the media cache never renames one under a drive
// (MediaSource.cpp, `cacheCopyInUse`). That table is per process: with two
// POM2 windows on one user data folder, opening an archive in one window
// moved an older cache copy that sat in a drive of the other, whose saves
// then went to a name nothing served again (open item of 2026-12-02). So each
// hold also takes an operating-system lock that another process can TEST:
//
//   * one lock file per mounted path, in a folder of the user's own on the
//     local temporary file system (`/tmp/pom2-media-locks-<uid>`, Windows'
//     `%TEMP%\pom2-media-locks`), named by a hash of the path. Never beside
//     the image — a read-only folder, a Disk Library listing — and never the
//     image itself: a commit replaces the image by a rename
//     (AtomicFileReplace.h), which would leave a lock on the old file;
//   * a holder keeps a SHARED lock on it for the mount's life — `flock` on
//     POSIX; on Windows the file stays open with share read/write, which an
//     exclusive open cannot get past. Two holders of one path coexist (two
//     processes mounting one image: each one's commit already reads the
//     other's write as an external change and diverts, MediaAutosave.h);
//   * a tester asks for an EXCLUSIVE lock without waiting and lets go at once.
//
// The operating system drops a lock with its process, however the process
// ends: nothing survives a crash, nothing needs cleaning, no liveness check.
// The last holder of a path also removes the file (POSIX: under the exclusive
// lock, and a holder re-checks the file it locked is still the one at the
// path; Windows: a holder's open refuses the delete), so the folder does not
// keep one file per image ever mounted.
//
// ADVISORY AND BEST EFFORT. Every failure — no temporary folder, a folder
// owned by someone else, a full disk, a file system without `flock` — leaves
// the hold without its lock and the test answering "not held", which is the
// behaviour before this file. Nothing here refuses or delays a mount or a
// save: the holder never waits (a bounded retry against a tester's
// microsecond-long exclusive lock, then it gives up).
//
// NEVER UNDER `stateMutex`, BOTH WAYS. Taking a lock opens a file and
// letting the last one go unlinks it: file I/O, which CLAUDE.md keeps out of
// the machine lock. A mount takes its claim in phase 1, with no lock held
// (`Block512Backing::readImageFile`, `DiskImage::loadFile` from
// `DiskIICard::prepareDisk`, `Disk35Image::loadFile` in `mount35`), and
// phase 2 only moves it into the drive (`MountedMediaFileHold::adopt`). The
// claim a drive gives up under the lock — an eject, a replacement, a card
// torn down — is not released there: a `DeferMediaFileReleases` alive on
// that thread (every `StateAccess` carries one, declared before its lock and
// so destroyed after it; the bare `stateMutex` scopes that drop media
// declare their own) collects it, and lets it go once the lock is released.
// The same-file re-read under the lock (an image re-inserted in its own
// drive) and the profile switch's remount are the documented exceptions:
// they read whole images under the lock already.
//
// The key is the path's TEXT made absolute and normal — no `stat`. The tester
// also tries the path's canonical form, so a holder that named the file
// through its real path is found from a spelling through a link; a holder
// that named it through a link is found only from that spelling. The media
// cache names its files from the user data folder in every process, so both
// sides spell them alike.
//
// Header-only for the same reason as MediaAutosave.h: `DiskImage.cpp` and its
// siblings are linked by well over a hundred test targets.

#ifndef POM2_MEDIA_FILE_LOCK_H
#define POM2_MEDIA_FILE_LOCK_H

#include "Logger.h"
#include "Utf8Path.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#if defined(__EMSCRIPTEN__)
// One process per browser tab and no lock to share: everything is a no-op.
#elif defined(_WIN32)
#  include <fcntl.h>
#  include <io.h>
#  include <share.h>
#  include <stdlib.h>
#  include <sys/stat.h>
#else
#  include <cerrno>
#  include <fcntl.h>
#  include <sched.h>
#  include <sys/file.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

namespace pom2 {
namespace detail {

/// The lock key of `path`: absolute and lexically normal, by its text alone.
inline std::string mediaLockKey(const std::string& path)
{
    if (path.empty()) return {};
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(pom2::fsPath(path), ec);
    if (ec) return {};
    return pom2::utf8(absolute.lexically_normal());
}

/// `<16 hex digits>.lock` — FNV-1a 64 of the key. Two keys that collide make
/// the test answer "held" for a file no drive holds: the cache move waits.
inline std::string mediaLockName(const std::string& key)
{
    std::uint64_t h = 0xcbf29ce484222325ull;
    for (unsigned char c : key) { h ^= c; h *= 0x100000001b3ull; }
    char name[32];
    std::snprintf(name, sizeof name, "%016llx.lock", static_cast<unsigned long long>(h));
    return name;
}

#if !defined(__EMSCRIPTEN__)
inline std::filesystem::path mediaLockDirUncached()
{
    namespace fs = std::filesystem;
#  if defined(_WIN32)
    std::error_code ec;
    fs::path dir = fs::temp_directory_path(ec);   // GetTempPathW: per user
    if (ec || dir.empty()) return {};
    dir /= "pom2-media-locks";
    fs::create_directory(dir, ec);
    if (!fs::is_directory(dir, ec) || ec) return {};
    return dir;
#  else
    // /tmp and not $TMPDIR: two windows launched from different places must
    // agree, and a shell's TMPDIR is not the desktop's. Shared with other
    // users, so the folder must be this user's own and closed to others.
    const std::string dir = "/tmp/pom2-media-locks-" + std::to_string(::geteuid());
    if (::mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) return {};
    struct stat st {};
    if (::lstat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) ||
        st.st_uid != ::geteuid() || (st.st_mode & 077) != 0)
        return {};
    return pom2::fsPath(dir);
#  endif
}

/// The lock folder, or empty when there is none (every call then degrades).
inline const std::filesystem::path& mediaLockDir()
{
    static const std::filesystem::path dir = [] {
        std::filesystem::path d = mediaLockDirUncached();
        if (d.empty())
            log().warn("Media", "No folder for the mounted-image locks: another POM2 "
                                "on this computer will not see this one's drives.");
        return d;
    }();
    return dir;
}

#  if defined(_WIN32)
/// The last CRT open failed because another handle's share mode refused it.
inline bool lastOpenWasShared()
{
    unsigned long code = 0;
    _get_doserrno(&code);
    return code == 32;   // ERROR_SHARING_VIOLATION
}
#  else
inline bool sameFileAt(int fd, const std::filesystem::path& file)
{
    struct stat a {}, b {};
    return ::fstat(fd, &a) == 0 && ::stat(file.c_str(), &b) == 0 &&
           a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}
#  endif
#endif  // !__EMSCRIPTEN__

/// The lock file for `path` (empty when there is no lock folder). For tests.
inline std::filesystem::path mediaLockFileFor(const std::string& path)
{
#if defined(__EMSCRIPTEN__)
    (void)path;
    return {};
#else
    const std::string key = mediaLockKey(path);
    const auto& dir = mediaLockDir();
    if (key.empty() || dir.empty()) return {};
    return dir / pom2::fsPath(mediaLockName(key));
#endif
}

/// Whether some open handle holds the lock file of the key `key`.
inline bool mediaLockKeyHeld(const std::string& key)
{
#if defined(__EMSCRIPTEN__)
    (void)key;
    return false;
#else
    const auto& dir = mediaLockDir();
    if (key.empty() || dir.empty()) return false;
    const std::filesystem::path file = dir / pom2::fsPath(mediaLockName(key));
#  if defined(_WIN32)
    int fd = -1;
    if (::_wsopen_s(&fd, file.c_str(), _O_RDONLY | _O_BINARY | _O_NOINHERIT, _SH_DENYRW, 0) == 0) {
        ::_close(fd);
        return false;
    }
    return lastOpenWasShared();   // absent, being deleted, refused: not held
#  else
    const int fd = ::open(file.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return false;
    bool held = false;
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) held = errno == EWOULDBLOCK;
    ::close(fd);   // drops the exclusive lock, if it was taken
    return held;
#  endif
#endif
}

}  // namespace detail

/// One holder's lock on one path, for as long as the object lives. Never
/// throws, never waits; `locked()` is false when it could not be taken.
class MediaFileLock {
public:
    explicit MediaFileLock(const std::string& path) { acquire(detail::mediaLockKey(path)); }
    ~MediaFileLock() { release(); }
    MediaFileLock(const MediaFileLock&) = delete;
    MediaFileLock& operator=(const MediaFileLock&) = delete;

    bool locked() const { return fd_ >= 0; }

private:
    // Against a tester's exclusive lock, held for two system calls.
    static constexpr int kAttempts = 256;

    void acquire(const std::string& key)
    {
#if defined(__EMSCRIPTEN__)
        (void)key;
#else
        const auto& dir = detail::mediaLockDir();
        if (key.empty() || dir.empty()) return;
        const std::filesystem::path file = dir / pom2::fsPath(detail::mediaLockName(key));
        for (int attempt = 0; attempt < kAttempts; ++attempt) {
#  if defined(_WIN32)
            int fd = -1;
            if (::_wsopen_s(&fd, file.c_str(), _O_RDWR | _O_CREAT | _O_BINARY | _O_NOINHERIT,
                            _SH_DENYNO, _S_IREAD | _S_IWRITE) == 0) {
                fd_ = fd;
                file_ = file;
                return;
            }
            // A tester's exclusive open, or the last holder's delete in
            // progress (access denied while it is pending): try again.
            unsigned long code = 0;
            _get_doserrno(&code);
            if (code != 32 && code != 5) return;   // SHARING_VIOLATION, ACCESS_DENIED
#  else
            const int fd = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK,
                                    0600);   // O_NONBLOCK: a planted FIFO never stalls a mount
            if (fd < 0) return;
            if (::flock(fd, LOCK_SH | LOCK_NB) == 0) {
                // The last holder may have removed the file between the open
                // and the lock: a lock on a removed file is seen by nobody.
                if (detail::sameFileAt(fd, file)) {
                    fd_ = fd;
                    file_ = file;
                    return;
                }
            } else if (errno != EWOULDBLOCK) {
                ::close(fd);
                return;
            }
            ::close(fd);
            ::sched_yield();
#  endif
        }
#endif
    }

    void release()
    {
#if !defined(__EMSCRIPTEN__)
        if (fd_ < 0) return;
#  if defined(_WIN32)
        ::_close(fd_);
        // Refused while any other holder or a tester has it open.
        ::_wunlink(file_.c_str());
#  else
        // Exclusive only when no other holder is left; then the file goes,
        // and a holder that opened it meanwhile sees that and makes another.
        if (::flock(fd_, LOCK_EX | LOCK_NB) == 0 && detail::sameFileAt(fd_, file_))
            ::unlink(file_.c_str());
        ::close(fd_);
#  endif
        fd_ = -1;
#endif
    }

    int fd_ = -1;
    std::filesystem::path file_;
};

namespace detail {
/// Where this thread's dropped locks wait while a `DeferMediaFileReleases`
/// is alive on it; null when none is.
using MediaFileLockSink = std::vector<std::unique_ptr<const MediaFileLock>>;
inline MediaFileLockSink*& mediaFileLockSink() noexcept
{
    static thread_local MediaFileLockSink* sink = nullptr;
    return sink;
}

/// The deleter of a hold's lock (`MountedMediaFileHold`): with a deferral
/// alive on this thread the lock is handed to it, otherwise it goes now.
/// The holder's TABLE entry expires either way, at the drop itself.
struct MediaFileLockRelease {
    void operator()(const MediaFileLock* lock) const noexcept
    {
        if (MediaFileLockSink* sink = mediaFileLockSink()) {
            try {
                sink->emplace_back(lock);
                return;
            } catch (...) {
                // No room to defer: release now rather than never.
            }
        }
        delete lock;
    }
};
}  // namespace detail

/// Holds back, for its own lifetime, the release of every `MediaFileLock`
/// whose last holder is dropped on this thread, and releases them all when
/// it ends. Declare it BEFORE the lock it protects, so it ends after the
/// lock is released:
///
///     pom2::DeferMediaFileReleases deferred;            // first
///     std::lock_guard<std::mutex> lk(ctrl.stateMutex()); // then the lock
///     card.installDisk(drive, std::move(prepared));      // drops the old claim
///
/// Nested ones are no-ops: the outermost releases. Moving one hands the
/// duty over (a `StateAccess` is returned by value) — on the same thread.
/// Nothing is lost: what it holds is released in its destructor at the
/// latest, and with none alive a release happens at once, as before.
class DeferMediaFileReleases {
public:
    DeferMediaFileReleases() noexcept
    {
        detail::MediaFileLockSink*& sink = detail::mediaFileLockSink();
        if (!sink) { sink = &pending_; owner_ = true; }
    }
    DeferMediaFileReleases(DeferMediaFileReleases&& other) noexcept
        : pending_(std::move(other.pending_)), owner_(other.owner_)
    {
        if (!owner_) return;
        other.owner_ = false;
        detail::mediaFileLockSink() = &pending_;
    }
    DeferMediaFileReleases& operator=(DeferMediaFileReleases&&) = delete;
    DeferMediaFileReleases(const DeferMediaFileReleases&) = delete;
    DeferMediaFileReleases& operator=(const DeferMediaFileReleases&) = delete;
    ~DeferMediaFileReleases()
    {
        if (!owner_) return;
        detail::MediaFileLockSink*& sink = detail::mediaFileLockSink();
        if (sink == &pending_) sink = nullptr;
        pending_.clear();   // the releases: lock files closed, the last unlinked
    }

    /// How many releases are waiting. For tests.
    std::size_t pending() const { return pending_.size(); }

private:
    detail::MediaFileLockSink pending_;
    bool owner_ = false;
};

/// Whether ANOTHER process holds `path` through a `MediaFileLock` (also true
/// for this process's own lock — a caller asks once its own table said no).
/// Tries the path's text and its canonical form. File I/O: never with
/// `stateMutex` held. False whenever it cannot tell.
inline bool mediaFileLockedElsewhere(const std::string& path)
{
    const std::string key = detail::mediaLockKey(path);
    if (detail::mediaLockKeyHeld(key)) return true;
    std::error_code ec;
    const auto real = std::filesystem::weakly_canonical(pom2::fsPath(key), ec);
    if (ec || real.empty()) return false;
    const std::string realKey = pom2::utf8(real);
    return realKey != key && detail::mediaLockKeyHeld(realKey);
}

}  // namespace pom2

#endif // POM2_MEDIA_FILE_LOCK_H
