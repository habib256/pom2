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

// View ▸ Layout's "Previous layout" and personal layouts (UserLayouts.h).
// This pins the policy the ImGui half relies on:
//   * a name the user typed is kept safe to show (no control characters, no
//     "##" that would hide the rest in a menu, cut on a code-point boundary);
//   * the file name made from it can hold no path separator, is ASCII, folds
//     French accents, avoids Windows device names, and is unique;
//   * the file round-trips, refuses what is not a layout or is newer;
//   * a window's DockId naming a node the text does not define (in a line
//     ImGui reads: readDockLine) is removed —
//     loading such a text while that window is live asserts in ImGui and
//     crashes a release build;
//   * the undo slot swaps, so "Previous layout" twice is back where it was;
//   * the store saves, replaces by name, renames (moving the file), deletes,
//     keeps its "previous" file out of the list, and leaves no temp file.

#include "TestTempPath.h"
#include "UserLayouts.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace {

int g_failures = 0;
void check(bool ok, const std::string& what)
{
    if (ok) { std::printf("  ok: %s\n", what.c_str()); return; }
    std::printf("FAIL: %s\n", what.c_str());
    ++g_failures;
}

namespace lay = pom2::layouts;

/// What ImGui writes, trimmed: the dock space with two leaves, a window in
/// each, and one window that once lived in a node that is gone.
const char* const kIni =
    "[Window][WindowOverViewport_11111111]\n"
    "Pos=0,40\n"
    "Size=1280,700\n"
    "Collapsed=0\n"
    "\n"
    "[Window][Apple II Screen]\n"
    "Pos=0,40\n"
    "Size=800,700\n"
    "Collapsed=0\n"
    "DockId=0x00000001,0\n"
    "\n"
    "[Window][Debugger]\n"
    "Pos=800,40\n"
    "Size=480,700\n"
    "Collapsed=0\n"
    "DockId=0x00000002,0\n"
    "\n"
    "[Window][Watch]\n"
    "Pos=60,60\n"
    "Size=300,200\n"
    "Collapsed=0\n"
    "DockId=0x0000ABCD,1\n"
    "\n"
    "[Docking][Data]\n"
    "DockSpace     ID=0x8B93E3BD Window=0xA787BDB4 Pos=0,40 Size=1280,700 Split=X\n"
    "  DockNode    ID=0x00000001 Parent=0x8B93E3BD SizeRef=800,700 CentralNode=1 Selected=0x1\n"
    "  DockNode    ID=0x00000002 Parent=0x8B93E3BD SizeRef=480,700 Selected=0x2\n"
    "\n";

lay::Snapshot sample(const std::string& name)
{
    lay::Snapshot s;
    s.name = name;
    s.openPanels = {"panel.debugger", "panel.watch"};
    s.monitorFrame = false;
    s.pageMonitorSplit = false;
    s.pageMonitorVertical = true;
    s.windowW = 1280;
    s.windowH = 800;
    s.imguiIni = kIni;
    return s;
}

void testNames()
{
    std::printf("names\n");
    check(lay::sanitizeName("  Laptop  ") == "Laptop", "ends trimmed");
    check(lay::sanitizeName("a\tb\nc") == "a b c", "control characters become spaces");
    check(lay::sanitizeName("C## demo") == "C# demo", "\"##\" cannot hide the rest of a menu label");
    check(lay::sanitizeName("###x") == "#x", "\"###\" cannot change an ImGui id");
    check(lay::sanitizeName("\xFF\xFE ok") == "ok", "invalid UTF-8 dropped");
    check(lay::sanitizeName("a\xE0\x80\x80\xED\xA0\x80\xF4\x90\x80\x80z") == "az",
          "overlong, surrogate and out-of-range UTF-8 dropped");
    check(lay::sanitizeName("   ").empty(), "blank is empty");
    {
        std::string longName;
        for (int i = 0; i < 40; ++i) longName += "\xC3\xA9";   // é, 2 bytes each
        const std::string cut = lay::sanitizeName(longName);
        check(cut.size() == lay::kMaxNameBytes, "cut at kMaxNameBytes");
        check(cut.size() % 2 == 0 && cut.substr(cut.size() - 2) == "\xC3\xA9",
              "cut on a code-point boundary");
    }
    check(lay::sameName("Laptop", " laptop "), "same name: case-blind, trimmed");
    check(!lay::sameName("Laptop", "Laptop 2"), "different names differ");
    check(lay::sameName("\xC3\x89" "cran", "\xC3\xA9" "cran") && lay::sameName("\xC3\x89" "cran", "ecran"),
          "same name: accent-blind (they would share a file name)");
    check(!lay::sameName("", ""), "two blanks are not a name");
}

