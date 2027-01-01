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

// Pins the instruction-by-instruction walk the mouse wheel uses
// (DisasmNavigation.h), the beam H/V readout (BeamPosition.h), and the
// listing's walk over real code: the //e and ][+ ROMs (when roms/ has them,
// run from the source tree) with a recursive descent as the truth, and
// synthetic code with tables, a string and undocumented opcodes.

#include "BeamPosition.h"
#include "Disassembler6502.h"
#include "DisasmNavigation.h"
#include <limits>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string>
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

// "Follow the operand" (the listing's Right arrow, in the Debugger and a
// Memory Viewer's code view): absolute operands, branches both ways, BRA only
// from the 65C02, BBR/BBS only on a Rockwell/WDC part.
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

// ── The listing's walk (DisasmWalk) ─────────────────────────────────────

using pom2::Cpu6502Set;
using pom2::DisasmLine;
using pom2::DisasmView;
using pom2::DisasmWalk;
using pom2::StartEvidence;

int opLength(const std::vector<uint8_t>& m, uint16_t a, Cpu6502Set set)
{
    return pom2::disasmOpcodeLength(m.data(), a, set);
}

// Each line ends where the next begins, and a line shown as an instruction is
// as long as its opcode says.
bool contiguous(const std::vector<uint8_t>& m, Cpu6502Set set, const std::vector<DisasmLine>& lines)
{
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (!lines[i].data && lines[i].length != opLength(m, lines[i].addr, set)) return false;
        if (i + 1 < lines.size() &&
            static_cast<uint16_t>(lines[i].addr + lines[i].length) != lines[i + 1].addr) return false;
    }
    return true;
}

bool sameLines(const std::vector<DisasmLine>& a, const std::vector<DisasmLine>& b)
{
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (a[i].addr != b[i].addr || a[i].length != b[i].length) return false;
    return true;
}

// The "shift by one byte": no chain of instructions before $0900 lands on it,
// so the step back answers $08FF — a two-byte opcode. Decoded whole it covers
// $0900, and with $08FF as the anchor every line under it is read from the
// middle of an instruction. The walk keeps $08FF as one byte of data.
void testNoChainLands()
{
    const auto set = Cpu6502Set::Nmos6502;
    std::vector<uint8_t> m(0x10000, 0xEA);
    // $08FD NOP, $08FE ROL abs (3 bytes), $08FF LDA # (2 bytes): every
    // chain of instructions runs over $0900.
    m[0x08FE] = 0x2E; m[0x08FF] = 0xA9;
    const uint8_t code[] = {0xA2, 0x00, 0xBD, 0x00, 0x09, 0xF0, 0x06, 0x20, 0xED, 0xFD, 0xE8, 0xD0, 0xF5, 0x60};
    for (std::size_t i = 0; i < sizeof code; ++i) m[0x0900 + i] = code[i];
    const DisasmView view{m.data(), set, nullptr};
    check(pom2::disasmPrevious(view, 0x0900) == 0x08FF, "nothing lands on $0900: the byte before");

    DisasmWalk walk;
    std::vector<DisasmLine> first, lines;
    walk.anchorAt(view, 0x0900);
    walk.layout(view, 3, 12, first);
    check(contiguous(m, set, first), "the walk's lines are contiguous");
    bool dataLine = false;
    for (const auto& l : first)
        if (l.addr == 0x08FF) dataLine = l.data && l.length == 1;
    check(dataLine, "$08FF is drawn as one byte of data, not over $0900");
    for (int n : {1, 3, 6}) {
        walk.scroll(view, -n);
        walk.layout(view, 3, 12, lines);
        bool keeps = false;
        for (const auto& l : lines) keeps |= l.addr == 0x0900;
        check(keeps && contiguous(m, set, lines), "scrolled up: $0900 is still a line");
        walk.scroll(view, n);
        walk.layout(view, 3, 12, lines);
        check(sameLines(lines, first) && walk.anchor() == 0x0900, "up N then down N: the same lines");
    }
}

