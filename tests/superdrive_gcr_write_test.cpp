// SPDX-License-Identifier: GPL-3.0-or-later
#include "SuperDriveGcrCard.h"
#include "ResourcePaths.h"
#include "TestTempPath.h"
#include <fstream>
#include <iterator>

int main()
{
    const auto host = pom2::findResource("roms/apple2e.rom");
    const auto firmware = pom2::findResource("roms/341-0438-a.bin");
    if (host.empty() || firmware.empty()) return 77;
    const auto path = pom2test::tempPath("superdrive-write.po");
    struct Cleanup {
        const std::string& path;
        ~Cleanup() { std::error_code err; std::filesystem::remove(path, err); }
    } cleanup{path};

    std::vector<uint8_t> expected(819200, 0x71);
    expected[0] = 1;
    expected[1] = 0x4c; expected[2] = 1; expected[3] = 8; // Boot into JMP $0801.
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(expected.data()), expected.size());
    out.close();
    if (!out) return 1;
    std::array<uint8_t, 32768> rom{};
    std::ifstream fw(firmware, std::ios::binary);
    if (!fw.read(reinterpret_cast<char*>(rom.data()), rom.size()) || fw.peek()!=EOF) return 1;
    // The CTest media policy protects the corpus. This image is private.
#ifdef _WIN32
    _putenv_s("POM2_MEDIA_WRITE_DEFAULT", "writable");
#else
    setenv("POM2_MEDIA_WRITE_DEFAULT", "writable", 1);
#endif
    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    mem.setIIEMode(true);
    mem.clearRam();
    mem.resetSoftSwitches();
    if (!mem.loadAppleIIRom(host.c_str())) return 1;
    auto card = std::make_unique<pom2::SuperDriveGcrCard>(rom);
    auto* drive = card.get();
    if (!card->mount(0, path)) return 1;
    mem.slotBus().plug(5, std::move(card));
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    cpu.hardReset();
    // Every guest call ends in a JMP to itself. Stop there as soon as the
    // firmware returns, keeping the original cycle budget for a stuck drive.
    auto runToReturn = [&](uint16_t pc, int budget) {
        for (int used = 0; used < budget && cpu.getProgramCounter() != pc; used += 10000)
            cpu.run(10000);
    };
    runToReturn(0x801, 10000000);
    if (cpu.getProgramCounter() != 0x801) return 1;
    const uint8_t call[] = {0x20, mem.memRead(0xc5ff), 0xc5, 0x4c, 3, 3};
    for (unsigned i = 0; i < sizeof(call); ++i) mem.memWrite(0x300+i, call[i]);
    // First/last blocks on either side of every GCR zone boundary:
    // 16 cylinders per zone, two sides, 12/11/10/9/8 sectors per side.
    for (unsigned block : {42u, 383u, 384u, 735u, 736u, 1055u, 1056u,
                           1160u, 1343u, 1344u, 1599u}) {
        for (unsigned cmd : {2u, 1u}) {
            const uint8_t params[] = {uint8_t(cmd), 0x50, 0, 0x20, uint8_t(block), uint8_t(block>>8)};
            for (unsigned i = 0; i < sizeof(params); ++i) mem.memWrite(0x42+i, params[i]);
            for (unsigned i = 0; i < 512; ++i) {
                expected[block*512+i] = uint8_t(i + block);
                mem.memWrite(0x2000+i, cmd == 2 ? expected[block*512+i] : 0);
            }
            cpu.setProgramCounter(0x300);
            runToReturn(0x303, 5000000);
            if (cpu.getProgramCounter() != 0x303 || (cpu.getStatusRegister() & 1)) return 1;
            for (unsigned i = 0; i < 512; ++i)
                if (mem.memRead(0x2000+i) != expected[block*512+i]) return 1;
        }
    }
    // SmartPort CONTROL/EJECT through the host-side ROM entry (ProDOS + 3).
    const uint8_t ejectCall[] = {0x20, uint8_t(call[1]+3), 0xc5, 4, 0x20, 3, 0x4c, 6, 3};
    const uint8_t ejectParams[] = {3, 1, 0, 4, 4};
    for (unsigned i=0; i<sizeof(ejectCall); ++i) mem.memWrite(0x300+i, ejectCall[i]);
    for (unsigned i=0; i<sizeof(ejectParams); ++i) mem.memWrite(0x320+i, ejectParams[i]);
    mem.memWrite(0x400, 0); mem.memWrite(0x401, 0);
    cpu.setProgramCounter(0x300);
    runToReturn(0x306, 5000000);
    if (cpu.getProgramCounter()!=0x306 || (cpu.getStatusRegister() & 1) || drive->image(0).isLoaded()) {
        std::fprintf(stderr, "EJECT PC=%04x A=%02x loaded=%d\n", cpu.getProgramCounter(), cpu.getAccumulator(), drive->image(0).isLoaded());
        return 1;
    }
    const auto second = pom2test::tempPath("superdrive-replacement.po");
    Cleanup cleanSecond{second};
    auto replacement = expected;
    for (unsigned i=0;i<512;++i) replacement[42*512+i] ^= 0xa5;
    std::ofstream(second, std::ios::binary).write(reinterpret_cast<const char*>(replacement.data()), replacement.size());
    if (!drive->mount(0, second)) return 1;
    for (unsigned i=0;i<sizeof(call);++i) mem.memWrite(0x300+i,call[i]);
    const uint8_t readParams[] = {1,0x50,0,0x20,42,0};
    for (unsigned i=0;i<sizeof(readParams);++i) mem.memWrite(0x42+i,readParams[i]);
    cpu.setProgramCounter(0x300);
    runToReturn(0x303, 5000000);
    if (cpu.getProgramCounter()!=0x303 || (cpu.getStatusRegister() & 1)) return 1;
    for (unsigned i=0;i<512;++i)
        if (mem.memRead(0x2000+i)!=replacement[42*512+i]) return 1;
    mem.slotBus().unplug(5).reset();
    std::ifstream result(path, std::ios::binary);
    std::vector<uint8_t> saved((std::istreambuf_iterator<char>(result)), {});
    return saved == expected ? 0 : 1;
}
