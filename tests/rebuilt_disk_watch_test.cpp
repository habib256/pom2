// SPDX-License-Identifier: GPL-3.0-or-later
// RebuiltDiskWatch.h: what counts as a rebuilt image, and the restart.
#include "TestTempPath.h"
#include "RebuiltDiskWatch.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "EmulationController.h"
#include "LironCard.h"
#include "Memory.h"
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
    std::map<std::string, pom2::MediaFileStamp> files;
    std::string own;
    const auto put = [&](const std::string& p, std::uintmax_t size, std::int64_t time) {
        files[p].known = true; files[p].size = size; files[p].mtime = time;
    };
    pom2::RebuiltDiskWatch w([&](const std::string& p) { return files[p]; },
                             [&](const std::string& p, const pom2::MediaFileStamp&) { return p == own; });
    const Where both{{6, 0, "a"}, {6, 1, "b"}};
    put("a", 10, 1); put("b", 10, 1);
    assert(w.poll(both).empty() && w.poll(both).empty());

    put("a", 10, 2);                                   // rewritten, same size
    assert(w.poll(both).empty());                      // still being written?
    auto r = w.poll(both);
    assert(r.size() == 1 && r[0].slot == 6 && r[0].bay == 0 && r[0].path == "a");
    assert(w.poll(both).empty());                      // once

    put("a", 4, 3);  assert(w.poll(both).empty());     // growing
    put("a", 10, 4); assert(w.poll(both).empty());
    assert(w.poll(both).size() == 1);

    files["a"] = {};  assert(w.poll(both).empty() && w.poll(both).empty());   // deleted first
    put("a", 0, 5);   assert(w.poll(both).empty() && w.poll(both).empty());   // created, empty
    put("a", 10, 6);  assert(w.poll(both).empty());
    assert(w.poll(both).size() == 1);

    put("a", 10, 7); assert(w.poll(both).empty());     // two sides, one build
    put("b", 10, 7); assert(w.poll(both).empty());
    assert(w.poll(both).size() == 2);

    own = "a"; put("a", 10, 8);                        // POM2's own save
    assert(w.poll(both).empty() && w.poll(both).empty());
    own.clear();
    assert(w.poll(both).empty() && w.poll(both).empty());

    put("c", 10, 9);                                   // another disk in the drive
    assert(w.poll({{6, 0, "c"}}).empty() && w.poll({{6, 0, "c"}}).empty());
    put("c", 10, 10); w.reset();                       // switched off, then on
    assert(w.poll({{6, 0, "c"}}).empty() && w.poll({{6, 0, "c"}}).empty());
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
    const auto poll = [&] { return w.poll(pom2::mountedImageLocations(c)); };
    assert(poll().empty() && poll().empty());

    // The rebuilt floppy is what the drive holds after the restart.
    Bytes built(143360, 0);
    std::fill(built.begin(), built.begin() + 256, 0xA5);
    rebuild(floppy, built);
    assert(poll().empty());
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
    (void)poll(); r = poll();
    assert(r.size() == 1 && r[0].bay == 1);
    assert(pom2::restartOnRebuiltDisks(c, settings, storage, r, error));
    assert(inDrive(1) == inFile(side));
    assert(pom2::mountedImageLocations(c).size() == 3);

    // A half-made image is refused, the old disk stays, and the finished one
    // is taken when it comes.
    const auto held = inDrive(0);
    rebuild(floppy, Bytes(1000, 1));
    (void)poll(); r = poll();
    assert(r.size() == 1 && !pom2::restartOnRebuiltDisks(c, settings, storage, r, error) && !error.empty());
    assert(inDrive(0) == held);
    std::fill(built.begin(), built.begin() + 256, 0x5A);
    rebuild(floppy, built);
    (void)poll(); r = poll();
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
    (void)poll(); r = poll();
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
    assert(poll().empty() && poll().empty() && poll().empty());
}

int main()
{
    policy();
    machine();
    std::puts("rebuilt_disk_watch: OK");
}
