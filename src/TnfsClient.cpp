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

#include "TnfsClient.h"

#include "SocketUtil.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <thread>

#ifndef _WIN32
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

// No host sockets under Emscripten: every entry point refuses there with a
// reason the caller can show.
#if !POM2_HAS_SOCKETS

namespace pom2 {

namespace {
const char* kNoSockets =
    "TNFS needs host sockets; this build has none (browser target)";
}

TnfsClient::~TnfsClient() = default;

bool TnfsClient::mount(const std::string&, uint16_t, const std::string&,
                       std::string& errOut)
{
    errOut = kNoSockets;
    return false;
}

void TnfsClient::unmount() {}

bool TnfsClient::listDir(const std::string&, std::vector<DirEntry>&,
                         std::string& errOut)
{
    errOut = kNoSockets;
    return false;
}

int TnfsClient::openFile(const std::string&, std::string& errOut)
{
    errOut = kNoSockets;
    return -1;
}

bool TnfsClient::fileSize(const std::string&, uint32_t&, std::string& errOut)
{
    errOut = kNoSockets;
    return false;
}

bool TnfsClient::readAt(int, uint32_t, uint8_t*, uint32_t, std::string& errOut)
{
    errOut = kNoSockets;
    return false;
}

void TnfsClient::closeFile(int) {}

}  // namespace pom2

#else   // POM2_HAS_SOCKETS

namespace pom2 {

namespace {

/// How long an LSEEK reply's position may trail its status byte over TCP.
constexpr int kLseekPositionWaitMs = 500;

std::string hex8(uint8_t v)
{
    static const char* d = "0123456789ABCDEF";
    return std::string(1, d[(v >> 4) & 0xF]) + std::string(1, d[v & 0xF]);
}


void put16(std::vector<uint8_t>& v, uint16_t x)
{
    v.push_back(static_cast<uint8_t>(x & 0xFF));
    v.push_back(static_cast<uint8_t>(x >> 8));
}

uint16_t get16(const uint8_t* p)
{
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

/// TNFS has its OWN result table, NOT errno (ACCESS_DENIED is 0x09 here and
/// 0x0D in errno). [B] tnfs-protocol.md "List of Valid Return Codes" @
/// spectranet 5a82b42; the same values in fujinet-firmware
/// lib/TNFSlib/tnfslib.h:76-110 @ 8fde0c2c. Only the codes a caller can act on
/// are named; the rest are reported numerically.
const char* statusName(uint8_t s)
{
    switch (s) {
    case 0x00: return "success";
    case 0x01: return "operation not permitted";
    case 0x02: return "file not found";
    case 0x03: return "I/O error";
    case 0x04: return "no such device";
    case 0x06: return "bad file number";
    case 0x07: return "try again";
    case 0x09: return "access denied";
    case 0x0A: return "resource busy";
    case 0x0C: return "not a directory";
    case 0x0D: return "is a directory";
    case 0x0E: return "invalid argument";
    case 0x10: return "too many files open";
    case 0x14: return "read-only filesystem";
    case 0x15: return "name too long";
    case 0x16: return "function unimplemented";
    case 0x20: return "stale handle";
    case 0x21: return "end of file";
    case 0xFF: return "invalid handle (usually: the session id was not adopted)";
    default:   return nullptr;
    }
}

std::string statusText(uint8_t s)
{
    const char* n = statusName(s);
    if (n) return n;
    char buf[32];
    std::snprintf(buf, sizeof buf, "TNFS status 0x%02X", s);
    return buf;
}

}  // namespace

TnfsClient::~TnfsClient() { unmount(); }

// ── Transport ─────────────────────────────────────────────────────────────

bool TnfsClient::openTransport(const std::string& host, uint16_t port,
                               bool wantTcp, std::string& errOut)
{
    closeTransport();
    ensureSocketStack();   // Winsock needs WSAStartup; no-op elsewhere

    // Both the resolve and a TCP connect get HARD deadlines: SO_SNDTIMEO does
    // not bound a blocking connect() on macOS (measured 2026-08-21: 75 s against
    // a SYN-swallowing host with the option asking 8; SocketUtil.h), and
    // getaddrinfo has no bound. The user waits on this thread.
    const std::string portStr = std::to_string(port);
    addrinfo* res = nullptr;
    if (!resolveBounded(host, portStr, timeoutMs_, &res,
                        wantTcp ? SOCK_STREAM : SOCK_DGRAM,
                        wantTcp ? IPPROTO_TCP : IPPROTO_UDP)) {
        errOut = "cannot resolve " + host;
        return false;
    }

    bool ok = false;
    for (addrinfo* a = res; a; a = a->ai_next) {
        socket_t s = kInvalidSocket;
        if (wantTcp) {
            // connectBounded leaves the socket non-blocking; this client
            // does plain blocking I/O under SO_RCVTIMEO, so flip it back.
            if (!connectBounded(a, timeoutMs_, s)) continue;
            if (!setBlocking(s)) { closeHostSocketValue(s); continue; }
        } else {
            s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
            if (!isValidSocket(s)) continue;
            disableSigpipe(s);
            // UDP "connect" only fixes the peer address — it cannot block.
            if (::connect(s, a->ai_addr,
                          static_cast<socklen_c>(a->ai_addrlen)) != 0) {
                closeHostSocketValue(s);
                continue;
            }
        }
        fd_  = s;
        applySocketTimeout(timeoutMs_);
        tcp_ = wantTcp;
        ok   = true;
        break;
    }
    ::freeaddrinfo(res);

    if (!ok) {
        errOut = std::string(wantTcp ? "TCP" : "UDP") + " connect to " + host +
                 ":" + portStr + " failed: " + lastSocketErrorText();
    }
    return ok;
}

void TnfsClient::applySocketTimeout(int ms)
{
    if (!isValidSocket(fd_)) return;
#ifdef _WIN32
    // Winsock reads a DWORD of milliseconds here, not a timeval: 5 s passed as a
    // timeval is 5 ms, and under a second no timeout at all (as applyRecvTimeout,
    // AiControlServer.cpp).
    const DWORD tv = static_cast<DWORD>(ms);
#else
    timeval tv{};
    tv.tv_sec  = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
#endif
    ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO,
                 reinterpret_cast<const char*>(&tv), sizeof tv);
    ::setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO,
                 reinterpret_cast<const char*>(&tv), sizeof tv);
}

