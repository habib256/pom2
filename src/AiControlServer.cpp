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

#include "AiControlServer.h"
#include "AiControlServer_Listener.h"
#include "TextScreenCapture.h"
#include "AiControlJson.h"
#include "MediaMount.h"
#include "Pom2Build.h"

#include "Apple2Display.h"
#include "AtomicFileReplace.h"
#include "CpuClock.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "EmulationController.h"
#include "Logger.h"
#include "ThreadGuard.h"
#include "M6502.h"
#include "MachineSnapshot.h"
#include "SessionFiles.h"
#include "Cc65DebugInfo.h"
#include "DebuggerSymbols.h"
#include "McpProtocol.h"
#include <fstream>
#include "ProgramLoad.h"
#include "Memory.h"
#include "SocketUtil.h"
#include "MouseCard.h"
#include "MouseCardAppleWin.h"
#include "IIcMouse.h"
#include "SlotBus.h"
#include "ResourcePaths.h"
#include "SnapshotIO.h"
#include "SystemProfile.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <filesystem>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <string_view>
#if POM2_HAS_SOCKETS
// POSIX socket stack — the HTTP control endpoint is desktop-only. In a
// WASM build the listener loop and every socket call are compiled out,
// and start()/stop() become logged no-ops. The rest of the server's
// state machine (attach, detach, handlers) stays linked so any callers
// inside the binary still see a valid object.
// Host socket stack for both families — POSIX and Winsock. SocketUtil.h
// (included above) is built on it and carries the accept/SIGPIPE idioms.
#include "SocketCompat.h"
#include "Utf8Path.h"
#endif

namespace pom2 {

using namespace aijson;

namespace {

#if POM2_HAS_SOCKETS
constexpr size_t kMaxBodyBytes    = 1 << 20;   // 1 MiB hard cap on body
constexpr size_t kMaxHeaderBytes  = 64 * 1024; // 64 KiB on the request preamble
constexpr int    kRecvTimeoutMs   = 4000;      // per-recv SO_RCVTIMEO
// Wall-clock cap on the whole readRequest call. The per-recv timeout above
// only protects against an idle peer (no bytes at all); a slow-drip attacker
// dribbling 1 byte every <kRecvTimeoutMs holds the single worker thread —
// the entire AI bridge — for hours, because each recv() returns >0 and the
// loop continues. With a deadline, the loop walks bytes up to a fixed wall-
// clock budget regardless of drip rate.
constexpr int    kRequestDeadlineMs = 10000;   // 10 s — generous for localhost
constexpr int    kCloseDrainMs    = 200;       // the graceful close's bound

// ─── Path safety ─────────────────────────────────────────────────────────
// Canonicalise the caller-supplied path and require it to resolve in an
// allowed folder (the rule is at the end of the function). The server is
// localhost-only and token-gated, but a compromised agent (or a browser
// hijacked via DNS-rebinding) could otherwise hand `/etc/passwd` or
// `~/.ssh/id_rsa` to /disk, or have /snapshot/save overwrite arbitrary
// files. `weakly_canonical` is the right tool: it resolves symlinks and
// `..` for the existing prefix, and treats the rest lexically — so it
// works for both load paths (file must exist) and save paths (file
// doesn't exist yet). Caller decides which mode it needs via the
// `mustExist` flag.
/// True when `s` carries a byte that must never reach a filesystem call.
///
/// A NUL is the one that matters. Every path check in this file runs on a
/// `std::string` (which happily holds a NUL) while the OS call underneath
/// runs on `c_str()` (which stops at one), so the two see DIFFERENT paths:
/// `"roms/apple2e.rom\0.pom2snap"` passes an "ends with .pom2snap" test and
/// then opens `roms/apple2e.rom`. Every other control byte is refused with
/// it — nothing legitimate names a file with a newline or an escape, and a
/// path spliced into a log line or a JSON reply is one less thing to think
/// about.
bool pathHasControlBytes(const std::string& s)
{
    for (unsigned char c : s)
        if (c < 0x20 || c == 0x7F) return true;
    return false;
}

std::optional<std::string> safeCwdRelativePath(const std::string& in,
                                               bool mustExist)
{
    namespace fs = std::filesystem;
    if (in.empty()) return std::nullopt;
    // Before its SHAPE is read: pathHasControlBytes; non-UTF-8 (would name another file on Windows).
    if (pathHasControlBytes(in) || !wellFormedUtf8(in)) return std::nullopt;
    // ...and a path on another machine before any file call: a UNC share, a
    // "\\?\" or "//host" spelling, the automounter's /net (SessionMedia.h).
    // weakly_canonical below would already PROBE it, and on Windows that
    // probe is an SMB connection carrying the user's NTLM credentials. Only
    // the SPELLING is refused: a relative path still resolves against a
    // working directory that happens to sit on a share.
    if (hostPathShapeHere(in) == HostPathShape::Network) return std::nullopt;
    std::error_code ec;
    // ...and a RELATIVE spelling that climbs to one ("../../../net/host/x"
    // reads as Relative), or links that do ("/var/run/../net/h"): from the
    // kernel's working directory, then walked without a mount (SessionMedia.h).
    const fs::path here = fs::current_path(ec);
    if (ec || reachesNetworkFrom(in, here) ||
        physicallyReachesAutomount(pom2::utf8(here / pom2::fsPath(in)), here)) return std::nullopt;
    const fs::path cwd = fs::weakly_canonical(here, ec);
    if (ec) return std::nullopt;
    // `weakly_canonical` only resolves the existing prefix of its argument;
    // a relative path to a non-existent file (e.g. for /snapshot/save)
    // would otherwise stay relative and fail the absolute-cwd prefix check
    // even when the file lives right inside cwd. fs::absolute promotes
    // relative inputs to <cwd>/<in> first so weakly_canonical then has a
    // stable root to lexically normalise against.
    const fs::path full = fs::weakly_canonical(fs::absolute(pom2::fsPath(in), ec), ec);
    if (ec) return std::nullopt;
    // Reject a symlink as the resolved target. weakly_canonical can return a
    // final-component symlink LEXICALLY (so the path looks inside cwd) while
    // the caller's ofstream/open() then FOLLOWS it out of the jail. The load
    // path's is_regular_file dereferences, but the save path (mustExist=false)
    // would otherwise overwrite an arbitrary file via a planted symlink.
    if (fs::is_symlink(fs::symlink_status(full, ec))) return std::nullopt;
    if (mustExist && !fs::is_regular_file(full, ec)) return std::nullopt;
    // Component-wise prefix check on canonical paths. We can't use a
    // string-level `starts_with` because `/foo/barbaz` would falsely
    // match `/foo/bar`. fs::path iteration handles separator quirks.
    auto under = [](const fs::path& root, const fs::path& p) {
        if (root.empty()) return false;
        auto r = root.begin(), q = p.begin();
        for (; r != root.end(); ++r, ++q)
            if (q == p.end() || *r != *q) return false;
        return true;
    };
    // A mapped drive letter keeps its spelling, not its UNC form (SessionMedia.h).
    const auto approved = [&] { return approvedHostPathSpelling(in, full); };
    // The launch directory is a jail only when it is not above the user's
    // files: a Finder launch runs from `/`, an AppImage desktop launch from
    // $HOME, and nothing chdirs — so "under cwd" let /disk and
    // /snapshot/save reach ~/.ssh and any file the user can write. The
    // per-user data directory always counts; the install tree (bundled
    // disks) only for reading.
    // The WIDE environment on Windows (Utf8Path.h): a narrow getenv spells
    // C:\Users\Jérôme in the ANSI code page, and the fence would compare
    // that against a canonical path it can never equal.
#ifdef _WIN32
    const fs::path homeEnv = pom2::envPath("USERPROFILE");
#else
    const fs::path homeEnv = pom2::envPath("HOME");
#endif
    const fs::path home = !homeEnv.empty() ? fs::weakly_canonical(homeEnv, ec) : fs::path();
    if (!(home.empty() ? cwd == cwd.root_path() : under(cwd, home)) && under(cwd, full))
        return approved();
    if (under(fs::weakly_canonical(pom2::userDataDir(), ec), full)) return approved();
    if (mustExist) {
        // The install tree, for reading — its ASSET folders, not the whole
        // parent of the binary: on an FHS install that parent is /usr, on
        // Windows C:\Program Files, and a /disk image mounted from there is
        // writable (bug hunt 2026-10-27). The bundle's own folder, the macOS
        // Contents/Resources, the FHS share/POM2 and a source tree's disk
        // folders remain.
        const fs::path exe = fs::weakly_canonical(pom2::executableDir(), ec);
        if (under(exe, full)) return approved();
        for (const char* sub : { "Resources", "share/POM2", "bundled_disks",
                                 "disks_5.4", "disks_3.5", "hdv" })
            if (under(exe.parent_path() / pom2::fsPath(sub), full)) return approved();
    }
    return std::nullopt;
}

void applyRecvTimeout(pom2::socket_t fd, int timeoutMs)
{
#ifdef _WIN32
    // Winsock's SO_RCVTIMEO takes a DWORD of milliseconds, NOT a timeval —
    // passing a timeval there is accepted and then read as garbage, which
    // is how a 2-second timeout silently becomes minutes.
    const DWORD ms = static_cast<DWORD>(timeoutMs);
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO,
                 reinterpret_cast<const char*>(&ms), sizeof(ms));
#else
    struct timeval tv{};
    tv.tv_sec  = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
}

void applySendTimeout(pom2::socket_t fd, int timeoutMs)
{
#ifdef _WIN32
    const DWORD ms = static_cast<DWORD>(timeoutMs);
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO,
                 reinterpret_cast<const char*>(&ms), sizeof(ms));
#else
    struct timeval tv{};
    tv.tv_sec  = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
}

// How long a whole response (head AND body) may take to leave.
constexpr std::chrono::seconds kSendDeadline{10};

bool sendAll(pom2::socket_t fd, const char* buf, size_t n,
             std::chrono::steady_clock::time_point deadline)
{
    // One deadline for the whole response, as readRequest has for the
    // request: SO_SNDTIMEO bounds each send() alone, so a client draining a
    // few bytes every 3 s held the single worker for as long as it liked.
    // The caller computes it ONCE for the head and the body, and each send's
    // own timeout is cut to what is left — until 2026-12-08 the deadline was
    // per call (two per response) and only tested between sends, so a send
    // could overrun it by a full SO_SNDTIMEO (the defect recvBounded fixed
    // on the read side).
    while (n > 0) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0) return false;
        applySendTimeout(fd, static_cast<int>(
            std::min<long long>(left, kRecvTimeoutMs)));
        const pom2::iolen_t s = pom2::sendNoSignal(fd, buf, n);
        if (s <= 0) {
            if (s < 0 && pom2::errInterrupted(pom2::lastSocketError())) continue;
            return false;
        }
        buf += s;
        n   -= static_cast<size_t>(s);
    }
    return true;
}

std::string cpuModeName(M6502::CpuMode m)
{
    return m == M6502::CpuMode::CMOS ? "65c02" : "nmos";
}

std::string runModeName(EmulationController::Mode m)
{
    switch (m) {
        case EmulationController::Mode::Stopped: return "stopped";
        case EmulationController::Mode::Running: return "running";
        case EmulationController::Mode::Step:    return "step";
    }
    return "?";
}
#endif // POM2_HAS_SOCKETS

} // namespace

#if POM2_HAS_SOCKETS
std::optional<std::string> AiControlServer::fencedPath(const std::string& in, bool mustExist)
{
    return safeCwdRelativePath(in, mustExist);
}
#endif

