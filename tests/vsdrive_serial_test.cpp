// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "SuperSerialCard.h"
#include "VsDriveTransport.h"

#include <array>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

int main()
{
    namespace fs = std::filesystem;
    const auto path = fs::temp_directory_path() / "pom2-vsdrive-serial.po";
    {
        std::array<uint8_t, 512> block{};
        for (size_t i = 0; i < block.size(); ++i)
            block[i] = static_cast<uint8_t>(i ^ 0xC5);
        std::ofstream(path, std::ios::binary).write(
            reinterpret_cast<const char*>(block.data()), block.size());
    }

    SuperSerialCard card(2);
    std::string error;
    auto transport = pom2::makeVsDriveTransport(card, {path.string(), ""}, error);
    assert(transport && error.empty());
    card.setTransport(std::move(transport));
    card.setRawMode(true);
    card.setModemLinesTied(true);
    card.deviceSelectWrite(0xA, 0x01); // DTR asserted, RX enabled
    card.deviceSelectWrite(0xB, 0x0F); // 19200 baud
    assert(card.startListening(0));
    assert(card.vsDriveActive());
    assert(card.vsDrivePath(0) == path.string());

    // Send the exact five bytes produced by a2filecmd's VSDrive read path
    // through the emulated ACIA, then read the native host's 522-byte reply.
    // The server is part of the machine (the host-pacing law, 2026-11-30):
    // the exchange runs on the card's cycles at the line's rate, never on
    // the host's clock — 19200 baud at 1 022 727 Hz is 532.7 cycles a
    // character, so the five bytes go up and the 522 come down in 527
    // character times, and not one byte arrives early.
    constexpr std::array<uint8_t, 5> request{0xC5, 0x03, 0, 0, 0xC6};
    for (uint8_t b : request) card.deviceSelectWrite(0x8, b);
    const double perChar = 1022727.0 / 1920.0;
    card.advanceCycles(static_cast<int>(perChar * 5.0) - 2);   // the request still on the wire
    assert(card.rxQueueDepth() == 0 && "an answer before the question has left");
    card.advanceCycles(4);                                     // its last bit leaves
    card.advanceCycles(static_cast<int>(perChar * 100.0));     // a hundred characters' time
    assert(card.rxQueueDepth() == 99 || card.rxQueueDepth() == 100);
    for (int i = 0; i < 5000 && card.rxQueueDepth() < 522; ++i) card.advanceCycles(100);
    assert(card.rxQueueDepth() == 522);
    std::vector<uint8_t> reply;
    while (card.rxQueueDepth()) reply.push_back(card.deviceSelectRead(0x8));
    assert(reply.size() == 522);
    for (size_t i = 0; i < 4; ++i) assert(reply[i] == request[i]);
    uint8_t headerXor = 0;
    for (size_t i = 0; i < 8; ++i) headerXor ^= reply[i];
    assert(reply[8] == headerXor);
    uint8_t blockXor = 0;
    for (size_t i = 0; i < 512; ++i) {
        assert(reply[9 + i] == static_cast<uint8_t>(i ^ 0xC5));
        blockXor ^= reply[9 + i];
    }
    assert(reply[521] == blockXor);

    // Back-pressure (bug hunt 2026-12-04). Forty requests sent at once, no
    // answer read: the server stops taking requests while it still has more
    // than one answer to send, so the rest wait in the transmit ring instead
    // of 40 x 522 bytes piling up host-side. Before, the ring emptied in 200
    // character times whatever the guest read.
    for (int n = 0; n < 40; ++n)
        for (uint8_t b : request) card.deviceSelectWrite(0x8, b);
    // One long slice (the answers of one call count before they are queued),
    // then character-sized ones (the queue draining as the line runs).
    card.advanceCycles(static_cast<int>(perChar * 400.0));
    assert(card.txQueueDepth() > 150 && "requests wait while the answers are unsent");
    for (int i = 0; i < 400; ++i) card.advanceCycles(static_cast<int>(perChar));
    assert(card.txQueueDepth() > 150 && card.rxQueueDepth() < 1600);
    // Drain the guest side and every request is served, at the line's rate.
    size_t answered = 0;
    for (int i = 0; i < 200000 && answered < 40 * 522; ++i) {
        card.advanceCycles(static_cast<int>(perChar));
        while (card.rxQueueDepth()) { (void)card.deviceSelectRead(0x8); ++answered; }
    }
    assert(answered == 40 * 522 && card.txQueueDepth() == 0);

    card.stopListening();
    assert(!card.vsDriveActive());
    fs::remove(path);
}