bool TnfsClient::waitOut(int ms)
{
    const auto until = std::chrono::steady_clock::now() +
                       std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < until) {
        if (stopped()) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return !stopped();
}

void TnfsClient::closeTransport()
{
    if (isValidSocket(fd_)) closeHostSocket(fd_);
    fd_ = kInvalidSocket;
}

bool TnfsClient::sendRecvTcp(const uint8_t* pkt, std::size_t n,
                             std::vector<uint8_t>& raw, std::string& errOut)
{
    // Pre-send drain: anything readable BEFORE our request is sent is the tail of
    // an earlier reply (STAT's optional time/uid fields, say). Parsed as a fresh
    // header, it would desynchronise the session until remount.
    {
        char junk[512];
        std::size_t drained = 0;
        while (drained < 64 * 1024 &&
               waitSocket(fd_, SocketWait::Read, 0) == WaitResult::Ready) {
            const iolen_t r = ::recv(fd_, junk, sizeof junk, 0);
            if (r <= 0) break;
            drained += static_cast<std::size_t>(r);
        }
    }

    if (sendNoSignal(fd_, pkt, n) != static_cast<iolen_t>(n)) {
        errOut = "TNFS send failed: " + lastSocketErrorText();
        return false;
    }

    // No length prefix on the wire (TnfsClient.h): one recv() normally brings the
    // whole reply, but a split segment is legal TCP, so top up. Getting this wrong
    // desynchronises the session on the first large block instead of failing.
    uint8_t buf[kHeaderSize + kMaxPayload];
    std::size_t have = 0;
    auto pull = [&](std::size_t want) -> bool {
        while (have < want) {
            if (stopped()) return false;
            const iolen_t r = ::recv(fd_, reinterpret_cast<char*>(buf + have),
                                     static_cast<iolen_t>(want - have), 0);
            if (r <= 0) return false;
            have += static_cast<std::size_t>(r);
        }
        return true;
    };

    const iolen_t first = ::recv(fd_, reinterpret_cast<char*>(buf),
                                 static_cast<iolen_t>(sizeof buf), 0);
    if (first <= 0) { errOut = "TNFS: no response (TCP)"; return false; }
    have = static_cast<std::size_t>(first);

    if (!pull(kHeaderSize + 1)) {              // header + status byte
        errOut = "TNFS: truncated response header";
        return false;
    }

    // Per-command framing: pull each SUCCESS reply's payload, or its tail strands
    // in the socket buffer. Fixed sizes per the TNFS spec + the reference fujinet
    // tnfslib; READDIR's name is pulled to its NUL. STAT may carry optional fields
    // (times, uid/gid strings) past the 10 read here: the pre-send drain's job.
    const uint8_t cmd      = buf[3];
    const bool    okStatus = (buf[kHeaderSize] == 0x00);
    if (buf[kHeaderSize] == kTnfsEagain && !pull(kHeaderSize + 3)) {
        errOut = "TNFS: truncated back-off";
        return false;
    }
    if (okStatus) {
        std::size_t want = kHeaderSize + 1;
        switch (cmd) {
        case kTnfsMount:   want += 4;  break;  // version(2) + retry delay(2)
        case kTnfsOpen:
        case kTnfsOpenDir: want += 1;  break;  // handle
        case kTnfsStat:    want += 10; break;  // mode(2) uid(2) gid(2) size(4)
        default:                       break;  // status-only replies
        }
        if (!pull(want)) { errOut = "TNFS: truncated reply payload"; return false; }
    }
    // LSEEK: a server past version 1.0 follows the status with the new
    // position, u32 LE ([B] tnfs-protocol.md § LSEEK @ 5a82b42; tnfsd/
    // tnfs_file.c:240-245 always sends it). In a later segment, those 4 bytes can
    // land after the next pre-send drain and be parsed as a header: wait a
    // bounded while, tolerate their absence; once one byte is in, all four.
    if (cmd == kTnfsLseek && okStatus && serverVersion_ > 0x0100) {
        constexpr std::size_t kWithPos = kHeaderSize + 5;
        const bool started = have > kHeaderSize + 1 ||
            waitSocket(fd_, SocketWait::Read, std::min(timeoutMs_, kLseekPositionWaitMs))
                == WaitResult::Ready;
        if (started && !pull(kWithPos)) {
            errOut = "TNFS: truncated LSEEK position";
            return false;
        }
    }
    if (cmd == kTnfsRead && okStatus) {
        if (!pull(kHeaderSize + 3)) {          // status + 16-bit count
            errOut = "TNFS: truncated READ header";
            return false;
        }
        const std::size_t want = kHeaderSize + 3 + get16(buf + kHeaderSize + 1);
        if (want > sizeof buf) { errOut = "TNFS: oversized READ reply"; return false; }
        if (!pull(want)) { errOut = "TNFS: truncated READ payload"; return false; }
        have = want;
    } else if (cmd == kTnfsReadDir && okStatus) {
        // One NUL-terminated name follows the status.
        for (;;) {
            bool haveNul = false;
            for (std::size_t i = kHeaderSize + 1; i < have; ++i)
                if (buf[i] == 0x00) { haveNul = true; break; }
            if (haveNul) break;
            if (have >= sizeof buf) { errOut = "TNFS: oversized READDIR reply"; return false; }
            if (!pull(have + 1)) { errOut = "TNFS: truncated READDIR reply"; return false; }
        }
    }

    raw.assign(buf, buf + have);
    return true;
}

