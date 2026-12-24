// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// adt_cassette — the ADTPro Server's cassette transport against the real
// Monitor ROM and ADTPro's real audio client, inside POM2: an unenhanced
// Apple //e (the Autostart Monitor's tape routines, as a ][+ has them), its
// cassette jacks on an AdtCassetteLine.
//
//   1. The Monitor WRITES (`300.33FW`): what it puts on the tape is read by
//      POM2's decoder — the format of AdtAudioCodec.h is the ROM's own. The
//      half-cycle lengths the ROM really makes are printed.
//   2. The Monitor READS (`800.xxxxR`) a bootstrap file POM2 encodes, with
//      ADTPro's 7000-cycle leader: every byte lands, no ERR.
//   3. ADTPro's audio bootstrap, as its manual has a person do it
//      ([D] ADTPro 2.1.0 doc/src/site/apt/bootstrapaudio.apt @ 3580637b,
//      "Starting from bare metal"): Ctrl-Reset, CALL -151, 2000.xxxxR
//      (ProDOS), 2003G, 800.xxxxR (the cassette client), 800G — the client's
//      menu shows. Then the client's own transfers over the cassette line: a
//      disk image received from the folder onto a formatted disk, compared
//      byte for byte, and the same disk sent back to the folder.
// SKIP (77) without roms/apple2e_unenh.rom or ADTPro's files.

#include "TestTempPath.h"
#include "CassetteDevice.h"
#include "DiskIICard.h"
#include "HostIoEpoch.h"
#include "M6502.h"
#include "Memory.h"
#include "ResourcePaths.h"
#include "adtpro/AdtAudioBootstrap.h"
#include "adtpro/AdtAutoStart.h"
#include "adtpro/AdtAudioCodec.h"
#include "adtpro/AdtCassetteLine.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace pom2;
constexpr double kHz = 1020484.0;      // an NTSC machine's cycles per second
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
    explicit Machine(const fs::path& work) : work_(work) {}

    bool build(std::string& why)
    {
        const std::string rom = findResource("roms/apple2e_unenh.rom");
        if (rom.empty()) { why = "roms/apple2e_unenh.rom"; return false; }
        mem_.setCpu(&cpu_);
        mem_.clearRam();
        mem_.resetSoftSwitches();
        mem_.setIIEMode(true);
        if (!mem_.loadAppleIIRom(rom.c_str(), false)) { why = "ROM load"; return false; }
        mem_.setCassetteDevice(&deck_);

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
        mem_.slotBus().reset();
        return true;
    }
    ~Machine() { mem_.setCassetteDevice(nullptr); }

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
    /// Power on, Ctrl-Reset before a disk loads, then the Monitor.
    bool monitor()
    {
        cpu_.setCpuMode(M6502::CpuMode::NMOS);
        cpu_.hardReset();
        run(1.5);
        cpu_.softReset();
        mem_.resetSoftSwitchesWarm();
        mem_.slotBus().reset();
        run(0.5);
        if (screen().find("]") == std::string::npos) return false;
        type("CALL -151\r");
        run(0.5);
        return lastLine().find("*") != std::string::npos;
    }
    /// Ctrl-Reset: back to the ] prompt.
    void ctrlReset()
    {
        cpu_.softReset();
        mem_.resetSoftSwitchesWarm();
        mem_.slotBus().reset();
        run(0.5);
    }
    void type(const std::string& keys) { mem_.pasteRawKeys(keys.data(), keys.size()); }
    std::size_t keysPending() const { return mem_.pendingPasteSize(); }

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
    std::string lastLine()
    {
        const std::string s = screen();
        std::size_t end = s.find_last_not_of("\n ");
        if (end == std::string::npos) return {};
        const std::size_t begin = s.rfind('\n', end);
        return s.substr(begin == std::string::npos ? 0 : begin + 1, end - (begin == std::string::npos ? 0 : begin));
    }
    uint8_t peek(uint16_t a) { return mem_.peekMainRam(a); }
    void poke(uint16_t a, uint8_t v) { mem_.memWrite(a, v); }
    CassetteDevice& deck() { return deck_; }
    void flushDisk() { if (disk_) disk_->flushPendingWrites(); }
    const fs::path& blank() const { return blank_; }
    uint16_t pc() { return cpu_.getProgramCounter(); }

private:
    fs::path work_, blank_;
    Memory mem_;
    M6502 cpu_{&mem_};
    CassetteDevice deck_;
    DiskIICard* disk_ = nullptr;
    const AdtEngine* engine_ = nullptr;
};

