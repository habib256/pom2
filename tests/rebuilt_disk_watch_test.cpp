// SPDX-License-Identifier: GPL-3.0-or-later
// RebuiltDiskWatch.h: what counts as a rebuilt image, and the restart.
#include "TestTempPath.h"
#include "RebuiltDiskWatch.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "EmulationController.h"
#include "LironCard.h"
#include "Memory.h"
#include "ProDOSHardDiskCard.h"
#include "SessionFiles.h"
#include "SystemProfile.h"
#include "Settings.h"
#include "SlotBus.h"
#include "StorageCoordinator.h"
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>

namespace fs = std::filesystem;
using Bytes = std::vector<unsigned char>;
using Where = std::vector<pom2::MountedImageLocation>;

static void policy()
{
    using Watch = pom2::RebuiltDiskWatch;
    std::map<std::string, pom2::MediaFileStamp> files;
    std::string own, locked;
    const auto put = [&](const std::string& p, std::uintmax_t size, std::int64_t time) {
        files[p].known = true; files[p].size = size; files[p].mtime = time;
    };
    Watch w([&](const std::string& p) { return files[p]; },
            [&](const std::string& p, const pom2::MediaFileStamp&) { return p == own; },
            [&](const std::string& p) { return p != locked; });
    const Where both{{6, 0, "a"}, {6, 1, "b"}};
    // `n` polls that offer nothing.
    const auto silent = [&](const Where& where, int n) {
        for (int i = 0; i < n; ++i) assert(w.poll(where).empty());
    };
    constexpr int kWait = Watch::kQuietPolls - 1;
    put("a", 10, 1); put("b", 10, 1);
    silent(both, 10);

    put("a", 10, 2);                                   // rewritten, same size
    silent(both, kWait);                               // still being written?
    auto r = w.poll(both);
    assert(r.size() == 1 && r[0].slot == 6 && r[0].bay == 0 && r[0].path == "a");
    silent(both, 10);                                  // once

    for (int step = 3; step < 8; ++step) {             // five tools, one after the other
        put("a", 10, step); silent(both, kWait);
    }
    assert(w.poll(both).size() == 1);

    files["a"] = {};  silent(both, 2);                 // deleted first
    put("a", 0, 9);   silent(both, 2);                 // created, empty
    put("a", 10, 10); silent(both, kWait);
    assert(w.poll(both).size() == 1);

    put("a", 10, 11); silent(both, 1);                 // two sides, one build
    put("b", 10, 11); silent(both, kWait);
    assert(w.poll(both).size() == 2);

    own = "a"; put("a", 10, 12);                       // POM2's own save
    silent(both, 10);
    own.clear();
    silent(both, 10);

    files["b"] = {};                                   // drive 2's image is gone for good
    put("a", 10, 13);
    int polls = 0;
    do { r = w.poll(both); ++polls; } while (r.empty() && polls < 100);
    assert(r.size() == 1 && r[0].path == "a" && polls <= Watch::kMissingPolls + 1);
    put("a", 10, 14); silent(both, kWait);
    assert(w.poll(both).size() == 1);
    put("b", 10, 15); silent(both, kWait);             // and is back
    r = w.poll(both);
    assert(r.size() == 1 && r[0].path == "b");

    locked = "a"; put("a", 10, 16);                    // a scanner holds the file
    silent(both, 20);
    locked.clear();
    assert(w.poll(both).size() == 1);
    locked = "a"; put("a", 10, 17);                    // for ever: offered, so that it is said
    silent(both, Watch::kLockedPolls - 1);
    assert(w.poll(both).size() == 1);
    locked.clear();

    // The guest's saves moved to a copy: the image is still the file followed.
    const Where moved{{6, 0, "a.guest", "a"}, {6, 1, "b"}};
    put("a.guest", 10, 18); silent(moved, 10);
    put("a", 10, 19); silent(moved, kWait);
    r = w.poll(moved);
    assert(r.size() == 1 && r[0].path == "a.guest" && r[0].image() == "a");

    // The Restart button: what changed, at once, and until it is mounted.
    const Where one{{6, 0, "e"}};
    put("e", 10, 1); assert(w.changed(one).empty());
    put("e", 10, 2);
    for (int i = 0; i < 10; ++i) assert(w.poll(one, /*offer=*/false).empty());
    assert(w.changed(one).size() == 1 && w.changed(one).size() == 1);
    w.reset(); assert(w.changed(one).empty());
    own = "e"; put("e", 10, 3); assert(w.changed(one).empty());
    own.clear();
    files["e"] = {}; assert(w.changed(one).empty());

    put("c", 10, 20);                                  // another disk in the drive
    silent({{6, 0, "c"}}, 10);
    put("c", 10, 21); w.reset();                       // switched off, then on
    silent({{6, 0, "c"}}, 10);
    silent({{6, 0, "d"}}, 10);                         // missing at the first look
    put("d", 10, 22); silent({{6, 0, "d"}}, kWait);
    assert(w.poll({{6, 0, "d"}}).size() == 1);
}

