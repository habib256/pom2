// POM2 — GPL-3.0-or-later
//
// NetworkCardSettings — what the network and serial cards take from the
// settings file, in ONE place for the two moments a card is given them:
// Slot Config plugging it (MainWindow_SlotConfig.cpp) and a session load that
// rebuilt it (the publish hook, MainWindow_SessionFiles.cpp). The choices
// here — the Ethernet backend, the loopback fence, virtual DNS, the FujiNet
// transport, an SSC listener — are HOST configuration: a session never
// carries them, so a session loaded on another computer runs on that
// computer's (docs/session-format.md). Frontend: it reads Settings.

#pragma once

#include <cstdint>
#include <memory>
#include <optional>

class SlotBus;   // global namespace (SlotBus.h)

namespace pom2 {
class Settings;
class NetworkBackend;
class UthernetCard;
class UthernetIICard;
class FujiNetCard;

/// The transport `ethernet_backend` names ("slirp" = the NAT, whichever the
/// build has; "builtin"; "loopback"; "none"), with the loopback fence and
/// the NAT's restrictions and forwards. `who` labels the log lines.
std::unique_ptr<NetworkBackend> makeEthernetBackend(const Settings& settings, const char* who);
/// Uthernet I: its backend.
void configureUthernet(UthernetCard& card, const Settings& settings);
/// Uthernet II: host socket factory and name resolver — given, or taken away
/// under `uthernet_slirp_restricted` — backend, virtual DNS, the loopback
/// fence (`uthernet_allow_loopback`) and POM2's own listener ports.
void configureUthernetII(UthernetIICard& card, const Settings& settings);
/// The AI server just took `port` (AiControlServer::lastListenPort): every
/// Uthernet II already plugged on `bus` adds it to the ports its guest may
/// not LISTEN on. State lock held by the caller.
void reserveOwnListenerPort(::SlotBus& bus, uint16_t port);
/// FujiNet in `slot`: timeout, built-in N:, its loopback fence, transport
/// (TCP port or serial device). True when `fujinet_enabled<slot>` asks for the
/// link to be started — the caller starts it with the state lock released.
bool configureFujiNet(FujiNetCard& card, const Settings& settings, int slot);
/// The listener a Super Serial Card in `slot` starts with: 0 = the VSDrive
/// host, else a TCP port; none when neither is configured. `legacyPrimary`:
/// the lowest-slot card, which still reads the pre-//c global keys.
std::optional<uint16_t> superSerialListener(const Settings& settings, int slot, bool legacyPrimary);
/// The TCP port configured for that card, listening or not.
uint16_t superSerialPort(const Settings& settings, int slot, bool legacyPrimary);
}