bool TnfsClient::sendRecvUdp(const uint8_t* pkt, std::size_t n,
                             std::vector<uint8_t>& raw, std::string& errOut)
{
    uint8_t buf[kHeaderSize + kMaxPayload];
    for (int attempt = 0; attempt < retries_; ++attempt) {
        // Polled per attempt: Ctrl+C is answered within one timeout, not after
        // the whole ladder (retries × per-request timeout).
        if (stopped()) { errOut = "TNFS: cancelled"; return false; }
        if (sendNoSignal(fd_, pkt, n) != static_cast<iolen_t>(n)) {
            errOut = "TNFS send failed: " + lastSocketErrorText();
            return false;
        }
        // A reply carrying another sequence number is a straggler from an
        // earlier attempt: drop it and KEEP LISTENING on this one, without
        // re-sending and without spending an attempt. Bounded: a server that always
        // answers with the wrong sequence byte must not hang the client or make it
        // storm packets (446 000 requests in 6 s measured against a hostile
        // stub, on a 0.6 s budget).
        for (int straggler = 0; straggler < kMaxStragglers; ++straggler) {
            const iolen_t r = ::recv(fd_, reinterpret_cast<char*>(buf),
                                     static_cast<iolen_t>(sizeof buf), 0);
            if (r < kHeaderSize) break;                   // timeout -> re-send
            if (buf[2] != pkt[2]) continue;               // not ours
            raw.assign(buf, buf + r);
            return true;
        }
    }
    errOut = "TNFS: no response after " + std::to_string(retries_) +
             " attempts (UDP)";
    return false;
}

