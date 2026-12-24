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
#include "DiskSlotClass.h"
#include "MediaDirectoryCache.h"
#include "Utf8Path.h"

#undef NDEBUG
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>

int main()
{
    namespace fs = std::filesystem;
    const auto root = pom2test::tempDir() / ("pom2-media-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(root)) return 1;
    const auto first = root / "sony";
    const auto second = root / "shared";
    fs::create_directories(first / ".hidden");
    fs::create_directories(second / "games");
    const auto image = [](const fs::path& path, unsigned size) {
        std::ofstream(path, std::ios::binary).close();
        fs::resize_file(path, size);
    };
    image(first / "small.po", 143360);
    image(first / ".hidden" / "hidden.woz", 1);
    image(first / ".private.moof", 1);
    image(second / "games" / "boot.po", 819200);
    image(second / "a.2mg", 409600 + 64);
    image(second / "b.2img", 1474560);
    image(second / "flux.moof", 1);
    image(second / "large.po", 819200 + 4096);
    image(second / "wrong.dsk", 819200);

    pom2::MediaDirectoryCache cache;
    const auto a = pom2::utf8(first), b = pom2::utf8(second);
    const pom2::MediaDirectoryCache::Names roots = {a.c_str(), b.c_str()};
    const auto& sony = cache.disk35(0, roots);
    assert(sony.dir == b && sony.entries.size() == 4);
    assert(sony.entries[0].name == "a.2mg");
    assert(sony.entries[3].path == pom2::utf8(second / "games" / "boot.po"));
    assert(cache.listing(0, "panel", roots, {".dsk"}, true).entries.empty());
    assert(cache.listing(0, "flat", {b.c_str()}, {".po"}, false).entries.size() == 1);
    // An upper-case extension is listed like any other (the Disk Library
    // already did; the panels' lists hid ADTPRO-2.1.0.PO until 2026-12-23).
    const auto caps = root / "caps";
    fs::create_directories(caps);
    image(caps / "A.DSK", 143360);
    image(caps / "B.PO", 819200);
    image(caps / "C.2IMG", 143360 + 64);
    image(caps / "D.TXT", 1);
    const auto c = pom2::utf8(caps);
    assert(cache.listing(0, "caps", {c.c_str()}, {".dsk", ".po"}, false).entries.size() == 2);
    pom2::MediaDirectoryCache capsCache;
    assert(capsCache.disk35(0, {c.c_str()}).entries.size() == 1);
    // The shared lists of DiskSlotClass.h, as the panels pass them.
    assert(cache.images(0, "525", {c.c_str()}, pom2::image_files::kFloppy525, false).entries.size() == 3);
    assert(cache.images(0, "hdv", {c.c_str()}, pom2::image_files::kHardDisk, false).entries.size() == 2);
    image(first / "new.woz", 1);
    assert(cache.disk35(1.99, roots).dir == b);
    assert(cache.disk35(2, roots).dir == a);
    assert(sony.entries.size() == 1 && sony.entries.front().name == "new.woz");
    fs::remove_all(root);
    assert(cache.disk35(0, roots).entries.empty());
}
