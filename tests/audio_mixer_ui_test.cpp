// SPDX-License-Identifier: GPL-3.0-or-later
#include "audiomixer/AudioMixer_ImGui.h"
#include "imgui.h"
#include <cstdio>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #expr); return 1; } } while (false)

int main()
{
    using namespace pom2::audiomixer;
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(900, 600);
    io.IniFilename = nullptr;
    io.Fonts->AddFontDefault();
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    Channel row{0.6f, false, 0.8f, 0.f, 0.7f};
    bool disabled = false;
    ImVec2 panCentre;
    auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(540, 320));
        ImGui::Begin("Mixer");
        drawChannel("Speaker", "spk", row, disabled);
        if (!row.clicks) {
            const auto a = ImGui::GetItemRectMin();
            const auto b = ImGui::GetItemRectMax();
            panCentre = ImVec2((a.x + b.x) / 2, (a.y + b.y) / 2);
        }
        ImGui::End();
        ImGui::Render();
    };
    frame();
    frame();
    CHECK(row.pan == 0.7f && panCentre.x > 300 && panCentre.x < 540);
    // A non-zero click rate must leave the pan control under the pointer.
    row.clicks = 35.f;
    io.AddMousePosEvent(panCentre.x, panCentre.y);
    frame();
    io.AddMouseButtonEvent(1, true);
    frame();
    CHECK(row.pan == 0.f && row.volume == 0.6f && !row.muted);
    io.AddMouseButtonEvent(1, false);
    frame();
    disabled = true;
    row.pan = -0.5f;
    io.AddMouseButtonEvent(1, true);
    frame();
    CHECK(row.pan == -0.5f);
    ImGui::DestroyContext();
}
