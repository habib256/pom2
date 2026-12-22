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
// This is what makes `TnfsClient` reachable. TNFS is how the FujiNet world
// shares Apple II media (`tnfs.fujinet.online` carries a large library), and
// POM2 has had a tested client for it that nothing called.
//
// WHY A FILE, NOT A BUFFER. Handing the bytes straight to a card would mean a
// second mount path beside the one every other image uses, and a write-back
// story with nowhere to write: TNFS is served read-only here. Landing the
// image in a local cache file instead means the rest of POM2 does not learn a
// new concept — `classifyDiskForSlot` picks the drive, the two-phase mount in
// MediaMount.h moves it in off the state mutex, and writes go to the local
// copy, which is the only honest place for them.
//
// URL shape: `tnfs://host[:port]/path/to/image.po`. The scheme is optional
// to the parser (the command-line positional requires `tnfs://`, main.cpp),
// so `tnfs.fujinet.online/Apple II/…` works too.

#include <atomic>
#include <cstdint>
#include <string>

namespace pom2 {

/// Bounds on one fetch. Without them the transfer was limited only by the
/// client's PER-REQUEST timeout, and a 32 MB image is ~64 000 requests: a
/// slow or half-dead server produced a black window for the better part of an
/// hour with no way to stop it (the positional-URL fetch runs BEFORE the
/// window exists, so there is not even a UI to close).
struct TnfsFetchLimits {
    /// Whole-transfer deadline. Reached → the fetch fails with a message
    /// naming how far it got; nothing partial is published, because the cache
    /// file only appears through writeFileAtomic at the very end.
    ///
    /// 60 s, not the 180 s this started at. The number is not "how long a
    /// large image takes" — it is how long a user stares at an unpainted
    /// window before deciding POM2 has hung, and three minutes is well past
    /// it. A server that cannot deliver a floppy in a minute is a server to
    /// give up on; the retry costs one command line.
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
/// download (not a cache hit): the cache key is a hash of
/// host+port+path, so a server that renames or re-publishes an image orphans
/// the old file forever and nothing ever collected it. `keep` (optional) is
/// never deleted — the file the fetch just landed. Returns the bytes freed.
std::uint64_t pruneTnfsCache(const std::string& cacheDir,
                             std::uint64_t budgetBytes,
                             const std::string& keep = std::string());

/// How much of the user's disk the TNFS cache may hold. Sixteen 32 MB
/// volumes, or a few thousand floppies — generous for the cache's job
/// (booting the same disk offline tomorrow) and bounded, which the old
/// unlimited store was not.
inline constexpr std::uint64_t kTnfsCacheBudgetBytes = 512ull * 1024ull * 1024ull;

/// Largest image this will pull. ProDOS's own ceiling — a 32 MB volume is
/// ~64 000 round trips, which is already an unreasonable thing to do over the
/// internet, and anything larger is not a disk POM2 can mount anyway.
inline constexpr std::uint32_t kTnfsMaxImageBytes = 32u * 1024u * 1024u;

} // namespace pom2
