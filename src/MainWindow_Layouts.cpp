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

// MainWindow_Layouts — View ▸ Layout's "Previous layout" and personal
// layouts: the ImGui half. The decisions (names, file names, order, file
// format, the undo swap) are in UserLayouts.h, where a test reaches them.
//
// A preset rebuilds the dock tree and opens and closes panels; until
// 2026-11-29 nothing could undo it (Grouik tried French Touch Dev on a small
// laptop screen and lost the dock he had arranged by hand). Now every layout
// the user CHOOSES — a preset or one of his own — first keeps what is on
// screen, and "Previous layout" puts it back.

#include "MainWindow.h"

#include "IconsFontAwesome6.h"
#include "Logger.h"
#include "PanelCatalog.h"
#include "hgrpaint/PageMonitorView.h"
#include "PersistentFs.h"
#include "Pom2Theme.h"
#include "ResourcePaths.h"
#include "SystemProfile.h"
#include "UserLayouts.h"
#include "WindowFit.h"

#include "imgui.h"
#include "imgui_internal.h"   // GImGui->SettingsDirtyTimer, MarkIniSettingsDirty
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace lay = pom2::layouts;

/// The two panels no layout opens or closes, presets included
/// (applyDockLayout's showOnly): the card monitor opens itself when a card
/// has a picture, and the welcome page is the first-run guide.
bool layoutOwnsPanel(pom2::PanelId id)
{
    return id != pom2::PanelId::CardMonitor && id != pom2::PanelId::Welcome;
}
} // namespace

void MainWindow::startLayouts()
{
    if (layouts_.started) return;
    layouts_.started = true;
    // Beside state.cfg and imgui.ini. Empty when no configuration directory
    // exists: personal layouts are then off, and "Previous layout" lives in
    // memory only. In the browser this is the IDBFS mount (ResourcePaths.h).
    if (const std::filesystem::path dir = pom2::userConfigDir(); !dir.empty())
        layouts_.store.setDirectory(dir / "layouts");
    layouts_.entries = layouts_.store.list();
    // The arrangement kept before the last layout chosen, from an earlier
    // run: the user who quit right after trying a preset still has his own.
    lay::Snapshot kept;
    if (layouts_.store.loadUndo(kept)) layouts_.undo.remember(std::move(kept));
}

lay::Snapshot MainWindow::captureLayout()
{
    lay::Snapshot s;
    // SaveIniSettingsToMemory zeroes ImGui's autosave countdown: a tab the
    // user dragged a second ago would then never reach imgui.ini until the
    // next change. Taking a copy is not a save — put the countdown back.
    ImGuiContext& g = *GImGui;
    const float dirty = g.SettingsDirtyTimer;
    std::size_t n = 0;
    if (const char* ini = ImGui::SaveIniSettingsToMemory(&n)) s.imguiIni.assign(ini, n);
    g.SettingsDirtyTimer = dirty;

    // Slot Configuration hidden only because this machine has no slots is
    // still open in the user's arrangement (as savePanelVisibility keeps it).
    for (const pom2::PanelInfo& info : pom2::kPanelCatalog) {
        const bool open = show(info.id) ||
            (info.id == pom2::PanelId::SlotConfig && slotConfigHiddenByProfile_);
        if (layoutOwnsPanel(info.id) && open) s.openPanels.emplace_back(info.command);
    }
    s.monitorFrame = monitorArtworkEnabled;
    s.pageMonitorSplit = pageMonitorView().splitOn();
    s.pageMonitorVertical = pageMonitorView().vertical();
#ifndef __EMSCRIPTEN__
    // A maximised window reports the screen; giving that size back to a
    // window the user has since un-maximised would be wrong, so a maximised
    // capture leaves the size alone (0). The browser's canvas follows the page.
    if (window && glfwGetWindowAttrib(window, GLFW_MAXIMIZED) == 0)
        glfwGetWindowSize(window, &s.windowW, &s.windowH);
#endif
    return s;
}

void MainWindow::requestDockLayout(DockLayout preset)
{
    startLayouts();
    // Kiosk draws no dock space (render() returns before renderDockSpace),
    // so there is no arrangement to keep.
    if (!kioskMode()) {
        layouts_.undo.remember(captureLayout());
        if (!settingsReadOnly() && layouts_.undo.peek()) {
            std::string err;
            if (layouts_.store.usable() && layouts_.store.saveUndo(*layouts_.undo.peek(), err))
                pom2::markPersistentStateDirty();
        }
    }
    pendingDockLayout_   = preset;
    dockLayoutRequested_ = true;
    dockLayoutByUser_    = true;
    layouts_.pending.reset();   // the later choice wins
}

