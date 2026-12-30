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

// POM2's built-in `N:` against a stub HTTP server, in-process.
//
// No network dependency: the stub binds 127.0.0.1 on an ephemeral port, so
// this runs in CI. What it pins is what actually cost debugging time when the
// device was written against a real guest:
//
//   * The devicespec is NOT the whole control list. The guest sends
//     aux1 (open mode), aux2 (translation), THEN the spec — measured off the
//     wire from the FujiNet Contiki browser as
//     `04 00 4E 3A 68 74 74 70 ...`. Taking the list verbatim put two binary
//     bytes in front of the URL and every single open failed with an empty
//     host. That offset is the card's job, so what this file pins is the
//     parsing either side of it: "N:" prefix, scheme, host, port, path.
//   * Only the BODY reaches the guest. Guest-side browsers parse HTML, not
//     response headers.
//   * STATUS says "connected" while bytes remain and drops when they run
//     out — guest read loops end on that flag, so getting it wrong either
//     truncates the page or spins forever.
//   * The byte count is capped at 512, because guest code sizes its buffer
//     from it.
//   * THE FETCH IS NOT ON THE CALLER'S THREAD. `open()` starts it and
//     returns; the guest learns the verdict by polling STATUS, which is how
//     it drives `N:` anyway. `open()` is reached from a SmartPort call with
//     the emulator's state mutex held, so doing DNS + connect + a whole HTTP
//     body there froze the machine and the window together for up to 12 s.
//     Tests that want the verdict use `openAndSettle` below.

#include "FujiNetNetDevice.h"
#include "FujiNetNetwork.h"   // the kNetErr* bytes are contract, not detail
#include "Logger.h"           // the refusal loop counts log lines
#include "SocketUtil.h"
#include "TestTimeScale.h"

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

int failures = 0;
void check(bool cond, const char* what)
{
    if (cond) std::printf("[ OK ] %s\n", what);
    else    { std::printf("FAIL: %s\n", what); ++failures; }
}

/// Serves one canned response, then closes — which is what HTTP/1.0 with
/// `Connection: close` asks for and what the device relies on to find EOF.
struct HttpStub {
    std::string  body;
    /// Answer with headers and HALF the body, then hold the connection open
    /// and say nothing more — a server that stalls mid-page, which is the
    /// case a per-recv timeout cannot bound.
    bool         stall = false;
    /// Send `body` VERBATIM, with no canned status line or headers. For the
    /// cases that are about what the device does with bytes it did not
    /// expect: a reply with no CRLFCRLF, and one over the size cap.
    bool         raw = false;
    /// After `body`, keep the connection open.
    bool         hold = false;
    int          serve = 1;            ///< connections to answer, then stop
    std::atomic<int> served{0};
    int          listenFd = -1;
    uint16_t     port     = 0;
    std::thread  th;
    std::string  seenRequest;
    std::atomic<bool> done{false};
    std::atomic<bool> stopping{false};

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

        // `lfd` by value, not the member: stop() writes `listenFd = -1`
        // BEFORE joining (it has to — closing the listening socket is what
        // unblocks this accept()), so reading the member here is a plain
        // data race on an int, which the nightly TSan leg reported. The
        // thread gets its own copy; stop()'s close() still wakes it.
        const int lfd = listenFd;
        th = std::thread([this, lfd] {
            while (served.load() < serve) {
            const int c = ::accept(lfd, nullptr, nullptr);
            if (c < 0) return;
            ++served;
            pom2::disableSigpipe(c);
            char buf[2048];
            const ssize_t r = ::recv(c, buf, sizeof buf - 1, 0);
            if (r > 0) { buf[r] = '\0'; seenRequest = buf; }
            std::string resp;
            if (!raw) {
                resp = "HTTP/1.0 200 OK\r\n"
                       "Content-Type: text/html\r\n"
                       "Server: stub\r\n\r\n";
            }
            resp += stall ? body.substr(0, body.size() / 2) : body;
            // Written in slices: a 600 KB reply will not fit one send() on
            // any platform, and a short write would silently shorten the
            // very case that is about length.
            for (std::size_t off = 0; off < resp.size(); ) {
                const auto w = pom2::sendNoSignal(c, resp.data() + off, resp.size() - off);
                if (w <= 0) break;
                off += static_cast<std::size_t>(w);
            }
            if (stall || hold) {
                // Outlive the device's deadline without ever sending EOF.
                while (!stopping.load()) {
                    struct timespec ts{0, 20 * 1000 * 1000};
                    ::nanosleep(&ts, nullptr);
                }
            }
            ::close(c);
            }
            done.store(true);
        });
        return true;
    }

    void stop()
    {
        stopping.store(true);
        if (listenFd >= 0) { ::shutdown(listenFd, SHUT_RDWR); ::close(listenFd); listenFd = -1; }
        if (th.joinable()) th.join();
    }
};

