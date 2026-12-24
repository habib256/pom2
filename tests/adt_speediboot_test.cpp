// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// Speediboot end to end, inside POM2: an Apple II with no DOS in memory, its
// serial port served by POM2's ADTPro server (AdtMachineTransport), started
// the way ADTPro's bootstrap page tells a person to — IN#2, Ctrl-A 14B
// (Return on a Super Serial Card, none on a //c) — then the loader, ProDOS
// and the ADTPro client come over the line and the client's menu shows.
// Then the client RECEIVES ADTPRO-2.1.0.DSK onto a blank disk in S6,D1: the
// disk that makes ADTPro bootable, as a newcomer makes it.
//
// Two machines: a //e enhanced with a Super Serial Card in slot 2 (Apple's
// EPROM, roms/ssc_341-0065-a.bin), and a //c on its modem port. SKIP (77)
// when a ROM or ADTPro's files are missing. [D] The procedure: ADTPro's
// bootstrap page @ 2.1.0, "Starting from bare metal".

#include "TestTempPath.h"
#include "DiskIICard.h"
#include "IWMDevice.h"
#include "M6502.h"
#include "Memory.h"
#include "ResourcePaths.h"
#include "SlotCardFactory.h"
#include "SuperSerialCard.h"
#include "SystemProfile.h"
#include "adtpro/AdtAutoStart.h"
#include "adtpro/AdtBootstrap.h"
#include "adtpro/AdtMachineTransport.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
constexpr double kHz = 1022727.0;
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
    Machine(bool iic, const fs::path& work) : iic_(iic), work_(work) {}

    bool build(std::string& why)
    {
        const std::string rom = pom2::findResource(iic_ ? "roms/apple2c-32Kv0.rom" : "roms/apple2e.rom");
        if (rom.empty()) { why = iic_ ? "roms/apple2c-32Kv0.rom" : "roms/apple2e.rom"; return false; }
        mem_.setCpu(&cpu_);
        mem_.clearRam();
        mem_.resetSoftSwitches();
        mem_.setIIEMode(true);
        if (iic_) {
            mem_.setIWM(&iwm_);
            mem_.setIWMAuthoritative(true);
        }
        if (!mem_.loadAppleIIRom(rom.c_str(), /*pickLowerHalf=*/iic_)) { why = "ROM load"; return false; }

        // A Disk II with a blank disk in drive 1 (the disk ADTPro writes).
        blank_ = work_ / (iic_ ? "blank_iic.dsk" : "blank_iie.dsk");
        std::error_code ec;
        fs::remove(blank_, ec);
        {   // 140 KB of zeros: insertBlankDisk erases what it mounts.
            std::ofstream out(blank_, std::ios::binary);
            const std::vector<char> zeros(143360, 0);
            out.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
        }
        auto d2 = std::make_unique<DiskIICard>(6);
        if (iic_) d2->setIWM(&iwm_);
        if (!d2->insertBlankDisk(0, blank_.string())) { why = "blank disk"; return false; }
        if (std::getenv("POM2_SPEEDIBOOT_APPLE_DISK2")) {   // exploration
            d2->loadBootRom(pom2::findResource("roms/disk2.rom"));
            d2->loadLssRom(pom2::findResource("roms/diskii_p6.rom"));
        }
        if (const char* second = std::getenv("POM2_SPEEDIBOOT_D2")) {   // exploration
            const fs::path copy = work_ / "drive2.dsk";
            fs::copy_file(second, copy, fs::copy_options::overwrite_existing, ec);
            d2->insertDisk(1, copy.string());
        }
        d2->setWriteBackEnabled(true);   // a scratch file: written even under ctest
        disk_ = d2.get();
        mem_.slotBus().plug(6, std::move(d2));

        auto ssc = std::make_unique<SuperSerialCard>(2);
        ssc->setBuiltInPort(iic_);
        if (!iic_ && factory_.loadSuperSerialFirmware(*ssc, pom2::SystemProfile::AppleIIe).empty()) {
            why = "roms/ssc_341-0065-a.bin";
            return false;
        }
        ssc->setCpuClock(kHz);
        // As the ADTPro Server window starts it (DevicePanelCoordinator).
        pom2::AdtEngine::Config cfg;
        cfg.folder = (work_ / "folder").string();
        fs::create_directories(cfg.folder, ec);
        const std::string disks = pom2::findFirstResource({"packaging/disks"});
        fs::copy_file(fs::path(disks) / "ADTPRO-2.1.0.DSK", fs::path(cfg.folder) / "ADTPRO-2.1.0.DSK",
                      fs::copy_options::overwrite_existing, ec);
        if (ec) { why = "packaging/disks/ADTPRO-2.1.0.DSK"; return false; }
        std::string err;
        cfg.bootstrap = pom2::loadAdtBootstrapFiles(err);
        if (!cfg.bootstrap) { why = err; return false; }
        auto transport = pom2::makeAdtTransport(*ssc, cfg, err);
        if (!transport) { why = err; return false; }
        ssc->setTransport(std::move(transport));
        ssc->setRawMode(true);
        ssc->setModemLinesTied(true);
        ssc->setPrinterTap(false);
        ssc->setCable(SuperSerialCard::Cable::NullModem);
        if (!iic_) ssc->setMode(SuperSerialCard::Mode::Communications);
        if (!ssc->startListening(0)) { why = "server start"; return false; }
        ssc_ = ssc.get();
        mem_.slotBus().plug(2, std::move(ssc));
        mem_.slotBus().reset();
        return true;
    }

    void run(double seconds)
    {
        for (long t = 0; t < static_cast<long>(seconds * kHz);) t += cpu_.run(4096);
    }
    std::array<uint8_t, 64> screenHoles()
    {
        std::array<uint8_t, 64> holes{};
        for (unsigned row = 0; row < 8; ++row)
            for (unsigned slot = 0; slot < 8; ++slot)
                holes[8 * row + slot] = mem_.memRead(0x478 + 0x80 * row + slot);
        return holes;
    }

    bool runUntil(const std::string& text, double seconds)
    {
        for (double t = 0; t < seconds; t += 0.25) {
            run(0.25);
            if (screen().find(text) != std::string::npos) return true;
        }
        return false;
    }

    /// Power on, then Ctrl-Reset before a disk loads: the ] prompt, no DOS.
    bool bareMetal()
    {
        cpu_.setCpuMode(M6502::CpuMode::CMOS);
        cpu_.hardReset();
        run(1.5);                     // the drive spins on the blank disk
        cpu_.softReset();             // Ctrl-Reset
        mem_.resetSoftSwitchesWarm();
        mem_.slotBus().reset();
        run(0.5);
        return screen().find("]") != std::string::npos;
    }

    void type(const std::string& keys) { mem_.pasteRawKeys(keys.data(), keys.size()); }
    std::size_t keysPending() const { return mem_.pendingPasteSize(); }

    /// Power off and on: RAM lost, the disk in S6,D1 boots.
    void powerCycle()
    {
        mem_.clearRam();
        mem_.resetSoftSwitches();
        mem_.slotBus().reset();
        cpu_.hardReset();
    }

    std::string screen()
    {
        static const int rowBase[24] = {
            0x400, 0x480, 0x500, 0x580, 0x600, 0x680, 0x700, 0x780,
            0x428, 0x4A8, 0x528, 0x5A8, 0x628, 0x6A8, 0x728, 0x7A8,
            0x450, 0x4D0, 0x550, 0x5D0, 0x650, 0x6D0, 0x750, 0x7D0};
        const bool eighty = mem_.getDisplayState().eightyCol;
        const uint8_t* aux = mem_.auxData();
        std::string out;
        for (int r = 0; r < 24; ++r) {
            std::string line;
            for (int c = 0; c < (eighty ? 80 : 40); ++c) {
                const uint16_t a = static_cast<uint16_t>(rowBase[r] + (eighty ? c / 2 : c));
                uint8_t ch = static_cast<uint8_t>(((eighty && (c & 1) == 0) ? aux[a] : mem_.peekMainRam(a)) & 0x7F);
                if (ch < 0x20) ch = static_cast<uint8_t>(ch + 0x40);
                line.push_back(static_cast<char>(ch));
            }
            while (!line.empty() && line.back() == ' ') line.pop_back();
            out += line + "\n";
        }
        return out;
    }

    pom2::AdtEngine* engine() { return ssc_ ? ssc_->adtEngine() : nullptr; }
    void prodosDevices()   // exploration: ProDOS's DEVCNT / DEVLST, MACHID
    {
        std::printf("MACHID $%02X DEVCNT $%02X DEVLST:", mem_.peekMainRam(0xBF98), mem_.peekMainRam(0xBF31));
        for (int i = 0; i < 14; ++i) std::printf(" %02X", mem_.peekMainRam(static_cast<uint16_t>(0xBF32 + i)));
        std::printf("\nDEVADR S6D1 $%02X%02X, $BF00: %02X %02X %02X\n", mem_.peekMainRam(0xBF1D), mem_.peekMainRam(0xBF1C),
                    mem_.peekMainRam(0xBF00), mem_.peekMainRam(0xBF01), mem_.peekMainRam(0xBF02));
    }
    void diagnose()
    {
        if (!ssc_) return;
        const auto d = ssc_->captureSerialDiagnostics();
        std::printf("card: %.0f baud, %llu byte(s) rx, %llu tx, tx queue %zu, rx queue %zu; "
                    "DCD %d DSR %d CTS %d\n", d.baud,
                    static_cast<unsigned long long>(d.bytesRx), static_cast<unsigned long long>(d.bytesTx),
                    ssc_->txQueueDepth(), ssc_->rxQueueDepth(), d.lines.dcd, d.lines.dsr, d.lines.cts);
        std::printf("last tx:");
        for (const auto& b : d.tx) std::printf(" %02X", b.value);
        const uint16_t pc = cpu_.getProgramCounter();
        std::printf("\nPC $%04X:", pc);
        for (int i = -16; i < 32; ++i) std::printf(" %02X", mem_.peekMainRam(static_cast<uint16_t>(pc + i)));
        std::printf("\n");
    }
    void flushDisk() { if (disk_) disk_->flushPendingWrites(); }
    const fs::path& blank() const { return blank_; }
    void stop() { if (ssc_) ssc_->stopListening(); }

