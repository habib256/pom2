// SPDX-License-Identifier: GPL-3.0-or-later
// Breakpoints that follow their labels from one build to the next
// (SymbolStops.h). Included by debugger_edits_test.cpp.
#pragma once
#include "debugger/SymbolStops.h"
#include <cstdio>
#include <string>

inline int symbolStopsCases()
{
    using namespace pom2;
    using Key = SymbolStops::Key;
#define STOP_CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "symbol stops, line %d: %s\n", __LINE__, #expr); return 1; } } while (false)
    EmulationController ctrl;
    auto state = ctrl.lockState();
    Debugger& dbg = ctrl.debugger();
    const M6502& cpu = state.cpu();
    std::string error;
    DebuggerSymbols before, after, none;
    STOP_CHECK(before.load("0810 MAIN\n0900 GONE\n0A00 PLAY\n0300 TABLE\n0B00 COND\n0C00 LOST\nBC00 HIGH\n", error));
    // PLAY lands where MAIN was, and an unrelated label on the unlabelled $0813.
    STOP_CHECK(after.load("0820 MAIN\n0810 PLAY\n0813 OTHER\n0340 TABLE\n0B10 COND\n0C10 LOST2\nD100 HIGH\n", error));
    const DebugBank main{DebugBank::Main};

    SymbolStops stops;
    const auto compile = [&](const char* text) {
        Debugger::Condition c;
        return c.compile(text, error, &before) ? c : Debugger::Condition{};
    };
    dbg.addBreakpoint(0x0810);                               // MAIN, every bank
    dbg.setDisabled({0x0810, {}}, false, true);
    dbg.addBreakpoint(0x0A00, main);                         // PLAY, in main RAM
    dbg.addBreakpoint(0xBC00, main);                         // HIGH
    dbg.addBreakpoint(0x0813);                               // no label
    dbg.addBreakpoint(0x0900);                               // its label goes
    dbg.addConditionalBreakpoint(0x0B00, compile("[TABLE] == 5"), cpu);
    dbg.addConditionalBreakpoint(0x0C00, compile("X == 1"), cpu);
    STOP_CHECK(dbg.setWatchRange(0x0300, 0x0302, Debugger::Write));
    dbg.setWatchpoint(0xC054, Debugger::Write);              // a soft switch
    Debugger::Gate gate;
    gate.valueOn = true; gate.value = 5; gate.ignore = 2;
    dbg.setWatchGate({0x0300, {}}, gate);
    for (uint16_t i = 0; i < 3; ++i) stops.name({true, {static_cast<uint16_t>(0x0300 + i), {}}}, "TABLE", i);

    // Without symbols nothing is noted; hidden labels count all the same.
    stops.observe(SymbolStops::stopsOf(dbg), none);
    STOP_CHECK(!stops.labelOf(Key{false, {0x0810, {}}}));
    before.visible = false;
    stops.observe(SymbolStops::stopsOf(dbg), before);
    STOP_CHECK(*stops.labelOf(Key{false, {0x0810, {}}}) == "MAIN");
    // The file read again before the restart changes no label already noted.
    stops.observe(SymbolStops::stopsOf(dbg), after);
    STOP_CHECK(*stops.labelOf(Key{false, {0x0810, {}}}) == "MAIN");
    STOP_CHECK(stops.labelOf(Key{false, {0x0813, {}}})->empty());

    auto counts = stops.apply(dbg, cpu, after);
    STOP_CHECK(counts.removed == 3 && counts.kept == 8);     // $0813, GONE, LOST
    STOP_CHECK((dbg.breakpoints() == std::vector<uint16_t>{0x0820, 0x0B10, 0xD100}));
    STOP_CHECK((dbg.bankBreakpoints() == std::vector<DebugAddress>{{0x0810, main}, {0x0820, {}}, {0x0B10, {}}, {0xD100, {}}}));
    STOP_CHECK(dbg.breakpointGates().at({0x0820, {}}).gate.disabled);
    STOP_CHECK(!dbg.breakpointGates().at({0x0810, main}).gate.disabled);
    STOP_CHECK(dbg.conditions().size() == 1);
    STOP_CHECK(dbg.conditions().at(0x0B10).expression->resolved().find("832") != std::string::npos);   // $0340
    for (uint16_t i = 0; i < 3; ++i) STOP_CHECK(dbg.watchpointAt(static_cast<uint16_t>(0x0340 + i)) == Debugger::Write);
    STOP_CHECK(dbg.watchpointAt(0x0300) == Debugger::None && dbg.watchpointCount() == 4);
    STOP_CHECK(dbg.watchGates().at({0x0340, {}}).gate.ignore == 2);
    STOP_CHECK(dbg.watchpointAt(0xC054) == Debugger::Write);

    // The same build again moves nothing and loses nothing.
    counts = stops.apply(dbg, cpu, after);
    STOP_CHECK(counts.removed == 0 && counts.kept == 8 && dbg.hasBreakpoint(0x0820));

    // A condition on a symbol that is gone cannot be tested.
    dbg.clearBreakpoints(); dbg.clearWatchpoints(); stops.clear();
    dbg.addConditionalBreakpoint(0x0810, compile("[LOST] == 5"), cpu);
    stops.observe(SymbolStops::stopsOf(dbg), before);
    counts = stops.apply(dbg, cpu, after);
    STOP_CHECK(counts.removed == 1 && dbg.breakpointCount() == 0);

    // A second symbol file may name what the first did not.
    dbg.addBreakpoint(0x0813);
    stops.observe(SymbolStops::stopsOf(dbg), before);
    stops.retryUnnamed();
    stops.observe(SymbolStops::stopsOf(dbg), after);
    STOP_CHECK(*stops.labelOf(Key{false, {0x0813, {}}}) == "OTHER");
    dbg.clearBreakpoints();
#undef STOP_CHECK
    return 0;
}
