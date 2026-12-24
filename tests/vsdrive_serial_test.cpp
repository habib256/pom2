// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "TestTempPath.h"
#include "SuperSerialCard.h"
#include "adtpro/AdtMachineTransport.h"

#include <algorithm>
#include <array>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

int main()
{
    namespace fs = std::filesystem;
    const auto path = pom2test::tempDir() / "pom2-vsdrive-serial.po";
    const auto guestCopies = [&]() {
        std::vector<fs::path> out;
        const std::string stem = path.stem().string() + ".guest-";
        for (const auto& e : fs::directory_iterator(path.parent_path()))
            if (e.path().filename().string().rfind(stem, 0) == 0) out.push_back(e.path());
        return out;
    };
    for (const auto& old : guestCopies()) fs::remove(old);   // a crashed earlier run's
    {
        std::array<uint8_t, 1024> blocks{};   // block 0 patterned, block 1 zeros
        for (size_t i = 0; i < 512; ++i)
            blocks[i] = static_cast<uint8_t>(i ^ 0xC5);
        std::ofstream(path, std::ios::binary).write(
            reinterpret_cast<const char*>(blocks.data()), blocks.size());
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

    // Another program replaces the image while VSDrive serves it (bug hunt
    // 2026-12-04). The guest's two writes are answered "written" on the CPU
    // thread, at the line's rate, and committed later by the transport's
    // writer — which finds the stranger. Its file must stay byte-identical,
    // and the writes must not be lost: the drive is diverted to a copy
    // beside the image holding the guest's whole volume. Until that day the
    // queued writes were dropped.
    std::vector<uint8_t> stranger(1024);
    for (size_t i = 0; i < stranger.size(); ++i) stranger[i] = static_cast<uint8_t>(0x33 + i * 5);
    {
        const auto tmp = fs::path(path.string() + ".stranger");
        std::ofstream(tmp, std::ios::binary).write(
            reinterpret_cast<const char*>(stranger.data()), static_cast<std::streamsize>(stranger.size()));
        // An hour back: never the time of a write of POM2's own, whatever the
        // file system's clock resolution.
        fs::last_write_time(tmp, fs::file_time_type::clock::now() - std::chrono::hours(1));
        fs::rename(tmp, path);
    }
    std::array<std::vector<uint8_t>, 2> written;
    for (uint16_t block = 0; block < 2; ++block) {
        std::vector<uint8_t> w{0xC5, 0x02, static_cast<uint8_t>(block), 0, 0};
        w[4] = static_cast<uint8_t>(w[0] ^ w[1] ^ w[2] ^ w[3]);
        uint8_t dataXor = 0;
        for (size_t i = 0; i < 512; ++i) {
            const auto b = static_cast<uint8_t>(i * 11 + block * 0x40 + 1);
            w.push_back(b);
            dataXor ^= b;
        }
        w.push_back(dataXor);
        written[block].assign(w.begin() + 5, w.begin() + 517);
        for (uint8_t b : w) card.deviceSelectWrite(0x8, b);
    }
    std::vector<uint8_t> acks;
    for (int i = 0; i < 400000 && acks.size() < 10; ++i) {
        card.advanceCycles(static_cast<int>(perChar));
        while (card.rxQueueDepth()) acks.push_back(card.deviceSelectRead(0x8));
    }
    assert(acks.size() == 10 && "both writes answered");
    for (uint16_t block = 0; block < 2; ++block) {
        uint8_t dataXor = 0;
        for (uint8_t b : written[block]) dataXor ^= b;
        assert(acks[block * 5 + 4] == dataXor && "answered \"written\"");
    }

    card.stopListening();   // joins the writer: every queued block committed
    assert(!card.vsDriveActive());
    const auto readFile = [](const fs::path& p) {
        std::vector<uint8_t> bytes(static_cast<size_t>(fs::file_size(p)));
        std::ifstream(p, std::ios::binary).read(
            reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return bytes;
    };
    assert(readFile(path) == stranger && "(a) the stranger's file is byte-identical");
    const auto copies = guestCopies();
    assert(copies.size() == 1 && copies[0].extension() == ".po");
    assert(fs::equivalent(card.vsDrivePath(0), copies[0]) && "the settings name the guest's volume");
    const auto saved = readFile(copies[0]);
    assert(saved.size() == 1024);
    for (size_t b = 0; b < 2; ++b)
        assert(std::equal(written[b].begin(), written[b].end(), saved.begin() + static_cast<std::ptrdiff_t>(b * 512)) &&
               "(b) the copy holds every acknowledged write");
    for (const auto& c : copies) fs::remove(c);
    fs::remove(path);
}
