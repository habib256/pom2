// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "DisasmListing.h"

namespace pom2 {
inline std::string operandInfo(const ListingFrame& f, uint16_t addr)
{
    const uint8_t op = f.memory[addr];
    const auto mode = describeOpcode6502(op, f.isa).mode;
    if (mode == AM_REL || mode == AM_ZPR) {
        if (addr != f.pc) return {};
        bool taken = true;
        if (mode == AM_ZPR) {
            const uint8_t zp = f.memory[uint16_t(addr + 1)];
            const bool set = (f.memory[zp] & (1 << ((op >> 4) & 7))) != 0;
            taken = set == bool(op & 0x80);
        } else if (op != 0x80) {
            constexpr uint8_t masks[] = {0x80, 0x40, 0x01, 0x02};
            taken = bool(f.p & masks[op >> 6]) == bool(op & 0x20);
        }
        if (!taken) return "not taken";
        const auto offset = f.memory[uint16_t(addr + (mode == AM_ZPR ? 2 : 1))];
        return offset & 0x80 ? "taken back" : "taken fwd";
    }
    uint16_t target;
    if (!effectiveOperand(f.memory, addr, f.isa, f.x, f.y, target)) return {};
    // The PC line's store / read-modify-write: the cell it will write.
    if (addr == f.pc && f.pcWrites)
        return writeCellNote(target, f.banks[target], f.memory[target], f.pcWriteBank, f.pcWriteReplaced);
    char info[8];
    std::snprintf(info, sizeof info, "%04X:%02X", target, f.memory[target]);
    return info;
}
} // namespace pom2
