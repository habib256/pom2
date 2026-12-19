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

#pragma once

#include "SlotConfigurationCoordinator.h"

#include <functional>
#include <string>

class EmulationController;

namespace pom2 {

class SlotRebuildCoordinator;
class StorageCoordinator;

// A staged Apply wraps the restart. Only the outer owner clears the plan,
// even if a flush is refused or card construction throws.
class SessionSlotPlan {
public:
    SessionSlotPlan(SlotConfigurationCoordinator& slots,
                    const SlotConfigurationCoordinator::CardMap* plan)
    {
        if (plan && !slots.hasPlanOverride()) {
            slots.setPlanOverride(*plan);
            owner_ = &slots;
        }
    }
    ~SessionSlotPlan() { if (owner_) owner_->clearPlanOverride(); }
    SessionSlotPlan(const SessionSlotPlan&) = delete;
    SessionSlotPlan& operator=(const SessionSlotPlan&) = delete;
private:
    SlotConfigurationCoordinator* owner_ = nullptr;
};

struct SlotRestartHooks {
    std::function<bool(std::string& error)> flushMedia;
    std::function<void(StateAccess&)> plugSlots;  // includes remounting both drives
    std::function<void()> afterPlug;              // host endpoints, unlocked
};

// Restart the current profile after a hardware edit. A refusal leaves the
// outgoing machine intact. The host handles exceptions via abandonLocked.
bool restartSlots(EmulationController& controller, StorageCoordinator& storage,
                  SlotRebuildCoordinator& rebuild, Settings& settings,
                  SystemProfile profile, bool sessionMachine,
                  const SlotRestartHooks& hooks, std::string& error);

} // namespace pom2
