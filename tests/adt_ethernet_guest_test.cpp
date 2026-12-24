// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// adt_ethernet_guest — ADTPro's real Ethernet client inside POM2, served by
// the virtual host of the emulated network (AdtGuestUdpBackend, 10.0.2.65):
// an unenhanced Apple //e with an Uthernet in slot 3 and NO host transport
// behind it — not a host socket is opened. The client's own IP stack (ip65)
// resolves the server by ARP and speaks UDP port 6502 to it; a disk image is
// received onto a formatted disk and compared byte for byte, then sent back.
// Twice: an Uthernet I (CS8900A), then an Uthernet II (W5100) — which the
// client drives in MACRAW mode, so its frames come the same way.
//
// ProDOS and the client are put in memory as ADTPro's bootstrap puts them
// (PD.raw at $2000, 2003G; adtproeth.raw at $0800, 800G) — the tape itself is
// `adt_cassette`'s business. The client's configuration block is set as its
// Config screen sets it ([C] ADTPro 2.1.0 `ethernet/ethconfig.asm:442-455` @
// 3580637b: PARMS, then ip_parms, then DEFAULT): no DHCP, the Apple at
// 10.0.2.15/24, the server at 10.0.2.65 — bytes a person would enter on that
// screen, which the test then opens and accepts. The code is ADTPro's,
// unmodified.
// SKIP (77) without roms/apple2e_unenh.rom or ADTPro's files.

#include "TestTempPath.h"
#include "DiskIICard.h"
#include "M6502.h"
#include "Memory.h"
#include "NetworkBackend.h"
#include "ResourcePaths.h"
#include "UthernetCard.h"
#include "UthernetIICard.h"
#include "adtpro/AdtAudioBootstrap.h"
#include "adtpro/AdtGuestUdpBackend.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace pom2;
constexpr double kHz = 1020484.0;
int failures = 0;

void check(bool ok, const std::string& what)
{
    std::printf("%s %s\n", ok ? "[ OK ]" : "[FAIL]", what.c_str());
    if (!ok) ++failures;
}

