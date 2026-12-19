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

// Transactional SlotBus rebuild order and phase contract.

#include "DiskIICard.h"
#include "DiskImage.h"
#include "EmulationController.h"
#include "Settings.h"
#include "SlotRestart.h"
#include "StorageCoordinator.h"
#include "SlotBus.h"
#include "SlotPeripheral.h"
#include "SlotRebuildCoordinator.h"

#include <cassert>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

class ProbeCard final : public SlotPeripheral
{
public:
    explicit ProbeCard(std::vector<std::string>& events) : events_(events) {}
    ~ProbeCard() override { events_.push_back("clear-slot-bus"); }
    std::string_view name() const override { return "rebuild probe"; }

private:
    std::vector<std::string>& events_;
};

void expectLogicError(const std::function<void()>& operation)
{
    bool rejected = false;
    try {
        operation();
    } catch (const std::logic_error&) {
        rejected = true;
    }
    assert(rejected);
}

void testSessionPlan()
{
    pom2::SlotConfigurationCoordinator slots;
    pom2::Settings settings;
    pom2::SlotConfigurationCoordinator::CardMap live{}, draft{};
    live[4] = "mouseaw";
    draft[4] = "softcard";
    {
        const pom2::SessionSlotPlan apply(slots, &draft);
        {
            const pom2::SessionSlotPlan restart(slots, &live);
            assert(slots.resolve(settings, pom2::SystemProfile::AppleIIe)[4] == "softcard");
        }
        assert(slots.hasPlanOverride());
    }
    assert(!slots.hasPlanOverride());
    {
        const pom2::SessionSlotPlan firmware(slots, &live);
        assert(slots.resolve(settings, pom2::SystemProfile::AppleIIe)[4] == "mouseaw");
    }
    assert(!slots.hasPlanOverride());
}

void testSlotRestart(EmulationController& controller)
{
    using Profile = pom2::SystemProfile;
    using Mode = EmulationController::Mode;
    pom2::Settings settings;
    settings.setReadOnly(true);
    settings.setString("disk_path_slot6", "startup.dsk");
    settings.setInt("ramworks_banks", 4);
    pom2::StorageCoordinator storage;
    bool published = false;
    pom2::SlotRebuildCoordinator rebuild({
        [] {}, [] {}, [] {}, [] {}, [] {}, [] {}, [] {}, [&] { published = true; }
    });
    pom2::SlotRestartHooks hooks;
    std::string error;
    auto restart = [&] {
        return pom2::restartSlots(controller, storage, rebuild, settings,
                                  Profile::AppleIIe, true, hooks, error);
    };

    // An embedded drive 2 has no path to remount. Reject before flushing
    // or invalidating the old machine.
    auto disk = std::make_unique<DiskIICard>(6);
    auto image = std::make_unique<DiskImage>();
    std::vector<uint8_t> record{'D', 'R', 'O', '1', 1, 16, 0, 0};
    record.resize(8 + DiskImage::kTracks * DiskImage::kNibblesPerTrack);
    assert(image->loadReadOnlySession(record.data(), record.size(), error));
    assert(disk->installDisk(1, std::move(*image)));
    {
        auto st = controller.lockState();
        st.memory().slotBus().plug(6, std::move(disk));
    }
    assert(!restart() && error.find("no file") != std::string::npos);
    assert(rebuild.generation() == 0 && !controller.machineRebuilding());
    {
        auto st = controller.lockState();
        auto* card = dynamic_cast<DiskIICard*>(st.memory().slotBus().peripheral(6));
        assert(card && card->isDiskLoaded(1));
        assert(card->ejectDisk(1));
    }

    controller.stop();
    hooks.flushMedia = [&](std::string& reason) {
        assert(controller.machineRebuilding());
        reason = "disk full";
        return false;
    };
    assert(!restart() && error.find("disk full") != std::string::npos);
    assert(!controller.machineRebuilding() && controller.getMode() == Mode::Stopped);
    assert(rebuild.generation() == 0 && !published);

    hooks.flushMedia = [](std::string&) { return true; };
    hooks.plugSlots = [&](pom2::StateAccess& st) {
        assert(controller.machineRebuilding());
        assert(!st.memory().slotBus().peripheral(6));
        assert(settings.getString("disk_path_slot6", "missing").empty());
        assert(settings.has("disk_path_slot6_drive2"));
        st.memory().slotBus().plug(6, std::make_unique<DiskIICard>(6));
    };
    hooks.afterPlug = [&] {
        auto st = controller.lockState();
        assert(st.memory().ramWorksBanks() == 4);
        assert(controller.machineRebuilding() && !published);
    };
    controller.holdMachine();
    assert(restart() && error.empty());
    assert(published && !controller.machineRebuilding() && controller.getMode() == Mode::Stopped);
    assert(settings.getString("disk_path_slot6", "") == "startup.dsk");
    assert(!settings.has("disk_path_slot6_drive2") && !settings.has("disk_writeback_slot6"));
    controller.releaseMachineHold(false, nullptr, true);
    controller.stop();

    // A throwing plug must also return the startup keys and lower the gate.
    hooks.plugSlots = [](pom2::StateAccess&) { throw std::runtime_error("plug failed"); };
    try {
        restart();
        assert(false);
    } catch (const std::runtime_error&) {
        auto st = controller.lockState();
        rebuild.abandonLocked(st);
    }
    assert(!controller.machineRebuilding());
    assert(settings.getString("disk_path_slot6", "") == "startup.dsk");
    assert(!settings.has("disk_path_slot6_drive2"));
}

} // namespace

