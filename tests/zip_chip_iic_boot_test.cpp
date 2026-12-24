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

// zip_chip_iic_boot — a plain //c with a Zip Chip boots DOS 3.3 (ZipChip.h §
// Machines; [B] ZIP CHIP Instruction Manual, 1987, pp. 9-11, "Installing the
// ZIP CHIP in an Apple //c", text layer). Through the SDK, as the libretro
// core seats it: the real //c ROM (32 KB, rev 0) boots a COPY of the DOS 3.3
// System Master from its built-in drive with the chip in the socket; once the
// drive is quiet an idle loop runs at 4 MHz; then a guest program unlocks the
// chip (four $5A to $C05A), reads its slot mask at $C05C (the chip answers,
// not the //c's IOU), sets 2 MHz at $C05D and locks it ($A5), and the
// machine runs at 2 MHz.
//
// Fails before 2026-12-22: Core::setAccelerator refused the Zip on a //c,
// and Memory::activeAccel never decoded one there.
//
// Needs roms/apple2c-32Kv0.rom, roms/apple2e_char.rom and the test media
// (disks_5.4/dsk/dos33_master.dsk): exits 77 without them.

#include "TestTempPath.h"
#include <pom2/core.hpp>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <random>
#include <string>
#include <system_error>

namespace {
int failures = 0;
void expect(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}

// A file under the repo root, build/ or build/tests (ctest's cwd); "" if absent.
std::string find(const char* rel)
{
    for (const char* root : { "", "../", "../../" }) {
        const std::string p = std::string(root) + rel;
        std::error_code ec;
        if (std::filesystem::is_regular_file(p, ec)) return p;
    }
    return {};
}

bool screenHas(pom2::Core& c, const char* text)
{
    std::string out;
    for (int row = 0; row < 24; ++row) {
        uint8_t line[40];
        const uint16_t base = static_cast<uint16_t>(0x400 + 0x80 * (row % 8) + 0x28 * (row / 8));
        c.readRam(pom2::RamBank::Main, base, line, sizeof line);
        for (uint8_t v : line) out += static_cast<char>(v & 0x7F);
        out += '\n';
    }
    return out.find(text) != std::string::npos;
}

constexpr int    kFrame = 17030;                     // NTSC beam cycles per frame
constexpr double kStock = 1022727.0;
constexpr double kFour  = 4000000.0 / kStock;        // $C05D = $00: Clk, 4 MHz
constexpr double kTwo   = 2000000.0 / kStock;        // $C05D = $40: Clk/2 (Table 3)
} // namespace

int main()
{
    const std::string rom    = find("roms/apple2c-32Kv0.rom");
    const std::string chars  = find("roms/apple2e_char.rom");
    const std::string master = find("disks_5.4/dsk/dos33_master.dsk");
    if (rom.empty() || chars.empty() || master.empty()) {
        std::printf("zip_chip_iic_boot: SKIP (needs roms/apple2c-32Kv0.rom, roms/apple2e_char.rom "
                    "and disks_5.4/dsk/dos33_master.dsk; run tools/fetch_test_media.py)\n");
        return 77;
    }
    // A copy: the tracked image is never mounted (CLAUDE.md, media write policy).
    std::error_code ec;
    const auto copy = pom2test::tempDir() /
                      ("pom2_zip_iic_boot_" + std::to_string(std::random_device{}()) + ".dsk");
    if (ec || !std::filesystem::copy_file(master, copy, ec) || ec) {
        std::printf("FAIL: cannot copy %s\n", master.c_str());
        return 1;
    }
    std::filesystem::permissions(copy, std::filesystem::perms::owner_write,
                                 std::filesystem::perm_options::add, ec);

    pom2::CoreConfig cfg;
    cfg.machine = pom2::Machine::AppleIIc;
    cfg.timing  = pom2::VideoTiming::NTSC;
    pom2::Core c(cfg);
    expect(c.loadRom(rom, /*lowerBankFor32K=*/true), "the //c ROM loads");
    expect(c.loadCharacterRom(chars), "the character ROM loads");
    const std::string p6 = find("roms/diskii_p6.rom");
    expect(c.attachDiskII("", p6), "the built-in drive is attached");
    expect(c.insertDisk(0, copy.string()), "the copied DOS 3.3 image mounts");
    expect(c.setAccelerator(pom2::Accelerator::FastChip) == false,
           "a plain //c refuses the FASTChip, a //e part");
    expect(c.setAccelerator(pom2::Accelerator::ZipChip), "a plain //c takes the Zip Chip");
    c.coldBoot();

    bool banner = false;
    int frames = 0;
    for (; frames < 1800 && !banner; ++frames) {
        c.runVideo(kFrame);
        banner = screenHas(c, "DOS VERSION 3.3");
    }
    std::printf("  DOS 3.3 banner after %d frames\n", frames);
    expect(banner, "a //c with a Zip Chip boots DOS 3.3");

    // Let HELLO finish and the drive stop, then an idle loop.
    for (int i = 0; i < 600; ++i) c.runVideo(kFrame);
    const uint8_t idle[] = {0x4C, 0x00, 0x03};       // $0300: JMP $0300
    c.writeRam(pom2::RamBank::Main, 0x0300, idle, sizeof idle);
    pom2::CpuState st = c.cpuState();
    st.programCounter = 0x0300;
    c.setCpuState(st);
    for (int i = 0; i < 120; ++i) c.runVideo(kFrame);
    std::printf("  idle loop: x%.3f\n", c.cpuSpeedMultiplier());
    expect(std::fabs(c.cpuSpeedMultiplier() - kFour) < 0.01, "an idle loop runs at 4 MHz");

    // The manual's sequence (p. 24), run by the 6502: unlock, read the slot
    // mask, set the speed, lock.
    const uint8_t prog[] = {
        0xA9, 0x5A,                    // LDA #$5A
        0x8D, 0x5A, 0xC0,              // STA $C05A  ×4: unlock
        0x8D, 0x5A, 0xC0,
        0x8D, 0x5A, 0xC0,
        0x8D, 0x5A, 0xC0,
        0xAD, 0x5C, 0xC0,              // LDA $C05C  the slot/speaker mask
        0x85, 0x10,                    // STA $10
        0xA9, 0x40,                    // LDA #$40   Clk/2
        0x8D, 0x5D, 0xC0,              // STA $C05D
        0xA9, 0xA5,                    // LDA #$A5
        0x8D, 0x5A, 0xC0,              // STA $C05A  lock
        0x4C, 0x1D, 0x03,              // $031D: JMP $031D
    };
    static_assert(sizeof prog == 0x1D + 3, "the loop sits at $031D");
    const uint8_t zero = 0;
    c.writeRam(pom2::RamBank::Main, 0x0010, &zero, 1);
    c.writeRam(pom2::RamBank::Main, 0x0300, prog, sizeof prog);
    st = c.cpuState();
    st.programCounter = 0x0300;
    c.setCpuState(st);
    for (int i = 0; i < 120; ++i) c.runVideo(kFrame);
    uint8_t mask = 0;
    c.readRam(pom2::RamBank::Main, 0x0010, &mask, 1);
    std::printf("  unlocked $C05C read $%02X, then x%.3f\n", mask, c.cpuSpeedMultiplier());
    expect(mask == 0xE4, "unlocked, $C05C is the chip's slot mask ($E4 after a reset)");
    expect(std::fabs(c.cpuSpeedMultiplier() - kTwo) < 0.01, "$C05D = $40 runs the //c at 2 MHz");

    std::filesystem::remove(copy, ec);
    std::printf("zip_chip_iic_boot: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
