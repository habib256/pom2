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

// AI Control HTTP server smoke test — pins the request/response cycle for
// the AiControlServer that lets external agents drive POM2.
//
// What this gates:
//   * The TCP listener accepts a loopback connection and answers a basic
//     `GET /status` with HTTP 200 + JSON containing `"ok":true`, `"cpu"`,
//     and `"profile"` keys.
//   * Auth: when a token is set, an unauthenticated request gets 401 and
//     a request carrying the right `X-POM2-Token` header gets 200.
//   * Memory bridge round-trip: `POST /mem` writes a byte at $0300 and
//     `GET /mem` reads it back.
//   * Reset: `POST /reset {"kind":"hard"}` clears the PC's high byte to a
//     plausible reset-vector destination ($F800 fallback when no ROM).
//   * 404 on unknown endpoints; 405 on wrong methods.
//
// Why this matters: the AI control endpoint is the single integration
// point an external agent (an MCP bridge, a curl-driven CI step,
// etc.) leans on. Regressions in the HTTP shape break every agent at
// once, so the contract gets pinned line-by-line.

#include "TestTempPath.h"
#include "AiControlServer.h"
#include "DiskIICard.h"
#include "Mockingboard.h"
#include <vector>
#include "Apple2Display.h"
#include "EmulationController.h"
#include "Logger.h"
#include "Memory.h"
#include "MouseCard.h"
#include "SlotBus.h"
#include "SnapshotIO.h"
#include "SessionArchive.h"
#include "SessionMedia.h"
#include "SystemProfile.h"
#include "ProDOSHardDiskCard.h"
#include "GrapplerCard.h"
#include "SuperSerialCard.h"
#include <fstream>
#include <array>

#include <memory>

#include <arpa/inet.h>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace {

// The server binds port 0 and says which port the kernel gave it: a fixed
// 36502 collided with the second ctest job on a shared runner, and a number
// picked, closed and handed over could be taken in between.
uint16_t kTestPort = 0;

// Bind [::1]:port (0: any) on a throwaway socket, V6ONLY as the server's.
// True when it could: the host has an IPv6 loopback, and that port is free
// on it. Decided apart from the server, so a broken v6 listener in the
// server cannot pass for "no IPv6 here".
bool bindLoopback6(uint16_t port)
{
    const int fd = ::socket(AF_INET6, SOCK_STREAM, 0);
    if (fd < 0) return false;
    int one = 1;
    ::setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof(one));
    sockaddr_in6 addr{};
    addr.sin6_family = AF_INET6;
    addr.sin6_addr   = in6addr_loopback;
    addr.sin6_port   = htons(port);
    const bool ok = ::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
    ::close(fd);
    return ok;
}

// Connect to [::1]:port; -1 when the host has no IPv6 loopback (the server
// then runs v4-only, which is allowed) or nothing answers.
int connectLoopback6(uint16_t port)
{
    const int fd = ::socket(AF_INET6, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    sockaddr_in6 addr{};
    addr.sin6_family = AF_INET6;
    addr.sin6_addr   = in6addr_loopback;
    addr.sin6_port   = htons(port);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) return fd;
    ::close(fd);
    return -1;
}

// Start the server on a port of the kernel's choosing; 0 on failure. When the
// host has an IPv6 loopback, another process may hold the same number there:
// the server then runs v4-only, and another port is tried. A [::1]:port that
// nobody holds is the server's own failure, left for testStatusEndpoint.
uint16_t startOnFreePort(pom2::AiControlServer& srv)
{
    const bool v6 = bindLoopback6(0);
    for (int attempt = 0; attempt < 32; ++attempt) {
        if (!srv.start(0)) return 0;
        const uint16_t port = pom2::AiControlServer::lastListenPort().load();
        if (!v6) return port;
        const int fd6 = connectLoopback6(port);
        if (fd6 >= 0) { ::close(fd6); return port; }
        if (bindLoopback6(port)) return port;
    }
    return 0;
}

// Connect to 127.0.0.1:port; returns the socket fd or -1 on failure.
int connectLoopback(uint16_t port)
{
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port        = htons(port);
    // Retry the connect a handful of times — the server's worker thread
    // may not have called listen() yet on a fast first request after
    // start().
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
            return fd;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    ::close(fd);
    return -1;
}

