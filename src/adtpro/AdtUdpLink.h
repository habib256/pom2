// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AdtUdpLink — the ADTPro Server on a UDP socket of the host, for a REAL
// Apple II with an Uthernet card (or another emulator's) running ADTPro's
// Ethernet client or its VSDrive Ethernet drivers. The datagram format is
// AdtUdpEnvelope.h. NOT verified on real hardware: `adt_udp` drives it over
// the loopback interface with a client written from ADTPro's source.
//
// EXPOSURE. This is a file server with no password — ADTPro's protocol has
// none — so what it is bound to decides who reaches it:
//   * `bindAddress` defaults to 127.0.0.1: this computer only (another
//     emulator, a test). A real Apple II needs the address of the interface
//     it is cabled to, or 0.0.0.0 for all of them: the user's choice, never
//     the default. ADTPro's own server binds every interface
//     ([D] UDPTransport.java:137 @ 3580637b, `new DatagramSocket(port)`).
//   * `privatePeersOnly` (default on) drops a datagram whose source is not
//     loopback, RFC 1918 or link-local: a server bound to 0.0.0.0 on a
//     machine with a public address answers its own network only.
//   * one client at a time: once a client has spoken, another address is
//     heard only after kPeerHoldSeconds of silence from the first, so a
//     second machine cannot inject bytes into a transfer in hand.
//   * what a client can read and write is the engine's fence (AdtEngine.h,
//     "THE FENCE"): one path component under the served folder, and the two
//     VSDrive volumes. Nothing here widens it.
// THE EMULATED APPLE II does not reach this socket through its Uthernet
// unless the user opted out of the loopback fence (`uthernet_allow_loopback`,
// CLAUDE.md "The guest is inside the loopback perimeter") or the server is
// bound to a LAN address: its own path is AdtGuestUdpBackend.h, which never
// touches a host socket.

#ifndef POM2_ADT_UDP_LINK_H
#define POM2_ADT_UDP_LINK_H

#include "adtpro/AdtLink.h"
#include "adtpro/AdtUdpEnvelope.h"

#include <cstdint>
#include <mutex>
#include <string>

namespace pom2 {

class AdtUdpLink final : public AdtLink
{
public:
    struct Config {
        std::string bindAddress = "127.0.0.1";   ///< dotted quad; "0.0.0.0" = every interface
        uint16_t    port = adtudp::kPort;        ///< 0 = any free port (tests)
        bool        privatePeersOnly = true;
    };
    /// What the window shows; any thread.
    struct Status {
        bool        bound = false;
        std::string address;                 ///< as bound, "127.0.0.1:6502"
        uint16_t    port = 0;                ///< the port really bound
        std::string peer;                    ///< the client last heard, "" = none yet
        uint64_t    datagramsIn = 0, datagramsOut = 0;
        uint64_t    refused = 0;             ///< dropped: not a private address, or a second client
        uint64_t    truncated = 0;           ///< replies cut at 1500 bytes
    };

    explicit AdtUdpLink(const Config& config);
    ~AdtUdpLink() override;

    bool open(std::string& error, const AdtEngine::Log& log) override;
    bool pump(AdtEngine& engine, double seconds, const std::atomic<bool>& stop,
              std::string& error) override;
    void close() override;

    Status status() const;

    /// A second client is heard after this much silence from the first.
    /// [F] POM2's: 5 s. ADTPro's server answers whoever spoke last
    /// ([D] UDPTransport.java:222-225 @ 3580637b). Settled by: nothing to
    /// measure — a policy.
    static constexpr double kPeerHoldSeconds = 5.0;
    /// One wait for a datagram: the stop flag is looked at between waits.
    static constexpr int kWaitMs = 5;

private:
    Config             config_;
    std::intptr_t      socket_ = -1;         ///< pom2::socket_t, kept out of the header
    uint32_t           peerIp_ = 0;          ///< host order; 0 = none
    uint16_t           peerPort_ = 0;
    double             peerSilence_ = 0.0;
    adtudp::PacketNumber number_;
    AdtEngine::Log     log_;
    mutable std::mutex mutex_;               ///< status_
    Status             status_;
};

} // namespace pom2

#endif // POM2_ADT_UDP_LINK_H
