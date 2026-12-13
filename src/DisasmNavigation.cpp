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

#include "DisasmNavigation.h"

#include "Disassembler6502.h"

#include <array>

namespace pom2 {

namespace {

int lengthAt(const uint8_t* mem, uint16_t addr, Cpu6502Set set)
{
    int len = 1;
    (void)disassemble6502(mem, addr, len, set);
    return len < 1 ? 1 : len;
}

// How far back a chain may start. Sixteen bytes is five to sixteen
// instructions: enough for the chains to converge on real code, short enough
// that a scroll stays cheap (one decode per byte per start, per notch).
constexpr int kWindow = 16;

} // namespace

uint16_t disasmNext(const uint8_t* mem, uint16_t addr, Cpu6502Set set)
{
    return static_cast<uint16_t>(addr + lengthAt(mem, addr, set));
}

uint16_t disasmPrevious(const uint8_t* mem, uint16_t addr, Cpu6502Set set)
{
    // votes[k] counts the chains whose last instruction before `addr` starts
    // at addr - k (k = 1..3, the only lengths an instruction can have).
    std::array<int, 4> votes{};
    for (int back = kWindow; back >= 1; --back) {
        uint16_t cur  = static_cast<uint16_t>(addr - back);
        int      left = back;              // bytes between cur and addr
        int      prev = 0;                 // distance of the last start
        while (left > 0) {
            const int len = lengthAt(mem, cur, set);
            prev = left;
            left -= len;
            cur   = static_cast<uint16_t>(cur + len);
        }
        if (left == 0 && prev >= 1 && prev <= 3) ++votes[static_cast<std::size_t>(prev)];
    }
    int best = 0;
    for (int k = 1; k <= 3; ++k)
        if (votes[static_cast<std::size_t>(k)] > votes[static_cast<std::size_t>(best)]) best = k;
    return static_cast<uint16_t>(addr - (best == 0 ? 1 : best));
}

uint16_t disasmStep(const uint8_t* mem, uint16_t addr, int count, Cpu6502Set set)
{
    for (; count > 0; --count) addr = disasmNext(mem, addr, set);
    for (; count < 0; ++count) addr = disasmPrevious(mem, addr, set);
    return addr;
}

bool disasmFollowTarget(const uint8_t* mem, uint16_t addr, Cpu6502Set set, uint16_t& target)
{
    const int len = lengthAt(mem, addr, set);
    const uint8_t op = mem[addr];
    const uint8_t b1 = mem[static_cast<uint16_t>(addr + 1)];
    const uint8_t b2 = mem[static_cast<uint16_t>(addr + 2)];
    // Bxx: $10 $30 … $F0; BRA ($80) exists from the 65C02 on.
    const bool branch = (op & 0x1F) == 0x10 || (op == 0x80 && set != Cpu6502Set::Nmos6502);
    if (len == 3 && (op & 0x0F) == 0x0F && set == Cpu6502Set::Superset65C02)
        target = static_cast<uint16_t>(addr + 3 + static_cast<int8_t>(b2));   // BBR / BBS
    else if (len == 3)
        target = static_cast<uint16_t>(b1 | (b2 << 8));
    else if (len == 2 && branch)
        target = static_cast<uint16_t>(addr + 2 + static_cast<int8_t>(b1));
    else
        return false;
    return true;
}

uint16_t disasmReturnTarget(const uint8_t* mem, uint8_t sp, bool interruptReturn)
{
    // RTI pulls P before PC. RTS pulls PC and then increments it.
    const uint8_t lowSlot = static_cast<uint8_t>(sp + (interruptReturn ? 2 : 1));
    const uint8_t highSlot = static_cast<uint8_t>(lowSlot + 1);
    const uint16_t address = mem[0x0100 + lowSlot] | (mem[0x0100 + highSlot] << 8);
    return interruptReturn ? address : static_cast<uint16_t>(address + 1);
}

bool effectiveOperand(const uint8_t* mem, uint16_t pc, Cpu6502Set isa,
                      uint8_t x, uint8_t y, uint16_t& target)
{
    const auto mode = describeOpcode6502(mem[pc], isa).mode;
    const uint8_t lo = mem[uint16_t(pc + 1)];
    const uint16_t base = uint16_t(lo | (mem[uint16_t(pc + 2)] << 8));
    switch (mode) {
    case AM_ZP:  target = lo; break;
    case AM_ZPX: target = uint8_t(lo + x); break;
    case AM_ZPY: target = uint8_t(lo + y); break;
    case AM_ABS: target = base; break;
    case AM_ABX: target = uint16_t(base + x); break;
    case AM_ABY: target = uint16_t(base + y); break;
    case AM_IZX: case AM_IZY: case AM_IZP: {
        const uint8_t zp = mode == AM_IZX ? uint8_t(lo + x) : lo;
        const int pointer = mem[zp] | (mem[uint8_t(zp + 1)] << 8);
        target = uint16_t(pointer + (mode == AM_IZY ? y : 0));
        break;
    }
    case AM_IND: case AM_IAX: {
        const uint16_t pointer = mode == AM_IAX ? uint16_t(base + x) : base;
        // NMOS indirect JMP wraps the high-byte fetch within the page.
        const uint16_t next = isa == Cpu6502Set::Nmos6502 && (pointer & 255) == 255
            ? uint16_t(pointer - 255) : uint16_t(pointer + 1);
        target = uint16_t(mem[pointer] | (mem[next] << 8));
        break;
    }
    default: return false;
    }
    return true;
}

} // namespace pom2
