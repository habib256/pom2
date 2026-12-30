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

#include "FujiNetNetDevice.h"

#include "Logger.h"
#include "ThreadGuard.h"
#include "SocketUtil.h"

#include <algorithm>
#include <system_error>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <cstring>

#ifndef _WIN32
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

// No host sockets under Emscripten: the browser build has no TCP to offer, so
// the whole fetch path compiles out and the device politely refuses. The
// guest sees an open that fails, which is the truth there.
#if !POM2_HAS_SOCKETS

namespace pom2 {

FujiNetNetDevice::~FujiNetNetDevice() = default;

void FujiNetNetDevice::fetchInto(Fetch& out, std::string, uint16_t,
                                 std::string, int, bool, bool)
{
    std::lock_guard<std::mutex> lk(out.mtx);
    out.error = kNetErrGeneral;
}

void FujiNetNetDevice::harvest() {}

bool FujiNetNetDevice::open(const std::string&, uint8_t, uint8_t)
{
    close();
    error_       = kNetErrGeneral;
    log().warn("FujiNet", "built-in N: unavailable — this build has no host sockets");
    return false;
}

void FujiNetNetDevice::close()
{
    open_ = false;
    body_.clear();
    cursor_ = 0;
}

void FujiNetNetDevice::status(uint8_t out[4]) const
{
    out[0] = out[1] = out[2] = 0;
    out[3] = error_;
}

std::size_t FujiNetNetDevice::read(uint8_t*, std::size_t) { return 0; }

}  // namespace pom2

#else   // POM2_HAS_SOCKETS

