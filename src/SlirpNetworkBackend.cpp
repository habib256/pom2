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

// SlirpNetworkBackend implementation. See the header for the rationale
// and the virtual-network layout.

#include "SlirpNetworkBackend.h"

#include "Logger.h"

#ifdef POM2_HAVE_SLIRP

// libslirp's pkg-config puts `<prefix>/include/slirp` on the include path,
// so the canonical spelling is the bare <libslirp.h>. Debian/Ubuntu also
// happen to resolve <slirp/libslirp.h> because their prefix is the default
// /usr, but Homebrew's is not — hence the probe rather than either form.
#if defined(__has_include)
#  if __has_include(<libslirp.h>)
#    include <libslirp.h>
#  else
#    include <slirp/libslirp.h>
#  endif
#else
#  include <libslirp.h>
#endif

#include <arpa/inet.h>
#include <poll.h>

#include <chrono>
#include <cstring>
#include <deque>
#include <vector>

namespace pom2 {
namespace {

// libslirp calls back into us for timers. It only ever asks for a couple,
// so a flat vector of heap nodes is plenty — no need for a priority queue.
struct SlirpTimer {
    SlirpTimerCb cb        = nullptr;
    void*        cbOpaque  = nullptr;
    int64_t      expireMs  = -1;   // -1 = disarmed
    bool         dead      = false;
};

class SlirpBackend final : public NetworkBackend
{
public:
    /// Same backstop as MAME's CS8900A inbound queue
    /// ([D] `machine/cs8900a.cpp:39 @ mame0289`): drop the oldest rather than grow
    /// without bound when the guest stops draining.
    static constexpr size_t kMaxQueued = 4096;

    SlirpBackend(const std::string& hostname, const SlirpOptions& options)
        : allowHostLoopback_(options.allowHostLoopback)
    {
        SlirpConfig cfg;
        std::memset(&cfg, 0, sizeof(cfg));
        // The socket polling API arrived with libslirp 4.9 / config v6.
        // Older supported releases retain the fd API below.
#if SLIRP_CHECK_VERSION(4, 9, 0)
        cfg.version    = 6;
#else
        cfg.version    = 1;
#endif
        cfg.restricted = options.restricted ? 1 : 0;
        cfg.in_enabled = true;
        cfg.vnetwork.s_addr     = htonl(0x0A000200);  // 10.0.2.0
        cfg.vnetmask.s_addr     = htonl(0xFFFFFF00);  // /24
        cfg.vhost.s_addr        = htonl(0x0A000202);  // 10.0.2.2 gateway
        cfg.vdhcp_start.s_addr  = htonl(0x0A00020F);  // 10.0.2.15
        cfg.vnameserver.s_addr  = htonl(0x0A000203);  // 10.0.2.3
        cfg.in6_enabled = false;
        cfg.vhostname   = hostname.empty() ? nullptr : hostname.c_str();
        // MTU/MRU 0 = libslirp's defaults (1500), which is what an
        // Ethernet-attached Apple II expects.
        cfg.if_mtu = 0;
        cfg.if_mru = 0;
        // TRUE by default — see SlirpOptions::allowHostLoopback. This is the
        // one line that stops a guest with its own IP stack from reaching the
        // host's private services through the virtual router at 10.0.2.2.
        cfg.disable_host_loopback = !options.allowHostLoopback;
        cfg.enable_emu = false;

        static const SlirpCb kCallbacks = [] {
            SlirpCb cb{};
            cb.send_packet  = &SlirpBackend::cbSendPacket;
            cb.guest_error  = &SlirpBackend::cbGuestError;
            cb.clock_get_ns = &SlirpBackend::cbClockGetNs;
            cb.timer_new    = &SlirpBackend::cbTimerNew;
            cb.timer_free   = &SlirpBackend::cbTimerFree;
            cb.timer_mod    = &SlirpBackend::cbTimerMod;
            cb.notify       = &SlirpBackend::cbNotify;
#if SLIRP_CHECK_VERSION(4, 9, 0)
            cb.register_poll_socket   = &SlirpBackend::cbRegisterPollSocket;
            cb.unregister_poll_socket = &SlirpBackend::cbUnregisterPollSocket;
#else
            cb.register_poll_fd   = &SlirpBackend::cbRegisterPollFd;
            cb.unregister_poll_fd = &SlirpBackend::cbUnregisterPollFd;
#endif
            return cb;
        }();

        slirp_ = slirp_new(&cfg, &kCallbacks, this);
        if (!slirp_) {
            log().error("Slirp", "slirp_new failed — Ethernet backend unavailable");
            return;
        }
        name_ = std::string("libslirp (guest 10.0.2.15, gw 10.0.2.2, "
                            "dns 10.0.2.3") +
                (options.restricted ? ", restricted" : "") +
                (options.allowHostLoopback ? ", host loopback ALLOWED" : "") + ")";
        log().info("Slirp", "user-mode NAT up — " + name_);
    }

