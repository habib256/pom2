// SPDX-License-Identifier: GPL-3.0-or-later
#include "SymbolStops.h"
#include <iterator>

namespace pom2 {

std::vector<SymbolStops::Key> SymbolStops::stopsOf(const Debugger& dbg)
{
    std::vector<Key> out;
    for (const auto& at : dbg.bankBreakpoints()) out.push_back({false, at});   // the unqualified ones too
    for (const auto& w : dbg.watchpoints()) out.push_back({true, {w.addr, w.bank}});
    return out;
}

void SymbolStops::observe(const std::vector<Key>& stops, const DebuggerSymbols& symbols)
{
    std::map<Key, Name> next;
    for (Key stop : stops) {
        stop.at = physicalCell(stop.at);
        const auto known = names_.find(stop);
        if (known != names_.end()) next.insert(*known);
        else if (symbols.size()) next[stop].label = symbols.labelAt(stop.at.addr, stop.at.bank);
    }
    names_ = std::move(next);
}

void SymbolStops::name(const Key& stop, std::string label, uint16_t offset)
{
    names_[{stop.memory, physicalCell(stop.at)}] = {std::move(label), offset};
}

void SymbolStops::retryUnnamed()
{
    for (auto it = names_.begin(); it != names_.end();)
        it = it->second.label.empty() ? names_.erase(it) : std::next(it);
}

const std::string* SymbolStops::labelOf(const Key& stop) const
{
    const auto it = names_.find({stop.memory, physicalCell(stop.at)});
    return it == names_.end() ? nullptr : &it->second.label;
}

bool SymbolStops::isHardware(const DebugAddress& at)
{
    switch (at.bank.kind) {
    case DebugBank::Rom: case DebugBank::Slot: case DebugBank::Io: return true;
    case DebugBank::Any: return at.addr >= 0xC000 && at.addr < 0xD000;
    default: return false;
    }
}

bool SymbolStops::locate(const Name& name, const DebugAddress& from,
                         const DebuggerSymbols& symbols, DebugAddress& out)
{
    if (name.label.empty()) return false;
    const auto it = symbols.names().find(name.label);
    if (it == symbols.names().end() || it->second.addr + name.offset > 0xFFFF) return false;
    DebugAddress at = it->second;
    at.addr = static_cast<uint16_t>(at.addr + name.offset);
    // The bank is the stop's own unless the symbol file names one; a stop in
    // every bank stays so. Code that moved to where that bank has no cell
    // (main: to $D000) is followed in every bank.
    if (from.bank.kind == DebugBank::Any) at.bank = {};
    else if (at.bank.kind == DebugBank::Any && namesCell({at.addr, from.bank})) at.bank = from.bank;
    if (!namesCell(at)) return false;
    out = physicalCell(at);
    return true;
}

SymbolStops::Counts SymbolStops::apply(Debugger& dbg, const M6502& cpu,
                                       const DebuggerSymbols& symbols)
{
    struct Stop {
        Key key;
        Name name;
        int access = Debugger::None;
        bool conditional = false;
        Debugger::Condition condition;
        Debugger::Gate gate;
    };
    observe(stopsOf(dbg), symbols);
    std::map<Key, int> accesses;
    for (const auto& w : dbg.watchpoints()) accesses[{true, {w.addr, w.bank}}] = w.access;

    Counts counts;
    std::vector<Stop> stops;
    for (const Key& key : stopsOf(dbg)) {
        Stop s;
        s.key = key;
        const auto named = names_.find(key);
        if (named != names_.end()) s.name = named->second;
        if (!isHardware(key.at) && !locate(s.name, key.at, symbols, s.key.at)) { ++counts.removed; continue; }
        const auto& gates = key.memory ? dbg.watchGates() : dbg.breakpointGates();
        const auto gate = gates.find(key.at);
        if (gate != gates.end()) s.gate = gate->second.gate;
        if (key.memory) s.access = accesses[key];
        else if (key.at.bank.kind == DebugBank::Any) {
            const auto c = dbg.conditions().find(key.at.addr);
            if ((s.conditional = c != dbg.conditions().end())) s.condition = c->second;
        } else {
            const auto c = dbg.bankConditions().find(key.at);
            if ((s.conditional = c != dbg.bankConditions().end())) s.condition = c->second;
        }
        // An expression holds the VALUES its symbols had when it was typed.
        if (s.conditional && s.condition.expression) {
            const std::string source = s.condition.expression->source();
            std::string error;
            if (!s.condition.compile(source, error, &symbols)) { ++counts.removed; continue; }
        }
        stops.push_back(std::move(s));
    }

    // All off, then all on: a stop may land where another one stood.
    dbg.clearBreakpoints();
    dbg.clearWatchpoints();
    names_.clear();
    for (const Stop& s : stops) {
        const DebugAddress& at = s.key.at;
        if (s.key.memory) {
            int access = s.access;
            for (const auto& w : dbg.watchpoints())
                if (DebugAddress{w.addr, w.bank} == at) access |= w.access;
            dbg.setWatchpoint(at.addr, static_cast<Debugger::Access>(access), at.bank);
            dbg.setWatchGate(at, s.gate);
        } else {
            dbg.addBreakpoint(at.addr, at.bank);
            if (s.conditional) dbg.setCondition(at, true, s.condition, cpu);
            dbg.setBreakpointGate(at, s.gate);
        }
        names_[s.key] = s.name;
        ++counts.kept;
    }
    return counts;
}

} // namespace pom2
