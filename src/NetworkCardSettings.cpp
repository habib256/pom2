// POM2 — GPL-3.0-or-later
// NetworkCardSettings — see the header. Shared by Slot Config and a session
// load so the two cannot drift apart: a restored card needs its backend,
// socket factory and transport too.

#include "NetworkCardSettings.h"

#include "AiControlServer.h"   // kDefaultPort: a port the W5100 may not claim
#include "BuiltinNatBackend.h"
#include "FujiNetCard.h"
#include "FujiNetNetDevice.h"
#include "Logger.h"
#include "NetworkBackend.h"
#include "OwnListenerPorts.h"
#include "SerialPort.h"
#include "Settings.h"
#include "SlirpNetworkBackend.h"
#include "SlotBus.h"
#include "SpTransport.h"
#include "SuperSerialCard.h"
#include "UthernetCard.h"
#include "UthernetIICard.h"
#include "W5100HostSockets.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace pom2 {

std::unique_ptr<NetworkBackend> makeEthernetBackend(const Settings& settings, const char* who)
{
    // Settings key `ethernet_backend`: "slirp" (default) | "builtin" |
    // "loopback" | "none". "slirp" means "the NAT": libslirp where it is
    // compiled in, POM2's built-in network where it is not (Windows) —
    // `resolveEthernetBackend`. Loopback is a self-test mode — everything
    // the guest transmits comes straight back.
    const std::string backend = resolveEthernetBackend(
        settings.getString("ethernet_backend", "slirp"),
        slirpAvailable(), builtinNatAvailable());
    if (backend == "loopback")
        return std::make_unique<LoopbackNetworkBackend>();
    if (backend == "none")
        return std::make_unique<NullNetworkBackend>();

    // ONE fence for both NATs and for the W5100's own sockets (S2): the
    // guest does not reach the host's loopback unless the user opts in.
    const bool allowLoopback = settings.getBool("uthernet_allow_loopback", false);
    const bool restricted    = settings.getBool("uthernet_slirp_restricted", false);

    const auto forwardRules = settings.getString("uthernet_nat_forwards", "");
    if (backend == "slirp" && forwardRules.empty()) {
        SlirpOptions slirpOpts;
        slirpOpts.allowHostLoopback = allowLoopback;
        slirpOpts.restricted        = restricted;
        if (auto slirp = makeSlirpBackend("pom2", slirpOpts)) return slirp;
        log().warn(who, "libslirp failed to start — using the "
                        "built-in virtual network instead");
    }
    BuiltinNatOptions natOpts;
    natOpts.allowHostLoopback = allowLoopback;
    natOpts.restricted        = restricted;
    if (!parseNatForwards(forwardRules, natOpts.forwards))
        log().warn(who, "Invalid uthernet_nat_forwards: expected tcp|udp:bind-ip:host-port:guest-port");
    if (auto nat = makeBuiltinNatBackend(natOpts)) return nat;
    log().warn(who, "no host Ethernet transport in this build. "
                    "Uthernet II TCP/UDP sockets still work.");
    return std::make_unique<NullNetworkBackend>();
}

void configureUthernet(UthernetCard& card, const Settings& settings)
{
    // a2RetroSystems Uthernet I — CS8900A NIC, raw Ethernet only. Without a
    // working transport the card still plugs and probes (drivers detect it
    // via the PacketPage ProductID), it just never sees a frame — which is a
    // better failure mode than hiding it.
    card.setBackend(makeEthernetBackend(settings, "Uthernet"));
}

void configureUthernetII(UthernetIICard& card, const Settings& settings)
{
    // a2RetroSystems Uthernet II — W5100 hardware TCP/IP. Its TCP and UDP
    // sockets are host sockets, so this card is fully functional with no
    // backend at all; the backend only serves MACRAW/IPRAW.
    // The host socket factory and resolver: the W5100 cannot build them, and
    // without them its TCP/UDP modes stay CLOSED.
    // Under `uthernet_slirp_restricted` there is no factory, so no host
    // socket: OPEN leaves the socket CLOSED, and MACRAW / IPRAW go through the
    // restricted NAT. Set BOTH ways: a session load wires the card with them
    // first (wireNetSessionCard), and an add-only branch would leave a
    // restricted card its host sockets, DNS and reopened saved sockets.
    setW5100HostAccess(card.chip(), !settings.getBool("uthernet_slirp_restricted", false));
    card.setBackend(makeEthernetBackend(settings, "UthernetII"));
    // Virtual DNS is an emulator extension (not on real silicon) that lets a
    // guest connect by hostname without carrying a resolver. On by default,
    // matching AppleWin, and detectable by software as PTIMER == 0.
    card.chip().setVirtualDnsEnabled(settings.getBool("uthernet2_virtual_dns", true));
    // Guest-to-host SSRF fence (S1): the W5100's sockets are HOST sockets, so
    // a guest could CONNECT to 127.0.0.1:6503 and drive the AI control
    // server. Loopback is refused unless the user opts in here.
    card.chip().setAllowLoopback(settings.getBool("uthernet_allow_loopback", false));
    // ...and POM2's own listening ports as configured, not only their
    // defaults: with the opt-in, a guest LISTEN on a moved AI port while the
    // server is stopped would take the agent's token.
    // One list with the Hayes modem's dial fence (OwnListenerPorts.h).
    std::vector<uint16_t> own = ownListenerPorts(settings);
    card.chip().setOwnListenerPorts(std::move(own));
}

