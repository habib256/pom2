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

// //c-class: IOUDIS gates $C05E/$C05F, not just the VBL pair.
//
// `vbl_ioudis_annunciator` pins the VBL half of the same IOU decode. This
// pins the DISPLAY half, which had been carried in the TODO as an open MAME
// deviation long after the 2026-07-30 IOUDIS work actually closed it.
//
// IOUDIS CLEAR — $C058-$C05F are the IIc IOU's switches (DisXY/EnbXY,
// DisVBL/EnVBL, and the X0/Y0 edge selects at $C05C-$C05F). MAME's
// `(m_isiic || m_isace500) && !m_ioudis` branch swallows the whole range and
// returns WITHOUT reaching an3_w, so the mouse firmware walking that switch
// protocol must not flip the display into double-hi-res.
//
// IOUDIS SET — $C05E/$C05F are SETDHIRES / CLRDHIRES again. Both editions of
// the IIc Technical Reference call $C058-$C05D "reserved" in that state; the
// hardware decodes A0 alone there, so they set and clear DHIRES too.
//
// RDIOUDIS ($C078/$C07A/$C07C/$C07E) — the READ side of the same decode, and
// the second thing pinned here. MAME answers it in `c000_iic_r` ONLY
// (`apple2e.cpp:2286-2288 @ mame0289`): `(m_ioudis ? 0x80 : 0x00) | uFloatingBus7`.
// A plain //e has no case for it in `c000_r` at all and drops out to
// `return uFloatingBus;`. POM2 answered on every IIe-class machine and
// clamped bits 0-6 to zero.
//
// RDDHIRES ($C079/$C07B/$C07D/$C07F) — the odd half: bit 7 = 1 while double
// hi-res is OFF.
//
// POLARITY, and why the manual's tables are not followed (2026-12-22):
// [C] Self-test, bank 1: //c ROM 0 (apple2c-32Kv0) $C4EF-$C53E, //c Plus $C4DF-$C52E,
//     tables $C82F-$C865. A walking bit picks, per switch, the write from
//     $C830+ (bit 0) or $C842+ (bit 1) — `STA $BFFF,X` — then reads the
//     status with `ASL $C000,X` and fails unless the carry equals the bit:
//     $C05E/$C05F then $C07F expects bit 7 = 1 after $C05F (DHIRES off);
//     $C07F/$C07E then $C07E expects bit 7 = 1 after $C07E (IOUDIS on).
// [C] Every //c ROM (16K, 32K rev 0, //c Plus), bank 0 $F3CB: `LDA $C079 /
//     EOR #$80 / AND $C018 / AND $C01F / ASL / RTS` — carry set = DHIRES on
//     AND 80STORE AND 80COL (called from $D8FB, $F775, $F7BB for the
//     double lo-res width). This test runs it.
// [B] Apple IIc Technical Reference Manual (© 1984, 1986; archive.org
//     Apple_IIc_Technical_Reference_Manual), page images read: Table 2-6
//     p. 46, Table 5-8 p. 103 and Table 9-2 p. 189 print "Read IOUDis switch
//     (1 = off)"; Tables 2-6 and 5-8 print "Read DHiRes switch (1 = on)".
//     Against them, in the same book: p. 46 "If the switch is on, bit 7 is
//     1" and Table B-6 p. 318 "Reserved if IOUDis on ($C07E bit 7=1)".
//     The cited "Table 5-8 p. 102" holds only the table's first half.
// [B] Apple IIc Technical Reference, Second Edition (1989; archive.org
//     AppleIIcTechnicalReference2ndEd), page images read: RdDHiRes is
//     corrected to "(1=off)" (Table 2-6 p. 73, Table 6-9 p. 158; Table B-7
//     p. 448 "See if DHiRes off"); RdIOUDis keeps "(1=off)" in both tables.
// [D] MAME apple2e.cpp:2286-2292 @ mame0289 — as here. MAME took the
//     manual's RdIOUDis sense in 85e73ca1 (2025-09) and went back in
//     7f67e396 (#14307): the //c self-test failed (MAME issue #12468).
// [A] (by report) Settled: a real French //c reads them so. SWITCHES and PDLTEST
//     photos, testRealIicPhotos below.
//
// $C060 gets the same treatment (`:2177-2185`, `case 0x60: case 0x68:`):
// the cassette comparator in bit 7, the floating bus in bits 0-6, on BOTH
// halves of the `.mirror(0x8)` pair — POM2's $C060 branch dropped it while
// its $C068 twin kept it.

