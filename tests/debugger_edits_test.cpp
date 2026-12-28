// POM2 — GPL-3.0-or-later
#include "debugger/DebuggerCommands.h"
#include "debugger/DebuggerWatchFrame.h"
#include "EmulationController.h"
#include "M6502.h"
#include "Memory.h"
#include <cstdio>
#include "symbol_stops_cases.h"

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #expr); return 1; } } while (false)

int main()
{
    using namespace pom2;
    if (symbolStopsCases()) return 1;
    EmulationController ctrl;
    Cpu6502Set isa;
    std::vector<DebugBank> banks(65536);
    const DebugAddress mapped{0x2000, {}};
    const DebugAddress mainCell{0x2000, {DebugBank::Main}};
    const DebugAddress auxCell{0x2000, {DebugBank::Aux}};
    {
        auto state = ctrl.lockState();
        state.memory().setIIEMode(true);
        isa = state.cpu().instructionSet();
        for (int i = 0; i < 2; ++i) banks[0x2000+i] = state.memory().debugBank(0x2000+i);
    }
    CHECK(debugger::setPc(ctrl, 0x2000));
    CHECK(debugger::writeInstruction(ctrl, isa, mapped, {0xA9, 0x11}, banks, false));
    CHECK(debugger::writeInstruction(ctrl, isa, auxCell, {0xEA}, {}, false));
    banks[0x2001] = auxCell.bank;
    CHECK(!debugger::writeInstruction(ctrl, isa, mapped, {0xA2, 0x22}, banks, false));
    CHECK(!debugger::writeInstruction(ctrl, isa, mapped, {0xEA}, {}, false));
    CHECK(!debugger::writeInstruction(ctrl, isa, {0xBFFF, mainCell.bank}, {1, 2}, {}, false));
    const auto other = isa == Cpu6502Set::Nmos6502 ? Cpu6502Set::Ncr65C02 : Cpu6502Set::Nmos6502;
    CHECK(!debugger::writeInstruction(ctrl, other, mainCell, {0x00}, {}, false));
    ctrl.setMode(EmulationController::Mode::Running);
    CHECK(!debugger::setPc(ctrl, 0x2100));
    CHECK(!debugger::writeInstruction(ctrl, isa, mainCell, {0x00}, {}, false));
    CHECK(!debugger::restoreRoms(ctrl));
    ctrl.setMode(EmulationController::Mode::Stopped);
    {
        auto state = ctrl.lockState();
        CHECK(state.cpu().getProgramCounter() == 0x2000);
        CHECK(state.memory().mainRamData()[0x2000] == 0xA9);
        CHECK(state.memory().mainRamData()[0x2001] == 0x11);
        CHECK(state.memory().auxDataMutable()[0x2000] == 0xEA);
    }

    // RAMRD maps $0200 to aux while $01FF still comes from main.
    {
        auto state = ctrl.lockState();
        auto& mem = state.memory();
        mem.mainRamData()[0xFF] = 0x34;
        mem.mainRamData()[0] = 0x12;
        mem.mainRamData()[0x100] = 0x56;
        mem.mainRamData()[0x1FF] = 0x78;
        mem.auxDataMutable()[0x200] = 0x9A;
        mem.memWrite(0xC003, 0);
    }
    using Format = WatchEntry::Format;
    const auto frame = debugger::captureWatches(ctrl, {
        {{0xFF, mainCell.bank}, Format::Word},
        {{0x1FF, mainCell.bank}, Format::Word},
        {{0x1FF, {}}, Format::Word},
        {{0x1FF, mainCell.bank}, Format::Byte},
        {{0x200, auxCell.bank}, Format::Binary}
    });
    CHECK(!frame.running && frame.values.size() == 5);
    CHECK(frame.values[0].mapped && frame.values[0].lo == 0x34 && frame.values[0].hi == 0x12);
    CHECK(!frame.values[1].mapped);
    CHECK(frame.values[2].mapped && frame.values[2].lo == 0x78 && frame.values[2].hi == 0x9A);
    CHECK(frame.values[3].mapped && frame.values[3].lo == 0x78);
    CHECK(frame.values[4].mapped && frame.values[4].lo == 0x9A);
    {
        auto state = ctrl.lockState();
        CHECK(frame.cycles == state.memory().getCycleCounter());
        state.memory().memWrite(0xC002, 0);
    }

    debugger::setProfiling(ctrl, true);
    debugger::setHistory(ctrl, true);
    OsTraceKinds kinds{};
    kinds.mli = true;
    debugger::setOsTrace(ctrl, kinds);
    {
        auto state = ctrl.lockState();
        CHECK(ctrl.debugger().profiling() && ctrl.debugger().historyEnabled());
        CHECK(ctrl.debugger().osCalls().kinds().mli);
    }
    debugger::clearMeasurements(ctrl);
    CHECK(debugger::captureProfile(ctrl).empty());
    debugger::clearOsTrace(ctrl);
    debugger::setOsTrace(ctrl, {});
    debugger::setHistory(ctrl, false);
    debugger::setProfiling(ctrl, false);
    debugger::resume(ctrl);
    CHECK(debugger::captureWatches(ctrl, {}).running);
    ctrl.setMode(EmulationController::Mode::Stopped);

    const DebugAddress firmware{0xF800, {}};
    uint8_t original;
    {
        auto state = ctrl.lockState();
        banks[firmware.addr] = state.memory().debugBank(firmware.addr);
        CHECK(banks[firmware.addr].kind == DebugBank::Rom);
        original = state.memory().peekCpuView(firmware.addr);
    }
    const uint8_t patch = original ^ 0xFF;
    CHECK(!debugger::writeInstruction(ctrl, isa, firmware, {patch}, banks, false));
    CHECK(debugger::writeInstruction(ctrl, isa, firmware, {patch}, banks, true));
    {
        auto state = ctrl.lockState();
        CHECK(state.memory().peekCpuView(firmware.addr) == patch);
    }
    CHECK(debugger::restoreRoms(ctrl));
    {
        auto state = ctrl.lockState();
        CHECK(state.memory().peekCpuView(firmware.addr) == original);
    }

    debugger::addStop(ctrl, mainCell, Debugger::None);
    {
        auto state = ctrl.lockState();
        Debugger::Gate gate;
        gate.ignore = 5;
        ctrl.debugger().setCondition(mainCell, true, {}, state.cpu());
        ctrl.debugger().setBreakpointGate(mainCell, gate);
    }
    debugger::disableStop(ctrl, mainCell, false, true);
    debugger::addStop(ctrl, mainCell, Debugger::None);
    debugger::addStop(ctrl, auxCell, Debugger::Read);
    debugger::addStop(ctrl, auxCell, Debugger::Write);
    {
        auto state = ctrl.lockState();
        const auto& dbg = ctrl.debugger();
        CHECK(dbg.bankBreakpoints().size() == 1);
        CHECK(dbg.bankConditions().count(mainCell) == 1);
        const auto& gate = dbg.breakpointGates().at(mainCell).gate;
        CHECK(!gate.disabled && gate.ignore == 5);
        CHECK(dbg.watchpoints().size() == 1);
        CHECK(dbg.watchpoints().front().bank == auxCell.bank);
        CHECK(dbg.watchpoints().front().access == Debugger::ReadWrite);
    }
    debugger::removeStop(ctrl, auxCell, true);
    debugger::clearStops(ctrl);
    auto state = ctrl.lockState();
    CHECK(ctrl.debugger().watchpoints().empty());
    CHECK(ctrl.debugger().bankBreakpoints().empty());
}