// ─── Request helpers ──────────────────────────────────────────────────────

std::string AiControlServer::Request::headerValue(const std::string& name) const
{
    const std::string want = toLowerAscii(name);
    for (const auto& kv : headers) {
        if (toLowerAscii(kv.first) == want) return kv.second;
    }
    return {};
}

// ─── Auth-failure backoff ─────────────────────────────────────────────────

bool AiControlServer::authBackoffArmed()
{
    std::lock_guard<std::mutex> lk(authMtx_);
    if (authFailures_ < kAuthFailureLimit) return false;
    const auto now = std::chrono::steady_clock::now();
    const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(
        now - authWindowStart_).count();
    if (age >= kAuthWindowMs) {          // window expired — one free window
        authFailures_ = 0;
        return false;
    }
    return true;
}

void AiControlServer::noteAuthFailure()
{
    std::lock_guard<std::mutex> lk(authMtx_);
    const auto now = std::chrono::steady_clock::now();
    const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(
        now - authWindowStart_).count();
    if (authFailures_ == 0 || age >= kAuthWindowMs) {
        authWindowStart_ = now;
        authFailures_    = 0;
    }
    ++authFailures_;
}

void AiControlServer::noteAuthSuccess()
{
    // A success does NOT clear a live window: the count is shared by every
    // peer, so the real agent's next good poll used to wipe a guesser's four
    // failures and the brake never armed (~40 guesses/s instead of ~1/s).
    // The window still expires on its own (`authBackoffArmed`, noteAuthFailure).
    std::lock_guard<std::mutex> lk(authMtx_);
    const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - authWindowStart_).count();
    if (age >= kAuthWindowMs) authFailures_ = 0;
}

std::string AiControlServer::generateToken()
{
    // Base32-ish alphabet: no 0/O/1/l, so a token read off a screen and typed
    // into a shell survives the trip. 32 chars × 5 bits ≈ 160 bits.
    static const char kAlphabet[] = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";
    constexpr std::size_t kLen = 32;
    std::string out;
    out.reserve(kLen);
    std::random_device rd;               // platform CSPRNG (arc4random / RtlGenRandom)
    for (std::size_t i = 0; i < kLen; ++i)
        out.push_back(kAlphabet[rd() % (sizeof(kAlphabet) - 1)]);
    return out;
}

void AiControlServer::setAuthToken(const std::string& token)
{
    // The same trim the header gets in readRequest (SP / HTAB), plus the line
    // breaks and form feeds a token pasted into a config file can carry.
    const std::string trimmed = normalizeToken(token);
    const bool hadSpace = trimmed.size() != token.size();
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        changed = authToken_ != trimmed || authTokenHadSpace_ != hadSpace;
        authToken_ = trimmed;
        authTokenHadSpace_ = hadSpace;
    }
    // Said once per change of the RAW input ("   " after "" leaves the token
    // empty both times), never the secret itself (the panel calls this on
    // every keystroke).
    if (changed && hadSpace) {
        if (trimmed.empty())
            pom2::log().warn("AICtrl",
                "the configured token is only whitespace: it counts as NO token, and the "
                "server accepts token-less requests (loopback, native clients only)");
        else
            pom2::log().warn("AICtrl",
                "the configured token had leading/trailing whitespace; it was trimmed "
                "(an HTTP header value cannot carry it)");
    }
    // Changing the secret invalidates every guess made against the old
    // one, so the penalty box is cleared with it — otherwise an operator
    // who fixes a typo in the panel is locked out of their own emulator
    // for the rest of the window.
    std::lock_guard<std::mutex> lk(authMtx_);
    authFailures_ = 0;
}

// ─── Lifecycle ────────────────────────────────────────────────────────────

AiControlServer::~AiControlServer()
{
    stop();
}

void AiControlServer::attach(EmulationController* ctrl,
                             Apple2Display*       display,
                             DiskIICard*          disk6,
                             ProDOSHardDiskCard*  hdv5)
{
    // attach() runs again on every slot rebuild and session-load rebuild
    // while the worker reads these two unlocked: a re-attach with the same
    // objects must WRITE nothing (a store racing a read is a data race even
    // when the value is unchanged).
    if (ctrl_ != ctrl)       ctrl_    = ctrl;
    if (display_ != display) display_ = display;
    // Release stores: the card objects were fully constructed before this
    // call, and the server thread's acquire load must not be allowed to see
    // the pointer ahead of the object it points at. Plain assignment made
    // this a data race with the worker even when the caller honoured the
    // stateMutex contract above — the worker reads `disk6_` outside the lock
    // in the null-check that precedes it.
    disk6_.store(disk6, std::memory_order_release);
    hdv5_ .store(hdv5,  std::memory_order_release);
}

void AiControlServer::detach()
{
    // Pointer-only clear under caller-held stateMutex. Concurrent
    // handlers either (a) blocked waiting on the lock and will see the
    // nulls when they unblock and re-check, or (b) already past their
    // null-check and inside the lock — in which case the caller is
    // blocked behind them and applyProfile's actual card teardown
    // hasn't happened yet, so the still-alive cards are safe to use.
    // ctrl_ and display_ live across profile switches (members of
    // MainWindow / EmulationController, not re-created) — only the
    // slot cards get torn down and rebuilt, so only their pointers
    // need clearing.
    disk6_.store(nullptr, std::memory_order_release);
    hdv5_ .store(nullptr, std::memory_order_release);
}

bool AiControlServer::start(uint16_t port)
{
#if !POM2_HAS_SOCKETS
    (void)port;
    pom2::log().info("AICtrl", "HTTP control listener disabled in WASM build");
    return false;
#else
    // One lock for the whole start/stop family: two threads racing here used
    // to be able to join `worker_` twice (std::terminate) or close a listener
    // fd the other had just published. `stopLocked()` is the body of stop()
    // minus the lock, so the re-entry below is not a recursive acquisition.
    std::lock_guard<std::mutex> life(lifecycleMtx_);
    stopLocked();
    if (!ctrl_) {
        pom2::log().warn("AICtrl", "start() called before attach() — refusing");
        return false;
    }
    pom2::ensureSocketStack();     // Winsock needs WSAStartup; no-op elsewhere
    const pom2::socket_t fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (!pom2::isValidSocket(fd)) {
        pom2::log().warn("AICtrl", "socket() failed: " + pom2::lastSocketErrorText());
        return false;
    }
    // NOT a bare SO_REUSEADDR: on Winsock that option would let any local
    // process bind 127.0.0.1:<port> while this listener is up and take the
    // agent's requests — token and all. SocketCompat.h, trap 6.
    pom2::setListenerBindPolicy(fd);
    sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port        = htons(port);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        pom2::log().warn("AICtrl",
            "bind 127.0.0.1:" + std::to_string(port) + " failed: " +
            pom2::lastSocketErrorText());
        pom2::closeHostSocketValue(fd);
        return false;
    }
    if (::listen(fd, 4) != 0) {
        pom2::log().warn("AICtrl", "listen() failed: " + pom2::lastSocketErrorText());
        pom2::closeHostSocketValue(fd);
        return false;
    }
    // [::1] on the SAME port (the one the kernel picked, for port 0), so a
    // client dialling `localhost` over IPv6 reaches this server and no
    // other. Best effort: v4-only when the host has no IPv6 loopback.
    uint16_t boundPort = port;
    if (port == 0) {
        sockaddr_in got{};
        pom2::socklen_c len = sizeof(got);
        if (::getsockname(fd, reinterpret_cast<sockaddr*>(&got), &len) == 0)
            boundPort = ntohs(got.sin_port);
    }
    const pom2::socket_t fd6 = aictl::openLoopbackV6Listener(boundPort);
    listenFd_.store(fd, std::memory_order_release);
    listenFd6_.store(fd6, std::memory_order_release);
    port_           = port;
    lastListenPort().store(boundPort, std::memory_order_relaxed);
    stopRequested_  = false;
    running_        = true;
    // Outer barrier. The per-request handlers inside runWorker() already
    // catch (a bad request must not kill the server); this covers the loop
    // scaffolding around them, so no path out of this thread reaches
    // std::terminate().
    if (!pom2::startGuardedThread(worker_, "AI", [this] {
            struct End { std::atomic<bool>& on; ~End() { on = false; } } end{running_}; runWorker(); })) { stopLocked(); return false; }
    pom2::log().info("AICtrl",
        "listening on 127.0.0.1:" + std::to_string(boundPort) +
        (pom2::isValidSocket(fd6) ? " and [::1]:" + std::to_string(boundPort) : std::string()) +
        " — POST/GET to drive the emulator from an AI agent");
    return true;
#endif
}

void AiControlServer::stop()
{
    std::lock_guard<std::mutex> life(lifecycleMtx_);
    stopLocked();
}

void AiControlServer::stopLocked()
{
#if !POM2_HAS_SOCKETS
    running_ = false;
    return;
#else
    if (!running_ && !worker_.joinable()) return;
    stopRequested_ = true;
    // shutdown() wakes the worker out of accept() without invalidating
    // the fd. close() must happen AFTER join() — closing first lets the
    // kernel recycle the descriptor while the worker still holds it in
    // an in-flight accept(), creating a use-after-close window. Mirrors
    // SuperSerialCard::stopListening() exactly.
    pom2::shutdownBoth(listenFd_.load(std::memory_order_acquire));
    {
        // [::1] under the mutex the worker drops a failed one with
        // (aictl::dropSecondaryListener): never a descriptor it just closed.
        std::lock_guard<std::mutex> lk(clientFdMtx_);
        pom2::shutdownBoth(listenFd6_.load(std::memory_order_acquire));
        pom2::shutdownBoth(clientFd_);
    }
    if (worker_.joinable()) worker_.join();
    pom2::closeHostSocketValue(
        listenFd_.exchange(pom2::kInvalidSocket, std::memory_order_acq_rel));
    pom2::closeHostSocketValue(
        listenFd6_.exchange(pom2::kInvalidSocket, std::memory_order_acq_rel));
    running_ = false;
#endif
}

#if POM2_HAS_SOCKETS
void AiControlServer::runWorker()
{
    while (!stopRequested_) {
        // poll-then-accept via SocketUtil (the macOS shutdown-vs-accept
        // deadlock rationale lives there; it was first reproduced here as
        // the ai_control_server_smoke ctest timeout — every assertion
        // passed, then the binary died in stop()'s worker_.join()).
        // Both listeners (127.0.0.1 and, when the host has it, [::1]): one
        // worker, one client at a time, the same Host fence and token check
        // whichever family the client came in on.
        std::string peer;
        pom2::socket_t fd = pom2::kInvalidSocket;
        bool v6Failed = false;
        const auto pa = aictl::pollAcceptEither(
            listenFd_.load(std::memory_order_acquire),
            listenFd6_.load(std::memory_order_acquire), 200, fd, peer, v6Failed);
        if (v6Failed) aictl::dropSecondaryListener(listenFd6_, clientFdMtx_, stopRequested_);
        if (pa == pom2::PollAccept::Retry)    continue;
        if (pa == pom2::PollAccept::Shutdown) break;
        {
            std::lock_guard<std::mutex> lk(clientFdMtx_);
            if (stopRequested_) {
                pom2::closeHostSocketValue(fd);
                break;
            }
            clientFd_ = fd;
        }
        pom2::disableSigpipe(fd);
        pom2::setSockOptInt(fd, IPPROTO_TCP, TCP_NODELAY, 1);
        applySendTimeout(fd, kRecvTimeoutMs);
        {
            std::lock_guard<std::mutex> lk(mtx_);
            lastClient_ = std::move(peer);
        }
        // A handler must never escape an exception out of the worker thread —
        // that calls std::terminate() and kills the whole emulator. Catch all,
        // log, and keep serving (the fd is still closed below).
        try {
            handleClient(fd);
        } catch (const std::exception& e) {
            pom2::log().warn("AICtrl", std::string("handler exception: ") + e.what());
        } catch (...) {
            pom2::log().warn("AICtrl", "handler exception (unknown)");
        }
        // Graceful close (SocketUtil.h), while stop() can still cut it short.
        pom2::finishSendingAndDrain(fd, kCloseDrainMs);
        {
            std::lock_guard<std::mutex> lk(clientFdMtx_);
            if (clientFd_ == fd) clientFd_ = pom2::kInvalidSocket;
        }
        pom2::closeHostSocketValue(fd);
        ++requestsServed_;
    }
}

