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

// TnfsClient against a stub TNFS server, in-process.
//
// No network dependency: the stub binds 127.0.0.1 on an ephemeral port and
// speaks just enough of the protocol (MOUNT, OPENDIR/READDIR/CLOSEDIR, OPEN,
// STAT, LSEEK, READ, CLOSE) for a real mount-and-read. That keeps this
// runnable in CI, and it lets the test do the one thing a live server never
// does on demand: split a response across TCP segments.
//
// What it pins:
//   * MOUNT adopts the session id the server assigns IN THE RESPONSE HEADER.
//     Getting this wrong is invisible against a permissive server and fatal
//     against a strict one, because every later request echoes it back.
//   * a read larger than the 525-byte payload cap is reassembled from several
//     round trips;
//   * a READ response deliberately split across two TCP segments is still
//     read whole. The reference client reads one bufferful and trusts the
//     packet arrived intact; that assumption is what this guards against.
//   * TCP is preferred, and a server that refuses TCP is reached over UDP.
//     That fallback is not academic — a host firewall that drops outbound UDP
//     while allowing TCP is exactly why the preference order exists.

#include "TestTempPath.h"
#include "TestTimeScale.h"
#include "TnfsClient.h"
#include "TnfsMedia.h"
#include "MediaAutosave.h"

#include <filesystem>
#include <fstream>
#include <iterator>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;

constexpr uint16_t kSession   = 0xBEEF;
constexpr uint8_t  kFileHnd   = 0x07;
constexpr uint8_t  kDirHnd    = 0x03;
const     char*    kFileName  = "GAME.PO";

std::vector<uint8_t> makeContent(std::size_t n)
{
    std::vector<uint8_t> v(n);
    for (std::size_t i = 0; i < n; ++i)
        v[i] = static_cast<uint8_t>((i * 7 + (i >> 8)) & 0xFF);
    return v;
}

/// Builds a response packet: the client's session/sequence echoed back, then
/// the command, then the payload the caller supplies.
std::vector<uint8_t> reply(const uint8_t* req, uint16_t session,
                           const std::vector<uint8_t>& payload)
{
    std::vector<uint8_t> r;
    r.push_back(static_cast<uint8_t>(session & 0xFF));
    r.push_back(static_cast<uint8_t>(session >> 8));
    r.push_back(req[2]);                    // sequence
    r.push_back(req[3]);                    // command
    r.insert(r.end(), payload.begin(), payload.end());
    return r;
}

/// Does a NUL-terminated request path name the one file this stub serves?
/// Leading '/' ignored; the directory the listing advertises is accepted too.
bool pathIsOurs(const uint8_t* p, std::size_t n)
{
    std::string s;
    for (std::size_t i = 0; i < n && p[i]; ++i) s.push_back(static_cast<char>(p[i]));
    while (!s.empty() && s.front() == '/') s.erase(s.begin());
    // The two extra names exist for the cache-collision case below: they
    // FOLD to the same flat filename ('/' → '_'), which is exactly what the
    // old cache key could not tell apart.
    return s == kFileName || s == "SUB/GAME.PO" || s == "SUB_GAME.PO" ||
           s == "SUBDIR" || s.empty();
}

struct Stub {
    std::vector<uint8_t> content = makeContent(1500);
    std::atomic<bool>    stop{false};
    std::atomic<bool>    splitNextRead{false};   ///< TCP: send in two segments
    std::atomic<bool>    splitNextStat{false};   ///< TCP: split a STAT reply
    std::atomic<int>     readDelayMs{0};         ///< TCP: hold each READ reply
    std::atomic<int>     reads{0};               ///< READs received
    uint32_t             filePos = 0;
    int                  dirIndex = 0;

