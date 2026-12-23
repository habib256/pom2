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

#include "MediaPanel_ImGui.h"
#include "DiskSlotClass.h"
#include "FilePathPicker.h"
#include "StatusLed.h"
#include "imgui.h"
#include <algorithm>

namespace pom2::mediapanel {
namespace {
// ImGui keeps a private copy while an input is active. A rebuilt slot
// must get a new ID as well as a fresh draft.
void editDiskPath(const char* id, std::string& path, uint32_t generation)
{
    ImGui::PushID(static_cast<int>(generation));
    ImGui::InputTextWithHint(id, "Disk image path", path.data(), path.capacity() + 1,
        ImGuiInputTextFlags_CallbackResize, [](ImGuiInputTextCallbackData* data) {
            auto& text = *static_cast<std::string*>(data->UserData);
            text.resize(static_cast<std::size_t>(data->BufTextLen));
            data->Buf = text.data();
            return 0;
        }, &path);
    ImGui::PopID();
}

bool bayHeader(const std::string& drive, const std::string& path, bool loaded,
                    bool protectedMedia, const std::string& error) {
    pom2::statusLed(loaded, protectedMedia, !error.empty(), error.empty() ? nullptr : error.c_str());
    const auto file = path.substr(path.find_last_of("/\\") + 1);
    const auto label = drive + "   " + (loaded ? (file.empty() ? "Session image" : file) : "Empty") +
                       (loaded && protectedMedia ? "  (read-only)" : "") + "###bay";
    const bool open = ImGui::CollapsingHeader(label.c_str());
    if (ImGui::IsItemHovered() && !path.empty()) ImGui::SetTooltip("%s", path.c_str());
    return open;
}

// Leave room for the native Browse button at any UI scale.
void pathWidth() {
    const float browse = pom2::nativeFileDialogAvailable() ? ImGui::CalcTextSize("Browse...").x +
        2*ImGui::GetStyle().FramePadding.x + ImGui::GetStyle().ItemSpacing.x : 0;
    ImGui::SetNextItemWidth(std::max(1.f, ImGui::GetContentRegionAvail().x - browse));
}

void drawPersistence(const MediaBayInfo& info, bool typeAllows, int b, Command& cmd)
{
    if (!info.hostFolder.empty()) {
        bool sync = info.folderSync;
        if (ImGui::Checkbox("Sync to host folder (on eject)", &sync))
            cmd = {Action::FolderSync, b, {}, sync};
        if (info.folderSync)
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.45f, 1.0f),
                               "Changes are written to the folder on eject.");
        else
            ImGui::TextColored(ImVec4(0.95f, 0.6f, 0.4f, 1.0f), "%s",
                               info.hasUnsavedChanges
                                   ? "Changes are in memory only. Ejecting discards them."
                                   : "Writes to this volume stay in memory.");
    } else if (info.supportsWriteBack) {
        // The notch (MediaNotch.h): the mounted file's own
        // read-only bit, so the protection travels with the
        // image rather than staying on the bay.
        bool protect = info.writeProtected;
        ImGui::BeginDisabled(!typeAllows || !info.loaded);
        if (ImGui::Checkbox("Write-protect image", &protect)) {
            cmd = {Action::Protect, b, info.path, protect};
        }
        ImGui::EndDisabled();

        // ProDOS can report success even when writes only live in memory.
        ImGui::PushTextWrapPos(0);
        if (info.loaded && !info.writeBackEnabled) {
            ImGui::TextColored(
                ImVec4(0.95f, 0.6f, 0.4f, 1.0f),
                info.hasUnsavedChanges
                    ? "Changes are in memory only. Ejecting discards them."
                    : "Writes to this volume stay in memory.");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "A block device still reports itself "
                    "writable to ProDOS, so the guest's save "
                    "appears to succeed —\nthe blocks live "
                    "in memory and are dropped on eject or "
                    "quit.\nUntick Write-protected above to "
                    "let them be saved.");
        } else if (info.loaded && !info.writeProtected) {
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.45f, 1.0f),
                               "Changes are saved in the background.");
        }
        ImGui::PopTextWrapPos();
    }

    ImGui::PushTextWrapPos(0);
    if (info.loaded && !info.persistenceState.empty())
        ImGui::Text("Host file: %s", info.persistenceState.c_str());
    if (!info.persistenceError.empty())
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.5f, 1.0f),
                           "Save failed: %s", info.persistenceError.c_str());
    if (!info.lastError.empty())
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.5f, 1.0f),
                           "Error: %s", info.lastError.c_str());

    ImGui::PopTextWrapPos();
}