// ─── Request parsing ──────────────────────────────────────────────────────

bool AiControlServer::readRequest(socket_t fd, Request& req)
{
    applyRecvTimeout(fd, kRecvTimeoutMs);

    // Wall-clock deadline for the whole request — see kRequestDeadlineMs
    // comment. Independent of the per-recv timeout because a slow-drip
    // attacker keeps every individual recv inside that budget.
    const auto deadline = std::chrono::steady_clock::now() +
        std::chrono::milliseconds(kRequestDeadlineMs);
    auto pastDeadline = [&]() {
        return std::chrono::steady_clock::now() >= deadline;
    };
    // Each recv waits at most what is left of the deadline: checked only
    // BETWEEN recvs, a stalled client held the single server thread for the
    // deadline plus one more full per-recv timeout (~14 s, not 10).
    auto recvBounded = [&](char* buf, size_t n) -> iolen_t {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0) return 0;
        applyRecvTimeout(fd, static_cast<int>(std::min<long long>(left, kRecvTimeoutMs)));
        // A signal (SIGCHLD from a helper process) is not the client giving
        // up: retry inside the same deadline instead of answering 400.
        for (;;) {
            const iolen_t got = recvSocket(fd, buf, n);
            if (got >= 0 || !errInterrupted(lastSocketError()) || pastDeadline()) return got;
        }
    };

    std::string buffer;
    buffer.reserve(2048);
    size_t headerEnd = std::string::npos;
    char chunk[2048];
    while (headerEnd == std::string::npos) {
        if (buffer.size() > kMaxHeaderBytes) {
            req.framingError = "request header section over 64 KiB"; return false;
        }
        if (pastDeadline()) return false;
        const iolen_t got = recvBounded(chunk, sizeof(chunk));
        if (got <= 0) return false;
        buffer.append(chunk, chunk + got);
        headerEnd = buffer.find("\r\n\r\n");
    }

    // Request line: "METHOD path?query HTTP/x.y"
    const size_t lineEnd = buffer.find("\r\n");
    if (lineEnd == std::string::npos || lineEnd == 0) return false;
    std::istringstream iss(buffer.substr(0, lineEnd));
    std::string url;
    iss >> req.method >> url;
    if (req.method.empty() || url.empty()) return false;
    const size_t q = url.find('?');
    if (q == std::string::npos) {
        req.path  = url;
        req.query.clear();
    } else {
        req.path  = url.substr(0, q);
        req.query = url.substr(q + 1);
    }

    // Header lines until the blank line.
    size_t pos = lineEnd + 2;
    while (pos < headerEnd) {
        const size_t eol = buffer.find("\r\n", pos);
        if (eol == std::string::npos || eol > headerEnd) break;
        const std::string line = buffer.substr(pos, eol - pos);
        pos = eol + 2;
        if (line.empty()) continue;
        // [B] RFC 9112 § 5.2 — a server MUST reject obs-fold with a 400 or unfold it.
        if (line.front() == ' ' || line.front() == '\t') {
            req.framingError = "obsolete line folding is not accepted"; return false;
        }
        const size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string name  = line.substr(0, colon);
        // [B] RFC 9112 § 5.1 (was RFC 7230 § 3.2.4) — whitespace between a field
        // name and its colon is a 400. Accepted, `Transfer-Encoding : chunked`
        // slipped past the chunked refusal and a soft reset ran as a HARD one.
        if (name.empty() || name.back() == ' ' || name.back() == '\t') return false;
        std::string value = line.substr(colon + 1);
        size_t v = 0;
        while (v < value.size() && (value[v] == ' ' || value[v] == '\t')) ++v;
        value.erase(0, v);
        // [B] RFC 9112 § 5 (was RFC 7230 § 3.2) — OWS on both sides of a field
        // value. Stripping only the leading half made `X-POM2-Token: SECRET ` a
        // 401 that fed the brake and locked every other client out too.
        while (!value.empty() && (value.back() == ' ' || value.back() == '\t'))
            value.pop_back();
        req.headers.emplace_back(std::move(name), std::move(value));
    }

    // Body bounded by Content-Length. Whatever already landed in `buffer`
    // past the header terminator counts toward the body, plus extra recv()s
    // until we have the full length.
    const size_t bodyStart = headerEnd + 4;
    // Transfer-Encoding, two Content-Length or two Host: refused (the rules
    // and their RFC sections are with the helper, AiControlServer_Listener.h).
    if (!aictl::framingHeadersOk(req.headers, req.framingError, req.framingStatus))
        return false;
    const std::string clStr = req.headerValue("Content-Length");
    if (!clStr.empty()) {
        long cl = 0;
        req.framingError = "invalid Content-Length";
        if (clStr.size() > 9 ||
            clStr.find_first_not_of("0123456789") != std::string::npos)
            return false;                    // "5abc" used to read as 5
        try { cl = std::stol(clStr); } catch (...) { return false; }
        if (cl < 0 || static_cast<size_t>(cl) > kMaxBodyBytes) {
            req.framingError = "Content-Length over the 1 MiB limit"; return false;
        }
        req.framingError.clear();
        req.body.reserve(static_cast<size_t>(cl));
        if (bodyStart < buffer.size()) {
            req.body.append(buffer, bodyStart, std::string::npos);
        }
        while (req.body.size() < static_cast<size_t>(cl)) {
            if (pastDeadline()) return false;
            const iolen_t got = recvBounded(chunk, sizeof(chunk));
            if (got <= 0) return false;
            req.body.append(chunk, chunk + got);
        }
        if (req.body.size() > static_cast<size_t>(cl)) {
            req.body.resize(static_cast<size_t>(cl));
        }
    } else if (req.method == "POST" || req.method == "PUT" || req.method == "PATCH") {
        // A body with no Content-Length: read as empty, it changed the
        // request — `POST /reset {"kind":"soft"}` became the default HARD
        // reset and answered 200. Refused when the bytes are here, or come
        // in a second write within the window (setLateBodyWait; a stray CRLF
        // is tolerated). Not when the bytes begin a request line: a PIPELINED
        // second request (unread: one per connection) — the first gets its answer.
        size_t extra = buffer.find_first_not_of("\r\n", bodyStart);
        if (extra == std::string::npos) {
            aictl::appendLateBytes(fd, buffer, beginLateBodyWait());
            extra = buffer.find_first_not_of("\r\n", bodyStart);
        }
        if (extra != std::string::npos && !aictl::beginsRequestLine(buffer, extra)) {
            req.framingError = "a request body needs a Content-Length header";
            req.framingStatus = 411; return false;   // [B] RFC 9112 § 6.3, last para.
        }
    }
    return true;
}

// ─── Response helpers ─────────────────────────────────────────────────────

void AiControlServer::sendResponse(socket_t fd,
                                   int status,
                                   const std::string& contentType,
                                   const std::string& body,
                                   const char* allow)
{
    if (fd == kInvalidSocket) {
        toolBody_ = body;
        toolStatus_ = status;
        return;
    }
    const char* reason = "OK";
    switch (status) {
        case 200: reason = "OK"; break;
        case 202: reason = "Accepted"; break;
        case 201: reason = "Created"; break;
        case 204: reason = "No Content"; break;
        case 400: reason = "Bad Request"; break;
        case 401: reason = "Unauthorized"; break;
        case 404: reason = "Not Found"; break;
        case 403: reason = "Forbidden"; break;
        case 405: reason = "Method Not Allowed"; break;
        case 409: reason = "Conflict"; break;
        case 411: reason = "Length Required"; break;
        case 429: reason = "Too Many Requests"; break;
        case 500: reason = "Internal Server Error"; break;
        case 503: reason = "Service Unavailable"; break;
        default:  reason = "Status"; break;
    }
    char head[512];
    const int n = std::snprintf(head, sizeof(head),
        "HTTP/1.1 %d %s\r\n"
        "Server: POM2-AICtrl\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n%s%s%s"
        "Connection: close\r\n"
        // Deliberately NO Access-Control-* header. A native client (curl, an
        // MCP bridge, a CI step) needs none; the wildcard that used to sit
        // here let ANY web page read every response, which is what turned a
        // token guess into a cross-origin oracle. If a browser-hosted agent
        // ever needs this back it must come as a CONFIGURED origin, echoed
        // exactly, never `*`.
        "\r\n",
        status, reason, contentType.c_str(), body.size(), allow ? "Allow: " : "",
        allow ? allow : "", allow ? ", OPTIONS\r\n" : "");
    if (n <= 0 || n >= static_cast<int>(sizeof(head))) return;
    const auto deadline = std::chrono::steady_clock::now() + kSendDeadline;
    if (!sendAll(fd, head, static_cast<size_t>(n), deadline)) return;
    if (!body.empty()) sendAll(fd, body.data(), body.size(), deadline);
}

void AiControlServer::sendJsonError(socket_t fd, int status, const std::string& message,
                                    const char* allow)
{
    const std::string b = "{\"ok\":false,\"error\":\"" + jsonEscape(message) + "\"}";
    sendResponse(fd, status, "application/json", b, allow);
}

void AiControlServer::sendJsonOk(socket_t fd, const std::string& body)
{
    // `body` is expected to be either an empty JSON object `{}` or a body
    // starting with `{` and ending with `}`. We inject `"ok":true` after
    // the opening brace so every successful response shares the same shape.
    if (body.size() < 2 || body.front() != '{' || body.back() != '}') {
        sendResponse(fd, 200, "application/json",
                     "{\"ok\":true,\"data\":" + body + "}");
        return;
    }
    if (body.size() == 2) {
        sendResponse(fd, 200, "application/json", "{\"ok\":true}");
        return;
    }
    std::string merged = "{\"ok\":true,";
    merged.append(body.begin() + 1, body.end());
    sendResponse(fd, 200, "application/json", merged);
}

namespace {

/// Strip the ":port" from a Host header value, leaving the host part.
/// IPv6 literals are bracketed, so the last colon only counts outside them.
std::string hostPartOf(const std::string& host)
{
    if (!host.empty() && host.front() == '[') {
        const std::size_t close = host.find(']');
        return (close == std::string::npos) ? host : host.substr(1, close - 1);
    }
    const std::size_t colon = host.rfind(':');
    return (colon == std::string::npos) ? host : host.substr(0, colon);
}

}  // namespace

