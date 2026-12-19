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

// Disk-turbo speed override composes with the base CPU budget.
//
// `MainWindow::updateAutoTurbo` cranks the machine to ~60x while a drive
// streams. It used to do that by stashing `getCyclesPerFrame()` in a
// MainWindow member and writing 1 000 000, then writing the member back when
// the drive went idle. Anything that changed the machine's speed DURING the
// burst was therefore silently reverted on exit:
//
//   * a profile switch mid-load (applyProfile writes the new profile's
//     defaultCyclesPerFrame — 20280 on PAL, 68180 on a //c+) came back as
//     whatever was current when the motor spun up;
//   * `setVideoStandard` likewise;
//   * a speed-menu / AI `/speed` change during a load never took effect at
//     all — the exit overwrote it.
//
// The override now lives in the controller: `setCyclesPerFrame` records the
// BASE, `setTurboOverride` / `clearTurboOverride` layer on top, and
// `getCyclesPerFrame` reports the EFFECTIVE budget the worker burns (which is
// what the toolbar's speed label and the AI `/speed` reply have always read).

#include "EmulationController.h"
#include "HostPacing.h"
#include "DiskIICard.h"
#include "DriveActivity.h"
#include "SmartPortCard.h"
#include "SmartPortHdvUnit.h"
#include <memory>

#include <atomic>
#include <cassert>
#include <cstdio>
#include <thread>

static void testDriveActivity()
{
    auto memory = std::make_unique<Memory>();
    auto& bus = memory->slotBus();
    assert(!pom2::tickDriveActivity(bus));
    bus.plug(6, std::make_unique<DiskIICard>(6));
    auto card = std::make_unique<pom2::SmartPortCard>(7);
    constexpr auto last = pom2::SmartPortCard::kMaxUnits - 1;
    card->setUnit(0, std::make_unique<pom2::SmartPortHdvUnit>());
    card->setUnit(last, std::make_unique<pom2::SmartPortHdvUnit>());
    auto* firstUnit = card->unit(0);
    auto* lastUnit = card->unit(last);
    bus.plug(7, std::move(card));
    assert(!pom2::tickDriveActivity(bus));

    // An earlier running motor must never short-circuit the later lamps.
    (void)memory->memRead(0xC0E9);
    firstUnit->bumpActivity();
    lastUnit->bumpActivity();
    for (int frame = 1; frame <= 8; ++frame) {
        assert(pom2::tickDriveActivity(bus));
        assert(firstUnit->isBusy() == (frame < 8));
        assert(lastUnit->isBusy() == (frame < 8));
    }
    bus.unplug(6);
    assert(!pom2::tickDriveActivity(bus));
    lastUnit->bumpActivity();
    assert(pom2::tickDriveActivity(bus));
    bus.unplug(7);
    assert(!pom2::tickDriveActivity(bus));
}