    /// Answer one request. Returns the response payload (status byte first),
    /// or an empty vector to say "send nothing".
    std::vector<uint8_t> handle(const uint8_t* req, std::size_t n)
    {
        const uint8_t cmd = req[3];
        const uint8_t* body = req + 4;
        const std::size_t bodyLen = n - 4;
        switch (cmd) {
        case pom2::kTnfsMount:
            return {0x00, 0x00, 0x01, 0x00, 0x00};      // ok + version + retry
        case pom2::kTnfsUnmount:
            return {0x00};
        case pom2::kTnfsOpenDir:
            dirIndex = 0;
            return {0x00, kDirHnd};
        case pom2::kTnfsReadDir: {
            static const char* names[] = {"SUBDIR/", kFileName};
            if (dirIndex >= 2) return {0x21};           // END_OF_FILE = end of dir
            const char* nm = names[dirIndex++];
            std::vector<uint8_t> p{0x00};
            p.insert(p.end(), nm, nm + std::strlen(nm));
            p.push_back(0x00);
            return p;
        }
        case pom2::kTnfsCloseDir:
            return {0x00};
        // OPEN and STAT name a PATH, and a real server answers ENOENT for
        // one it does not have. The stub used to answer for anything, which
        // made "a missing file must fail the fetch rather than produce an
        // empty disk" untestable.
        case pom2::kTnfsOpen:
            if (!pathIsOurs(body + 4, bodyLen > 4 ? bodyLen - 4 : 0))
                return {0x02};                       // TNFS_ENOENT
            filePos = 0;
            return {0x00, kFileHnd};
        case pom2::kTnfsStat: {
            if (!pathIsOurs(body, bodyLen)) return {0x02};
            std::vector<uint8_t> p{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
            const uint32_t sz = static_cast<uint32_t>(content.size());
            p.push_back(static_cast<uint8_t>(sz & 0xFF));
            p.push_back(static_cast<uint8_t>((sz >> 8) & 0xFF));
            p.push_back(static_cast<uint8_t>((sz >> 16) & 0xFF));
            p.push_back(static_cast<uint8_t>((sz >> 24) & 0xFF));
            return p;
        }
        case pom2::kTnfsLseek: {
            if (bodyLen < 6) return {0x05};
            filePos = static_cast<uint32_t>(body[2]) |
                      (static_cast<uint32_t>(body[3]) << 8) |
                      (static_cast<uint32_t>(body[4]) << 16) |
                      (static_cast<uint32_t>(body[5]) << 24);
            return {0x00};
        }
        case pom2::kTnfsRead: {
            if (bodyLen < 3) return {0x05};
            reads.fetch_add(1);
            uint16_t want = static_cast<uint16_t>(body[1] | (body[2] << 8));
            if (filePos >= content.size()) return {0x02};
            const uint32_t avail =
                static_cast<uint32_t>(content.size()) - filePos;
            if (want > avail) want = static_cast<uint16_t>(avail);
            std::vector<uint8_t> p{0x00};
            p.push_back(static_cast<uint8_t>(want & 0xFF));
            p.push_back(static_cast<uint8_t>(want >> 8));
            p.insert(p.end(), content.begin() + filePos,
                     content.begin() + filePos + want);
            filePos += want;
            return p;
        }
        case pom2::kTnfsClose:
            return {0x00};
        default:
            return {0x05};                              // EIO
        }
    }
};

/// TCP stub: accepts one client, then serves requests until told to stop.
struct TcpStub {
    Stub        s;
    int         listenFd = -1;
    uint16_t    port     = 0;
    std::thread th;

    bool start()
    {
        listenFd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listenFd < 0) return false;
        int one = 1;
        ::setsockopt(listenFd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        if (::bind(listenFd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) return false;
        socklen_t al = sizeof a;
        if (::getsockname(listenFd, reinterpret_cast<sockaddr*>(&a), &al) != 0) return false;
        port = ntohs(a.sin_port);
        if (::listen(listenFd, 2) != 0) return false;

        th = std::thread([this] {
            const int c = ::accept(listenFd, nullptr, nullptr);
            if (c < 0) return;
            uint8_t buf[1024];
            while (!s.stop.load()) {
                const ssize_t r = ::recv(c, buf, sizeof buf, 0);
                if (r <= 4) break;
                const auto payload = s.handle(buf, static_cast<std::size_t>(r));
                if (payload.empty()) continue;
                const auto pkt = reply(buf, kSession, payload);
                if (buf[3] == pom2::kTnfsRead && s.readDelayMs.load() > 0)
                    std::this_thread::sleep_for(
                        std::chrono::milliseconds(s.readDelayMs.load()));
                std::size_t cut = 0;
                if (s.splitNextRead.load() && buf[3] == pom2::kTnfsRead) {
                    s.splitNextRead.store(false);
                    cut = 9;
                } else if (s.splitNextStat.load() &&
                           buf[3] == pom2::kTnfsStat) {
                    // Split INSIDE the fixed STAT payload (header + status
                    // + 1 byte): only READ used to be reassembled, so this
                    // runt failed fileSize AND stranded its 9-byte tail in
                    // the socket buffer — session desync.
                    s.splitNextStat.store(false);
                    cut = 6;
                }
                if (cut) {
                    // Two segments, with a pause between: a legal TCP split
                    // that a one-recv reader would mistake for a whole packet.
                    ::send(c, pkt.data(), cut, 0);
                    std::this_thread::sleep_for(std::chrono::milliseconds(40));
                    ::send(c, pkt.data() + cut, pkt.size() - cut, 0);
                } else {
                    ::send(c, pkt.data(), pkt.size(), 0);
                }
            }
            ::close(c);
        });
        return true;
    }

    void shutdownStub()
    {
        s.stop.store(true);
        if (listenFd >= 0) { ::shutdown(listenFd, SHUT_RDWR); ::close(listenFd); }
        if (th.joinable()) th.join();
    }
};

/// UDP-only stub: nothing listens on TCP, so the client must fall back.
struct UdpStub {
    Stub        s;
    int         fd   = -1;
    uint16_t    port = 0;
    std::thread th;

