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

// Moved out of SuperSerialCard, not rewritten. Two disciplines in here are
// load-bearing and were each fixed after a real failure — the join-before-
// reassign in start() and the shutdown()-without-close() in stop(). Both are
// commented at their site; neither is incidental.

#include "SuperSerialTcpTransport.h"

#include "AiControlServer.h"   // lastListenPort(): the AI server's live port
#include "HayesModem.h"
#include "Logger.h"
#include "SocketCompat.h"
#include "SocketUtil.h"
#include "SpTransport.h"    // SpTcpTransport::kDefaultPort, a fenced port
#include "SuperSerialCard.h"
#include "SuperSerialTransport.h"
#include "ThreadGuard.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace pom2 {
namespace {

/// The graceful close's bound: the AI control server's (kCloseDrainMs there).
[[maybe_unused]] constexpr int kCloseDrainMs = 200;

/// "POST /path HTTP/1.1", "GET /…", "OPTIONS * …": the first bytes of a
/// request, whatever of it fits the first chunk.
bool looksLikeHttpRequest(const uint8_t* data, size_t n)
{
    const std::string head(reinterpret_cast<const char*>(data), n);
    size_t m = 0;
    while (m < head.size() && head[m] >= 'A' && head[m] <= 'Z') ++m;
    if (m < 3 || m + 1 >= head.size() || head[m] != ' ') return false;
    const std::string line = head.substr(0, head.find('\r'));
    return line.find(" HTTP/1.") != std::string::npos ||
           (line.size() == head.size() && n == 256);     // a longer line than one chunk
}

class TcpTransport final : public SuperSerialTransport
{
public:
#if POM2_HAS_SOCKETS
    TcpTransport(SuperSerialCard& card, int slot, bool modem, const std::string& host,
                 HayesDialFence fence)
        : hayes_(modem), host_(host), card_(card), slot_(slot), fence_(std::move(fence)) {}
#else
    TcpTransport(SuperSerialCard&, int, bool, const std::string&, HayesDialFence) {}
#endif

    ~TcpTransport() override { stop(); }

