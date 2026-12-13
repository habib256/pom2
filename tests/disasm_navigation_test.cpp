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

// Pins the two pure helpers behind the debugger's 2026-11-25 additions
// (French Touch's requests): the instruction-by-instruction walk the mouse
// wheel uses (DisasmNavigation.h) and the beam H/V readout (BeamPosition.h).

#include "BeamPosition.h"
#include "DisasmNavigation.h"

#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <vector>

namespace {

int g_failures = 0;

void check(bool ok, const char* what)
{
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); ++g_failures; }
}

void testWalk()
{
    using pom2::Cpu6502Set;
    std::vector<uint8_t> mem(0x10000, 0xEA);   // NOP everywhere: 1 byte each
    auto put = [&](uint16_t a, std::initializer_list<uint8_t> bytes) {
        for (uint8_t b : bytes) mem[a++] = b;
    };
    // $0300 LDA #$01 / $0302 STA $C000 / $0305 NOP / $0306 JMP $0300
    put(0x0300, {0xA9, 0x01, 0x8D, 0x00, 0xC0, 0xEA, 0x4C, 0x00, 0x03});
    const uint8_t* m = mem.data();
    const auto set = Cpu6502Set::Nmos6502;

    check(pom2::disasmNext(m, 0x0300, set) == 0x0302, "next over a 2-byte LDA #");
    check(pom2::disasmNext(m, 0x0302, set) == 0x0305, "next over a 3-byte STA abs");
    check(pom2::disasmStep(m, 0x0300, 4, set) == 0x0309, "four forward");

    check(pom2::disasmPrevious(m, 0x0306, set) == 0x0305, "back over a 1-byte NOP");
    check(pom2::disasmPrevious(m, 0x0305, set) == 0x0302, "back over a 3-byte STA");
    check(pom2::disasmPrevious(m, 0x0302, set) == 0x0300, "back over a 2-byte LDA");
    check(pom2::disasmPrevious(m, 0x0300, set) == 0x02FF, "back into the NOP run");
    check(pom2::disasmStep(m, 0x0309, -4, set) == 0x0300, "four back = four forward undone");

    // Wraps at the top of the address space like the CPU's PC does.
    check(pom2::disasmPrevious(m, 0x0000, set) == 0xFFFF, "back across $0000");
    check(pom2::disasmNext(m, 0xFFFF, set) == 0x0000, "forward across $FFFF");

    // The vote, not the first chain: a JSR before the code is three bytes,
    // and stepping back from the code must land on its opcode, not inside
    // its operand.
    put(0x02FD, {0x20, 0x00, 0x03});            // JSR $0300
    check(pom2::disasmPrevious(m, 0x0300, set) == 0x02FD, "back over a 3-byte JSR");
}

void testBeam()
{
    auto at = [](uint64_t c, VideoStandard s) { return pom2::beamPositionAt(c, s); };

    auto b = at(0, VideoStandard::NTSC);
    check(b.line == 0 && b.h == 0 && b.hbl && !b.vbl && b.column == -1, "top of frame is HBL");
    b = at(24, VideoStandard::NTSC);
    check(b.hbl && b.column == -1, "cycle 24 still HBL");
    b = at(25, VideoStandard::NTSC);
    check(!b.hbl && b.column == 0, "cycle 25 fetches byte 0");
    b = at(64, VideoStandard::NTSC);
    check(b.column == 39 && b.line == 0, "cycle 64 fetches byte 39");
    b = at(65, VideoStandard::NTSC);
    check(b.line == 1 && b.h == 0, "65 cycles a line");

    b = at(65ull * 191 + 64, VideoStandard::NTSC);
    check(b.line == 191 && !b.vbl && b.column == 39, "last visible byte");
    b = at(65ull * 192, VideoStandard::NTSC);
    check(b.line == 192 && b.vbl && b.column == -1, "line 192 is VBL");

    // NTSC wraps at 262 lines, PAL runs on to 312.
    b = at(65ull * 262, VideoStandard::NTSC);
    check(b.line == 0 && b.frameCycle == 0, "NTSC frame = 262 lines");
    b = at(65ull * 262, VideoStandard::PAL);
    check(b.line == 262 && b.vbl, "PAL line 262 is still VBL");
    b = at(65ull * 312 + 30, VideoStandard::PAL);
    check(b.line == 0 && b.h == 30 && b.column == 5, "PAL frame = 312 lines");
}

} // namespace

