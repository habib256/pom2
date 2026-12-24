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

// zip_chip_apple2_boot — a ][+ with a Zip Chip boots DOS 3.3 (ZipChip.h §
// Machines; [B] ZIP CHIP Instruction Manual, 1987, p. 5, "Installing the ZIP
// CHIP in an Apple // Plus"). The real ][+ ROM's autostart finds the Disk II
// in slot 6 and boots a COPY of the DOS 3.3 System Master, once with Apple's
// boot PROM and sequencer and once without them (POM2's own boot PROM and
// sequencer): the chip slows slot 6 down (mask $E4) for every disk access,
// the program runs on the chip's 65C02, and once the drive is quiet the
// machine runs at 4 MHz.
//
// Needs roms/apple2p.rom (or roms/apple2.rom) and the test media: exits 77
// (skipped) without them. Apple's Disk II PROMs are optional — the leg that
// needs them is skipped, with a message, when they are missing.

#include "TestTempPath.h"
#include "CpuClock.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "M6502.h"
#include "Memory.h"
#include "ZipChip.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <memory>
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

bool screenHas(const uint8_t* ram, const char* text)
{
    std::string out;
    for (int row = 0; row < 24; ++row) {
        const int base = 0x400 + 0x80 * (row % 8) + 0x28 * (row / 8);
        for (int col = 0; col < 40; ++col) out += static_cast<char>(ram[base + col] & 0x7F);
        out += '\n';
    }
    return out.find(text) != std::string::npos;
}

long burnFrame(EmulationController& c)
{
    uint64_t before;
    { auto st = c.lockState(); before = st.memory().getCycleCounter(); }
    c.tickFrame();
    auto st = c.lockState();
    return static_cast<long>(st.memory().getCycleCounter() - before);
}

void boot(const std::string& rom, const std::string& disk, bool applePromsPresent, bool own)
{
    const char* leg = own ? "POM2's PROM" : "Apple's PROM";
    const long cpf = POM2_TIMING_NTSC.cyclesPerFrame;
    const double fastMul = pom2::ZipChip::kFastHz / 1022727.0;
    EmulationController c;
    c.setCyclesPerFrame(cpf);
    {
        auto st = c.lockState();
        Memory& m = st.memory();
        m.setIIEMode(false);
        if (!m.loadAppleIIRom(rom.c_str())) { expect(false, "the ][+ ROM loads"); return; }
        st.cpu().setCpuMode(M6502::CpuMode::NMOS);
        auto card = std::make_unique<DiskIICard>(6);
        card->setIwmHost(false);                    // a ][+ has no IWM (SlotCardFactory)
        card->setWriteBackEnabled(false);
        if (!own && applePromsPresent) {
            expect(card->loadBootRom(find("roms/disk2.rom")) &&
                   card->loadLssRom(find("roms/diskii_p6.rom"), /*selectBitLss=*/false),
                   "Apple's Disk II PROMs load");
        }
        expect(card->usingPom2BootRom() == own, "the card boots from the PROM this leg names");
        expect(card->insertDisk(disk), "the copied DOS 3.3 image mounts");
        m.slotBus().plug(6, std::move(card));
    }
    c.setVideoStandard(VideoStandard::NTSC);
    c.setZipChipInstalled(true);
    c.coldBoot();
    c.setMode(EmulationController::Mode::Running);
    pom2::ZipChip& zip = c.zipChip();

    bool banner = false, slowSeen = false;
    int frames = 0;
    for (; frames < 1200 && !banner; ++frames) {
        (void)burnFrame(c);
        auto st = c.lockState();
        Memory& m = st.memory();
        if (zip.delayActive(m.getCycleCounter())) slowSeen = true;
        banner = screenHas(m.data(), "DOS VERSION 3.3");
    }
    std::printf("%s: banner after %d frames, slot-6 window seen %d\n", leg, frames, slowSeen);
    expect(banner, own ? "POM2's PROM: a ][+ with a Zip Chip boots DOS 3.3"
                       : "Apple's PROM: a ][+ with a Zip Chip boots DOS 3.3");
    expect(slowSeen, "the boot ran inside the chip's slot-6 window (mask $E4)");
    // The System Master's HELLO goes on loading (Integer BASIC into the
    // language card, ~5 s at the stock clock inside the slot-6 window) after
    // its banner. Once the drive is quiet the chip is back at 4 MHz.
    // Quiet = two seconds (120 frames) with no window open at a frame's end;
    // the load has gaps of a frame between its files.
    int quietAfter = 0;
    for (int run = 0; quietAfter < 3000 && run < 120; ++quietAfter) {
        (void)burnFrame(c);
        auto st = c.lockState();
        run = zip.delayActive(st.memory().getCycleCounter()) ? 0 : run + 1;
    }
    std::printf("%s: the drive quiet %d frames after the banner\n", leg, quietAfter);
    const long idle = burnFrame(c);
    {
        auto st = c.lockState();
        expect(!zip.delayActive(st.memory().getCycleCounter()) &&
               std::fabs(st.memory().cpuSpeedMultiplier() - fastMul) < 1e-9,
               "the drive quiet, the chip back at 4 MHz");
        expect(st.cpu().effectiveCpuMode() == M6502::CpuMode::CMOS &&
               st.cpu().getCpuMode() == M6502::CpuMode::NMOS,
               "DOS 3.3 ran on the chip's 65C02; the ][+'s own CPU stays NMOS");
    }
    std::printf("%s: idle frame %ld cycles (x%.2f)\n", leg, idle, double(idle) / double(cpf));
    expect(std::fabs(double(idle) / double(cpf) - fastMul) < 0.05, "an idle frame burns 4 MHz");
}
} // namespace

int main()
{
    std::string rom = find("roms/apple2p.rom");
    if (rom.empty()) rom = find("roms/apple2.rom");
    const std::string master = find("disks_5.4/dsk/dos33_master.dsk");
    if (rom.empty() || master.empty()) {
        std::printf("zip_chip_apple2_boot: SKIP (no roms/apple2p.rom or apple2.rom, or no "
                    "disks_5.4/dsk/dos33_master.dsk; run tools/fetch_test_media.py)\n");
        return 77;
    }
    // A copy: the tracked image is never mounted (CLAUDE.md, media write policy).
    std::error_code ec;
    const auto copy = pom2test::tempDir() /
                      ("pom2_zip_apple2_boot_" + std::to_string(std::random_device{}()) + ".dsk");
    if (ec || !std::filesystem::copy_file(master, copy, ec) || ec) {
        std::printf("FAIL: cannot copy %s\n", master.c_str());
        return 1;
    }
    const bool applePromsPresent = !find("roms/disk2.rom").empty() && !find("roms/diskii_p6.rom").empty();
    if (applePromsPresent) boot(rom, copy.string(), true, /*own=*/false);
    else std::printf("Apple's PROM: skipped (no roms/disk2.rom or diskii_p6.rom)\n");
    boot(rom, copy.string(), applePromsPresent, /*own=*/true);
    std::filesystem::remove(copy, ec);

    std::printf("zip_chip_apple2_boot: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
