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

#include "MainWindow.h"
#include "EmulationController.h"
#include "IconsFontAwesome6.h"
#include "PanelTexture.h"
#include "Pom2Theme.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "SystemProfile.h"
#include "Utf8Path.h"
#include "Version.h"
#include "imgui.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>

void MainWindow::ensureAboutImageLoaded()
{
    if (aboutImageTried_) return;
    aboutImageTried_ = true;
    aboutImageTex_ = pom2::loadPanelTexture("pic/Apple_II_plus.jpg", aboutImageW_, aboutImageH_);
}

void MainWindow::renderWelcomePanelWindow()
{
    if (!show(pom2::PanelId::Welcome)) return;
    ImGui::SetNextWindowSize(ImVec2(620, 0), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Welcome to POM2###welcomePanel", &show(pom2::PanelId::Welcome),
                      ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }

    // ── "Welcome", in the six colours of the Apple logo ──────────────
    // One colour per letter, top stripe to bottom stripe: green, yellow,
    // orange, red, purple, blue. Drawn with the draw list at three times
    // the text size, then the cursor is moved under it.
    {
        static const ImU32 kRainbow[6] = {
            IM_COL32( 97, 187,  70, 255),   // green
            IM_COL32(253, 184,  39, 255),   // yellow
            IM_COL32(245, 130,  31, 255),   // orange
            IM_COL32(224,  58,  62, 255),   // red
            IM_COL32(150,  61, 151, 255),   // purple
            IM_COL32(  0, 157, 220, 255),   // blue
        };
        const char* const word = "Welcome";
        ImFont* font = ImGui::GetFont();
        const float size = ImGui::GetFontSize() * 3.0f;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        ImVec2 at = ImGui::GetCursorScreenPos();
        const float left = at.x;
        for (int i = 0; word[i]; ++i) {
            const char letter[2] = {word[i], 0};
            draw->AddText(font, size, at, kRainbow[i % 6], letter);
            at.x += font->CalcTextSizeA(size, 1000.0f, 0.0f, letter).x;
        }
        // "to POM2", in the theme's text colour, on the same baseline.
        at.x += size * 0.25f;
        draw->AddText(font, size * 0.55f, ImVec2(at.x, at.y + size * 0.36f),
                      ImGui::GetColorU32(ImGuiCol_Text), "to POM2 " POM2_VERSION_STRING);
        ImGui::Dummy(ImVec2(at.x - left + size * 4.5f, size * 1.15f));
    }

    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 580.0f);

    // ── No-ROM banner ────────────────────────────────────────────────
    // The single biggest newcomer trip-up: ROMs are user-provided and the
    // machine shows a bare "NO ROM" screen without them. Surface the fix
    // first, in red, only while no ROM is loaded.
    if (!romLoaded_) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.55f, 0.45f, 1.0f));
        ImGui::TextWrapped("No Apple II ROM is loaded yet.");
        ImGui::PopStyleColor();
        ImGui::TextWrapped(
            "POM2 packages carry no Apple firmware (it is copyrighted); the "
            "dumps come from Help \xe2\x96\xb8 ROM Status \xe2\x96\xb8 "
            "Download missing ROMs (the machine then starts by itself), or from "
            "your own files: drop them onto this window, then use Reload ROM below.");
        ImGui::Spacing();

        if (ImGui::Button("Open ROM Status")) show(pom2::PanelId::RomStatus) = true;
        // Which file the *active* profile wants, and where POM2 looks.
        const auto& cfg = pom2::profileConfig(activeProfile);
        if (!cfg.romProbeOrder.empty()) {
            ImGui::Text("Expected ROM for %.*s:",
                        static_cast<int>(cfg.displayName.size()),
                        cfg.displayName.data());
            for (const auto& cand : cfg.romProbeOrder)
                ImGui::BulletText("%s", cand.c_str());
        }
        ImGui::Spacing();
        ImGui::TextUnformatted("POM2 searches these folders (first hit wins):");
        for (const auto& dir : pom2::resourceSearchDirs()) {
            // The empty entry IS the working directory (resourceSearchDirs):
            // printed as is, it was a blank bullet.
            std::error_code ec;
            const auto cwd = dir.empty() ? std::filesystem::current_path(ec) : dir;
            ImGui::BulletText("%s%s", pom2::utf8(cwd).c_str(),
                              dir.empty() ? "  (the current folder)" : "");
        }

        ImGui::Spacing();
