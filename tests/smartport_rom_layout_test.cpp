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

// The SmartPort slot ROM is 256 hand-assembled bytes, and it ran out of room.
//
// `emit()` did `rom[pc++]` on a uint8_t with no bound, so a routine that grew
// past its budget silently overwrote its neighbour. That is what happened: the
// write-block routine ran from $Cn9C to $CnD5, straight THROUGH the ProDOS
// STATUS pre-flight that was supposed to live at $CnC0. The dispatch's
// `JMP $CnC0` landed mid-instruction inside the write loop —
//
//     C0: D3 C0 C8 D0 F8 C6 45 AD D4 C0 29 01 D0 04 ...
//
// — executed an illegal opcode, fell into the write routine's I/O-error
// branch and returned $27. So every ProDOS STATUS call answered "I/O error"
// on a perfectly healthy bay, and the only surviving fragment of STATUS was
// its tail at $CnD6. The whole routine was dead code, and nothing failed.
//
// Two things are pinned here, because the layout is only half the fix:
//
//   1. The page assembles at all (`romLayoutError`). It is written with
//      SlotRomAsm now, so a region over budget, two regions overlapping, a
//      branch that cannot reach its target and a reference to an undefined
//      label are all errors rather than bytes.
//   2. The three ProDOS entry points BEHAVE, which is what actually says the
//      routines are where the dispatch thinks they are. A relocation that
//      compiles and fits but points somewhere wrong still fails here.
//
// Both passes matter. With roms/liron.rom loaded the slot page is re-based on
// the real dump and only $Cn20-$CnE2 is overlaid with POM2's routines —
// $Cn13-$Cn1F and $CnE3-$CnFF are deliberately left as the real controller's
// identity bytes. A routine parked in one of those gaps works perfectly on the
// synthetic base and executes real Liron firmware on the authentic one, which
// is why the pre-flight and STATUS live in the $C800 bank instead. Running the
// whole test twice is what says so.
//
// Empty-bay error codes are part of (2). READ used to fall through to the
// transfer and come back $27 "I/O error"; WRITE checked write-protect BEFORE
// media and came back $2B "write protected". Neither is true of an empty bay:
// the honest answer in the ProDOS driver error set the dispatch already
// speaks ($27/$28/$2B) is $28, "no device connected". Both now pre-flight the
// bay through the shared subroutine at $Cn13.

#include "TestTempPath.h"
#include "M6502.h"
#include "Memory.h"
#include "SmartPort35Unit.h"
#include "SmartPortCard.h"
#include "ResourcePaths.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr int    kSlot       = 5;
constexpr size_t kBlockBytes = 512;
constexpr size_t kBlocks     = 1600;        // 800 K 3.5"

int failures = 0;

void expect(bool cond, const std::string& what)
{
    if (!cond) {
        std::printf("FAIL: %s\n", what.c_str());
        ++failures;
    }
}

std::string writeSyntheticPo(const char* name)
{
    const auto p = pom2test::tempDir() / name;
    // Block N holds N (low byte), so a READ shows which block it fetched.
    std::vector<uint8_t> img(kBlocks * kBlockBytes, 0x00);
    for (size_t b = 0; b < kBlocks; ++b)
        std::fill_n(img.data() + b * kBlockBytes, kBlockBytes,
                    static_cast<uint8_t>(b));
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char*>(img.data()),
            static_cast<std::streamsize>(img.size()));
    return p.string();
}

struct Result { uint8_t carry; uint8_t a; uint8_t x; uint8_t y; };

} // namespace

