// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "DebuggerSymbols.h"

namespace pom2 {
struct StopInput {
    DebugAddress location;
    std::string typedLabel;
    uint16_t last = 0;
    bool range = false;
    bool resolved = false;
};

inline StopInput parseStopInput(const DebuggerSymbols& symbols, const std::string& entry, bool memory)
{
    StopInput out;
    // A symbol can itself contain two dots, also after a bank prefix.
    if (symbols.resolveLocation(entry, out.location, &out.typedLabel)) {
        out.resolved = true;
        return out;
    }
    const auto split = entry.find("..");
    if (split == std::string::npos) return out;
    out.range = true;
    if (!memory || !symbols.resolveLocation(entry.substr(0, split), out.location, &out.typedLabel))
        return out;
    DebugAddress end;
    if (!symbols.resolveLocation(entry.substr(split + 2), end)) return out;
    // An unqualified end inherits the starting bank. A banked label
    // must designate the cell the command will actually watch.
    if (end.bank.kind != DebugBank::Any &&
        physicalCell(end) != physicalCell({end.addr, out.location.bank})) return out;
    out.last = end.addr;
    out.resolved = true;
    return out;
}
} // namespace pom2
