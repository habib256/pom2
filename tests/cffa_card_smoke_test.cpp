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

// CFFA 2.0 card smoke test — pins the MAME-faithful port end-to-end through
// the memory map, driving the REAL firmware ROM's view of the card:
//   - 4 KB firmware ROM loads; per-slot $CnXX image visible at $C700 (slot 7)
//   - ProDOS/SmartPort boot signature $Cn01/03/05/07 = $20/$00/$03/$3C
//     (CFFA is F8-autobootable: $Cn07=$3C, like the synthetic HDV card since 2026-10-16)
//   - $C0nX → ATA decode (8↔16-bit data latch, taskfile regs): READ a sector
//     and WRITE a sector round-trip through AtaBlockDevice via Memory I/O.
//
// ROM-gated: SKIPs cleanly (exit 0) when roms/cffa20ee02.bin is absent.
// Full ProDOS-boot parity is covered by the MAME oracle
// (`mame apple2ee -sl7 cffa2 -hard1 <img>`), not this lean pin.

#include "TestTempPath.h"
#include "CffaCard.h"
#include "Memory.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <filesystem>
#include <string>
#include <vector>

namespace {

std::string findRom() {
    for (const char* p : { "roms/cffa20ee02.bin",
                           "../roms/cffa20ee02.bin",
                           "../../roms/cffa20ee02.bin" }) {
        std::ifstream f(p, std::ios::binary);
        if (f.good()) return p;
    }
    return {};
}

uint8_t pat(uint32_t blk, size_t i) {
    return static_cast<uint8_t>((blk * 11u + i * 5u + 0x07u) & 0xFF);
}

} // namespace

