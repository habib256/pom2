// SPDX-License-Identifier: GPL-3.0-or-later
#include "ProFileCard.h"
#include "TestTempPath.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <cstdio>

static bool identify(unsigned blocks)
{
    const auto path = pom2test::tempPath("profile-handshake.hdv");
    struct Cleanup {
        std::string path;
        ~Cleanup() { std::error_code ec; std::filesystem::remove(path, ec); }
    } cleanup{path};
    {
        std::ofstream out(path, std::ios::binary);
        out.seekp(512u * blocks - 1);
        out.put(0);
        if (!out) return false;
    }
    pom2::ProFileCard card(std::array<uint8_t, 2048>{});
    if (card.deviceSelectRead(2) != 0x81 || !card.mount(path, blocks)) return false;
    auto handshake = [&](unsigned expected, unsigned reply) {
        for (auto line : {7, 5, 4}) card.slotRomRead(line);
        if (card.deviceSelectRead(2) != 0 || card.deviceSelectRead(1) != expected) return false;
        card.deviceSelectWrite(0, reply);
        card.slotRomRead(0);
        return card.deviceSelectRead(2) == 0x80;
    };
    if (!handshake(1, 0xaa)) return false;
    // Unacknowledged bytes must not enter the command buffer.
    for (auto byte : {1, 0, 0, 42, 0, 0}) card.deviceSelectWrite(0, byte);
    if (!handshake(1, 0x55)) return false;
    for (auto byte : {0, 255, 255, 255, 0, 0}) card.deviceSelectWrite(0, byte);
    if (!handshake(2, 0xaa) || !handshake(2, 0x55)) return false;
    std::array<uint8_t, 536> reply{};
    for (auto& byte : reply) byte = card.deviceSelectRead(1);
    const unsigned reported = (unsigned(reply[22]) << 16) | (unsigned(reply[23]) << 8) | reply[24];
    std::printf("ProFile ID reports %u blocks after two rejected handshakes\n", reported);
    return std::all_of(reply.begin(), reply.begin()+4, [](auto b) { return b == 0; }) &&
           std::equal(reply.begin()+4, reply.begin()+11, "PROFILE") &&
           reported == blocks && handshake(1, 0x55);
}

int main()
{
    return identify(9728) && identify(19456) ? 0 : 1;
}
