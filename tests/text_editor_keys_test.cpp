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

// text_editor_keys — the Text editor's keys and window life, driven through
// a real ImGui context with NO backend (no GL, no window: the font atlas is
// built in memory and the draw lists are dropped), a fake host whose RAM is
// a vector, and the editor's own render(). What text_art cannot reach
// because it lives in handleKeys / render (the review of 2026-12-05):
//
//   §1  a key typed while one of the editor's own modals has the focus (the
//       built-in file browser, "Replace?") reaches neither the page nor the
//       tools: no byte poked, Esc does not turn the Text tool into Pencil;
//   §2  a key that writes nothing (Delete on a blank) starts no typing run:
//       the next word is its own undo step, not merged into a Clear page;
//   §3  a window hidden and shown again (a tab behind another) keeps its
//       page, width and undo history; a TRUE open (noteWindowOpen) follows
//       the page on screen, says so, and leaves the saved preference alone;
//       never over an undo history;
//   §4  Ctrl+V while typing ends the typing (the floating paste takes the
//       keys);
//   §5  a key during a drag (its undo step open) is ignored: the step stays
//       open for the rest of the drag;
//   §6  status lines: a key that types clears a refusal, T clears "Text
//       tool left", a click (placeCursor) clears "page full";
//   §7  an undo refused because the page changed is forced only by a FRESH
//       second press: Ctrl+Z held does not repeat into it, and a new edit or
//       a page switch starts the count over (as the Paint editor,
//       paint_ui_probe "An edit in between starts the count over").

#include "textpaint/TextEditor.h"
#include "TestTempPath.h"
#include "hgrpaint/HgrConvert.h"

#include "imgui.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wunused-function"
#  pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#  pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
#define STBI_WINDOWS_UTF8
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC diagnostic pop
#endif

namespace {
int failures = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

struct FakeHost : hgrpaint::IHgrPaintHost {
    std::vector<uint8_t> ram = std::vector<uint8_t>(0x10000, 0xA0);
    std::vector<uint8_t> aux = std::vector<uint8_t>(0x10000, 0xA0);
    LiveVideo lv;
    std::filesystem::path obstruction;
    std::string suggestedName;
    int writesUntilObstruction = 0;
    uint64_t restarts = 0;
    uint64_t machineRestarts() const override { return restarts; }
    void pokeByte(uint16_t a, uint8_t v) override { ram[a] = v; }
    void pokeAuxByte(uint16_t a, uint8_t v) override { aux[a] = v; }
    bool supportsDhgr() const override { return true; }
    bool liveVideo(LiveVideo& o) const override { o = lv; return true; }
    void renderHgrPage(const uint8_t*, uint32_t*, bool, bool) override {}
    bool loadImage(const std::string&, uint16_t, std::string& e) override { e = "no"; return false; }
    bool pickFilePath(bool, const std::string&, const std::string&, const std::string&,
                      const std::string&, const std::string& defaultName, std::string&) override
    {
        suggestedName = defaultName;
        return false;
    }
    bool saveImage(const std::string& path, uint16_t address, int size, std::string& e) override
    {
        return saveBytes(path, ram.data() + address, static_cast<std::size_t>(size), e);
    }
    bool saveBytes(const std::string& path, const void* data, std::size_t size, std::string& e) override
    {
        const bool ok = IHgrPaintHost::saveBytes(path, data, size, e);
        if (ok && writesUntilObstruction > 0 && --writesUntilObstruction == 0)
            std::filesystem::create_directory(obstruction);
        return ok;
    }
    bool savePng(const std::string&, const uint32_t*, int, int, std::string& e) override { e = "no"; return false; }
};

FakeHost host;
} // namespace

namespace textpaint {
struct TextEditorTestAccess {
    using E = TextEditor;

