// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "imgui.h"

namespace pom2 {
struct ToolFont {
    explicit ToolFont(ImFont* font) : pushed(font != nullptr) {
        if (pushed) ImGui::PushFont(font, 0.0f);
    }
    ~ToolFont() { if (pushed) ImGui::PopFont(); }
    ToolFont(const ToolFont&) = delete;
    ToolFont& operator=(const ToolFont&) = delete;
private:
    bool pushed;
};
}
