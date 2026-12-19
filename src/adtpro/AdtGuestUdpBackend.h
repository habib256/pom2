// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AdtGuestUdpBackend — the ADTPro Server for the Apple II INSIDE POM2 over
// its Uthernet card: a virtual host on the emulated Ethernet, at
// 10.0.2.65, UDP port 6502, answered by an AdtEngine in this process.
//
// WHY NOT THE HOST'S SOCKET. POM2's UDP server (AdtUdpLink.h) is a host
// socket, and the guest is inside the loopback perimeter (CLAUDE.md): the
// built-in NAT refuses 127/8 and does not alias its gateway to the host's
// loopback (`nat::routeDestination`), slirp is opened with the same refusal,
// so an emulated Apple II reaches a server on 127.0.0.1 only if the user
// opted out of the fence for everything (`uthernet_allow_loopback`), or if
// the server is bound to a LAN address and so offered to the whole network.
// This backend needs neither: it stands in front of whatever transport the
// card has (`inner`: the NAT, slirp, loopback, none), takes the frames
// addressed to its own virtual host and passes every other frame through
// untouched. No host socket is opened and the fence is not touched — the
// service is the engine and nothing else, behind the engine's own fence
// (one path component under the served folder: AdtEngine.h).
//
// WHAT IT ANSWERS: ARP for 10.0.2.65 ([B] RFC 826), and UDP datagrams to
// 10.0.2.65:6502 ([B] RFC 768, 791), in the format of AdtUdpEnvelope.h.
// Anything else sent to 10.0.2.65 is dropped. The reply goes to the MAC,
// address and port the last datagram came from, as ADTPro's server answers
// ([D] UDPTransport.java:222-225 @ 3580637b).
//
// WHO REACHES IT: a client that builds Ethernet frames — an Uthernet I
// (CS8900A) always, an Uthernet II (W5100) in MACRAW mode, which is how
// ADTPro's client drives it (observed: `adt_ethernet_guest` runs ADTPro
// 2.1.0's client on both cards; its IP stack is a binary library in ADTPro's
// tree, not read). ADTPro's VSDrive driver for the Uthernet II
// (`drive2/w5100init.asm` @ 3580637b) uses the W5100's own UDP socket
// instead, which POM2 maps to a host socket (W5100Device.h) and which
// therefore never comes through here: that driver reaches AdtUdpLink on a
// LAN address, or nothing.
// [F] 10.0.2.65 is POM2's choice: inside the virtual network both NATs
// number (10.0.2.0/24), an address neither assigns (.2 gateway, .3 DNS,
// .15 the guest), 65 for the 65 of 6502. [B] QEMU's documentation,
// system/invocation.html (`-netdev user`, fetched 2026-12-10): host .2,
// dns .3, DHCP .15 to .31 — .65 is outside it; `smb=` puts an SMB server
// at .4 by default (QEMU's feature, not libslirp's, so not POM2's).
//
// TIME. The engine is told the MACHINE's time (the host-pacing law): the
// cycle source given at construction, read at each `poll` — the card calls
// it on the CPU thread. Without a source, each poll counts as the card's
// poll interval.
//
// THREADS. Everything but open/close runs on the CPU thread under
// `stateMutex`, and is memory only (AdtEngine::feed / take). open and close
// do file I/O (the VSDrive volumes): call them with the lock released. open
// runs before the backend is handed to the card; close may run while the card
// still holds it (MainWindow_AdtPro.cpp stopEthernetLink closes first so the
// last writes commit, then takes the transport back) — AdtEngine closes
// itself to input under its own mutex first.

#ifndef POM2_ADT_GUEST_UDP_BACKEND_H
#define POM2_ADT_GUEST_UDP_BACKEND_H

#include "NetworkBackend.h"
#include "adtpro/AdtEngine.h"
#include "adtpro/AdtVolumeClaim.h"
#include "adtpro/AdtUdpEnvelope.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace pom2 {