bool TnfsClient::transact(uint8_t command, const uint8_t* payload,
                          std::size_t n, std::vector<uint8_t>& reply,
                          std::string& errOut)
{
    if (!isValidSocket(fd_)) { errOut = "TNFS: not connected"; return false; }
    if (n > kMaxPayload)     { errOut = "TNFS: payload too large"; return false; }

    // EAGAIN: the server is busy and names a back-off; the request is sent
    // again once it expires ([B] tnfs-protocol.md header section @ 5a82b42).
    // Under a NEW sequence number: tnfsd replays its cached last reply for a
    // repeated one (tnfsd/datagram.c:363 @ 5a82b42), which would be the same
    // EAGAIN.
    for (int busy = 0; ; ++busy) {
        std::vector<uint8_t> pkt;
        pkt.reserve(kHeaderSize + n);
        pkt.push_back(static_cast<uint8_t>(session_ & 0xFF));
        pkt.push_back(static_cast<uint8_t>(session_ >> 8));
        pkt.push_back(sequence_++);
        pkt.push_back(command);
        pkt.insert(pkt.end(), payload, payload + n);

        std::vector<uint8_t> raw;
        const bool ok = tcp_ ? sendRecvTcp(pkt.data(), pkt.size(), raw, errOut)
                             : sendRecvUdp(pkt.data(), pkt.size(), raw, errOut);
        if (!ok) return false;
        if (raw.size() < static_cast<std::size_t>(kHeaderSize)) {
            errOut = "TNFS: runt response";
            return false;
        }
        // The transports hand back the whole packet: MOUNT's reply carries the
        // session id in its HEADER.
        replySession_ = get16(raw.data());
        if (raw[2] != pkt[2]) {
            errOut = "TNFS: reply for another sequence";
            return false;
        }
        // The echoed command and session id must match what went out. sendRecvTcp
        // keys its framing on the command byte: a reply with another one strands its
        // tail, and every later handle, size and count is then read at a stream
        // offset the server chose.
        if (raw[3] != command) {
            errOut = "TNFS: reply for command 0x" + hex8(raw[3]) +
                     " answering 0x" + hex8(command);
            return false;
        }
        if (mounted_ && replySession_ != session_) {
            errOut = "TNFS: reply for another session";
            return false;
        }
        reply.assign(raw.begin() + kHeaderSize, raw.end());
        if (reply.empty() || reply[0] != kTnfsEagain || busy >= kMaxEagainRetries)
            return true;                      // an answer, or EAGAIN out of patience
        if (reply.size() < 3) { errOut = "TNFS: truncated back-off"; return false; }
        const int waitMs = std::max<int>(get16(reply.data() + 1), minRetryMs_);
        if (waitMs > kMaxBackoffMs) return true;  // surface EAGAIN without retrying early
        if (!waitOut(waitMs)) { errOut = "TNFS: cancelled"; return false; }
    }
}

