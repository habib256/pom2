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

// TnfsClient against a HOSTILE stub server, in-process.
//
// The sibling tnfs_client_test.cpp checks that the client works against a
// server that behaves. This one checks what happens when it does not — which
// is the case that actually matters, because TnfsClient's whole job is to
// talk to a public server on the internet (tnfs.fujinet.online and friends)
// that POM2 neither owns nor audits. Every loop and every buffer here is
// driven by bytes that server chose.
//
// Each case below was a live defect, found 2026-08-21 and reproduced against
// this stub before being fixed:
//
//   * READ declaring more bytes than were asked for. `memcpy(dst + done,
//     ..., got)` used to trust the server's count: a 525-byte answer to an
//     8-byte request wrote 517 attacker-chosen bytes past the caller's heap
//     block (confirmed under ASan).
//   * A UDP reply with the wrong sequence byte. The straggler drop did
//     `--attempt; continue;`, which `++attempt` undid — an endless loop that
//     re-sent on every pass: 446 000 requests in 6 s against a 0.6 s budget.
//   * A short STAT reply. The guard asked for 9 bytes to protect a field that
//     ends at byte 11, so a 9-byte reply read past the vector and returned a
//     size built from adjacent heap.
//   * A directory that never ends, and a directory listing cut short by the
//     transport being reported as complete.
//   * A reply answering a different command than the one sent, which over TCP
//     desynchronises the stream for good.

#include "TestTimeScale.h"
#include "TnfsClient.h"

#include <atomic>
#include <chrono>
#include <cstdio>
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

int failures = 0;
void check(bool cond, const char* what)
{
    if (cond) std::printf("[ OK ] %s\n", what);
    else    { std::printf("FAIL: %s\n", what); ++failures; }
}

constexpr uint16_t kSession = 0xBEEF;
constexpr uint8_t  kHnd     = 0x07;

/// What flavour of lie this run tells.
enum class Evil {
    OversizedRead,     ///< answers every READ with the maximum payload
    ShortStat,         ///< STAT reply two bytes shorter than the size field
    EndlessDir,        ///< READDIR never says "end of directory"
    DirCutShort,       ///< closes the connection mid-listing
    WrongCommand,      ///< answers with a command byte we never sent
    WrongSequence,     ///< answers with a sequence byte we never sent
    DirError,          ///< an I/O error after one valid directory entry
    DirEmptyReply,     ///< a READDIR response with no status byte (UDP)
    DirMissingNul,     ///< a successful READDIR name without its terminator (UDP)
    BusyOnce,          ///< the first READ answers EAGAIN (0x07 + back-off), then data
    BusyMount,         ///< MOUNT asks for more than the local wait budget
    BusyLong,          ///< READ asks for more than the local wait budget
    BusyForever,       ///< every READ answers EAGAIN
    SplitLseek,        ///< a 1.2 server whose LSEEK position trails its status (TCP)
};

std::vector<uint8_t> reply(const uint8_t* req, const std::vector<uint8_t>& payload,
                           bool wrongCommand = false, bool wrongSequence = false)
{
    std::vector<uint8_t> r;
    r.push_back(static_cast<uint8_t>(kSession & 0xFF));
    r.push_back(static_cast<uint8_t>(kSession >> 8));
    r.push_back(wrongSequence ? static_cast<uint8_t>(req[2] ^ 0x5A) : req[2]);
    r.push_back(wrongCommand  ? static_cast<uint8_t>(0xFE)          : req[3]);
    r.insert(r.end(), payload.begin(), payload.end());
    return r;
}

struct Hostile {
    Evil              evil;
    std::atomic<bool> stop{false};
    std::atomic<int>  requests{0};
    std::atomic<int>  readDirs{0};
    std::atomic<int>  reads{0};

