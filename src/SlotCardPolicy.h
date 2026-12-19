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
#include "SlotConnectors.h"
#include "SystemProfile.h"

#include <algorithm>
#include <string_view>

namespace pom2::slots {

// Shared by the picker, --slot and saved-plan resolution. The //c's
// built-ins and physical connector restrictions are handled separately.
inline const char* profileConflict(const ProfileConfig& cfg, std::string_view key)
{
    if (key == "videoterm" && cfg.iieMode)
        return "the Videx Videoterm is a ][ / ][+ card. This machine's 80 columns are built in";
    if (key == "vidhd" && (!cfg.iieMode || cfg.noPhysicalSlots))
        return "the VidHD needs a //e with auxiliary RAM and expansion slots";
    if (key == "superdrive" && !superDriveFitsProfile(cfg.profile))
        return "the Apple II 3.5 Disk Controller Card needs a //e";
    return nullptr;
}

inline bool acceptsCard(const Connector& row, std::string_view key)
{
    return row.accepts.empty() ||
           std::find(row.accepts.begin(), row.accepts.end(), key) != row.accepts.end();
}

struct Firmware {
    bool mouse, mouseAw, scsi, cffa, videoterm;

    const char* missingReason(std::string_view key) const
    {
        if (key == "mouse" && !mouse)
            return "ROM dumps missing (roms/mouse_341-0270-c.bin + roms/mouse_341-0269.bin)";
        if (key == "mouseaw" && !mouseAw)
            return "ROM dump missing (the mouse slot EPROM)";
        if (key == "scsi-revc" && !scsi)
            return "ROM dump missing (roms/341-0437-a.bin)";
        if (key == "cffa" && !cffa)
            return "ROM dump missing (roms/cffa20ee02.bin or roms/cffa20eec02.bin)";
        if (key == "videoterm" && !videoterm)
            return "ROM dumps missing (roms/videx_videoterm_v24_60hz.bin "
                   "or _50hz.bin + roms/videx_videoterm_char_normal.bin)";
        return nullptr;
    }
};

inline bool duplicate(const ProfileConfig& cfg,
                      const SlotConfigurationCoordinator::CardMap& draft, int slot)
{
    if (slot < 1 || slot > 7 || cfg.builtInSlots[slot]) return false;
    const auto& key = draft[slot];
    if (key.empty() || SlotConfigurationCoordinator::isMultiInstance(key)) return false;
    for (int other = 1; other <= 7; ++other)
        if (other != slot && !cfg.builtInSlots[other] && draft[other] == key) return true;
    return false;
}

enum class Slot3Warning { None, Printer, Mouse, Other };

struct Placement {
    bool mousePrefers4 = false;
    bool audioPrefers4 = false;
    bool videotermNeeds3 = false;
    Slot3Warning slot3 = Slot3Warning::None;
};

// Advisory only. A //c header uses a virtual slot index for persistence,
// but has neither the //e's slot-3 ROM conflict nor a choice of slots.
inline Placement placement(const ProfileConfig& cfg, int slot, std::string_view key)
{
    Placement result;
    if (cfg.noPhysicalSlots || key.empty()) return result;
    const bool mouse = key == "mouse" || key == "mouseaw";
    result.mousePrefers4 = slot != 4 && mouse;
    result.audioPrefers4 = slot != 4 &&
        (key == "mockingboard" || key == "mockingboard_i" || key == "mockingboard_c" ||
         key == "megaaudio" || key == "phasor");
    result.videotermNeeds3 = slot != 3 && key == "videoterm";
    if (slot == 3 && cfg.iieMode) {
        if (key == "grappler" || key == "printer") result.slot3 = Slot3Warning::Printer;
        else result.slot3 = mouse ? Slot3Warning::Mouse : Slot3Warning::Other;
    }
    return result;
}

} // namespace pom2::slots