void MainWindow::beforeNewFrame()
{
    // A style change must wait until all menu style overrides have popped.
    if (uiThemePending_) applyUiTheme();
    if (!layouts_.pending) return;
    lay::Snapshot s = std::move(*layouts_.pending);
    layouts_.pending.reset();
    // Kiosk entered since the choice: the dock space is not drawn and its
    // settings must not be disturbed (kiosk has no imgui.ini of its own).
    if (kioskMode()) return;
    applyLayoutSnapshot(s);
}

void MainWindow::applyLayoutSnapshot(const lay::Snapshot& s)
{
    // Whatever a preset still had queued is superseded: Mini-Apple II waits
    // a frame for its window resize, and Basic Dev pushes its tabs to the
    // front for a few frames (selectDebugTabs).
    dockLayoutRequested_ = false;
    dockLayoutByUser_    = false;
    miniSizeAsked_       = false;
    debugTabsFrames_     = 0;
    focusDefaultDrives_  = false;

#ifndef __EMSCRIPTEN__
    // The window first: ImGui reads its size at the next NewFrame, and the
    // dock sizes below were taken at this size.
    if (window && s.windowW > 0 && s.windowH > 0 &&
        glfwGetWindowAttrib(window, GLFW_MAXIMIZED) == 0) {
        // Fitted to the screen like every other path (WindowFit.h): a layout
        // saved on a large monitor is read back on a laptop.
        int x = 0, y = 0, w = 0, h = 0;
        glfwGetWindowPos(window, &x, &y);
        glfwGetWindowSize(window, &w, &h);
        const pom2::WindowRect fit = pom2::fitWindowToMonitors(window, {x, y, s.windowW, s.windowH});
        if (w != fit.w || h != fit.h) glfwSetWindowSize(window, fit.w, fit.h);
        if (x != fit.x || y != fit.y) glfwSetWindowPos(window, fit.x, fit.y);
    }
#endif

    // ImGui's half. Legal here and only here: called from beforeNewFrame(),
    // after the previous frame was rendered and before NewFrame — no window
    // is being submitted, no dock node is in use. Loading clears every dock
    // node, undocks every window, rebuilds the tree from the text and rebinds
    // the live windows to it (DockSettingsHandler_ClearAll / _ApplyAll).
    // Stale DockIds are taken out first: rebinding a live window to a node
    // the text does not define is an assert, and a crash in a release build
    // (UserLayouts.h, dropDanglingDockIds).
    const std::string ini = lay::dropDanglingDockIds(lay::renameLegacyWindows(s.imguiIni));
    if (!ini.empty()) {
        ImGui::LoadIniSettingsFromMemory(ini.data(), ini.size());
        // Loading does not schedule a save; without this imgui.ini (and in
        // the browser, IndexedDB) would still hold the replaced layout if the
        // user quit before touching anything.
        ImGui::MarkIniSettingsDirty();
    }

    // The panels, as presets set them: Slot Configuration only on a machine
    // that has slots (a //c has ports).
    const bool hasSlots = !pom2::profileConfig(activeProfile).noPhysicalSlots;
    for (const pom2::PanelInfo& info : pom2::kPanelCatalog) {
        if (!layoutOwnsPanel(info.id)) continue;
        const bool open = std::find(s.openPanels.begin(), s.openPanels.end(),
                                    std::string(info.command)) != s.openPanels.end();
        show(info.id) = open && (info.id != pom2::PanelId::SlotConfig || hasSlots);
        // Without slots, the layout's wish is what the next slotted machine
        // honours (applyProfile), as for a preset.
        if (info.id == pom2::PanelId::SlotConfig && !hasSlots) slotConfigHiddenByProfile_ = open;
    }
    monitorArtworkEnabled = s.monitorFrame;
    pageMonitorView().setSplit(s.pageMonitorSplit);
    pageMonitorView().setVertical(s.pageMonitorVertical);
}

// ── Commands (menu and palette share them) ─────────────────────────────────

namespace {
void layoutStatus(std::string& msg, double& until, double now, std::string text)
{
    msg = std::move(text);
    until = now + 4.0;
}
} // namespace

