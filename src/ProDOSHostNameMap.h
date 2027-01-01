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

#pragma once

// What a build of a ProDOS host folder hands the mount it was built for
// (ProDOSVolume.h): when its scan started, and which host file each ProDOS
// name came from, with a hash of the bytes the guest was served and the
// access byte it was served under. Both are recorded per folder by
// `buildVolumeFromFolder` and taken once by `Block512Backing::loadFromBytes`.
// The write-back compares against them rather than against the folder as
// it stands at eject (STORAGE-014 #1, #3).

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

namespace pom2 {

struct HostNameMap {
    struct Entry {
        std::string   leaf, prodosName;
        bool          isDir = false, skipped = false, hashed = false;
        std::uint8_t  fileType = 0;
        std::uint16_t auxType  = 0;
        std::uint64_t hash     = 0;   // the bytes the guest was served
        std::uint8_t  access   = 0xE3; // the access byte it was served under
    };
    std::map<std::string, std::vector<Entry>> dirs;   // key: hostNameMapKey(host dir)
};

/// The key a host directory is filed under: lexically normal, no trailing '/'.
std::string hostNameMapKey(const std::filesystem::path& dir);
/// A FIFO, a device or a socket (a link to one included): never opened (a
/// read can block for ever).
bool hostSpecialFile(const std::filesystem::path& path);
/// Does the host file at `path` hold exactly `bytes`? Size first, then the
/// contents; false for a file that is absent or unreadable.
bool hostFileHolds(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes);
/// The guest's access byte (+$1E) carried onto the host file `dest` as its
/// write bits: W clear = read-only (ProDOSHostNameMap.cpp has the source).
void applyAccessByteToHost(const std::filesystem::path& dest, std::uint8_t access);
/// FNV-1a 64 over a served file's bytes.
std::uint64_t hostNameMapHash(const std::vector<std::uint8_t>& bytes);

/// What this mount last synced for one entry (`id`): the guest bytes' hash and
/// its lock, the bytes it left in the host file, and that file's name. Kept
/// in the caller's sticky set, which lives as long as the mount, under keys
/// that start with NUL — no path spells one. Unknown = nothing synced yet, so
/// the mount's own map is the reference.
struct SyncedState {
    bool          known = false;
    std::uint64_t hash = 0;
    bool          locked = false;
    bool          hasHostHash = false;   // false: the host file was never written
    std::uint64_t hostHash = 0;
    std::string   leaf;
};
SyncedState readSynced(const std::set<std::string>* sticky, const std::string& id);
void writeSynced(std::set<std::string>* sticky, const std::string& id, const SyncedState& state);

/// A host name for one entry of a decoded directory, unique in `used`.
std::string reserveHostName(std::unordered_set<std::string>& used, const std::string& name,
                            std::unordered_set<std::string>* folded = nullptr,
                            bool exactOnly = false);

/// The same for a directory: a host file of that name (guest deletes are not mirrored)
/// sends it to `NOTES.1`. `served`: is that leaf the folder of another entry?
std::string reserveHostDirName(std::unordered_set<std::string>& used, std::unordered_set<std::string>& folded,
                               const std::filesystem::path& parent, const std::string& name, bool exactOnly,
                               const std::function<bool(const std::string&)>& served);

void recordFolderScanStart(const std::string& hostFolder);
void recordFolderNameMap(const std::string& hostFolder, std::shared_ptr<const HostNameMap> map);
std::optional<std::filesystem::file_time_type> takeFolderScanStart(const std::string& hostFolder);
std::shared_ptr<const HostNameMap> takeFolderNameMap(const std::string& hostFolder);

}  // namespace pom2
