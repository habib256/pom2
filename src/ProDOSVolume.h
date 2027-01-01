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

// ProDOSVolume — synthesise a guest-writable ProDOS volume image (block array)
// from the contents of a host folder.
//
// Layout produced:
//   Block 0       Boot block (zeroed — volume is not directly bootable;
//                 the user boots ProDOS from elsewhere, then accesses the
//                 host-folder volume through its configured HDV slot/drive).
//   Block 1       Boot block 2 (zeroed).
//   Blocks 2-5    Volume directory (key + 3 extension blocks → 51 entries).
//   Blocks 6+      Contiguous volume bitmap blocks, allocated to cover the
//                  complete synthesised volume.
//   Following     Subdirectories, file data and sapling/tree index blocks.
//
// Scope:
//   * Recursive subdirectories (bounded depth and symlink-cycle detection).
//   * Up to 51 root entries (the ProDOS root directory limit).
//   * Seedling, sapling and tree files, up to the 24-bit EOF limit (16 MiB-1).
//   * File type guessed from extension, or explicit NAME#TTAAAA metadata.
//     Applesoft defaults to aux $0801; other untagged files default to 0.
//   * Names sanitised to ProDOS conventions (uppercased ASCII, A-Z/0-9/.,
//     starts with a letter, ≤ 15 chars; collisions get .1/.2/… suffixes, up
//     to .999 — a host file left with no free spelling is skipped).
//
// Output is a `std::vector<uint8_t>` whose size is a multiple of 512 —
// directly consumable by `ProDOSHardDiskCard::loadImageFromBytes(...)`.

#ifndef POM2_PRODOS_VOLUME_H
#define POM2_PRODOS_VOLUME_H

