// POM2 — GPL-3.0-or-later
// SessionDebugger — the debugger's working state, carried by a session.
//
// A session is the machine; for a developer the machine without its
// breakpoints is half a state ("part 4 loaded" — and tomorrow every stop he
// set is gone). So a session a person saves carries, when there is any:
//
//   * every breakpoint — BP on the PC, BPMR / BPMW on an access — with its
//     physical bank qualifier (docs/debugger-banks.md: main, auxN, lcN,
//     auxNlcN, romN, slotN, io, flat…, so a stop in aux or in an LC bank
//     comes back exactly), its register condition and its gate (beam window,
//     byte value, passes to let go by), and whether it is switched off
//     (Gate::disabled — in the "DEBUGEXT" section, which v1.3.2 skips, so an
//     older POM2 restores it switched on; SessionDebugger.cpp). The
//     panel's "Break on BRK" is not in it: a preference, kept in the
//     settings (`debugger_break_on_brk`). The gate's pass COUNTER is not saved: it
//     counts passes since the gate was set, in the timeline the session
//     leaves — restored at zero, "let 3 passes go" from the restored point
//     stops where the first run from that point stopped;
//   * the Watch window's list (its own text form: address, bank, format);
//   * the cycle counter's mark;
//   * the PATHS of the symbol files (up to 16, each switched on or off) and the source map, not their tables:
//     an assembler rewrites its label file and its report at every build,
//     and stale labels over new code are worse than none. They are re-read
//     from the files at the restore when present, and they follow the same
//     privacy choice as the disk paths (one option, one tick). The machine's
//     own names (soft switches, ROM entry points) need nothing.
//
// The record is the "DEBUGGER" section of the session's core snapshot, as
// HOSTPATH is (SessionMedia.h): every snapshot reader skips a section it
// does not know, so an older POM2 restores the machine and ignores it. A
// reader that knows it refuses a malformed one — the whole session — before
// any state is replaced. Written only when there is something in it: a
// session with an untouched debugger is byte-identical to before.
//
// Restoring (DebuggerRestore): REPLACE the running debugger's breakpoints,
// watches and files only when asked, or when it has none (no breakpoint, no
// watchpoint, an empty Watch list) — otherwise KEEP them and say so. A
// developer reloading the same state ten times while moving his stops
// around never loses them to his own session, and a fresh POM2 gets the
// session's. Files named on the command line (--symbols, --source-map) are
// never replaced by the session's.
#pragma once
#include "DebugAddress.h"
#include "Debugger.h"

#include <cstdint>
#include <string>
#include <vector>

class M6502;

namespace pom2 {

inline constexpr char kSessionDebuggerSection[] = "DEBUGGER";

/// What the Debugger WINDOW holds (Debugger_ImGui, UI thread).
struct SessionDebuggerUi {
    std::string watchList;          ///< DebuggerWatchList::text()
    bool        hasMark   = false;
    uint64_t    cycleMark = 0;
    std::string symbolsPath;        ///< empty: none loaded, or paths not recorded
    std::string sourceMapPath;
    struct SymbolFile { std::string path; bool enabled = true; };
    static constexpr unsigned maxFiles = 16;
    bool symbolsEnabled = true;
    std::vector<SymbolFile> extraSymbols;
    bool empty() const { return extraSymbols.empty() && watchList.empty() && !hasMark && symbolsPath.empty() && sourceMapPath.empty(); }
};

enum class DebuggerRestore : uint8_t {
    Auto,      ///< replace only a debugger that holds nothing; else keep, and say so
    Keep,      ///< --session-keep-debugger: never touch the running debugger
    Replace,   ///< --session-replace-debugger: the session's, whatever is there
};

struct SessionDebuggerRecord {
    struct Breakpoint {
        DebugAddress at;
        bool hasCondition = false;
        Debugger::Condition condition{};
        bool hasGate = false;
        Debugger::Gate gate{};
    };
    struct Watchpoint {
        DebugAddress at;
        Debugger::Access access = Debugger::None;
        bool hasGate = false;
        Debugger::Gate gate{};
    };
    std::vector<Breakpoint> breakpoints;
    std::vector<Watchpoint> watchpoints;
    SessionDebuggerUi ui;
    bool empty() const { return breakpoints.empty() && watchpoints.empty() && ui.empty(); }
};

/// The engine half (breakpoints, watchpoints). Caller holds `stateMutex`.
void captureSessionDebugger(const Debugger& debugger, SessionDebuggerRecord& out);

/// Append the DEBUGGER section to a finished session core; nothing when the
/// record is empty.
void appendSessionDebugger(std::vector<uint8_t>& core, const SessionDebuggerRecord& record);

/// The section of a session core: `present` false when it has none. False
/// with `error` when it is malformed.
bool readSessionDebugger(const std::vector<uint8_t>& core, bool& present,
                         SessionDebuggerRecord& out, std::string& error);

/// Whether the running debugger's ENGINE holds anything (breakpoints or
/// watchpoints). Caller holds `stateMutex`.
bool debuggerHoldsBreakpoints(const Debugger& debugger);

/// Replace the engine's breakpoints and watchpoints with the record's.
/// Caller holds `stateMutex`, then calls EmulationController::syncDebugHook.
void applySessionDebuggerBreakpoints(Debugger& debugger, const M6502& cpu,
                                     const SessionDebuggerRecord& record);

// ── Run or stopped ──────────────────────────────────────────────────────
// Whether the machine was RUNNING or STOPPED (the debugger's Stop, a
// breakpoint, a step) when the session was saved — Grouik's question,
// 2026-11-30: a session saved stopped at a PC comes back stopped at that PC,
// one saved running comes back running. Its own section, "RUNSTATE", not a
// field of DEBUGGER: that record is refused whole when a byte is added to
// it, and a reader that does not know a section skips it — an older POM2
// restores the machine and keeps its own run state. Written by the saves a
// person makes (SessionSaveOptions::debugger), so input recordings and tests
// stay byte-stable. Payload: u8 version (1), u8 state (0 running, 1 stopped).
inline constexpr char kSessionRunStateSection[] = "RUNSTATE";

enum class SessionRunState : uint8_t {
    NotRecorded,   ///< an older session, or one saved without the section
    Running,
    Stopped,
};

void appendSessionRunState(std::vector<uint8_t>& core, bool stopped);
/// NotRecorded when the section is absent or from a later version (its
/// state is then not guessed). False with `error` on a malformed one.
bool readSessionRunState(const std::vector<uint8_t>& core, SessionRunState& out,
                         std::string& error);

}
