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

#include "DiskInspectorPane.h"
#include "HeadTrail.h"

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
    /// (Internal Disks & Media's Inspect button sets it so); a slot card's 3.5" unit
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

/// One drive as the window draws it this frame, read under the lock.
struct DriveView {
    int id = -1;
    Kind kind = Kind::Floppy525;
    std::string label, path;
    bool loaded = false;
    bool hasRawFlux = false;
    uint64_t mountId = 0;
    int pos = 0;              // the head: quarter-track (5.25") or track * 2 + side (3.5")
    float turn = -1.f;        // its angle in turns; < 0: not drawn
    bool estimated = false;   // 5.25": the angle comes from the nibble cursor
    bool spinning = false, writing = false;
    bool headKnown = false;   // there is a head to draw
    bool derived = false;     // 3.5": the head stands for the last block served
    uint32_t headAt = 0;      // …and when it was served (shown while fresh)
    uint32_t blockCount = 0;
    int sides = 1;
    int interleave = 4;
    /// What "Drive in use" follows: the stamp (beam's clock) of the last
    /// read or write (0 = none), and whether the device is being accessed
    /// right now (a Disk II or Sony drive spinning with a disk in it).
    uint32_t lastAccess = 0;
    bool active = false;
    /// On the beam's clock, whatever the device stamps on (the Disk II card
    /// stamps on its own; gather moves its marks across).
    HeadTrail::View trail;
};

/// One frame of the window's look at the machine, taken under the lock:
/// every device as `devices` lists it, read into a DriveView. On the way it
/// gives every 3.5" trail and block device the beam's clock (they record
/// nothing before), observes the block devices a pane shows — every loaded
/// one with `observeAll` (a pane on "Drive in use" may show any of them
/// next, and a map that only begins at the switch has missed the reads that
/// caused it) — and stops observing the rest, copies the block trail of
/// each pane that shows a block device and moves its volume scan one step
/// (BlockVolumeMap.h; the caller runs its unlocked half, `digest`), and says in `panes[0].observing`
/// whether one is observed. `angles`: read the Disk II head angle. `now`:
/// the beam's clock, as a stamp.
std::vector<DriveView> gather(const StateAccess& state, EmulationController& ctl, bool angles,
                              DiskInspectorPane* panes, int paneCount, uint32_t& now,
                              bool observeAll = false);

/// The inventory, in slot order then the //c+'s drives. Every Disk II drive
/// is listed (empty ones too, as before); 3.5" and block units only while
/// they hold a medium — a Liron has fourteen bays — except the //c+'s
/// internal drive.
std::vector<Device> devices(const StateAccess& state, EmulationController& ctl);

}  // namespace pom2::inspector

#endif  // POM2_DISK_INSPECTOR_DEVICES_H
