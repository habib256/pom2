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

#include "TnfsMedia.h"

#include "AtomicFileReplace.h"
#include "Logger.h"
#include "MediaAutosave.h"
#include "Sha256.h"
#include "TnfsClient.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

namespace pom2 {

namespace {

namespace fs = std::filesystem;

// ── Pristine stamps ──────────────────────────────────────────────────────
// A cached image is mounted writable like any other disk, so the floppy and
// block autosaves put the guest's saves into it — and later runs serve that
// copy offline. The prune used to evict it like any download, and the user's
// progress went with it (bug hunt 2026-10-23). Each fetch now leaves
// `<image>.fetched` beside the image: its size and FNV-1a 64 as fetched. Only
// an image that still matches is a cache entry; one that does not is the
// user's disk, and stays.
constexpr const char* kStampSuffix = ".fetched";

struct Fnv { std::uint64_t h = 1469598103934665603ull;
             void add(const std::uint8_t* p, std::size_t n) {
                 for (std::size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; } } };

std::string stampText(std::uint64_t size, std::uint64_t hash)
{
    return std::to_string(size) + " " + std::to_string(hash) + "\n";
}

/// The stamp of the file as it is now; empty when it cannot be read.
std::string currentStamp(const fs::path& image)
{
    std::ifstream f(image, std::ios::binary);
    if (!f) return {};
    Fnv fnv; std::uint64_t size = 0;
    std::vector<char> buf(64 * 1024);
    while (f.read(buf.data(), static_cast<std::streamsize>(buf.size())) || f.gcount() > 0) {
        const auto got = static_cast<std::size_t>(f.gcount());
        fnv.add(reinterpret_cast<const std::uint8_t*>(buf.data()), got);
        size += got;
        if (!f) break;
    }
    if (f.bad()) return {};
    return stampText(size, fnv.h);
}

std::string savedStamp(const fs::path& image)
{
    std::ifstream f(pom2::fsPath(pom2::utf8(image) + kStampSuffix), std::ios::binary);
    if (!f) return {};
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return text;
}

/// Characters a cache file name may keep. Everything else becomes '_': the
/// path comes off a remote server and lands in the user's filesystem, so it
/// is not to be trusted with '/', '..' or a drive letter.
bool nameSafe(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) != 0 ||
           c == '.' || c == '-' || c == '_' || c == ' ';
}

// Kept solely to locate images written before SHA-256 cache names.
std::string legacyPrefix(const std::string& exact)
{
    std::uint64_t h = 1469598103934665603ull;              // FNV-1a 64
    for (unsigned char c : exact) { h ^= c; h *= 1099511628211ull; }
    char hex[17];
    for (int i = 15; i >= 0; --i) {
        hex[i] = "0123456789abcdef"[h & 0xF];
        h >>= 4;
    }
    hex[16] = '\0';

    return hex;
}

std::string cacheNameFor(const std::string& exact, const std::string& prefix)
{
    // Keep a readable tail: it carries the extension, and classifyDiskForSlot
    // reads the extension to decide which drive the image belongs in.
    std::string flat = exact;
    for (char& c : flat) if (!nameSafe(c)) c = '_';
    constexpr std::size_t kMaxName = 120;
    const std::size_t kTail = kMaxName - prefix.size() - 1;
    if (flat.size() > kTail) flat = flat.substr(flat.size() - kTail);
    return prefix + "_" + flat;
}

} // namespace

bool markTnfsCachePristine(const std::string& image)
{
    const std::string stamp = currentStamp(pom2::fsPath(image));
    if (stamp.empty()) return false;
    std::error_code ec;
    return writeFileAtomic(pom2::fsPath(image + kStampSuffix), stamp.data(), stamp.size(), ec);
}

