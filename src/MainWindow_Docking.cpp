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

#include "IconsFontAwesome6.h"
#include "PanelCatalog.h"
#include "Settings.h"
#include "SystemProfile.h"
#include "WindowFit.h"
#include "crtsettings/CrtSettings_ImGui.h"
#include "memoryviewer/MemoryViewerPolicy.h"

#include "imgui.h"
#include "imgui_internal.h"
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstring>
#include <initializer_list>

void MainWindow::renderDockSpace()
{
    // The dockspace covers the viewport WORK area, which the main menu bar,
    // the toolbar and the status bar have each already reserved a slice of
    // (all three are `BeginViewportSideBar` windows). So the chrome is never
    // overlapped and never needs hardcoded offsets.
    //
    // PassthruCentralNode: when nothing is docked in the middle, the central
    // node draws no background. Without it an empty centre is a grey slab
    // covering the whole work area.
    dockspaceId_ = ImGui::DockSpaceOverViewport(
        ImGui::GetID("POM2_DockSpace"), ImGui::GetMainViewport(),
        ImGuiDockNodeFlags_PassthruCentralNode);

    // Seed the default layout the first time POM2 runs with docking (or when
    // the user picks a preset). Gated on a persisted flag rather than on "is
    // the node empty": DockSpaceOverViewport has already created the node by
    // this point, so emptiness can't distinguish "fresh install" from "user
    // undocked everything on purpose".
    if (!dockSeeded_) {
        dockSeeded_          = true;
        dockLayoutRequested_ = true;
        // A profile may name its first layout: the built-in Basic ones open
        // on their own, the screen with Drives over the Disk Library
        // (ConfigProfileStore.h). "emulation": the same profile created
        // before 2026-12-23 and not launched since.
        const std::string first = settings->getString("ui_first_dock_layout", "");
        pendingDockLayout_   = first == "basic"     ? DockLayout::Basic
                             : first == "emulation" ? DockLayout::Emulation : DockLayout::Reset;
    }
    selectDebugTabs();
    if (dockLayoutRequested_) {
        dockLayoutRequested_ = false;
        applyDockLayout(pendingDockLayout_);
    }
}

void MainWindow::selectDebugTabs()
{
    if (debugTabsFrames_ <= 0) return;
    --debugTabsFrames_;
    // What ImGui::FocusWindow does for a docked window, without moving the
    // keyboard focus: ask the window's tab bar to show its tab.
    // (Two names in one group: the later one wins — the Apple II Screen over
    // the Beam Inspector.)
    for (const char* name : {"Debugger", "Watch", "Screen Inspector", "Apple II Screen"})
        if (ImGuiWindow* w = ImGui::FindWindowByName(name))
            if (w->DockNode && w->DockNode->TabBar)
                w->DockNode->TabBar->NextSelectedTabId = w->TabId;
    // The inspector shares its group with the Apple II Screen, which takes
    // its tab back unless the inspector also holds the focus. (The keyboard
    // still reaches the Apple II: the inspector does not capture it.)
    if (debugTabsInspector_) ImGui::SetWindowFocus("Screen Inspector");
}

