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

#include "TestTempPath.h"
#include "kiosk/KioskNavigation.h"
#include "kiosk/Kiosk.h"
#include "Utf8Path.h"

#ifdef KIOSK_TEST_IMGUI
#include "imgui.h"
#endif

#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

using namespace pom2::kiosk;

namespace {
namespace fs = std::filesystem;

struct Machine final : Host {
    bool playing = true;
    bool bootOk = true;
    int resumes = 0, restarted = -1, saves = 0;
    mutable int loads = 0;
    bool unreadable = false;
    std::string sent, swapped, booted;
    std::optional<std::string> mounted;
    std::vector<std::string> folders;

    bool running() const override { return playing; }
    void ensureStopped() override { playing = false; }
    void resume() override { playing = true; ++resumes; }
    void restart(int slot) override { restarted = slot; playing = true; }
    void sendKey(std::uint8_t ascii) override { sent += static_cast<char>(ascii); }
    std::optional<std::string> mountedDisk() const override { return mounted; }
    Media classify(const std::string& path) const override
    {
        if (!fs::exists(pom2::fsPath(path))) return Media::Unsupported;
        const auto ext = pom2::fsPath(path).extension();
        if (ext == ".dsk") return Media::Swap;
        if (ext == ".hdv") return Media::Boot;
        return Media::Unsupported;
    }
    bool swap(const std::string& path, std::string&) override
    {
        swapped = path;
        mounted = path;
        return true;
    }
    bool boot(const std::string& path, std::string& error) override
    {
        booted = path;
        if (!bootOk) error = "refused";
        return bootOk;
    }
    std::vector<std::string> loadFolders(bool& failed) const override { ++loads; failed = unreadable; return unreadable ? std::vector<std::string>{} : folders; }
    void saveFolders(const std::vector<std::string>& paths) override { ++saves; folders = paths; }
};

struct Session {
    Kiosk kiosk;
    Machine machine;
    Command press(bool Input::*button, double now = 0)
    {
        Input input;
        input.*button = true;
        const auto result = kiosk.update(machine, input, now);
#ifdef KIOSK_TEST_IMGUI
        ImGui::NewFrame();
        kiosk.draw();
        ImGui::Render();
        if (kiosk.open()) assert(ImGui::GetDrawData()->TotalVtxCount > 0);
#endif
        return result;
    }
};

void testSession()
{
    Session s;
    auto& k = s.kiosk;
    auto& m = s.machine;
    s.press(&Input::start);
    assert(!k.open() && !k.settingsReadOnly() && m.loads == 0);
    k.setActive(true, m);
    s.press(&Input::start);
    assert(k.open() && !m.playing && k.settingsReadOnly());
    m.playing = true; // rewind was released behind the menu
    k.update(m, {}, 0);
    assert(!m.playing);
    s.press(&Input::select);
    assert(k.keyboard() && m.playing && m.resumes == 1);
    s.press(&Input::rightHeld, 1.0);
    s.press(&Input::rightHeld, 1.39);
    s.press(&Input::rightHeld, 1.41);
    s.press(&Input::rightHeld, 1.50);
    s.press(&Input::rightHeld, 1.57);
    s.press(&Input::confirm, 1.58);
    assert(m.sent == "4");
    s.press(&Input::cancel);
    assert(!k.open() && m.resumes == 1);
    m.playing = false; // a user pause must survive the menu and an F10 exit
    s.press(&Input::start);
    k.setActive(false, m);
    assert(!k.open() && !m.playing && m.resumes == 1 && !k.settingsReadOnly());
    assert(m.loads == 1);

    k.startSession(true);
    k.setActive(false, m);
    assert(!k.active() && k.settingsReadOnly());
    auto held = [] { return true; };
    assert(k.suppressPad(true, true, held));
    assert(k.suppressPad(false, true, held));
    assert(k.suppressPad(false, true, held));
    assert(!k.suppressPad(false, true, [] { return false; }));
    assert(k.suppressPad(true, false, held));
    assert(!k.suppressPad(false, false, held));
}

void testActions()
{
    Session s;
    s.kiosk.startSession(true);
    s.kiosk.rememberBoot("", 7);
    s.press(&Input::start);
    s.press(&Input::right);
    s.press(&Input::confirm);
    assert(s.machine.restarted == 7 && !s.kiosk.open() && s.machine.playing);
    s.press(&Input::start);
    s.press(&Input::right);
    s.press(&Input::down);
    s.press(&Input::confirm);
    assert(s.kiosk.keyboard() && s.machine.playing);
    s.press(&Input::start);
    s.press(&Input::left);
    s.press(&Input::up);
    assert(s.press(&Input::confirm) == Command::None); // quit confirmation
    assert(s.press(&Input::cancel) == Command::None && s.kiosk.open());
    s.press(&Input::up);
    assert(s.press(&Input::confirm) == Command::Leave);
    assert(!s.kiosk.open() && s.machine.playing);
    s.press(&Input::start);
    s.press(&Input::left);
    s.press(&Input::up);
    s.press(&Input::confirm);
    assert(s.press(&Input::confirm) == Command::Quit && !s.kiosk.open());
}

void testDisks()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = pom2test::tempDir() / ("pom2-kiosk-" + std::to_string(stamp));
    if (!fs::create_directory(root)) throw std::runtime_error("Kiosk test directory unavailable");
    const auto folder = fs::canonical(root);
    for (const char* name : {"Adventure 1.dsk", "Adventure 2.dsk", "A.hdv", "notes.txt"})
        std::ofstream(folder / name).put('x');