void drawBay(const Card& card, int b, MediaPathDraft& draft, uint32_t generation, Command& cmd)
{
    const auto& bay = card.bays[b];
    const auto& info = bay.info;
    const bool disk = card.kind == Kind::DiskII;
    auto& buf = draft.sync(info.path);
    const auto unit = disk ? "Drive " + std::to_string(b + 1) :
        (card.kind == Kind::Liron ? "Bay " : "Unit ") + std::to_string(b) +
        (info.kindLabel.empty() ? "" : "  " + info.kindLabel);
    if (!bayHeader(unit, info.path, info.loaded, info.writeProtected,
                   info.lastError.empty() ? info.persistenceError : info.lastError)) return;

    ImGui::Indent();
    if (disk && !info.lastError.empty()) ImGui::TextWrapped("%s", info.lastError.c_str());
    if (!disk && info.loaded) ImGui::TextDisabled("%u blocks", info.blockCount);
    if (info.supportsTypeSelect) {
        const auto& opts = bay.types;
        const char* curLabel = "(empty)";
        for (const auto& o : opts)
            if (o.first == info.typeKey) { curLabel = o.second.c_str(); break; }
        ImGui::SetNextItemWidth(150);
        if (ImGui::BeginCombo("Type", curLabel)) {
            for (const auto& o : opts) {
                const bool sel = (o.first == info.typeKey);
                if (ImGui::Selectable(o.second.c_str(), sel) && !sel)
                    cmd = {Action::Type, b, o.first};
                if (sel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
    }

    const bool typeAllows = !info.supportsTypeSelect || !info.typeKey.empty();
    pathWidth();
    editDiskPath(disk ? "##d2path" : "##path", buf, generation);
    ImGui::BeginDisabled(!typeAllows);
    browseFilePath(false, "Choose disk image", disk ? image_files::kFloppy525 : image_files::kBlockBay, buf);
    ImGui::EndDisabled();
    ImGui::BeginDisabled(buf.empty() || !typeAllows);
    if (ImGui::Button(disk ? "Insert" : "Mount")) cmd = {Action::Mount, b, buf};
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!bay.canEject());
    if (ImGui::Button("Eject")) cmd = {Action::Eject, b};
    ImGui::EndDisabled();
    if (disk) {
        ImGui::SameLine();
        ImGui::BeginDisabled(!info.loaded);
        if (ImGui::Button("Inspect")) cmd = {Action::Inspect, b};
        ImGui::EndDisabled();
    } else {
        drawPersistence(info, typeAllows, b, cmd);
    }
    ImGui::Unindent();
}
} // namespace

Command drawCard(const Card& card, MediaPanelPaths& paths, uint32_t generation)
{
    Command cmd;
    const int s = card.slot;
    const bool disk = card.kind == Kind::DiskII;
    ImGui::PushID((disk ? 3000 : 2000) + s);
    ImGui::SeparatorText(card.heading.c_str());
    const int cur = static_cast<int>(card.bays.size());
    if (!card.counts.empty()) {
        ImGui::SetNextItemWidth(70.0f);
        if (ImGui::BeginCombo("units", std::to_string(cur).c_str())) {
            for (int n : card.counts)
                if (ImGui::Selectable(std::to_string(n).c_str(), n == cur) && n != cur)
                    cmd = {Action::Count, 0, {}, false, n};
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "Bays on the card's SmartPort chain — 3.5\" or hard-disk "
                "images. A bay with no disk is no drive: the first two\nbays "
                "holding one are drive 1/2 of slot %d; ProDOS 8 2.4+ shows "
                "the others under other slots with no disk device (14 devices "
                "at most).\nThe firmware counts the chain at boot: reboot to "
                "see a change.\nApple supports two UniDisk 3.5 per card or "
                "//c; more is a modern-device extension.", s);
    }
    if (card.warnRom255)
        ImGui::TextDisabled("A real ROM 255 //c cannot reach a UniDisk 3.5 (Apple added "
                            "it in ROM 0). POM2 serves its own boot page here.");
    if (!card.unreachable.empty())
        ImGui::TextWrapped("Not reachable on this card (%d units): %s",
                           cur, card.unreachable.c_str());

    const auto unassignedKey = ImGui::GetID("show_unassigned");
    bool showUnassigned = ImGui::GetStateStorage()->GetBool(unassignedKey);
    int unassigned = 0;
    for (int b = 0; b < cur; ++b) {
        if (card.bays[b].unassigned()) {
            ++unassigned;
            if (!showUnassigned) continue;
        }
        ImGui::PushID(b);
        drawBay(card, b, disk ? paths.drives[s][b] : paths.bays[s][b], generation, cmd);
        ImGui::PopID();
    }
    if (unassigned) {
        const auto label = "Show unassigned units (" + std::to_string(unassigned) + ")";
        if (ImGui::Checkbox(label.c_str(), &showUnassigned))
            ImGui::GetStateStorage()->SetBool(unassignedKey, showUnassigned);
    }
    const int boot = card.bootBay();
    ImGui::BeginDisabled(boot < 0);
    const std::string label = disk ? "Boot from drive 1" : card.kind == Kind::Liron
        ? "Boot from unit 1 (bay " + std::to_string(std::max(0, boot)) + ")" : "Boot from unit 0";
    if (ImGui::SmallButton(label.c_str())) cmd = {Action::Boot, boot};
    ImGui::EndDisabled();
    ImGui::PopID();
    ImGui::Spacing();
    return cmd;
}
} // namespace pom2::mediapanel
