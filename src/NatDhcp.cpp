// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// NatDhcp — see the header.

#include "NatDhcp.h"

#include <algorithm>
#include <cstddef>

namespace pom2 {
namespace nat {
namespace {

// BOOTP fixed fields (RFC 2131 § 2), then the magic cookie and the options
// (RFC 2132): each a code, a length and the value; 0 pads, 255 ends.
constexpr std::size_t kOp = 0, kHtype = 1, kHlen = 2, kXid = 4, kFlags = 10,
                      kYiaddr = 16, kGiaddr = 24, kChaddr = 28, kCookie = 236,
                      kOptions = 240, kMinimumReply = 300;
constexpr uint32_t kMagicCookie = 0x63825363;
constexpr uint8_t  kBootRequest = 1, kBootReply = 2, kEthernet = 1, kMacLength = 6;
constexpr uint8_t  kDiscover = 1, kOffer = 2, kRequest = 3, kAck = 5, kNak = 6;
constexpr uint8_t  kOptPad = 0, kOptSubnetMask = 1, kOptRouter = 3, kOptDns = 6,
                   kOptRequestedIp = 50, kOptLeaseTime = 51, kOptOverload = 52,
                   kOptMessageType = 53, kOptServerId = 54, kOptMessage = 56,
                   kOptEnd = 255;

struct RequestOptions {
    uint8_t type = 0;
    uint8_t overload = 0;
    bool otherServer = false;
    bool serverId = false;          // option 54 present (SELECTING)
    bool requested = false;         // option 50 present
    uint32_t requestedIp = 0;
};

bool readOptions(View field, uint32_t server, RequestOptions& result, bool primary)
{
    std::size_t i = 0;
    while (i < field.size) {
        const uint8_t code = field.data[i++];
        if (code == kOptEnd) break;
        if (code == kOptPad) continue;
        if (i == field.size) return false;
        const uint8_t length = field.data[i++];
        if (length > field.size - i) return false;
        if (code == kOptMessageType) {
            if (length != 1) return false;
            result.type = field.data[i];
        } else if (code == kOptServerId) {
            if (length != 4) return false;
            result.serverId = true;
            if (rd32(field.data + i) != server) result.otherServer = true;
        } else if (code == kOptRequestedIp) {
            if (length != 4) return false;
            result.requested = true;
            result.requestedIp = rd32(field.data + i);
        } else if (primary && code == kOptOverload) {
            if (length != 1 || field.data[i] < 1 || field.data[i] > 3) return false;
            result.overload = field.data[i];
        }
        i += length;
    }
    return true;
}

void option8(Bytes& out, uint8_t code, uint8_t value)
{
    out.push_back(code);
    out.push_back(1);
    out.push_back(value);
}

void option32(Bytes& out, uint8_t code, uint32_t value)
{
    out.push_back(code);
    out.push_back(4);
    const std::size_t at = out.size();
    out.resize(at + 4);
    wr32(out.data() + at, value);
}

}  // namespace

Bytes dhcpReply(View r, const DhcpLease& lease)
{
    if (r.size < kOptions || r.data[kOp] != kBootRequest || r.data[kHtype] != kEthernet ||
        r.data[kHlen] != kMacLength || rd32(r.data + kCookie) != kMagicCookie)
        return {};

    RequestOptions options;
    if (!readOptions({r.data + kOptions, r.size - kOptions}, lease.router, options, true) ||
        ((options.overload & 1) && !readOptions({r.data + 108, 128}, lease.router, options, false)) ||
        ((options.overload & 2) && !readOptions({r.data + 44, 64}, lease.router, options, false)))
        return {};

    // [B] RFC 2131 §4.3.2: only the selected server acknowledges its offer.
    // INIT-REBOOT (no server ID, the cached address in option 50): "Server
    // SHOULD send a DHCPNAK message to the client if the 'requested IP
    // address' is incorrect". SELECTING and RENEWING/REBINDING (no option
    // 50, ciaddr filled) are acknowledged as before.
    const uint8_t asked = options.type;
    uint8_t answer = 0;
    if (asked == kDiscover)     answer = kOffer;
    else if (asked == kRequest && !options.otherServer)
        answer = (!options.serverId && options.requested &&
                  options.requestedIp != lease.clientIp) ? kNak : kAck;
    else return {};

    Bytes out(kOptions, 0);
    out[kOp]    = kBootReply;
    out[kHtype] = kEthernet;
    out[kHlen]  = kMacLength;
    std::copy_n(r.data + kXid,    4,  out.begin() + kXid);
    std::copy_n(r.data + kFlags,  2,  out.begin() + kFlags);
    std::copy_n(r.data + kGiaddr, 4,  out.begin() + kGiaddr);   // Table 3
    std::copy_n(r.data + kChaddr, 16, out.begin() + kChaddr);
    wr32(out.data() + kCookie, kMagicCookie);
    if (answer == kNak) {
        // [B] RFC 2131 Table 3: yiaddr/ciaddr/siaddr 0; options 53 and 54,
        // a message (56) SHOULD, nothing else. Sent to 0xffffffff by the
        // caller, as § 4.3.2 requires when giaddr is 0; with a relay, the
        // broadcast bit is set.
        if (rd32(r.data + kGiaddr) != 0) out[kFlags] |= 0x80;
        option8 (out, kOptMessageType, kNak);
        option32(out, kOptServerId,    lease.router);
        static constexpr char kWhy[] = "requested address is not this client's";
        out.push_back(kOptMessage);
        out.push_back(static_cast<uint8_t>(sizeof kWhy - 1));
        out.insert(out.end(), kWhy, kWhy + sizeof kWhy - 1);
        out.push_back(kOptEnd);
        if (out.size() < kMinimumReply) out.resize(kMinimumReply, kOptPad);
        return out;
    }
    wr32(out.data() + kYiaddr, lease.clientIp);
    // [B] RFC 2131 §4.3.1, Table 3: siaddr names the next bootstrap server.
    // Leave it zero. This NAT offers a lease and has no boot server.
    option8 (out, kOptMessageType, answer);
    option32(out, kOptServerId,    lease.router);
    option32(out, kOptLeaseTime,   lease.leaseSeconds);
    option32(out, kOptSubnetMask,  lease.subnetMask);
    option32(out, kOptRouter,      lease.router);
    option32(out, kOptDns,         lease.dnsServer);
    out.push_back(kOptEnd);
    if (out.size() < kMinimumReply) out.resize(kMinimumReply, kOptPad);
    return out;
}

}  // namespace nat
}  // namespace pom2