// Bytes that change under the lines (self-modifying code, a bank switch):
// the walk is redone from the first line that no longer holds; the anchor
// stays.
void testBytesChange()
{
    const auto set = Cpu6502Set::Nmos6502;
    std::vector<uint8_t> m(0x10000, 0xEA);
    const uint8_t code[] = {0xA9, 0x01, 0x8D, 0x00, 0x04, 0xA2, 0x10, 0xCA, 0xD0, 0xFD, 0x60};
    for (std::size_t i = 0; i < sizeof code; ++i) m[0x2000 + i] = code[i];
    const DisasmView view{m.data(), set, nullptr};
    DisasmWalk walk;
    std::vector<DisasmLine> lines;
    walk.anchorAt(view, 0x2000);
    walk.layout(view, 4, 12, lines);
    m[0x2005] = 0xAD;           // LDX #$10 becomes LDA $CA10: three bytes
    m[0x1FFE] = 0x20;           // above the anchor: a JSR over two NOPs' bytes
    walk.layout(view, 4, 12, lines);
    check(contiguous(m, set, lines) && walk.anchor() == 0x2000, "rewritten bytes: walked again, anchor kept");
    bool found = false;
    for (const auto& l : lines) found |= l.addr == 0x2008 && !l.data;
    check(found, "the line after the rewritten instruction follows its new length");
    std::fill(m.begin() + 0x1F00, m.begin() + 0x2100, uint8_t{0x00});   // a bank switched in
    walk.layout(view, 4, 12, lines);
    check(contiguous(m, set, lines) && walk.anchor() == 0x2000, "a bank switched in: still contiguous");
}

// $0000 and $FFFF wrap, as the CPU's PC does.
void testWrap()
{
    const auto set = Cpu6502Set::Ncr65C02;
    std::vector<uint8_t> m(0x10000, 0xEA);
    m[0xFFFE] = 0x20; m[0xFFFF] = 0xED; m[0x0000] = 0xFD;   // JSR across the top
    const DisasmView view{m.data(), set, nullptr};
    DisasmWalk walk;
    std::vector<DisasmLine> first, lines;
    walk.anchorAt(view, 0x0001);
    walk.layout(view, 8, 16, first);
    check(contiguous(m, set, first), "lines across $FFFF/$0000");
    bool jsr = false;
    for (const auto& l : first) jsr |= l.addr == 0xFFFE && l.length == 3;
    check(jsr, "the JSR at $FFFE reads its operand across $0000");
    walk.scroll(view, -20); walk.layout(view, 8, 16, lines);
    walk.scroll(view, 20);  walk.layout(view, 8, 16, lines);
    check(sameLines(lines, first), "across the wrap and back: the same lines");
}

// A Known start (the PC, an instruction that ran) wins: the line that would
// cover it is cut to data, both ways; a label does not cut code.
void testKnownStarts()
{
    const auto set = Cpu6502Set::Nmos6502;
    std::vector<uint8_t> m(0x10000, 0xEA);
    // $3000 BIT $00A9 / $3003 ...: a program that jumps to $3001 (LDA #$00)
    const uint8_t code[] = {0x2C, 0xA9, 0x00, 0x8D, 0x00, 0x04, 0x60};
    for (std::size_t i = 0; i < sizeof code; ++i) m[0x3000 + i] = code[i];
    uint16_t pc = 0x3001;
    const pom2::DisasmEvidence evidence = [&](uint16_t a) {
        return a == pc ? StartEvidence::Known : StartEvidence::None;
    };
    const DisasmView view{m.data(), set, &evidence};
    DisasmWalk walk;
    std::vector<DisasmLine> lines;
    walk.anchorAt(view, 0x2FFC);
    walk.layout(view, 0, 8, lines);
    bool cut = false, at = false;
    for (const auto& l : lines) {
        cut |= l.addr == 0x3000 && l.data && l.length == 1;
        at  |= l.addr == 0x3001;
    }
    check(cut && at, "going down: the BIT is cut where the PC starts");
    check(pom2::disasmPrevious(view, 0x3003) == 0x3001, "going up: the PC's instruction, not the BIT");
    pc = 0x3000;      // the BIT itself ran: it is drawn whole
    check(pom2::disasmLineLength(view, 0x3000) == 3, "a Known start is never cut itself");
}

