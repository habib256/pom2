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

#include "MainWindow.h"
#include "DiskIICard.h"
#include "MediaBoot.h"
#include "StorageCoordinator.h"
#include "SystemProfile.h"
#include "mediapanel/MediaPanel_ImGui.h"
#include "imgui.h"

// ─── Internal Disks & Media ─────────────────────────────────────────────
// Split out of Slot Configuration on 2026-07-28. Everything here is
// IMMEDIATE — Mount / Insert / Eject act on the running machine — which is
// the opposite of the staged model next door, and the reason the two no
// longer share a window.
void MainWindow::renderMediaPanel()
{
    if (!show(pom2::PanelId::Media)) return;

    ImGui::SetNextWindowSize(ImVec2(520, 480), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Internal Disks & Media", &show(pom2::PanelId::Media))) {
        ImGui::End();
        return;
    }

    const auto& profileCfg = pom2::profileConfig(activeProfile);

    ImGui::TextWrapped("%s  /  Drives in boot order", std::string(profileCfg.displayName).c_str());
    ImGui::TextDisabled("Expand a drive to change its media.");
    ImGui::BeginChild("##slotmedia", ImVec2(0, 0));
    namespace panel = pom2::mediapanel;
    using panel::Action;
    mediaPaths_.syncTopology(mediaPanelSeedGen_);
    const auto cards = panel::capture(*controller, *slotConfigCoordinator_, activeProfile);
    if (cards.empty()) ImGui::TextDisabled("No storage cards plugged.");
    for (const auto& card : cards) {
        const auto cmd = panel::drawCard(card, mediaPaths_, mediaPanelSeedGen_);
        if (cmd.action == Action::None) continue;

        // Only values cross the draw call. Storage resolves the live slot
        // again and handles write-back and the per-drive settings keys.
        const int s = card.slot;
        const int b = cmd.bay;
        const bool disk = card.kind == panel::Kind::DiskII;
        const auto slotLabel = "Slot " + std::to_string(s);
        const auto driveLabel = disk ? slotLabel + " drive " + std::to_string(b + 1) : slotLabel;
        const auto status = [&](const std::string& message, double seconds = 4.0) {
            tapeStatusMessage = message;
            tapeStatusUntil = lastFrameTime + seconds;
        };
        switch (cmd.action) {
        case Action::None: break;
        case Action::Count: {
            const auto r = storageCoordinator_->setMediaBayCount(*controller, *settings, s, cmd.count);
            if (r.ok) mediaPaths_.bays[s].fill({});
            status(slotLabel + (r.ok ? ": " + std::to_string(cmd.count) +
                " units — seen at the next boot (ProDOS 8 2.4+ remaps units 2+ onto other slots)"
                : ": " + r.error), r.ok ? 4.0 : 6.0);
            break;
        }
        case Action::Type: {
            const auto r = storageCoordinator_->setMediaBayType(*controller, *settings, s, b, cmd.text);
            if (r.ok) mediaPaths_.bays[s][b] = {};
            if (!r.ok || !r.notice.empty())
                status(slotLabel + ": " + (r.ok ? r.notice : r.error), 10.0);
            break;
        }
        case Action::Mount: {
            if (disk) {
                const auto r = storageCoordinator_->mountDiskII(*controller, *settings, s, b, cmd.text,
                                                                 /*seekTrackZero=*/true);
                status(r.ok ? driveLabel + ": inserted" : slotLabel + ": insert failed: " + r.error);
            } else {
                const auto r = storageCoordinator_->mountMediaBay(*controller, *settings, s, b, cmd.text);
                if (r.ok && card.kind == panel::Kind::Hdv) {
                    hdvPath = cmd.text;
                    hdvStatus = "loaded: " + cmd.text;
                }
                status(slotLabel + (r.ok ? ": mounted " + cmd.text : ": mount failed: " + r.error));
            }
            break;
        }
        case Action::Eject: {
            const auto r = disk ? storageCoordinator_->ejectDiskII(*controller, *settings, s, b)
                                : storageCoordinator_->ejectMediaBay(*controller, *settings, s, b);
            if (r.ok) (disk ? mediaPaths_.drives[s][b] : mediaPaths_.bays[s][b]) = {};
            status(driveLabel + (r.ok ? ": ejected" : ": eject failed: " + r.error));
            break;
        }
        case Action::Inspect:
            diskInspector_.inspect(s * DiskIICard::kDriveCount + b);
            show(pom2::PanelId::DiskInspector) = true;
            break;
        case Action::FolderSync:
            setHostFolderSync(s, b, cmd.checked);
            break;
        case Action::Protect: {
            const auto r = storageCoordinator_->setDriveMediaNotch(*controller, cmd.text, cmd.checked);
            status(slotLabel + (r.ok ? (cmd.checked ? ": WRITE-PROTECTED" : ": WRITABLE") : ": " + r.error));
            break;
        }
        case Action::Boot: {
            std::string error;
            const bool booted = pom2::bootMountedMedia(*controller, s, b, error);
            status(booted ? "Booting slot " + std::to_string(s) : "Boot failed: " + error, 3.0);
            break;
        }
        }
    }
    ImGui::EndChild();
    ImGui::End();
}
