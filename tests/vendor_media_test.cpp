// SPDX-License-Identifier: GPL-3.0-or-later
// Optional guest-level regression checks. Run from the source directory.
#include "TestTempPath.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "Mockingboard.h"
#include "MediaWritePolicy.h"
#include "SocketUtil.h"
#include "SuperDriveGcrCard.h"
#include "SuperSerialCard.h"
#include "SuperSerialTcpTransport.h"
#include "SuperSerialTransport.h"
#include "TextScreenCapture.h"

#include <array>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace std::chrono_literals;
namespace fs = std::filesystem;

void check(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

struct Machine {
    EmulationController controller{AudioDevice::OutputMode::Offline};
    Memory& mem = controller.memory();
    M6502& cpu = controller.cpu();

    explicit Machine(bool iie)
    {
        mem.setIIEMode(iie);
        check(mem.loadAppleIIRom(iie ? "roms/apple2e.rom" : "roms/apple2p.rom"), "system ROM");
        if (!iie) cpu.setCpuMode(M6502::CpuMode::NMOS);
    }

    void reset() { cpu.hardReset(); mem.slotBus().reset(); }
    void frame() { cpu.run(17030); }
    void screen(const std::string& needle)
    {
        const auto text = pom2::captureTextScreen(mem).text;
        if (text.find(needle) == std::string::npos)
            throw std::runtime_error("Missing " + needle + " in\n" + text);
    }
};

void speech(const char* image, bool berzap)
{
    Machine m(false);
    auto disk = std::make_unique<DiskIICard>(6);
    disk->setCpu(&m.cpu);
    disk->setWriteBackEnabled(false);
    check(disk->loadBootRom("roms/disk2.rom") && disk->insertDisk(image), "Disk II");
    m.mem.slotBus().plug(6, std::move(disk));
    auto card = std::make_unique<MockingboardCard>(4, MockingboardCard::Variant::SoundI);
    auto& board = *card;
    board.setCpu(&m.cpu);
    check(board.loadSc01a("roms/sc01a.bin"), "SC-01A ROM");
    m.mem.slotBus().plug(4, std::move(card));
    m.reset();

    double energy = 0;
    int changes = 0, last = -1;
    std::vector<uint8_t> state;
    std::vector<int> phones;
    for (int i = 0; i < 3600; ++i) {
        if (berzap) {
            // Ctrl-C opens Controls. Five Right arrows select Sound/Speech.
            if (i == 1200) m.mem.queueKey(3);
            if (i >= 1400 && i < 1450 && i % 10 == 0) m.mem.queueKey(21);
            if (i == 1480) m.mem.queueKey(' ');
            if (i == 1540) m.mem.queueKey(13);
            if (i == 2740) m.mem.queueKey(' '); // start the first room
        } else if (i == 1600) {
            m.screen("SPEECH DEMONSTRATION");
            m.mem.queueKey('C');
        }
        m.frame();
        float samples[AudioDevice::kSampleRate / 60]{};
        board.audioSource()->fillAudioBuffer(samples, int(std::size(samples)));
        if (i < (berzap ? 2740 : 1600)) continue;
        for (double sample : samples) energy += sample * sample;
        // Sound I appends its input latch right after its 6522s and AYs.
        state.clear();
        board.appendSnapshotState(state);
        const int phone = state.at(6 + 2 * pom2::Via6522::kSnapshotBytes +
                                   2 * pom2::Ay3_8910::kSnapshotBytes) & 63;
        if (phone != last) { last = phone; ++changes; phones.push_back(phone); }
    }
    if (berzap) {
        // Match the game's speech input independently of the AY sound effects.
        const std::vector<int> phrase{25, 10, 24, 3, 27, 10, 12, 3, 63};
        check(std::search(phones.begin(), phones.end(), phrase.begin(), phrase.end()) != phones.end(),
              "Berzap! first room speech");
    } else {
        m.screen("SELECT A LETTER");
        check(changes > 20, "speech did not advance");
    }
    std::cout << "Sound/Speech I, phone runs " << changes << ", energy " << energy << '\n';
    check(std::isfinite(energy) && energy > 1, "speech did not advance");
}

#if POM2_HAS_SOCKETS
using namespace pom2;
struct Socket {
    socket_t fd;
    ~Socket() { if (isValidSocket(fd)) closeHostSocketValue(fd); }
};

void proterm(const char* image)
{
    // ProTERM writes its installation settings to the boot disk.
    const auto path = pom2test::tempDir() /
        ("pom2-proterm-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".po");
    fs::copy_file(image, path);
    struct Cleanup {
        fs::path file;
        ~Cleanup() { std::error_code ec; fs::remove(file, ec); }
    } cleanup{path};

    ensureSocketStack();
    Socket server{::socket(AF_INET, SOCK_STREAM, 0)};
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_c size = sizeof local;
    check(isValidSocket(server.fd) &&
          ::bind(server.fd, reinterpret_cast<sockaddr*>(&local), size) == 0 &&
          ::getsockname(server.fd, reinterpret_cast<sockaddr*>(&local), &size) == 0 &&
          ::listen(server.fd, 1) == 0, "loopback BBS");

    ScopedMediaWriteDefault writable(true);
    auto boot = [&](bool install) {
        Machine m(true);
        std::array<uint8_t, 32768> rom{};
        std::ifstream in("roms/341-0438-a.bin", std::ios::binary);
        check(bool(in.read(reinterpret_cast<char*>(rom.data()), rom.size())), "SuperDrive ROM");
        auto drive = std::make_unique<SuperDriveGcrCard>(rom);
        check(drive->mount(0, path.u8string()), "ProTERM disk");
        m.mem.slotBus().plug(5, std::move(drive));
        auto card = std::make_unique<SuperSerialCard>(2);
        auto& ssc = *card;
        std::ifstream firmware("roms/ssc_341-0065-a.bin", std::ios::binary);
        check(ssc.loadFirmware({std::istreambuf_iterator<char>(firmware), {}}), "SSC firmware");
        m.mem.slotBus().plug(2, std::move(card));
        m.reset();
        ssc.setCable(SuperSerialCard::Cable::Modem);
        ssc.setTransport(makeSuperSerialTcpTransport(ssc, 2, true));
        check(ssc.startListening(ntohs(local.sin_port)), "modem");

        auto type = [&](const std::string& keys, int frames, bool apple = false) {
            m.mem.setOpenAppleKey(apple);
            for (auto k : keys) { m.mem.queueKey(k); m.cpu.run(65000); }
            m.mem.setOpenAppleKey(false);
            for (int i = 0; i < frames; ++i) {
                m.frame();
                if (ssc.bytesTx()) std::this_thread::sleep_for(2ms);
            }
        };
        type("", 1200);
        if (install) {
            m.screen("Install Modem");
            type("H", 100);
            type("\r\r", 180);
            type(std::string(5, '\n'), 100); // Down to Apple Super Serial Card
            type("\r\r", 100);
            type("2\r\r", 130);
            type("N\r\r", 120);
            m.screen("ATX4&C0&D2");
            type("\r", 800);
            check(ssc.recentRxText().find("OK") != std::string::npos, "modem init");
            return;
        }
        m.screen("Main Menu");
        check(ssc.recentTxText().find("ATX4&C0&D2") != std::string::npos, "lost modem settings");
        type("D", 100);
        type("Q\r", 100);
        type("1\r\r\r", 150);
        type("\r", 350);
        m.screen("Online");
        check(waitSocket(server.fd, SocketWait::Read, 1000) == WaitResult::Ready, "no call");
        Socket peer{::accept(server.fd, nullptr, nullptr)};
        check(isValidSocket(peer.fd), "accept");
        type("HELLO\r", 100);
        std::string got;
        while (got.size() < 5 && waitSocket(peer.fd, SocketWait::Read, 1000) == WaitResult::Ready) {
            uint8_t bytes[64];
            auto n = recvSocket(peer.fd, bytes, sizeof bytes);
            if (n <= 0) break;
            got.append(reinterpret_cast<char*>(bytes), size_t(n));
        }
        check(got.find("HELLO") != std::string::npos, "guest TX");
        const uint8_t reply[] = "\r\nWELCOME APPLE II\r\n";
        constexpr int len = sizeof reply - 1;
        check(sendNoSignal(peer.fd, reply, len) == len, "BBS reply");
        type("", 100);
        m.screen("WELCOME APPLE II");
        type("H", 150, true);
        type("\r", 350);
        m.screen("Offline");
        check(!ssc.clientConnected(), "still connected");
    };
    boot(true); // Card destruction saves the temporary copy.
    boot(false); // Cold boot and call with the settings read back from disk.
    std::cout << "ProTERM 3.1, cold restart, Hayes 1200, Quick Dial, TX/RX and Hangup passed\n";
}
#endif
}

int main(int argc, char** argv) try {
    if (argc == 3 && std::string(argv[1]) == "speech") speech(argv[2], false);
    else if (argc == 3 && std::string(argv[1]) == "berzap") speech(argv[2], true);
#if POM2_HAS_SOCKETS
    else if (argc == 3 && std::string(argv[1]) == "proterm") proterm(argv[2]);
#endif
    else throw std::runtime_error("usage: test_vendor_media speech|berzap|proterm IMAGE");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
