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

// DiskInspectorDevices — every disk the Disk Inspector can show, found under
// the machine lock: the Disk II drives (5.25"), every mounted 3.5" medium
// (a SmartPort / SuperDrive unit, a Liron bay, the //c+'s on-board drives),
// and every mounted block device (HDV, CFFA, SmartPort or Liron hard disk,
// DAN ][). The pointers are valid only while that lock is held: the window
// keeps ids between frames, never pointers.

#ifndef POM2_DISK_INSPECTOR_DEVICES_H
#define POM2_DISK_INSPECTOR_DEVICES_H

#include <cstdint>
#include <string>
#include <vector>

class DiskIICard;
class EmulationController;
namespace pom2 {
class Block512Backing;
class Disk35Image;
class Sony35Drive;
class StateAccess;
}

namespace pom2::inspector {

enum class Kind : uint8_t { Floppy525, Floppy35, Blocks };

struct Device {
    /// Stable while the slot plan stands. A Disk II drive is slot * 2 + drive
    /// (Slot Config's Inspect button sets it so); a slot card's 3.5" unit
    /// 100 + slot * 20 + unit; its block device 300 + slot * 20 + unit; the
    /// //c+'s on-board 3.5" drives 500 + drive.
    int id = -1;
    Kind kind = Kind::Floppy525;
    std::string label;                 // "S6 D1", "S5 U1", "Internal 3.5\""
    DiskIICard* card = nullptr;
    int drive = 0;
    Disk35Image* image35 = nullptr;
    /// The mechanism under `image35` when there is a modelled head (the
    /// //c+'s Sony drives, a Liron bay with its bus responder off). Null for
    /// a unit that serves blocks: its head is derived from the blocks.
    Sony35Drive* sony = nullptr;
    Block512Backing* blocks = nullptr;

    bool loaded() const;
    std::string path() const;
};

/// The inventory, in slot order then the //c+'s drives. Every Disk II drive
/// is listed (empty ones too, as before); 3.5" and block units only while
/// they hold a medium — a Liron has fourteen bays — except the //c+'s
/// internal drive.
std::vector<Device> devices(const StateAccess& state, EmulationController& ctl);

}  // namespace pom2::inspector

#endif  // POM2_DISK_INSPECTOR_DEVICES_H