#include "ProDOSHostNameMap.h"   // takeFolderScanStart / takeFolderNameMap

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace pom2 {

struct ProDOSBuildResult {
    bool        ok = false;
    std::string error;
    std::size_t filesIncluded = 0;
    /// > 24-bit EOF, unreadable, not a regular file (a FIFO, a device, a
    /// socket), a refused symlink or linked folder, no free ProDOS name (1000
    /// alike), or a root past 51 entries.
    std::size_t filesSkipped  = 0;
    std::size_t totalBlocks   = 0;
};

/// Synthesise a ProDOS volume from `hostFolder` (the mounted volume is
/// guest-writable RAM; persisting guest writes back to the folder is the
/// separate write-back opt-in — see `decodeVolumeToFolder`). The volume's
/// header carries `volumeName` (truncated/uppercased to a ProDOS-legal
/// 15-char name; pass "HOST" for the typical case). On success,
/// `outImage` holds the volume bytes (multiple of 512). Empty / missing
/// host folders produce a valid empty volume (no files), not an error.
ProDOSBuildResult buildVolumeFromFolder(const std::string& hostFolder,
                                        const std::string& volumeName,
                                        std::vector<std::uint8_t>& outImage,
                                        bool convertText = false);

struct ProDOSDecodeResult {
    bool        ok = false;
    std::string error;
    std::size_t filesWritten  = 0;
    std::size_t filesSkipped  = 0;
    /// The subset of `filesSkipped` that is DATA LOSS: an entry the guest
    /// wrote and this decode could not put anywhere on the host (a name the
    /// host cannot carry, a destination that resolves outside the served
    /// folder, an invalid file block pointer, a file past the size ceiling).
    /// Deliberate skips — a host file preserved because the user edited it
    /// after the mount — are NOT counted here.
    ///
    /// Non-zero makes the decode FAIL (`ok == false`, `error` naming the
    /// entries): a save that did not save everything is a failed save. On a
    /// success the block would stay clean and nothing would ever retry.
    std::size_t filesUnsaved  = 0;
    /// Host changed since mount: guest copy stored under .pom2-conflicts.
    std::size_t filesConflicted = 0;
    std::vector<std::string> conflictNames;
    /// The first few names behind `filesUnsaved`, for the error text.
    std::vector<std::string> unsavedNames;
    std::size_t dirsCreated   = 0;
    /// Subdirectory entries the walk refused: unsafe name, cyclic/aliased
    /// key_pointer, depth cap, or exhausted directory budget.
    std::size_t dirsSkipped   = 0;
    /// True when the directory walk hit an out-of-range block or a walk
    /// limit. The decode reports failure with an error message. Files
    /// already written during the walk stay on the host.
    bool        aborted       = false;
    /// An instant at or after every file this decode wrote; the caller must
    /// adopt it as the volume's new mount stamp. Otherwise the next flush's
    /// `preserveNewerThan` takes POM2's own output for a host-side edit and
    /// sets aside the guest's SECOND round of changes. It is max(clock now, newest
    /// mtime actually written), so a server clock ahead of ours cannot defeat it.
    std::filesystem::file_time_type completedAt{};
    /// True once the walk ran, so `completedAt` is real; false for a decode
    /// that stops before writing anything (folder gone, not creatable). Test
    /// this, not `completedAt` against a default value: what a default
    /// file_clock time means differs between libc++ and libstdc++.
    bool completedAtValid = false;
};

/// Reverse of `buildVolumeFromFolder`: walk the volume directory's chain from
/// block 2, recursing into subdirectories, and write every seedling/sapling/
/// tree file into `hostFolder` under the host name `hostNameForType` composes
/// (an extension when it carries the type and aux, else the `#TTAAAA` tag).
/// Files in the folder that are *absent* from the volume are LEFT UNTOUCHED —
/// never deleted. Existing files whose bytes already match the volume are
/// skipped (no write, no mtime bump). Guest-grown files decode too.
/// `hostFolder` is created if missing.
/// A sapling or tree with an out-of-range block pointer is skipped before
/// writing any of its bytes. Zero pointers still represent sparse holes.
///
/// The image is guest-writable RAM, so its directory graph is untrusted: a
/// subdir entry's key_pointer may alias an ancestor block, and the cycle's
/// fan-out (13 entries × 256 chained blocks per level) defeats a depth bound
/// alone, each visit creating a host directory. The walk therefore expands
/// each directory block at most once per call and has a global directory
/// budget; both report through `dirsSkipped` / `aborted`.
///
/// `preserveNewerThan` (optional): the volume snapshot's mount time. A host
/// file whose mtime is LATER was edited on the host while the volume was
/// mounted. The host file is preserved; a differing volume copy is stored in
/// `.pom2-conflicts/`, with numbered names for distinct later copies. Both
/// outcomes are counted in `filesSkipped`. Pass nullptr for the legacy
/// overwrite-everything behaviour.
///
/// `stickyPreserved` (optional): host files already preserved earlier in the
/// same mount. They stay preserved whatever their mtime, and every file this
/// pass preserves is added. Without it the caller's restamp (see
/// `completedAt`) moves past the user's edit, and the NEXT flush reverts it
/// to the mount-time copy. With `mountNames` it also carries, under NUL-led
/// keys, what each served entry last synced (bytes hash, lock): bytes or a
/// lock the guest has not changed since never overrule the host file.
ProDOSDecodeResult decodeVolumeToFolder(
    const std::vector<std::uint8_t>& image,
    const std::string& hostFolder,
    const std::filesystem::file_time_type* preserveNewerThan = nullptr,
    std::set<std::string>* stickyPreserved = nullptr,
    bool convertText = false,
    const HostNameMap* mountNames = nullptr);

/// True iff `name` (a directory-entry name decoded from an untrusted volume
/// image) is safe to use as a single host path component: a hostile/corrupt
/// entry can carry path separators, NUL, "." / "..", and would escape the
/// served folder. Accepted: a name `isProDOSLegalName`
/// takes (1..15 chars of [A-Za-z0-9.], never "." or "..") that does not
/// start with a period and whose stem is no DOS device (CON, PRN, AUX, NUL,
/// COM1-COM9, LPT1-LPT9, any case); anything else is rejected.
bool isHostSafeProDOSName(const std::string& name);

/// True iff `name` is one a well-formed ProDOS directory entry can hold:
/// 1..15 characters of [A-Za-z0-9.], never "." or "..".
///
/// `isHostSafeProDOSName` is strictly narrower (it also refuses a DOS device
/// name and a leading dot), and the write-back uses the gap between the two:
///   * legal, leading period: written under an escaped host spelling and comes
///     back intact (`.PROFILE` ⇄ `%2ePROFILE#040000`, the CiderPress escape —
///     A2osX owns such a file);
///   * legal, refused by the host (a device name): lost user data, fails the
///     save (`ProDOSDecodeResult::filesUnsaved`);
///   * illegal: a crafted or corrupt entry, merely skipped. Failing on it
///     would let one hostile image jam every future save.
bool isProDOSLegalName(const std::string& name);

} // namespace pom2

#endif // POM2_PRODOS_VOLUME_H
