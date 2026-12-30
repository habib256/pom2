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

// The production W5100 socket factory. Every line of hardening here was moved
// out of W5100Device.cpp rather than rewritten: each one exists because of a
// specific failure, recorded at its site.

#include "W5100HostSockets.h"

#include "Logger.h"
#include "W5100Device.h"
#include "W5100NameResolver.h"
#include "SocketCompat.h"
#include "SocketUtil.h"

#include <memory>
#include <set>
#include <utility>

namespace pom2 {
namespace {

#if POM2_HAS_SOCKETS

/// The failures this factory's sockets have already logged, keyed by the
/// operation and its error code. A guest retries CONNECT and OPEN at CPU
/// speed, on the CPU thread under stateMutex, and every HostSocket is a new
/// object per OPEN — so the memory lives in the factory, which lives as long
/// as the card. One line per distinct reason says all the user can act on;
/// a repeat of the same errno is silent. Bounded by the handful of codes a
/// socket call returns. CPU thread only, like every call into this file.
class WarnedReasons
{
public:
    enum Op { kConnect, kBind, kSocket };
    bool first(Op op, int error) { return said_.insert({ op, error }).second; }
private:
    std::set<std::pair<int, int>> said_;
};

constexpr const char* kSaidOnce = " (each reason said once)";

class HostSocket final : public W5100HostSocket
{
public:
    HostSocket(socket_t fd, W5100SocketKind kind,
               std::shared_ptr<WarnedReasons> warned)
        : fd_(fd), kind_(kind), warned_(std::move(warned)) {}

    ~HostSocket() override
    {
        if (isValidSocket(fd_)) closeHostSocket(fd_);   // takes socket_t&
    }

    HostSocket(const HostSocket&) = delete;
    HostSocket& operator=(const HostSocket&) = delete;

    W5100ConnectResult connect(uint32_t address, uint16_t port) override
    {
        sockaddr_in destination{};
        destination.sin_family = AF_INET;
        destination.sin_addr.s_addr = address;
        destination.sin_port = port;

        const int res = ::connect(
            fd_, reinterpret_cast<sockaddr*>(&destination),
            static_cast<socklen_c>(sizeof(destination)));
        if (res == 0) return W5100ConnectResult::Connected;

        // Non-blocking connect: EINPROGRESS / WSAEWOULDBLOCK is the normal
        // answer, not a failure. The SYN_SENT walker polls pollConnect().
        const int e = lastSocketError();
        if (errInProgress(e) || errWouldBlock(e))
            return W5100ConnectResult::InProgress;
        // Report WHY here: this is the only layer that still has the errno.
        // The device above it deliberately names no host type, so a bare
        // "connect() failed" was all the guest's owner could see.
        if (warned_->first(WarnedReasons::kConnect, e))
            log().warn("W5100", "connect() failed: " + socketErrorText(e) + kSaidOnce);
        return W5100ConnectResult::Failed;
    }

    W5100ConnectResult pollConnect() override
    {
        if (waitSocket(fd_, SocketWait::Write, 0) != WaitResult::Ready)
            return W5100ConnectResult::InProgress;
        return connectResult(fd_) == 0 ? W5100ConnectResult::Connected
                                       : W5100ConnectResult::Failed;
    }

    bool writable() const override
    {
        return waitSocket(fd_, SocketWait::Write, 0) == WaitResult::Ready;
    }

    void finish() override
    {
        if (kind_ != W5100SocketKind::Tcp) return;
        shutdownSend(fd_);
        char sink[2048];
        // Bounded: a peer that keeps sending must not hold the CPU thread.
        for (int n = 0; n < 128 && recvSocket(fd_, sink, sizeof(sink)) > 0; ++n) {}
    }