#include "IIcMouse.h"
#include "M6502.h"
#include "Memory.h"

#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace {

int failures = 0;

void expect(bool cond, const std::string& what)
{
    if (!cond) {
        std::printf("FAIL: %s\n", what.c_str());
        ++failures;
    }
}

std::string firstExisting(const std::string& rel)
{
    namespace fs = std::filesystem;
    for (const std::string& p : { rel, "../" + rel, "../../" + rel })
        if (fs::exists(p)) return p;
    return {};
}

// ── What a real //c answers, $C000-$C08F ─────────────────────────────────
// [A] (by report) two photos of a French //c ("apple2cfr_HW") in MAME PR #14388,
// arekkusu42, 2025-10-21, of two programs of his; page images and sources read.
//   * SWITCHES_251013: the hi-res page is filled with $00, then $FF, and each
//     address is read once in order, in HIRES graphics. The last key was '1'.
//     Rows $C060-$C06F: 80 columns, no button, a joystick that has timed out.
//     $C066/$C06E read 1 and $C067/$C06F 0: the levels of two mouse lines at
//     rest, whatever was on the port; not a rule, left out.
//   * PDLTEST_251019: reads, then writes, each $C070-$C07F; what it shows is
//     in the second half.
void testRealIicPhotos(Memory& mem, const std::string& rom)
{
    mem.slotBus().plug(4, std::make_unique<IIcMouse>(4));
    mem.resetSoftSwitches();
    const auto fillHgr = [&](uint8_t v) {
        for (int a = 0x2000; a < 0x4000; ++a) mem.memWrite(static_cast<uint16_t>(a), v);
    };
    const auto graphics = [&] {
        for (uint16_t a : { 0xC057, 0xC052, 0xC054, 0xC050 }) (void)mem.memRead(a);
    };
    const auto same = [&](uint16_t a, uint8_t got, uint8_t want) {
        char msg[96];
        std::snprintf(msg, sizeof msg, ": $%04X read $%02X, the real //c $%02X", a, got, want);
        expect(got == want, rom + msg);
    };
    mem.queueKey('1');
    (void)mem.memRead(0xC010);
    mem.advanceCycles(5000);                       // the paddles have timed out
    for (const uint8_t fill : { uint8_t{0x00}, uint8_t{0xFF} }) {
        fillHgr(fill);
        for (int low = 0; low < 0x90; ++low) {
            graphics();
            const uint16_t a = static_cast<uint16_t>(0xC000 + low);
            const uint8_t got = mem.memRead(a);
            if ((low & 0xF0) == 0x20) (void)mem.memRead(a);        // ROMBANK back
            if ((low & 0xF0) == 0x70) mem.advanceCycles(5000);
            if (low >= 0x80) { (void)mem.memRead(0xC081); (void)mem.memRead(0xC081); }
            if ((low & 0xF7) == 0x66 || (low & 0xF7) == 0x67) continue;

            uint8_t want = fill;                                   // floats
            const uint8_t bus7 = fill & 0x7F;
            if (low < 0x20) want = (low == 0x11 || low == 0x1D) ? 0xB1 : 0x31;
            else if (low >= 0x40 && low <= 0x43) want = bus7;      // four masks, all 0
            else if ((low & 0xF0) == 0x60) want = bus7 | ((low & 7) == 3 ? 0x80 : 0);
            else if ((low & 0xF0) == 0x70) want = bus7 | 0x80;     // GR, IOUDIS on, DHIRES off
            same(a, got, want);
        }
    }

    // PDLTEST: with IOUDIS on, a STORE to $C05A (it looks for a Zip Chip)
    // leaves DHIRES on: $C079-$C07F odd read 0, $C071-$C077 stay 1. Only the
    // writes to $C078-$C07F move IOUDIS, by A0. Any access to $C070-$C07F
    // drops VBLINT, and VBLINT comes only while $C041 reads 1.
    fillHgr(0x00);
    for (const bool write : { false, true })
        for (uint16_t a = 0xC070; a <= 0xC07F; ++a) {
            mem.memWrite(0xC07F, 0);
            (void)mem.memRead(0xC05B);
            mem.memWrite(0xC07E, 0);
            mem.memWrite(0xC05A, 0xA5);
            same(0xC041, mem.memRead(0xC041) & 0x80, 0x80);
            graphics();
            for (int i = 0; i < 312 * 65 + 1; ++i) mem.advanceCycles(1);
            same(0xC019, mem.memRead(0xC019) & 0x80, 0x80);
            if (write) mem.memWrite(a, 0); else (void)mem.memRead(a);
            same(0xC019, mem.memRead(0xC019) & 0x80, 0x00);
            const bool cleared = write && a >= 0xC078 && (a & 1);
            same(0xC07E, mem.memRead(0xC07E) & 0x80, cleared ? 0x00 : 0x80);
            mem.memWrite(0xC07E, 0);
            const bool dhires = a >= 0xC078 && (a & 1);
            graphics();
            same(a, mem.memRead(a), dhires ? 0x00 : 0x80);
        }
    mem.memWrite(0xC07F, 0);
    (void)mem.memRead(0xC05A);
    mem.memWrite(0xC07E, 0);
    same(0xC041, mem.memRead(0xC041) & 0x80, 0x00);
    for (int i = 0; i < 312 * 65 + 1; ++i) mem.advanceCycles(1);
    same(0xC019, mem.memRead(0xC019) & 0x80, 0x00);
}

} // namespace