void testSlugs()
{
    std::printf("slugs\n");
    check(lay::slugFor("My Laptop") == "my-laptop", "spaces become one dash");
    check(lay::slugFor("\xC3\x89" "cran portable") == "ecran-portable", "French accents fold");
    check(lay::slugFor("c\xC5\x93ur") == "coeur", "oe ligature folds");
    check(lay::slugFor("../../etc/passwd") == "etc-passwd", "no path separator survives");
    check(lay::slugFor("C:\\Users\\x") == "c-users-x", "no backslash or drive colon");
    check(lay::slugFor("___") == "layout", "nothing usable: \"layout\"");
    check(lay::slugFor("CON") == "con-layout", "Windows device names avoided");
    check(lay::slugFor("_hidden") == "hidden", "a slug never starts with '_'");
    check(lay::slugFor(std::string(100, 'a')).size() == lay::kMaxSlugBytes, "slug length capped");
    check(lay::isValidSlug("my-laptop"), "valid slug accepted");
    check(!lay::isValidSlug("_previous"), "the undo stem is not a slug");
    check(!lay::isValidSlug("../x") && !lay::isValidSlug("a/b") && !lay::isValidSlug(""),
          "traversal and empty refused");
    check(!lay::isValidSlug("nul"), "device name refused as a slug");

    std::vector<lay::Entry> e = {{"Laptop", "laptop"}, {"Laptop!", "laptop-2"}};
    check(lay::uniqueSlug("laptop?", e) == "laptop-3", "unique slug skips taken ones");
    check(lay::uniqueSlug("Desk", e) == "desk", "a free slug is kept");
}

void testOrderAndChecks()
{
    std::printf("order and name checks\n");
    std::vector<lay::Entry> e = {{"zeta", "zeta"}, {"Alpha", "alpha"}, {"beta", "beta"}};
    lay::sortEntries(e);
    check(e[0].name == "Alpha" && e[1].name == "beta" && e[2].name == "zeta",
          "sorted by name, case-blind");
    check(lay::checkName(e, "BETA", "") == lay::NameCheck::Replaces,
          "saving under an existing name replaces it (asked)");
    check(lay::checkName(e, "BETA", "zeta") == lay::NameCheck::TakenByOther,
          "renaming onto another layout's name refused");
    check(lay::checkName(e, "Beta", "beta") == lay::NameCheck::Ok,
          "renaming a layout to its own name in another case is fine");
    check(lay::checkName(e, "  ", "") == lay::NameCheck::Empty, "blank refused");
    check(lay::checkName(e, "gamma", "") == lay::NameCheck::Ok, "a new name is free");
}

