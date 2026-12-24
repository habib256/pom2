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

#include "Disk35Controller_ImGui.h"

#include "StatusLed.h"
#include "imgui.h"

#include <cstdio>

namespace pom2 {

namespace {

// Motor LED — solid red dot when the drive is spinning. Same widget as
// `DiskController_ImGui` (Disk II), kept private to this TU so the two
// panels don't drift visually.
void drawMotorLed(bool motorOn)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float  radius = 6.0f;
    const ImU32  color  = motorOn
        ? IM_COL32(220, 60, 60, 255)
        : IM_COL32(60, 60, 60, 255);
    dl->AddCircleFilled(ImVec2(p.x + radius + 4, p.y + radius + 2), radius, color);
    dl->AddCircle      (ImVec2(p.x + radius + 4, p.y + radius + 2), radius,
                        IM_COL32(0, 0, 0, 255), 0, 1.5f);
    ImGui::Dummy(ImVec2(radius * 2 + 12, radius * 2 + 4));
}

// One drive block — motor LED + status text + Mount / Eject / write-back
// row. Returns nothing; user actions are written straight to `r`.
void renderDriveBlock(int                                       driveIdx,
                      const char*                               driveName,
                      const Disk35Controller_ImGui::DriveSnapshot& drv,
                      Disk35Controller_ImGui::FrameResult&      r)
{
    ImGui::PushID(driveIdx);

    pom2::statusLed(drv.diskLoaded, drv.writeProtected,
                    /*error=*/(!drv.diskLoaded && !drv.lastError.empty()),
                    drv.diskLoaded ? drv.diskPath.c_str() : nullptr);
    ImGui::TextColored(ImVec4(0.4f, 0.85f, 0.4f, 1.0f), "%s", driveName);
    ImGui::SameLine();
    drawMotorLed(drv.motorOn);
    ImGui::SameLine();
    ImGui::TextDisabled(drv.motorOn ? "MOTOR" : "idle");

    if (drv.diskLoaded) {
        ImGui::Text("Track: %2d   Head %d   %s",
                    drv.track, drv.side1 ? 1 : 0,
                    drv.writeProtected ? "(write-protected)" : "");
        ImGui::TextWrapped("Image: %s", drv.diskPath.c_str());
        if (drv.persistenceState == "session")
            ImGui::TextWrapped("Session disk: changes stay in RAM. Save a session to retain them.");
        // Explain which guest write path can update a captured track.
        if (drv.isBitstream) {
            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(240, 155, 100, 255));
            ImGui::TextWrapped(
                "WOZ/MOOF captures support physical GCR writes through the IWM. "
                "SuperDrive block writes update existing valid MFM sectors. "
                "GCR SmartPort block mounts require conversion to .po. "
                "Conversion does not preserve "
                "protected track patterns.");
            ImGui::PopStyleColor();
        }
    } else {
        ImGui::TextDisabled("No disk inserted.");
        if (!drv.lastError.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(220, 70, 70, 255));
            ImGui::TextWrapped("Last error: %s", drv.lastError.c_str());
            ImGui::PopStyleColor();
        }
    }

    // ── Buttons row ─────────────────────────────────────────────────────
    if (ImGui::Button("Mount .po / .2mg / .woz / .moof...")) {
        r.openMountDialog         = true;
        r.openMountDialogForDrive = driveIdx;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!drv.diskLoaded || drv.persistenceState == "session");
    if (ImGui::Button("Eject")) {
        r.requestEject[driveIdx] = true;
    }
    ImGui::EndDisabled();

    if (drv.diskLoaded && drv.isBitstream) {
        ImGui::SameLine();
        ImGui::BeginDisabled(drv.convertTargetPath.empty());
        if (ImGui::Button("Convert to writable .po..."))
            r.requestConvertDrive = driveIdx;
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "Writes the decoded block payload beside the image as\n"
                "%s\nand mounts it here with write-back on. Protected\n"
                "track patterns are not retained in .po. The original is\n"
                "not modified; existing files are never overwritten.",
                drv.convertTargetPath.empty()
                    ? "(no free filename)"
                    : drv.convertTargetPath.c_str());
    }

    // ── Write-protect checkbox — the notch on the disk (MediaNotch.h) ──
    // A 3.5" has a sliding tab; the tick is the mounted file's own
    // protection and flipping it changes the file's read-only bit, so the
    // disk stays protected in any drive. Host: setMediaNotch(path, protect).
    bool protect = drv.fileWriteProtected;
    ImGui::BeginDisabled(!drv.diskLoaded || drv.persistenceState == "session");
    if (ImGui::Checkbox("Write-protected (the tab on this disk)", &protect)) {
        r.requestWriteBackToggle[driveIdx] = true;
        r.newWriteBack[driveIdx]           = !protect;
    }
    ImGui::EndDisabled();
    if (drv.diskLoaded && !drv.isBitstream) {
        ImGui::SameLine();
        if (drv.writeProtected)
            ImGui::TextColored(ImVec4(0.95f, 0.6f, 0.4f, 1.0f), "WRITE-PROTECTED");
        else
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.45f, 1.0f), "WRITABLE");
    }
    if (!drv.integrityWarning.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "Read-only: this image is damaged");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s\n\nIts readable tracks can still be used. Nothing is written to it: "
                              "a save would hide the damage.", drv.integrityWarning.c_str());
    }
    // The file follows the guest's writes about a second after they stop
    // (MediaAutosave.h); "unsaved" is left for a disk that will not be saved.
    if (!drv.persistenceError.empty()) {
        ImGui::SameLine();
        // "diverted": the writes are safe, in a copy beside an image another
        // program changed (MediaAutosave.h) — not a failure, not "saved" either.
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f),
                           drv.persistenceState == "diverted" ? "(saved to a copy)"
                                                             : "(save failed)");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", drv.persistenceError.c_str());
    } else if (drv.hasUnsavedChanges) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f),
                           drv.persistenceState == "session" ? "(save in session)" :
                           drv.persistenceState == "disabled" ? "(unsaved)"
                                                              : "(saving to file)");
    }

    ImGui::PopID();
}

} // anon namespace

