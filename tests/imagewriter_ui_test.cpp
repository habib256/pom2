// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// imagewriter_ui — the ImageWriter window driven by a mouse, with no GL
// context: the Print history's rows span the table, and the Delete button at
// the end of each one must still get its own click.

#include "ImageWriter.h"
#include "ToolGraphics.h"
#include "imagewriter/ImageWriter_ImGui.h"

#include "imgui.h"
#include "imgui_internal.h"

#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wunused-function"
#  pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#  pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC diagnostic pop
#endif

#include <cstdio>
#include <string>
#include <vector>

// No GL here: a texture is only a non-zero name.
namespace pom2::toolgraphics {
void uploadRgba(unsigned& id, const void*, int, int, bool, bool, bool) { if (!id) id = 1; }
void additiveBlend() {}
void release(unsigned& id) { id = 0; }
}

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #expr); return 1; } } while (false)

int main()
{
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1000, 1000);
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.Fonts->AddFontDefault();
    unsigned char* pixels = nullptr;
    int fw = 0, fh = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &fw, &fh);

    pom2::ImageWriter iw;
    pom2::ImageWriter_ImGui panel;
    std::vector<std::string> deleted, loaded;
    pom2::ImageWriter_ImGui::HostInfo host;
    host.historyDir = "printouts/history";
    for (int i = 1; i <= 2; ++i) {
        pom2::ImageWriter_ImGui::HostInfo::HistoryRow r;
        r.file = "page" + std::to_string(i) + ".png";
        r.savedAt = "2026-12-23 10:0" + std::to_string(i);
        r.printer = "ImageWriter II";
        host.history.push_back(r);
    }
    host.loadHistoryPage = [&](const std::string& f, std::vector<uint8_t>& px, int& w, int& h) {
        loaded.push_back(f);
        w = h = 1;
        px.assign(4, 255);
        return true;
    };
    host.onDeleteHistoryPage = [&](const std::string& f) { deleted.push_back(f); };

    auto frame = [&] {
        ImGui::NewFrame();
        if (ImGuiWindow* w = ImGui::FindWindowByName("###imageWriterPanel"))
            w->StateStorage.SetInt(w->GetID("Print history"), 1);
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(900, 950));
        bool open = true;
        panel.render(&open, iw, host);
        ImGui::Render();
    };
    for (int i = 0; i < 4; ++i) frame();

    ImGuiWindow* win = ImGui::FindWindowByName("###imageWriterPanel");
    CHECK(win);
    ImGuiTable* table = ImGui::TableFindByID(win->GetID("##iwHistory"));
    CHECK(table && table->ColumnsCount == 5);
    // The last row drawn is the second page's.
    const float y = (table->RowPosY1 + table->RowPosY2) * 0.5f;
    const float lastX = table->Columns[4].WorkMinX + 10.0f;
    const float firstX = table->Columns[0].WorkMinX + 10.0f;

    auto click = [&](float x) {
        io.AddMousePosEvent(x, y);
        frame(); frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame(); frame();
    };

    click(lastX);
    CHECK(deleted.size() == 1 && deleted[0] == "page2.png");
    CHECK(loaded.empty());                 // the click did not open the page

    click(firstX);                         // the rest of the row still does
    CHECK(deleted.size() == 1);
    CHECK(!loaded.empty() && loaded[0] == "page2.png");

    panel.shutdown();
    ImGui::DestroyContext();
    std::printf("imagewriter_ui: OK\n");
    return 0;
}
