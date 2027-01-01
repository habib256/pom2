// POM2 — GPL-3.0-or-later
#pragma once
#include "Debugger.h"
#include "Memory.h"

namespace pom2 {

/// Can this bank be CHOSEN for a debugger or loader write (the Assemble
/// tab's target, `--load lc2:D000:file`, POST /program/load's "bank")?
/// RAM a person names: main, auxN, lcN, auxNlcN (docs/debugger-banks.md).
inline bool loadableBank(DebugBank bank)
{
    return bank.kind == DebugBank::Main || bank.kind == DebugBank::Aux ||
           bank.kind == DebugBank::Language || bank.kind == DebugBank::AuxLanguage;
}

/// The physical RAM cell `at` names, whatever the machine maps there now:
/// `main` / `auxN` below $C000; `lc1` / `lc2` at $D000-$DFFF, and at
/// $E000-$FFFF the language card's ONE shared 8 KB (lc0 — a bank 1 or 2
/// named there reaches it too); `auxNlcN` the same on the //e's aux card.
/// Null — nothing to write — for any other bank or address, an aux bank on
/// a machine with no //e aux memory, a RamWorks bank the CPU has not
/// selected (only the selected one is in `aux`), or one that is not fitted.
/// A cell of the //e aux card goes through Memory::auxPhysical, so the
/// Premium SoftCard //e's own cells are honoured. Caller holds the lock.
inline uint8_t* physicalRamCell(Memory& mem, DebugAddress at)
{
    const DebugBank b = at.bank;
    const bool auxiliary = b.kind == DebugBank::Aux || b.kind == DebugBank::AuxLanguage;
    if (auxiliary) {
        if (!mem.isIIE() || mem.ramWorksBankAbsent()) return nullptr;
        const uint8_t selected = mem.ramWorksBanks() > 1 ? mem.ramWorksBank() : 0;
        if (b.index != selected) return nullptr;
    }
    switch (b.kind) {
    case DebugBank::Main:
        return at.addr < 0xC000 ? mem.mainRamData() + at.addr : nullptr;
    case DebugBank::Aux:
        return at.addr < 0xC000 ? &mem.auxPhysical(at.addr) : nullptr;
    case DebugBank::Language:
    case DebugBank::AuxLanguage: {
        if (at.addr < 0xD000) return nullptr;
        if (at.addr < 0xE000 && b.segment != 1 && b.segment != 2) return nullptr;
        // lcPhysical / auxPhysical layout: $C000-$CFFF is the $D000 bank 1.
        const auto p = static_cast<uint16_t>(at.addr < 0xE000 && b.segment == 1 ? at.addr - 0x1000 : at.addr);
        return b.kind == DebugBank::Language ? &mem.lcPhysical(p) : &mem.auxPhysical(p);
    }
    default:
        return nullptr;
    }
}

/// Write `count` bytes from `at` into the physical cells it names
/// (physicalRamCell), all or nothing: false, nothing written, when one of
/// them names no cell here. No bus cycle — no soft switch, no watch hit, no
/// card sees it — so a write-protected language card or bank 1 being mapped
/// does not stop it. The caller clears the rewind ring and marks the change
/// by hand, as every hand edit does. Caller holds the lock.
inline bool writePhysicalRam(Memory& mem, DebugAddress at, const uint8_t* bytes, size_t count)
{
    if (!bytes || !count || count > 0x10000u - at.addr || !loadableBank(at.bank)) return false;
    for (size_t i = 0; i < count; ++i)
        if (!physicalRamCell(mem, {static_cast<uint16_t>(at.addr + i), at.bank})) return false;
    for (size_t i = 0; i < count; ++i)
        *physicalRamCell(mem, {static_cast<uint16_t>(at.addr + i), at.bank}) = bytes[i];
    return true;
}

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
        if (bank.kind == DebugBank::Io || bank.kind == DebugBank::Ignored ||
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