Disk35Controller_ImGui::FrameResult Disk35Controller_ImGui::render(
    const char*          title,
    bool&                open,
    const PanelSnapshot& snap)
{
    FrameResult r;
    if (!open) return r;

    if (!ImGui::Begin(title, &open)) {
        ImGui::End();
        return r;
    }

    if (!snap.supportedByProfile) {
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f),
                           "Sony 3.5\" drives are only active on the");
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f),
                           "Apple //c+ profile (Machine → Profile).");
        ImGui::Separator();
    }

    static const char* kDriveNames[3] = {
        "Apple 3.5 / Sony — internal (IWM)",
        "Apple 3.5 / Sony — external 1 (IWM)",
        "Apple 3.5 / Sony — external 2 (IWM)",
    };

    for (int d = 0; d < 3; ++d) {
        renderDriveBlock(d, kDriveNames[d], snap.drives[d], r);
        if (d > 0) {
            ImGui::PushID(d);
            bool connected = snap.drives[d].connected;
            if (ImGui::Checkbox("Sony mechanism connected", &connected)) {
                r.requestConnectionDrive = d;
                r.newConnected = connected;
            }
            ImGui::PopID();
        }
        ImGui::Separator();
    }

    // ─── Library ────────────────────────────────────────────────────────
    // Same UX as the Disk II library: left-click = mount + cold-boot into
    // drive 1, right-click opens a context menu offering "Mount only" on
    // either drive. Currently-inserted images are prefixed with `* ` so a
    // re-click is recognisable.
    ImGui::TextUnformatted("Library:");
    ImGui::SameLine();
    ImGui::TextDisabled("(left-click: mount drive 1 + boot — "
                        "right-click: more options)");

    if (snap.library.empty()) {
        ImGui::TextDisabled("  (drop .po / .2mg / .woz / .moof files into disks_3.5/ to populate)");
    } else {
        // Match the Disk II library height — same panel layout, same
        // breathing room for one-click access without scrolling unless
        // the collection is unusually large.
        ImGui::BeginChild("##disk35_lib", ImVec2(0, 540), true,
                          ImGuiWindowFlags_HorizontalScrollbar);
        for (const auto& entry : snap.library) {
            const bool currentDrv0 = (entry.fullPath == snap.drives[0].diskPath);
            const bool currentDrv1 = (entry.fullPath == snap.drives[1].diskPath);
            const bool current = currentDrv0 || currentDrv1 ||
                entry.fullPath == snap.drives[2].diskPath;
            // Visual marker for currently-inserted images. We don't try
            // to distinguish drive 1 vs drive 2 in the prefix — the
            // context menu makes that explicit if the user needs to act
            // on a specific drive.
            const std::string label = (current ? "* " : "  ") + entry.displayName;

            ImGui::PushID(entry.fullPath.c_str());
            if (ImGui::Selectable(label.c_str(), current)) {
                // Left-click default: mount into drive 1 + cold-boot.
                r.requestInsertAndBoot = entry.fullPath;
                r.insertAndBootDrive   = 0;
            }
            if (ImGui::BeginPopupContextItem("ctx")) {
                if (ImGui::MenuItem("Mount on drive 1 + boot")) {
                    r.requestInsertAndBoot = entry.fullPath;
                    r.insertAndBootDrive   = 0;
                }
                if (ImGui::MenuItem("Mount on drive 1 (no boot)")) {
                    r.requestMountPath  = entry.fullPath;
                    r.requestMountDrive = 0;
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Mount on drive 2 + boot")) {
                    r.requestInsertAndBoot = entry.fullPath;
                    r.insertAndBootDrive   = 1;
                }
                if (ImGui::MenuItem("Mount on drive 3 (second external Sony, no boot)")) {
                    r.requestMountPath = entry.fullPath;
                    r.requestMountDrive = 2;
                }
                if (ImGui::MenuItem("Mount on drive 2 (no boot)")) {
                    r.requestMountPath  = entry.fullPath;
                    r.requestMountDrive = 1;
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
    }

    ImGui::End();
    return r;
}

} // namespace pom2
