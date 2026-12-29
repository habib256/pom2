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
//     processes mounting one image: each one's commit reads the other's
//     write as an external change and diverts, MediaAutosave.h; the two
//     commits take turns on a second lock, MediaCommitLock);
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
// microsecond-long exclusive lock, then it gives up). Known blind spots:
//   * /tmp on NFS. [B] Linux emulates `flock` there with fcntl byte-range
//     locks on the whole file (flock(2), "NFS details"), which belong to the
//     PROCESS and go with ANY close of the file in it — a second claim on one
//     path in this process (a same-file remount) or a test of it closes a
//     descriptor and drops the lock the first claim holds — and an exclusive
//     one needs the file open for writing, which the tester's read-only open
//     is not: it fails, and the test answers "not held" there, always.
//   * An older POM2 (before 2026-12-02) takes no lock and tests none: its
//     drives are invisible here, and it moves files under this one's.
//   * Windows: `%TEMP%` is the launching context's (GetTempPathW reads TMP,
//     TEMP, USERPROFILE): a POM2 started with another TEMP — from a shell
//     that set one, as another user, as a service — uses another folder,
//     and the two do not see each other.
//
// TEMPORARY-FOLDER CLEANERS. A mount can last for days, and a lock file is
// never written. [B] macOS's `tmp_cleaner` (macOS 14 and later; launchd job
// com.apple.tmp_cleaner, daily at 00:00 — read in /usr/libexec/tmp_cleaner
// on macOS 15.8) deletes under /tmp every file whose atime, mtime AND ctime
// are all more than 3 days old, open or locked, and every EMPTY folder whose
// mtime is; the `periodic` 110.clean-tmps of earlier versions had the same
// rule. [B] systemd-tmpfiles (tmpfiles.d(5), "Age") skips an entry another
// process holds a BSD lock on, shared or exclusive — a held lock file is
// safe from it. So `refreshMountedMediaFiles` (MediaAutosave.h), called at
// most once an hour from a thread with no machine lock (the desktop's frame
// loop, the libretro core's `retro_run`), sets each held file's times to
// now, and makes a removed one again; an acquire that finds the folder gone
// makes it again (`mediaLockDir(true)`), and a folder that cannot be had is
// asked for again at the next claim, its loss logged each time. Windows
// needs none of it: an open handle without FILE_SHARE_DELETE refuses the
// delete. `pom2_headless` does not refresh (a run that lasts three days).
//
// OFF `stateMutex`, BOTH WAYS, BUT IN THE CASES LISTED BELOW — taking a
// lock opens a file and letting the last one go unlinks it, file I/O that
// CLAUDE.md keeps out of the machine lock. A mount takes its claim in phase 1, with no lock held
// (`Block512Backing::readImageFile` for the hard disks and every two-phase
// 3.5" — SmartPort units, Liron bays —, `DiskImage::loadFile` from
// `DiskIICard::prepareDisk`, `Disk35Image::loadFile` in `mount35`), and
// phase 2 only moves it into the drive (`MountedMediaFileHold::adopt`). A
// claim a drive gives up under the lock — an eject, a replacement, a card
// torn down, a guest's own 3.5" eject — is not released there: a
// `DeferMediaFileReleases` alive on that thread (every `StateAccess` carries
// one, declared before its lock and so destroyed after it; the bare
// `stateMtx` scopes that move media or run the guest declare their own:
// MediaMount's phase 2, `mount35`, `eject35`, the 3.5" write-back
// completion, the worker loop, `tickFrame`, `runToCycle`, Step Back / Run
// Back, the profile switch's step 8) collects it, and lets it go once the
// lock is released. A claim is still TAKEN under the lock, beside a whole
// read of the image the lock already pays for, in exactly these cases:
//   * re-inserting an image in its own drive: Disk II `installDisk` (its
//     re-read stages a new image), `mount35` when phase 1 skipped the read;
//   * the one-phase fallback after a refused adopt: `mountBay` in
//     StorageCoordinator's bay and HDV mounts and SessionMedia's reopen (an
//     image the strict 512-byte adopt refuses but a card's own loader takes,
//     a small non-3.5" image or an unreadable-header 2IMG in a Liron bay),
//     `loadImage` in `mountSmartPortUnitAs` when phase 1's read failed, and
//     MediaMount's inline fallback for a unit kind with no adopt (none today);
//   * the inline restores: the settings restore at a slot rebuild or launch
//     and the profile switch's remount (CLAUDE.md's documented exception).
// Hosts with no `stateMutex` (the SDK, the libretro core, the CLI before
// the worker starts) take claims inline, as any file read.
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

