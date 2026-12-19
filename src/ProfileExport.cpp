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

// ProfileExport — see the header.

#include "ProfileExport.h"

#include "DebugAddress.h"

#include <cstdio>
#include <locale>
#include <map>
#include <sstream>

namespace pom2 {

namespace {

// $0000-$BFFF RAM, $C000-$CFFF I/O and slot ROM, $D000-$FFFF ROM / language
// card. A label never names code in another region, nor code more than
// kLabelReach above it: RAM holds the program AND, far above it, DOS and
// its RWTS, which a lone `MAIN = $0800` swallowed (bug hunt round 2).
int regionOf(uint16_t a) { return a < 0xC000 ? 0 : a < 0xD000 ? 1 : 2; }
constexpr int kLabelReach = 0x1000;

// Every label keyed by the physical cell it names (DebugAddress.h
// physicalCell), as the Debugger's own lookup does (DebuggerSymbols::label):
// under the Premium SoftCard //e's A15 flip `aux0:$8100` and
// `aux0a15:$0100` are one cell, whichever way the file spells it. The name
// is the one DebuggerSymbols gives that cell, so when two labels name it the
// first in the file wins there too. A bank-free label is its own cell.
using CellLabels = std::map<DebugAddress, std::string>;
CellLabels labelsByCell(const DebuggerSymbols& symbols)
{
    CellLabels cells;
    for (const auto& label : symbols.labels()) {
        const DebugAddress cell = physicalCell(label.first);
        // No name while "Show loaded symbols" is off (label() is empty): the
        // page fallback then, not one nameless `fn=` holding every routine.
        if (cells.count(cell)) continue;
        std::string name = symbols.label(cell.addr, cell.bank);
        if (!name.empty()) cells.emplace(cell, std::move(name));
    }
    return cells;
}

// The routine an address belongs to: the nearest label at or below it, in
// the same memory region, among the labels of the cell it reaches and the
// bank-free ones at the address as fetched (the cell's bank on a tie). Both
// are measured in their own address space: a flipped PC at `$0123` is aux
// `$8123`, so `aux0:$8100` is $23 below it, and a bank-free `$0100` the same.
// Without the region a program's last symbol swallowed every Monitor and
// Applesoft address above it (bug hunt 2026-11-19); with no label in reach
// the page names it.
std::string routineOf(const CellLabels* labels, uint16_t pc, DebugBank bank)
{
    if (labels) {
        const DebugAddress cell = physicalCell({ pc, bank });
        const std::string* best = nullptr;
        int bestDistance = kLabelReach;
        for (const DebugAddress from : { cell, DebugAddress{ pc, DebugBank{} } }) {
            // Labels are ordered by address, then bank: walk down from the
            // address. Past every bank there: the last kind, the largest index.
            auto it = labels->upper_bound(DebugAddress{ from.addr, DebugBank{ DebugBank::AuxA15, 255, 255 } });
            while (it != labels->begin()) {
                --it;
                if (regionOf(it->first.addr) != regionOf(from.addr)) break;   // below the region
                const int distance = from.addr - it->first.addr;
                if (distance >= kLabelReach) break;                          // out of reach
                if (it->first.bank == from.bank) {
                    if (distance < bestDistance) {
                        bestDistance = distance;
                        best = &it->second;
                    }
                    break;
                }
            }
        }
        if (best) return *best;
    }
    char page[16];
    std::snprintf(page, sizeof page, "page $%02X", pc >> 8);
    return page;
}

} // namespace

std::string callgrindProfile(const std::vector<Debugger::ProfileEntry>& entries,
                             const DebuggerSymbols* symbols, const std::string& command)
{
    // bank → routine → address → (cycles, visits); std::map keeps every
    // level in a stable order, so the same profile writes the same file.
    struct Cost { uint64_t cycles = 0, visits = 0; };
    std::map<std::string, std::map<std::string, std::map<uint16_t, Cost>>> tree;
    uint64_t totalCycles = 0, totalVisits = 0;
    const CellLabels cells = symbols ? labelsByCell(*symbols) : CellLabels{};
    for (const auto& e : entries) {
        if (!e.visits) continue;
        Cost& c = tree[e.bank.text()][routineOf(symbols ? &cells : nullptr, e.pc, e.bank)][e.pc];
        c.cycles += e.cycles;
        c.visits += e.visits;
        totalCycles += e.cycles;
        totalVisits += e.visits;
    }

    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "# callgrind format\n"
      << "version: 1\n"
      << "creator: POM2\n"
      << "cmd: ";
    if (command.empty()) o << "Apple II";
    // The command is a single header field, even when a path has newlines.
    for (std::size_t i = 0; i < command.size(); ++i) {
        const char c = command[i];
        if (c == '\r' && i + 1 < command.size() && command[i + 1] == '\n') continue;
        o << (c == '\r' || c == '\n' || c == '\0' ? ' ' : c);
    }
    o << "\npositions: instr\n"
      << "events: Cycles Visits\n"
      << "summary: " << totalCycles << ' ' << totalVisits << "\n\n";
    for (const auto& [bank, routines] : tree) {
        o << "ob=" << bank << "\n" << "fl=" << bank << "\n";
        for (const auto& [routine, addresses] : routines) {
            o << "fn=" << routine << "\n";
            for (const auto& [pc, c] : addresses) {
                char line[64];
                std::snprintf(line, sizeof line, "0x%04X %llu %llu\n", pc,
                              static_cast<unsigned long long>(c.cycles),
                              static_cast<unsigned long long>(c.visits));
                o << line;
            }
        }
        o << "\n";
    }
    o << "totals: " << totalCycles << ' ' << totalVisits << "\n";
    return o.str();
}

} // namespace pom2
