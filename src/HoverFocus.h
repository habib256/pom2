// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "imgui_internal.h"

namespace pom2 {
// Run once before panels handle shortcuts, so two panes cannot consume
// the same Page Down. Keep explicit focus until the pointer moves again.
inline void followPointerFocus()
{
    auto& g = *ImGui::GetCurrentContext();
    const auto& io = g.IO;
    if (!g.HoveredWindow || io.AppFocusLost) return;
    if ((io.MouseDelta.x == 0 && io.MouseDelta.y == 0) || io.WantTextInput ||
        g.ActiveId || g.OpenPopupStack.Size || g.DragDropActive ||
        ImGui::IsAnyMouseDown()) return;
    auto* root = g.HoveredWindow->RootWindow;
    if ((root->Flags & (ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_Popup |
                        ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_DockNodeHost)) ||
        (g.NavWindow && g.NavWindow->RootWindow == root)) return;
    ImGui::FocusWindow(root);
}
}