bool MainWindow::runLayoutCommand(const std::string& id)
{
    if (id.rfind("layout.", 0) != 0) return false;
    startLayouts();
    if (id == "layout.previous") {
        if (kioskMode() || !layouts_.undo.has()) return true;
        std::optional<lay::Snapshot> next = layouts_.undo.swap(captureLayout());
        if (!next) return true;
        if (!settingsReadOnly() && layouts_.store.usable()) {
            std::string err;
            if (layouts_.store.saveUndo(*layouts_.undo.peek(), err))
                pom2::markPersistentStateDirty();
        }
        layouts_.pending = std::move(next);
        dockLayoutRequested_ = false;   // a preset queued in the same frame loses
        return true;
    }
    if (id == "layout.save") {
        if (settingsReadOnly() || !layouts_.store.usable()) return true;
        layouts_.dialog = lay::DialogState{};
        layouts_.dialog.kind = lay::Dialog::SaveAs;
        layouts_.dialog.openRequested = true;
        return true;
    }
    const std::string prefix = lay::kCommandPrefix;
    if (id.rfind(prefix, 0) == 0) {
        if (kioskMode()) return true;
        const std::string slug = id.substr(prefix.size());
        lay::Snapshot s;
        std::string err;
        if (!layouts_.store.load(slug, s, err)) {
            layoutStatus(tapeStatusMessage, tapeStatusUntil, lastFrameTime,
                         "Layout not applied: " + err);
            pom2::log().warn("Layout", slug + ": " + err);
            layouts_.entries = layouts_.store.list();   // a file removed by hand
            return true;
        }
        layouts_.undo.remember(captureLayout());
        if (!settingsReadOnly() && layouts_.store.usable()) {
            std::string uerr;
            if (layouts_.store.saveUndo(*layouts_.undo.peek(), uerr))
                pom2::markPersistentStateDirty();
        }
        layouts_.pending = std::move(s);
        dockLayoutRequested_ = false;
        return true;
    }
    return false;   // layout.reset & co. are the presets, dispatched by the caller
}

void MainWindow::forEachLayoutCommand(
    const std::function<void(const std::string&, const std::string&, bool)>& add)
{
    startLayouts();
    add("layout.previous", "Previous layout (undo the last layout chosen)",
        layouts_.undo.has());
    for (const lay::Entry& e : layouts_.entries)
        add(lay::kCommandPrefix + e.slug, e.name + " (your layout)", true);
    add("layout.save", "Save current layout as...",
        !settingsReadOnly() && layouts_.store.usable());
}

// ── View ▸ Layout ───────────────────────────────────────────────────────────

void MainWindow::layoutMenuRows()
{
    startLayouts();
    // Files added or removed by hand show up the next time the menu opens.
    if (ImGui::IsWindowAppearing()) layouts_.entries = layouts_.store.list();

    ImGui::Separator();
    if (ImGui::MenuItem(ICON_FA_ROTATE_LEFT "  Previous layout", nullptr, false,
                        layouts_.undo.has()))
        runLayoutCommand("layout.previous");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", layouts_.undo.has()
            ? "Put back the arrangement you had before the last layout you\n"
              "chose here: the docks, the open panels and the window size.\n"
              "Choose it again to swap back."
            : "Nothing to go back to yet: choosing a layout above keeps the\n"
              "arrangement it replaces, and this brings it back.");

    const bool readOnly = settingsReadOnly();
    if (!layouts_.entries.empty()) {
        pom2::menuHeading("Your layouts");
        // Run after the loop: a layout whose file has gone re-reads the list,
        // which is the vector this loop walks.
        std::string chosen;
        for (const lay::Entry& e : layouts_.entries) {
            ImGui::PushID(e.slug.c_str());
            const std::string label = std::string(ICON_FA_USER "  ") + e.name;
            if (ImGui::MenuItem(label.c_str())) chosen = lay::kCommandPrefix + e.slug;
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Your layout (%s%s in the configuration folder).",
                                  e.slug.c_str(), lay::kExtension);
            ImGui::PopID();
        }
        if (!chosen.empty()) runLayoutCommand(chosen);
    }
    if (!layouts_.store.usable()) {
        ImGui::TextDisabled("No configuration folder: layouts cannot be saved.");
        return;
    }
    if (readOnly) {
        ImGui::TextDisabled("Kiosk session: layouts cannot be saved.");
        return;
    }
    if (ImGui::MenuItem(ICON_FA_FLOPPY_DISK "  Save current layout as..."))
        runLayoutCommand("layout.save");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Keep the arrangement on screen under a name of your own:\n"
                          "it joins this menu and the command palette, and stays\n"
                          "from one launch to the next.");
    if (!layouts_.entries.empty() && ImGui::BeginMenu(ICON_FA_PEN "  Manage your layouts")) {
        for (const lay::Entry& e : layouts_.entries) {
            ImGui::PushID(e.slug.c_str());
            if (ImGui::BeginMenu(e.name.c_str())) {
                if (ImGui::MenuItem("Update with the current arrangement")) {
                    lay::Snapshot s = captureLayout();
                    s.name = e.name;
                    std::string slug, err;
                    if (layouts_.store.save(s, slug, err)) {
                        pom2::markPersistentStateDirty();
                        layoutStatus(tapeStatusMessage, tapeStatusUntil, lastFrameTime,
                                     "Layout \"" + e.name + "\" updated.");
                    } else {
                        layoutStatus(tapeStatusMessage, tapeStatusUntil, lastFrameTime,
                                     "Layout not saved: " + err);
                        pom2::log().warn("Layout", err);
                    }
                }
                if (ImGui::MenuItem("Rename...")) {
                    layouts_.dialog = lay::DialogState{};
                    layouts_.dialog.kind = lay::Dialog::Rename;
                    layouts_.dialog.slug = e.slug;
                    std::snprintf(layouts_.dialog.buf.data(), layouts_.dialog.buf.size(),
                                  "%s", e.name.c_str());
                    layouts_.dialog.openRequested = true;
                }
                if (ImGui::MenuItem(ICON_FA_TRASH_CAN "  Delete...")) {
                    layouts_.dialog = lay::DialogState{};
                    layouts_.dialog.kind = lay::Dialog::Delete;
                    layouts_.dialog.slug = e.slug;
                    layouts_.dialog.openRequested = true;
                }
                ImGui::EndMenu();
            }
            ImGui::PopID();
        }
        ImGui::EndMenu();
    }
}

