// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// aykeys_ui_probe — Tools ▸ AY Keyboard (aykeys/AyKeysEditor, drawn
// with aykeys/AySynthPanel) rendered off screen and saved as PNGs:
//
//   default_idle     820 x 470 (the window's first size), nothing loaded
//   default_tune     the same, a tune playing and a key held
//   large_tune       1280 x 640, the same state
//   narrow_idle      440 x 780, nothing loaded
//   narrow_tune      440 x 780, a tune playing and a key held
//   short_tune       700 x 300: the panel scrolls above the piano
//   scaled_tune      1280 x 800 at UI scale 1.5
//   default_shapes   820 x 470, Noise and Envelope switched on with the
//                    mouse and the envelope shapes opened (the clicks are
//                    aimed at where those controls sit at that size)
//   default_typed    820 x 470, Envelope on, a right click on the PERIOD
//                    knob: the typed-value popup
//   default_stepped  the same, then three clicks on the popup's "+": it stays
//                    open and reads 403
//   default_failed   820 x 470, a tune playing, then a file that is no tune
//   default_longname 820 x 470, a title longer than the display, scrolling
//   tall_tune        820 x 880: the keys take the height, then INFORMATION
//   scale2_tune      1400 x 900 at UI scale 2
//
// No audio device: the probe calls the engine's render itself, which is all
// the window needs to see registers move. The tune is three seconds of a
// chord it writes as a YM3 file in its output directory.
// Not a ctest test: its output is for eyes. `cmake --build build --target
// aykeys_ui_probe`, run it from the repository root (the UI fonts), then
// look in $POM2_PROBE_OUT (or $TMPDIR/pom2_probes)/aykeys_ui/.

#include "aykeys/AyKeysEditor.h"
#include "aykeys/AyKeysEngine.h"
#include "aykeys/IAyKeysHost.h"
#include "Pom2Theme.h"
#include "ProbeOutDir.h"
#include "UiFonts.h"
#include "Utf8Path.h"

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
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace {

constexpr int kW = 1400, kH = 900;

class ProbeHost final : public aykeys::IAyKeysHost
{
public:
    aykeys::AyKeysEngine& engine() override { return engine_; }
    double mockingboardClockHz() const override { return 1015625.0; }    // a PAL profile's bus clock

private:
    aykeys::AyKeysEngine engine_;
};

/// A YM3: "YM3!" then the fourteen registers, one after the other, a byte a
/// frame each. A C major chord: A fixed level, B with noise, C on the envelope.
std::string writeTune(const std::string& dir)
{
    constexpr int kFrames = 300;
    const uint8_t regs[14] = { 0xDE, 0x01, 0x7B, 0x01, 0x3F, 0x01, 0x0A, 0x28, 0x0D, 0x0A, 0x10, 0x00, 0x04, 0x0E };
    std::vector<uint8_t> ym = { 'Y', 'M', '3', '!' };
    for (int r = 0; r < 14; ++r) ym.insert(ym.end(), kFrames, regs[r]);
    const std::string path = dir + "/Probe Chord.ym";
    if (std::FILE* f = pom2::fopenUtf8(path, "wb")) {
        std::fwrite(ym.data(), 1, ym.size(), f);
        std::fclose(f);
    }
    return path;
}

struct Scene {
    const char* name;
    int w, h;
    bool tune;
    float uiScale;
    std::vector<ImVec2> clicks;      // clicks, one after the other
    int  rightClick = -1;            // which click is a RIGHT click (-1: none)
    bool failed = false;             // then load a file that is no tune
    bool longName = false;           // the tune has a long file name
};

}  // namespace

