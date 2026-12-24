// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// adt_session — the emulated machine's ADTPro servers that are not a serial
// card's transport (AdtGuestUdpBackend on an Uthernet, AdtCassetteLine on the
// cassette jacks) across a session load and a session save:
//   * a load that REPLACES the machine closes both first, with no lock held
//     (SessionMachine.cpp, stopOutgoingHostWorkers): the deck holds no line
//     any more, the engines are closed, the VSDrive writes they had answered
//     are in the files, and the volumes are free again (their claims gone);
//   * a load refused at the first check (an outgoing disk with unsaved
//     changes) leaves both serving;
//   * a session SAVED while both serve holds nothing of them: restored on a
//     fresh machine, the Uthernet has a plain transport and the deck no line.

#include "TestTempPath.h"
#include "AdtTestClient.h"
#include "CassetteDevice.h"
#include "EmulationController.h"
#include "NetworkBackend.h"
#include "ProDOSHardDiskCard.h"
#include "ServedMediaFiles.h"
#include "SessionMachine.h"
#include "SessionSnapshot.h"
#include "SystemProfile.h"
#include "UthernetCard.h"
#include "adtpro/AdtCassetteLine.h"
#include "adtpro/AdtGuestUdpBackend.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace adttest;
using namespace pom2;

namespace {

int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++g_fail; } } while (0)

SessionArchive capture(EmulationController& c)
{
    SessionArchive s;
    std::string e;
    auto state = c.lockState();
    if (!captureSession(s, state.cpu(), state.memory(), c.machineId(), e)) {
        std::fprintf(stderr, "capture: %s\n", e.c_str());
        ++g_fail;
    }
    return s;
}

/// A VSDrive write of `block` ([C] vuiidriveio.asm: the 5-byte request, the
/// block, its checksum), answered; the engine's worker owes the commit.
void vsDriveWrite(AdtEngine& engine, uint16_t block, const Bytes& data)
{
    Bytes req{0xC5, 0x02, static_cast<uint8_t>(block), static_cast<uint8_t>(block >> 8), 0};
    req[4] = static_cast<uint8_t>(req[0] ^ req[1] ^ req[2] ^ req[3]);
    uint8_t sum = 0;
    for (uint8_t b : data) sum ^= b;
    req.insert(req.end(), data.begin(), data.end());
    req.push_back(sum);
    engine.feed(req.data(), req.size());
    Bytes out;
    engine.take(out, 1 << 16, 0.0);
    CHECK((out == Bytes{0xC5, 0x02, static_cast<uint8_t>(block), static_cast<uint8_t>(block >> 8), sum}));
}

/// A //e with an Uthernet in slot 3 serving `netVolume` at 10.0.2.65 and a
/// cassette line serving `tapeVolume`.
struct Serving {
    std::unique_ptr<EmulationController> machine;
    std::unique_ptr<AdtCassetteLine>     line;      // owned outside the machine, as the window owns it
    AdtGuestUdpBackend*                  net = nullptr;
    UthernetCard*                        card = nullptr;

    bool build(const fs::path& folder, const fs::path& netVolume, const fs::path& tapeVolume)
    {
        machine = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
        machine->setMachineId(snapshotMachineId(SystemProfile::AppleIIe));
        machine->memory().setIIEMode(true);
        std::string err;
        AdtEngine::Config cfg;
        cfg.folder = folder.string();
        cfg.volumes = {netVolume.string(), ""};
        auto backend = std::make_unique<AdtGuestUdpBackend>(std::make_unique<NullNetworkBackend>());
        if (!backend->open(cfg, err)) { std::fprintf(stderr, "net: %s\n", err.c_str()); return false; }
        net = backend.get();
        auto uthernet = std::make_unique<UthernetCard>(3);
        card = uthernet.get();
        uthernet->setBackend(std::move(backend));
        cfg.volumes = {tapeVolume.string(), ""};
        line = std::make_unique<AdtCassetteLine>(1020484.0);
        if (!line->open(cfg, err)) { std::fprintf(stderr, "tape: %s\n", err.c_str()); return false; }
        auto st = machine->lockState();
        st.memory().slotBus().plug(3, std::move(uthernet));
        machine->cassette().setLine(line.get());
        return true;
    }
};

} // namespace