void MainWindow::applyDockLayout(DockLayout preset)
{
    if (dockspaceId_ == 0) return;

    // Mini-Apple II is a composition drawn for ONE window size (the owner's
    // reference capture, 914 x 780 points: the screen in its frame over the
    // keyboard, Drives beside them); every other layout adapts to the window
    // as it is. The window is resized first and the layout built on the NEXT
    // frame: the split sizes are computed from the dock space's size, and
    // built in the same frame they kept the old window's (the side column
    // came out at 58 % instead of 37.5 %).
    if (preset == DockLayout::Reset && dockLayoutByUser_ && window && !kioskMode() && !miniSizeAsked_) {
        const int tw = static_cast<int>(914.0f * uiScale_), th = static_cast<int>(780.0f * uiScale_);
        int x = 0, y = 0, w = 0, h = 0;
        glfwGetWindowSize(window, &w, &h);
#ifndef __EMSCRIPTEN__
        // Through the screen fit every other path takes (WindowFit.h): at
        // 914 x 780 points on a scaled UI the window can be taller than a
        // laptop's work area, and its title bar went above the screen.
        glfwGetWindowPos(window, &x, &y);
        const pom2::WindowRect fit = pom2::fitWindowToMonitors(window, {x, y, tw, th});
#else
        const pom2::WindowRect fit{x, y, tw, th};   // a canvas: no monitor to fit
#endif
        if (w != fit.w || h != fit.h || x != fit.x || y != fit.y) {
            glfwSetWindowSize(window, fit.w, fit.h);
#ifndef __EMSCRIPTEN__
            glfwSetWindowPos(window, fit.x, fit.y);
#endif
            miniSizeAsked_ = true;                 // once: a screen too small may refuse it
            pendingDockLayout_ = preset;
            dockLayoutRequested_ = true;
            return;
        }
    }
    miniSizeAsked_ = false;

    // Rebuild from scratch. RemoveNode undocks everything first, so windows
    // the preset doesn't mention end up floating rather than stuck in a
    // stale node.
    ImGui::DockBuilderRemoveNode(dockspaceId_);
    ImGui::DockBuilderAddNode(dockspaceId_, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspaceId_,
                                  ImGui::GetMainViewport()->WorkSize);

    // `centre` is rebound by each split to the *remaining* opposite side, so
    // successive splits carve off the outside and leave the screen in the
    // middle. SetNodeSize above matters: split ratios are computed against
    // the node's size, and without it the first split's sizes are unreliable.
    ImGuiID centre = dockspaceId_;
    ImGuiID right = 0, rightLower = 0, bottom = 0;

    // A layout is a set of panels as much as a place for them: choosing one
    // shows ITS panels and closes every other, so no stray tab crowds it
    // (a dozen tabs beside the Debugger is not a debug layout). Any panel
    // is one menu click away again. Two are never closed: the card monitor
    // opens itself when a card has a picture, and the welcome page is the
    // first-run guide.
    using P = pom2::PanelId;
    // Slot Configuration is offered by a layout only on a machine that HAS
    // slots: a //c or a //c Plus has ports, and a tab about slots there is a
    // tab about nothing (it stays reachable from the Devices menu).
    //
    // Only for a layout the user CHOSE. The one POM2 applies by itself on a
    // first run places the windows and touches no visibility: a fresh
    // install keeps the catalog's defaults, and the browser's persistence
    // smoke test opens Drives from the Devices menu — with Drives forced
    // open at start-up its click closed the panel (CI, 2026-11-25).
    const bool byUser = dockLayoutByUser_;
    dockLayoutByUser_ = false;
    const bool hasSlots = !pom2::profileConfig(activeProfile).noPhysicalSlots;
    const auto showOnly = [this, hasSlots, byUser](std::initializer_list<P> keep) {
        if (!byUser) return;
        for (const pom2::PanelInfo& info : pom2::kPanelCatalog) {
            if (info.id == P::CardMonitor || info.id == P::Welcome) continue;
            const bool wanted = std::find(keep.begin(), keep.end(), info.id) != keep.end();
            show(info.id) = wanted && (info.id != P::SlotConfig || hasSlots);
            // On a machine with no slots the layout's wish for Slot
            // Configuration is what the next slotted machine honours
            // (applyProfile), not the wish of the layout before it.
            if (info.id == P::SlotConfig && !hasSlots) slotConfigHiddenByProfile_ = wanted;
        }
    };

    switch (preset) {
        case DockLayout::Reset:
            focusDefaultDrives_ = true;
            showOnly({P::Drives, P::DiskLibrary, P::SlotConfig, P::Keyboard});
            // Mini-Apple II is the machine on a desk: its monitor has its
            // frame — the ONLY layout that has it (owner, 2026-11-29). Its
            // window size is set above, before the splits are computed.
            if (byUser) monitorArtworkEnabled = true;
            right      = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Right,
                                                     0.375f, nullptr, &centre);
            bottom     = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Down,
                                                     0.37f, nullptr, &centre);
            rightLower = right;
            break;
        case DockLayout::Emulation:
            // No inspectors: one right column, all storage. No monitor
            // frame: the picture takes the room.
            if (byUser) monitorArtworkEnabled = false;
            right = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Right,
                                                0.32f, nullptr, &centre);
            rightLower = right;
            showOnly({P::Drives, P::DiskLibrary, P::SlotConfig});
            break;
        case DockLayout::Basic: {
            // Drives and the Disk Library both in view, never one behind
            // the other's tab. The upper pane is as tall as drive 1: its
            // picture, whose size does not follow the UI zoom, and the text
            // rows around it, which do. Drive 2 is a scroll away and the
            // list takes the rest. (The first frame has no status bar yet,
            // so the pane ends about a tenth shorter than asked.) The
            // profile's own keys say which panels are open and that there
            // is no monitor frame.
            right = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Right,
                                                0.32f, nullptr, &centre);
            const float height = std::max(1.0f, ImGui::GetMainViewport()->WorkSize.y);
            const float drives = std::clamp((150.0f * uiScale_ + 190.0f) / height, 0.25f, 0.5f);
            rightLower = ImGui::DockBuilderSplitNode(right, ImGuiDir_Down,
                                                     1.0f - drives, nullptr, &right);
            bottom = rightLower;
            break;
        }
        case DockLayout::Debug:
            // Two halves; what goes in each is the "Basic Dev" note below.
            right      = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Right,
                                                     0.50f, nullptr, &centre);
            rightLower = right;
            bottom     = right;
            // The Disk Library stays, a tab behind the Debugger: debugging
            // starts with loading the disk to debug.
            // The Watch window takes the foot of the Debugger's half: its
            // values are read WHILE stepping in the listing above it.
            bottom     = ImGui::DockBuilderSplitNode(right, ImGuiDir_Down,
                                                     0.24f, nullptr, &right);
            rightLower = right;
            // "Basic Dev" (owner, 2026-11-29): the plain Apple II screen on
            // the left — the Beam Inspector and the Page Monitor are tabs
            // behind it, opened when asked for (Grouik keeps his tools as
            // tabs) — the Debugger on the right, the Watch window at its foot.
            showOnly({P::Debugger, P::Watch, P::DiskLibrary});
            if (byUser) monitorArtworkEnabled = false;
            break;
    }
    if (rightLower == 0) rightLower = right;
    if (bottom     == 0) bottom     = rightLower;

    // The screen is always the centre. Its window carries NoMove + a manual
    // title-bar drag; `renderScreenWindow` disables that drag while docked so
    // the two don't fight (a docked window is moved by its tab, not its body).
    ImGui::DockBuilderDockWindow("Apple II Screen", centre);
    // A card's own monitor is a tab beside it, in every preset.
    ImGui::DockBuilderDockWindow("###cardMonitor", centre);

    // Everything below docks by literal title. Panels that are hidden right
    // now still get assigned — the assignment is what makes them open as a
    // tab in the right group later instead of floating over the screen, which
    // is most of the value of doing this at all.
    auto dock = [](const char* title, ImGuiID node) {
        ImGui::DockBuilderDockWindow(title, node);
    };

    switch (preset) {
        case DockLayout::Reset:
            // Desktop reference: screen above keyboard on the left;
            // Drives, Disk Library and Slot Configuration tabbed on the right.
            dock("Drives", right);
            dock("Disk Library", right);
            dock("Slot Configuration", right);
            dock(ICON_FA_KEYBOARD " Apple Keyboard###appleKeyboard", bottom);
            dock(ICON_FA_PRINT " ImageWriter II###imageWriterPanel", right);
            // Hidden tools open as additional right-column tabs.
            dock("Cassette Deck", rightLower);
            dock("Floppy Emu (BMOW)", rightLower);
            dock("Mockingboard (VIA + AY state)", rightLower);
            dock("Mouse Inspector", rightLower);
            dock(pom2::kCrtSettingsWindowName, rightLower);
            dock("Audio Mixer", rightLower);
            dock("Joystick", rightLower);
            dock("Rewind", rightLower);
            dock("Debugger", rightLower);
            dock("Watch", rightLower);
            dock("Screen Inspector", centre);
            break;

        case DockLayout::Emulation:
            focusDefaultDrives_ = true;
            dock("Drives", right);
            dock("Disk Library", right);
            dock("Cassette Deck", right);
            dock("Floppy Emu (BMOW)", right);
            dock("Internal Disks & Media", right);
            dock("Slot Configuration", right);
            dock("Rewind", right);
            // Opened from the Tools menu, the debugging panels become
            // tabs — never windows floating over the screen.
            dock("Debugger", right);
            dock("Watch", right);
            dock("Screen Inspector", centre);
            break;

        case DockLayout::Basic:
            dock("Drives", right);
            // Everything opened later is a tab beside the list.
            dock("Disk Library", rightLower);
            dock("Cassette Deck", rightLower);
            dock("Floppy Emu (BMOW)", rightLower);
            dock("Internal Disks & Media", rightLower);
            dock("Slot Configuration", rightLower);
            dock("Rewind", rightLower);
            dock("Debugger", rightLower);
            dock("Watch", rightLower);
            dock("Screen Inspector", centre);
            break;

        case DockLayout::Debug:
            dock("Screen Inspector", centre);
            dock("Debugger", right);
            dock("Watch", bottom);
            dock("Disk Library", right);
            dock("Memory Map Grid", right);
            dock("Memory Map Bar", right);
            dock("Mouse Inspector", rightLower);
            dock("No-Slot Clock (Dallas DS1216E)###nsclockPanel", rightLower);
            dock("AI Control (HTTP)", rightLower);
            dock("Memory Map Bar (Horizontal)", bottom);
            break;

    }

    // The tools a preset does not show still get a home, in every preset:
    // opened later from the Tools menu they come up as a tab of the side
    // group instead of a window floating over the Apple's screen. In Basic
    // Dev the Page Monitor and the Memory Viewers are tabs behind the screen
    // (Grouik's arrangement: the Debugger stays in view beside them).
    dock("Memory Heatmap", rightLower ? rightLower : right);
    const ImGuiID toolTabs = preset == DockLayout::Debug ? centre : (rightLower ? rightLower : right);
    dock("PageMonitor", toolTabs);
    for (int i = 0; i < pom2::memview::kViewerCount; ++i) dock(pom2::memview::windowId(i), toolTabs);
    dock("HGR Paint Editor", rightLower ? rightLower : right);
    dock("TextEditor", rightLower ? rightLower : right);
    dock("HGR Sprite Editor", rightLower ? rightLower : right);
    dock("Speaker SFX Editor", rightLower ? rightLower : right);
    dock("AY Keyboard", rightLower ? rightLower : right);

    // Nothing may be left floating over a freshly applied layout. The preset
    // names its own panels; every OTHER panel window ImGui knows — one the
    // user had open, a slot-numbered one whose title is built at run time —
    // becomes a tab of the side group instead. Dialogs are not panels: no
    // title bar, auto-sized, a popup or declared NoDocking, and left alone.
    {
        const ImGuiID fallback = rightLower ? rightLower : centre;
        const ImGuiWindowFlags notAPanel =
            ImGuiWindowFlags_ChildWindow | ImGuiWindowFlags_Popup | ImGuiWindowFlags_Modal |
            ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_ChildMenu | ImGuiWindowFlags_NoDocking |
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoSavedSettings;
        for (ImGuiWindow* w : GImGui->Windows) {
            if (!w || (w->Flags & notAPanel) || w->DockId != 0 || w->DockNode) continue;
            if (w->Name[0] == '#' || std::strncmp(w->Name, "Debug##", 7) == 0) continue;
            ImGui::DockBuilderDockWindow(w->Name, fallback);
        }
    }

    ImGui::DockBuilderFinish(dockspaceId_);
    // The Debug layout's two working tabs go to the front of their groups.
    // Not here: the tab bars of the nodes just built only exist a frame or
    // two from now (selectDebugTabs, called each frame while this counts).
    debugTabsFrames_ = preset == DockLayout::Debug ? 6 : 0;
    debugTabsInspector_ = false;     // Basic Dev keeps the Apple II Screen in front
}
