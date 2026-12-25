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

#include "HardwareMenu.h"

#include "EmulationController.h"
#include "IconsFontAwesome6.h"
#include "Memory.h"
#include "Pom2Theme.h"
#include "ProfileSwitch.h"
#include "Settings.h"
#include "SystemProfile.h"
#include "imgui.h"

#include <algorithm>
#include <cstdio>

namespace pom2 {

void HardwareMenu::cpu(SystemProfile profile) const
{
    constexpr auto title = ICON_FA_MICROCHIP "  CPU";
    openMenuIfAsked(title);
    if (!ImGui::BeginMenu(title)) return;

    const auto defaultCpu = profileConfig(profile).defaultCpu;
    const bool cmosOnly = defaultCpu == M6502::CpuMode::CMOS;
    const auto choice = settings.getString("cpu_mode_override", "auto");
    const auto option = [&](const char* label, const char* key, bool enabled = true) {
        if (!ImGui::MenuItem(label, nullptr, enabled && choice == key, enabled)) return;
        settings.setString("cpu_mode_override", key);
        if (!readOnly) settings.save();
        if (applyCpuModeSetting(controller, settings, defaultCpu) && rebuildSlots)
            rebuildSlots();   // the CFFA's firmware build follows the CPU (ProfileSwitch.h)
    };

    option(cmosOnly ? "Auto (profile default: 65C02)" : "Auto (profile default: NMOS 6502)", "auto");
    option(ICON_FA_MICROCHIP "  NMOS 6502", "nmos", !cmosOnly);
    option(ICON_FA_MICROCHIP "  65C02 (CMOS)", "65c02");
    ImGui::Separator();
    if (cmosOnly && choice == "nmos")
        ImGui::TextDisabled("Using 65C02. NMOS is saved for compatible profiles.");
    ImGui::TextDisabled("NMOS = original 1975. Disables");
    ImGui::TextDisabled("STZ/BRA/PHX and the other");
    ImGui::TextDisabled("65C02 instructions.");
    ImGui::TextDisabled("Override persists across profile");
    ImGui::TextDisabled("switches (NMOS ignored on 65C02-");
    ImGui::TextDisabled("only models: //c, //c+, enh. //e).");
    ImGui::EndMenu();
}

void HardwareMenu::wiring(SystemProfile profile) const
{
    const auto& cfg = profileConfig(profile);
    const auto applyWiring = [&](auto set, auto value) {
        if (!readOnly) settings.save();
        auto st = controller.lockState();
        controller.noteWiringChangedLocked();
        (st.memory().*set)(value);
    };
    if (cfg.iieMode && !cfg.noPhysicalSlots) {
        // The //e Shift-key mod (INPUT-001): Shift wired to PB2.
        bool shiftMod = settings.getBool("keyboard_shift_key_mod", false);
        if (ImGui::MenuItem(ICON_FA_KEYBOARD "  Shift key mod (Shift on $C063)", nullptr, &shiftMod)) {
            settings.setBool("keyboard_shift_key_mod", shiftMod);
            applyWiring(&Memory::setShiftKeyMod, shiftMod);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "The //e modification that wires the Shift key to the third\n"
                "game-port button: $C063 reads Shift instead (bit 7 = 1 with\n"
                "Shift UP). Some word processors use it to tell upper from\n"
                "lower case. The game port's own button 2 is cut off.");
    }
    {
        bool plugged = controller.lockState().memory().gamePortConnected();
        if (ImGui::MenuItem(ICON_FA_GAMEPAD "  Joystick plugged into the game port", nullptr, &plugged)) {
            settings.setBool("game_port_connected", plugged);
            applyWiring(&Memory::setGamePortConnected, plugged);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "Off = nothing on the game port, as the real machine reads it:\n"
                "every paddle at 255, and on a ][ / ][+ buttons 0 and 1 read\n"
                "PRESSED (their pull-downs are in the joystick; the //e has its\n"
                "own). On by default: most games would see fire held down.");
    }
    if (!cfg.noPhysicalSlots) {
        bool third = settings.getBool("game_port_third_button", false);
        if (ImGui::MenuItem(ICON_FA_GAMEPAD "  Controller has a third button ($C063)", nullptr, &third)) {
            settings.setBool("game_port_third_button", third);
            applyWiring(&Memory::setGamePortThirdButton, third);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "A third button wired as Apple's manual says: $C063 reads 0 at\n"
                "rest and 1 pressed. Off = the usual two-button controller:\n"
                "that input floats and reads 1. A Shift key mod on $C063 wins.");
    }
    if (!cfg.iieMode) {
        // The ][ / ][+ Shift-key mods: [D] MAME apple2.cpp:711-713 @ 5bdf5863, three wirings.
        static const char* const kWirings[] = {
            "Not fitted", "SW2 = Shift ($C063)",
            "PADDL2 = Shift, PADDL3 = Ctrl ($C066/$C067)",
            "SW0 = Shift, SW1 = Ctrl ($C061/$C062)" };
        const int cur = std::clamp(settings.getInt("keyboard_shift_key_mod_ii", 0), 0, 3);
        openMenuIfAsked(ICON_FA_KEYBOARD "  Shift key mod");
        if (ImGui::BeginMenu(ICON_FA_KEYBOARD "  Shift key mod")) {
            for (int i = 0; i < 4; ++i)
                if (ImGui::MenuItem(kWirings[i], nullptr, cur == i) && i != cur) {
                    settings.setInt("keyboard_shift_key_mod_ii", i);
                    applyWiring(&Memory::setIiShiftWiring, PaddleInputs::IiShiftWiring(i));
                }
            ImGui::EndMenu();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "A ][+ keyboard sends upper case only, so owners wired Shift\n"
                "(and for some word processors Ctrl) to a game-port input.\n"
                "Each reads bit 7 = 1 with the key UP. SW2 is the common one;\n"
                "Zardax wants PADDL2/3; Format-II and Sandy's want SW0/SW1.");
    }
    if (cfg.noPhysicalSlots &&
        profile != SystemProfile::AppleIIcPlus) {
        // The //c keyboard's 80/40 key, read at $C060 (Memory.h). A
        // latching key on the real machine, so it is a setting, not state.
        // Not on a //c Plus: that machine has no such switch ([B] IIc
        // Technical Reference, 2nd ed.; see Memory.cpp), so the item is not offered.
        bool forty = settings.getBool("iic_40col_switch", false);
        if (ImGui::MenuItem(ICON_FA_TOGGLE_ON "  40/80 switch in the 40-column position", nullptr, &forty)) {
            settings.setBool("iic_40col_switch", forty);
            applyWiring(&Memory::setIic40ColumnSwitch, forty);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "The //c's 40/80 key, above the keyboard. Programs that\n"
                "read it ($C060) choose 40 or 80 columns from it.");
    }
}

void HardwareMenu::accelerators(SystemProfile profile) const
{
    constexpr auto title = ICON_FA_BOLT "  Accelerators";
    openMenuIfAsked(title);
    if (!ImGui::BeginMenu(title)) return;

    // The controller enforces the single CPU socket. Persist both switches
    // from its result so the menu and the next launch agree.
    const auto saveSocket = [&] {
        settings.setBool("zip_chip", controller.zipChipInstalled());
        settings.setBool("fast_chip", controller.fastChipInstalled());
        if (!readOnly) settings.save();
    };
    // Zip Chip — an accelerator in the 6502 SOCKET, not a slot card,
    // so it is a machine option rather than a Slot Config row.
    bool zip = controller.zipChipInstalled();
    if (ImGui::MenuItem(ICON_FA_BOLT "  Zip Chip (4 MHz, CPU socket)", nullptr, &zip)) {
        controller.setZipChipInstalled(zip);
        saveSocket();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(
            "Zip Technologies' 4 MHz accelerator, seated in the CPU socket:\n"
            "Apple ][, ][+, //e and //c (the //c Plus has its own).\n"
            "It is a 65C02, so 65C02 programs run on a ][+ while it is in.\n"
            "Software controls it at $C05A-$C05F (unlock, speed, slow-down\n"
            "mask); it runs at the Apple's own speed around slow-slot\n"
            "accesses (and the speaker, if the program asks).");
    bool bootFast;
    {
        auto st = controller.lockState();
        bootFast = controller.zipChip().bootFast();
    }
    if (ImGui::MenuItem(ICON_FA_BOLT "  Zip Chip: start at 4 MHz", nullptr, &bootFast)) {
        {
            auto st = controller.lockState();
            controller.zipChip().setBootFast(bootFast);
        }
        settings.setBool("zip_chip_boot_fast", bootFast);
        if (!readOnly) settings.save();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Select the Zip Chip speed after the next reset.");

    // FASTChip //e — the same socket, so one or the other. A //e part
    // (FastChip.h): on a ][, a ][+ and every //c the item is greyed and the
    // `fast_chip` key is kept, so the chip follows the user back to a //e.
    const bool fits = fastChipFits(profile);
    bool fast = controller.fastChipInstalled();
    if (ImGui::MenuItem(ICON_FA_GAUGE_HIGH "  FASTChip //e (to 16.6 MHz, CPU socket)", nullptr, &fast,
                        fits)) {
        controller.setFastChipInstalled(fast);
        saveSocket();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip(fits
            ? "a2heaven's FASTChip //e: a 65C02 from 0.2 to 16.6 MHz in the CPU\n"
              "socket. Software drives it at $C06A-$C06F (unlock, speed, slot\n"
              "speeds); it drops to 1 MHz around slots set to normal, the\n"
              "speaker and the paddles. Takes the Zip Chip's place."
            : "//e only: a2heaven supports the FASTChip //e on a //e.\n"
              "Switch to a //e profile to use it.");
    int speed;
    {
        auto st = controller.lockState();
        speed = controller.fastChip().powerOnSpeed();
    }
    char label[32];
    std::snprintf(label, sizeof label, speed ? "%.2f MHz" : "off",
                  FastChip::speedMHz(static_cast<uint8_t>(speed)));
    ImGui::SetNextItemWidth(140.0f);
    if (ImGui::SliderInt("FASTChip start speed", &speed, 0, FastChip::kSpeedMax, label)) {
        {
            auto st = controller.lockState();
            controller.fastChip().setPowerOnSpeed(static_cast<uint8_t>(speed));
        }
        settings.setInt("fast_chip_speed", speed);
        if (!readOnly) settings.save();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The speed saved in the chip's configuration: what it starts at\n"
                          "after the next reset (the manual's SET Speed).");
    ImGui::EndMenu();
}

} // namespace pom2