namespace pom2 {

namespace {

/// Error codes in the firmware's numbering, which guest code compares against
/// directly ([C] fujinet-firmware lib/network-protocol/status_error_codes.h:11, :41 @ a42569f).
// The error bytes are part of the `N:` contract (FujiNetNetwork.h), not of
// this implementation — a fake N: has to report the same ones.
constexpr uint8_t kErrSuccess      = kNetErrSuccess;
constexpr uint8_t kErrGeneral      = kNetErrGeneral;

std::string upper(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

/// Split "N:HTTP://host:port/path" into its parts. The guest usually shouts
/// the whole thing in upper case, and the HOST half of a URL is
/// case-insensitive — but the PATH is not, so only the scheme and host get
/// folded and the path is passed through exactly as typed.
bool parseSpec(const std::string& spec, std::string& host, uint16_t& port,
               std::string& path)
{
    std::string s = spec;
    // Strip the "N:" (or "N1:".."N8:") device prefix.
    const std::string u = upper(s);
    if (u.size() >= 2 && u[0] == 'N') {
        const std::size_t colon = s.find(':');
        if (colon != std::string::npos && colon <= 2) s = s.substr(colon + 1);
    }
    const std::string us = upper(s);
    if (us.rfind("HTTP://", 0) == 0)       s = s.substr(7);
    // N:TCP:// is a raw two-way stream in the firmware ([C] lib/network-protocol/
    // TCP.cpp @ a42569f), not HTTP: refused below with every other scheme.
    else if (us.rfind("HTTPS://", 0) == 0) return false;   // no TLS, see header
    else if (us.find("://") != std::string::npos) return false;

    // [B] RFC 3986 § 3.2: the authority "is terminated by the next slash ("/"),
    // question mark ("?"), or number sign ("#")"; the fragment is not sent.
    const std::size_t end = s.find_first_of("/?#");
    std::string hostport = s.substr(0, end);
    path = (end == std::string::npos) ? std::string{} : s.substr(end, s.find('#', end) - end);
    if (path.empty() || path[0] != '/') path.insert(0, "/");

    port = 80;
    const std::size_t colon = hostport.find(':');
    if (colon != std::string::npos) {
        const long p = std::strtol(hostport.c_str() + colon + 1, nullptr, 10);
        if (p <= 0 || p > 65535) return false;
        port = static_cast<uint16_t>(p);
        hostport = hostport.substr(0, colon);
    }
    // The devicespec is RAW GUEST BYTES and both halves are spliced straight
    // into a request line and a Host: header. A CR or LF anywhere in them
    // ended the line early: the guest got to write headers of its own and to
    // pipeline a whole second request, Host: included — which is how a fence
    // keyed on the parsed host gets walked past. Nothing that could be a
    // legal URL carries a control byte or a space, so refusing them costs
    // the guest nothing.
    for (const std::string* part : { &hostport, &path })
        for (const unsigned char c : *part)
            if (c <= 0x20 || c == 0x7F) return false;
    // Host names are case-insensitive; lower-casing keeps the Host: header
    // conventional rather than SHOUTING at the server.
    for (char& c : hostport) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    host = hostport;
    return !host.empty();
}


// ── Bounded host I/O ──────────────────────────────────────────────────────
//
// This used to run on the CPU thread INSIDE a SmartPort call, with the
// emulation worker holding the state mutex for the whole slice
// (EmulationController.cpp, `runCpuSlice` under `stateMtx`) — so a fetch was
// up to 12 s of frozen machine, frozen window and an unreachable FujiNet
// panel. It runs on its own worker now (see `open`), and the deadline stayed:
// a fetch that cannot end is a socket and a thread that never go away, and a
// guest polling STATUS deserves an answer either way.
//
// Every wait is ALSO sliced, so `cancel` — set when the device is destroyed
// under the machine lock — is noticed within a slice rather than at the end
// of the budget.
//
// SO_SNDTIMEO/SO_RCVTIMEO are not enough for the deadline, twice over:
//   * They do not bound connect(). Measured 2026-08-21 on macOS against
//     192.0.2.1 (TEST-NET-1, swallows SYNs): connect() returned after 75 s
//     with the option asking for 8. That is 75 s of frozen emulator.
//   * A per-recv timeout bounds each call, never the transfer. A server
//     drip-feeding one byte just inside the timeout keeps the loop alive
//     forever — an unbounded freeze, not a slow page.
constexpr int kConnectTimeoutMs = 5000;

/// How long a single wait may last before the cancel flag is re-read. Short
/// enough that a card unplugged mid-fetch stops touching the network almost
/// at once, long enough to cost nothing (one extra poll() per slice).
constexpr int kWaitSliceMs = 100;

/// A guard, not a policy: the guest has 128 KB of RAM and STATUS can only
/// announce 512 bytes at a time, so a runaway response must not grow POM2's
/// heap without bound.
constexpr std::size_t kMaxBody = 512u * 1024u;

using SteadyPoint = std::chrono::steady_clock::time_point;

/// Log causes said once per device (Fetch::quiet / said, fetchWarned_).
constexpr unsigned kFetchSaidUnresolved = 1u << 0;
constexpr unsigned kFetchSaidRefused    = 1u << 1;
constexpr unsigned kFetchSaidFailed     = 1u << 2;
constexpr unsigned kFetchSaidRedirect   = 1u << 3;

/// Redirects one OPEN follows; source at fetchInto.
constexpr int kMaxRedirects = 10;

/// Destination policy, the same one W5100Device::checkDestination applies and
/// for the same reason — see the loopback-perimeter rule in CLAUDE.md. The
/// test is on the RESOLVED address, not on how the guest spelled it, so
/// `localhost`, `127.1` and a hostname whose A record points at 127/8 are all
/// caught by the one check. RFC 1918 stays allowed: a LAN peer is what a
/// period network client is for.
bool destinationAllowed(const addrinfo* a, bool allowLoopback)
{
    if (!a || a->ai_family != AF_INET || !a->ai_addr) return false;
    uint8_t o[4];
    std::memcpy(o, &reinterpret_cast<const sockaddr_in*>(a->ai_addr)->sin_addr, 4);
    if (o[0] == 0)                  return false;   // 0/8 — connect() reaches 127.0.0.1
    if (o[0] == 127)                return allowLoopback;
    if (o[0] == 169 && o[1] == 254) return false;   // link-local + metadata neighbours
    // [B] Alibaba ECS metadata, alibabacloud.com/help/en/ecs/user-guide/
    // view-instance-metadata (read 2026-12-22): this /32 only, 100.64/10 is
    // CGNAT. Azure's 168.63.129.16: source at the built-in NAT's
    // routeDestination, one policy with it.
    if (o[0] == 100 && o[1] == 100 && o[2] == 100 && o[3] == 200) return false;
    if (o[0] == 168 && o[1] == 63 && o[2] == 129 && o[3] == 16) return false;
    if ((o[0] & 0xF0) == 0xE0)      return false;   // 224/4 multicast
    if ((o[0] & 0xF0) == 0xF0)      return false;   // 240/4 reserved, incl. broadcast
    return true;
}

/// Milliseconds left before `deadline`, never negative.
int msLeft(SteadyPoint deadline)
{
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) return 0;
    return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                deadline - now).count());
}

