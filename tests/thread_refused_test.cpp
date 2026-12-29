// POM2 — GPL-3.0-or-later
//
// The system can refuse a thread (std::thread's constructor throws EAGAIN).
// Every start that meets it must say so and leave nothing half started (bug
// hunt 2026-12-23): the floppy autosave kept a job no worker would run and the
// quit waited for it for ever; the others threw into the frame or the CPU
// slice with a "running" flag, a listening socket or a served volume left on.
// The on-board 3.5" eject is in disk35_eject_pending, the media request in
// media_source. NOT covered here: the
// PostScript interpreter (needs Ghostscript) and the ROM download (network).
// The CLI's start-up threads (main.cpp) and pom2_adt's still throw.

#include "TestTempPath.h"
#include "AiControlServer.h"
#include "BlockWriteBackExecutor.h"
#include "EmulationController.h"
#include "MidiOutputCoordinator.h"
#include "PrinterHistory.h"
#include "ServedMediaFiles.h"
#include "SpOverSlipLink.h"
#include "SuperSerialCard.h"
#include "SuperSerialTcpTransport.h"
#include "SuperSerialTransport.h"
#include "ThreadGuard.h"
#include "Utf8Path.h"
#include "adtpro/AdtEngine.h"
#include "adtpro/AdtHost.h"

#if defined(__GNUC__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#  pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#if defined(__GNUC__)
#  pragma GCC diagnostic pop
#endif

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {
int failures = 0;
void check(bool ok, const char* what)
{
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++failures;
}
struct Refuse {
    Refuse()  { pom2::refuseThreadsForTest() = true; }
    ~Refuse() { pom2::refuseThreadsForTest() = false; }
};
} // namespace

int main()
{
    const fs::path dir = pom2test::tempDir() /
        ("pom2_thread_refused_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);

    // ── The floppy autosave: refused, then nothing for drain() to wait for ──
    {
        bool threw = false;
        {
            Refuse refuse;
            try { (void)pom2::mediaCommitExecutor().submit([] { return pom2::MediaCommitResult{true, {}, {}}; }); }
            catch (const std::system_error&) { threw = true; }
        }
        check(threw, "a refused commit is reported to the autosave");
        std::promise<void> drained;
        auto done = drained.get_future();
        std::thread([&] { pom2::drainMediaCommits(); drained.set_value(); }).detach();
        if (done.wait_for(std::chrono::seconds(10)) != std::future_status::ready) {
            std::fputs("FAIL: drainMediaCommits() waits for a commit nobody runs\n", stderr);
            std::_Exit(1);
        }
        auto op = pom2::mediaCommitExecutor().submit([] { return pom2::MediaCommitResult{true, {}, {}}; });
        pom2::drainMediaCommits();
        check(op != nullptr, "the next commit runs");
    }

    // ── A printed sheet: encoded by the caller ──────────────────────────────
    {
        pom2::ImageWriter::Page page;
        page.w = 32; page.h = 32; page.dpi = 144;
        page.pix.assign(32 * 32, 3);
        pom2::PrinterHistory history;
        std::string error;
        check(history.open(pom2::utf8(dir / "history"), error), "the history opens");
        {
            Refuse refuse;
            check(history.addPage(page, 0, 0, 8.5, 11.0, error), "the sheet is stored");
            history.flushPending();
        }
        check(history.size() == 1 && fs::exists(dir / "history" / pom2::fsPath(history.pages()[0].file)),
              "its picture is on the disk");
        check(history.addPage(page, 0, 0, 8.5, 11.0, error), "a later sheet has its thread again");
        history.flushPending();
        check(history.size() == 2, "and is stored");
    }

    // ── The AI control server and the serial card's telnet port ─────────────
    {
        EmulationController controller(AudioDevice::OutputMode::Offline);
        controller.setMode(EmulationController::Mode::Stopped);
        pom2::AiControlServer server;
        server.attach(&controller, nullptr, nullptr);
        std::uint16_t port = 0;
        // Below 32768, where Linux starts handing out ephemeral ports (macOS
        // and Windows: 49152): no connection of another test sits there.
        for (std::uint16_t p = 23611; p < 23651 && !port; ++p) if (server.start(p)) port = p;
        check(port != 0, "a free port");
        server.stop();
        {
            Refuse refuse;
            check(!server.start(port), "the server says it did not start");
            check(!server.isRunning(), "and is not running");
        }
        check(server.start(port), "its port is free again");
        server.stop();

        SuperSerialCard card(2);
        card.setTransport(pom2::makeSuperSerialTcpTransport(card, 2));
        {
            Refuse refuse;
            check(!card.startListening(port) && !card.isListening(), "the card says it does not listen");
        }
        check(card.startListening(port), "its port is free again");
        card.stopListening();
    }

    // ── The ADTPro server: the volume it claimed is given back ──────────────
    {
        const fs::path volume = dir / "volume.po";
        { std::ofstream f(volume, std::ios::binary); const std::vector<char> b(143360, 0); f.write(b.data(), 143360); }
        pom2::AdtServer::Config config;
        config.port = "/dev/none";
        config.folder = pom2::utf8(dir);
        config.volumes[0] = pom2::utf8(volume);
        pom2::AdtHost host;
        {
            Refuse refuse;
            check(!host.start(config), "the server says it did not start");
        }
        check(host.state() == pom2::AdtHost::State::Failed && !host.lastError().empty(), "and why");
        check(!pom2::mediaFileServed(pom2::utf8(volume)), "its volume is free for a drive");

        // The same server for the Apple II inside POM2: the engine alone.
        pom2::AdtEngine engine;
        pom2::AdtEngine::Config inside;
        inside.folder = config.folder;
        inside.volumes = config.volumes;
        std::string error;
        {
            Refuse refuse;
            check(!engine.open(inside, error) && !error.empty(), "the engine says it did not start");
        }
        check(engine.open(inside, error), "and starts the next time");
        engine.close();
    }

    // ── The FujiNet link: not running, its port given back ──────────────────
    {
        std::uint16_t port = 0;
        std::string error;
        pom2::SpOverSlipLink link;
        for (std::uint16_t p = 23651; p < 23691 && !port; ++p) {
            link.setTcpMode(p);
            if (link.start(error)) port = p;
        }
        check(port != 0, "a free port for the FujiNet link");
        link.stop();
        error.clear();
        {
            Refuse refuse;
            check(!link.start(error) && !error.empty(), "the link says it did not start");
            check(!link.isRunning() && link.lastError() == error, "is not running, and says why");
        }
        pom2::SpOverSlipLink other;
        other.setTcpMode(port);
        check(other.start(error), "its port is free again");
        other.stop();
        check(link.start(error) && link.isRunning(), "and it starts the next time");
        link.stop();
    }

    // ── MIDI out: off, and said ─────────────────────────────────────────────
    {
        Refuse refuse;
        pom2::MidiOutputCoordinator midi;
        check(!midi.status().empty(), "the MIDI output says it is off");
        midi.setPort("nowhere");
        std::vector<pom2::MidiOutByte> bytes(3);
        midi.feed(bytes, true, 1022727.0);
        check(!midi.status().empty() && midi.messagesSent() == 0, "and stays off");
    }

    std::error_code ec;
    fs::remove_all(dir, ec);
    if (failures) return 1;
    std::puts("OK: a refused thread is reported and holds nothing");
    return 0;
}