    /// Returns the payload, or empty to send nothing.
    std::vector<uint8_t> handle(const uint8_t* req, std::size_t n)
    {
        requests.fetch_add(1);
        const uint8_t cmd = req[3];
        (void)n;
        const bool busy = evil == Evil::BusyOnce || evil == Evil::BusyLong || evil == Evil::BusyForever;
        switch (cmd) {
        case pom2::kTnfsMount:
            if (evil == Evil::BusyMount) return {pom2::kTnfsEagain, 0x89, 0x13};
            // The busy servers announce a minimum retry time of 300 ms.
            if (busy) return {0x00, 0x00, 0x01, 0x2C, 0x01};
            if (evil == Evil::SplitLseek) return {0x00, 0x02, 0x01, 0x00, 0x00};  // 1.2
            return {0x00, 0x00, 0x01, 0x00, 0x00};
        case pom2::kTnfsUnmount: return {0x00};
        case pom2::kTnfsOpen:    return {0x00, kHnd};
        case pom2::kTnfsClose:   return {0x00};
        case pom2::kTnfsLseek:
            // Past 1.0 the reply carries the new position, u32 LE ([B]
            // tnfs-protocol.md § LSEEK @ 5a82b42): echo the requested one.
            if (evil == Evil::SplitLseek && n >= 10) return {0x00, req[6], req[7], req[8], req[9]};
            return {0x00};
        case pom2::kTnfsOpenDir: return {0x00, 0x03};
        case pom2::kTnfsCloseDir:return {0x00};

        case pom2::kTnfsReadDir: {
            const int index = readDirs.fetch_add(1);
            if (evil == Evil::DirError && index > 0) return {0x03};
            if (evil == Evil::DirEmptyReply) return {};
            if (evil == Evil::DirMissingNul) return {0x00, 'B', 'A', 'D'};
            // A name, every time, for ever.
            // Spelled out: GCC 15's -Warray-bounds misreads an insert of a
            // string literal's range here (ubuntu-26.04 runner, 2026-11-15).
            return {0x00, 'A', 'A', 'A', 'A', 'A', 'A', 'A', 0x00};
        }

        case pom2::kTnfsStat: {
            // status + mode(2) + uid(2) + gid(2) = 7 bytes, then only TWO of
            // the four size bytes: exactly the length the old guard let past.
            return {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF};
        }

        case pom2::kTnfsRead: {
            if (evil == Evil::SplitLseek) {
                const std::size_t want = n >= 7 ? (req[5] | (req[6] << 8)) : 0;
                std::vector<uint8_t> p{0x00, static_cast<uint8_t>(want & 0xFF),
                                       static_cast<uint8_t>(want >> 8)};
                p.insert(p.end(), want, 0x42);
                return p;
            }
            if (busy) {
                const int index = reads.fetch_add(1);
                if (evil == Evil::BusyLong) return {pom2::kTnfsEagain, 0x89, 0x13}; // 5001 ms
                if (evil == Evil::BusyForever || index == 0)
                    return {pom2::kTnfsEagain, 0x32, 0x00};     // back off 50 ms
                const std::size_t want = n >= 7 ? (req[5] | (req[6] << 8)) : 0;
                std::vector<uint8_t> p{0x00, static_cast<uint8_t>(want & 0xFF),
                                       static_cast<uint8_t>(want >> 8)};
                p.insert(p.end(), want, 0x42);
                return p;
            }
            // The lie: the maximum a reply can carry, whatever was requested.
            const std::size_t got = pom2::TnfsClient::kMaxReadChunk;
            std::vector<uint8_t> p{0x00};
            p.push_back(static_cast<uint8_t>(got & 0xFF));
            p.push_back(static_cast<uint8_t>(got >> 8));
            p.insert(p.end(), got, 0x41);      // 'A' — visible in a canary
            return p;
        }
        default: return {0x05};
        }
    }
};