/// One request and its reply, on the fetch worker.
struct HttpReply {
    bool    complete = false;          ///< the whole reply arrived; else `error`
    uint8_t error    = kNetErrGeneral;
    int     code     = 200;            ///< a headerless reply counts as 200
    std::string          location;     ///< a redirect's target, as sent
    std::vector<uint8_t> body;
};
using SayOnce = std::function<void(unsigned cause, const std::string& line)>;

/// The guest's error byte for an HTTP status. [C] fujinet-firmware
/// lib/network-protocol/HTTP.cpp:351-428 (fserror_to_error) and
/// status_error_codes.h @ a42569f.
uint8_t errorForHttpStatus(int code)
{
    if ((code >= 200 && code <= 208) || code == 226) return kNetErrSuccess;
    switch (code) {
    case 401: case 402: case 403: case 407: return kNetErrBadLogin;
    case 404: case 410:                     return kNetErrFileNotFound;
    case 405:                               return kNetErrNotImplemented;
    case 408:                               return kNetErrTimeout;
    case 423: case 451:                     return kNetErrAccessDenied;
    default: break;
    }
    if (code == 419 || code == 420 || code == 427 || code == 430 || code == 509)
        return kNetErrGeneral;                    // not in its list
    if (code >= 400 && code <= 431) return kNetErrClient;
    if (code >= 500 && code <= 511) return kNetErrServer;
    return kNetErrGeneral;
}

/// Read the status line and `Location` out of a reply's header block.
void parseHeaders(const std::string& head, HttpReply& reply)
{
    if (head.rfind("HTTP/", 0) != 0) return;
    const std::size_t sp = head.find(' ');
    if (sp != std::string::npos) {
        const long code = std::strtol(head.c_str() + sp + 1, nullptr, 10);
        reply.code = (code >= 100 && code <= 999) ? static_cast<int>(code) : 0;
    }
    for (std::size_t p = head.find("\r\n"); p != std::string::npos; ) {
        const std::size_t start = p + 2;
        p = head.find("\r\n", start);
        const std::string line = head.substr(start, p == std::string::npos ? p : p - start);
        if (upper(line.substr(0, 9)) != "LOCATION:") continue;
        const std::size_t v = line.find_first_not_of(" \t", 9);
        if (v != std::string::npos)
            reply.location = line.substr(v, line.find_last_not_of(" \t") - v + 1);
        return;
    }
}

/// Where a redirect leads. False when it is nothing this device may fetch:
/// another scheme than plain HTTP (https included: no TLS here), no target.
/// [B] RFC 9110 § 10.2.2: Location may be relative to the request's URL.
bool nextHop(std::string target, std::string& host, uint16_t& port, std::string& path)
{
    target.resize(std::min(target.find('#'), target.size()));   // the fragment stays home
    if (target.empty()) return false;
    if (target.rfind("//", 0) == 0) target = "http:" + target;
    if (upper(target.substr(0, 7)) == "HTTP://")
        return parseSpec("N:" + target, host, port, path);
    if (target.find(':') < target.find_first_of("/?")) return false;   // a scheme
    if (target[0] != '/') {
        const std::string dir = path.substr(0, path.find('?'));
        target = dir.substr(0, dir.rfind('/') + 1) + target;
    }
    for (const unsigned char c : target) if (c <= 0x20 || c == 0x7F) return false;
    path = target;
    return true;
}

/// A reply that began as HTTP and ended before the blank line. One with bare LF
/// line ends has that line too, and is passed through whole (below).
bool cutInHeaders(const std::vector<uint8_t>& raw)
{
    static const uint8_t kHttp[5] = { 'H', 'T', 'T', 'P', '/' };
    static const uint8_t kLfLf[2] = { '\n', '\n' };
    return raw.size() >= 5 && std::equal(kHttp, kHttp + 5, raw.begin())
        && std::search(raw.begin(), raw.end(), kLfLf, kLfLf + 2) == raw.end();
}

