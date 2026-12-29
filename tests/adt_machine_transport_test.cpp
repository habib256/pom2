// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// POM2's ADTPro server behind the EMULATED serial card (AdtMachineTransport):
// what the card adds to the engine (adt_engine_test pins the protocol).
//   * Speediboot: the loader reaches the guest at the line's rate, and the
//     pause after each line is MACHINE time (the host-pacing law): counted in
//     the card's cycles, not the host's clock;
//   * what the guest sends while the loader types (an echo) is dropped;
//   * a request the engine's worker answers (a file's size: file I/O, off
//     the CPU thread) still reaches the guest through the card;
//   * the window's view of it: SuperSerialCard::adtEngine, its status.

#include "TestTempPath.h"
#include "SuperSerialCard.h"
#include "adtpro/AdtMachineTransport.h"
#include "adtpro/AdtVolumeClaim.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

using Bytes = std::vector<uint8_t>;

Bytes request(uint8_t cmd, const std::string& name)
{
    Bytes payload;
    for (char c : name) payload.push_back(static_cast<uint8_t>(c) | 0x80);
    payload.push_back(0);
    const auto lo = static_cast<uint8_t>(payload.size()), hi = static_cast<uint8_t>(payload.size() >> 8);
    Bytes out{0xC1, lo, hi, cmd, static_cast<uint8_t>(0xC1 ^ lo ^ hi ^ cmd)};
    uint8_t check = 0;
    for (uint8_t b : payload) { out.push_back(b); check ^= b; }
    out.push_back(check);
    return out;
}

void send(SuperSerialCard& card, const Bytes& bytes)
{
    for (uint8_t b : bytes) card.deviceSelectWrite(0x8, b);
}

} // namespace