/// A loopback port where nothing is ever answered: it listens, never accepts,
/// and its queue is filled first, so a connect is left hanging or, where the
/// host still queues it, is followed by silence. The stand-in for a host that
/// swallows packets, with no route off this machine needed.
struct MuteStub {
    int              listenFd = -1;
    std::vector<int> fillers;
    uint16_t         port = 0;

    bool start()
    {
        listenFd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listenFd < 0) return false;
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::bind(listenFd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) return false;
        socklen_t al = sizeof a;
        if (::getsockname(listenFd, reinterpret_cast<sockaddr*>(&a), &al) != 0) return false;
        port = ntohs(a.sin_port);
        if (::listen(listenFd, 1) != 0) return false;
        for (int i = 0; i < 8; ++i) {
            const int c = ::socket(AF_INET, SOCK_STREAM, 0);
            if (c < 0) return false;
            fillers.push_back(c);
            if (!pom2::setNonBlocking(c)) return false;
            (void)::connect(c, reinterpret_cast<sockaddr*>(&a), sizeof a);
        }
        return true;
    }
    std::string spec() const { return "N:HTTP://127.0.0.1:" + std::to_string(port) + "/"; }
    ~MuteStub()
    {
        for (const int c : fillers) ::close(c);
        if (listenFd >= 0) ::close(listenFd);
    }
};

/// Wait for every fetch worker of the process to end; only a hang gives up.
bool fetchesDrained()
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (pom2::FujiNetNetDevice::inFlightFetches().load() != 0) {
        if (std::chrono::steady_clock::now() >= end) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}

/// `open()` STARTS the fetch and returns — it runs on the CPU thread with the
/// emulator's state mutex held, so it may not do DNS, a connect and an HTTP
/// body there (see the async case at the end of this file). A test that wants
/// the VERDICT therefore waits for the fetch to settle first, which is the
/// same thing the guest does by polling STATUS.
bool openAndSettle(pom2::FujiNetNetDevice& net, const std::string& spec)
{
    if (!net.open(spec)) return false;        // refused outright: no fetch
    while (net.busy()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    return net.isOpen();
}

}  // namespace

