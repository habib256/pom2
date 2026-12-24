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

// SmartPort_ImGui — configuration panel for the slot-plugged SmartPortCard
// (Liron-class). One row per unit (up to kMaxUnits, 14): type selector
// ([empty] / 3.5" 800K / ProDOS HDV), mount + eject buttons, write-back
// toggle, and an inline path field. The panel is pure data-in / actions-
// out — MainWindow owns the SmartPortCard pointer and applies the
// requested changes under the state mutex.
//
// Why a separate panel from `Disk35Controller_ImGui`: the existing
// 3.5" panel drives the //c+ on-board pair of `Disk35Image` instances
// owned by `EmulationController`. Slot-plugged Liron-class cards now
// own their units independently (different concerns: on-board hub vs
// slot-card chain), so they need their own UI surface.

#ifndef POM2_SMARTPORT_IMGUI_H
#define POM2_SMARTPORT_IMGUI_H

#include <array>
#include <cstdint>
#include <string>

namespace pom2 {

class SmartPort_ImGui
{
public:
    // ── Input snapshot the host (MainWindow) populates each frame ─────
    struct UnitSnapshot {
        // "" = empty slot. Non-empty = SmartPortUnit::kindKey of the
        // currently-installed unit ("35" / "hdv" / …).
        std::string kind;
        std::string kindLabel;
        std::string path;
        std::string lastError;
        std::string integrityWarning;   // a damaged WOZ/MOOF, held read-only
        std::string persistenceState, persistenceError;
        uint32_t    blockCount       = 0;
        bool        loaded           = false;
        bool        writeProtected   = false;   // what the guest sees (medium + process default)
        bool        fileWriteProtected = false; // the medium's own: 2IMG lock / WOZ / the notch
        bool        writeBackEnabled = true;
        bool        hostFolder = false;   ///< writeBackEnabled is then its sync
    };

    /// Mirrors SmartPortCard::kMaxUnits (static_assert in StorageCoordinator).
    static constexpr size_t kMaxUnits = 14;

    struct CardSnapshot {
        int  slot     = 0;
        bool plugged  = false;
        /// How many units the card answers for (2/4/6/8); only those rows
        /// are drawn. `units` always holds kMaxUnits entries.
        int  unitCount = 8;
        /// The 1991 Apple II 3.5 Disk Controller Card mode: two units only.
        bool superDrive = false;
        /// A //c with the 16 KB ROM 255 (no SmartPort firmware): the card's
        /// units are reached only through POM2's own boot page.
        bool iicRom255 = false;
        /// Every bay, past `unitCount` too: a medium there is unreachable.
        std::array<UnitSnapshot, kMaxUnits> units{};
    };

    // ── Output: actions the user requested this frame ──────────────────
    struct UnitAction {
        // Replace the unit's type. Non-empty string = kindKey of the
        // new unit (creates it via makeSmartPortUnit). Empty string +
        // `clearType=true` = remove the unit (set to empty slot).
        // `clearType=false` AND empty `setType` = no type change.
        std::string setType;
        bool        clearType        = false;
        std::string mountPath;       // non-empty = mount this image
        bool        eject            = false;
        bool        writeBackChanged = false;
        bool        writeBackOn      = false;
    };

    struct Result {
        std::array<UnitAction, kMaxUnits> units{};
        /// 0 = unchanged; else the new unit count the user picked (2/4/6/8).
        int setUnitCount = 0;
    };

    /// Render the panel. `open` is the host's bool toggle.
    /// Returns the actions the user requested this frame.
    Result render(const char* title, bool& open, const CardSnapshot& snap);

private:
    // Per-unit mount-dialog state. ImGui input box buffers can't live
    // on the stack across frames, so we keep them here.
    std::array<char, 256> pathBufs_[kMaxUnits] = {};
};

} // namespace pom2

#endif // POM2_SMARTPORT_IMGUI_H
