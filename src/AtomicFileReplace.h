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

// Cross-platform commit of a sibling temporary file over an existing file.

#ifndef POM2_ATOMIC_FILE_REPLACE_H
#define POM2_ATOMIC_FILE_REPLACE_H

#include "MediaNotch.h"
#include "Utf8Path.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <system_error>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <cerrno>
#  include <fcntl.h>
#  include <unistd.h>
#  ifdef __APPLE__
#    include <sys/stdio.h>
#  elif defined(__linux__)
#    include <linux/fs.h>
#    include <sys/syscall.h>
#  endif
#endif

namespace pom2 {

/// Push a file's CONTENTS out of the operating system's cache.
///
/// What that reaches depends on the system and on `full`:
/// - Linux: fsync flushes the device's write cache too. [B] fsync(2), Linux
///   man-pages: "This includes writing through or flushing a disk cache if
///   present."
/// - macOS: a plain fsync stops at the drive, whose own cache may hold the
///   data "for quite some time" and write it out of order; F_FULLFSYNC "asks
///   the drive to flush all buffered data to permanent storage". [B] Apple,
///   fsync(2) man page (developer.apple.com, ManPages_iPhoneOS/man2/fsync.2,
///   read 2026-12-22). `full` asks for it, and falls back to fsync where the
///   file system refuses it. Only media images ask (replaceMediaFileAtomic):
///   it costs a whole-drive cache flush per save, and a media image is the
///   user's only copy. Settings, screenshots, recordings and the rest keep
///   the plain fsync, which survives a crash of POM2, but on a Mac not always
///   a system crash or a power cut (same page: "if the drive loses power or
///   the OS crashes, the application may find that only some or none of their
///   data was written").
/// - Windows: FlushFileBuffers; `full` changes nothing there.
///
/// Not optional before a rename: `rename` is atomic for a READER but says
/// nothing about DURABILITY. A power cut, kernel panic or yanked stick can land
/// the directory entry without its blocks: a 0-byte file where the user's ONLY
/// copy of a disk image was.
///
/// Returns false only on a REAL I/O failure (EIO, ENOSPC): the caller treats
/// the save as failed and keeps its dirty state for a retry. A filesystem that
/// cannot honour the request (EINVAL / EOPNOTSUPP — some network and virtual
/// filesystems, Emscripten's MEMFS) reports success: failing the save over a
/// missing guarantee would be worse than saving without it.
inline bool syncFileContents(const std::filesystem::path& p,
                             std::error_code& ec, bool full = false)
{
#ifdef _WIN32
    // FlushFileBuffers is documented to need GENERIC_WRITE on the handle, so
    // this cannot mirror the POSIX branch's O_RDONLY. Callers restore the
    // ORIGINAL file's permissions onto the temp before committing, so the temp
    // of a write-protected image is FILE_ATTRIBUTE_READONLY and CreateFileW
    // fails ERROR_ACCESS_DENIED. An access or sharing refusal means only that
    // the flush cannot be PROMISED: it reports success, like
    // ERROR_INVALID_FUNCTION below and POSIX's EROFS/EBADF.
    (void)full;
    const HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD openErr = GetLastError();
        if (openErr == ERROR_ACCESS_DENIED || openErr == ERROR_SHARING_VIOLATION) {
            ec.clear();
            return true;
        }
        ec = std::error_code(static_cast<int>(openErr), std::system_category());
        return false;
    }
    const BOOL  ok  = FlushFileBuffers(h);
    const DWORD err = ok ? 0u : GetLastError();
    CloseHandle(h);
    if (ok) { ec.clear(); return true; }
    // The volume does not implement write-through. [E] ERROR_INVALID_FUNCTION
    // is what FlushFileBuffers returns on several network redirectors; no
    // source. Settled by a run on Windows against an SMB share.
    if (err == ERROR_INVALID_FUNCTION || err == ERROR_NOT_SUPPORTED) {
        ec.clear();
        return true;
    }
    ec = std::error_code(static_cast<int>(err), std::system_category());
    return false;
#else
    // O_RDONLY is enough for fsync on Linux/macOS/BSD, and it is what lets
    // this run AFTER the caller has restored the original file's permissions
    // onto the temp copy (which may be read-only).
    const int fd = ::open(p.c_str(), O_RDONLY);
    if (fd < 0) {
        ec = std::error_code(errno, std::generic_category());
        return false;
    }
    int rc = -1;
#  ifdef __APPLE__
    // A file system that cannot (ENOTSUP, EINVAL: some network and FUSE
    // volumes) or an error: the plain fsync below runs and answers.
    if (full) do { rc = ::fcntl(fd, F_FULLFSYNC); } while (rc != 0 && errno == EINTR);
#  else
    (void)full;
#  endif
    if (rc != 0) do { rc = ::fsync(fd); } while (rc != 0 && errno == EINTR);
    const int saved = (rc == 0) ? 0 : errno;
    ::close(fd);
    if (rc == 0) { ec.clear(); return true; }
    if (saved == EINVAL || saved == ENOTSUP || saved == EOPNOTSUPP ||
        saved == EBADF  || saved == EROFS) {
        ec.clear();               // cannot promise it → not a write failure
        return true;
    }
    ec = std::error_code(saved, std::generic_category());
    return false;
#endif
}