int main()
{
    EmulationController controller;
    std::vector<std::string> events;

    // No lifecycle edge is optional: a partially-wired coordinator would
    // make the apparent transaction less safe than the explicit old code.
    expectLogicError([] {
        pom2::SlotRebuildCoordinator invalid({});
    });

    pom2::SlotRebuildCoordinator rebuild({
        [&] { events.push_back("invalidate-history"); },
        [&] { events.push_back("detach-control"); },
        [&] { events.push_back("detach-audio"); },
        [&] { events.push_back("detach-frontend"); },
        [&] { events.push_back("reset-printer"); },
        [&] {
            // The whole point of the phase: the join runs with the machine
            // lock RELEASED. A future move of this hook back inside
            // beginLocked fails here.
            assert(controller.stateMutex().try_lock());
            controller.stateMutex().unlock();
            events.push_back("stop-network");
        },
        [&] { events.push_back("detach-display"); },
        [&] { events.push_back("publish-control"); },
    });

    assert(rebuild.phase() ==
           pom2::SlotRebuildCoordinator::Phase::Stable);
    assert(rebuild.generation() == 0);

    // The bus cannot be cleared without first proving media was flushed,
    // and host workers cannot stop before that flush.
    {
        auto state = controller.lockState();
        expectLogicError([&] { rebuild.beginLocked(state); });
    }
    expectLogicError([&] { rebuild.stopHostWorkers(); });
    assert(events.empty());

    rebuild.prepareAfterFlush();
    assert(rebuild.phase() ==
           pom2::SlotRebuildCoordinator::Phase::Prepared);
    assert(rebuild.generation() == 1);
    assert((events == std::vector<std::string>{"invalidate-history"}));
    expectLogicError([&] { rebuild.prepareAfterFlush(); });

    // Clearing the bus still requires the host workers to have been
    // joined with the lock released.
    {
        auto state = controller.lockState();
        expectLogicError([&] { rebuild.beginLocked(state); });
    }

    rebuild.stopHostWorkers();
    assert(rebuild.phase() ==
           pom2::SlotRebuildCoordinator::Phase::WorkersStopped);
    assert((events == std::vector<std::string>{
        "invalidate-history",
        "stop-network",
    }));
    expectLogicError([&] { rebuild.stopHostWorkers(); });

    {
        auto state = controller.lockState();
        state.memory().slotBus().plug(4, std::make_unique<ProbeCard>(events));
        rebuild.beginLocked(state);
        assert(!state.memory().slotBus().isPlugged(4));
        assert(rebuild.phase() ==
               pom2::SlotRebuildCoordinator::Phase::Rebuilding);
        expectLogicError([&] { rebuild.beginLocked(state); });

        const std::vector<std::string> expected{
            "invalidate-history",
            "stop-network",
            "detach-control",
            "detach-audio",
            "detach-frontend",
            "reset-printer",
            "detach-display",     // before the cards are freed (bug hunt 2026-12-09)
            "clear-slot-bus",
        };
        assert(events == expected);

        // Publication occurs only once the caller declares the rebuilt
        // topology coherent while still holding stateMutex.
        rebuild.publishLocked(state);
    }

    assert(rebuild.phase() ==
           pom2::SlotRebuildCoordinator::Phase::Stable);
    assert(events.back() == "publish-control");

    {
        auto state = controller.lockState();
        expectLogicError([&] { rebuild.publishLocked(state); });
    }
    assert(events.back() == "publish-control");

    // A throwing join must not wedge the next Apply at Prepared.
    {
        bool failJoin = true;
        pom2::SlotRebuildCoordinator wedged({
            [] {},
            [] {},
            [] {},
            [] {},
            [] {},
            [&] {
                if (failJoin) {
                    failJoin = false;
                    throw std::runtime_error("join failed");
                }
            },
            [] {},
            [] {},
        });
        wedged.prepareAfterFlush();
        bool threw = false;
        try {
            wedged.stopHostWorkers();
        } catch (const std::runtime_error&) {
            threw = true;
        }
        assert(threw);
        assert(wedged.phase() ==
               pom2::SlotRebuildCoordinator::Phase::Stable);
        wedged.prepareAfterFlush();
        assert(wedged.phase() ==
               pom2::SlotRebuildCoordinator::Phase::Prepared);
        wedged.stopHostWorkers();
        assert(wedged.phase() ==
               pom2::SlotRebuildCoordinator::Phase::WorkersStopped);
        {
            auto state = controller.lockState();
            wedged.beginLocked(state);
            wedged.publishLocked(state);
        }
    }

    // An exception between beginLocked and publishLocked must not wedge the
    // coordinator in Rebuilding: abandonLocked publishes the endpoints the
    // teardown detached and returns to Stable, so the next Apply runs.
    {
        std::vector<std::string> ev;
        pom2::SlotRebuildCoordinator t({
            [&] { ev.push_back("invalidate"); },
            [&] { ev.push_back("detach-control"); },
            [&] {
                ev.push_back("detach-audio");
                throw std::runtime_error("audio source teardown failed");
            },
            [] {},
            [] {},
            [] {},
            [] {},
            [&] { ev.push_back("publish"); },
        });

        { auto st = controller.lockState(); t.abandonLocked(st); }
        assert(ev.empty());   // Stable: nothing to abandon

        t.prepareAfterFlush();
        t.stopHostWorkers();
        {
            auto st = controller.lockState();
            bool threw = false;
            try {
                t.beginLocked(st);
            } catch (const std::runtime_error&) {
                threw = true;
            }
            assert(threw);
            // The throw came after detach-control: the phase must say so.
            assert(t.phase() ==
                   pom2::SlotRebuildCoordinator::Phase::Rebuilding);
            t.abandonLocked(st);
        }
        assert(t.phase() == pom2::SlotRebuildCoordinator::Phase::Stable);
        assert((ev == std::vector<std::string>{
            "invalidate", "detach-control", "detach-audio", "publish"}));

        // Abandoned before the teardown: nothing was detached, so nothing is
        // published.
        ev.clear();
        t.prepareAfterFlush();
        t.stopHostWorkers();
        { auto st = controller.lockState(); t.abandonLocked(st); }
        assert(t.phase() == pom2::SlotRebuildCoordinator::Phase::Stable);
        assert((ev == std::vector<std::string>{"invalidate"}));

        t.prepareAfterFlush();   // and the next transaction starts
        assert(t.phase() == pom2::SlotRebuildCoordinator::Phase::Prepared);
    }

    testSessionPlan();
    testSlotRestart(controller);
    return 0;
}