    ~SlirpBackend() override
    {
        if (slirp_) slirp_cleanup(slirp_);
        for (SlirpTimer* t : timers_) delete t;
    }

    bool isValid() const override { return slirp_ != nullptr; }
    std::string_view name() const override { return name_; }

    void transmit(const uint8_t* frame, int len) override
    {
        if (!slirp_ || len < kMinEthFrame || len > kMaxEthFrame) {
            ++framesDropped_;
            return;
        }
        // `cfg.disable_host_loopback` is NOT the whole fence, which is what
        // this drop is here for. libslirp's flag only refuses the ALIAS route
        // — a connection addressed to the virtual gateway 10.0.2.2, which
        // `sotranslate_out` would otherwise re-open on 127.0.0.1. A frame that
        // names 127.0.0.1 (or 0.0.0.0, which connect() resolves to loopback)
        // DIRECTLY is a plain foreign destination to slirp and it dials it,
        // flag or no flag. Measured, 2026-09-09, libslirp 4.9.3: with
        // allowHostLoopback=false a hand-built SYN to 127.0.0.1:<port> and a
        // UDP datagram to the same address both reached a host listener.
        //
        // Every raw guest path lands here — the CS8900A's TX buffer, the
        // W5100's MACRAW (a whole guest-built frame) and IPRAW (guest-chosen
        // Sn_DIPR, no checkDestination on that path) — so this is the one
        // place that closes all three.
        //
        // Two lists, because the opt-in is about ONE thing. The reserved
        // ranges (0/8, 169.254/16, 100.100.100.200, 168.63.129.16, 224/4, 240/4) are refused whatever
        // `uthernet_allow_loopback` says, exactly as W5100Device's
        // checkDestination, the built-in NAT's routeDestination and the
        // FujiNet N: device refuse them: the opt-in reads "let the guest reach
        // the host's loopback", and until 2026-12-01 it also opened link-local
        // (the cloud metadata neighbour 169.254.169.254) and multicast, on
        // every libslirp: 4.9.6's own martian filter does not cover them.
        // [C] libslirp v4.9.6 src/ip.h:245-278 (`in_martian_destination`:
        // 127/8, 0.0.0.0, 240/4 but the broadcast) and src/ip_input.c:139-143
        // — the library POM2 links, so its own code, not another emulator's.
        // Its 240/4 arms sit inside `#ifdef IN_EXPERIMENTAL` / `IN_CLASSE` /
        // `IN_BADCLASS`, so even that range depends on the host's headers;
        // framesNamesReservedRange below makes it moot.
        // Only 127/8 and the 10.0.2.3 re-dial below — the two routes onto
        // the host's own loopback — follow the opt-in.
        if (framesNamesReservedRange(frame, len)) {
            ++framesDropped_;
            if (!reservedWarned_) {
                reservedWarned_ = true;
                log().warn("Slirp",
                    "guest frame addressed to a reserved range (0/8, 169.254/16, "
                    "a cloud metadata service, multicast or broadcast) refused "
                    "(said once)");
            }
            return;
        }
        if (!allowHostLoopback_ && framesNamesHostLoopback(frame, len)) {
            ++framesDropped_;
            if (!loopbackWarned_) {
                loopbackWarned_ = true;
                log().warn("Slirp",
                    "guest frame addressed to the host's loopback refused — "
                    "set uthernet_allow_loopback to opt in (said once)");
            }
            return;
        }
        slirp_input(slirp_, frame, len);
        ++framesSent_;
    }

    static constexpr int kEthHeader = 14;

    /// The IPv4 header of `frame`, or null when it is not an IPv4 frame long
    /// enough to carry one (ARP, IPv6, a runt): the fences test IPv4
    /// destinations only.
    static const uint8_t* ipv4Header(const uint8_t* frame, int len)
    {
        if (len < kEthHeader + 20) return nullptr;
        if (frame[12] != 0x08 || frame[13] != 0x00) return nullptr;  // not IPv4
        if ((frame[kEthHeader] >> 4) != 4) return nullptr;
        return frame + kEthHeader;
    }