/// Flush the DIRECTORY ENTRY a freshly renamed file lives in, so the rename
/// itself survives a crash (POSIX requires the containing directory to be
/// fsync'd for that; the data flush above only covers the file's blocks).
///
/// Best-effort by design: a fair number of filesystems refuse fsync on a
/// directory handle, and none of those refusals make the preceding data
/// flush any less valid. On Windows the rename goes out with
/// MOVEFILE_WRITE_THROUGH — [B] MoveFileExW (Microsoft Learn): "does not
/// return until the file is actually moved on the disk"; its explicit flush
/// guarantee is worded for a copy-and-delete move. The nearest Windows
/// statement; there is no directory handle to flush. Plain fsync on macOS
/// too: the directory entry is not pushed past the drive's cache, so after a
/// power cut a media image is the old file or the new one, each whole.
inline void syncParentDirectory(const std::filesystem::path& p) noexcept
{
#ifdef _WIN32
    (void)p;
#else
    const std::filesystem::path dir =
        p.has_parent_path() ? p.parent_path() : std::filesystem::path(".");
#  ifdef O_DIRECTORY
    const int flags = O_RDONLY | O_DIRECTORY;
#  else
    const int flags = O_RDONLY;
#  endif
    const int fd = ::open(dir.c_str(), flags);
    if (fd < 0) return;
    int rc;
    do { rc = ::fsync(fd); } while (rc != 0 && errno == EINTR);
    (void)rc;
    ::close(fd);
#endif
}

/// The suffix `tempSiblingPath` gives every temporary it hands out. One
/// definition, because three other places have to recognise the debris:
/// `sweepStaleTempSiblings` below, `.gitignore`, and the packaging manifest's
/// `denyglob`.
inline constexpr const char* kTempSiblingSuffix = ".pom2tmp";

/// Resolve a symlinked TARGET to the file it names.
///
/// A rename does not follow links: renaming over `~/.config/POM2/state.cfg`
/// when that is a symlink into a dotfiles repo silently REPLACES the link with
/// a regular file. The link means "write to the thing I point at", so POM2
/// follows it; refusing would make a symlinked settings file or disk image
/// unsaveable.
///
/// `tempSiblingPath` resolves through here too, so the temp sits next to the
/// REAL file and the rename stays on one filesystem: next to the LINK, an image
/// symlinked onto a USB stick fails every commit with `cross_device_link`. The
/// rename has to write in the target's directory anyway, so this asks for nothing more.
inline std::filesystem::path resolveReplaceTarget(const std::filesystem::path& to)
{
    // Link by link, to the last name even when nothing is there: a stick taken
    // out leaves the link dangling, and the write must fail there and stay owed.
    // weakly_canonical stops at the link, so the save would replace IT.
    std::error_code ec;
    std::filesystem::path real = to;
    for (int hop = 0; hop < 40; ++hop) {
        if (!std::filesystem::is_symlink(std::filesystem::symlink_status(real, ec))) return real;
        const std::filesystem::path next = std::filesystem::read_symlink(real, ec);
        if (ec || next.empty()) return to;
        real = next.is_absolute() ? next : real.parent_path() / next;
    }
    return to;
}

