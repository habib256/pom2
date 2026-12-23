// SPDX-License-Identifier: GPL-3.0-or-later
// sfx_editor_ui — a click in the Speaker SFX editor's bank asks before it
// replaces a sound that was changed and not exported. No window, no GL.
#include "sfxbeep/SfxEditor.h"
#include "TestTempPath.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <cstdio>
#include <filesystem>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #expr); return 1; } } while (false)

namespace {
struct Host : sfxbeep::ISfxHost {
    int previews = 0;
    std::string path;
    void previewSfx(const std::vector<sfxbeep::Step>&) override { ++previews; }
    void stopPreview() override {}
    bool pickFilePath(bool, const std::string&, const std::string&, const std::string&,
                      const std::string&, const std::string&, std::string& out) override
    { out = path; return !path.empty(); }
    bool nativeFilePickerAvailable() const override { return true; }
};
}

int main()
{
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1024, 768);
    io.IniFilename = nullptr;
    io.Fonts->AddFontDefault();
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    Host host;
    sfxbeep::SfxEditor editor(&host);
    ImGuiWindow* window = nullptr;
    auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize(ImVec2(800, 600));
        ImGui::Begin("sfx");
        window = ImGui::GetCurrentWindow();
        editor.render();
        ImGui::End();
        ImGui::Render();
    };
    auto press = [&](ImGuiWindow* w, const char* label) { ImGui::ActivateItemByID(w->GetID(label)); frame(); };
    auto modal = [&] { return GImGui->OpenPopupStack.empty() ? nullptr : GImGui->OpenPopupStack.back().Window; };
    frame(); frame();

    // Untouched: browsing the bank loads and plays at once.
    const std::string first = editor.model().name();
    editor.chooseBankCue(1);
    frame();
    CHECK(!editor.modified() && host.previews == 1 && !modal());
    const std::string second = editor.model().name();
    CHECK(second != first);

    // Changed: the question, and nothing replaced or played before the answer.
    const auto steps = editor.model().steps();
    press(window, "+ Add step");
    CHECK(editor.modified() && editor.model().size() == steps.size() + 1);
    const auto mine = editor.model().steps();
    editor.chooseBankCue(2);
    frame(); frame();
    CHECK(modal() && editor.model().steps() == mine && host.previews == 1);
    press(modal(), "Keep my changes");
    CHECK(editor.model().steps() == mine && editor.model().name() == second && editor.modified());
    frame();
    CHECK(!modal());

    // Escape keeps too.
    editor.chooseBankCue(2);
    frame(); frame();
    CHECK(modal());
    io.AddKeyEvent(ImGuiKey_Escape, true); frame();
    io.AddKeyEvent(ImGuiKey_Escape, false); frame();
    CHECK(!modal() && editor.model().steps() == mine && host.previews == 1);

    editor.chooseBankCue(2);
    frame(); frame();
    press(modal(), "Replace");
    CHECK(!editor.modified() && editor.model().name() != second && host.previews == 2);
    frame();
    CHECK(!modal());

    // Exported work is safe on disk: no question. A failed export still asks.
    press(window, "+ Add step");
    CHECK(editor.modified());
    host.path = pom2test::tempPath("pom2-sfx-none") + "/missing/out.inc";
    press(window, "Export ASM...");
    CHECK(editor.modified());
    host.path = pom2test::tempPath("pom2-sfx-export.inc");
    press(window, "Export ASM...");
    std::error_code ec;
    CHECK(std::filesystem::remove(host.path, ec));
    CHECK(!editor.modified());
    editor.chooseBankCue(1);
    frame();
    CHECK(!modal() && editor.model().name() == second);

    ImGui::DestroyContext();
    std::puts("sfx_editor_ui: OK");
}
