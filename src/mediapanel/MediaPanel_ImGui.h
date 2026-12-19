// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "MediaPanel.h"
#include "MediaPanelPaths.h"

namespace pom2::mediapanel {
enum class Action { None, Count, Type, Mount, Eject, Inspect, Protect, FolderSync, Boot };
struct Command {
    Action action = Action::None;
    int bay = 0;
    std::string text{};
    bool checked = false;
    int count = 0;
};

Command drawCard(const Card&, MediaPanelPaths&, uint32_t generation);
} // namespace pom2::mediapanel