/// A sibling temporary path that is UNIQUE to this process and this call.
///
/// A name derived from the target alone is the one every POM2 on the machine
/// picks: two instances sharing one $HOME, or one disk image, would interleave
/// their writes in it and publish a file made of both. The pid + counter make
/// it collide only with ourselves; `prepareTempPath` below still runs on it,
/// because an unlikely NAME is not a safe path.
inline std::filesystem::path tempSiblingPath(const std::filesystem::path& target)
{
    static std::atomic<unsigned long long> counter{0};
#ifdef _WIN32
    const unsigned long pid = static_cast<unsigned long>(GetCurrentProcessId());
#else
    const unsigned long pid = static_cast<unsigned long>(::getpid());
#endif
    // The REAL file's sibling, so the rename that publishes the temp never
    // crosses a filesystem (see resolveReplaceTarget).
    const std::filesystem::path real = resolveReplaceTarget(target);
    // Appended to the path itself, never through its narrow string: on
    // Windows that conversion throws for a name outside the ANSI code page.
    std::filesystem::path temporary = real;
    // A name near the file system's 255 bytes has no room for the suffix; the
    // temporary's own name is ours to choose.
    if (real.filename().native().size() > 200) temporary.replace_filename("pom2-save");
    temporary += "." + std::to_string(pid) + "-" + std::to_string(counter.fetch_add(1) + 1) + kTempSiblingSuffix;
    return temporary;
}

/// Make a sibling temporary path safe to create-and-truncate.
///
/// The CALLER validates the target (path outside the working directory,
/// symlink, extension), but the temp path (`<target>.<pid>-<n>.pom2tmp`) is
/// derived afterwards and gets none of that scrutiny, while
/// `ofstream(..., trunc)` follows symlinks: a link planted there beforehand
/// would redirect the write onto whatever it points at, and the rename would
/// then hide the evidence. The name is ours by construction, so such a link is
/// removed, and the write refused if it will not go.
///
/// Returns false only when the path is still unusable afterwards; a missing
/// temp (the normal case) is success.
inline bool prepareTempPath(const std::filesystem::path& tmp,
                            std::error_code& ec)
{
    ec.clear();
    std::error_code probe;
    // symlink_status, NOT status: status() follows the link to the victim.
    const auto st = std::filesystem::symlink_status(tmp, probe);
    if (probe || st.type() == std::filesystem::file_type::not_found)
        return true;                       // nothing in the way

    if (st.type() == std::filesystem::file_type::regular) {
        // Our own leftover always has link count 1. A file HARD-LINKED to the
        // target shares its inode, so the caller's ofstream(trunc) would
        // destroy the target BEFORE anything is committed. remove() only
        // unlinks THIS name.
        std::error_code lc;
        const auto links = std::filesystem::hard_link_count(tmp, lc);
        if (!lc && links > 1) {
            std::error_code rm;
            std::filesystem::remove(tmp, rm);
            if (rm) { ec = rm; return false; }
        }
        return true;                       // a plain leftover; trunc is fine
    }

    // ONLY a symlink is removed: it is the one entry that redirects the write.
    // Anything else non-regular (directory, fifo, device node) is refused, not
    // deleted: removing it is a bigger act than this function is entitled to.
    if (st.type() != std::filesystem::file_type::symlink) {
        ec = std::make_error_code(std::errc::file_exists);
        return false;
    }

    std::error_code rm;
    std::filesystem::remove(tmp, rm);
    if (rm) { ec = rm; return false; }
    return true;
}