// ── Session ───────────────────────────────────────────────────────────────

bool TnfsClient::mount(const std::string& host, uint16_t port,
                       const std::string& path, std::string& errOut)
{
    unmount();
    host_ = host;
    port_ = port ? port : kDefaultPort;

    // MOUNT payload: protocol version (minor, major), then mount point, user
    // and password, each NUL-terminated. POM2 mounts anonymously — the spec
    // allows it and every public server this targets is anonymous.
    std::vector<uint8_t> body;
    body.push_back(0x00);                 // version minor
    body.push_back(0x01);                 // version major -> 1.0
    const std::string mp = path.empty() ? "/" : path;
    body.insert(body.end(), mp.begin(), mp.end());
    body.push_back(0x00);
    body.push_back(0x00);                 // user
    body.push_back(0x00);                 // password

    // TCP first, UDP second: why, in TnfsClient.h.
    std::string tcpErr, udpErr;
    for (int pass = 0; pass < 2; ++pass) {
        // Checked BETWEEN the passes: a Ctrl+C during the TCP attempt must not buy
        // a whole UDP retry ladder on top.
        if (aborted()) {
            errOut = "TNFS mount cancelled";
            closeTransport();
            return false;
        }
        const bool wantTcp = (pass == 0);
        std::string& err = wantTcp ? tcpErr : udpErr;
        if (!openTransport(host_, port_, wantTcp, err)) continue;

        session_  = 0;
        sequence_ = 0;
        std::vector<uint8_t> reply;
        if (!transact(kTnfsMount, body.data(), body.size(), reply, err)) {
            closeTransport();
            continue;
        }
        if (reply.empty() || reply[0] != 0x00) {
            err = "MOUNT refused: " +
                  (reply.empty() ? std::string("empty reply")
                                 : statusText(reply[0]));
            closeTransport();
            if (!reply.empty() && reply[0] == kTnfsEagain) {
                errOut = err;
                return false;  // changing transport would retry the same busy server
            }
            continue;
        }
        // MOUNT's reply HEADER holds the assigned session id, which every later
        // request must echo. Left at 0, MOUNT still reports success but a strict
        // server answers the next command with TNFS_RESULT_INVALID_HANDLE (0xFF).
        session_ = replySession_;
        mounted_ = true;
        // Reply: status, version (2), minimum retry time (2, ms, LE). The
        // UDP resend interval is the recv timeout, so it is raised to it.
        minRetryMs_ = reply.size() >= 5 ? get16(reply.data() + 3) : 0;
        serverVersion_ = reply.size() >= 3 ? get16(reply.data() + 1) : 0;  // minor, major
        if (!tcp_ && minRetryMs_ > timeoutMs_)
            applySocketTimeout(std::min(minRetryMs_, kMaxMinRetryMs));
        return true;
    }

    errOut = "TNFS mount failed. TCP: " + (tcpErr.empty() ? "n/a" : tcpErr) +
             " | UDP: " + (udpErr.empty() ? "n/a" : udpErr);
    closeTransport();
    return false;
}