/// The Content-Length of a reply whose header block is `head`, -1 when it states none
/// this device may count on. [B] RFC 9112 § 6.3: 1xx, 204 and 304 have no body.
long long contentLength(const std::string& head)
{
    const std::string h = upper(head);
    const auto sp = h.find(' ');
    const int code = h.rfind("HTTP/", 0) == 0 && sp != std::string::npos ? std::atoi(h.c_str() + sp) : 0;
    if (code == 204 || code == 304) return 0;
    std::size_t at = h.find("\r\nCONTENT-LENGTH:");
    if (code < 200 || at == std::string::npos) return -1;
    at += 17;
    while (at < h.size() && (h[at] == ' ' || h[at] == '\t')) ++at;
    long long n = 0;
    std::size_t digits = 0;
    for (; at < h.size() && h[at] >= '0' && h[at] <= '9' && digits < 12; ++at, ++digits) n = n * 10 + (h[at] - '0');
    return digits && (at == h.size() || h[at] == '\r' || h[at] == ' ') ? n : -1;
}

HttpReply fetchOnce(const std::string& host, uint16_t port, const std::string& path,
                    SteadyPoint deadline, bool allowLoopback,
                    const std::atomic<bool>& cancel, const SayOnce& sayOnce)
{
    HttpReply reply;
    addrinfo* res = nullptr;
    if (!resolveBounded(host, std::to_string(port), msLeft(deadline), &res)) {
        reply.error = kNetErrNotConnected;
        sayOnce(kFetchSaidUnresolved, "built-in N: cannot resolve \"" + host + "\"");
        return reply;
    }

    socket_t fd = kInvalidSocket;
    for (addrinfo* a = res; a; a = a->ai_next) {
        if (cancel.load()) break;
        if (!destinationAllowed(a, allowLoopback)) {
            sayOnce(kFetchSaidRefused, "built-in N: refusing \"" + host +
                                       "\" — it resolves onto the host's own "
                                       "loopback or a reserved range");
            continue;
        }
        const int budget = std::min(kConnectTimeoutMs, msLeft(deadline));
        if (connectBounded(a, budget, fd, &cancel)) break;
    }
    ::freeaddrinfo(res);
    if (!isValidSocket(fd)) {
        // The whole budget spent dialling is a timeout: 138, [C] fujinet-firmware
        // mgHttpClient.cpp:805-811 (408) and HTTP.cpp @ a42569f.
        reply.error = msLeft(deadline) > 0 ? kNetErrNotConnected : kNetErrTimeout;
        return reply;
    }

    // HTTP/1.0 on purpose: it ends the body at EOF, so there is no chunked
    // transfer-encoding to unpick. `Connection: close` says the same thing to
    // a server that answers 1.1 anyway.
    const std::string req = "GET " + path + " HTTP/1.0\r\n"
                            "Host: " + host + (port == 80 ? "" : ":" + std::to_string(port)) + "\r\n"
                            "User-Agent: POM2-FujiNet/1.0\r\n"
                            "Connection: close\r\n\r\n";

    // The socket is non-blocking, so a send can be short or refuse outright.
    std::size_t sent = 0;
    while (sent < req.size()) {
        const int left = msLeft(deadline);
        if (left <= 0 || cancel.load()) {
            if (left <= 0) reply.error = kNetErrTimeout;
            closeHostSocketValue(fd);
            return reply;
        }
        const WaitResult ww = waitSocket(fd, SocketWait::Write,
                                         std::min(left, kWaitSliceMs));
        if (ww == WaitResult::Timeout) continue;      // deadline re-checked
        if (ww != WaitResult::Ready) {
            closeHostSocketValue(fd);
            return reply;
        }
        const iolen_t w = sendNoSignal(fd, req.data() + sent, req.size() - sent);
        if (w > 0) { sent += static_cast<std::size_t>(w); continue; }
        const int e = lastSocketError();
        if (!errWouldBlock(e) && !errInterrupted(e)) {
            closeHostSocketValue(fd);
            return reply;
        }
    }

    std::vector<uint8_t> raw;
    uint8_t buf[4096];
    bool truncated = false;
    // Where the body starts (0: headers not complete yet) and how long it says it
    // is. [B] RFC 9112 §§ 6.3, 8: fewer octets than Content-Length is an incomplete
    // message, and the body ends there even if the connection stays open.
    static const uint8_t kCrLfCrLf[4] = { '\r', '\n', '\r', '\n' };
    std::size_t bodyAt = 0;
    long long expected = -1;
    for (;;) {
        const int left = msLeft(deadline);
        if (left <= 0) { truncated = true; reply.error = kNetErrTimeout; break; }
        if (cancel.load()) { truncated = true; break; }
        const WaitResult wr = waitSocket(fd, SocketWait::Read,
                                         std::min(left, kWaitSliceMs));
        if (wr == WaitResult::Timeout) continue;      // deadline re-checked
        if (wr != WaitResult::Ready) { truncated = true; break; }

        const iolen_t r = ::recv(fd, reinterpret_cast<char*>(buf), sizeof buf, 0);
        if (r == 0) {                       // EOF: complete, if all it promised came
            truncated = expected >= 0
                ? raw.size() - bodyAt < static_cast<std::size_t>(expected)
                : bodyAt == 0 && cutInHeaders(raw);
            break;
        }
        if (r < 0) {
            const int e = lastSocketError();
            if (errWouldBlock(e) || errInterrupted(e)) continue;
            truncated = true;
            break;
        }
        const std::size_t seen = raw.size() > 3 ? raw.size() - 3 : 0;
        raw.insert(raw.end(), buf, buf + static_cast<std::size_t>(r));
        if (bodyAt == 0) {
            const auto at = std::search(raw.begin() + static_cast<std::ptrdiff_t>(seen), raw.end(),
                                        kCrLfCrLf, kCrLfCrLf + 4);
            if (at != raw.end()) {
                bodyAt   = static_cast<std::size_t>(at - raw.begin()) + 4;
                expected = contentLength(std::string(raw.begin(), at));
            }
        }
        if (expected >= 0 && raw.size() - bodyAt >= static_cast<std::size_t>(expected)) {
            raw.resize(bodyAt + static_cast<std::size_t>(expected));
            break;
        }
        if (raw.size() > kMaxBody) { truncated = true; break; }
    }
    closeHostSocketValue(fd);

    // A short read is NOT a short page. Handing the guest half a document it
    // cannot tell from a whole one is the one failure nobody can diagnose from
    // the Apple II side, so say so instead.
    if (truncated) {
        log().warn("FujiNet", "built-in N: incomplete response from " + host + path +
                              " — " + std::to_string(raw.size()) +
                              " bytes before the deadline or the size cap; refusing to"
                              " hand the guest a half page");
        return reply;
    }

    // Hand the guest the BODY only. Guest-side browsers parse HTML, not
    // response headers, and the FujiNet's own N: does the same split.
    if (bodyAt) {
        const auto body = raw.begin() + static_cast<std::ptrdiff_t>(bodyAt);
        parseHeaders(std::string(raw.begin(), body - 4), reply);
        reply.body.assign(body, raw.end());
    } else {
        reply.body = std::move(raw);   // headerless: pass it through
    }
    reply.complete = true;
    return reply;
}

}  // namespace

