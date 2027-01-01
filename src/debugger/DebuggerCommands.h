// POM2 — GPL-3.0-or-later
#pragma once
#include "Debugger.h"
#include "Opcode6502.h"
#include <vector>

class EmulationController;
namespace pom2 {

// Each command acquires the machine lock. Callers hold no lock.
namespace debugger {
void resume(EmulationController& ctrl);
void setRecording(EmulationController& ctrl, bool enabled);
void setProfiling(EmulationController& ctrl, bool enabled);
void setHistory(EmulationController& ctrl, bool enabled);
void clearMeasurements(EmulationController& ctrl);
std::vector<Debugger::ProfileEntry> captureProfile(EmulationController& ctrl);
void setOsTrace(EmulationController& ctrl, const OsTraceKinds& kinds);
void clearOsTrace(EmulationController& ctrl);

bool setPc(EmulationController& ctrl, uint16_t address);
bool restoreRoms(EmulationController& ctrl);
// Returns the replaced byte or -1. Undo and redo require the original bank.
int writeViewerByte(EmulationController& ctrl, uint16_t address, uint8_t value, DebugBank& bank);
// Any means the CPU mapping seen in the snapshot. Other targets name physical RAM.
bool writeInstruction(EmulationController& ctrl, Cpu6502Set isa, DebugAddress target,
                      const std::vector<uint8_t>& bytes, const std::vector<DebugBank>& banks,
                      bool allowRom);
bool watchRange(EmulationController& ctrl, DebugAddress start, uint16_t last, int access);
void clearStops(EmulationController& ctrl);
void resetPassCounts(EmulationController& ctrl);
void addStop(EmulationController& ctrl, DebugAddress at, int access);
void removeStop(EmulationController& ctrl, DebugAddress at, bool memory);
void disableStop(EmulationController& ctrl, DebugAddress at, bool memory, bool disabled);
}
}