void testFormat()
{
    std::printf("file format\n");
    const lay::Snapshot s = sample("Grouik's laptop");
    lay::Snapshot back;
    std::string err;
    check(lay::parse(lay::serialize(s), back, err), "round trip parses");
    check(back.name == s.name && back.openPanels == s.openPanels &&
          back.monitorFrame == s.monitorFrame &&
          back.pageMonitorSplit == s.pageMonitorSplit && back.pageMonitorVertical && back.windowW == 1280 && back.windowH == 800,
          "header fields round trip");
    check(back.imguiIni == s.imguiIni, "ImGui text round trips byte for byte");

    {
        std::string crlf = lay::serialize(s);
        std::string conv;
        for (char c : crlf) { if (c == '\n') conv += '\r'; conv += c; }
        lay::Snapshot b2;
        check(lay::parse(conv, b2, err) && b2.name == s.name, "CRLF header (a file edited on Windows)");
    }
    lay::Snapshot junk;
    check(!lay::parse("pom2_layout=1beta\n[imgui.ini]\n[Window][a]\n", junk, err),
          "partial version number refused");
    check(lay::parse("pom2_layout=1\nwindow=800x600oops\n[imgui.ini]\n[Window][a]\n", junk, err)
          && junk.windowH == 0, "partial window dimensions ignored");
    check(!lay::parse("hello\n", junk, err), "a stray file is not a layout");
    check(!lay::parse("pom2_layout=2\nname=x\n[imgui.ini]\n[Window][a]\n", junk, err),
          "a newer format is refused");
    check(!lay::parse("pom2_layout=1\nname=x\n", junk, err), "no ImGui text refused");
    {
        lay::Snapshot b3;
        const std::string t = "pom2_layout=1\nname=x\nfuture_key=7\nwindow=5x5\n[imgui.ini]\n[Window][a]\n";
        check(lay::parse(t, b3, err), "unknown keys ignored");
        check(b3.windowW == 0 && b3.windowH == 0, "an absurd window size is no size");
        check(b3.monitorFrame, "absent monitor_frame keeps the default");
    }
    {
        lay::Snapshot noWin = s;
        noWin.windowW = noWin.windowH = 0;
        check(lay::serialize(noWin).find("window=") == std::string::npos,
              "no size written when none was taken");
    }
}

// A layout names panels by their catalog command id, never a preset: the
// presets are actions (View > Layout), and one that is removed (French Touch
// Dev, 2026-11-30) leaves no trace in a kept layout. The extra Memory Viewers
// are catalogued panels like any other ("panel.memviewer2" ...), so a layout
// keeps which ones were open; an id this POM2 no longer knows survives the
// file and is skipped when the layout is applied (MainWindow_Layouts.cpp
// opens only what kPanelCatalog names).
void testPanelIds()
{
    std::printf("panel ids\n");
    lay::Snapshot s = sample("two viewers");
    s.openPanels = {"panel.memviewer", "panel.memviewer2", "panel.memviewer5", "panel.gone"};
    lay::Snapshot back;
    std::string err;
    check(lay::parse(lay::serialize(s), back, err), "layout with several viewers parses");
    check(back.openPanels == s.openPanels, "every viewer id, and an unknown one, round trips");
    check(lay::serialize(s).find("layout.") == std::string::npos, "a layout file names no preset");
}

void testRenamedWindows()
{
    std::printf("renamed windows\n");
    const std::string old =
        "[Window][Watch]\nPos=1,1\n\n"
        "[Window][CRT Settings (Composite NTSC)]\nPos=60,60\nSize=420,860\nDockId=0x00000002,3\n\n"
        "[Docking][Data]\nDockSpace ID=0x00000002 Window=0x1 Pos=0,0 Size=10,10\n";
    const std::string out = lay::renameLegacyWindows(old);
    check(out.find("[Window][CRT Settings]\nPos=60,60\nSize=420,860\nDockId=0x00000002,3") != std::string::npos,
          "the renamed window keeps its place and its dock node");
    check(out.find("Composite NTSC") == std::string::npos, "the old name is gone");
    check(out.find("[Window][Watch]\nPos=1,1") != std::string::npos, "the other windows are untouched");
    check(lay::renameLegacyWindows(out) == out, "idempotent");
    const std::string both = "[Window][CRT Settings]\nPos=5,5\n\n" + old;
    check(lay::renameLegacyWindows(both) == both, "a layout that already has the present name is left alone");
    const std::string inText = "[Window][A]\nName=x [Window][CRT Settings (Composite NTSC)]\n";
    check(lay::renameLegacyWindows(inText) == inText, "only a section header at the start of a line");
    const std::string mention = "; backup of [Window][CRT Settings]\n";
    check(lay::renameLegacyWindows(mention + old) == mention + out,
          "mention of the present header does not block the migration");
    const std::string partial = "[Window][CRT Settings (Composite NTSC)] extra\n";
    check(lay::renameLegacyWindows(partial + old) == partial + out,
          "a partial header is left alone");
    check(lay::renameLegacyWindows("").empty(), "empty text stays empty");
}

