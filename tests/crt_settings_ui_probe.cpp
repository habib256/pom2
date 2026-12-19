// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// crt_settings_ui_probe — the CRT Settings WINDOW (CrtSettings_ImGui) drawn
// off screen, once per family of display mode and machine, and saved as PNGs:
//
//   oe_ntsc          Composite (OpenEmulator, GPU), an NTSC //e, glass on,
//                    two controls changed (highlighted)
//   oe_ntsc_off      the same, CRT effects off: Glass greyed, Hue and
//                    Colour sharpness still live
//   oecpu_pal        Composite (OpenEmulator, CPU), a PAL //e
//   oe_failed        the GPU mode whose shader failed: the warning
//   applewin_ntsc    AppleWin NTSC, an NTSC //e
//   table_ntsc       NTSC (MAME), an NTSC //e
//   table_pal        NTSC (MAME), a PAL //e
//   mono_green       Monochrome green (no Signal group)
//   mono_off         Monochrome green, CRT effects off
//   rgb_card         RGB with a Le Chat Mauve card
//
// Not a ctest test: its output is for eyes. `cmake --build build --target
// crt_settings_ui_probe`, then look in $POM2_PROBE_OUT (or
// $TMPDIR/pom2_probes)/crt_settings_ui/.

#include "crtsettings/CrtSettings_ImGui.h"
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
    pom2::crt::Monitor monitor;
    bool pal, glass, card, failed;
};

}  // namespace

int main(int argc, char** argv)
{
    const std::string out = pom2test::probeOutDir(argc > 2 && std::string(argv[1]) == "--out" ? argv[2] : "") +
                            "/crt_settings_ui";
    std::filesystem::create_directories(out);

    if (!glfwInit()) { std::printf("SKIP: no GLFW\n"); return 77; }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
    GLFWwindow* win = glfwCreateWindow(kW, kH, "crt_settings_ui_probe", nullptr, nullptr);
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

    using M = pom2::crt::Monitor;
    const Scene scenes[] = {
        {"oe_ntsc",       M::CompositeOE,    false, true,  false, false},
        {"oe_ntsc_off",   M::CompositeOE,    false, false, false, false},
        {"oecpu_pal",     M::CompositeOECpu, true,  true,  false, false},
        {"oe_failed",     M::CompositeOE,    false, true,  false, true},
        {"applewin_ntsc", M::AppleWin,       false, true,  false, false},
        {"table_ntsc",    M::ColorNtsc,      false, true,  false, false},
        {"table_pal",     M::ColorNtsc,      true,  true,  false, false},
        {"mono_green",    M::MonoGreen,      false, true,  false, false},
        {"mono_off",      M::MonoGreen,      false, false, false, false},
        {"rgb_card",      M::ChatMauve,      false, true,  true,  false},
    };
    const int w = 420, h = 860;
    int written = 0;
    for (const Scene& s : scenes) {
        pom2::crt::Overrides ov;
        if (s.monitor == M::CompositeOE) {   // two changed controls: the accent
            ov.set(s.monitor, pom2::crt::Field::Scanlines, 0.5f);
            ov.set(s.monitor, pom2::crt::Field::Hue, 0.1f);
        }
        pom2::CrtSettingsView v;
        v.inputs.monitor = s.monitor;
        v.inputs.palEncoder = s.pal;
        v.inputs.rgbCardPlugged = s.card;
        v.inputs.shaderFailed = s.failed;
        v.shaderError = s.failed ? "probe: compile error (simulated)" : "";
        v.overrides = &ov;
        v.params = ov.resolve(s.monitor, pom2::NtscParams{});
        v.crtEffects = s.glass;
        // Two frames: the first lays the window out (ImGui sizes on it).
        for (int frame = 0; frame < 2; ++frame) {
            io.DeltaTime = 1.0f / 60.0f;
            ImGui_ImplOpenGL3_NewFrame();
            ImGui::NewFrame();
            ImGui::SetWindowPos(pom2::kCrtSettingsWindowName, ImVec2(0, 0), ImGuiCond_Always);
            ImGui::SetWindowSize(pom2::kCrtSettingsWindowName,
                                 ImVec2(static_cast<float>(w), static_cast<float>(h)), ImGuiCond_Always);
            bool open = true;
            pom2::renderCrtSettingsWindow(v, &open, pom2::palette());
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
    std::printf("crt_settings_ui_probe: %d PNGs\n", written);
    return written > 0 ? 0 : 1;
}
