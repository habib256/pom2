// SPDX-License-Identifier: GPL-3.0-or-later
#include "DiskCommander_ImGui.h"
#include "ProDOSDiskFs.h"
#include "imgui.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

int main()
{
    namespace fs = std::filesystem;
    const fs::path dir = "commander-smoke";
    fs::remove_all(dir);   // a run killed before its cleanup left it, and every later run failed
    if (!fs::create_directory(dir)) return 1;
    const auto path = dir / "test.po";
    std::string error;
    const auto disk = pom2::prodosfs::ProDOSDisk::format(280,"TEST",error);
    std::ofstream out(path,std::ios::binary);
    out.write(reinterpret_cast<const char*>(disk.data()),disk.size());
    out.close();
    if (disk.empty() || !out) {
        fs::remove(path);
        fs::remove(dir);
        return 2;
    }

    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1400,900};
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels,&width,&height);
    bool ok = false;
    {
        std::string location;
        pom2::DiskCommanderHost host;
        host.readFavorite = [](int) { return std::string{}; };
        host.saveFavorite = [&](int slot, const std::string& value) {
            if (slot == 10) location = value;
        };
        pom2::DiskCommander_ImGui window(host);
        auto frame = [&] {
            ImGui::NewFrame();
            window.render();
            ImGui::Render();
        };
        window.open(path.string());
        // The image is read off the UI thread (CatalogOpenJob.h): the pane is
        // saved once its catalog is in, a few frames later.
        for (int i = 0; i < 500 && location.empty(); ++i) {
            frame();
            if (location.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        frame();
        ok = location == path.string() + "|" && window.isOpen() && window.hasFocus() && ImGui::GetDrawData()->TotalVtxCount > 0;
        ImGui::SetWindowFocus(nullptr);
        frame();
        ok = ok && !window.hasFocus();
        window.open();
        frame();
        ok = ok && window.hasFocus();
    }
    {
        pom2::DiskCommander_ImGui standalone;
        standalone.open();
        ImGui::NewFrame();
        standalone.render();
        ImGui::Render();
        ok = ok && standalone.isOpen();
    }
    ImGui::DestroyContext();
    fs::remove(path);
    fs::remove(dir);
    return ok ? 0 : 3;
}