    /// The TCP/UDP destination port, or -1 when the frame cannot prove one:
    /// another protocol, a fragment past the first (it carries no port), or a
    /// header cut short.
    static int destinationPort(const uint8_t* ip, int len)
    {
        const uint8_t proto = ip[9];
        if (proto != 6 && proto != 17) return -1;
        const int ihl = (ip[0] & 0x0F) * 4;
        const int fragOffset = ((ip[6] & 0x1F) << 8) | ip[7];
        if (fragOffset != 0 || ihl < 20 || len < kEthHeader + ihl + 4) return -1;
        return (ip[ihl + 2] << 8) | ip[ihl + 3];
    }

    /// True when `frame` is IPv4 to a range no guest may name, opt-in or not
    /// — the same list as W5100Device's checkDestination. 0/8 is "this
    /// network", and connect(0.0.0.0) reaches 127.0.0.1; 169.254/16 is
    /// link-local, including the cloud metadata neighbours; 100.100.100.200
    /// is Alibaba's metadata service ([B] alibabacloud.com/help/en/ecs/
    /// user-guide/view-instance-metadata, read 2026-12-22 — only that /32,
    /// the rest of 100.64/10 is carrier-grade NAT); 168.63.129.16 is Azure's
    /// platform services ([B] source at routeDestination); 224/4 is multicast and
    /// 240/4 is reserved. One policy with BuiltinNatBackend's
    /// routeDestination (whose table also holds the IPv6 services; libslirp
    /// runs here with IPv6 off).
    ///
    /// One exception: the limited broadcast 255.255.255.255 to UDP port 67.
    /// That is the guest's DHCP DISCOVER / REQUEST (RFC 2131 § 4.1: a client
    /// with no address broadcasts to the server port), and libslirp answers it
    /// from its own server ([C] libslirp v4.9.6 src/udp.c:146-151
    /// `udp_input`: port BOOTP_SERVER to the
    /// gateway or to 0xffffffff goes to bootp_input) — nothing leaves the
    /// process. DHCP needs no multicast, and
    /// a renewal is unicast to the server at 10.0.2.2. ARP is not IP and never
    /// reaches this test.
    static bool framesNamesReservedRange(const uint8_t* frame, int len)
    {
        const uint8_t* ip = ipv4Header(frame, len);
        if (!ip) return false;
        const uint8_t* d = ip + 16;                                 // dst IP
        if (d[0] == 0) return true;
        if (d[0] == 169 && d[1] == 254) return true;
        if (d[0] == 100 && d[1] == 100 && d[2] == 100 && d[3] == 200) return true;
        if (d[0] == 168 && d[1] == 63 && d[2] == 129 && d[3] == 16) return true;
        if (d[0] == 255 && d[1] == 255 && d[2] == 255 && d[3] == 255)
            return !(ip[9] == 17 && destinationPort(ip, len) == 67);
        return (d[0] & 0xE0) == 0xE0;                    // 224/4 and 240/4
    }

    /// True when `frame` is IPv4 to the HOST's loopback, the one thing
    /// `uthernet_allow_loopback` opts in to: 127/8 named directly (the host's
    /// own services, POM2's AI control server among them), or the virtual DNS
    /// server on anything but port 53 (below).
    static bool framesNamesHostLoopback(const uint8_t* frame, int len)
    {
        const uint8_t* ip = ipv4Header(frame, len);
        if (!ip) return false;
        const uint8_t* d = ip + 16;                                 // dst IP
        if (d[0] == 127) return true;
        // The virtual DNS server 10.0.2.3: libslirp 4.1 and 4.2 re-dial a
        // connection to it on the HOST's resolver, keeping the guest's port —
        // and that resolver is 127.0.0.1 under dnsmasq / unbound / several
        // VPN clients, so 10.0.2.3:6503 would reach POM2's own AI server.
        // [D] libslirp src/socket.c `sotranslate_out4`: v4.2.0 has no port
        // test; from v4.3.0 (also read at 4.6.1, 4.9.3) only port 53 goes
        // through. This drop is for the older library. Only port 53 is DNS; a
        // fragment past the first carries no port, so it cannot prove it is
        // DNS either (bug hunt 2026-10-16).
        if (d[0] == 10 && d[1] == 0 && d[2] == 2 && d[3] == 3) {
            const uint8_t proto = ip[9];
            if (proto != 6 && proto != 17) return false;          // ICMP etc.
            return destinationPort(ip, len) != 53;
        }
        return false;
    }

