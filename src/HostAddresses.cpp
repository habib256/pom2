// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "HostAddresses.h"

#include "SocketCompat.h"

#include <algorithm>

#if POM2_HAS_SOCKETS && !defined(__ANDROID__)
#ifdef _WIN32
#include <iphlpapi.h>
#else
#include <ifaddrs.h>
#include <net/if.h>
#endif
#endif

namespace pom2 {

std::string ipv4Text(uint32_t ip)
{
    return std::to_string(ip >> 24) + "." + std::to_string((ip >> 16) & 0xFF) + "." +
           std::to_string((ip >> 8) & 0xFF) + "." + std::to_string(ip & 0xFF);
}

std::vector<uint32_t> filterLanAddresses(const std::vector<uint32_t>& all)
{
    std::vector<uint32_t> out;
    for (uint32_t ip : all)
        if (isLanAddress(ip) && std::find(out.begin(), out.end(), ip) == out.end()) out.push_back(ip);
    return out;
}

namespace {

/// Every IPv4 address of an interface that is up (host byte order).
std::vector<uint32_t> hostIpv4Addresses()
{
    std::vector<uint32_t> all;
#if POM2_HAS_SOCKETS && !defined(__ANDROID__)
#ifdef _WIN32
    ensureSocketStack();
    ULONG size = 16 * 1024;
    std::vector<unsigned char> buffer;
    for (int attempt = 0; attempt < 3; ++attempt) {
        buffer.resize(size);
        auto* list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        const ULONG rc = ::GetAdaptersAddresses(
            AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
            nullptr, list, &size);
        if (rc == ERROR_BUFFER_OVERFLOW) continue;      // `size` now says how much
        if (rc != NO_ERROR) break;
        for (auto* a = list; a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp) continue;
            for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
                const sockaddr* sa = u->Address.lpSockaddr;
                if (sa && sa->sa_family == AF_INET)
                    all.push_back(ntohl(reinterpret_cast<const sockaddr_in*>(sa)->sin_addr.s_addr));
            }
        }
        break;
    }
#else
    ifaddrs* list = nullptr;
    if (::getifaddrs(&list) == 0) {
        for (ifaddrs* a = list; a; a = a->ifa_next) {
            if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET) continue;
            if (!(a->ifa_flags & IFF_UP)) continue;
            all.push_back(ntohl(reinterpret_cast<const sockaddr_in*>(a->ifa_addr)->sin_addr.s_addr));
        }
        ::freeifaddrs(list);
    }
#endif
#endif
    return all;
}

} // namespace

std::vector<std::string> hostLanAddresses()
{
    std::vector<std::string> out;
    for (uint32_t ip : filterLanAddresses(hostIpv4Addresses())) out.push_back(ipv4Text(ip));
    return out;
}

std::vector<std::string> hostLinkLocalAddresses()
{
    std::vector<std::string> out;
    for (uint32_t ip : hostIpv4Addresses()) {
        const std::string text = ipv4Text(ip);
        if (isLinkLocalAddress(ip) && std::find(out.begin(), out.end(), text) == out.end()) out.push_back(text);
    }
    return out;
}

} // namespace pom2
