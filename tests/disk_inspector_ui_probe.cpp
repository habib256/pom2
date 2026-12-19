// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// disk_inspector_ui_probe — the Disk Inspector WINDOW (DiskInspector_ImGui),
// drawn off screen over real machines and saved as PNGs:
//
//   dix_*        a //e, `smartport35` in slot 5 built by SlotCardFactory,
//                DIX restored on unit 1 as a launch restores it, running:
//                both sides, the derived head, the trail; compare mode in a
//                narrow window (the sides stack).
//   hdv_*        a //e booting ProDOS from an HDV mounted through
//                StorageCoordinator: the block map.
//   floppy_*     a //e booting a 5.25" ProDOS disk: one disc, head, trail.
//   follow_*     the 5.25" boot disk in slot 6 and the HDV in slot 5:
//                "Drive in use" from the floppy to the hard disk.
//   iicplus_*    a //c Plus booting its internal Sony drive: both sides, the
//                mechanism's head on one of them.
//
// Not a ctest test: it needs a GL context and test media, and its output is
// for eyes. `make disk_inspector_ui_probe`, then look in
// $POM2_PROBE_OUT (or $TMPDIR/pom2_probes)/disk_inspector_ui/.

#include "Pom2DiskInspector.h"
#include "DiskIICard.h"
#include "Disk35Image.h"
#include "DiskInspectorDevices.h"
#include "diskinspector/DiskInspector_ImGui.h"
#include "EmulationController.h"
#include "M6502.h"
#include "Memory.h"
#include "Pom2Theme.h"
#include "ProbeOutDir.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "SlotCardFactory.h"
#include "SmartPortCard.h"
#include "SmartPortUnit.h"
#include "Block512Backing.h"
#include "StorageCoordinator.h"
#include "SystemProfile.h"
#include "TestTempPath.h"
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
#include <memory>
#include <string>
#include <vector>

namespace {

constexpr int kW = 1100, kH = 1000;
using pom2::SystemProfile;

bool configure(EmulationController& controller, SystemProfile profile)
{
    const auto& cfg = pom2::profileConfig(profile);
    const auto rom = pom2::findFirstResource(cfg.romProbeOrder);
    if (rom.empty()) return false;
    controller.memory().setIIEMode(cfg.iieMode);
    controller.cpu().setCpuMode(cfg.defaultCpu);
    controller.setVideoStandard(cfg.videoStandard);
    return controller.memory().loadAppleIIRom(rom.c_str(), cfg.noPhysicalSlots);
}

/// Every scratch copy, removed when main ends (with any sibling a mount left
/// beside it). Declared before any machine, so every machine — and the
/// write-back its cards do at destruction — is gone first.
struct TempCopies {
    std::vector<std::filesystem::path> paths;
    TempCopies() = default;
    TempCopies(const TempCopies&) = delete;
    TempCopies& operator=(const TempCopies&) = delete;
    ~TempCopies()
    {
        for (const auto& p : paths) {
            std::error_code ec;
            const std::string name = p.filename().string();
            for (const auto& e : std::filesystem::directory_iterator(p.parent_path(), ec))
                if (e.path().filename().string().rfind(name, 0) == 0) std::filesystem::remove(e.path(), ec);
        }
    }
};

std::string copyOf(TempCopies& temps, const std::string& resource, const char* leaf)
{
    const auto from = pom2::findResource(resource);
    if (from.empty()) return {};
    const auto to = pom2test::tempPath(leaf);
    temps.paths.emplace_back(to);
    std::error_code ec;
    std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, ec);
    return ec ? std::string() : to;
}

bool plug(EmulationController& controller, const char* key, int slot, SystemProfile profile)
{
    pom2::SlotCardFactory factory;
    const auto& cfg = pom2::profileConfig(profile);
    auto made = factory.create({key, slot, cfg.defaultCpu == M6502::CpuMode::CMOS, profile});
    if (!made) return false;
    if (auto* disk = dynamic_cast<DiskIICard*>(made.card.get())) {
        disk->setCpu(&controller.cpu());
        disk->setIWM(&controller.iwm());
    }
    controller.memory().slotBus().plug(slot, std::move(made.card));
    return true;
}

