// POM2 — GPL-3.0-or-later
#include "EmulationController.h"
#include "Rewind_ImGui.h"
#include "M6502.h"
#include "Memory.h"
#include "imgui_internal.h"

#include <cassert>
#include <map>
#include <string>

namespace {
std::map<ImGuiID, ImRect> bounds;
std::map<std::string, ImGuiID> labels;
}

void ImGuiTestEngineHook_ItemAdd(ImGuiContext*, ImGuiID id, const ImRect& rect,
                                 const ImGuiLastItemData*)
{
    bounds[id] = rect;
}
void ImGuiTestEngineHook_ItemInfo(ImGuiContext*, ImGuiID id, const char* label, ImGuiItemStatusFlags)
{
    labels[label] = id;
}
void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}
const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID) { return nullptr; }

int main()
{
    EmulationController ctrl(AudioDevice::OutputMode::Offline);
    pom2::Rewind_ImGui panel;
    bool open = true;
    auto* ctx = ImGui::CreateContext();
    ctx->TestEngineHookItems = true;
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(640, 480);
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    auto frame = [&] {
        bounds.clear();
        labels.clear();
        ImGui::NewFrame();
        panel.render("Rewind", open, ctrl, io.DeltaTime);
        ImGui::Render();
    };
    frame();
    assert(!labels.count("##pcTrace"));
    ctrl.rewind().setEnabled(true);
    for (int i = 0; i < 3; ++i) {
        ctrl.cpu().setProgramCounter(0x1000 + i);
        ctrl.memory().setCycleCounter(1000 + i * 100);
        ctrl.rewind().capture(ctrl.cpu(), ctrl.memory());
    }
    frame();
    const auto rect = bounds.at(labels.at("##pcTrace"));
    io.AddMousePosEvent(rect.GetCenter().x, rect.GetCenter().y);
    frame();
    assert(!ctrl.rewindScrubbing());
    assert(ctrl.cpu().getProgramCounter() == 0x1002);
    io.AddMouseButtonEvent(0, true);
    frame();
    assert(ctrl.rewindScrubbing());
    assert(ctrl.cpu().getProgramCounter() == 0x1001);
    io.AddMousePosEvent(rect.Min.x - 20, rect.GetCenter().y);
    frame();
    assert(ctrl.cpu().getProgramCounter() == 0x1000);
    io.AddMousePosEvent(rect.Max.x + 20, rect.GetCenter().y);
    frame();
    assert(ctrl.cpu().getProgramCounter() == 0x1002);
    io.AddMouseButtonEvent(0, false);
    frame();
    assert(ctrl.rewindScrubbing());
    ctrl.rewind().clear();
    frame();
    assert(!ctrl.rewindScrubbing());
    const auto click = [&](const char* label) {
        const auto pos = bounds.at(labels.at(label)).GetCenter();
        io.AddMousePosEvent(pos.x, pos.y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
    };
    // Two visits to $C600, separated by a visit to the same page.
    const uint16_t pcs[] = {0xC600, 0xC6FF, 0xC600, 0x0800};
    for (int i = 0; i < 4; ++i) {
        ctrl.cpu().setProgramCounter(pcs[i]);
        ctrl.memory().setCycleCounter(2000 + i * 100);
        ctrl.rewind().capture(ctrl.cpu(), ctrl.memory());
    }
    frame();
    click("##pcPrefix");
    io.AddInputCharactersUTF8("c600");
    frame();
    assert(!ctrl.rewindScrubbing());
    click("Previous");
    assert(ctrl.memory().getCycleCounter() == 2200);
    click("Previous");
    assert(ctrl.memory().getCycleCounter() == 2000);
    click("Previous");
    assert(ctrl.memory().getCycleCounter() == 2000);
    click("Next");
    assert(ctrl.memory().getCycleCounter() == 2200);
    click("Clear##pcPrefix");
    assert(!labels.count("Next"));
    click("##pcPrefix");
    io.AddInputCharactersUTF8("C6");
    frame();
    click("Previous");
    assert(ctrl.memory().getCycleCounter() == 2100);
    click("Clear##pcPrefix");
    click("##pcPrefix");
    io.AddInputCharactersUTF8("FFFF");
    frame();
    click("Previous");
    click("Next");
    assert(ctrl.memory().getCycleCounter() == 2100);
    ImGui::DestroyContext();
}
