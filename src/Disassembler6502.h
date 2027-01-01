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

// Disassembler6502 — stateless single-instruction 6502 disassembler for the
// debug console: "LDA #$42", "JMP $FF00", "BNE $0312", plus the length.

#ifndef DISASSEMBLER6502_H
#define DISASSEMBLER6502_H

#include "Opcode6502.h"

#include <cstdint>
#include <string>

namespace pom2 {

/// Disassemble the instruction at `mem[pc]`. `mem` must point to a contiguous
/// 64 KB region (operand fetches wrap at $FFFF). `instrLen` gets its length
/// in bytes (1/2/3). `cmos` decodes the 65C02 (Rockwell/WDC) extensions
/// (STZ/BRA/PHX/…, the 3-byte BBR/BBS) instead of "???": pass the live CPU
/// mode, or the Disasm panel desyncs on 65C02 code.
std::string disassemble6502(const uint8_t* mem, uint16_t pc, int& instrLen,
                            bool cmos = false);
/// Same, decoding the instruction set `set` — the debugger passes
/// `M6502::instructionSet()`, so an NCR65C02's $x7/$xF/$CB/$DB come out as
/// the one-byte NOPs the core executes, not Rockwell/WDC instructions.
std::string disassemble6502(const uint8_t* mem, uint16_t pc, int& instrLen,
                            Cpu6502Set set);

} // namespace pom2

#endif // DISASSEMBLER6502_H
