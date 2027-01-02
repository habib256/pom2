// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// The Disk Inspector over a REAL machine (DiskInspectorDevices `gather`, the
// per-frame read the window makes): disks mounted the way the app mounts
// them, booted, read by the guest, and looked at once a frame — with the
// app's DISK TURBO (MainWindow::updateAutoTurbo: 1 000 000 cycles a frame
// while a drive is busy, and 8 frames after). Under it a 3 s fade counted in
// machine time is over in three window frames, so each case asserts a mark
// stays on screen for at least 60 window frames after the burst
// (DiskInspectorView's TrailTime). What this pins, each from a real boot:
//   1. A PAL //e with a Mockingboard and `smartport35` in slot 5 (built by SlotCardFactory, as the
//      app builds it), DIX on unit 1 restored from the settings the way a
//      launch restores it: the inventory lists the unit as a two-sided 3.5",
//      its trail carries fresh read stamps, the head is derived from the
//      blocks served, and "Drive in use" follows it.
//   2. The same card with the image mounted through StorageCoordinator's
//      two-phase mountMediaBay (a drop or the drive rack): same answers.
//   3. A //e with the `hdv` card in slot 7, ProDOS booted from an HDV: the
//      block device is listed, observed when a pane shows it, and its block
//      map lights fresh reads; a device nobody shows is not observed, but its
//      activity stamp still says it is in use.
//   4. A //c Plus booting its internal Sony drive: the mechanism's own trail
//      (track and side reported by the drive) is fresh.

#include "Block512Backing.h"
#include "Disk35Image.h"
#include "DiskIICard.h"
#include "DiskSurfaceMap.h"
#include "DiskInspectorDevices.h"
#include "diskinspector/DiskInspectorView.h"
#include "EmulationController.h"
#include "IWMDevice.h"
#include "M6502.h"
#include "Memory.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "SlotCardFactory.h"
#include "SmartPortCard.h"
#include "SmartPortUnit.h"
#include "StorageCoordinator.h"
#include "SystemProfile.h"
#include "TestTempPath.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace {

int failures = 0;
void expect(bool ok, const std::string& what)
{
    std::printf("%s: %s\n", ok ? "  ok" : "FAIL", what.c_str());
    std::fflush(stdout);
    if (!ok) ++failures;
}

namespace dv = pom2::diskview;
using pom2::SystemProfile;
using pom2::inspector::DriveView;
using pom2::inspector::Kind;

bool configure(EmulationController& controller, SystemProfile profile)
{
    const auto& cfg = pom2::profileConfig(profile);
    const auto rom = pom2::findFirstResource(cfg.romProbeOrder);
    if (rom.empty()) return false;
    controller.memory().setIIEMode(cfg.iieMode);
    controller.cpu().setCpuMode(cfg.defaultCpu);
    controller.setVideoStandard(cfg.videoStandard);
    return controller.memory().loadAppleIIRom(rom.c_str(), cfg.noPhysicalSlots);
}

/// The scratch copies a case makes, removed when it ends, on every path out
/// of it — with any sibling a mount left beside them (a `.guest-…` copy, an
/// atomic-replace temp). Declare it BEFORE the controller: the machine is then
/// destroyed first, and a medium it writes back at destruction cannot leave a
/// file behind.
struct TempCopies {
    std::vector<std::filesystem::path> paths;
    TempCopies() = default;
    TempCopies(const TempCopies&) = delete;
    TempCopies& operator=(const TempCopies&) = delete;
    ~TempCopies()
    {
        for (const auto& p : paths) {
            std::error_code ec;
            const std::string name = p.filename().string();
            for (const auto& e : std::filesystem::directory_iterator(p.parent_path(), ec))
                if (e.path().filename().string().rfind(name, 0) == 0) std::filesystem::remove(e.path(), ec);
        }
    }
};

/// A copy of a tracked or fetched image: a test that boots one must not write it.
std::string copyOf(TempCopies& temps, const std::string& resource, const char* leaf)
{
    const auto from = pom2::findResource(resource);
    if (from.empty()) return {};
    const auto to = pom2test::tempPath(leaf);
    temps.paths.emplace_back(to);
    std::error_code ec;
    std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, ec);
    return ec ? std::string() : to;
}

