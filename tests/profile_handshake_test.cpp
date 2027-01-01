// SPDX-License-Identifier: GPL-3.0-or-later
#include "ProFileCard.h"
#include "TestTempPath.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <vector>

#define EXPECT(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); return false; } } while (0)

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
    EXPECT(card.deviceSelectRead(2) == 0x81 && card.mount(path, blocks));
    // [B] Apple's PROM listing of 16 Feb 1984 ("turn on 9334", $CEA4; "turn off
    // card's 9334", $CD44): the slot page moves the lines only between a write
    // and a read of $C0n3. Off after RESET. Code run in the page must not raise
    // CMD, or a second PR#7 finds the drive busy.
    card.onReset();
    auto runSlotPage = [&] { for (unsigned at = 0; at < 256; ++at) card.slotRomRead(uint8_t(at)); };
    runSlotPage();
    EXPECT(card.deviceSelectRead(2) == 0x80);
    auto handshake = [&](unsigned expected, unsigned reply) {
        card.deviceSelectWrite(3, 0);
        for (auto line : {7, 5, 4}) card.slotRomRead(line);
        if (card.deviceSelectRead(2) != 0) return false;
        const unsigned offered = card.deviceSelectRead(1);
        if (offered != expected) {
            std::fprintf(stderr, "drive offered $%02X, expected $%02X\n", offered, expected);
            return false;
        }
        card.deviceSelectWrite(0, reply);
        card.slotRomRead(0);
        (void)card.deviceSelectRead(3);
        runSlotPage();
        return card.deviceSelectRead(2) == 0x80;
    };
    auto send = [&](std::initializer_list<unsigned> bytes) {
        for (auto byte : bytes) card.deviceSelectWrite(0, uint8_t(byte));
    };
    auto receive = [&](size_t count) {
        std::vector<uint8_t> bytes(count);
        for (auto& byte : bytes) byte = card.deviceSelectRead(1);
        return bytes;
    };
    // [B] ProFile Communication Protocol p. 2 (page image read): a reply
    // other than $55 sets the NAK bit and drops the drive back to idle, so
    // the next handshake offers $01, "get a command", again.
    // [C] The drive's firmware (341-0080-B, SendState) offers its four status
    // bytes at that moment, the NAK bit in the first.
    // Its first status after a reset says so, bit 7 of byte 3 ([B] p. 4).
    const std::vector<uint8_t> nak{0x80, 0, 0, 0}, nakReset{0x80, 0, 0x80, 0};
    EXPECT(handshake(1, 0xaa));
    EXPECT(receive(4) == nakReset);
    // CMD follows its own output of the latch, whatever the other lines did.
    card.deviceSelectWrite(3, 0);
    card.slotRomRead(1); card.slotRomRead(3); card.slotRomRead(4);
    EXPECT(card.deviceSelectRead(2) == 0 && card.deviceSelectRead(1) == 1);
    card.slotRomRead(0x0c); card.slotRomRead(8);        // the drive's reset, and its end
    EXPECT(card.deviceSelectRead(2) == 0x80);
    card.slotRomRead(0);
    // Unacknowledged bytes must not enter the command buffer.
    send({1, 0, 0, 42, 0, 0});
    EXPECT(handshake(1, 0x55));
    send({0, 255, 255, 255, 0, 0});
    EXPECT(handshake(2, 0xaa));
    // The read refused: the drive is back at $01, the command forgotten,
    // whether the host takes the status bytes or not.
    EXPECT(card.deviceSelectRead(1) == 0x80);
    EXPECT(handshake(1, 0x55));
    send({0, 255, 255, 255, 0, 0});
    EXPECT(handshake(2, 0x55));     // the NAK's status, unread, told of the reset
    auto reply = receive(536);
    const unsigned reported = (unsigned(reply[22]) << 16) | (unsigned(reply[23]) << 8) | reply[24];
    std::printf("ProFile ID reports %u blocks after two rejected handshakes\n", reported);
    // [C] 341-0080-B: an accepted command clears the NAK bit, and 341-0299-B
    // depends on that (ProFileCard::selectLine). [B] p. 5: the spare table's
    // fields. [C] The name, device number and revision of each size come from
    // the drives' firmware (ProFileCard::command).
    EXPECT(reply[0] == 0 && reply[1] == 0 && reply[2] == 0 && reply[3] == 0);
    const bool tenMeg = blocks == 19456;
    EXPECT(std::equal(reply.begin()+4, reply.begin()+17, tenMeg ? "PROFILE 10M\0\0" : "PROFILE      "));
    EXPECT(reply[17] == 0 && reply[18] == 0 && reply[19] == (tenMeg ? 0x10 : 0));
    EXPECT(reply[20] == 3 && reply[21] == (tenMeg ? 0x99 : 0x98));
    EXPECT(reported == blocks && reply[25] == 2 && reply[26] == 0x14);
    EXPECT(reply[27] == 0x20 && reply[28] == 0 && reply[29] == 0);
    EXPECT(std::all_of(reply.begin()+30, reply.begin()+36, [](auto b) { return b == 0xff; }));

    // [B] p. 2: a write ($01) is answered $03, a write/verify ($02) $04.
    // [C] 341-0080-B: a forced-spare write ($03) $05.
    for (unsigned op : {1u, 2u, 3u}) {
        const unsigned block = blocks - 1 - op;
        EXPECT(handshake(1, 0x55));
        send({op, 0, block >> 8, block & 0xff, 0, 0});
        EXPECT(handshake(op + 2, 0x55));
        for (unsigned i = 0; i < 532; ++i) card.deviceSelectWrite(0, uint8_t(i * op + 7));
        EXPECT(handshake(6, 0x55));
        EXPECT(receive(4) == std::vector<uint8_t>(4, 0));
        EXPECT(handshake(1, 0x55));
        send({0, 0, block >> 8, block & 0xff, 0, 0});
        EXPECT(handshake(2, 0x55));
        reply = receive(536);
        for (unsigned i = 0; i < 512; ++i) EXPECT(reply[4 + i] == uint8_t(i * op + 7));
    }

    // A write refused at $06 writes nothing, and says so at once.
    EXPECT(handshake(1, 0x55));
    send({1, 0, 0, 9, 0, 0});
    EXPECT(handshake(3, 0x55));
    for (unsigned i = 0; i < 532; ++i) card.deviceSelectWrite(0, 0xee);
    EXPECT(handshake(6, 0xaa));
    EXPECT(receive(4) == nak);
    EXPECT(handshake(1, 0x55));
    send({0, 0, 0, 9, 0, 0});
    EXPECT(handshake(2, 0x55));
    reply = receive(536);
    EXPECT(std::all_of(reply.begin(), reply.end(), [](auto b) { return b == 0; }));

    // [B] pp. 1, 2, 5 (page images read): CMD ends a transfer, whatever the
    // count. A write command has four bytes, its data may be short.
    for (unsigned op : {1u, 2u}) {
        EXPECT(handshake(1, 0x55));
        send({op, 0, 0, 10 + op});
        EXPECT(handshake(op + 2, 0x55));
        for (unsigned i = 0; i < 100; ++i) card.deviceSelectWrite(0, 0x5a);
        EXPECT(handshake(6, 0x55));
        EXPECT(receive(4) == std::vector<uint8_t>(4, 0));
        EXPECT(handshake(1, 0x55));
        send({0, 0, 0, 10 + op, 0, 0});
        EXPECT(handshake(2, 0x55));
        reply = receive(536);
        EXPECT(reply[4] == 0x5a && reply[103] == 0x5a && reply[104] == 0);
    }
    // [B] p. 4: more than 532 bytes abort the write, status byte 1 bits 6 and 0.
    EXPECT(handshake(1, 0x55));
    send({1, 0, 0, 11});
    EXPECT(handshake(3, 0x55));
    for (unsigned i = 0; i < 600; ++i) card.deviceSelectWrite(0, 0xee);
    EXPECT(handshake(6, 0x55));
    reply = receive(4);
    EXPECT(reply[0] == 0x41);
    EXPECT(handshake(1, 0x55));
    send({0, 0, 0, 11, 0, 0});
    EXPECT(handshake(2, 0x55));
    EXPECT(receive(536)[4] == 0x5a);

    // [C] 341-0080-B: a command above 3 is dropped, back to $01.
    for (unsigned op : {4u, 0x80u, 0xffu}) {
        EXPECT(handshake(1, 0x55));
        send({op, 0, 0, 0, 0, 0});
    }
    // [B] p. 2: only $FFFFFF is the spare table.
    EXPECT(handshake(1, 0x55));
    send({0, 0xff, 0, 0, 0, 0});
    EXPECT(handshake(2, 0x55));
    reply = receive(4);
    EXPECT(reply[0] == 1 && reply[2] == 0x40);

    // [B] p. 4: status byte 3 bit 6, "block number invalid", read and write.
    EXPECT(handshake(1, 0x55));
    send({0, blocks >> 16, (blocks >> 8) & 0xff, blocks & 0xff, 0, 0});
    EXPECT(handshake(2, 0x55));
    reply = receive(4);
    EXPECT(reply[0] == 1 && reply[2] == 0x40);
    EXPECT(handshake(1, 0x55));
    send({2, blocks >> 16, (blocks >> 8) & 0xff, blocks & 0xff, 0, 0});
    EXPECT(handshake(4, 0x55));
    for (unsigned i = 0; i < 532; ++i) card.deviceSelectWrite(0, 0xee);
    EXPECT(handshake(6, 0x55));
    reply = receive(4);
    EXPECT(reply[0] == 1 && reply[2] == 0x40);
    return handshake(1, 0x55);
}

int main()
{
    return identify(9728) && identify(19456) ? 0 : 1;
}