struct TcpStub {
    Hostile           s;
    int               listenFd = -1;
    /// The ACCEPTED socket, published so the shutdown can wake the thread:
    /// it parks in recv() there, and closing the LISTENING socket does not
    /// disturb that at all — join() would wait for ever.
    std::atomic<int>  clientFd{-1};
    uint16_t          port     = 0;
    std::thread       th;

    explicit TcpStub(Evil e) { s.evil = e; }

    bool start()
    {
        listenFd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listenFd < 0) return false;
        int one = 1;
        ::setsockopt(listenFd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::bind(listenFd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) return false;
        socklen_t al = sizeof a;
        if (::getsockname(listenFd, reinterpret_cast<sockaddr*>(&a), &al) != 0) return false;
        port = ntohs(a.sin_port);
        if (::listen(listenFd, 2) != 0) return false;

        th = std::thread([this] {
            const int c = ::accept(listenFd, nullptr, nullptr);
            if (c < 0) return;
            clientFd.store(c);
            uint8_t buf[2048];
            while (!s.stop.load()) {
                const ssize_t r = ::recv(c, buf, sizeof buf, 0);
                if (r <= 4) break;
                // Hang up mid-listing: the transport dies, not the directory.
                if (s.evil == Evil::DirCutShort && buf[3] == pom2::kTnfsReadDir &&
                    s.readDirs.load() >= 1) {
                    break;
                }
                const auto payload = s.handle(buf, static_cast<std::size_t>(r));
                if (payload.empty()) continue;
                // MOUNT must succeed even in the WrongCommand run, or nothing
                // downstream is reachable to test.
                const bool lie = (s.evil == Evil::WrongCommand &&
                                  buf[3] != pom2::kTnfsMount);
                const bool wrongSeq = (s.evil == Evil::WrongSequence &&
                                       buf[3] != pom2::kTnfsMount);
                const auto pkt = reply(buf, payload, lie, wrongSeq);
                const bool split =
                    (s.evil == Evil::BusyLong && buf[3] == pom2::kTnfsRead) ||
                    (s.evil == Evil::SplitLseek && buf[3] == pom2::kTnfsLseek);
                if (split) {
                    const size_t prefix = pom2::TnfsClient::kHeaderSize + 1;
                    ::send(c, pkt.data(), prefix, 0);
                    std::this_thread::sleep_for(std::chrono::milliseconds(
                        s.evil == Evil::SplitLseek ? 80 : 30));
                    ::send(c, pkt.data() + prefix, pkt.size() - prefix, 0);
                } else {
                    ::send(c, pkt.data(), pkt.size(), 0);
                }
            }
            clientFd.store(-1);
            ::close(c);
        });
        return true;
    }

    void shutdownStub()
    {
        s.stop.store(true);
        const int c = clientFd.exchange(-1);
        if (c >= 0) ::shutdown(c, SHUT_RDWR);   // wakes the parked recv()
        if (listenFd >= 0) { ::shutdown(listenFd, SHUT_RDWR); ::close(listenFd); listenFd = -1; }
        if (th.joinable()) th.join();
    }
};

/// UDP-only, so the client falls back to it: nothing listens on TCP.
struct UdpStub {
    Hostile     s;
    int         fd   = -1;
    uint16_t    port = 0;
    std::thread th;

    explicit UdpStub(Evil e) { s.evil = e; }

