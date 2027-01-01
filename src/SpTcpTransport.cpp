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

// SpTcpTransport — SP-over-SLIP across a loopback TCP connection.
//
// POM2 LISTENS and the FujiNet connects in, which is the direction both
// reference implementations use: [D] the FujiNet AppleWin fork's
// `devrelay/service/Listener.cpp:164` @ 67a5056 ("Creates a Connection object, which is
// how SP device(s) will register itself with our listener"; port 1985, Listener.h:69) and
// [D] `fujinet-go-apple2-desktop` (README.md:8-10 @ 6d19c42), which joins its embedded
// firmware to the emulator over loopback TCP 1985. An existing FujiNet
// configuration therefore works against POM2 with nothing changed.
//
// ── Who may connect, and why there is no authentication ───────────────────
//
// The peer IS the SmartPort device: it can serve blocks the guest boots from
// and read blocks the guest writes. SP-over-SLIP has no authentication, and a
// POM2 handshake would keep every stock FujiNet build out, so the exposure is
// bounded structurally instead:
//   * 127.0.0.1 ONLY — never a LAN address, no setting.
//   * The listener is armed only when a FujiNet CARD IS PLUGGED:
//     `fujinet_enabled<slot>` defaults to true but is read inside
//     `plugFujiNet`, and `startDeferredFujiNetLinks` re-checks the slot.
//   * ONE peer at a time; a second connection waits in the listen backlog
//     (pollForPeer runs only while no peer is open), so nothing can displace
//     a live link.
//   * A connector that does not speak the protocol is dropped after about a
//     second: `enumerateDevices()` calls `handlePeerLost()` when nothing
//     answers INIT, three attempts at the call budget apiece.
//   * The port and the peer's address are logged.

#include "SpTransport.h"

#include "Logger.h"

#include <algorithm>
#include <chrono>
#include "SocketUtil.h"

#include <cstring>

namespace pom2 {

#if POM2_HAS_SOCKETS
namespace {
/// The graceful close's bound: the AI control server's (kCloseDrainMs there).
constexpr int kCloseDrainMs = 200;
}
#endif

SpTcpTransport::SpTcpTransport(uint16_t port) : port_(port) {}

SpTcpTransport::~SpTcpTransport()
{
    dropPeer();
    finishRetired(0);
    stopListening();
}

#if !POM2_HAS_SOCKETS

// Emscripten: no host sockets at all. The card still constructs and plugs so
// the rest of the machine is unaffected; it simply never finds a peer.
bool SpTcpTransport::startListening(std::string& errOut)
{ errOut = "host sockets are not available in this build"; return false; }
void SpTcpTransport::stopListening() {}
bool SpTcpTransport::isListening() const { return false; }
bool SpTcpTransport::isOpen() const { return false; }
bool SpTcpTransport::pollForPeer(int) { return false; }
bool SpTcpTransport::writeAll(const uint8_t*, std::size_t) { return false; }
int  SpTcpTransport::readSome(uint8_t*, std::size_t, int) { return -1; }
bool SpTcpTransport::checkPeerAlive() { return false; }
void SpTcpTransport::dropPeer() {}
void SpTcpTransport::retirePeer() {}
void SpTcpTransport::finishRetired(int) {}
void SpTcpTransport::shutdown() {}
std::string SpTcpTransport::describe() const { return "TCP unavailable in this build"; }

#else

bool SpTcpTransport::startListening(std::string& errOut)
{
    if (isListening()) return true;
    ensureSocketStack();

    const socket_t fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (!isValidSocket(fd)) {
        errOut = "socket(): " + lastSocketErrorText();
        return false;
    }
    // NOT raw SO_REUSEADDR — on Winsock that would let any local process
    // take the port from under us while we are listening. See SocketCompat.h
    // trap 6.
    setListenerBindPolicy(fd);

    sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_port        = hostToNet16(port_);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // loopback ONLY

    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        errOut = "bind(127.0.0.1:" + std::to_string(port_) + "): " +
                 lastSocketErrorText();
        socket_t tmp = fd;
        closeHostSocket(tmp);
        return false;
    }
    if (::listen(fd, 2) != 0) {
        errOut = "listen(): " + lastSocketErrorText();
        socket_t tmp = fd;
        closeHostSocket(tmp);
        return false;
    }

    listenFd_.store(fd);
    log().info("FujiNet", "listening for SP-over-SLIP on 127.0.0.1:" +
                              std::to_string(port_));
    return true;
}