// Synthetic code with a string, a table and undocumented NMOS opcodes. With
// the routines' labels (what a symbol file gives) every line inside the
// three routines is a true start, scrolling either way.
void testSyntheticProgram()
{
    const auto set = Cpu6502Set::Nmos6502;
    std::vector<uint8_t> m(0x10000, 0x00);
    auto put = [&](uint16_t a, std::initializer_list<uint8_t> bytes) { for (uint8_t b : bytes) m[a++] = b; };
    // $0800: print a string (LDX/LDA msg,X/BEQ/JSR COUT/INX/BNE/RTS)
    put(0x0800, {0xA2, 0x00, 0xBD, 0x20, 0x08, 0xF0, 0x06, 0x20, 0xED, 0xFD, 0xE8, 0xD0, 0xF5, 0x60});
    // $0820: "HELLO, WORLD" + CR, NUL
    put(0x0820, {0xC8, 0xC5, 0xCC, 0xCC, 0xCF, 0xAC, 0xA0, 0xD7, 0xCF, 0xD2, 0xCC, 0xC4, 0x8D, 0x00});
    // $082E: LAX $10 / SAX $12 / DCP $14 / ISC $16,X / LDA #$01 / STA $C030 / RTS
    put(0x082E, {0xA7, 0x10, 0x87, 0x12, 0xC7, 0x14, 0xF7, 0x16, 0xA9, 0x01, 0x8D, 0x30, 0xC0, 0x60});
    // $083C: a table of three addresses, then $0842: wait for a key
    put(0x083C, {0x00, 0x08, 0x2E, 0x08, 0x50, 0x08});
    put(0x0842, {0xA9, 0x8D, 0x20, 0xED, 0xFD, 0xAD, 0x00, 0xC0, 0x10, 0xFB, 0x8D, 0x10, 0xC0, 0x60});
    const std::vector<uint16_t> starts = {
        0x0800, 0x0802, 0x0805, 0x0807, 0x080A, 0x080B, 0x080D,
        0x082E, 0x0830, 0x0832, 0x0834, 0x0836, 0x0838, 0x083B,
        0x0842, 0x0844, 0x0847, 0x084A, 0x084C, 0x084F};
    const auto routine = [](uint16_t a) {
        return (a >= 0x0800 && a < 0x080E) || (a >= 0x082E && a < 0x083C) || (a >= 0x0842 && a < 0x0850);
    };
    // Without any label the undocumented routine is still stepped through.
    const DisasmView bare{m.data(), set, nullptr};
    for (std::size_t i = 1; i < starts.size(); ++i)
        if (starts[i] == static_cast<uint16_t>(starts[i - 1] + opLength(m, starts[i - 1], set)))
            check(pom2::disasmPrevious(bare, starts[i]) == starts[i - 1], "step back inside a routine");

    const pom2::DisasmEvidence labels = [](uint16_t a) {
        return a == 0x0800 || a == 0x082E || a == 0x0842 ? StartEvidence::Label : StartEvidence::None;
    };
    const DisasmView view{m.data(), set, &labels};
    for (uint16_t anchor : starts) {
        DisasmWalk walk;
        std::vector<DisasmLine> lines;
        walk.anchorAt(view, anchor);
        walk.layout(view, 6, 14, lines);
        for (int move : {-3, -3, 10, 3, -10, 3, 3, -3}) {
            walk.scroll(view, move);
            walk.layout(view, 6, 14, lines);
            check(contiguous(m, set, lines), "synthetic: contiguous lines");
            for (const auto& l : lines) {
                if (!routine(l.addr)) continue;
                bool ok = false;
                for (uint16_t s : starts) ok |= s == l.addr;
                if (!ok) {
                    std::fprintf(stderr, "  line $%04X (anchor $%04X) starts inside an instruction\n", l.addr, anchor);
                    check(false, "synthetic: no line from the middle of a routine's instruction");
                }
            }
        }
    }
}

// The ROMs: a recursive descent from each ROM's entry points is the truth.
struct RomTruth {
    std::vector<uint8_t> mem = std::vector<uint8_t>(0x10000, 0);
    std::vector<bool> start = std::vector<bool>(0x10000, false), bad = std::vector<bool>(0x10000, false);
    std::vector<int> owner = std::vector<int>(0x10000, -1);
};