    int receive(uint8_t* buf, int cap) override
    {
        if (rxQueue_.empty()) return 0;
        const std::vector<uint8_t>& f = rxQueue_.front();
        const int n = static_cast<int>(f.size());
        if (n > cap) { rxQueue_.pop_front(); ++framesDropped_; return 0; }
        std::memcpy(buf, f.data(), static_cast<size_t>(n));
        rxQueue_.pop_front();
        ++framesReceived_;
        return n;
    }

    void poll() override
    {
        if (!slirp_) return;

        // Fire any timer whose deadline has passed. libslirp arms these
        // for its own retransmit / RA housekeeping.
        const int64_t nowMs = nowNs() / 1000000;
        for (size_t i = 0; i < timers_.size(); ++i) {
            SlirpTimer* t = timers_[i];
            if (t->dead || t->expireMs < 0 || t->expireMs > nowMs) continue;
            t->expireMs = -1;
            if (t->cb) t->cb(t->cbOpaque);
        }
        reapDeadTimers();

        // One non-blocking poll round: slirp tells us which fds it cares
        // about (fill), we poll them with a zero timeout, then hand the
        // results back (poll). Zero timeout is mandatory — this runs on
        // the CPU thread under stateMutex.
        pollFds_.clear();
        uint32_t timeoutMs = 0;
#if SLIRP_CHECK_VERSION(4, 9, 0)
        slirp_pollfds_fill_socket(slirp_, &timeoutMs,
                                  &SlirpBackend::cbAddPollSocket, this);
#else
        slirp_pollfds_fill(slirp_, &timeoutMs, &SlirpBackend::cbAddPollFd, this);
#endif

        int rc = 0;
        if (!pollFds_.empty())
            rc = ::poll(pollFds_.data(), pollFds_.size(), 0);

        slirp_pollfds_poll(slirp_, rc < 0 ? 1 : 0, &SlirpBackend::cbGetREvents, this);
    }

    /// libslirp answers ARP only for the gateway, the DNS address and
    /// guestfwd addresses, with 52:55:<ip> ([C] libslirp v4.9.6
    /// src/slirp.c:83, :1234-1254). For any other address this synthesises
    /// the same form; slirp_input never checks the destination MAC
    /// (slirp.c:1278-1312), so the frame is taken either way.
    bool resolveMac(uint32_t ipv4NetworkOrder, MacAddress& out) override
    {
        if (!slirp_) return false;
        const uint8_t* ip = reinterpret_cast<const uint8_t*>(&ipv4NetworkOrder);
        out.b[0] = 0x52; out.b[1] = 0x55;
        out.b[2] = ip[0]; out.b[3] = ip[1]; out.b[4] = ip[2]; out.b[5] = ip[3];
        return true;
    }

private:
    static int64_t nowNs()
    {
        using namespace std::chrono;
        return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
    }

    void reapDeadTimers()
    {
        for (size_t i = 0; i < timers_.size();) {
            if (timers_[i]->dead) {
                delete timers_[i];
                timers_[i] = timers_.back();
                timers_.pop_back();
            } else {
                ++i;
            }
        }
    }

    // ── libslirp callbacks ────────────────────────────────────────────
    // All take the `opaque` we passed to slirp_new — i.e. `this`.

    static ssize_t cbSendPacket(const void* buf, size_t len, void* opaque)
    {
        auto* self = static_cast<SlirpBackend*>(opaque);
        if (len < static_cast<size_t>(kMinEthFrame) ||
            len > static_cast<size_t>(kMaxEthFrame)) {
            ++self->framesDropped_;
            return static_cast<ssize_t>(len);   // consumed-and-dropped, not an error
        }
        if (self->rxQueue_.size() >= kMaxQueued) {
            self->rxQueue_.pop_front();
            ++self->framesDropped_;
        }
        const auto* p = static_cast<const uint8_t*>(buf);
        self->rxQueue_.emplace_back(p, p + len);
        // On a wire every frame is padded to the 60-byte minimum, and the
        // CS8900A filters anything shorter as a runt unless RxCTL.RuntA is
        // set — no ip65/Contiki driver sets it. A libslirp that hands over
        // unpadded frames (a pure ACK is 54 bytes, a SYN-ACK 58) would stop
        // TCP at the handshake through an Uthernet I. 4.9.3 pads already;
        // older builds may not, and QEMU pads here for the same reason
        // (net/slirp.c eth_pad_short_frame).
        constexpr size_t kMinWireFrame = 60;
        if (self->rxQueue_.back().size() < kMinWireFrame)
            self->rxQueue_.back().resize(kMinWireFrame, 0);
        return static_cast<ssize_t>(len);
    }

