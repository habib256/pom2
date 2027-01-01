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

// iicplus_rom_blockwrite: the //c Plus ROM's own 5.25" block driver
// ([C] apple2cp.rom, entry $C64E) writes a block and reads it back. It runs
// code from $CC00 in ROM bank 1 and paces every nibble by the IWM's write
// handshake, so it holds both: the MIG window that hides no ROM byte on a read
// and DiskIICard::iwmAsyncWriteStep. With Apple's P6, POM2's sequencer, and
// the nibble gate.

#include "Disk35Image.h"
#include "DiskIICard.h"
#include "DiskIIRoms.h"
#include "IWMDevice.h"
#include "M6502.h"
#include "Memory.h"
#include "SmartPortHub.h"
#include "Sony35Drive.h"
#include "TestTempPath.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {

int run(bool p6)
{
    const auto disk = pom2test::tempDir() / "pom2_iicplus_blockwrite.po";
    {
        const std::vector<char> blank(143360, 0);
        std::ofstream(disk, std::ios::binary).write(blank.data(), std::streamsize(blank.size()));
    }
    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    pom2::IWMDevice iwm;
    pom2::SmartPortHub hub;
    pom2::Disk35Image a, b;
    pom2::Sony35Drive internal, external;
    internal.setImage(&a);
    external.setImage(&b);
    hub.attach(&iwm);
    hub.setSony35(&internal, &external);
    mem.setIWM(&iwm);
    mem.setSmartPortHub(&hub);
    mem.setIWMAuthoritative(true);
    mem.clearRam();
    mem.resetSoftSwitches();
    mem.setIIEMode(true);
    if (!mem.loadAppleIIRom("roms/apple2cp.rom", true)) return 77;
    auto card = std::make_unique<DiskIICard>(6);
    card->loadBootRom(pom2test::diskIIRomPath("disk2.rom"));
    if (p6) card->loadLssRom(pom2test::diskIIRomPath("diskii_p6.rom"));
    if (!card->insertDisk(disk.string())) return 1;
    card->setWriteBackEnabled(true);
    card->setIWM(&iwm);
    mem.slotBus().plug(6, std::move(card));
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    cpu.hardReset();
    for (long i = 0; i < 20'000'000; ++i) cpu.step();

    // $42-$47 = command, unit, buffer, block; JSR $C64E; the result to $0300.
    const auto call = [&](int cmd, int page, int block) {
        const int code[] = { 0x78, 0xA9, cmd, 0x85, 0x42, 0xA9, 0x60, 0x85, 0x43,
                             0xA9, 0, 0x85, 0x44, 0xA9, page, 0x85, 0x45,
                             0xA9, block & 255, 0x85, 0x46, 0xA9, block >> 8, 0x85, 0x47,
                             0x20, 0x4E, 0xC6, 0x8D, 0x00, 0x03, 0x4C };
        int at = 0x2000;
        for (int byte : code) mem.memWrite(uint16_t(at++), uint8_t(byte));
        const int stop = at - 1;
        mem.memWrite(uint16_t(at++), uint8_t(stop & 255));
        mem.memWrite(uint16_t(at), uint8_t(stop >> 8));
        mem.memRead(0xC082);
        mem.memWrite(0x300, 0xEE);
        cpu.setProgramCounter(0x2000);
        for (long i = 0; i < 10'000'000; ++i) {
            if (cpu.getProgramCounter() == stop) return int(mem.memRead(0x300));
            cpu.step();
        }
        return -1;
    };
    const auto value = [](int i) { return uint8_t(i * 7 + (i >> 8) + 3); };
    if (const int r = call(1, 0x30, 200)) { std::printf("FAIL: first read: %d\n", r); return 1; }
    for (int i = 0; i < 512; ++i) mem.memWrite(uint16_t(0x3000 + i), value(i));
    if (const int r = call(2, 0x30, 200)) { std::printf("FAIL: write: %d\n", r); return 1; }
    if (const int r = call(1, 0x34, 200)) { std::printf("FAIL: read back: %d\n", r); return 1; }
    for (int i = 0; i < 512; ++i)
        if (mem.memRead(uint16_t(0x3400 + i)) != value(i)) {
            std::printf("FAIL: byte %d differs\n", i);
            return 1;
        }
    return 0;
}