int main()
{
    // Every //c-class dump POM2 ships a profile for. CI stays ROM-free, so a
    // missing dump skips rather than fails.
    const std::vector<std::string> candidates = {
        "roms/apple2c-32Kv0.rom", "roms/apple2c-16K.rom", "roms/apple2cp.rom",
    };

    int tested = 0;
    for (const std::string& candidate : candidates) {
        const std::string rom = firstExisting(candidate);
        if (rom.empty()) {   // in tools/test_media.sha256: a missing one is said
            std::printf("SKIP iic_ioudis_dhgr: %s not found\n", candidate.c_str());
            continue;
        }
        ++tested;

        Memory mem;
        M6502  cpu(&mem);
        mem.setCpu(&cpu);
        mem.clearRam();
        mem.setIIEMode(true);
        if (!mem.loadAppleIIRom(rom.c_str(), /*pickLower16KFor32K=*/true)) {
            std::printf("FAIL: could not load %s\n", rom.c_str());
            ++failures;
            continue;
        }
        mem.resetSoftSwitches();          // IOUDIS → true, the reset default

        // ── IOUDIS clear: the IOU owns the range, DHIRES is unreachable ──
        mem.memWrite(0xC07F, 0);          // CLRIOUDIS
        const bool before = mem.getDisplayState().dhgr;

        (void)mem.memRead(0xC05E);        // SETDHIRES on a IIe
        expect(mem.getDisplayState().dhgr == before,
               rom + ": $C05E with IOUDIS clear reached DHGR");
        (void)mem.memRead(0xC05F);        // CLRDHIRES on a IIe
        expect(mem.getDisplayState().dhgr == before,
               rom + ": $C05F with IOUDIS clear reached DHGR");

        // Writes take the same decode — a guest storing to the switch must
        // not sneak past a read-only gate.
        mem.memWrite(0xC05E, 0);
        expect(mem.getDisplayState().dhgr == before,
               rom + ": writing $C05E with IOUDIS clear reached DHGR");

        // ── IOUDIS set: they are the display switches again ──
        mem.memWrite(0xC07E, 0);          // SETIOUDIS
        (void)mem.memRead(0xC05E);
        expect(mem.getDisplayState().dhgr,
               rom + ": $C05E with IOUDIS set did not set DHGR");
        (void)mem.memRead(0xC05F);
        expect(!mem.getDisplayState().dhgr,
               rom + ": $C05F with IOUDIS set did not clear DHGR");

        // ── IOUDIS set: $C058-$C05D move DHIRES too, by A0 alone ──
        // [B] Apple //c schematic 050-0093-A sheet 4: the GLU, which holds
        // DHIRES, gets A0 and A3-A7. GLU fuse map 342-0243-A (//c Plus part).
        for (uint16_t a = 0xC058; a <= 0xC05D; ++a) {
            const bool on = (a & 1) == 0;
            (void)mem.memRead(on ? 0xC05F : 0xC05E);
            (void)mem.memRead(a);
            expect(mem.getDisplayState().dhgr == on && mem.getDisplayState().an3 == !on,
                   rom + ": reading $C058-$C05D did not move DHIRES by A0");
            (void)mem.memRead(on ? 0xC05F : 0xC05E);
            mem.memWrite(a, 0);
            expect(mem.getDisplayState().dhgr == on,
                   rom + ": writing $C058-$C05D did not move DHIRES by A0");
            mem.memWrite(0xC07F, 0);      // IOUDIS off: they are the IOU's again
            (void)mem.memRead(a ^ 1);
            expect(mem.getDisplayState().dhgr == on,
                   rom + ": $C058-$C05D moved DHIRES with IOUDIS clear");
            mem.memWrite(0xC05A, 0);      // DisVBL, whatever the loop armed
            mem.memWrite(0xC07E, 0);
        }
        (void)mem.memRead(0xC05F);

        // ── $C070-$C077: the GLU drives bit 7, even = 1, odd = GR ──
        for (const uint8_t fill : { uint8_t{0x00}, uint8_t{0xFF} }) {
            for (uint16_t a = 0x0400; a < 0x0800; ++a) mem.memWrite(a, fill);
            for (uint16_t a = 0x2000; a < 0x4000; ++a) mem.memWrite(a, fill);
            for (const bool text : { true, false }) {
                (void)mem.memRead(text ? 0xC051 : 0xC050);
                for (uint16_t a = 0xC070; a <= 0xC077; ++a)
                    expect((mem.memRead(a) >> 7) == ((a & 1) == 0 || !text),
                           rom + ": $C070-$C077 bit 7 is not the GLU's");
            }
        }
        // MIXED: the line's own mode. Line 100 is graphics, line 170 text.
        (void)mem.memRead(0xC050); (void)mem.memRead(0xC053);
        {
            const uint64_t frame = (mem.videoNow() / 17030 + 2) * 17030;
            const auto to = [&](uint64_t c) {
                while (mem.videoNow() < c) mem.advanceCycles(1);
            };
            to(frame + 100 * 65 + 30);
            expect((mem.memRead(0xC071) & 0x80) != 0, rom + ": MIXED line 100 is not graphics");
            to(frame + 170 * 65 + 30);
            expect((mem.memRead(0xC071) & 0x80) == 0, rom + ": MIXED line 170 is not text");
        }
        (void)mem.memRead(0xC052); (void)mem.memRead(0xC051);

        // ── $C068 is $C060: the 80/40 switch (none on a //c Plus) ──
        mem.setIic40ColumnSwitch(true);
        expect((mem.memRead(0xC060) ^ mem.memRead(0xC068)) < 0x80,
               rom + ": $C068 does not mirror the 80/40 switch");
        expect(((mem.memRead(0xC068) & 0x80) != 0) == (candidate != "roms/apple2cp.rom"),
               rom + ": $C068 does not read the 80/40 switch");
        mem.setIic40ColumnSwitch(false);

        // ── RDIOUDIS on a //c: bit 7 = state, bits 0-6 = floating bus ──
        // Park the scanner where it fetches a byte we planted, so "bits 0-6
        // carry the bus" is provable and not 0 == 0.
        for (uint16_t a = 0x0400; a < 0x0800; ++a) mem.memWrite(a, 0x6D);
        mem.setCycleCounter(25);
        const uint8_t bus7 = static_cast<uint8_t>(mem.peekFloatingBus() & 0x7F);
        expect(bus7 != 0x00, rom + ": floating bus sample is degenerate (0)");

        mem.memWrite(0xC07E, 0);          // SETIOUDIS
        for (uint16_t a : { 0xC078, 0xC07A, 0xC07C, 0xC07E }) {
            const uint8_t v = mem.memRead(a);
            expect(v == static_cast<uint8_t>(0x80 | bus7),
                   rom + ": RDIOUDIS set — wrong value");
        }
        mem.memWrite(0xC07F, 0);          // CLRIOUDIS
        for (uint16_t a : { 0xC078, 0xC07A, 0xC07C, 0xC07E }) {
            const uint8_t v = mem.memRead(a);
            expect(v == bus7, rom + ": RDIOUDIS clear — wrong value");
        }

        // ── RDDHIRES on a //c: bit 7 = 1 while double hi-res is OFF ──
        // The IIc Technical Reference (© 1984, 1986) Tables 2-6 and 5-8
        // print "(1 = on)"; that is an erratum, corrected in the 1989 Second
        // Edition, and the ROM below depends on the polarity pinned here.
        mem.memWrite(0xC07E, 0);          // SETIOUDIS: $C05E/$C05F reach DHGR
        (void)mem.memRead(0xC05E);        // DHGR on
        for (uint16_t a : { 0xC079, 0xC07B, 0xC07D, 0xC07F }) {
            expect(mem.memRead(a) == bus7,
                   rom + ": RDDHIRES with DHGR on — wrong value");
        }
        (void)mem.memRead(0xC05F);        // DHGR off
        for (uint16_t a : { 0xC079, 0xC07B, 0xC07D, 0xC07F }) {
            expect(mem.memRead(a) == static_cast<uint8_t>(0x80 | bus7),
                   rom + ": RDDHIRES with DHGR off — wrong value");
        }

        // ── $C060 and its $C068 mirror agree, and both carry the bus ──
        expect(mem.memRead(0xC060) == bus7, rom + ": $C060 lost the bus");
        expect(mem.memRead(0xC068) == bus7, rom + ": $C068 lost the bus");

        // ── The ROM's own reader agrees ─────────────────────────────────
        // Every //c ROM has, in bank 0 at $F3CB, `LDA $C079 / EOR #$80 /
        // AND $C018 / AND $C01F / ASL / RTS`: carry set = double hi-res on
        // AND 80STORE AND 80COL (the double lo-res width, called from
        // $D8FB, $F775 and $F7BB). Run its five instructions and read the
        // carry: with the manual's "(1 = on)" the ROM would see double
        // lo-res while DHGR is off.
        static const uint8_t kF3CB[] = { 0xAD, 0x79, 0xC0, 0x49, 0x80,
                                         0x2D, 0x18, 0xC0, 0x2D, 0x1F,
                                         0xC0, 0x0A, 0x60 };
        bool routinePresent = true;
        for (uint16_t i = 0; i < sizeof kF3CB; ++i)
            routinePresent = routinePresent &&
                mem.memRead(static_cast<uint16_t>(0xF3CB + i)) == kF3CB[i];
        expect(routinePresent, rom + ": $F3CB is not the DHIRES reader");
        if (routinePresent) {
            mem.memWrite(0xC001, 0);      // 80STORE on
            mem.memWrite(0xC00D, 0);      // 80COL on
            for (const bool dhOn : { true, false }) {
                (void)mem.memRead(dhOn ? 0xC05E : 0xC05F);
                cpu.setProgramCounter(0xF3CB);
                for (int i = 0; i < 5; ++i) cpu.step();
                const bool carry = (cpu.getStatusRegister() & 0x01) != 0;
                expect(carry == dhOn,
                       rom + (dhOn ? ": ROM $F3CB missed DHGR on"
                                   : ": ROM $F3CB saw DHGR while it was off"));
            }
            (void)mem.memRead(0xC05F);
            mem.memWrite(0xC000, 0);
            mem.memWrite(0xC00C, 0);
        }
        if (candidate != "roms/apple2cp.rom") testRealIicPhotos(mem, rom);
    }

    // ── A plain //e must NOT answer RDIOUDIS at all ────────────────────
    {
        const std::string iie = firstExisting("roms/apple2e.rom");
        if (!iie.empty()) {
            Memory mem;
            M6502  cpu(&mem);
            mem.setCpu(&cpu);
            mem.clearRam();
            mem.setIIEMode(true);
            if (mem.loadAppleIIRom(iie.c_str(), /*pickLower16KFor32K=*/true)) {
                mem.resetSoftSwitches();
                for (uint16_t a = 0x0400; a < 0x0800; ++a) mem.memWrite(a, 0x6D);
                mem.setCycleCounter(25);
                const uint8_t bus = mem.peekFloatingBus();
                expect((bus & 0x7F) != 0, "//e: floating bus sample is degenerate");
                // Whatever IOUDIS happens to hold, the //e read is pure bus —
                // no bit-7 override either way.
                expect(mem.memRead(0xC07E) == bus, "//e: $C07E answered RDIOUDIS");
                mem.memWrite(0xC07E, 0);      // write is //c-only too
                expect(mem.memRead(0xC07E) == bus, "//e: $C07E answered RDIOUDIS");
                // No deck connected: the comparator reads HIGH (MAME
                // `input() > 0.0 ? 0 : 0x80` with no input; AppleWin Tape.cpp).
                expect(mem.memRead(0xC060) ==
                           static_cast<uint8_t>(0x80 | (bus & 0x7F)),
                       "//e: $C060 lost the floating bus");
                ++tested;
            }
        }
    }

    if (tested == 0) {
        std::printf("iic_ioudis_dhgr SKIPPED (no //c ROM present)\n");
        return 77;   // ctest SKIP_RETURN_CODE
    }
    if (failures) {
        std::printf("iic_ioudis_dhgr FAILED (%d)\n", failures);
        return 1;
    }
    std::printf("iic_ioudis_dhgr OK (%d ROM%s)\n", tested, tested == 1 ? "" : "s");
    return 0;
}
