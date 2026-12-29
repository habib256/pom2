// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "adtpro/AdtUdpLink.h"

#include "SocketCompat.h"

#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

namespace pom2 {

AdtUdpLink::AdtUdpLink(const Config& config) : config_(config) {}

AdtUdpLink::~AdtUdpLink() { close(); }

AdtUdpLink::Status AdtUdpLink::status() const
{
    std::lock_guard<std::mutex> lk(mutex_);
    return status_;
}

#if POM2_HAS_SOCKETS

namespace {

std::string endpointText(uint32_t ipHostOrder, uint16_t port)
{
    return std::to_string(ipHostOrder >> 24) + "." + std::to_string((ipHostOrder >> 16) & 0xFF) + "." +
           std::to_string((ipHostOrder >> 8) & 0xFF) + "." + std::to_string(ipHostOrder & 0xFF) + ":" +
           std::to_string(port);
}

} // namespace

bool AdtUdpLink::open(std::string& error, const AdtEngine::Log& log)
{
    close();
    log_ = log;
    ensureSocketStack();
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_port = htons(config_.port);
    if (::inet_pton(AF_INET, config_.bindAddress.c_str(), &local.sin_addr) != 1) {
        error = "not an IPv4 address: " + config_.bindAddress;
        return false;
    }
    socket_t s = ::socket(AF_INET, kSockDgram, kIpProtoUdp);
    if (!isValidSocket(s)) {
        error = "could not create a UDP socket: " + lastSocketErrorText();
        return false;
    }
    // No SO_REUSEADDR: two servers on one port would each take some of the
    // client's datagrams. A port in use is an error the user is told.
    (void)disableUdpConnReset(s);
    if (::bind(s, reinterpret_cast<const sockaddr*>(&local), sizeof local) != 0) {
        error = "could not bind UDP " + config_.bindAddress + ":" + std::to_string(config_.port) +
                ": " + lastSocketErrorText();
        closeHostSocket(s);
        return false;
    }
    (void)setNonBlocking(s);
    sockaddr_in bound{};
    socklen_c len = sizeof bound;
    uint16_t port = config_.port;
    if (::getsockname(s, reinterpret_cast<sockaddr*>(&bound), &len) == 0) port = ntohs(bound.sin_port);
    socket_ = static_cast<std::intptr_t>(s);
    peerIp_ = 0;
    peerPort_ = 0;
    peerSilence_ = 0.0;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        status_ = Status{};
        status_.bound = true;
        status_.port = port;
        status_.address = config_.bindAddress + ":" + std::to_string(port);
    }
    if (log_)
        log_("serving on UDP " + config_.bindAddress + ":" + std::to_string(port) +
             (config_.privatePeersOnly ? " (private addresses only)" : ""));
    return true;
}

void AdtUdpLink::close()
{
    if (socket_ >= 0) {
        socket_t s = static_cast<socket_t>(socket_);
        closeHostSocket(s);
    }
    socket_ = -1;
    std::lock_guard<std::mutex> lk(mutex_);
    status_.bound = false;
}

