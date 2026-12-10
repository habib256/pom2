// SPDX-License-Identifier: GPL-3.0-or-later
#include "SuperDriveGcrCard.h"
#include "ResourcePaths.h"
#include "Sha256.h"
#include <cstdio>
#include <fstream>
#include <iterator>

int main()
{
    const auto host = pom2::findResource("roms/apple2e.rom");
    const auto path = pom2::findResource("roms/341-0438-a.bin");
    const auto disk = pom2::findResource("disks_3.5/A2DeskTop-1.5-en_800k.2mg");
    if (path.empty() || host.empty() || disk.empty()) return 77;
    std::array<uint8_t, 32768> rom{};
    std::ifstream file(path, std::ios::binary);
    if (!file.read(reinterpret_cast<char*>(rom.data()), rom.size()) || file.peek() != EOF ||
        pom2::sha256Hex(rom.data(),rom.size()) !=
        "084587835c1d2c92f5708a9745fdd43ba32136fcdb861a12ee7d690de22dc172") return 1;
    // This test also runs directly outside CTest. Always protect the corpus.
#ifdef _WIN32
    _putenv_s("POM2_MEDIA_WRITE_DEFAULT", "protected");
#else
    setenv("POM2_MEDIA_WRITE_DEFAULT", "protected", 1);
#endif
    auto card = std::make_unique<pom2::SuperDriveGcrCard>(rom);
    if (!card->mount(0, disk) || !card->image(0).isWriteProtected()) return 1;
    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    mem.setIIEMode(true);
    mem.clearRam();
    mem.resetSoftSwitches();
    if (!mem.loadAppleIIRom(host.c_str(), false)) return 1;
    mem.slotBus().plug(5, std::move(card));
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    cpu.hardReset();
    for (unsigned frame = 0; frame < 100; ++frame) {
        cpu.run(500000);
        for (int row = 0; row < 24; ++row) {
            std::string line;
            const int start = 1024 + 128*(row%8) + 40*(row/8);
            for (int col = 0; col < 40; ++col) {
                line += char(mem.auxData()[start + col] & 127);
                line += char(mem.peekMainRam(start + col) & 127);
            }
            if (line.find("Starting Apple II DeskTop") != std::string::npos ||
                line.find("Starting Apple II Desktop") != std::string::npos) {
                std::printf("Guest display after cold boot: %s\n", line.c_str());
                return 0;
            }
        }
    }
    std::fprintf(stderr, "Desktop banner missing, host PC=%04x, slot signature=%02x %02x\n",
                 cpu.getProgramCounter(), mem.memRead(0xc501), mem.memRead(0xc503));
    return 1;
}