    bool start()
    {
        fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) return false;
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) return false;
        socklen_t al = sizeof a;
        if (::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &al) != 0) return false;
        port = ntohs(a.sin_port);

        th = std::thread([this] {
            uint8_t buf[2048];
            while (!s.stop.load()) {
                sockaddr_in from{};
                socklen_t fl = sizeof from;
                const ssize_t r = ::recvfrom(fd, buf, sizeof buf, 0,
                                             reinterpret_cast<sockaddr*>(&from), &fl);
                if (r <= 4) break;
                const auto payload = s.handle(buf, static_cast<std::size_t>(r));
                if (payload.empty() && s.evil != Evil::DirEmptyReply) continue;
                // MOUNT answers straight, so the session is established; from
                // then on every sequence byte is wrong.
                const bool wrongSeq = (s.evil == Evil::WrongSequence &&
                                       buf[3] != pom2::kTnfsMount);
                const auto pkt = reply(buf, payload, false, wrongSeq);
                ::sendto(fd, pkt.data(), pkt.size(), 0,
                         reinterpret_cast<sockaddr*>(&from), fl);
            }
        });
        return true;
    }

    void shutdownStub()
    {
        s.stop.store(true);
        if (fd >= 0) { ::shutdown(fd, SHUT_RDWR); ::close(fd); fd = -1; }
        if (th.joinable()) th.join();
    }
};

}  // namespace

