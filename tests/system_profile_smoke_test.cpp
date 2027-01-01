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

// The SystemProfile / ProfileConfig plumbing: every profile addressable, its
// CPU / iieMode / ROM-probe / built-in-slot mapping, the keys and their
// aliases, and the Memory + M6502 state a profile switch or a reset leaves.
// MainWindow::applyProfile itself is NOT exercised (it needs ImGui + GLFW).

#include "TestTempPath.h"
#include "M6502.h"
#include "Memory.h"
#include "SystemProfile.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

void testAllProfilesEnumerated()
{
    const auto& all = pom2::allProfiles();
    assert(all.size() == 9);
    // Display order: NTSC chronologically, then the PAL block (Unenhanced
    // //e before Enhanced //e, mirroring the NTSC pairing, //c last).
    assert(all[0] == pom2::SystemProfile::AppleII);
    assert(all[1] == pom2::SystemProfile::AppleIIPlus);
    assert(all[2] == pom2::SystemProfile::AppleIIeUnenhanced);
    assert(all[3] == pom2::SystemProfile::AppleIIe);
    assert(all[4] == pom2::SystemProfile::AppleIIc);
    assert(all[5] == pom2::SystemProfile::AppleIIcPlus);
    assert(all[6] == pom2::SystemProfile::AppleIIeUnenhancedPAL);
    assert(all[7] == pom2::SystemProfile::AppleIIePAL);
    assert(all[8] == pom2::SystemProfile::AppleIIcPAL);

    // NTSC profiles are 262-line/60 Hz (17030 cyc/frame = one video frame);
    // the three PAL profiles are 312-line/50 Hz (20280, ditto — CpuClock.h).
    // PAL profiles otherwise inherit their NTSC sibling's CPU/iieMode/slots.
    for (auto p : { pom2::SystemProfile::AppleIIeUnenhancedPAL,
                    pom2::SystemProfile::AppleIIePAL,
                    pom2::SystemProfile::AppleIIcPAL }) {
        const auto& c = pom2::profileConfig(p);
        assert(c.videoStandard == VideoStandard::PAL);
        assert(c.defaultCyclesPerFrame == 20280);
        assert(c.iieMode);                              // all are IIe-class
    }
    // CPU follows the NTSC sibling: Enhanced PAL //e and //c PAL are 65C02;
    // the Unenhanced PAL //e is NMOS — the French Touch machine, where the
    // 6502-only corpus's per-line cycle counts hold (65C02 runs its
    // `LSR abs,X` dispatcher one cycle short and the rasters drift).
    assert(pom2::profileConfig(pom2::SystemProfile::AppleIIePAL).defaultCpu
           == M6502::CpuMode::CMOS);
    assert(pom2::profileConfig(pom2::SystemProfile::AppleIIcPAL).defaultCpu
           == M6502::CpuMode::CMOS);
    assert(pom2::profileConfig(pom2::SystemProfile::AppleIIeUnenhancedPAL)
               .defaultCpu == M6502::CpuMode::NMOS);
    // …and its ROM probes are the Unenhanced dumps, not the Enhanced one.
    assert(pom2::profileConfig(pom2::SystemProfile::AppleIIeUnenhancedPAL)
               .romProbeOrder.front() == "roms/apple2e_unenh.rom");
    assert(pom2::profileConfig(pom2::SystemProfile::AppleIIe).videoStandard
           == VideoStandard::NTSC);
    // //c PAL inherits the //c's on-board slot lock (SmartPort at sl5, etc.).
    assert(pom2::profileConfig(pom2::SystemProfile::AppleIIcPAL)
               .builtInSlots[5].has_value());
}

void testProfileDefaults()
{
    // II / II+ are NMOS, no IIe paging.
    const auto& cII   = pom2::profileConfig(pom2::SystemProfile::AppleII);
    const auto& cIIp  = pom2::profileConfig(pom2::SystemProfile::AppleIIPlus);
    assert(cII.defaultCpu  == M6502::CpuMode::NMOS);
    assert(cIIp.defaultCpu == M6502::CpuMode::NMOS);
    assert(!cII.iieMode);
    assert(!cIIp.iieMode);

    // IIe Enhanced / IIc / IIc+ are CMOS with IIe paging on. IIe Unenhanced
    // is NMOS (1983 shipped 6502 NMOS) but still IIe-class.
    const auto& cIIeU = pom2::profileConfig(pom2::SystemProfile::AppleIIeUnenhanced);
    const auto& cIIe  = pom2::profileConfig(pom2::SystemProfile::AppleIIe);
    const auto& cIIc  = pom2::profileConfig(pom2::SystemProfile::AppleIIc);
    const auto& cIIcp = pom2::profileConfig(pom2::SystemProfile::AppleIIcPlus);
    assert(cIIeU.defaultCpu == M6502::CpuMode::NMOS);
    assert(cIIe.defaultCpu  == M6502::CpuMode::CMOS);
    assert(cIIc.defaultCpu  == M6502::CpuMode::CMOS);
    assert(cIIcp.defaultCpu == M6502::CpuMode::CMOS);
    assert(cIIeU.iieMode);
    assert(cIIe.iieMode);
    assert(cIIc.iieMode);
    assert(cIIcp.iieMode);

    for (auto p : pom2::allProfiles()) {
        const auto& c = pom2::profileConfig(p);
        assert(!c.romProbeOrder.empty());
        assert(!c.charRomProbeOrder.empty());
        assert(!c.displayName.empty());
        assert(c.defaultCyclesPerFrame > 0);
    }
}