// The handshake with nothing to take a byte (drive 2 empty): "ready", and not in a
// write. A plain //c waits at $C9B2 for bit 6 to fall: held high, it never boots.
int card(int select)
{
    const auto disk = pom2test::tempDir() / "pom2_iwm_handshake.po";
    {
        const std::vector<char> blank(143360, 0);
        std::ofstream(disk, std::ios::binary).write(blank.data(), std::streamsize(blank.size()));
    }
    pom2::IWMDevice iwm;
    DiskIICard c(6);
    if (!c.insertDisk(disk.string())) return 1;
    c.setWriteBackEnabled(false);
    c.setIWM(&iwm);
    const auto rd = [&](int a) { const int v = c.deviceSelectRead(uint8_t(a)); c.advanceCycles(4); return v; };
    const auto wr = [&](int a, int v) { c.deviceSelectWrite(uint8_t(a), uint8_t(v)); c.advanceCycles(4); };
    rd(8); rd(0xD); wr(0xF, 0x02); rd(0xE); rd(0xC); rd(select); rd(9);
    c.advanceCycles(3000);
    rd(0xD); rd(0xE); wr(0xF, 0xFF);
    for (int i = 0; i < 20; ++i) {
        int wait = 0;
        while (!(rd(0xC) & 0x80)) if (++wait > 1000) return 2;
        wr(0xD, 0xD5);
    }
    for (int i = 0; i < 1000; ++i) if (!(rd(0xC) & 0x40)) return 0;
    return 3;
}

// One byte written, then nothing: the write current stops at the underrun, so a
// WOZ is not erased further, however late Q7 falls.
size_t transitionsAfterUnderrun(int wait)
{
    const auto disk = pom2test::tempDir() / "pom2_iwm_underrun.woz";
    {
        std::vector<char> w{'W', 'O', 'Z', '1', char(0xFF), 0x0A, 0x0D, 0x0A, 0, 0, 0, 0};
        const auto chunk = [&](const char* id, const std::vector<char>& p) {
            w.insert(w.end(), id, id + 4);
            for (int i = 0; i < 4; ++i) w.push_back(char(p.size() >> (8 * i)));
            w.insert(w.end(), p.begin(), p.end());
        };
        std::vector<char> info(60, 0), tmap(160, char(0xFF)), trks(6656, 0);
        info[0] = 1; info[1] = 1;
        std::fill(info.begin() + 5, info.begin() + 37, ' ');
        tmap[0] = tmap[1] = 0;
        for (int i = 0; i < 6646; ++i) trks[size_t(i)] = char((i & 1) ? 0xAA : 0xD5);
        const int at[] = { 6646 & 255, 6646 >> 8, (6646 * 8) & 255, (6646 * 8) >> 8, 255, 255 };
        for (int i = 0; i < 6; ++i) trks[size_t(6646 + i)] = char(at[i]);
        chunk("INFO", info); chunk("TMAP", tmap); chunk("TRKS", trks);
        std::ofstream(disk, std::ios::binary).write(w.data(), std::streamsize(w.size()));
    }
    pom2::IWMDevice iwm;
    DiskIICard c(6);
    if (!c.insertDisk(disk.string())) return 0;
    c.setWriteBackEnabled(true);
    c.setIWM(&iwm);
    const auto rd = [&](int a) { const int v = c.deviceSelectRead(uint8_t(a)); c.advanceCycles(4); return v; };
    const auto wr = [&](int a, int v) { c.deviceSelectWrite(uint8_t(a), uint8_t(v)); c.advanceCycles(4); };
    rd(8); rd(0xD); wr(0xF, 0x02); rd(0xE); rd(0xC); rd(9);
    c.advanceCycles(3000);
    rd(0xD); rd(0xE); wr(0xF, 0xFF);
    if (!(rd(0xC) & 0x40)) return 0;
    c.advanceCycles(60 + wait);
    if (rd(0xC) & 0x40) return 0;
    // The motor off and on again does not clear an underrun: only Q7 low does.
    rd(8);
    for (int i = 0; i < 1500; ++i) c.advanceCycles(1000);
    rd(9);
    if (rd(0xC) & 0x40) return 0;
    rd(0xE);
    const size_t n = c.driveImage(0).fluxEvents(0).size();
    c.setWriteBackEnabled(false);
    return n;
}

} // namespace

int main()
{
    const size_t soon = transitionsAfterUnderrun(0), late = transitionsAfterUnderrun(12800);
    if (soon < 1000 || soon != late) {
        std::printf("FAIL: transitions left %zu, and %zu with Q7 late\n", soon, late);
        return 1;
    }
    for (const int select : { 0xA, 0xB })
        if (const int r = card(select)) { std::printf("FAIL: handshake, drive %d: %d\n", select - 9, r); return 1; }
    for (const bool p6 : { true, false }) {
        const int r = run(p6);
        if (r == 77) { std::printf("SKIP: no roms/apple2cp.rom\n"); return 77; }
        if (r) { std::printf("  (%s)\n", p6 ? "Apple's P6" : "no P6"); return r; }
    }
    std::printf("iicplus_rom_blockwrite OK\n");
    return 0;
}
