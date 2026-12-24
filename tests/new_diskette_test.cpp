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
#include "NewDiskette.h"

#include "DiskBuilder.h"
#include "ProDOSDiskFs.h"
#include "Utf8Path.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

namespace fs = std::filesystem;

static std::vector<uint8_t> readImage(const std::string& path)
{
    std::ifstream input(pom2::fsPath(path), std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

int main()
{
    using Format = pom2::DisketteFormat;
    const auto id = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = pom2test::tempDir() / ("pom2-new-diskette-" + std::to_string(id));
    if (!fs::create_directory(root)) return 1;
    int failures = 0;
    std::string error;
    auto check = [&](bool ok, const char* message) {
        if (ok) return;
        std::fprintf(stderr, "%s (%s)\n", message, error.c_str());
        ++failures;
    };
    auto create = [&](Format kind, const std::string& requested = {}) {
        return pom2::createDiskette(kind, requested, pom2::utf8(root), 1700000000, error);
    };

    const auto dos = create(Format::Dos33);
    const auto second = create(Format::Dos33);
    check(!dos.empty() && readImage(dos) == pom2::diskbuild::blankDos33(), "DOS 3.3 contents");
    check(!dos.empty() && second == dos.substr(0, dos.size() - 4) + "-1.dsk" && error.empty(),
          "same-second collision");
    check(create(Format::Unformatted, dos).empty() && !error.empty() &&
          readImage(dos) == pom2::diskbuild::blankDos33(), "explicit name preserves existing data");

    const auto prodos = create(Format::ProDOS);
    const auto bytes = readImage(prodos);
    const auto boot = pom2::diskbuild::notBootableSector();
    check(pom2::fsPath(prodos).extension() == ".po" && bytes.size() == 143360 &&
          std::equal(boot.begin(), boot.end(), bytes.begin()), "ProDOS data disk boot sector");
    pom2::prodosfs::ProDOSDisk volume;
    check(volume.open(bytes, error) && volume.volumeName() == "BLANK", "ProDOS volume");

    const auto custom = pom2::utf8(root / "sub" / "test.DO");
    const std::vector<uint8_t> zeros(143360);
    check(create(Format::Unformatted, custom) == custom && readImage(custom) == zeros,
          "uppercase extension and parent creation");
    check(readImage(create(Format::Unformatted)) == zeros, "generated blank backing");
    const auto invalid = pom2::utf8(root / "bad.woz");
    check(create(Format::Unformatted, invalid).empty() && !error.empty() &&
          !fs::exists(pom2::fsPath(invalid)), "wrong container refused");
    fs::remove_all(root);
    return failures ? 1 : 0;
}