#ifndef __EMSCRIPTEN__
        if (ImGui::Button("Reload ROM (re-probe folders)"))
            reloadMissingFirmware();
        ImGui::SameLine();
#endif
        ImGui::TextDisabled("(%s)", romStatus.c_str());
        ImGui::Separator();
        ImGui::Spacing();
    }

    // ── Three steps, then where things are ───────────────────────────
    // A newcomer needs an order, not an inventory: get a disk in, know the
    // few keys that are not obvious, then find the rest by its menu.
    ImGui::SeparatorText("1. Put a disk in");
    if (ImGui::Button("Open Disk Library")) {
        show(pom2::PanelId::DiskLibrary) = true;
        ImGui::SetWindowFocus("Disk Library");
    }
    ImGui::TextWrapped("Click a disk to boot it. Right-click to add a favourite.");
#ifdef __EMSCRIPTEN__
    ImGui::BulletText("File \xe2\x96\xb8 Disk Library opens the bundled images.");
    ImGui::BulletText("File \xe2\x96\xb8 Import disk and boot... takes a disk image from your computer.");
    ImGui::BulletText("Click an empty drive to insert a disk without rebooting.");
    ImGui::TextDisabled("File \xe2\x96\xb8 Automatic resume keeps your disks and changes between visits.");
#else
    ImGui::BulletText("Drop a disk image on this window: .woz .dsk .do .po .nib .2mg .hdv, or a .zip / .7z.");
    ImGui::BulletText("Or File \xe2\x96\xb8 Disk Library, File \xe2\x96\xb8 Open disk from URL...");
    ImGui::BulletText("Or from a terminal: POM2 path/to/game.woz");
    ImGui::TextDisabled("POM2 sends each image to the right drive: Disk II, 3.5\", or hard disk.");
    ImGui::TextDisabled("Disks save by themselves; the write-protect tab is on each drive.");
#endif

    ImGui::Spacing();
    ImGui::SeparatorText("2. The keys that are not obvious");
    ImGui::BulletText("F11  Reset (Ctrl-Reset)          F12  Hard reset");
    ImGui::BulletText("Left Alt  Open-Apple            Right Alt  Solid-Apple");
    ImGui::BulletText("Ctrl+V  paste text as keystrokes    F9  screenshot");
    ImGui::BulletText("F6  hold to rewind (Machine \xe2\x96\xb8 Rewind, Record first)");
    ImGui::BulletText("F1  keyboard shortcuts    F10 or Alt+Enter  full screen");

    ImGui::Spacing();
    ImGui::SeparatorText("3. Where things are");
    ImGui::BulletText("Machine   run, pause, reset, the profile (][ to //c Plus, NTSC or PAL)");
    ImGui::BulletText("Devices   Slot Configuration first, then every card by kind");
    ImGui::BulletText("Display   colour pipeline, CRT settings, the 3D voxel view");
    ImGui::BulletText("View      the layouts, and Advanced tools for the developer tools");
    ImGui::BulletText("Tools     paint editors, ADTPro Server; Debugger with Advanced tools");
    ImGui::BulletText("Help      ROM Status, Report a bug, Thank you");

    ImGui::Spacing();
    ImGui::SeparatorText("Writing your own software?");
    ImGui::TextWrapped(
        "Turn on View \xe2\x96\xb8 Advanced tools first: the Debugger, the Memory Viewers "
        "and the Inspectors stay out of the menus until then. View \xe2\x96\xb8 Layout \xe2\x96\xb8 "
        "Basic Dev then puts the Debugger beside the screen, "
        "the Watch window under it. In Tools \xe2\x96\xb8 Beam Inspector, tick Beam view and pick "
        "a slow speed (down to 0.1 %%) in the toolbar to watch a frame being drawn; the "
        "debugger takes AppleWin's keys.");

    ImGui::PopTextWrapPos();

    ImGui::Spacing();
    ImGui::Separator();
    if (ImGui::Button("Close")) show(pom2::PanelId::Welcome) = false;
    ImGui::SameLine();
    if (ImGui::Button("About POM2...")) { showAbout = true; }
    ImGui::SameLine();
    if (ImGui::Button("Thank you...")) { showThanks_ = true; }