bool AiControlServer::hostHeaderIsLoopback(const Request& req)
{
    const std::string host = toLowerAscii(hostPartOf(req.headerValue("Host")));
    // No Host at all: HTTP/1.0 native clients omit it, and a browser never
    // does — so an empty one cannot be a rebound page.
    if (host.empty()) return true;
    // A literal loopback address only. A NAME is refused even if it currently
    // resolves to 127.0.0.1: resolving it again is precisely the attack.
    // `localhost` is the ONE exception, and the name users type (refusing it
    // made `curl http://localhost:PORT/status` a 401).
    // [B] RFC 6761 § 6.3 items 3-4, 7 — localhost names stay on loopback. NOT
    // "localhost." (2026-12-22): Safari sends no Sec-Fetch-* there (see
    // requestFromBrowser), and a client sends the dot only when its URL has
    // one ([B] RFC 9110 § 7.2: Host is "from the target URI"; curl 8.7.1 too).
    return host == "127.0.0.1" || host == "::1" || host == "0:0:0:0:0:0:0:1" ||
           host == "localhost";
}

// A browser made this request. `Origin` alone is not the test: per Fetch a
// cross-site no-cors GET or HEAD — `<img src=http://127.0.0.1:6503/...>` on
// any open page — carries no Origin and a real loopback Host (bug hunt
// 2026-10-23), so the Fetch metadata headers are tested too.
// [B] W3C Fetch Metadata § 3 step 1 — Sec-Fetch-* are sent only to a
// potentially trustworthy URL ([B] Secure Contexts § 3.1: 127/8, ::1, and
// "localhost"/"localhost." only where the browser pins them to loopback).
// [D] WebKit main @532917d5 SecurityOrigin.cpp:635-638 does not trust
// "localhost." — Safari sends no Sec-Fetch-* there. So these headers prove a
// browser when present; their absence proves nothing, and the brake must not
// count a request that presents no token.
bool AiControlServer::requestFromBrowser(const Request& req)
{
    return !req.headerValue("Origin").empty() ||
           !req.headerValue("Sec-Fetch-Site").empty() ||
           !req.headerValue("Sec-Fetch-Mode").empty();
}

bool AiControlServer::checkAuth(const Request& req) const
{
    std::string configured;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        configured = authToken_;
    }
    // Token-less localhost access for native clients, never for a browser
    // page: a browser-marked request is refused with or without a token.
    //
    // The Origin test alone is NOT enough, and only for reads. Per Fetch, a
    // browser attaches Origin when the response tainting is `cors` or the
    // method is anything other than GET/HEAD — so a SAME-ORIGIN GET carries no
    // Origin at all. That is exactly the request a DNS-rebound page issues:
    // the victim loads attacker.example, its name is re-pointed at 127.0.0.1,
    // and the page then reads /mem, /screen.ppm and /status same-origin with
    // no Origin header to give it away. POSTs were always safe (Origin is
    // unconditional for non-GET); reads were not.
    //
    // Host is the discriminator: a rebound page sends the attacker's hostname,
    // a native client sends the loopback address it dialled (or nothing at
    // all, on HTTP/1.0).
    // The Host test is UNCONDITIONAL — it used to apply only to the
    // token-less branch, so configuring a token actively WEAKENED the
    // rebinding defence: a page that guessed the secret got everything.
    // A token is a secret, not an origin proof; both gates stand together.
    if (!hostHeaderIsLoopback(req)) return false;
    // A browser-marked request never authenticates, token or not: it is not
    // counted toward the 429 brake (so a web page cannot lock the agent out),
    // so it must not be able to SUCCEED either — a native caller adding
    // `Sec-Fetch-Site: none` to its guesses used to get an unbraked 401/200
    // oracle against a short, user-typed token (bug hunt 2026-10-27).
    if (requestFromBrowser(req)) return false;
    if (configured.empty()) return true;
    // Constant-time: `operator==` bails on the first differing byte, which
    // over a few thousand requests leaks the prefix. The length is compared
    // first (it is not a secret — the token's ENTROPY is) and the byte loop
    // then runs over the whole configured token either way.
    const std::string presented = req.headerValue("X-POM2-Token");
    if (presented.size() != configured.size()) return false;
    unsigned diff = 0;
    for (std::size_t i = 0; i < configured.size(); ++i)
        diff |= static_cast<unsigned char>(presented[i]) ^
                static_cast<unsigned char>(configured[i]);
    return diff == 0;
}


// ─── Dispatch ─────────────────────────────────────────────────────────────

void AiControlServer::handleClient(socket_t fd)
{
    Request req;
    if (!readRequest(fd, req)) {
        sendJsonError(fd, req.framingStatus,
                      req.framingError.empty() ? "malformed request" : req.framingError);
        return;
    }
    // OPTIONS still answers — a client probing the method set gets a clean
    // 204 — but it no longer advertises CORS. The old preflight said "any
    // origin may send X-POM2-Token", which is exactly the permission a page
    // needs to grind the secret; a native client never sends OPTIONS at all.
    if (req.method == "OPTIONS") {
        char head[256];
        const int n = std::snprintf(head, sizeof(head),
            "HTTP/1.1 204 No Content\r\n"
            "Allow: GET, POST, OPTIONS\r\n"
            "Content-Length: 0\r\n"
            "Connection: close\r\n\r\n");
        if (n > 0) sendAll(fd, head, static_cast<size_t>(n),
                           std::chrono::steady_clock::now() + kSendDeadline);
        return;
    }
    // Only the methods the endpoints implement: HEAD used to get a full
    // body (RFC 9110 forbids one) and `DELETE /screen.ppm` a 200.
    if (req.method != "GET" && req.method != "POST") {
        static const char kHead[] =
            "HTTP/1.1 405 Method Not Allowed\r\n"
            "Allow: GET, POST, OPTIONS\r\n"
            "Content-Length: 0\r\n"
            "Connection: close\r\n\r\n";
        sendAll(fd, kHead, sizeof(kHead) - 1,
                std::chrono::steady_clock::now() + kSendDeadline);
        return;
    }
    // The brake goes BEFORE the compare so a caller in the penalty box
    // cannot even learn whether its guess was right.
    if (authBackoffArmed()) {
        sendResponse(fd, 429, "application/json",
                     "{\"ok\":false,\"error\":\"too many failed "
                     "authentications — retry in a few seconds\"}");
        return;
    }
    if (!checkAuth(req)) {
        // Only a token GUESS from a native client counts toward the brake: a
        // refusal that carried X-POM2-Token, on a loopback Host, unmarked by a
        // browser. A page cannot send that header without the CORS preflight
        // this server never grants. Counting the rest let any open web page
        // keep the agent at 429 (bug hunt 2026-09-17) — Safari's
        // `<img src="http://localhost.:6503/status">` carries no Origin and no
        // Sec-Fetch-* (requestFromBrowser), so it must not count either.
        if (hostHeaderIsLoopback(req) && !requestFromBrowser(req) &&
            !req.headerValue("X-POM2-Token").empty())
            noteAuthFailure();
        sendJsonError(fd, 401, "missing or invalid X-POM2-Token");
        return;
    }
    noteAuthSuccess();
    if (req.path == "/mcp") return handleMcp(fd,req);
    dispatch(fd,req);
}

#include "AiControlServer_Mcp.inc"

void AiControlServer::dispatch(socket_t fd, const Request& req)
{
    if (req.path.compare(0,7,"/debug/") == 0) return handleDebug(fd,req);
    if (req.path == "/disk/sync") {
        if (req.method != "POST") { sendJsonError(fd, 405, "POST only", "POST"); return; }
        // Block images, then floppies (5.25" and 3.5"): both wait outside
        // the machine lock, and a failure in one does not skip the other.
        std::string blockError, floppyError;
        const bool blocks  = ctrl_->syncBlockMedia(blockError);
        const bool floppies = ctrl_->syncFloppyMedia(floppyError);
        if (!blocks || !floppies) {
            std::string error = blockError;
            if (!error.empty() && !floppyError.empty()) error += "; ";
            error += floppyError;
            sendJsonError(fd, 500, error);
            return;
        }
        sendJsonOk(fd, "{\"scope\":\"media_images\"}");
        return;
    }
    if (req.path == "/status")               return handleStatus(fd, req);
    if (req.path == "/reset")                return handleReset(fd, req);
    if (req.path == "/cpu") {
        return req.method == "GET" ? handleCpuGet(fd, req)
                                   : handleCpuSet(fd, req);
    }
    if (req.path == "/mem") {
        return req.method == "GET" ? handleMemGet(fd, req)
                                   : handleMemSet(fd, req);
    }
    if (req.path == "/keyboard")             return handleKeyboard(fd, req);
    if (req.path == "/disk")                 return handleDiskInsert(fd, req);
    if (req.path == "/eject")                return handleDiskEject(fd, req);
    if (req.path == "/snapshot/save")        return handleSnapshotSave(fd, req);
    if (req.path == "/snapshot/load")        return handleSnapshotLoad(fd, req);
    if (req.path == "/session/save")         return handleSnapshotSave(fd, req);
    if (req.path == "/session/load")         return handleSnapshotLoad(fd, req);
    if (req.path == "/program/load")         return handleProgramLoad(fd, req);
    if (req.path == "/speed")                return handleSpeed(fd, req);
    if (req.path == "/screen/text")          return handleScreenText(fd, req);
    if (req.path == "/screen.ppm")           return handleScreen(fd, req);
    if (req.path == "/mouse")                return handleMouse(fd, req);
    if (req.path == "/printer-port")         return handlePrinterPort(fd, req);
    if (req.path == "/slot-log")             return handleSlotLog(fd, req);
    if (req.path == "/printer/spool")        return handlePrinterSpool(fd, req);

    sendJsonError(fd, 404, "no such endpoint: " + req.path);
}

// ─── Endpoint implementations ─────────────────────────────────────────────