/// Delete `*.pom2tmp` files older than `maxAgeHours` directly inside `dir`.
///
/// A temp survives only when the process is killed before its rename, and its
/// name carries the dead pid, so no later run reuses it. In a folder served as
/// a ProDOS volume the debris is not inert: `buildVolumeFromFolder` scans the
/// directory and would put it on the guest's volume.
///
/// Age-gated because another POM2 may be part-way through a write in the same
/// directory, and its temp is not ours to remove. A temp normally lives for
/// milliseconds: hours of slack rule that out and still clear yesterday's crash.
///
/// Best effort: a directory that cannot be listed, or a file that will not go,
/// is not reported. Returns how many were removed.
inline std::size_t sweepStaleTempSiblings(const std::filesystem::path& dir,
                                          int maxAgeHours = 24)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return 0;
    const auto cutoff = fs::file_time_type::clock::now() -
                        std::chrono::hours(maxAgeHours < 0 ? 0 : maxAgeHours);
    std::size_t removed = 0;
    // Non-recursive on purpose: the debris is always a SIBLING of its target.
    fs::directory_iterator it(dir, ec), end;
    if (ec) return 0;
    for (; it != end; it.increment(ec)) {
        if (ec) break;
        const fs::path p = it->path();
        if (p.extension() != pom2::fsPath(kTempSiblingSuffix)) continue;
        // symlink_status: only a regular file goes; a symlink, directory or
        // device node with that name is left alone.
        std::error_code stEc;
        const auto st = fs::symlink_status(p, stEc);
        if (stEc || st.type() != fs::file_type::regular) continue;
        std::error_code timeEc;
        const auto mtime = fs::last_write_time(p, timeEc);
        if (timeEc || mtime > cutoff) continue;
        std::error_code rmEc;
        if (fs::remove(p, rmEc) && !rmEc) ++removed;
    }
    return removed;
}

inline bool replaceFileAtomic(const std::filesystem::path& from,
                              const std::filesystem::path& to,
                              std::error_code& ec)
{
    // Data first: the temp file's contents must be on the medium BEFORE the
    // rename publishes them, or the swap can expose blocks still in flight.
    if (!syncFileContents(from, ec)) return false;
    const std::filesystem::path dest = resolveReplaceTarget(to);
#ifdef _WIN32
    // The attribute read, temporary change, rename and possible restore form
    // one operation among this process's threads (another POM2 process is not
    // covered). The data flush above can still run in parallel.
    static std::mutex publishMutex;
    const std::lock_guard<std::mutex> publishLock(publishMutex);
    // A notched image (MediaNotch.h: the host read-only bit, which on
    // Windows is FILE_ATTRIBUTE_READONLY on the TARGET) refuses
    // MOVEFILE_REPLACE_EXISTING with ERROR_ACCESS_DENIED ([B] MS-FSA,
    // FileRenameInformation: STATUS_ACCESS_DENIED when the target's
    // FILE_ATTRIBUTE_READONLY is set; [B] Microsoft Learn, "Security
    // Management Return Values" (win32/secmgmt), LSA policy functions, pairs
    // that status with ERROR_ACCESS_DENIED; that MoveFileExW does too is
    // inferred). A notch flipped while dirty must still commit (tests
    // media_contract, media_notch, block512_notch_flush), as POSIX rename()
    // never looks at the target's mode: clear the bit for the swap, put it
    // back on failure.
    // On success the new file carries whatever the temp carries: the media
    // writers (replaceMediaFileAtomic) and the ProDOS host-folder writer copy
    // the original's attributes onto the temp first, so their file stays as
    // read-only as the one it replaced; writeFileAtomic and Settings do not,
    // so a read-only target of theirs comes back writable, as a POSIX rename
    // gives it.
    const DWORD destAttrs = GetFileAttributesW(dest.c_str());
    const bool destReadOnly = destAttrs != INVALID_FILE_ATTRIBUTES &&
                              (destAttrs & FILE_ATTRIBUTE_READONLY) != 0;
    if (destReadOnly)
        SetFileAttributesW(dest.c_str(), destAttrs & ~FILE_ATTRIBUTE_READONLY);
    if (MoveFileExW(from.c_str(), dest.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        ec.clear();
        return true;
    }
    ec = std::error_code(static_cast<int>(GetLastError()),
                         std::system_category());
    if (destReadOnly) SetFileAttributesW(dest.c_str(), destAttrs);
    return false;
#else
    std::filesystem::rename(from, dest, ec);
    if (ec) return false;
    syncParentDirectory(dest); // ...then the directory entry that names them
    return true;
#endif
}

#ifndef _WIN32
/// moveFileToNewPath on a file system with no exclusive rename and no hard
/// links (exFAT on macOS): O_EXCL claims the name, then the rename replaces our
/// own empty claim. The rescue copies made when a save fails need it to reach
/// such a stick at all.
inline bool claimThenRename(const std::filesystem::path& from, const std::filesystem::path& to,
                            std::error_code& ec)
{
    const int fd = ::open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) {
        ec = std::error_code(errno, std::generic_category());
        return false;
    }
    ::close(fd);
    std::filesystem::rename(from, to, ec);
    if (ec) {
        std::error_code ignored;
        std::filesystem::remove(to, ignored);
        return false;
    }
    syncParentDirectory(to);
    return true;
}
#endif

