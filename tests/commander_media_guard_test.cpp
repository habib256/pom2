// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
//
// The Disk Commander's host-side guards (bug hunt 2026-12-22):
//   - commanderMediaInUse (CommanderMediaGuard.h): Extract and Save as asked
//     only mediaFileIsMounted, which does not see the "served" lock of an
//     ADTPro server in ANOTHER POM2 process — a Save dialog's "Replace" could
//     write over a volume a real Apple II was using;
//   - writeRgbaPng(…, replace = false) (PngFile.h): Save as PNG to a typed
//     path checked exists() and then wrote with replace, a window another
//     program could fill.
// A lock taken here stands for the other process: MediaFileLock's probe says
// "held" for this process's own lock too (MediaFileLock.h).

#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "TestTempPath.h"
#include "stb_image_write.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#include "PngFile.h"

#include "MediaFileLock.h"
#include "ServedMediaFiles.h"
#include "Utf8Path.h"
#include "diskcommander/CommanderMediaGuard.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace {

int failures = 0;

#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

std::string slurp(const std::filesystem::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

void testServedElsewhere(const std::filesystem::path& dir)
{
    const auto image = dir / "VOLUME.po";
    { std::ofstream(image, std::ios::binary) << std::string(512, '\0'); }
    const std::string path = pom2::utf8(image);
    CHECK(!pom2::commanderMediaInUse(path));
    {
        // Another POM2's ADTPro server: only its "served" lock is visible.
        auto lock = std::make_unique<pom2::MediaFileLock>(path + pom2::kServedLockSuffix);
        CHECK(!pom2::mediaFileIsMounted(path));        // the gap Extract and Save as had
        CHECK(pom2::mediaFileServedElsewhere(path));
        CHECK(pom2::commanderMediaInUse(path));
    }
    CHECK(!pom2::commanderMediaInUse(path));
    {
        // A drive of another POM2: its plain lock.
        pom2::MediaFileLock drive(path);
        CHECK(pom2::commanderMediaInUse(path));
    }
    {
        // This process's own ADTPro server.
        pom2::ServedMediaFileHold hold;
        hold.hold(path, "ADTPro Server");
        CHECK(pom2::commanderMediaInUse(path));
    }
    CHECK(!pom2::commanderMediaInUse(path));
}

void testPngNoReplace(const std::filesystem::path& dir)
{
    const uint32_t pixel = 0xFF0000FFu;
    std::error_code ec;
    const auto fresh = dir / "fresh.png";
    CHECK(pom2::writeRgbaPng(fresh, &pixel, 1, 1, ec, false) && !ec);
    CHECK(std::filesystem::file_size(fresh, ec) > 8 && slurp(fresh).compare(1, 3, "PNG") == 0);

    const auto taken = dir / "taken.png";
    { std::ofstream(taken, std::ios::binary) << "someone else's file"; }
    CHECK(!pom2::writeRgbaPng(taken, &pixel, 1, 1, ec, false));
    CHECK(slurp(taken) == "someone else's file");
    // The default still replaces: every other caller asked for that.
    CHECK(pom2::writeRgbaPng(taken, &pixel, 1, 1, ec));
    CHECK(slurp(taken).compare(1, 3, "PNG") == 0);
}

} // namespace

int main()
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir = pom2test::tempDir() / ("pom2_commander_guard_" + std::to_string(stamp));
    fs::remove_all(dir, ec);
    if (!fs::create_directories(dir, ec)) {
        std::fprintf(stderr, "cannot create %s\n", pom2::utf8(dir).c_str());
        return 2;
    }
    testServedElsewhere(dir);
    testPngNoReplace(dir);
    fs::remove_all(dir, ec);
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::puts("commander_media_guard: all checks passed");
    return 0;
}