    bool bind(uint16_t port) override
    {
        // NO BIND POLICY AT ALL on this path, and that is the fix rather than
        // an omission. setListenerBindPolicy() used to run here, which on
        // POSIX is SO_REUSEADDR — and SO_REUSEADDR on a UDP socket bound to
        // INADDR_ANY is not the harmless TIME_WAIT courtesy it is on a TCP
        // listener. On the BSDs (macOS included) it lets this socket share a
        // port a HOST program already holds, and the kernel then hands the
        // datagrams to one of the two arbitrarily: the guest could quietly
        // siphon another program's traffic just by writing that port into
        // Sn_PORT. This is a client socket claiming its own port, not a
        // listener recovering one, so the option buys nothing to weigh
        // against that.
        //
        // INADDR_ANY stays: the guest's replies come back from the LAN, not
        // from loopback, so binding 127.0.0.1 here would break every DHCP,
        // NTP and TFTP exchange the claim exists to serve. WHICH ports may be
        // claimed is decided one layer up (W5100Device::localPortAllowed).
        sockaddr_in local{};
        local.sin_family      = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_ANY);
        local.sin_port        = hostToNet16(port);
        if (::bind(fd_, reinterpret_cast<sockaddr*>(&local),
                   static_cast<socklen_c>(sizeof(local))) == 0)
            return true;

        // Not fatal, and deliberately not a close: the guest can still talk
        // OUTBOUND from the ephemeral port the kernel will pick, which is
        // every request/response exchange it is likely to attempt. Only
        // unsolicited inbound traffic is lost, and that is what the log line
        // is for — the alternative, refusing the OPEN, would break working
        // configurations because some unrelated host program holds port 68.
        const int e = lastSocketError();
        if (warned_->first(WarnedReasons::kBind, e))
            log().warn("W5100", "could not bind local port " +
                                std::to_string(port) + ": " +
                                socketErrorText(e) +
                                " — falling back to an ephemeral port; outbound "
                                "still works, unsolicited inbound datagrams will "
                                "not arrive" + kSaidOnce);
        return false;
    }

    bool listen(uint16_t port) override
    {
        if (kind_ != W5100SocketKind::Tcp) return false;
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        local.sin_port = hostToNet16(port);
#ifndef _WIN32
        // On BSD and macOS, SO_REUSEADDR lets 127.0.0.1:P bind beside a host
        // service listening on 0.0.0.0:P — and the more specific socket then
        // takes that service's loopback clients: a guest LISTEN siphoning a
        // local dev server's connections (bug hunt 2026-10-23). The option
        // stays, because a guest server re-LISTENs on its port after every
        // connection and TIME_WAIT would refuse it; what is refused instead
        // is a port where something on this host already answers.
        //
        // The probe is BOUNDED (NET-3, bug hunt 2026-11-01 round 2). It runs
        // on the CPU thread under stateMutex, and a blocking connect() to a
        // listener whose accept backlog is full is not refused — the SYN is
        // dropped and the kernel retries for tens of seconds, the machine and
        // the window frozen together. Non-blocking, one short wait: a refusal
        // (nobody there) answers at once on loopback; no answer within the
        // bound is a listener that cannot take us, so the port is taken too.
        {
            constexpr int kProbeMs = 50;
            socket_t probe = ::socket(AF_INET, SOCK_STREAM, 0);
            if (isValidSocket(probe)) {
                bool taken = false;
                if (setNonBlocking(probe)) {
                    if (::connect(probe, reinterpret_cast<sockaddr*>(&local),
                                  static_cast<socklen_c>(sizeof(local))) == 0) {
                        taken = true;
                    } else if (errInProgress(lastSocketError())) {
                        const WaitResult w = waitSocket(probe, SocketWait::Write, kProbeMs);
                        taken = w == WaitResult::Timeout ||
                                (w == WaitResult::Ready && connectResult(probe) == 0);
                    }
                }
                closeHostSocketValue(probe);
                if (taken) return false;
            }
        }
#endif
        if (!setListenerBindPolicy(fd_)) return false;
        return ::bind(fd_, reinterpret_cast<sockaddr*>(&local),
                      static_cast<socklen_c>(sizeof(local))) == 0 &&
               ::listen(fd_, 1) == 0;
    }

