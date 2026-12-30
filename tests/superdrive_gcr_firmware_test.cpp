// SPDX-License-Identifier: GPL-3.0-or-later
#include "SuperDriveGcrCard.h"
#include "ResourcePaths.h"
#include "Sha256.h"
#include <cstdio>
#include <fstream>
#include <iterator>

// [B] SWIM Chip User's Reference (Jan. 1988) p. 21: the parameter counter is
// "set to zero after any access is made to the Mode 0 register (register 6)".
// A program of our own on the card's 65C02: a write of Mode 1 does not rewind.
static bool parameterCounter()
{
    std::array<uint8_t, 32768> rom{};
    std::size_t at = 0;
    const auto put = [&](std::initializer_list<int> bytes) { for (int b : bytes) rom[at++] = uint8_t(b); };
    const auto store = [&](int value, int reg) { put({0xA9, value, 0x8D, reg, 0x0A}); };
    put({0xAD, 0x0D, 0x0A});                                    // LDA $0A0D: Q6 on
    for (int mode : {0x57, 0x17, 0x57, 0x57}) store(mode, 0x0F); // to the ISM
    store(0, 6);
    for (int value : {0x11, 0x22, 0x33}) store(value, 3);
    store(0, 7);
    store(0x44, 3);
    put({0xAD, 0x06, 0x0A});                                    // a read rewinds too
    for (int i = 0; i < 4; ++i) put({0xAD, 0x0B, 0x0A, 0x8D, i, 0x7C});
    put({0xDB});                                                // STP
    rom[0x7FFC] = 0x00;
    rom[0x7FFD] = 0x80;
    pom2::SuperDriveGcrCard card(rom);
    card.advanceCycles(2000);
    for (int i = 0; i < 4; ++i)
        if (card.expansionRomRead(uint16_t(0x400 + i)) != 0x11 * (i + 1)) {
            std::fprintf(stderr, "SWIM parameter %d reads %02x\n", i, card.expansionRomRead(uint16_t(0x400 + i)));
            return false;
        }
    return true;
}

// [B] The same reference pp. 21, 22, 25: Setup reads back, the phase levels cross the
// change of mode, Handshake bit 4 follows Mode bit 7.
static bool registersReadBack()
{
    std::array<uint8_t, 32768> rom{};
    std::size_t at = 0;
    const auto put = [&](std::initializer_list<int> bytes) { for (int b : bytes) rom[at++] = uint8_t(b); };
    const auto store = [&](int value, int reg) { put({0xA9, value, 0x8D, reg, 0x0A}); };
    const auto keep = [&](int reg, int to) { put({0xAD, reg, 0x0A, 0x8D, to, 0x7C}); };
    put({0xAD, 0x01, 0x0A, 0xAD, 0x05, 0x0A, 0xAD, 0x0D, 0x0A});     // PH0, PH2, Q6 on
    for (int mode : {0x57, 0x17, 0x57, 0x57}) store(mode, 0x0F);
    keep(0x0C, 0);
    store(0x62, 5);
    keep(0x0D, 1);
    store(0x80, 7);
    keep(0x0F, 2);
    put({0xDB});
    rom[0x7FFC] = 0x00;
    rom[0x7FFD] = 0x80;
    pom2::SuperDriveGcrCard card(rom);
    card.advanceCycles(2000);
    const int want[] = {0xF5, 0x62, 0x10};
    for (int i = 0; i < 3; ++i)
        if (card.expansionRomRead(uint16_t(0x400 + i)) != want[i]) {
            std::fprintf(stderr, "SWIM register %d reads %02x, not %02x\n", i, card.expansionRomRead(uint16_t(0x400 + i)), want[i]);
            return false;
        }
    return true;
}

int main()
{
    if (!parameterCounter() || !registersReadBack()) return 1;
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
