// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// HostAddresses — the IPv4 addresses this computer has on a LOCAL network:
// what a person types into another machine to reach it (the ADTPro Server's
// "SERVER IP ADDR" on a real Apple II). One concern: that list.
//
// Only private addresses ([B] RFC 1918 § 3: 10/8, 172.16/12, 192.168/16).
// Not loopback (no other machine reaches it), not a public address (the
// server answers private peers only by default, AdtUdpLink.h, and a public
// one is not to be suggested). The self-assigned 169.254/16 ones are listed
// apart (hostLinkLocalAddresses), for a cable with no router.
// Empty where the build has no sockets (the browser) and on Android.

#ifndef POM2_HOST_ADDRESSES_H
#define POM2_HOST_ADDRESSES_H

#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {

/// `ip` (host byte order) is an RFC 1918 address.
constexpr bool isLanAddress(uint32_t ip)
{
    return (ip >> 24) == 10 || (ip >> 20) == 0xAC1 || (ip >> 16) == 0xC0A8;
}

/// `ip` is a self-assigned address, 169.254/16 ([B] RFC 3927): what a
/// computer gives itself on a cable with no router — an Uthernet plugged
/// straight into it, the usual bench set-up. Not a LAN address (nobody
/// handed it out), and still one a person can type on the Apple II.
constexpr bool isLinkLocalAddress(uint32_t ip) { return (ip >> 16) == 0xA9FE; }

/// Dotted quad of `ip` (host byte order).
std::string ipv4Text(uint32_t ip);

/// The LAN addresses out of `all` (host byte order), each once, in order.
std::vector<uint32_t> filterLanAddresses(const std::vector<uint32_t>& all);

/// This computer's LAN addresses on interfaces that are up, as text
/// ("192.168.1.20"). Asks the system each call: cheap, but not per frame.
std::vector<std::string> hostLanAddresses();
/// The same for its 169.254/16 addresses (see isLinkLocalAddress).
std::vector<std::string> hostLinkLocalAddresses();

} // namespace pom2

#endif // POM2_HOST_ADDRESSES_H