void reserveOwnListenerPort(::SlotBus& bus, uint16_t port)
{
    if (port == 0) return;
    for (int s = 1; s <= 7; ++s) {
        auto* card = dynamic_cast<UthernetIICard*>(bus.peripheral(s));
        if (!card) continue;
        std::vector<uint16_t> own = card->chip().ownListenerPorts();
        if (std::find(own.begin(), own.end(), port) == own.end()) {
            own.push_back(port);
            card->chip().setOwnListenerPorts(std::move(own));
        }
    }
}

bool configureFujiNet(FujiNetCard& card, const Settings& settings, int slot)
{
    const std::string sk = "_slot" + std::to_string(slot);
    // Same key as the Uthernet II's fence: the built-in N: is the third
    // host-socket door out of the guest, so it opens and closes with them.
    if (auto* net = dynamic_cast<FujiNetNetDevice*>(&card.network()))
        net->setAllowLoopback(settings.getBool("uthernet_allow_loopback", false));
    card.setAllowLoopback(settings.getBool("uthernet_allow_loopback", false));

    auto& link = card.transportLink();
    link.setTimeoutMs(settings.getInt("fujinet_timeout_ms" + sk,
                                      FujiNetTransport::kDefaultTimeoutMs));

    // Built-in N:, on by default. The FujiNet desktop build's own network
    // device answers the guest's open with success and then never opens a
    // socket, so a guest relayed to it can never fetch anything: POM2 serves
    // N: itself and everything else still goes to the peer. Set
    // `fujinet_builtin_network_slot<N> = false` for a peer whose own N: works
    // and does far more than plain HTTP (no board firmware speaks
    // SP-over-SLIP: docs/dev/card-fujinet.md § FujiNet card: the guest side) — that N: is
    // outside POM2's loopback fence.
    card.setBuiltInNetwork(settings.getBool("fujinet_builtin_network" + sk, true));

    const std::string transport = settings.getString("fujinet_transport" + sk, "tcp");
    if (transport == "serial") {
        link.setSerialMode(settings.getString("fujinet_serial_path" + sk, ""),
                           settings.getInt("fujinet_serial_baud" + sk, SerialPort::kDefaultBaud));
    } else {
        link.setTcpMode(listenerPortOr(
            settings.getInt("fujinet_port" + sk, SpTcpTransport::kDefaultPort),
            SpTcpTransport::kDefaultPort));
    }
    return settings.getBool("fujinet_enabled" + sk, true);
}

std::optional<uint16_t> superSerialListener(const Settings& settings, int slot, bool legacyPrimary)
{
    const std::string sk = "_slot" + std::to_string(slot);
    if (settings.getBool("vsdrive_enabled" + sk, false)) return uint16_t{0};   // the VSDrive host
    const bool listenDefault = legacyPrimary ? settings.getBool("ssc_listening", false) : false;
    if (!settings.getBool("ssc_listening" + sk, listenDefault)) return std::nullopt;
    return superSerialPort(settings, slot, legacyPrimary);
}

uint16_t superSerialPort(const Settings& settings, int slot, bool legacyPrimary)
{
    const uint16_t portDefault = legacyPrimary
        ? listenerPortOr(settings.getInt("ssc_port", SuperSerialCard::kDefaultPort),
                         SuperSerialCard::kDefaultPort)
        : SuperSerialCard::kDefaultPort;
    const std::string sk = "_slot" + std::to_string(slot);
    return listenerPortOr(settings.getInt("ssc_port" + sk, portDefault), portDefault);
}

} // namespace pom2