void AiControlServer::handleStatus(socket_t fd, const Request& req)
{
    // A read: POST used to be answered like GET (UI-003).
    if (req.method != "GET") { sendJsonError(fd, 405, "GET only", "GET"); return; }
    std::string profile;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        profile = profileLabel_;
    }
    // Snapshot the CPU/memory state under stateMutex so we don't sample a
    // half-written PC or A register mid-instruction.
    EmulationController::Mode mode = ctrl_->getMode();
    int cpf = ctrl_->getCyclesPerFrame();

    // Sample CPU regs AND disk state under ONE lock so the /status JSON is a
    // single coherent snapshot (the worker releases the lock between 4096-
    // cycle chunks, so two separate lock scopes could straddle an emulated-
    // time gap). Lock-then-check also serialises against a profile switch
    // nulling disk6_ (see `detach()`).
    uint16_t pc; uint8_t a, x, y, p, sp; uint64_t cycles;
    std::string cpuMode;
    std::string disks = "[]";
    {
        auto st = ctrl_->lockState();
        M6502& cpu = st.cpu();
        pc = cpu.getProgramCounter();
        a  = cpu.getAccumulator();
        x  = cpu.getXRegister();
        y  = cpu.getYRegister();
        p  = cpu.getStatusRegister();
        sp = cpu.getStackPointer();
        cycles = st.memory().getCycleCounter();
        cpuMode = cpuModeName(cpu.getCpuMode());
        // ONE load, then work with the local: re-reading the member per
        // field could straddle a detach() and mix two cards into one JSON.
        DiskIICard* const d6 = disk6_.load(std::memory_order_acquire);
        if (d6) {
            std::ostringstream oss;
            oss << "[";
            for (int d = 0; d < DiskIICard::kDriveCount; ++d) {
                if (d) oss << ",";
                oss << "{\"slot\":" << d6->getSlot()
                    << ",\"drive\":" << d
                    << ",\"path\":\"" << jsonEscape(d6->getDiskPath(d)) << "\""
                    << ",\"loaded\":" << (d6->isDiskLoaded(d) ? "true" : "false")
                    << ",\"track\":" << d6->getCurrentTrack(d)
                    << "}";
            }
            oss << "]";
            disks = oss.str();
        }
    }

    std::ostringstream oss;
    oss << "{"
        << "\"profile\":\""        << jsonEscape(profile) << "\","
        << "\"cpu_mode\":\""       << cpuMode              << "\","
        << "\"mode\":\""           << runModeName(mode)    << "\","
        << "\"cycles_per_frame\":" << cpf                  << ","
        << "\"requests_served\":"  << requestsServed_.load() << ","
        << "\"cpu\":{"
            << "\"pc\":"     << pc     << ","
            << "\"a\":"      << +a     << ","
            << "\"x\":"      << +x     << ","
            << "\"y\":"      << +y     << ","
            << "\"p\":"      << +p     << ","
            << "\"sp\":"     << +sp    << ","
            << "\"cycles\":" << cycles
        << "},"
        << "\"disks\":" << disks
        << ",\"block_storage\":[";
    bool first = true;
    for (const auto& disk : ctrl_->blockPersistence()) {
        if (!first) oss << ",";
        first = false;
        oss << "{\"slot\":" << disk.slot << ",\"bay\":" << disk.bay
            << ",\"path\":\"" << jsonEscape(disk.path)
            << "\",\"state\":\"" << disk.state
            << "\",\"pending\":" << (disk.pending ? "true" : "false")
            << ",\"error\":\"" << jsonEscape(disk.error) << "\"}";
    }
    // Floppies, same shape. Slot 0 = the //c+ on-board 3.5" drives (bay 0
    // internal, bays 1-2 the two external); a Disk II's bays are its two drives.
    oss << "],\"floppy_storage\":[";
    first = true;
    for (const auto& disk : ctrl_->floppyPersistence()) {
        if (!first) oss << ",";
        first = false;
        oss << "{\"slot\":" << disk.slot << ",\"bay\":" << disk.bay
            << ",\"path\":\"" << jsonEscape(disk.path)
            << "\",\"state\":\"" << disk.state
            << "\",\"pending\":" << (disk.pending ? "true" : "false")
            << ",\"error\":\"" << jsonEscape(disk.error) << "\"}";
    }
    oss << "]}";
    sendJsonOk(fd, oss.str());
}

void AiControlServer::handleReset(socket_t fd, const Request& req)
{
    if (req.method != "POST") {
        sendJsonError(fd, 405, "POST only", "POST"); return;
    }
    // No body (or `{}`) is the documented default, a hard reset. A body that
    // says something else without a readable "kind" — `{'kind':'soft'}`,
    // `kind=soft` — is refused: it used to hard-reset and answer 200.
    std::string kind = jsonGetString(req.body, "kind");
    if (kind.empty()) {
        std::string bare;
        for (char c : req.body)
            if (!std::isspace(static_cast<unsigned char>(c))) bare += c;
        if (!bare.empty() && bare != "{}") {
            sendJsonError(fd, 400, "kind must be soft|hard|cold"); return;
        }
        kind = "hard";
    }
    if      (kind == "soft") ctrl_->softReset();
    else if (kind == "hard") ctrl_->hardReset();
    else if (kind == "cold") ctrl_->coldBoot();
    else { sendJsonError(fd, 400, "kind must be soft|hard|cold"); return; }
    sendJsonOk(fd, "{\"kind\":\"" + kind + "\"}");
}

void AiControlServer::handleCpuGet(socket_t fd, const Request& /*req*/)
{
    // Read under the lock, reply after it (the file's rule: never send
    // under stateMutex).
    std::ostringstream oss;
    {
    auto st = ctrl_->lockState();
    M6502& cpu = st.cpu();
    oss << "{"
        << "\"pc\":"     << cpu.getProgramCounter() << ","
        << "\"pc_bank\":\"" << st.memory().debugBank(cpu.getProgramCounter()).text() << "\","
        << "\"debug_hit\":" << (ctrl_->debugger().lastHit().valid() ? "true" : "false") << ","
        << "\"break_hit\":" << ([&] {
            const auto why=ctrl_->debugger().lastHit().reason;
            return why==Debugger::Reason::Breakpoint || why==Debugger::Reason::WatchRead ||
                   why==Debugger::Reason::WatchWrite || why==Debugger::Reason::Brk;
        }() ? "true" : "false") << ","
        << "\"a\":"      << +cpu.getAccumulator()   << ","
        << "\"x\":"      << +cpu.getXRegister()     << ","
        << "\"y\":"      << +cpu.getYRegister()     << ","
        << "\"p\":"      << +cpu.getStatusRegister()<< ","
        << "\"sp\":"     << +cpu.getStackPointer()  << ","
        << "\"cpu_mode\":\"" << cpuModeName(cpu.getCpuMode()) << "\","
        << "\"cycles\":" << st.memory().getCycleCounter()
        << "}";
    }
    sendJsonOk(fd, oss.str());
}

void AiControlServer::handleCpuSet(socket_t fd, const Request& req)
{
    if (req.method != "POST") { sendJsonError(fd, 405, "POST only", "GET, POST"); return; }
    // Validate EVERY key before touching the CPU, and refuse what does not
    // fit: `{"pc":1e3}` was dropped and `{"a":256}` / `{"pc":-1}` wrapped,
    // all behind a 200 (bug hunt 2026-10-16). kAbsent survives an absent key.
    // -1 = absent. Presence is read off the body, not off a sentinel value:
    // LONG_MIN used to be the sentinel, so `{"a":-9223372036854775808}` was
    // "absent" and answered 200.
    struct Reg { const char* key; long max; long value; };
    Reg regs[] = {{"pc", 0xFFFF, -1}, {"a", 0xFF, -1},
                  {"x", 0xFF, -1},    {"y", 0xFF, -1},
                  {"p", 0xFF, -1},    {"sp", 0xFF, -1}};
    for (Reg& r : regs) {
        const bool present =
            jsonFindValueAt(req.body, r.key) != std::string::npos;
        long v = 0;
        if (!jsonOptionalIntOk(req.body, r.key, v) ||
            (present && (v < 0 || v > r.max))) {
            sendJsonError(fd, 400, std::string(r.key) + " must be an integer 0.." +
                                   std::to_string(r.max));
            return;
        }
        if (present) r.value = v;
    }
    if (std::none_of(std::begin(regs), std::end(regs), [](const Reg& r) { return r.value >= 0; })) {
        sendJsonError(fd, 400, "expected at least one of pc, a, x, y, p, sp");
        return;
    }
    bool rebuilding = false;
    {
    auto st = ctrl_->lockState();
    // A profile switch or slot rebuild takes this lock several times; a
    // write landing between two of them is wiped by its reset behind a 200
    // (the reason storeProgramImage refuses, ProgramLoad.cpp).
    if (ctrl_->machineRebuilding()) rebuilding = true;
    else {
    M6502& cpu = st.cpu();
    // Full register set — the setters exist on M6502 (added for snapshot
    // restore), so the documented POST /cpu API accepts every register,
    // not just PC.
    if (regs[0].value >= 0 || regs[5].value >= 0) ctrl_->debugger().resetCalls();
    if (regs[0].value >= 0) cpu.setProgramCounter(static_cast<uint16_t>(regs[0].value));
    if (regs[1].value >= 0) cpu.setAccumulator   (static_cast<uint8_t>(regs[1].value));
    if (regs[2].value >= 0) cpu.setXRegister     (static_cast<uint8_t>(regs[2].value));
    if (regs[3].value >= 0) cpu.setYRegister     (static_cast<uint8_t>(regs[3].value));
    if (regs[4].value >= 0) cpu.setStatusRegister(static_cast<uint8_t>(regs[4].value));
    if (regs[5].value >= 0) cpu.setStackPointer  (static_cast<uint8_t>(regs[5].value));
    ctrl_->noteChangedByHand();     // a Step Back must not silently undo this
    }
    }
    if (rebuilding) { sendJsonError(fd, 409, pom2::kRebuildingRefusal); return; }
    sendJsonOk(fd, "{}");
}

void AiControlServer::handleMemGet(socket_t fd, const Request& req)
{
    if (req.method != "GET") { sendJsonError(fd, 405, "GET only", "GET, POST"); return; }
    const long addr = parseQueryNumber(queryParam(req.query, "addr"));
    long len        = parseQueryNumber(queryParam(req.query, "len"));
    // `bank`: "main" (default, the raw main 64 KiB array), "aux" (the //e aux
    // bank — the ACTIVE RamWorks bank), or "cpu" (what the 6502 would fetch
    // right now, paging resolved).
    //
    // Two defects behind one parameter, both silent behind a 200:
    //
    //   * Anything that was not exactly "aux" fell through to main, so
    //     `bank=lc`, `bank=AUX` or a typo answered with another bank's bytes.
    //     Every sibling endpoint rejects an unknown value (`/speed`'s preset,
    //     `/reset`'s kind); this one guessed.
    //   * `main` is the raw array, so $D000-$FFFF is ALWAYS the ROM image and
    //     Language-Card RAM was unreachable — there was no parameter value
    //     that could reach it. A //e spends most of its life running out of
    //     LC RAM (ProDOS, Pascal, Applesoft extensions), and the Debugger
    //     panel and the Memory viewer both show it there (snapshotCpuView),
    //     so the agent's view and the GUI's view of the same address
    //     disagreed with nothing to say so. `bank=cpu` is that view:
    //     `peekCpuView` resolves ALTZP / RAMRD / 80STORE / the LC latches
    //     with no side effect — it is what the two panels already list from.
    const std::string bank = queryParam(req.query, "bank");
    enum class Bank { Main, Aux, Cpu };
    Bank which = Bank::Main;
    if      (bank.empty() || bank == "main") which = Bank::Main;
    else if (bank == "aux")                  which = Bank::Aux;
    else if (bank == "cpu")                  which = Bank::Cpu;
    else {
        sendJsonError(fd, 400,
            "bank must be main|aux|cpu (received \"" + bank + "\")");
        return;
    }
    if (addr < 0 || addr >= 0x10000) { sendJsonError(fd, 400, "addr out of range"); return; }
    if (len  < 0 || len  > 4096)     { sendJsonError(fd, 400, "len must be 0..4096"); return; }
    if (addr + len > 0x10000) len = 0x10000 - addr;

    std::vector<uint8_t> buf(static_cast<size_t>(len));
    bool noAux = false;
    if (len > 0) {   // memcpy from/to a null data() is UB even for 0 bytes
        auto st = ctrl_->lockState();
        noAux = which == Bank::Aux && (!st.memory().isIIE() || st.memory().ramWorksBankAbsent());
        if (noAux) {} else if (which == Bank::Cpu) {
            Memory& m = st.memory();
            for (long i = 0; i < len; ++i)
                buf[static_cast<size_t>(i)] =
                    m.peekCpuView(static_cast<uint16_t>(addr + i));
        } else {
            const uint8_t* mem = (which == Bank::Aux) ? st.memory().auxData()
                                                      : st.memory().data();
            std::memcpy(buf.data(), mem + addr, static_cast<size_t>(len));
        }
    }
    if (noAux) { sendJsonError(fd, 400, pom2::kNoAuxRefusal); return; }
    const char* bankName = which == Bank::Aux ? "aux"
                         : which == Bank::Cpu ? "cpu" : "main";
    std::ostringstream oss;
    oss << "{\"addr\":" << addr
        << ",\"len\":" << len
        << ",\"bank\":\"" << bankName << "\""
        << ",\"data\":\"" << bytesToHex(buf.data(), buf.size()) << "\"}";
    sendJsonOk(fd, oss.str());
}