#include "HostPause.h"
#include "Logger.h"
#include "Utf8Path.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <mutex>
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
/// Where the lock files go — a fixed name, decided once; nothing made here.
inline const std::filesystem::path& mediaLockDirPath()
{
    static const std::filesystem::path dir = [] {
#  if defined(_WIN32)
        std::error_code ec;
        std::filesystem::path d = std::filesystem::temp_directory_path(ec);   // GetTempPathW: per user
        if (ec || d.empty()) return std::filesystem::path{};
        return d / "pom2-media-locks";
#  else
        // /tmp and not $TMPDIR: two windows launched from different places
        // must agree, and a shell's TMPDIR is not the desktop's.
        return pom2::fsPath("/tmp/pom2-media-locks-" + std::to_string(::geteuid()));
#  endif
    }();
    return dir;
}

/// Make `dir` when it is missing; true when it is fit to hold the locks.
inline bool makeMediaLockDir(const std::filesystem::path& dir)
{
#  if defined(_WIN32)
    std::error_code ec;
    std::filesystem::create_directory(dir, ec);
    return std::filesystem::is_directory(dir, ec) && !ec;
#  else
    // Shared with other users, so the folder must be this user's own and
    // closed to others.
    if (::mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) return false;
    struct stat st {};
    return ::lstat(dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode) &&
           st.st_uid == ::geteuid() && (st.st_mode & 077) == 0;
#  endif
}

struct MediaLockDirState {
    std::mutex m;
    int usable = 0;   // 0 not asked yet, 1 usable, -1 not
};
inline MediaLockDirState& mediaLockDirState()
{
    static MediaLockDirState* s = new MediaLockDirState;   // leaked: used from destructors at exit
    return *s;
}