    static void cbGuestError(const char* msg, void* /*opaque*/)
    {
        log().warn("Slirp", msg ? msg : "(guest error)");
    }

    static int64_t cbClockGetNs(void* /*opaque*/) { return nowNs(); }

    static void* cbTimerNew(SlirpTimerCb cb, void* cbOpaque, void* opaque)
    {
        auto* self = static_cast<SlirpBackend*>(opaque);
        auto* t = new SlirpTimer{ cb, cbOpaque, -1, false };
        self->timers_.push_back(t);
        return t;
    }

    static void cbTimerFree(void* timer, void* /*opaque*/)
    {
        // Deferred: timer_free can be called from inside a timer
        // callback, so we must not delete out from under poll()'s loop.
        if (auto* t = static_cast<SlirpTimer*>(timer)) t->dead = true;
    }

    static void cbTimerMod(void* timer, int64_t expireTimeMs, void* /*opaque*/)
    {
        if (auto* t = static_cast<SlirpTimer*>(timer)) t->expireMs = expireTimeMs;
    }

#if SLIRP_CHECK_VERSION(4, 9, 0)
    static void cbRegisterPollSocket(slirp_os_socket /*fd*/, void* /*opaque*/) {}
    static void cbUnregisterPollSocket(slirp_os_socket /*fd*/, void* /*opaque*/) {}
#else
    static void cbRegisterPollFd(int /*fd*/, void* /*opaque*/) {}
    static void cbUnregisterPollFd(int /*fd*/, void* /*opaque*/) {}
#endif
    static void cbNotify(void* /*opaque*/) {}

    static int addPollFd(int fd, int events, void* opaque)
    {
        auto* self = static_cast<SlirpBackend*>(opaque);
        pollfd p{};
        p.fd = fd;
        p.events = 0;
        if (events & SLIRP_POLL_IN)  p.events |= POLLIN;
        if (events & SLIRP_POLL_OUT) p.events |= POLLOUT;
        if (events & SLIRP_POLL_PRI) p.events |= POLLPRI;
        if (events & SLIRP_POLL_ERR) p.events |= POLLERR;
        if (events & SLIRP_POLL_HUP) p.events |= POLLHUP;
        self->pollFds_.push_back(p);
        return static_cast<int>(self->pollFds_.size()) - 1;
    }

#if SLIRP_CHECK_VERSION(4, 9, 0)
    static int cbAddPollSocket(slirp_os_socket fd, int events, void* opaque)
    {
        return addPollFd(fd, events, opaque);
    }
#else
    static int cbAddPollFd(int fd, int events, void* opaque)
    {
        return addPollFd(fd, events, opaque);
    }
#endif

    static int cbGetREvents(int idx, void* opaque)
    {
        auto* self = static_cast<SlirpBackend*>(opaque);
        if (idx < 0 || static_cast<size_t>(idx) >= self->pollFds_.size()) return 0;
        const short r = self->pollFds_[static_cast<size_t>(idx)].revents;
        int events = 0;
        if (r & POLLIN)  events |= SLIRP_POLL_IN;
        if (r & POLLOUT) events |= SLIRP_POLL_OUT;
        if (r & POLLPRI) events |= SLIRP_POLL_PRI;
        if (r & POLLERR) events |= SLIRP_POLL_ERR;
        if (r & POLLHUP) events |= SLIRP_POLL_HUP;
        return events;
    }

    Slirp*                           slirp_ = nullptr;
    bool                             allowHostLoopback_ = false;
    bool                             loopbackWarned_    = false;
    bool                             reservedWarned_    = false;
    std::string                      name_  = "libslirp (down)";
    std::deque<std::vector<uint8_t>> rxQueue_;
    std::vector<pollfd>              pollFds_;
    std::vector<SlirpTimer*>         timers_;
};

} // namespace

bool slirpAvailable() { return true; }

std::unique_ptr<NetworkBackend> makeSlirpBackend(const std::string& hostname,
                                                 const SlirpOptions& options)
{
    auto b = std::make_unique<SlirpBackend>(hostname, options);
    if (!b->isValid()) return nullptr;
    return b;
}

} // namespace pom2

#else  // !POM2_HAVE_SLIRP

namespace pom2 {

bool slirpAvailable() { return false; }

std::unique_ptr<NetworkBackend> makeSlirpBackend(const std::string&,
                                                 const SlirpOptions&)
{
    return nullptr;
}

} // namespace pom2

#endif // POM2_HAVE_SLIRP