std::uint64_t pruneTnfsCache(const std::string& cacheDir,
                             std::uint64_t budgetBytes,
                             const std::string& keep)
{
    // LRU by mtime, which is the only usage record a plain file keeps. The
    // cache hit below touches the file it serves, so "least recently USED"
    // and "least recently written" are the same order here.
    struct Entry {
        fs::path                 path;
        fs::file_time_type       mtime;
        std::uintmax_t           bytes = 0;
    };
    std::vector<Entry> entries;
    std::uint64_t total = 0;

    std::error_code ec;
    fs::directory_iterator it(pom2::fsPath(cacheDir), ec), end;
    if (ec) return 0;
    for (; it != end; it.increment(ec)) {
        if (ec) break;
        std::error_code entryEc;
        if (!it->is_regular_file(entryEc) || entryEc) continue;
        const std::string name = pom2::utf8(it->path().filename());
        const std::size_t sl = std::char_traits<char>::length(kStampSuffix);
        if (name.size() > sl && name.compare(name.size() - sl, sl, kStampSuffix) == 0)
            continue;                                  // a stamp, not an image
        Entry e;
        e.path  = it->path();
        e.bytes = fs::file_size(e.path, entryEc);
        if (entryEc) continue;
        e.mtime = fs::last_write_time(e.path, entryEc);
        if (entryEc) continue;
        total += static_cast<std::uint64_t>(e.bytes);
        entries.push_back(std::move(e));
    }
    if (total <= budgetBytes) return 0;

    std::sort(entries.begin(), entries.end(),
              [](const Entry& a, const Entry& b) { return a.mtime < b.mtime; });

    std::uint64_t freed = 0;
    for (const auto& e : entries) {
        if (total <= budgetBytes) break;
        // Never the file the caller just fetched: it is the one thing the
        // user is about to mount, and it is also the NEWEST, so this only
        // ever fires when the budget is smaller than a single image.
        if (!keep.empty() && pom2::utf8(e.path) == keep) continue;
        // Never a file a drive holds, in this POM2 or another one on this
        // computer, nor one an ADT server serves: an unwritten image is still
        // "pristine", and deleting it pulled the file out from under the
        // mount (bug hunt 2026-12-17). Same rule as MediaSource's own cache
        // (`cacheCopyInUse`). Called with no `stateMutex` held.
        if (pom2::mediaFileIsMounted(pom2::utf8(e.path))) {
            log().info("TNFS", "cache prune: kept " + pom2::utf8(e.path.filename()) +
                               " — mounted");
            continue;
        }
        // Only a download still as it was fetched; see "Pristine stamps".
        const std::string saved = savedStamp(e.path);
        if (saved.empty() || saved != currentStamp(e.path)) {
            log().info("TNFS", "cache prune: kept " + pom2::utf8(e.path.filename()) +
                               " — written since it was fetched (guest saves)");
            continue;
        }
        std::error_code rmEc;
        if (!fs::remove(e.path, rmEc) || rmEc) continue;
        fs::remove(pom2::fsPath(pom2::utf8(e.path) + kStampSuffix), rmEc);
        total -= static_cast<std::uint64_t>(e.bytes);
        freed += static_cast<std::uint64_t>(e.bytes);
        log().info("TNFS", "cache prune: dropped " +
                           pom2::utf8(e.path.filename()) + " (" +
                           std::to_string(e.bytes) + " bytes)");
    }
    return freed;
}

bool parseTnfsUrl(const std::string& url, std::string& host, std::uint16_t& port,
                  std::string& path)
{
    std::string s = url;

    // The scheme is optional; anything else is not ours.
    std::string lower = s;
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower.rfind("tnfs://", 0) == 0) {
        s = s.substr(7);
    } else if (lower.find("://") != std::string::npos) {
        return false;
    }

    const std::size_t slash = s.find('/');
    if (slash == std::string::npos) return false;      // a host with no file
    std::string hostport = s.substr(0, slash);
    path = s.substr(slash);
    if (hostport.empty() || path.size() < 2) return false;

    port = TnfsClient::kDefaultPort;
    const std::size_t colon = hostport.find(':');
    if (colon != std::string::npos) {
        const std::string ps = hostport.substr(colon + 1);
        if (ps.empty()) return false;
        long p = 0;
        for (char c : ps) {
            if (std::isdigit(static_cast<unsigned char>(c)) == 0) return false;
            p = p * 10 + (c - '0');
            if (p > 65535) return false;
        }
        if (p <= 0) return false;
        port = static_cast<std::uint16_t>(p);
        hostport = hostport.substr(0, colon);
    }
    if (hostport.empty()) return false;
    host = hostport;
    return true;
}