    W5100ConnectResult accept(uint32_t& address, uint16_t& port) override
    {
        sockaddr_in peer{};
        socklen_c size = sizeof(peer);
        socket_t client = ::accept(fd_, reinterpret_cast<sockaddr*>(&peer), &size);
        if (!isValidSocket(client)) {
            // Nobody waiting, or a failure that says nothing about the
            // LISTENING socket (errTransientAccept: the client left, no
            // descriptor to spare): it stays in LISTEN and the next poll
            // looks again. Failed closed the guest's server for it.
            const int e = lastSocketError();
            return errWouldBlock(e) || errInterrupted(e) || errTransientAccept(e)
                       ? W5100ConnectResult::InProgress : W5100ConnectResult::Failed;
        }
        disableSigpipe(client);
        if (!setNonBlocking(client)) {
            closeHostSocket(client);
            return W5100ConnectResult::Failed;
        }
        closeHostSocket(fd_);
        fd_ = client;
        address = peer.sin_addr.s_addr;
        port = peer.sin_port;
        return W5100ConnectResult::Connected;
    }

    W5100ReceiveResult receive(uint8_t* data, std::size_t capacity) override
    {
        W5100ReceiveResult out;
        sockaddr_in source{};
        socklen_c sourceLen = sizeof(source);

        const iolen_t got = ::recvfrom(
            fd_, reinterpret_cast<char*>(data), static_cast<int>(capacity), 0,
            reinterpret_cast<sockaddr*>(&source), &sourceLen);
        if (got >= 0) {
            out.status = W5100IoStatus::Ok;
            out.bytes = static_cast<std::size_t>(got);
            out.sourceAddress = source.sin_addr.s_addr;
            out.sourcePort = source.sin_port;
            return out;
        }

        const int e = lastSocketError();
        if (errWouldBlock(e) || errInterrupted(e)) {
            out.status = W5100IoStatus::WouldBlock;
            return out;
        }
        // On a datagram socket a failure can describe the PACKET rather than
        // the socket: Winsock reports an oversized datagram (WSAEMSGSIZE) and
        // somebody else's ICMP port-unreachable (WSAECONNRESET, raised on the
        // NEXT recvfrom of an unconnected UDP socket) through the same channel
        // as a genuine fault. Those must cost one datagram, not the guest's
        // socket. On TCP that very same ECONNRESET IS the connection dying, so
        // the tolerance is strictly UDP-only. SocketCompat.h, trap 7.
        if (kind_ == W5100SocketKind::Udp && errDatagramDiscard(e)) {
            out.status = W5100IoStatus::Discarded;
            return out;
        }
        out.status = W5100IoStatus::Failed;
        return out;
    }

