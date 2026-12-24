// SPDX-License-Identifier: GPL-3.0-or-later
#include "TestTempPath.h"
#include "romstatus/RomInventory.h"
#include "SystemProfile.h"
#include "Utf8Path.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #expr); return 1; } } while (false)

int main()
{
    namespace fs = std::filesystem;
    using pom2::RomInventory;
    const auto dir = pom2test::tempDir() / ("pom2-inventory-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    CHECK(fs::create_directory(dir));
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { std::error_code ec; fs::remove_all(dir, ec); }
    } cleanup{dir};

    RomInventory::Probe probe;
    probe.baseDir = pom2::utf8(dir);
    probe.files.emplace_back("first.rom");
    probe.files.emplace_back("second.rom");
    probe.requiredSize = 9;
    RomInventory::scanProbe(probe);
    CHECK(probe.usedIndex == -1 && !probe.fallback);
    std::ofstream(dir / "second.rom", std::ios::binary) << "123456789";
    RomInventory::scanProbe(probe);
    CHECK(probe.usedIndex == 1 && probe.fallback);
    CHECK(probe.files[1].sizeOk && probe.files[1].crc == 0xCBF43926u);
    std::ofstream(dir / "first.rom", std::ios::binary) << "short";
    RomInventory::scanProbe(probe);
    CHECK(probe.usedIndex == 0 && !probe.fallback && !probe.files[0].sizeOk);
    fs::remove(dir / "first.rom");
    RomInventory::scanProbe(probe);
    CHECK(probe.fallback && !probe.files[0].found && probe.files[0].crc == 0);

    RomInventory inventory;
    inventory.scan({});
    CHECK(inventory.machine.size() == pom2::allProfiles().size());
    CHECK(inventory.charRom.size() == inventory.machine.size());
    CHECK(!inventory.cards.empty() && !inventory.sounds.empty());
    const auto count = inventory.cards.size();
    inventory.scan({});
    CHECK(inventory.cards.size() == count);
    CHECK(inventory.machine.size() == pom2::allProfiles().size());
}