bool AdtUdpLink::pump(AdtEngine& engine, double seconds, const std::atomic<bool>& stop,
                      std::string& error)
{
    if (socket_ < 0) {
        error = "the UDP socket is not open";
        return false;
    }
    const socket_t s = static_cast<socket_t>(socket_);
    const auto entered = std::chrono::steady_clock::now();
    peerSilence_ += seconds;

    // Wait only when the engine owes nothing: an answer its worker is
    // preparing is looked for again a millisecond later, not five.
    const WaitResult ready = waitSocket(s, SocketWait::Read, engine.quiet() ? kWaitMs : 1);
    if (ready == WaitResult::Failed) {
        error = "the UDP socket failed: " + lastSocketErrorText();
        return false;
    }
    uint64_t in = 0, refused = 0;
    std::string newPeer;
    if (ready == WaitResult::Ready) {
        uint8_t buf[2048];
        // A bounded batch, so a flood cannot keep this thread from its
        // stop flag.
        for (int i = 0; i < 16 && !stop.load(std::memory_order_relaxed); ++i) {
            sockaddr_in from{};
            socklen_c fromLen = sizeof from;
#ifdef _WIN32
            const iolen_t n = ::recvfrom(s, reinterpret_cast<char*>(buf), static_cast<int>(sizeof buf), 0,
                                         reinterpret_cast<sockaddr*>(&from), &fromLen);
#else
            const iolen_t n = ::recvfrom(s, buf, sizeof buf, 0,
                                         reinterpret_cast<sockaddr*>(&from), &fromLen);
#endif
            if (n < 0) {
                const int e = lastSocketError();
                if (errWouldBlock(e) || errInterrupted(e) || errDatagramDiscard(e)) break;
                error = "the UDP socket failed: " + socketErrorText(e);
                return false;
            }
            const uint32_t ip = ntohl(from.sin_addr.s_addr);
            const uint16_t port = ntohs(from.sin_port);
            if (config_.privatePeersOnly && !adtudp::isPrivateAddress(ip)) { ++refused; continue; }
            if (peerIp_ != 0 && (ip != peerIp_ || port != peerPort_) && peerSilence_ < kPeerHoldSeconds) {
                ++refused;
                continue;
            }
            if (ip != peerIp_ || port != peerPort_) {
                peerIp_ = ip;
                peerPort_ = port;
                newPeer = endpointText(ip, port);
            }
            peerSilence_ = 0.0;
            ++in;
            if (n > 0) engine.feed(buf, static_cast<std::size_t>(n));
        }
    }

    // Everything the engine has is ONE reply: the protocol is request and
    // answer, and each answer is queued whole (AdtEngine::sendLocked).
    // The time told is THIS call's, up to here, and not `seconds`, the one
    // before's: a stall in the wait above is then in the interval that brought
    // the datagram, instead of being charged to it one call later, as silence
    // (AdtEngine::take). What the send below takes is not counted.
    const double elapsed =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - entered).count();
    std::vector<uint8_t> out;
    engine.take(out, 1u << 16, elapsed);
    uint64_t sent = 0, truncated = 0;
    if (!out.empty() && peerIp_ != 0) {
        bool cut = false;
        const std::vector<uint8_t> datagram =
            adtudp::replyDatagram(number_.next(), out.data(), out.size(), &cut);
        if (cut) ++truncated;
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(peerPort_);
        to.sin_addr.s_addr = htonl(peerIp_);
        const iolen_t n = sendToSocket(s, datagram.data(), datagram.size(),
                                       reinterpret_cast<const sockaddr*>(&to), sizeof to);
        if (n < 0) {
            const int e = lastSocketError();
            // A datagram the stack would not take is a datagram lost: the
            // client asks again. Anything else is the socket gone.
            if (!errWouldBlock(e) && !errInterrupted(e) && !errDatagramSendDiscard(e)) {
                error = "the UDP socket failed: " + socketErrorText(e);
                return false;
            }
        } else {
            ++sent;
        }
    }

    if (in || refused || sent || truncated || !newPeer.empty()) {
        std::lock_guard<std::mutex> lk(mutex_);
        status_.datagramsIn += in;
        status_.datagramsOut += sent;
        status_.refused += refused;
        status_.truncated += truncated;
        if (!newPeer.empty()) status_.peer = newPeer;
    }
    if (!newPeer.empty() && log_) log_("client at " + newPeer);
    if (truncated && log_) log_("a reply did not fit one 1500-byte datagram and was cut");
    return true;
}

#else  // no sockets in this build (the browser)

bool AdtUdpLink::open(std::string& error, const AdtEngine::Log&)
{
    error = "not available in this build: no sockets";
    return false;
}
void AdtUdpLink::close() {}
bool AdtUdpLink::pump(AdtEngine&, double, const std::atomic<bool>&, std::string& error)
{
    error = "not available in this build: no sockets";
    return false;
}

#endif

} // namespace pom2