void SpTcpTransport::stopListening()
{
    // Contract: the worker must already be joined (SocketUtil.h rule 1,
    // use-after-close). The lifetime lock covers the exchange AND the close,
    // so a concurrent shutdown() cannot ::shutdown() a number already handed
    // back to the kernel.
    std::lock_guard<std::mutex> life(fdLifeMtx_);
    socket_t fd = listenFd_.exchange(kInvalidSocket);
    closeHostSocketValue(fd);
}

bool SpTcpTransport::isListening() const
{ return isValidSocket(listenFd_.load()); }

bool SpTcpTransport::isOpen() const
{ return isValidSocket(clientFd_.load()); }

bool SpTcpTransport::pollForPeer(int timeoutMs)
{
    const socket_t lfd = listenFd_.load();
    if (!isValidSocket(lfd)) return false;

    socket_t    fd   = kInvalidSocket;
    sockaddr_in peer{};
    // poll-then-accept, never a bare blocking accept: shutdown() must be able
    // to wake this on macOS/BSD too, where shutdown() on a listener does not
    // unblock accept().
    switch (pollAcceptOnce(lfd, timeoutMs, fd, peer)) {
    case PollAccept::Retry:    return false;
    case PollAccept::Shutdown: return false;
    case PollAccept::Accepted: break;
    }

    if (isOpen()) {
        // One peer at a time (SpTransport.h): refuse the newcomer rather than
        // swap the live link out from under an in-flight call.
        log().warn("FujiNet", "second SP-over-SLIP peer refused (already "
                              "connected to " + describe() + ")");
        // Graceful close (finishRetired): this is the worker, and the newcomer's
        // descriptor is nobody else's yet.
        finishSendingAndDrain(fd, kCloseDrainMs);
        closeHostSocketValue(fd);
        return false;
    }

    disableSigpipe(fd);
    // SmartPort traffic is small request/response packets and the emulated
    // 6502 is stalled waiting for each one, so Nagle's delayed-ACK pairing
    // would add up to 40 ms to every single disk block.
    setSockOptInt(fd, IPPROTO_TCP, TCP_NODELAY, 1);
    // NON-BLOCKING is load-bearing: writeAll() runs on the CPU thread holding
    // callMtx_ and the emulator's state mutex. On a blocking socket a peer
    // that stops draining parks send() for ever once the buffers fill (a
    // ~131 KB SLIP-escaped write is enough), and the UI thread, blocked on
    // the state mutex, can never reach the panel's Stop button.
    setNonBlocking(fd);

    {
        std::lock_guard<std::mutex> life(fdLifeMtx_);
        std::lock_guard<std::mutex> st(statusMtx_);
        clientFd_.store(fd);
        peerText_ = peerAddressText(peer) + ":" +
                    std::to_string(netToHost16(peer.sin_port));
    }
    log().info("FujiNet", "SP-over-SLIP peer connected from " + describe());
    return true;
}

bool SpTcpTransport::writeAll(const uint8_t* p, std::size_t n)
{
    std::lock_guard<std::mutex> lk(mtx_);
    const socket_t fd = clientFd_.load();
    if (!isValidSocket(fd)) return false;

    // ONE deadline for the whole write, not one per wait: a peer that accepts
    // a trickle of bytes would keep a per-wait timeout alive for ever, and
    // this runs on the CPU thread under the emulator's state mutex.
    //
    // It is the CALLER'S budget (`setWriteDeadlineMs`, SpTransport.h), capped
    // at 2 s whatever timeout the user sets in the panel: a flat 2 s would add
    // to the read timeout, up to 7 s of stalled CPU thread for one call.
    const int kWriteDeadlineMs = std::min(2000, writeDeadlineMs_.load());
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(kWriteDeadlineMs);

    std::size_t sent = 0;
    while (sent < n) {
        const iolen_t w = sendNoSignal(fd, p + sent, n - sent);
        if (w > 0) { sent += static_cast<std::size_t>(w); continue; }
        const int e = lastSocketError();
        if (!errInterrupted(e) && !errWouldBlock(e)) return false;

        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            log().warn("FujiNet", "peer stopped accepting data — " +
                                  std::to_string(sent) + " of " +
                                  std::to_string(n) + " bytes written before the "
                                  "write deadline; dropping the connection");
            return false;
        }
        const int left = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        if (waitSocket(fd, SocketWait::Write, left) != WaitResult::Ready) {
            return false;
        }
    }
    return true;
}