bool plug(EmulationController& controller, const char* key, int slot, SystemProfile profile)
{
    pom2::SlotCardFactory factory;
    const auto& cfg = pom2::profileConfig(profile);
    auto made = factory.create({key, slot, cfg.defaultCpu == M6502::CpuMode::CMOS, profile});
    if (!made) return false;
    if (auto* disk = dynamic_cast<DiskIICard*>(made.card.get())) {
        disk->setCpu(&controller.cpu());
        disk->setIWM(&controller.iwm());
    }
    controller.memory().slotBus().plug(slot, std::move(made.card));
    return true;
}

struct Watch {
    int id = -1;                 // the device to look at
    bool show = false;           // a pane shows it (observes a block device)
    bool found = false, loaded = false, fresh = false, head = false, derived = false;
    bool followed = false, mapLit = false;
    int sides = 0;
    Kind kind = Kind::Floppy525;
    // After the guest's last access, how many WINDOW frames its newest mark
    // stayed visible — what a person sees. Under the disk turbo, machine
    // time runs ~50 frames per window frame.
    int visibleFrames = 0;
    int turboFrames = 0;
};

/// MainWindow::updateAutoTurbo, as the app runs it each frame: any Disk II
/// motor, or a SmartPort unit or block device accessed in the last 8 frames.
bool anyDriveBusy(Memory& mem)
{
    bool busy = false;
    auto& bus = mem.slotBus();
    for (int slot = 0; slot < 8; ++slot) {
        SlotPeripheral* p = bus.peripheral(slot);
        if (!p) continue;
        if (auto* disk = dynamic_cast<DiskIICard*>(p)) busy |= disk->isMotorOn();
        if (auto* sp = dynamic_cast<pom2::SmartPortCard*>(p)) {
            for (std::size_t u = 0; u < pom2::SmartPortCard::kMaxUnits; ++u)
                if (auto* unit = sp->unit(u)) {
                    unit->tickActivityDecay();
                    busy |= unit->isBusy();
                }
        } else {
            for (auto* b : p->blockBackings())
                if (b) {
                    b->tickActivityDecay();
                    busy |= b->isBusy();
                }
        }
    }
    return busy;
}

/// Run the machine frame by frame for up to `seconds` of emulated time,
/// reading it as the window does after each frame, until `w` saw it all.
void run(EmulationController& controller, Watch& w, int seconds)
{
    pom2::DiskInspectorPane panes[1];
    if (w.show) panes[0].drive = w.id;
    dv::Follow follow;
    dv::TrailTime time;
    controller.coldBoot();
    const int base = controller.getBaseCyclesPerFrame(), turbo = 1'000'000;   // updateAutoTurbo's
    uint32_t newest = 0;
    int sinceAccess = 0;
    for (int f = 0; f < seconds * 60; ++f) {
        const bool busy = anyDriveBusy(controller.memory());
        const int frame = busy ? turbo : base;
        if (busy) ++w.turboFrames;
        for (int done = 0; done < frame;) done += controller.cpu().run(frame - done);
        controller.iwm().tick(controller.memory().getCycleCounter());
        uint32_t now = 0;
        std::vector<DriveView> drives;
        {
            auto state = controller.lockState();
            drives = pom2::inspector::gather(state, controller, true, panes, 1, now);
        }
        time.advance(now, busy ? static_cast<double>(base) / turbo : 1.0);
        std::vector<dv::Activity> activity;
        for (const auto& d : drives) activity.push_back({d.id, dv::idleOf(d.active, d.lastAccess, time)});
        const int shown = dv::follow(follow, activity, time.shownNow());
        for (const auto& d : drives) {
            if (d.id != w.id) continue;
            w.found = true;
            w.kind = d.kind;
            w.loaded = d.loaded;
            w.sides = d.sides;
            uint32_t mark = 0;
            for (std::size_t p = 0; p < d.trail.read.size(); ++p) {
                if (time.level(d.trail.read[p]) > 0.5f) w.fresh = true;
                mark = std::max(mark, d.trail.read[p]);
            }
            if (d.kind == Kind::Blocks)
                for (uint32_t s : panes[0].blocks.read) mark = std::max(mark, s);
            if (mark != newest) { newest = mark; sinceAccess = 0; }
            else if (newest && time.level(newest) > 0) w.visibleFrames = std::max(w.visibleFrames, ++sinceAccess);
            if (d.headKnown) w.head = true;
            if (d.derived) w.derived = true;
            if (shown == d.id) w.followed = true;
        }
        for (std::size_t b = 0; b < panes[0].blocks.read.size(); ++b)
            if (time.level(panes[0].blocks.read[b]) > 0.5f) w.mapLit = true;
    }
}