#ifndef __EMSCRIPTEN__
    // The built-in Basic profiles (ConfigProfileStore.h), offered where a
    // newcomer looks first; the Open dialog says what it is and restarts.
    // Not in a settings-read-only session (a --kiosk launch, even toggled
    // to the GUI): Machine ▸ Open configuration profile and its palette
    // command are disabled there, and this button was the way round them.
    if (!settingsReadOnly() && !pom2::usingBuiltinConfig()) {
        ImGui::SameLine();
        if (ImGui::Button("Simple setup for beginners"))
            configProfilePickBasic_ = configProfileOpenRequested_ = true;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Choose a ready machine and restart POM2 in it: a //e or a //c with\n"
                              "sound, a hard disk and 3.5\" drives, the screen large, no\n"
                              "developer tools.\n"
                              "Your own configuration is not changed.");
    }
#endif
    ImGui::End();
}

void MainWindow::renderAboutDialog()
{
    if (!showAbout) return;
    ensureAboutImageLoaded();
    ImGui::SetNextWindowSize(ImVec2(560, 0), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("About POM2", &showAbout, ImGuiWindowFlags_AlwaysAutoResize)) {
        // Photo on the left, all text flowed into a column on the right.
        if (aboutImageTex_ && aboutImageW_ > 0 && aboutImageH_ > 0) {
            // Scale to a sensible width in the dialog while preserving the
            // 800×792 aspect of the original photo (≈ 1:1).
            const float displayW = 220.0f;
            const float displayH = displayW *
                static_cast<float>(aboutImageH_) /
                static_cast<float>(aboutImageW_);
            ImGui::BeginGroup();
            ImGui::Image(static_cast<ImTextureID>(
                             static_cast<intptr_t>(aboutImageTex_)),
                         ImVec2(displayW, displayH));
            ImGui::EndGroup();
            ImGui::SameLine();
        }

        ImGui::BeginGroup();
        // Constrain wrapped text to a fixed column so it stays beside the photo.
        const float textColumnW = 380.0f;
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textColumnW);

        ImGui::Text("POM2 " POM2_VERSION_STRING);
        ImGui::TextUnformatted("An Apple II 8-bit family emulator");
        ImGui::TextDisabled("Apple ][, ][+, //e, //c and //c Plus - NTSC and PAL");
        ImGui::Spacing();
        // The author, as the packaging already names him (Info.plist,
        // the Pi scripts): the About box is the one place a user looks.
        ImGui::TextUnformatted("(c) 2026 Arnaud Verhille (habib256)");
        ImGui::TextDisabled("Free software, GPL-3.0 - github.com/habib256/pom2");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // What POM2 is FOR, and how it decides what is true: the project's
        // rule (CLAUDE.md), not a list of chips.
        ImGui::TextWrapped(
            "POM2 aims to behave exactly like the real machine. The silicon is "
            "the reference: every claim about the hardware in the source is "
            "graded by its evidence, from a measurement on a real machine down "
            "to an admitted unknown, and a lower grade never overrules a higher "
            "one.");
        ImGui::Spacing();
        ImGui::TextWrapped(
            "It is also a tool for writing new Apple II software: a debugger "
            "with AppleWin's keys, a beam view, slow motion, a screen "
            "inspector, paint and sprite editors, and host tools for disk "
            "images.");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::TextUnformatted("It stands on the work of other emulators:");
        ImGui::BulletText("MAME - the hardware models POM2 ports and cites");
        ImGui::BulletText("AppleWin - Uthernet II, mouse card, NTSC colours, its debugger's habits");
        ImGui::BulletText("OpenEmulator - the composite NTSC shader");
        ImGui::BulletText("AccurApple - logic-analyser traces of a real PAL //e");
        ImGui::BulletText("apple2js, web-a2e, izapple2, Casso, Virtual ][, MicroM8");
        ImGui::Spacing();
        ImGui::TextWrapped(
            "and on Jim Sather's books, the test suites of Tom Harte and Klaus "
            "Dormann, and the demos French Touch tuned on real machines.");
        ImGui::Spacing();
        if (ImGui::Button("Thank you: everyone, by name...")) showThanks_ = true;
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::TextDisabled("F11 Reset   F12 Hard reset   F9 Screenshot   Ctrl+Shift+P Commands");

        ImGui::PopTextWrapPos();
        ImGui::EndGroup();

        ImGui::Spacing();
        if (ImGui::Button("Close")) showAbout = false;
    }
    ImGui::End();
}