int main()
{
    const uint8_t romHi = static_cast<uint8_t>(0xC0 + kSlot);
    const std::string po = writeSyntheticPo("pom2_sp_romlayout.po");
    const std::string lironRom = pom2::findResource("roms/liron.rom");

    for (int pass = 0; pass < 2; ++pass) {
    const bool useLiron = pass == 1;
    if (useLiron && lironRom.empty()) {
        std::printf("smartport_rom_layout: roms/liron.rom absent — "
                    "real-dump pass skipped\n");
        break;
    }
    const std::string tag = useLiron ? "[real Liron ROM] " : "[synthetic ROM] ";

    Memory mem;
    M6502  cpu(&mem);
    cpu.hardReset();

    // Bay 0 holds a writable disk, bay 1 is EMPTY — the case that was wrong.
    auto loaded = std::make_unique<pom2::SmartPort35Unit>();
    expect(loaded->loadImage(po), tag + "load the synthetic .po");
    loaded->setWriteBackEnabled(true);            // clears the WP gate

    auto card  = std::make_unique<pom2::SmartPortCard>(kSlot);
    auto* craw = card.get();
    if (useLiron) expect(card->loadLironRom(lironRom), tag + "load roms/liron.rom");
    card->setUnit(0, std::move(loaded));
    card->setUnit(1, std::make_unique<pom2::SmartPort35Unit>());
    mem.slotBus().plug(kSlot, std::move(card));

    // The two passes must actually differ, or "it works with the real dump"
    // means nothing. $Cn07 is the controller class byte: $01 (ProDOS block
    // device) on the synthetic base, $00 (SmartPort) from the real dump.
    {
        const uint8_t cn07 = mem.memRead(static_cast<uint16_t>(0xC007 + kSlot * 0x100));
        expect(cn07 == (useLiron ? 0x00 : 0x01),
               tag + "$Cn07 should distinguish the two ROM bases (got $"
               + std::to_string(cn07) + ")");
    }

    // $CnFC-$CnFD: the device size in blocks, $0000 = "ask STATUS", as the
    // real Liron page has it. The synthetic page left NOP fill there, and
    // A2osX — which reads it for a $Cn07 != 0 device — sized every bay at
    // $EAEA = 60 138 blocks (2026-10-23).
    {
        const uint16_t base = static_cast<uint16_t>(0xC000 + kSlot * 0x100);
        expect(mem.memRead(static_cast<uint16_t>(base + 0xFC)) == 0x00 &&
               mem.memRead(static_cast<uint16_t>(base + 0xFD)) == 0x00,
               tag + "$CnFC-$CnFD must be $0000 (size via STATUS)");
    }

    // ── 1. Nothing overflowed ────────────────────────────────────────────
    expect(!craw->romLayoutError(),
           tag + "a slot-ROM region overflowed its budget");

    // Caller: JSR $Cn50, capture A, X, Y and the carry flag.
    const uint8_t prog[] = {
        0x20, 0x50, romHi,        // JSR $Cn50
        0x85, 0x11,               // STA $11        ; A = error code
        0x86, 0x12,               // STX $12        ; X = blocks low
        0x84, 0x13,               // STY $13        ; Y = blocks high
        0xA9, 0x00, 0x2A,         // LDA #0 / ROL A ; A = carry
        0x85, 0x10,               // STA $10
        0x4C, 0x0E, 0x03          // park
    };
    for (size_t i = 0; i < sizeof prog; ++i)
        mem.memWrite(static_cast<uint16_t>(0x0300 + i), prog[i]);

    auto call = [&](uint8_t cmd, uint8_t unitByte, uint16_t block) -> Result {
        mem.memWrite(0x42, cmd);
        mem.memWrite(0x43, unitByte);
        mem.memWrite(0x44, 0x00);
        mem.memWrite(0x45, 0x08);              // buffer → $0800
        mem.memWrite(0x46, block & 0xFF);
        mem.memWrite(0x47, (block >> 8) & 0xFF);
        for (int i = 0; i < 4; ++i)
            mem.memWrite(static_cast<uint16_t>(0x10 + i), 0xEE);
        cpu.setProgramCounter(0x0300);
        cpu.run(60000);
        return { mem.memRead(0x10), mem.memRead(0x11),
                 mem.memRead(0x12), mem.memRead(0x13) };
    };

    // The unit byte is DSSS0000: drive in bit 7, the slot in bits 6-4.
    constexpr uint8_t kDrive1 = static_cast<uint8_t>(kSlot << 4);
    constexpr uint8_t kDrive2 = static_cast<uint8_t>(0x80 | kSlot << 4);
    // ProDOS 8 mirrors SmartPort units 3/4 of a slot-5 card into slot 2.
    constexpr uint8_t kMirror1 = 0x20;
    constexpr uint8_t kMirror2 = 0xA0;

    // ── 2. STATUS on a healthy bay: the routine is REACHABLE ─────────────
    // This is the case the old layout could not pass. It answered $27
    // because `JMP $CnC0` ran into the write loop; there was no way to reach
    // the real routine at all, so the block count never came back.
    {
        Result r = call(0x00, kDrive1, 0);
        expect(r.carry == 0, tag + "STATUS on a loaded bay must return CLC");
        expect(r.a == 0x00,  tag + "STATUS on a loaded bay must return A = 0");
        const uint16_t blocks =
            static_cast<uint16_t>(r.x) | static_cast<uint16_t>(r.y) << 8;
        expect(blocks == kBlocks,
               tag + "STATUS must report the block count in X/Y (got "
               + std::to_string(blocks) + ")");
    }

    // ── 3. A drive with no disk is "offline", not "I/O error" or "protected"
    // [C] Liron ROM $CD93-$CD9A (roms/liron.rom): LDA $45 / AND #$10 / BNE /
    // LDA #$2F — the ProDOS entry answers $2F when the drive reports no disk;
    // $28 is for no device at all (bug hunt 2026-12-09; POM2 said $28).
    {
        Result r = call(0x00, kDrive2, 0);
        expect(r.carry == 1, tag + "STATUS on an empty drive must return SEC");
        expect(r.a == 0x2F, tag + "STATUS on an empty drive must be $2F, not $"
                            + std::to_string(r.a));
    }
    {
        Result r = call(0x01, kDrive2, 0);
        expect(r.carry == 1, tag + "READ from an empty drive must return SEC");
        expect(r.a == 0x2F, tag + "READ from an empty drive must be $2F (was $27 "
                            "I/O error — it fell through to the transfer)");
    }
    {
        Result r = call(0x02, kDrive2, 0);
        expect(r.carry == 1, tag + "WRITE to an empty drive must return SEC");
        expect(r.a == 0x2F, tag + "WRITE to an empty drive must be $2F (was $2B "
                            "write-protected — it checked WP before media)");
    }

    // ── 4. Write-protect reports $2B on WRITE only ───────────────────────
    // The empty-bay fix works by testing media first; this is the half that
    // proves it did not simply stop reporting write-protect at all. STATUS
    // must still succeed: ON_LINE names a locked disk.
    {
        auto wp = std::make_unique<pom2::SmartPort35Unit>();
        expect(wp->loadImage(po), tag + "reload for the WP case");
        wp->setWriteBackEnabled(false);        // WP gate on
        craw->setUnit(1, std::move(wp));

        Result r = call(0x02, kDrive2, 0);
        expect(r.carry == 1, tag + "WRITE to a write-protected bay must return SEC");
        expect(r.a == 0x2B, tag + "a LOADED but write-protected bay must be $2B");

        Result s = call(0x01, kDrive2, 0);
        expect(s.carry == 0, tag + "READ from a write-protected bay must succeed");

        // STATUS used to answer $2B here. ON_LINE treats that as "no
        // volume", so a locked 3.5" (a WOZ, a notched .2mg) vanished from
        // every ProDOS scanner. WP is WRITE's error, not STATUS's.
        Result t = call(0x00, kDrive2, 0);
        expect(t.carry == 0, tag + "STATUS on a write-protected bay must return CLC");
        expect(t.a == 0x00, tag + "STATUS on a write-protected bay must return A = 0, not $2B");
        const uint16_t wpBlocks =
            static_cast<uint16_t>(t.x) | static_cast<uint16_t>(t.y) << 8;
        expect(wpBlocks == kBlocks,
               tag + "STATUS must still report the block count on a locked bay");
    }

    // ── 5. Slot 2 is units 3/4, not units 1/2 again ──────────────────────
    // The driver used to keep only bit 7 of $43, so ProDOS's mirrored S2,D1
    // read bay 0 and one image was listed twice, as S5,D1 and S2,D1
    // (A2FileCmd, 2026-10-25). The Liron's decode ($CC1E): bay = D + 2 when
    // the unit byte's slot differs from the card's in bit 2.
    {
        Result r = call(0x00, kMirror1, 0);
        expect(r.carry == 1 && r.a == 0x28,
               tag + "S2,D1 must be bay 2 (empty, $28), not bay 0 again");
        r = call(0x00, kMirror2, 0);
        expect(r.carry == 1 && r.a == 0x28,
               tag + "S2,D2 must be bay 3 (empty, $28), not bay 1 again");

        auto third = std::make_unique<pom2::SmartPort35Unit>();
        expect(third->loadImage(po), tag + "load bay 2");
        craw->setUnit(2, std::move(third));
        // A drive plugged after the INIT is not on the chain until the next
        // bus reset numbers it, as on the cable (SmartPortCard::chainLength).
        r = call(0x00, kMirror1, 0);
        expect(r.carry == 1 && r.a == 0x28,
               tag + "a drive plugged after INIT stays unnumbered until a reset");
        // The Apple's RESET line does not reach the drives: a resident ProDOS
        // keeps the numbers it mapped (2026-11-29; renumbering here sent its
        // writes to another disk). The machine restarting does.
        craw->onReset();
        r = call(0x00, kMirror1, 0);
        expect(r.carry == 1 && r.a == 0x28,
               tag + "Ctrl-Reset alone does not renumber the chain");
        craw->onPowerCycle();
        r = call(0x00, kMirror1, 0);
        expect(r.carry == 0 && r.a == 0x00,
               tag + "S2,D1 must answer for a loaded bay 2");
        r = call(0x01, kMirror1, 3);
        expect(r.carry == 0 && mem.memRead(0x0800) == static_cast<uint8_t>(3),
               tag + "S2,D1 must READ bay 2's blocks");
        r = call(0x00, kMirror2, 0);
        expect(r.carry == 1 && r.a == 0x28,
               tag + "S2,D2 must stay bay 3 once bay 2 is loaded");
    }

    // ── 6. No IRQ inside the driver; the caller's I and D come back ─────
    // [C] roms/liron.rom $CBFF (PHP / SEI) and $CBE6 (CLD): the Liron runs
    // its calls with interrupts masked and gives the caller's P back. POM2's
    // ProDOS entry did not until the bracket moved to $CF20 (bug hunt
    // 2026-12-09, round 5: the slot page had no room for it). Stepped one
    // instruction at a time: I must be set at every step of the 512-byte
    // stream, and on return P must hold the caller's I (clear) and D (set)
    // with the carry still the driver's answer.
    {
        mem.memWrite(0x42, 0x01);              // READ
        mem.memWrite(0x43, kDrive1);
        mem.memWrite(0x44, 0x00);
        mem.memWrite(0x45, 0x08);
        mem.memWrite(0x46, 7);
        mem.memWrite(0x47, 0);
        mem.memWrite(0x0800, 0xEE);
        cpu.setStatusRegister(0x20 | 0x08);    // D set, I clear, C clear
        cpu.setProgramCounter(0x0300);
        const uint16_t readLo  = static_cast<uint16_t>((romHi << 8) | 0x6F);
        const uint16_t readEnd = static_cast<uint16_t>((romHi << 8) | 0xA2);
        int  streamSteps = 0;
        bool unmasked    = false;
        uint8_t pAfter   = 0;
        for (int i = 0; i < 20000; ++i) {
            const uint16_t pc = cpu.getProgramCounter();
            if (pc == 0x0303) { pAfter = cpu.getStatusRegister(); break; }
            if (pc >= readLo && pc < readEnd) {
                ++streamSteps;
                if (!(cpu.getStatusRegister() & 0x04)) unmasked = true;
            }
            cpu.step();
        }
        expect(streamSteps > 1024, tag + "the READ stream ran through the slot page");
        expect(!unmasked, tag + "the ProDOS READ must run with I set (PHP / SEI)");
        expect(mem.memRead(0x0800) == 7, tag + "READ with the caller's D set fetched block 7");
        expect(!(pAfter & 0x04), tag + "the caller's I (clear) must come back");
        expect((pAfter & 0x08) != 0, tag + "the caller's D (set) must come back");
        expect(!(pAfter & 0x01), tag + "a READ that worked returns C clear after the PLP");

        // And an error keeps its carry through the PLP: bay 3 is empty.
        mem.memWrite(0x42, 0x00);
        mem.memWrite(0x43, kMirror2);
        cpu.setStatusRegister(0x20 | 0x04);    // I set, C clear
        cpu.setProgramCounter(0x0300);
        pAfter = 0;
        for (int i = 0; i < 20000; ++i) {
            if (cpu.getProgramCounter() == 0x0303) { pAfter = cpu.getStatusRegister(); break; }
            cpu.step();
        }
        expect((pAfter & 0x01) != 0, tag + "an error returns C set after the PLP");
        expect((pAfter & 0x04) != 0, tag + "the caller's I (set) must come back");
        expect(cpu.getAccumulator() == 0x28, tag + "the error code survives the exit");
    }

    }  // pass

    fs::remove(po);

    if (failures) {
        std::printf("smartport_rom_layout FAILED (%d)\n", failures);
        return 1;
    }
    std::printf("smartport_rom_layout OK\n");
    return 0;
}
