// SPDX-License-Identifier: GPL-3.0-or-later
#include "cardshortcuts/CardShortcuts_ImGui.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <cstdio>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #expr); return 1; } } while (false)

int main()
{
    using namespace pom2;
    using namespace pom2::cardshortcuts;
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1024, 768);
    io.IniFilename = nullptr;
    io.Fonts->AddFontDefault();
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    CardShortcutMachine machine;
    machine.cfg = &profileConfig(SystemProfile::AppleIIePAL);
    machine.plan[7] = "chatmauve";
    machine.stagedSlotChanges = 2;
    CardShortcutConfirm question;
    CHECK(!question.pending());
    question.removeSlot = 7;
    question.removeKey = "chatmauve";
    CHECK(question.pending() && question.stillHolds(machine));

    auto frame = [&](bool other = false) {
        ImGui::NewFrame();
        if (other) ImGui::OpenPopup("Other");
        const auto decision = drawConfirm(question, machine);
        if (ImGui::BeginPopupModal("Other")) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::Render();
        return decision;
    };
    CHECK(frame(true).answer == Answer::Pending);
    CHECK(GImGui->OpenPopupStack.empty());
    CHECK(frame().answer == Answer::Pending);
    CHECK(frame().answer == Answer::Pending);
    CHECK(GImGui->OpenPopupStack.Size == 1);
    auto* modal = GImGui->OpenPopupStack.back().Window;
    CHECK(modal);
    ImGui::ActivateItemByID(modal->GetID("Remove it"));
    const auto accepted = frame();
    CHECK(accepted.answer == Answer::Accepted && accepted.slot == 7);
    CHECK(GImGui->OpenPopupStack.empty());

    CHECK(frame().answer == Answer::Pending);
    io.AddKeyEvent(ImGuiKey_Escape, true);
    CHECK(frame().answer == Answer::Cancelled);
    io.AddKeyEvent(ImGuiKey_Escape, false);
    CHECK(frame().answer == Answer::Pending);
    // The //c PAL has a built-in adapter at the same address.
    machine.cfg = &profileConfig(SystemProfile::AppleIIcPAL);
    CHECK(frame().answer == Answer::Stale);
    CHECK(GImGui->OpenPopupStack.empty());
    ImGui::DestroyContext();
}