void smartPortHle(bool viaCoordinator)
{
    const char* how = viaCoordinator ? " (mountMediaBay)" : " (launch restore)";
    TempCopies temps;
    EmulationController controller;
    const auto dix = copyOf(temps, "disks_3.5/DIX-fix.po", "pom2_inspector_dix.po");
    // The owner's machine: a PAL //e, a Mockingboard in slot 2 (DIX waits
    // for one; without it the boot stops after block 0), the HLE SmartPort
    // card in slot 5.
    if (!configure(controller, SystemProfile::AppleIIePAL) || dix.empty() ||
        !plug(controller, "mockingboard", 2, SystemProfile::AppleIIePAL) ||
        !plug(controller, "smartport35", 5, SystemProfile::AppleIIePAL)) {
        std::printf("SKIP smartport35: need the //e ROM and disks_3.5/DIX-fix.po\n");
        return;
    }
    pom2::Settings settings;
    settings.setReadOnly(true);
    pom2::StorageCoordinator storage;
    settings.setString("smartport_slot5_unit0_type", "35");
    if (!viaCoordinator) settings.setString("smartport_slot5_unit0_path", dix);
    expect(storage.restoreMediaFromSettings(controller.memory().slotBus(), settings).ok(),
           std::string("restore the slot 5 unit") + how);
    if (viaCoordinator)
        expect(storage.mountMediaBay(controller, settings, 5, 0, dix).ok,
               "mount DIX through StorageCoordinator");
    Watch w;
    w.id = 100 + 5 * 20 + 0;
    run(controller, w, 30);
    expect(w.found && w.kind == Kind::Floppy35 && w.loaded, std::string("unit listed as a loaded 3.5\"") + how);
    expect(w.sides == 2, "an 800K disk has two sides");
    expect(w.fresh, std::string("its trail has fresh reads") + how);
    expect(w.head && w.derived, std::string("its head is derived from the blocks served") + how);
    expect(w.followed, std::string("Drive in use shows it") + how);
    expect(w.turboFrames > 0, std::string("the reads ran under the disk turbo, as in the app") + how);
    expect(w.visibleFrames >= 60, std::string("a mark stays on screen >= 1 s of window frames after the burst "
           "(was 3 frames: the turbo's machine time faded it)") + how);
}

void dosSectorOrder()
{
    TempCopies temps;
    EmulationController controller;
    const auto floppy = copyOf(temps, "disks_5.4/dsk/dos33_master.dsk", "pom2_inspector_dos33.dsk");
    if (floppy.empty() || !configure(controller, SystemProfile::AppleIIe) ||
        !plug(controller, "diskii", 6, SystemProfile::AppleIIe)) {
        std::puts("SKIP sector order: need //e ROM and DOS 3.3 master");
        return;
    }
    auto* card = dynamic_cast<DiskIICard*>(controller.memory().slotBus().peripheral(6));
    if (!card || !card->insertDisk(0, floppy)) { expect(false, "mount DOS 3.3"); return; }
    controller.coldBoot();
    namespace surface = pom2::surface;
    const auto fields = surface::formatRows(surface::copyRows(card->driveImage(0), 4));
    pom2::DiskInspectorPane pane;
    pane.drive = 12;
    uint32_t latest = 0;
    int previous = -1, firstCatalogTrack = -1;
    bool boot = false, catalog = false;
    for (int i = 0; i < 200 && !catalog; ++i) {
        {
            auto state = controller.lockState();
            uint32_t now = 0;
            const auto drives = pom2::inspector::gather(state, controller, true, &pane, 1, now);
            for (const auto& d : drives) if (d.id == pane.drive) {
                for (const auto& sample : d.trail.accesses) {
                    if (sample.writing || sample.at <= latest) continue;
                    latest = sample.at;
                    const int track = DiskImage::wholeTrackOf(sample.pos);
                    const int bin = (2 * sample.index + 1) * surface::bins / (2 * pom2::HeadTrail::angularBins);
                    if (!surface::dataArc(fields, track, bin).length) continue;
                    const int sector = fields[track * surface::bins + bin].sector;
                    if (track == 0 && sector == 0) boot = true;
                    if (boot && track == 17 && sector == 15 && previous == 17 * 16) catalog = true;
                    if (track == 17 && firstCatalogTrack < 0) firstCatalogTrack = sector;
                    previous = track * 16 + sector;
                }
            }
        }
        for (int done = 0; done < 100'000;) done += controller.cpu().run(100'000 - done);
    }
    expect(boot && firstCatalogTrack == 0 && catalog, "DOS 3.3 lights boot sector, then track 17 VTOC and first catalog sector");
}

