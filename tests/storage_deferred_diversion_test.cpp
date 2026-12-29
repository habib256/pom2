// POM2 — GPL-3.0-or-later
#include "TestTempPath.h"
#include "TestTimeScale.h"
#include "Disk35Image.h"
#include "MediaAutosave.h"
#include "EmulationController.h"
#include "LironCard.h"
#include "Memory.h"
#include "SessionMedia.h"
#include "SlotBus.h"
#include "Settings.h"
#include "SmartPortCard.h"
#include "SmartPort35Unit.h"
#include "StorageCoordinator.h"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <mutex>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using Bytes = std::vector<unsigned char>;
void write(const fs::path& p, const Bytes& b) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(b.data()), b.size());
    assert(f.good());
}
Bytes read(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(f), {});
}
void replacementDuringCommand(const fs::path& dir, bool samePath, bool mountRequest) {
    const std::string prefix = mountRequest ? "mount-" : "eject-";
    const auto oldPath = dir / (prefix + (samePath ? "remount-old.po" : "old.po"));
    const auto newPath = samePath ? oldPath : dir / (prefix + "new.po");
    const auto requestedPath = dir / (prefix + "requested.po");
    const Bytes bytes(pom2::Disk35Image::kBytesPerImage, 0);
    write(oldPath, bytes); write(newPath, bytes);
    if (mountRequest) write(requestedPath, bytes);
    EmulationController controller(AudioDevice::OutputMode::Offline);
    pom2::StorageCoordinator storage;
    pom2::Settings settings; settings.setReadOnly(true);
    {
        auto state = controller.lockState();
        auto card = std::make_unique<pom2::LironCard>(1);
        auto* live = card.get();
        state.memory().slotBus().plug(1, std::move(card));
        std::string error;
        assert(live->mountBay(0, oldPath.string(), error));
        live->setBayWriteBack(0, true);
        Bytes block(512, 0x5a);
        assert(live->drive(0).image()->writeBlock(3, block.data()));
    }
    // Pause the unlocked commit so replacement happens deterministically
    // after capture, rather than relying on the disk write's duration.
    std::unique_lock<std::mutex> gate(pom2::detail::MediaCommitOrder::instance().m);
    pom2::StorageCoordinator::MediaCommandResult result;
    std::thread eject([&] {
        result = mountRequest ? storage.mountMediaBay(controller, settings, 1, 0, requestedPath.string())
                              : storage.ejectMediaBay(controller, settings, 1, 0);
    });
    bool captured = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30 * pom2test::timeScale());
    while (std::chrono::steady_clock::now() < deadline) {
        {
            auto state = controller.lockState();
            auto* live = dynamic_cast<pom2::LironCard*>(state.memory().slotBus().peripheral(1));
            captured = !live->bayInfo(0).hasUnsavedChanges;
            if (captured) {
                std::string error;
                assert(live->mountBay(0, newPath.string(), error));
                Bytes block(512, 0x6b);
                assert(live->drive(0).image()->writeBlock(7, block.data()));
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    gate.unlock(); eject.join();
    assert(captured);
    auto state = controller.lockState();
    auto* live = dynamic_cast<pom2::LironCard*>(state.memory().slotBus().peripheral(1));
    assert(live->bayInfo(0).loaded && live->bayInfo(0).path == newPath.string());
    assert(!result.ok); // The request was for the outgoing mount only.
    assert(live->bayInfo(0).hasUnsavedChanges);
    if (!samePath) assert(read(newPath) == bytes);
    auto expected = bytes;
    std::fill(expected.begin() + 3 * 512, expected.begin() + 4 * 512, 0x5a);
    assert(read(oldPath) == expected);
    live->drive(0).image()->eject(); // discard the newcomer's deliberate test write
}
void replacementDuringSmartPortCommand(const fs::path& dir, bool samePath, int action) {
    const std::string prefix = action == 2 ? "hdv-route-" : action == 1 ? "routed-" : "type-";
    const auto oldPath = dir / (prefix + (samePath ? "remount-old.po" : "old.po"));
    const auto newPath = samePath ? oldPath : dir / (prefix + "new.po");
    const auto requestedPath = dir / (prefix + "requested.po");
    const Bytes bytes(pom2::Disk35Image::kBytesPerImage, 0);
    write(oldPath, bytes); write(newPath, bytes);
    if (action) write(requestedPath, action == 2 ? Bytes(2 * 1024 * 1024, 0) : bytes);
    EmulationController controller(AudioDevice::OutputMode::Offline);
    pom2::StorageCoordinator storage;
    pom2::Settings settings; settings.setReadOnly(true);
    {
        auto state = controller.lockState();
        auto card = std::make_unique<pom2::SmartPortCard>(1);
        card->setUnit(0, std::make_unique<pom2::SmartPort35Unit>());
        auto* live = card.get();
        state.memory().slotBus().plug(1, std::move(card));
        std::string error;
        assert(live->mountBay(0, oldPath.string(), error));
        live->setBayWriteBack(0, true);
        Bytes block(512, 0x5a);
        assert(dynamic_cast<pom2::SmartPort35Unit*>(live->unit(0))->image().writeBlock(3, block.data()));
    }
    // Pause the unlocked commit so replacement happens deterministically
    // after capture, rather than relying on the disk write's duration.
    std::unique_lock<std::mutex> gate(pom2::detail::MediaCommitOrder::instance().m);
    pom2::StorageCoordinator::MediaCommandResult result;
    std::thread eject([&] {
        if (action == 2) result = storage.mountHdv(controller, settings, requestedPath.string(), true);
        else if (action == 1) result = storage.mountDisk35(controller, settings, 0, requestedPath.string(), false);
        else result = storage.setMediaBayType(controller, settings, 1, 0, "");
    });
    bool captured = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30 * pom2test::timeScale());
    while (std::chrono::steady_clock::now() < deadline) {
        {
            auto state = controller.lockState();
            auto* live = dynamic_cast<pom2::SmartPortCard*>(state.memory().slotBus().peripheral(1));
            captured = !live->bayInfo(0).hasUnsavedChanges;
            if (captured) {
                std::string error;
                assert(live->mountBay(0, newPath.string(), error));
                Bytes block(512, 0x6b);
                assert(dynamic_cast<pom2::SmartPort35Unit*>(live->unit(0))->image().writeBlock(7, block.data()));
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    gate.unlock(); eject.join();
    assert(captured);
    auto state = controller.lockState();
    auto* live = dynamic_cast<pom2::SmartPortCard*>(state.memory().slotBus().peripheral(1));
    assert(live->bayInfo(0).loaded && live->bayInfo(0).path == newPath.string());
    assert(!result.ok); // The request was for the outgoing mount only.
    assert(live->bayInfo(0).hasUnsavedChanges);
    if (!samePath) assert(read(newPath) == bytes);
    auto expected = bytes;
    std::fill(expected.begin() + 3 * 512, expected.begin() + 4 * 512, 0x5a);
    assert(read(oldPath) == expected);
    dynamic_cast<pom2::SmartPort35Unit*>(live->unit(0))->image().eject(); // discard the newcomer's deliberate test write
}
// A SmartPort card's 3.5" unit flushed in two phases: a diversion made by the
// unlocked commit is reported to the unit, as on the Liron. The card had no
// override, so the unit went on reading "saved" with no copy named.
void smartPortFlushReportsTheDiversion(const fs::path& dir) {
    const auto path = dir / "sp-flush.po";
    const Bytes original(pom2::Disk35Image::kBytesPerImage, 0);
    write(path, original);
    EmulationController controller(AudioDevice::OutputMode::Offline);
    pom2::StorageCoordinator storage;
    std::vector<pom2::StorageCoordinator::DeferredFlush> pending(1);
    std::string error;
    {
        auto state = controller.lockState();
        auto card = std::make_unique<pom2::SmartPortCard>(1);
        card->setUnit(0, std::make_unique<pom2::SmartPort35Unit>());
        auto* live = card.get();
        state.memory().slotBus().plug(1, std::move(card));
        assert(live->mountBay(0, path.string(), error));
        live->setBayWriteBack(0, true);
        Bytes block(512, 0x5a);
        assert(dynamic_cast<pom2::SmartPort35Unit*>(live->unit(0))->image().writeBlock(3, block.data()));
        pending[0].slot = 1; pending[0].bay = 0; pending[0].label = "slot 1 bay 1";
        assert(live->prepareFlushBay(0, pending[0].payload, error) && pending[0].payload.valid);
    }
    auto external = original;
    external[0] = 0x77;
    write(path, external);
    fs::last_write_time(path, fs::last_write_time(path) + std::chrono::seconds(5));
    assert(storage.commitDeferredFlushes(controller, pending, error));
    assert(read(path) == external);
    fs::path sibling;
    for (const auto& entry : fs::directory_iterator(dir))
        if (entry.path().stem().string().find("sp-flush.guest-") == 0)
            sibling = entry.path();
    assert(!sibling.empty());
    auto state = controller.lockState();
    auto* live = dynamic_cast<pom2::SmartPortCard*>(state.memory().slotBus().peripheral(1));
    const auto info = live->bayInfo(0);
    assert(info.persistenceState == "diverted");
    assert(info.persistenceError.find(sibling.string()) != std::string::npos);
    assert(dynamic_cast<pom2::SmartPort35Unit*>(live->unit(0))->image().persistedPath() == sibling.string());
    dynamic_cast<pom2::SmartPort35Unit*>(live->unit(0))->image().eject();
}
// A drive-type change saves the outgoing disk first. When that save went to a
// copy because another program had changed the image, the command says so, as
// an eject does: it answered "ok" with nothing in `notice`.
void typeChangeTellsWhereTheDiskWent(const fs::path& dir) {
    const auto path = dir / "type-divert.po";
    Bytes external(pom2::Disk35Image::kBytesPerImage, 0);
    write(path, external);
    EmulationController controller(AudioDevice::OutputMode::Offline);
    pom2::StorageCoordinator storage;
    pom2::Settings settings; settings.setReadOnly(true);
    {
        auto state = controller.lockState();
        auto card = std::make_unique<pom2::SmartPortCard>(1);
        card->setUnit(0, std::make_unique<pom2::SmartPort35Unit>());
        auto* live = card.get();
        state.memory().slotBus().plug(1, std::move(card));
        std::string error;
        assert(live->mountBay(0, path.string(), error));
        live->setBayWriteBack(0, true);
        Bytes block(512, 0x5a);
        assert(dynamic_cast<pom2::SmartPort35Unit*>(live->unit(0))->image().writeBlock(3, block.data()));
    }
    external[0] = 0x77;
    write(path, external);
    fs::last_write_time(path, fs::last_write_time(path) + std::chrono::seconds(5));
    const auto result = storage.setMediaBayType(controller, settings, 1, 0, "hdv");
    assert(result.ok);
    assert(read(path) == external);
    assert(result.notice.find("type-divert.guest-") != std::string::npos);
}
// A 3.5" unit diverted on a SmartPort card (slot 1) and on a Liron (slot 2)
// comes back as its copy: in a session's HOSTPATH, in the bay keys a slot
// rebuild and a machine switch mount from, and in the keys any later write
// of the bay's settings makes. They all named the other program's file.
void divertedUnitsComeBackAsTheirCopies(const fs::path& dir) {
    const auto spPath = dir / "remount-sp.po";
    const auto lironPath = dir / "remount-liron.po";
    const Bytes original(pom2::Disk35Image::kBytesPerImage, 0);
    write(spPath, original);
    write(lironPath, original);
    EmulationController controller(AudioDevice::OutputMode::Offline);
    pom2::StorageCoordinator storage;
    pom2::Settings settings; settings.setReadOnly(true);
    // What the mounts wrote (appendMediaBaySettingUpdates).
    settings.setString("smartport_slot1_unit0_type", "35");
    settings.setString("smartport_slot1_unit0_path", spPath.string());
    settings.setString("media_slot2_bay0_path", lironPath.string());
    std::vector<pom2::StorageCoordinator::DeferredFlush> pending(2);
    std::string error;
    {
        auto state = controller.lockState();
        auto sp = std::make_unique<pom2::SmartPortCard>(1);
        sp->setUnit(0, std::make_unique<pom2::SmartPort35Unit>());
        auto* spLive = sp.get();
        state.memory().slotBus().plug(1, std::move(sp));
        auto liron = std::make_unique<pom2::LironCard>(2);
        auto* lironLive = liron.get();
        state.memory().slotBus().plug(2, std::move(liron));
        pom2::MountableMediaCard* cards[2] = { spLive, lironLive };
        for (int i = 0; i < 2; ++i) {
            const auto& path = i == 0 ? spPath : lironPath;
            assert(cards[i]->mountBay(0, path.string(), error));
            cards[i]->setBayWriteBack(0, true);
            Bytes block(512, 0x5a);
            pom2::Disk35Image& image = i == 0
                ? dynamic_cast<pom2::SmartPort35Unit*>(spLive->unit(0))->image()
                : *lironLive->drive(0).image();
            assert(image.writeBlock(3, block.data()));
            pending[i].slot = i + 1; pending[i].bay = 0; pending[i].label = path.string();
            assert(cards[i]->prepareFlushBay(0, pending[i].payload, error) && pending[i].payload.valid);
            // Not diverted yet: the bay names its own file, and so does a remount.
            const auto info = cards[i]->bayInfo(0);
            assert(info.divertedTo.empty() && info.remountPath() == path.string());
        }
    }
    auto external = original;
    external[0] = 0x77;
    for (const auto& path : { spPath, lironPath }) {
        write(path, external);
        fs::last_write_time(path, fs::last_write_time(path) + std::chrono::seconds(5));
    }
    assert(storage.commitDeferredFlushes(controller, pending, error));
    fs::path spCopy, lironCopy;
    for (const auto& entry : fs::directory_iterator(dir)) {
        const auto stem = entry.path().stem().string();
        if (stem.find("remount-sp.guest-") == 0) spCopy = entry.path();
        if (stem.find("remount-liron.guest-") == 0) lironCopy = entry.path();
    }
    assert(!spCopy.empty() && !lironCopy.empty());
    assert(read(spPath) == external && read(lironPath) == external);

    pom2::StorageCoordinator::RebuildSnapshot snapshot;
    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        for (int slot : {1, 2}) {
            const auto info = dynamic_cast<pom2::MountableMediaCard*>(bus.peripheral(slot))->bayInfo(0);
            const std::string copy = (slot == 1 ? spCopy : lironCopy).string();
            // The panels still show the mounted image...
            assert(info.path == (slot == 1 ? spPath : lironPath).string());
            // ...and a remount opens the copy.
            assert(info.divertedTo == copy && info.remountPath() == copy);
        }
        std::vector<pom2::SessionHostPath> hostPaths;
        pom2::collectSessionHostPaths(controller, state.memory(), hostPaths);
        int named = 0;
        for (const auto& entry : hostPaths) {
            if (entry.slot == 1 && entry.drive == 0) { assert(entry.path == spCopy.string()); ++named; }
            if (entry.slot == 2 && entry.drive == 0) { assert(entry.path == lironCopy.string()); ++named; }
        }
        assert(named == 2);
        snapshot = storage.captureRebuildSnapshot(bus);
        // A unit past the card's count keeps its disk, and the restore mounts
        // it: its copy is in the snapshot too.
        auto* sp = dynamic_cast<pom2::SmartPortCard*>(bus.peripheral(1));
        const int count = sp->bayCount();
        auto unit = sp->setUnit(0, nullptr);
        (void)sp->setUnit(3, std::move(unit));
        sp->setUnitCount(2);
        assert(sp->bayInfo(3).loaded && sp->bayCount() == 2);
        assert(storage.captureRebuildSnapshot(bus).divertedBays.size() == 2 &&
               "a diverted unit past the count was left out of the snapshot");
        (void)sp->setUnit(0, sp->setUnit(3, nullptr));
        sp->setUnitCount(count);
    }
    assert(snapshot.divertedBays.size() == 2);

    // A machine switch writes the path keys alone; an auto-plugged SmartPort
    // card writes none, diverted or not.
    {
        pom2::Settings switched; switched.setReadOnly(true);
        switched.setString("smartport_slot1_unit0_path", spPath.string());
        storage.markAutoProvisionedSmartPort(1);
        storage.persistDivertedBayPaths(switched, snapshot);
        assert(switched.getString("smartport_slot1_unit0_path", "") == spPath.string());
        assert(switched.getString("media_slot2_bay0_path", "") == lironCopy.string());
        storage.clearAutoProvisioned();
    }
    // A slot rebuild and the quit: the same, under persistRebuildSettings.
    storage.persistRebuildSettings(settings, snapshot);
    assert(settings.getString("smartport_slot1_unit0_path", "") == spCopy.string());
    assert(settings.getString("smartport_slot1_unit0_type", "") == "35");
    assert(settings.getString("media_slot2_bay0_path", "") == lironCopy.string());

    // Any later key write of the bay (here the write-back tick) keeps the copy.
    pom2::Settings ticked; ticked.setReadOnly(true);
    assert(storage.setMediaBayWriteBack(controller, ticked, 1, 0, true).ok);
    assert(storage.setMediaBayWriteBack(controller, ticked, 2, 0, true).ok);
    assert(ticked.getString("smartport_slot1_unit0_path", "") == spCopy.string());
    assert(ticked.getString("media_slot2_bay0_path", "") == lironCopy.string());

    // The rebuild itself: fresh cards mounted from the keys hold the copies.
    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        dynamic_cast<pom2::SmartPort35Unit*>(dynamic_cast<pom2::SmartPortCard*>(bus.peripheral(1))->unit(0))->image().eject();
        dynamic_cast<pom2::LironCard*>(bus.peripheral(2))->drive(0).image()->eject();
        SlotBus rebuilt;
        rebuilt.plug(1, std::make_unique<pom2::SmartPortCard>(1));
        rebuilt.plug(2, std::make_unique<pom2::LironCard>(2));
        const auto restored = storage.restoreMediaFromSettings(rebuilt, settings);
        assert(restored.unresolvedPathKeys.empty());
        for (int slot : {1, 2}) {
            auto* media = dynamic_cast<pom2::MountableMediaCard*>(rebuilt.peripheral(slot));
            const auto info = media->bayInfo(0);
            assert(info.loaded && info.path == (slot == 1 ? spCopy : lironCopy).string());
            (void)media->ejectBay(0);
        }
    }
}
// The //c+ on-board 3.5" drive whose image another program rewrote, saved by
// the quit (or the browser heartbeat) within a second of the guest's last
// write — before the background autosave ran. The quit read the drive's path
// before its own commit diverted it, wrote the image into `disk35_path_1`,
// and the next launch mounted the other program's file. And a diversion
// reached no key at all until the next Apply or clean quit: the key writer
// the host runs when `mediaDiversionEpoch` moves now names the copy.
void onboardDriveFollowsItsCopy(const fs::path& dir) {
    const auto path = dir / "onboard.po";
    const Bytes original(pom2::Disk35Image::kBytesPerImage, 0);
    write(path, original);
    EmulationController controller(AudioDevice::OutputMode::Offline);
    pom2::StorageCoordinator storage;
    pom2::Settings settings; settings.setReadOnly(true);
    settings.setString("disk35_path_1", path.string());   // what the mount wrote
    assert(controller.mount35(0, path.string(), false));
    {
        auto state = controller.lockState();
        pom2::Disk35Image& image = controller.disk35(0);
        image.setWriteBackEnabled(true);
        Bytes block(512, 0x5a);
        assert(image.writeBlock(3, block.data()));
    }
    auto external = original;
    external[0] = 0x77;
    write(path, external);
    fs::last_write_time(path, fs::last_write_time(path) + std::chrono::seconds(5));
    const auto epoch = pom2::mediaDiversionEpoch().load();
    std::string error;
    assert(storage.commitOnboardDisk35(controller, error) && error.empty());
    fs::path sibling;
    for (const auto& entry : fs::directory_iterator(dir))
        if (entry.path().stem().string().find("onboard.guest-") == 0) sibling = entry.path();
    assert(!sibling.empty());
    assert(read(path) == external);
    auto expected = original;
    std::fill(expected.begin() + 3 * 512, expected.begin() + 4 * 512, 0x5a);
    assert(read(sibling) == expected);
    {
        auto state = controller.lockState();
        const pom2::Disk35Image& image = controller.disk35(0);
        // The drive was told: the quit reads its path after this call.
        assert(image.persistedPath() == sibling.string());
        assert(image.persistence().state == "diverted");
        assert(!image.hasUnsavedChanges());
    }
    assert(pom2::mediaDiversionEpoch().load() > epoch);
    // The key writer the host runs when the count moves.
    storage.persistMediaDiversions(controller, settings);
    assert(settings.getString("disk35_path_1", "") == sibling.string());
    // And any later write of the drive's keys (here the write-back toggle).
    pom2::Settings ticked; ticked.setReadOnly(true);
    assert(storage.setDisk35WriteBack(controller, ticked, 0, true, true).ok);
    assert(ticked.getString("disk35_path_1", "") == sibling.string());
    // Nothing to save: a second commit writes nothing and moves nothing.
    const auto settled = pom2::mediaDiversionEpoch().load();
    assert(storage.commitOnboardDisk35(controller, error));
    assert(pom2::mediaDiversionEpoch().load() == settled);
    controller.disk35(0).eject();
}
int main() {
    const auto dir = pom2test::tempDir() /
        ("pom2-deferred-diversion-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    for (int mode : {0, 1, 2, 3, 4}) {
        const auto path = dir / (std::to_string(mode) + ".po");
        Bytes original(pom2::Disk35Image::kBytesPerImage, 0);
        write(path, original);
        EmulationController controller(AudioDevice::OutputMode::Offline);
        pom2::StorageCoordinator storage;
        std::vector<pom2::StorageCoordinator::DeferredFlush> pending;
        std::string error;
        {
            auto state = controller.lockState();
            auto card = std::make_unique<pom2::LironCard>(1);
            auto* live = card.get();
            state.memory().slotBus().plug(1, std::move(card));
            assert(live->mountBay(0, path.string(), error));
            live->setBayWriteBack(0, true);
            Bytes block(512, 0x5a);
            assert(live->drive(0).image()->writeBlock(3, block.data()));
            if (mode < 3) {
                assert(storage.flushAll(state.memory().slotBus(), error, &pending));
                assert(pending.size() == 1);
            }
            if (mode == 1) {
                // A same-path remount is still a different mount identity.
                assert(live->mountBay(0, path.string(), error));
            } else if (mode == 2) {
                // Completion must preserve writes made after capture.
                block.assign(512, 0x6b);
                assert(live->drive(0).image()->writeBlock(4, block.data()));
            }
        }
        auto external = original;
        external[0] = 0x77;
        write(path, external);
        fs::last_write_time(path, fs::last_write_time(path) + std::chrono::seconds(5));
        std::string notice;
        if (mode >= 3) {
            pom2::Settings settings;
            settings.setReadOnly(true);
            const auto replacement = dir / (std::to_string(mode) + "-replacement.po");
            if (mode == 4) write(replacement, Bytes(original.size(), 0));
            const auto result = storage.mountMediaBay(controller, settings, 1, 0, replacement.string());
            assert(result.ok == (mode == 4));
            notice = result.notice;
        } else {
            assert(storage.commitDeferredFlushes(controller, pending, error));
            assert(error.empty() && pending.empty());
        }
        assert(read(path) == external);
        fs::path sibling;
        for (const auto& entry : fs::directory_iterator(dir))
            if (entry.path().stem().string().find(std::to_string(mode) + ".guest-") == 0)
                sibling = entry.path();
        assert(!sibling.empty());
        if (mode >= 3) assert(notice.find(sibling.string()) != std::string::npos);
        std::fill(original.begin() + 3 * 512, original.begin() + 4 * 512, 0x5a);
        assert(read(sibling) == original);
        {
            auto state = controller.lockState();
            auto* live = dynamic_cast<pom2::LironCard*>(state.memory().slotBus().peripheral(1));
            const auto info = live->bayInfo(0);
            assert(info.persistenceState == (mode == 1 || mode == 4 ? "saved" : "diverted"));
            if (mode != 1 && mode != 4) assert(info.persistenceError.find(sibling.string()) != std::string::npos);
            assert(info.hasUnsavedChanges == (mode == 2));
            if (mode == 2) {
                assert(live->drive(0).image()->saveDirty());
                std::fill(original.begin() + 4 * 512, original.begin() + 5 * 512, 0x6b);
                assert(read(sibling) == original);
                assert(read(path) == external);
                assert(!live->bayInfo(0).hasUnsavedChanges);
            }
            live->drive(0).image()->eject();
        }
    }
    replacementDuringCommand(dir, false, false);
    replacementDuringCommand(dir, true, false);
    replacementDuringCommand(dir, false, true);
    replacementDuringCommand(dir, true, true);
    replacementDuringSmartPortCommand(dir, false, false);
    replacementDuringSmartPortCommand(dir, true, false);
    replacementDuringSmartPortCommand(dir, false, true);
    replacementDuringSmartPortCommand(dir, true, true);
    replacementDuringSmartPortCommand(dir, false, 2);
    replacementDuringSmartPortCommand(dir, true, 2);
    smartPortFlushReportsTheDiversion(dir);
    typeChangeTellsWhereTheDiskWent(dir);
    divertedUnitsComeBackAsTheirCopies(dir);
    onboardDriveFollowsItsCopy(dir);
    fs::remove_all(dir);
}
