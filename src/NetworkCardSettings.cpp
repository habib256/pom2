// POM2 — GPL-3.0-or-later
// NetworkCardSettings — see the header. Moved out of plugSlotsFromSettings
// (MainWindow_SlotConfig.cpp) unchanged, so Slot Config and a session load
// cannot drift apart: a restored card used to come back with no backend, no
// socket factory and no transport at all.

#include "NetworkCardSettings.h"

#include "AiControlServer.h"   // kDefaultPort: a port the W5100 may not claim
#include "BuiltinNatBackend.h"
#include "FujiNetCard.h"
#include "FujiNetNetDevice.h"
#include "Logger.h"
#include "NetworkBackend.h"
#include "SerialPort.h"
#include "Settings.h"
#include "SlirpNetworkBackend.h"
#include "SlotBus.h"
#include "SpTransport.h"
#include "SuperSerialCard.h"
#include "UthernetCard.h"
#include "UthernetIICard.h"
#include "W5100HostSockets.h"
#include "W5100NameResolver.h"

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
    // Inject the host socket factory: the W5100 cannot build one itself, and
    // without it its TCP/UDP modes stay CLOSED.
    card.chip().setSocketFactory(makeHostW5100SocketFactory());
    card.chip().setNameResolver(std::make_unique<W5100NameResolver>());
    card.setBackend(makeEthernetBackend(settings, "UthernetII"));
    // Virtual DNS is an emulator extension (not on real silicon) that lets a
    // guest connect by hostname without carrying a resolver. On by default,
    // matching AppleWin, and detectable by software as PTIMER == 0.
    card.chip().setVirtualDnsEnabled(settings.getBool("uthernet2_virtual_dns", true));
    // Guest-to-host SSRF fence (bug hunt #3 S1): the W5100's sockets are HOST
    // sockets, so a guest could CONNECT to 127.0.0.1:6503 and drive the AI
    // control server. Loopback is refused unless the user opts in here.
    card.chip().setAllowLoopback(settings.getBool("uthernet_allow_loopback", false));
    // ...and POM2's own listening ports as configured, not only their
    // defaults: with the opt-in, a guest LISTEN on a moved AI port while the
    // server was stopped took the agent's token (bug hunt 2026-12-04).
    std::vector<uint16_t> own{ AiControlServer::kDefaultPort, SuperSerialCard::kDefaultPort,
                               SpTcpTransport::kDefaultPort };
    const auto add = [&own, &settings](const std::string& key, int fallback) {
        const int port = settings.getInt(key, fallback);
        if (port > 0 && port <= 0xFFFF) own.push_back(static_cast<uint16_t>(port));
    };
    add("ai_control_port", AiControlServer::kDefaultPort);
    // …and the port the server really took, which settings may not hold
    // (--ai-control=PORT, a port typed in the panel: written at quit).
    if (const uint16_t live = AiControlServer::lastListenPort().load()) own.push_back(live);
    add("ssc_port", SuperSerialCard::kDefaultPort);
    for (int s = 1; s <= 7; ++s) {
        add("ssc_port_slot" + std::to_string(s), SuperSerialCard::kDefaultPort);
        add("fujinet_port_slot" + std::to_string(s), SpTcpTransport::kDefaultPort);
    }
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
    // socket, so relaying faithfully to it means the guest can never fetch
    // anything; POM2 serving N: itself is the difference between a machine
    // that browses and one that does not. Everything else still goes to the
    // peer. Set `fujinet_builtin_network_slot<N> = false` for a peer whose
    // own N: works and does far more than plain HTTP (no board firmware
    // speaks SP-over-SLIP: DEV.md § FujiNet) — that N: is outside POM2's
    // loopback fence.
    card.setBuiltInNetwork(settings.getBool("fujinet_builtin_network" + sk, true));

    const std::string transport = settings.getString("fujinet_transport" + sk, "tcp");
    if (transport == "serial") {
        link.setSerialMode(settings.getString("fujinet_serial_path" + sk, ""),
                           settings.getInt("fujinet_serial_baud" + sk, SerialPort::kDefaultBaud));
    } else {
        link.setTcpMode(static_cast<uint16_t>(
            settings.getInt("fujinet_port" + sk, SpTcpTransport::kDefaultPort)));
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
    const int portDefault = legacyPrimary
        ? settings.getInt("ssc_port", SuperSerialCard::kDefaultPort)
        : SuperSerialCard::kDefaultPort;
    const std::string sk = "_slot" + std::to_string(slot);
    return static_cast<uint16_t>(settings.getInt("ssc_port" + sk, portDefault));
}

} // namespace pom2
