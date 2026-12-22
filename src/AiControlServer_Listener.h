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

// AiControlServer_Listener — the AI control server's second listener, on
// [::1], the accept loop over both (AiControlServer::start/runWorker), and
// the request-framing checks readRequest makes. Header-only: it is the
// listener plumbing of AiControlServer.cpp, kept beside it so that file
// stays one concern.
#pragma once

#include "Pom2Build.h"

#if POM2_HAS_SOCKETS

#include "SocketCompat.h"   // first: winsock2.h must precede any windows.h
#include "SocketUtil.h"     // PollAccept, and the accept rules it documents
#include "Logger.h"

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace pom2::aictl {

// 127.0.0.1 alone left [::1]:<port> free, and `localhost` resolves to ::1
// FIRST on most hosts: any local process could bind [::1]:6503 and collect
// the X-POM2-Token of every client that dials `http://localhost:6503`
// (curl, a browser-less agent) before it ever fell back to IPv4. So the
// server holds both. The v6 one is a best effort — a host with no IPv6 (or
// with it disabled on loopback) runs on v4 as before — but a port someone
// else already holds on ::1 is said loudly, because that is the attack.
inline bool errAddressTaken(int e)
{
#ifdef _WIN32
    // An SO_EXCLUSIVEADDRUSE holder answers WSAEACCES, a plain one
    // WSAEADDRINUSE: both mean somebody else is on that port.
    return e == WSAEADDRINUSE || e == WSAEACCES;
#else
    return e == EADDRINUSE;
#endif
}

inline pom2::socket_t openLoopbackV6Listener(uint16_t port)
{
    const std::string where = "[::1]:" + std::to_string(port);
    const pom2::socket_t fd = ::socket(AF_INET6, SOCK_STREAM, 0);
    if (!pom2::isValidSocket(fd)) {
        pom2::log().info("AICtrl", "no IPv6 socket (" + pom2::lastSocketErrorText() +
                                   "): listening on 127.0.0.1 only");
        return pom2::kInvalidSocket;
    }
    // ::1 only, never the v4-mapped space: the v4 socket owns 127.0.0.1.
    (void)pom2::setSockOptInt(fd, IPPROTO_IPV6, IPV6_V6ONLY, 1);
    // The same bind policy as the v4 socket (SocketCompat.h, trap 6): on
    // Winsock a bare SO_REUSEADDR would let another process bind on top.
    pom2::setListenerBindPolicy(fd);
    sockaddr_in6 addr{};
    addr.sin6_family = AF_INET6;
    addr.sin6_addr.s6_addr[15] = 1;      // ::1 (in6addr_loopback, spelt portably)
    addr.sin6_port   = htons(port);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        const int e = pom2::lastSocketError();
        if (errAddressTaken(e))
            pom2::log().warn("AICtrl",
                where + " is TAKEN by another process: a client that dials `localhost` "
                "may reach it before 127.0.0.1 and hand it the X-POM2-Token. Dial "
                "127.0.0.1 explicitly, or find what holds the port. Listening on "
                "127.0.0.1 only.");
        else
            pom2::log().info("AICtrl", "bind " + where + " unavailable (" +
                                       pom2::socketErrorText(e) + "): listening on 127.0.0.1 only");
        pom2::closeHostSocketValue(fd);
        return pom2::kInvalidSocket;
    }
    if (::listen(fd, 4) != 0) {
        pom2::log().warn("AICtrl", "listen() on " + where + " failed: " +
                                   pom2::lastSocketErrorText() + " — listening on 127.0.0.1 only");
        pom2::closeHostSocketValue(fd);
        return pom2::kInvalidSocket;
    }
    return fd;
}

inline std::string peerText(const sockaddr_storage& peer)
{
    char buf[INET6_ADDRSTRLEN] = {};
    const void* at = nullptr;
    if (peer.ss_family == AF_INET)
        at = &reinterpret_cast<const sockaddr_in&>(peer).sin_addr;
    else if (peer.ss_family == AF_INET6)
        at = &reinterpret_cast<const sockaddr_in6&>(peer).sin6_addr;
    if (!at || ::inet_ntop(peer.ss_family, const_cast<void*>(at), buf, sizeof(buf)) == nullptr)
        return "?";
    return buf;
}