TnfsFetchResult tnfsFetchImage(const std::string& url,
                               const std::string& cacheDir,
                               const TnfsFetchLimits& limits)
{
    TnfsFetchResult r;
    const auto started = std::chrono::steady_clock::now();
    const std::uint32_t sizeCap =
        limits.maxBytes ? std::min(limits.maxBytes, kTnfsMaxImageBytes)
                        : kTnfsMaxImageBytes;
    // One predicate for both bounds, checked between chunks — the only place
    // the loop is interruptible, since a request in flight is inside the
    // client's own per-request timeout.
    auto giveUp = [&](std::uint32_t done, std::uint32_t total) -> bool {
        if (limits.abort && limits.abort->load()) {
            r.error = "TNFS fetch cancelled at " + std::to_string(done) +
                      " / " + std::to_string(total) + " bytes";
            return true;
        }
        if (limits.deadlineSeconds > 0) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - started).count();
            if (elapsed >= limits.deadlineSeconds) {
                r.error = "TNFS fetch gave up after " +
                          std::to_string(elapsed) + " s at " +
                          std::to_string(done) + " / " +
                          std::to_string(total) + " bytes";
                return true;
            }
        }
        return false;
    };

    std::string host, path;
    std::uint16_t port = TnfsClient::kDefaultPort;
    if (!parseTnfsUrl(url, host, port, path)) {
        r.error = "not a TNFS URL: \"" + url +
                  "\" (want tnfs://host[:port]/path/to/image.po)";
        return r;
    }

    // ── The cache, checked BEFORE any socket is opened ───────────────────
    // Existence is the whole test: every fetch below lands through
    // writeFileAtomic, so a file that is here is a COMPLETE previous fetch —
    // a half-written one cannot survive to be mounted as a truncated disk.
    // That is what lets the check be offline, which is the point. A boot disk
    // fetched yesterday still boots on a train today.
    //
    // The trade is staleness: a server that replaces an image keeps serving
    // the old one to POM2 until the user clears the cache. TNFS offers no
    // ETag and no cheap content hash, so the alternative is re-reading the
    // whole file to find out — which costs exactly what the cache saves.
    std::error_code ec;
    fs::create_directories(pom2::fsPath(cacheDir), ec);
    const std::string exact = host + ":" + std::to_string(port) + path;
    const auto digest = sha256Hex(reinterpret_cast<const uint8_t*>(exact.data()), exact.size());
    const auto dir = pom2::fsPath(cacheDir);
    fs::path dest = dir / pom2::fsPath(cacheNameFor(exact, digest));
    const auto legacy = dir / pom2::fsPath(cacheNameFor(exact, legacyPrefix(exact)));
    if (limits.openLegacySave) {
        if (!fs::is_regular_file(fs::symlink_status(legacy, ec)) || fs::file_size(legacy, ec) == 0 || ec) {
            r.error = "no readable legacy TNFS save at " + pom2::utf8(legacy);
            return r;
        }
        dest = legacy;
    } else if (!fs::exists(dest, ec) && fs::exists(legacy, ec)) {
        r.error = "legacy TNFS image at " + pom2::utf8(legacy) +
                  ". Check its identity, then open it offline with --tnfs-open-legacy or as a local disk.";
        return r;
    }
    if (fs::exists(dest, ec)) {
        const auto sz = fs::file_size(dest, ec);
        if (!ec && sz > 0) {
            // Cached images obey the same bounds as downloads. In
            // particular, validate the host's wide file size before
            // narrowing it into the 32-bit result below.
            if (sz > sizeCap) {
                r.error = "TNFS " + path + " is " + std::to_string(sz) +
                          " bytes, over the " + std::to_string(sizeCap) +
                          "-byte ceiling";
                return r;
            }
            // Touch it: the prune below is an LRU over mtimes, and a boot
            // disk fetched once and mounted every day since would otherwise
            // be the OLDEST file in the cache — the first one evicted.
            std::error_code touchEc;
            fs::last_write_time(dest, fs::file_time_type::clock::now(), touchEc);
            r.ok        = true;
            r.fromCache = true;
            r.localPath = pom2::utf8(dest);
            r.bytes     = static_cast<std::uint32_t>(sz);
            log().info("TNFS", "cached " + pom2::utf8(dest.filename()) + " (" +
                               std::to_string(sz) + " bytes) — no fetch");
            return r;
        }
    }

    if (limits.openLegacySave) {
        r.error = "legacy TNFS save unavailable at " + pom2::utf8(legacy);
        return r;
    }

    TnfsClient c;
    std::string err;

    // ── The CONNECT phase gets the same deadline as the transfer ─────────
    // `giveUp` used to be consulted only after mount + stat, and both of them
    // live entirely inside TnfsClient: TCP connect, then a UDP ladder of
    // retries × per-request timeout. On an unreachable host that is ~30 s of
    // uninterruptible wall clock — with the window already up and Ctrl+C
    // swallowed, because the fetch is what the main thread is doing. So the
    // client is given (a) the abort flag, so a signal is answered within one
    // timeout, and (b) per-request bounds derived from what is left of the
    // deadline, so the whole connect cannot outlive it. mount() makes up to
    // two passes and the UDP one repeats `kMountRetries` times, hence the
    // (1 + retries) divisor; half the budget is left for stat/open/transfer.
    constexpr int kMountRetries = 3;
    auto remainingMs = [&]() -> long long {
        if (limits.deadlineSeconds <= 0) return -1;      // no deadline
        const auto usedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started).count();
        return static_cast<long long>(limits.deadlineSeconds) * 1000 - usedMs;
    };
    if (limits.abort) c.setAbortFlag(limits.abort);
    if (limits.deadlineSeconds > 0)
        c.setDeadline(started + std::chrono::seconds(limits.deadlineSeconds));
    if (limits.deadlineSeconds > 0) {
        const long long left = remainingMs();
        // Already out of time before a socket is opened (a long cache scan on
        // a cold, huge directory): fail here rather than spend the whole
        // connect ladder discovering it.
        if (left <= 0) { (void)giveUp(0, 0); return r; }
        long long per = left / (2 * (1 + kMountRetries));
        if (per < 250)  per = 250;
        if (per > 5000) per = 5000;
        c.setTimeoutMs(static_cast<int>(per));
        c.setMaxRetries(kMountRetries);
    }

    // MOUNT the ROOT and address the file by its absolute path. Mounting the
    // file's own directory would work too, but servers differ on whether a
    // sub-path is mountable at all, and the root always is.
    if (!c.mount(host, port, "/", err)) {
        r.error = "TNFS mount " + host + " failed: " + err;
        return r;
    }
    r.usedTcp = c.usingTcp();
    if (giveUp(0, 0)) return r;

    std::uint32_t size = 0;
    if (!c.fileSize(path, size, err)) {
        r.error = "TNFS stat " + path + " failed: " + err;
        return r;
    }
    if (size == 0) {
        r.error = "TNFS " + path + " is empty";
        return r;
    }
    if (size > sizeCap) {
        r.error = "TNFS " + path + " is " + std::to_string(size) +
                  " bytes, over the " + std::to_string(sizeCap) +
                  "-byte ceiling";
        return r;
    }
    r.bytes = size;
    if (giveUp(0, size)) return r;

    const int handle = c.openFile(path, err);
    if (handle < 0) {
        r.error = "TNFS open " + path + " failed: " + err;
        return r;
    }
    if (giveUp(0, size)) { c.closeFile(handle); return r; }

    log().info("TNFS", "fetching " + host + path + " (" +
                       std::to_string(size) + " bytes over " +
                       (r.usedTcp ? "TCP" : "UDP") + ")");

    std::vector<std::uint8_t> bytes(size);
    // readAt already loops over the protocol's 525-byte cap; the outer chunk
    // exists so a long transfer can report progress instead of looking hung.
    constexpr std::uint32_t kChunk = 64u * 1024u;
    std::uint32_t done = 0;
    std::uint32_t nextReport = kChunk * 8;
    while (done < size) {
        const std::uint32_t n = std::min(kChunk, size - done);
        if (!c.readAt(handle, done, bytes.data() + done, n, err)) {
            c.closeFile(handle);
            // The client stops mid-chunk at the deadline or on Ctrl+C; say
            // which, in giveUp's words.
            if (!giveUp(done, size))
                r.error = "TNFS read " + path + " at " + std::to_string(done) +
                          " failed: " + err;
            return r;
        }
        done += n;
        if (done >= nextReport && done < size) {
            log().info("TNFS", "  " + std::to_string(done) + " / " +
                               std::to_string(size) + " bytes");
            nextReport += kChunk * 8;
        }
        if (done < size && giveUp(done, size)) {
            c.closeFile(handle);
            log().warn("TNFS", r.error);
            return r;               // nothing published: the cache file is
        }                           // only created by the commit below
    }
    c.closeFile(handle);

    // Atomic, like every other write-back in POM2: a half-written cache file
    // that survives a crash would be mounted as a truncated disk next time,
    // and a truncated disk is the failure nobody diagnoses.
    if (!writeFileAtomic(dest, bytes.data(), bytes.size(), ec)) {
        r.error = "cannot write " + pom2::utf8(dest) + ": " + ec.message();
        return r;
    }

    {
        Fnv fnv; fnv.add(bytes.data(), bytes.size());
        const std::string stamp = stampText(bytes.size(), fnv.h);
        // Without its stamp the image is merely never evicted: not fatal.
        (void)writeFileAtomic(pom2::fsPath(pom2::utf8(dest) + kStampSuffix),
                              stamp.data(), stamp.size(), ec);
    }

    r.ok        = true;
    r.localPath = pom2::utf8(dest);
    log().info("TNFS", "fetched " + pom2::utf8(dest.filename()) + " (" +
                       std::to_string(size) + " bytes)");
    // The cache key is a hash of host+port+path: a server that re-publishes
    // an image under a new name, or a user who fetches a library one disk at
    // a time, leaves every earlier file behind for good. Nothing collected
    // them, and there was no ceiling — a bounded store is the difference
    // between a cache and a slow leak into the user's home directory.
    (void)pruneTnfsCache(cacheDir, kTnfsCacheBudgetBytes, r.localPath);
    return r;
}

} // namespace pom2