FujiNetNetDevice::~FujiNetNetDevice() { close(); }

std::atomic<int>& FujiNetNetDevice::inFlightFetches()
{
    static std::atomic<int> count{0};
    return count;
}

void FujiNetNetDevice::fetchInto(Fetch& out, std::string host, uint16_t port,
                                 std::string path, int deadlineMs,
                                 bool allowLoopback, bool firstHopLoopback)
{
    /// Publish a verdict into the shared block. `done` is set by the caller
    /// of fetchInto, AFTER this has run, so a harvest can never see half a
    /// result.
    const auto finishFetch = [&out](bool ok, uint8_t error,
                                    std::vector<uint8_t> body = {}) {
        std::lock_guard<std::mutex> lk(out.mtx);
        out.ok    = ok;
        out.error = error;
        out.body  = std::move(body);
    };

    /// A failure line, said once per device and cause: the guest's retry
    /// loop would otherwise write one per OPEN. `out.quiet` is read-only
    /// here; what this fetch said goes back through `out.said`.
    unsigned said = 0;
    const SayOnce sayOnce = [&out, &said](unsigned cause, const std::string& line) {
        if ((out.quiet | said) & cause) return;
        said |= cause;
        log().warn("FujiNet", line + " (said once)");
        std::lock_guard<std::mutex> lk(out.mtx);
        out.said |= cause;
    };

    // One deadline for the whole chain of redirects, not one each.
    const SteadyPoint deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(deadlineMs);

    for (int redirects = 0;; ++redirects) {
        // Every hop comes through here, so every hop is resolved again and
        // meets destinationAllowed: a server cannot send the guest where the
        // guest could not have gone itself.
        const bool loopback = allowLoopback || (firstHopLoopback && redirects == 0);
        HttpReply r = fetchOnce(host, port, path, deadline, loopback, out.cancel, sayOnce);
        if (!r.complete) { finishFetch(false, r.error); return; }

        // [C] fujinet-firmware lib/http/mgHttpClient.cpp:733-743, 817-843
        // @ a42569f: 301 and 302 are followed, 10 at most (:245), the
        // redirect's own body thrown away; the others are not followed.
        if (r.code == 301 || r.code == 302) {
            if (redirects >= kMaxRedirects ||
                !nextHop(r.location, host, port, path)) {
                finishFetch(false, kNetErrGeneral);
                sayOnce(kFetchSaidRedirect, "built-in N: cannot follow a redirect from " +
                                            host + " (too many, or not plain HTTP)");
                return;
            }
            continue;
        }
        // An HTTP error is an ERROR BYTE with the server's page still
        // readable, not a failed fetch.
        finishFetch(true, errorForHttpStatus(r.code), std::move(r.body));
        return;
    }
}