/// pollAcceptOnce (SocketUtil.h) over the TWO listeners: wait on both for up
/// to `timeoutMs`, accept from the first one ready. Same rules — the
/// listener non-blocking for the accept (the BSD reset-between-poll-and-
/// accept trap), the client back to blocking, a transient accept failure a
/// Retry (with a back-off on exhaustion), anything else a Shutdown.
///
/// `a` is the primary (127.0.0.1) listener, `b` the secondary ([::1]). A
/// listener that FAILS (POLLNVAL, an accept error that is not transient) is a
/// Shutdown when it is `a`; when it is `b`, the call sets `secondaryFailed`
/// and answers Retry, so the caller can drop it (dropSecondaryListener) and
/// carry on with 127.0.0.1 alone — leaving the loop would leave running_
/// true with nobody answering.
inline pom2::PollAccept pollAcceptEither(pom2::socket_t a, pom2::socket_t b, int timeoutMs,
                                  pom2::socket_t& outFd, std::string& peer,
                                  bool& secondaryFailed)
{
    secondaryFailed = false;
    using pom2::PollAccept;
    outFd = pom2::kInvalidSocket;
    const pom2::socket_t fds[2] = { a, b };
    pom2::socket_t ready = pom2::kInvalidSocket;
#ifdef _WIN32
    // select(), as waitSocket uses on Winsock; an fd_set is an array of
    // handles there, so two sockets need no FD_SETSIZE thought.
    fd_set rd, ex;
    FD_ZERO(&rd); FD_ZERO(&ex);
    int armed = 0;
    for (pom2::socket_t s : fds)
        if (pom2::isValidSocket(s)) { FD_SET(s, &rd); FD_SET(s, &ex); ++armed; }
    if (!armed) return PollAccept::Shutdown;
    timeval tv;
    tv.tv_sec  = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    const int r = ::select(0, &rd, nullptr, &ex, &tv);
    if (r == SOCKET_ERROR)
        return pom2::errInterrupted(pom2::lastSocketError()) ? PollAccept::Retry
                                                             : PollAccept::Shutdown;
    if (r == 0) return PollAccept::Retry;
    for (pom2::socket_t s : fds)
        if (pom2::isValidSocket(s) && (FD_ISSET(s, &rd) || FD_ISSET(s, &ex))) { ready = s; break; }
#else
    struct pollfd pfd[2]{};
    nfds_t n = 0;
    for (pom2::socket_t s : fds)
        if (pom2::isValidSocket(s)) { pfd[n].fd = s; pfd[n].events = POLLIN; ++n; }
    if (n == 0) return PollAccept::Shutdown;
    const int r = ::poll(pfd, n, timeoutMs);
    if (r < 0)
        return pom2::errInterrupted(pom2::lastSocketError()) ? PollAccept::Retry
                                                             : PollAccept::Shutdown;
    if (r == 0) return PollAccept::Retry;
    for (nfds_t i = 0; i < n; ++i) {
        if (pfd[i].revents & POLLNVAL) {
            if (pfd[i].fd != b || !pom2::isValidSocket(a)) return PollAccept::Shutdown;
            secondaryFailed = true;
            return PollAccept::Retry;
        }
        if (pfd[i].revents) { ready = pfd[i].fd; break; }
    }
#endif
    if (!pom2::isValidSocket(ready)) return PollAccept::Retry;
    (void)pom2::setNonBlocking(ready);
    sockaddr_storage from{};
    pom2::socklen_c fromLen = sizeof(from);
    const pom2::socket_t fd = ::accept(ready, reinterpret_cast<sockaddr*>(&from), &fromLen);
    if (!pom2::isValidSocket(fd)) {
        const int e = pom2::lastSocketError();
        if (pom2::errInterrupted(e) || pom2::errWouldBlock(e)) return PollAccept::Retry;
        if (pom2::errTransientAccept(e)) {
            if (pom2::errAcceptExhaustion(e))
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            return PollAccept::Retry;
        }
        if (ready == b && pom2::isValidSocket(a)) { secondaryFailed = true; return PollAccept::Retry; }
        return PollAccept::Shutdown;
    }
    (void)pom2::setBlocking(fd);
    peer  = peerText(from);
    outFd = fd;
    return PollAccept::Accepted;
}