void TnfsClient::unmount()
{
    if (mounted_ && isValidSocket(fd_)) {
        std::vector<uint8_t> reply;
        std::string err;
        transact(kTnfsUnmount, nullptr, 0, reply, err);
    }
    mounted_ = false;
    session_ = 0;
    minRetryMs_ = 0;
    serverVersion_ = 0;
    closeTransport();
}

// ── Directories ───────────────────────────────────────────────────────────

bool TnfsClient::listDir(const std::string& path, std::vector<DirEntry>& out,
                         std::string& errOut)
{
    out.clear();
    if (!mounted_) { errOut = "TNFS: not mounted"; return false; }

    std::vector<uint8_t> body(path.begin(), path.end());
    body.push_back(0x00);
    std::vector<uint8_t> reply;
    if (!transact(kTnfsOpenDir, body.data(), body.size(), reply, errOut))
        return false;
    if (reply.size() < 2 || reply[0] != 0x00) {
        errOut = "OPENDIR " + path + ": " +
                 (reply.empty() ? "empty reply" : statusText(reply[0]));
        return false;
    }
    const uint8_t handle = reply[1];

    // READDIR yields one NUL-terminated name per call. Only EOF completes
    // the listing; another error or a malformed name leaves it incomplete.
    // Bounded (kMaxDirEntries): a server that always answers with one more name
    // would grow `out` until the host runs out of memory (measured: 273 000 round
    // trips in 5 s).
    bool truncated = false;
    for (std::size_t guard = 0; ; ++guard) {
        if (guard >= kMaxDirEntries) { truncated = true; break; }
        std::vector<uint8_t> r;
        // A transport failure is NOT the end of the directory: the caller must not
        // believe a cut listing is whole.
        if (!transact(kTnfsReadDir, &handle, 1, r, errOut)) { truncated = true; break; }
        if (!r.empty() && r[0] == 0x21) break;  // end of directory
        if (r.empty() || r[0] != 0x00) {
            errOut = "READDIR " + path + ": " +
                     (r.empty() ? "empty reply" : statusText(r[0]));
            truncated = true;
            break;
        }
        const char* name = reinterpret_cast<const char*>(r.data() + 1);
        const std::size_t max = r.size() - 1;
        const std::size_t len = ::strnlen(name, max);
        if (len == 0 || len == max) {
            errOut = "READDIR " + path + ": malformed name";
            truncated = true;
            break;
        }
        DirEntry e;
        e.name = std::string(name, len);
        // The plain READDIR carries no type flag; a trailing '/' is the
        // convention servers use, and OPENDIRX (which does carry flags) is
        // deliberately not used here — it is not universally implemented.
        if (!e.name.empty() && e.name.back() == '/') {
            e.isDir = true;
            e.name.pop_back();
        }
        if (e.name != "." && e.name != "..") out.push_back(std::move(e));
    }

    std::vector<uint8_t> r;
    std::string ignored;
    transact(kTnfsCloseDir, &handle, 1, r, ignored);
    if (truncated && errOut.empty())
        errOut = "READDIR " + path + ": listing truncated at " +
                 std::to_string(out.size()) + " entries";
    return !truncated;
}

// ── Files ─────────────────────────────────────────────────────────────────

int TnfsClient::openFile(const std::string& path, std::string& errOut)
{
    if (!mounted_) { errOut = "TNFS: not mounted"; return -1; }

    std::vector<uint8_t> body;
    put16(body, 0x0001);                  // open mode: read only
    put16(body, 0x0000);                  // create permissions: unused
    body.insert(body.end(), path.begin(), path.end());
    body.push_back(0x00);

    std::vector<uint8_t> reply;
    if (!transact(kTnfsOpen, body.data(), body.size(), reply, errOut)) return -1;
    if (reply.size() < 2 || reply[0] != 0x00) {
        errOut = "OPEN " + path + ": " +
                 (reply.empty() ? "empty reply" : statusText(reply[0]));
        return -1;
    }
    return reply[1];
}