void hardDisk()
{
    // A 140 KB ProDOS volume as the hard disk: 280 blocks show a block map
    // as well as 65 536 and leave 32 MiB less in $TMPDIR.
    TempCopies temps;
    EmulationController controller;
    const auto hdv = copyOf(temps, "disks_5.4/dsk/ProDOS_2_4_3.po", "pom2_inspector_hd.po");
    if (!configure(controller, SystemProfile::AppleIIe) || hdv.empty() ||
        !plug(controller, "hdv", 7, SystemProfile::AppleIIe)) {
        std::printf("SKIP hdv: need the //e ROM and disks_5.4/dsk/ProDOS_2_4_3.po\n");
        return;
    }
    pom2::Settings settings;
    settings.setReadOnly(true);
    pom2::StorageCoordinator storage;
    expect(storage.mountMediaBay(controller, settings, 7, 0, hdv).ok, "mount the HDV through StorageCoordinator");
    for (bool shown : {true, false}) {
        Watch w;
        w.id = 300 + 7 * 20 + 0;
        w.show = shown;
        run(controller, w, 20);
        const std::string tag = shown ? " (shown)" : " (not shown)";
        expect(w.found && w.kind == Kind::Blocks && w.loaded, "HDV listed as a loaded block device" + tag);
        if (shown) {
            expect(w.mapLit, "its block map lights fresh reads");
            // Its structure (BlockVolumeMap.h), read by a scan that is not
            // an access: nothing lit, no turbo, whatever it reads.
            pom2::DiskInspectorPane panes[1];
            panes[0].drive = w.id;
            auto state = controller.lockState();
            pom2::Block512Backing* blocks = nullptr;
            for (auto& dev : pom2::inspector::devices(state, controller))
                if (dev.id == w.id) blocks = dev.blocks;
            if (!blocks) { expect(false, "the block device is there"); continue; }
            while (blocks->isBusy()) blocks->tickActivityDecay();
            const uint32_t last = blocks->lastAccessStamp();
            uint32_t now = 0;
            for (int i = 0; i < 20 && !panes[0].volume.finished(); ++i) {
                (void)pom2::inspector::gather(state, controller, false, panes, 1, now, false);
                panes[0].volume.digest();
            }
            const auto& map = panes[0].volume.map();
            expect(panes[0].volume.finished() && map.prodos && map.counts[std::size_t(dv::BlockUse::Directory)] >= 4 &&
                       map.counts[std::size_t(dv::BlockUse::Program)] > 50,
                   "its block map shows the volume " + map.path(0));
            expect(!blocks->isBusy() && blocks->lastAccessStamp() == last, "…and the scan is no access");
            expect(w.visibleFrames >= 60, "its marks stay on screen >= 1 s after the burst");
        }
        expect(w.followed, "Drive in use shows it" + tag);
        auto state = controller.lockState();
        for (auto& dev : pom2::inspector::devices(state, controller))
            if (dev.id == w.id)
                expect(dev.blocks && dev.blocks->blocksObserved() == shown,
                       "observed only while a pane shows it" + tag);
    }
}

