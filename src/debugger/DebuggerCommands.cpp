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

int writeViewerByte(EmulationController& ctrl, uint16_t address, uint8_t value, DebugBank& bank)
{
    if (address >= 0xC000 && address < 0xD000) return -1;
    auto state = ctrl.lockState();
    auto& mem = state.memory();
    // Below $C000 the write mapping wins. Above it the editor patches
    // visible language-card RAM, even when CPU writes are disabled.
    const auto target = mem.debugBank(address, address < 0xC000);
    // An unpopulated RamWorks bank resolves to Ignored. Its bank index
    // still names the last installed bank and cannot validate the write.
    if (target.kind == DebugBank::Ignored) return -1;
    if (bank.kind != DebugBank::Any && bank != target) return -1;
    const uint8_t replaced = address >= 0xD000 ? mem.peekCpuView(address)
                                               : mem.peekCpuWriteTarget(address);
    // Debugger::patchMemory: the user's own edit is no CPU write to a
    // memory breakpoint — not a stop, not a pass, and a pending hit
    // stays as it is.
    if (address >= 0xD000) {
        if (!mem.patchLanguageCard(address, &value, 1)) return -1;
    } else ctrl.debugger().patchMemory(mem, address, &value, 1);
    bank = target;
    ctrl.noteChangedByHand();    // a Step Back must not silently undo the edit
    return replaced;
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
    // Check before narrowing to Access. A wrapped zero would erase the range.
    if (access < Debugger::Read || access > Debugger::ReadWrite) return false;
    auto state = ctrl.lockState();
    Debugger& dbg = ctrl.debugger();
    if (!dbg.setWatchRange(start.addr, last, static_cast<Debugger::Access>(access), start.bank))
        return false;
    // As with Add on one byte, arm existing stops only after full validation.
    for (unsigned addr = start.addr; addr <= last; ++addr)
        dbg.enable({static_cast<uint16_t>(addr), start.bank}, true);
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
    if (access < 0 || access > Debugger::ReadWrite) return;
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
