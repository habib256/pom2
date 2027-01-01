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

// Disk II end-to-end boot: Memory + M6502 + SlotBus + DiskIICard run from
// $C600 until the boot PROM has spun the motor, recalibrated, decoded T0S0
// into $0800 and jumped to $0801; $0800-$08FF is then compared with the
// first 256 bytes of the image.
//
// Skips when apple2.rom, disk2.rom or dos33_master.dsk is absent: a debug
// aid to re-run after touching DiskIICard or DiskImage, not a CI gate.

#include "DiskIICard.h"
#include "DiskImage.h"
#include "M6502.h"
#include "Memory.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {

bool fileExists(const std::string& p)
{
    std::error_code ec;
    return std::filesystem::is_regular_file(p, ec);
}

std::string findFirst(std::initializer_list<const char*> candidates)
{
    for (const char* c : candidates) if (fileExists(c)) return c;
    return {};
}

bool readFile(const std::string& path, std::vector<uint8_t>& out)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    out.resize(static_cast<size_t>(f.tellg()));
    f.seekg(0, std::ios::beg);
    f.read(reinterpret_cast<char*>(out.data()),
           static_cast<std::streamsize>(out.size()));
    return static_cast<bool>(f);
}

}  // namespace

// Boot a single disk image and compare $0800-$08FF against the file's
// first 256 bytes (logical sector 0, which always lands on physical
// sector 0 regardless of skew). Returns 0 on success.
int bootAndVerify(const std::string& romPath, const std::string& promPath,
                  const std::string& imgPath, const char* label)
{
    Memory mem;
    if (!mem.loadAppleIIRom(romPath.c_str())) {
        std::fprintf(stderr, "%s: loadAppleIIRom failed\n", label);
        return 1;
    }
    auto card = std::make_unique<DiskIICard>();
    if (!card->loadBootRom(promPath)) {
        std::fprintf(stderr, "%s: loadBootRom failed\n", label);
        return 1;
    }
    if (!card->insertDisk(imgPath)) {
        std::fprintf(stderr, "%s: insertDisk failed: %s\n", label,
                     card->getLastError().c_str());
        return 1;
    }
    DiskIICard* cardRaw = card.get();
    mem.slotBus().plug(6, std::move(card));

    M6502 cpu(&mem);
    cpu.hardReset();
    mem.slotBus().reset();
    cpu.setProgramCounter(0xC600);
    const uint8_t* ram = mem.data();

    // Latch the page at the ONE instruction where the boot PROM hands over —
    // the `JMP $0801` that ends it, after $C600-$C6FF has deposited T0S0 at
    // $0800. That is the only instant at which page $08 is exactly what the
    // PROM read: both loaders clear or rewrite it early (DOS 3.3's HELLO
    // zeroes $0800-$0802).
    //
    // Step by instruction: a 1024-cycle slice steps straight over the
    // handover, and the PROM's boot is only ~200 k cycles. "PC leaves $C6xx"
    // is NOT the test: the PROM's slot-detect does `JSR $FF58` into the
    // monitor's RTS after 5 387 cycles, before it has read anything. Nor is
    // `ram[$0800] != 0`: the loaders clear the page and refill it later
    // (non-zero again at ~2.16 M cycles, PC=$3E7D), so a late sample can pass
    // by luck.
    constexpr int kMaxCycles = 5'000'000;
    int  totalCycles = 0;
    bool enteredProm = false;
    bool handedOver  = false;
    while (totalCycles < kMaxCycles) {
        totalCycles += cpu.run(1);           // exactly one instruction
        const uint16_t pc = cpu.getProgramCounter();
        if (pc >= 0xC600 && pc <= 0xC6FF) { enteredProm = true; continue; }
        if (enteredProm && pc >= 0x0800 && pc <= 0x08FF) {
            handedOver = true;
            break;
        }
    }

    std::array<uint8_t, 256> loaded;
    std::memcpy(loaded.data(), ram + 0x0800, 256);

    if (!handedOver) {
        std::fprintf(stderr,
            "%s: the boot PROM never jumped into page $08 in %d cycles"
            " (PC=$%04X)\n", label, totalCycles, cpu.getProgramCounter());
        return 4;
    }

    std::vector<uint8_t> diskBytes;
    if (!readFile(imgPath, diskBytes) || diskBytes.size() < 256) {
        std::fprintf(stderr, "%s: cannot re-read for compare\n", label);
        return 2;
    }

    std::printf("disk_boot_smoke[%s]: ran %d cycles, PC=$%04X, half-track %d\n",
                label, totalCycles, cpu.getProgramCounter(),
                cardRaw->getHalfTrack());

    // Compare the WHOLE page. $0800 (the block-count register the ProDOS
    // loader rewrites) and $08FE/$08FF (DOS 3.3 boot1's page-shift state)
    // need no exclusion: the snapshot precedes boot0's first instruction.
    int diffs = 0;
    int firstDiff = -1;
    for (int i = 0; i < 256; ++i) {
        if (loaded[i] != diskBytes[i]) {
            if (firstDiff < 0) firstDiff = i;
            ++diffs;
        }
    }
    if (diffs == 0) return 0;
    std::fprintf(stderr,
        "%s FAIL: %d byte mismatches; first diff at $%02X"
        " (got $%02X want $%02X)\n",
        label, diffs, firstDiff, loaded[firstDiff], diskBytes[firstDiff]);
    return 3;
}

int main()
{
    // Relative to the build dir, where ctest cd's into.
    const std::string romPath  = findFirst({
        "../roms/apple2.rom", "roms/apple2.rom", "../../roms/apple2.rom" });
    const std::string promPath = findFirst({
        "../roms/disk2.rom", "roms/disk2.rom", "../../roms/disk2.rom" });
    // The bare roots are for older trees.
    const std::string dskPath  = findFirst({
        "../disks_5.4/dsk/dos33_master.dsk", "disks_5.4/dsk/dos33_master.dsk",
        "../../disks_5.4/dsk/dos33_master.dsk",
        "../disks_5.4/dos33_master.dsk", "disks_5.4/dos33_master.dsk",
        "../../disks_5.4/dos33_master.dsk" });

    if (romPath.empty() || promPath.empty() || dskPath.empty()) {
        std::printf("disk_boot_smoke SKIP: missing one of"
                    " roms/apple2.rom, roms/disk2.rom, disks_5.4/dos33_master.dsk\n");
        return 77;   // ctest SKIP_RETURN_CODE
    }

    if (const int r = bootAndVerify(romPath, promPath, dskPath, "DOS 3.3");
        r != 0) return r;

    // ProDOS image, when present: the .po path under a PROM-driven boot. The
    // skew itself is pinned by disk_image_smoke.
    const std::string poPath = findFirst({
        "../disks_5.4/dsk/ProDOS_2_4_3.po", "disks_5.4/dsk/ProDOS_2_4_3.po",
        "../../disks_5.4/dsk/ProDOS_2_4_3.po",
        "../disks_5.4/ProDOS_2_4_3.po", "disks_5.4/ProDOS_2_4_3.po",
        "../../disks_5.4/ProDOS_2_4_3.po" });
    if (!poPath.empty()) {
        if (const int r = bootAndVerify(romPath, promPath, poPath, "ProDOS .po");
            r != 0) return r;
    }

    std::printf("disk_boot_smoke OK\n");
    return 0;
}