void testDanglingDockIds()
{
    std::printf("dangling DockIds\n");
    const std::string out = lay::dropDanglingDockIds(kIni);
    check(out.find("DockId=0x0000ABCD") == std::string::npos, "DockId of a missing node removed");
    check(out.find("DockId=0x00000001,0") != std::string::npos &&
          out.find("DockId=0x00000002,0") != std::string::npos, "DockIds of real nodes kept");
    check(out.find("[Window][Watch]") != std::string::npos &&
          out.find("Size=300,200") != std::string::npos, "the window's other lines kept");
    check(out.find("[Docking][Data]") != std::string::npos, "the dock tree kept");
    check(lay::dropDanglingDockIds(out) == out, "idempotent");
    const std::string noDock = "[Window][A]\nPos=1,1\nDockId=0x00000005\n";
    check(lay::dropDanglingDockIds(noDock).find("DockId") == std::string::npos,
          "no dock tree: every DockId goes (the windows float)");
    const std::string crlf = "[Window][A]\r\nDockId=0x00000005\r\n[Docking][Data]\r\n"
                             "DockSpace ID=0x00000005 Window=0x1 Pos=0,0 Size=10,10\r\n";
    check(lay::dropDanglingDockIds(crlf).find("DockId=0x00000005") != std::string::npos,
          "CRLF text read the same");
    const std::string bogusNode = "[Window][A]\nDockId=0x00000005\n[Docking][Data]\n"
                                  "; DockSpace ID=0x00000005 Pos=0,0 Size=10,10\n";
    check(lay::dropDanglingDockIds(bogusNode).find("DockId=") == std::string::npos,
          "a comment does not define a dock node");
    const std::string badId = "[Window][A]\nDockId=0x00000005junk\n[Docking][Data]\n"
                              "DockSpace ID=0x00000005 Pos=0,0 Size=10,10\n";
    check(lay::dropDanglingDockIds(badId).find("DockId=") == std::string::npos,
          "a window dock ID with trailing junk is removed");
    // A line ImGui skips (DockSettingsHandler_ReadLine @ b334d19b) defines no
    // node: a window kept docked into it reached a node ImGui never built,
    // a null dereference in a release build.
    const char* const skipped[] = {
        "DockNode ID=0x00000007 Pos=10,10\n",                          // a root with no Size
        "DockNode ID=0x00000007 Parent=0x00000000 SizeRef=1,1\n",      // Parent=0
        "DockSpace ID=0x00000007 Window=0x00000000 Pos=0,0 Size=9,9\n", // Window=0
    };
    for (const char* line : skipped) {
        const std::string text = std::string("[Window][A]\nDockId=0x00000007,0\n[Docking][Data]\n") + line;
        check(lay::dropDanglingDockIds(text).find("DockId=") == std::string::npos,
              std::string("a line ImGui skips defines no node: ") + line);
    }
    lay::DockLine node;
    check(lay::readDockLine("DockNode ID=0x00000007 Pos=0x10,5 Size=9,9", node) && node.id == 7,
          "Pos read as %i reads, hexadecimal included");
}

/// The ids the text's dock section defines in lines ImGui reads.
std::vector<uint32_t> readableNodes(const std::string& ini)
{
    std::vector<uint32_t> ids;
    std::istringstream in(ini);
    std::string line;
    bool inDocking = false;
    while (std::getline(in, line)) {
        if (!line.empty() && line[0] == '[') { inDocking = line == "[Docking][Data]"; continue; }
        lay::DockLine node;
        if (inDocking && lay::readDockLine(line, node)) ids.push_back(node.id);
    }
    return ids;
}

