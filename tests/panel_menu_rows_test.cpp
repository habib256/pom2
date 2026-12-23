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

// Every catalogued panel has a menu row — a source scan.
//
// The menus are ImGui code no test can draw, and they say per menu which
// panels they show: a row by name (`panelMenuItem(pom2::PanelId::X)`) or a
// whole group (`panelMenuGroup(...)`, the Devices submenus' `group(...)`
// lambda, the graphics-card menu's loop). A panel in a group nobody iterates
// and named by no row is reachable from the palette alone: the Card Monitor
// was, from the day it landed until 2026-12-22, while a comment and DEV.md
// both said Display ▸ Card Monitor.
//
// Panels hidden from the UI on purpose are left out: Memory Viewers 2-8
// (Tools ▸ Memory ▸ New Memory Viewer opens them). The browser-only hides
// (AI control, ADTPro Server) still need a desktop row.

#include "PanelCatalog.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <string>

#ifndef POM2_SOURCE_DIR
#define POM2_SOURCE_DIR .   // bare, as CMake passes it: POM2_STR adds the quotes
#endif
#define POM2_STR2(x) #x
#define POM2_STR(x) POM2_STR2(x)

namespace {

int g_failures = 0;
void check(bool ok, const std::string& what)
{
    if (ok) { std::printf("  ok: %s\n", what.c_str()); return; }
    std::printf("FAIL: %s\n", what.c_str());
    ++g_failures;
}

std::string slurp(const std::filesystem::path& p)
{
    std::ifstream f(p, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

void collect(const std::string& text, const std::regex& re, std::set<std::string>& out)
{
    for (std::sregex_iterator it(text.begin(), text.end(), re), end; it != end; ++it)
        out.insert((*it)[1].str());
}

}  // namespace

int main(int argc, char** argv)
{
    // A tree to scan may be given (to try the scan on another checkout).
    const std::filesystem::path src =
        std::filesystem::path(argc > 1 ? argv[1] : POM2_STR(POM2_SOURCE_DIR)) / "src";

    // The catalog rows, by enumerator name and group, read from the header.
    const std::string catalog = slurp(src / "PanelCatalog.h");
    const std::regex rowRe(R"(\{\s*PanelId::(\w+)\s*,\s*"[^"]*"\s*,\s*"(?:[^"\\]|\\.)*"\s*,\s*PanelGroup::(\w+))");
    std::size_t rows = 0;
    std::set<std::pair<std::string, std::string>> panels;
    for (std::sregex_iterator it(catalog.begin(), catalog.end(), rowRe), end; it != end; ++it) {
        panels.insert({(*it)[1].str(), (*it)[2].str()});
        ++rows;
    }
    check(rows == pom2::kPanelCount, "every catalog row read (" + std::to_string(rows) + " of " +
                                         std::to_string(pom2::kPanelCount) + ")");

    // What the menus draw: rows by name, and the groups they walk.
    std::set<std::string> named, groups;
    const std::regex itemRe(R"(panelMenuItem\(\s*(?:pom2::)?(?:PanelId|P)::(\w+))");
    const std::regex menuGroupRe(R"(panelMenuGroup\(\s*(?:pom2::)?PanelGroup::(\w+)\))");
    // Devices: `group(ICON_FA_... "  Storage", pom2::PanelGroup::DevStorage);`
    const std::regex lambdaGroupRe(R"(\bgroup\(\s*ICON_FA_\w+\s*"[^"]*"\s*,\s*(?:pom2::)?PanelGroup::(\w+)\))");
    // Graphics cards: `if (info.group == pom2::PanelGroup::DevGraphics) { panelMenuItem(info.id); ...`
    const std::regex loopGroupRe(R"(info\.group\s*==\s*(?:pom2::)?PanelGroup::(\w+)\)\s*\{?\s*panelMenuItem\(info\.id\))");
    int files = 0;
    for (const auto& e : std::filesystem::directory_iterator(src)) {
        const std::string name = e.path().filename().string();
        if (name.rfind("MainWindow_", 0) != 0 || e.path().extension() != ".cpp") continue;
        ++files;
        const std::string text = slurp(e.path());
        collect(text, itemRe, named);
        collect(text, menuGroupRe, groups);
        collect(text, lambdaGroupRe, groups);
        collect(text, loopGroupRe, groups);
    }
    check(files > 10, "the MainWindow_*.cpp sources were found");
    // The Devices lambda must still draw what it is handed.
    const std::string chrome = slurp(src / "MainWindow_Chrome.cpp");
    check(chrome.find("if (info.group == g && info.id != pom2::PanelId::Drives) panelMenuItem(info.id);") !=
              std::string::npos,
          "the Devices group lambda draws its group's rows");
    // The hidden Memory Viewers.
    const std::string panelsCpp = slurp(src / "MainWindow_Panels.cpp");
    check(panelsCpp.find("panels_.hideFromUi(pom2::memoryViewerPanel(i));") != std::string::npos,
          "Memory Viewers 2-8 are hidden from the UI");
    const std::set<std::string> hidden = {"MemViewer2", "MemViewer3", "MemViewer4", "MemViewer5",
                                          "MemViewer6", "MemViewer7", "MemViewer8"};

    // The Paint and Text editors are drawn while CLOSED too: closed from a
    // menu or the palette, their "Keep this page on screen" hold lets go on
    // that frame (bug hunt 2026-12-22). Drawn only while open, the hold
    // outlived the window until it was opened again.
    for (const char* id : {"HgrPaint", "TextEditor"}) {
        const std::regex always(std::string(R"(draw\(P::)") + id +
                                R"(,(?:(?!\bdraw\()[\s\S])*?/\*always=\*/true\))");
        check(std::regex_search(panelsCpp, always), std::string(id) + " is drawn while closed");
    }
    check(panelsCpp.find("hgrPaintEditor->noteWindowHidden()") != std::string::npos &&
              panelsCpp.find("textEditor_->noteWindowHidden()") != std::string::npos,
          "the closed editors release their page hold");

    for (const auto& [id, group] : panels) {
        if (hidden.count(id)) continue;
        check(named.count(id) || groups.count(group),
              id + " (" + group + ") has a menu row");
    }
    for (const std::string& id : named) {
        bool known = false;
        for (const auto& p : panels) known |= p.first == id;
        check(known, "panelMenuItem names a catalogued panel: " + id);
    }

    if (g_failures) {
        std::printf("panel_menu_rows: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("panel_menu_rows: all passed\n");
    return 0;
}