void FujiNetNetDevice::harvest()
{
    if (!fetch_) return;

    bool                 ok  = false;
    uint8_t              err = kErrGeneral;
    std::vector<uint8_t> body;
    {
        std::lock_guard<std::mutex> lk(fetch_->mtx);
        if (!fetch_->done) return;             // still in flight
        ok  = fetch_->ok;
        err = fetch_->error;
        body.swap(fetch_->body);
        fetchWarned_ |= fetch_->said;
    }
    fetch_.reset();

    open_   = ok;
    error_  = err;
    cursor_ = 0;
    // available()/read() are public and do not consult open_; a failed fetch
    // must not leave partial bytes reachable.
    if (ok) body_ = std::move(body);
    else    body_.clear();
    // The OPEN's end-of-line translation, for an Apple II (EOL = $0D).
    // [C] fujinet-firmware lib/network-protocol/Protocol.cpp:201-239
    // @ a42569f: 1 = CR (nothing to change here), 2 = LF to CR, 3 = CR LF,
    // where every LF is dropped.
    if (translation_ == 2) std::replace(body_.begin(), body_.end(), uint8_t{'\n'}, uint8_t{'\r'});
    if (translation_ == 3) body_.erase(std::remove(body_.begin(), body_.end(), uint8_t{'\n'}), body_.end());

    if (ok) {
        log().info("FujiNet", "built-in N: fetched " + spec_ + " (" +
                              std::to_string(body_.size()) + " bytes)");
    } else if (!(fetchWarned_ & kFetchSaidFailed)) {
        // This runs on the CPU thread under stateMutex, and a refused fetch
        // comes back in microseconds: once per device.
        fetchWarned_ |= kFetchSaidFailed;
        log().info("FujiNet", "built-in N: failed " + spec_ + " (said once)");
    }
}