int main(int argc, char** argv)
{
    const std::string out = pom2test::probeOutDir(argc > 2 && std::string(argv[1]) == "--out" ? argv[2] : "") +
                            "/aykeys_ui";
    std::filesystem::create_directories(pom2::fsPath(out));

    if (!glfwInit()) { std::printf("SKIP: no GLFW\n"); return 77; }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
    GLFWwindow* win = glfwCreateWindow(kW, kH, "aykeys_ui_probe", nullptr, nullptr);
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

    const std::string tunePath = writeTune(out);
    const std::vector<Scene> scenes = {
        {"default_idle", 820, 470, false, 1.0f, {}}, {"default_tune", 820, 470, true, 1.0f, {}},
        {"large_tune", 1280, 640, true, 1.0f, {}},   {"narrow_idle", 440, 780, false, 1.0f, {}},
        {"narrow_tune", 440, 780, true, 1.0f, {}},   {"short_tune", 700, 300, true, 1.0f, {}},
        {"scaled_tune", 1280, 800, true, 1.5f, {}},
        {"default_shapes", 820, 470, true, 1.0f, {ImVec2(231, 195), ImVec2(269, 195), ImVec2(524, 190)}},
        {"default_typed", 820, 470, true, 1.0f, {ImVec2(269, 195), ImVec2(470, 190)}, 1},
        {"default_stepped", 820, 470, true, 1.0f,
         {ImVec2(269, 195), ImVec2(470, 190), ImVec2(581, 229), ImVec2(581, 229), ImVec2(581, 229)}, 1},
        {"default_failed", 820, 470, true, 1.0f, {}, -1, true},
        {"default_longname", 820, 470, true, 1.0f, {}, -1, false, true},
        {"tall_tune", 820, 880, true, 1.0f, {}},
        {"scale2_tune", 1400, 900, true, 2.0f, {}},
    };
    // The same tune under a name too long for the display, and a file that
    // is not a tune.
    const std::string longPath = out + "/The Probe's Slow March of the Seven Segments (extended club mix).ym";
    const std::string badPath = out + "/Not A Tune.ym";
    {
        std::error_code ec;
        std::filesystem::copy_file(pom2::fsPath(tunePath), pom2::fsPath(longPath),
                                   std::filesystem::copy_options::overwrite_existing, ec);
        if (std::FILE* f = pom2::fopenUtf8(badPath, "wb")) {
            std::fputs("this is not an AY tune at all", f);
            std::fclose(f);
        }
    }
    std::vector<float> left(4096), right(4096);
    int written = 0;
    for (const Scene& s : scenes) {
        pom2::applyTheme(pom2::UiAccent::Amber, s.uiScale, 1.0f);
        ProbeHost host;
        host.engine().setSampleRate(44100);
        auto editor = std::make_unique<aykeys::AyKeysEditor>(&host);
        const auto pump = [&](int buffers) {
            for (int i = 0; i < buffers; ++i) host.engine().render(left.data(), right.data(), 4096);
        };
        if (s.tune) {
            editor->loadFile(s.longName ? longPath : tunePath);
            pump(14);                                   // about 1.3 s into the tune
            if (s.failed) editor->loadFile(badPath);
        }
        // Frames: the first lays the window out and takes the focus; a PC
        // key then goes down (the piano's F, two octaves up the view), the
        // engine publishes what it received, and the last frame shows it.
        // Then the scene's clicks: three frames each (move, press, release).
        const int clickFrames = static_cast<int>(s.clicks.size()) * 3;
        io.AddMousePosEvent(-1.0f, -1.0f);
        // Before all that, three frames click on the title bar: a popup the
        // scene before left open goes (the ImGui context is one for all).
        for (int frame = -3; frame < 6 + clickFrames; ++frame) {
            if (frame == -3) io.AddMousePosEvent(static_cast<float>(s.w) * 0.5f, 6.0f);
            if (frame == -2 || frame == -1) io.AddMouseButtonEvent(0, frame == -2);
            if (frame == 0) io.AddMousePosEvent(-1.0f, -1.0f);
            // One long frame: a title that scrolls is caught under way, an
            // error past its first flashes.
            io.DeltaTime = frame == 3 ? 6.0f : 1.0f / 60.0f;
            if (s.tune && frame == 2) io.AddKeyEvent(ImGuiKey_R, true);
            if (frame >= 4 && frame < 4 + clickFrames) {
                const std::size_t click = static_cast<std::size_t>(frame - 4) / 3;
                const ImVec2 at = s.clicks[click];
                const int step = (frame - 4) % 3;
                const int button = static_cast<int>(click) == s.rightClick ? 1 : 0;
                if (step == 0) io.AddMousePosEvent(at.x, at.y);
                else           io.AddMouseButtonEvent(button, step == 1);
            }
            ImGui_ImplOpenGL3_NewFrame();
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(static_cast<float>(s.w), static_cast<float>(s.h)), ImGuiCond_Always);
            if (ImGui::Begin("AY Keyboard", nullptr, ImGuiWindowFlags_NoCollapse)) editor->render();
            ImGui::End();
            ImGui::Render();
            glBindFramebuffer(GL_FRAMEBUFFER, fbo);
            glViewport(0, 0, kW, kH);
            glClearColor(0.08f, 0.08f, 0.1f, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            pump(1);
        }
        std::vector<uint8_t> px(static_cast<std::size_t>(kW) * kH * 4);
        glReadPixels(0, 0, kW, kH, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        std::vector<uint8_t> flipped(static_cast<std::size_t>(s.w) * s.h * 4);
        for (int y = 0; y < s.h; ++y)
            std::copy_n(&px[static_cast<std::size_t>(kH - 1 - y) * kW * 4], s.w * 4,
                        &flipped[static_cast<std::size_t>(y) * s.w * 4]);
        const std::string path = out + "/" + s.name + ".png";
        stbi_write_png(path.c_str(), s.w, s.h, 4, flipped.data(), s.w * 4);
        std::printf("  wrote %s\n", path.c_str());
        ++written;
        io.AddKeyEvent(ImGuiKey_R, false);
        editor.reset();
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(win);
    glfwTerminate();
    std::printf("aykeys_ui_probe: %d PNGs\n", written);
    return written > 0 ? 0 : 1;
}