bool loadRom(const char* path, RomTruth& t)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    const std::vector<uint8_t> rom((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (rom.size() < 0x3000 || rom.size() > 0x8000) return false;
    const std::size_t skip = rom.size() == 0x8000 ? 0x4000 : 0;   // a 32 KB //e dump: $C000-$FFFF is the upper half
    const std::size_t n = rom.size() - skip;
    for (std::size_t i = 0; i < n; ++i) t.mem[0x10000 - n + i] = rom[skip + i];
    return true;
}

void descend(RomTruth& t, Cpu6502Set set)
{
    const auto& m = t.mem;
    const auto word = [&](uint32_t a) { return static_cast<uint16_t>(m[a & 0xFFFF] | (m[(a + 1) & 0xFFFF] << 8)); };
    // [B] the 6502 vectors and the Monitor entry points the Apple II
    // Reference Manual documents (COUT $FDED, RDKEY $FD0C, HOME $FC58, the
    // Monitor $FF69, PLOT $F800), Applesoft's cold start $E000 and [C] its
    // statement dispatch table at $D000 (address - 1, entered by RTS).
    std::deque<uint32_t> queue = {word(0xFFFA), word(0xFFFC), word(0xFFFE),
                                  0xFDED, 0xFD0C, 0xFC58, 0xFF69, 0xF800, 0xE000};
    if (m[0xE000] == 0x4C)
        for (int i = 0; i < 0x2C; ++i) {
            const uint16_t a = static_cast<uint16_t>(word(0xD000 + 2u * static_cast<unsigned>(i)) + 1);
            if (a >= 0xD000) queue.push_back(a);
        }
    while (!queue.empty()) {
        uint32_t pc = queue.front();
        queue.pop_front();
        while (pc >= 0xC100 && pc <= 0xFFFF && !t.start[pc]) {
            const uint8_t op = m[pc];
            const auto info = pom2::describeOpcode6502(op, set);
            if (std::strcmp(info.mnemonic, "???") == 0 ||
                (std::strcmp(info.mnemonic, "NOP") == 0 && op != 0xEA)) break;
            const int len = opLength(m, static_cast<uint16_t>(pc), set);
            if (pc + static_cast<uint32_t>(len) - 1 > 0xFFFF) break;
            t.start[pc] = true;
            for (int i = 0; i < len; ++i) if (t.owner[pc + i] < 0) t.owner[pc + i] = static_cast<int>(pc);
            const std::string mn = info.mnemonic;
            const uint16_t operand = word(pc + 1);
            if (info.mode == pom2::AM_REL) {
                queue.push_back(static_cast<uint16_t>(pc + 2 + static_cast<int8_t>(m[pc + 1])));
                if (op == 0x80) break;
            }
            if (mn == "JSR") queue.push_back(operand);
            if (mn == "JMP") { if (info.mode == pom2::AM_ABS) queue.push_back(operand); break; }
            if (mn == "RTS" || mn == "RTI" || mn == "BRK") break;
            pc += static_cast<uint32_t>(len);
        }
    }
    // Overlapping instructions (a branch into a BIT's operand) are both real
    // code: neither reading is the truth there.
    for (uint32_t a = 0xC100; a <= 0xFFFF; ++a)
        if (t.start[a])
            for (int i = 1; i < opLength(m, static_cast<uint16_t>(a), set) && a + i <= 0xFFFF; ++i)
                if (t.start[a + i]) t.bad[a] = t.bad[a + i] = true;
    for (uint32_t a = 0xC100; a <= 0xFFFF; ++a)
        if (t.owner[a] >= 0 && t.bad[static_cast<std::size_t>(t.owner[a])]) t.bad[a] = true;
}

void testRom(const char* path, Cpu6502Set set, const char* name)
{
    RomTruth t;
    if (!loadRom(path, t)) {
        std::printf("disasm_navigation: %s not in roms/ - its walk is not measured\n", path);
        return;
    }
    descend(t, set);
    const auto windowClear = [&](uint32_t a) {
        for (int d = 0; d <= pom2::kRunWindow + 8; ++d)
            if (a < 0xC100 + static_cast<uint32_t>(d) || t.bad[a - d]) return false;
        return true;
    };
    const auto truePred = [&](uint32_t a) {
        for (int k = 1; k <= 3; ++k)
            if (t.start[a - k] && opLength(t.mem, static_cast<uint16_t>(a - k), set) == k) return static_cast<int>(a - k);
        return -1;
    };
    for (int pass = 0; pass < 2; ++pass) {
        // Pass 0: nothing known (a ROM scrolled through before it ran).
        // Pass 1: every true start Known (as if the CPU had run them all).
        const pom2::DisasmEvidence everything = [&](uint16_t a) {
            return t.start[a] && !t.bad[a] ? StartEvidence::Known : StartEvidence::None;
        };
        const DisasmView view{t.mem.data(), set, pass ? &everything : nullptr};
        int tested = 0, wrong = 0;
        for (uint32_t a = 0xC100; a <= 0xFFFF; ++a) {
            if (!t.start[a] || !windowClear(a)) continue;
            const int p = truePred(a);
            if (p < 0) continue;
            ++tested;
            if (pom2::disasmPrevious(view, static_cast<uint16_t>(a)) != p) ++wrong;
        }
        // Wheel (3 lines) and page moves from every fifth true start, in the
        // Debugger's shape (14 lines above the anchor of 28) and a Memory
        // Viewer's (3 of 20); after each, the move undone must give back the
        // same lines.
        uint32_t seed = 12345;
        const auto rnd = [&] { seed = seed * 1103515245u + 12345u; return (seed >> 16) & 0x7FFF; };
        long lines = 0, inside = 0, moves = 0, notBack = 0, sample = 0;
        bool broken = false;
        for (uint32_t a = 0xC100; a <= 0xFFFF; ++a) {
            if (!t.start[a] || !windowClear(a) || (sample++ % 5) != 0) continue;
            for (int shape = 0; shape < 2; ++shape) {
                const int rows = shape ? 20 : 28, above = shape ? 3 : 14;
                DisasmWalk walk;
                std::vector<DisasmLine> shown, back;
                walk.anchorAt(view, static_cast<uint16_t>(a));
                walk.layout(view, above, rows, shown);
                for (int op = 0; op < 12; ++op) {
                    const int k = static_cast<int>(rnd() % 4);
                    const int n = k == 0 ? 3 : k == 1 ? -3 : k == 2 ? rows - 4 : -(rows - 4);
                    const std::vector<DisasmLine> before = shown;
                    walk.scroll(view, n);
                    walk.layout(view, above, rows, shown);
                    broken |= !contiguous(t.mem, set, shown);
                    for (const auto& l : shown) {
                        ++lines;
                        if (t.owner[l.addr] >= 0 && !t.bad[l.addr] && !t.start[l.addr] && !l.data) ++inside;
                    }
                    walk.scroll(view, -n);
                    walk.layout(view, above, rows, back);
                    ++moves;
                    if (!sameLines(back, before)) ++notBack;
                    walk.scroll(view, n);
                    walk.layout(view, above, rows, shown);
                }
            }
        }
        std::printf("disasm_navigation: %s, %s: step back wrong at %d of %d true starts; "
                    "%ld of %ld lines from inside an instruction; %ld of %ld moves not undone\n",
                    name, pass ? "every start known" : "nothing known", wrong, tested, inside, lines,
                    notBack, moves);
        check(tested > 3000, "the descent found the ROM's code");
        check(!broken, "ROM: every layout is contiguous");
        check(notBack == 0, "ROM: every move undone gives back the same lines");
        if (pass == 0) {
            // [F] Bounds on a heuristic, set at about twice the 2026-12-16
            // figures (3 / 2 / 1 steps, 0.01-0.06 % of the lines); the vote
            // before it stood at 25-28 steps and 1.1-1.5 % of the lines.
            check(wrong * 1000 <= tested, "ROM: at most 0.1 % wrong steps back");
            check(inside * 1000 <= lines, "ROM: at most 0.1 % of the lines from inside an instruction");
        } else {
            check(wrong == 0 && inside == 0, "ROM, every start known: exact");
        }
    }
}

// In the //e enhanced ROM, stepping back from $C207 must not land on $C206,
// the operand of $C205's LDA $28 (a plain vote does).
void testRomRegression()
{
    RomTruth t;
    if (!loadRom("roms/apple2e.rom", t)) return;
    const DisasmView view{t.mem.data(), Cpu6502Set::Ncr65C02, nullptr};
    if (t.mem[0xC205] == 0xA5 && t.mem[0xC206] == 0x28)
        check(pom2::disasmPrevious(view, 0xC207) == 0xC205, "//e ROM $C207: back to $C205's LDA, not into it");
}

void testNavigationBeforeRedraw()
{
    std::vector<uint8_t> mem(0x10000, 0xEA);
    const DisasmView view{mem.data(), Cpu6502Set::Nmos6502, nullptr};
    DisasmWalk walk;
    walk.anchorAt(view, 0x0C01);
    std::vector<DisasmLine> lines;
    walk.layout(view, 4, 10, lines);
    mem[0x0BFF] = 0x85;
    mem[0x0C00] = 0x59; // the previously cached NOP now looks like EOR abs,Y
    check(walk.neighbour(view, 0x0C01, -1) == 0x0BFF, "Up after STA patch");
    walk.scroll(view, -1);
    check(walk.anchor() == 0x0BFF, "wheel up after STA patch");
    walk.scroll(view, std::numeric_limits<int>::min());
    walk.scroll(view, std::numeric_limits<int>::max());
    check(walk.anchor() == 0x0BFF, "ignore impossible scroll deltas");
}

// Go to $0C00, the operand of $0BFF's STA $58, draws two `.BYTE` lines; "from
// here", a new Go to, or an STA $59 assembled at $0BFF must turn them back
// into an instruction.
void testDisassembleFromHere()
{
    std::vector<uint8_t> mem(0x10000, 0xEA);
    const uint8_t code[] = {0x85,0x55, 0xC8, 0x84,0x8B, 0xBD,0x10,0x12, 0x85,0x5A, 0xBD,0x14,0x12,
                            0x85,0x5B, 0xA0,0x00, 0xB1,0x5A, 0x85,0x58, 0xC8, 0xB1,0x5A, 0x85,0x59,
                            0xC8, 0x84,0x8C, 0xBD,0xE0,0x13, 0x85,0x5E};
    std::copy(std::begin(code), std::end(code), mem.begin() + 0x0BEC);
    const DisasmView view{mem.data(), Cpu6502Set::Nmos6502, nullptr};
    std::vector<DisasmLine> lines;
    const auto at = [&](uint16_t addr) {
        for (const DisasmLine& l : lines) if (l.addr == addr) return l;
        return DisasmLine{addr, 0, false};
    };
    const auto misread = [&] {
        DisasmWalk walk;
        walk.anchorAt(view, 0x0C00);
        walk.layout(view, 9, 20, lines);
        check(at(0x0BFF).data && at(0x0BFF).length == 1, "Go to an operand: the byte above is data");
        return walk;
    };
    const auto healed = [&](const char* what) {
        check(at(0x0BFF).length == 2 && !at(0x0BFF).data && at(0x0C00).length == 0 &&
              at(0x0C01).length == 1 && at(0x0C02).length == 2 &&
              contiguous(mem, Cpu6502Set::Nmos6502, lines), what);
    };
    {   // "Disassemble from here" on the .BYTE line: the anchor it swallows moves up.
        DisasmWalk walk = misread();
        const auto first = lines.front().addr;
        walk.disassembleAt(view, 0x0BFF);
        check(walk.anchor() == 0x0BFF, "from here: the anchor is the line that holds it");
        walk.layout(view, 8, 20, lines);
        healed("from here: STA zp is back, INY follows");
        check(lines.front().addr == first, "from here: the lines above are untouched");
        std::vector<DisasmLine> back;
        walk.scroll(view, 30); walk.scroll(view, -30);
        walk.layout(view, 8, 20, back);
        check(sameLines(lines, back), "from here: kept through a scroll");
    }
    {   // An instruction assembled there, or Go to it.
        DisasmWalk walk = misread();
        mem[0x0C00] = 0x59;
        walk.anchorAt(view, 0x0BFF);
        walk.layout(view, 8, 20, lines);
        healed("the anchor put on a .BYTE line reads it again");
    }
    {   // A Known start inside: Go to respects it, the user's word does not.
        const pom2::DisasmEvidence known = [](uint16_t a) {
            return a == 0x0C00 ? pom2::StartEvidence::Known : pom2::StartEvidence::None;
        };
        const DisasmView marked{mem.data(), Cpu6502Set::Nmos6502, &known};
        DisasmWalk walk;
        walk.anchorAt(marked, 0x0C00);
        walk.layout(marked, 9, 20, lines);
        walk.anchorAt(marked, 0x0BFF);
        walk.layout(marked, 8, 20, lines);
        check(at(0x0BFF).data && at(0x0C00).length != 0, "Go to: a Known start still cuts the line");
        walk.disassembleAt(marked, 0x0BFF);
        walk.layout(marked, 8, 20, lines);
        healed("from here wins over a Known start");
    }
    {   // Go to the line the anchor already stands on (a small scroll put it
        // there) reads it again too; the scroll itself does not.
        mem[0x0C00] = 0x58;
        DisasmWalk walk;
        walk.anchorAt(view, 0x0C00);
        walk.layout(view, 9, 20, lines);
        walk.scroll(view, -1);
        walk.anchorAt(view, 0x0BFF);
        walk.layout(view, 8, 20, lines);
        check(walk.anchor() == 0x0BFF && at(0x0BFF).data, "a scroll keeps the .BYTE line");
        walk.anchorAt(view, 0x0BFF, /*readAgain=*/true);
        walk.layout(view, 8, 20, lines);
        healed("Go to the anchor's own .BYTE line reads it again");
    }
    {   // Code, RTS, a table: going up to the Known RTS from inside the table
        // never swallows it, even when a long run ends just before.
        std::vector<uint8_t> prog(0x10000, 0xEA);
        prog[0x0304] = 0x60;
        for (int a = 0x0305; a < 0x0340; ++a) prog[a] = a < 0x0307 ? 0x02 : 0x00;
        const pom2::DisasmEvidence known = [](uint16_t a) {
            return a == 0x0304 ? pom2::StartEvidence::Known : pom2::StartEvidence::None;
        };
        const DisasmView marked{prog.data(), Cpu6502Set::Nmos6502, &known};
        for (uint16_t from = 0x0305; from < 0x0310; ++from) {
            DisasmWalk walk;
            walk.anchorAt(marked, from);
            walk.layout(marked, 14, 20, lines);
            check(at(0x0304).length == 1 && contiguous(prog, Cpu6502Set::Nmos6502, lines),
                  "going up: a Known start is never inside a data line");
        }
    }
    {   // A longer instruction swallows kept lines and rejoins them; an
        // address outside the walk starts a new one.
        DisasmWalk walk;
        walk.anchorAt(view, 0x3000);
        walk.layout(view, 3, 12, lines);
        mem[0x3002] = 0x20;                              // NOPs, then JSR $EAEA
        walk.disassembleAt(view, 0x3002);
        walk.layout(view, 3, 12, lines);
        check(walk.anchor() == 0x3000 && at(0x3002).length == 3 && at(0x3005).length == 1 &&
              contiguous(mem, Cpu6502Set::Nmos6502, lines), "from here: below the anchor, rejoined");
        walk.disassembleAt(view, 0x5000);
        check(walk.anchor() == 0x5000, "from here outside the walk: a new one");
    }
}

int main()
{
    testDisassembleFromHere();
    testNavigationBeforeRedraw();
    testWalk();
    testBeam();
    testFollowTarget();
    testStackReturns();
    testNoChainLands();
    testBytesChange();
    testWrap();
    testKnownStarts();
    testSyntheticProgram();
    testRomRegression();
    testRom("roms/apple2e.rom", Cpu6502Set::Ncr65C02, "//e enhanced");
    testRom("roms/apple2e_unenh.rom", Cpu6502Set::Nmos6502, "//e");
    testRom("roms/apple2p.rom", Cpu6502Set::Nmos6502, "][+");
    if (g_failures) return 1;
    std::puts("disasm_navigation: OK");
    return 0;
}
