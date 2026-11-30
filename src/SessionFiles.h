// POM2 — GPL-3.0-or-later
#pragma once
#include "SessionDebugger.h"
#include "SessionMedia.h"
#include <string>
#include <vector>
class EmulationController;
namespace pom2 {
/// `recordPaths`: write the HOSTPATH record (SessionMedia.h) — the path of
/// each drive's source file, so `--session-reopen-disks` can find it. The
/// saves a person makes pass true unless told not to; automatic checkpoints,
/// input recordings and tests leave it false.
bool saveSessionFile(EmulationController& controller, const std::string& path, std::string& error,
                     bool recordPaths = false);
/// `recorded`, when given, receives the session's HOSTPATH record (empty when
/// it has none). A malformed record refuses the load before anything changes.
bool loadSessionFile(EmulationController& controller, const std::string& path, std::string& error,
                     std::vector<SessionHostPath>* recorded = nullptr);

/// What a save writes beyond the machine.
struct SessionSaveOptions {
    /// Source paths: HOSTPATH, and the debugger's symbol / source-map files.
    /// The privacy choice — one option for both.
    bool recordPaths = false;
    /// The DEBUGGER section (SessionDebugger.h): the saves a person makes.
    /// Off for input recordings (byte-stable) and tests.
    bool debugger = false;
};
bool saveSessionFile(EmulationController& controller, const std::string& path, std::string& error,
                     const SessionSaveOptions& options);

struct SessionLoadOptions {
    std::vector<SessionHostPath>* recordedPaths = nullptr;
    /// The session's DEBUGGER section, when it has one (SessionDebugger.h).
    DebuggerRestore debugger = DebuggerRestore::Auto;
    /// What the load did besides the machine, for the user: the debugger
    /// kept or restored, a symbol file missing.
    std::vector<std::string>* notes = nullptr;
    /// A load a person asked for by name: quick-save slots go next to it
    /// (QuickSlots.h).
    bool anchorQuickSlots = false;
};
bool loadSessionFile(EmulationController& controller, const std::string& path, std::string& error,
                     const SessionLoadOptions& options);
}
