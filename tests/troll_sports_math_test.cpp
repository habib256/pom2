// SPDX-License-Identifier: GPL-3.0-or-later
#include "DiskIICard.h"
#include "LironCard.h"
#include "M6502.h"
#include "ResourcePaths.h"
#include "SmartPortHub.h"
#include "Sha256.h"
#include <iterator>
#include <vector>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>

int main(int argc, char** argv)
{
    if (argc != 2) return 1;
    const bool internal = std::string(argv[1]) == "iicplus";
    const char* disk = std::getenv("POM2_TROLL_WOZ");
    const auto rom = pom2::findResource(internal ? "roms/apple2cp.rom" : "roms/apple2e.rom");
    if (!disk) return 77;

    if (rom.empty()) return 77;
    std::ifstream file(disk, std::ios::binary);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), {});
    if (pom2::sha256Hex(bytes.data(), bytes.size()) !=
        "d8f5e3e7a0ace326689af0afd16503c4327b1f38d3db3d233c4877e1948dfc1f") return 1;

    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    mem.setIIEMode(true);
    mem.clearRam();
    mem.resetSoftSwitches();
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


    // [D] MAME 0.288 apple2cp, raw main HGR at the name prompt.
    uint32_t hash = 0;
    for (long cycles = 0; cycles < 60'000'000;) {
        cycles += cpu.run(4096);
        if (internal) iwm.tick(mem.getCycleCounter());
        if (cycles % 250000 >= 4096) continue;
        hash = 2166136261u;
        for (int addr = 0x2000; addr < 0x4000; ++addr)
            hash = (hash ^ mem.peekMainRam(addr)) * 16777619u;
        if (hash == 0xe2042ed4 && pom2::sha256Hex(mem.data() + 0x2000, 8192) ==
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
            std::printf("%s: name prompt at %ld cycles\n", argv[1], cycles);
            return 0;
        }
    }
    std::fprintf(stderr, "%s: HGR=%08x PC=%04x track=%d blocks=%d\n",
                 argv[1], hash, cpu.getProgramCounter(), sony.track(),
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