std::vector<uint8_t> slurp(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

class Machine
{
public:
    Machine(const fs::path& work, bool uthernet2) : work_(work), uthernet2_(uthernet2) {}

    bool build(const AdtEngine::Config& cfg, std::string& why)
    {
        const std::string rom = findResource("roms/apple2e_unenh.rom");
        if (rom.empty()) { why = "roms/apple2e_unenh.rom"; return false; }
        mem_.setCpu(&cpu_);
        mem_.clearRam();
        mem_.resetSoftSwitches();
        mem_.setIIEMode(true);
        if (!mem_.loadAppleIIRom(rom.c_str(), false)) { why = "ROM load"; return false; }

        blank_ = work_ / "blank.dsk";
        std::error_code ec;
        fs::remove(blank_, ec);
        {
            std::ofstream out(blank_, std::ios::binary);
            const std::vector<char> zeros(143360, 0);
            out.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
        }
        auto d2 = std::make_unique<DiskIICard>(6);
        if (!d2->insertBlankDisk(0, blank_.string())) { why = "blank disk"; return false; }
        d2->setWriteBackEnabled(true);   // a scratch file: written even under ctest
        disk_ = d2.get();
        mem_.slotBus().plug(6, std::move(d2));

        // The Uthernet, its only "network" the server's virtual host: the
        // machine's cycle counter is the engine's clock.
        auto net = std::make_unique<AdtGuestUdpBackend>(
            std::make_unique<NullNetworkBackend>(), [this] { return mem_.getCycleCounter(); }, kHz);
        if (!net->open(cfg, why)) return false;
        net_ = net.get();
        waitFor(&net->engine());
        if (uthernet2_) {
            auto card = std::make_unique<UthernetIICard>(3);
            card->setBackend(std::move(net));
            mem_.slotBus().plug(3, std::move(card));
        } else {
            auto card = std::make_unique<UthernetCard>(3);
            card->setBackend(std::move(net));
            mem_.slotBus().plug(3, std::move(card));
        }
        mem_.slotBus().reset();
        return true;
    }

    /// The engine whose file work the machine waits for: the client's
    /// timeouts are in MACHINE time, which this test runs as fast as the
    /// host can, while a file read or an fsync takes the host's own time
    /// (AdtEngine::working). With the wait, the same machine timeline
    /// comes out whatever the host's load.
    void waitFor(const AdtEngine* engine) { engine_ = engine; }
    void run(double seconds)
    {
        for (long t = 0; t < static_cast<long>(seconds * kHz);) {
            for (int i = 0; engine_ && i < 50000 && engine_->working(); ++i)
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            t += cpu_.run(4096);
        }
    }
    bool runUntil(const std::string& text, double seconds)
    {
        for (double t = 0; t < seconds; t += 0.25) {
            run(0.25);
            if (screen().find(text) != std::string::npos) return true;
        }
        return false;
    }
    bool monitor()
    {
        cpu_.setCpuMode(M6502::CpuMode::NMOS);
        cpu_.hardReset();
        run(1.5);
        cpu_.softReset();
        mem_.resetSoftSwitchesWarm();
        mem_.slotBus().reset();
        run(0.5);
        type("CALL -151\r");
        run(0.5);
        return screen().find("*") != std::string::npos;
    }
    void type(const std::string& keys) { mem_.pasteRawKeys(keys.data(), keys.size()); }
    void load(uint16_t at, const std::vector<uint8_t>& bytes)
    {
        for (std::size_t i = 0; i < bytes.size(); ++i) mem_.memWrite(static_cast<uint16_t>(at + i), bytes[i]);
    }
    std::string screen()
    {
        static const int rowBase[24] = {
            0x400, 0x480, 0x500, 0x580, 0x600, 0x680, 0x700, 0x780,
            0x428, 0x4A8, 0x528, 0x5A8, 0x628, 0x6A8, 0x728, 0x7A8,
            0x450, 0x4D0, 0x550, 0x5D0, 0x650, 0x6D0, 0x750, 0x7D0};
        std::string out;
        for (int r = 0; r < 24; ++r) {
            std::string line;
            for (int c = 0; c < 40; ++c) {
                uint8_t ch = static_cast<uint8_t>(mem_.peekMainRam(static_cast<uint16_t>(rowBase[r] + c)) & 0x7F);
                if (ch < 0x20) ch = static_cast<uint8_t>(ch + 0x40);
                line.push_back(static_cast<char>(ch));
            }
            while (!line.empty() && line.back() == ' ') line.pop_back();
            out += line + "\n";
        }
        return out;
    }
    void flushDisk() { if (disk_) disk_->flushPendingWrites(); }
    const fs::path& blank() const { return blank_; }
    AdtGuestUdpBackend& net() { return *net_; }

private:
    fs::path work_, blank_;
    bool uthernet2_;
    Memory mem_;
    M6502 cpu_{&mem_};
    DiskIICard* disk_ = nullptr;
    AdtGuestUdpBackend* net_ = nullptr;
    const AdtEngine* engine_ = nullptr;
};

/// 0 done (see `failures`), 77 skip.
int scenario(const fs::path& work, bool uthernet2)
{
    const std::string tag = uthernet2 ? "Uthernet II: " : "Uthernet I: ";
    const auto check = [&tag](bool ok, const std::string& what) { ::check(ok, tag + what); };
    std::string why;
    AdtAudioBootFile prodos, client;
    if (!loadAdtAudioBootFile(AdtAudioBoot::ProDOS, prodos, why) ||
        !loadAdtAudioBootFile(AdtAudioBoot::EthernetClient, client, why)) {
        std::printf("SKIP: %s\n", why.c_str());
        return 77;
    }
    const std::string disks = findFirstResource({"packaging/disks", "bundled_disks"});
    const fs::path adtDisk = fs::path(disks) / "ADTPRO-2.1.0.DSK";
    std::error_code ec;
    if (disks.empty() || !fs::exists(adtDisk)) {
        std::printf("SKIP: packaging/disks/ADTPRO-2.1.0.DSK unavailable\n");
        return 77;
    }
    fs::copy_file(adtDisk, work / "folder" / "ADTPRO-2.1.0.DSK", fs::copy_options::overwrite_existing, ec);

    // The client's parameters, where its Config screen keeps them.
    static const uint8_t defaults[] = {2, 0, 0, 1, 1, 0, 192, 168, 1, 18};   // slot 3 … DHCP yes, server
    const auto at = std::search(client.bytes.begin(), client.bytes.end(), std::begin(defaults), std::end(defaults));
    if (at == client.bytes.end()) {
        check(false, "the client's parameter block is where ethconfig.asm puts it");
        return 0;
    }
    static const uint8_t ours[] = {2, 0, 0, 1, 1, 1,             // slot 3, 1 block at once, DHCP: NO
                                   10, 0, 2, 65,                 // the server: the virtual host
                                   10, 0, 2, 15,                 // the Apple
                                   255, 255, 255, 0,
                                   10, 0, 2, 2};
    std::copy(std::begin(ours), std::end(ours), at);
    // …and the defaults the client starts from (DEFAULT, right after the
    // four addresses): the same indices.
    const auto defaultsAt = at + 6 + 16;
    if (client.bytes.end() - defaultsAt < 6 || !std::equal(std::begin(defaults), std::begin(defaults) + 6, defaultsAt)) {
        check(false, "the client's default indices follow its addresses");
        return 0;
    }
    defaultsAt[5] = 1;                                           // DHCP: NO

    AdtEngine::Config cfg;
    cfg.folder = (work / "folder").string();
    Machine m(work, uthernet2);
    if (!m.build(cfg, why)) {
        std::printf("SKIP: %s unavailable\n", why.c_str());
        return 77;
    }
    check(m.monitor(), "Ctrl-Reset, CALL -151: the Monitor's prompt");
    m.load(prodos.load, prodos.bytes);
    m.type(prodos.runCommand() + "\r");
    m.run(8.0);
    check(m.screen().find("PRODOS 8") != std::string::npos, "2003G: ProDOS starts");
    m.load(client.load, client.bytes);
    m.type(client.runCommand() + "\r");
    const bool up = m.runUntil("(R)ECEIVE", 30.0);
    check(up, "800G: ADTPro's Ethernet client shows its menu");
    if (!up) { std::printf("%s", m.screen().c_str()); return 0; }

    auto step = [&](const std::string& keys, const char* wait, double seconds, const char* what) {
        m.type(keys);
        const bool ok = m.runUntil(wait, seconds);
        check(ok, what);
        if (!ok) std::printf("%s", m.screen().c_str());
        return ok;
    };
    // The Config screen, accepted as it stands: that is what starts the
    // card ([C] ethconfig.asm:259 -> INITUTHER, uther.asm:49-90).
    bool ok = step("G", "SERVER IP ADDR  10.  0.  2. 65", 10.0, "Config shows the server at 10.0.2.65");
    check(m.screen().find("CONFIGURE DHCP   NO") != std::string::npos &&
              m.screen().find("LOCAL IP ADDR   10.  0.  2. 15") != std::string::npos,
          "no DHCP, the Apple at 10.0.2.15");
    ok = ok && step("\r", "(R)ECEIVE", 20.0, "Return: the card is started, back to the menu");
    ok = ok && step("F", "<I/O ERROR>", 60.0, "Format lists the blank disk");
    ok = ok && step("\x0A", "<I/O ERROR>", 1.0, "the arrow moves to it");
    ok = ok && step("\r", "VOLUME NAME", 10.0, "Return asks for its name");
    ok = ok && step("\r", "READY TO FORMAT", 10.0, "the name BLANK is taken");
    ok = ok && step("Y", "FORMAT ANOTHER", 60.0, "the disk is formatted");
    ok = ok && step("N", "(R)ECEIVE", 10.0, "back to the menu");
    m.run(1.0);
    ok = ok && step("R", "FILENAME", 10.0, "Receive asks for a file name");
    ok = ok && step("ADTPRO-2.1.0.DSK\r", "BLANK", 60.0,
                    "the size query reached 10.0.2.65 and its answer came back: the destination list shows");
    if (!ok) {
        std::printf("frames: %llu sent, %llu received, %llu dropped\n",
                    static_cast<unsigned long long>(m.net().framesSent()),
                    static_cast<unsigned long long>(m.net().framesReceived()),
                    static_cast<unsigned long long>(m.net().framesDropped()));
        std::printf("virtual host: %llu datagram(s) in, %llu out\n",
                    static_cast<unsigned long long>(m.net().datagramsIn()),
                    static_cast<unsigned long long>(m.net().datagramsOut()));
        return 0;
    }
    check(m.net().datagramsIn() >= 1 && m.net().datagramsOut() >= 1, "over the virtual host, in frames");
    m.type("\r");
    bool done = false;
    double took = 0.0;
    for (; took < 600.0 && !done; took += 0.5) {
        m.run(0.5);
        done = m.net().engine().status().transfers >= 1;
    }
    check(done, "the disk is received over the emulated Ethernet (280 blocks, " +
                    std::to_string(static_cast<int>(took)) + " s of machine time)");
    if (!done) std::printf("%s", m.screen().c_str());
    m.run(3.0);
    m.flushDisk();
    check(done && slurp(m.blank()) == slurp(adtDisk), "the disk written is ADTPRO-2.1.0.DSK, byte for byte");

    // And back.
    bool sendOk = step(" ", "(R)ECEIVE", 20.0, "a key: back to the menu");
    m.run(1.0);
    sendOk = sendOk && step("S", "FILENAME", 20.0, "Send asks for a file name");
    sendOk = sendOk && step("BACK\r", "SELECT SOURCE VOLUME", 60.0, "then for the volume to send");
    if (sendOk) {
        m.type("\r");
        bool sent = false;
        double t = 0.0;
        for (; t < 600.0 && !sent; t += 0.5) {
            m.run(0.5);
            sent = m.net().engine().status().transfers >= 2;
        }
        check(sent, "the disk is sent over the emulated Ethernet (" + std::to_string(static_cast<int>(t)) +
                        " s of machine time)");
        if (!sent) std::printf("%s", m.screen().c_str());
        check(sent && slurp(work / "folder" / "BACK.dsk") == slurp(adtDisk),
              "the file in the folder is the disk, byte for byte");
    }
    std::printf("virtual host: %llu datagram(s) in, %llu out\n",
                static_cast<unsigned long long>(m.net().datagramsIn()),
                static_cast<unsigned long long>(m.net().datagramsOut()));
    return 0;
}

} // namespace

int main()
{
    const fs::path work = pom2test::tempDir() / "pom2_adt_ethernet_guest_test";
    std::error_code ec;
    int rc = 0;
    for (const bool uthernet2 : {false, true}) {
        fs::remove_all(work, ec);
        fs::create_directories(work / "folder", ec);
        rc = scenario(work, uthernet2);   // the machine and its disk are gone when it returns
        fs::remove_all(work, ec);
        // A pass that skips must not hide the other pass's failures.
        if (rc == 77) {
            if (failures) { std::printf("%d check(s) failed\n", failures); return 1; }
            return 77;
        }
    }
    if (failures) { std::printf("%d check(s) failed\n", failures); return 1; }
    std::printf("adt_ethernet_guest: OK\n");
    return 0;
}
