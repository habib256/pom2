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

#include "DriveActivity.h"
#include "Block512Backing.h"
#include "DiskIICard.h"
#include "ProDOSBlockCard.h"
#include "SlotBus.h"
#include "SmartPortCard.h"
#include "SmartPortUnit.h"

#include <cstddef>

namespace pom2 {

bool tickDriveActivity(const SlotBus& bus)
{
    bool busy = false;
    const auto tick = [&](auto* device) {
        if (!device) return;
        device->tickActivityDecay();
        if (device->isBusy()) busy = true;
    };
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        auto* card = bus.peripheral(slot);
        if (!card) continue;
        if (auto* disk = dynamic_cast<DiskIICard*>(card)) {
            if (disk->isMotorOn()) busy = true;
        } else if (auto* block = dynamic_cast<ProDOSBlockCard*>(card)) {
            // HDV and CFFA already advance their own backings.
            tick(block);
        } else if (auto* sp = dynamic_cast<SmartPortCard*>(card)) {
            for (std::size_t unit = 0; unit < SmartPortCard::kMaxUnits; ++unit)
                tick(sp->unit(unit));
        } else {
            // Liron, DAN ][ and SCSI expose their backings directly.
            for (auto* backing : card->blockBackings()) tick(backing);
        }
    }
    return busy;
}

} // namespace pom2