void testKeyRoundTrip()
{
    for (auto p : pom2::allProfiles()) {
        const std::string_view k = pom2::profileKey(p);
        assert(!k.empty());
        const pom2::SystemProfile back = pom2::profileFromKey(k);
        assert(back == p);
    }
}

void testKeyAliases()
{
    assert(pom2::profileFromKey("apple2")       == pom2::SystemProfile::AppleII);
    assert(pom2::profileFromKey("appleii")      == pom2::SystemProfile::AppleII);
    assert(pom2::profileFromKey("ii")           == pom2::SystemProfile::AppleII);
    assert(pom2::profileFromKey("apple2plus")   == pom2::SystemProfile::AppleIIPlus);
    assert(pom2::profileFromKey("appleiiplus")  == pom2::SystemProfile::AppleIIPlus);
    assert(pom2::profileFromKey("ii+")          == pom2::SystemProfile::AppleIIPlus);
    assert(pom2::profileFromKey("iiplus")       == pom2::SystemProfile::AppleIIPlus);
    assert(pom2::profileFromKey("iie-u")        == pom2::SystemProfile::AppleIIeUnenhanced);
    assert(pom2::profileFromKey("iieunenhanced") == pom2::SystemProfile::AppleIIeUnenhanced);
    assert(pom2::profileFromKey("apple2e-1983") == pom2::SystemProfile::AppleIIeUnenhanced);
    assert(pom2::profileFromKey("iie-u-pal")    == pom2::SystemProfile::AppleIIeUnenhancedPAL);
    assert(pom2::profileFromKey("frenchtouch")  == pom2::SystemProfile::AppleIIeUnenhancedPAL);
    assert(pom2::profileFromKey("iie")          == pom2::SystemProfile::AppleIIe);
    assert(pom2::profileFromKey("apple2e")      == pom2::SystemProfile::AppleIIe);
    assert(pom2::profileFromKey("//e")          == pom2::SystemProfile::AppleIIe);
    assert(pom2::profileFromKey("iic")          == pom2::SystemProfile::AppleIIc);
    assert(pom2::profileFromKey("apple2c")      == pom2::SystemProfile::AppleIIc);
    assert(pom2::profileFromKey("//c")          == pom2::SystemProfile::AppleIIc);
    assert(pom2::profileFromKey("iic+")         == pom2::SystemProfile::AppleIIcPlus);
    assert(pom2::profileFromKey("apple2cplus")  == pom2::SystemProfile::AppleIIcPlus);
    assert(pom2::profileFromKey("appleiicplus") == pom2::SystemProfile::AppleIIcPlus);
    assert(pom2::profileFromKey("//c+")         == pom2::SystemProfile::AppleIIcPlus);

    // Empty / unknown falls back to II+.
    assert(pom2::profileFromKey("")          == pom2::SystemProfile::AppleIIPlus);
    assert(pom2::profileFromKey("foo")       == pom2::SystemProfile::AppleIIPlus);
    assert(pom2::profileFromKey("apple3")    == pom2::SystemProfile::AppleIIPlus);
}

// The CPU + Memory state changes `applyProfile` makes, without GLFW/ImGui:
// no state bleeds from one profile into the next.
void testProfileSwitchCycle()
{
    Memory  mem;
    M6502   cpu(&mem);

    const pom2::SystemProfile cycle[] = {
        pom2::SystemProfile::AppleIIPlus,
        pom2::SystemProfile::AppleIIe,
        pom2::SystemProfile::AppleIIc,
        pom2::SystemProfile::AppleIIcPlus,
        pom2::SystemProfile::AppleII,
        pom2::SystemProfile::AppleIIPlus,
    };
    for (auto p : cycle) {
        const auto& cfg = pom2::profileConfig(p);
        // Equivalent of applyProfile core: clearRam → resetSoftSwitches
        // → setIIEMode → cpu.setCpuMode → cpu.hardReset.
        mem.clearRam();
        mem.resetSoftSwitches();
        mem.setIIEMode(cfg.iieMode);
        cpu.setCpuMode(cfg.defaultCpu);
        cpu.hardReset();
        assert(mem.isIIE() == cfg.iieMode);
        assert(cpu.getCpuMode() == cfg.defaultCpu);
    }
}

// 32 KB ROM bank-picking: //e dumps carry firmware in the UPPER 16 KB
// (char data lower), //c / //c+ dumps carry bank 0 in the LOWER 16 KB
// and bank 1 in the upper. Same file size, opposite slicing.
void test32kBankPicking()
{
    namespace fs = std::filesystem;
    // Build a 32 KB synthetic ROM with distinct reset vectors per half.
    //   lower 16K reset @0x3FFC = $FA62 (looks like //c bank 0 cold-start)
    //   upper 16K reset @0x7FFC = $C788 (looks like //c bank 1 alt)
    std::vector<uint8_t> rom(32 * 1024, 0);
    rom[0x3FFC] = 0x62; rom[0x3FFD] = 0xFA;
    rom[0x7FFC] = 0x88; rom[0x7FFD] = 0xC7;

    const fs::path tmp = pom2test::tempDir() /
                         "pom2_system_profile_smoke_32k.rom";
    {
        std::ofstream f(tmp, std::ios::binary);
        f.write(reinterpret_cast<const char*>(rom.data()),
                static_cast<std::streamsize>(rom.size()));
    }

    // //e layout (pickLower=false) — firmware = upper 16K → $FFFC reads
    // bank-1's reset vector.
    {
        Memory mem;
        mem.setIIEMode(true);
        const int rc = mem.loadAppleIIRom(tmp.string().c_str(), /*pickLower=*/false);
        assert(rc == 1);
        const uint16_t reset =
            mem.data()[0xFFFC] | (mem.data()[0xFFFD] << 8);
        assert(reset == 0xC788);
    }

    // //c layout (pickLower=true) — firmware = lower 16K → $FFFC reads
    // bank-0's reset vector. Without it a //c does not boot.
    {
        Memory mem;
        mem.setIIEMode(true);
        const int rc = mem.loadAppleIIRom(tmp.string().c_str(), /*pickLower=*/true);
        assert(rc == 1);
        const uint16_t reset =
            mem.data()[0xFFFC] | (mem.data()[0xFFFD] << 8);
        assert(reset == 0xFA62);
    }

    fs::remove(tmp);
}

