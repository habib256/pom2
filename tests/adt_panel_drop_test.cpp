// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// adt_panel_drop — a file dropped on Tools ▸ ADTPro Server
// (AdtProServerPanel::offerVolume, AdtProServer_ImGui.cpp):
//
//   * a disk image that is not a ProDOS volume (.dsk) is COPIED into the
//     disk folder, byte for byte, where ADTPro's RECEIVE can be sent it;
//   * dropped again, it never replaces the first copy: "GAMES (2).DSK";
//   * a disk image already in the folder is not copied onto itself;
//   * a .po while no server runs becomes a drive, not a copy;
//   * a file that is no disk image is not taken (the window says why).
//
// No window: an ImGui context with no frame, as the drop arrives between
// two frames. Files under a temporary folder of their own.

#include "TestTempPath.h"
#include "adtpro/AdtProServer_ImGui.h"
#include "Settings.h"
#include "Utf8Path.h"

#include "imgui.h"

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

namespace {

void writeFile(const fs::path& p, std::size_t bytes, unsigned seed)
{
    std::ofstream out(p, std::ios::binary);
    for (std::size_t i = 0; i < bytes; ++i) out.put(static_cast<char>((i * 31u + seed) & 0xFF));
}

std::vector<char> readFile(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::size_t countFiles(const fs::path& dir)
{
    std::size_t n = 0;
    for (const auto& e : fs::directory_iterator(dir)) n += e.is_regular_file() ? 1 : 0;
    return n;
}

} // namespace

int main()
{
    std::error_code ec;
    const fs::path root = pom2test::tempDir() / ("pom2_adt_panel_drop_" + std::to_string(std::random_device{}()));
    fs::remove_all(root, ec);
    const fs::path folder = root / "disks", outside = root / "elsewhere";
    fs::create_directories(folder);
    fs::create_directories(outside);
    writeFile(outside / "GAMES.DSK", 143360, 1);
    writeFile(outside / "LETTERS.PO", 143360, 2);
    writeFile(outside / "notes.txt", 100, 3);
    writeFile(folder / "ADTPRO.DSK", 143360, 4);

    ImGui::CreateContext();
    ImGui::GetIO().DisplaySize = ImVec2(800, 600);
    {
        pom2::Settings settings;
        settings.setString("adtpro_target", "real");
        settings.setString("adtpro_folder", pom2::utf8(folder));
        pom2::AdtProServerPanel panel(settings);

        // A .dsk: copied, the same bytes.
        assert(panel.offerVolume(pom2::utf8(outside / "GAMES.DSK")));
        assert(fs::exists(folder / "GAMES.DSK"));
        assert(readFile(folder / "GAMES.DSK") == readFile(outside / "GAMES.DSK"));

        // Again: a second name, the first copy untouched.
        writeFile(outside / "GAMES.DSK", 143360, 9);
        assert(panel.offerVolume(pom2::utf8(outside / "GAMES.DSK")));
        assert(fs::exists(folder / "GAMES (2).DSK"));
        assert(readFile(folder / "GAMES (2).DSK") == readFile(outside / "GAMES.DSK"));
        assert(readFile(folder / "GAMES.DSK") != readFile(outside / "GAMES.DSK"));

        // Already in the folder: taken, nothing copied.
        const std::size_t before = countFiles(folder);
        assert(panel.offerVolume(pom2::utf8(folder / "ADTPRO.DSK")));
        assert(countFiles(folder) == before);

        // A ProDOS volume, no server running: a drive, not a copy.
        assert(panel.offerVolume(pom2::utf8(outside / "LETTERS.PO")));
        assert(!fs::exists(folder / "LETTERS.PO"));

        // A nibble image: taken (never booted), not copied — ADTPro cannot
        // send it.
        writeFile(outside / "NIBBLES.NIB", 232960, 5);
        assert(panel.offerVolume(pom2::utf8(outside / "NIBBLES.NIB")));
        assert(!fs::exists(folder / "NIBBLES.NIB"));

        // A name already there in another letter case is taken too: the
        // engine finds files whatever their case.
        writeFile(outside / "adtpro.dsk", 143360, 6);
        assert(panel.offerVolume(pom2::utf8(outside / "adtpro.dsk")));
        assert(fs::exists(folder / "adtpro (2).dsk"));
        assert(readFile(folder / "ADTPRO.DSK") != readFile(outside / "adtpro.dsk") && "the first is untouched");

        // The same volume dropped twice is one drive: nothing else happens.
        assert(panel.offerVolume(pom2::utf8(outside / "LETTERS.PO")));
        assert(!fs::exists(folder / "LETTERS.PO"));

        // Not a disk image: not taken.
        assert(!panel.offerVolume(pom2::utf8(outside / "notes.txt")));
        assert(!fs::exists(folder / "notes.txt"));
        panel.noteDropRefused(pom2::utf8(outside / "notes.txt"));
    }
    ImGui::DestroyContext();
    fs::remove_all(root, ec);
    std::printf("adt_panel_drop: OK\n");
    return 0;
}
