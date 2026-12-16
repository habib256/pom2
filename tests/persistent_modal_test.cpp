// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// persistent_modal — a modal that must be answered survives the windows
// POM2 focuses during its first frames (PersistentModal.h).
//
// Bug hunt pass 5 (2026-12-17): on a first launch with no ROM, the log said
// "first-launch offer: 58 catalogued dumps are not installed" and no offer
// was ever on screen. The modal was opened once, on the first frame, and a
// window given SetNextWindowFocus() the next frame closed it (ImGui's
// FocusWindow closes the popups above the focused window). The first block
// pins that mechanism, the second the fix.
#include "PersistentModal.h"
#include "imgui.h"

#include <cstdio>
#include <cstdlib>

namespace {

int failures = 0;
void check(bool ok, const char* what)
{
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
}

constexpr const char* kTitle = "Offer###persistentModalTest";

// One frame of the shape MainWindow::render has: a panel that may ask for
// the focus, then the modal, drawn after the panels. Returns whether the
// modal was drawn.
bool frame(bool focusPanel, bool keep, bool openOnce, bool answer, bool& unanswered)
{
    ImGui::NewFrame();
    if (focusPanel) ImGui::SetNextWindowFocus();
    ImGui::Begin("Apple II Screen");
    ImGui::TextUnformatted("screen");
    ImGui::End();
    if (openOnce) ImGui::OpenPopup(kTitle);
    if (keep) pom2::keepModalRequested(kTitle, unanswered);
    bool drawn = false;
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        drawn = true;
        ImGui::TextUnformatted("Download the ROMs?");
        if (answer) { unanswered = false; ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
    ImGui::Render();
    return drawn;
}

constexpr const char* kOther = "Other###persistentModalOther";

// Two modals in one frame, drawn in MainWindow::render's order: the kept
// one first (renderRomDownloadOffer), then a one-shot modal opened after it
// (a card shortcut's confirmation, a layout dialog). Returns which one was
// drawn: 1 = kept, 2 = other, 0 = none.
int frame2(bool openOther, bool answerOther, bool& unanswered)
{
    ImGui::NewFrame();
    ImGui::Begin("Apple II Screen");
    ImGui::TextUnformatted("screen");
    ImGui::End();
    pom2::keepModalRequested(kTitle, unanswered);
    int drawn = 0;
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        drawn = 1;
        ImGui::EndPopup();
    }
    if (openOther) ImGui::OpenPopup(kOther);
    if (ImGui::BeginPopupModal(kOther, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        drawn = 2;
        ImGui::TextUnformatted("Replace the card?");
        if (answerOther) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::Render();
    return drawn;
}

} // namespace

int main()
{
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1200, 800);
    io.DeltaTime = 1.0f / 60;
    io.Fonts->AddFontDefault();
    unsigned char* pixels; int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    // 1. Opened once (the old code): a focus request the next frame closes
    //    it, and nothing brings it back.
    {
        bool unanswered = true;
        check(frame(false, false, true, false, unanswered), "opened on the first frame");
        frame(true, false, false, false, unanswered);
        bool drawn = false;
        for (int i = 0; i < 5; ++i) drawn = frame(false, false, false, false, unanswered) || drawn;
        check(!drawn, "precondition: a focused window closes a modal opened once (ImGui)");
    }
    // 2. Kept requested: the same focus requests cannot dismiss it, and it
    //    goes away once answered.
    {
        bool unanswered = true;
        frame(false, true, false, false, unanswered);
        frame(true, true, false, false, unanswered);
        frame(true, true, false, false, unanswered);
        check(frame(false, true, false, false, unanswered), "still on screen after the focus requests");
        check(frame(false, true, false, true, unanswered) && !unanswered, "answered");
        bool drawn = false;
        for (int i = 0; i < 3; ++i) drawn = frame(true, true, false, false, unanswered) || drawn;
        check(!drawn, "an answered modal is not opened again");
    }

    // 3. Another modal opened once while the kept one waits: ImGui replaces
    //    a root-level popup with the one opened after it, and re-opening the
    //    kept one every frame then closed the other for ever (bug hunt pass
    //    9, 2026-12-17). The kept one waits until the other is answered.
    {
        bool unanswered = true;
        check(frame2(false, false, unanswered) == 1, "kept modal up");
        frame2(true, false, unanswered);
        bool otherStays = true;
        for (int i = 0; i < 4; ++i) otherStays = frame2(false, false, unanswered) == 2 && otherStays;
        check(otherStays, "a modal opened over the kept one stays until answered");
        frame2(false, true, unanswered);
        bool back = false;
        for (int i = 0; i < 3; ++i) back = frame2(false, false, unanswered) == 1 || back;
        check(back, "the kept modal comes back once the other is answered");
    }

    ImGui::DestroyContext();
    if (failures) return EXIT_FAILURE;
    std::printf("persistent_modal: OK\n");
    return EXIT_SUCCESS;
}