struct Gl {
    GLFWwindow* win = nullptr;
    GLuint fbo = 0, tex = 0;
};

}  // namespace

int main(int argc, char** argv)
{
    TempCopies temps;
    const std::string out = pom2test::probeOutDir(argc > 2 && std::string(argv[1]) == "--out" ? argv[2] : "") +
                            "/disk_inspector_ui";
    std::filesystem::create_directories(out);

    if (!glfwInit()) { std::printf("SKIP: no GLFW\n"); return 77; }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
    Gl gl;
    gl.win = glfwCreateWindow(kW, kH, "disk_inspector_ui_probe", nullptr, nullptr);
    if (!gl.win) { std::printf("SKIP: no GL context\n"); glfwTerminate(); return 77; }
    glfwMakeContextCurrent(gl.win);
    glGenFramebuffers(1, &gl.fbo);
    glGenTextures(1, &gl.tex);
    glBindTexture(GL_TEXTURE_2D, gl.tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kW, kH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindFramebuffer(GL_FRAMEBUFFER, gl.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl.tex, 0);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(kW, kH);
    io.DisplayFramebufferScale = ImVec2(1, 1);
    pom2::applyTheme(pom2::UiAccent::Amber, 1.0f, 1.0f);
    pom2::setMonoFont(pom2::loadUiFonts(io));
    ImGui_ImplOpenGL3_Init("#version 150");

    int written = 0;
    // One frame of the window over `ctrl`, `w` x `h`, saved when `shot`.
    auto draw = [&](pom2::DiskInspectorWindow& inspector, EmulationController& ctrl, int w, int h,
                    const char* shot, ImVec2 mouse = ImVec2(-1, -1)) {
        io.DeltaTime = 1.0f / 60.0f;
        io.AddMousePosEvent(mouse.x, mouse.y);
        ImGui_ImplOpenGL3_NewFrame();
        ImGui::NewFrame();
        ImGui::SetWindowPos("Disk Inspector", ImVec2(0, 0), ImGuiCond_Always);
        ImGui::SetWindowSize("Disk Inspector", ImVec2(static_cast<float>(w), static_cast<float>(h)),
                             ImGuiCond_Always);
        bool open = true;
        inspector.render(pom2::diskInspectorHost(ctrl), open);
        ImGui::Render();
        glBindFramebuffer(GL_FRAMEBUFFER, gl.fbo);
        glViewport(0, 0, kW, kH);
        glClearColor(0.08f, 0.08f, 0.1f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        if (!shot) return;
        std::vector<uint8_t> px(static_cast<std::size_t>(kW) * kH * 4);
        glReadPixels(0, 0, kW, kH, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        std::vector<uint8_t> flipped(static_cast<std::size_t>(w) * h * 4);
        for (int y = 0; y < h; ++y)
            std::copy_n(&px[static_cast<std::size_t>(kH - 1 - y) * kW * 4], w * 4,
                        &flipped[static_cast<std::size_t>(y) * w * 4]);
        const std::string path = out + "/" + shot + ".png";
        stbi_write_png(path.c_str(), w, h, 4, flipped.data(), w * 4);
        std::printf("  wrote %s\n", path.c_str());
        ++written;
    };
    // Run `frames` window frames, drawing the window after each (it is the
    // window that gives the trails their clock, as in the app), with the
    // app's disk turbo: MainWindow::updateAutoTurbo's rule and budget.
    auto run = [&](pom2::DiskInspectorWindow& inspector, EmulationController& ctrl, int frames, int w, int h) {
        for (int f = 0; f < frames; ++f) {
            bool busy = false;
            {
                auto st = ctrl.lockState();
                auto& bus = st.memory().slotBus();
                for (int slot = 0; slot < 8; ++slot) {
                    SlotPeripheral* p = bus.peripheral(slot);
                    if (!p) continue;
                    if (auto* disk = dynamic_cast<DiskIICard*>(p)) busy |= disk->isMotorOn();
                    if (auto* sp = dynamic_cast<pom2::SmartPortCard*>(p)) {
                        for (std::size_t u = 0; u < pom2::SmartPortCard::kMaxUnits; ++u)
                            if (auto* unit = sp->unit(u)) { unit->tickActivityDecay(); busy |= unit->isBusy(); }
                    } else {
                        for (auto* b : p->blockBackings())
                            if (b) { b->tickActivityDecay(); busy |= b->isBusy(); }
                    }
                }
            }
            if (busy && !ctrl.turboOverrideActive()) ctrl.setTurboOverride(1'000'000);
            if (!busy && ctrl.turboOverrideActive()) ctrl.clearTurboOverride();
            ctrl.tickFrame();
            draw(inspector, ctrl, w, h, nullptr);
        }
    };

    pom2::Settings settings;
    settings.setReadOnly(true);
    pom2::StorageCoordinator storage;

    // --surface PATH: a 5.25" image's surface in the "Formats" picture
    // (DiskFormatMap.h), what a stock RWTS would read in the density colours,
    // the rest in orange and red.
    if (argc > 2 && std::string(argv[1]) == "--surface") {
        auto ctrl = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
        if (plug(*ctrl, "diskii", 6, SystemProfile::AppleIIe)) {
            auto* disk = dynamic_cast<DiskIICard*>(ctrl->memory().slotBus().peripheral(6));
            if (disk && disk->insertDisk(0, argv[2])) {
                pom2::DiskInspectorWindow inspector;
                inspector.inspect(12);
                draw(inspector, *ctrl, 680, 760, nullptr);
                draw(inspector, *ctrl, 680, 760, "surface_formats");
                draw(inspector, *ctrl, 680, 760, nullptr, ImVec2(250, 160));   // hover takes a frame
                draw(inspector, *ctrl, 680, 760, "surface_formats_hover", ImVec2(250, 160));
                draw(inspector, *ctrl, 420, 760, nullptr);
                draw(inspector, *ctrl, 420, 760, "surface_narrow");
                draw(inspector, *ctrl, 950, 760, nullptr);
                draw(inspector, *ctrl, 950, 760, "surface_wide");
                draw(inspector, *ctrl, 950, 950, nullptr);
                draw(inspector, *ctrl, 950, 950, "surface_tall");
            }
        }
        ImGui_ImplOpenGL3_Shutdown();
        ImGui::DestroyContext();
        glfwDestroyWindow(gl.win);
        glfwTerminate();
        return written > 0 ? 0 : 1;
    }

    if (argc > 2 && std::string(argv[1]) == "--flux") {
        auto ctrl = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
        if (plug(*ctrl, "diskii", 6, SystemProfile::AppleIIe)) {
            auto* disk = dynamic_cast<DiskIICard*>(ctrl->memory().slotBus().peripheral(6));
            if (disk && disk->insertDisk(0, argv[2])) {
                pom2::DiskInspectorWindow inspector;
                inspector.inspect(12);
                inspector.setTiming(true);
                draw(inspector, *ctrl, 680, 440, nullptr);
                draw(inspector, *ctrl, 680, 440, "flux_timing");
                draw(inspector, *ctrl, 400, 440, nullptr);
                draw(inspector, *ctrl, 400, 440, "flux_timing_narrow");
            }
        }
        ImGui_ImplOpenGL3_Shutdown();
        ImGui::DestroyContext();
        glfwDestroyWindow(gl.win);
        glfwTerminate();
        return written > 0 ? 0 : 1;
    }

    // ── DIX on the HLE SmartPort card ───────────────────────────────────
    if (const auto dix = copyOf(temps, "disks_3.5/DIX-fix.po", "pom2_probe_dix.po"); !dix.empty()) {
        EmulationController ctrl;
        // The owner's machine: a //e with a Mockingboard in slot 2 (DIX waits
        // for one) and the HLE SmartPort card in slot 5.
        if (configure(ctrl, SystemProfile::AppleIIePAL) &&
            plug(ctrl, "mockingboard", 2, SystemProfile::AppleIIePAL) &&
            plug(ctrl, "smartport35", 5, SystemProfile::AppleIIePAL)) {
            pom2::Settings s;
            s.setReadOnly(true);
            s.setString("smartport_slot5_unit0_type", "35");
            s.setString("smartport_slot5_unit0_path", dix);
            (void)storage.restoreMediaFromSettings(ctrl.memory().slotBus(), s);
            pom2::DiskInspectorWindow inspector;
            ctrl.coldBoot();
            ctrl.setMode(EmulationController::Mode::Running);
            for (int sec = 1; sec <= 6; ++sec) {
                run(inspector, ctrl, 60, 720, 620);
                const std::string name = "dix_" + std::to_string(sec) + "s";
                draw(inspector, ctrl, 720, 620, name.c_str());
            }
            run(inspector, ctrl, 6 * 60, 720, 620);
            draw(inspector, ctrl, 720, 620, "dix_12s");
            draw(inspector, ctrl, 720, 620, nullptr, ImVec2(560, 160));   // hover takes a frame
            draw(inspector, ctrl, 720, 620, "dix_12s_hover_side1", ImVec2(560, 160));
            draw(inspector, ctrl, 420, 900, "dix_narrow");
            draw(inspector, ctrl, 1000, 900, nullptr);
            draw(inspector, ctrl, 1000, 900, "dix_large");
            pom2::DiskInspectorWindow flux;   // "Contents" unticked
            flux.setContents(false);
            run(flux, ctrl, 40, 720, 620);
            draw(flux, ctrl, 720, 620, "dix_flux");
            draw(flux, ctrl, 720, 620, nullptr, ImVec2(400, 100));
            draw(flux, ctrl, 720, 620, "dix_flux_hover", ImVec2(400, 100));
        }
    } else {
        std::printf("  (no disks_3.5/DIX-fix.po: DIX shots skipped)\n");
    }

    const auto hdv = copyOf(temps, "hdv/A2DeskTop-GIST.hdv", "pom2_probe.hdv");
    const auto floppy = copyOf(temps, "disks_5.4/dsk/ProDOS_2_4_3.po", "pom2_probe_prodos.po");

    // ── ProDOS from an HDV ──────────────────────────────────────────────
    if (!hdv.empty()) {
        EmulationController ctrl;
        if (configure(ctrl, SystemProfile::AppleIIe) && plug(ctrl, "hdv", 7, SystemProfile::AppleIIe) &&
            storage.mountMediaBay(ctrl, settings, 7, 0, hdv).ok) {
            pom2::DiskInspectorWindow inspector;
            ctrl.coldBoot();
            ctrl.setMode(EmulationController::Mode::Running);
            draw(inspector, ctrl, 720, 620, "hdv_0s");
            run(inspector, ctrl, 3 * 60, 720, 620);
            draw(inspector, ctrl, 720, 620, "hdv_3s");
            run(inspector, ctrl, 5 * 60, 720, 620);
            draw(inspector, ctrl, 720, 620, "hdv_8s");
            draw(inspector, ctrl, 720, 620, nullptr, ImVec2(120, 45));   // hover takes a frame
            draw(inspector, ctrl, 720, 620, "hdv_8s_hover", ImVec2(120, 45));
            draw(inspector, ctrl, 1000, 980, nullptr);
            draw(inspector, ctrl, 1000, 980, "hdv_large");
            draw(inspector, ctrl, 360, 760, nullptr);
            draw(inspector, ctrl, 360, 760, "hdv_narrow");
            // The fade slider at its longest: 8 s after the boot its reads show.
            inspector.setFadeSeconds(60.0f);
            draw(inspector, ctrl, 720, 620, "hdv_8s_fade60");
        }
    }

    // ── A 5.25" ProDOS boot ────────────────────────────────────────────
    if (!floppy.empty()) {
        EmulationController ctrl;
        if (configure(ctrl, SystemProfile::AppleIIe) && plug(ctrl, "diskii", 6, SystemProfile::AppleIIe)) {
            {
                auto state = ctrl.lockState();
                auto* card = dynamic_cast<DiskIICard*>(state.memory().slotBus().peripheral(6));
                if (card) (void)card->insertDisk(0, floppy);
            }
            pom2::DiskInspectorWindow inspector;
            ctrl.coldBoot();
            ctrl.setMode(EmulationController::Mode::Running);
            run(inspector, ctrl, 2 * 60, 720, 760);
            draw(inspector, ctrl, 720, 760, "floppy_2s");
        }
    }

    // ── Drive in use: the boot floppy, then the hard disk ──────────────
    if (!floppy.empty() && !hdv.empty()) {
        EmulationController ctrl;
        if (configure(ctrl, SystemProfile::AppleIIe) && plug(ctrl, "diskii", 6, SystemProfile::AppleIIe) &&
            plug(ctrl, "hdv", 5, SystemProfile::AppleIIe) &&
            storage.mountMediaBay(ctrl, settings, 5, 0, hdv).ok) {
            {
                auto state = ctrl.lockState();
                auto* card = dynamic_cast<DiskIICard*>(state.memory().slotBus().peripheral(6));
                if (card) (void)card->insertDisk(0, floppy);
            }
            pom2::DiskInspectorWindow inspector;
            ctrl.coldBoot();
            ctrl.setMode(EmulationController::Mode::Running);
            for (int s = 1; s <= 12; ++s) {
                run(inspector, ctrl, 60, 720, 760);
                // ProDOS 2.4.3 boots to Bitsy Bye on the floppy; TAB moves
                // it to the next volume, the hard disk, which it then reads.
                if (s == 5) { auto st = ctrl.lockState(); st.memory().queueKey(0x09); }
                const std::string name = "follow_" + std::to_string(s) + "s";
                draw(inspector, ctrl, 720, 760, name.c_str());
            }
        }
    }

    // ── //c Plus internal Sony ─────────────────────────────────────────
    if (const auto disk = copyOf(temps, "disks_3.5/A2DeskTop-1.5-en_800k.2mg", "pom2_probe_iicp.2mg"); !disk.empty()) {
        EmulationController ctrl;
        if (configure(ctrl, SystemProfile::AppleIIcPlus) && plug(ctrl, "diskii", 6, SystemProfile::AppleIIcPlus) &&
            ctrl.mount35(0, disk)) {
            pom2::DiskInspectorWindow inspector;
            ctrl.coldBoot();
            ctrl.setMode(EmulationController::Mode::Running);
            run(inspector, ctrl, 10 * 60, 720, 620);
            draw(inspector, ctrl, 720, 620, "iicplus_10s");
            run(inspector, ctrl, 10 * 60, 720, 620);
            draw(inspector, ctrl, 720, 620, "iicplus_20s");
            draw(inspector, ctrl, 720, 620, nullptr, ImVec2(215, 110));
            draw(inspector, ctrl, 720, 620, "iicplus_hover", ImVec2(215, 110));
            // The two physical sides still fit beside or below each other.
            draw(inspector, ctrl, 560, 900, nullptr);
            draw(inspector, ctrl, 560, 900, "iicplus_narrow");
        }
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(gl.win);
    glfwTerminate();
    std::printf("disk_inspector_ui_probe: %d PNG(s) in %s\n", written, out.c_str());
    return written > 0 ? 0 : 1;
}