// Apple //c $C028 ROMBANK soft switch: with a //c-style 32 KB dump
// loaded (pickLower=true), reads or writes to $C028 toggle which 16 KB
// firmware bank is mapped at $D000-$FFFF (and $C100-$CFFF under INTCXROM).
// On //e-style dumps (pickLower=false), $C028 stays in the cassette
// fall-through path — no banking, no crash.
void testIicRomBankSwitch()
{
    namespace fs = std::filesystem;
    // One marker byte per half at $D000 tells which bank is visible. Reset
    // vectors stay distinct so the loader still distinguishes the layouts.
    std::vector<uint8_t> rom(32 * 1024, 0);
    rom[0x1000] = 0xB0;   // bank 0 marker at $D000
    rom[0x5000] = 0xB1;   // bank 1 marker at $D000
    rom[0x3FFC] = 0x62; rom[0x3FFD] = 0xFA;
    rom[0x7FFC] = 0x88; rom[0x7FFD] = 0xC7;

    const fs::path tmp = pom2test::tempDir() /
                         "pom2_system_profile_smoke_iic_bank.rom";
    {
        std::ofstream f(tmp, std::ios::binary);
        f.write(reinterpret_cast<const char*>(rom.data()),
                static_cast<std::streamsize>(rom.size()));
    }

    // //c layout — bank 0 visible at reset.
    {
        Memory mem;
        mem.setIIEMode(true);
        assert(mem.loadAppleIIRom(tmp.string().c_str(), /*pickLower=*/true));
        assert(mem.memRead(0xD000) == 0xB0);

        // $C028 toggles on a read and on a write.
        (void)mem.memRead(0xC028);
        assert(mem.memRead(0xD000) == 0xB1);

        mem.memWrite(0xC028, 0x00);
        assert(mem.memRead(0xD000) == 0xB0);

        // resetSoftSwitches() restores bank 0 (cold-start invariant).
        (void)mem.memRead(0xC028);                 // flip to 1
        assert(mem.memRead(0xD000) == 0xB1);
        mem.resetSoftSwitches();
        assert(mem.memRead(0xD000) == 0xB0);
    }

    // //e layout — same file loaded the other way: $C028 must NOT
    // bank-switch (no alt bank stashed).
    {
        Memory mem;
        mem.setIIEMode(true);
        assert(mem.loadAppleIIRom(tmp.string().c_str(), /*pickLower=*/false));
        const uint8_t before = mem.memRead(0xD000);
        (void)mem.memRead(0xC028);
        mem.memWrite(0xC028, 0xFF);
        (void)mem.memRead(0xC028);
        const uint8_t after  = mem.memRead(0xD000);
        assert(before == after);
    }

    fs::remove(tmp);
}