int main()
{
    testDriveActivity();
    EmulationController ctrl;

    const int ntsc = POM2_TIMING_NTSC.cyclesPerFrame;
    const int pal = POM2_TIMING_PAL.cyclesPerFrame;
    auto expectBase = [&](int expected) {
        const int actual = ctrl.getBaseCyclesPerFrame();
        if (actual == expected) return true;
        std::printf("FAIL: expected base speed %d, got %d\n", expected, actual);
        return false;
    };

    // The PAL/NTSC rescale never passes the ceiling: 2 000 000 a frame on
    // NTSC is 2 381 680 on PAL, and a session rebuild set it unclamped (bug
    // hunt 2026-12-09). MAX keeps its fixed budget.
    if (pom2::rescalePacingBudget(POM2_MAX_CYCLES_PER_FRAME, ntsc, pal,
                                  POM2_MAX_CYCLES_PER_FRAME) != POM2_MAX_CYCLES_PER_FRAME) {
        std::printf("FAIL: the rescaled budget passed the ceiling\n");
        return 1;
    }
    if (pom2::rescalePacingBudget(1'000'000, ntsc, pal, POM2_MAX_CYCLES_PER_FRAME) != 1'000'000 ||
        pom2::rescalePacingBudget(ntsc * 2, ntsc, pal, POM2_MAX_CYCLES_PER_FRAME) != pal * 2) {
        std::printf("FAIL: rescalePacingBudget\n");
        return 1;
    }

    ctrl.toggleNormalSpeed();             // Nothing remembered yet.
    if (!expectBase(ntsc)) return 1;
    ctrl.setCyclesPerFrame(ntsc / 2);
    ctrl.toggleNormalSpeed();
    if (!expectBase(ntsc)) return 1;
    ctrl.toggleNormalSpeed();
    if (!expectBase(ntsc / 2)) return 1;

    ctrl.setCyclesPerFrame(ntsc * 4);      // Replaces the previous choice.
    ctrl.setCyclesPerFrame(ntsc);          // Return to normal via the speed menu.
    ctrl.toggleNormalSpeed();
    if (!expectBase(ntsc * 4)) return 1;
    ctrl.toggleNormalSpeed();
    if (!expectBase(ntsc)) return 1;

    ctrl.setCyclesPerFrame(pal);           // Profile switches set the budget first.
    ctrl.setVideoStandard(VideoStandard::PAL);
    ctrl.setTurboOverride(1'000'000);
    ctrl.toggleNormalSpeed();
    if (!expectBase(pal * 4) || ctrl.getCyclesPerFrame() != 1'000'000) return 1;
    ctrl.clearTurboOverride();
    if (ctrl.getCyclesPerFrame() != pal * 4) return 1;

    ctrl.setCyclesPerFrame(1'000'000);     // Explicit MAX is a selectable speed.
    ctrl.toggleNormalSpeed();
    if (!expectBase(pal)) return 1;
    ctrl.setCyclesPerFrame(ntsc);
    ctrl.setVideoStandard(VideoStandard::NTSC);
    ctrl.toggleNormalSpeed();
    if (!expectBase(1'000'000)) return 1;

    // Base is the effective value while no override is engaged.
    ctrl.setCyclesPerFrame(POM2_TIMING_NTSC.cyclesPerFrame);
    assert(ctrl.getCyclesPerFrame() == POM2_TIMING_NTSC.cyclesPerFrame);
    assert(ctrl.getBaseCyclesPerFrame() == POM2_TIMING_NTSC.cyclesPerFrame);
    assert(!ctrl.turboOverrideActive());

    // Engage turbo: the effective budget jumps, the base is remembered.
    ctrl.setTurboOverride(1'000'000);
    assert(ctrl.turboOverrideActive());
    assert(ctrl.getCyclesPerFrame() == 1'000'000);
    assert(ctrl.getBaseCyclesPerFrame() == POM2_TIMING_NTSC.cyclesPerFrame);

    // A speed change DURING the burst (speed menu, AI /speed, CLI --speed)
    // updates the base without disturbing the override.
    ctrl.setCyclesPerFrame(34090);              // 2x
    assert(ctrl.getCyclesPerFrame() == 1'000'000 &&
           "turbo still owns the effective budget");
    assert(ctrl.getBaseCyclesPerFrame() == 34090);

    // A profile switch during the burst goes through the same setter.
    ctrl.setCyclesPerFrame(POM2_TIMING_PAL.cyclesPerFrame);   // PAL default
    assert(ctrl.getCyclesPerFrame() == 1'000'000);

    // Turbo lifts → the machine lands on what was last asked for, NOT on the
    // value captured when the motor spun up. This is the assertion that
    // fails on the old MainWindow-member shape (it restored the NTSC default).
    ctrl.clearTurboOverride();
    assert(!ctrl.turboOverrideActive());
    assert(ctrl.getCyclesPerFrame() == POM2_TIMING_PAL.cyclesPerFrame &&
           "turbo exit must restore the CURRENT base, not a stale capture");

    // Idempotence: a second clear (updateAutoTurbo's `turboEligible == false`
    // branch can reach it) must not move anything.
    ctrl.clearTurboOverride();
    assert(ctrl.getCyclesPerFrame() == POM2_TIMING_PAL.cyclesPerFrame);

    // A //c+ style 4x base survives a turbo round trip untouched.
    ctrl.setCyclesPerFrame(68180);
    ctrl.setTurboOverride(1'000'000);
    ctrl.clearTurboOverride();
    assert(ctrl.getCyclesPerFrame() == 68180);

    // The writers race: the UI lifts turbo while the AI `/speed` sets a new
    // base. The three fields were separate atomics, so the turbo exit could
    // load the OLD base, the speed change store base = n and the effective
    // budget = n, and the turbo exit then store the old base over it — the
    // machine ran at the old speed while `/speed` had replied n. Once both
    // writers are done, with turbo off, the effective budget must be the
    // base, whichever wrote last.
    EmulationController& c = ctrl;
    for (int round = 0; round < 200; ++round) {
        c.clearTurboOverride();
        c.setCyclesPerFrame(POM2_TIMING_NTSC.cyclesPerFrame);
        std::atomic<bool> go{false};
        std::thread ui([&] {
            while (!go.load()) {}
            for (int i = 0; i < 200; ++i) {
                c.setTurboOverride(1'000'000);
                c.clearTurboOverride();
            }
        });
        std::thread ai([&] {
            while (!go.load()) {}
            for (int i = 0; i < 200; ++i) c.setCyclesPerFrame(17030 + (i & 1) * 17030);
        });
        go.store(true);
        ui.join();
        ai.join();
        if (c.turboOverrideActive() || c.getCyclesPerFrame() != c.getBaseCyclesPerFrame()) {
            std::printf("FAIL: turbo off but the effective budget %d is not the base %d\n",
                        c.getCyclesPerFrame(), c.getBaseCyclesPerFrame());
            return 1;
        }
    }

    std::puts("OK disk_turbo_speed (override composes with the base budget)");
    return 0;
}
