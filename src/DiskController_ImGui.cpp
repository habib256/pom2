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

#include "DiskController_ImGui.h"

#include "StatusLed.h"
#include "imgui.h"

#include <cstdio>
#include <algorithm>

namespace pom2 {

DiskController_ImGui::FrameResult DiskController_ImGui::render(
    const char*          title,
    bool&                open,
    const DriveSnapshot& snap)
{
    FrameResult r;
    if (!open) return r;

    // Window pos/size are the caller's (MainWindow's startup layout).
    if (!ImGui::Begin(title, &open)) {
        ImGui::End();
        return r;
    }

    // ─── Header status LED ───────────────────────────────────────────────
    // grey empty / green disk inserted / red last-insert error.
    {
        const bool err = !snap.diskLoaded && !snap.lastError.empty();
        // Same read-only sense the guest sees: the medium's own WP flag OR
        // host write-back being off — as the "Read-only" text below says.
        const bool wp = snap.fileWriteProtected || !snap.writeBackEnabled;
        pom2::statusLed(snap.diskLoaded, wp, err,
                        snap.diskLoaded ? snap.diskPath.c_str()
                        : err           ? snap.lastError.c_str()
                                        : "No disk inserted");
        ImGui::TextUnformatted(snap.diskLoaded ? "Disk inserted"
                               : err           ? "Insert failed"
                                               : "Empty");
    }

    // ─── PROM state ──────────────────────────────────────────────────────
    if (snap.bootRomLoaded) {
        ImGui::TextColored(ImVec4(0.4f, 0.85f, 0.4f, 1.0f),
                           "Boot PROM loaded ($C600-$C6FF)");
    } else {
        ImGui::TextColored(ImVec4(0.85f, 0.4f, 0.4f, 1.0f),
                           "No boot PROM (place disk2.rom in roms/)");
    }
    ImGui::Separator();

    // ─── Drive 1 ─────────────────────────────────────────────────────────
    ImGui::Text("Drive 1");
    ImGui::SameLine();
    // Motor LED — solid red when spinning.
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float  radius = 6.0f;
        const ImU32  color  = snap.motorOn
            ? IM_COL32(220, 60, 60, 255)
            : IM_COL32(60, 60, 60, 255);
        dl->AddCircleFilled(ImVec2(p.x + radius + 4, p.y + radius + 2), radius, color);
        dl->AddCircle      (ImVec2(p.x + radius + 4, p.y + radius + 2), radius,
                            IM_COL32(0, 0, 0, 255), 0, 1.5f);
        ImGui::Dummy(ImVec2(radius * 2 + 12, radius * 2 + 4));
    }
    ImGui::SameLine();
    ImGui::TextDisabled(snap.motorOn ? "MOTOR" : "idle");