void testDanglingDockIdsCut()
{
    std::printf("dangling DockIds, a layout cut anywhere\n");
    // The last node is a childless floating root with a window docked in it:
    // cut inside its line, the tree stays sound (ImGui skips the line), so
    // only dropDanglingDockIds stands between that window and a null node.
    const std::string ini = std::string(kIni).substr(0, std::string(kIni).find("[Docking][Data]")) +
        "[Window][Floating]\nPos=100,100\nSize=300,200\nCollapsed=0\nDockId=0x00000009,0\n\n" +
        std::string(kIni).substr(std::string(kIni).find("[Docking][Data]")) +
        "DockNode      ID=0x00000009 Pos=100,100 Size=300,200 Selected=0x3\n";
    int sound = 0;
    bool allKept = true;
    for (std::size_t at = 0; at <= ini.size(); ++at) {
        lay::Snapshot s = sample("Cut"), back;
        s.imguiIni = ini.substr(0, at);
        std::string err;
        if (!lay::parse(lay::serialize(s), back, err)) continue;
        ++sound;
        const std::string out = lay::dropDanglingDockIds(back.imguiIni);
        const std::vector<uint32_t> ids = readableNodes(out);
        for (auto pos = out.find("\nDockId=0x"); pos != std::string::npos; pos = out.find("\nDockId=0x", pos + 1)) {
            const auto id = static_cast<uint32_t>(std::strtoul(out.c_str() + pos + 10, nullptr, 16));
            if (std::find(ids.begin(), ids.end(), id) == ids.end()) allKept = false;
        }
        if (!allKept) { check(false, "a DockId kept for a node ImGui does not read, cut at " + std::to_string(at)); break; }
    }
    check(sound > 0, "some cuts parse");
    check(allKept, "every DockId kept names a node in a line ImGui reads");
}

void testUndoSlot()
{
    std::printf("undo slot\n");
    lay::UndoSlot u;
    check(!u.has(), "empty at start");
    check(!u.swap(sample("cur")).has_value() && !u.has(),
          "nothing kept: Previous does nothing and keeps nothing");
    u.remember(sample("mine"));                       // a preset is chosen
    check(u.has() && u.peek()->name == "mine", "the replaced layout is kept");
    auto back = u.swap(sample("preset"));             // Previous layout
    check(back && back->name == "mine", "Previous gives it back");
    check(u.peek() && u.peek()->name == "preset", "and keeps the preset in its place");
    auto again = u.swap(sample("mine"));              // Previous layout, again
    check(again && again->name == "preset" && u.peek()->name == "mine",
          "choosing it again swaps back");
}

std::filesystem::path scratchDir()
{
    const auto t = std::chrono::steady_clock::now().time_since_epoch().count();
    return pom2test::tempDir() /
           ("pom2_user_layouts_" + std::to_string(static_cast<long long>(t)));
}

bool hasTempDebris(const std::filesystem::path& dir)
{
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec))
        if (e.path().filename().string().find(".pom2tmp") != std::string::npos) return true;
    return false;
}

