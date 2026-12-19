// POM2 — GPL-3.0-or-later
#include "DebuggerCommands.h"
#include "DebuggerPatch.h"
#include "EmulationController.h"
#include "M6502.h"

namespace pom2::debugger {

void resume(EmulationController& ctrl)
{
    {
        auto state = ctrl.lockState();
        ctrl.debugResume();
    }
    ctrl.setMode(EmulationController::Mode::Running);
}

void setRecording(EmulationController& ctrl, bool enabled)
{
    auto state = ctrl.lockState();
    if (!ctrl.rewindScrubbing()) ctrl.rewind().setEnabled(enabled);
}

void setProfiling(EmulationController& ctrl, bool enabled)
{
    auto state = ctrl.lockState();
    ctrl.debugger().setProfiling(enabled);
    ctrl.syncDebugHook();
}

void setHistory(EmulationController& ctrl, bool enabled)
{
    auto state = ctrl.lockState();
    ctrl.debugger().setHistoryEnabled(enabled);
    ctrl.syncDebugHook();
}

void clearMeasurements(EmulationController& ctrl)
{
    auto state = ctrl.lockState();
    ctrl.debugger().clearMeasurements();
}

std::vector<Debugger::ProfileEntry> captureProfile(EmulationController& ctrl)
{
    auto state = ctrl.lockState();
    return ctrl.debugger().profile(SIZE_MAX);
}

void setOsTrace(EmulationController& ctrl, const OsTraceKinds& kinds)
{
    auto state = ctrl.lockState();
    ctrl.setOsCallTrace(kinds);
}

void clearOsTrace(EmulationController& ctrl)
{
    auto state = ctrl.lockState();
    ctrl.debugger().osCalls().clear();
}

bool setPc(EmulationController& ctrl, uint16_t address)
{
    auto state = ctrl.lockState();
    if (ctrl.getMode() != EmulationController::Mode::Stopped) return false;
    state.cpu().setProgramCounter(address);
    ctrl.noteChangedByHand();
    return true;
}

// A patch invalidates rewind and recording. Keep the current stop so that
// Resume can step past it (noteTimeJump would discard it).
static void finishPatchLocked(EmulationController& ctrl)
{
    ctrl.rewind().clear();
    ctrl.noteChangedByHand();
}

bool restoreRoms(EmulationController& ctrl)
{
    auto state = ctrl.lockState();
    if (ctrl.getMode() != EmulationController::Mode::Stopped) return false;
    state.memory().clearDebugRomPatches();
    finishPatchLocked(ctrl);
    return true;
}

bool writeInstruction(EmulationController& ctrl, Cpu6502Set isa, DebugAddress target,
                      const std::vector<uint8_t>& bytes, const std::vector<DebugBank>& banks,
                      bool allowRom)
{
    if (bytes.empty() || bytes.size() > 0x10000u - target.addr) return false;
    auto state = ctrl.lockState();
    if (ctrl.getMode() != EmulationController::Mode::Stopped ||
        state.cpu().instructionSet() != isa) return false;
    if (target.bank.kind == DebugBank::Any) {
        if (banks.size() < target.addr + bytes.size() ||
            !patchAssembler(ctrl.debugger(), state.memory(), target.addr, bytes.data(),
                            bytes.size(), banks.data() + target.addr, allowRom)) return false;
    } else if (!writePhysicalRam(state.memory(), target, bytes.data(), bytes.size())) {
        return false;
    }
    finishPatchLocked(ctrl);
    return true;
}

bool watchRange(EmulationController& ctrl, DebugAddress start, uint16_t last, int access)
{
    auto state = ctrl.lockState();
    if (!ctrl.debugger().setWatchRange(start.addr, last, static_cast<Debugger::Access>(access),
                                      start.bank)) return false;
    ctrl.syncDebugHook();
    return true;
}

void clearStops(EmulationController& ctrl)
{
    auto state = ctrl.lockState();
    ctrl.debugger().clearBreakpoints();
    ctrl.debugger().clearWatchpoints();
    ctrl.syncDebugHook();
}

void resetPassCounts(EmulationController& ctrl)
{
    auto state = ctrl.lockState();
    ctrl.debugger().resetPassCounts();
}

// Zero access denotes an execution breakpoint. Re-arming an existing cell
// must preserve its condition, gate and previously requested accesses.
void addStop(EmulationController& ctrl, DebugAddress at, int access)
{
    const DebugAddress cell = physicalCell(at);
    auto state = ctrl.lockState();
    Debugger& dbg = ctrl.debugger();
    if (!access) {
        bool found = false;
        for (const auto& bp : dbg.bankBreakpoints()) found |= bp == cell;
        if (!found) dbg.addBreakpoint(cell.addr, cell.bank);
    } else {
        for (const auto& w : dbg.watchpoints())
            if (DebugAddress{w.addr, w.bank} == cell) access |= w.access;
        dbg.setWatchpoint(cell.addr, static_cast<Debugger::Access>(access), cell.bank);
    }
    dbg.enable(cell, access != 0);
    ctrl.syncDebugHook();
}

void removeStop(EmulationController& ctrl, DebugAddress at, bool memory)
{
    auto state = ctrl.lockState();
    if (memory) ctrl.debugger().setWatchpoint(at.addr, Debugger::None, at.bank);
    else ctrl.debugger().removeBreakpoint(at.addr, at.bank);
    ctrl.syncDebugHook();
}

void disableStop(EmulationController& ctrl, DebugAddress at, bool memory, bool disabled)
{
    auto state = ctrl.lockState();
    ctrl.debugger().setDisabled(at, memory, disabled);
}

} // namespace pom2::debugger