int main()
{
    namespace fs = std::filesystem;
    const fs::path dir = pom2test::tempDir() /
                         ("pom2_adt_machine_" + std::to_string(static_cast<long>(
                              std::chrono::steady_clock::now().time_since_epoch().count() & 0xFFFFFF)));
    fs::create_directories(dir);
    {
        std::ofstream out(dir / "GAME.PO", std::ios::binary);
        const Bytes ten(10 * 512, 0x5A);
        out.write(reinterpret_cast<const char*>(ten.data()), static_cast<std::streamsize>(ten.size()));
    }
    auto files = std::make_shared<pom2::AdtBootstrapFiles>();
    files->loader = "CALL -151\r\n300G\r\n";
    files->prodos = Bytes(300, 0x42);
    files->client = Bytes(200, 0x24);

    SuperSerialCard card(2);
    pom2::AdtEngine::Config config;
    config.folder = dir.string();
    config.bootstrap = files;
    std::string error;
    auto transport = pom2::makeAdtTransport(card, config, error);
    CHECK(transport && error.empty());
    card.setTransport(std::move(transport));
    card.setRawMode(true);
    card.setModemLinesTied(true);
    card.deviceSelectWrite(0xA, 0x01);   // DTR asserted, RX enabled
    card.deviceSelectWrite(0xB, 0x0E);   // 9600 baud, 8N1: Ctrl-A 14B
    CHECK(card.startListening(0));
    pom2::AdtEngine* engine = card.adtEngine();
    CHECK(engine != nullptr);
    if (!engine) return 1;
    CHECK(card.adtFolder() == dir.string());

    // ── Speediboot ──────────────────────────────────────────────────────
    constexpr double kClock = 1022727.0;
    const double perChar = kClock / 960.0;          // 9600 baud, 10 bits a character
    CHECK(engine->startLoader(error));
    Bytes got;
    std::vector<double> at;                         // the machine cycle each byte arrived
    double now = 0.0;
    auto run = [&](double cycles) {
        for (double done = 0.0; done < cycles; done += perChar / 4.0) {
            card.advanceCycles(static_cast<int>(perChar / 4.0));
            now += static_cast<int>(perChar / 4.0);
            while (card.rxQueueDepth()) { got.push_back(card.deviceSelectRead(0x8)); at.push_back(now); }
        }
    };
    run(perChar * 20.0);
    const Bytes line1{'C', 'A', 'L', 'L', ' ', '-', '1', '5', '1', 0x8D};
    CHECK(got == line1);                            // the first line, then its pause
    send(card, {0xC1, 0xC3, 0xC1, 0xCC});           // the Monitor's echo: not a request
    run(kClock * 0.6);
    CHECK(got.size() == 15);
    if (got.size() == 15) {
        CHECK((Bytes(got.begin() + 10, got.end()) == Bytes{'3', '0', '0', 'G', 0x8D}));
        // [D] ADTPro: 500 ms after each of the first four lines — here in the
        // guest's time, whatever the host did meanwhile.
        const double gap = (at[10] - at[0]) / kClock;
        CHECK(gap > 0.49 && gap < 0.52);
    }
    CHECK(engine->loaderSending());                 // the last line's pause
    run(kClock * 0.1);
    CHECK(engine->loaderSending());                 // 500 ms too: one of the first four
    run(kClock * 0.5);
    CHECK(!engine->loaderSending());

    // The loader asks for ProDOS ('2'), at full speed on the guest's side.
    card.deviceSelectWrite(0xB, 0x0F);               // 19200: the run speed here
    got.clear();
    send(card, {0xC1, 1, 0, 0xC6, static_cast<uint8_t>(0xC1 ^ 1 ^ 0xC6), 0xB2, 0xB2});
    for (int i = 0; i < 4000 && got.size() < 303; ++i) {
        card.advanceCycles(static_cast<int>(kClock / 1920.0));
        while (card.rxQueueDepth()) got.push_back(card.deviceSelectRead(0x8));
    }
    CHECK(got.size() == 303 && got[0] == 'P' && got[1] == 0x2C && got[2] == 0x01 && got[3] == 0x42);

    // ── A request the worker answers: the size of GAME.PO ───────────────
    got.clear();
    send(card, request(0xDA, "GAME.PO"));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (got.size() < 3 && std::chrono::steady_clock::now() < deadline) {
        card.advanceCycles(static_cast<int>(kClock / 1920.0));
        while (card.rxQueueDepth()) got.push_back(card.deviceSelectRead(0x8));
        if (got.size() < 3) std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    CHECK((got == Bytes{10, 0, 0}));                // ten blocks, found

    const pom2::AdtEngine::Status status = engine->status();
    CHECK(status.requests >= 2);
    CHECK(status.bytesIn > 0 && status.bytesOut > 300);

    card.stopListening();

    // ── One image, one writer (bug hunt 2026-12-08) ─────────────────────
    // The emulated machine's server claims its volumes as the real Apple's
    // does. It used to claim nothing: the same volume could be served to
    // both targets, or sit on both drives, and inside one process neither
    // writer diverts.
    {
        const std::string work = (dir / "WORK.PO").string();
        {
            std::ofstream out(work, std::ios::binary);
            const Bytes blocks(280 * 512, 0);
            out.write(reinterpret_cast<const char*>(blocks.data()), static_cast<std::streamsize>(blocks.size()));
        }
        pom2::AdtEngine::Config vol;
        vol.volumes = {work, work};
        std::string why;
        CHECK(!pom2::makeAdtTransport(card, vol, why));          // on both drives
        CHECK(why.find("both drives") != std::string::npos);
        CHECK(!pom2::mediaFileServed(work));                     // a refusal holds nothing

        vol.volumes = {work, ""};
        why.clear();
        auto first = pom2::makeAdtTransport(card, vol, why);
        CHECK(first && why.empty());
        std::string by;
        CHECK(pom2::mediaFileServed(work, &by));
        CHECK(by.find("Apple II in POM2") != std::string::npos);

        // A second server — another card, or the real Apple's (the same
        // claim, AdtVolumeClaim.h) — is refused while the first serves.
        SuperSerialCard other(1);
        why.clear();
        CHECK(!pom2::makeAdtTransport(other, vol, why));
        CHECK(why.find("already served") != std::string::npos);
        pom2::AdtVolumeClaim real;
        why.clear();
        CHECK(!real.claim(vol.volumes, "the ADTPro Server (Tools > ADTPro Server)", why));
        CHECK(why.find("already served") != std::string::npos);

        // Stop frees the file; a restart claims it again, and is refused
        // when somebody took it meanwhile.
        pom2::SuperSerialTransport* raw = first.get();
        card.setTransport(std::move(first));
        CHECK(card.startListening(0));
        CHECK(pom2::mediaFileServed(work));
        card.stopListening();
        CHECK(!pom2::mediaFileServed(work));
        CHECK(real.claim(vol.volumes, "the ADTPro Server (Tools > ADTPro Server)", why));
        CHECK(!card.startListening(0));
        real.release();
        CHECK(card.startListening(0));
        CHECK(pom2::mediaFileServed(work));
        CHECK(!raw->vsDriveReadOnly(0));
        card.stopListening();
        CHECK(!pom2::mediaFileServed(work));

        // The read-only state shown is the one in effect: a file the host
        // protects is served read-only whatever was asked.
        std::error_code pe;
        fs::permissions(work, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write,
                        fs::perm_options::remove, pe);
        bool hostRefusesWrites = false;
        if (std::FILE* f = std::fopen(work.c_str(), "r+b")) std::fclose(f);   // root writes anyway
        else hostRefusesWrites = true;
        if (!pe && hostRefusesWrites) {
            why.clear();
            auto protectedVolume = pom2::makeAdtTransport(other, vol, why);
            CHECK(protectedVolume && why.empty());
            if (protectedVolume) CHECK(protectedVolume->vsDriveReadOnly(0));
        }
        fs::permissions(work, fs::perms::owner_write, fs::perm_options::add, pe);
    }

    std::error_code ec;
    fs::remove_all(dir, ec);
    if (failures) { std::printf("FAILED: %d\n", failures); return 1; }
    std::puts("PASS: adt_machine_transport");
    return 0;
}