void testStore()
{
    std::printf("store\n");
    const std::filesystem::path dir = scratchDir() / "layouts";   // created by the first save
    lay::Store st(dir);
    std::string slug, err;

    check(st.list().empty(), "missing directory lists nothing");
    lay::Snapshot none;
    check(!st.load("laptop", none, err), "loading a missing layout fails cleanly");

    check(st.save(sample("Laptop"), slug, err) && slug == "laptop", "saved as laptop.pom2layout");
    check(std::filesystem::exists(dir / "laptop.pom2layout"), "file written");
    check(st.save(sample("\xC3\x89" "cran"), slug, err) && slug == "ecran", "second layout");
    auto list = st.list();
    check(list.size() == 2 && list[0].name == "\xC3\x89" "cran" && list[1].name == "Laptop",
          "listed by name with the display name kept");

    lay::Snapshot replaced = sample("LAPTOP");
    replaced.openPanels = {"panel.disklibrary"};
    check(st.save(replaced, slug, err) && slug == "laptop", "same name replaces, file kept");
    list = st.list();
    check(list.size() == 2, "no duplicate made");
    lay::Snapshot got;
    check(st.load("laptop", got, err) && got.openPanels.size() == 1 && got.name == "LAPTOP",
          "the replacement is what loads, under its new spelling");

    const auto future = dir / "future.pom2layout";
    const std::string futureText = "pom2_layout=2\nname=Future\n";
    std::ofstream(future) << futureText;
    check(!st.save(sample("Future"), slug, err) && !st.rename("laptop", "Future", slug, err),
          "new saves and renames preserve unsupported layouts");
    std::ifstream retained(future);
    check(std::string(std::istreambuf_iterator<char>(retained), {}) == futureText,
          "future layout bytes preserved");
    retained.close();
    lay::Snapshot oversized = sample("Laptop");
    oversized.imguiIni.resize(lay::kMaxFileBytes, ' ');
    check(!st.save(oversized, slug, err) && st.load("laptop", got, err) && got.name == "LAPTOP",
          "oversized replacement preserves the readable original");

    lay::Snapshot blank = sample("   ");
    check(!st.save(blank, slug, err), "a blank name is refused");

    check(st.rename("laptop", "Desk", slug, err) && slug == "desk", "rename moves the file");
    check(!std::filesystem::exists(dir / "laptop.pom2layout") &&
          std::filesystem::exists(dir / "desk.pom2layout"), "old file gone, new one there");
    check(!st.rename("desk", "\xC3\xA9" "cran", slug, err), "rename onto another's name refused");
    check(st.rename("desk", "DESK", slug, err) && slug == "desk", "case-only rename stays in place");

    check(st.saveUndo(sample(""), err), "previous arrangement written");
    check(std::filesystem::exists(dir / "_previous.pom2layout"), "as _previous.pom2layout");
    check(st.list().size() == 2, "and never listed as a layout");
    lay::Snapshot undo;
    check(st.loadUndo(undo) && undo.imguiIni == kIni, "and read back");

    {   // junk in the folder: not ours, skipped
        std::ofstream(dir / "notes.txt") << "x";
        std::ofstream(dir / "empty-body.pom2layout") << "pom2_layout=1\n[imgui.ini]\n";
        std::ofstream(dir / "truncated.pom2layout") << "pom2_layout=1\nname=Truncated\n";
        std::ofstream(dir / "broken.pom2layout") << "not a layout\n";
        std::ofstream(dir / "Bad Name.pom2layout") << lay::serialize(sample("x"));
    }
    check(st.list().size() == 2, "junk, broken and hand-named files skipped");
    check(!st.load("../layouts/desk", got, err), "a slug with a path is refused");
    check(!st.remove("../desk", err), "remove refuses a path");

    check(st.remove("desk", err) && st.list().size() == 1, "delete");
    check(!st.remove("desk", err), "deleting twice reports it");
    check(!hasTempDebris(dir), "no temp file left behind");

    std::error_code ec;
    std::filesystem::remove_all(dir.parent_path(), ec);

    lay::Store nowhere;
    check(!nowhere.usable() && nowhere.list().empty() && !nowhere.save(sample("x"), slug, err),
          "no configuration folder: nothing saved, nothing listed");
}