static void write(const fs::path& p, const Bytes& b)
{
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
    assert(f.good());
}
static Bytes read(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(f), {});
}
/// A later date than the last one, whatever the file system's resolution.
static void rebuild(const fs::path& p, const Bytes& b)
{
    const auto before = fs::last_write_time(p);
    write(p, b);
    fs::last_write_time(p, before + std::chrono::seconds(2));
}

static void machine()
{
    const auto dir = pom2test::tempDir() / "rebuilt_disk_watch";
    fs::remove_all(dir); fs::create_directories(dir);
    const auto floppy = dir / "demo.dsk", side = dir / "side2.dsk", disk35 = dir / "disk.po";
    write(floppy, Bytes(143360, 0)); write(side, Bytes(143360, 0)); write(disk35, Bytes(819200, 0));

    EmulationController c(AudioDevice::OutputMode::Offline);
    pom2::StorageCoordinator storage;
    pom2::Settings settings; settings.setReadOnly(true);
    std::string error;
    {
        auto state = c.lockState();
        auto& bus = state.memory().slotBus();
        bus.plug(6, std::make_unique<DiskIICard>(6));
        bus.plug(5, std::make_unique<pom2::LironCard>(5));
        auto* disk2 = dynamic_cast<DiskIICard*>(bus.peripheral(6));
        assert(disk2->insertDisk(0, floppy.string()) && disk2->insertDisk(1, side.string()));
        auto* liron = dynamic_cast<pom2::LironCard*>(bus.peripheral(5));
        assert(liron->mountBay(0, disk35.string(), error));
        liron->setBayWriteBack(0, true);
    }
    pom2::RebuiltDiskWatch w;
    // Two seconds of polls, as the window makes them: at most one offer.
    const auto poll = [&] {
        Where found;
        for (int i = 0; i < 8; ++i) {
            auto r = w.poll(pom2::mountedImageLocations(c));
            assert(r.empty() || found.empty());
            if (!r.empty()) found = r;
        }
        return found;
    };
    assert(poll().empty() && poll().empty());

    // The rebuilt floppy is what the drive holds after the restart.
    Bytes built(143360, 0);
    std::fill(built.begin(), built.begin() + 256, 0xA5);
    rebuild(floppy, built);
    auto r = poll();
    assert(r.size() == 1 && r[0].slot == 6 && r[0].bay == 0);
    // Track 0 as the drive holds it, and as a file reads.
    const auto surface = [](const DiskImage& image) {
        Bytes out;
        for (int i = 0; i < 6000; ++i) out.push_back(image.nibbleAt(0, i));
        return out;
    };
    const auto inDrive = [&](int drive) {
        auto state = c.lockState();
        return surface(dynamic_cast<DiskIICard*>(state.memory().slotBus().peripheral(6))->driveImage(drive));
    };
    const auto inFile = [&](const fs::path& p) {
        auto image = std::make_unique<DiskImage>();
        assert(image->loadFile(p.string()));
        return surface(*image);
    };
    assert(inDrive(0) != inFile(floppy));
    assert(pom2::restartOnRebuiltDisks(c, settings, storage, r, error));
    assert(inDrive(0) == inFile(floppy));
    assert(poll().empty() && poll().empty());

    // Side 2 goes back in drive 2; drive 1 keeps its disk.
    rebuild(side, built);
    r = poll();
    assert(r.size() == 1 && r[0].bay == 1);
    assert(pom2::restartOnRebuiltDisks(c, settings, storage, r, error));
    assert(inDrive(1) == inFile(side));
    assert(pom2::mountedImageLocations(c).size() == 3);

    // A half-made image is refused, the old disk stays, and the finished one
    // is taken when it comes.
    const auto held = inDrive(0);
    rebuild(floppy, Bytes(1000, 1));
    r = poll();
    assert(r.size() == 1 && !pom2::restartOnRebuiltDisks(c, settings, storage, r, error) && !error.empty());
    assert(inDrive(0) == held);
    std::fill(built.begin(), built.begin() + 256, 0x5A);
    rebuild(floppy, built);
    r = poll();
    assert(r.size() == 1 && pom2::restartOnRebuiltDisks(c, settings, storage, r, error));
    assert(inDrive(0) == inFile(floppy) && inDrive(0) != held);

    // What the guest wrote on the old version is kept beside the image, and
    // the rebuilt file is left as the assembler made it.
    {
        auto state = c.lockState();
        auto* liron = dynamic_cast<pom2::LironCard*>(state.memory().slotBus().peripheral(5));
        Bytes block(512, 0x77);
        assert(liron->drive(0).image()->writeBlock(3, block.data()));
    }
    Bytes built35(819200, 0x11);
    rebuild(disk35, built35);
    r = poll();
    assert(r.size() == 1 && r[0].slot == 5);
    assert(pom2::restartOnRebuiltDisks(c, settings, storage, r, error));
    assert(read(disk35) == built35);
    int copies = 0;
    for (const auto& e : fs::directory_iterator(dir)) {
        if (e.path().filename().string().find(".guest-") == std::string::npos) continue;
        ++copies;
        const auto kept = read(e.path());
        assert(kept.size() == 819200 && kept[3 * 512] == 0x77);
    }
    assert(copies == 1);

    // POM2's own save of what the guest writes starts nothing.
    {
        auto state = c.lockState();
        auto* liron = dynamic_cast<pom2::LironCard*>(state.memory().slotBus().peripheral(5));
        Bytes block(512, 0x66);
        assert(liron->drive(0).image()->writeBlock(4, block.data()));
    }
    std::vector<pom2::StorageCoordinator::DeferredFlush> deferred;
    {
        auto state = c.lockState();
        assert(storage.flushAll(state.memory().slotBus(), error, &deferred));
    }
    assert(storage.commitDeferredFlushes(c, deferred, error));
    assert(read(disk35)[4 * 512] == 0x66);
    assert(poll().empty());

    // The machine restarts as it was started: a rebuilt data disk in slot 5
    // does not take the boot from slot 6.
    assert(c.bootFromSlot(6) && c.lastBootSlot() == 6);
    rebuild(disk35, built35); rebuild(floppy, built);
    r = poll();
    assert(r.size() == 2);
    assert(pom2::restartOnRebuiltDisks(c, settings, storage, r, error));
    assert(c.lastBootSlot() == 6);
    // The restart alone, no disk rebuilt; the hook runs once, off the lock.
    int hooks = 0;
    assert(pom2::restartOnRebuiltDisks(c, settings, storage, {}, error, [&] { auto free = c.lockState(); ++hooks; }));
    assert(hooks == 1 && c.lastBootSlot() == 6);
    c.coldBoot();                                      // the ROM's scan: highest slot first
    assert(c.lastBootSlot() == 0);
    assert(pom2::restartOnRebuiltDisks(c, settings, storage, r, error) && c.lastBootSlot() == 6);

    // One finished disk and one half made: neither drive changes.
    const auto before = inDrive(0);
    std::fill(built.begin(), built.begin() + 256, 0x3C);
    rebuild(floppy, built); rebuild(side, Bytes(1000, 1));
    r = poll();
    assert(r.size() == 2 && !pom2::restartOnRebuiltDisks(c, settings, storage, r, error, [&] { ++hooks; }) && !error.empty());
    assert(hooks == 1);                                // refused: the breakpoints stay too
    assert(inDrive(0) == before);

    // A hard disk whose saves moved to a copy between the build and the
    // restart: every later build is still taken, from the image itself.
    const auto hdv = dir / "demo.hdv";
    write(hdv, Bytes(1024 * 512, 0));
    ProDOSHardDiskCard* hd = nullptr;
    {
        auto state = c.lockState();
        auto card = std::make_unique<ProDOSHardDiskCard>(7);
        hd = card.get();
        state.memory().slotBus().plug(7, std::move(card));
        assert(hd->mountBay(0, hdv.string(), error));
    }
    assert(poll().empty());
    for (int build = 1; build <= 3; ++build) {
        {
            auto state = c.lockState();
            hd->blockBacking()->setWriteBackEnabled(true);
            Bytes block(512, 0x55);
            assert(hd->blockBacking()->writeBlock(5, block.data()));
        }
        Bytes image(1024 * 512, static_cast<unsigned char>(build));
        rebuild(hdv, image);
        {
            auto state = c.lockState();
            assert(hd->blockBacking()->saveDirty());   // the autosave of that moment
        }
        r = poll();
        assert(r.size() == 1 && r[0].slot == 7 && r[0].image() == hdv.string() && r[0].path != r[0].image());
        assert(pom2::restartOnRebuiltDisks(c, settings, storage, r, error));
        assert(read(hdv) == image);
        auto state = c.lockState();
        Bytes got(512);
        assert(hd->blockBacking()->path() == hdv.string());
        assert(hd->blockBacking()->readBlock(5, got.data()) && got == Bytes(512, static_cast<unsigned char>(build)));
    }
}

// A session brings a program started somewhere else: the slot booted before
// the load is not how that one was started.
static void sessionForgetsTheBootSlot()
{
    EmulationController c(AudioDevice::OutputMode::Offline);
    c.setMachineId(pom2::snapshotMachineId(pom2::SystemProfile::AppleIIPlus));
    c.memory().slotBus().plug(6, std::make_unique<DiskIICard>(6));
    const auto bundle = pom2test::tempPath("rebuilt-watch.pom2session");
    std::string error;
    const bool saved = pom2::saveSessionFile(c, bundle, error);
    if (!saved) std::puts(error.c_str());
    assert(saved);
    // The boot itself needs the card's PROM; only its record matters here.
    c.recordBootSlotForTest(6);
    assert(c.lastBootSlot() == 6);
    const bool loaded = pom2::loadSessionFile(c, bundle, error);
    if (!loaded) std::puts(error.c_str());
    assert(loaded && c.lastBootSlot() == 0);
    fs::remove(bundle);
}

int main()
{
    policy();
    machine();
    sessionForgetsTheBootSlot();
    std::puts("rebuilt_disk_watch: OK");
}
