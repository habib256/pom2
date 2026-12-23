// SPDX-License-Identifier: GPL-3.0-or-later
#include "ToolGraphics.h"
#include "Pom2Theme.h"
#include "commandpalette/CommandPalette_ImGui.h"
#include "joystickpanel/JoystickPanel_ImGui.h"
#include "crtsettings/CrtSettings_ImGui.h"
#include "cassettedeck/CassetteDeck_ImGui.h"
#include "DiskSurfaceMap.h"
#include "basiclisting/BasicListing.h"
#include "disklibrary/DiskLibrary_ImGui.h"
#include "diskinspector/DiskInspector_ImGui.h"
#include "memoryviewer/MemoryViewer_ImGui.h"
#include "screeninspector/ScreenInspector_ImGui.h"
#include "screeninspector/ScreenInspectorHost.h"
#include "imagewriter/ImageWriter_ImGui.h"
#include "imgui.h"
#include "HoverFocus.h"
#include "RecentDisksMenu.h"
#include <algorithm>
#include <array>
#include <iostream>

namespace pom2::toolgraphics {
unsigned live = 0, serial = 0;
void uploadRgba(unsigned& id, const void*, int, int, bool, bool, bool)
{
    if (!id) { id = ++serial; ++live; }
}
void release(unsigned& id)
{
    if (id) { id = 0; --live; }
}
}