    bool start()
    {
        fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) return false;
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        if (::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) return false;
        socklen_t al = sizeof a;
        if (::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &al) != 0) return false;
        port = ntohs(a.sin_port);

        th = std::thread([this] {
            uint8_t buf[1024];
            while (!s.stop.load()) {
                sockaddr_in from{};
                socklen_t fl = sizeof from;
                const ssize_t r = ::recvfrom(fd, buf, sizeof buf, 0,
                                             reinterpret_cast<sockaddr*>(&from), &fl);
                if (r <= 4) break;
                const auto payload = s.handle(buf, static_cast<std::size_t>(r));
                if (payload.empty()) continue;
                const auto pkt = reply(buf, kSession, payload);
                ::sendto(fd, pkt.data(), pkt.size(), 0,
                         reinterpret_cast<sockaddr*>(&from), fl);
            }
        });
        return true;
    }

    void shutdownStub()
    {
        s.stop.store(true);
        if (fd >= 0) { ::shutdown(fd, SHUT_RDWR); ::close(fd); }
        if (th.joinable()) th.join();
    }
};

int failures = 0;
void check(bool cond, const char* what)
{
    if (cond) { std::printf("[ OK ] %s\n", what); }
    else      { std::printf("FAIL: %s\n", what); ++failures; }
}

bool exercise(pom2::TnfsClient& c, const std::vector<uint8_t>& expect,
              const char* label)
{
    std::string err;
    std::vector<pom2::TnfsClient::DirEntry> entries;
    if (!c.listDir("/", entries, err)) {
        std::printf("FAIL: %s listDir: %s\n", label, err.c_str());
        ++failures;
        return false;
    }
    check(entries.size() == 2, "listDir returns both entries");
    if (entries.size() == 2) {
        check(entries[0].isDir && entries[0].name == "SUBDIR",
              "trailing '/' marks a directory and is stripped");
        check(!entries[1].isDir && entries[1].name == kFileName,
              "plain file is not marked as a directory");
    }

    uint32_t size = 0;
    check(c.fileSize(std::string("/") + kFileName, size, err) &&
          size == expect.size(), "STAT reports the file size");

    const int h = c.openFile(std::string("/") + kFileName, err);
    check(h >= 0, "OPEN returns a handle");
    if (h < 0) { std::printf("      (%s)\n", err.c_str()); return false; }

    std::vector<uint8_t> got(expect.size());
    if (!c.readAt(h, 0, got.data(), static_cast<uint32_t>(got.size()), err)) {
        std::printf("FAIL: %s readAt: %s\n", label, err.c_str());
        ++failures;
        return false;
    }
    check(got == expect, "a read spanning several 525-byte chunks round-trips");

    // Partial read from an offset: the seek must land, not just the length.
    std::vector<uint8_t> mid(300);
    if (c.readAt(h, 600, mid.data(), 300, err)) {
        check(std::equal(mid.begin(), mid.end(), expect.begin() + 600),
              "readAt honours the offset");
    } else {
        std::printf("FAIL: %s offset read: %s\n", label, err.c_str());
        ++failures;
    }
    c.closeFile(h);
    return true;
}

}  // namespace