/// Exploration (POM2_CASSETTE_TRACE=1): the guest's edges and reads, counted,
/// in front of the server's line.
class Tee final : public CassetteLine
{
public:
    explicit Tee(CassetteLine& next) : next_(next) {}
    void outputToggled(uint64_t cycle) override
    {
        if (have_) ++histogram_[std::min<uint64_t>(cycle - last_, 5000)];
        last_ = cycle;
        have_ = true;
        ++toggles_;
        next_.outputToggled(cycle);
    }
    bool inputPositive(uint64_t cycle) override { ++reads_; return next_.inputPositive(cycle); }
    void report()
    {
        std::printf("guest: %llu edge(s), %llu read(s); half-cycles (count):",
                    static_cast<unsigned long long>(toggles_), static_cast<unsigned long long>(reads_));
        for (const auto& [cycles, count] : histogram_) std::printf(" %llu (%d)", static_cast<unsigned long long>(cycles), count);
        std::printf("\n");
        histogram_.clear();
        toggles_ = reads_ = 0;
    }
private:
    CassetteLine& next_;
    uint64_t last_ = 0, toggles_ = 0, reads_ = 0;
    bool have_ = false;
    std::map<uint64_t, int> histogram_;
};

/// The line alone, driven by hand (bug hunt 2026-12-09): a time jump drops
/// what was in hand instead of waiting for the counter to climb back to its
/// old stamps; the exchanges count as host I/O, an idle poll does not; a
/// Cancel reaches a file that has just started.
void lineUnits(const fs::path& work)
{
    AdtEngine::Config cfg;
    cfg.folder = (work / "folder").string();
    AdtCassetteLine line(1020484.0);
    std::string err;
    check(line.open(cfg, err), "line opens: " + err);
    const std::vector<uint8_t> bytes(64, 0xA5);

    // A file starts at a late stamp; then the deck's counter moves back
    // near 0 (a rewind, a session load). Kept, the transmission waited
    // ~1e9 cycles for its next edge and refused every file meanwhile.
    check(line.sendFile(bytes, adtaudio::kBootstrapLeaderCycles), "file queued");
    uint64_t c = 1'000'000'000ull;
    line.inputPositive(c);
    check(line.status().sending && line.status().file, "file playing");
    line.inputPositive(100);
    check(!line.status().sending, "a time jump drops the file in hand");
    check(line.sendFile(bytes, adtaudio::kBootstrapLeaderCycles), "a new file is taken after the jump");

    // Host I/O: the edges of a transmission come IN; an idle poll does not.
    const uint64_t ex0 = hostExchangeEpoch().load();
    c = 200;
    line.inputPositive(c);                        // picks the file up
    for (int i = 0; i < 2000; ++i) line.inputPositive(c += 500);
    check(hostExchangeEpoch().load() > ex0, "edges delivered count as an exchange");
    line.cancelSend();
    line.inputPositive(c += 500);
    check(!line.status().sending, "Cancel stops a file being played");
    for (int i = 0; i < 100; ++i) line.inputPositive(c += 500);
    const uint64_t ex1 = hostExchangeEpoch().load();
    for (int i = 0; i < 1000; ++i) line.inputPositive(c += 500);
    check(hostExchangeEpoch().load() == ex1, "an idle poll is no exchange");
    const uint64_t io0 = hostIoEpoch().load();
    line.outputToggled(c += 500);
    check(hostIoEpoch().load() > io0, "the guest's output reaches the server: host I/O");
    line.close();
}

