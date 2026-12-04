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

// ServedMediaFiles — an image file this process SERVES to another machine,
// as the emulator's own mounts see it.
//
// Tools > Real hardware (RealHardware_ImGui.h) runs an ADT server
// (AdtServer.h) that hands .po / .hdv images to a REAL Apple II over a
// serial cable and writes the Apple's blocks into the files themselves. A
// served file is in no drive, so "one image, one drive"
// (`pom2::imageMountedElsewhere`, MediaMount.h) did not see it: while the
// server served foo.po, any mount — a drive's picker, a drop, the Disk
// Library, `--mount`, the AI control server, a session's reopened disks —
// put foo.po in a drive, and two writers owned one file. In ONE process
// nothing caught it afterwards either: the server records its block writes
// as this process's own (`VsDriveProtocol::noteOwnBlockWrite`), so a
// drive's commit took them for its own and wrote its view of the disk over
// them, and the server's memory copy never saw the drive's writes.
//
// A `ServedMediaFileHold` is the server's claim, for as long as it serves:
//
//   * an entry in this process's table (`servedMediaFiles`), which
//     `imageMountedElsewhere` reads: every mount that obeys "one image, one
//     drive" refuses the file and names the server. Whatever the volume's
//     "Read only" tick — the rule refuses a second mount whatever its
//     protection, and a drive writing under a read-only server's memory
//     copy would hand the real Apple stale blocks;
//   * a `MediaFileLock` (MediaFileLock.h), so ANOTHER POM2 process on this
//     computer sees the file as held (`mediaFileIsMounted`): its media cache
//     does not move it, its Real hardware window and `pom2_adt` refuse to
//     serve it. Its MOUNTS do not ask — nothing refuses a mount across
//     processes (MediaFileLock.h: two POM2 windows may mount one image) —
//     so across processes the two sides' own checks are what stands: a
//     drive's commit finds the file changed by another program and diverts
//     the guest's disk to a `.guest-…` sibling (MediaAutosave.h), and the
//     server diverts too: its volume, every answered write included, goes
//     to a `.guest-…` copy (`VsDriveProtocol::commitBlock`). Nothing is lost silently, but the
//     writes end up in two files. The lock is advisory and best effort (its
//     blind spots are MediaFileLock.h's); the table is not.
//
// Taking a claim is file I/O (the lock file): never under `stateMutex`. The
// server takes it on the thread that starts it (AdtHost::start, the UI
// thread for the window) and drops it when serve() returns.
//
// Header-only, like MediaFileLock.h: the mount side (MediaMount.cpp) and the
// server (AdtServer.cpp) are linked by different targets.

#ifndef POM2_SERVED_MEDIA_FILES_H
#define POM2_SERVED_MEDIA_FILES_H

#include "MediaFileLock.h"
#include "Utf8Path.h"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

namespace pom2 {

/// One served file: the path as the server named it, and who serves it, in
/// words a refusal can show ("the Real hardware server (Tools > Real
/// hardware)").
struct ServedMediaFile {
    std::string path;
    std::string server;
};

namespace detail {
struct ServedMediaFileTable {
    struct Entry {
        ServedMediaFile                    file;
        std::weak_ptr<const MediaFileLock> holder;
    };
    std::mutex         m;
    std::vector<Entry> entries;
    static ServedMediaFileTable& instance() {
        static ServedMediaFileTable* t = new ServedMediaFileTable;   // leaked: read from destructors at exit
        return *t;
    }
};
}  // namespace detail

/// A server's claim on one image file, for its own lifetime (or until
/// `release`). Move-only.
class ServedMediaFileHold {
public:
    ServedMediaFileHold() = default;
    ServedMediaFileHold(ServedMediaFileHold&&) noexcept = default;
    ServedMediaFileHold& operator=(ServedMediaFileHold&&) noexcept = default;
    ServedMediaFileHold(const ServedMediaFileHold&) = delete;
    ServedMediaFileHold& operator=(const ServedMediaFileHold&) = delete;

    /// Claim `path` for `server`. File I/O (the lock): never under
    /// `stateMutex`. An empty path claims nothing.
    void hold(const std::string& path, const std::string& server)
    {
        release();
        if (path.empty()) return;
        token_ = std::make_shared<MediaFileLock>(path);
        auto& t = detail::ServedMediaFileTable::instance();
        std::lock_guard<std::mutex> lk(t.m);
        auto& e = t.entries;
        e.erase(std::remove_if(e.begin(), e.end(),
                               [](const detail::ServedMediaFileTable::Entry& x) { return x.holder.expired(); }),
                e.end());
        e.push_back({{path, server}, token_});
    }
    /// The table entry expires at once; the lock file is let go here too
    /// (file I/O: not under `stateMutex`).
    void release() { token_.reset(); }
    bool held() const { return token_ != nullptr; }

private:
    std::shared_ptr<const MediaFileLock> token_;
};

/// Every file a live claim of this process serves.
inline std::vector<ServedMediaFile> servedMediaFiles()
{
    auto& t = detail::ServedMediaFileTable::instance();
    std::lock_guard<std::mutex> lk(t.m);
    std::vector<ServedMediaFile> out;
    for (const auto& x : t.entries)
        if (!x.holder.expired()) out.push_back(x.file);
    return out;
}

/// Whether a live claim of THIS process serves `path` — the file, whatever
/// its spelling (`equivalent`, then the absolute normal text for a file that
/// is gone). `server`, when given, receives who serves it. Stats, one per
/// served file (none when nothing is served): keep it off `stateMutex`,
/// except where the caller already stats under it (`dropDuplicateMounts`).
inline bool mediaFileServed(const std::string& path, std::string* server = nullptr)
{
    if (path.empty()) return false;
    const std::string key = detail::mediaLockKey(path);
    for (const ServedMediaFile& f : servedMediaFiles()) {
        std::error_code ec;
        const bool same =
            (std::filesystem::equivalent(pom2::fsPath(f.path), pom2::fsPath(path), ec) && !ec) ||
            (!key.empty() && detail::mediaLockKey(f.path) == key);
        if (!same) continue;
        if (server) *server = f.server;
        return true;
    }
    return false;
}

}  // namespace pom2

#endif // POM2_SERVED_MEDIA_FILES_H