int main()
{
    // ── A fetch, end to end ───────────────────────────────────────────────
    {
        HttpStub stub;
        stub.body = "<html><body>Hello Apple II</body></html>";
        if (!stub.start()) { std::printf("FAIL: cannot start the HTTP stub\n"); return 1; }

        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);    // the stub lives on loopback
        const std::string spec = "N:HTTP://127.0.0.1:" + std::to_string(stub.port) + "/index.html";
        check(openAndSettle(net, spec), "opens N:HTTP://host:port/path");
        check(net.isOpen(), "reports itself open");

        // Only the body, never the headers.
        std::vector<uint8_t> got(net.available());
        const std::size_t n = net.read(got.data(), got.size());
        const std::string text(reinterpret_cast<const char*>(got.data()), n);
        check(text == stub.body, "hands the guest the BODY, headers stripped");

        // The request must carry a Host: header and the path as typed —
        // lower-casing the path would break case-sensitive servers.
        check(stub.seenRequest.find("GET /index.html ") != std::string::npos,
              "requests the path exactly as given");
        check(stub.seenRequest.find("Host: 127.0.0.1") != std::string::npos,
              "sends a Host: header");

        // Drained: connected must now be false, or a guest read loop spins.
        uint8_t st[4];
        net.status(st);
        check(st[0] == 0 && st[1] == 0, "no bytes waiting once drained");
        check(st[2] == 0, "connected clears when the body runs out");
        check(st[3] == pom2::kNetErrEndOfFile, "all read is END OF FILE, not success");
        net.close();
        stub.stop();
    }

    // ── The 512-byte cap, and reading across it ───────────────────────────
    {
        HttpStub stub;
        stub.body.assign(1300, 'x');
        if (!stub.start()) { std::printf("FAIL: cannot start the HTTP stub\n"); return 1; }

        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);    // the stub lives on loopback
        check(openAndSettle(net, "N:HTTP://127.0.0.1:" + std::to_string(stub.port) + "/"),
              "opens a larger document");
        check(net.available() == 1300, "buffers the whole body");

        uint8_t st[4];
        net.status(st);
        const uint16_t avail = static_cast<uint16_t>(st[0] | (st[1] << 8));
        check(avail == pom2::FujiNetNetDevice::kMaxStatusAvail,
              "status caps the announced count at 512");
        check(st[2] == 1, "connected while bytes remain");

        std::vector<uint8_t> all;
        uint8_t chunk[512];
        for (;;) {
            const std::size_t k = net.read(chunk, sizeof chunk);
            if (!k) break;
            all.insert(all.end(), chunk, chunk + k);
        }
        check(all.size() == 1300, "reads reassemble across the cap");
        check(std::string(all.begin(), all.end()) == stub.body, "content survives");
        stub.stop();
    }

    // ── Specs it must refuse rather than mangle ───────────────────────────
    {
        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);    // the stub lives on loopback
        check(!net.open("N:HTTPS://example.invalid/"),
              "refuses https (no TLS here) instead of pretending");
        check(!net.open("N:FTP://example.invalid/"), "refuses an unknown scheme");
        // Raw TCP is a two-way stream; an HTTP request down it is a wrong answer.
        check(!net.open("N:TCP://example.invalid:23/"), "refuses raw TCP");
        for (const int mode : {5, 6, 8, 9, 13, 14, 0}) {
            check(!net.open("N:HTTP://127.0.0.1:9/", static_cast<uint8_t>(mode)),
                  "refuses an open mode that is not a GET");
            check(net.lastError() == pom2::kNetErrNotImplemented, "as NOT IMPLEMENTED");
        }
        check(!net.open("N:HTTP://127.0.0.1:9/", 4, 4), "refuses the PETSCII translation");
        check(!net.open("N:"), "refuses an empty spec");
    }

    // ── A stalled server must not become a half page ──────────────────────
    //
    // The fetch carries ONE deadline for the whole exchange. Two things are
    // pinned here: the deadline is honoured at all (a per-recv timeout never
    // bounds a server that drip-feeds just inside it), and what comes out is
    // an ERROR — never the bytes that did arrive. A truncated document the
    // guest cannot tell from a whole one is the failure nobody can diagnose
    // from the Apple II side.
    {
        HttpStub stub;
        stub.stall = true;
        stub.body.assign(4000, 'y');
        if (!stub.start()) { std::printf("FAIL: cannot start the HTTP stub\n"); return 1; }

        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);    // the stub lives on loopback
        net.setFetchDeadlineMs(600);
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = openAndSettle(
            net, "N:HTTP://127.0.0.1:" + std::to_string(stub.port) + "/");
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0).count();

        check(!ok, "a stalled server fails the open instead of succeeding short");
        check(ms < 5000 * pom2test::timeScale(), "the whole fetch is bounded by its deadline");
        check(net.available() == 0, "no partial body is left reachable after a failure");
        check(!net.isOpen(), "and the device does not report itself open");
        stub.stop();
    }

    // Content-Length ends the body and tells a cut one ([B] RFC 9112 §§ 6.3, 8;
    // bug hunt 2026-12-30: all three were wrong).
    struct Framed { const char* reply; bool hold; const char* page; const char* what; };
    for (const Framed& f : { Framed{ "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n0123456789", true, "0123456789",
                                     "a whole page is delivered while the server keeps the line open" },
                             Framed{ "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n0123", false, nullptr,
                                     "a page shorter than its Content-Length is an error" },
                             Framed{ "HTTP/1.1 200 OK\r\nContent-Le", false, nullptr,
                                     "a reply cut in its headers is an error" } }) {
        HttpStub stub;
        stub.raw  = true;
        stub.hold = f.hold;
        stub.body = f.reply;
        if (!stub.start()) { std::printf("FAIL: cannot start the HTTP stub\n"); return 1; }
        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);
        net.setFetchDeadlineMs(1500);
        const bool ok = openAndSettle(net, "N:HTTP://127.0.0.1:" + std::to_string(stub.port) + "/");
        std::string page;
        if (ok && f.page) {
            uint8_t buf[64];
            page.assign(buf, buf + net.read(buf, sizeof buf));
        }
        check(ok == (f.page != nullptr) && (!f.page || page == f.page), f.what);
        stub.stop();
    }

    // ── A blackholed host must not freeze the machine ─────────────────────
    //
    // 192.0.2.1 is TEST-NET-1: it swallows SYNs rather than refusing them.
    // SO_SNDTIMEO does NOT bound connect() — measured 2026-08-21 on macOS, a
    // connect asking for 8 s returned after 75. With the state mutex held that
    // is 75 s of frozen emulator, so the connect now gets an explicit wait.
    {
        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);    // the stub lives on loopback
        net.setFetchDeadlineMs(800);
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = openAndSettle(net, "N:HTTP://192.0.2.1/");
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0).count();
        check(!ok, "an unreachable host fails rather than hanging");
        // Generous on purpose: a host that RSTs instead of dropping fails
        // instantly and passes too. What must never happen is the OS default.
        check(ms < 30000, "a blackholed host is bounded by the deadline, not by the OS");
        if (ms >= 30000) std::printf("      (took %lld ms)\n", (long long)ms);
    }

    // ── open() ITSELF must not do the fetch ───────────────────────────────
    //
    // THE POINT OF THE ASYNC PATH. `open()` is reached from a SmartPort call,
    // on the CPU thread, with the emulator's state mutex held — the mutex the
    // CPU worker takes every 4096-cycle chunk and the UI thread takes to paint
    // every frame. A fetch there is up to `deadlineMs` of machine AND window
    // frozen together, with the FujiNet panel's own controls unreachable
    // because drawing them needs that same mutex. Against a blackholed host
    // that was the full connect budget, every time.
    {
        MuteStub mute;
        if (!mute.start()) { std::printf("FAIL: cannot start the mute stub\n"); return 1; }
        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);    // the stub lives on loopback
        net.setFetchDeadlineMs(10000);
        const bool started = net.open(mute.spec());
        // The proof is an order, not a time: nothing answers at that port, so
        // an open() that did the connect or the fetch itself comes back with
        // the verdict already given.
        check(started, "open() accepts a well-formed spec");
        check(net.busy(), "the fetch is in flight, not finished on this thread");
        check(net.isOpen(), "and the session counts as open while it runs");

        // What the guest sees meanwhile: connected, nothing waiting. That is
        // what a slow server looks like anyway, and it keeps a STATUS poll
        // loop polling instead of concluding the device is dead.
        uint8_t st[4];
        net.status(st);
        check(st[0] == 0 && st[1] == 0, "no bytes announced while fetching");
        check(st[2] == 1, "STATUS says connected while the fetch runs");
        check(net.read(st, 1) == 0, "and nothing is readable yet");

        while (net.busy()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        check(!net.isOpen(), "the mute host settles as a failure");
        // TIMEOUT when the request was sent and never answered, NOT CONNECTED
        // when the connect itself ran out.
        check(net.lastError() == pom2::kNetErrTimeout ||
              net.lastError() == pom2::kNetErrNotConnected, "reported as TIMEOUT or NOT CONNECTED");
    }

    // ── Destroying the device mid-fetch must not wait for it ──────────────
    //
    // ~FujiNetCard runs inside SlotBus::plug(), with the machine lock held, so
    // a destructor that joined the fetch would be the freeze this whole change
    // exists to remove — just moved.
    //
    // A destructor that joins always leaves no fetch in flight. One that does
    // not leaves it for up to a wait slice (100 ms), which a stalled host can
    // hide: one try that shows it is the proof.
    {
        MuteStub mute;
        if (!mute.start()) { std::printf("FAIL: cannot start the mute stub\n"); return 1; }
        bool abandoned = false;
        for (int attempt = 0; attempt < 20 && !abandoned; ++attempt) {
            check(fetchesDrained(), "no fetch is left from before");
            {
                pom2::FujiNetNetDevice net;
                net.setAllowLoopback(true);    // the stub lives on loopback
                net.setFetchDeadlineMs(30000);
                check(net.open(mute.spec()), "start a fetch, then destroy it");
            }
            abandoned = pom2::FujiNetNetDevice::inFlightFetches().load() != 0;
        }
        check(abandoned, "the destructor abandons the fetch instead of joining it");
        // Let the abandoned worker finish before main() returns: it holds only
        // its own shared block, but tidying up keeps the process exit quiet.
        check(fetchesDrained(), "and the abandoned fetch ends on its own");
    }

    // ── Specs that must be refused for their NUMBERS, not their scheme ────
    // The scheme cases above are refused by a string compare. These are the
    // ones the port parser has to get right, and a wrong answer here is a
    // socket opened against something the guest did not ask for.
    {
        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);    // the stub lives on loopback
        check(!net.open("N:HTTP://host:0/"),      "refuses port 0");
        check(!net.open("N:HTTP://host:99999/"),  "refuses a port above 65535");
        check(!net.open("N:HTTP:///path"),        "refuses a spec with no host");
        check(net.lastError() == pom2::kNetErrGeneral,
              "a spec it cannot parse reports GENERAL");
        check(net.available() == 0, "and leaves nothing readable");
    }

    // ── A reply with no header terminator is passed through whole ─────────
    //
    // Deliberate, and pinned so it is not rediscovered as a bug. The split
    // looks for CRLFCRLF — what HTTP specifies and what the FujiNet
    // firmware's own N: looks for. A server that separates with bare LF
    // therefore hands the guest its headers too, which is preferable to
    // guessing at a boundary and silently eating part of a document.
    {
        HttpStub stub;
        stub.raw  = true;
        stub.body = "HTTP/1.0 200 OK\nContent-Type: text/plain\n\nhello";
        if (!stub.start()) { std::printf("FAIL: stub bind\n"); return 2; }
        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);    // the stub lives on loopback
        net.setFetchDeadlineMs(30000);
        check(openAndSettle(net, "N:HTTP://127.0.0.1:" + std::to_string(stub.port) + "/"),
              "an LF-only reply still opens");
        std::vector<uint8_t> got(net.available());
        if (!got.empty()) net.read(got.data(), got.size());
        check(std::string(got.begin(), got.end()) == stub.body,
              "with no CRLFCRLF the whole reply becomes the body");
        stub.stop();
    }

    // ── A reply over the size cap is refused, not truncated ───────────────
    //
    // The guest has 128 KB of RAM and STATUS announces 512 bytes at a time,
    // so a runaway response must not grow POM2's heap without bound. Refused
    // for the same reason as the stalled server: half a document the guest
    // cannot tell from a whole one is the failure nobody can diagnose from
    // the Apple II side.
    {
        HttpStub stub;
        stub.raw  = true;
        stub.body = "HTTP/1.0 200 OK\r\n\r\n" + std::string(600u * 1024u, 'x');
        if (!stub.start()) { std::printf("FAIL: stub bind\n"); return 2; }
        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);    // the stub lives on loopback
        net.setFetchDeadlineMs(30000);
        check(!openAndSettle(net,
                  "N:HTTP://127.0.0.1:" + std::to_string(stub.port) + "/"),
              "a reply over the 512 KB cap fails the open");
        check(net.lastError() == pom2::kNetErrGeneral, "and reports GENERAL");
        check(net.available() == 0, "and leaves no partial body reachable");
        stub.stop();
    }

    // ── Nothing listening, or no such host: NOT CONNECTED ─────────────────
    //
    // [C] fujinet-firmware @ a42569f: a connection that never came up is the
    // fake status 901 (mgHttpClient.cpp:702-706), NOT CONNECTED (HTTP.cpp
    // :355-357); FILE NOT FOUND is a server's own 404 or 410.
    {
        // Port 1 (tcpmux): below every ephemeral range, so no other test gets
        // it, as a port bound and let go could be.
        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);
        net.setFetchDeadlineMs(30000);     // refused at once
        check(!openAndSettle(net, "N:HTTP://127.0.0.1:1/"),
              "a refused connection fails the open");
        check(net.lastError() == pom2::kNetErrNotConnected,
              "a reachable host with nothing listening is NOT CONNECTED");
    }
    {
        // [B] RFC 1035 § 2.3.4: a label is 63 octets or less. This one has 64,
        // so the host's resolver refuses it without asking any server — some
        // networks answer even for `.invalid` (RFC 2606).
        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);    // the stub lives on loopback
        net.setFetchDeadlineMs(2000);
        const auto t0 = std::chrono::steady_clock::now();
        check(!openAndSettle(net, "N:HTTP://" + std::string(64, 'x') + ".invalid/x"),
              "an unresolvable name fails the open");
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0).count();
        check(net.lastError() == pom2::kNetErrNotConnected,
              "a name that will not resolve is NOT CONNECTED");
        check(ms < 8000 * pom2test::timeScale(), "and the lookup is bounded, not the resolver's business");
        if (ms >= 8000 * pom2test::timeScale()) std::printf("      (took %lld ms)\n", (long long)ms);
    }

    // ── close() puts a fetched body out of reach ──────────────────────────
    // available() and read() are public and do not consult open_, so this is
    // the only thing standing between a closed device and a stale page.
    {
        HttpStub stub;
        stub.body = "abcdef";
        if (!stub.start()) { std::printf("FAIL: stub bind\n"); return 2; }
        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);    // the stub lives on loopback
        net.setFetchDeadlineMs(30000);
        check(openAndSettle(net, "N:HTTP://127.0.0.1:" + std::to_string(stub.port) + "/"),
              "fetch for the close() case");
        check(net.available() == stub.body.size(), "body is there before close");
        net.close();
        check(!net.isOpen(),        "close() clears open");
        check(net.available() == 0, "close() drops the body");
        uint8_t st[4];
        net.status(st);
        check(st[2] == 0, "and STATUS stops claiming a connection");
        stub.stop();
    }

    // ── The server's verdict and its redirects ────────────────────────────
    // [C] fujinet-firmware lib/network-protocol/HTTP.cpp:351-428 and
    // lib/http/mgHttpClient.cpp:733-743, 817-843 @ a42569f.
    {
        const struct { const char* status; uint8_t error; } cases[] = {
            { "200 OK", 1 }, { "404 Not Found", 170 }, { "403 Forbidden", 212 },
            { "405 No", 146 }, { "408 Late", 138 }, { "451 Law", 167 },
            { "418 Teapot", 214 }, { "500 Oops", 215 }, { "303 See Other", 144 },
        };
        for (const auto& c : cases) {
            HttpStub stub;
            stub.raw  = true;
            stub.body = std::string("HTTP/1.1 ") + c.status + "\r\nX: y\r\n\r\npage";
            if (!stub.start()) { std::printf("FAIL: stub bind\n"); return 2; }
            pom2::FujiNetNetDevice net;
            net.setAllowLoopback(true);
            (void)openAndSettle(net, "N:HTTP://127.0.0.1:" + std::to_string(stub.port) + "/");
            uint8_t st[4];
            net.status(st);
            check(st[3] == c.error, c.status);
            check(st[0] == 4 && st[2] == 1, "and the server's page is still readable");
            stub.stop();
        }
    }
    {
        HttpStub second;
        second.body = "arrived";
        second.serve = 2;
        if (!second.start()) { std::printf("FAIL: stub bind\n"); return 2; }
        HttpStub hop;
        hop.raw  = true;
        hop.body = "HTTP/1.0 301 Moved\r\nlocation: http://127.0.0.1:" +
                   std::to_string(second.port) + "/b/c?d#frag\r\n\r\nmoved";
        if (!hop.start()) { std::printf("FAIL: stub bind\n"); return 2; }
        const std::string spec = "N:HTTP://127.0.0.1:" + std::to_string(hop.port) + "/a";
        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);
        check(openAndSettle(net, spec), "a 301 is followed");
        uint8_t got[16] = {};
        check(net.read(got, sizeof got) == 7 && std::memcmp(got, "arrived", 7) == 0,
              "to the page it names, its own body dropped");
        check(second.seenRequest.rfind("GET /b/c?d HTTP/1.0", 0) == 0, "without the fragment");
        hop.stop();
        // RFC 3986 § 3.2: a query ends the host as a slash does.
        check(openAndSettle(net, "N:HTTP://127.0.0.1:" + std::to_string(second.port) + "?x=/1#f"),
              "a query right after the host");
        check(second.seenRequest.rfind("GET /?x=/1 HTTP/1.0", 0) == 0, "is asked of the root");
        second.stop();
    }
    {
        // The fence holds on every hop: the first address is let through, the
        // redirect to loopback is refused and never dialled.
        HttpStub secret, hop;
        secret.body = "HOST-ONLY-SECRET";
        if (!secret.start()) { std::printf("FAIL: stub bind\n"); return 2; }
        hop.raw  = true;
        hop.body = "HTTP/1.0 302 Found\r\nLocation: http://127.0.0.1:" +
                   std::to_string(secret.port) + "/mem\r\n\r\n";
        if (!hop.start()) { std::printf("FAIL: stub bind\n"); return 2; }
        pom2::FujiNetNetDevice net;
        net.setFirstHopLoopbackForTest(true);
        check(!openAndSettle(net, "N:HTTP://127.0.0.1:" + std::to_string(hop.port) + "/"),
              "a redirect to 127.0.0.1 is refused");
        hop.stop();
        check(!hop.seenRequest.empty(), "after the first server was reached");
        secret.stop();
        check(secret.seenRequest.empty(), "and the loopback server never saw a request");
        check(net.lastError() == pom2::kNetErrNotConnected && net.available() == 0,
              "NOT CONNECTED, nothing readable");
    }
    for (const char* target : { "https://example.invalid/", "ftp://127.0.0.1/", "" }) {
        HttpStub hop;
        hop.raw  = true;
        hop.body = std::string("HTTP/1.0 302 Found\r\nLocation: ") + target + "\r\n\r\n";
        if (!hop.start()) { std::printf("FAIL: stub bind\n"); return 2; }
        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);
        check(!openAndSettle(net, "N:HTTP://127.0.0.1:" + std::to_string(hop.port) + "/"),
              "a redirect to anything but plain HTTP is refused");
        check(net.lastError() == pom2::kNetErrGeneral, "as GENERAL");
        hop.stop();
    }
    {
        // A server that redirects to itself for ever: 1 + 10 requests.
        HttpStub loop;
        loop.raw = true;
        loop.serve = 40;
        loop.body = "HTTP/1.0 302 Found\r\nLocation: next\r\n\r\n";
        if (!loop.start()) { std::printf("FAIL: stub bind\n"); return 2; }
        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);
        check(!openAndSettle(net, "N:HTTP://127.0.0.1:" + std::to_string(loop.port) + "/dir/x"),
              "a redirect loop ends in an error");
        loop.stop();
        check(loop.served.load() == 11, "after ten redirects");
        check(loop.seenRequest.rfind("GET /dir/next ", 0) == 0, "a relative target keeps the directory");
    }
    {
        // The OPEN's translation, Apple II line ends.
        const char* want[] = { "a\r\nb\n", "a\r\nb\n", "a\r\rb\r", "a\rb" };
        for (uint8_t t = 0; t < 4; ++t) {
            HttpStub stub;
            stub.body = "a\r\nb\n";
            if (!stub.start()) { std::printf("FAIL: stub bind\n"); return 2; }
            pom2::FujiNetNetDevice net;
            net.setAllowLoopback(true);
            check(net.open("N:HTTP://127.0.0.1:" + std::to_string(stub.port) + "/", 12, t),
                  "mode 12 is a GET too");
            while (net.busy()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
            uint8_t got[16] = {};
            const std::size_t n = net.read(got, sizeof got);
            check(std::string(reinterpret_cast<char*>(got), n) == want[t], "line ends translated");
            stub.stop();
        }
    }

    // ── The loopback perimeter: the built-in N: is the third host-socket door ─
    // `N:HTTP://127.0.0.1:6503/mem?...` reached POM2's own AI control server,
    // which reads a loopback peer with no Origin as native. Without the
    // `uthernet_allow_loopback` opt-in a loopback destination is refused on
    // the RESOLVED address, and no request ever reaches the stub.
    {
        HttpStub stub;
        stub.body = "HOST-ONLY-SECRET";
        if (!stub.start()) { std::printf("FAIL: cannot start the HTTP stub\n"); return 1; }
        pom2::FujiNetNetDevice net;                 // default: no loopback
        const std::string spec = "N:HTTP://127.0.0.1:" + std::to_string(stub.port) + "/x";
        check(!openAndSettle(net, spec), "refuses a loopback destination by default");
        check(net.available() == 0,      "nothing of the body is readable");
        check(stub.seenRequest.empty(),  "and the stub never saw a request");
        net.setAllowLoopback(true);
        check(openAndSettle(net, spec),  "the opt-in lets it through");
        net.close();
        stub.stop();
    }

    // ── A cloud metadata service is refused, opt-in or not ─────────────────
    // [B] Alibaba ECS serves its metadata at 100.100.100.200 (alibabacloud.com
    // /help/en/ecs/user-guide/view-instance-metadata, read 2026-12-22), out
    // of 169.254/16. Refused on the resolved address before any connect: the
    // refusal is said, and the fetch never dials (no deadline is spent).
    {
        static std::atomic<int> refusing{0};
        pom2::log().setSink(
            [](void*, pom2::LogLevel, const char*, const char* msg) {
                if (std::strstr(msg, "built-in N: refusing")) ++refusing;
            },
            nullptr);
        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);
        net.setFetchDeadlineMs(30000);
        check(!openAndSettle(net, "N:HTTP://100.100.100.200/latest/meta-data/"),
              "refuses the metadata service 100.100.100.200");
        while (pom2::FujiNetNetDevice::inFlightFetches().load() != 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        pom2::log().setSink(nullptr, nullptr);
        check(refusing.load() == 1, "on the destination fence, not by a failed connect");
    }
    // Azure's platform address, the same way (source: routeDestination).
    {
        static std::atomic<int> refusing{0};
        pom2::log().setSink(
            [](void*, pom2::LogLevel, const char*, const char* msg) {
                if (std::strstr(msg, "built-in N: refusing")) ++refusing;
            },
            nullptr);
        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);
        net.setFetchDeadlineMs(30000);
        check(!openAndSettle(net, "N:HTTP://168.63.129.16/"), "refuses 168.63.129.16");
        while (pom2::FujiNetNetDevice::inFlightFetches().load() != 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        pom2::log().setSink(nullptr, nullptr);
        check(refusing.load() == 1, "on the destination fence too");
    }

    // ── A refusal loop is logged once, not once per OPEN ───────────────────
    // A refused fetch ends in microseconds, so the worker cap never slows a
    // guest that re-OPENs a fenced URL; every lap used to write a WARN from
    // the worker and an INFO on the CPU thread, under the machine lock.
    {
        struct Counts { std::atomic<int> refusing{0}, failed{0}; };
        static Counts counts;
        pom2::log().setSink(
            [](void*, pom2::LogLevel, const char*, const char* msg) {
                if (std::strstr(msg, "built-in N: refusing")) ++counts.refusing;
                if (std::strstr(msg, "built-in N: failed"))   ++counts.failed;
            },
            nullptr);
        pom2::FujiNetNetDevice net;                 // default: no loopback
        for (int lap = 0; lap < 8; ++lap)
            check(!openAndSettle(net, "N:HTTP://127.0.0.1:9/x"),
                  "every lap is still refused");
        // Re-OPEN without polling STATUS: the cancelled fetch still counts.
        for (int lap = 0; lap < 8; ++lap) (void)net.open("N:HTTP://127.0.0.1:9/y");
        while (net.busy()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        while (pom2::FujiNetNetDevice::inFlightFetches().load() != 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        pom2::log().setSink(nullptr, nullptr);
        check(counts.refusing.load() == 1, "the refusal is said once per device");
        check(counts.failed.load() == 1,   "and so is the failed fetch");
        if (counts.refusing.load() != 1 || counts.failed.load() != 1)
            std::printf("      (refusing %d, failed %d)\n",
                        counts.refusing.load(), counts.failed.load());
    }

    // ── No request splitting: CR/LF/space in the devicespec is refused ──────
    // Both halves of the spec used to be spliced raw into the request line
    // and the Host: header, so a guest could write headers of its own and
    // pipeline a second request, Host: included.
    {
        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);
        check(!net.open("N:HTTP://127.0.0.1:1/a HTTP/1.0\r\nX-Injected: yes\r\n\r\nGET /admin"),
              "a CR/LF in the path is refused outright");
        check(!net.open("N:HTTP://127.0.0.1\r\nHost: evil:1/a"),
              "a CR/LF in the host is refused outright");
        check(!net.open("N:HTTP://127.0.0.1:1/a b"),
              "a space in the path is refused outright");
        check(net.lastError() == pom2::kNetErrGeneral, "and reported as GENERAL");
    }

    // An OPEN/CLOSE retry loop against a host that never answers must not
    // pile up a thread and a socket per pass (bug hunt 2026-09-29: 1 200
    // threads and 1 500 fds measured, EMFILE for the rest of POM2). The
    // workers are capped process-wide, and a cancelled connect gives its
    // slot back within a slice. 127.0.0.2 stalls a connect on macOS; where
    // it is refused at once the loop is simply cheap.
    // Uncancelled, a stalled connect takes its whole 5 s on every try; so one
    // drain within 2 s is the proof, and a try the host slowed is made again.
    {
        pom2::FujiNetNetDevice net;
        net.setAllowLoopback(true);
        int peak = 0;
        bool prompt = false;
        for (int attempt = 0; attempt < 5 && !prompt; ++attempt) {
            for (int i = 0; i < 60; ++i) {
                (void)net.open("N:HTTP://127.0.0.2:9/x");
                peak = std::max(peak, pom2::FujiNetNetDevice::inFlightFetches().load());
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                net.close();
            }
            const auto closed = std::chrono::steady_clock::now();
            check(fetchesDrained(), "every cancelled fetch ends");
            prompt = std::chrono::steady_clock::now() - closed < std::chrono::seconds(2);
        }
        check(peak <= pom2::FujiNetNetDevice::kMaxInFlightFetches,
              "fetch workers are capped");
        check(prompt, "cancelled fetches drain well inside the connect timeout");
    }

    if (failures) { std::printf("fujinet_net_device: %d failure(s)\n", failures); return 2; }
    std::printf("fujinet_net_device OK\n");
    return 0;
}