namespace {
struct Screen final : pom2::ScreenInspectorHost {
    int captures = 0;
    void capture(std::vector<uint32_t>& pixels) override {
        ++captures;
        w = 280;
        h = 192;
        pixels.assign(w * h, 0xff000000);
    }
    State at(int, int) const override { return {}; }
    bool splitInside(int) const override { return false; }
    std::array<bool,40> splitColumns(int) const override { return {}; }
    void setBeamView(bool on) override { beamView = on; }
    void runToBeam(int, int) override {}
    uint8_t fetchedByte(int, uint16_t, bool) override { return 0; }
    std::string savePages() override { return {}; }
    std::vector<Switch> switches(std::vector<uint8_t>&, pom2::Cpu6502Set&) override { return {}; }
};

// Click the second header button (New) on a fresh deck. The host must
// receive both operations in order, and only on the release frame.
bool newCassette()
{
    using Deck = pom2::CassetteDeck_ImGui;
    Deck deck;
    bool open = true;
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(78, 50);
    for (int i = 0; i < 4; ++i) {
        if (i == 1 || i == 2) io.AddMouseButtonEvent(0, i == 1);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({440, 720});
        const auto result = deck.render("Test deck", open, {}, io.DeltaTime);
        ImGui::Render();
        if (i == 2) {
            if (result.commands.size() != 2 ||
                result.commands[0].kind != Deck::Command::Eject ||
                result.commands[1].kind != Deck::Command::ClearCapture) return false;
        } else if (!result.commands.empty()) return false;
    }
    return true;
}

bool paletteKeys()
{
    pom2::CommandPalette_ImGui palette;
    palette.open();
    auto& io = ImGui::GetIO();
    const auto frame = [&]() {
        ImGui::NewFrame();
        palette.setCommands({{"disabled", "Unavailable", "Tools", "", false, false},
                             {"disk", "Disk Commander", "Tools", "", true, false}});
        const auto result = palette.render(pom2::Palette{});
        ImGui::Render();
        return result;
    };
    frame();
    frame();
    io.AddKeyEvent(ImGuiKey_Enter, true);
    if (frame().executed || !palette.isOpen()) return false;
    io.AddKeyEvent(ImGuiKey_Enter, false);
    frame();
    io.AddKeyEvent(ImGuiKey_DownArrow, true);
    frame();
    io.AddKeyEvent(ImGuiKey_DownArrow, false);
    frame();
    io.AddKeyEvent(ImGuiKey_Enter, true);
    const auto picked = frame();
    io.AddKeyEvent(ImGuiKey_Enter, false);
    if (!picked.executed || picked.commandId != "disk" || palette.isOpen()) return false;
    palette.open();
    frame();
    frame();
    io.AddKeyEvent(ImGuiKey_Escape, true);
    const auto cancelled = frame();
    io.AddKeyEvent(ImGuiKey_Escape, false);
    return !palette.isOpen() && !cancelled.executed;
}

// Typing ranks a new list: Enter runs its best match, not the row the
// selection had reached in the list before.
bool paletteQueryResetsSelection()
{
    pom2::CommandPalette_ImGui palette;
    palette.open();
    auto& io = ImGui::GetIO();
    const auto frame = [&]() {
        ImGui::NewFrame();
        palette.setCommands({{"one", "Mouse card", "Tools", "", true, false},
                             {"two", "Memory map", "Tools", "", true, false},
                             {"three", "Mute", "Tools", "", true, false}});
        const auto result = palette.render(pom2::Palette{});
        ImGui::Render();
        return result;
    };
    frame();
    frame();
    for (int i = 0; i < 2; ++i) {
        io.AddKeyEvent(ImGuiKey_DownArrow, true);
        frame();
        io.AddKeyEvent(ImGuiKey_DownArrow, false);
        frame();
    }
    io.AddInputCharacter('m');   // all three still match, in the same order
    frame();
    frame();
    io.AddKeyEvent(ImGuiKey_Enter, true);
    const auto picked = frame();
    io.AddKeyEvent(ImGuiKey_Enter, false);
    return picked.executed && picked.commandId == "one";
}

bool run()
{
    using namespace pom2;
    std::array<uint8_t,65536> ram{};
    const auto peek = [&](uint16_t address) { return ram[address]; };
    if (!readBasicListing(peek).text.empty()) return false;
    const uint8_t program[] = {11,8,10,0,0xba,34,72,73,34,0,0,0};
    std::copy(std::begin(program), std::end(program), ram.begin()+0x801);
    ram[0x67] = 1; ram[0x68] = 8; ram[0x69] = 13; ram[0x6a] = 8;
    if (readBasicListing(peek).text.find("HI") == std::string::npos) return false;

    // With no Applesoft program, follow Integer BASIC's PP/HIMEM chain.
    ram.fill(0);
    ram[0xcb] = 0x20;
    ram[0x4c] = 5;
    ram[0x4d] = 0x20;
    const uint8_t integer[] = {5,10,0,0x61,1};
    std::copy(std::begin(integer), std::end(integer), ram.begin()+0x2000);
    if (readBasicListing(peek).text != "10 PRINT\n") return false;
    ram[0x2000] = 6;
    if (!readBasicListing(peek).text.empty()) return false;

    DiskLibraryHost libraryHost;
    int scans = 0;
    libraryHost.roots = [&] { ++scans; return DiskLibraryHost::Roots{}; };
    libraryHost.classify = [](const auto&) { return DiskSlotClass::Unknown; };
    libraryHost.accepts = [](auto,auto) { return false; };
    libraryHost.favouriteColour = libraryHost.mountedColour = [] { return 0xffffffffu; };
    DiskLibrary_ImGui library(libraryHost);
    inspector::Host drives;
    int reads = 0, stops = 0, surfaces = 0;
    drives.gather = [&](DiskInspectorPane& pane, bool, uint32_t& now) {
        now = ++reads;
        pane.observing = true;
        inspector::DriveView drive;
        drive.id = 1;
        drive.loaded = true;
        drive.label = "Synthetic drive";
        drive.mountId = reads;
        return std::vector<inspector::DriveView>{drive};
    };
    drives.readSurface = [&](DiskInspectorPane& pane, const inspector::DriveView&) {
        ++surfaces;
        pane.trackStep = 4;
        pane.counts.assign(DiskImage::kTracks * surface::bins, 12);
        pane.formats.resize(pane.counts.size());
    };
    drives.stopObserving = [&] { ++stops; };
    DiskInspectorWindow inspector;
    MemoryViewerFrame snapshot;
    snapshot.cpu.assign(ram.begin(),ram.end());
    snapshot.valid = true;
    MemoryViewer_ImGui viewer;
    Screen screen;
    ScreenInspector_ImGui scope;
    JoystickPanel_ImGui joystick;
    JoystickPanel_ImGui::Snapshot pad;
    pad.hosts.emplace_back();
    pad.hosts.front().index = 0;
    pad.hosts.front().name = "Synthetic pad";
    pad.hostIdx = 0;
    pad.source[0] = JoystickInput::SrcTriggerL;
    crt::Overrides glass;
    CrtSettingsView crtView;
    crtView.inputs.monitor = crt::Monitor::CompositeOE;
    crtView.overrides = &glass;
    crtView.params = glass.resolve(crtView.inputs.monitor, NtscParams{});
    CassetteDeck_ImGui deck;
    ImageWriter printer;
    ImageWriter_ImGui tray;
    for (int i = 0; i < 3; ++i) {
        ImGui::NewFrame();
        bool open = true;
        if (!deck.render("Cassette Deck", open, {}, 1.0f / 60).commands.empty()) return false;
        const auto controls = joystick.render("Joystick", open, pad);
        if (controls.changed || controls.source != pad.source || controls.hostIdx != pad.hostIdx)
            return false;
        renderCrtSettingsWindow(crtView, &open, Palette{});
        if (crtView.paramsChanged || crtView.crossColourChanged || crtView.palMonitorChanged)
            return false;
        library.render("Library",open,{},{});
        bool inspect = i < 2;
        inspector.render(drives,inspect);
        if (ImGui::Begin("Memory")) viewer.render(snapshot,{});
        ImGui::End();
        screen.frameLines = i == 2 ? 312 : 262;
        screen.edges = {{24, {true,false,false,false,false,false,false}, "TEXT"},
                        {65 * 192, {false,false,true,true,false,false,false}, "PAGE2"}};
        scope.setView(static_cast<ScreenInspector_ImGui::View>(i));
        scope.render(screen,&open,{},{},{});
        tray.render(&open,printer,{});
        ImGui::Render();
        if (!ImGui::GetDrawData()->TotalVtxCount && i) return false;
    }
    inspector.releaseTextures();
    scope.releaseTexture();
    tray.shutdown();
    return scans && reads == 2 && surfaces == 2 && stops == 1 && screen.captures == 3 && toolgraphics::serial >= 2;
}
}

