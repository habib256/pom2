// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// imagewriter_ui_probe — the ImageWriter window (ImageWriter_ImGui) drawn off
// screen and saved as PNGs, one per state its always-visible status line has
// to name:
//
//   idle            fed by a card, nothing printed yet
//   printing        a job at real speed, the head moving
//   sheet_on_platen a short report left on the platen, then a job's ESC c
//   error_light     DIP SW2-4 closed with no option card
//   deselected      the Apple II's DC3 with switch A-5 open
//   waiting         the serial handshake holding the Apple II
//
// Not a ctest test: its output is for eyes. `cmake --build build --target
// imagewriter_ui_probe`, then look in $POM2_PROBE_OUT (or
// $TMPDIR/pom2_probes)/imagewriter_ui/.

#include "ImageWriter.h"
#include "imagewriter/ImageWriter_ImGui.h"
#include "Pom2Theme.h"
#include "ProbeOutDir.h"
#include "UiFonts.h"

#include "imgui.h"
#include "imgui_internal.h"   // open "Printer settings" for the *_settings scenes
#include "backends/imgui_impl_opengl3.h"

#include <GLFW/glfw3.h>
#include "Pom2GL.h"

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

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace {

constexpr int kW = 1000, kH = 1000;

void send(pom2::ImageWriter& iw, const std::string& s)
{
    iw.printBytes(reinterpret_cast<const uint8_t*>(s.data()), s.size());
}

struct Scene {
    const char* name;
    std::function<void(pom2::ImageWriter&)> setup;
};

}  // namespace

