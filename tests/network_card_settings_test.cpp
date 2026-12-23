// POM2 — GPL-3.0-or-later
//
// network_card_settings — `configureUthernetII` (src/NetworkCardSettings.cpp),
// the one function Slot Config and a session load both give a Uthernet II
// its host configuration through, driven directly. Until 2026-12-22 no test
// linked the file: `setW5100HostAccess`, which it calls, was pinned by
// session_cards_net, but the setting that decides the call was not.
//
//   1. `uthernet_slirp_restricted` both ways, on ONE card, through the
//      function itself: set, the card has no host socket factory and no
//      name resolver; cleared, it has both again; set again, both go (the
//      add-only branch of before 2026-12-22 left a restricted card its host
//      sockets after a session load had wired them).
//   2. The other keys it reads: `uthernet_allow_loopback`,
//      `uthernet2_virtual_dns`, and POM2's own listener ports as configured.
//
// No host socket is opened: `ethernet_backend = none`, and nothing OPENs.

#include "NetworkBackend.h"
#include "NetworkCardSettings.h"
#include "Settings.h"
#include "UthernetIICard.h"
#include "W5100Device.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace {
int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)
}

int main()
{
    using namespace pom2;
    UthernetIICard card(3);
    W5100Device& chip = card.chip();
    Settings settings;
    settings.setString("ethernet_backend", "none");

    // 1. Restricted: no host access at all.
    settings.setBool("uthernet_slirp_restricted", true);
    configureUthernetII(card, settings);
    CHECK(!chip.hasSocketFactory());
    CHECK(!chip.hasNameResolver());
    CHECK(card.backend() != nullptr);              // MACRAW / IPRAW still have a transport

    // ... cleared: given back, by the same call.
    settings.setBool("uthernet_slirp_restricted", false);
    configureUthernetII(card, settings);
    CHECK(chip.hasSocketFactory());
    CHECK(chip.hasNameResolver());

    // ... set again: taken away from a card that had them.
    settings.setBool("uthernet_slirp_restricted", true);
    configureUthernetII(card, settings);
    CHECK(!chip.hasSocketFactory());
    CHECK(!chip.hasNameResolver());

    // Absent means not restricted (the default).
    Settings fresh;
    fresh.setString("ethernet_backend", "none");
    configureUthernetII(card, fresh);
    CHECK(chip.hasSocketFactory() && chip.hasNameResolver());
    CHECK(!chip.allowLoopback());                  // the fence is on by default
    CHECK(chip.virtualDnsEnabled());               // AppleWin's default

    // 2. The other keys.
    settings.setBool("uthernet_allow_loopback", true);
    settings.setBool("uthernet2_virtual_dns", false);
    settings.setInt("ai_control_port", 7123);
    configureUthernetII(card, settings);
    CHECK(chip.allowLoopback());
    CHECK(!chip.virtualDnsEnabled());
    const auto& own = chip.ownListenerPorts();
    CHECK(std::find(own.begin(), own.end(), uint16_t{7123}) != own.end());
    CHECK(std::find(own.begin(), own.end(), uint16_t{6503}) != own.end());

    if (g_fail) {
        std::fprintf(stderr, "network_card_settings: %d failure(s)\n", g_fail);
        return 1;
    }
    std::puts("network_card_settings: PASS");
    return 0;
}