// //c hardware doesn't have physical slots — the internal motherboard
// ROM is mapped at $C100-$CFFF regardless of the INTCXROM softswitch.
// MAME `apple2e.cpp:1617-1635` (`update_slotrom_banks`) ORs `m_isiic`
// into every internal-ROM gate; the //c reset routine at $FA62 calls
// `JSR $CE4D` etc. on the very first instructions, so without this
// override the //c boots into garbage from an empty slot bus.
void testIicInternalRomAlwaysMapped()
{
    namespace fs = std::filesystem;
    std::vector<uint8_t> rom(32 * 1024, 0);
    // Sentinels in the lower bank's $C100-$CFFF: file offsets 0x100-0xFFF.
    rom[0x0E4D] = 0x4D;   // $CE4D — first //c reset JSR target
    rom[0x0C04] = 0xC4;   // $CC04 — second //c reset JSR target
    rom[0x0740] = 0x40;   // $C740 — //c+ reset JSR target
    // $C800-$CFFF on //c also lives in internal ROM (MAME c800_int_r
    // returns from rom+0x800).
    rom[0x08AB] = 0x88;
    // Reset vector — required for the loader's IIe split path.
    rom[0x3FFC] = 0x62; rom[0x3FFD] = 0xFA;
    rom[0x7FFC] = 0x88; rom[0x7FFD] = 0xC7;
    // Upper bank: distinct sentinels so we can tell ROMBANK works too.
    // NB: $CC00-$CCFF and $CE00-$CEFF in bank 1 are overlaid by the
    // //c+ MIG gate-array (MAME `apple2e.cpp:2725-2730 c800_b2_int_r`),
    // so we can't plant detectable markers there. Use $CD4D / $C8AB
    // which are plain ROM in both banks instead.
    rom[0x4D4D] = 0xAA;
    rom[0x48AB] = 0xBB;
    // Upper-half //c-probe byte: real //e ROMs almost never have $00 at
    // file offset $7bc0 (= $FBC0 in the //e Monitor), so the loader's
    // `payload[0x3bc0]==0x00` test (matching MAME `apple2e.cpp:1275-1283`)
    // skips //c-class detection on the upper half. Our synthetic zero-fill
    // would falsely match — plant a sentinel so the //e comparison below
    // sees a non-//c upper bank.
    rom[0x7BC0] = 0xFF;

    const fs::path tmp = pom2test::tempDir() /
                         "pom2_system_profile_smoke_iic_intcxrom.rom";
    {
        std::ofstream f(tmp, std::ios::binary);
        f.write(reinterpret_cast<const char*>(rom.data()),
                static_cast<std::streamsize>(rom.size()));
    }

    Memory mem;
    mem.setIIEMode(true);
    assert(mem.loadAppleIIRom(tmp.string().c_str(), /*pickLower=*/true));

    // iieMemMode is zero at the constructor; loadAppleIIRom sets
    // MF_INTCXROM on a //c.
    assert(mem.memRead(0xCE4D) == 0x4D);  // //c JSR target
    assert(mem.memRead(0xCC04) == 0xC4);  // //c JSR target
    assert(mem.memRead(0xC740) == 0x40);  // //c+ JSR target
    assert(mem.memRead(0xC8AB) == 0x88);  // $C800-$CFFF on //c too

    // INTCXROM softswitch is forced on at //c load (MAME apple2e.cpp:1273
    // does the same in machine_reset) — observed through the mapping above.
    // NOT through $C015: on a //c that is the IOU's mouse X0 interrupt flag
    // (MAME c000_iic_r), clear with no mouse; the //e's RDCXROM there would
    // be a phantom interrupt on every poll.
    assert((mem.memRead(0xC015) & 0x80) == 0);

    // resetSoftSwitches clears iieMemMode, then re-asserts INTCXROM on a //c.
    mem.resetSoftSwitches();
    assert(mem.memRead(0xCE4D) == 0x4D && "INTCXROM must survive the reset on a //c");
    assert(mem.memRead(0xCE4D) == 0x4D);

    // ROMBANK still toggles: bank-1 markers, both outside the MIG windows.
    (void)mem.memRead(0xC028);
    assert(mem.memRead(0xCD4D) == 0xAA);
    assert(mem.memRead(0xC8AB) == 0xBB);
    // MIG overlay: in bank 1 $CE4D no longer dispatches to ROM (real
    // //c+ would talk to the MIG gate-array here). With no MIG state
    // set, the read returns the floating bus instead of any ROM byte
    // — and in particular NOT the bank-0 marker $4D.
    assert(mem.memRead(0xCE4D) != 0x4D);

    // For comparison: //e layout (pickLower=false). iicHasAltBank
    // stays false; INTCXROM remains 0 at reset; reads of $CE4D fall
    // through to the slot bus (returns 0 from an unplugged slot bus).
    {
        Memory iie;
        iie.setIIEMode(true);
        assert(iie.loadAppleIIRom(tmp.string().c_str(), /*pickLower=*/false));
        assert((iie.memRead(0xC015) & 0x80) == 0);  // INTCXROM off
        assert(iie.memRead(0xCE4D) != 0x4D);        // not from internal
    }

    fs::remove(tmp);
}

// A Memory nobody cold-booted is still powered on: the 00/FF pattern in main
// RAM, the language card and the aux 64 KB, never zeros. Zero RAM freezes
// Joust (its RNG seeds from $4D-$4F and spins on 00 00 00 — sbabcoc's
// ReplicApple2Plus; reproduced in pom2_headless 2026-10-31).
void testFreshMemoryIsPoweredOn()
{
    Memory mem;
    assert(mem.peekMainRam(0x4D) == 0xFF && mem.peekMainRam(0x4E) == 0x00
           && mem.peekMainRam(0x4F) == 0xFF);
    mem.setIIEMode(true);
    mem.memWrite(0xC003, 0);                 // RAMRD: reads from aux
    assert(mem.memRead(0x0800) == 0x00 && mem.memRead(0x0801) == 0xFF);
    mem.memWrite(0xC002, 0);
}

// 20 KB Apple II+ ROM dumps (common MAME pack format) have 4 KB of leading
// filler, then the real 16 KB $C000-$FFFF firmware. The loader must skip the
// filler: loading the file flat at $B000 clobbers user RAM.
void test20kIIPlusRomLoad()
{
    namespace fs = std::filesystem;
    std::vector<uint8_t> rom(20 * 1024, 0);
    for (size_t i = 0; i < 0x1000; ++i) rom[i] = 0xEE;   // the filler
    // $F000 is at file 0x1000 + ($F000-$C000) = 0x4000, $FFFC at 0x4FFC.
    rom[0x4000] = 0x6F;                 // $F000 marker
    rom[0x4FFC] = 0x62; rom[0x4FFD] = 0xFA;  // reset = $FA62

    const fs::path tmp = pom2test::tempDir() /
                         "pom2_system_profile_smoke_iiplus_20k.rom";
    {
        std::ofstream f(tmp, std::ios::binary);
        f.write(reinterpret_cast<const char*>(rom.data()),
                static_cast<std::streamsize>(rom.size()));
    }

    Memory mem;
    assert(mem.loadAppleIIRom(tmp.string().c_str()));

    // $FFFC = $FA62 (Autostart entry).
    assert(mem.memRead(0xFFFC) == 0x62);
    assert(mem.memRead(0xFFFD) == 0xFA);
    assert(mem.memRead(0xF000) == 0x6F);
    // User RAM at $B000-$BFFF keeps the power-on 00/FF pattern, no filler.
    assert(mem.memRead(0xB000) == 0x00);
    assert(mem.memRead(0xB800) == 0x00);
    assert(mem.memRead(0xBFFE) == 0x00);
    assert(mem.memRead(0xBFFF) == 0xFF);

    fs::remove(tmp);
}