    Session s;
    auto& m = s.machine;
    s.kiosk.startSession(true);
    s.kiosk.rememberBoot(pom2::utf8(folder / "A.hdv"), 7);
    m.mounted = pom2::utf8(folder / "Adventure 1.dsk");
    m.folders = {pom2::utf8(folder)};
    s.press(&Input::start);
    s.press(&Input::down); // sibling disks precede the alphabetically first HDV
    s.press(&Input::confirm);
    assert(m.swapped == pom2::utf8(folder / "Adventure 2.dsk"));
    assert(!m.playing && s.kiosk.open());
    s.press(&Input::right);
    s.press(&Input::confirm);
    assert(m.restarted == 0 && !s.kiosk.open());

    s.press(&Input::start);
    s.press(&Input::pageDown);
    fs::remove(folder / "A.hdv");
    s.press(&Input::confirm);
    assert(m.booted.empty() && s.kiosk.open() && !m.playing);
    std::ofstream(folder / "A.hdv").put('x');
    m.bootOk = false;
    s.press(&Input::confirm);
    assert(m.booted == pom2::utf8(folder / "A.hdv"));
    assert(s.kiosk.open() && !m.playing);
    m.bootOk = true;
    s.press(&Input::confirm);
    assert(!s.kiosk.open() && m.playing);

    s.press(&Input::start);
    s.press(&Input::right);
    s.press(&Input::down);
    s.press(&Input::down);
    s.press(&Input::confirm); // ROM folders
    s.press(&Input::confirm); // browse from last folder
    s.press(&Input::confirm); // use it without duplicating it
    assert(m.saves == 1 && m.folders.size() == 1);
    s.press(&Input::down);
    s.press(&Input::confirm);
    assert(m.saves == 2 && m.folders.empty());
    s.press(&Input::cancel);
    assert(s.kiosk.open() && !m.playing);
    s.press(&Input::cancel);
    assert(!s.kiosk.open() && m.playing);

    // A saved list that cannot be read is not replaced by an empty one.
    Session bad;
    bad.machine.folders = {pom2::utf8(folder)};
    bad.machine.unreadable = true;
    bad.kiosk.setActive(true, bad.machine);
    bad.press(&Input::start);
    bad.press(&Input::right);
    bad.press(&Input::down);
    bad.press(&Input::down);
    bad.press(&Input::confirm);   // ROM folders
    bad.press(&Input::confirm);   // browse
    bad.press(&Input::confirm);   // use this folder
    assert(bad.machine.loads == 1 && bad.machine.saves == 0);
    assert(bad.machine.folders.size() == 1);
    fs::remove_all(folder);
}
} // namespace

int main()
{
#ifdef KIOSK_TEST_IMGUI
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1280, 800);
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
#endif
    testSession();
    testActions();
    testDisks();
#ifdef KIOSK_TEST_IMGUI
    ImGui::DestroyContext();
#endif

    static_assert(keyCount == 43 && rowCount == 5);
    static_assert(keys[36].ascii == ' ' && keys[37].ascii == 13 && keys[38].ascii == 27);
    static_assert(keys[39].ascii == 8 && keys[40].ascii == 11);
    static_assert(keys[41].ascii == 10 && keys[42].ascii == 21);
    static_assert(moveKey(0, -1, 0) == 36 && moveKey(42, 1, 0) == 6);
    static_assert(moveKey(19, 1, 0) == 28 && moveKey(28, 1, -1) == 34);
    static_assert(moveKey(10, 0, -1) == 10 && moveKey(9, 0, 1) == 9);
    static_assert(moveSelection(0, 0, 1) == 0 && moveSelection(0, 1, -1) == 0);
    static_assert(moveSelection(0, 5, -1) == 4 && moveSelection(4, 5, 1) == 0);
    static_assert(moveSelection(2, 5, -10) == 0 && moveSelection(2, 5, 10) == 4);
    for (int i = 0; i < keyCount; ++i) {
        assert(moveKey(i, 0, 0) == i);
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                const int next = moveKey(i, y, x);
                assert(next >= 0 && next < keyCount);
            }
    }
}
