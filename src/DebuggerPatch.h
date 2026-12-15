// POM2 — GPL-3.0-or-later
#pragma once
#include "Debugger.h"
#include "Memory.h"

namespace pom2 {
// Caller holds the state lock. The assembler edits the instruction the
// CPU fetches. The hex editor retains its RAMWRT semantics below $C000.
inline bool patchAssembler(Debugger& dbg, Memory& mem, uint16_t addr,
                              const uint8_t* bytes, size_t count, const DebugBank* expected, bool allowRom = false)
{
    if (!bytes || !count || count > 0x10000u - addr) return false;
    const auto first = mem.debugBank(addr);
    if (first.kind == DebugBank::Rom || first.kind == DebugBank::Slot) {
        if (!allowRom) return false;
        for (size_t i = 0; expected && i < count; ++i)
            if (expected[i] != first) return false;
        return mem.patchDebugRom(addr, bytes, count, first);
    }
    if (addr < 0xD000 && addr + count > 0xC000) return false;
    // Validate every byte first, including across a bank seam.
    for (size_t i = 0; i < count; ++i) {
        const auto bank = mem.debugBank(uint16_t(addr + i));
        if (expected && bank != expected[i]) return false;
        if (bank.kind == DebugBank::Io ||
            (bank.kind == DebugBank::Aux && mem.ramWorksBankAbsent())) return false;
    }
    if (addr >= 0xD000) return mem.patchLanguageCard(addr, bytes, count);
    for (size_t i = 0; i < count; ++i) {
        const auto a = uint16_t(addr + i);
        const auto bank = mem.debugBank(a);
        if (bank == mem.debugBank(a, true)) dbg.patchMemory(mem, a, bytes + i, 1);
        else if (bank.kind == DebugBank::Main) mem.writeRamUnchecked(a, bytes[i]);
        else if (bank.kind == DebugBank::AuxA15) mem.auxPhysical(a ^ 0x8000) = bytes[i];
        else mem.auxDataMutable()[a] = bytes[i];
    }
    return true;
}
}
