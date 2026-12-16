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

// The production Super Serial transport: a loopback TCP listener and its
// worker thread. The factory is kept out of the card header on purpose — the
// card must not acquire a socket or thread dependency just by being included.

#ifndef POM2_SUPER_SERIAL_TCP_TRANSPORT_H
#define POM2_SUPER_SERIAL_TCP_TRANSPORT_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class SuperSerialCard;

namespace pom2 {

class SuperSerialTransport;

/// What the Hayes modem may not dial. The GUEST places the call, so the call
/// is the guest's (CLAUDE.md, "The guest is inside the loopback perimeter"):
/// an address that reaches this host's loopback (an IPv4 address in 127/8 or
/// 0/8: the resolver asks for IPv4 only, and any other family on one of
/// these ports is refused as not provably off this host) on one of POM2's
/// own listener ports
/// (OwnListenerPorts.h — the AI control server's, the SSC telnet
/// listeners', FujiNet's; the AI server's live port is added at dial time)
/// is refused with NO CARRIER and one log line, unless the user opted in
/// with `uthernet_allow_loopback` — the one opt-in the Uthernet II and
/// FujiNet fences already share. Any other destination the host typed is
/// dialled as before, loopback included (a BBS on this machine).
struct HayesDialFence {
    std::vector<uint16_t> ownPorts;   ///< empty: the three default ports
    bool allowLoopback = false;
};

std::unique_ptr<SuperSerialTransport>
makeSuperSerialTcpTransport(SuperSerialCard& card, int slot, bool hayes = false,
                            const std::string& host = "127.0.0.1",
                            HayesDialFence fence = {});

/// The fence's test, exposed for the unit test: may the modem connect to
/// `address` (a sockaddr_in / sockaddr_in6 as resolved) on `port`?
/// `ownPorts` complete (the defaults and the live AI port already added).
bool hayesMayDial(const void* sockaddrBytes, std::size_t len, uint16_t port,
                  const std::vector<uint16_t>& ownPorts, bool allowLoopback);

} // namespace pom2

#endif // POM2_SUPER_SERIAL_TCP_TRANSPORT_H
