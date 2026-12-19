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

#include "SlotRestart.h"

#include "EmulationController.h"
#include "Memory.h"
#include "MountableMediaCard.h"
#include "ProfileSwitch.h"
#include "Settings.h"
#include "SlotBus.h"
#include "SlotRebuildCoordinator.h"
#include "StorageCoordinator.h"

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

namespace pom2 {
namespace {

/// The label a medium restored from a session with no file behind it wears
/// (DiskImage_Session.cpp, Disk35Image_Session.cpp, Block512Backing_Session.cpp).
constexpr const char* kSessionDiskLabel = "(session disk)";

/// A session-only medium is in a slot card's drive or bay: a rebuild
/// remounts by path, so it would be dropped.
bool sessionOnlyMediumLoaded(const SlotBus& bus, const StorageCoordinator::RebuildSnapshot& snap)
{
    for (const auto& disk : snap.diskII)
        for (const auto& m : disk.drives)
            if (m.loaded && m.path == kSessionDiskLabel) return true;
    const auto held = [](const std::optional<StorageCoordinator::SlotMediumSnapshot>& m) {
        return m && m->loaded && m->path == kSessionDiskLabel;
    };
    if (held(snap.primaryHdv) || held(snap.primaryHdvDrive2)) return true;
    for (const auto& m : snap.cffa)
        if (m.loaded && m.path == kSessionDiskLabel) return true;
    for (int s = 0; s < SlotBus::kSlotCount; ++s)
        if (const auto* card = dynamic_cast<const MountableMediaCard*>(bus.peripheral(s)))
            for (int b = 0; b < card->bayCount(); ++b)
                if (card->bayInfo(b).path == kSessionDiskLabel) return true;
    return false;
}

/// The keys a rebuild's media resync writes (StorageCoordinator::
/// persistRebuildSettings, persistDivertedBayPaths), put back exactly as
/// they were — absent stays absent — when the machine is a loaded
/// session's: its media are the session's, never the user's startup disks.
class UserMediaKeys {
public:
    UserMediaKeys(Settings& settings, bool active) : settings_(settings), active_(active)
    {
        if (!active_) return;
        for (const char* p : kPrefixes)
            for (const std::string& k : settings_.keysWithPrefix(p))
                saved_.emplace_back(k, settings_.capture(k));
    }
    ~UserMediaKeys()
    {
        if (!active_) return;
        for (const char* p : kPrefixes)
            for (const std::string& k : settings_.keysWithPrefix(p)) {
                const bool known = std::any_of(saved_.begin(), saved_.end(),
                                               [&k](const auto& e) { return e.first == k; });
                if (!known) settings_.restore(k, Settings::Saved{});   // absent stays absent
            }
        for (const auto& [k, v] : saved_) settings_.restore(k, v);
    }
    UserMediaKeys(const UserMediaKeys&) = delete;
    UserMediaKeys& operator=(const UserMediaKeys&) = delete;

private:
    static constexpr const char* kPrefixes[] = {
        "disk_path", "disk_writeback", "hdv_", "cffa_slot", "smartport_slot", "media_slot" };
    Settings& settings_;
    const bool active_;
    std::vector<std::pair<std::string, Settings::Saved>> saved_;
};

} // namespace

bool restartSlots(EmulationController& controller, StorageCoordinator& storage,
                  SlotRebuildCoordinator& rebuild, Settings& settings,
                  SystemProfile profile, bool sessionMachine,
                  const SlotRestartHooks& hooks, std::string& error)
{
    error.clear();
    if (sessionMachine) {
        auto st = controller.lockState();
        const auto& bus = st.memory().slotBus();
        if (sessionOnlyMediumLoaded(bus, storage.captureRebuildSnapshot(bus))) {
            error = "This session has a disk with no file behind it: save the "
                    "session, or eject that disk, before changing the hardware.";
            return false;
        }
    }

    // Block a concurrent start until coldBoot has reset the new machine.
    MachineRebuildGate gate(controller);
    const auto previous = controller.getMode();
    controller.stopForRebuild();
    if (!hooks.flushMedia(error)) {
        error = "Slot rebuild refused — save failed: " + error;
        const bool runAsked = gate.lower();
        if (runAsked || previous == EmulationController::Mode::Running)
            controller.start();
        else
            controller.setMode(previous);
        return false;
    }

    // A flush may redirect a changed image to a sibling file. Take the
    // snapshot afterwards, before invalidating temporary HDV/SmartPort slots.
    const UserMediaKeys userMediaKeys(settings, sessionMachine);
    {
        auto st = controller.lockState();
        const auto snapshot = storage.captureRebuildSnapshot(st.memory().slotBus());
        storage.persistRebuildSettings(settings, snapshot);
    }
    rebuild.prepareAfterFlush();
    rebuild.stopHostWorkers();
    {
        // Detach endpoints, rebuild the bus and restore media atomically
        // with respect to the CPU worker and AI server.
        auto st = controller.lockState();
        rebuild.beginLocked(st);
        hooks.plugSlots(st);
        applyProfileRamWorks(st.memory(), settings, profile);
    }
    if (hooks.afterPlug) hooks.afterPlug();

    // DOS and ProDOS keep tables for the old cards in RAM. A warm reset
    // would leave them intact. Allocate all banks before the power-on fill.
    controller.coldBoot();
    (void)gate.lower();
    controller.start();
    {
        auto st = controller.lockState();
        rebuild.publishLocked(st);
    }
    return true;
}

} // namespace pom2