private:
    bool iic_;
    fs::path work_;
    fs::path blank_;
    Memory mem_;
    M6502 cpu_{&mem_};
    pom2::IWMDevice iwm_;
    pom2::SlotCardFactory factory_;
    SuperSerialCard* ssc_ = nullptr;
    DiskIICard* disk_ = nullptr;
};

/// 0 pass, 1 fail, 77 skip.
int scenario(bool iic)
{
    const char* tag = iic ? "//c modem port" : "//e SSC slot 2";
    const fs::path work = pom2test::tempDir() / (iic ? "pom2_speediboot_iic" : "pom2_speediboot_iie");
    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(work, ec);
    Machine m(iic, work);
    std::string why;
    if (!m.build(why)) {
        std::printf("SKIP %s: %s unavailable\n", tag, why.c_str());
        return 77;
    }
    const int before = failures;
    check(m.bareMetal(), std::string(tag) + ": Ctrl-Reset gives the ] prompt");

    // [D] ADTPro: IN#2, then Ctrl-A 14B — Return on a Super Serial Card,
    // none on a //c (its firmware takes the command on the B) — then the
    // server's start-up program. Done by AdtAutoStart, the sequence behind
    // the window's one button for the Apple II inside POM2, on this
    // machine's own time: the keys in one paste (its line-at-a-time hold
    // keeps Ctrl-A back until IN#2 has been taken), then the loader.
    struct Driver final : pom2::AdtAutoStart::Driver {
        Machine& m;
        double   t = 0.0;
        explicit Driver(Machine& machine) : m(machine) {}
        bool type(const std::string& keys) override { m.type(keys); return true; }
        std::size_t keysPending() override { return m.keysPending(); }
        bool startLoader(std::string& error) override
        {
            pom2::AdtEngine* engine = m.engine();
            return engine && engine->startLoader(error);
        }
        bool play(pom2::AdtAudioBoot, std::string& error) override { error = "no cassette here"; return false; }
        bool playing() override { return false; }
        double now() override { return t; }
    } driver(m);
    pom2::AdtAutoStart autoStart;
    // 14: the Ctrl-A code of 9600 baud ([D] ADTPro's bootstrap page @ 2.1.0,
    // "<ctrl-A>14B"; AdtProServerPanel::sscBaudCode).
    autoStart.begin(pom2::AdtAutoStart::serial(2, 14, iic), 0.0);
    for (int i = 0; i < 400 && autoStart.advance(driver); ++i) {
        m.run(0.05);
        driver.t += 0.05;
    }
    check(autoStart.finished(), std::string(tag) + ": the one button's sequence ran to its end " + autoStart.error());
    pom2::AdtEngine* e = m.engine();
    const bool client = m.runUntil("(R)ECEIVE", 90.0);
    check(client, std::string(tag) + ": the ADTPro client starts");
    if (!client) {
        std::printf("%s", m.screen().c_str());
        if (e) {
            const auto s = e->status();
            std::printf("server: %s; %llu request(s), %llu in, %llu out\n", s.activity.c_str(),
                        static_cast<unsigned long long>(s.requests),
                        static_cast<unsigned long long>(s.bytesIn),
                        static_cast<unsigned long long>(s.bytesOut));
        }
        m.diagnose();
        m.stop();
        return failures > before ? 1 : 0;
    }
    if (std::getenv("POM2_SPEEDIBOOT_KEYS")) {
        // Exploration: POM2_SPEEDIBOOT_KEYS="F|..." types each key group,
        // then shows the screen (^X a control key, ~ Return, ` Escape).
        m.prodosDevices();
    } else {
        // ── The ADTPro disk, made by the client ───────────────────────────
        // [D] ADTPro's bootstrap page: format a disk with the client, then
        // Receive ADTPRO-2.1.0.DSK onto it. The client's own screens, read
        // from its menus: F, the volume list (the blank disk shows as
        // <I/O ERROR>; ProDOS retries on it for seconds), Ctrl-J to it,
        // Return, the name (BLANK), Y; then R, the file name, Return on
        // the destination it remembers (S6,D1).
        auto step = [&](const std::string& keys, const char* wait, double seconds, const char* what) {
            m.type(keys);
            const bool ok = m.runUntil(wait, seconds);
            check(ok, std::string(tag) + ": " + what);
            if (!ok) std::printf("%s", m.screen().c_str());
            return ok;
        };
        bool ok = step("F", "<I/O ERROR>", 60.0, "Format lists the blank disk");
        ok = ok && step("\x0A", "<I/O ERROR>", 1.0, "the arrow moves to it");
        ok = ok && step("\r", "VOLUME NAME", 10.0, "Return asks for its name");
        ok = ok && step("\r", "READY TO FORMAT", 10.0, "the name BLANK is taken");
        ok = ok && step("Y", "FORMAT ANOTHER", 60.0, "the disk is formatted");
        ok = ok && step("N", "(R)ECEIVE", 10.0, "back to the menu");
        m.run(1.0);
        const auto beforeReceive = m.screenHoles();
        ok = ok && step("R", "FILENAME", 10.0, "Receive asks for a file name");
        ok = ok && step("ADTPRO-2.1.0.DSK\r", "BLANK", 60.0, "the destination list shows BLANK");
        if (ok) {
            m.type("\r");
            bool done = false;
            for (double t = 0; t < 180.0 && !done; t += 0.5) {
                m.run(0.5);
                done = e && e->status().transfers >= 1;
            }
            check(done, std::string(tag) + ": the disk is received (280 blocks)");
            m.run(2.0);
            if (!iic) {
                const auto afterReceive = m.screenHoles();
                for (unsigned i = 0; i < beforeReceive.size(); ++i) {
                    const unsigned slot = i % 8;
                    if (beforeReceive[i] != afterReceive[i])
                        std::printf("Receive $%04X: $%02X -> $%02X\n", 0x478 + 0x80 * (i / 8) + slot,
                                    beforeReceive[i], afterReceive[i]);
                    if (i != 56 && beforeReceive[i] != afterReceive[i])
                        check(false, "Receive changed a serial or neighbouring slot's screen hole");
                }
            }
            m.flushDisk();
            const std::vector<uint8_t> got = slurp(m.blank());
            const std::vector<uint8_t> want = slurp(fs::path(pom2::findResource("packaging/disks/ADTPRO-2.1.0.DSK")));
            check(!want.empty() && got == want,
                  std::string(tag) + ": the disk written is ADTPRO-2.1.0.DSK, byte for byte");
            // And it boots: power off, power on, ADTPro from the disk.
            m.stop();
            m.powerCycle();
            // ADTPro's disk asks for the connection type first.
            check(m.runUntil("CONNECTION TYPE", 60.0), std::string(tag) + ": the disk boots ADTPro");
            m.type("S");
            check(m.runUntil("(R)ECEIVE", 30.0), std::string(tag) + ": its serial client starts");
            if (failures) std::printf("%s", m.screen().c_str());
        }
    }
    if (const char* keys = std::getenv("POM2_SPEEDIBOOT_KEYS")) {
        std::string all = keys, group;
        for (size_t i = 0; i <= all.size(); ++i) {
            if (i == all.size() || all[i] == '|') {
                std::string k;
                for (size_t j = 0; j < group.size(); ++j) {
                    if (group[j] == '^' && j + 1 < group.size()) { k.push_back(static_cast<char>(group[++j] & 0x1F)); continue; }
                    if (group[j] == '~') { k.push_back('\r'); continue; }
                    if (group[j] == '`') { k.push_back(27); continue; }
                    k.push_back(group[j]);
                }
                m.type(k);
                m.run(std::getenv("POM2_SPEEDIBOOT_WAIT") ? std::atof(std::getenv("POM2_SPEEDIBOOT_WAIT")) : 3.0);
                std::printf("--- after [%s]\n%s", group.c_str(), m.screen().c_str());
                group.clear();
            } else group.push_back(all[i]);
        }
    }
    m.stop();
    fs::remove_all(work, ec);
    return failures > before ? 1 : 0;
}

} // namespace

int main()
{
    const int iie = scenario(false);
    const int iic = scenario(true);
    if (failures) { std::printf("FAILED: %d\n", failures); return 1; }
    if (iie == 77 && iic == 77) return 77;
    std::puts("PASS: adt_speediboot");
    return 0;
}