/// 0 done (see `failures`), 77 skip.
int scenario(const fs::path& work)
{
    std::error_code ec;

    std::string why;
    AdtAudioBootFile prodos, client, serialClient;
    if (!loadAdtAudioBootFile(AdtAudioBoot::ProDOS, prodos, why) ||
        !loadAdtAudioBootFile(AdtAudioBoot::AudioClient, client, why) ||
        !loadAdtAudioBootFile(AdtAudioBoot::SerialClient, serialClient, why)) {
        std::printf("SKIP: %s\n", why.c_str());
        return 77;
    }
    const std::string disks = findFirstResource({"packaging/disks", "bundled_disks"});
    const fs::path adtDisk = fs::path(disks) / "ADTPRO-2.1.0.DSK";
    if (disks.empty() || !fs::exists(adtDisk)) {
        std::printf("SKIP: packaging/disks/ADTPRO-2.1.0.DSK unavailable\n");
        return 77;
    }
    fs::copy_file(adtDisk, work / "folder" / "ADTPRO-2.1.0.DSK", fs::copy_options::overwrite_existing, ec);

    Machine m(work);
    if (!m.build(why)) {
        std::printf("SKIP: %s unavailable\n", why.c_str());
        return 77;
    }
    check(m.monitor(), "Ctrl-Reset, CALL -151: the Monitor's prompt");

    // ── 1. The Monitor writes, POM2 decodes ─────────────────────────────
    {
        std::vector<uint8_t> want;
        for (int i = 0; i < 0x40; ++i) {
            const auto v = static_cast<uint8_t>(i * 37 + 11);
            m.poke(static_cast<uint16_t>(0x300 + i), v);
            want.push_back(v);
        }
        m.deck().armRecording();
        m.type("300.33FW\r");
        m.run(12.5);                       // a 10 s header, 64 bytes, the beep
        const CassetteDevice::RecordingCopy rec = m.deck().copyRecording();
        check(rec.durations.size() > 17000, "the Monitor's W put " + std::to_string(rec.durations.size()) +
                                                " half-cycles on the tape");
        adtaudio::HalfCycleDecoder d;
        std::map<uint32_t, int> histogram;
        // The first entry is the time from REC to the first edge: not a half-cycle.
        for (std::size_t i = 1; i < rec.durations.size(); ++i) {
            ++histogram[rec.durations[i]];
            d.push(static_cast<double>(rec.durations[i]) / kHz);
        }
        d.silence();
        adtaudio::Packet p;
        const bool got = d.take(p);
        check(got && p.checksumOk && p.bytes == want, "POM2's decoder reads the Monitor's tape: 64 bytes, checksum good");
        std::printf("       the ROM's half-cycles, in CPU cycles (count):");
        for (const auto& [cycles, count] : histogram)
            if (count > 4) std::printf(" %u (%d)", cycles, count);
        std::printf("\n");
        m.deck().clearRecordedTape();
    }

    // ── 2. POM2 encodes, the Monitor reads ──────────────────────────────
    AdtCassetteLine line(kHz);
    AdtEngine::Config cfg;
    cfg.folder = (work / "folder").string();
    check(line.open(cfg, why), "the server opens " + why);
    m.waitFor(&line.engine());
    Tee tee(line);
    const bool trace = std::getenv("POM2_CASSETTE_TRACE") != nullptr;
    m.deck().setLine(trace ? static_cast<CassetteLine*>(&tee) : &line);
    {
        // The serial client's image: 14 KB of real code, read at $0800.
        check(serialClient.readCommand() == "800.3F7CR", "the Monitor line for adtpro.raw: " + serialClient.readCommand());
        check(line.sendFile(serialClient.bytes, adtaudio::kBootstrapLeaderCycles), "the file is queued");
        check(!line.sendFile(serialClient.bytes, 300), "a second one is refused while the first waits");
        m.run(1.0);                         // nothing plays until the Monitor listens
        check(line.status().sending && line.status().packetsOut == 0, "the tape waits for the Monitor's READ");
        const double need = serialClient.seconds(adtaudio::kBootstrapLeaderCycles);
        {
            const AdtCassetteLine::Status st = line.status();
            check(st.file && st.sentSeconds == 0.0 && st.sendSeconds > need - 0.1 && st.sendSeconds < need + 0.1,
                  "its length is known before it starts (" + std::to_string(static_cast<int>(st.sendSeconds)) + " s)");
        }
        // Cancelled while it waits: gone at once, and another may be queued.
        line.cancelSend();
        check(!line.status().sending && line.status().sendSeconds == 0.0, "Cancel drops a file that waits");
        check(line.sendFile(serialClient.bytes, adtaudio::kBootstrapLeaderCycles), "and it can be queued again");
        m.type(serialClient.readCommand() + "\r");
        // Cancelled in the middle of the Monitor's read: the line goes quiet
        // (the Monitor then waits for ever: Ctrl-Reset, as on a real one).
        m.run(20.0);
        {
            const AdtCassetteLine::Status st = line.status();
            check(st.sending && st.file && st.sentSeconds > 15.0 && st.sentSeconds < 21.0,
                  "20 s into the read the line says so (" + std::to_string(static_cast<int>(st.sentSeconds)) + " s of " +
                      std::to_string(static_cast<int>(st.sendSeconds)) + ")");
        }
        line.cancelSend();
        check(!line.status().sending, "Cancel in the middle: nothing is being sent any more");
        m.run(1.0);
        check(m.monitor(), "Ctrl-Reset and CALL -151 give the Monitor back");
        check(line.sendFile(serialClient.bytes, adtaudio::kBootstrapLeaderCycles), "the file is queued a third time");
        m.type(serialClient.readCommand() + "\r");
        m.run(need + 2.0);
        bool same = true;
        for (std::size_t i = 0; i < serialClient.bytes.size() && same; ++i)
            same = m.peek(static_cast<uint16_t>(0x800 + i)) == serialClient.bytes[i];
        check(same, "the Monitor read " + std::to_string(serialClient.bytes.size()) + " bytes at $0800 in " +
                        std::to_string(static_cast<int>(need)) + " s of tape, every one right");
        check(m.screen().find("ERR") == std::string::npos && m.lastLine().find("*") != std::string::npos,
              "no ERR: its checksum agreed");
        check(!line.status().sending, "the transmission is over");
    }

    // ── 3. ADTPro's audio bootstrap, then its client over the line ──────
    bool up = false;
    {
        check(prodos.readCommand() == "2000.62E7R" && prodos.runCommand() == "2003G",
              "ProDOS: " + prodos.readCommand() + ", " + prodos.runCommand());
        // The whole of it as the window's one button for the Apple II inside
        // POM2 does it (AdtAutoStart): CALL -151, ProDOS queued and its line
        // typed, read; 2003G; the client queued and read; 800G — on this
        // machine's own time, the keys through the paste.
        struct Driver final : AdtAutoStart::Driver {
            Machine& m;
            AdtCassetteLine& line;
            const AdtAudioBootFile& prodos;
            const AdtAudioBootFile& client;
            double t = 0.0;
            Driver(Machine& mm, AdtCassetteLine& l, const AdtAudioBootFile& p, const AdtAudioBootFile& c)
                : m(mm), line(l), prodos(p), client(c) {}
            bool type(const std::string& keys) override { m.type(keys); return true; }
            std::size_t keysPending() override { return m.keysPending(); }
            bool startLoader(std::string& error) override { error = "no serial here"; return false; }
            bool play(AdtAudioBoot which, std::string&) override
            {
                return line.sendFile(which == AdtAudioBoot::ProDOS ? prodos.bytes : client.bytes,
                                     adtaudio::kBootstrapLeaderCycles);
            }
            bool playing() override { return line.status().sending; }
            double now() override { return t; }
        } driver(m, line, prodos, client);
        // The Monitor's prompt is the one button's starting point too: back
        // to the ] prompt first (Ctrl-Reset), as a user would leave it.
        m.ctrlReset();
        check(m.lastLine().find("]") != std::string::npos, "Ctrl-Reset: the ] prompt");
        AdtAutoStart autoStart;
        autoStart.begin(AdtAutoStart::cassette(prodos, client, AdtAudioBoot::AudioClient), 0.0);
        // Watched as it runs: an ERR the Monitor prints is gone once
        // ADTPro clears the screen; ProDOS's start is seen when the client
        // begins to play, after 2003G and its wait.
        bool sawErr = false, prodosUp = false, sawClientPlay = false;
        const std::string clientPlay = "The Apple II is reading " + client.title;
        for (int i = 0; i < 6000 && autoStart.advance(driver); ++i) {
            m.run(0.1);
            driver.t += 0.1;
            const std::string screen = m.screen();
            sawErr = sawErr || screen.find("ERR") != std::string::npos;
            if (!sawClientPlay && autoStart.state().rfind(clientPlay, 0) == 0) {
                sawClientPlay = true;
                prodosUp = screen.find("PRODOS 8") != std::string::npos && screen.find("*") != std::string::npos;
                if (!prodosUp) std::printf("%s", screen.c_str());
            }
        }
        check(autoStart.finished(), "the one button's sequence ran to its end " + autoStart.error());
        check(!sawErr, "ProDOS and the client were read without ERR");
        check(prodosUp, "2003G: ProDOS starts and leaves the Monitor's prompt");
        up = m.runUntil("(R)ECEIVE", 20.0);
        check(up, "800G: ADTPro's cassette client shows its menu");
        if (!up) std::printf("%s", m.screen().c_str());
    }
    if (up) {
        auto step = [&](const std::string& keys, const char* wait, double seconds, const char* what) {
            m.type(keys);
            const bool ok = m.runUntil(wait, seconds);
            check(ok, what);
            if (!ok) std::printf("%s", m.screen().c_str());
            return ok;
        };
        // The client's screens, as adt_speediboot walks them: format the
        // blank disk, then Receive the ADTPro disk onto it.
        bool ok = step("F", "<I/O ERROR>", 60.0, "Format lists the blank disk");
        ok = ok && step("\x0A", "<I/O ERROR>", 1.0, "the arrow moves to it");
        ok = ok && step("\r", "VOLUME NAME", 10.0, "Return asks for its name");
        ok = ok && step("\r", "READY TO FORMAT", 10.0, "the name BLANK is taken");
        ok = ok && step("Y", "FORMAT ANOTHER", 60.0, "the disk is formatted");
        ok = ok && step("N", "(R)ECEIVE", 10.0, "back to the menu");
        m.run(1.0);
        if (trace) tee.report();
        ok = ok && step("R", "FILENAME", 10.0, "Receive asks for a file name");
        ok = ok && step("ADTPRO-2.1.0.DSK\r", "BLANK", 120.0,
                        "the size query crossed the cassette line both ways: the destination list shows");
        if (trace) tee.report();
        if (!ok) {
            const AdtCassetteLine::Status st = line.status();
            const AdtEngine::Status es = line.engine().status();
            std::printf("line: %llu in, %llu out, %llu checksum error(s), sending %d; engine: %s, %llu request(s), "
                        "%llu byte(s) in, %llu out, %llu dropped\n",
                        static_cast<unsigned long long>(st.packetsIn), static_cast<unsigned long long>(st.packetsOut),
                        static_cast<unsigned long long>(st.checksumErrors), st.sending ? 1 : 0, es.activity.c_str(),
                        static_cast<unsigned long long>(es.requests), static_cast<unsigned long long>(es.bytesIn),
                        static_cast<unsigned long long>(es.bytesOut), static_cast<unsigned long long>(es.dropped));
        }
        if (ok) {
            const AdtCassetteLine::Status before = line.status();
            check(before.packetsIn >= 1 && before.packetsOut >= 4 && before.checksumErrors == 0,
                  "the server decoded the client's request (" + std::to_string(before.packetsIn) + " in, " +
                      std::to_string(before.packetsOut) + " out, no tape checksum error)");
            m.type("\r");
            bool done = false;
            double took = 0.0;
            for (; took < 3600.0 && !done; took += 1.0) {
                m.run(1.0);
                // The client's last ACK is followed by no read of the line:
                // the server has it all the same (HalfCycleDecoder::drain).
                done = line.engine().status().transfers >= 1;
            }
            check(m.runUntil("COMPLETE", 5.0), "the client says COMPLETE");
            check(done, "the disk is received over the cassette line (280 blocks, " +
                            std::to_string(static_cast<int>(took)) + " s of machine time)");
            if (!done) std::printf("%s", m.screen().c_str());
            m.run(3.0);
            m.flushDisk();
            check(done && slurp(m.blank()) == slurp(adtDisk), "the disk written is ADTPRO-2.1.0.DSK, byte for byte");

            // And back: Send the disk just written to the folder.
            const AdtCassetteLine::Status mid = line.status();
            bool sendOk = step(" ", "(R)ECEIVE", 20.0, "a key: back to the menu");
            m.run(1.0);
            sendOk = sendOk && step("S", "FILENAME", 20.0, "Send asks for a file name");
            // The volume list is the one read before the disk was written
            // (it still says BLANK); the arrow is on S6,D1, as for Receive.
            sendOk = sendOk && step("BACK\r", "SELECT SOURCE VOLUME", 60.0, "then for the volume to send");
            if (sendOk) {
                m.type("\r");
                bool sent = false;
                double t = 0.0;
                for (; t < 3600.0 && !sent; t += 1.0) {
                    m.run(1.0);
                    sent = line.engine().status().transfers >= 2;
                }
                check(sent, "the disk is sent over the cassette line (" + std::to_string(static_cast<int>(t)) +
                                " s of machine time)");
                if (!sent) std::printf("%s", m.screen().c_str());
                const AdtCassetteLine::Status after = line.status();
                check(after.packetsIn - mid.packetsIn >= 14 && after.checksumErrors == 0,
                      "its data packets were decoded from the guest's edges (" +
                          std::to_string(after.packetsIn - mid.packetsIn) + " transmissions, no checksum error)");
                check(sent && slurp(work / "folder" / "BACK.dsk") == slurp(adtDisk),
                      "the file in the folder is the disk, byte for byte");
            }
        }
    }

    m.deck().setLine(nullptr);
    line.close();
    return 0;
}

} // namespace

int main()
{
    const fs::path work = pom2test::tempDir() / "pom2_adt_cassette_test";
    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(work / "folder", ec);
    lineUnits(work);
    const int rc = scenario(work);      // the machine and its disk are gone when it returns
    fs::remove_all(work, ec);
    // Failures first: a broken lineUnits (no ROM needed) must not read as a
    // SKIP when the ROM-backed scenario skips (bug hunt 2026-12-09).
    if (failures) { std::printf("%d check(s) failed\n", failures); return 1; }
    if (rc == 77) return 77;
    std::printf("adt_cassette: OK\n");
    return 0;
}