// "Follow the operand" (the listing's Right arrow, the Debugger's and a
// Memory Viewer's code view since 2026-11-30): absolute operands, branches
// both ways, BRA only from the 65C02, BBR/BBS only on a Rockwell/WDC part.
void testFollowTarget()
{
    using pom2::Cpu6502Set;
    std::vector<uint8_t> mem(0x10000, 0xEA);
    auto at = [&](uint16_t a, std::initializer_list<uint8_t> bytes) {
        for (uint8_t b : bytes) mem[a++] = b;
    };
    at(0x6000, {0x20, 0xED, 0xFD});          // JSR $FDED
    at(0x6003, {0xD0, 0xFB});                // BNE $6000
    at(0x6005, {0xA9, 0x10});                // LDA #$10: no target
    at(0x6007, {0x80, 0x02});                // BRA +2 (65C02)
    at(0x6009, {0x0F, 0x12, 0x03});          // BBR0 $12,+3 (Rockwell/WDC)
    at(0xFFFF, {0x4C});                      // JMP at the top: operand wraps
    mem[0x0000] = 0x34; mem[0x0001] = 0x12;
    uint16_t t = 0;
    check(pom2::disasmFollowTarget(mem.data(), 0x6000, Cpu6502Set::Nmos6502, t) && t == 0xFDED,
          "JSR abs -> its operand");
    check(pom2::disasmFollowTarget(mem.data(), 0x6003, Cpu6502Set::Nmos6502, t) && t == 0x6000,
          "a backward branch");
    check(!pom2::disasmFollowTarget(mem.data(), 0x6005, Cpu6502Set::Nmos6502, t), "immediate: none");
    check(!pom2::disasmFollowTarget(mem.data(), 0x6007, Cpu6502Set::Nmos6502, t), "NMOS $80 is no branch");
    check(pom2::disasmFollowTarget(mem.data(), 0x6007, Cpu6502Set::Ncr65C02, t) && t == 0x600B,
          "BRA on the NCR 65C02");
    check(pom2::disasmFollowTarget(mem.data(), 0x6009, Cpu6502Set::Superset65C02, t) && t == 0x600F,
          "BBR0 on a Rockwell/WDC part: the relative target");
    check(pom2::disasmFollowTarget(mem.data(), 0xFFFF, Cpu6502Set::Nmos6502, t) && t == 0x1234,
          "an operand that wraps past $FFFF");
    at(0x6100, {0xB5, 0xFE, 0xB1, 0xFF, 0xBD, 0xFF, 0xFF, 0x6C, 0xFF, 0x20});
    mem[0xFF] = 0xFE;
    mem[0x2000] = 0x12;
    mem[0x2100] = 0x34;
    mem[0x20FF] = 0x56;
    const auto target = [&](uint16_t pc, Cpu6502Set isa = Cpu6502Set::Nmos6502) {
        return pom2::effectiveOperand(mem.data(), pc, isa, 3, 5, t) ? int(t) : -1;
    };
    check(target(0x6100) == 1, "zero-page X wraps");
    check(target(0x6102) == 0x3503, "indirect Y wraps the pointer in zero page");
    check(target(0x6104) == 2, "absolute X wraps at 64 KiB");
    check(target(0x6107) == 0x1256, "NMOS indirect JMP wraps within the page");
    check(target(0x6107, Cpu6502Set::Ncr65C02) == 0x3456, "CMOS indirect JMP");
    check(target(0x6005) == -1, "immediate has no effective address");
}

void testStackReturns()
{
    std::vector<uint8_t> mem(0x10000);
    // RTI with SP=$FD pulls P at $01FE, PCL at $01FF and PCH at $0100.
    mem[0x01FE] = 0x24;
    mem[0x01FF] = 0x78;
    mem[0x0100] = 0x56;
    mem[0x0200] = 0xAA;
    check(pom2::disasmReturnTarget(mem.data(), 0xFD, true) == 0x5678,
          "RTI skips P, wraps within the stack page and preserves the PC");
    check(pom2::disasmReturnTarget(mem.data(), 0xFE, false) == 0x5679,
          "RTS wraps within the stack page and increments the PC");
    mem[0x01FF] = mem[0x0100] = 0xFF;
    check(pom2::disasmReturnTarget(mem.data(), 0xFE, false) == 0,
          "RTS increments $FFFF to $0000");
}

int main()
{
    testWalk();
    testBeam();
    testFollowTarget();
    testStackReturns();
    if (g_failures) return 1;
    std::puts("disasm_navigation: OK");
    return 0;
}
