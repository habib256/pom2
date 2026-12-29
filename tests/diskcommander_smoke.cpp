// SPDX-License-Identifier: GPL-3.0-or-later
#include "DiskCommander_ImGui.h"
#include "DiskBuilder.h"
#include "DiskCatalog.h"
#include "DiskFileImport.h"
#include "FlatVolume.h"
#include "ProDOSDiskFs.h"
#include "LineEndings.h"
#include "TestTimeScale.h"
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

// Frames until `done`, within a deadline no loaded machine reaches.
template <typename Frame, typename Done>
bool framesUntil(const Frame& nextFrame, const Done& done)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10 * pom2test::timeScale());
    while (!done()) {
        if (std::chrono::steady_clock::now() >= end) return false;
        nextFrame();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

// The window with a host folder in its active pane, and the keys and clicks
// a person would use on the first file there.
struct HostPane {
    std::string folder;
    std::string saveAs;            // what the Save dialog answers
    bool catalogIn = false;        // the image's catalog is in its pane
    pom2::DiskCommander_ImGui window;

    explicit HostPane(const fs::path& path, const std::string& image = {})
        : folder(path.string()), window(host(folder, saveAs, image, catalogIn))
    {
        window.open(image);        // read off the UI thread (CatalogOpenJob.h)
        if (!image.empty() && !framesUntil([this] { frame(); }, [this] { return catalogIn; }))
            std::fprintf(stderr, "%s: its catalog was never listed\n", image.c_str());
        frame();
        frame();
        key(ImGuiKey_Tab);         // the restored folder is the other pane
        key(ImGuiKey_Home);        // the first file
    }
    static pom2::DiskCommanderHost host(const std::string& folder, const std::string& save,
                                        const std::string& image, bool& loaded)
    {
        pom2::DiskCommanderHost h;
        h.choose = [&save](pom2::DiskCommanderHost::Dialog, const std::string&, const std::string&,
                           const std::string&, std::string& path) {
            path = save;
            return save.empty() ? pom2::DiskCommanderHost::Choice::Cancelled : pom2::DiskCommanderHost::Choice::Selected;
        };
        h.readFavorite = [folder](int slot) { return slot == 11 ? folder : std::string{}; };
        // A pane is saved as "path|folder" once its catalog is in.
        h.saveFavorite = [image, &loaded](int, const std::string& value) {
            if (!image.empty() && value.rfind(image + "|", 0) == 0) loaded = true;
        };
        h.commit = [](const pom2::DiskFileImport& pending, bool replace, std::string& error) {
            return pending.commit(replace, error);
        };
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
    const char* title = "Disk tools";
    ImGuiWindow* dialog()
    {
        for (auto* w : ImGui::GetCurrentContext()->Windows)
            if (w->Active && !std::strcmp(w->Name, title)) return w;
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
    bool click(const char* label, ImGuiWindow* w = nullptr)
    {
        if (!w) w = dialog();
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
    // An entry of the Tools menu, in one of its submenus.
    bool tool(const char* menu, const char* item)
    {
        const auto window = [](const char* part) -> ImGuiWindow* {
            for (auto* w : ImGui::GetCurrentContext()->Windows)
                if (w->Active && std::strstr(w->Name, part)) return w;
            return nullptr;
        };
        auto* main = window("Disk Commander");
        if (!main || !click("Tools", main)) return failed("Tools");
        auto* tools = window("##Popup");
        if (!tools || !click(menu, tools)) return failed(menu);
        auto* entries = window("###Menu_00");
        return (entries && click(item, entries)) || failed(item);
    }
    static bool failed(const char* what)
    {
        std::fprintf(stderr, "no menu entry: %s\n", what);
        for (auto* w : ImGui::GetCurrentContext()->Windows)
            if (w->Active) std::fprintf(stderr, "   window %s\n", w->Name);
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

// A partition is edited in place, and the panel stays in it.
bool partitions(const fs::path& dir)
{
    using namespace pom2;
    put(dir / "NOTE.TXT", "ONE\nTWO\n");
    const auto image = dir.parent_path() / "parts.hdv";
    bool ok = true;
    std::string error;
    // Within what is read whole, and past it (a sparse file).
    for (const std::uintmax_t size : {std::uintmax_t{2} << 20, std::uintmax_t{70} << 20}) {
        std::vector<uint8_t> disk(256 * 512);
        disk[0] = 0xCA; disk[1] = 0xCC; disk[0x0C] = 2;   // MicroDrive
        disk[0x21] = 1; disk[0x24] = 0x20; disk[0x25] = 4;  // at 256 and 1056
        disk[0x40] = disk[0x44] = 0x20; disk[0x41] = disk[0x45] = 3;   // 800 blocks each
        for (const char* name : {"ONE", "TWO"}) {
            const auto volume = prodosfs::ProDOSDisk::format(800, name, error);
            disk.insert(disk.end(), volume.begin(), volume.end());
        }
        put(image, std::string(disk.begin(), disk.end()));
        fs::resize_file(image, size);
        const auto files = [&](const std::string& partition) {
            DiskCatalog outer, inner;
            std::vector<uint8_t> bytes;
            std::string all, name;
            if (!outer.open(image.string(), error)) return error;
            for (const auto& f : outer.files())
                if (f.path == partition && outer.readForOpening(f, bytes, name, error) &&
                    inner.openNested(std::move(bytes), name, error))
                    for (const auto& g : inner.files()) all += g.path + ";";
            return all;
        };
        const auto step = [&](bool done, const char* what, const std::string& one, const std::string& two) {
            if (done && files("1 ONE") == one && files("2 TWO") == two && fs::file_size(image) == size) return true;
            std::fprintf(stderr, "partition, %s: %s| %s %s\n", what, files("1 ONE").c_str(), files("2 TWO").c_str(), error.c_str());
            return ok = false;
        };
        HostPane pane(dir, image.string());
        pane.title = "Copy files";
        pane.key(ImGuiKey_Tab);
        pane.key(ImGuiKey_End);
        pane.key(ImGuiKey_Enter);      // into "2 TWO"
        pane.key(ImGuiKey_Tab);
        pane.key(ImGuiKey_Home);
        const auto copy = [&] {
            pane.key(ImGuiKey_F5);
            const bool done = pane.click("Copy and verify");
            for (int i = 0; i < 4; ++i) pane.frame();
            return done;
        };
        if (!step(copy(), "copy", "", "NOTE;")) continue;
        pane.title = "Disk tools";
        pane.key(ImGuiKey_Tab);
        pane.key(ImGuiKey_Home);
        pane.key(ImGuiKey_F8);
        if (!step(pane.click("Confirm these entries") && pane.click("Delete selected"), "delete", "", "")) continue;
        step(pane.tool("File operations", "Undo image write") && pane.click("Restore previous image"), "undo", "", "NOTE;");
    }
    fs::remove(image);
    return ok;
}

// The Tools menu on a DOS 3.3 disk, and the new empty disks.
bool diskTools(const fs::path& dir)
{
    using namespace pom2;
    const auto image = dir.parent_path() / "tools.dsk", out = dir.parent_path() / "out.dsk";
    std::string error;
    dos33fs::Dos33Disk disk;
    if (!disk.open(diskbuild::blankDos33(), dos33fs::SectorOrder::Dos, error) ||
        !disk.writeFile("GONE", dos33fs::FileType::Binary, {1, 2, 3}, 0x300, error) ||
        !disk.writeFile("KEPT", dos33fs::FileType::Binary, {4, 5, 6}, 0x300, error) ||
        !disk.removeFile("GONE", error)) return false;
    auto bytes = disk.image();
    bytes[17 * 4096 + 0x38 + 30 * 4] &= 0x7F;   // track 30 sector 15 used by nothing
    put(image, std::string(bytes.begin(), bytes.end()));
    const auto before = get(image);
    bool ok = true;
    const auto step = [&](bool done, const char* what) {
        if (!done) { ok = false; std::fprintf(stderr, "Tools: %s\n", what); }
        fs::remove(out);
    };
    {
        HostPane pane(dir, image.string());
        pane.saveAs = out.string();
        pane.key(ImGuiKey_Tab);
        pane.key(ImGuiKey_Home);
        step(pane.tool("Volume", "Repair a copy") && pane.click("Also free the sectors claimed by nothing") &&
             pane.click("Export repaired .dsk") && get(out) == std::string(disk.image().begin(), disk.image().end()), "repair");
        pane.click("Close");
        step(pane.tool("Volume", "Sector viewer") && pane.click("Save edited .dsk") && get(out) == before, "sector viewer");
        pane.click("Close");
        step(pane.tool("Volume", "Recover deleted") && pane.dialog(), "deleted files");
        pane.click("Close");
        step(pane.tool("Images", "Allocation map") && pane.click("Export allocation report"), "map");
        pane.saveAs = (dir.parent_path() / "map.txt").string();
        step(pane.click("Export allocation report") &&
             get(pane.saveAs).find("track $1E sector $0F  marked used, claimed by no file") != std::string::npos, "map report");
        fs::remove(pane.saveAs);
        pane.click("Close");
        pane.saveAs = (dir.parent_path() / "new.po").string();
        step(pane.tool("Volume", "New image") && pane.click("Save new data disk") && get(pane.saveAs).size() == 143360, "new disk");
        fs::remove(pane.saveAs);
        pane.click("Close");
    }
    if (get(image) != before) { ok = false; std::fprintf(stderr, "Tools: the disk changed\n"); }
    fs::remove(image);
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

// A CP/M and a Pascal disk are edited in place: F5 from a folder, F6 with
// Shift to rename (on CP/M, to another user area), F8 to delete.
// F8 on a DOS disk: the file goes from a standard one, and nothing is written
// to one whose VTOC says 32 tracks (Dos33Disk::openUnusual).
bool readOnlyDisk(const fs::path& dir)
{
    using namespace pom2;
    const auto image = dir.parent_path() / "dos.dsk";
    bool ok = true;
    for (const int tracks : {35, 32}) {
        std::vector<uint8_t> bytes(143360);
        auto* v = &bytes[17 * 4096];
        v[1] = 17; v[2] = 15; v[3] = 3; v[0x27] = 122; v[0x30] = 18; v[0x31] = 1; v[0x34] = 35; v[0x35] = 16; v[0x37] = 1;
        for (int t = 18; t < 30; ++t) v[0x38 + t * 4] = v[0x39 + t * 4] = 0xFF;
        std::string error;
        dos33fs::Dos33Disk disk;
        if (!disk.open(bytes, dos33fs::SectorOrder::Dos, error) ||
            !disk.writeFile("KEEP", dos33fs::FileType::Binary, std::vector<uint8_t>(300, 7), 0x2000, error)) return false;
        bytes = disk.image();
        bytes[17 * 4096 + 0x34] = uint8_t(tracks);
        const std::string before(bytes.begin(), bytes.end());
        put(image, before);
        HostPane pane(dir, image.string());
        pane.title = "Disk tools";
        pane.key(ImGuiKey_Tab);
        pane.key(ImGuiKey_Home);
        pane.key(ImGuiKey_F8);
        const bool gone = pane.click("Confirm these entries") && pane.click("Delete selected");
        const bool writes = tracks == 35;
        if (gone == writes && (get(image) != before) == writes) continue;
        std::fprintf(stderr, "DOS disk of %d tracks: %s\n", tracks, gone ? "deleted" : "not deleted");
        ok = false;
    }
    fs::remove(image);
    return ok;
}

bool flatDisks(const fs::path& dir)
{
    using namespace pom2;
    put(dir / "NOTE.TXT", "ONE\nTWO\n");
    bool ok = true;
    for (const bool cpm : {true, false}) {
        const auto image = dir.parent_path() / (cpm ? "cpm.dsk" : "pascal.po");
        std::vector<uint8_t> blocks(143360);
        std::string error;
        if (cpm) {
            for (int i = 0; i < 8; ++i)
                std::fill_n(blocks.begin() + (48 + cpmfs::kSkew[i])*256, 256, uint8_t(0xe5));
            cpmfs::CpmDisk disk;
            if (!disk.open(blocks, cpmfs::SectorOrder::Dos, error) ||
                !disk.writeFile(0, "ZLAST.COM", std::vector<uint8_t>(200, 1), error)) return false;
            blocks = disk.image();
        } else {
            blocks[1024+2] = 6; blocks[1024+6] = 1; blocks[1024+7] = 'P'; blocks[1024+14] = 24; blocks[1024+15] = 1;
            LegacyCatalog disk;
            if (!disk.pascalVolume(blocks) || !disk.appendPascal("ZLAST", {1, 2, 3}, error)) return false;
            blocks = disk.data;
        }
        put(image, std::string(blocks.begin(), blocks.end()));
        const auto files = [&] {   // "path=bytes;"
            const auto text = get(image);
            const std::vector<uint8_t> now(text.begin(), text.end());
            std::string all, why;
            if (cpm) {
                cpmfs::CpmDisk disk;
                if (disk.open(now, cpmfs::SectorOrder::Dos, why))
                    for (const auto& f : disk.list()) all += std::to_string(f.user) + "/" + f.name + ";";
            } else {
                LegacyCatalog disk;
                if (disk.pascalVolume(now)) for (const auto& e : disk.entries) all += e.name + ";";
            }
            return all;
        };
        const auto step = [&](bool done, const char* what, const std::string& expected) {
            const auto now = files();
            if (done && now == expected) return true;
            std::fprintf(stderr, "%s disk, %s: %s\n", cpm ? "CP/M" : "Pascal", what, now.c_str());
            return ok = false;
        };
        HostPane pane(dir, image.string());
        pane.title = "Copy files";
        pane.key(ImGuiKey_F5);
        const bool copied = pane.click("Copy and verify");
        for (int i = 0; i < 4; ++i) pane.frame();
        if (!step(copied, "copy", cpm ? "0/ZLAST.COM;0/NOTE.TXT;" : "ZLAST;NOTE.TEXT;")) continue;
        pane.title = "Disk tools";
        pane.key(ImGuiKey_Tab);
        pane.key(ImGuiKey_Home);       // NOTE, by name
        auto& io = ImGui::GetIO();
        io.AddKeyEvent(ImGuiMod_Shift, true);
        pane.key(ImGuiKey_F6);
        io.AddKeyEvent(ImGuiMod_Shift, false);
        pane.frame();
        bool renamed = pane.click("##value");
        pane.key(ImGuiKey_Home);
        io.AddInputCharactersUTF8("1");
        pane.frame();
        pane.frame();
        renamed = pane.click("Apply") && renamed;
        if (!step(renamed, "rename", cpm ? "0/ZLAST.COM;10/NOTE.TXT;" : "ZLAST;1NOTE.TEXT;")) continue;
        pane.key(ImGuiKey_Home);
        pane.key(ImGuiKey_F8);
        const bool gone = pane.click("Confirm these entries") && pane.click("Delete selected");
        // User 0 sorts before user 10, and "1NOTE" before "ZLAST".
        if (!step(gone, "delete", cpm ? "10/NOTE.TXT;" : "ZLAST;")) continue;
        pane.key(ImGuiKey_Home);
        pane.key(ImGuiKey_F8);
        const bool asked = pane.click("Confirm these entries") && pane.click("Delete selected");
        // Only its files tell a CP/M disk: the last one stays, and it says so.
        step(asked && (pane.dialog() != nullptr) == cpm, "last file", cpm ? "10/NOTE.TXT;" : "");
        fs::remove(image);
    }
    fs::remove(dir / "NOTE.TXT");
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
        framesUntil(frame, [] { return fileTable(4) != nullptr; });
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
        framesUntil(frame, [&] { return !location.empty(); });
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
    ok = flatDisks(folder) && ok;
    ok = partitions(folder) && ok;
    ok = diskTools(folder) && ok;
    ok = readOnlyDisk(folder) && ok;
    ok = deletedAgain(folder) && ok;
    ok = sortOrder(folder) && ok;
    ImGui::DestroyContext();
    fs::remove_all(folder);
    fs::remove(path);
    fs::remove(dir);
    return ok ? 0 : 3;
}