void AiControlServer::handleMemSet(socket_t fd, const Request& req)
{
    if (req.method != "POST") { sendJsonError(fd, 405, "POST only", "POST"); return; }
    const long addr = parseQueryNumber(queryParam(req.query, "addr"));
    if (addr < 0 || addr >= 0x10000) { sendJsonError(fd, 400, "addr out of range"); return; }

    const std::string hex = jsonGetString(req.body, "data");
    if (hex.empty()) { sendJsonError(fd, 400, "missing \"data\" hex string"); return; }
    std::vector<uint8_t> bytes;
    if (!hexToBytes(hex, bytes)) { sendJsonError(fd, 400, "data is not even-length hex"); return; }
    if (addr + static_cast<long>(bytes.size()) > 0x10000) {
        sendJsonError(fd, 400, "write overflows address space"); return;
    }
    // /mem is a RAM editor, not an MMIO bus driver. Writes into $C000-$CFFF
    // trigger soft switches and $D000-$FFFF is normally ROM-protected; the
    // old endpoint nevertheless replied `written:N` for bytes that stayed
    // unchanged. Refuse both ranges explicitly and report honestly.
    if (addr + static_cast<long>(bytes.size()) > 0xC000) {
        sendJsonError(fd, 400, "write targets I/O or ROM; RAM ends at $BFFF");
        return;
    }
    // The same `bank` param the GET twin takes. Without it there was no way
    // to address aux at all, and — worse — the two halves of the endpoint
    // disagreed about where a byte had gone (see the store below).
    // Same validation as the GET twin: an unknown value used to be served as
    // `main`, so a poke meant for aux landed in main behind a 200 naming the
    // bank it did NOT write. `cpu` is deliberately NOT accepted here — the
    // $C000 refusal above means every address is plain RAM, and the whole
    // point of this endpoint (bug hunt #7) is that a write is bank-EXPLICIT
    // rather than routed through whatever paging the guest happens to hold.
    const std::string wbank = queryParam(req.query, "bank");
    if (!(wbank.empty() || wbank == "main" || wbank == "aux")) {
        sendJsonError(fd, 400,
            "bank must be main|aux for a write (received \"" + wbank +
            "\"); a write is bank-explicit, never routed through the guest's "
            "paging");
        return;
    }
    const bool useAux = (wbank == "aux");
    size_t written = 0;
    bool rebuilding = false, noAux = false;
    {
        auto st = ctrl_->lockState();
        Memory& mem = st.memory();
        noAux = useAux && (!mem.isIIE() || mem.ramWorksBankAbsent());
        uint8_t* const aux = useAux ? mem.auxDataMutable() : nullptr;
        // Mid-rebuild the bytes would be wiped by clearRam behind a 200
        // (same gate as POST /cpu and storeProgramImage).
        rebuilding = ctrl_->machineRebuilding() || noAux;
        for (size_t i = 0; !rebuilding && i < bytes.size(); ++i) {
            const uint16_t a = static_cast<uint16_t>(addr + i);
            // NOT memWrite(): that is the CPU BUS, and below $C000 it routes
            // to AUX whenever the guest happens to hold 80STORE/RAMWRT. An
            // agent poking a loader into $0300 while the guest had RAMWRT set
            // landed it in aux, was told `written:3`, and then read the OLD
            // bytes back through the GET twin — which reads the raw main
            // array. A silent failure behind a 200, and no way to say which
            // bank you meant. Same defect and same fix as `--load` in
            // CliRunner.cpp. The $C000 refusal above means every address here
            // is plain RAM, so the unchecked store is the honest one.
            if (aux) aux[a] = bytes[i];
            else     mem.writeRamUnchecked(a, bytes[i]);
            ++written;
        }
        if (!rebuilding)
            ctrl_->noteChangedByHand(); // a Step Back must not silently undo this
    }
    if (noAux) { sendJsonError(fd, 400, pom2::kNoAuxRefusal); return; }
    if (rebuilding) { sendJsonError(fd, 409, pom2::kRebuildingRefusal); return; }
    std::ostringstream oss;
    oss << "{\"addr\":" << addr
        << ",\"bank\":\"" << (useAux ? "aux" : "main") << "\""
        << ",\"written\":" << written << "}";
    sendJsonOk(fd, oss.str());
}

void AiControlServer::handleKeyboard(socket_t fd, const Request& req)
{
    if (req.method != "POST") { sendJsonError(fd, 405, "POST only", "POST"); return; }
    const std::string text = jsonGetString(req.body, "text");
    const std::string raw  = jsonGetString(req.body, "raw");
    if (text.empty() && raw.empty()) {
        sendJsonError(fd, 400, "supply \"text\" or \"raw\""); return;
    }
    size_t n = 0;
    // Deliberately NOT under `lockState()`: the keyboard latch and paste
    // queue have their own finer-grained mutex (`Keyboard::mtx_`), taken in
    // Keyboard::pasteText / pasteRawKeys (the lock at the head of each).
    // That is what lets the UI and this HTTP thread inject keys without
    // contending with the worker on every keystroke — see the strobe /
    // promote-next-byte note in Keyboard::clearStrobe. The raw
    // `memory()` accessor is correct here and nowhere else in this file.
    if (!text.empty()) n += ctrl_->memory().pasteText(text);
    if (!raw.empty())  n += ctrl_->memory().pasteRawKeys(raw.data(), raw.size());
    sendJsonOk(fd, "{\"queued\":" + std::to_string(n) + "}");
}

void AiControlServer::handleDiskInsert(socket_t fd, const Request& req)
{
    if (req.method != "POST") { sendJsonError(fd, 405, "POST only", "POST"); return; }
    // Parse the body BEFORE locking — these are pure JSON ops, no card
    // access. Defer the disk6_ null-check to inside the lock so a
    // concurrent profile switch (which detaches() before tearing down
    // the card) can't slip a null past us.
    long slot  = -1;                     // -1 = "the bound Disk II card"
    long drive = 0;
    if (!jsonOptionalIntOk(req.body, "slot", slot) ||
        !jsonOptionalIntOk(req.body, "drive", drive)) {
        sendJsonError(fd, 400, "slot and drive must be integers"); return;
    }
    const std::string path = jsonGetString(req.body, "path");
    if (drive < 0 || drive >= DiskIICard::kDriveCount) {
        sendJsonError(fd, 400, "drive must be 0 or 1"); return;
    }
    if (path.empty()) { sendJsonError(fd, 400, "missing \"path\""); return; }
    const auto safe = safeCwdRelativePath(path, /*mustExist=*/true);
    if (!safe) {
        sendJsonError(fd, 403,
            "path rejected: must name a file in the working directory (not $HOME "
            "or above), the user data folder or the install's disks (received \"" + path + "\")");
        return;
    }
    // Two-phase mount: the file read stays OUT of stateMutex. An agent pushing
    // a 32 MB image used to freeze the emulator and the window for the whole
    // read, and the HTTP handler is exactly the caller with no way for the
    // user to see why.
    //
    // Spelled out here rather than through pom2::mountDiskII because this
    // handler runs on the SERVER's thread, not the UI's. `disk6_` is a card
    // pointer that a profile switch nulls under `stateMutex` (see
    // MainWindow_Slots.cpp's applyProfile steps 3-4), so it may not be read
    // once and trusted across an unlocked phase 1 — it is re-checked under the
    // lock before the install. The UI callers get that guarantee for free from
    // the SlotBus topology rule, being on the thread that does the swapping.
    // `disk6_` is the PRIMARY (lowest-slot) Disk II, not necessarily slot
    // 6: with cards in slots 5 AND 6 the old hard-coded `slot != 6` check
    // accepted "slot 6" and then operated on the slot-5 card — the wrong
    // medium touched, 200 returned. Validate against — and report — the
    // bound card's REAL slot, read under the lock like the pointer itself.
    //
    // The 503 is composed OUTSIDE the lock. sendJsonError() writes to a
    // socket with a 4 s SO_SNDTIMEO, so a client that stopped reading froze
    // the CPU worker and the whole window for those four seconds — the exact
    // "never block under stateMutex" rule CLAUDE.md states for file I/O, and
    // a socket peer is less trustworthy than a disk. Every sibling handler
    // already latches a flag and answers after the scope; this one didn't.
    bool writeBack = false;
    int  boundSlot = -1;
    std::string current;             // what the target drive holds now
    DiskIICard* card = nullptr;
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl_->stateMutex());
        card = disk6_.load(std::memory_order_acquire);
        if (card) {
            writeBack = card->isWriteBackEnabled();
            boundSlot = card->getSlot();
            if (card->isDiskLoaded(static_cast<int>(drive)))
                current = card->driveImage(static_cast<int>(drive)).getPath();
        }
    }
    if (!card) { sendJsonError(fd, 503, "no Disk II card plugged"); return; }
    if (slot != -1 && slot != boundSlot) {
        sendJsonError(fd, 400, "Disk II endpoints drive the primary card, "
                      "which is in slot " + std::to_string(boundSlot));
        return;
    }
    // One image, one drive — the rule pom2::mountDiskII applies for the GUI,
    // the CLI and the Library, which this handler cannot call (see above).
    // An agent mounting the disk that is already in another drive made two
    // copies that each wrote their own view back into one file (bug hunt
    // 2026-09-16). Checked before the read; the window until the install is
    // the same one every two-phase mount has.
    if (std::string e; pom2::imageMountedElsewhere(*ctrl_, *safe, current, e)) {
        sendJsonError(fd, 409, "insert refused: " + e);
        return;
    }

    // The HTTP worker can have a 512 KB stack. Keep the ~242 KB image on the
    // heap, including while prepareDisk() and installDisk() are on the stack.
    auto prepared = std::make_unique<DiskImage>();
    std::string errMsg;
    if (!DiskIICard::prepareDisk(*safe, writeBack, *prepared, errMsg)) {
        sendJsonError(fd, 400, "insert failed: " + errMsg);
        return;
    }
    // Again, now `prepared` holds its claim: a server started in between is seen (AdtServer.h).
    if (std::string e; pom2::imageMountedElsewhere(*ctrl_, *safe, current, e)) { sendJsonError(fd, 409, "insert refused: " + e); return; }

    // Save the OUTGOING disk now, unlocked, through the floppy autosave:
    // `installDisk` flushes a dirty outgoing medium inline, a sector
    // re-encode + write + fsync with `stateMutex` held (CLAUDE.md's standing
    // rule; bug hunt 2026-10-16). Normally a no-op; a failure here is not
    // fatal — the inline flush stays the fallback and still refuses the
    // swap when the medium cannot be saved.
    { std::string ignored; (void)ctrl_->syncFloppyMedia(ignored); }

    bool noCard  = false;
    bool changed = false;
    bool ok      = false;
    {
        auto lk = ctrl_->lockState();   // its deferral: the claim installDisk drops
        // IDENTITY, not just null. A slot rebuild between the two locked
        // scopes (profile switch, Slot Config apply) tears the old card down
        // and plugs a new one; the null-check alone then let the mount land
        // in a DIFFERENT card — or in the same slot number carrying another
        // medium — while the 200 named the slot we measured in phase 1.
        DiskIICard* const now = disk6_.load(std::memory_order_acquire);
        if (!now) {
            noCard = true;
        } else if (now != card || now->getSlot() != boundSlot) {
            changed = true;
        } else {
            ok = now->installDisk(static_cast<int>(drive), std::move(*prepared));
            if (!ok) errMsg = now->getLastError(static_cast<int>(drive));
        }
    }
    if (noCard)  { sendJsonError(fd, 503, "no Disk II card plugged"); return; }
    if (changed) {
        sendJsonError(fd, 503, "the Disk II card was replaced while this "
                               "request was reading the image — retry");
        return;
    }
    if (!ok)    { sendJsonError(fd, 400, "insert failed: " + errMsg); return; }
    ctrl_->noteFloppyLatch(true);   // the lid, as the GUI's insert plays it
    // The bay holds different media now: every rewind frame in the ring was
    // captured against the PREVIOUS disk, and scrubbing back would restore
    // that RAM (DOS buffers, open-file state) on top of the new one. The 19
    // host-side mount paths in StorageCoordinator all call
    // invalidateRewindForMediaChange for exactly this; the AI server's two
    // did not. Cleared AFTER the critical section — lockState() is
    // non-recursive.
    {
        auto st = ctrl_->lockState();
        ctrl_->rewind().clear();
        ctrl_->endInputJournalLocked("a disk was changed");   // as noteHostMediaSwap
    }
    sendJsonOk(fd, "{\"slot\":" + std::to_string(boundSlot) +
                   ",\"drive\":" + std::to_string(drive) +
                   ",\"path\":\"" + jsonEscape(*safe) + "\"}");
}