int main(int argc, char** argv)
{
    const std::string out = pom2test::probeOutDir(argc > 2 && std::string(argv[1]) == "--out" ? argv[2] : "") +
                            "/imagewriter_ui";
    std::filesystem::create_directories(out);

    if (!glfwInit()) { std::printf("SKIP: no GLFW\n"); return 77; }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
    GLFWwindow* win = glfwCreateWindow(kW, kH, "imagewriter_ui_probe", nullptr, nullptr);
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

    using IW = pom2::ImageWriter;
    std::vector<Scene> scenes = {
        { "idle", [](IW&) {} },
        { "printing", [](IW& iw) {
              iw.setSpeed(IW::Speed::Draft);
              std::string job;
              for (int i = 1; i <= 60; ++i) job += "LINE " + std::to_string(i) + " the quick brown fox\r\n";
              iw.queueBytes(reinterpret_cast<const uint8_t*>(job.data()), job.size());
              iw.tick(1.5);
          } },
        { "sheet_on_platen", [](IW& iw) {
              send(iw, "SHORT REPORT, NO FORM FEED\r\nTOTAL 42\r\n");
              send(iw, "\x1B" "cNEXT JOB\r\n");
          } },
        { "error_light", [](IW& iw) {
              pom2::ImageWriterDip d;
              d.sw2 |= 0x08;
              iw.setDip(d);
              iw.resetPrinterHard();
          } },
        { "deselected", [](IW& iw) {
              send(iw, std::string("\x1BZ\x10", 3) + std::string(1, '\0') + "PRINTED\r\n\x13");
          } },
        { "waiting", [](IW& iw) {
              iw.setSpeed(IW::Speed::Draft);
              std::string job(2100, 'X');
              iw.queueBytes(reinterpret_cast<const uint8_t*>(job.data()), job.size());
              IW::CableView v;
              v.fed = v.handshakes = v.serial = v.handshakeOn = v.held = true;
              iw.setCableView(v);
          } },
    };

    // The same two states again with "Printer settings" opened: the Select
    // box and "Make the Apple II wait".
    scenes.push_back({ "deselected_settings", scenes[4].setup });
    scenes.push_back({ "waiting_settings", scenes[5].setup });
    // The paper apart from the form (ImageWriter_Paper.cpp): one-inch
    // labels with their tops of form; a reverse feed across a perforation
    // onto the sheet still attached; cut sheets out of paper, with the
    // settings open on the paper kind and Load paper.
    // The remaining states the status line names, so the bar below it is
    // seen saying the same thing: power off, Select off with work queued,
    // the hex dump.
    scenes.push_back({ "power_off", [](IW& iw) { send(iw, "BEFORE\r\n"); iw.setPowered(false); } });
    scenes.push_back({ "select_off_queued", [](IW& iw) {
        iw.setSpeed(IW::Speed::Draft);
        std::string job(300, 'Y');
        iw.queueBytes(reinterpret_cast<const uint8_t*>(job.data()), job.size());
        iw.setOnline(false);
    } });
    scenes.push_back({ "hex_dump", [](IW& iw) {
        iw.powerOn(IW::PowerOnHold::Select);
        send(iw, "\x1B" "cHELLO\r");
    } });
    scenes.push_back({ "labels", [](IW& iw) {
        iw.setAutoFeedMode(IW::AutoFeed::Off);
        send(iw, "\x1B" "H0144");
        for (int k = 1; k <= 8; ++k)
            send(iw, "  LABEL " + std::to_string(k) + "\r\n  1 INFINITE LOOP\r\f");
    } });
    scenes.push_back({ "reverse_across_perforation", [](IW& iw) {
        iw.setAutoFeedMode(IW::AutoFeed::Off);
        for (int k = 1; k <= 66; ++k) send(iw, "LINE " + std::to_string(k) + "\r\n");
        send(iw, "\x1Br\n\n\n\x1B" "K1      REVERSE FED ONTO THE SHEET ABOVE\r\x1B" "K0\x1B" "f\n\n\n\n");
        send(iw, "BACK ON THE NEW SHEET\r\n");
    } });
    scenes.push_back({ "paper_out_settings", [](IW& iw) {
        iw.setAutoFeedMode(IW::AutoFeed::Off);
        iw.setSpeed(IW::Speed::Instant);
        iw.setPaperKind(IW::PaperKind::CutSheet);
        std::string job;
        for (int k = 1; k <= 75; ++k) job += "CUT SHEET LINE " + std::to_string(k) + "\r\n";
        iw.queueBytes(reinterpret_cast<const uint8_t*>(job.data()), job.size());
        iw.tick(1.0);
    } });
    const int h = 980;
    int written = 0;
    for (int w : { 760, 460 })        // the default width, and a narrow one
    for (const Scene& s : scenes) {
        IW iw;
        IW::CableView v;
        v.fed = v.handshakes = v.serial = true;
        iw.setCableView(v);
        s.setup(iw);
        pom2::ImageWriter_ImGui panel;
        const std::string nm = s.name;
        bool handshake = nm.rfind("waiting", 0) == 0;
        const bool openSettings = nm.find("_settings") != std::string::npos;
        panel.setHandshakeControl([&] { return handshake; }, [&](bool b) { handshake = b; });
        pom2::ImageWriter_ImGui::HostInfo host;
        host.haveSource = true;
        host.sourceLabel = "fed by Super Serial (printer port), slot 1";
        host.canSaveFiles = false;
        for (int frame = 0; frame < 3; ++frame) {
            io.DeltaTime = 1.0f / 60.0f;
            ImGui_ImplOpenGL3_NewFrame();
            ImGui::NewFrame();
            if (frame > 0) {
                if (openSettings)
                    if (ImGuiWindow* pw = ImGui::FindWindowByName("###imageWriterPanel"))
                        pw->StateStorage.SetInt(pw->GetID("Printer settings"), 1);
                if (openSettings)
                    if (ImGuiWindow* pw = ImGui::FindWindowByName("###imageWriterPanel"))
                        pw->StateStorage.SetInt(pw->GetID("Print history"), 1);
                ImGui::SetWindowPos("###imageWriterPanel", ImVec2(0, 0), ImGuiCond_Always);
                ImGui::SetWindowSize("###imageWriterPanel",
                                     ImVec2(static_cast<float>(w), static_cast<float>(h)),
                                     ImGuiCond_Always);
            }
            bool open = true;
            panel.render(&open, iw, host);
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
        const std::string path = out + "/" + s.name + (w < 760 ? "_narrow" : "") + ".png";
        stbi_write_png(path.c_str(), w, h, 4, flipped.data(), w * 4);
        std::printf("  wrote %s — \"%s\" / bar \"%s\"\n", path.c_str(),
                    iw.panelStatus(true).c_str(), iw.panelActivity().c_str());
        panel.shutdown();
        ++written;
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(win);
    glfwTerminate();
    std::printf("imagewriter_ui_probe: %d PNGs\n", written);
    return written > 0 ? 0 : 1;
}
