// MediaNotch.h — the write-protect notch, on the disk and nowhere else
//
// A real disk's protection (5.25" notch and sticker, 3.5" sliding tab) travels
// WITH THE DISK. POM2 models it with the one thing that travels with an image
// file: its host write permission. Every loader (`DiskImage`, `Disk35Image`,
// `Block512Backing`) mounts a read-only file as write-protected; the media
// panels and the Disk Library toggle exactly that bit. The per-card /
// per-drive "write-back" flags are not a user-facing setting: they carry the
// process-wide default (`MediaWritePolicy.h`), which is how the test suite
// runs protected.
//
// Both helpers are file I/O: call them with `stateMutex` RELEASED.
#pragma once

#include "Utf8Path.h"
#include <filesystem>
#include <mutex>
#include <fstream>
#include <string>
#include <system_error>

namespace pom2 {

/// True when the host refuses to open `path` for writing — the read-only
/// bit, a read-only attribute on Windows, a read-only volume, or a file
/// owned by someone else. This is the probe every loader uses, so the
/// answer here is what the mounted image will report.
inline bool mediaFileIsReadOnly(const std::string& path)
{
    std::ofstream probe(pom2::fsPath(path), std::ios::in | std::ios::out | std::ios::binary);
    return !probe;
}

/// Serialises the notch's chmod against a media commit's "which permissions
/// does the image carry" read and the rename that publishes them
/// (AtomicFileReplace.h, replaceMediaFileAtomic). A rename replaces the
/// inode, so a commit copies the image's mode onto its temp file; a notch
/// flipped between that read and the rename (the Disk Library's menu, during
/// the autosave of a 32 MiB HDV) would be silently undone.
/// Process-wide only: another process's chmod is not ours.
inline std::mutex& mediaPermissionMutex()
{
    static std::mutex m;
    return m;
}

/// Put the sticker on (`protect` = true: clear every write bit) or take it
/// off (add the owner's write bit). Returns false with `error` set when the
/// host refuses — a read-only volume, a file the user does not own — in
/// which case nothing changed. (A protect the host does not honour — a
/// root process still opens the file — is reported as a failure AFTER the
/// write bits were removed.)
inline bool setMediaNotch(const std::string& path, bool protect, std::string& error)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_regular_file(pom2::fsPath(path), ec)) {
        error = "not a file: " + path;
        return false;
    }
    std::lock_guard<std::mutex> lk(mediaPermissionMutex());
    const fs::perms bits = protect
        ? (fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write)
        : fs::perms::owner_write;
    fs::permissions(pom2::fsPath(path), bits,
                    protect ? fs::perm_options::remove : fs::perm_options::add, ec);
    if (ec) {
        error = "cannot " + std::string(protect ? "write-protect " : "write-enable ") +
                path + ": " + ec.message();
        return false;
    }
    if (mediaFileIsReadOnly(path) != protect) {
        error = std::string(protect ? "write-protect" : "write-enable") +
                " had no effect on " + path +
                (protect ? "" : " (read-only volume, or not your file?)");
        return false;
    }
    return true;
}

}  // namespace pom2