// The builtInSlots contract behind the Slot UI's built-in lock.
void testBuiltInSlots()
{
    // II / II+ / IIe-U / IIe — all 7 slots free.
    for (auto p : { pom2::SystemProfile::AppleII,
                    pom2::SystemProfile::AppleIIPlus,
                    pom2::SystemProfile::AppleIIeUnenhanced,
                    pom2::SystemProfile::AppleIIe }) {
        const auto& cfg = pom2::profileConfig(p);
        for (int s = 1; s <= 7; ++s) {
            assert(!cfg.builtInSlots[s].has_value());
        }
    }

    // //c — sl1/sl2/sl4/sl5/sl6 locked; sl3/sl7 free. Real //c shipped
    // TWO on-board serial ports (Zilog SCC), both SSC-firmware-
    // compatible: sl1 = printer port, sl2 = modem port (Apple //c
    // Technical Reference Manual app. A; MAME apple2e.cpp apple2c
    // config). sl5 = built-in SmartPort (host-served block device for
    // 3.5"/HDV boot — see project_iic_smartport_boot).
    {
        const auto& cfg = pom2::profileConfig(pom2::SystemProfile::AppleIIc);
        assert(cfg.builtInSlots[1].has_value()
               && cfg.builtInSlots[1]->cardKey == "ssc");
        assert(cfg.builtInSlots[2].has_value()
               && cfg.builtInSlots[2]->cardKey == "ssc");
        assert(!cfg.builtInSlots[3].has_value());
        assert(cfg.builtInSlots[4].has_value()
               && cfg.builtInSlots[4]->cardKey == "iicmouse");
        assert(cfg.builtInSlots[5].has_value()
               && cfg.builtInSlots[5]->cardKey == "smartport35");
        assert(cfg.builtInSlots[6].has_value()
               && cfg.builtInSlots[6]->cardKey == "diskii");
        assert(!cfg.builtInSlots[7].has_value());
    }

    // //c+ — same lock set as //c (sl6 Disk II via IWM).
    {
        const auto& cfg = pom2::profileConfig(pom2::SystemProfile::AppleIIcPlus);
        assert(cfg.builtInSlots[1].has_value()
               && cfg.builtInSlots[1]->cardKey == "ssc");
        assert(cfg.builtInSlots[2].has_value()
               && cfg.builtInSlots[2]->cardKey == "ssc");
        assert(cfg.builtInSlots[4].has_value()
               && cfg.builtInSlots[4]->cardKey == "iicmouse");
        assert(cfg.builtInSlots[5].has_value()
               && cfg.builtInSlots[5]->cardKey == "smartport35");
        assert(cfg.builtInSlots[6].has_value()
               && cfg.builtInSlots[6]->cardKey == "diskii");
        assert(!cfg.builtInSlots[7].has_value());
    }
}

// RAM init pattern: MAME `apple2.cpp:294-298` fills user RAM with
// `00 FF 00 FF…` once at machine_start; clearRam() does the same.
void testRamInitPattern()
{
    Memory mem;
    mem.clearRam();
    assert(mem.memRead(0x0000) == 0x00);
    assert(mem.memRead(0x0001) == 0xFF);
    assert(mem.memRead(0x0100) == 0x00);
    assert(mem.memRead(0x01FF) == 0xFF);
    assert(mem.memRead(0x0800) == 0x00);
    assert(mem.memRead(0x2000) == 0x00);
    assert(mem.memRead(0x2001) == 0xFF);
    assert(mem.memRead(0xBFFE) == 0x00);
    assert(mem.memRead(0xBFFF) == 0xFF);
}

// Ctrl-Reset on II/II+ (iieMode=false) must NOT touch LC bank state — MAME
// `apple2.cpp:325-331` only clears cnxx_slot + strobe. On IIe (iieMode=true)
// the MMU/IOU/LC list runs per `apple2e.cpp:1453-1508`.
void testSoftResetPreservesLcOnII()
{
    // II/II+ path: a SMOKE only — the warm path returns cleanly. Cold
    // defaults are lcWriteEnable=true, lcReadRam=false, lcBank2Active=true,
    // but Memory has no public LC getter, so their survival is not asserted
    // (a getter, a friend, or the $C080-$C08F switches would settle it).
    Memory mem;
    mem.setIIEMode(false);
    mem.resetSoftSwitches();
    mem.resetSoftSwitchesWarm();

    // IIe path (MAME reset_w): iieMemMode = 0 after a warm reset (or
    // MF_INTCXROM on a IIc).
    Memory mem2;
    mem2.setIIEMode(true);
    mem2.resetSoftSwitches();
    mem2.memWrite(0xC001, 0);   // 80STORE on
    mem2.resetSoftSwitchesWarm();
    // MF_80STORE = 0x01 per Memory.h.
    assert((mem2.iieModeFlags() & 0x01) == 0);

    // …but not the IOU's TEXT/MIXED nor the DHGR latch: MAME `reset_w`
    // (Sather Fig 7.1) clears 80STORE/80COL/ALTCHR/PAGE2/HIRES/AN0-3 only.
    // Power-on (resetSoftSwitches) still resets them all.
    (void)mem2.memRead(0xC050);   // graphics
    (void)mem2.memRead(0xC053);   // mixed
    (void)mem2.memRead(0xC055);   // page 2
    (void)mem2.memRead(0xC057);   // hi-res
    mem2.resetSoftSwitchesWarm();
    {
        const auto ds = mem2.getDisplayState();
        assert(!ds.textMode && ds.mixedMode && "Ctrl-Reset keeps TEXT/MIXED");
        assert(!ds.page2 && !ds.hiRes && "…and clears PAGE2/HIRES");
    }
    mem2.resetSoftSwitches();
    assert(mem2.getDisplayState().textMode && !mem2.getDisplayState().mixedMode);

    // The //c's 40/80 key reads at $C060 bit 7 (set = 40 columns), and no
    // reset touches it — it is a physical switch.
    mem2.setIic40ColumnSwitch(true);
    mem2.resetSoftSwitchesWarm();
    assert(mem2.iic40ColumnSwitch());
}