int main() {
    const std::string romPath = findRom();
    if (romPath.empty()) {
        std::printf("cffa_card_smoke: SKIP (roms/cffa20ee02.bin not found)\n");
        return 77;   // ctest SKIP_RETURN_CODE
    }

    constexpr int kSlot = 7;
    constexpr size_t kBlk = pom2::Block512Backing::kBlockBytes;
    Memory mem;

    auto card = std::make_unique<pom2::CffaCard>(kSlot);
    assert(card->loadRom(romPath));

    assert(card->expansionRomRead(0) == 4);
    assert(card->expansionRomRead(1) == 0);

    // Re-load an EEPROM configured by its owner through the same file path.
    std::ifstream original(romPath, std::ios::binary);
    std::vector<char> configured(4096);
    original.read(configured.data(), configured.size());
    assert(original);
    configured[0x800] = 8;
    configured[0x801] = 2;
    const auto custom = std::filesystem::path("cffa_smoke_custom.bin");
    {
        std::ofstream out(custom, std::ios::binary);
        out.write(configured.data(), configured.size());
        assert(out);
    }
    assert(card->loadRom(custom.string()));
    std::filesystem::remove(custom);
    assert(card->expansionRomRead(0) == 8 && card->expansionRomRead(1) == 2);

    // 16-block synthetic image with a known per-block pattern.
    const uint32_t blocks = 16;
    std::vector<uint8_t> img(blocks * kBlk);
    for (uint32_t b = 0; b < blocks; ++b)
        for (size_t i = 0; i < kBlk; ++i)
            img[b * kBlk + i] = pat(b, i);
    assert(card->loadImageFromBytes(img, "cffa-smoke", ""));
    assert(card->getBlockCount() == blocks);

    pom2::CffaCard* cffa = card.get();
    mem.slotBus().plug(kSlot, std::move(card));

    // ── Slot ROM: firmware page visible + boot signature ──────────────────
    assert(mem.memRead(0xC700) == 0xA9);   // LDA #imm — first firmware byte
    assert(mem.memRead(0xC701) == 0x20);   // $Cn01
    assert(mem.memRead(0xC703) == 0x00);   // $Cn03
    assert(mem.memRead(0xC705) == 0x03);   // $Cn05
    assert(mem.memRead(0xC707) == 0x3C);   // $Cn07 — F8-bootable (Disk II/SmartPort)

    // Device-select window for slot 7 = $C0F0..$C0FF.
    constexpr uint16_t kBase = 0xC0F0;
    auto regW = [&](uint8_t off, uint8_t v) { mem.memWrite(kBase + off, v); };
    auto regR = [&](uint8_t off) { return mem.memRead(kBase + off); };

    // Run 6, JP2 fitted. Test every expansion byte with the override
    // enabled. Direct calls avoid deselecting the slot at $CFEF/$CFFF.
    regR(3);
    for (uint16_t off = 0; off < 0x800; ++off) {
        const uint8_t old = cffa->expansionRomRead(off);
        const uint8_t changed = old ^ 0xFF;
        cffa->expansionRomWrite(off, changed);
        assert(cffa->expansionRomRead(off) == (off < 0x20 ? changed : old));
        cffa->expansionRomWrite(off, old);
    }
    regW(4, 0);
    mem.memWrite(0xC800, 0xAA);
    assert(mem.memRead(0xC800) == 8);
    regW(3, 0);
    const auto code = mem.memRead(0xC820);
    mem.memWrite(0xC820, code ^ 0xFF);
    assert(mem.memRead(0xC820) == code);
    const auto end = mem.memRead(0xC81F);
    mem.memWrite(0xC81F, end ^ 0xFF);
    assert(mem.memRead(0xC81F) == (end ^ 0xFF));
    regR(4);
    mem.memWrite(0xC81F, end);
    assert(mem.memRead(0xC81F) == (end ^ 0xFF));
    regW(3, 0);
    mem.memWrite(0xC81F, end);
    regW(4, 0);

    auto setLba = [&](uint32_t lba, uint8_t count) {
        regW(0xA, count);                 // sector count (cs0 reg 2)
        regW(0xB, lba & 0xFF);            // LBA  0..7   (reg 3)
        regW(0xC, (lba >> 8) & 0xFF);     // LBA  8..15  (reg 4)
        regW(0xD, (lba >> 16) & 0xFF);    // LBA 16..23  (reg 5)
        regW(0xE, 0xE0 | ((lba >> 24) & 0x0F)); // LBA mode, drive 0 (reg 6)
    };

    // CS_MASK gates ATA reads, including data consumption. The local
    // high latch stays readable. Writes reach the drive even when masked.
    mem.slotBus().setFloatingBusSource([] { return uint8_t{0x65}; });
    regR(1);
    setLba(3, 1);
    regW(15, 0x20);
    for (uint8_t off = 8; off <= 15; ++off) assert(regR(off) == 0x65);
    std::vector<uint8_t> saved;
    cffa->appendSnapshotState(saved);
    regW(2, 0);
    assert(regR(8) == pat(3, 0));
    cffa->loadSnapshotState(saved.data(), saved.size());
    assert(regR(8) == 0x65);
    regR(2);
    assert(regR(8) == pat(3, 0));
    regW(1, 0);
    assert(regR(0) == pat(3, 1));
    cffa->onReset();
    assert(regR(10) == 0x65);
    cffa->onPowerCycle();
    assert(regR(10) == 1);

    // ── READ block 3 via the ATA taskfile, compare to the pattern ─────────
    setLba(3, 1);
    regW(0xF, pom2::AtaBlockDevice::kCmdRead); // command (reg 7)
    assert(regR(0xF) & pom2::AtaBlockDevice::kStDRQ); // status: data request
    for (size_t i = 0; i < kBlk; i += 2) {
        const uint8_t lo = regR(0x8);  // data low byte ($C0n8: cs0_r(0))
        const uint8_t hi = regR(0x0);  // data high byte ($C0n0: latched)
        assert(lo == pat(3, i));
        assert(hi == pat(3, i + 1));
    }
    assert((regR(0xF) & pom2::AtaBlockDevice::kStDRQ) == 0); // transfer drained

    // $C0n6 = CS1: alternate status / device control. [B] CFFA Manual 2.11,
    // Table 9 and Listing 1 (the read mask covers CS1 too). The firmware's
    // own $06, $02 soft reset ends a transfer left half-way.
    setLba(3, 1);
    regW(15, 0x20);
    assert(regR(6) == regR(15) && (regR(6) & pom2::AtaBlockDevice::kStDRQ));
    regR(1);
    assert(regR(6) == 0x65);
    regR(2);
    assert(regR(7) == 0x65 && regR(5) == 0x65);
    regW(6, 0x06);
    assert(regR(6) == pom2::AtaBlockDevice::kStBSY && regR(15) == regR(6));
    regW(6, 0x02);
    assert(regR(15) == 0x50 && regR(10) == 1);

    // [B] p. 37: the EEPROM never answers at $CFEF and $CFFF.
    for (const uint16_t at : { uint16_t{0xCFEF}, uint16_t{0xCFFF} }) {
        (void)mem.memRead(0xC700);
        assert(mem.memRead(0xCFEE) != 0x65);
        assert(mem.memRead(at) == 0x65);
        assert(mem.memRead(0xC800) == 0x65);
    }

    // CF byte mode advances on every $C0F8 access, bypassing the
    // high latch. Return to words before the normal write below.
    regW(9, 0x01); regW(15, 0xEF);
    setLba(3, 1);
    regW(15, 0x20);
    for (size_t i = 0; i < kBlk; ++i) {
        assert(regR(15) & pom2::AtaBlockDevice::kStDRQ);
        assert(regR(8) == pat(3, i));
    }
    assert(!(regR(15) & pom2::AtaBlockDevice::kStDRQ));
    regW(9, 0x81); regW(15, 0xEF);

    // ── WRITE block 5 via the ATA taskfile, then read it back ─────────────
    std::vector<uint8_t> src(kBlk);
    for (size_t i = 0; i < kBlk; ++i) src[i] = static_cast<uint8_t>(0xA5 ^ (i * 3));
    setLba(5, 1);
    regW(0xF, pom2::AtaBlockDevice::kCmdWrite);
    assert(regR(0xF) & pom2::AtaBlockDevice::kStDRQ);
    regR(1); // firmware masks reads around the whole write loop
    for (size_t i = 0; i < kBlk; i += 2) {
        regW(0x0, src[i + 1]);  // high byte latch ($C0n0)
        regW(0x8, src[i]);      // low byte + 16-bit commit ($C0n8)
    }
    regR(2);
    assert((regR(0xF) & pom2::AtaBlockDevice::kStDRQ) == 0);

    // Read it back through a fresh ATA read via the memory map.
    assert(cffa->hasUnsavedChanges()); // block 5 marked dirty in the backing
    uint8_t back[kBlk];
    setLba(5, 1);
    regW(0xF, pom2::AtaBlockDevice::kCmdRead);
    for (size_t i = 0; i < kBlk; i += 2) {
        back[i]     = regR(0x8);
        back[i + 1] = regR(0x0);
    }
    for (size_t i = 0; i < kBlk; ++i) assert(back[i] == src[i]);

    // ── adoptImage resets the ATA taskfile, exactly like loadImage ────────
    // `adoptImage` is phase 2 of the two-phase mount (pom2::mountBlockCard) —
    // the path a GUI mount actually takes. It forwarded to the backing store
    // and nothing else, so a mount landing mid-PIO left phase_/lba_/
    // sectorsLeft_ describing the OUTGOING medium, and the next 256 words the
    // guest fed the data port were flushed into the NEW image at the old LBA
    // (bug hunt 4 #9).
    {
        // Start a WRITE and feed it half a sector, then mount over it.
        setLba(2, 1);
        regW(0xF, pom2::AtaBlockDevice::kCmdWrite);
        assert(regR(0xF) & pom2::AtaBlockDevice::kStDRQ);
        for (size_t i = 0; i < 128; i += 2) {
            regW(0x0, 0xEE);
            regW(0x8, 0xEE);
        }

        std::vector<uint8_t> fresh(8u * kBlk, 0x5A);
        const std::string freshPath =
            (pom2test::tempDir() / "pom2_cffa_adopt.hdv")
                .string();
        {
            std::ofstream f(freshPath, std::ios::binary);
            f.write(reinterpret_cast<const char*>(fresh.data()),
                    static_cast<std::streamsize>(fresh.size()));
        }
        pom2::Block512Backing::PreparedImage prepared;
        std::string prepErr;
        assert(pom2::Block512Backing::readImageFile(freshPath, prepared,
                                                    prepErr));
        assert(cffa->adoptImage(std::move(prepared)));

        // The taskfile must be idle: no DRQ, and nothing dirty. Before the
        // fix the card sat in PioOut and the guest's next 128 words landed in
        // block 2 of the image that had just been mounted.
        if ((regR(0xF) & pom2::AtaBlockDevice::kStDRQ) != 0) {
            std::printf("FAIL: DRQ still set after adoptImage — the ATA "
                        "taskfile survived the mount\n");
            return 1;
        }
        for (size_t i = 0; i < 128; i += 2) {
            regW(0x0, 0xEE);
            regW(0x8, 0xEE);
        }
        if (cffa->hasUnsavedChanges()) {
            std::printf("FAIL: the tail of the interrupted write reached the "
                        "newly mounted image\n");
            return 1;
        }
        std::error_code rmEc;
        std::filesystem::remove(freshPath, rmEc);
    }

    std::printf("cffa_card_smoke: OK (%s)\n", romPath.c_str());
    return 0;
}
