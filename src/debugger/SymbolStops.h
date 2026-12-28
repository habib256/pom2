// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Debugger.h"
#include "DebuggerSymbols.h"
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace pom2 {

/// Which label each breakpoint stands on, so that it follows the program from
/// one build to the next ("Restart when a disk is rebuilt"). Addresses move at
/// nearly every build, and a breakpoint left at its old one stops between an
/// opcode and its operand, or never.
///
/// The label is noted while the symbols of the build it was set in are still
/// loaded: the symbol file may be read again well before the restart.
/// UI thread only; `apply` also needs the machine lock.
class SymbolStops {
public:
    struct Key {
        bool memory = false;          ///< BPMR / BPMW, else a breakpoint on the PC
        DebugAddress at;
        bool operator<(const Key& b) const {
            return memory != b.memory ? memory < b.memory : at < b.at;
        }
    };
    struct Counts { std::size_t kept = 0, removed = 0; };

    static std::vector<Key> stopsOf(const Debugger& dbg);

    /// Note the label of every stop not seen before, and forget those that
    /// are gone. Does nothing without symbols: there is no label to miss yet.
    void observe(const std::vector<Key>& stops, const DebuggerSymbols& symbols);
    /// The user named this one: `label`, or `offset` bytes into a range that
    /// starts at it.
    void name(const Key& stop, std::string label, uint16_t offset = 0);
    /// A symbol file was ADDED: stops that had no label may have one in it.
    void retryUnnamed();
    void clear() { names_.clear(); }
    /// The label the stop follows: "" when it has none, null when not noted.
    const std::string* labelOf(const Key& stop) const;

    /// Put every stop where `symbols`, the new build's, has its label, with
    /// its conditions and its on/off state. REMOVED: a stop without a label,
    /// one whose label is gone, one whose condition names a symbol that is
    /// gone. Kept in place: a stop on the hardware (isHardware).
    Counts apply(Debugger& dbg, const M6502& cpu, const DebuggerSymbols& symbols);

    /// I/O, slot ROM and named ROM banks: no build moves these. An unqualified
    /// address from $D000 up is not one, it may be language card RAM.
    static bool isHardware(const DebugAddress& at);

private:
    struct Name { std::string label; uint16_t offset = 0; };
    static bool locate(const Name& name, const DebugAddress& from,
                       const DebuggerSymbols& symbols, DebugAddress& out);
    std::map<Key, Name> names_;
};

} // namespace pom2