// F11/F12 on II/II+ must preserve display soft switches (TEXT/GRAPHICS,
// HIRES, …) so HGR/DHGR + NTSC artifacts survive a warm reset. Only
// coldBoot / profile apply re-init to TEXT (power-on default).
void testResetPreservesDisplayOnIIPlus()
{
    Memory mem;
    mem.setIIEMode(false);
    mem.resetSoftSwitches();
    assert(mem.getDisplayState().textMode && "cold init = TEXT");

    mem.memRead(0xC050);   // TEXT off → graphics
    mem.memRead(0xC057);   // HIRES on
    {
        const auto ds = mem.getDisplayState();
        assert(!ds.textMode && ds.hiRes);
    }

    mem.resetSoftSwitchesWarm();   // F11 path
    {
        const auto ds = mem.getDisplayState();
        assert(!ds.textMode && ds.hiRes && "soft reset must keep display");
    }

    mem.resetSoftSwitchesWarm();   // F12 path (hard reset uses same MMU policy)
    {
        const auto ds = mem.getDisplayState();
        assert(!ds.textMode && ds.hiRes && "hard reset must keep display on II+");
    }

    // IIe warm reset clears HIRES but not TEXT: MAME `reset_w` (apple2e.cpp
    // :1459-1471) resets 80STORE/80COL/ALTCHR/PAGE2/HIRES/AN0-3 only — the
    // ROM's RESET handler is what returns to text.
    Memory mem2;
    mem2.setIIEMode(true);
    mem2.resetSoftSwitches();
    mem2.memRead(0xC050);
    mem2.memRead(0xC057);
    mem2.resetSoftSwitchesWarm();
    assert(!mem2.getDisplayState().textMode && !mem2.getDisplayState().hiRes &&
           "IIe Ctrl-Reset keeps TEXT off, clears HIRES");
}

// F12 leaves the stack page intact: MAME `apple2.cpp:325-331` doesn't touch
// RAM on reset.
void testHardResetPreservesStack()
{
    Memory mem;
    M6502  cpu(&mem);
    mem.memWrite(0x0100, 0xAA);
    mem.memWrite(0x01FF, 0x55);
    cpu.hardReset();
    assert(mem.memRead(0x0100) == 0xAA);
    assert(mem.memRead(0x01FF) == 0x55);
}

// The real 6502 reset sequence simulates a BRK push (PC + P) WITHOUT writing
// to the stack, but decrements SP by 3: Ctrl-Reset must not snap SP to $FF
// (B-1-3).
void testSoftResetSpDecrement()
{
    Memory mem;
    M6502  cpu(&mem);
    cpu.hardReset();
    assert(cpu.getStackPointer() == 0xFF);
    cpu.softReset();
    assert(cpu.getStackPointer() == 0xFC);
    cpu.softReset();
    assert(cpu.getStackPointer() == 0xF9);
}

