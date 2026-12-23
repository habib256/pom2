// SPDX-License-Identifier: GPL-3.0-or-later
#include "DiskCommander_ImGui.h"
#include "ProDOSDiskFs.h"
#include "LineEndings.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;

void put(const fs::path& path, const std::string& text)
{
    std::ofstream(path, std::ios::binary) << text;
}

std::string get(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// The window with a host folder in its active pane, and the keys and clicks
// a person would use on the first file there.
struct HostPane {
    std::string folder;
    pom2::DiskCommander_ImGui window;

    explicit HostPane(const fs::path& path) : folder(path.string()), window(host(folder))
    {
        window.open();
        frame();
        frame();
        key(ImGuiKey_Tab);         // the restored folder is the other pane
        key(ImGuiKey_Home);        // the first file
    }
    static pom2::DiskCommanderHost host(const std::string& folder)
    {
        pom2::DiskCommanderHost h;
        h.readFavorite = [folder](int slot) { return slot == 11 ? folder : std::string{}; };
        h.saveFavorite = [](int, const std::string&) {};
        return h;
    }
    void frame()
    {
        ImGui::NewFrame();
        window.render();
        ImGui::Render();
    }
    void key(ImGuiKey k)
    {
        auto& io = ImGui::GetIO();
        io.AddKeyEvent(k, true);
        frame();
        io.AddKeyEvent(k, false);
        frame();
        frame();
    }
    ImGuiWindow* dialog()
    {
        for (auto* w : ImGui::GetCurrentContext()->Windows)
            if (w->Active && !std::strcmp(w->Name, "Disk tools")) return w;
        return nullptr;
    }
    void clickAt(ImVec2 at)
    {
        auto& io = ImGui::GetIO();
        io.AddMousePosEvent(at.x, at.y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        frame();
    }
    // Sweeps the dialog until the pointer is over the item, then clicks it.
    bool click(const char* label)
    {
        auto* w = dialog();
        if (!w) return false;
        const auto id = w->GetID(label);
        for (float y = w->Pos.y + 4; y < w->Pos.y + w->Size.y; y += 8)
            for (float x = w->Pos.x + 12; x < w->Pos.x + w->Size.x; x += 24) {
                ImGui::GetIO().AddMousePosEvent(x, y);
                frame();
                if (ImGui::GetCurrentContext()->HoveredId != id) continue;
                clickAt({x, y});
                return true;
            }
        return false;
    }
    bool type(const char* text)
    {
        auto* w = dialog();
        if (!w) return false;
        clickAt({w->Pos.x + w->Size.x * .5f, w->Pos.y + w->Size.y * .4f});
        if (!ImGui::GetIO().WantTextInput) return false;
        key(ImGuiKey_Home);
        ImGui::GetIO().AddInputCharactersUTF8(text);
        frame();
        frame();
        return true;
    }
};

// Escape in the F4 editor used to put the text back as it was when the field
// took the focus; a save used to turn every line ending into LF.
bool editorKeepsTextAndEndings(const fs::path& dir)
{
    const auto file = dir / "NOTE.TXT";
    put(file, "ONE\r\nTWO\r\n");
    bool ok = false;
    {
        HostPane pane(dir);
        pane.key(ImGuiKey_F4);
        ok = pane.type("NEW ");
        pane.key(ImGuiKey_Escape);
        ok = ok && pane.dialog() && pane.click("Keep editing") && pane.click("Save changes") &&
             !pane.dialog();
    }
    // The caret is on the line that was clicked, whichever it is: take the
    // typed text out and the original bytes must be left.
    auto saved = get(file);
    const auto typed = saved.find("NEW ");
    if (typed != std::string::npos) saved.erase(typed, 4);
    ok = ok && typed != std::string::npos && saved == "ONE\r\nTWO\r\n";
    if (!ok) std::fprintf(stderr, "F4 editor: Escape or the line endings (%zu bytes)\n", saved.size());
    // Escape with nothing typed closes the editor without a question.
    {
        HostPane pane(dir);
        pane.key(ImGuiKey_F4);
        const bool opened = pane.dialog() != nullptr;
        pane.key(ImGuiKey_Escape);
        if (!opened || pane.dialog()) { ok = false; std::fprintf(stderr, "F4 editor: Escape on a clean text\n"); }
    }
    fs::remove(file);
    return ok;
}

bool lineEndings()
{
    const auto edit = [](const std::string& was, const std::string& now) {
        const auto out = pom2::commander::restoreLineEndings({was.begin(), was.end()}, now);
        return std::string(out.begin(), out.end());
    };
    const bool ok =
        edit("a\nb\n", "a\nx\nb\n") == "a\nx\nb\n" &&
        edit("a\r\nb\r\n", "a\nx\nb\n") == "a\r\nx\r\nb\r\n" &&
        edit("a\rb\r", "a\nx\nb\n") == "a\rx\rb\r" &&
        edit("a", "a\nb") == "a\nb" && edit("", "") == "" && edit("a\r\n", "") == "" &&
        // Mixed: untouched lines keep their own, an edited or new one takes
        // the ending most lines have.
        edit("a\nb\r\nc\rd\r\ne", "a\nb\nc\nd\ne") == "a\nb\r\nc\rd\r\ne" &&
        edit("a\nb\r\nc\rd\r\ne", "a\nb\nX\nd\ne") == "a\nb\r\nX\r\nd\r\ne" &&
        edit("a\nb\r\nc\rd\r\ne", "a\nb\nN\nc\nd\ne") == "a\nb\r\nN\r\nc\rd\r\ne" &&
        edit("a\nb\r\nc\rd\r\ne", "a\nc\nd\ne") == "a\nc\rd\r\ne" &&
        edit("a\r\r\nb", "a\n\nb") == "a\r\r\nb";
    if (!ok) std::fprintf(stderr, "restoreLineEndings\n");
    return ok;
}

// Deleting a file made again under the name of an earlier backup used to
// stop with "File exists"; the earlier backups stay as they were.
bool deletedAgain(const fs::path& dir)
{
    put(dir / "A.TXT", "third");
    HostPane pane(dir);
    // After the listing, so A.TXT is the one row whatever the sort order.
    put(dir / "A.TXT.pom2-deleted", "first");
    put(dir / "A.TXT.pom2-deleted-2", "second");
    pane.key(ImGuiKey_F8);
    const bool ok = pane.click("Confirm these entries") && pane.click("Delete selected") &&
        !fs::exists(dir / "A.TXT") && get(dir / "A.TXT.pom2-deleted") == "first" &&
        get(dir / "A.TXT.pom2-deleted-2") == "second" &&
        get(dir / "A.TXT.pom2-deleted-3") == "third";
    if (!ok) std::fprintf(stderr, "host delete: the backups\n");
    return ok;
}

// The file table on screen with `columns` columns, the right-hand one of two.
ImGuiTable* fileTable(int columns)
{
    auto& g = *ImGui::GetCurrentContext();
    ImGuiTable* found = nullptr;
    for (int i = 0; i < g.Tables.GetMapSize(); ++i)
        if (auto* t = g.Tables.TryGetMapData(i))
            if (t->LastFrameActive == g.FrameCount && t->ColumnsCount == columns &&
                (t->Flags & ImGuiTableFlags_Sortable) &&
                (!found || t->OuterRect.Min.x > found->OuterRect.Min.x)) found = t;
    return found;
}

// The names of a table's rows from top to bottom: the pointer goes down the
// table and each row's tooltip, its full name, is read off ImGui's text log
// (the row itself is painted straight into the draw list, which logs nothing).
std::string listed(pom2::DiskCommander_ImGui& window, int columns, const std::vector<std::string>& names)
{
    const auto* t = fileTable(columns);
    if (!t) return "no table";
    const ImRect area = t->OuterRect;
    ImGui::GetIO().AddMousePosEvent(area.Min.x + 40, area.Min.y);
    for (int i = 0; i < 20; ++i) { ImGui::NewFrame(); window.render(); ImGui::Render(); }
    std::string out, last;
    for (float y = area.Min.y + 4; y < area.Max.y; y += 6) {
        ImGui::GetIO().AddMousePosEvent(area.Min.x + 40, y);
        ImGui::NewFrame();
        ImGui::LogToBuffer();
        window.render();
        const std::string text = ImGui::GetCurrentContext()->LogBuffer.c_str();
        ImGui::LogFinish();
        ImGui::Render();
        for (const auto& name : names)
            if (name != last && text.find(name) != std::string::npos) { out += name + " "; last = name; }
    }
    return out;
}

// Names read A to Z under the ascending arrow and Z to A under the other,
// folders first both ways, equal types by name. They were listed backwards.
bool sortOrder(const fs::path& dir)
{
    using pom2::prodosfs::ProDOSDisk;
    std::string error;
    ProDOSDisk disk;
    bool ok = disk.open(ProDOSDisk::format(280, "SORT", error), error);
    for (const char* name : {"ZFOLDER", "AFOLDER"}) ok = ok && disk.makeDirectory(name, error);
    ok = ok && disk.writeFile("GAMMA", 4, 0, {1}, error) && disk.writeFile("BETA", 6, 0, {1}, error) &&
         disk.writeFile("DELTA", 6, 0, {1}, error) && disk.writeFile("ALPHA", 4, 0, {1}, error);
    if (!ok) { std::fprintf(stderr, "sort: %s\n", error.c_str()); return false; }
    const auto image = dir / "sort.po";
    put(image, std::string(disk.image().begin(), disk.image().end()));

    const auto expect = [&](const char* what, const std::string& got, const std::string& want) {
        if (got == want) return;
        ok = false;
        std::fprintf(stderr, "sort, %s: %s\n   expected: %s\n", what, got.c_str(), want.c_str());
    };
    {
        pom2::DiskCommander_ImGui window;
        const std::vector<std::string> names{"AFOLDER", "ZFOLDER", "ALPHA", "BETA", "DELTA", "GAMMA"};
        const auto frame = [&] { ImGui::NewFrame(); window.render(); ImGui::Render(); };
        window.open(image.string());
        for (int i = 0; i < 500 && !fileTable(4); ++i) {
            frame();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        frame();
        const auto click = [&](int column) {
            auto* t = fileTable(4);
            if (!t) return;
            auto& io = ImGui::GetIO();
            io.AddMousePosEvent(t->Columns[column].WorkMinX + 4, t->OuterRect.Min.y + 8);
            frame();
            io.AddMouseButtonEvent(0, true);
            frame();
            io.AddMouseButtonEvent(0, false);
            frame();
            frame();
        };
        const auto arrow = [&](int column) {
            auto* t = fileTable(4);
            return t ? int(t->Columns[column].SortDirection) : -1;
        };
        expect("as opened", listed(window, 4, names), "AFOLDER ZFOLDER ALPHA BETA DELTA GAMMA ");
        ok = ok && arrow(0) == ImGuiSortDirection_Ascending;
        click(0);
        expect("name down", listed(window, 4, names), "ZFOLDER AFOLDER GAMMA DELTA BETA ALPHA ");
        ok = ok && arrow(0) == ImGuiSortDirection_Descending;
        click(1);
        expect("type up", listed(window, 4, names), "AFOLDER ZFOLDER ALPHA GAMMA BETA DELTA ");
        ok = ok && arrow(1) == ImGuiSortDirection_Ascending;
        click(1);
        expect("type down", listed(window, 4, names), "ZFOLDER AFOLDER DELTA BETA GAMMA ALPHA ");
        ok = ok && arrow(1) == ImGuiSortDirection_Descending;
    }
    fs::remove(image);

    // A host folder: the case of the letters does not count.
    const auto host = dir / "names";
    fs::create_directories(host / "zdir");
    for (const char* name : {"beta.txt", "ALPHA.TXT", "alpha.txt.old", "Gamma.txt"}) put(host / name, "x");
    {
        HostPane pane(host);
        expect("host folder", listed(pane.window, 2, {"zdir", "ALPHA.TXT", "alpha.txt.old", "beta.txt", "Gamma.txt"}),
               "zdir ALPHA.TXT alpha.txt.old beta.txt Gamma.txt ");
    }
    fs::remove_all(host);
    if (!ok) std::fprintf(stderr, "sort order or arrow\n");
    return ok;
}
}   // namespace

int main()
{
    const fs::path dir = "commander-smoke";
    fs::remove_all(dir);   // a run killed before its cleanup left it, and every later run failed
    if (!fs::create_directory(dir)) return 1;
    const auto path = dir / "test.po";
    std::string error;
    const auto disk = pom2::prodosfs::ProDOSDisk::format(280,"TEST",error);
    std::ofstream out(path,std::ios::binary);
    out.write(reinterpret_cast<const char*>(disk.data()),disk.size());
    out.close();
    if (disk.empty() || !out) {
        fs::remove(path);
        fs::remove(dir);
        return 2;
    }

    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1400,900};
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels,&width,&height);
    bool ok = false;
    {
        std::string location;
        pom2::DiskCommanderHost host;
        host.readFavorite = [](int) { return std::string{}; };
        host.saveFavorite = [&](int slot, const std::string& value) {
            if (slot == 10) location = value;
        };
        pom2::DiskCommander_ImGui window(host);
        auto frame = [&] {
            ImGui::NewFrame();
            window.render();
            ImGui::Render();
        };
        window.open(path.string());
        // The image is read off the UI thread (CatalogOpenJob.h): the pane is
        // saved once its catalog is in, a few frames later.
        for (int i = 0; i < 500 && location.empty(); ++i) {
            frame();
            if (location.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        frame();
        ok = location == path.string() + "|" && window.isOpen() && window.hasFocus() && ImGui::GetDrawData()->TotalVtxCount > 0;
        ImGui::SetWindowFocus(nullptr);
        frame();
        ok = ok && !window.hasFocus();
        window.open();
        frame();
        ok = ok && window.hasFocus();
    }
    {
        pom2::DiskCommander_ImGui standalone;
        standalone.open();
        ImGui::NewFrame();
        standalone.render();
        ImGui::Render();
        ok = ok && standalone.isOpen();
    }
    ok = lineEndings() && ok;
    const auto folder = dir / "host";
    fs::create_directory(folder);
    ok = editorKeepsTextAndEndings(folder) && ok;
    ok = deletedAgain(folder) && ok;
    ok = sortOrder(folder) && ok;
    ImGui::DestroyContext();
    fs::remove_all(folder);
    fs::remove(path);
    fs::remove(dir);
    return ok ? 0 : 3;
}
