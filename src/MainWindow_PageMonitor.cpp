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

// MainWindow_PageMonitor — Tools ▸ Page Inspector in the window: its draw, the
// memory it reads, and the settings it keeps. The window itself is portable
// (hgrpaint/PageMonitorView.h, rules in hgrpaint/PageMonitor.h); it renders
// through the Paint editor's host (Pom2HgrPaintHost: the same scratch display
// as the live screen, the machine's own font for TEXT) and shares nothing
// else with the editor — two tools, two windows (owner, 2026-11-29).

#include "MainWindow.h"

#include "EmulationController.h"
#include "Memory.h"
#include "PanelCatalog.h"
#include "Pom2HgrPaintHost.h"
#include "Settings.h"
#include "hgrpaint/PageMonitorView.h"
#include "imgui.h"

#include <memory>
#include <string>

hgrpaint::PageMonitorView& MainWindow::pageMonitorView()
{
    // Built on first use: settings restore, a layout preset or the first draw.
    if (!pageMonitor_)
        pageMonitor_ = std::make_unique<hgrpaint::PageMonitorView>(hgrPaintHost.get());
    return *pageMonitor_;
}

void MainWindow::renderPageMonitorWindow()
{
    bool& open = show(pom2::PanelId::PageMonitor);
    if (!open) return;

    // The title is the catalog's, the identity "###PageMonitor": renaming the
    // window is one string in PanelCatalog.h, and the layouts (MainWindow.cpp
    // docks "PageMonitor") and the user's saved dock place keep finding it.
    static const std::string title =
        std::string(pom2::panelInfo(pom2::PanelId::PageMonitor).title) + "###PageMonitor";

    ImGui::SetNextWindowSize(ImVec2(hgrpaint::kHiresWidth * 3.0f + 60.0f,
                                    hgrpaint::kHiresHeight * 1.5f + 140.0f),
                             ImGuiCond_FirstUseEver);
    if (ImGui::Begin(title.c_str(), &open)) {
        // 64 KB of main RAM (+ the //e's aux bank) under the state lock, and
        // nothing else under it: the pages are decoded and rendered from the
        // copy, unlocked. A tab hidden behind another takes no copy.
        {
            auto st = controller->lockState();
            const Memory& mem = st.memory();
            hgrPaintMem_.assign(mem.data(), mem.data() + 0x10000);
            if (mem.isIIE())
                hgrPaintAux_.assign(mem.videoAuxData(), mem.videoAuxData() + 0x10000);
            else
                hgrPaintAux_.clear();
        }
        pageMonitorView().render(hgrPaintMem_, hgrPaintAux_.empty() ? nullptr : &hgrPaintAux_);
    }
    ImGui::End();
}

// Its own keys, none of the Paint editor's: the editor's Monitor and Split
// boxes were never saved (1.2.7), so there is nothing of theirs to carry
// over. Absent keys give the owner's defaults — split, the page on screen
// beside the page not displayed (hgrpaint::kDefault*); a user who unticks
// Split keeps it unticked.
void MainWindow::restorePageMonitorSettings()
{
    hgrpaint::PageMonitorView::Session s;
    s.split  = settings->getBool("page_monitor_split", hgrpaint::kDefaultSplit);
    s.vertical = settings->getBool("page_monitor_vertical", false);
    s.a      = hgrpaint::decodePane(
        settings->getInt("page_monitor_a", hgrpaint::encodePane(hgrpaint::kDefaultPaneA)),
        hgrpaint::kDefaultPaneA, true, true);
    s.b      = hgrpaint::decodePane(
        settings->getInt("page_monitor_b", hgrpaint::encodePane(hgrpaint::kDefaultPaneB)),
        hgrpaint::kDefaultPaneB, true, true);
    s.zoom   = settings->getInt ("page_monitor_zoom", 0);
    s.colour = settings->getBool("page_monitor_colour", true);
    // restoreSession narrows the panes to what this host can draw.
    pageMonitorView().restoreSession(s);
}

void MainWindow::savePageMonitorSettings()
{
    // Never built this session: what was read is still what is stored.
    if (!pageMonitor_) return;
    const auto s = pageMonitor_->session();
    settings->setBool("page_monitor_split",  s.split);
    settings->setBool("page_monitor_vertical", s.vertical);
    settings->setInt ("page_monitor_a",      hgrpaint::encodePane(s.a));
    settings->setInt ("page_monitor_b",      hgrpaint::encodePane(s.b));
    settings->setInt ("page_monitor_zoom",   s.zoom);
    settings->setBool("page_monitor_colour", s.colour);
}