// slotKeyIsUserChoice — the shared persistence guard. Pins both clobber
// protections AND the chatmauve removal path: on a noPhysicalSlots //c,
// writing "" over a saved "chatmauve" IS a user choice (the adapter was
// unplugged; without the savedKey clause the stale settings key resurrects
// it on every launch), while "" over a //e-era card key stays skipped.
void testSlotKeyIsUserChoice()
{
    const auto& iie = pom2::profileConfig(pom2::SystemProfile::AppleIIe);
    const auto& iic = pom2::profileConfig(pom2::SystemProfile::AppleIIc);
    // //e: every slot is the user's.
    assert(pom2::slotKeyIsUserChoice(iie, 4, "mockingboard", ""));
    assert(pom2::slotKeyIsUserChoice(iie, 4, "", "mockingboard"));
    // //c built-in slots (sl6 Disk II): never persisted.
    assert(!pom2::slotKeyIsUserChoice(iic, 6, "diskii", ""));
    // //c rear DB-15 (virtual slot 7): chatmauve persists in BOTH directions…
    assert(pom2::slotKeyIsUserChoice(iic, 7, "chatmauve", ""));
    assert(pom2::slotKeyIsUserChoice(iic, 7, "", "chatmauve"));
    // …but the force-emptied "" never clobbers a saved //e card.
    assert(!pom2::slotKeyIsUserChoice(iic, 7, "", "mockingboard"));
    assert(!pom2::slotKeyIsUserChoice(iic, 7, "", ""));
    assert(!pom2::slotKeyIsUserChoice(iic, 2, "", "mockingboard"));
    // slotKeyShouldPersist: a slot the resolve emptied keeps its key (else
    // Apply on a //e erases a ][+ Videoterm); a real removal of something
    // else still writes "".
    assert(!pom2::slotKeyShouldPersist(iie, 3, "", "videoterm", "videoterm"));
    assert(pom2::slotKeyShouldPersist(iie, 3, "", "videoterm", ""));
    assert(pom2::slotKeyShouldPersist(iie, 4, "mockingboard", "", ""));
    assert(!pom2::slotKeyShouldPersist(iic, 7, "", "mockingboard", ""));
    // The //c internal expansion connector (virtual slot 3) has its OWN key,
    // so it persists both ways and never touches the //e's slot_3_card: a
    // shared key would put a //e Mockingboard inside every //c.
    assert(pom2::slotCardSettingKey(iic, 3) == "iic_expansion_card");
    assert(pom2::slotCardSettingKey(iie, 3) == "slot_3_card");
    // The rear DB-15 adapter has its own key too: on a shared slot_7_card a
    // //c adapter (or its removal) would overwrite the //e's slot 7.
    assert(pom2::slotCardSettingKey(iic, 7) == "iic_rgb_adapter");
    assert(pom2::slotCardSettingKey(iie, 7) == "slot_7_card");
    const auto& iicp = pom2::profileConfig(pom2::SystemProfile::AppleIIcPlus);
    assert(pom2::slotCardSettingKey(iicp, 3) == "iic_expansion_card");
    assert(pom2::slotKeyIsUserChoice(iic, 3, "mockingboard", ""));
    assert(pom2::slotKeyIsUserChoice(iic, 3, "", "mockingboard"));
    // The 4c is a PSG board: no Sound II (SSI263) variant on that header.
    assert(!pom2::slotKeyIsUserChoice(iic, 3, "mockingboard_c", ""));
    assert(!pom2::slotKeyIsUserChoice(iic, 3, "chatmauve", ""));
}

// IOUDIS: MAME `apple2e.cpp:1224` initialises to true; on
// IIc/IIc+ $C07E (SET) / $C07F (CLR) flip it; read of $C07E returns
// bit 7 = ioudis. IIe ignores the writes but the read still works.
void testIoudisStateMachine()
{
    namespace fs = std::filesystem;
    // Build a //c-class 16K ROM so isIIcClass=true (probe at offset
    // 0x3bc0 = 0x00, implicit via zero-init). Reset vector $FFFC.
    std::vector<uint8_t> rom(16 * 1024, 0);
    rom[0x3FFC] = 0x62; rom[0x3FFD] = 0xFA;
    const fs::path tmp = pom2test::tempDir() /
                         "pom2_system_profile_smoke_ioudis.rom";
    {
        std::ofstream f(tmp, std::ios::binary);
        f.write(reinterpret_cast<const char*>(rom.data()),
                static_cast<std::streamsize>(rom.size()));
    }

    Memory mem;
    mem.setIIEMode(true);
    assert(mem.loadAppleIIRom(tmp.string().c_str(), /*pickLower=*/false));

    // Cold-reset state: ioudis=true → $C07E read returns 0x80.
    assert((mem.memRead(0xC07E) & 0x80) != 0);

    // CLR via $C07F: ioudis=false → $C07E read returns 0x00.
    (void)mem.memWrite(0xC07F, 0);
    assert((mem.memRead(0xC07E) & 0x80) == 0);

    // SET via $C07E write: ioudis=true again.
    (void)mem.memWrite(0xC07E, 0);
    assert((mem.memRead(0xC07E) & 0x80) != 0);

    // //c mouse firmware mirrors: $C079 = CLR.
    (void)mem.memWrite(0xC079, 0);
    assert((mem.memRead(0xC07E) & 0x80) == 0);

    // $C078 = SET (mouse mirror).
    (void)mem.memWrite(0xC078, 0);
    assert((mem.memRead(0xC07E) & 0x80) != 0);

    fs::remove(tmp);
}

}  // namespace

// A snapshot's machine identity has to be UNIQUE per profile (a collision
// would let a //c snapshot load on a //e, which is the whole point of the
// field) and never 0 (0 is reserved on the wire for "written before the
// field existed", which must keep loading). Derived from the canonical
// persistence key rather than the enum value, because the enum is appended
// to and its order is deliberately not the display order.
void testSnapshotMachineId()
{
    const auto& all = pom2::allProfiles();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const std::uint32_t id = pom2::snapshotMachineId(all[i]);
        assert(id != 0);
        // Stable: same profile, same id.
        assert(id == pom2::snapshotMachineId(all[i]));
        // Reversible, so a refusal can NAME the machine the file came from.
        assert(pom2::profileNameForMachineId(id) ==
               pom2::profileConfig(all[i]).displayName);
        for (std::size_t j = i + 1; j < all.size(); ++j)
            assert(id != pom2::snapshotMachineId(all[j]));
    }
    // An id this build knows nothing about (a snapshot from a newer POM2)
    // reverses to nothing, and the caller reports "another machine" rather
    // than guessing.
    assert(pom2::profileNameForMachineId(0).empty());
    assert(pom2::profileNameForMachineId(0xDEADBEEFu).empty());
}

