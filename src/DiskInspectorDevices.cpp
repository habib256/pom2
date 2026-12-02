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

#include "DiskInspectorDevices.h"

#include "Block512Backing.h"
#include "Disk35Image.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "LironCard.h"
#include "Memory.h"
#include "SlotBus.h"
#include "Sony35Drive.h"

#include <cstddef>
#include <string>
#include <vector>

namespace pom2::inspector {

bool Device::loaded() const
{
    if (card) return card->driveImage(drive).isLoaded();
    if (image35) return image35->isLoaded();
    return blocks && blocks->isLoaded();
}

std::string Device::path() const
{
    if (card) return card->driveImage(drive).getPath();
    if (image35) return image35->path();
    return blocks ? blocks->path() : std::string();
}

std::vector<Device> devices(const StateAccess& state, EmulationController& ctl)
{
    std::vector<Device> out;
    Memory& mem = state.memory();
    auto& bus = mem.slotBus();
    for (int slot = 0; slot < SlotBus::kSlotCount; ++slot) {
        SlotPeripheral* p = bus.peripheral(slot);
        if (!p) continue;
        const std::string s = "S" + std::to_string(slot);
        if (auto* card = dynamic_cast<DiskIICard*>(p)) {
            for (int d = 0; d < DiskIICard::kDriveCount; ++d) {
                Device dev;
                dev.id = slot * DiskIICard::kDriveCount + d;
                dev.label = s + " D" + std::to_string(d + 1);
                dev.card = card;
                dev.drive = d;
                out.push_back(dev);
            }
            continue;
        }
        auto* liron = dynamic_cast<LironCard*>(p);
        const auto media = p->autosavedMedia();
        for (std::size_t i = 0; i < media.size() && i < 20; ++i) {
            auto* image = dynamic_cast<Disk35Image*>(media[i]);
            if (!image || !image->isLoaded()) continue;
            Device dev;
            dev.id = 100 + slot * 20 + static_cast<int>(i);
            dev.kind = Kind::Floppy35;
            dev.label = s + " U" + std::to_string(i + 1);
            dev.image35 = image;
            // Bays 0-1 sit behind real Sony mechanisms only when the bus
            // responder is off (LironCard.h); with it on, they serve blocks.
            if (liron && i < static_cast<std::size_t>(LironCard::kDrives) && !liron->busResponderEnabled())
                dev.sony = &liron->sessionDrive(static_cast<int>(i));
            out.push_back(dev);
        }
        const auto backings = p->blockBackings();
        for (std::size_t i = 0; i < backings.size() && i < 20; ++i) {
            if (!backings[i] || !backings[i]->isLoaded()) continue;
            Device dev;
            dev.id = 300 + slot * 20 + static_cast<int>(i);
            dev.kind = Kind::Blocks;
            dev.label = s + " U" + std::to_string(i + 1);
            dev.blocks = backings[i];
            out.push_back(dev);
        }
    }
    if (mem.isIIcPlus()) {
        for (int d = 0; d < EmulationController::kSony35Drives; ++d) {
            Disk35Image& image = ctl.disk35(d);
            if (d > 0 && !image.isLoaded()) continue;
            Device dev;
            dev.id = 500 + d;
            dev.kind = Kind::Floppy35;
            dev.label = d == 0 ? "Internal 3.5\"" : "External 3.5\" " + std::to_string(d);
            dev.image35 = &image;
            if (d == 0 || ctl.externalSony35Connected(d)) dev.sony = &ctl.sony35(d);
            out.push_back(dev);
        }
    }
    return out;
}

}  // namespace pom2::inspector