/// Move an existing file to a new name without replacing a destination.
/// The source is not opened, so this also works to set aside an unreadable
/// file. Callers publishing newly written contents must sync them first.
/// On the hard-link fallback, publishing succeeds even if unlinking the
/// old name fails.
inline bool moveFileToNewPath(const std::filesystem::path& from,
                              const std::filesystem::path& to,
                              std::error_code& ec)
{
#ifdef _WIN32
    if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH)) {
        ec = std::error_code(static_cast<int>(GetLastError()),
                             std::system_category());
        return false;
    }
#else
#  ifdef __APPLE__
    if (::renameatx_np(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(),
                       RENAME_EXCL) != 0) {
        if (errno != ENOTSUP && errno != ENOSYS && errno != EINVAL) {
            ec = std::error_code(errno, std::generic_category());
            return false;
        }
        // Older filesystems may lack exclusive rename; link() below still
        // publishes atomically and refuses an existing destination.
    } else {
        ec.clear();
        syncParentDirectory(to);
        return true;
    }
#  elif defined(__linux__) && defined(SYS_renameat2)
    if (::syscall(SYS_renameat2, AT_FDCWD, from.c_str(), AT_FDCWD,
                  to.c_str(), RENAME_NOREPLACE) == 0) {
        ec.clear();
        syncParentDirectory(to);
        return true;
    }
    if (errno != ENOSYS && errno != EINVAL && errno != EOPNOTSUPP) {
        ec = std::error_code(errno, std::generic_category());
        return false;
    }
#  elif defined(__EMSCRIPTEN__)
    // Emscripten's file systems (MEMFS and IDBFS in a browser, NODERAWFS
    // under 3.1.46) have no hard links, so link() below fails. A page is one
    // process on one thread: nothing can create `to` between this check and
    // the rename. The static libretro core publishes its disk saves here.
    {
        std::error_code probe;
        if (std::filesystem::exists(std::filesystem::symlink_status(to, probe))) {
            ec = std::make_error_code(std::errc::file_exists);
            return false;
        }
        std::filesystem::rename(from, to, ec);
        if (ec) return false;
        ec.clear();
        return true;
    }
#  endif
    if (::link(from.c_str(), to.c_str()) != 0) {
        const int linkErr = errno;
        if (linkErr != ENOTSUP && linkErr != EOPNOTSUPP && linkErr != EPERM && linkErr != ENOSYS) {
            ec = std::error_code(linkErr, std::generic_category());
            return false;
        }
        return claimThenRename(from, to, ec);   // exFAT: neither of the two
    }
    std::error_code ignored;
    std::filesystem::remove(from, ignored);
    syncParentDirectory(to);
#endif
    ec.clear();
    return true;
}

/// Publish a finished temporary as a new file, refusing an occupied name.
inline bool publishNewFileAtomic(const std::filesystem::path& from,
                                 const std::filesystem::path& to,
                                 std::error_code& ec)
{
    return syncFileContents(from, ec) && moveFileToNewPath(from, to, ec);
}

/// `replaceFileAtomic` for a media image: carries `to`'s CURRENT permissions
/// onto `from` and renames, with `mediaPermissionMutex` held across both. A
/// target that does not exist yet keeps the temp's own mode.
inline bool replaceMediaFileAtomic(const std::filesystem::path& from,
                                   const std::filesystem::path& to,
                                   std::error_code& ec)
{
    // The data flush first and outside the lock: it is the slow part, and
    // the notch toggle runs on the UI thread. `full`: on macOS past the
    // drive's cache (syncFileContents). Owner decision 2026-12-22: media
    // writes only; passing `full` from replaceFileAtomic instead would give
    // it to every writer. replaceFileAtomic flushes again, plainly; a second
    // fsync of clean contents is cheap.
    if (!syncFileContents(from, ec, /*full=*/true)) return false;
    std::lock_guard<std::mutex> lk(mediaPermissionMutex());
    std::error_code permEc;
    const auto perms = std::filesystem::status(to, permEc).permissions();
    if (!permEc) {
        std::error_code ignored;
        std::filesystem::permissions(from, perms, ignored);
    }
    return replaceFileAtomic(from, to, ec);
}