static bool recentDisks()
{
    const std::vector<std::string> disks{"/work/title.dsk", "/backup/title.dsk"};
    auto& io = ImGui::GetIO();
    auto tick = [&](bool show) {
        ImGui::NewFrame();
        std::string chosen;
        if (ImGui::BeginMainMenuBar()) {
            if (show) ImGui::OpenPopup("File");
            if (ImGui::BeginMenu("File")) {
                if (show) ImGui::OpenPopup(pom2::kRecentDisksMenu);
                chosen = pom2::recentDisksMenu(disks);
                ImGui::EndMenu();
            }
            ImGui::EndMainMenuBar();
        }
        ImGui::Render();
        return chosen;
    };
    tick(true);
    tick(false);
    tick(false);
    auto& stack = ImGui::GetCurrentContext()->OpenPopupStack;
    if (stack.Size != 2 || !stack.back().Window) return false;
    const auto* menu = stack.back().Window;
    io.AddMousePosEvent(menu->Pos.x + 20, menu->Pos.y + menu->WindowPadding.y +
                        ImGui::GetTextLineHeightWithSpacing() * 1.5f);
    tick(false);
    io.AddMouseButtonEvent(0, true);
    if (!tick(false).empty()) return false;
    io.AddMouseButtonEvent(0, false);
    return tick(false) == disks[1];
}

static bool focusPanes()
{
    auto& io = ImGui::GetIO();
    for (int tick = 0; tick < 4; ++tick) {
        const int pane = tick % 2;
        io.AddMousePosEvent(80.f + 400 * pane, 100.f);
        if (tick == 2) io.AddKeyEvent(ImGuiKey_PageDown, true);
        if (tick == 3) {
            io.AddKeyEvent(ImGuiKey_PageDown, false);
            io.AddKeyEvent(ImGuiKey_PageUp, true);
        }
        ImGui::NewFrame();
        pom2::followPointerFocus();
        int recipients = 0;
        for (int i = 0; i < 2; ++i) {
            ImGui::SetNextWindowPos({20.f + 400*i, 20.f});
            ImGui::SetNextWindowSize({350,250});
            ImGui::Begin(i ? "Listing test" : "Memory test");
            ImGui::BeginChild("body");
            if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                ImGui::IsKeyPressed(tick == 2 ? ImGuiKey_PageDown : ImGuiKey_PageUp))
                recipients |= 1 << i;
            ImGui::EndChild();
            ImGui::End();
        }
        ImGui::Render();
        if (tick >= 2 && recipients != (1 << pane)) return false;
    }
    io.AddKeyEvent(ImGuiKey_PageUp, false);
    return true;
}

int main()
{
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1600,1000};
    unsigned char* pixels;
    int w,h;
    io.Fonts->GetTexDataAsRGBA32(&pixels,&w,&h);
    const bool ok = newCassette() && run() && paletteKeys() && paletteQueryResetsSelection() && focusPanes() && recentDisks();
    ImGui::DestroyContext();
    if (!ok || pom2::toolgraphics::live) {
        std::cerr << "Portable window or texture lifetime check failed\n";
        return 1;
    }
}
