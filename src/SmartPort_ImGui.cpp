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

#include "DiskSlotClass.h"
#include "FilePathPicker.h"
#include "SmartPort_ImGui.h"

#include <algorithm>

#include "IconsFontAwesome6.h"
#include "SmartPort35Unit.h"
#include "SmartPortHdvUnit.h"
#include "StatusLed.h"
#include "imgui.h"

#include <cstdio>
#include <cstring>

namespace pom2 {

namespace {

// Type combo: indexed entries map back to a SmartPortUnit::kindKey.
// Order is "[empty]" first so a freshly-plugged card defaults to empty
// units when no setting exists.
struct TypeEntry {
    const char*      label;
    std::string_view kindKey;
};
const TypeEntry kTypes[] = {
    { "[empty]",     {} },
    { "UniDisk 3.5 — intelligent SmartPort (800K)", SmartPort35Unit::kKindKey },
    { "HD — intelligent SmartPort", SmartPortHdvUnit::kKindKey },
};
constexpr int kTypeCount = static_cast<int>(sizeof(kTypes) / sizeof(kTypes[0]));

int typeIndexFromKind(std::string_view k) {
    for (int i = 0; i < kTypeCount; ++i) {
        if (kTypes[i].kindKey == k) return i;
    }
    return 0;   // unknown → show as empty
}

std::string fmtBlocks(uint32_t blocks) {
    if (blocks == 0) return "—";
    char buf[32];
    const double kb = static_cast<double>(blocks) * 0.5;   // 512 B = 0.5 KB
    if (kb < 1024.0) std::snprintf(buf, sizeof(buf), "%.0f KB", kb);
    else             std::snprintf(buf, sizeof(buf), "%.1f MB", kb / 1024.0);
    return buf;
}

} // anon namespace

SmartPort_ImGui::Result SmartPort_ImGui::render(
    const char*         title,
    bool&               open,
    const CardSnapshot& snap)
{
    Result r;
    if (!open) return r;

    ImGui::SetNextWindowSize(ImVec2(620, 280), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title, &open)) {
        ImGui::End();
        return r;
    }

    if (!snap.plugged) {
        ImGui::TextWrapped(
            "No SmartPort card plugged. Add one via Slot Configuration "
            "(set a slot's card type to \"SmartPort 3.5\\\"\").");
        ImGui::End();
        return r;
    }