bool sendAll(int fd, const std::string& s)
{
    size_t sent = 0;
    while (sent < s.size()) {
        const ssize_t n = ::send(fd, s.data() + sent, s.size() - sent, 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

// Read until the peer closes. The server sets Connection: close on every
// response, so this is the correct termination condition.
std::string drainAll(int fd)
{
    std::string out;
    char buf[4096];
    while (true) {
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        out.append(buf, buf + n);
    }
    return out;
}

struct HttpResponse {
    int status;
    std::string body;
    std::string head;   // status line + header fields (the Allow assertions)
};

HttpResponse parseResponse(const std::string& raw)
{
    HttpResponse r{0, {}, {}};
    const size_t lineEnd = raw.find("\r\n");
    if (lineEnd == std::string::npos) return r;
    // "HTTP/1.1 200 OK"
    const size_t sp1 = raw.find(' ');
    if (sp1 == std::string::npos || sp1 + 1 >= raw.size()) return r;
    r.status = std::atoi(raw.c_str() + sp1 + 1);
    const size_t headersEnd = raw.find("\r\n\r\n");
    if (headersEnd != std::string::npos) {
        r.body = raw.substr(headersEnd + 4);
        r.head = raw.substr(0, headersEnd + 2);
    }
    return r;
}

// The RAW bytes, headers included (the CORS assertions are about a header).
std::string oneShotRaw(uint16_t port, const std::string& request)
{
    const int fd = connectLoopback(port);
    assert(fd >= 0 && "loopback connect failed");
    const bool sent = sendAll(fd, request);
    assert(sent && "send failed");
    const std::string raw = drainAll(fd);
    ::close(fd);
    return raw;
}

HttpResponse oneShot(uint16_t port, const std::string& request)
{
    return parseResponse(oneShotRaw(port, request));
}

bool contains(const std::string& haystack, const std::string& needle)
{
    return haystack.find(needle) != std::string::npos;
}

void testStatusEndpoint(EmulationController& ctrl, pom2::AiControlServer& srv)
{
    srv.setAuthToken("");   // open
    srv.setProfileLabel("Test Profile");
    (void)ctrl;
    const HttpResponse r = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(r.status == 200);
    assert(contains(r.body, "\"ok\":true"));
    assert(contains(r.body, "\"cpu\""));
    assert(contains(r.body, "\"profile\":\"Test Profile\""));
    // [::1] on the same port, when the host has an IPv6 loopback: a client
    // dialling `localhost` tries it first, and it must reach THIS server
    // (same Host fence, same token) rather than a process squatting it.
    {
        // Whether the host HAS an IPv6 loopback is probed on its own (a
        // throwaway bind on [::1]:0): with one, the server's port MUST
        // answer there — a refused connect is then a broken v6 listener,
        // not a reason to skip.
        const bool hostHasV6 = bindLoopback6(0);
        const int fd6 = connectLoopback6(kTestPort);
        assert((fd6 >= 0 || !hostHasV6) && "the host has [::1], the server must listen there");
        if (fd6 >= 0) {
            const std::string req = "GET /status HTTP/1.1\r\nHost: [::1]:" +
                                    std::to_string(kTestPort) + "\r\n\r\n";
            const bool sent6 = sendAll(fd6, req);
            assert(sent6 && "send over [::1] failed");
            const HttpResponse v6 = parseResponse(drainAll(fd6));
            ::close(fd6);
            assert(v6.status == 200 && contains(v6.body, "\"profile\":\"Test Profile\""));
            // A squatter cannot take [::1]:port while the server holds it.
            const int squat = ::socket(AF_INET6, SOCK_STREAM, 0);
            if (squat >= 0) {
                int one = 1;
                ::setsockopt(squat, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof(one));
                sockaddr_in6 at{};
                at.sin6_family = AF_INET6;
                at.sin6_addr   = in6addr_loopback;
                at.sin6_port   = htons(kTestPort);
                assert(::bind(squat, reinterpret_cast<sockaddr*>(&at), sizeof(at)) != 0 &&
                       "the server holds [::1]:port");
                ::close(squat);
            }
            std::puts("  status over [::1]: OK");
        } else {
            std::puts("  status over [::1]: skipped (no IPv6 loopback here)");
        }
    }
    std::puts("  status: OK");
}

void testDiskSync(EmulationController& ctrl, pom2::AiControlServer& srv)
{
    namespace fs = std::filesystem;
    srv.setAuthToken("");
    const auto path = pom2test::tempDir() /
        ("pom2-api-sync-" + std::to_string(kTestPort) + ".hdv");
    { std::ofstream f(path, std::ios::binary); std::string zero(2048, '\0'); f.write(zero.data(), zero.size()); }
    auto card = std::make_unique<ProDOSHardDiskCard>(5);
    card->setWriteBackEnabled(true);
    assert(card->loadImage(path.string()));
    std::array<uint8_t, 512> bytes; bytes.fill(0xA5);
    assert(card->backing().writeBlock(1, bytes.data()));
    {
        auto st = ctrl.lockState();
        st.memory().slotBus().plug(5, std::move(card));
    }
    auto status = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(contains(status.body, "\"block_storage\""));
    assert(contains(status.body, "\"floppy_storage\""));
    assert(contains(status.body, "\"state\":\"pending\""));
    auto sync = [&] { return oneShot(kTestPort,
        "POST /disk/sync HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0\r\n\r\n"); };
    auto r = oneShot(kTestPort,
        "GET /disk/sync HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    // [B] RFC 9110 § 15.5.6: every 405 carries Allow (OPTIONS answers anywhere).
    assert(r.status == 405 && contains(r.head, "\r\nAllow: POST, OPTIONS\r\n"));
    r = sync();
    assert(r.status == 200 && contains(r.body, "\"scope\":\"media_images\""));
    // HTTP success must mean the host file is updated already, while mounted.
    { std::ifstream f(path, std::ios::binary); f.seekg(512); assert(f.get() == 0xA5); }
    status = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(contains(status.body, "\"state\":\"saved\""));
    {
        auto st = ctrl.lockState();
        auto* b = st.memory().slotBus().peripheral(5)->blockBackings()[0];
        bytes.fill(0xB6); assert(b->writeBlock(1, bytes.data()));
    }
    const auto hidden = path.string() + ".hidden";
    fs::rename(path, hidden);
    r = sync();
    assert(r.status == 500 && contains(r.body, "\"ok\":false"));
    status = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(contains(status.body, "\"state\":\"error\""));
    assert(contains(status.body, "\"pending\":true"));
    fs::rename(hidden, path);
    assert(sync().status == 200);
    { std::ifstream f(path, std::ios::binary); f.seekg(512); assert(f.get() == 0xB6); }
    { auto st = ctrl.lockState(); st.memory().slotBus().unplug(5); }
    fs::remove(path);
    std::puts("  disk sync: host persistence and errors OK");
}

// /printer-port, /slot-log, /printer/spool — docs/printer-detection.md.
void testPrinterEndpoints(EmulationController& ctrl, pom2::AiControlServer& srv)
{
    srv.setAuthToken("");
    {
        auto st = ctrl.lockState();
        st.memory().slotBus().plug(1, std::make_unique<GrapplerCard>(1));
        st.memory().slotBus().plug(2, std::make_unique<SuperSerialCard>(2));
    }
    auto get = [](const std::string& path) {
        return oneShot(kTestPort, "GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    };
    auto post = [](const std::string& path, const std::string& body) {
        return oneShot(kTestPort, "POST " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n"
            "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body);
    };

    auto r = get("/printer-port");
    assert(r.status == 200);
    assert(contains(r.body, "\"card\":\"ssc\"") && contains(r.body, "\"card\":\"grappler\""));

    r = post("/printer-port", "{\"slot\":2,\"set\":\"mode=printer,cable=printer-offline\"}");
    assert(r.status == 200);
    assert(contains(r.body, "\"mode\":\"printer\""));
    assert(contains(r.body, "\"dsw1\":\"$FE\""));
    assert(contains(r.body, "\"cable\":\"printer-offline\""));
    assert(contains(r.body, "\"dcd\":false"));

    // One bad key and nothing changes.
    r = post("/printer-port", "{\"slot\":2,\"set\":\"mode=comm,colour=red\"}");
    assert(r.status == 400);
    r = get("/printer-port?slot=2");
    assert(contains(r.body, "\"mode\":\"printer\""));

    // [B] Epson FX manual Table K-1: BUSY "goes HIGH ... 3) When Off-Line".
    // An off-line printer therefore reads $08 (BUSY), not $00 — this line
    // pinned the old value. `docs/audits/parite-grappler-2026-11-01.md`.
    r = post("/printer-port", "{\"slot\":1,\"set\":\"online=off\"}");
    assert(r.status == 200 && contains(r.body, "\"line_bits\":\"$08\""));
    r = post("/printer-port", "{\"slot\":1,\"set\":\"online=on,paper=out\"}");
    assert(r.status == 200 && contains(r.body, "\"line_bits\":\"$0E\""));
    r = post("/printer-port", "{\"slot\":1,\"set\":\"paper=ok\"}");
    assert(r.status == 200);
    r = post("/printer-port", "{\"slot\":4,\"set\":\"online=off\"}");
    assert(r.status == 400);      // no printer card there

    // The access log: two reads, no write.
    r = post("/slot-log", "{\"slot\":2,\"enable\":1}");
    assert(r.status == 200);
    {
        auto st = ctrl.lockState();
        (void)st.memory().slotBus().deviceSelectRead(0xC0A1);
        (void)st.memory().slotBus().slotRomRead(0xC20C);
    }
    r = get("/slot-log?slot=2");
    assert(r.status == 200);
    assert(contains(r.body, "\"addr\":\"$C0A1\",\"value\":\"$FE\",\"op\":\"r\""));
    assert(contains(r.body, "\"addr\":\"$C20C\""));
    assert(contains(r.body, "\"writes\":0"));
    r = get("/slot-log?slot=2");
    assert(contains(r.body, "\"entries\":[]"));          // drained
    // Paged: `max` entries a call, the rest kept for the next — in order,
    // none lost — and "more" says so. A log may hold millions of entries;
    // one reply used to carry them all.
    {
        auto st = ctrl.lockState();
        for (uint16_t a : {0xC0A1, 0xC0A2, 0xC0A3})
            (void)st.memory().slotBus().deviceSelectRead(a);
    }
    r = get("/slot-log?slot=2&max=2");
    assert(r.status == 200 && contains(r.body, "\"returned\":2") &&
           contains(r.body, "\"remaining\":1") && contains(r.body, "\"more\":true"));
    assert(contains(r.body, "$C0A1") && contains(r.body, "$C0A2") && !contains(r.body, "$C0A3"));
    r = get("/slot-log?slot=2&max=2");
    assert(contains(r.body, "\"returned\":1") && contains(r.body, "\"more\":false") &&
           contains(r.body, "$C0A3"));
    assert(get("/slot-log?slot=2&max=0").status == 400);
    assert(get("/slot-log?slot=2&max=262145").status == 400);
    // A detach/attach (a re-plug, a profile switch, a restored session, or
    // just the panel's Start) does not lose a half-read backlog: the bus's
    // own ring runs on across it, so throwing away only the drained half
    // lost entries a reply had just promised as "remaining", with no count.
    // (main attached no Disk II and no HDV, so detach() leaves the same
    // pointers.)
    {
        auto st = ctrl.lockState();
        for (uint16_t a : {0xC0A1, 0xC0A2})
            (void)st.memory().slotBus().deviceSelectRead(a);
    }
    r = get("/slot-log?slot=2&max=1");
    assert(contains(r.body, "$C0A1") && contains(r.body, "\"remaining\":1"));
    { auto st = ctrl.lockState(); srv.detach(); }
    r = get("/slot-log?slot=2&max=1");
    assert(r.status == 200 && contains(r.body, "$C0A2") && contains(r.body, "\"returned\":1") &&
           contains(r.body, "\"more\":false"));
    assert(post("/slot-log", "{\"slot\":2,\"enable\":0}").status == 200);

    // The printer spool.
    {
        auto st = ctrl.lockState();
        st.memory().slotBus().deviceSelectWrite(0xC090, 0x41);
    }
    r = get("/printer/spool?slot=1");
    assert(r.status == 200 && contains(r.body, "\"bytes\":\"41\"") &&
           contains(r.body, "\"next\":1"));
    r = get("/printer/spool?slot=1&from=1");
    assert(contains(r.body, "\"bytes\":\"\""));
    assert(get("/printer/spool?slot=5").status == 404);

    {
        auto st = ctrl.lockState();
        st.memory().slotBus().unplug(1);
        st.memory().slotBus().unplug(2);
    }
    std::puts("  printer endpoints: OK");
}

void testAuth(EmulationController& /*ctrl*/, pom2::AiControlServer& srv)
{
    // Token-less access remains available to native localhost tools, but a
    // cross-origin browser page must not inherit that trust implicitly.
    srv.setAuthToken("");
    HttpResponse r = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n"
        "Origin: https://attacker.invalid\r\n\r\n");
    assert(r.status == 401);
    // A cross-site `<img src>` GET carries NO Origin, only Fetch metadata
    // (bug hunt 2026-10-23): it passed for a native client.
    r = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1:6503\r\n"
        "Sec-Fetch-Site: cross-site\r\nSec-Fetch-Mode: no-cors\r\n\r\n");
    assert(r.status == 401);

    srv.setAuthToken("s3cret");

    // No header → 401.
    r = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(r.status == 401);
    assert(contains(r.body, "\"ok\":false"));

    // Wrong token → 401.
    r = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\nX-POM2-Token: nope\r\n\r\n");
    assert(r.status == 401);

    // Right token → 200.
    r = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\nX-POM2-Token: s3cret\r\n\r\n");
    assert(r.status == 200);
    assert(contains(r.body, "\"ok\":true"));

    // Right token with trailing optional whitespace → still 200. RFC 7230
    // § 3.2 allows OWS on both sides of a field value; only the leading half
    // used to be stripped, so `$TOKEN` with a stray space was a 401 — and
    // one that fed the five-failures brake.
    r = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\nX-POM2-Token: s3cret \r\n\r\n");
    assert(r.status == 200);

    // `Host: localhost` is loopback by specification (RFC 6761 § 6.3: never
    // sent to DNS, so it cannot be rebound) and is what a user types. It
    // used to be refused like any other name, and five refusals armed the
    // 429 brake against the CORRECT client too. Case-insensitive, with or
    // without the port.
    r = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: LocalHost:" + std::to_string(kTestPort) +
        "\r\nX-POM2-Token: s3cret\r\n\r\n");
    assert(r.status == 200);
    // A real name is still refused...
    r = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: evil.invalid\r\nX-POM2-Token: s3cret\r\n\r\n");
    assert(r.status == 401);
    // ...and "localhost." (2026-12-22), right token or not: Safari sends no Sec-Fetch-* there.
    r = oneShot(kTestPort, "GET /status HTTP/1.1\r\nHost: localhost.\r\nX-POM2-Token: s3cret\r\n\r\n");
    assert(r.status == 401 && "Host: localhost. is not a loopback Host");
    // ...and six localhost requests in a row must not lock 127.0.0.1 out.
    for (int i = 0; i < 6; ++i)
        (void)oneShot(kTestPort,
            "GET /status HTTP/1.1\r\nHost: localhost\r\nX-POM2-Token: s3cret\r\n\r\n");
    r = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\nX-POM2-Token: s3cret\r\n\r\n");
    assert(r.status == 200 && "localhost requests must not arm the brake");

    // The configured token is trimmed as the presented header is: a token
    // typed with a stray space or pasted with a newline used to be a
    // permanent 401 (then the 429 brake), however right the client was.
    srv.setAuthToken("  s3cret\n");
    r = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\nX-POM2-Token: s3cret\r\n\r\n");
    assert(r.status == 200 && "a configured token is trimmed like the header");
    // Only whitespace is NO token, exactly as an empty one (and logged).
    srv.setAuthToken(" \t ");
    r = oneShot(kTestPort, "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(r.status == 200 && "a whitespace-only token is token-less mode");

    // ...and it is SAID even when the enforced token was already empty: the
    // start-up sets the settings token ("") before the CLI hands over "   ",
    // and the warning used to hang on the trimmed value changing.
    srv.setAuthToken("");
    int whitespaceWarnings = 0;
    pom2::log().setSink([](void* user, pom2::LogLevel level, const char* tag,
                           const char* msg) {
        if (level == pom2::LogLevel::Warn && std::string(tag) == "AICtrl" &&
            std::string(msg).find("only whitespace") != std::string::npos)
            ++*static_cast<int*>(user);
    }, &whitespaceWarnings);
    srv.setAuthToken("   ");
    pom2::log().setSink(nullptr, nullptr);
    assert(whitespaceWarnings == 1 && "a whitespace-only token after none is logged");
    // The CLI and the panel judge the token the server enforces.
    assert(pom2::AiControlServer::normalizeToken(" \t\r\n").empty());
    assert(pom2::AiControlServer::normalizeToken("abc                    ") == "abc");

    srv.setAuthToken("");
    std::puts("  auth: OK");
}

void testMemoryRoundtrip(EmulationController& ctrl, pom2::AiControlServer& /*srv*/)
{
    // POST /mem?addr=0x0300 {"data":"AB"} → /mem?addr=0x0300&len=1 reads "AB".
    const std::string writeBody = "{\"data\":\"AB\"}";
    char writeReq[512];
    std::snprintf(writeReq, sizeof(writeReq),
        "POST /mem?addr=0x0300 HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: %zu\r\n\r\n%s",
        writeBody.size(), writeBody.c_str());
    HttpResponse r = oneShot(kTestPort, writeReq);
    assert(r.status == 200);
    assert(contains(r.body, "\"written\":1"));

    // Confirm via direct memory inspection that the byte actually landed
    // through Memory::memWrite (RAM at $0300 is unprotected user space).
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        assert(ctrl.memory().data()[0x0300] == 0xAB);
    }

    r = oneShot(kTestPort,
        "GET /mem?addr=0x0300&len=1 HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(r.status == 200);
    assert(contains(r.body, "\"data\":\"AB\""));

    // Numbers are decimal or 0x-hex, whole tokens (2026-09-17): a leading
    // zero read as OCTAL, so 0768 failed to parse past its 7 and 0300 meant
    // $C0; trailing garbage was dropped.
    r = oneShot(kTestPort,
        "GET /mem?addr=0768&len=1 HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(r.status == 200 && contains(r.body, "\"data\":\"AB\"") &&
           "decimal 0768 is $0300");
    r = oneShot(kTestPort,
        "GET /mem?addr=0x300z&len=1 HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(r.status == 400 && "trailing garbage in addr is refused");
    r = oneShot(kTestPort,
        "POST /mem?addr=0x0300 HTTP/1.1\r\nHost: 127.0.0.1\r\n"
        "Content-Length: 13abc\r\n\r\n{\"data\":\"00\"}");
    assert(r.status == 400 && contains(r.body, "invalid Content-Length"));
    // Refused with the reason, not a bare "malformed request" (and a 411:
    // [B] RFC 9112 § 6.3 last paragraph, RFC 9110 § 15.5.12).
    r = oneShot(kTestPort,
        "POST /mem?addr=0x0300 HTTP/1.1\r\nHost: 127.0.0.1\r\n"
        "Transfer-Encoding: chunked\r\n\r\n0\r\n\r\n");
    assert(r.status == 411 && contains(r.body, "Transfer-Encoding is not supported"));
    r = oneShot(kTestPort, "POST /mem?addr=0x0300 HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                           "Content-Length: 1048577\r\n\r\n");
    assert(r.status == 400 && contains(r.body, "over the 1 MiB limit"));
    r = oneShot(kTestPort, "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Pad: " +
                           std::string(70 * 1024, 'a') + "\r\n\r\n");
    assert(r.status == 400 && contains(r.body, "over 64 KiB"));
    // [B] RFC 9112 § 5.2 (obs-fold → 400) and § 3.2 (two Host lines → 400).
    r = oneShot(kTestPort, "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\nX-A: 1\r\n 2\r\n\r\n");
    assert(r.status == 400 && contains(r.body, "line folding"));
    r = oneShot(kTestPort, "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(r.status == 400 && contains(r.body, "more than one Host"));
    // Methods the endpoints do not implement are a 405: HEAD used to get a
    // full body and DELETE a 200.
    r = oneShot(kTestPort, "HEAD /status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(r.status == 405 && r.body.empty() && contains(r.head, "Allow: GET, POST, OPTIONS"));
    r = oneShot(kTestPort, "DELETE /screen.ppm HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(r.status == 405);
    // The two reads are GET-only like every other read (UI-003): a POST
    // used to be answered with the frame / the status body.
    r = oneShot(kTestPort, "POST /screen.ppm HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                           "Content-Length: 0\r\n\r\n");
    assert(r.status == 405 && contains(r.head, "\r\nAllow: GET, OPTIONS\r\n"));
    r = oneShot(kTestPort, "POST /status HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                           "Content-Length: 0\r\n\r\n");
    assert(r.status == 405 && contains(r.head, "\r\nAllow: GET, OPTIONS\r\n"));
    // [B] RFC 9112 § 5.1 / § 6.3 item 5: whitespace before the colon, and
    // repeated framing headers, are 400s — `Transfer-Encoding : chunked` used to
    // slip past the refusal above and read the body as empty.
    r = oneShot(kTestPort,
        "POST /reset HTTP/1.1\r\nHost: 127.0.0.1\r\n"
        "Transfer-Encoding : chunked\r\n\r\n10\r\n{\"kind\":\"soft\"}\r\n0\r\n\r\n");
    assert(r.status == 400 && "space before the colon hid Transfer-Encoding");
    r = oneShot(kTestPort,
        "POST /mem?addr=0x0300 HTTP/1.1\r\nHost: 127.0.0.1\r\n"
        "Content-Length: 13\r\nContent-Length: 2\r\n\r\n{\"data\":\"00\"}");
    assert(r.status == 400 && contains(r.body, "more than one Content-Length"));
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        assert(ctrl.memory().data()[0x0300] == 0xAB && "…and wrote nothing");
    }
    {
        const std::string badDrive = "{\"drive\":\"1x\",\"path\":\"x.dsk\"}";
        char req[512];
        std::snprintf(req, sizeof(req),
            "POST /disk HTTP/1.1\r\nHost: 127.0.0.1\r\n"
            "Content-Length: %zu\r\n\r\n%s", badDrive.size(), badDrive.c_str());
        r = oneShot(kTestPort, req);
        assert(r.status == 400 && "a malformed drive is refused, not read as 1");
    }

    // The two halves of the endpoint must agree on where a byte goes. The
    // POST used to go through the CPU bus, which under RAMWRT lands in AUX,
    // while the GET reads the raw main array: a 200 that had written nothing
    // the guest's main-bank code could see. `bank=aux` names the other one.
    {
        {
            std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
            ctrl.memory().setIIEMode(true);
            ctrl.memory().memWrite(0xC005, 0);          // RAMWRT on
            ctrl.memory().auxDataMutable()[0x0300] = 0x11;
        }
        const std::string cdBody = "{\"data\":\"CD\"}";
        char cdReq[512];
        std::snprintf(cdReq, sizeof(cdReq),
            "POST /mem?addr=0x0300 HTTP/1.1\r\nHost: 127.0.0.1\r\n"
            "Content-Length: %zu\r\n\r\n%s", cdBody.size(), cdBody.c_str());
        r = oneShot(kTestPort, cdReq);
        assert(r.status == 200 && contains(r.body, "\"bank\":\"main\""));
        r = oneShot(kTestPort,
            "GET /mem?addr=0x0300&len=1 HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
        assert(contains(r.body, "\"data\":\"CD\"") && "POST under RAMWRT must still land in main");
        {
            std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
            assert(ctrl.memory().auxData()[0x0300] == 0x11 && "…and leave aux alone");
        }
        const std::string efBody = "{\"data\":\"EF\"}";
        char efReq[512];
        std::snprintf(efReq, sizeof(efReq),
            "POST /mem?addr=0x0300&bank=aux HTTP/1.1\r\nHost: 127.0.0.1\r\n"
            "Content-Length: %zu\r\n\r\n%s", efBody.size(), efBody.c_str());
        r = oneShot(kTestPort, efReq);
        assert(r.status == 200 && contains(r.body, "\"bank\":\"aux\""));
        {
            std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
            assert(ctrl.memory().auxData()[0x0300] == 0xEF);
            assert(ctrl.memory().data()[0x0300] == 0xCD);
            ctrl.memory().memWrite(0xC004, 0);          // RAMWRT off again
        }
    }

    // The endpoint is a RAM editor.  It must not claim success for writes
    // which Memory::memWrite rejects because $D000-$FFFF is ROM by default.
    const std::string romBody = "{\"data\":\"00\"}";
    char romReq[512];
    std::snprintf(romReq, sizeof(romReq),
        "POST /mem?addr=0xD000 HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: %zu\r\n\r\n%s",
        romBody.size(), romBody.c_str());
    r = oneShot(kTestPort, romReq);
    assert(r.status == 400);

    std::puts("  memory roundtrip: OK");
}

// `\uXXXX` is the ONLY legal JSON spelling of a control character (RFC 8259
// § 7) and what `json.dumps` emits for every non-ASCII byte; it used to be
// left undecoded, so `{"raw":"\u0003"}` typed u,0,0,0,3 at the machine.
void testJsonUnicodeEscapes(EmulationController& /*ctrl*/, pom2::AiControlServer& /*srv*/)
{
    auto post = [](const char* path, const std::string& body) {
        char req[768];
        std::snprintf(req, sizeof(req),
            "POST %s HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: %zu\r\n\r\n%s",
            path, body.size(), body.c_str());
        return oneShot(kTestPort, req);
    };
    HttpResponse r = post("/keyboard", "{\"raw\":\"\\u0003\"}");
    assert(r.status == 200 && contains(r.body, "\"queued\":1"));
    // A typed client's unset field is absent, not the text "null".
    r = post("/keyboard", "{\"text\":\"A\",\"raw\":null}");
    assert(r.status == 200 && contains(r.body, "\"queued\":1"));
    r = post("/keyboard", "{\"text\":\"A\\u000DB\"}");
    assert(r.status == 200 && contains(r.body, "\"queued\":3"));
    // The escape must not smuggle a `..` past the path checks.
    r = post("/disk", "{\"path\":\"\\u002E\\u002E/etc/passwd\"}");
    assert(r.status != 200);
    std::puts("  JSON \\uXXXX escapes: OK");
}

// A bay with nothing in it is not an eject: it used to answer 200 and then
// clear the rewind ring — a request that moved no medium destroyed the
// user's whole time-travel history.
void testEjectEmptyBay(EmulationController& ctrl, pom2::AiControlServer& srv, Apple2Display& display)
{
    DiskIICard card(6);
    srv.attach(&ctrl, &display, &card);
    const std::string body = "{\"drive\":0}";
    char req[512];
    std::snprintf(req, sizeof(req),
        "POST /eject HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: %zu\r\n\r\n%s",
        body.size(), body.c_str());
    const HttpResponse r = oneShot(kTestPort, req);
    assert(r.status == 400 && contains(r.body, "holds no medium"));
    srv.attach(&ctrl, &display, nullptr);
    std::puts("  eject of an empty bay is refused: OK");
}

// One image, one drive (bug hunt 2026-09-16). The handler drives the two
// mount phases itself, so it did not get pom2::mountDiskII's refusal: an agent
// inserting the disk already in drive 1 into drive 2 made two copies that
// each wrote their own view of the disk back into one file.
void testDuplicateDiskInsertRefused(EmulationController& ctrl, pom2::AiControlServer& srv,
                                    Apple2Display& display)
{
    // The handler only takes paths under the working directory.
    const std::string name = "pom2_ai_duplicate_insert.dsk";
    {
        std::FILE* f = std::fopen(name.c_str(), "wb");
        assert(f);
        const std::vector<char> zeros(143360, 0);
        std::fwrite(zeros.data(), 1, zeros.size(), f);
        std::fclose(f);
    }
    DiskIICard* card = nullptr;
    {
        // ON the bus: the refusal looks at what the machine has mounted.
        auto st = ctrl.lockState();
        st.memory().slotBus().plug(6, std::make_unique<DiskIICard>(6));
        card = dynamic_cast<DiskIICard*>(st.memory().slotBus().peripheral(6));
    }
    assert(card);
    srv.attach(&ctrl, &display, card);
    auto insert = [&](int drive) {
        const std::string body = "{\"drive\":" + std::to_string(drive) +
                                 ",\"path\":\"" + name + "\"}";
        char req[768];
        std::snprintf(req, sizeof(req),
            "POST /disk HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: %zu\r\n\r\n%s",
            body.size(), body.c_str());
        return oneShot(kTestPort, req);
    };
    HttpResponse r = insert(0);
    assert(r.status == 200);
    r = insert(1);
    assert(r.status == 409 && contains(r.body, "already mounted") &&
           "the image in drive 1 was inserted again in drive 2");
    {
        auto st = ctrl.lockState();
        assert(!card->isDiskLoaded(1) && "the refused insert still mounted something");
    }
    r = insert(0);
    assert(r.status == 200 && "re-inserting a disk into its own drive was refused");

    srv.attach(&ctrl, &display, nullptr);
    {
        auto st = ctrl.lockState();
        st.memory().slotBus().unplug(6);
    }
    std::remove(name.c_str());
    std::puts("  a disk already in one drive is refused in the other: OK");
}

void testReset(EmulationController& /*ctrl*/, pom2::AiControlServer& srv)
{
    const std::string body = "{\"kind\":\"hard\"}";
    char req[512];
    std::snprintf(req, sizeof(req),
        "POST /reset HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "Content-Length: %zu\r\n\r\n%s", body.size(), body.c_str());
    const HttpResponse r = oneShot(kTestPort, req);
    assert(r.status == 200);
    assert(contains(r.body, "\"kind\":\"hard\""));
    // A body with no readable "kind" is refused, not read as "hard" (bug
    // hunt 2026-10-23: single-quoted JSON hard-reset and answered 200).
    for (const std::string bad : {"{'kind':'soft'}", "kind=soft"}) {
        std::snprintf(req, sizeof(req),
            "POST /reset HTTP/1.1\r\nHost: 127.0.0.1\r\n"
            "Content-Length: %zu\r\n\r\n%s", bad.size(), bad.c_str());
        assert(oneShot(kTestPort, req).status == 400);
    }
    // No body at all is still the documented default.
    assert(oneShot(kTestPort,
        "POST /reset HTTP/1.1\r\nHost: 127.0.0.1\r\n"
        "Content-Length: 0\r\n\r\n").status == 200);
    // A body sent WITHOUT Content-Length used to be read as empty: a soft
    // reset ran as the default HARD one and answered 200. Refused now.
    {
        const HttpResponse noLength = oneShot(kTestPort,
            "POST /reset HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n{\"kind\":\"soft\"}");
        assert(noLength.status == 411 && contains(noLength.body, "Content-Length"));
        // ...and when the body comes in a second write, after the headers
        // have been read: that one used to pass as the default HARD reset.
        // The server tells the test when it has consumed the headers and
        // begun waiting, and the window is long enough for any runner, so
        // the body is a second read every time — never one read with the
        // headers (which passed against the old code too) nor too late.
        std::mutex waitMtx;
        std::condition_variable waitCv;
        int waits = 0;
        srv.setLateBodyWait(30000, [&] {
            { std::lock_guard<std::mutex> lk(waitMtx); ++waits; }
            waitCv.notify_all();
        });
        const int fd = connectLoopback(kTestPort);
        assert(fd >= 0 && "loopback connect failed");
        bool sent = sendAll(fd, "POST /reset HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
        {
            std::unique_lock<std::mutex> lk(waitMtx);
            const bool waiting = waitCv.wait_for(lk, std::chrono::seconds(60), [&] { return waits > 0; });
            assert(waiting && "the server never waited for a late body");
            (void)waiting;
        }
        sent = sendAll(fd, "{\"kind\":\"soft\"}") && sent;
        assert(sent && "send failed");
        const HttpResponse late = parseResponse(drainAll(fd));
        ::close(fd);
        srv.setLateBodyWait(pom2::AiControlServer::kLateBodyWaitMs);
        assert(late.status == 411 && contains(late.body, "Content-Length"));
        std::lock_guard<std::mutex> lk(waitMtx);
        assert(waits == 1 && "one wait, for the one request without a length");
    }
    // A bare CRLF after the headers is not a body.
    assert(oneShot(kTestPort,
        "POST /reset HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n\r\n").status == 200);
    // Nor is a second, PIPELINED request in the same packet: the first still
    // gets its own answer (the check used to make a GET's reply a 400).
    {
        const HttpResponse piped = oneShot(kTestPort,
            "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"
            "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
        assert(piped.status == 200 && contains(piped.body, "\"ok\":true"));
        assert(oneShot(kTestPort,
            "POST /reset HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"
            "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n").status == 200);
        // A body-less method followed by stray bytes is answered too: only
        // a method that carries a body can have its body misread.
        assert(oneShot(kTestPort,
            "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n{\"x\":1}").status == 200);
    }
    std::puts("  reset: OK");
}

// ─── /snapshot path-safety regression gate ───────────────────────────────
// AiControlServer canonicalises caller-supplied paths and requires them
// to stay under the emulator's working directory before opening / writing
// the file. This pins the rejection branch: a compromised agent (or a
// browser hijacked via DNS rebinding into the localhost listener) must
// not be able to read or overwrite arbitrary host files via /snapshot.
// The /disk path uses the same helper but requires a plugged DiskIICard,
// which the test fixture intentionally leaves out — exercising the
// snapshot path covers the shared code.
void testSnapshotPathSafety(EmulationController& /*ctrl*/, pom2::AiControlServer& /*srv*/)
{
    auto post = [](const std::string& target, const std::string& body) {
        char req[1024];
        std::snprintf(req, sizeof(req),
            "POST %s HTTP/1.1\r\n"
            "Host: 127.0.0.1\r\n"
            "Content-Type: application/json\r\n"
            "Content-Length: %zu\r\n\r\n%s",
            target.c_str(), body.size(), body.c_str());
        return oneShot(kTestPort, req);
    };

    // /snapshot/save now requires a `.pom2snap` extension so an agent can't
    // overwrite unrelated files (ROMs, configs, disk images) inside cwd. A
    // path with a wrong extension → 400 before path-safety even runs.
    HttpResponse rExt = post("/snapshot/save",
        "{\"path\":\"roms/apple2e.rom\"}");
    assert(rExt.status == 400);
    assert(contains(rExt.body, ".pom2snap"));

    // /snapshot/save with an absolute path outside cwd → 403 rejected.
    // /etc exists on every Linux host so weakly_canonical resolves cleanly;
    // the cwd prefix check is what must fire (after the extension gate).
    HttpResponse r = post("/snapshot/save",
        "{\"path\":\"/etc/pom2_should_never_write_here.pom2snap\"}");
    assert(r.status == 403);
    assert(contains(r.body, "path rejected"));

    // /snapshot/load on the same kind of path → 403. Load keeps the
    // permissive any-extension policy (it can't damage anything — only
    // reads, and the magic-byte check rejects non-snapshots).
    r = post("/snapshot/load", "{\"path\":\"/etc/passwd\"}");
    assert(r.status == 403);

    // /snapshot/load on a non-existent file under cwd → 403 (mustExist
    // branch — weakly_canonical succeeds but is_regular_file fails).
    r = post("/snapshot/load",
        "{\"path\":\"this_file_does_not_exist_pom2.pom2snap\"}");
    assert(r.status == 403);

    // Happy path: a relative `.pom2snap` path under cwd is accepted. Save,
    // observe the file landed, clean up. Verifies the path-safety guard
    // isn't over-rejecting and that the canonical path is what the
    // response reports.
    namespace fs = std::filesystem;
    const std::string relName = "test_path_safety_snapshot.pom2snap";
    const fs::path expected = fs::weakly_canonical(fs::current_path() / relName);
    fs::remove(expected);   // best-effort cleanup from a prior aborted run
    r = post("/snapshot/save", "{\"path\":\"" + relName + "\"}");
    assert(r.status == 200);
    assert(fs::exists(expected));
    assert(contains(r.body, expected.string()));
    fs::remove(expected);

    // R4-#3: a symlink under cwd whose target is OUTSIDE cwd must be
    // rejected for save — weakly_canonical returns it lexically (inside
    // cwd) but ofstream would follow it out of the jail. Use `.pom2snap`
    // so the extension gate doesn't pre-empt the symlink check.
    {
        const fs::path outside =
            pom2test::tempDir() / "pom2_symlink_escape_target.pom2snap";
        const std::string linkName = "pom2_evil_link.pom2snap";
        const fs::path link = fs::current_path() / linkName;
        std::error_code ec;
        fs::remove(outside, ec);
        fs::remove(link, ec);
        fs::create_symlink(outside, link, ec);
        if (!ec) {                       // skip if the platform lacks symlinks
            HttpResponse rs = post("/snapshot/save",
                "{\"path\":\"" + linkName + "\"}");
            assert(rs.status == 403);
            assert(!fs::exists(outside)); // nothing written through the link
            fs::remove(link, ec);
            fs::remove(outside, ec);
        }
    }

    // An embedded NUL splits the check from the write: every guard here runs
    // on a std::string (which holds the NUL) while the write underneath goes
    // through c_str() (which stops at it). So
    // `"roms/apple2e.rom\0.pom2snap"` passed the ".pom2snap" extension gate
    // and the file that got the snapshot bytes was the ROM.
    // (Bug hunt 2026-09-06 #H3.)
    {
        std::string body = "{\"path\":\"roms/apple2e.rom";
        body.push_back('\0');
        body += ".pom2snap\"}";
        const std::string req =
            "POST /snapshot/save HTTP/1.1\r\nHost: 127.0.0.1\r\n"
            "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        const HttpResponse rn = oneShot(kTestPort, req);
        assert(rn.status == 400);
        assert(contains(rn.body, "control byte"));
    }

#ifndef _WIN32
    // A launch directory at or above the user's home is no jail: a Finder
    // launch runs from `/`, an AppImage desktop launch from $HOME, and
    // "under cwd" then let /snapshot/save write anywhere the user can.
    {
        const char* oldHome = std::getenv("HOME");
        const std::string saved = oldHome ? oldHome : "";
        for (const fs::path& home : { fs::current_path(), fs::current_path() / "sub" }) {
            ::setenv("HOME", home.string().c_str(), 1);
            const fs::path target = fs::weakly_canonical(fs::current_path() / relName);
            HttpResponse rh = post("/snapshot/save", "{\"path\":\"" + relName + "\"}");
            assert(rh.status == 403 && "cwd at or above $HOME is not a jail");
            assert(!fs::exists(target));
        }
        if (oldHome) ::setenv("HOME", saved.c_str(), 1); else ::unsetenv("HOME");
    }
#endif

    std::puts("  snapshot path-safety: OK");
}

void testNotFoundAndMethod(EmulationController& /*ctrl*/, pom2::AiControlServer& /*srv*/)
{
    HttpResponse r = oneShot(kTestPort,
        "GET /nope HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(r.status == 404);

    // /reset rejects GET.
    r = oneShot(kTestPort,
        "GET /reset HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(r.status == 405);
    std::puts("  not-found/method: OK");
}

void testSpeed(EmulationController& ctrl, pom2::AiControlServer& /*srv*/)
{
    const std::string body = "{\"preset\":\"2x\"}";
    char req[512];
    std::snprintf(req, sizeof(req),
        "POST /speed HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "Content-Length: %zu\r\n\r\n%s", body.size(), body.c_str());
    const HttpResponse r = oneShot(kTestPort, req);
    assert(r.status == 200);
    assert(ctrl.getCyclesPerFrame() == 2 * POM2_TIMING_NTSC.cyclesPerFrame);

    // `payload`, not `body`: the enclosing scope already has a `body` and
    // shadowing it here made the lambda read as if it reused that one.
    auto postSpeed = [](const std::string& payload) {
        char rq[512];
        std::snprintf(rq, sizeof(rq),
            "POST /speed HTTP/1.1\r\nHost: 127.0.0.1\r\n"
            "Content-Length: %zu\r\n\r\n%s",
            payload.size(), payload.c_str());
        return oneShot(kTestPort, rq);
    };

    // R4-#1: out-of-range cycles_per_frame is REJECTED, not cast to a
    // garbage int that freezes/pauses the emulator. State stays unchanged.
    HttpResponse rr = postSpeed("{\"cycles_per_frame\":9999999999}");
    assert(rr.status == 400);
    assert(ctrl.getCyclesPerFrame() == 2 * POM2_TIMING_NTSC.cyclesPerFrame);
    rr = postSpeed("{\"cycles_per_frame\":0}");
    assert(rr.status == 400);
    rr = postSpeed("{\"preset\":\"8x\"}");
    assert(rr.status == 200 && ctrl.getCyclesPerFrame() == 8 * POM2_TIMING_NTSC.cyclesPerFrame);
    // A valid in-range value is accepted.
    rr = postSpeed("{\"cycles_per_frame\":50000}");
    assert(rr.status == 200 && ctrl.getCyclesPerFrame() == 50000);

    // R4-#2: jsonGetString must match the key at an object-key position, not
    // inside another field's VALUE. "label"'s value is the quoted string
    // "cycles_per_frame"; the real numeric field must still be found.
    rr = postSpeed("{\"label\":\"cycles_per_frame\",\"cycles_per_frame\":17045}");
    assert(rr.status == 200 && ctrl.getCyclesPerFrame() == 17045);

    std::puts("  speed: OK");
}

void testScreenText(EmulationController& ctrl, pom2::AiControlServer& srv,
                    Apple2Display& display)
{
    // RAM text remains available with no renderer attached.
    srv.attach(&ctrl, nullptr, nullptr);
    {
        auto st = ctrl.lockState();
        auto& m = st.memory();
        m.resetSoftSwitches();
        for (uint16_t a = 0x400; a < 0x800; ++a) m.memWrite(a, 0xA0);
        m.memWrite(0x400, 0xA2); // quote
        m.memWrite(0x401, 0xDC); // backslash
    }
    auto r = oneShot(kTestPort,
        "GET /screen/text HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(r.status == 200);
    assert(r.body.find("\"source\":\"apple_text_memory\"") != std::string::npos);
    assert(r.body.find("\"columns\":40") != std::string::npos);
    assert(r.body.find("\"rows\":24") != std::string::npos);
    assert(r.body.find("\"first_row\":0") != std::string::npos);
    assert(r.body.find("\"page\":1") != std::string::npos);
    const std::string escaped = std::string("\"text\":\"") + "\\\"" + "\\\\" + "\\n";
    assert(r.body.find(escaped) != std::string::npos);
    assert(r.body.find('\n') == std::string::npos); // newlines are escaped
    r = oneShot(kTestPort,
        "POST /screen/text HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0\r\n\r\n");
    assert(r.status == 405 && contains(r.head, "\r\nAllow: GET, OPTIONS\r\n"));
    {
        auto st = ctrl.lockState();
        st.memory().memWrite(0xC050, 0);
        st.memory().memWrite(0xC052, 0);
    }
    r = oneShot(kTestPort,
        "GET /screen/text HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(r.status == 200 && r.body.find("\"text\":\"\"") != std::string::npos);
    assert(r.body.find("\"rows\":0") != std::string::npos);
    srv.attach(&ctrl, &display, nullptr);
    std::puts("  screen text: OK");
}

// Regression: applyProfile() / restartEmulationFromSettings() rebuild the
// machine with stop()…tear down cards…start() while the CPU worker thread
// is ALREADY running. start() then can't re-spawn the thread, so it must
// re-arm the run mode itself — otherwise the machine stays Stopped after a
// profile or slot-config switch and freezes on an uncleared ("@"-tile
// garbage) text page. Because a saved non-default profile auto-applies on
// startup, that surfaced as "the emulator doesn't boot on launch". Pin that
// start() resumes Running on BOTH the cold path (no worker yet) and the hot
// path (worker already live) that the profile switch actually hits.
void testMcp(EmulationController& ctrl, pom2::AiControlServer& srv, Apple2Display& display)
{
    auto post=[](std::string body,std::string extra="") {
        return oneShot(kTestPort,"POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\n"+extra+
                       "Content-Type: application/json\r\nContent-Length: "+std::to_string(body.size())+"\r\n\r\n"+body);
    };
    const std::string list=R"({"jsonrpc":"2.0","id":"a","method":"tools/list"})";
    srv.setAuthToken("test-mcp-access-token");
    assert(post(list).status==401);
    srv.setAuthToken("");
    assert(post(list,"Origin: https://example.invalid\r\n").status==401);
    assert(contains(post(list).body,"run_until"));
    assert(contains(post(R"({"jsonrpc":"2.0","method":"initialize","params":{"protocolVersion":"2025-11-25"},"id":2})").body,"serverInfo"));
    const std::string modern=R"({"jsonrpc":"2.0","id":9,"method":"server/discover","params":{"_meta":{"io.modelcontextprotocol/protocolVersion":"2026-07-28","io.modelcontextprotocol/clientInfo":{"name":"pom2","version":"1"},"io.modelcontextprotocol/clientCapabilities":{}}}})";
    assert(post(modern).status==400);
    assert(contains(post(modern,"MCP-Protocol-Version: 2026-07-28\r\nMcp-Method: server/discover\r\n").body,"supportedVersions"));
    auto call=[&](std::string tool,std::string args="{}") {
        auto r=post(R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":")"+tool+R"(","arguments":)"+args+"}}");
        if (!contains(r.body,"\"isError\":false")) std::fprintf(stderr,"%s: %s\n",tool.c_str(),r.body.c_str());
        assert(r.status==200 && contains(r.body,"\"isError\":false"));
        return r.body;
    };
    {
        auto st=ctrl.lockState();
        st.memory().resetSoftSwitches();
        st.memory().setIIEMode(true);
    }
    const std::string dbg="pom2_test_"+std::to_string(kTestPort)+".dbg";
    std::ofstream(dbg)<<"version\tmajor=2,minor=0\n"
                         "sym\tid=0,name=\"entry\",addrsize=absolute,scope=0,val=0x300,type=lab\n";
    assert(contains(call("symbol","{\"path\":\""+dbg+"\",\"symbol\":\"entry\"}"),"768"));
    std::remove(dbg.c_str());
    // Two JSRs separated by a PHA. Bytes above SP also look exactly
    // like a JSR return, but that call was never executed.
    call("write_memory",R"({"addr":768,"data":"200403EA48200A03686060200003"})");
    call("write_memory",R"({"addr":510,"data":"0D03"})");
    call("set_registers",R"({"sp":253,"pc":768})");
    call("track_stack",R"({"enabled":true})");
    call("step"); call("step"); call("step");
    const auto stack=call("stack");
    const auto first=stack.find("pc\\\":773");
    const auto second=stack.find("pc\\\":768");
    assert(first<second && second!=std::string::npos);
    assert(!contains(stack,"pc\\\":779"));
    assert(contains(stack,"slot\\\":249") && contains(stack,"slot\\\":252"));
    call("step");
    assert(!contains(call("stack"),"pc\\\":773"));
    call("step"); call("step");
    assert(!contains(call("stack"),"pc\\\":768"));
    call("track_stack",R"({"enabled":false})");
    call("set_registers",R"({"sp":255})");
    call("write_memory",R"({"addr":768,"data":"EAEAEAEAEAEA4C0603"})");
    call("set_registers",R"({"pc":768})");
    call("watch",R"({"addr":8192,"last":8194,"bank":"aux0","access":"both"})");
    { auto lock=ctrl.lockState(); assert(ctrl.debugger().watchpointCount()==3); }
    call("watch",R"({"addr":8192,"last":8194,"bank":"aux0","access":"none"})");
    call("breakpoint",R"({"addr":769,"bank":"main","condition":"PC == 770"})");
    call("breakpoint",R"({"addr":770,"bank":"main","condition":"PC == 770 && [$300] == $EA"})");
    assert(contains(call("continue"),"\"pc\\\":770"));
    assert(contains(call("registers"),"\"pc\\\":770"));
    assert(contains(call("memory",R"({"addr":768,"len":2})"),"EAEA"));
    assert(contains(call("step"),"\"pc\\\":771"));
    assert(contains(call("step_over"),"\"pc\\\":772"));
    assert(contains(call("run_until",R"({"addr":773,"bank":"main"})"),"\"pc\\\":773"));
    // slot_log names its slot: its schema had only "max", so the route
    // always answered "slot must be 1-7" (bug hunt 2026-12-17).
    call("slot_trace",R"({"slot":6,"enable":1})");
    assert(contains(call("slot_log",R"({"slot":6,"max":4})"),"entries"));
    call("slot_trace",R"({"slot":6,"enable":0})");
    call("breakpoint",R"({"addr":769,"bank":"main","remove":true})");
    call("breakpoint",R"({"addr":770,"bank":"main","remove":true})");
    call("write_memory",R"({"addr":1024,"data":"CFCB"})");
    assert(contains(call("wait_text",R"({"text":"OK","timeout_ms":100})"),"OK"));
    // program_load takes the HTTP route's "bank" (bug hunt 2026-12-16: the
    // schema refused it, so an agent could only load into the CPU mapping).
    {
        const std::string bin="pom2_mcp_"+std::to_string(kTestPort)+".bin";
        std::ofstream(bin,std::ios::binary)<<"\xA5\x5A";
        assert(contains(call("program_load","{\"path\":\""+bin+"\",\"addr\":768,\"bank\":\"aux0\",\"stopped\":true}"),
                        "bank\\\":\\\"aux0"));
        assert(contains(call("memory",R"({"addr":768,"len":2,"bank":"aux"})"),"A55A"));
        std::remove(bin.c_str());
    }
    // A one-sector disk, entered by the built-in Disk II PROM. It speaks
    // two phonemes through VIA1, waits for CB1 twice and prints HI.
    std::string file="pom2_mcp_"+std::to_string(kTestPort)+".dsk";
    const uint8_t boot[]={
        1,0xa9,0xff,0x8d,2,0xc4,0xa9,0xb0,0x8d,12,0xc4, // DDRB, PCR
        0xa2,1,0x8e,0,0xc4,0xa9,0x10,0x2c,13,0xc4,0xf0,0xfb,
        0xca,0x10,0xf3,                                    // DEX, BPL $080D
        0xa9,0xc8,0x8d,0,4,0xa9,0xc9,0x8d,1,4,0x4c,0x24,8
    };
    {
        std::ofstream out(file,std::ios::binary);
        out.write(reinterpret_cast<const char*>(boot),sizeof boot);
        out<<std::string(143360-sizeof boot,'\0');
    }
    {
        auto st=ctrl.lockState();
        auto& m=st.memory();
        m.resetSoftSwitches();
        const uint8_t wait[]={0xa9,0,0x60};
        assert(m.loadRomBytes(wait,sizeof wait,0xfca8));
        auto board=std::make_unique<MockingboardCard>(4,MockingboardCard::Variant::SoundI);
        if (const char* rom=std::getenv("POM2_TEST_SC01A")) assert(board->loadSc01a(rom));
        m.slotBus().plug(4,std::move(board));
        auto d=std::make_unique<DiskIICard>(6);
        srv.attach(&ctrl,&display,d.get());
        m.slotBus().plug(6,std::move(d));
    }
    call("disk","{\"path\":\""+file+"\"}");
    call("set_registers",R"({"pc":50688})");
    call("breakpoint",R"({"addr":2084,"bank":"main"})");
    assert(contains(call("continue",R"({"timeout_ms":4000})"),"\"pc\\\":2084"));
    assert(contains(call("wait_text",R"({"text":"HI","timeout_ms":100})"),"HI"));
    {
        auto st=ctrl.lockState();
        srv.attach(&ctrl,&display,nullptr);
        st.memory().slotBus().unplug(6);
        st.memory().slotBus().unplug(4);
    }
    std::remove(file.c_str());
    std::puts("  MCP debugger: OK");
}

void testStartResumesMode(EmulationController& ctrl)
{
    ctrl.stop();
    assert(ctrl.getMode() == EmulationController::Mode::Stopped);
    ctrl.start();   // cold path: spawns the worker AND arms Running
    assert(ctrl.getMode() == EmulationController::Mode::Running &&
           "start() must resume Running after stop()");
    ctrl.stop();
    assert(ctrl.getMode() == EmulationController::Mode::Stopped);
    ctrl.start();   // hot path: worker already joinable — must STILL arm Running
    assert(ctrl.getMode() == EmulationController::Mode::Running &&
           "start() must resume Running even when the worker is already "
           "live (the applyProfile/restart frozen-on-switch regression)");
    ctrl.stop();    // park again so the worker idles quietly until teardown
    std::puts("  start-resumes-mode: OK");
}

void testStopInterruptsBlockedResponse(pom2::AiControlServer& srv)
{
    // A stop() that does not interrupt waits for the server's send timeout
    // (seconds) every time: one prompt stop is the proof, a slow try is redone.
    bool prompt = false;
    for (int attempt = 0; attempt < 5 && !prompt; ++attempt) {
        if (attempt > 0) {
            kTestPort = startOnFreePort(srv);
            assert(kTestPort != 0);
        }
        const int fd = connectLoopback(kTestPort);
        assert(fd >= 0);
        int tiny = 1024;
        ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &tiny, sizeof(tiny));
        assert(sendAll(fd, "GET /screen.ppm HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"));
        // Deliberately never read the ~600 KiB response. stop() must shutdown
        // the accepted client, not merely the listener, before joining.
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const auto before = std::chrono::steady_clock::now();
        srv.stop();
        prompt = std::chrono::steady_clock::now() - before < std::chrono::seconds(1);
        ::close(fd);
    }
    assert(prompt);
    std::puts("  stop interrupts blocked response: OK");
}
// Stop then Start on the same port after a served connection binds again.
// On Winsock (SO_EXCLUSIVEADDRUSE) that rests on the graceful client close,
// `finishSendingAndDrain` (SocketCompat.h trap 6); here it runs that path.
void testRestartAfterServedConnection(pom2::AiControlServer& srv)
{
    for (int round = 0; round < 2; ++round) {
        const bool rebound = srv.start(kTestPort);
        assert(rebound && "the server could not re-bind its own port");
        (void)rebound;
        assert(oneShot(kTestPort, "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n").status == 200);
        srv.stop();
    }
    std::puts("  restart after a served connection: OK");
}

// Round 10 #3: the CPU section is a fixed 16 bytes (PC2 + 6 regs + cycles8).
// The reader consumes 16 unconditionally, so a CPU section declaring fewer
// bytes must be REJECTED — the old `len>=9` gate processed a short section,
// reading up to 7 bytes past it (garbage cycle counter / CPU mode) from a
// crafted/truncated snapshot reachable over the localhost API.
void testSnapshotCpuSectionGate(EmulationController& /*ctrl*/, pom2::AiControlServer& /*srv*/)
{
    namespace fs = std::filesystem;
    auto post = [](const std::string& target, const std::string& body) {
        char req[1024];
        std::snprintf(req, sizeof(req),
            "POST %s HTTP/1.1\r\nHost: 127.0.0.1\r\n"
            "Content-Type: application/json\r\nContent-Length: %zu\r\n\r\n%s",
            target.c_str(), body.size(), body.c_str());
        return oneShot(kTestPort, req);
    };
    auto getReq = [](const std::string& target) {
        char req[256];
        std::snprintf(req, sizeof(req),
            "GET %s HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", target.c_str());
        return oneShot(kTestPort, req);
    };

    // Craft a snapshot whose CPU section is only 12 bytes (< 16) and encodes a
    // sentinel PC = $1234 in its first two bytes.
    const std::string relName = "test_cpu_section_gate.snap";
    const fs::path path = fs::weakly_canonical(fs::current_path() / relName);
    fs::remove(path);
    {
        pom2::SnapshotWriter w(path.string());
        assert(w.good());
        const uint8_t cpu12[12] = {0x34, 0x12};   // PC lo/hi = $1234; rest zero
        w.writeSection("CPU", cpu12, sizeof(cpu12));
    }

    // Set a known live PC ($0300), then load the crafted file.
    HttpResponse r = post("/cpu", "{\"pc\":768}");
    assert(r.status == 200);
    r = post("/snapshot/load", "{\"path\":\"" + relName + "\"}");
    // 400, not 200: the short CPU section is skipped, which leaves this
    // file with NOTHING restorable — reporting success there was the
    // silent-half-restore bug (fixed 2026-07-30). The endpoint now says
    // so; the important part is still that the machine is untouched.
    assert(r.status == 400);

    // The short CPU section must be SKIPPED → PC stays $0300 (768), NOT the
    // sentinel $1234 (4660). The old gate set PC from the under-length section.
    r = getReq("/cpu");
    assert(r.status == 200);
    assert(contains(r.body, "\"pc\":768") &&
           "short CPU section must be skipped (PC unchanged)");
    assert(!contains(r.body, "\"pc\":4660") &&
           "short CPU section must NOT set PC past its declared length");

    fs::remove(path);
    std::puts("  snapshot CPU-section gate: OK");
}

// POST /cpu must honour a/x/y/p/sp as well as pc — the M6502 setters exist
// (M6502.h:133-137, added for snapshot restore) but the endpoint used to
// silently ignore everything except pc.
void testCpuRegisterSet(EmulationController& /*ctrl*/, pom2::AiControlServer& /*srv*/)
{
    auto post = [](const std::string& target, const std::string& body) {
        char req[1024];
        std::snprintf(req, sizeof(req),
            "POST %s HTTP/1.1\r\nHost: 127.0.0.1\r\n"
            "Content-Type: application/json\r\nContent-Length: %zu\r\n\r\n%s",
            target.c_str(), body.size(), body.c_str());
        return oneShot(kTestPort, req);
    };

    HttpResponse r = post("/cpu",
        "{\"pc\":4096,\"a\":17,\"x\":34,\"y\":51,\"p\":52,\"sp\":253}");
    assert(r.status == 200);
    assert(post("/cpu", "{\"PC\":768}").status == 400);   // no register named
    assert(post("/cpu", "pc=768").status == 400);

    r = oneShot(kTestPort, "GET /cpu HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(r.status == 200);
    assert(contains(r.body, "\"pc\":4096"));
    assert(contains(r.body, "\"a\":17"));
    assert(contains(r.body, "\"x\":34"));
    assert(contains(r.body, "\"y\":51"));
    assert(contains(r.body, "\"p\":52"));
    assert(contains(r.body, "\"sp\":253"));

    // A present empty integer is invalid: reject the whole request before
    // applying its otherwise valid register update.
    r = post("/cpu", R"({"a":99,"pc":""})");
    assert(r.status == 400);
    r = oneShot(kTestPort, "GET /cpu HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(contains(r.body, "\"pc\":4096"));
    assert(contains(r.body, "\"a\":17"));

    // Escaped object keys are equivalent to their plain JSON spelling.
    r = post("/cpu", R"({"\u0070\u0063":8192})");
    assert(r.status == 200);
    r = oneShot(kTestPort, "GET /cpu HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(contains(r.body, "\"pc\":8192"));

    // Partial update: only the supplied keys change.
    r = post("/cpu", "{\"a\":255}");
    assert(r.status == 200);
    r = oneShot(kTestPort, "GET /cpu HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(contains(r.body, "\"a\":255"));
    assert(contains(r.body, "\"x\":34"));
    assert(contains(r.body, "\"sp\":253"));

    // LONG_MIN was the "absent" sentinel: it skipped the range check and
    // answered 200 (bug hunt 2026-12-08).
    r = post("/cpu", R"({"a":-9223372036854775808})");
    assert(r.status == 400);

    std::puts("  cpu register set: OK");
}

// A profile switch or slot rebuild takes the state lock several times with
// the rebuild gate up. A write landing between two of them was wiped by the
// rebuild's reset behind a 200, and a snapshot was restored onto a
// half-switched machine after an identity check against the OLD machine
// (bug hunt 2026-12-08). All three writes now answer 409 and change nothing.
void testRebuildGateRefusesWrites(EmulationController& ctrl)
{
    namespace fs = std::filesystem;
    auto post = [](const std::string& target, const std::string& body) {
        char req[1024];
        std::snprintf(req, sizeof(req),
            "POST %s HTTP/1.1\r\nHost: 127.0.0.1\r\n"
            "Content-Type: application/json\r\nContent-Length: %zu\r\n\r\n%s",
            target.c_str(), body.size(), body.c_str());
        return oneShot(kTestPort, req);
    };
    const std::string relName = "test_rebuild_gate.snap";
    const fs::path path = fs::weakly_canonical(fs::current_path() / relName);
    fs::remove(path);
    {
        pom2::SnapshotWriter w(path.string());
        assert(w.good());
        const uint8_t cpu12[12] = {0x34, 0x12};
        w.writeSection("CPU", cpu12, sizeof(cpu12));
    }

    HttpResponse r = post("/cpu", "{\"pc\":768,\"a\":1}");
    assert(r.status == 200);
    r = post("/mem?addr=0x0310", "{\"data\":\"5A\"}");
    assert(r.status == 200);

    ctrl.beginMachineRebuild();
    r = post("/cpu", "{\"pc\":4660,\"a\":2}");
    assert(r.status == 409);
    r = post("/mem?addr=0x0310", "{\"data\":\"A5\"}");
    assert(r.status == 409);
    r = post("/snapshot/load", "{\"path\":\"" + relName + "\"}");
    assert(r.status == 409);
    // Nor does a save capture the machine between two steps of the rebuild.
    r = post("/snapshot/save", "{\"path\":\"test_rebuild_gate.pom2snap\"}");
    assert(r.status == 409 && !fs::exists("test_rebuild_gate.pom2snap"));
    r = post("/session/save", "{\"path\":\"test_rebuild_gate.pom2session\"}");
    assert(r.status == 409 && !fs::exists("test_rebuild_gate.pom2session"));
    ctrl.endMachineRebuild();

    r = oneShot(kTestPort, "GET /cpu HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(contains(r.body, "\"pc\":768"));
    assert(contains(r.body, "\"a\":1"));
    {
        auto st = ctrl.lockState();
        assert(st.memory().memRead(0x0310) == 0x5A);
    }
    // The gate down, the same writes land again.
    r = post("/mem?addr=0x0310", "{\"data\":\"A5\"}");
    assert(r.status == 200);
    fs::remove(path);
    std::puts("  rebuild gate refuses writes: OK");
}

// Pins the POST /mouse endpoint: card lookup via the SlotBus, the 8-bit
// running counter (mirrors MainWindow::onMouseMove), ±127 per-call clamp,
// absolute set, reset, the GUI's shared counter, and the 503/405 shapes. This is the headless
// driver used to verify mouse apps end-to-end (it closed the "X stuck" item).
void testMouseEndpoint(EmulationController& ctrl, pom2::AiControlServer& /*srv*/)
{
    auto postMouse = [](const std::string& body) {
        char req[512];
        std::snprintf(req, sizeof(req),
            "POST /mouse HTTP/1.1\r\nHost: 127.0.0.1\r\n"
            "Content-Type: application/json\r\nContent-Length: %zu\r\n\r\n%s",
            body.size(), body.c_str());
        return oneShot(kTestPort, req);
    };

    // No Mouse Card plugged yet → 503.
    HttpResponse r = postMouse("{\"dx\":1}");
    assert(r.status == 503 && contains(r.body, "no Mouse Card"));

    // Plug a Mouse Card in slot 4. No ROMs needed: the endpoint finds it via
    // the SlotBus and calls setHostMouse, which just stores the host position.
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        ctrl.memory().slotBus().plug(4, std::make_unique<MouseCard>(4));
    }

    // GET is rejected (POST only).
    r = oneShot(kTestPort, "GET /mouse HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(r.status == 405 && contains(r.head, "\r\nAllow: POST, OPTIONS\r\n"));

    // Relative deltas accumulate into an 8-bit running counter; the response
    // echoes the counter and the slot the card was found in.
    r = postMouse("{\"dx\":40,\"dy\":10}");
    assert(r.status == 200);
    assert(contains(r.body, "\"x\":40") && contains(r.body, "\"y\":10"));
    assert(contains(r.body, "\"slot\":4"));
    r = postMouse("{\"dx\":40,\"dy\":10}");
    assert(contains(r.body, "\"x\":80") && contains(r.body, "\"y\":20"));

    // Per-call delta clamps to +127 (MCU 8-bit signed wrap window): 80+127=207.
    r = postMouse("{\"dx\":999}");
    assert(contains(r.body, "\"x\":207"));

    // Absolute set overrides the accumulator; button flag echoes.
    r = postMouse("{\"x\":12,\"y\":34,\"btn\":1}");
    assert(contains(r.body, "\"x\":12") && contains(r.body, "\"y\":34"));
    assert(contains(r.body, "\"btn\":1"));

    // reset pushes nothing: it used to zero a private counter and push it,
    // moving the cursor by -counter (bug hunt 2026-11-07).
    r = postMouse("{\"reset\":1}");
    assert(contains(r.body, "\"x\":12") && contains(r.body, "\"y\":34"));

    // Send the GUI move through the controller, as the real GUI does.
    // The API must continue from that position and keep the held button.
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        assert(ctrl.routeHostMouseLocked(100, 34, true) == 1);
    }
    r = postMouse("{\"dx\":1}");
    assert(contains(r.body, "\"x\":101") && contains(r.body, "\"y\":34"));

    assert(contains(r.body, "\"btn\":1"));
    std::puts("  mouse: OK");
}


// ─── S4: the token was a secret, not a fence ─────────────────────────────
//
// Three separate holes, all in `checkAuth` and its response headers:
//
//   * The Host check (the DNS-rebinding fence) applied ONLY to the
//     token-less branch. Configuring a token therefore made the server LESS
//     safe: a page that had the secret was let straight in from
//     attacker.invalid.
//   * Every response carried `Access-Control-Allow-Origin: *` and the
//     preflight advertised `X-POM2-Token`, so any page could read every
//     answer cross-origin — which is what turns a guess into an oracle.
//   * `operator==` on the token, no rate limit, no length floor: a
//     human-typed secret was grindable at connection speed.
void testAuthHardening(EmulationController& /*ctrl*/, pom2::AiControlServer& srv)
{
    srv.setAuthToken("correct-horse-battery");

    // The right token from a REBOUND ORIGIN is still refused: Host names a
    // host that is not the loopback address, so the request came from a page
    // that resolved a name, not from a native client that dialled 127.0.0.1.
    HttpResponse r = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: attacker.invalid\r\n"
        "X-POM2-Token: correct-horse-battery\r\n\r\n");
    assert(r.status == 401);

    // Same token, loopback Host → 200. (Belt and braces: this is what proves
    // the assertion above is about the Host and not about the token.)
    r = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1:1\r\n"
        "X-POM2-Token: correct-horse-battery\r\n\r\n");
    assert(r.status == 200);

    // No CORS headers, anywhere — not on a success, not on a rejection.
    std::string raw = oneShotRaw(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n"
        "X-POM2-Token: correct-horse-battery\r\n\r\n");
    assert(!contains(raw, "Access-Control-Allow-Origin"));
    raw = oneShotRaw(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\nX-POM2-Token: no\r\n\r\n");
    assert(!contains(raw, "Access-Control-Allow-Origin"));

    // OPTIONS still answers 204 (a client may probe the method set) but no
    // longer hands a browser permission to send the token header.
    raw = oneShotRaw(kTestPort,
        "OPTIONS /status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(contains(raw, "204 No Content"));
    assert(!contains(raw, "Access-Control-Allow-Origin"));
    assert(!contains(raw, "Access-Control-Allow-Headers"));

    // Six wrong tokens inside the window: the first five are 401s, and the
    // sixth request lands in the penalty box with a 429 — WITHOUT the server
    // having compared anything, so a grinder learns nothing from it.
    // Re-arm first: the rejections above are real failures and already count
    // against the window. The window is 5 s of wall clock: a try the host
    // stretched past it says nothing and is made again.
    bool insideWindow = false;
    for (int attempt = 0; attempt < 10 && !insideWindow; ++attempt) {
        srv.setAuthToken("correct-horse-battery");
        const auto t0 = std::chrono::steady_clock::now();
        int last = 0;
        for (int i = 0; i < 6; ++i) {
            const HttpResponse rr = oneShot(kTestPort,
                "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                "X-POM2-Token: guess\r\n\r\n");
            last = rr.status;
            if (i < 5) assert(rr.status == 401);
        }
        // Even the RIGHT token is refused while the box is armed.
        r = oneShot(kTestPort,
            "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n"
            "X-POM2-Token: correct-horse-battery\r\n\r\n");
        insideWindow = std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(4500);
        if (insideWindow) assert(last == 429 && r.status == 429);
    }
    assert(insideWindow && "seven requests never fitted in the 5 s window");

    // Setting a token is an operator action and clears the box — otherwise
    // fixing a typo in the panel locks the operator out of their own machine.
    srv.setAuthToken("correct-horse-battery");
    r = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n"
        "X-POM2-Token: correct-horse-battery\r\n\r\n");
    assert(r.status == 200);

    // A web page cannot arm the box (2026-09-17). Browser requests carry
    // Origin, and a rebound one carries a foreign Host: both are refused by
    // policy, and counting them let any open page keep the agent at 429.
    for (int i = 0; i < 12; ++i) {
        const HttpResponse rr = oneShot(kTestPort, (i % 3 == 1)
            ? "POST /reset HTTP/1.1\r\nHost: 127.0.0.1\r\n"
              "Origin: https://attacker.invalid\r\nContent-Length: 0\r\n\r\n"
            : (i % 3 == 2)
            // An <img src> from any page: no Origin, real loopback Host.
            ? "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n"
              "Sec-Fetch-Site: cross-site\r\nSec-Fetch-Mode: no-cors\r\n\r\n"
            : "GET /status HTTP/1.1\r\nHost: attacker.invalid\r\n\r\n");
        assert(rr.status == 401);
    }
    r = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n"
        "X-POM2-Token: correct-horse-battery\r\n\r\n");
    assert(r.status == 200 && "a web page's refused requests armed the brake");
    // Safari's `<img src="http://localhost.:PORT/status">`: no Origin, no Sec-Fetch-*,
    // no token, a Host refused (2026-12-22). Only a token on a loopback Host is a guess.
    for (int i = 0; i < 6; ++i)
        assert(oneShot(kTestPort, "GET /status HTTP/1.1\r\nHost: localhost.:" +
                       std::to_string(kTestPort) + "\r\n\r\n").status == 401);
    r = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n"
        "X-POM2-Token: correct-horse-battery\r\n\r\n");
    assert(r.status == 200 && "token-less refusals armed the brake");

    // ...and a browser-marked request cannot SUCCEED either. It is not
    // counted (above), so if the right token still got a 200 a native caller
    // adding `Sec-Fetch-Site: none` had an unbraked guessing oracle.
    r = oneShot(kTestPort,
        "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\nSec-Fetch-Site: none\r\n"
        "X-POM2-Token: correct-horse-battery\r\n\r\n");
    assert(r.status == 401 && "a browser-marked request with the token got in");

    // The generator the panel's button calls: long enough to be worth having.
    const std::string gen = pom2::AiControlServer::generateToken();
    assert(gen.size() >= pom2::AiControlServer::kMinTokenLength);
    assert(gen != pom2::AiControlServer::generateToken());

    srv.setAuthToken("");
    std::puts("  auth hardening (host/CORS/backoff): OK");
}

void testSessionEndpoints(EmulationController& ctrl)
{
    const std::string name = "test_session_api_" + std::to_string(::getpid()) + ".pom2session";
    assert(!std::filesystem::exists(name));
    const auto oldId = ctrl.machineId();
    uint16_t oldPc;
    {
        auto st = ctrl.lockState();
        oldPc = st.cpu().getProgramCounter();
        st.cpu().setProgramCounter(0x1234);
    }
    ctrl.setMachineId(pom2::snapshotMachineId(pom2::SystemProfile::AppleIIPlus));
    auto post = [&](const std::string& path, const std::string& body) {
        return oneShot(kTestPort, "POST " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: " +
                       std::to_string(body.size()) + "\r\n\r\n" + body);
    };
    HttpResponse r = post("/session/save", "{\"path\":\"" + name + "\"}");
    if (r.status != 200) std::fprintf(stderr, "session save: %s\n", r.body.c_str());
    assert(r.status == 200);
    { auto st = ctrl.lockState(); st.cpu().setProgramCounter(0x5678); }
    r = post("/session/load", "{\"path\":\"" + name + "\"}");
    assert(r.status == 200);
    { auto st = ctrl.lockState(); assert(st.cpu().getProgramCounter() == 0x1234); st.cpu().setProgramCounter(oldPc); }
    // The debugger's breakpoints travel with the session (SessionDebugger.h):
    // an occupied debugger is kept unless the request says "replace".
    {
        auto st = ctrl.lockState(); (void)st;
        ctrl.debugger().addBreakpoint(0xBEEF);
        ctrl.syncDebugHook();
    }
    r = post("/session/save", "{\"path\":\"" + name + "\"}");
    assert(r.status == 200);
    {
        auto st = ctrl.lockState(); (void)st;
        ctrl.debugger().clearBreakpoints();
        ctrl.debugger().addBreakpoint(0xCAFE);
        ctrl.syncDebugHook();
    }
    r = post("/session/load", "{\"path\":\"" + name + "\"}");
    assert(r.status == 200 && contains(r.body, "\"notes\":[") && contains(r.body, "kept its own"));
    { auto st = ctrl.lockState(); (void)st; assert(ctrl.debugger().hasBreakpoint(0xCAFE) &&
                                                  !ctrl.debugger().hasBreakpoint(0xBEEF)); }
    r = post("/session/load", "{\"path\":\"" + name + "\",\"debugger\":\"replace\"}");
    assert(r.status == 200 && contains(r.body, "restored"));
    { auto st = ctrl.lockState(); (void)st; assert(ctrl.debugger().hasBreakpoint(0xBEEF) &&
                                                  !ctrl.debugger().hasBreakpoint(0xCAFE)); }
    assert(post("/session/load", "{\"path\":\"" + name + "\",\"debugger\":\"maybe\"}").status == 400);
    {
        auto st = ctrl.lockState();
        ctrl.debugger().clearBreakpoints();
        ctrl.syncDebugHook();
        st.cpu().setProgramCounter(oldPc);
    }
    // The run state (RUNSTATE): saved stopped comes back stopped, and the
    // request's "stopped" decides when it is given; the reply says which.
    {
        const auto mode = ctrl.getMode();
        ctrl.setMode(EmulationController::Mode::Stopped);
        assert(post("/session/save", "{\"path\":\"" + name + "\"}").status == 200);
        r = post("/session/load", "{\"path\":\"" + name + "\"}");
        assert(r.status == 200 && contains(r.body, "\"stopped\":true"));
        assert(ctrl.getMode() == EmulationController::Mode::Stopped && "saved stopped, back stopped");
        r = post("/session/load", "{\"path\":\"" + name + "\",\"stopped\":false}");
        assert(r.status == 200 && contains(r.body, "\"stopped\":false"));
        assert(ctrl.getMode() == EmulationController::Mode::Running && "\"stopped\":false runs it");
        r = post("/session/load", "{\"path\":\"" + name + "\",\"stopped\":true}");
        assert(r.status == 200 && contains(r.body, "\"stopped\":true"));
        assert(ctrl.getMode() == EmulationController::Mode::Stopped);
        assert(post("/session/load", "{\"path\":\"" + name + "\",\"stopped\":\"yes\"}").status == 400);
        if (mode == EmulationController::Mode::Running) ctrl.setMode(mode);
        auto st = ctrl.lockState();
        st.cpu().setProgramCounter(oldPc);
    }
    r = post("/session/save", "{\"path\":\"wrong.pom2snap\"}");
    assert(r.status == 400);
    r = oneShot(kTestPort, "GET /session/save HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    assert(r.status == 405);
    std::filesystem::remove(name);
    ctrl.setMachineId(oldId);
    std::puts("  session save/load and suffix/method gates: OK");
}

// POST /program/load — the cross-development route (AiControlServer_Program.cpp):
// a session restored, a program stored over it, the PC pointed at it, in one
// request with the CPU held between the steps. The address comes from the
// body or from the file name's #06AAAA tag; the file and the session go
// through the path fence like every other route.
void testProgramLoadEndpoint(EmulationController& ctrl)
{
    const std::string pid = std::to_string(::getpid());
    const std::string session = "test_program_" + pid + ".pom2session";
    const std::string tagged  = "PROG" + pid + "#066000";      // BIN at $6000
    const std::string raw     = "prog_" + pid + ".bin";
    const std::string text    = "NOTE" + pid + "#040010";      // TXT: aux is no address
    auto writeFile = [](const std::string& name, std::vector<uint8_t> bytes) {
        std::ofstream f(name, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    };
    writeFile(tagged, {0xA9, 0xBB});
    writeFile(raw, {0xEA});
    writeFile(text, {0x41});
    const auto oldId = ctrl.machineId();
    ctrl.setMachineId(pom2::snapshotMachineId(pom2::SystemProfile::AppleIIPlus));
    uint16_t oldPc;
    {
        auto st = ctrl.lockState();
        oldPc = st.cpu().getProgramCounter();
        st.cpu().setProgramCounter(0x1234);
        st.memory().writeRamUnchecked(0x6000, 0x00);
    }
    auto post = [&](const std::string& path, const std::string& body) {
        return oneShot(kTestPort, "POST " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: " +
                       std::to_string(body.size()) + "\r\n\r\n" + body);
    };
    HttpResponse r = post("/session/save", "{\"path\":\"" + session + "\"}");
    assert(r.status == 200);
    {
        auto st = ctrl.lockState();
        st.cpu().setProgramCounter(0x5678);
        st.memory().writeRamUnchecked(0x6000, 0x11);
    }
    r = post("/program/load", "{\"path\":\"" + tagged + "\",\"session\":\"" + session +
                              "\",\"run\":24576}");
    if (r.status != 200) std::fprintf(stderr, "program/load: %s\n", r.body.c_str());
    assert(r.status == 200 && contains(r.body, "\"addr\":24576"));
    {
        auto st = ctrl.lockState();
        assert(st.cpu().getProgramCounter() == 0x6000 && "the run took the PC");
        assert(st.memory().peekMainRam(0x6000) == 0xA9 && st.memory().peekMainRam(0x6001) == 0xBB &&
               "the program landed over the restored session, at its name's address");
    }
    assert(ctrl.getMode() == EmulationController::Mode::Running && "run starts the machine");
    ctrl.setMode(EmulationController::Mode::Stopped);

    // "stopped": true with "run": the PC set, the machine left stopped
    // there before the first instruction — the CLI's --run ADDR --stop.
    r = post("/program/load", "{\"path\":\"" + raw + "\",\"addr\":768,\"run\":768,\"stopped\":true}");
    assert(r.status == 200 && contains(r.body, "\"stopped\":true"));
    assert(ctrl.getMode() == EmulationController::Mode::Stopped);
    { auto st = ctrl.lockState(); assert(st.cpu().getProgramCounter() == 0x0300); }
    assert(post("/program/load", "{\"path\":\"" + raw + "\",\"addr\":768,\"stopped\":1}").status == 400);

    // An explicit address and no run: stored, and the machine stays as it was.
    r = post("/program/load", "{\"path\":\"" + raw + "\",\"addr\":768}");
    assert(r.status == 200);
    { auto st = ctrl.lockState(); assert(st.memory().peekMainRam(0x0300) == 0xEA); }
    assert(ctrl.getMode() == EmulationController::Mode::Stopped);
    // Refusals, each before anything is touched.
    assert(post("/program/load", "{\"path\":\"" + raw + "\"}").status == 400 &&
           "no address and no #06AAAA tag");
    assert(post("/program/load", "{\"path\":\"" + text + "\"}").status == 400 &&
           "a TXT tag's aux is not a load address");
    assert(post("/program/load", "{\"path\":\"" + raw + "\",\"addr\":49152}").status == 400 &&
           "the I/O page is not memory");
    assert(post("/program/load", "{\"path\":\"" + raw + "\",\"run\":70000}").status == 400);
    assert(post("/program/load", "{\"path\":\"/etc/hosts\",\"addr\":768}").status == 403);
    assert(post("/program/load", "{}").status == 400);
    // "bank": the debugger's syntax, the physical cells whatever is mapped —
    // here lc2 at $D000 with the card reading ROM and write-protected.
    {
        auto st = ctrl.lockState();
        st.memory().lcPhysical(0xD000) = 0x00;
        st.memory().lcPhysical(0xC000) = 0x00;                // bank 1's $D000
        (void)st.memory().memRead(0xC082);
    }
    r = post("/program/load", "{\"path\":\"" + raw + "\",\"addr\":53248,\"bank\":\"lc2\"}");
    assert(r.status == 200 && contains(r.body, "\"bank\":\"lc2\""));
    {
        auto st = ctrl.lockState();
        assert(st.memory().lcPhysical(0xD000) == 0xEA && st.memory().lcPhysical(0xC000) == 0x00 &&
               "lc2's cell, not bank 1's, written past the write protection");
    }
    for (const char* bad : {"{\"bank\":\"rom0\",\"addr\":53248", "{\"bank\":\"lc2\",\"addr\":768",
                            "{\"bank\":\"lc0\",\"addr\":53248", "{\"bank\":\"bogus\",\"addr\":768",
                            "{\"bank\":7,\"addr\":768", "{\"bank\":\"aux5\",\"addr\":768"})
        assert(post("/program/load", std::string(bad) + ",\"path\":\"" + raw + "\"}").status == 400 &&
               "a bank that is no RAM, or no RAM here (aux5: no such RamWorks bank selected), is refused");

    // "mount" — /disk's shape, drive 0-based: the image swapped into that
    // drive before the program is stored. With no UI owner (this test) the
    // controller-level path serves a Disk II. The request's own "path" is
    // found at the top level even when "mount" carries one too.
    const std::string disk = "swap_" + pid + ".dsk";
    writeFile(disk, std::vector<uint8_t>(143360, 0x00));
    DiskIICard* card = nullptr;
    {
        auto st = ctrl.lockState();
        auto plugged = std::make_unique<DiskIICard>(6);
        plugged->setIwmHost(false);
        card = plugged.get();
        st.memory().slotBus().plug(6, std::move(plugged));
    }
    r = post("/program/load", "{\"mount\":{\"slot\":6,\"drive\":0,\"path\":\"" + disk +
                              "\"},\"path\":\"" + raw + "\",\"addr\":768}");
    if (r.status != 200) std::fprintf(stderr, "program/load mount: %s\n", r.body.c_str());
    assert(r.status == 200 && contains(r.body, "\"mount\":true"));
    {
        auto st = ctrl.lockState();
        assert(card->isDiskLoaded(0) &&
               std::filesystem::path(card->getDiskPath(0)).filename() == disk);
    }
    assert(post("/program/load", "{\"path\":\"" + raw + "\",\"addr\":768,\"mount\":{\"slot\":5,\"path\":\"" +
                disk + "\"}}").status == 400 && "no Disk II in slot 5");
    assert(post("/program/load", "{\"path\":\"" + raw + "\",\"addr\":768,\"mount\":{\"slot\":6,\"drive\":0,"
                "\"path\":\"/etc/hosts\"}}").status == 403);
    assert(post("/program/load", "{\"path\":\"" + raw + "\",\"addr\":768,\"mount\":\"" + disk + "\"}").status == 400 &&
           "mount must be an object");
    assert(post("/program/load", "{\"path\":\"" + raw + "\",\"addr\":768,\"mount\":{\"path\":\"" + disk +
                "\"}}").status == 400 && "mount needs its slot");

    // The source-path record and the reopen: /session/save records the disk
    // image's path unless {"omit_paths":true}; /session/load and
    // /program/load put it back with {"reopen_disks":true}, and say which
    // drive kept the session's copy when the file is gone.
    const std::string withPaths = "paths_" + pid + ".pom2session";
    const std::string noPaths   = "nopaths_" + pid + ".pom2session";
    assert(post("/session/save", "{\"path\":\"" + withPaths + "\"}").status == 200);
    assert(post("/session/save", "{\"path\":\"" + noPaths + "\",\"omit_paths\":true}").status == 200);
    assert(post("/session/save", "{\"path\":\"" + noPaths + "\",\"omit_paths\":\"yes\"}").status == 400);
    auto recordOf = [](const std::string& file) {
        std::vector<uint8_t> bytes; pom2::SessionArchive archive; std::string e;
        std::vector<pom2::SessionHostPath> paths;
        assert(pom2::readSnapshotFileBytes(file, bytes, e) && pom2::decodeSessionArchive(bytes, archive, e));
        assert(pom2::readSessionHostPaths(archive.core, paths, e));
        return paths;
    };
    const auto recorded = recordOf(withPaths);
    assert(recorded.size() == 1 && recorded[0].slot == 6 && recorded[0].drive == 0 &&
           std::filesystem::path(recorded[0].path).filename() == disk);
    assert(recordOf(noPaths).empty());
    r = post("/session/load", "{\"path\":\"" + withPaths + "\"}");
    assert(r.status == 200);
    { auto st = ctrl.lockState(); assert(card->getDiskPath(0) == "(session disk)"); }
    r = post("/session/load", "{\"path\":\"" + withPaths + "\",\"reopen_disks\":true}");
    assert(r.status == 200 && contains(r.body, "\"reopened\":1") && contains(r.body, "\"kept\":[]"));
    { auto st = ctrl.lockState(); assert(std::filesystem::path(card->getDiskPath(0)).filename() == disk); }
    r = post("/program/load", "{\"session\":\"" + withPaths + "\",\"reopen_disks\":true,\"path\":\"" +
                              raw + "\",\"addr\":768}");
    assert(r.status == 200 && contains(r.body, "\"reopened\":1"));
    assert(post("/program/load", "{\"reopen_disks\":true,\"path\":\"" + raw + "\",\"addr\":768}").status == 400 &&
           "reopen_disks needs a session");
    std::filesystem::remove(disk);
    r = post("/session/load", "{\"path\":\"" + withPaths + "\",\"reopen_disks\":true}");
    assert(r.status == 200 && contains(r.body, "\"reopened\":0") &&
           contains(r.body, "kept the session's copy"));
    { auto st = ctrl.lockState(); assert(card->getDiskPath(0) == "(session disk)"); }
    // A recorded path OUTSIDE the fence: the session file is inside it, but
    // the paths it records are whatever its author wrote, and a reopened
    // disk is mounted read/write. Refused like a path given directly — and
    // in the same words whether the file exists or not (no existence oracle).
    {
        const auto outside = pom2test::tempDir() / ("pom2_outside_" + pid + ".dsk");
        writeFile(outside.u8string(), std::vector<uint8_t>(143360, 0x00));
        if (!pom2::AiControlServer::fencedPath(outside.u8string(), true)) {
            std::vector<uint8_t> bytes; pom2::SessionArchive archive; std::string e;
            assert(pom2::readSnapshotFileBytes(noPaths, bytes, e) && pom2::decodeSessionArchive(bytes, archive, e));
            pom2::appendSessionHostPaths(archive.core, {{6, 0, outside.u8string()}});
            std::vector<uint8_t> forged;
            assert(pom2::encodeSessionArchive(archive, forged, e));
            const std::string planted = "planted_" + pid + ".pom2session";
            writeFile(planted, forged);
            assert(recordOf(planted).size() == 1);
            for (int pass = 0; pass < 2; ++pass) {
                r = post("/session/load", "{\"path\":\"" + planted + "\",\"reopen_disks\":true}");
                assert(r.status == 200 && contains(r.body, "\"reopened\":0") &&
                       contains(r.body, "outside the allowed folder") && !contains(r.body, "missing"));
                { auto st = ctrl.lockState(); assert(card->getDiskPath(0) == "(session disk)"); }
                r = post("/program/load", "{\"session\":\"" + planted + "\",\"reopen_disks\":true,\"path\":\"" +
                                          raw + "\",\"addr\":768}");
                assert(r.status == 200 && contains(r.body, "\"reopened\":0") &&
                       contains(r.body, "outside the allowed folder"));
                std::filesystem::remove(outside);      // pass 2: the same words, file gone
            }
            std::filesystem::remove(planted);
        }
        std::filesystem::remove(outside);
    }
    std::filesystem::remove(withPaths); std::filesystem::remove(noPaths);
    { auto st = ctrl.lockState(); st.memory().slotBus().unplug(6); }

    { auto st = ctrl.lockState(); st.cpu().setProgramCounter(oldPc); }
    for (const auto& f : {session, tagged, raw, text, disk}) std::filesystem::remove(f);
    ctrl.setMachineId(oldId);
    std::puts("  program/load (session + store + run, tag address, refusals): OK");
}

} // namespace

int main()
{
    EmulationController ctrl;
    Apple2Display display;
    // Don't actually start the CPU worker — these tests prod state in
    // place and don't need cycles being consumed underneath the assertions.
    ctrl.setMode(EmulationController::Mode::Stopped);

    pom2::AiControlServer srv;
    srv.attach(&ctrl, &display, nullptr);
    kTestPort = startOnFreePort(srv);
    assert(kTestPort != 0 && "AiControlServer failed to bind an ephemeral port");

    testSessionEndpoints(ctrl);
    testProgramLoadEndpoint(ctrl);
    testStatusEndpoint   (ctrl, srv);
    testDiskSync         (ctrl, srv);
    testDuplicateDiskInsertRefused(ctrl, srv, display);
    testAuth             (ctrl, srv);
    testMemoryRoundtrip  (ctrl, srv);
    testJsonUnicodeEscapes(ctrl, srv);
    testEjectEmptyBay    (ctrl, srv, display);
    testReset            (ctrl, srv);
    testSpeed            (ctrl, srv);
    testSnapshotPathSafety(ctrl, srv);
    testSnapshotCpuSectionGate(ctrl, srv);
    testCpuRegisterSet   (ctrl, srv);
    testRebuildGateRefusesWrites(ctrl);
    testNotFoundAndMethod(ctrl, srv);
    testMouseEndpoint    (ctrl, srv);
    testPrinterEndpoints (ctrl, srv);
    testAuthHardening    (ctrl, srv);
    testScreenText      (ctrl, srv, display);
    testStartResumesMode (ctrl);   // last: it spawns the CPU worker thread

    testMcp(ctrl,srv,display);
    testStopInterruptsBlockedResponse(srv);
    testRestartAfterServedConnection(srv);
    std::puts("ai_control_server_smoke_test: OK");
    return 0;
}