int main()
{
    for (const Evil evil : {Evil::DirError, Evil::WrongSequence}) {
        TcpStub stub(evil);
        if (!stub.start()) return 1;
        // Nothing here waits for a timeout: the default (5 s) stands, so a
        // loaded host's late reply is not one.
        pom2::TnfsClient c;
        std::string err;
        check(c.mount("127.0.0.1", stub.port, "/", err), "mounts TCP regression stub");
        if (evil == Evil::WrongSequence) {
            check(c.openFile("/GAME.PO", err) < 0,
                  "rejects a TCP OPEN reply with the wrong sequence");
            check(!err.empty(), "reports the sequence failure reason");
            c.unmount();
            stub.shutdownStub();
            continue;
        }
        std::vector<pom2::TnfsClient::DirEntry> out;
        check(!c.listDir("/", out, err), "READDIR I/O error fails the listing");
        check(!err.empty(), "reports the listing failure reason");
        check(out.size() == 1, "I/O error occurs after one valid entry");
        c.unmount();
        stub.shutdownStub();
    }
    for (const Evil evil : {Evil::DirEmptyReply, Evil::DirMissingNul}) {
        UdpStub stub(evil);
        if (!stub.start()) return 1;
        // The malformed reply is waited out, every retry of it: a second each.
        pom2::TnfsClient c;
        c.setTimeoutMs(1000);
        c.setMaxRetries(30);
        std::string err;
        check(c.mount("127.0.0.1", stub.port, "/", err), "mounts UDP regression stub");
        c.setMaxRetries(5);
        std::vector<pom2::TnfsClient::DirEntry> out;
        check(!c.listDir("/", out, err), "malformed READDIR fails the listing");
        check(out.empty(), "malformed directory names are not returned");
        check(!err.empty(), "reports the malformed reply reason");
        c.unmount();
        stub.shutdownStub();
    }
    // ── A READ may not deliver more than was asked for ────────────────────
    {
        TcpStub stub(Evil::OversizedRead);
        if (!stub.start()) { std::printf("FAIL: stub\n"); return 1; }

        pom2::TnfsClient c;
        std::string err;
        check(c.mount("127.0.0.1", stub.port, "/", err), "mounts the hostile server");

        const int h = c.openFile("/GAME.PO", err);
        check(h >= 0, "opens a file on it");

        // 8 bytes wanted, inside a block whose tail is a canary. The server
        // will answer 525.
        std::vector<uint8_t> buf(64, 0xCD);
        const bool ok = c.readAt(h, 0, buf.data(), 8, err);
        check(!ok, "refuses a READ declaring more bytes than were requested");

        bool canaryIntact = true;
        for (std::size_t i = 8; i < buf.size(); ++i)
            if (buf[i] != 0xCD) { canaryIntact = false; break; }
        check(canaryIntact, "and writes nothing past the caller's buffer");
        c.closeFile(h);
        stub.shutdownStub();
    }

    // ── A STAT reply too short to hold a size is refused ──────────────────
    {
        TcpStub stub(Evil::ShortStat);
        if (!stub.start()) { std::printf("FAIL: stub\n"); return 1; }

        pom2::TnfsClient c;
        std::string err;
        check(c.mount("127.0.0.1", stub.port, "/", err), "mounts");
        uint32_t size = 0xDEADBEEF;
        check(!c.fileSize("/GAME.PO", size, err),
              "refuses a STAT reply too short to hold the size field");
        stub.shutdownStub();
    }

    // ── A directory that never ends must still end ────────────────────────
    {
        TcpStub stub(Evil::EndlessDir);
        if (!stub.start()) { std::printf("FAIL: stub\n"); return 1; }

        pom2::TnfsClient c;
        std::string err;
        check(c.mount("127.0.0.1", stub.port, "/", err), "mounts");

        std::vector<pom2::TnfsClient::DirEntry> out;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = c.listDir("/", out, err);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0).count();

        check(!ok, "reports an endless directory as a failure, not a listing");
        check(out.size() <= pom2::TnfsClient::kMaxDirEntries,
              "stops at the entry cap instead of growing without bound");
        check(ms < 20000 * pom2test::timeScale(), "and gets there in bounded time");
        stub.shutdownStub();
    }

    // ── A listing cut short by the transport is not a complete listing ────
    {
        TcpStub stub(Evil::DirCutShort);
        if (!stub.start()) { std::printf("FAIL: stub\n"); return 1; }

        pom2::TnfsClient c;
        std::string err;
        check(c.mount("127.0.0.1", stub.port, "/", err), "mounts");
        std::vector<pom2::TnfsClient::DirEntry> out;
        check(!c.listDir("/", out, err),
              "a connection dropped mid-listing fails instead of returning a short one");
        stub.shutdownStub();
    }

    // ── A reply must answer the command that was sent ─────────────────────
    {
        TcpStub stub(Evil::WrongCommand);
        if (!stub.start()) { std::printf("FAIL: stub\n"); return 1; }

        pom2::TnfsClient c;
        std::string err;
        check(c.mount("127.0.0.1", stub.port, "/", err), "mounts");
        std::vector<pom2::TnfsClient::DirEntry> out;
        check(!c.listDir("/", out, err),
              "rejects a reply answering a command that was never sent");
        stub.shutdownStub();
    }

    // ── Endless wrong-sequence replies must not become a packet storm ─────
    {
        UdpStub stub(Evil::WrongSequence);
        if (!stub.start()) { std::printf("FAIL: stub\n"); return 1; }

        pom2::TnfsClient c;
        // The socket keeps the timeout it was opened with, so the mount gets
        // its patience from retries, brought down once it is done.
        c.setTimeoutMs(1000);
        c.setMaxRetries(30);
        std::string err;
        check(c.mount("127.0.0.1", stub.port, "/", err), "mounts over UDP");
        c.setMaxRetries(2);

        const int before = stub.s.requests.load();
        const auto t0 = std::chrono::steady_clock::now();
        std::vector<pom2::TnfsClient::DirEntry> out;
        const bool ok = c.listDir("/", out, err);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0).count();
        const int sent = stub.s.requests.load() - before;

        check(!ok, "gives up when every reply carries the wrong sequence");
        check(ms < 15000 * pom2test::timeScale(), "within its retry budget rather than for ever");
        // The old code re-sent on every straggler: 446 000 requests in 6 s.
        std::printf("       (%d requests in %lld ms)\n", sent, (long long)ms);
        check(sent < 200, "sends a bounded number of requests, not a storm");
        stub.shutdownStub();
    }

    // ── EAGAIN is a back-off, not a failure ([B] tnfs-protocol.md @ 5a82b42) ──
    {
        TcpStub stub(Evil::BusyOnce);
        if (!stub.start()) { std::printf("FAIL: stub\n"); return 1; }
        pom2::TnfsClient c;
        std::string err;
        check(c.mount("127.0.0.1", stub.port, "/", err), "mounts a busy server");
        check(c.minRetryMs() == 300, "keeps the MOUNT reply's minimum retry time");
        const int h = c.openFile("/GAME.PO", err);
        std::vector<uint8_t> buf(16, 0);
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = c.readAt(h, 0, buf.data(), 16, err);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0).count();
        check(ok && buf[0] == 0x42 && buf[15] == 0x42,
              "a READ answered EAGAIN once is retried and succeeds");
        check(ms >= 250, "after waiting out at least the minimum retry time");
        check(stub.s.reads.load() == 2, "with exactly one retry");
        stub.shutdownStub();
    }
    {
        TcpStub stub(Evil::BusyMount);
        if (!stub.start()) return 1;
        pom2::TnfsClient c;
        std::string err;
        check(!c.mount("127.0.0.1", stub.port, "/", err), "busy MOUNT stops");
        check(err == "MOUNT refused: try again", "reports busy without UDP fallback");
        stub.shutdownStub();
    }
    {
        TcpStub stub(Evil::BusyLong);
        if (!stub.start()) return 1;
        pom2::TnfsClient c;
        std::string err;
        check(c.mount("127.0.0.1", stub.port, "/", err), "mounts back-off test server");
        const int h = c.openFile("/GAME.PO", err);
        uint8_t byte = 0;
        check(!c.readAt(h, 0, &byte, 1, err), "reports busy beyond the wait budget");
        check(err.find("try again") != std::string::npos, "preserves the server status");
        check(stub.s.reads.load() == 1, "never retries before the advertised interval");
        stub.shutdownStub();
    }
    {
        TcpStub stub(Evil::BusyForever);
        if (!stub.start()) { std::printf("FAIL: stub\n"); return 1; }
        pom2::TnfsClient c;
        std::string err;
        check(c.mount("127.0.0.1", stub.port, "/", err), "mounts a server busy for ever");
        const int h = c.openFile("/GAME.PO", err);
        std::vector<uint8_t> buf(16, 0);
        const auto t0 = std::chrono::steady_clock::now();
        check(!c.readAt(h, 0, buf.data(), 16, err), "an endless EAGAIN fails the READ");
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0).count();
        check(stub.s.reads.load() == 1 + pom2::TnfsClient::kMaxEagainRetries,
              "after a bounded number of retries");
        check(ms < 10000 * pom2test::timeScale(), "in bounded time");
        std::atomic<bool> abort{true};
        c.setAbortFlag(&abort);
        const auto t1 = std::chrono::steady_clock::now();
        check(!c.readAt(h, 0, buf.data(), 16, err), "a cancelled READ stops");
        check(std::chrono::steady_clock::now() - t1 < std::chrono::seconds(2),
              "without waiting out the back-off ladder");
        stub.shutdownStub();
    }

    // ── An LSEEK position split from its status is still LSEEK's ──────────
    // Bug hunt 2026-12-22: the 4 bytes arrived after the READ's pre-send
    // drain and were parsed as the READ reply's header.
    {
        TcpStub stub(Evil::SplitLseek);
        if (!stub.start()) { std::printf("FAIL: stub\n"); return 1; }
        pom2::TnfsClient c;
        std::string err;
        check(c.mount("127.0.0.1", stub.port, "/", err), "mounts a version 1.2 server");
        const int h = c.openFile("/GAME.PO", err);
        std::vector<uint8_t> buf(16, 0);
        bool ok = c.readAt(h, 0, buf.data(), 16, err);
        ok = ok && c.readAt(h, 600, buf.data(), 16, err);
        check(ok && buf[0] == 0x42 && buf[15] == 0x42,
              "a READ after a split LSEEK reply reads its own reply");
        if (!ok) std::printf("       (%s)\n", err.c_str());
        stub.shutdownStub();
    }

    if (failures) { std::printf("tnfs_client_hostile: %d failure(s)\n", failures); return 2; }
    std::printf("tnfs_client_hostile OK\n");
    return 0;
}
