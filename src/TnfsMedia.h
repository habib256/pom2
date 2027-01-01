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

// TnfsMedia — fetch a disk image from a TNFS server into a local file.
//
// TNFS is how the FujiNet world shares Apple II media (`tnfs.fujinet.online`
// carries a large library); the protocol is TnfsClient.
//
// WHY A FILE, NOT A BUFFER: TNFS is served read-only here, so the guest's
// writes need a local copy, and a cache file takes the same path as every other
// image — `classifyDiskForSlot` picks the drive, the two-phase mount in
// MediaMount.h moves it in off the state mutex.
//
// URL shape: `tnfs://host[:port]/path/to/image.po`. The scheme is optional
// to the parser (the command-line positional requires `tnfs://`, main.cpp),
// so `tnfs.fujinet.online/Apple II/…` works too.

#include <atomic>
#include <cstdint>
#include <string>

namespace pom2 {

/// Bounds on one fetch. The client's timeout is PER REQUEST and a 32 MB image
/// is ~64 000 requests, so a half-dead server could hold POM2 for most of an
/// hour; and the positional-URL fetch runs BEFORE the window exists, so there
/// is no UI to stop it from.
struct TnfsFetchLimits {
    /// Whole-transfer deadline. Reached → the fetch fails with a message
    /// naming how far it got; nothing partial is published, because the cache
    /// file only appears through writeFileAtomic at the very end.
    ///
    /// 60 s, tuned by hand: not how long a large image takes, but how long a
    /// user stares at an unpainted window before deciding POM2 has hung (180 s
    /// is well past it).
    int  deadlineSeconds = 60;
    /// Largest image to accept, including cache hits.
    /// Defaults to `kTnfsMaxImageBytes`; 0 = default.
    std::uint32_t maxBytes = 0;
    /// Polled between chunks. Set it from another thread (or a signal
    /// handler) to abandon the transfer. Null = no cancellation.
    const std::atomic<bool>* abort = nullptr;
    bool openLegacySave = false;  ///< Explicitly open the old local disk, offline.
};

/// Where a fetched image lands, and what it cost.
struct TnfsFetchResult {
    bool        ok = false;
    std::string localPath;      ///< the cache file, ready for the normal mount
    std::uint32_t bytes = 0;
    bool        usedTcp = false;///< diagnostic: false means UDP, see TnfsClient.h
    bool        fromCache = false;
    std::string error;
};

/// A TNFS URL, split. Returns false when `url` is not one.
bool parseTnfsUrl(const std::string& url, std::string& host, std::uint16_t& port,
                  std::string& path);

/// Fetch `url` into `cacheDir`, reusing a nonempty cached file without
/// contacting the server or checking for remote changes. Cache identity is
/// host + port + path. `cacheDir` is created if missing.
///
/// Blocking: never hold `stateMutex` while calling. Limits provide a default
/// 60-second transfer deadline and a 32 MiB download cap, plus optional abort.
/// Deadline checks between operations/chunks cannot interrupt an in-flight
/// request; the client also receives timeout/retry and cancellation bounds.
/// A completed download is published atomically; failures publish no partial
/// image. The result reports the size; there is no caller confirmation hook.
TnfsFetchResult tnfsFetchImage(const std::string& url,
                               const std::string& cacheDir,
                               const TnfsFetchLimits& limits = {});

/// Record `image` as it is now as a pristine download (`<image>.fetched`:
/// size + FNV-1a 64). Every fetch does this; tests use it to build a cache.
bool markTnfsCachePristine(const std::string& image);

/// Prune `cacheDir` to `budgetBytes`, deleting least-recently-used files
/// first (mtime order, oldest gone first). Only an image that still matches
/// its `.fetched` stamp is evicted: one the guest wrote to (the floppy and
/// block autosaves save into the cached file) holds the user's saves and is
/// kept, as is one with no stamp. Called after each new successful
/// download (not a cache hit): the cache key is a hash of host+port+path, so
/// an image the server renames or re-publishes orphans its old file. `keep`
/// (optional) is never deleted — the file the fetch just landed. Returns the
/// bytes freed.
std::uint64_t pruneTnfsCache(const std::string& cacheDir,
                             std::uint64_t budgetBytes,
                             const std::string& keep = std::string());

/// How much of the user's disk the TNFS cache may hold: sixteen 32 MB volumes,
/// or a few thousand floppies — generous for booting the same disk offline.
inline constexpr std::uint64_t kTnfsCacheBudgetBytes = 512ull * 1024ull * 1024ull;

/// Largest image this will pull: ProDOS's own ceiling. Anything larger is not
/// a disk POM2 can mount anyway.
inline constexpr std::uint32_t kTnfsMaxImageBytes = 32u * 1024u * 1024u;

} // namespace pom2
