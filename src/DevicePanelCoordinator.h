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

// DevicePanelCoordinator — the frontend's immutable view of slot devices.
//
// MainWindow used to cache non-owning card pointers and let menu/panel code
// dereference them directly.  That made profile/slot rebuilds a lifetime trap
// and spread stateMutex ownership across unrelated ImGui functions.  This
// coordinator resolves cards from SlotBus while holding lockState(), copies
// the state needed by one frame, and applies cheap mutations in a short
// critical section. Start/stop of the SSC telnet worker joins a thread
// and binds a socket, so those run after the lock is released — the same
// shape NetworkCoordinator uses for FujiNet. ImGui panels therefore know
// only Snapshot/FrameResult.

#ifndef POM2_DEVICE_PANEL_COORDINATOR_H
#define POM2_DEVICE_PANEL_COORDINATOR_H

#include "LeChatMauve_ImGui.h"
#include "SystemProfile.h"
#include "SuperSerialCard.h"
#include "adtpro/AdtEngine.h"
#include "Uthernet_ImGui.h"

#include <cstdint>
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class EmulationController;

namespace pom2 {

class Settings;

class DevicePanelCoordinator
{
public:
    struct InventorySnapshot {
        int chatMauveSlot = -1;
        int smartPortSlot = -1;
        int fujiNetSlot = -1;
        int uthernetSlot = -1;
        int uthernetIISlot = -1;
        int printerSlot = -1;
        int grapplerSlot = -1;
        int clockSlot = -1;
        bool clockRomFromDump = false;
        std::vector<int> serialSlots;

        bool chatMauvePlugged() const noexcept { return chatMauveSlot >= 0; }
        bool fujiNetPlugged() const noexcept { return fujiNetSlot >= 0; }
        bool grapplerPlugged() const noexcept { return grapplerSlot >= 0; }
        bool clockPlugged() const noexcept { return clockSlot >= 0; }
        bool ethernetPlugged() const noexcept
        {
            return uthernetSlot >= 0 || uthernetIISlot >= 0;
        }
    };

    struct SerialSnapshot {
        int slot = -1;
        int port = 0;
        bool listening = false;
        bool listenWanted = false;   ///< SuperSerialCard::listenWanted, what settings keep
        bool connected = false;
        bool rawMode = false;
        bool hayes = false;
        std::string hayesHost;
        /// POM2's ADTPro server is this card's transport (adtpro/
        /// AdtMachineTransport.h): VSDrive, the client's transfers, Speediboot.
        bool vsDriveActive = false;
        std::array<std::string, 2> vsDrivePaths{};
        std::array<bool, 2> vsDriveReadOnly{};
        std::string adtFolder;
        bool printerTap = false;
        /// SW1:5-6 as `SuperSerialCard::Mode`; meaningless on a built-in port.
        std::uint8_t mode = 0;
        std::uint8_t dsw1 = 0xFF;
        std::uint8_t dsw2 = 0xFF;
        /// `SuperSerialCard::Cable`.
        std::uint8_t cable = 0;
        bool builtInPort = false;
        bool firmwareLoaded = false;
        SuperSerialCard::SerialDiagnostics diagnostics;
    };

    struct SerialCommand {
        int slot = -1;
        std::uint16_t port = 0;
        bool hayes = false;
        std::string hayesHost = "127.0.0.1";
        bool requestStart = false;
        bool requestStop = false;
        /// Start / stop POM2's ADTPro server on this card (the ADTPro Server
        /// window): its VSDrive volumes, the folder its client sees, and the
        /// Speediboot files (null: no Speediboot).
        bool requestStartVsDrive = false;
        bool requestStopVsDrive = false;
        std::array<std::string, 2> vsDrivePaths{};
        std::array<bool, 2> vsDriveReadOnly{};
        std::string adtFolder;
        std::shared_ptr<const pom2::AdtBootstrapFiles> adtBootstrap;
        bool requestRawMode = false;
        bool rawMode = false;
        bool requestPrinterTap = false;
        bool printerTap = false;
        /// Setting the mode switches also sets the printer tap to match:
        /// on in printer mode, off otherwise. The tap stays a separate tick.
        bool requestMode = false;
        std::uint8_t mode = 0;
        bool requestCable = false;
        std::uint8_t cable = 0;

        bool empty() const noexcept
        {
            return !requestStart && !requestStop && !requestStartVsDrive &&
                   !requestStopVsDrive && !requestRawMode &&
                   !requestPrinterTap && !requestMode && !requestCable;
        }
    };

    struct SerialCommandResult {
        bool cardFound = false;
        bool startAttempted = false;
        bool startSucceeded = false;
        std::string error;
    };

    DevicePanelCoordinator(EmulationController& controller, Settings& settings);

    /// Copy only topology information. Safe while the CPU worker runs and
    /// stable after the returned value leaves the critical section.
    InventorySnapshot captureInventory() const;

    Uthernet_ImGui::Snapshot captureEthernet() const;
    void applyEthernet(const Uthernet_ImGui::FrameResult& command);

    LeChatMauve_ImGui::Snapshot captureChatMauve() const;
    void applyChatMauve(const LeChatMauve_ImGui::FrameResult& command);

    std::vector<SerialSnapshot> captureSerialCards() const;
    SerialCommandResult applySerial(const SerialCommand& command);
    void persistSerial();

    /// CLI/configuration seam. Returns false when no matching card is live.
    bool setChatMauveInvertBit7(bool enabled);

    /// Who the LIVE machine is. `applyChatMauve` has to know, because on a
    /// //c-class machine the Chat Mauve model is hardware (the rear DB-15 is
    /// the Adaptateur IIc; `plugChatMauve` forces it) and `chatmauve_variant`
    /// must not be written there — a later //e session would inherit the //c
    /// experiment (hunt #21).
    ///
    /// It used to re-parse the PERSISTED `system_profile` key, which is a
    /// different question: the restore paths (`restoringSavedProfile_`, and
    /// the first launch of a package that carries only the //c firmware)
    /// deliberately never write it, and `profileFromKey("")` answers
    /// `AppleIIPlus` — so on exactly those launches the //c guard inverted and
    /// the key was written after all. MainWindow installs the provider; with
    /// none installed the old key-reading behaviour stands, which is only
    /// reachable before MainWindow wires it.
    using ProfileProvider = std::function<SystemProfile()>;
    void setProfileProvider(ProfileProvider p) { liveProfile_ = std::move(p); }

private:
    /// The live profile, or the persisted key when no provider is installed.
    SystemProfile activeProfile() const;

    EmulationController& controller_;
    Settings& settings_;
    ProfileProvider liveProfile_;
};

} // namespace pom2

#endif // POM2_DEVICE_PANEL_COORDINATOR_H