bool FujiNetNetDevice::open(const std::string& devicespec, uint8_t mode,
                            uint8_t translation)
{
    close();
    translation &= 0x7F;

    // Only a GET is served. [C] fujinet-firmware lib/network-protocol/HTTP.cpp
    // :127-147 @ a42569f: 4 and 12 are GET, 8 PUT, 5 and 9 DELETE, 13 and 14
    // POST / PUT, anything else "not implemented"; 6 and 7 list a directory.
    // Answering a DELETE with a fetch would tell the guest it was done.
    // Translation 4 (PETSCII) is refused the same way.
    if ((mode != 4 && mode != 12) || translation > 3) {
        error_       = kNetErrNotImplemented;
        return false;
    }

    std::string host, path;
    uint16_t port = 80;
    if (!parseSpec(devicespec, host, port, path)) {
        error_ = kErrGeneral;
        // Once per device: the guest's OPEN retry loop runs on the CPU thread
        // under stateMutex.
        if (!specWarned_)
            log().warn("FujiNet", "built-in N: cannot open \"" + devicespec +
                                  "\" — only plain http:// is served here "
                                  "(said once)");
        specWarned_ = true;
        return false;
    }

    // Off the CPU thread — see the header. The worker is DETACHED and holds
    // its own reference to the shared block, so nothing here ever waits for
    // it: the device can be destroyed (which it is, under the machine lock,
    // whenever the card is unplugged) while the fetch is still running.
    //
    // Bounded, process-wide. close() only CANCELS a worker, and the guest
    // is inside the perimeter: an OPEN/CLOSE retry loop against a host that
    // drops SYNs used to leave one thread and one socket alive per pass for
    // the whole connect timeout — 1 200 threads and 1 500 fds measured, and
    // under macOS's 256-fd launchd limit every other file POM2 opens (media
    // autosave, snapshots) then failed with EMFILE. Past the cap an OPEN is
    // answered "busy" until a cancelled worker drains, which the sliced
    // connect makes a matter of ~100 ms (bug hunt 2026-09-29).
    if (inFlightFetches().load() >= kMaxInFlightFetches) {
        error_       = kErrGeneral;
        return false;
    }
    spec_        = devicespec;
    translation_ = translation;
    error_       = kErrSuccess;   // nothing has gone wrong yet
    auto f = std::make_shared<Fetch>();
    f->quiet = fetchWarned_;   // before the worker exists: no lock needed
    const int budget = deadlineMs_;
    const bool allowLoopback = allowLoopback_;
    const bool firstHopLoopback = firstHopLoopbackForTest_;
    inFlightFetches().fetch_add(1);
    try {
        std::thread([f, host, port, path, budget, allowLoopback, firstHopLoopback] {
            pom2::runGuarded("FujiNetN", [&] {
                fetchInto(*f, host, port, path, budget, allowLoopback,
                          firstHopLoopback);
            });
            // Outside runGuarded on purpose: an exception that escaped the
            // fetch must still end it, or a guest polls STATUS for ever.
            {
                std::lock_guard<std::mutex> lk(f->mtx);
                f->done = true;
            }
            inFlightFetches().fetch_sub(1);
        }).detach();
    } catch (const std::system_error&) {
        // Out of threads: an I/O error for the guest, not an exception on
        // the CPU thread in the middle of a SmartPort call.
        inFlightFetches().fetch_sub(1);
        error_       = kErrGeneral;
        return false;
    }
    fetch_ = f;
    return true;
}

void FujiNetNetDevice::close()
{
    // Abandon anything in flight rather than waiting for it: the worker sees
    // the flag at its next slice and tidies up after itself.
    if (fetch_) {
        fetch_->cancel.store(true);
        {
            // What it has said so far still counts: an OPEN that never polls
            // STATUS reaches here, not harvest().
            std::lock_guard<std::mutex> lk(fetch_->mtx);
            fetchWarned_ |= fetch_->said;
        }
        fetch_.reset();
    }
    open_ = false;
    body_.clear();
    cursor_ = 0;
}

void FujiNetNetDevice::status(uint8_t out[4]) const
{
    pump();
    if (fetch_) {
        // The fetch is still running. "Connected, nothing waiting" is what a
        // slow server looks like anyway, and it is what keeps a guest's poll
        // loop polling instead of concluding the device is dead.
        out[0] = out[1] = 0;
        out[2] = 1;
        out[3] = kErrSuccess;
        return;
    }
    const std::size_t avail = std::min<std::size_t>(available(), kMaxStatusAvail);
    out[0] = static_cast<uint8_t>(avail & 0xFF);
    out[1] = static_cast<uint8_t>((avail >> 8) & 0xFF);
    // "Connected" stays true while there is still body to hand over: guest
    // loops read until this clears, and dropping it early truncates the page.
    out[2] = (open_ && available() > 0) ? 1 : 0;
    // All read and nothing wrong is END OF FILE (kNetErrEndOfFile): with
    // "success" there, fujinet-lib's read loop never ended.
    out[3] = open_ && available() == 0 && error_ == kErrSuccess ? kNetErrEndOfFile : error_;
}

std::size_t FujiNetNetDevice::read(uint8_t* dst, std::size_t n)
{
    harvest();
    const std::size_t take = std::min(n, available());
    if (take) {
        std::memcpy(dst, body_.data() + cursor_, take);
        cursor_ += take;
    }
    return take;
}

}  // namespace pom2

#endif  // POM2_HAS_SOCKETS
