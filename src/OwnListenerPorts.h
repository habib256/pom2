// SPDX-License-Identifier: GPL-3.0-or-later
// POM2's own listener ports, as configured — ONE list, so that the two
// fences that keep the guest off them cannot drift (CLAUDE.md, "The guest is
// inside the loopback perimeter"): the Uthernet II may not LISTEN on one
// (W5100Device::setOwnListenerPorts, NetworkCardSettings.cpp), and the Super
// Serial Card's Hayes modem may not DIAL one on loopback
// (SuperSerialTcpTransport.cpp, HayesDialFence; the list is built here, on
// the front end that holds the settings, and handed to it). Each port is listed under
// its default AND its configured value, so a moved AI port is still fenced.
#pragma once

#include "AiControlServer.h"
#include "Settings.h"
#include "SpTransport.h"
#include "SuperSerialCard.h"

#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {

/// A listener port read from the settings, or `fallback` when it is no TCP
/// port. Every reader goes through here: a bare cast turns 70000 into 4464, a
/// port the card would listen on and the list below would not name.
inline uint16_t listenerPortOr(int port, uint16_t fallback)
{
    return port > 0 && port <= 0xFFFF ? static_cast<uint16_t>(port) : fallback;
}

inline std::vector<uint16_t> ownListenerPorts(const Settings& settings)
{
    std::vector<uint16_t> own{ AiControlServer::kDefaultPort, SuperSerialCard::kDefaultPort,
                               SpTcpTransport::kDefaultPort };
    const auto add = [&own, &settings](const std::string& key, uint16_t fallback) {
        own.push_back(listenerPortOr(settings.getInt(key, fallback), fallback));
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
    // The ADTPro Server's UDP socket (default adtudp::kPort), at its configured
    // port: a guest that bound it first would take the server's port.
    add("adtpro_udp_port", 6502);
    return own;
}

} // namespace pom2
