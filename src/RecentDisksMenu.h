// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "MediaSource.h"
#include "imgui.h"
#include "Utf8Path.h"
#include <algorithm>
#include <string>
#include <vector>

namespace pom2 {
inline constexpr char kRecentDisksMenu[] = "Recent disks (insert and boot)";

// Return a copy. Mounting the disk can reorder the history immediately.
inline std::string recentDisksMenu(const std::vector<std::string>& paths)
{
    std::string chosen;
    if (!ImGui::BeginMenu(kRecentDisksMenu, !paths.empty())) return chosen;
    std::vector<std::string> names;
    names.reserve(paths.size());
    for (const auto& path : paths) names.push_back(mediaDisplayName(path));
    for (std::size_t i = 0; i < paths.size(); ++i) {
        const auto& path = paths[i];
        const auto& name = names[i];
        const bool duplicate = std::count(names.begin(), names.end(), name) > 1;
        const auto folder = duplicate ? utf8(fsPath(path).parent_path()) : std::string{};
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::MenuItem(name.c_str(), duplicate ? folder.c_str() : nullptr)) chosen = path;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", path.c_str());
        ImGui::PopID();
    }
    ImGui::EndMenu();
    return chosen;
}
}
