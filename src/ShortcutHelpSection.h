// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Which panel's keys the F1 "Keyboard shortcuts" window shows first: the
// focused window's name, cut at "##" (its ImGui identity is not shown),
// matched against the windows that have keys of their own. ImGui-free so a
// test can feed it the titles the windows really build (`shortcut_help`).
//
// The Memory Viewers are titled "Memory viewer · Hex###Memory viewer"
// (DebugCoordinator, memview::windowId): the match is on that lower-case
// "viewer". It read "Memory Viewer" until 2026-12-22, and that section of the
// help never appeared (bug hunt 2026-12-22).

#include <string>
#include <string_view>

namespace pom2 {

enum class ShortcutHelpSection { None, Debugger, Disks, DiskInspector, Screen, MemoryViewer, Rewind };

/// The window name as openShortcutHelp records it: up to the first "##".
inline std::string shortcutHelpPanelName(std::string_view rootWindowName)
{
    return std::string(rootWindowName.substr(0, rootWindowName.find("##")));
}

inline ShortcutHelpSection shortcutHelpSection(std::string_view panel)
{
    using S = ShortcutHelpSection;
    if (panel == "Debugger") return S::Debugger;
    if (panel == "Disk Library" || panel == "Drives") return S::Disks;
    if (panel == "Disk Inspector") return S::DiskInspector;
    if (panel == "Apple II Screen") return S::Screen;
    if (panel.substr(0, 13) == "Memory viewer") return S::MemoryViewer;
    if (panel == "Rewind") return S::Rewind;
    return S::None;
}

} // namespace pom2