// A dock tree ImGui cannot build is refused, or left out of imgui.ini: it only
// asserts it, and a release build crashed on a file cut short and hung on a
// node that was its own parent (2026-12-14).
void testDamagedDockTree()
{
    std::printf("damaged dock trees\n");
    const std::string ini = kIni;
    check(lay::dockTreeIsSound(ini), "a whole tree is sound");
    check(lay::dropDamagedDocking(ini) == ini, "and left as it is");
    const std::string header = "[Docking][Data]\n";
    const std::size_t tree = ini.find(header) + header.size();
    check(lay::dockTreeIsSound(ini.substr(0, tree)), "no node at all is sound");
    // Cut everywhere inside the tree. Two cuts may be sound: before its first
    // line can be read, and once its last node's fields are all there.
    const std::size_t root = ini.find("Size=1280,700", tree);
    const std::size_t last = ini.find("Parent=0x8B93E3BD", ini.find("ID=0x00000002")) + 17;
    for (std::size_t at = ini.find("Split=X", tree) + 7; at < last; ++at)
        if (lay::dockTreeIsSound(ini.substr(0, at))) { check(false, "a tree cut short passed"); break; }
    check(root != std::string::npos, "the fixture has its root");
    const std::string cut = ini.substr(0, ini.find("  DockNode    ID=0x00000002"));
    const std::string kept = lay::dropDamagedDocking(cut);
    check(kept.find("DockNode") == std::string::npos && kept.find("DockId") == std::string::npos &&
          kept.find("[Docking]") == std::string::npos, "the damaged tree is taken out");
    check(kept.find("[Window][Debugger]\nPos=800,40\nSize=480,700") != std::string::npos, "the windows stay");
    const std::string h = "[Docking][Data]\n", leaf = " SizeRef=1,1\n";
    check(!lay::dockTreeIsSound(h + "DockNode ID=0x00000002 Parent=0x00000002" + leaf), "its own parent");
    check(!lay::dockTreeIsSound(h + "DockNode ID=0x00000002 Parent=0x00000003" + leaf +
                                "DockNode ID=0x00000003 Parent=0x00000002" + leaf), "each other's parent");
    check(!lay::dockTreeIsSound(h + "DockNode ID=0x00000002 Pos=0,0 Size=9,9\nDockNode ID=0x00000002 Pos=0,0 Size=9,9\n"),
          "one name for two nodes");
    // The same trees in the other forms ImGui reads: a lone CR as line end,
    // text between the header's brackets, a type after "###". Taken for "no
    // docking section", they reached ImGui and hung it (2026-12-23).
    const auto withCr = [](std::string t) { for (char& c : t) if (c == '\n') c = '\r'; return t; };
    const auto header2 = [&](std::string t, const std::string& to) { return t.replace(t.find(header), header.size() - 1, to); };
    const std::string own = h + "DockNode ID=0x00000002 Parent=0x00000002" + leaf;
    for (const std::string& bad : {cut, own})
        for (const std::string& form : {withCr(bad), header2(bad, "[Docking] [Data]"), header2(bad, "[x###Docking]-[Data]"),
                                        header2(bad, "[Docking][Data]\n[broken]")}) {
            check(!lay::dockTreeIsSound(form), "a damaged tree in another form ImGui reads");
            check(lay::dropDamagedDocking(form).find("DockNode") == std::string::npos, "and it is taken out");
        }
    check(lay::dockTreeIsSound(withCr(ini)) && lay::dropDamagedDocking(withCr(ini)) == withCr(ini), "a sound tree with CR ends stays");
    const auto withCrlf = [](const std::string& t) {
        std::string out;
        for (const char c : t) { if (c == '\n') out += '\r'; out += c; }
        return out;
    };
    check(lay::dropDamagedDocking(withCrlf(ini)) == withCrlf(ini), "a sound CRLF text is unchanged");
    check(lay::dropDanglingDockIds(withCrlf(ini)) == withCrlf(lay::dropDanglingDockIds(ini)), "CRLF loses the same DockIds as LF");
    const std::string stale = "[Window][A]\rDockId=0x00000009,0\rPos=1,2\r";
    check(lay::dropDanglingDockIds(stale) == "[Window][A]\rPos=1,2\r", "a stale DockId between CRs is dropped");
    lay::Snapshot s = sample("Cut"), back;
    s.imguiIni = cut;
    std::string err;
    check(!lay::parse(lay::serialize(s), back, err) && err.find("damaged") != std::string::npos,
          "a layout file cut short is refused, and says so");
}

} // namespace

int main()
{
    testDamagedDockTree();
    testNames();
    testSlugs();
    testOrderAndChecks();
    testFormat();
    testPanelIds();
    testRenamedWindows();
    testDanglingDockIds();
    testDanglingDockIdsCut();
    testUndoSlot();
    testStore();
    if (g_failures) {
        std::printf("user_layouts: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("user_layouts: all passed\n");
    return 0;
}