int SpTcpTransport::readSome(uint8_t* p, std::size_t n, int timeoutMs)
{
    std::lock_guard<std::mutex> lk(mtx_);
    const socket_t fd = clientFd_.load();
    if (!isValidSocket(fd)) return -1;

    switch (waitSocket(fd, SocketWait::Read, timeoutMs)) {
    case WaitResult::Timeout: return 0;
    case WaitResult::Failed:  return -1;
    case WaitResult::Ready:   break;
    }

    const iolen_t got = recvSocket(fd, p, n);
    if (got > 0) return static_cast<int>(got);
    if (got == 0) return -1;                 // orderly close = peer gone
    const int e = lastSocketError();
    if (errInterrupted(e) || errWouldBlock(e)) return 0;
    return -1;
}

bool SpTcpTransport::checkPeerAlive()
{
    // Under the I/O lock, so this cannot run concurrently with a real
    // readSome() on the CPU thread — MSG_PEEK plus a concurrent recv() would
    // otherwise be a coin toss over who sees the byte.
    std::lock_guard<std::mutex> io(mtx_);
    const socket_t fd = clientFd_.load();
    if (!isValidSocket(fd)) return false;

    // Zero timeout: a probe, not a wait. Not-readable tells us nothing bad —
    // an idle-but-live peer looks exactly like that.
    if (waitSocket(fd, SocketWait::Read, 0) != WaitResult::Ready) return true;

    uint8_t        b   = 0;
    const iolen_t  got = recvPeekSocket(fd, &b, 1);
    if (got > 0) return true;      // real data, left in the queue for the CPU
    if (got == 0) return false;    // orderly close: the peer is gone
    const int e = lastSocketError();
    return errInterrupted(e) || errWouldBlock(e);
}

socket_t SpTcpTransport::detachPeer(bool close)
{
    socket_t fd = kInvalidSocket;
    {
        // I/O lock first: readSome/writeAll hold it across their syscall, so
        // nobody is inside recv() on the descriptor we are about to close.
        std::lock_guard<std::mutex> io(mtx_);
        // Lifetime lock second, held ACROSS the close: shutdown() runs without
        // the I/O lock, and must not ::shutdown() a number already closed here
        // and recycled by another socket().
        std::lock_guard<std::mutex> life(fdLifeMtx_);
        fd = clientFd_.exchange(kInvalidSocket);
        if (close) closeHostSocketValue(fd);
    }
    {
        std::lock_guard<std::mutex> st(statusMtx_);
        peerText_.clear();
    }
    if (isValidSocket(fd))
        log().info("FujiNet", "SP-over-SLIP peer disconnected");
    return fd;
}

void SpTcpTransport::dropPeer() { detachPeer(true); }

void SpTcpTransport::retirePeer()
{
    const socket_t fd = detachPeer(false);
    if (!isValidSocket(fd)) return;
    finishRetired(0);                    // never two: the worker finishes each
    retiredFd_ = fd;
}

void SpTcpTransport::finishRetired(int maxMs)
{
    // [B] Microsoft, "Using SO_REUSEADDR and SO_EXCLUSIVEADDRUSE": a listener
    // bound with SO_EXCLUSIVEADDRUSE (Winsock, SocketCompat.h trap 6) cannot
    // be bound again while a connection it accepted is still active; the cure
    // it names is shutdown(SD_SEND), then recv until 0 — as the AI control
    // server closes. No lock: detachPeer() took the I/O
    // lock to take the descriptor, so no readSome() is inside recv() on it
    // and none can start.
    if (!isValidSocket(retiredFd_)) return;
    finishSendingAndDrain(retiredFd_, maxMs);
    closeHostSocket(retiredFd_);
}

void SpTcpTransport::shutdown()
{
    // Wake, do not close: a descriptor closed under a thread parked in
    // recv()/accept() can be recycled by the next socket() on another thread.
    //
    // Under the LIFETIME lock, not the I/O lock (a parked reader holds that
    // one): without it the close inside dropPeer()/stopListening() can land
    // between our load and the syscall.
    std::lock_guard<std::mutex> life(fdLifeMtx_);
    shutdownBoth(listenFd_.load());
    shutdownBoth(clientFd_.load());
}

std::string SpTcpTransport::describe() const
{
    // statusMtx_ only, never the I/O mutex: see SpTransport.h (the third
    // thread).
    std::lock_guard<std::mutex> st(statusMtx_);
    if (!peerText_.empty()) return peerText_;
    if (isValidSocket(listenFd_.load()))
        return "listening on 127.0.0.1:" + std::to_string(port_);
    return "idle";
}

#endif // POM2_HAS_SOCKETS

} // namespace pom2