/// Close the failed [::1] listener and say so, once — the server goes on
/// with 127.0.0.1 alone. Under `clientFdMtx`, and only while no stop is
/// under way: stopLocked() shuts the listener down under the same mutex and
/// closes it after the join, so a descriptor closed here can never be one
/// that stop() then shuts down after the kernel recycled its number.
inline void dropSecondaryListener(std::atomic<pom2::socket_t>& listener, std::mutex& clientFdMtx,
                                  const std::atomic<bool>& stopRequested)
{
    std::lock_guard<std::mutex> lk(clientFdMtx);
    if (stopRequested) return;                // stop() closes it after the join
    const pom2::socket_t fd = listener.exchange(pom2::kInvalidSocket, std::memory_order_acq_rel);
    if (!pom2::isValidSocket(fd)) return;
    pom2::closeHostSocketValue(fd);
    pom2::log().warn("AICtrl", "the [::1] listener failed: it is closed, and the server "
                               "goes on with 127.0.0.1 alone");
}

/// True when `buf` at `at` starts like an HTTP request line ("GET /x …"):
/// an upper-case method token, one space, then a target. What follows the
/// headers of a body-less request may be a second, PIPELINED request.
inline bool beginsRequestLine(const std::string& buf, std::size_t at)
{
    std::size_t i = at;
    while (i < buf.size() && i - at < 16 && buf[i] >= 'A' && buf[i] <= 'Z') ++i;
    return i > at && i + 1 < buf.size() && buf[i] == ' ' && buf[i + 1] != ' ' &&
           buf[i + 1] != '\r' && buf[i + 1] != '\n';
}

/// What arrives within `waitMs` after the header block, appended to `buf`:
/// one recv, only once the socket is readable, so it never blocks. A client
/// that writes the headers and then the body in a second send() leaves the
/// body out of the header loop's last recv, and a POST with no
/// Content-Length must still see it to refuse it. The wait is paid only by
/// such a POST that really has nothing after its headers.
inline void appendLateBytes(pom2::socket_t fd, std::string& buf, int waitMs)
{
    if (pom2::waitSocket(fd, pom2::SocketWait::Read, waitMs) != pom2::WaitResult::Ready) return;
    char chunk[2048];
    const pom2::iolen_t got = pom2::recvSocket(fd, chunk, sizeof(chunk));
    if (got > 0) buf.append(chunk, chunk + got);
}

/// The request's framing headers, before the body is read: false, with the
/// reason and the status, on the ones POM2 refuses.
/// [B] RFC 9112 § 7.1 makes chunked a MUST for HTTP/1.1 recipients; POM2
/// refuses it deliberately (one parser, one framing), with a 411 ([B] RFC
/// 9112 § 6.3, last paragraph; RFC 9110 § 15.5.12). Ignored, the header read
/// an empty body: a chunked soft reset ran HARD (bug hunt 2026-09-17).
/// [B] RFC 9112 § 6.3 item 5, § 6.1 (was RFC 7230 § 3.3.3) — differing or
/// invalid Content-Length is a 400; POM2 also refuses identical duplicates
/// and any Transfer-Encoding (both permitted). headerValue() reads the FIRST
/// of two, so `Content-Length: 2` + `Content-Length: 30` truncated the body.
/// [B] RFC 9112 § 3.2 requires a 400 for an HTTP/1.1 request with no Host or
/// with two; POM2 rejects two but deliberately accepts a missing one on any
/// version (a browser always sends Host, so it cannot be a rebound page).
inline bool framingHeadersOk(const std::vector<std::pair<std::string, std::string>>& headers,
                             std::string& error, int& status)
{
    int lengths = 0, hosts = 0;
    for (const auto& h : headers) {
        const std::string& n = h.first;
        auto is = [&](const char* want) {
            std::size_t k = 0;
            for (; want[k] && k < n.size(); ++k)
                if (std::tolower(static_cast<unsigned char>(n[k])) != want[k]) return false;
            return !want[k] && k == n.size();
        };
        if (is("transfer-encoding")) {   // any one, even empty
            error = "Transfer-Encoding is not supported: send a Content-Length";
            status = 411;
            return false;
        }
        if (is("content-length") && ++lengths > 1) {
            error = "more than one Content-Length header";
            return false;
        }
        if (is("host") && ++hosts > 1) {
            error = "more than one Host header";
            return false;
        }
    }
    return true;
}

}  // namespace pom2::aictl

#endif // POM2_HAS_SOCKETS