int main()
{
    const auto expect = makeContent(1500);

    // ── TCP, including a deliberately split READ response ─────────────────
    {
        TcpStub stub;
        if (!stub.start()) { std::printf("FAIL: cannot start TCP stub\n"); return 1; }

        pom2::TnfsClient c;
        c.setTimeoutMs(3000);
        std::string err;
        if (!c.mount("127.0.0.1", stub.port, "/", err)) {
            std::printf("FAIL: TCP mount: %s\n", err.c_str());
            stub.shutdownStub();
            return 1;
        }
        check(c.usingTcp(), "TCP is preferred when the server accepts it");
        stub.s.splitNextRead.store(true);
        exercise(c, expect, "tcp");

        // A non-READ reply split across segments must be reassembled too —
        // and must not leave its tail behind (the next requests below would
        // then parse garbage headers: session desync until remount).
        stub.s.splitNextStat.store(true);
        uint32_t statSz = 0;
        check(c.fileSize(std::string("/") + kFileName, statSz, err) &&
              statSz == expect.size(), "a split STAT reply is reassembled");
        exercise(c, expect, "tcp-after-split-stat");
        c.unmount();
        stub.shutdownStub();
    }

    // ── UDP fallback: nothing is listening on TCP at that port ────────────
    {
        UdpStub stub;
        if (!stub.start()) { std::printf("FAIL: cannot start UDP stub\n"); return 1; }

        pom2::TnfsClient c;
        c.setTimeoutMs(1500);
        c.setMaxRetries(3);
        std::string err;
        if (!c.mount("127.0.0.1", stub.port, "/", err)) {
            std::printf("FAIL: UDP mount: %s\n", err.c_str());
            stub.shutdownStub();
            return 1;
        }
        check(!c.usingTcp(), "falls back to UDP when TCP is refused");
        exercise(c, expect, "udp");
        c.unmount();
        stub.shutdownStub();
    }

    // ── The URL parser, which is the wiring's untrusted-input surface ────
    // A TNFS URL reaches this from a command line or a text field, so every
    // shape it must REFUSE matters more than the ones it accepts.
    {
        std::string host, path;
        std::uint16_t port = 0;

        check(pom2::parseTnfsUrl("tnfs://example.com/disks/game.po", host, port, path) &&
              host == "example.com" && port == pom2::TnfsClient::kDefaultPort &&
              path == "/disks/game.po", "scheme + default port");
        check(pom2::parseTnfsUrl("TNFS://Example.COM:16385/x.po", host, port, path) &&
              host == "Example.COM" && port == 16385 && path == "/x.po",
              "the scheme is case-insensitive and an explicit port is kept");
        check(pom2::parseTnfsUrl("tnfs.fujinet.online/Apple/a.po", host, port, path) &&
              host == "tnfs.fujinet.online" && path == "/Apple/a.po",
              "the scheme is optional — a text field may omit it");
        check(pom2::parseTnfsUrl("h/a b/c.2mg", host, port, path) &&
              path == "/a b/c.2mg", "spaces in a path survive");

        check(!pom2::parseTnfsUrl("http://example.com/x.po", host, port, path),
              "another scheme is refused rather than half-parsed");
        check(!pom2::parseTnfsUrl("example.com", host, port, path),
              "a host with no file is refused");
        check(!pom2::parseTnfsUrl("example.com/", host, port, path),
              "a bare trailing slash names no file");
        check(!pom2::parseTnfsUrl("/local/path.po", host, port, path),
              "an absolute local path is not a TNFS URL");
        check(!pom2::parseTnfsUrl("h:0/x.po", host, port, path), "port 0");
        check(!pom2::parseTnfsUrl("h:99999/x.po", host, port, path), "port > 65535");
        check(!pom2::parseTnfsUrl("h:/x.po", host, port, path), "empty port");
        check(!pom2::parseTnfsUrl("h:12a4/x.po", host, port, path),
              "a non-numeric port is refused, not silently truncated");
        check(!pom2::parseTnfsUrl(":16384/x.po", host, port, path), "empty host");
        check(!pom2::parseTnfsUrl("", host, port, path), "empty string");
    }

    // ── Fetch a whole image, and then don't fetch it again ───────────────
    {
        TcpStub stub;
        if (!stub.start()) { std::printf("FAIL: cannot start fetch stub\n"); return 1; }

        const auto cache = pom2test::tempDir() / "pom2_tnfs_fetch_cache";
        std::error_code ec;
        fs::remove_all(cache, ec);

        const std::string url = "tnfs://127.0.0.1:" + std::to_string(stub.port) +
                                "/" + kFileName;
        const auto got = pom2::tnfsFetchImage(url, cache.string());
        if (!got.ok) std::printf("      fetch error: %s\n", got.error.c_str());
        check(got.ok, "fetch succeeds");
        check(!got.fromCache, "the first fetch is not a cache hit");
        check(got.bytes == expect.size(), "the whole file arrives");

        // The extension has to survive into the cache name: everything
        // downstream picks the drive from it (classifyDiskForSlot).
        check(got.localPath.size() > 3 &&
              got.localPath.compare(got.localPath.size() - 3, 3, ".PO") == 0,
              "the cache file keeps the image's extension");

        std::ifstream in(got.localPath, std::ios::binary);
        const std::vector<std::uint8_t> onDisk(
            (std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        check(onDisk == expect, "the cached bytes are the served bytes");
        in.close();

        // Second call: same size, so the server is not asked again.
        const auto again = pom2::tnfsFetchImage(url, cache.string());
        check(again.ok && again.fromCache, "the second fetch comes from the cache");
        check(again.localPath == got.localPath, "and names the same file");

        stub.shutdownStub();
        if (got.ok) {
            pom2::TnfsFetchLimits limits;
            limits.maxBytes = static_cast<std::uint32_t>(expect.size() - 1);
            const auto capped = pom2::tnfsFetchImage(url, cache.string(), limits);
            check(!capped.ok && capped.error.find("ceiling") != std::string::npos,
                  "a cache hit obeys the caller's image-size ceiling");
            limits.maxBytes = static_cast<std::uint32_t>(expect.size());
            const auto exact = pom2::tnfsFetchImage(url, cache.string(), limits);
            check(exact.ok && exact.fromCache && exact.bytes == expect.size(),
                  "an offline cache hit exactly at the ceiling still succeeds");

            // A sparse file exercises the size check without writing its
            // payload. Check above UINT32_MAX before narrowing the result.
            fs::resize_file(got.localPath, (1ull << 32) + expect.size());
            const auto oversized = pom2::tnfsFetchImage(url, cache.string());
            check(!oversized.ok && oversized.error.find("ceiling") != std::string::npos,
                  "an oversized cached image is refused before its size can wrap");
        }
        fs::remove_all(cache, ec);
    }

    {
        const auto cache = pom2test::tempDir() / "pom2_tnfs_legacy_save";
        fs::create_directories(cache);
        const auto old = cache / "6d54ac8496fa691a_127.0.0.1_1_SAVE.PO";
        const std::string url = "tnfs://127.0.0.1:1/SAVE.PO";
        std::ofstream(old, std::ios::binary) << "original";
        check(pom2::markTnfsCachePristine(old.string()), "stamp pre-migration download");
        std::ofstream(old, std::ios::binary) << "my saved game";
        const auto blocked = pom2::tnfsFetchImage(url, cache.string());
        check(!blocked.ok && blocked.error.find(old.filename().string()) != std::string::npos,
              "old key requires an explicit local recovery");
        pom2::TnfsFetchLimits recovery;
        recovery.openLegacySave = true;
        const auto got = pom2::tnfsFetchImage(url, cache.string(), recovery);
        check(got.ok && got.fromCache && fs::path(got.localPath) == old, "recover old save offline");
        std::ifstream in(old, std::ios::binary);
        std::string contents((std::istreambuf_iterator<char>(in)), {});
        in.close();
        check(contents == "my saved game" && pom2::pruneTnfsCache(cache.string(), 1) == 0 &&
              fs::exists(old), "modified legacy save survives recovery and pruning");
        // A confirmed recovery can still select the old copy when both exist.
        const auto modern = cache / "14c5dafaffe3fb99a8d5357c9f6388fdb4a48364cdbe24cf12822a51752afd3b_127.0.0.1_1_SAVE.PO";
        std::ofstream(modern, std::ios::binary) << "fresh copy";
        const auto normal = pom2::tnfsFetchImage(url, cache.string());
        check(normal.ok && normal.fromCache && fs::path(normal.localPath) == modern,
              "normal offline lookup uses the SHA-256 identity");
        check(pom2::tnfsFetchImage(url, cache.string(), recovery).localPath == got.localPath,
              "both generations remain independently accessible");
        std::error_code ec;
        fs::remove_all(cache, ec);
    }

    // ── Two URLs that FOLD to one filename must not share a cache file ──
    // The key hashed only above 120 characters; below that the folding
    // ('/' → '_') made `SUB/GAME.PO` and `SUB_GAME.PO` the same name, and the
    // cache check is existence-only and opens no socket — so the second URL
    // was silently served the FIRST one's bytes, offline and repeatably.
    // (Bug hunt 2026-09-06 #H5.)
    {
        TcpStub stub;
        if (!stub.start()) { std::printf("FAIL: cannot start fetch stub\n"); return 1; }
        const auto cache = pom2test::tempDir() / "pom2_tnfs_collide_cache";
        std::error_code ec;
        fs::remove_all(cache, ec);
        const std::string base = "tnfs://127.0.0.1:" + std::to_string(stub.port);

        const auto a = pom2::tnfsFetchImage(base + "/SUB/GAME.PO", cache.string());
        if (!a.ok) std::printf("      a error: %s\n", a.error.c_str());
        check(a.ok && !a.fromCache, "the first colliding path fetches");

        // The stub serves ONE connection, so this second call cannot reach a
        // server — which is the point. Before the fix it did not need to: the
        // folded key was already on disk, the existence-only check hit it, and
        // the caller was handed the OTHER URL's bytes with no socket opened
        // at all. What must not happen is a cache HIT.
        const auto b = pom2::tnfsFetchImage(base + "/SUB_GAME.PO", cache.string());
        check(!b.fromCache,
              "a different URL must not be served from this one's cache file");
        check(b.localPath != a.localPath,
              "two distinct URLs keep two distinct cache files");

        stub.shutdownStub();
        fs::remove_all(cache, ec);
    }

    // ── The cache is BOUNDED, and evicts least-recently-used first ─────
    // The key is a hash of host+port+path, so a server that renames or
    // re-publishes an image orphans the old file forever — nothing collected
    // them and there was no ceiling, which makes a cache a slow leak into the
    // user's home directory. (Bug hunt 3 R12.)
    {
        const auto cache = pom2test::tempDir() / "pom2_tnfs_prune_cache";
        std::error_code ec;
        fs::remove_all(cache, ec);
        fs::create_directories(cache, ec);

        auto put = [&](const char* name, std::size_t bytes, int hoursOld) {
            const auto p = cache / name;
            std::ofstream f(p, std::ios::binary | std::ios::trunc);
            const std::vector<char> body(bytes, 'x');
            f.write(body.data(), static_cast<std::streamsize>(body.size()));
            f.close();
            std::error_code tec;
            fs::last_write_time(p, fs::file_time_type::clock::now() -
                                       std::chrono::hours(hoursOld), tec);
            check(pom2::markTnfsCachePristine(p.string()), "stamp a download");
            return p;
        };
        const auto oldest = put("aaa_old.po",    4096, 72);
        const auto middle = put("bbb_middle.po", 4096, 48);
        const auto newest = put("ccc_new.po",    4096,  1);

        // Budget for two of the three: the OLDEST goes, and only it.
        const std::uint64_t freed =
            pom2::pruneTnfsCache(cache.string(), 3 * 4096 - 1);
        check(freed == 4096, "the prune frees exactly the oldest file");
        check(!fs::exists(oldest), "the least-recently-used file is evicted");
        check(fs::exists(middle) && fs::exists(newest),
              "the prune stops as soon as it is inside the budget");

        // Under budget → nothing happens at all.
        check(pom2::pruneTnfsCache(cache.string(), 1024 * 1024) == 0,
              "a cache inside its budget is left alone");

        // `keep` is never evicted, even when it is the only thing left over
        // budget — it is the image the caller is about to mount.
        const std::uint64_t freed2 =
            pom2::pruneTnfsCache(cache.string(), 1, newest.string());
        check(!fs::exists(middle), "the prune keeps going while over budget");
        check(fs::exists(newest), "the file just fetched is never evicted");
        check(freed2 == 4096, "and only the evictable file was counted");

        // An image the guest saved into is the user's disk, not a download
        // (bug hunt 2026-10-23): the autosave writes into the cached file.
        const auto saved = put("ddd_saved.po", 4096, 96);
        {
            std::fstream f(saved, std::ios::binary | std::ios::in | std::ios::out);
            f.seekp(100); f.put('S');
        }
        std::error_code tec;
        fs::last_write_time(saved, fs::file_time_type::clock::now() -
                                   std::chrono::hours(96), tec);
        check(pom2::pruneTnfsCache(cache.string(), 1, newest.string()) == 0,
              "a written-to image is never evicted");
        check(fs::exists(saved), "and the guest's saves are still there");

        // An image a drive holds is never evicted either, even unwritten and
        // still "pristine" (bug hunt 2026-12-17): the prune pulled the file
        // out from under the mount.
        const auto held = put("eee_held.po", 4096, 120);
        {
            pom2::MountedMediaFileHold hold;
            hold.hold(held.string());
            check(pom2::pruneTnfsCache(cache.string(), 1, newest.string()) == 0,
                  "a mounted image is never evicted");
            check(fs::exists(held), "and its file is still there");
        }
        check(pom2::pruneTnfsCache(cache.string(), 1, newest.string()) == 4096,
              "once ejected it is an ordinary download again");
        check(!fs::exists(held), "and the prune may drop it");

        fs::remove_all(cache, ec);
    }

    // A path that is not there must fail the fetch, not produce an empty disk.
    {
        TcpStub stub;
        if (!stub.start()) { std::printf("FAIL: cannot start fetch stub\n"); return 1; }
        const auto cache = pom2test::tempDir() / "pom2_tnfs_fetch_cache2";
        std::error_code ec;
        fs::remove_all(cache, ec);
        const auto got = pom2::tnfsFetchImage(
            "tnfs://127.0.0.1:" + std::to_string(stub.port) + "/NOPE.PO",
            cache.string());
        check(!got.ok, "a missing file fails the fetch");
        check(got.localPath.empty(), "and leaves no half-made image behind");
        stub.shutdownStub();
        fs::remove_all(cache, ec);
    }

    // ── The DEADLINE bounds the CONNECT phase, not just the transfer ────
    // Hunt #4 item #2. `giveUp` was consulted for the first time only after
    // mount + stat, and both of those live entirely inside TnfsClient: a TCP
    // connect, then a UDP ladder of retries × per-request timeout. Against a
    // server that accepts and then says nothing, that is 5 s + 5 × 5 s = ~30 s
    // of wall clock that no deadline and no Ctrl+C could shorten — with the
    // window already up, because this fetch IS what the main thread is doing.
    //
    // The stub below is exactly that server: TCP accepts and never answers,
    // and a UDP socket sits on the same port so the fallback pass gets silence
    // rather than an ICMP refusal. A 2 s deadline must be honoured.
    {
        struct SilentStub {
            int listenFd = -1, udpFd = -1;
            uint16_t port = 0;
            std::thread th;
            std::atomic<bool> stop{false};
            void closeBoth()
            {
                if (listenFd >= 0) ::close(listenFd);
                if (udpFd >= 0)    ::close(udpFd);
                listenFd = udpFd = -1;
            }
            /// The UDP port of a free TCP one may be taken: another pair then.
            bool start()
            {
                for (int attempt = 0; attempt < 50; ++attempt) {
                    if (bindPair()) break;
                    closeBoth();
                }
                if (udpFd < 0) return false;
                th = std::thread([this] {
                    while (!stop.load()) {
                        const int c = ::accept(listenFd, nullptr, nullptr);
                        if (c < 0) return;
                        // Accepted and then ignored: exactly the half-dead
                        // server the deadline exists for.
                        while (!stop.load())
                            std::this_thread::sleep_for(std::chrono::milliseconds(20));
                        ::close(c);
                    }
                });
                return true;
            }
            bool bindPair()
            {
                listenFd = ::socket(AF_INET, SOCK_STREAM, 0);
                if (listenFd < 0) return false;
                int one = 1;
                ::setsockopt(listenFd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
                sockaddr_in a{};
                a.sin_family = AF_INET;
                a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                a.sin_port = 0;
                if (::bind(listenFd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0)
                    return false;
                socklen_t al = sizeof a;
                if (::getsockname(listenFd, reinterpret_cast<sockaddr*>(&a), &al) != 0)
                    return false;
                port = ntohs(a.sin_port);
                if (::listen(listenFd, 4) != 0) return false;
                // Same port on UDP: a bound-but-mute socket, so the UDP pass
                // times out instead of being refused.
                udpFd = ::socket(AF_INET, SOCK_DGRAM, 0);
                if (udpFd < 0) return false;
                ::setsockopt(udpFd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
                return ::bind(udpFd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0;
            }
            void shutdownStub()
            {
                stop.store(true);
                if (listenFd >= 0) { ::shutdown(listenFd, SHUT_RDWR); ::close(listenFd); }
                if (udpFd >= 0)    { ::close(udpFd); }
                if (th.joinable()) th.join();
            }
        };
        SilentStub stub;
        if (!stub.start()) { std::printf("FAIL: cannot start silent stub\n"); return 1; }
        const auto cache = pom2test::tempDir() / "pom2_tnfs_deadline_cache";
        std::error_code ec;
        fs::remove_all(cache, ec);

        pom2::TnfsFetchLimits limits;
        limits.deadlineSeconds = 2;
        const auto t0 = std::chrono::steady_clock::now();
        const auto got = pom2::tnfsFetchImage(
            "tnfs://127.0.0.1:" + std::to_string(stub.port) + "/SILENT.PO",
            cache.string(), limits);
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();
        std::printf("      silent-server fetch returned in %lld ms: %s\n",
                    static_cast<long long>(elapsedMs), got.error.c_str());
        check(!got.ok, "a silent server fails the fetch");
        // Unbounded, the connect ladder took ~30 s: the scaled bound stays under.
        check(elapsedMs < std::min<long long>(5000 * pom2test::timeScale(), 20000),
              "and the whole-fetch deadline bounds the CONNECT phase too");

        stub.shutdownStub();
        fs::remove_all(cache, ec);
    }

    // ── The deadline is honoured INSIDE a 64 KiB chunk ──────────────────
    // A server that answers every READ, each just inside the per-request
    // timeout, used to hold the fetch until the chunk ended: `giveUp` ran
    // only between chunks (bug hunt 2026-10-23). 125 READs x 120 ms is 15 s
    // inside one chunk; an 8 s deadline must still be honoured. The per-request
    // timeout that deadline yields is 1 s (8 s / 8): the margin over the
    // stub's 120 ms must absorb a loaded runner (80 ms against 375 ms did not).
    {
        TcpStub stub;
        stub.s.content = makeContent(65536);
        stub.s.readDelayMs.store(120);
        if (!stub.start()) { std::printf("FAIL: cannot start slow stub\n"); return 1; }
        const auto cache = pom2test::tempDir() / "pom2_tnfs_slow_cache";
        std::error_code ec;
        fs::remove_all(cache, ec);
        pom2::TnfsFetchLimits limits;
        limits.deadlineSeconds = 8;
        const auto t0 = std::chrono::steady_clock::now();
        const auto got = pom2::tnfsFetchImage(
            "tnfs://127.0.0.1:" + std::to_string(stub.port) + "/" + kFileName,
            cache.string(), limits);
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();
        std::printf("      slow-server fetch returned in %lld ms: %s\n",
                    static_cast<long long>(elapsedMs), got.error.c_str());
        check(!got.ok, "a fetch past its deadline fails");
        // The chunk is the whole file, so READs left unasked are the proof
        // that the fetch stopped inside it.
        constexpr int kAllReads = (65536 + pom2::TnfsClient::kMaxReadChunk - 1) /
                                  pom2::TnfsClient::kMaxReadChunk;
        check(stub.s.reads.load() > 0 && stub.s.reads.load() < kAllReads,
              "and the deadline is checked per request");
        check(got.error.find("gave up") != std::string::npos,
              "with the deadline's own message");
        stub.shutdownStub();
        fs::remove_all(cache, ec);
    }

    // ── The abort flag reaches inside the client ────────────────────────
    // Same stub shape: a flag already set before the call must be answered
    // during mount(), not only between transfer chunks.
    {
        std::atomic<bool> abort{true};
        pom2::TnfsFetchLimits limits;
        limits.deadlineSeconds = 30;
        limits.abort = &abort;
        const auto cache = pom2test::tempDir() / "pom2_tnfs_abort_cache";
        std::error_code ec;
        fs::remove_all(cache, ec);
        const auto t0 = std::chrono::steady_clock::now();
        // 127.0.0.1 on a port nothing listens on: the TCP pass is refused
        // instantly, and the UDP pass must be skipped because of the flag.
        const auto got = pom2::tnfsFetchImage(
            "tnfs://127.0.0.1:1/ABORT.PO", cache.string(), limits);
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();
        check(!got.ok, "an aborted fetch fails");
        check(elapsedMs < 3000 * pom2test::timeScale(), "and gives up promptly");
        fs::remove_all(cache, ec);
    }

    if (failures) {
        std::printf("tnfs_client: %d failure(s)\n", failures);
        return 2;
    }
    std::printf("tnfs_client OK\n");
    return 0;
}