// ── The name dialog ─────────────────────────────────────────────────────────
//
// Opened at the top level of the frame (render() calls this), never from
// inside the menu: an OpenPopup issued inside BeginMenu lives on the menu's
// ID stack, and the modal would have to be begun there too — in a menu that
// closes on the click that asked for it.

void MainWindow::renderLayoutDialogs()
{
    static const char* const kPopup = "Layout###userLayoutDialog";
    lay::DialogState& d = layouts_.dialog;
    if (d.kind == lay::Dialog::None) return;
    if (d.openRequested) {
        d.openRequested = false;
        ImGui::OpenPopup(kPopup);
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(kPopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        // Closed by ImGui (it was not opened, or Escape): forget it.
        if (!ImGui::IsPopupOpen(kPopup)) d = lay::DialogState{};
        return;
    }

    bool close = false;
    auto finish = [&](bool ok, const std::string& done, const std::string& err) {
        if (ok) {
            pom2::markPersistentStateDirty();
            layouts_.entries = layouts_.store.list();
            layoutStatus(tapeStatusMessage, tapeStatusUntil, lastFrameTime, done);
            close = true;
        } else {
            layoutStatus(tapeStatusMessage, tapeStatusUntil, lastFrameTime,
                         "Layout not changed: " + err);
            pom2::log().warn("Layout", err);
        }
    };

    if (d.kind == lay::Dialog::Delete) {
        const lay::Entry* e = lay::findBySlug(layouts_.entries, d.slug);
        if (!e) {
            close = true;
        } else {
            ImGui::Text("Delete your layout \"%s\"?", e->name.c_str());
            ImGui::TextDisabled("Its file is removed; this cannot be undone.");
            ImGui::Spacing();
            if (ImGui::Button(ICON_FA_TRASH_CAN "  Delete")) {
                std::string err;
                const std::string name = e->name;
                const bool ok = layouts_.store.remove(d.slug, err);
                finish(ok, "Layout \"" + name + "\" deleted.", err);
                close = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) close = true;
        }
    } else {
        const bool rename = d.kind == lay::Dialog::Rename;
        ImGui::TextUnformatted(rename ? "New name for this layout:"
                                      : "Name for the arrangement on screen:");
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 22.0f);   // follows the UI zoom
        const bool enter = ImGui::InputText("##layoutName", d.buf.data(), d.buf.size(),
                                            ImGuiInputTextFlags_EnterReturnsTrue |
                                            ImGuiInputTextFlags_AutoSelectAll);
        const std::string name = lay::sanitizeName(d.buf.data());
        const lay::NameCheck check =
            lay::checkName(layouts_.entries, name, rename ? d.slug : std::string());
        if (check == lay::NameCheck::Replaces)
            ImGui::TextDisabled("Replaces your layout of that name.");
        else if (check == lay::NameCheck::TakenByOther)
            ImGui::TextDisabled("Another layout already has that name.");
        else
            ImGui::TextDisabled("Kept with the panels open now and the window size.");
        const bool allowed = check == lay::NameCheck::Ok || check == lay::NameCheck::Replaces;
        ImGui::Spacing();
        ImGui::BeginDisabled(!allowed);
        const char* verb = rename ? "Rename"
                         : (check == lay::NameCheck::Replaces ? "Replace" : "Save");
        const bool go = ImGui::Button(verb) || (enter && allowed);
        ImGui::EndDisabled();
        if (go && allowed) {
            std::string slug, err;
            if (rename) {
                finish(layouts_.store.rename(d.slug, name, slug, err),
                       "Layout renamed \"" + name + "\".", err);
            } else {
                // Taken now, with the dialog up: a modal is NoSavedSettings
                // in ImGui, so it is not part of what is kept.
                lay::Snapshot s = captureLayout();
                s.name = name;
                finish(layouts_.store.save(s, slug, err),
                       "Layout \"" + name + "\" saved: View > Layout.", err);
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) close = true;
    }

    if (close) {
        d = lay::DialogState{};
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}