void AiControlServer::handleDiskEject(socket_t fd, const Request& req)
{
    if (req.method != "POST") { sendJsonError(fd, 405, "POST only", "POST"); return; }
    // `slot` is documented and its sibling /disk validates it — this handler
    // used to parse only `drive` and silently EJECT SLOT 6 whatever the caller
    // asked for. An agent unmounting SmartPort media with {"slot":5,"drive":1}
    // got a 200 saying so, while the Disk II in slot 6 was flushed to disk and
    // dropped instead: the wrong medium written back, and nothing to see.
    long slot  = -1;                     // -1 = "the bound Disk II card"
    long drive = 0;
    if (!jsonOptionalIntOk(req.body, "slot", slot) ||
        !jsonOptionalIntOk(req.body, "drive", drive)) {
        sendJsonError(fd, 400, "slot and drive must be integers"); return;
    }
    if (drive < 0 || drive >= DiskIICard::kDriveCount) {
        sendJsonError(fd, 400, "drive must be 0 or 1"); return;
    }
    bool noCard = false;
    bool wrongSlot = false;
    bool ejected = false;
    bool wasEmpty = false;
    int  boundSlot = -1;
    std::string errMsg;
    // Two-phase, like the insert path above: `ejectDisk` re-encodes the dirty
    // tracks, writes the image and fsyncs twice, and doing that under
    // `stateMutex` froze the CPU worker and the window for the whole
    // round-trip. Phase 1 lifts the medium out (a memcpy), phase 2 writes it
    // with the lock released, phase 3 puts it back if the write failed.
    std::shared_ptr<DiskImage> pending;
    DiskIICard* card = nullptr;
    bool changed = false;
    {
        auto lk = ctrl_->lockState();   // its deferral: a clean eject's claim
        card = disk6_.load(std::memory_order_acquire);
        if (!card) noCard = true;
        else {
            // Same primary-vs-slot-6 rule as /disk/insert: validate the
            // requested slot against the bound card's real one BEFORE
            // touching a drive — a hard-coded "6" here ejected (and
            // flushed) the slot-5 primary while confirming slot 6.
            boundSlot = card->getSlot();
            if (slot != -1 && slot != boundSlot) wrongSlot = true;
            // A bay with nothing in it is not an eject. It used to answer
            // 200 "ejected" — and then clear the rewind ring at the bottom
            // of this handler, so a request that moved no medium at all
            // destroyed the user's whole time-travel history.
            else if (!card->isDiskLoaded(static_cast<int>(drive))) wasEmpty = true;
            else {
                pending = card->takeEjectWriteBack(static_cast<int>(drive));
                ejected = true;
            }
        }
    }
    if (pending) {
        if (!DiskIICard::commitEjectWriteBack(*pending, errMsg)) {
            ejected = false;
            auto lk = ctrl_->lockState();   // a refused restore drops `pending`
            // Identity, not null: the roll-back must go back into the card
            // the medium came OUT of. A slot rebuild during the write would
            // otherwise push a foreign image into a freshly plugged card.
            DiskIICard* const now = disk6_.load(std::memory_order_acquire);
            if (now && now == card && now->getSlot() == boundSlot)
                (void)now->restoreEjected(static_cast<int>(drive),
                                          std::move(pending));
            else
                changed = true;
        }
    }
    if (noCard) { sendJsonError(fd, 503, "no Disk II card plugged"); return; }
    if (wrongSlot) {
        sendJsonError(fd, 400, "Disk II endpoints drive the primary card, "
                      "which is in slot " + std::to_string(boundSlot));
        return;
    }
    if (wasEmpty) {
        sendJsonError(fd, 400, "drive " + std::to_string(drive) + " in slot " +
                      std::to_string(boundSlot) + " holds no medium");
        return;
    }
    if (changed) {
        // Its last owner is this request: the guest's writes go to a rescue
        // copy beside the image (MediaRescue.h), never dropped (bug hunt
        // 2026-12-09). File work: no lock held here.
        const std::string copy = pending ? pending->rescueUnsaved("Disk II") : std::string{};
        sendJsonError(fd, 503, "the Disk II card was replaced while this "
                               "request was writing the image back — the "
                               "medium could not be restored" +
                               (copy.empty() ? std::string{} : "; the guest's disk was saved as " + copy));
        return;
    }
    if (!ejected) { sendJsonError(fd, 500, "eject failed: " + errMsg); return; }
    ctrl_->noteFloppyLatch(false);
    // The bay is empty now — same rule as /disk. See the note there.
    {
        auto st = ctrl_->lockState();
        ctrl_->rewind().clear();
        ctrl_->endInputJournalLocked("a disk was changed");   // as noteHostMediaSwap
    }
    sendJsonOk(fd, "{\"slot\":" + std::to_string(boundSlot) +
                   ",\"drive\":" + std::to_string(drive) + "}");
}

void AiControlServer::handleSnapshotSave(socket_t fd, const Request& req)
{
    if (req.method != "POST") { sendJsonError(fd, 405, "POST only", "POST"); return; }
    const std::string path = jsonGetString(req.body, "path");
    if (path.empty()) { sendJsonError(fd, 400, "missing \"path\""); return; }
    // BEFORE the extension test, because that test is exactly what a NUL
    // defeats: `"roms/apple2e.rom\0.pom2snap"` ends with ".pom2snap" as far
    // as std::string is concerned, and the write underneath — which goes
    // through c_str() — lands on the ROM. See pathHasControlBytes.
    if (pathHasControlBytes(path)) {
        sendJsonError(fd, 400,
            "path contains a control byte (NUL or similar) — refused");
        return;
    }
    // The save path must end with `.pom2snap`. Without this an agent with
    // an empty / leaked auth token could `POST /snapshot/save {"path":
    // "roms/apple2.rom"}` and shred a ROM, settings file, or disk image
    // with snapshot bytes — `safeCwdRelativePath` only checks cwd
    // containment, not extension. The load path is read-only and the
    // magic-byte check rejects non-snapshots, so loads stay permissive.
    const bool session = req.path == "/session/save";
    const std::string kSaveExt = session ? ".pom2session" : ".pom2snap";
    const size_t kSaveExtLen = kSaveExt.size();
    if (path.size() <= kSaveExtLen ||
        path.compare(path.size() - kSaveExtLen, kSaveExtLen, kSaveExt) != 0) {
        sendJsonError(fd, 400,
            "path must end with \"" + kSaveExt + "\" — refusing to write snapshot "
            "bytes over an unrelated file (received \"" + path + "\")");
        return;
    }
    const auto safe = safeCwdRelativePath(path, /*mustExist=*/false);
    if (!safe) {
        sendJsonError(fd, 403,
            "path rejected: must resolve in an existing folder of the working "
            "directory (not $HOME or above) or the user data folder (received \"" + path + "\")");
        return;
    }
    // Re-check on the RESOLVED path. The test above ran on the request's
    // string; `weakly_canonical` resolves symlinks and `..`, so what is
    // actually about to be written is this, and it is what the extension
    // rule has to hold for.
    if (safe->size() <= kSaveExtLen ||
        safe->compare(safe->size() - kSaveExtLen, kSaveExtLen, kSaveExt) != 0) {
        sendJsonError(fd, 400,
            "path resolves to \"" + *safe +
            "\", which does not end with \"" + kSaveExt + "\" — refused");
        return;
    }

    if (session) {
        // Each drive's source path is recorded unless {"omit_paths":true}:
        // an absolute host path, which a session handed to someone discloses.
        bool omitPaths = false;
        if (!jsonOptionalBoolOk(req.body, "omit_paths", omitPaths)) {
            sendJsonError(fd, 400, "omit_paths must be true or false"); return;
        }
        std::string error;
        SessionSaveOptions save;
        save.recordPaths = !omitPaths;
        save.debugger    = true;
        if (!pom2::saveSessionFile(*ctrl_, *safe, error, save)) {
            sendJsonError(fd, error == pom2::kRebuildingRefusal ? 409 : 400, error);
            return;
        }
        sendJsonOk(fd, "{\"path\":\"" + jsonEscape(*safe) + "\"}");
        return;
    }
    // Serialise under the lock, WRITE outside it. The capture is RAM-only —
    // CPU regs, 64 KiB main RAM, the MEX extended state — and takes
    // microseconds; the file write and its two fsyncs are what used to hold
    // `stateMutex` (30 ms for 4 MB on the measured host), freezing the
    // emulator and the window for an agent's snapshot request.
    //
    // Disk state is deliberately excluded per CLAUDE.md. See MachineSnapshot
    // for the exact section roster (shared with the rewind ring buffer).
    std::vector<uint8_t> blob;
    bool captured = false, rebuilding = false;
    {
        auto st = ctrl_->lockState();
        rebuilding = ctrl_->machineRebuilding();
        if (!rebuilding) {
            SnapshotWriter mem(blob, ctrl_->machineId());
            pom2::captureMachineState(mem, st.cpu(), st.memory());
            captured = mem.finish();
        }
    }
    if (rebuilding) { sendJsonError(fd, 409, pom2::kRebuildingRefusal); return; }
    if (!captured) {
        sendJsonError(fd, 500, "snapshot capture failed");
        return;
    }
    std::error_code ec;
    if (!pom2::writeFileAtomic(pom2::fsPath(*safe), blob.data(), blob.size(), ec)) {
        sendJsonError(fd, 500,
            "snapshot write failed for " + *safe + ": " + ec.message());
        return;
    }
    sendJsonOk(fd, "{\"path\":\"" + jsonEscape(*safe) + "\"}");
}

