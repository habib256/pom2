// SPDX-License-Identifier: GPL-3.0-or-later
//
// DebuggerMemoryRow — the Debugger's "Memory" row: which bank the CPU READS
// and which one it WRITES, region by region. It used to name the read bank
// only, at $0200, $0400 and $2000 whatever the switches; with RAMRD and RAMWRT
// apart the row said nothing of where a store lands (Grouik, 2026-12-31).
//
// $0200 stands for the RAM RAMRD / RAMWRT govern, $0200-$BFFF. The display
// pages leave it only under 80STORE, when PAGE2 picks their bank instead:
// $0400-$07FF, and $2000-$3FFF too with HIRES on. They are named only then.
// [B] Sather, Understanding the Apple IIe, p. 5-25: the rule of
// Memory::iieReadFromAux / iieWriteToAux, whose answer this reads.

#ifndef POM2_DEBUGGER_MEMORY_ROW_H
#define POM2_DEBUGGER_MEMORY_ROW_H

#include "DebugAddress.h"
#include "Memory.h"

#include <string>
#include <vector>

namespace pom2 {

/// The banks behind each region, copied under the state lock.
struct MemoryRow {
    struct Banks {
        DebugBank read, write;
        bool operator==(const Banks& o) const { return read == o.read && write == o.write; }
    };
    Banks ram, zeroPage, text, hires, d000, e000;
    DebugBank c300;
};

inline MemoryRow readMemoryRow(const Memory& mem)
{
    const auto at = [&](uint16_t a) { return MemoryRow::Banks{mem.debugBank(a), mem.debugBank(a, true)}; };
    // $2001, not $2000: that one byte can be the Premium SoftCard's status.
    return {at(0x0200), at(0x0000), at(0x0400), at(0x2001), at(0xD000), at(0xE000), mem.debugBank(0xC300)};
}

/// One piece of the row; `paged`: not plain main RAM, ROM or I/O. A region
/// READ as `--` (a RamWorks bank that is not installed) is paged too; a
/// write-protected language card (`R rom0 W --`) is the machine at rest.
struct MemoryRowToken {
    std::string text;
    bool paged = false;
};

inline std::vector<MemoryRowToken> memoryRowTokens(const MemoryRow& row)
{
    const auto paged = [](DebugBank b) {
        return b.kind != DebugBank::Main && b.kind != DebugBank::Rom && b.kind != DebugBank::Io &&
               b.kind != DebugBank::Ignored;
    };
    const auto name = [](DebugBank b) { return b.kind == DebugBank::Ignored ? std::string("--") : b.text(); };
    std::vector<MemoryRowToken> out;
    const auto both = [&](const char* region, const MemoryRow::Banks& b) {
        out.push_back({std::string(region) + " R " + name(b.read) + " W " + name(b.write) + "  ",
                       paged(b.read) || paged(b.write) || b.read.kind == DebugBank::Ignored});
    };
    const auto one = [&](const char* region, DebugBank b) {
        out.push_back({std::string(region) + " " + name(b) + "  ", paged(b) || b.kind == DebugBank::Ignored});
    };
    both("RAM", row.ram);
    one("ZP", row.zeroPage.read);          // ALTZP moves reads and writes together
    one("$C300", row.c300);
    both("$D000", row.d000);
    both("$E000", row.e000);
    if (!(row.text == row.ram))  both("$0400", row.text);
    if (!(row.hires == row.ram)) both("$2000", row.hires);
    return out;
}

} // namespace pom2

#endif // POM2_DEBUGGER_MEMORY_ROW_H