// Internal Disks & Media lists its slots in this order: every slot exactly
// once, and the slot the firmware boots from first at the top.
void testBootScanOrder()
{
    using pom2::SystemProfile;
    for (const auto p : pom2::allProfiles()) {
        const auto order = pom2::bootScanOrder(p);
        std::array<int, 8> seen{};
        for (int s : order) { assert(s >= 1 && s <= 7); ++seen[s]; }
        for (int s = 1; s <= 7; ++s) assert(seen[s] == 1);
    }
    assert(pom2::bootScanOrder(SystemProfile::AppleIIe)[0] == 7);
    assert(pom2::bootScanOrder(SystemProfile::AppleIIPlus)[1] == 6);
    assert(pom2::bootScanOrder(SystemProfile::AppleIIc)[0] == 6);
    assert(pom2::bootScanOrder(SystemProfile::AppleIIcPAL)[1] == 5);
    assert(pom2::bootScanOrder(SystemProfile::AppleIIcPlus)[0] == 5);
}

// The machine a launch with no saved profile comes up as. One function,
// because the startup probe and "Reload ROM" after the first-launch download
// must agree.
static void testDefaultProfileForRoms()
{
    using pom2::SystemProfile;
    const auto with = [](std::initializer_list<SystemProfile> loadable, bool allowIIe = true) {
        const std::vector<SystemProfile> have(loadable);
        return pom2::defaultProfileForRoms([&](SystemProfile p) {
            for (SystemProfile h : have) if (h == p) return true;
            return false;
        }, allowIIe);
    };
    assert(with({SystemProfile::AppleIIePAL, SystemProfile::AppleIIPlus,
                 SystemProfile::AppleIIcPAL}) == SystemProfile::AppleIIePAL);
    // No //e firmware that LOADS (absent, 0 bytes, truncated): the ][+.
    assert(with({SystemProfile::AppleIIPlus, SystemProfile::AppleIIcPAL})
           == SystemProfile::AppleIIPlus);
    assert(with({SystemProfile::AppleIIcPAL}) == SystemProfile::AppleIIcPAL);
    assert(!with({}));
    // The one dump is another machine's: that machine, not an empty screen.
    for (const SystemProfile only : {SystemProfile::AppleII, SystemProfile::AppleIIeUnenhanced,
                                     SystemProfile::AppleIIcPlus})
        assert(with({only}) == only && !with({only}, false));
    // --ii-plus: the ][+ or nothing, never a //e-class machine.
    assert(with({SystemProfile::AppleIIePAL, SystemProfile::AppleIIPlus}, false)
           == SystemProfile::AppleIIPlus);
    assert(!with({SystemProfile::AppleIIePAL, SystemProfile::AppleIIcPAL}, false));
}

int main()
{
    testDefaultProfileForRoms();
    std::printf("  ok: default profile order (//e PAL -> ][+ -> //c PAL), by what loads\n");

    testFreshMemoryIsPoweredOn();
    std::printf("  ok: a fresh Memory holds the power-on pattern (main + aux)\n");

    testBootScanOrder();
    std::printf("  ok: boot scan order (7 -> 1, //c 6 first, //c+ 5 first)\n");

    testAllProfilesEnumerated();
    std::printf("  ok: all 8 profiles enumerated (+ //e PAL, //c PAL)\n");

    testProfileDefaults();
    std::printf("  ok: profile CPU/iieMode defaults match expectations\n");

    testKeyRoundTrip();
    std::printf("  ok: profileKey ⇄ profileFromKey round-trip\n");

    testKeyAliases();
    std::printf("  ok: tolerant key aliases (apple2 / //e / iic+ / etc.)\n");

    testProfileSwitchCycle();
    std::printf("  ok: 6-step profile cycle (II+ → IIe → IIc → IIc+ → II → II+)\n");

    test32kBankPicking();
    std::printf("  ok: 32 KB ROM bank-picking (//e upper / //c lower)\n");

    testIicRomBankSwitch();
    std::printf("  ok: //c $C028 ROMBANK toggles firmware bank\n");

    testIicInternalRomAlwaysMapped();
    std::printf("  ok: //c internal ROM mapped at $C100-$CFFF regardless of INTCXROM\n");

    test20kIIPlusRomLoad();
    std::printf("  ok: 20 KB II+ ROM dump loads at $C000 (skips leading filler)\n");

    testBuiltInSlots();
    std::printf("  ok: builtInSlots per profile (//c + //c+ on-board lock)\n");

    testRamInitPattern();
    std::printf("  ok: clearRam fills with 00/FF alternating (MAME parity)\n");

    testSoftResetPreservesLcOnII();
    testResetPreservesDisplayOnIIPlus();
    std::printf("  ok: softReset preserves LC bank state on II/II+ (B-3-1)\n");

    testHardResetPreservesStack();
    std::printf("  ok: hardReset doesn't wipe stack page (F-1-1)\n");

    testSoftResetSpDecrement();
    std::printf("  ok: softReset decrements SP by 3 (B-1-3)\n");

    testIoudisStateMachine();
    std::printf("  ok: IOUDIS init=true, SET/CLR on //c, $C07E read (Theme 12)\n");

    testSlotKeyIsUserChoice();
    std::printf("  ok: slotKeyIsUserChoice (chatmauve removal persists)\n");

    testSnapshotMachineId();
    std::printf("  ok: snapshotMachineId is unique, non-zero and reversible\n");

    std::printf("OK system_profile_smoke\n");
    return 0;
}