bool TnfsClient::fileSize(const std::string& path, uint32_t& out,
                          std::string& errOut)
{
    if (!mounted_) { errOut = "TNFS: not mounted"; return false; }
    std::vector<uint8_t> body(path.begin(), path.end());
    body.push_back(0x00);

    std::vector<uint8_t> reply;
    if (!transact(kTnfsStat, body.data(), body.size(), reply, errOut)) return false;
    // The size field lives at payload offsets 7..10, so ELEVEN bytes are needed;
    // it then sizes the buffer that READ fills.
    if (reply.size() < 11 || reply[0] != 0x00) {
        errOut = "STAT " + path + ": " +
                 (reply.empty() ? "empty reply" : statusText(reply[0]));
        return false;
    }
    // Reply: status, mode(2), uid(2), gid(2), size(4), ...
    const uint8_t* p = reply.data() + 7;
    out = static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
          (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
    return true;
}

bool TnfsClient::readAt(int handle, uint32_t offset, uint8_t* dst, uint32_t n,
                        std::string& errOut)
{
    if (!mounted_) { errOut = "TNFS: not mounted"; return false; }
    if (handle < 0) { errOut = "TNFS: bad handle"; return false; }

    // The server keeps the file position: one LSEEK per call is enough.
    {
        std::vector<uint8_t> body;
        body.push_back(static_cast<uint8_t>(handle));
        body.push_back(0x00);             // SEEK_SET
        body.push_back(static_cast<uint8_t>(offset & 0xFF));
        body.push_back(static_cast<uint8_t>((offset >> 8) & 0xFF));
        body.push_back(static_cast<uint8_t>((offset >> 16) & 0xFF));
        body.push_back(static_cast<uint8_t>((offset >> 24) & 0xFF));
        std::vector<uint8_t> reply;
        if (!transact(kTnfsLseek, body.data(), body.size(), reply, errOut))
            return false;
        if (reply.empty() || reply[0] != 0x00) {
            errOut = "LSEEK: " + (reply.empty() ? std::string("empty reply")
                                                : statusText(reply[0]));
            return false;
        }
    }

    uint32_t done = 0;
    while (done < n) {
        const uint16_t chunk = static_cast<uint16_t>(
            (n - done > static_cast<uint32_t>(kMaxReadChunk))
                ? kMaxReadChunk : (n - done));
        if (stopped()) { errOut = "TNFS: cancelled"; return false; }
        std::vector<uint8_t> body;
        body.push_back(static_cast<uint8_t>(handle));
        put16(body, chunk);

        std::vector<uint8_t> reply;
        if (!transact(kTnfsRead, body.data(), body.size(), reply, errOut))
            return false;
        if (reply.size() < 3 || reply[0] != 0x00) {
            errOut = "READ: " + (reply.empty() ? std::string("empty reply")
                                               : statusText(reply[0]));
            return false;
        }
        const uint16_t got = get16(reply.data() + 1);
        // `got` is the SERVER's number and `dst` the caller's buffer: bound it by
        // what we ASKED for, not by what arrived, or the server writes past the end
        // of the caller's heap block. Pinned by tnfs_client_hostile.
        if (got == 0 || got > chunk) {
            errOut = "READ: server declared " + std::to_string(got) +
                     " bytes for a " + std::to_string(chunk) + "-byte request";
            return false;
        }
        if (reply.size() < static_cast<std::size_t>(3 + got)) {
            errOut = "READ: short reply (" + std::to_string(got) + " declared, " +
                     std::to_string(reply.size()) + " bytes)";
            return false;
        }
        std::memcpy(dst + done, reply.data() + 3, got);
        done += got;
    }
    return true;
}

void TnfsClient::closeFile(int handle)
{
    if (!mounted_ || handle < 0) return;
    const uint8_t h = static_cast<uint8_t>(handle);
    std::vector<uint8_t> reply;
    std::string ignored;
    transact(kTnfsClose, &h, 1, reply, ignored);
}

}  // namespace pom2

#endif  // POM2_HAS_SOCKETS