    // One UI frame: the window drawn (or not: a hidden tab), keys pressed
    // this frame, characters typed this frame.
    static void frame(E* e, std::initializer_list<ImGuiKey> keys = {}, const char* chars = nullptr,
                      bool ctrl = false)
    {
        ImGuiIO& io = ImGui::GetIO();
        if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, true);
        for (ImGuiKey k : keys) io.AddKeyEvent(k, true);
        if (chars) io.AddInputCharactersUTF8(chars);
        ImGui::NewFrame();
        if (e) {
            ImGui::SetNextWindowSize(ImVec2(900, 700));
            ImGui::Begin("TE###TextEditor");
            e->render(host.ram, &host.aux);
            ImGui::End();
        }
        ImGui::Render();
        // Released for the next frame (a press is one frame).
        for (ImGuiKey k : keys) io.AddKeyEvent(k, false);
        if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, false);
    }
    static void idle(E* e, int n = 2) { for (int i = 0; i < n; ++i) frame(e); }

    // A key held down for n frames (Ctrl with it): past ImGui's repeat delay
    // (0.275 s) at 60 frames a second, IsKeyPressed(k, true) fires again.
    static void hold(E* e, ImGuiKey key, int n)
    {
        ImGuiIO& io = ImGui::GetIO();
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        io.AddKeyEvent(key, true);
        for (int i = 0; i < n; ++i) {
            ImGui::NewFrame();
            ImGui::SetNextWindowSize(ImVec2(900, 700));
            ImGui::Begin("TE###TextEditor");
            e->render(host.ram, &host.aux);
            ImGui::End();
            ImGui::Render();
        }
        io.AddKeyEvent(key, false);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
    }

    static uint8_t cell(int x, int y) { return host.ram[0x0400 + static_cast<std::size_t>(cellOffset(x, y))]; }

    static void run()
    {
        host.lv.iie = true;
        host.lv.text = true;
        {
            init();
            E e(&host);
            e.noteWindowOpen(true);
            idle(&e, 3);
            modals(e);
        }
        ImGui::DestroyContext();   // the modals stay open: a fresh context and editor
        {
            init();
            E e(&host);
            e.noteWindowOpen(true);
            idle(&e, 3);
            keys(e);
        }
        ImGui::DestroyContext();
        {
            init();
            E e(&host);
            files(e);
        }
        ImGui::DestroyContext();
    }

    static void files(E& e)
    {
        namespace fs = std::filesystem;
        const fs::path dir = pom2test::tempPath("pom2-text-page-pair");
        fs::create_directory(dir);
        const fs::path main = dir / "PAGE#060400";
        const fs::path aux = dir / "PAGE.AUX#060400";
        const auto write = [](const fs::path& path, const std::string& bytes) {
            std::ofstream out(path, std::ios::binary);
            out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            CHECK(out.good());
        };
        const auto read = [](const fs::path& path) {
            std::ifstream in(path, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(in), {});
        };
        const std::string previous(kPageBytes, 'M');
        write(main, previous);

        e.col80Wanted = true;
        e.switchPage(false, true);
        host.ram[0x0400] = 0xC1;
        host.aux[0x0400] = 0xC2;
        idle(&e);
        host.ram[0x0400] = 0xC3;  // guest advanced since the editor copied both banks
        host.aux[0x0400] = 0xC4;

        fs::create_directory(aux);
        CHECK(!e.savePage(main.u8string()));
        CHECK(read(main) == previous);
        fs::remove(aux);
        // Make the second publish fail after staging. An existing first
        // half is restored, and a newly created first half is removed.
        host.obstruction = aux;
        host.writesUntilObstruction = 2;
        CHECK(!e.savePage(main.u8string()));
        CHECK(read(main) == previous && fs::is_directory(aux));
        CHECK(std::distance(fs::directory_iterator(dir), fs::directory_iterator{}) == 2);
        fs::remove(main);
        fs::remove(aux);
        host.writesUntilObstruction = 2;
        CHECK(!e.savePage(main.u8string()));
        CHECK(!fs::exists(main) && fs::is_directory(aux));
        fs::remove(aux);
        CHECK(e.savePage(main.u8string()));
        CHECK(read(main).substr(0, 1) == "\xC1");
        CHECK(read(aux).substr(0, 1) == "\xC2");

        const auto mixedAux = dir / "PAGE.aUx#060400";
        fs::remove(aux);
        write(mixedAux, std::string(kPageBytes, '\xC5'));
        idle(&e);
        CHECK(e.loadPage(main.u8string()));
        CHECK(host.ram[0x0400] == 0xC1 && host.aux[0x0400] == 0xC5);
        fs::remove(mixedAux);

        write(aux, std::string(2 * kPageBytes, '\xCA'));
        const auto mainBefore = host.ram, auxBefore = host.aux;
        CHECK(!e.loadPage(aux.u8string()));
        CHECK(host.ram == mainBefore && host.aux == auxBefore);
        fs::remove(main);
        CHECK(e.loadPage(aux.u8string()));  // standalone legacy [aux][main]
        CHECK(host.ram[0x0400] == 0xCA && host.aux[0x0400] == 0xCA);

        e.switchPage(false, false);
        e.filePath = (dir / "REPORT.AUX#060800").u8string();
        e.openFile(E::FileKind::SavePage);
        CHECK(host.suggestedName == "REPORT.AUX#060400");

        const auto validPicture = dir / fs::u8path(u8"café.ppm");
        const auto invalidPicture = dir / "notes.png";
        write(validPicture, "P6\n1 1\n255\n" + std::string("\x12\x34\x56", 3));
        write(invalidPicture, "This is a text file.");
        int w = 0, h = 0;
        std::vector<uint8_t> pixels;
        std::string error;
        CHECK(hgrpaint::decodeImageFile(validPicture.u8string(), w, h, pixels, error));
        CHECK(w == 1 && h == 1 && pixels == std::vector<uint8_t>({0x12, 0x34, 0x56, 0xFF}));
        CHECK(!hgrpaint::decodeImageFile(invalidPicture.u8string(), w, h, pixels, error));
        CHECK(error.find("cannot decode image") != std::string::npos);
        CHECK(w == 0 && h == 0 && pixels.empty());
        CHECK(hgrpaint::decodeImageFile(validPicture.u8string(), w, h, pixels, error) && error.empty());
        fs::remove_all(dir);
    }

    static void modals(E& e)
    {
        // ── §1 the editor's own modals keep the keys from the page ───────────
        e.placeCursor(0, 0);
        e.browserDir = std::filesystem::temp_directory_path().string();
        e.openFile(E::FileKind::LoadPage);      // the built-in browser (no native picker here)
        idle(&e, 3);
        CHECK(!e.cursorOn);
        frame(&e, {}, "ab");
        idle(&e);
        CHECK(cell(0, 0) == kBlank && cell(1, 0) == kBlank);   // nothing poked
        CHECK(e.undo.empty());
        frame(&e, {ImGuiKey_Escape});
        idle(&e);
        CHECK(e.tool == E::Tool::Type);                       // Esc did not leave the Text tool
        // "Replace?" is a modal of the editor too.
        e.overwritePath = "x";
        e.overwriteOpen = true;
        idle(&e, 3);
        frame(&e, {}, "cd");
        idle(&e);
        CHECK(cell(0, 0) == kBlank && cell(1, 0) == kBlank);
        CHECK(e.undo.empty());
        CHECK(e.tool == E::Tool::Type);
    }

    static void keys(E& e)
    {
        // ── §2 a key that writes nothing starts no run ───────────────────────
        host.ram[0x0400 + static_cast<std::size_t>(cellOffset(10, 10))] = 0xC1;   // 'A'
        idle(&e, 1);                        // the editor reads the page from RAM
        e.clearPage();
        CHECK(cell(10, 10) == kBlank && e.undo.size() == 1);
        e.placeCursor(0, 0);
        frame(&e, {ImGuiKey_Delete});       // a blank over a blank: no step
        idle(&e);
        CHECK(e.undo.size() == 1 && !e.typingRun);
        frame(&e, {}, "HI");
        idle(&e);
        CHECK(cell(0, 0) == 0xC8 && cell(1, 0) == 0xC9);
        CHECK(e.undo.size() == 2);          // the word is its own step
        frame(&e, {ImGuiKey_Z}, nullptr, /*ctrl=*/true);
        idle(&e);
        CHECK(cell(0, 0) == kBlank && cell(1, 0) == kBlank);
        CHECK(cell(10, 10) == kBlank);      // the Clear page is NOT undone with it
        CHECK(e.undo.size() == 1);

        // ── §6 status lines ──────────────────────────────────────────────────
        e.placeCursor(0, 2);
        e.status = "This character set has no 'x': not typed";
        frame(&e, {}, "Q");
        idle(&e);
        CHECK(e.status.empty());            // a key that typed ends the refusal
        frame(&e, {ImGuiKey_Escape});        // typing ends
        idle(&e);
        frame(&e, {ImGuiKey_Escape});        // the Text tool is left
        idle(&e);
        CHECK(e.tool != E::Tool::Type && !e.status.empty());
        frame(&e, {ImGuiKey_T});
        idle(&e);
        CHECK(e.tool == E::Tool::Type && e.status.empty());
        e.placeCursor(39, 23);
        frame(&e, {}, "Z");                 // the last cell: the page is full
        idle(&e);
        CHECK(e.pastEnd && !e.status.empty());
        frame(&e, {ImGuiKey_Backspace});    // room again: the line goes
        idle(&e);
        CHECK(!e.pastEnd && e.status.empty());
        e.status = "anything said before";
        e.placeCursor(3, 3);                // a click
        CHECK(e.status.empty());

        // ── §4 Ctrl+V while typing ends the typing ───────────────────────────
        e.clip.w = 1; e.clip.h = 1; e.clip.codes.assign(1, 0xAA);
        e.placeCursor(5, 5);
        frame(&e, {ImGuiKey_V}, nullptr, /*ctrl=*/true);
        idle(&e);
        CHECK(e.pasting && !e.cursorOn);
        frame(&e, {ImGuiKey_Escape});       // ONE Esc ends the paste
        idle(&e);
        CHECK(!e.pasting);

        // ── §3 hidden vs opened ──────────────────────────────────────────────
        e.undo.clear(); e.redo.clear();
        e.pickedByHand = false;
        e.page2Wanted = false; e.col80Wanted = false; e.openedOn = false;
        e.switchPage(false, false);
        e.placeCursor(0, 4);
        frame(&e, {}, "AB");
        idle(&e);
        CHECK(e.undo.size() == 1);
        frame(nullptr); frame(nullptr);     // hidden: a tab behind another
        host.lv.col80 = true;               // the program went to 80 columns
        idle(&e);
        CHECK(!e.col80 && e.undo.size() == 1);   // same page, history kept
        // Closed and opened again, still with an undo history: no switch.
        e.noteWindowOpen(false);
        frame(nullptr);
        e.noteWindowOpen(true);
        idle(&e);
        CHECK(!e.col80 && e.undo.size() == 1);
        // A true open with no history follows the screen — and says so —
        // without touching the saved preference.
        e.undo.clear();
        e.noteWindowOpen(false);
        frame(nullptr);
        e.noteWindowOpen(true);
        idle(&e);
        CHECK(e.col80 && e.status.find("80 columns") != std::string::npos);
        CHECK(!e.session().col80 && !e.session().page2);
        idle(&e, 3);
        CHECK(e.col80);                     // the per-frame preference rule does not undo it
        // The next true open follows the screen again (page 2 in 40 columns).
        host.lv.col80 = false;
        host.lv.page2 = true;
        e.noteWindowOpen(false);
        frame(nullptr);
        e.noteWindowOpen(true);
        idle(&e);
        CHECK(e.page2 && !e.col80);         // followed: page 2 in 40 columns
        CHECK(!e.session().page2);

        // ── §5 a key during a drag is ignored ────────────────────────────────
        // The right button held over the title bar (off the canvas): the
        // drag stays alive and stamps nothing, as between two cells.
        host.lv.page2 = false;
        e.pickedByHand = true;
        e.page2Wanted = false;
        e.openedOn = false;
        e.switchPage(false, false);
        idle(&e);
        e.placeCursor(6, 6);
        e.beginEdit(false);                 // the drag's step, open (as a right press opens it)
        e.erasingRmb = true;
        e.lastX = e.lastY = 0;
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(200.0f, 68.0f);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        frame(&e, {}, "W");
        CHECK(cell(6, 6) == kBlank);        // not typed
        CHECK(e.erasingRmb && e.editOpen);  // the drag's step is still the open one
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        idle(&e);
        CHECK(!e.erasingRmb && !e.editOpen);   // the release ends it
        frame(&e, {}, "V");                 // and the keys type again (the focus stayed)
        idle(&e);
        CHECK(cell(6, 6) == 0xD6);

        // ── §7 a refused undo is forced only by a fresh second press ────────
        const auto poke = [](int x, int y, uint8_t v) {
            host.ram[0x0400 + static_cast<std::size_t>(cellOffset(x, y))] = v;
        };
        e.placeCursor(0, 8);
        frame(&e, {}, "AB");
        idle(&e);
        CHECK(cell(0, 8) == 0xC1 && cell(1, 8) == 0xC2);
        const std::size_t steps = e.undo.size();
        poke(1, 8, 0xDA);                   // a program writes over the B
        idle(&e, 1);                        // the editor sees it (the per-frame refresh)
        hold(&e, ImGuiKey_Z, 40);           // Ctrl+Z held well past the repeat delay
        idle(&e);
        CHECK(e.undo.size() == steps);      // refused, and the repeat did not force it
        CHECK(e.refusedReplay_ == -1);
        CHECK(cell(0, 8) == 0xC1 && cell(1, 8) == 0xDA);
        CHECK(e.status.find("Page changed") != std::string::npos);
        frame(&e, {ImGuiKey_Z}, nullptr, /*ctrl=*/true);   // a fresh press forces it
        idle(&e);
        CHECK(e.undo.size() == steps - 1 && e.refusedReplay_ == 0);
        CHECK(cell(0, 8) == kBlank && cell(1, 8) == 0xDA);  // the program's byte kept

        // An edit in between starts the count over.
        e.placeCursor(0, 9);
        frame(&e, {}, "CD");
        idle(&e);
        poke(1, 9, 0xDA);
        idle(&e, 1);
        frame(&e, {ImGuiKey_Z}, nullptr, /*ctrl=*/true);
        idle(&e);
        CHECK(e.refusedReplay_ == -1 && cell(0, 9) == 0xC3);
        e.placeCursor(0, 10);
        frame(&e, {}, "E");
        idle(&e);
        CHECK(e.refusedReplay_ == 0);
        poke(0, 10, 0xDB);                  // the new word is overwritten too
        idle(&e, 1);
        const std::size_t before = e.undo.size();
        frame(&e, {ImGuiKey_Z}, nullptr, /*ctrl=*/true);
        idle(&e);
        CHECK(e.undo.size() == before);     // asked again, not forced
        CHECK(e.refusedReplay_ == -1 && cell(0, 10) == 0xDB);

        // A page switch starts it over too, and so does a machine restart.
        e.switchPage(true, false);
        CHECK(e.refusedReplay_ == 0);
        e.switchPage(false, false);
        idle(&e);
        e.placeCursor(0, 11);
        frame(&e, {}, "F");
        idle(&e);
        poke(0, 11, 0xDB);
        idle(&e, 1);
        frame(&e, {ImGuiKey_Z}, nullptr, /*ctrl=*/true);
        idle(&e);
        CHECK(e.refusedReplay_ == -1);
        ++host.restarts;
        idle(&e);
        CHECK(e.refusedReplay_ == 0 && e.undo.empty());
    }

    static void init()
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigMacOSXBehaviors = false;   // Ctrl is Ctrl on every host here
        io.ConfigInputTrickleEventQueue = false;   // a frame's events land in that frame
        io.DisplaySize = ImVec2(1280, 900);
        io.DeltaTime = 1.0f / 60.0f;
        unsigned char* px = nullptr;
        int w = 0, h = 0;
        io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);
    }
};
} // namespace textpaint

int main()
{
    textpaint::TextEditorTestAccess::run();
    if (failures) {
        std::printf("text_editor_keys: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("text_editor_keys: OK\n");
    return 0;
}