// "Drive in use" from the boot floppy to the hard disk, under the disk turbo:
// ProDOS 2.4.3 boots to Bitsy Bye on the 5.25"; TAB sends it to the next
// volume, the HDV in slot 5, whose directory it reads.
void followFloppyToHardDisk()
{
    TempCopies temps;
    EmulationController controller;
    const auto floppy = copyOf(temps, "disks_5.4/dsk/ProDOS_2_4_3.po", "pom2_inspector_prodos.po");
    const auto hdv = copyOf(temps, "disks_5.4/dsk/ProDOS_2_4_3.po", "pom2_inspector_follow_hd.po");
    if (!configure(controller, SystemProfile::AppleIIe) || floppy.empty() || hdv.empty() ||
        !plug(controller, "diskii", 6, SystemProfile::AppleIIe) ||
        !plug(controller, "hdv", 5, SystemProfile::AppleIIe)) {
        std::printf("SKIP follow: need the //e ROM and ProDOS_2_4_3.po\n");
        return;
    }
    pom2::Settings settings;
    settings.setReadOnly(true);
    pom2::StorageCoordinator storage;
    expect(storage.mountMediaBay(controller, settings, 5, 0, hdv).ok, "mount the HDV in slot 5");
    {
        auto state = controller.lockState();
        auto* card = dynamic_cast<DiskIICard*>(state.memory().slotBus().peripheral(6));
        expect(card && card->insertDisk(0, floppy), "insert the ProDOS floppy in S6 D1");
    }
    pom2::DiskInspectorPane panes[1];
    dv::Follow follow;
    dv::TrailTime time;
    controller.coldBoot();
    const int base = controller.getBaseCyclesPerFrame(), turbo = 1'000'000;
    const int floppyId = 6 * 2 + 0, hardId = 300 + 5 * 20 + 0;
    bool sawFloppy = false, sawHard = false, flapped = false, mapHad = false;
    int last = -1;
    for (int f = 0; f < 12 * 60; ++f) {
        if (f == 6 * 60) controller.memory().queueKey(0x09);   // TAB: the next volume
        const bool busy = anyDriveBusy(controller.memory());
        const int frame = busy ? turbo : base;
        for (int done = 0; done < frame;) done += controller.cpu().run(frame - done);
        uint32_t now = 0;
        std::vector<DriveView> drives;
        {
            auto state = controller.lockState();
            drives = pom2::inspector::gather(state, controller, true, panes, 1, now, true);
        }
        time.advance(now, busy ? static_cast<double>(base) / turbo : 1.0);
        std::vector<dv::Activity> activity;
        for (const auto& d : drives) activity.push_back({d.id, dv::idleOf(d.active, d.lastAccess, time)});
        const int shown = dv::follow(follow, activity, time.shownNow());
        if (shown >= 0) panes[0].drive = shown;
        if (shown == 300 + 5 * 20 && !mapHad)
            for (uint32_t s : panes[0].blocks.read) mapHad |= s != 0;
        if (shown == floppyId && f < 6 * 60) sawFloppy = true;
        if (shown == hardId) sawHard = true;
        if (last == hardId && shown == floppyId) flapped = true;
        if (shown >= 0) last = shown;
    }
    expect(sawFloppy, "Drive in use shows the boot floppy first");
    expect(sawHard, "…then the hard disk once ProDOS reads it");
    expect(!flapped, "…and does not flap back");
    expect(last == hardId, "…and stays on it");
    expect(mapHad, "its block map holds the reads that moved the pane there");
}

void iicPlusSony()
{
    TempCopies temps;
    EmulationController controller;
    const auto disk = copyOf(temps, "disks_3.5/A2DeskTop-1.5-en_800k.2mg", "pom2_inspector_iicp.2mg");
    if (!configure(controller, SystemProfile::AppleIIcPlus) || disk.empty() ||
        !plug(controller, "diskii", 6, SystemProfile::AppleIIcPlus)) {
        std::printf("SKIP //c Plus: need roms/apple2cp.rom and the A2DeskTop 800K image\n");
        return;
    }
    expect(controller.mount35(0, disk), "mount the //c Plus internal drive");
    Watch w;
    w.id = 500;
    run(controller, w, 40);
    expect(w.found && w.kind == Kind::Floppy35 && w.loaded, "internal drive listed");
    expect(w.fresh && w.head && !w.derived, "the mechanism's trail and head");
    expect(w.followed, "Drive in use shows it");
}

}  // namespace

int main()
{
    smartPortHle(false);
    smartPortHle(true);
    dosSectorOrder();
    hardDisk();
    followFloppyToHardDisk();
    iicPlusSony();
    if (failures) {
        std::printf("disk_inspector_devices: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("disk_inspector_devices: OK\n");
    return 0;
}