class AdtGuestUdpBackend final : public NetworkBackend
{
public:
    static constexpr uint32_t kServiceIp = 0x0A000241;   ///< 10.0.2.65, host order
    /// The virtual host's MAC: locally administered, unicast.
    static constexpr std::array<uint8_t, 6> kServiceMac = {0x02, 0x50, 0x4F, 0x4D, 0x32, 0x65};
    static const char* serviceAddressText() { return "10.0.2.65"; }

    /// The machine's time as a counter and its rate, read on the CPU thread.
    /// POM2 passes beam cycles at the crystal's rate (Memory::videoNow), so
    /// an accelerator does not skew the engine's timeouts.
    using CycleSource = std::function<uint64_t()>;

    /// `inner` may be null (no other traffic). `cycles` empty: each poll
    /// counts `secondsPerPoll`.
    explicit AdtGuestUdpBackend(std::unique_ptr<NetworkBackend> inner, CycleSource cycles = {},
                                double cyclesPerSecond = 1020484.0,
                                double secondsPerPoll = 2048.0 / 1020484.0);
    ~AdtGuestUdpBackend() override;

    /// Open the engine (reads the VSDrive volumes, starts its worker).
    bool open(const AdtEngine::Config& config, std::string& error);
    void close();
    AdtEngine&       engine() { return engine_; }
    const AdtEngine& engine() const { return engine_; }
    /// The file VSDrive drive `drive` (0 or 1) is really served from — the
    /// `.guest-…` copy once diverted — and whether it is served read-only in
    /// effect (AdtEngine::vsDrivePath / vsDriveReadOnly). Any thread.
    std::string vsDrivePath(std::size_t drive) const { return engine_.vsDrivePath(drive); }
    bool        vsDriveReadOnly(std::size_t drive) const { return engine_.vsDriveReadOnly(drive); }
    /// Datagrams taken from / sent to the guest since open. Any thread.
    uint64_t datagramsIn() const { return datagramsIn_.load(std::memory_order_relaxed); }
    uint64_t datagramsOut() const { return datagramsOut_.load(std::memory_order_relaxed); }
    /// Give the wrapped transport back (to put it on the card again when
    /// the server stops). The backend is then only the service.
    std::unique_ptr<NetworkBackend> releaseInner() { return std::move(inner_); }

    // NetworkBackend
    bool isValid() const override { return true; }
    std::string_view name() const override { return name_; }
    void transmit(const uint8_t* frame, int len) override;
    int  receive(uint8_t* buf, int cap) override;
    void poll() override;
    void nicReset() override;
    bool resolveMac(uint32_t ipv4NetworkOrder, MacAddress& out) override;

    /// Frames waiting for the guest, at most: a guest that never reads
    /// cannot grow the queue ([D] the same backstop as LoopbackNetworkBackend).
    static constexpr std::size_t kMaxQueued = 64;

private:
    void queueFrame(std::vector<uint8_t> frame);

    std::unique_ptr<NetworkBackend> inner_;
    std::string  name_;
    CycleSource  cycles_;
    double       cyclesPerSecond_;
    double       secondsPerPoll_;
    uint64_t     lastCycle_ = 0;
    bool         haveCycle_ = false;
    AdtEngine    engine_;
    AdtVolumeClaim claim_;           // one image, one writer (AdtVolumeClaim.h)
    std::deque<std::vector<uint8_t>> queue_;
    // The client last heard.
    std::array<uint8_t, 6> peerMac_{};
    uint32_t     peerIp_ = 0;
    uint16_t     peerPort_ = 0;
    bool         havePeer_ = false;
    uint16_t     ipId_ = 1;
    adtudp::PacketNumber number_;
    std::atomic<uint64_t> datagramsIn_{0}, datagramsOut_{0};   // read by the window's thread
};

} // namespace pom2

#endif // POM2_ADT_GUEST_UDP_BACKEND_H