/// Write `bytes` to `path` through the same temp + rename commit every other
/// write-back in POM2 uses: sibling temp file, contents fsync'd (on macOS to
/// the drive, not past its cache: syncFileContents), then an atomic rename
/// that publishes them.
///
/// For a caller that has already SERIALISED into memory: the AI control server
/// builds a snapshot blob under `stateMutex` (RAM only, microseconds) and lands
/// it here with the lock released, never holding the emulator and the window
/// across the write and its two fsyncs.
///
/// Returns false with `ec` set; the target is untouched on every failure path.
inline bool writeFileAtomic(const std::filesystem::path& path,
                            const void* bytes, std::size_t length,
                            std::error_code& ec, bool replaceExisting = true)
{
    ec.clear();
    const std::filesystem::path tmp = tempSiblingPath(path);
    if (!prepareTempPath(tmp, ec)) return false;
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) {
            ec = std::make_error_code(std::errc::io_error);
            return false;
        }
        if (length)
            f.write(static_cast<const char*>(bytes),
                    static_cast<std::streamsize>(length));
        f.close();
        if (!f) {
            std::error_code rm;
            std::filesystem::remove(tmp, rm);
            ec = std::make_error_code(std::errc::io_error);
            return false;
        }
    }
    const bool published = replaceExisting ? replaceFileAtomic(tmp, path, ec)
                                           : publishNewFileAtomic(tmp, path, ec);
    if (!published) {
        std::error_code rm;
        std::filesystem::remove(tmp, rm);
        return false;
    }
    return true;
}

/// Write `bytes` into `dir` as a NEW file named `stem + ext`, else
/// `stem-2 + ext` … `stem-1000 + ext`, and never over a file already there
/// (`dir` is created first). Each name is claimed by the write itself, which
/// refuses one that exists: two POM2s saving in the same second, or a name
/// taken between a look and the write, move on to the next suffix instead of
/// replacing a file. The look before it only spares a durable write per name
/// already there. On POSIX a filesystem that can neither rename exclusively
/// nor hard-link (exFAT) goes through claimThenRename. When every exclusive
/// publish still fails for another reason than a taken name, a plain write is
/// tried last: the name was free a moment ago, but a file created there since
/// would be replaced.
/// Past the last suffix nothing is written. True with `written` set; false
/// with `error` set and `written` empty.
///
/// Shared by the takes a quit saves with nobody left to pick a name — the
/// `.mid` (`MidiOutputCoordinator::saveRecordingInto`) and the Mockingboard
/// VGM/YM (`MainWindow::saveAudioTakesAtQuit`).
inline bool writeNewFileUnderFreeName(const std::filesystem::path& dir,
                                      const std::string& stem, const std::string& ext,
                                      const void* bytes, std::size_t length,
                                      std::filesystem::path& written, std::string& error)
{
    written.clear();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);   // a failure shows at the write
    constexpr int kNames = 1000;
    const std::string noName = "no free name for " + stem + ext + " in " + utf8(dir);
    error = noName;
    for (int n = 1; n <= kNames; ++n) {
        const std::filesystem::path path = dir / fsPath(stem +
            (n == 1 ? std::string() : "-" + std::to_string(n)) + ext);
        if (std::filesystem::exists(std::filesystem::symlink_status(path, ec))) continue;
        if (writeFileAtomic(path, bytes, length, ec, /*replaceExisting=*/false)) {
            written = path;
            error.clear();
            return true;
        }
        // A refused name reads as file_exists on POSIX and with MSVC; the
        // name being there now covers a runtime that maps the Windows code
        // to something else.
        std::error_code probe;
        if (ec == std::errc::file_exists ||
            std::filesystem::exists(std::filesystem::symlink_status(path, probe))) {
            error = noName;
            continue;
        }
        if (writeFileAtomic(path, bytes, length, ec)) {
            written = path;
            error.clear();
            return true;
        }
        error = "cannot write " + utf8(path) + ": " + ec.message();
        break;
    }
    return false;
}

} // namespace pom2

#endif // POM2_ATOMIC_FILE_REPLACE_H