void AiControlServer::handleSnapshotLoad(socket_t fd, const Request& req)
{
    if (req.method != "POST") { sendJsonError(fd, 405, "POST only", "POST"); return; }
    const std::string path = jsonGetString(req.body, "path");
    if (path.empty()) { sendJsonError(fd, 400, "missing \"path\""); return; }
    const auto safe = safeCwdRelativePath(path, /*mustExist=*/true);
    if (!safe) {
        sendJsonError(fd, 403,
            "path rejected: must name a file in the working directory (not $HOME "
            "or above), the user data folder or the install's disks (received \"" + path + "\")");
        return;
    }

    if (req.path == "/session/load") {
        bool reopen = false;
        if (!jsonOptionalBoolOk(req.body, "reopen_disks", reopen)) {
            sendJsonError(fd, 400, "reopen_disks must be true or false"); return;
        }
        DebuggerRestore debugger = DebuggerRestore::Auto;
        if (!parseDebuggerRestore(req.body, debugger)) {
            sendJsonError(fd, 400, "debugger must be \"auto\", \"keep\" or \"replace\""); return;
        }
        // "stopped": true / false decides how the load ends; absent, the
        // session's recorded run state does (saved stopped comes back
        // stopped), and an older session leaves the machine as it was.
        bool stopped = false;
        const bool stoppedGiven = jsonFindValueAt(req.body, "stopped") != std::string::npos;
        if (!jsonOptionalBoolOk(req.body, "stopped", stopped)) {
            sendJsonError(fd, 400, "stopped must be true or false"); return;
        }
        std::string error;
        std::vector<SessionHostPath> recorded;
        std::vector<std::string> notes;
        SessionLoadOptions load;
        load.recordedPaths = &recorded;
        load.debugger = debugger;
        load.notes = &notes;
        load.anchorQuickSlots = true;
        SessionRunState saved = SessionRunState::NotRecorded;
        load.runState = &saved;
        // The debugger's symbol file and source map pass the same fence as a
        // path this request could name (the HOSTPATH disks: reopenRecordedDisks).
        load.recordedPathGate = &AiControlServer::fenceRecordedPath;
        // Restore and reopen are one gesture when asked: held (ProgramLoad.h).
        MachineHold hold(*ctrl_);
        if (reopen || stoppedGiven) hold.engage();
        if (!pom2::loadSessionFile(*ctrl_, *safe, error, load)) { sendJsonError(fd, 400, error); return; }
        const std::string reopened = reopen ? "," + reopenRecordedDisks(recorded, {}) : std::string();
        if (stoppedGiven) hold.settle(!stopped);
        else if (saved != SessionRunState::NotRecorded) hold.settle(saved == SessionRunState::Running);
        const bool runAsked = hold.resume();   // a run deferred by a rebuild counts
        const bool endsStopped = !runAsked && ctrl_->getMode() != EmulationController::Mode::Running;
        sendJsonOk(fd, "{\"path\":\"" + jsonEscape(*safe) + "\"" + reopened + ",\"stopped\":" +
                       (endsStopped ? "true" : "false") + "," + notesJson(notes) + "}");
        return;
    }
    // Read the whole file BEFORE taking the lock, then parse from memory. The
    // file-backed reader pulls its bytes lazily from inside
    // restoreMachineState(), so constructing it here and restoring under the
    // lock still put the disk read inside the critical section.
    std::vector<uint8_t> blob;
    if (std::string readError;
        !pom2::readSnapshotFileBytes(*safe, blob, readError)) {
        sendJsonError(fd, 400, readError);
        return;
    }
    SnapshotReader r(blob.data(), blob.size());
    if (!r.good()) { sendJsonError(fd, 400, "cannot read " + *safe + ": " + r.error()); return; }
    // Machine identity before any state is touched — see the same guard in
    // CliRunner. CPU/MEM/MEX restore unconditionally, so a snapshot from a
    // different Apple puts PC and RAM against a foreign ROM and memory map;
    // an agent driving this endpoint gets a named 400 instead of a machine
    // that freezes or quietly runs the wrong code. Identity 0 = written
    // before the field existed, and still loads.
    // Checked UNDER the lock, with the rebuild gate: a profile switch takes
    // the lock several times and moves machineId only at its end, so a check
    // made outside read the OLD machine's id and let the restore land on a
    // half-switched one (bug hunt 2026-12-08).
    // The restore under the lock, the HTTP reply outside it. Writing the reply
    // is a socket write with a 4 s send timeout, and the state mutex is taken
    // by the CPU worker every 4096-cycle chunk and by the UI thread to paint
    // every frame — so answering from inside this scope made a slow or stalled
    // client freeze the machine and the window together (CLAUDE.md, "never
    // hold stateMutex across file I/O"; a socket is worse, since the far end
    // decides when it drains).
    bool        ok = false;
    bool        rebuilding = false;
    std::string error;
    {
        auto st = ctrl_->lockState();
        const std::uint32_t want = ctrl_->machineId();
        if (ctrl_->machineRebuilding()) {
            rebuilding = true;
        } else if (want != 0 && r.machineId() != 0 && r.machineId() != want) {
            const std::string_view from =
                pom2::profileNameForMachineId(r.machineId());
            error = "snapshot refused: taken on " +
                (from.empty() ? std::string("another machine")
                              : std::string(from)) +
                ", this session is " +
                std::string(pom2::profileNameForMachineId(want));
        } else {
        // Shared with the rewind ring buffer. Preserves the CPU-section length
        // gate (crafted-snapshot over-read hardening) and the MEX size cap; an
        // oversized MEX aborts the restore with a 400.
        const auto res = pom2::restoreMachineState(r, st.cpu(), st.memory());
        ok    = res.ok;
        error = res.error;
        if (ok) {
            // The restore usually rewinds mem's cycleCounter, which strands
            // every free-running audio device on the abandoned timeline (the
            // speaker's reconstruction cursor only snaps FORWARD; the
            // cassette's stamps wrap under unsigned subtraction). This is the
            // same call the rewind transport makes — hand-rolling
            // `speaker().reset()` here missed the deck entirely.
            ctrl_->noteTimeJump();
            // The rewind ring recorded the abandoned timeline — its stamps
            // would break indexForCycle's monotonicity — so drop it after
            // SUCCESS. Failed loads roll back completely and must preserve
            // the existing timeline.
            ctrl_->rewind().clear();
        }
        }
    }
    if (rebuilding) { sendJsonError(fd, 409, pom2::kRebuildingRefusal); return; }
    if (!ok) { sendJsonError(fd, 400, error); return; }
    sendJsonOk(fd, "{\"path\":\"" + jsonEscape(*safe) + "\"}");
}

void AiControlServer::handleSpeed(socket_t fd, const Request& req)
{
    if (req.method != "POST") { sendJsonError(fd, 405, "POST only", "POST"); return; }
    long cpf = -1;
    if (jsonGetInt(req.body, "cycles_per_frame", cpf)) {
        // The value becomes the per-"frame" worker cycle budget. An
        // unbounded value freezes the UI (billions of cycles per frame
        // holding the state lock), and values whose low 32 bits are ≤0
        // truncate to a dead/negative budget when cast to int. Bound it
        // to the shared POM2_MAX_CYCLES_PER_FRAME ceiling (CpuClock.h —
        // the same constant the CLI --speed clamp uses) and reject
        // anything outside [1, max] instead of silently casting.
        constexpr long kMaxCpf = POM2_MAX_CYCLES_PER_FRAME;
        if (cpf <= 0 || cpf > kMaxCpf) {
            sendJsonError(fd, 400,
                "cycles_per_frame out of range (1.." + std::to_string(kMaxCpf) + ")");
            return;
        }
        ctrl_->setCyclesPerFrame(static_cast<int>(cpf));
    } else {
        const std::string preset = jsonGetString(req.body, "preset");
        // 1× follows the active video standard (17030 NTSC / 20280 PAL) —
        // same rule as the toolbar buckets. Host pacing of the whole machine,
        // never a CPU frequency (the host-pacing law).
        const int base =
            pom2VideoTiming(ctrl_->getVideoStandard()).cyclesPerFrame;
        if (preset == "1x" || preset == "2x" || preset == "4x" || preset == "8x")
            ctrl_->setCyclesPerFrame(base * (preset[0] - '0'));
        else if (preset == "max") ctrl_->setCyclesPerFrame(1000000);
        else { sendJsonError(fd, 400, "supply cycles_per_frame or preset 1x|2x|4x|8x|max"); return; }
    }
    std::ostringstream oss;
    oss << "{\"cycles_per_frame\":" << ctrl_->getCyclesPerFrame() << "}";
    sendJsonOk(fd, oss.str());
}

void AiControlServer::handleScreenText(socket_t fd, const Request& req)
{
    if (req.method != "GET") { sendJsonError(fd, 405, "GET only", "GET"); return; }
    if (!ctrl_) { sendJsonError(fd, 503, "no machine attached"); return; }
    CapturedScreenText captured;
    {
        auto st = ctrl_->lockState();
        captured = captureTextScreen(st.memory());
    }
    std::ostringstream body;
    body << "{\"source\":\"apple_text_memory\",\"text\":\""
         << jsonEscape(captured.text) << "\",\"columns\":" << captured.columns
         << ",\"rows\":" << captured.rows << ",\"first_row\":" << captured.firstRow
         << ",\"page\":" << captured.page << "}";
    sendJsonOk(fd, body.str());
}

void AiControlServer::handleScreen(socket_t fd, const Request& req)
{
    // A read: `POST /screen.ppm` used to return the frame (UI-003, bug
    // hunt #16). Checked before the display, so the contract does not
    // depend on whether one is attached.
    if (req.method != "GET") { sendJsonError(fd, 405, "GET only", "GET"); return; }
    if (!display_) { sendJsonError(fd, 503, "no display attached"); return; }
    // Render under stateMutex so we don't race the CPU thread mutating
    // VRAM mid-scan — same contract as MainWindow::render().
    int w = 0, h = 0;
    std::vector<uint8_t> rgb;
    {
        // demodMutex covers render + demod + pixel copy; stateMutex covers
        // only render() (the guest-RAM snapshot). The UI thread runs the
        // same phases under the same two locks in the same order
        // (stateMutex → demodMutex) — without the shared demodMutex the
        // two threads raced over the display-owned demod buffers.
        std::unique_lock<std::mutex> demodLk(display_->demodMutex(),
                                             std::defer_lock);
        {
            auto st = ctrl_->lockState();
            demodLk.lock();
            display_->render(st.memory());
        }
        // OE-GPU mode demodulates in a GLSL pass MainWindow owns; pixels()
        // would return the LUT fallback framebuffer, not the composite image
        // on screen. Schedule the pixel-identical CPU demod (pinned by
        // oe_demod_gpu_cpu_parity) so the capture matches the display —
        // pixels() below runs it lazily. No-op in every other mode.
        display_->demodCompositeForCapture();
        // Apple2Display packs pixels as `0xAABBGGRR` (RGBA in LE memory:
        // R G B A bytes) — see Apple2Display.cpp ctor + the MainWindow
        // upload site. We re-interpret as raw bytes and drop the alpha
        // byte to produce a PPM-friendly RGB triplet stream.
        const uint8_t* rgba = reinterpret_cast<const uint8_t*>(display_->pixels());
        w = display_->width();
        h = display_->height();
        rgb.resize(static_cast<size_t>(w) * h * 3);
        for (int i = 0; i < w * h; ++i) {
            rgb[i * 3 + 0] = rgba[i * 4 + 0];
            rgb[i * 3 + 1] = rgba[i * 4 + 1];
            rgb[i * 3 + 2] = rgba[i * 4 + 2];
        }
    }
    char header[64];
    const int hn = std::snprintf(header, sizeof(header), "P6\n%d %d\n255\n", w, h);
    std::string body;
    body.reserve(static_cast<size_t>(hn) + rgb.size());
    body.append(header, static_cast<size_t>(hn));
    body.append(reinterpret_cast<const char*>(rgb.data()), rgb.size());
    sendResponse(fd, 200, "image/x-portable-pixmap", body);
}
#endif // POM2_HAS_SOCKETS

} // namespace pom2
