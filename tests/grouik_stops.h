// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>

inline int grouikStops()
{
    using namespace pom2;
    EmulationController ctrl;
    auto& dbg = ctrl.debugger();
    int id = 48, failures = 0;
    const auto checkCase = [&](bool ok, const std::string& scenario) {
        std::printf("%03d %s %s\n", ++id, ok ? "PASS" : "FAIL", scenario.c_str());
        failures += !ok;
        debugger::clearStops(ctrl);
    };
    const auto accessAt = [&](DebugAddress at) {
        for (auto w : dbg.watchpoints())
            if (DebugAddress{w.addr, w.bank} == physicalCell(at)) return w.access;
        return Debugger::None;
    };
    const DebugAddress starts[] = {
        {0xfffe, {}}, {0xbffe, {DebugBank::Main}}, {0x2000, {DebugBank::Aux, 2}},
        {0xdfff, {DebugBank::Language, 0, 1}}, {0xdfff, {DebugBank::AuxLanguage, 1, 2}},
        {0x4fff, {DebugBank::AuxA15, 1}}
    };
    for (auto start : starts)
    for (auto old : {Debugger::Read, Debugger::Write})
    for (bool disabled : {false, true}) {
        auto end = start;
        ++end.addr;
        const auto add = old == Debugger::Read ? Debugger::Write : Debugger::Read;
        dbg.setWatchpoint(start.addr, old, start.bank);
        Debugger::Gate gate;
        gate.ignore = 3;
        gate.disabled = disabled;
        dbg.setWatchGate(start, gate);
        const bool added = debugger::watchRange(ctrl, start, end.addr, add);
        const auto it = dbg.watchGates().find(physicalCell(start));
        checkCase(added && dbg.watchpoints().size() == 2 && accessAt(start) == add &&
                  accessAt(end) == add && it != dbg.watchGates().end() && !it->second.gate.disabled &&
                  it->second.gate.ignore == 3, start.text() + (add == Debugger::Read ? " +R" : " +W") +
                  (disabled ? " disabled" : " enabled"));
    }
    struct Invalid { DebugAddress start; uint16_t last; int access; };
    const Invalid invalid[] = {
        {{512, {}}, 513, 256}, {{512, {}}, 513, 257}, {{512, {}}, 513, -255},
        {{512, {}}, 513, 259}, {{512, {}}, 513, 4}, {{512, {}}, 511, 1},
        {{0xbfff, {DebugBank::Main}}, 0xc000, 1}, {{0xbfff, {DebugBank::AuxA15}}, 0xc000, 1}
    };
    for (auto [start, last, access] : invalid) {
        dbg.setWatchpoint(start.addr, Debugger::Write, start.bank);
        checkCase(!debugger::watchRange(ctrl, start, last, access) && dbg.watchpoints().size() == 1 &&
                  accessAt(start) == Debugger::Write, "reject " + start.text() + " access " + std::to_string(access));
    }

    DebuggerSymbols before, after;
    std::string error;
    if (!before.load("0810 LOOP\n", error) || !after.load("0920 LOOP\n", error)) return 1;
    const auto relocate = [&](SymbolStops& stops) {
        auto state = ctrl.lockState();
        return stops.apply(dbg, state.cpu(), after);
    };
    for (DebugBank bank : {DebugBank{}, DebugBank{DebugBank::Main}, DebugBank{DebugBank::Aux, 1}})
    for (int kind = 0; kind <= 3; ++kind) {
        SymbolStops stops;
        const DebugAddress from{0x810, bank}, to{0x920, bank};
        debugger::addStop(ctrl, from, kind);
        dbg.setDisabled(from, kind != 0, true);
        stops.observe(SymbolStops::stopsOf(dbg), before);
        const auto counts = relocate(stops);
        const auto& gates = kind ? dbg.watchGates() : dbg.breakpointGates();
        const bool moved = kind ? accessAt(to) == kind && !accessAt(from)
                                : dbg.hasBreakpoint(to.addr, bank) && !dbg.hasBreakpoint(from.addr, bank);
        checkCase(counts.kept == 1 && !counts.removed && moved && gates.count(to) &&
                  gates.at(to).gate.disabled, "move " + from.text() + " kind " + std::to_string(kind));
    }
    for (auto alias : {DebugAddress{0xe001, {DebugBank::Language, 0, 2}}, starts[5]})
    for (bool memory : {false, true}) {
        SymbolStops stops;
        SymbolStops::Key key{memory, alias};
        stops.name(key, "LOOP");
        stops.observe({key}, before);
        const auto* label = stops.labelOf(key);
        const auto* cell = stops.labelOf({memory, physicalCell(alias)});
        checkCase(label && *label == "LOOP" && cell == label, alias.text() + (memory ? " BPM" : " BP"));
    }
    for (int kind = 0; kind <= 3; ++kind) {
        SymbolStops stops;
        debugger::addStop(ctrl, {0xc054, {}}, kind);
        debugger::addStop(ctrl, {0x0813, {}}, kind);
        stops.observe(SymbolStops::stopsOf(dbg), before);
        const auto counts = relocate(stops);
        checkCase(counts.kept == 1 && counts.removed == 1 &&
                  (kind ? accessAt({0xc054, {}}) == kind && !accessAt({0x813, {}})
                        : dbg.hasBreakpoint(0xc054) && !dbg.hasBreakpoint(0x813)),
                  "hardware and unnamed kind " + std::to_string(kind));
    }
    return failures || id != 100;
}