/// The lock folder, or empty when it cannot be had (every call then
/// degrades). Made at the first call — and made AGAIN, rather than a dead
/// path cached for the process's life, when `missing` says a lock file
/// could not be created for want of it (a temporary-folder cleaner removes
/// an empty folder: see the file comment), and on every call while it is
/// unusable, so the locks come back with the folder. Each time the folder
/// is lost the log says so, and says when it is back.
inline std::filesystem::path mediaLockDir(bool missing = false)
{
    const std::filesystem::path& dir = mediaLockDirPath();
    MediaLockDirState& s = mediaLockDirState();
    std::lock_guard<std::mutex> lk(s.m);
    if (s.usable == 1 && !missing) return dir;
    const bool ok = !dir.empty() && makeMediaLockDir(dir);
    if (!ok && s.usable != -1)
        log().warn("Media", "No folder for the mounted-image locks (" + pom2::utf8(dir) +
                            "): another POM2 on this computer will not see this one's "
                            "drives until it can be made.");
    else if (ok && s.usable == -1)
        log().info("Media", "The mounted-image lock folder is back: " + pom2::utf8(dir));
    s.usable = ok ? 1 : -1;
    return ok ? dir : std::filesystem::path{};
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
    const std::filesystem::path dir = mediaLockDir();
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
    const std::filesystem::path dir = mediaLockDir();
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
    explicit MediaFileLock(const std::string& path) : key_(detail::mediaLockKey(path))
    {
        acquire();
    }
    ~MediaFileLock() { release(); }
    MediaFileLock(const MediaFileLock&) = delete;
    MediaFileLock& operator=(const MediaFileLock&) = delete;

    bool locked() const
    {
        std::lock_guard<std::mutex> lk(m_);
        return fd_ >= 0;
    }

    /// Keep the claim visible for a mount that lasts for days: the held
    /// file's times are set to now, so a cleaner that removes what has not
    /// been touched for days passes it by; a file removed anyway (or a
    /// folder) is made again and locked; a lock that could not be taken at
    /// the mount is tried again. Logically const — the same claim. File
    /// I/O: never under `stateMutex`. True when the lock is held after it.
    bool refresh() const
    {
        std::lock_guard<std::mutex> lk(m_);
#if defined(__EMSCRIPTEN__)
        return false;
#else
        if (fd_ < 0) {
            acquireLocked();
            return fd_ >= 0;
        }
#  if defined(_WIN32)
        // Nothing to do: an open handle without FILE_SHARE_DELETE refuses
        // any delete of the file, and of its folder with it.
        return true;
#  else
        if (detail::sameFileAt(fd_, file_)) {
            (void)::futimens(fd_, nullptr);   // atime, mtime (and so ctime): now
            return true;
        }
        // Removed under the holder: a lock on a file no path leads to is
        // seen by nobody. A new one first, then the orphan goes.
        const int orphan = fd_;
        fd_ = -1;
        acquireLocked();
        ::close(orphan);
        log().warn("Media", std::string("The lock file of a mounted image was removed "
                                        "under it (a temporary-folder cleaner?): ") +
                                (fd_ >= 0 ? "made again." : "could not be made again."));
        return fd_ >= 0;
#  endif
#endif
    }

private:
    // Against a tester's exclusive lock, held for two system calls.
    static constexpr int kAttempts = 256;

    void acquire()
    {
        std::lock_guard<std::mutex> lk(m_);
        acquireLocked();
    }

    void acquireLocked() const
    {
#if !defined(__EMSCRIPTEN__)
        std::filesystem::path dir = detail::mediaLockDir();
        if (key_.empty() || dir.empty()) return;
        std::filesystem::path file = dir / pom2::fsPath(detail::mediaLockName(key_));
        bool remade = false;   // the folder made again once, at most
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
            if (code == 3 && !remade) {   // ERROR_PATH_NOT_FOUND: the folder went
                remade = true;
                dir = detail::mediaLockDir(/*missing=*/true);
                if (dir.empty()) return;
                file = dir / pom2::fsPath(detail::mediaLockName(key_));
                continue;
            }
            if (code != 32 && code != 5) return;   // SHARING_VIOLATION, ACCESS_DENIED
#  else
            const int fd = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK,
                                    0600);   // O_NONBLOCK: a planted FIFO never stalls a mount
            if (fd < 0) {
                if (errno != ENOENT || remade) return;
                // The folder went (a cleaner removes an empty one): again.
                remade = true;
                dir = detail::mediaLockDir(/*missing=*/true);
                if (dir.empty()) return;
                file = dir / pom2::fsPath(detail::mediaLockName(key_));
                continue;
            }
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
#else
        (void)key_;   // a browser tab has no other process to tell
        (void)file_;
#endif
    }

    void release()
    {
#if !defined(__EMSCRIPTEN__)
        std::lock_guard<std::mutex> lk(m_);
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

    const std::string key_;
    mutable std::mutex m_;
    mutable int fd_ = -1;
    mutable std::filesystem::path file_;
};

