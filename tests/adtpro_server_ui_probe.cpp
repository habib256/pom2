// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// adtpro_server_ui_probe — Tools ▸ ADTPro Server (AdtProServer_ImGui) drawn
// off screen and saved as PNGs, one per state a user meets:
//
//   stopped        a real Apple II, a port chosen, nothing started
//   noport         a real Apple II, no serial port on this computer
//   waiting        started, waiting for the Apple II
//   transferring   a disk on its way, with the progress bar and the events
//   error          the port could not be opened
//   iic            a real //c: the other instructions
//   machine        the Apple II in POM2, a Super Serial Card in slot 2
//   machine_noport the Apple II in POM2, a machine with no serial port
//   narrow         "waiting" in a narrow dock
//   narrow_stopped "stopped" in a narrow dock
//   zoom           "transferring" at 150 % interface zoom
//   advanced       every folded part opened
//   eth_stopped / eth_serving / eth_machine     the Ethernet cable: chosen
//                  for the local network, a client connected, and the Apple
//                  II in POM2 on its Uthernet
//   tape_stopped / tape_playing / tape_receiving / tape_silent / tape_machine
//                  the cassette cable: devices listed, a bootstrap file being
//                  played, a disk arriving with the input's level, an input
//                  that delivers only silence, and the Apple II in POM2
//   eth_narrow, tape_narrow    two of those in a narrow dock
//   wide / wide_transferring   a wide window: setup left, the Apple II right
//   task_copy      step 3 showing "Copy to this computer"
//   copied         a disk just copied, an error among the events
//
// The server's state is a stand-in (AdtProServerPanel::setPreview) and so is
// the emulated machine (AdtMachineAccess): no serial port, no socket and no
// sound device is opened, and nothing starts. Not a ctest test: its output is for eyes. `cmake --build
// build --target adtpro_server_ui_probe`, then look in $POM2_PROBE_OUT (or
// $TMPDIR/pom2_probes)/adtpro_server_ui/.

#include "adtpro/AdtProServer_ImGui.h"
#include "Pom2Theme.h"
#include "ProbeOutDir.h"
#include "Settings.h"
#include "UiFonts.h"
#include "Utf8Path.h"

#include "imgui.h"
#include "imgui_internal.h"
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

constexpr int kW = 1100, kH = 2400;
const char* const kWindow = "ADTPro Server###AdtProServer";

class FakeMachine final : public pom2::AdtMachineAccess
{
public:
    std::vector<pom2::AdtMachinePort> list;
    std::vector<pom2::AdtMachineNetCard> cards;
    pom2::AdtMachineLink net, tape;
    bool jacks = true;
    std::vector<pom2::AdtMachinePort> ports() override { return list; }
    bool start(int, const pom2::AdtEngine::Config&, std::string& error) override
    {
        error = "probe: nothing starts";
        return false;
    }
    void stop(int) override {}
    pom2::AdtEngine* engine(int) override { return nullptr; }
    void openSlotConfig() override {}
    std::vector<pom2::AdtMachineNetCard> networkCards() override { return cards; }
    pom2::AdtMachineLink ethernet(int) override { return net; }
    bool startEthernet(int, const pom2::AdtEngine::Config&, std::string&) override { return false; }
    void stopEthernet(int) override {}
    bool hasCassette() override { return jacks; }
    pom2::AdtMachineLink cassette() override { return tape; }
    bool startCassette(const pom2::AdtEngine::Config&, std::string&) override { return false; }
    void stopCassette() override {}
    bool playCassette(const std::vector<uint8_t>&, std::string&) override { return false; }
};

enum class Stage { Stopped, NoPort, Waiting, Transferring, Error, Playing, Silent, FileError, Copied };

struct Scene {
    const char* name;
    const char* target;
    std::vector<pom2::AdtMachinePort> ports;
    Stage stage = Stage::Stopped;
    int   w = 720, h = 1500;
    float zoom = 1.0f;
    bool  iic = false;
    bool  openAll = false;
    const char* cable = "serial";
    bool  reachChosen = true;     ///< Ethernet: "Who may connect" was chosen before
    bool  directCable = false;    ///< Ethernet: only a self-assigned address
    bool  badVolume = false;      ///< Drive 1 is a DOS-order .dsk
    int   task = -1;              ///< step 3's task (-1: as the window picks it)
};

}  // namespace