    if (snap.diskLoaded) {
        ImGui::Text("Track: %2d.%d (half-track %d)",
                    snap.track, (snap.halfTrack & 1) ? 5 : 0,
                    snap.halfTrack);
        ImGui::Text("Buffer pos: %d / 6656", snap.trackPos);
        ImGui::TextWrapped("Image: %s", snap.diskPath.c_str());
        // STORAGE-006: the DOS/ProDOS sniff (extension, ProDOS volume
        // directory, DOS 3.3 VTOC + catalog chain) covers nearly every
        // image; this is the override for the one it gets wrong. A re-read,
        // not persisted — the next mount sniffs again.
        if (snap.sectorOrderChoosable) {
            if (ImGui::Button("Reload from file")) r.requestReload = true;
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Read the updated image in place once the motor and guest writes are idle.");
            ImGui::TextUnformatted("Sector order:");
            ImGui::SameLine();
            ImGui::BeginDisabled(snap.persistenceState == "session");
            if (ImGui::RadioButton("DOS 3.3", !snap.prodosOrder) && snap.prodosOrder)
                r.requestSectorOrder = 0;
            ImGui::SameLine();
            if (ImGui::RadioButton("ProDOS", snap.prodosOrder) && !snap.prodosOrder)
                r.requestSectorOrder = 1;
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("How the 16 sectors of each track map to the file.\n"
                                  "Detected on insert; change it for an image the\n"
                                  "detection got wrong (the disk is saved first, then\n"
                                  "read again in the other order).");
        }
        if (snap.persistenceState == "session")
            ImGui::TextWrapped("Session disk: changes stay in RAM. Save a session to retain them.");
        if (!snap.machineWarning.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.75f, 0.35f, 1.0f));
            ImGui::TextWrapped("%s", snap.machineWarning.c_str());
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("The image says which machines its software is known\n"
                                  "to run on. It is a hint from whoever imaged the disk:\n"
                                  "nothing is refused, and the disk may work here anyway.\n"
                                  "If it does not, this is the first thing to try.");
        }
        // Say WHY the guest sees a read-only disk: a program that only reports
        // "disk is write-protected" (Print Shop saving its Setup) otherwise
        // looks like an emulator bug, not a host checkbox.
        if (!snap.integrityWarning.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f),
                               "Read-only: this image is damaged");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s\n\nIt was mounted so its readable tracks "
                                  "can still be used, and nothing is written "
                                  "to it: a save would hide the damage.",
                                  snap.integrityWarning.c_str());
        } else if (snap.fileWriteProtected) {
            ImGui::TextColored(ImVec4(0.95f, 0.6f, 0.4f, 1.0f),
                               "Read-only: the image itself is "
                               "write-protected (WOZ/2IMG flag)");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Physical write-protect of the medium — "
                                  "honoured whatever the write-back setting "
                                  "is, exactly like the notch on a real "
                                  "sleeve.");
        } else if (!snap.writeBackEnabled) {
            ImGui::TextColored(ImVec4(0.95f, 0.6f, 0.4f, 1.0f),
                               "WRITE-PROTECTED by you — the guest sees a "
                               "write-protected disk, nothing reaches the file");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("The drive reports write-protect rather "
                                  "than accepting writes and discarding them "
                                  "on eject.\nUntick \"Write-protected\" "
                                  "below to let this disk be saved.");
        } else {
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.45f, 1.0f),
                               "WRITABLE — changes reach the file a second "
                               "after the drive stops writing.");
        }
    } else {
        ImGui::TextDisabled("No disk inserted.");
        // Why the last insert failed, so the user can rename, convert, etc.
        if (!snap.lastError.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text,
                IM_COL32(220, 70, 70, 255));
            ImGui::TextWrapped("Last error: %s", snap.lastError.c_str());
            ImGui::PopStyleColor();
        }
    }

    ImGui::Separator();

    // ─── Buttons ─────────────────────────────────────────────────────────
    renderFlux(snap);
    if (ImGui::Button("Insert .dsk...")) {
        insertDialogOpen = true;
        if (dialogPath.empty()) dialogPath = "disks_5.4/";
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!snap.diskLoaded || snap.persistenceState == "session");
    if (ImGui::Button("Eject")) {
        r.requestEject = true;
    }
    ImGui::EndDisabled();

    ImGui::Separator();

    // Direct boot: PC = $C600, without going through PR#6.
    ImGui::BeginDisabled(!snap.bootRomLoaded || !snap.diskLoaded);
    if (ImGui::Button("Boot disk (jump $C600)")) {
        r.requestBoot = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("or type PR#6 in Applesoft");

    // Auto-turbo: the host runs the CPU past 1 MHz while the motor spins (a
    // 15 s DOS 3.3 boot takes ~1 s). Still one nibble per 32 emulated cycles:
    // the disk "rotates" proportionally faster and no nibble is missed.
    bool turbo = snap.turboWhileMotor;
    if (ImGui::Checkbox("Turbo while motor spinning", &turbo)) {
        r.turboToggleChanged = true;
        r.turboNewValue      = turbo;
    }
    if (snap.turboActive) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "(active)");
    }

    // The notch (MediaNotch.h): write-protect belongs to the DISK, not the
    // drive, so the tick is the mounted file's read-only bit, in any drive and
    // any emulator. A WOZ or 2IMG whose header says protected shows ticked and
    // cannot be unticked here: that flag is in the image, not on the sleeve.
    // The host applies it through StorageCoordinator::setMediaNotch.
    bool protect = snap.fileWriteProtected;
    ImGui::BeginDisabled(!snap.diskLoaded || snap.persistenceState == "session");
    if (ImGui::Checkbox("Write-protected (the notch on this disk)", &protect)) {
        r.writeBackToggleChanged = true;   // host: setMediaNotch(diskPath, protect)
        r.writeBackNewValue      = !protect;
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Sets the image file's read-only bit — the "
                          "protection travels with the disk, not the drive.");
    // The file follows the guest's writes about a second after they stop
    // (MediaAutosave.h); "unsaved" is left for a disk that will not be saved.
    if (!snap.persistenceError.empty()) {
        ImGui::SameLine();
        // "diverted": the writes are safe, in a copy beside an image another
        // program changed (MediaAutosave.h) — not a failure, not "saved" either.
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f),
                           snap.persistenceState == "diverted" ? "(saved to a copy)"
                                                             : "(save failed)");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", snap.persistenceError.c_str());
    } else if (snap.hasUnsavedChanges) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f),
                           snap.persistenceState == "session" ? "(save in session)" :
                           snap.persistenceState == "disabled" ? "(unsaved)"
                                                              : "(saving to file)");
    }

    // ─── Disk library ───────────────────────────────────────────────────
    // One-click insert + cold-boot for any .dsk found in disks_5.4/.
    ImGui::Separator();
    ImGui::TextUnformatted("Library:");
    ImGui::SameLine();
    ImGui::TextDisabled("(left-click: insert + boot — right-click: insert only)");

    if (snap.library.empty()) {
        ImGui::TextDisabled("  (drop .dsk / .do files into disks_5.4/ to populate)");
    } else {
        // 540 px: a Disk II panel shorter than this child grows an outer
        // scrollbar, by design.
        ImGui::BeginChild("##disk_lib", ImVec2(0, 540), true,
                          ImGuiWindowFlags_HorizontalScrollbar);
        for (const auto& entry : snap.library) {
            const bool current = (entry.fullPath == snap.diskPath);
            // Currently inserted disk gets a visual marker; clicking it
            // again re-boots from track 0.
            const std::string label = (current ? "* " : "  ") + entry.displayName;
            // PushID on the full path: ImGui derives a Selectable's ID from
            // its LABEL, which two entries with the same basename in
            // different folders would share (a click drives the other's row).
            ImGui::PushID(entry.fullPath.c_str());
            if (ImGui::Selectable(label.c_str(), current)) {
                r.requestInsertAndBoot = entry.fullPath;
            }
            if (ImGui::IsItemHovered() &&
                ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                r.requestInsertOnly = entry.fullPath;
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
    }

    ImGui::End();
    return r;
}

} // namespace pom2