/// One SAVE's turn on one image file, among every POM2 on this computer: taken
/// before the save checks the file is still the one it knows, kept until the
/// file it wrote has been stamped. Two processes whose saves overlapped both
/// found the file unchanged and both replaced it: the first one's blocks were
/// in no file, and it had reported them saved (2026-12-14). Within a process
/// the commit mutexes already do this.
///
/// An exclusive lock on a file of its own in the same folder (the mount's
/// claim is another one). It WAITS for the other save, milliseconds to tenths
/// of a second; past kWait, or when no lock can be had, the save goes on
/// without it, as before this class. `key` names the file however it is
/// spelled (mediaPathKey). File I/O: never under `stateMutex`.
class MediaCommitLock {
public:
    static constexpr std::chrono::seconds kWait{10};
    explicit MediaCommitLock(const std::string& key)
    {
#if !defined(__EMSCRIPTEN__)
        const std::filesystem::path dir = detail::mediaLockDir();
        if (key.empty() || dir.empty()) return;
        file_ = dir / pom2::fsPath("commit-" + detail::mediaLockName(key));
        bool remade = false;   // the folder made again once, at most
        const auto until = std::chrono::steady_clock::now() + kWait;
        do {
#  if defined(_WIN32)
            if (::_wsopen_s(&fd_, file_.c_str(), _O_RDWR | _O_CREAT | _O_BINARY | _O_NOINHERIT,
                            _SH_DENYRW, _S_IREAD | _S_IWRITE) == 0) return;
            fd_ = -1;
            unsigned long code = 0;
            _get_doserrno(&code);
            if (code == 3 && !remade) {   // ERROR_PATH_NOT_FOUND: the folder went
                remade = true;
                if (!remakeFolder(key)) return;
                continue;
            }
            if (code != 32 && code != 5) return;   // SHARING_VIOLATION, ACCESS_DENIED (being deleted)
#  else
            const int fd = ::open(file_.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
            if (fd < 0) {
                if (errno != ENOENT || remade) return;
                // The folder went (a cleaner removes an empty one), and the
                // save went ahead unlocked without a word: make it again.
                remade = true;
                if (!remakeFolder(key)) return;
                continue;
            }
            const bool locked = ::flock(fd, LOCK_EX | LOCK_NB) == 0;
            const bool busy = !locked && errno == EWOULDBLOCK;
            // The last one out removes the file: a lock on a removed file
            // keeps nobody out.
            if (locked && detail::sameFileAt(fd, file_)) { fd_ = fd; return; }
            ::close(fd);
            if (!locked && !busy) return;
#  endif
            hostPauseMs(2);
        } while (std::chrono::steady_clock::now() < until);
        log().warn("Media", "Another POM2 has been saving this image for " +
                            std::to_string(kWait.count()) + " s; saving without waiting any longer.");
#else
        (void)key;
#endif
    }
    ~MediaCommitLock()
    {
#if !defined(__EMSCRIPTEN__)
        if (fd_ < 0) return;
#  if defined(_WIN32)
        ::_close(fd_);
        ::_wunlink(file_.c_str());         // refused while another save has it
#  else
        ::unlink(file_.c_str());           // still locked: who waits makes another
        ::close(fd_);
#  endif
#endif
    }
    MediaCommitLock(const MediaCommitLock&) = delete;
    MediaCommitLock& operator=(const MediaCommitLock&) = delete;
    bool locked() const { return fd_ >= 0; }

private:
#if !defined(__EMSCRIPTEN__)
    /// The lock folder made again after it was removed, and this save's file in it.
    bool remakeFolder(const std::string& key)
    {
        const std::filesystem::path dir = detail::mediaLockDir(/*missing=*/true);
        if (dir.empty()) return false;
        file_ = dir / pom2::fsPath("commit-" + detail::mediaLockName(key));
        return true;
    }
#endif
    int fd_ = -1;
    std::filesystem::path file_;
};

namespace detail {
/// Where this thread's dropped locks and retired block images wait while a
/// `DeferMediaFileReleases`
/// is alive on it; null when none is.
struct MediaFileLockSink {
    std::vector<std::unique_ptr<const MediaFileLock>> locks;
    std::vector<std::vector<std::uint8_t>> images;
};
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
                sink->locks.emplace_back(lock);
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
/// it ends. It also holds the buffers of block images retired on this thread
/// (`retireImage`: an eject, a swap, a backing destroyed) and frees them when
/// it ends. Declare it BEFORE the lock it protects, so it ends after the
/// lock is released:
///
///     pom2::DeferMediaFileReleases deferred;            // first
///     std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex()); // then the lock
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
        pending_.locks.clear();   // the releases: lock files closed, the last unlinked
    }

    /// Empty `image` now; its allocation is freed when this thread's
    /// deferral ends (after the machine lock, where the deferral is declared
    /// before it), or here at once when none is alive.
    static void retireImage(std::vector<std::uint8_t>& image) noexcept
    {
        if (image.empty()) return;
        if (auto* sink = detail::mediaFileLockSink()) {
            try {
                sink->images.emplace_back();
                sink->images.back().swap(image);
                return;
            } catch (...) {
                // Allocation failed: fall back to synchronous destruction.
            }
        }
        std::vector<std::uint8_t>().swap(image);
    }

    /// How many releases are waiting. For tests.
    std::size_t pendingImages() const { return pending_.images.size(); }
    std::size_t pending() const { return pending_.locks.size(); }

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