    ImGui::Text("Card: slot %d  (Liron-class)", snap.slot);
    ImGui::SameLine();
    // How many units the card presents, the way A2retroNET's `number=`
    // does: ProDOS sees units 0/1 as drive 1/2 of this slot and, from
    // ProDOS 8 2.4 on, remaps units 2+ onto empty slots. Eight by default
    // (2026-09-11); a count the user saved still wins.
    {
        static const int   kCounts[] = { 2, 4, 6, 8, 10, 12, 14 };
        static const char* kLabels[] = { "2", "4", "6", "8", "10", "12", "14" };
        // The 1991 card takes two drives ([B] Apple II 3.5 Disk Controller
        // Card Owner's Guide p. 2): 2 is its only choice
        // (SmartPortCard::setUnitCount clamps a new configuration there).
        const int choices = snap.superDrive ? 1 : 7;
        // -1 when the count is none of the choices (a session's SuperDrive
        // with 8): its "2" must then be selectable, not taken for current.
        int cur = -1;
        for (int i = 0; i < choices; ++i) if (kCounts[i] == snap.unitCount) cur = i;
        ImGui::SetNextItemWidth(70.0f);
        // The count as it is: a restored session may hold more than the
        // choices offer (SmartPortCard::setUnitCount keeps a session's).
        const std::string preview = std::to_string(snap.unitCount);
        if (ImGui::BeginCombo("units", preview.c_str())) {
            for (int i = 0; i < choices; ++i) {
                if (ImGui::Selectable(kLabels[i], i == cur) && i != cur)
                    r.setUnitCount = kCounts[i];
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Units the card answers for. 0/1 are drive 1/2 of slot %d;\n"
                              "ProDOS 8 2.4+ maps later units to free slots; RAM and other disks use entries too.\n"
                              "Apple supports two UniDisk 3.5 per card or //c (two drives on the 1991\n"
                              "SuperDrive card too); more is a modern-device extension.",
                              snap.slot);
    }
    ImGui::TextDisabled(
        "ProDOS sees unit 0 / 1 as drive 1 / 2 of slot %d.", snap.slot);
    bool anyMedia = false;
    std::string unreachable;
    for (size_t k = 0; k < snap.units.size(); ++k) {
        const UnitSnapshot& u = snap.units[k];
        if (!u.loaded) continue;
        anyMedia = true;
        if (static_cast<int>(k) < snap.unitCount) continue;
        unreachable += (unreachable.empty() ? "" : ", ") + std::string("bay ") +
                       std::to_string(k) + " (" + u.path + ")";
    }
    // [B] Apple II Technical Notes, UniDisk 3.5 #2; [C] the 16 KB ROM's $C500
    // page has no block-device signature (SystemProfile.cpp).
    if (snap.iicRom255 && anyMedia)
        ImGui::TextDisabled("A real ROM 255 //c cannot reach a UniDisk 3.5 (Apple added it "
                            "in ROM 0). POM2 serves its own boot page here.");
    // A bay past the unit count keeps its medium and its settings keys, but
    // the guest cannot reach it — say which, so the user can move them. Its
    // row is not drawn (and the bay eject refuses a bay past the count), so
    // the way out is here: empty the bay, its keys with it, then mount the
    // disk in a reachable unit.
    if (!unreachable.empty()) {
        ImGui::TextWrapped("Not reachable on this card (%d units): %s",
                           snap.unitCount, unreachable.c_str());
        for (size_t k = static_cast<size_t>(std::max(snap.unitCount, 0)); k < snap.units.size(); ++k) {
            if (!snap.units[k].loaded) continue;
            const std::string label = "Empty bay " + std::to_string(k) + "##unreachable" + std::to_string(k);
            if (ImGui::SmallButton(label.c_str())) r.units[k].clearType = true;
            ImGui::SameLine();
        }
        ImGui::NewLine();
    }
    ImGui::Separator();

    const size_t shown = std::min<size_t>(
        static_cast<size_t>(std::max(snap.unitCount, 2)), snap.units.size());
    for (size_t k = 0; k < shown; ++k) {
        const UnitSnapshot& u = snap.units[k];
        UnitAction&         a = r.units[k];
        ImGui::PushID(static_cast<int>(k));

        char hdr[32];
        std::snprintf(hdr, sizeof(hdr), "Unit %zu", k);
        ImGui::TextUnformatted(hdr);
        ImGui::SameLine();
        // Shared status LED: grey empty / green loaded / yellow write-protected.
        pom2::statusLed(u.loaded, u.writeProtected, /*error=*/false,
                        u.loaded ? u.path.c_str() : nullptr);
        ImGui::TextDisabled("(%s)", u.kind.empty() ? "no type"
                                                   : u.kindLabel.c_str());

        // ── Type selector ───────────────────────────────────────────────
        int curIdx = typeIndexFromKind(u.kind);
        ImGui::SetNextItemWidth(160.0f);
        if (ImGui::BeginCombo("##type", kTypes[curIdx].label)) {
            for (int i = 0; i < kTypeCount; ++i) {
                const bool sel = (i == curIdx);
                if (ImGui::Selectable(kTypes[i].label, sel)) {
                    if (i != curIdx) {
                        if (i == 0) {
                            // empty
                            a.clearType = true;
                        } else {
                            a.setType = std::string(kTypes[i].kindKey);
                        }
                    }
                }
                if (sel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("size: %s", fmtBlocks(u.blockCount).c_str());

        // ── Path + Mount / Eject buttons ────────────────────────────────
        // First time we render a row, prime its buffer with the current
        // path so the user can edit-and-mount without re-typing it.
        if (pathBufs_[k][0] == '\0' && !u.path.empty()) {
            std::strncpy(pathBufs_[k].data(), u.path.c_str(),
                         pathBufs_[k].size() - 1);
        }
        ImGui::SetNextItemWidth(std::max(120.0f, ImGui::GetContentRegionAvail().x -
            (nativeFileDialogAvailable() ? 290.0f : 200.0f)));
        ImGui::InputTextWithHint("##path", "/path/to/image.po or .hdv",
                                 pathBufs_[k].data(), pathBufs_[k].size());
        ImGui::BeginDisabled(u.kind.empty());
        browseFilePath(false, "Choose SmartPort image", image_files::kBlockBay, pathBufs_[k]);
        ImGui::EndDisabled();
        ImGui::SameLine();
        const bool typeAllowsMount = !u.kind.empty();
        if (!typeAllowsMount) ImGui::BeginDisabled();
        if (ImGui::Button(ICON_FA_FOLDER_OPEN " Mount")) {
            const char* p = pathBufs_[k].data();
            if (p[0] != '\0') a.mountPath = p;
        }
        if (!typeAllowsMount) ImGui::EndDisabled();
        ImGui::SameLine();
        if (!u.loaded) ImGui::BeginDisabled();
        if (ImGui::Button(ICON_FA_EJECT " Eject")) {
            a.eject = true;
        }
        if (!u.loaded) ImGui::EndDisabled();

        // ── Write-protect toggle — the notch on the medium (MediaNotch.h) ──
        // The mounted file's own protection; flipping it changes the file's
        // read-only bit, so it travels with the image. The host applies it
        // through setMediaNotch before the panel's other actions.
        bool protect = u.fileWriteProtected;
        if (!typeAllowsMount || !u.loaded || u.persistenceState == "session") ImGui::BeginDisabled();
        if (u.hostFolder) {
            bool sync = u.writeBackEnabled;
            if (ImGui::Checkbox("Sync to host folder (on eject)", &sync)) {
                a.writeBackChanged = true;
                a.writeBackOn      = sync;
            }
        } else if (ImGui::Checkbox("Write-protected (the notch on this medium)", &protect)) {
            a.writeBackChanged = true;
            a.writeBackOn      = !protect;
        }
        if (!typeAllowsMount || !u.loaded || u.persistenceState == "session") ImGui::EndDisabled();
        if (u.loaded) {
            ImGui::SameLine();
            if (u.writeProtected)
                ImGui::TextColored(ImVec4(0.95f, 0.6f, 0.4f, 1.0f), "WRITE-PROTECTED");
            else
                ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.45f, 1.0f), "WRITABLE");
        }

        if (!u.integrityWarning.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "Read-only: this image is damaged");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s\n\nIts readable tracks can still be used. Nothing is written to it: "
                                  "a save would hide the damage.", u.integrityWarning.c_str());
        }
        if (u.loaded && u.persistenceState == "session")
            ImGui::TextWrapped("Session disk: changes stay in RAM. Save a session to retain them.");
        else if (u.loaded && !u.persistenceState.empty())
            ImGui::Text("Host file: %s", u.persistenceState.c_str());
        if (!u.persistenceError.empty())
            ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.5f, 1.0f),
                               "Save failed: %s", u.persistenceError.c_str());
        if (!u.lastError.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.5f, 1.0f),
                               "%s", u.lastError.c_str());
        } else if (u.loaded) {
            ImGui::TextDisabled("Mounted: %s", u.path.c_str());
        } else {
            ImGui::TextDisabled("(no media)");
        }

        ImGui::Separator();
        ImGui::PopID();
    }

    ImGui::End();
    return r;
}

} // namespace pom2
