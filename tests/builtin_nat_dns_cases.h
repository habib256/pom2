// SPDX-License-Identifier: GPL-3.0-or-later
// Included by builtin_nat_test.cpp, inside its namespace: it uses Rig and dnsQuery.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

// ── 15. The host's resolver says "no" ────────────────────────────────────
//
// It says so for a name that does not exist, for one with no IPv4 address and
// for a network that is down, so its "no" must not reach the guest as "no such
// name" each time: the DNS server is asked, and what it says is passed on.
void testNoIsCheckedOnTheWire()
{
    std::printf("[15] a name the host cannot resolve: the server's own answer\n");
    std::atomic<int> asked{0}, serverCode{3};      // -1: no server answers
    Rig rig(false, false, {}, [&](const Bytes& q) {
        ++asked;
        if (serverCode < 0) return Bytes{};
        Bytes answer = q;
        wr16(answer.data() + 2, static_cast<uint16_t>(0x8180 | serverCode));
        return answer;
    });
    const auto rcode = [&](uint16_t id, const std::string& name, bool late) {
        const W5100Resolver::Result no{W5100Resolver::Status::Failed, 0};
        if (!late) rig.names.answers[name] = no;
        rig.sendUdp(kDnsIp, 3100, kDnsPort, dnsQuery(id, name.c_str()));
        if (late) { rig.pump(1); rig.names.answers[name] = no; }
        for (int i = 0; i < 1000; ++i) {
            rig.pump(1);
            const auto replies = rig.datagrams();
            if (!replies.empty())
                return replies.size() == 1 && rd16(replies[0].payload.data()) == id &&
                       rd16(replies[0].payload.data() + 6) == 0 ? replies[0].payload[3] & 15 : -2;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return -3;
    };
    uint16_t id = 0x6000;
    for (const bool late : {false, true}) {
        const std::string tag = late ? "late" : "now";
        serverCode = 3;  CHECK(rcode(++id, "gone." + tag, late) == 3);     // no such name
        serverCode = 0;  CHECK(rcode(++id, "v6only." + tag, late) == 0);   // no IPv4 address
        serverCode = -1; CHECK(rcode(++id, "offline." + tag, late) == 2);  // nobody answered
    }
    CHECK(asked == 6);

    // A name the host blocks (0.0.0.0 in its hosts file) is asked of nobody.
    serverCode = 0;
    rig.names.answers["ads.example"] = {W5100Resolver::Status::Failed, 0, true};
    rig.sendUdp(kDnsIp, 3150, kDnsPort, dnsQuery(0x6100, "ads.example"));
    const auto blocked = rig.datagrams();
    CHECK(blocked.size() == 1 && (blocked[0].payload[3] & 15) == 3);
    CHECK(asked == 6);
    rig.sendUdp(kDnsIp, 3151, kDnsPort, dnsQuery(0x6101, "ads.example", 28));   // AAAA
    const auto blocked6 = rig.datagrams();
    CHECK(blocked6.size() == 1 && (blocked6[0].payload[3] & 15) == 3);
    CHECK(asked == 6);

    // Eight names waiting at once is the limit: each still gets its answer.
    serverCode = 3;
    for (std::size_t i = 0; i < DnsProxy::kMaxPending; ++i)
        rig.sendUdp(kDnsIp, 3200, kDnsPort, dnsQuery(static_cast<uint16_t>(0x7000 + i), ("full" + std::to_string(i)).c_str()));
    rig.pump(1);
    CHECK(rig.frames().empty());
    for (std::size_t i = 0; i < DnsProxy::kMaxPending; ++i)
        rig.names.answers["full" + std::to_string(i)] = {W5100Resolver::Status::Failed, 0};
    std::size_t heard = 0;
    for (int i = 0; i < 1000 && heard < DnsProxy::kMaxPending; ++i) {
        rig.pump(1);
        for (const auto& reply : rig.datagrams()) { ++heard; CHECK((reply.payload[3] & 15) == 3); }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(heard == DnsProxy::kMaxPending);
}