int main(int argc, char** argv)
{
    const std::string out = pom2test::probeOutDir(argc > 2 && std::string(argv[1]) == "--out" ? argv[2] : "") +
                            "/adtpro_server_ui";
    std::filesystem::create_directories(out);

    if (!glfwInit()) { std::printf("SKIP: no GLFW\n"); return 77; }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
    GLFWwindow* win = glfwCreateWindow(kW, kH, "adtpro_server_ui_probe", nullptr, nullptr);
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

    // A folder with a few disks in it, for step 2's summary.
    const std::filesystem::path folder = pom2::fsPath(out) / "disks";
    std::filesystem::create_directories(folder);
    for (const char* name : {"ADTPRO-2.1.0.DSK", "ADTPRO-2.1.0.PO", "VDRIVE-2.1.0.DSK", "GAMES.DSK",
                             "LETTERS.PO", "notes.txt"})
        if (std::FILE* f = pom2::fopenUtf8(pom2::utf8(folder / name), "wb")) {
            // LETTERS.PO is served as a drive: a real size (280 blocks).
            const std::vector<char> blocks(std::string(name) == "LETTERS.PO" ? 280 * 512 : 0, 0);
            if (!blocks.empty()) std::fwrite(blocks.data(), 1, blocks.size(), f);
            std::fclose(f);
        }
    const std::string work = pom2::utf8(folder / "LETTERS.PO");

    pom2::AdtMachinePort ssc;
    ssc.slot = 2;
    const std::vector<Scene> scenes = {
        {"stopped", "real", {ssc}},
        {"noport", "real", {ssc}, Stage::NoPort},
        {"waiting", "real", {ssc}, Stage::Waiting},
        {"transferring", "real", {ssc}, Stage::Transferring},
        {"error", "real", {ssc}, Stage::Error},
        {"iic", "real", {ssc}, Stage::Stopped, 720, 1500, 1.0f, true},
        {"machine", "machine", {ssc}},
        {"machine_noport", "machine", {}},
        {"narrow", "real", {ssc}, Stage::Waiting, 360, 2300},
        {"narrow_stopped", "real", {ssc}, Stage::Stopped, 360, 2300},
        {"zoom", "real", {ssc}, Stage::Transferring, 1000, 2300, 1.5f},
        {"advanced", "real", {ssc}, Stage::Stopped, 720, 2300, 1.0f, false, true},
        {"eth_stopped", "real", {ssc}, Stage::Stopped, 720, 1500, 1.0f, false, false, "ethernet"},
        {"eth_serving", "real", {ssc}, Stage::Waiting, 720, 1500, 1.0f, false, false, "ethernet"},
        {"eth_machine", "machine", {ssc}, Stage::Waiting, 720, 1500, 1.0f, false, false, "ethernet"},
        {"tape_stopped", "real", {ssc}, Stage::Stopped, 720, 1900, 1.0f, false, false, "cassette"},
        {"tape_playing", "real", {ssc}, Stage::Playing, 720, 1900, 1.0f, false, false, "cassette"},
        {"tape_receiving", "real", {ssc}, Stage::Transferring, 720, 1900, 1.0f, false, false, "cassette"},
        {"tape_silent", "real", {ssc}, Stage::Silent, 720, 1900, 1.0f, false, false, "cassette"},
        {"tape_machine", "machine", {ssc}, Stage::Playing, 720, 1900, 1.0f, false, false, "cassette"},
        {"eth_narrow", "real", {ssc}, Stage::Waiting, 360, 2300, 1.0f, false, false, "ethernet"},
        {"tape_narrow", "real", {ssc}, Stage::Playing, 360, 2390, 1.0f, false, false, "cassette"},
        // The Ethernet cable before "Who may connect" was ever chosen, and
        // with one cable straight to the Apple II (a 169.254 address).
        {"eth_choose", "real", {ssc}, Stage::Stopped, 720, 1500, 1.0f, false, false, "ethernet", false},
        {"eth_direct", "real", {ssc}, Stage::Waiting, 720, 1500, 1.0f, false, false, "ethernet", true, true},
        // A file that cannot be a drive: step 2 says why, Start waits.
        {"bad_volume", "real", {ssc}, Stage::Stopped, 720, 1500, 1.0f, false, false, "serial", true, false, true},
        // A file error at Start: the advice is about the file, not the cable.
        {"error_file", "real", {ssc}, Stage::FileError, 720, 1500},
        // A wide window: steps 1-2 on the left, step 3 on the right.
        {"wide", "real", {ssc}, Stage::Stopped, 1100, 1100},
        {"wide_transferring", "real", {ssc}, Stage::Transferring, 1100, 1100},
        // Step 3's second task, chosen.
        {"task_copy", "real", {ssc}, Stage::Waiting, 720, 1500, 1.0f, false, false, "serial", true, false, false, 1},
        // A disk just copied: said in the bar; the events with their times.
        {"copied", "real", {ssc}, Stage::Copied, 720, 1500, 1.0f, false, true},
    };
    int written = 0;
    for (const Scene& s : scenes) {
        // Each scene as a user first meets it: what an earlier scene opened
        // (a fold, Recent events after an error) is forgotten — the window's
        // and its children's stored state.
        for (ImGuiWindow* w : GImGui->Windows)
            if (std::string(w->Name).find("AdtProServer") != std::string::npos) w->StateStorage.Clear();
        pom2::applyTheme(pom2::UiAccent::Amber, s.zoom, 1.0f);
        pom2::Settings settings;
        settings.setString("adtpro_target", s.target);
        settings.setString("adtpro_cable", s.cable);
        if (s.reachChosen) settings.setBool("adtpro_udp_lan", true);
        settings.setString("adtpro_folder", pom2::utf8(folder));
        settings.setString("adtpro_volume1", s.badVolume ? pom2::utf8(folder / "GAMES.DSK") : work);
        settings.setInt("adtpro_machine_slot", 2);
        settings.setBool("adtpro_real_iic", s.iic);
        pom2::AdtProServerPanel panel(settings);

        pom2::AdtProServerPanel::Preview preview;
        preview.replacePorts = true;
        if (s.stage != Stage::NoPort)
            preview.ports = {{"/dev/cu.usbserial-A10KJ8ZT", "USB Serial adapter (cu.usbserial-A10KJ8ZT)"},
                             {"/dev/cu.Bluetooth-Incoming-Port", "/dev/cu.Bluetooth-Incoming-Port"}};
        const std::string cable = s.cable;
        const bool onMachine = std::string(s.target) == "machine";
        preview.replaceSound = true;
        preview.outputs = {{"MacBook Pro Speakers", false}, {"External Headphones", true}};
        preview.inputs = {{"MacBook Pro Microphone", false}, {"USB Audio CODEC", true}};
        preview.audio.open = true;
        preview.audio.output = "External Headphones";
        preview.audio.input = "USB Audio CODEC";
        preview.udp.bound = true;
        preview.udp.address = "0.0.0.0:6502";
        preview.udp.port = 6502;
        if (s.directCable) preview.directAddresses = {"169.254.87.12"};
        else preview.lanAddresses = {"192.168.1.20"};
        switch (s.stage) {
        case Stage::Stopped:
        case Stage::NoPort:
            break;
        case Stage::Playing:
            preview.state = pom2::AdtHost::State::Serving;
            preview.status.activity = "Waiting for the Apple II";
            preview.audio.playing = true;
            preview.audio.playSeconds = 58.0;
            preview.playTitle = "ProDOS";
            preview.playTotal = 100.0;
            preview.log = {"sound: External Headphones out, USB Audio CODEC in", "playing ProDOS (17128 bytes)"};
            break;
        case Stage::Silent:
            preview.state = pom2::AdtHost::State::Serving;
            preview.status.activity = "Waiting for the Apple II";
            preview.audio.inputSilent = true;
            preview.log = {"the sound input delivers only silence"};
            break;
        case Stage::Waiting:
            preview.state = pom2::AdtHost::State::Serving;
            preview.status.activity = "Waiting for the Apple II";
            preview.log = {"serving on /dev/cu.usbserial-A10KJ8ZT at 115200 baud"};
            if (cable == "ethernet") {
                preview.udp.peer = "192.168.1.37:6502";
                preview.udp.datagramsIn = 212;
                preview.udp.datagramsOut = 212;
                preview.udp.refused = 2;
                preview.log = {"listening on 0.0.0.0:6502 (UDP)", "client 192.168.1.37:6502"};
            }
            break;
        case Stage::Transferring:
            preview.state = pom2::AdtHost::State::Serving;
            preview.status.activity = "Receiving GAMES.DSK";
            preview.status.done = 123;
            preview.status.total = 280;
            preview.status.unit = pom2::AdtEngine::Status::Unit::Blocks;
            preview.status.transfers = 1;
            preview.status.requests = 14;
            preview.status.bytesIn = 81234;
            preview.status.bytesOut = 143360;
            preview.secondsLeft = 71.0;
            preview.audio.level = 0.62f;
            preview.audio.peak = 0.8f;
            preview.audio.carrier = true;
            preview.audio.receiving = true;
            preview.audio.packetsIn = 37;
            preview.audio.packetsOut = 36;
            preview.audio.checksumErrors = 1;
            preview.log = {"serving on /dev/cu.usbserial-A10KJ8ZT at 115200 baud",
                           "Speediboot: sending the loader (87 lines)", "9600 baud for the Speediboot loader",
                           "115200 baud", "Speediboot: sending ProDOS", "Speediboot: sending the ADTPro client",
                           "Sent ADTPRO-2.1.0.DSK (280 blocks)"};
            break;
        case Stage::Copied:
            preview.state = pom2::AdtHost::State::Serving;
            preview.status.activity = "Waiting for the Apple II";
            preview.status.transfers = 1;
            preview.status.requests = 9;
            preview.copiedNote = "Received GAMES.DSK (280 blocks)";
            preview.log = {"serving on /dev/cu.usbserial-A10KJ8ZT at 115200 baud",
                           "cannot read block 12 of LETTERS.PO: the request was given up",
                           "Received GAMES.DSK (280 blocks)"};
            break;
        case Stage::FileError:
            preview.state = pom2::AdtHost::State::Failed;
            preview.error = "Cannot open VSDrive 1: /Users/me/audio input/LETTERS.PO";
            preview.log = {preview.error};
            break;
        case Stage::Error:
            preview.state = pom2::AdtHost::State::Failed;
            preview.error = "cannot open /dev/cu.usbserial-A10KJ8ZT: Resource busy";
            preview.log = {preview.error};
            break;
        }
        preview.openFolds = s.openAll;
        preview.task = s.task;
        panel.setPreview(preview);

        FakeMachine machine;
        machine.list = s.ports;
        machine.cards = {{3, "Uthernet II in slot 3"}};
        machine.net.present = true;
        machine.tape.present = true;
        if (onMachine && s.stage != Stage::Stopped) {
            pom2::AdtMachineLink& link = cable == "ethernet" ? machine.net : machine.tape;
            link.serving = true;
            link.status = preview.status;
            link.folder = pom2::utf8(folder);
            link.volumes[0] = work;
            link.sending = s.stage == Stage::Playing;
            link.sendingFile = link.sending;
            link.sendSeconds = 100.0;
            link.sentSeconds = 42.0;
            link.packetsIn = 12;
            link.packetsOut = 12;
        }
        // Several frames: the first creates the window (it sizes itself on
        // first use), the next ones lay it out at the scene's size.
        for (int frame = 0; frame < 5; ++frame) {
            io.DeltaTime = 1.0f / 60.0f;
            ImGui_ImplOpenGL3_NewFrame();
            ImGui::NewFrame();
            if (frame > 0) {
                ImGui::SetWindowPos(kWindow, ImVec2(0, 0));
                ImGui::SetWindowSize(kWindow, ImVec2(static_cast<float>(s.w), static_cast<float>(s.h)));
            }
            bool open = true;
            panel.render(open, settings, /*readOnly=*/true, machine);
            ImGui::Render();
            glBindFramebuffer(GL_FRAMEBUFFER, fbo);
            glViewport(0, 0, kW, kH);
            glClearColor(0.08f, 0.08f, 0.1f, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        }
        const int w = s.w, h = s.h;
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
    std::printf("adtpro_server_ui_probe: %d PNGs\n", written);
    return written > 0 ? 0 : 1;
}
