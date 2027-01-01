// SPDX-License-Identifier: GPL-3.0-or-later
#include "DiskIICard.h"
#include "LironCard.h"
#include "M6502.h"
#include "ResourcePaths.h"
#include "SmartPortHub.h"
#include "Sha256.h"
#include "Utf8Path.h"
#include <iterator>
#include <vector>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>

// The name prompt of Troll Sports Math, a copy-protected 800K WOZ, on the //c
// Plus's internal drive and on a UniDisk 3.5 behind a Liron.
//
// The page is checked whole, its hidden bytes included, so its fingerprint says
// what RAM held at power-on: the game never writes 40 of the 512 bytes HGR does
// not show (eight each from $3D78, $3DF8, $3E78, $3EF8 and $3F78). POM2 and
// MAME power on with 00 FF, Casso with FF FF 00 00 (DramPowerOnPattern.cpp @
// c57c591d). [D] Each gives the other's fingerprint once its RAM starts the
// same: E2042ED4 is MAME 0.288/0.289's page, 35B52330 Casso's (found
// 2026-12-12; the picture itself never differed).
namespace {
constexpr uint32_t kMamePage = 0xE2042ED4, kCassoPage = 0x35B52330;

int runToPrompt(const char* machine, bool cassoRam)
{
    const bool internal = std::string(machine) == "iicplus";
    const char* named = std::getenv("POM2_TROLL_WOZ");
    const std::string disk = named ? named : pom2::findResource("disks_3.5/TrollSportsMath.woz");
    const auto rom = pom2::findResource(internal ? "roms/apple2cp.rom" : "roms/apple2e.rom");
    if (disk.empty()) return 77;

    if (rom.empty()) return 77;
    std::ifstream file(pom2::fsPath(disk), std::ios::binary);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), {});
    if (pom2::sha256Hex(bytes.data(), bytes.size()) !=
        "d8f5e3e7a0ace326689af0afd16503c4327b1f38d3db3d233c4877e1948dfc1f") return 1;

    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    mem.setIIEMode(true);
    mem.clearRam();
    mem.resetSoftSwitches();
    if (cassoRam)
        for (int addr = 0; addr < 0xC000; ++addr)
            mem.memWrite(static_cast<uint16_t>(addr), (addr & 2) ? 0x00 : 0xFF);
    if (!mem.loadAppleIIRom(rom.c_str(), internal)) return 1;

    pom2::IWMDevice iwm;
    pom2::SmartPortHub hub;
    pom2::Sony35Drive sony;
    pom2::Disk35Image image;
    pom2::LironCard* liron = nullptr;
    if (internal) {
        image.setWriteBackEnabled(false);
        if (!image.loadFile(disk)) return 1;
        sony.setImage(&image);
        sony.notifyMediaChange();
        hub.attach(&iwm);
        hub.setSony35(&sony, nullptr);
        mem.setIWM(&iwm);
        mem.setSmartPortHub(&hub);
        auto shadow = std::make_unique<DiskIICard>(6);
        shadow->setIWM(&iwm);
        mem.slotBus().plug(6, std::move(shadow));
    } else {
        auto card = std::make_unique<pom2::LironCard>(5);
        liron = card.get();
        std::string error;
        if (!card->romLoaded()) return 77;
        if (!std::getenv("POM2_UNIDISK_ROM") && pom2::findResource("roms/unidisk.bin").empty())
            return 77;
        card->sessionImage(0).setWriteBackEnabled(false);
        if (!card->mountBay(0, disk, error)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        mem.slotBus().plug(5, std::move(card));
    }
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    cpu.hardReset();


    uint32_t hash = 0;
    for (long cycles = 0; cycles < 60'000'000;) {
        cycles += cpu.run(4096);
        if (internal) iwm.tick(mem.getCycleCounter());
        if (cycles % 250000 >= 4096) continue;
        hash = 2166136261u;
        for (int addr = 0x2000; addr < 0x4000; ++addr)
            hash = (hash ^ mem.peekMainRam(addr)) * 16777619u;
        if (cassoRam && hash == kCassoPage) {
            std::printf("%s, Casso's power-on RAM: its %08X at %ld cycles\n", machine, hash, cycles);
            return 0;
        }
        if (!cassoRam && hash == kMamePage && pom2::sha256Hex(mem.data() + 0x2000, 8192) ==
            "fe7faee0bf18d96bd121cd40fb916adcff4dd23d86989e6b9663b1bab47e0445") {
            if (liron) {
                std::vector<uint8_t> saved, roundTrip;
                liron->appendSnapshotState(saved);
                if (saved.size() < 4 || saved[3] != '3') return 1;
                // Restore into a newly powered card. A truncated drive record
                // must leave it untouched, and the complete record must
                // recover the RAM and device state without the original CPU.
                auto restored = std::make_unique<pom2::LironCard>(5);
                std::vector<uint8_t> medium;
                std::string error;
                if (!liron->sessionImage(0).appendSessionMedia(medium, error) ||
                    !restored->sessionImage(0).loadSessionMedia(medium.data(), medium.size(), error, true))
                    return 1;
                std::vector<uint8_t> initial, afterTruncation;
                restored->appendSnapshotState(initial);
                restored->loadSnapshotState(saved.data(), saved.size()-1);
                restored->appendSnapshotState(afterTruncation);
                if (initial != afterTruncation) return 1;
                restored->loadSnapshotState(saved.data(), saved.size());
                restored->appendSnapshotState(roundTrip);
                if (roundTrip != saved) {
                    std::fprintf(stderr, "UniDisk snapshot differs after restore\n");
                    return 1;
                }
            }
            std::printf("%s: name prompt at %ld cycles\n", machine, cycles);
            return 0;
        }
    }
    std::fprintf(stderr, "%s: HGR=%08x PC=%04x track=%d blocks=%d\n",
                 machine, hash, cpu.getProgramCounter(), sony.track(),
                 liron ? int(liron->busProgress().blocksRead) : 0);
    if (std::getenv("POM2_HGR_DIAGNOSTIC")) {
        std::ofstream out(std::getenv("POM2_HGR_DIAGNOSTIC"), std::ios::binary);
        out.write(reinterpret_cast<const char*>(mem.data() + 0x2000), 8192);
    }
    for (int row = 0; row < 24; ++row) {
        for (int x = 0; x < 40; ++x) {
            const unsigned v = mem.peekMainRam(0x400 + 128*(row%8) + 40*(row/8) + x) & 127;
            std::putchar(v < 32 ? '.' : v);
        }
        std::putchar('\n');
    }
    return 1;
}
} // namespace

int main(int argc, char** argv)
{
    if (argc != 2) return 1;
    const int result = runToPrompt(argv[1], false);
    return result ? result : runToPrompt(argv[1], true);
}