    W5100SendResult send(const uint8_t* data, std::size_t size,
                         uint32_t address, uint16_t port,
                         W5100SendMode mode) override
    {
        W5100SendResult out;
        iolen_t res = 0;
        if (mode == W5100SendMode::Stream) {
            // Continuing an already-accepted tail on a connected socket.
            res = sendSocket(fd_, data, size);
        } else {
            sockaddr_in destination{};
            destination.sin_family = AF_INET;
            destination.sin_addr.s_addr = address;
            destination.sin_port = port;
            // sendToSocket, not ::sendto: MSG_NOSIGNAL where the platform has
            // it, paired with the SO_NOSIGPIPE armed at creation where it does
            // not. SIGPIPE is fatal by default, and this socket writes to a
            // peer that can vanish at any moment — sendData deliberately keeps
            // sending in CLOSE_WAIT, so the ordinary HTTP/1.0 or IRC shape
            // (server answers, server closes, guest sends again) has the peer
            // answer RST and the next send kill the whole POM2 process: no log
            // line, no dialog, the emulated machine and any un-written-back
            // disk state simply gone.
            const auto once = [&] {
                return sendToSocket(fd_, data, size,
                                    reinterpret_cast<const sockaddr*>(&destination),
                                    static_cast<socklen_c>(sizeof(destination)));
            };
            res = once();
            // The error was an earlier datagram's, and reporting it cleared
            // it: this one has not left yet.
            if (res < 0 && kind_ == W5100SocketKind::Udp &&
                errDatagramEarlierRefused(lastSocketError()))
                res = once();
        }

        if (res >= 0) {
            out.status = W5100IoStatus::Ok;
            out.bytes = static_cast<std::size_t>(res);
            return out;
        }
        const int e = lastSocketError();
        if (errWouldBlock(e) || errInterrupted(e)) {
            out.status = W5100IoStatus::WouldBlock;
        } else if (kind_ == W5100SocketKind::Udp && errDatagramEarlierRefused(e)) {
            out.status = W5100IoStatus::EarlierRefused;
        } else if (kind_ == W5100SocketKind::Udp && errDatagramSendDiscard(e)) {
            // On a datagram socket these errnos describe the datagram (no
            // route right now, a bad destination), not the socket, as on the
            // receive path (SocketCompat.h trap 7).
            out.status = W5100IoStatus::Discarded;
        } else {
            out.status = W5100IoStatus::Failed;
        }
        return out;
    }

private:
    socket_t fd_ = kInvalidSocket;
    W5100SocketKind kind_ = W5100SocketKind::Tcp;
    std::shared_ptr<WarnedReasons> warned_;
};

#endif // POM2_HAS_SOCKETS

class HostFactory final : public W5100SocketFactory
{
public:
    std::unique_ptr<W5100HostSocket> open(W5100SocketKind kind) override
    {
#if !POM2_HAS_SOCKETS
        (void)kind;
        // Emscripten has no usable BSD-socket API, so these modes stay CLOSED.
        // The register model, the RX/TX rings and MACRAW/IPRAW (which go
        // through NetworkBackend, not through sockets) are unaffected.
        return nullptr;
#else
        ensureSocketStack();   // Winsock needs WSAStartup; no-op elsewhere

        const int type = (kind == W5100SocketKind::Udp) ? SOCK_DGRAM
                                                        : SOCK_STREAM;
        const int protocol = (kind == W5100SocketKind::Udp) ? IPPROTO_UDP
                                                            : IPPROTO_TCP;
        const socket_t fd = ::socket(AF_INET, type, protocol);
        if (!isValidSocket(fd)) {
            // EMFILE / ENFILE in a guest OPEN loop: the same flood.
            const int e = lastSocketError();
            if (warned_->first(WarnedReasons::kSocket, e))
                log().warn("W5100", "socket() failed: " + socketErrorText(e) + kSaidOnce);
            return nullptr;
        }
        disableSigpipe(fd);
        // Non-blocking is mandatory: every call runs on the CPU thread under
        // stateMutex and must not wait on the network.
        if (!setNonBlocking(fd)) {
            log().warn("W5100",
                       "non-blocking mode failed: " + lastSocketErrorText());
            closeHostSocketValue(fd);   // fd is const here
            return nullptr;
        }
        // See the receive() note: off, so one datagram to a closed port stays
        // one lost datagram (SocketCompat.h, trap 7). No-op on POSIX.
        if (kind == W5100SocketKind::Udp) disableUdpConnReset(fd);

        return std::make_unique<HostSocket>(fd, kind, warned_);
#endif
    }

#if POM2_HAS_SOCKETS
private:
    /// Shared with every socket this factory opens (see WarnedReasons).
    std::shared_ptr<WarnedReasons> warned_ = std::make_shared<WarnedReasons>();
#endif
};

} // namespace

std::unique_ptr<W5100SocketFactory> makeHostW5100SocketFactory()
{
    return std::make_unique<HostFactory>();
}

void setW5100HostAccess(W5100Device& chip, bool on)
{
    chip.setSocketFactory(on ? makeHostW5100SocketFactory() : nullptr);
    chip.setNameResolver(on ? std::make_unique<W5100NameResolver>() : nullptr);
}

} // namespace pom2
