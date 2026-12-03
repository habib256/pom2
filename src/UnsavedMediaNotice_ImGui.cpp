// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// See UnsavedMediaNotice_ImGui.h. The record is written by MediaRescue.h when
// a medium dies with writes no save could put in its file; this reads it
// back at the next launch, shows it, and deletes it.

#include "UnsavedMediaNotice_ImGui.h"

#include "IconsFontAwesome6.h"
#include "Logger.h"
#include "MediaRescue.h"
#include "Utf8Path.h"

#include "imgui.h"

#include <filesystem>
#include <string>
#include <vector>

namespace pom2 {

#ifndef __EMSCRIPTEN__
namespace {

constexpr const char* kNoticeTitle = "Disks POM2 could not save";

struct NoticeState {
    bool                          done = false;   // shown, or nothing to show
    std::vector<MediaRescueEntry> entries;
};

NoticeState& noticeState()
{
    static NoticeState s;
    return s;
}

std::string folderOf(const std::string& path)
{
    const std::filesystem::path p = pom2::fsPath(path);
    return p.has_parent_path() ? pom2::utf8(p.parent_path()) : std::string(".");
}

void openFolder(const std::string& folder)
{
#if defined(__linux__)
    (void)openHostPathDetached(folder);
#else
    ImGuiPlatformIO& io = ImGui::GetPlatformIO();
    if (io.Platform_OpenInShellFn)
        (void)io.Platform_OpenInShellFn(ImGui::GetCurrentContext(), folder.c_str());
#endif
}

}  // namespace
#endif

void renderUnsavedMediaNotice()
{
#ifdef __EMSCRIPTEN__
    return;
#else
    NoticeState& s = noticeState();
    if (!s.done) {
        // Behind any other start-up modal (the ROM offer): two popups opened
        // at the root level in one frame, the second replaces the first.
        if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) return;
        s.done = true;
        // Read and deleted here, when it is about to be shown: once.
        s.entries = takeMediaRescueNotices(mediaRescueNoticeFile());
        if (s.entries.empty()) return;
        log().warn("Disk", "the last session could not save " + std::to_string(s.entries.size()) +
                   " disk(s); showing where they were kept");
        ImGui::OpenPopup(kNoticeTitle);
    }
    if (s.entries.empty()) return;
    if (!ImGui::BeginPopupModal(kNoticeTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 36.0f);
    ImGui::TextWrapped(
        "POM2 could not save %d disk(s) when it last closed. The images themselves "
        "were not touched; the guest's disks were kept as:", static_cast<int>(s.entries.size()));
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    for (std::size_t i = 0; i < s.entries.size(); ++i) {
        const MediaRescueEntry& e = s.entries[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::TextUnformatted(e.rescue.c_str());
        if (!e.image.empty()) ImGui::TextDisabled("    instead of %s", e.image.c_str());
        if (ImGui::SmallButton(ICON_FA_FOLDER_OPEN " Show the folder")) openFolder(folderOf(e.rescue));
        ImGui::SameLine();
        if (ImGui::SmallButton(ICON_FA_COPY " Copy the path")) ImGui::SetClipboardText(e.rescue.c_str());
        ImGui::PopID();
        ImGui::Spacing();
    }
    ImGui::TextDisabled("Mount a copy to see it; rename it over the image to keep it.");
    ImGui::Separator();
    if (ImGui::Button("OK", ImVec2(120, 0))) {
        s.entries.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
#endif
}

}  // namespace pom2
