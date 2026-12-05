// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// vidhd_panel_ui_probe — the VidHD Control Panel WINDOW (VidHD_ImGui) drawn
// off screen and saved as PNGs:
//
//   defaults     the card's Standards, white on black
//   themed       a program's $C022 / $C034 (yellow on medium blue, border
//                light blue)
//   phosphor     Green P31 from the panel, narrow borders, Dark scan-lines
//   paused       $C06E pausing the card, the IIGS Video Mode
//
// Not a ctest test: its output is for eyes. `cmake --build build --target
// vidhd_panel_ui_probe`, then look in $POM2_PROBE_OUT (or
// $TMPDIR/pom2_probes)/vidhd_panel_ui/.

#include "VidHD_ImGui.h"
#include "Pom2Theme.h"
#include "ProbeOutDir.h"
#include "UiFonts.h"

#include "imgui.h"
#include "backends/imgui_impl_opengl3.h"

#include <GLFW/glfw3.h>
#include "Pom2GL.h"

#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wunused-function"
#  pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#  pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace {

constexpr int kW = 900, kH = 900;

struct Scene {
    const char* name;
    pom2::VidHdPanelView view;
};

}  // namespace

int main(int argc, char** argv)
{
    const std::string out = pom2test::probeOutDir(argc > 2 && std::string(argv[1]) == "--out" ? argv[2] : "") +
                            "/vidhd_panel_ui";
    std::filesystem::create_directories(out);

    if (!glfwInit()) { std::printf("SKIP: no GLFW\n"); return 77; }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
    GLFWwindow* win = glfwCreateWindow(kW, kH, "vidhd_panel_ui_probe", nullptr, nullptr);
    if (!win) { std::printf("SKIP: no GL context\n"); glfwTerminate(); return 77; }
    glfwMakeContextCurrent(win);
    GLuint fbo = 0, tex = 0;
    glGenFramebuffers(1, &fbo);
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kW, kH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(kW, kH);
    io.DisplayFramebufferScale = ImVec2(1, 1);
    pom2::applyTheme(pom2::UiAccent::Amber, 1.0f, 1.0f);
    pom2::setMonoFont(pom2::loadUiFonts(io));
    ImGui_ImplOpenGL3_Init("#version 150");

    namespace vh = pom2::vidhd;
    std::vector<Scene> scenes;
    {
        Scene s{"defaults", {}};
        s.view.slot = 3;
        scenes.push_back(s);
    }
    {
        Scene s{"themed", {}};
        s.view.slot = 3; s.view.text = 13; s.view.background = 6; s.view.border = 7;
        s.view.regs[1] = 0xD6; s.view.regs[4] = 0x07; s.view.regs[2] = 0x01;
        scenes.push_back(s);
    }
    {
        Scene s{"phosphor", {}};
        s.view.slot = 3; s.view.text = 16;
        s.view.prefs.wideBorders = false; s.view.prefs.scanLines = vh::ScanLines::Dark;
        s.view.ctrl6 = true;
        scenes.push_back(s);
    }
    {
        Scene s{"paused_iigs", {}};
        s.view.slot = 3; s.view.paused = true; s.view.regs[7] = 0x09;
        s.view.prefs.videoMode = vh::VideoMode::Iigs;
        s.view.prefs.monochrome = vh::Monochrome::Dhgr;
        scenes.push_back(s);
    }
    const int w = 460, h = 600;
    int written = 0;
    for (const Scene& s : scenes) {
        // Two frames: the first lays the window out (ImGui sizes on it).
        for (int frame = 0; frame < 2; ++frame) {
            io.DeltaTime = 1.0f / 60.0f;
            ImGui_ImplOpenGL3_NewFrame();
            ImGui::NewFrame();
            ImGui::SetWindowPos(pom2::kVidHdPanelWindowName, ImVec2(0, 0), ImGuiCond_Always);
            ImGui::SetWindowSize(pom2::kVidHdPanelWindowName,
                                 ImVec2(static_cast<float>(w), static_cast<float>(h)), ImGuiCond_Always);
            bool open = true;
            (void)pom2::renderVidHdPanelWindow(s.view, &open);
            ImGui::Render();
            glBindFramebuffer(GL_FRAMEBUFFER, fbo);
            glViewport(0, 0, kW, kH);
            glClearColor(0.08f, 0.08f, 0.1f, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        }
        std::vector<uint8_t> px(static_cast<std::size_t>(kW) * kH * 4);
        glReadPixels(0, 0, kW, kH, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        std::vector<uint8_t> flipped(static_cast<std::size_t>(w) * h * 4);
        for (int y = 0; y < h; ++y)
            std::copy_n(&px[static_cast<std::size_t>(kH - 1 - y) * kW * 4], w * 4,
                        &flipped[static_cast<std::size_t>(y) * w * 4]);
        const std::string path = out + "/" + s.name + ".png";
        stbi_write_png(path.c_str(), w, h, 4, flipped.data(), w * 4);
        std::printf("  wrote %s\n", path.c_str());
        ++written;
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(win);
    glfwTerminate();
    std::printf("vidhd_panel_ui_probe: %d PNGs\n", written);
    return written > 0 ? 0 : 1;
}