    bool start(uint16_t newPort) override
    {
#if !POM2_HAS_SOCKETS
        // No BSD sockets in the browser — the telnet bridge is unavailable.
        port_ = newPort;
        log().info("SSC", "telnet listener disabled in WASM build");
        return false;
#else
        if (listening_ && newPort == port_ && worker_.joinable()) return true;

        // Tear down any previous listener. This also covers a worker that
        // exited on its own (listen-socket error): it clears `listening_` on
        // its way out, but the dead std::thread must still be join()ed here —
        // assigning a new thread over a joinable member calls std::terminate —
        // and the stale listen fd must be closed before we bind a fresh one.
        // stop() is a no-op when nothing is live.
        stop();

        port_ = newPort;
        ensureSocketStack();     // Winsock needs WSAStartup; no-op elsewhere

        if (hayes_) {
            if (!port_ || !HayesModem(host_).validHost()) return false;
            stopRequested_ = false;
            listening_ = true;
            if (startGuardedThread(worker_, "Hayes", [this] { const End end{*this}; runModem(); })) return true;
            listening_ = false;
            return false;
        }

        const socket_t lfd = ::socket(AF_INET, SOCK_STREAM, 0);
        listenFd_ = lfd;
        if (!isValidSocket(lfd)) {
            log().warn("SSC", "socket() failed: " + lastSocketErrorText());
            return false;
        }
        // Re-bind after our own TIME_WAIT, but never let a second live process
        // steal the telnet port — the two are the SAME option on POSIX and
        // opposite ones on Winsock. SocketCompat.h, trap 6.
        setListenerBindPolicy(lfd);

        sockaddr_in addr{};
        addr.sin_family      = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port        = htons(port_);
        if (::bind(lfd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            log().warn("SSC", "bind 127.0.0.1:" + std::to_string(port_) +
                                  " failed: " + lastSocketErrorText());
            closeHostSocketValue(lfd);
            listenFd_ = kInvalidSocket;
            return false;
        }
        if (::listen(lfd, 1) != 0) {
            log().warn("SSC", "listen() failed: " + lastSocketErrorText());
            closeHostSocketValue(lfd);
            listenFd_ = kInvalidSocket;
            return false;
        }

        stopRequested_ = false;
        listening_     = true;
        // guardedThread, not std::thread: an exception escaping a thread
        // callable calls std::terminate with no log line — a crash nobody can
        // report or diagnose (CLAUDE.md, exception barrier).
        if (!startGuardedThread(worker_, "SSC", [this] { const End end{*this}; runWorker(); })) {
            listening_ = false;
            closeHostSocketValue(listenFd_.exchange(kInvalidSocket));
            return false;
        }
        log().info("SSC", "listening on 127.0.0.1:" + std::to_string(port_) +
                              " (telnet to connect to slot " +
                              std::to_string(slot_) + ")");
        return true;
#endif
    }

    void stop() override
    {
#if !POM2_HAS_SOCKETS
        listening_ = false;
        return;
#else
        if (!listening_ && !worker_.joinable()) return;
        stopRequested_ = true;
        // Wake the worker out of recv()/accept() WITHOUT close()-ing the fds
        // under it: close + recv on the same fd from two threads is a
        // use-after-close / fd-recycle hazard. shutdown() only half-closes.
        // The actual close() of the client fd is the worker's job, on its exit
        // path; the listen fd is closed here only AFTER join(), so nothing can
        // recv()/accept() a recycled descriptor.
        {
            std::lock_guard<std::mutex> life(fdLifeMtx_);
            shutdownBoth(clientFd_.load());
            shutdownBoth(listenFd_.load());
        }
        if (worker_.joinable()) worker_.join();
        {
            std::lock_guard<std::mutex> life(fdLifeMtx_);
            closeHostSocketValue(listenFd_.exchange(kInvalidSocket));
            // The worker closed the client fd on exit; exchange makes this a
            // no-op rather than a double close.
            closeHostSocketValue(clientFd_.exchange(kInvalidSocket));
        }
        listening_ = false;
#endif
    }

    bool isHayes() const override { return hayes_; }
#if POM2_HAS_SOCKETS
    std::string hayesHost() const override { return hayes_ ? host_ : std::string{}; }
#endif
    bool isListening() const override { return listening_; }
    uint16_t port() const override { return port_; }

private:
#if POM2_HAS_SOCKETS
    void closeClient()
    {
        // exchange() guarantees exactly one close even from two paths.
        std::lock_guard<std::mutex> life(fdLifeMtx_);
        const socket_t fd = clientFd_.exchange(kInvalidSocket);
        if (isValidSocket(fd)) {
            shutdownBoth(fd);
            closeHostSocketValue(fd);
        }
    }

    /// What a worker leaves behind on EVERY exit, one by exception included:
    /// `listening_` still set made start() answer "already listening" for a
    /// thread that was gone, with the caller still connected.
    struct End {
        TcpTransport& t;
        ~End()
        {
            if (isValidSocket(t.clientFd_)) {
                t.closeClient();
                t.card_.onTransportDisconnected();
            }
            if (t.hayes_) t.card_.forceModemCarrier(false);
            t.listening_ = false;
        }
    };

    void runModem()
    {
        HayesModem modem(host_);
        card_.forceModemCarrier(modem.forceCarrier);
        auto drops = card_.dtrDrops();
        std::vector<uint8_t> batch, pending;
        std::vector<double> stamps;
        auto reply = [&](const std::string& msg) {
            card_.deliverTransportBytes(reinterpret_cast<const uint8_t*>(msg.data()),msg.size(),false);
        };
        auto hang = [&] {
            if (isValidSocket(clientFd_)) {
                closeClient();
                card_.onTransportDisconnected();
            }
            pending.clear();
            modem.plus = 0;
            modem.data = false;
        };
        auto dial = [&] {
            addrinfo* addresses = nullptr;
            if (!resolveBounded(modem.destination, std::to_string(port_), 1500, &addresses))
                return false;
            // The connect's own timeout is the real network's: host time.
            using Host = std::chrono::steady_clock;
            const auto deadline = Host::now() + std::chrono::seconds(4);
            std::vector<uint16_t> own = fence_.ownPorts;
            if (own.empty())
                own = { AiControlServer::kDefaultPort, SuperSerialCard::kDefaultPort,
                        SpTcpTransport::kDefaultPort };
            if (const uint16_t live = AiControlServer::lastListenPort().load()) own.push_back(live);
            socket_t fd = kInvalidSocket;
            for (auto* a = addresses; a && !stopRequested_; a = a->ai_next) {
                if (!hayesMayDial(a->ai_addr, a->ai_addrlen, port_, own, fence_.allowLoopback)) {
                    log().warn("SSC", "Hayes modem: refused to dial POM2's own listener on port " +
                                          std::to_string(port_) +
                                          " on this host's loopback (uthernet_allow_loopback opts in)");
                    continue;
                }
                const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                    deadline - Host::now()).count();
                if (left <= 0 || connectBounded(a, int(left), fd, &stopRequested_)) break;
            }
            ::freeaddrinfo(addresses);
            if (!isValidSocket(fd)) return false;
            clientFd_ = fd;
            card_.onTransportConnected();
            return true;
        };
        while (!stopRequested_) {
            const auto current = card_.dtrDrops();
            // &D2: [B] Hayes 44-012 Technical Reference (1993) p. 1-18, DTR
            // ON-to-OFF effect "H": hang up, "issue an OK result code", idle.
            if (drops != current && modem.hangOnDtr && isValidSocket(clientFd_)) {
                hang();
                modem.result(0, reply);
            }
            drops = current;
            if (pending.empty()) {
                batch.clear();
                stamps.clear();
                card_.drainTransportTx(batch,!modem.data,&stamps);
                for (size_t i = 0; i < batch.size(); ++i) {
                    const uint8_t byte = batch[i];
                    // A telnet answer the guest never wrote: straight to the
                    // line, outside the escape guard.
                    if (i >= stamps.size() || std::isnan(stamps[i])) {
                        if (modem.data) pending.push_back(byte);
                        continue;
                    }
                    modem.feed(byte,stamps[i],port_,isValidSocket(clientFd_),reply,dial,hang,
                               [&](uint8_t b) { pending.push_back(b); });
                    if ((byte & 0x7F) == 13) card_.forceModemCarrier(modem.forceCarrier);
                }
            }
            // The trailing guard, in the machine's time: `now` is read
            // BEFORE the ring's next stamp, so a byte the guest writes in
            // between carries a stamp at or after `now` and cannot be one
            // the guard should have seen.
            const double now = card_.lineSeconds();
            modem.tick(now, card_.nextTxStamp(), reply, [&](uint8_t b) { pending.push_back(b); });
            if (isValidSocket(clientFd_) && modem.data) {
                uint8_t buf[512];
                const auto n = recvSocket(clientFd_,buf,sizeof buf);
                if (n>0) {
                    const auto len = card_.rawMode() ? size_t(n) : card_.processTransportTextRx(buf,size_t(n));
                    card_.deliverTransportBytes(buf,len,false);
                } else if (!n || !errWouldBlock(lastSocketError())) {
                    hang();
                    modem.result(3, reply);   // Q1: silent, as every result code
                }
            }
            if (!pending.empty() && isValidSocket(clientFd_)) {
                auto n = sendNoSignal(clientFd_,pending.data(),pending.size());
                if (n>0) pending.erase(pending.begin(),pending.begin()+n);
                else if (n<0 && !errWouldBlock(lastSocketError())) {
                    hang();
                    modem.result(3, reply);   // Q1: silent, as every result code
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        hang();
    }

    void runWorker()
    {
        while (!stopRequested_) {
            sockaddr_in peer{};
            socket_t fd = kInvalidSocket;
            const auto pa = pollAcceptOnce(listenFd_.load(), 200, fd, peer);
            if (pa == PollAccept::Retry)    continue;
            if (pa == PollAccept::Shutdown) break;

            disableSigpipe(fd);
            setSockOptInt(fd, IPPROTO_TCP, TCP_NODELAY, 1);
            setNonBlocking(fd);

            {
                std::lock_guard<std::mutex> life(fdLifeMtx_);
                if (stopRequested_) {
                    closeHostSocketValue(fd);
                    break;
                }
                clientFd_ = fd;
            }
            card_.onTransportConnected();
            log().info("SSC", std::string("client connected from ") +
                                  peerAddressText(peer));

            std::vector<uint8_t> pendingOut;
            uint8_t scratch[256];
            bool first = true;
            while (!stopRequested_ && isValidSocket(clientFd_.load())) {
                const bool raw = card_.rawMode();

                const iolen_t got =
                    recvSocket(clientFd_, scratch, sizeof(scratch));
                if (got > 0) {
                    size_t n = static_cast<size_t>(got);
                    // A web page can reach 127.0.0.1, and in text mode what
                    // arrives is typed on the guest's keyboard: its request
                    // is not a caller. (A person types one key at a time.)
                    // Raw mode types nothing: a guest may serve HTTP itself.
                    if (first && !raw && looksLikeHttpRequest(scratch, n)) {
                        log().warn("SSC", "refused a web request on the telnet listener");
                        break;
                    }
                    first = false;
                    // Raw mode skips filtering entirely — that IS raw mode.
                    if (!raw) n = card_.processTransportTextRx(scratch, n);
                    card_.deliverTransportBytes(scratch, n, !raw);
                } else if (got == 0) {
                    log().info("SSC", "client disconnected");
                    break;
                } else if (!errWouldBlock(lastSocketError())) {
                    log().info("SSC", "recv error: " + lastSocketErrorText());
                    break;
                }

                // Only refill once the previous batch is on the wire: the
                // pacing budget accrues against wall time, and taking more
                // before the last write drained would burst past the rate.
                if (pendingOut.empty()) (void)card_.drainTransportTx(pendingOut);

                if (!pendingOut.empty() && isValidSocket(clientFd_.load())) {
                    const iolen_t sent = sendNoSignal(
                        clientFd_, pendingOut.data(), pendingOut.size());
                    const int sendErr = (sent < 0) ? lastSocketError() : 0;
                    if (sent > 0) {
                        pendingOut.erase(pendingOut.begin(),
                                         pendingOut.begin() + sent);
                    } else if (sent < 0 && (errWouldBlock(sendErr) ||
                                            errInterrupted(sendErr))) {
                        // Retry next tick with the batch intact.
                    } else {
                        log().info("SSC",
                                   "send error: " + socketErrorText(sendErr));
                        break;
                    }
                }

                std::this_thread::sleep_for(std::chrono::microseconds(2000));
            }
            // Graceful close, as the AI control server's (SocketUtil.h): our
            // FIN, then the peer's unread bytes until its own, bounded. On
            // Winsock the listener is SO_EXCLUSIVEADDRUSE and cannot be bound
            // again while a connection it accepted is still active; and
            // unread bytes (a refused web request) turned close() into a
            // reset. This worker's thread, never the CPU's; stop() has shut
            // the socket down already when it is the one ending the client,
            // so the drain then returns at once.
            if (!stopRequested_) finishSendingAndDrain(clientFd_.load(), kCloseDrainMs);
            closeClient();
            card_.onTransportDisconnected();
        }
    }
#endif // POM2_HAS_SOCKETS

    bool hayes_ = false;
    uint16_t         port_ = 0;
    std::atomic<bool> listening_{ false };
#if POM2_HAS_SOCKETS
    const std::string host_;
    SuperSerialCard& card_;
    int              slot_ = 0;
    const HayesDialFence fence_;
    std::atomic<bool> stopRequested_{ false };
    // Atomic so stop() can shutdown() these to wake the worker, while the
    // worker remains the sole closer of the client fd.
    std::atomic<socket_t> listenFd_{ kInvalidSocket };
    std::atomic<socket_t> clientFd_{ kInvalidSocket };
    std::mutex            fdLifeMtx_;
    std::thread           worker_;
#endif
};

} // namespace

std::unique_ptr<SuperSerialTransport>
makeSuperSerialTcpTransport(SuperSerialCard& card, int slot, bool hayes, const std::string& host,
                            HayesDialFence fence)
{
    return std::make_unique<TcpTransport>(card, slot, hayes, host, std::move(fence));
}

bool hayesMayDial(const void* sockaddrBytes, std::size_t len, uint16_t port,
                  const std::vector<uint16_t>& ownPorts, bool allowLoopback)
{
    if (allowLoopback) return true;
    if (std::find(ownPorts.begin(), ownPorts.end(), port) == ownPorts.end()) return true;
#if POM2_HAS_SOCKETS
    if (sockaddrBytes && len >= sizeof(sockaddr_in)) {
        sockaddr_in in{};
        std::memcpy(&in, sockaddrBytes, sizeof in);
        if (in.sin_family == AF_INET) {
            const uint8_t first = static_cast<uint8_t>(ntohl(in.sin_addr.s_addr) >> 24);
            // 127/8 is loopback; 0/8 ("this host") connects to it as well.
            return first != 127 && first != 0;
        }
    }
#else
    (void)sockaddrBytes; (void)len;
#endif
    // Another family on one of POM2's ports: not provably off this host.
    return false;
}

} // namespace pom2