int main()
{
    const fs::path dir = pom2test::tempDir() / "pom2_adt_session_test";
    fs::remove_all(dir);
    fs::create_directories(dir / "folder");
    const fs::path netVolume = dir / "net.po", tapeVolume = dir / "tape.po";
    put(netVolume, pattern(64 * 512, 1));
    put(tapeVolume, pattern(64 * 512, 2));

    // The session to load: a plain ][+, nothing plugged.
    SessionArchive plain;
    {
        auto saved = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
        saved->setMachineId(snapshotMachineId(SystemProfile::AppleIIPlus));
        plain = capture(*saved);
    }

    // ── 1. A session SAVED while both serve holds nothing of them ───────
    SessionArchive whileServing;
    {
        Serving s;
        CHECK(s.build(dir / "folder", netVolume, tapeVolume));
        CHECK(mediaFileServed(netVolume.string()) && mediaFileServed(tapeVolume.string()));
        // The accessors the window shows: the file really served, and
        // whether read-only in effect.
        CHECK(s.net->vsDrivePath(0) == netVolume.string() && !s.net->vsDriveReadOnly(0));
        CHECK(s.line->vsDrivePath(0) == tapeVolume.string() && !s.line->vsDriveReadOnly(0));
        CHECK(s.net->vsDrivePath(1).empty() && s.line->vsDrivePath(1).empty());
        whileServing = capture(*s.machine);
        // The save did not disturb them.
        CHECK(s.machine->cassette().line() == s.line.get() && s.net->engine().isOpen() && s.line->engine().isOpen());
        { auto st = s.machine->lockState(); s.machine->cassette().setLine(nullptr); }
        s.line->close();
        s.net->close();
    }
    CHECK(!mediaFileServed(netVolume.string()) && !mediaFileServed(tapeVolume.string()));
    {
        auto fresh = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
        std::string err;
        const bool loaded = reconstructSession(*fresh, whileServing, err);
        if (!loaded) std::fprintf(stderr, "restore: %s\n", err.c_str());
        CHECK(loaded);
        auto* card = dynamic_cast<UthernetCard*>(fresh->memory().slotBus().peripheral(3));
        CHECK(card != nullptr);
        CHECK(card && dynamic_cast<AdtGuestUdpBackend*>(card->backend()) == nullptr);
        CHECK(fresh->cassette().line() == nullptr);
        CHECK(!mediaFileServed(netVolume.string()) && !mediaFileServed(tapeVolume.string()));
    }

    // ── 2. A load refused at the first check leaves both serving ────────
    {
        Serving s;
        CHECK(s.build(dir / "folder", netVolume, tapeVolume));
        // An outgoing hard disk with a block not yet saved: the load is
        // refused before any worker is stopped.
        const fs::path hdvPath = dir / "dirty.hdv";
        put(hdvPath, Bytes(1024, 0x5A));
        auto hdv = std::make_unique<ProDOSHardDiskCard>(5);
        ProDOSHardDiskCard* hd = hdv.get();
        CHECK(hd->backing(0).loadImage(hdvPath.string()));
        hd->backing(0).setWriteBackEnabled(true);
        { auto st = s.machine->lockState(); st.memory().slotBus().plug(5, std::move(hdv)); }
        std::array<uint8_t, 512> dirty{};
        dirty.fill(0xA6);
        CHECK(hd->backing(0).writeBlock(1, dirty.data()));
        std::string err;
        CHECK(!reconstructSession(*s.machine, plain, err));
        CHECK(s.machine->cassette().line() == s.line.get());
        CHECK(s.net->engine().isOpen() && s.line->engine().isOpen());
        CHECK(mediaFileServed(netVolume.string()) && mediaFileServed(tapeVolume.string()));
        CHECK(s.machine->memory().slotBus().peripheral(3) == s.card);
        // Let go as the window does: unplug under the lock, close without.
        { auto st = s.machine->lockState(); s.machine->cassette().setLine(nullptr); }
        s.line->close();
        s.net->close();
        hd->backing(0).setWriteBackEnabled(false);
    }
    CHECK(!mediaFileServed(netVolume.string()) && !mediaFileServed(tapeVolume.string()));

    // ── 3. A load that replaces the machine closes both ─────────────────
    {
        Serving s;
        CHECK(s.build(dir / "folder", netVolume, tapeVolume));
        // A write the Apple was told is done, on each: the worker owes the
        // file. Whether it has landed yet is a race this test does not
        // decide — after the load it MUST be in the file either way.
        const Bytes a = pattern(512, 71), b = pattern(512, 72);
        vsDriveWrite(s.net->engine(), 9, a);
        vsDriveWrite(s.line->engine(), 11, b);
        AdtCassetteLine* line = s.line.get();
        std::string err;
        const bool loaded = reconstructSession(*s.machine, plain, err);
        if (!loaded) std::fprintf(stderr, "load: %s\n", err.c_str());
        CHECK(loaded);
        // No dangling line in the deck, and the line object is still its
        // owner's to destroy (closed, not freed).
        CHECK(s.machine->cassette().line() == nullptr);
        CHECK(!line->engine().isOpen());
        CHECK(line->vsDrivePath(0) == tapeVolume.string());      // what it served, once closed
        // The Uthernet went with the machine (the session has none).
        CHECK(s.machine->memory().slotBus().peripheral(3) == nullptr);
        // The claims are gone: a drive may take the files again.
        CHECK(!mediaFileServed(netVolume.string()) && !mediaFileServed(tapeVolume.string()));
        // The writes are in the files.
        const Bytes net = slurp(netVolume), tape = slurp(tapeVolume);
        CHECK(net.size() == 64 * 512 && std::equal(a.begin(), a.end(), net.begin() + 9 * 512));
        CHECK(tape.size() == 64 * 512 && std::equal(b.begin(), b.end(), tape.begin() + 11 * 512));
        // The owner sees it unplugged and lets go: nothing left to do twice.
        s.line->close();
        s.line.reset();
        // The deck works as a deck again.
        s.machine->cassette().toggleOutput();
        CHECK(s.machine->cassette().isRecordingArmed());
    }

    std::error_code ec;
    fs::remove_all(dir, ec);
    if (g_fail) { std::fprintf(stderr, "%d check(s) failed\n", g_fail); return 1; }
    std::printf("adt_session: OK\n");
    return 0;
}
