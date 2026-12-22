// POM2 — GPL-3.0-or-later
#pragma once
#include "SessionDebugger.h"
#include "SessionMedia.h"
#include <filesystem>
#include <functional>
#include <optional>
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
    /// Off for input recordings (byte-stable) and tests. With it goes the
    /// RUNSTATE section: running or stopped.
    bool debugger = false;
    /// The run state to record; empty = the controller's mode now (Step
    /// counts as stopped). A scripted sequence that holds the machine still
    /// (MachineHold) passes the mode it will give back instead.
    std::optional<bool> stopped;
    /// False for a Save dialog whose destination has not been confirmed.
    bool replaceExisting = true;
};
/// `captureRefused`, when given, is set when the MACHINE refused to be
/// captured (a moment such as a printer byte not taken, or a card no session
/// holds — docs/session-format.md § Preparing a machine): no file was
/// touched. Clear on a path or write failure.
bool saveSessionFile(EmulationController& controller, const std::string& path, std::string& error,
                     const SessionSaveOptions& options, bool* nameTaken = nullptr,
                     bool* captureRefused = nullptr);
/// Capture once and publish at `preferred` or the first available numbered
/// variant. Returns the published path, or clears it on failure.
bool saveNewSessionFile(EmulationController& controller, const std::filesystem::path& preferred,
                        std::filesystem::path& saved, std::string& error,
                        const SessionSaveOptions& options);

struct SessionLoadOptions {
    std::vector<SessionHostPath>* recordedPaths = nullptr;
    /// The session's DEBUGGER section, when it has one (SessionDebugger.h).
    /// Unless Keep, the machine is held (MachineHold) from before the swap
    /// until the record's breakpoints are in, then given back as it was:
    /// no instruction of the restored machine runs without them.
    DebuggerRestore debugger = DebuggerRestore::Auto;
    /// What the load did besides the machine, for the user: the debugger
    /// kept or restored, a symbol file missing.
    std::vector<std::string>* notes = nullptr;
    /// A load a person asked for by name: quick-save slots go next to it
    /// (QuickSlots.h).
    bool anchorQuickSlots = false;
    /// Running or stopped as saved (the RUNSTATE section). A session saved
    /// STOPPED parks the machine before it is replaced, whoever loads it:
    /// not one instruction of the restored machine runs. Then — null: the
    /// load applies the rule itself (saved running comes back running);
    /// non-null: it receives the state and the CALLER decides, because a
    /// scripted sequence (a --load after, a "stopped" override) must not see
    /// the machine start in the middle of it (ProgramLoad.h, MachineHold).
    SessionRunState* runState = nullptr;
    /// The gate for the files a session NAMES and the load itself would open
    /// — the debugger's symbol file and source map (the HOSTPATH disks are
    /// opened by the caller, after the load, and gated there). Called with
    /// each recorded path before any file call is made on it; false refuses
    /// it (`why` completes the note: "is outside the allowed folder"), true
    /// may rewrite `path` (its canonical form). Empty: a path is offered as
    /// recorded. A path that is not a native absolute one here BY ITS TEXT (a
    /// share, /net, a foreign or relative spelling:
    /// unfollowedHostPathTextReason) is refused before this gate, on every
    /// load, so the gate never sees one; with no gate, the links of a native
    /// path are walked too (unfollowedHostPathReason), and a gate must walk
    /// them itself (physicallyReachesAutomount, as the HTTP fence does). A
    /// rewritten path is not screened again. The HTTP routes pass their
    /// path fence, so a session cannot make the server read a file that a
    /// request could not name directly.
    std::function<bool(std::string& path, std::string& why)> recordedPathGate;
};
bool loadSessionFile(EmulationController& controller, const std::string& path, std::string& error,
                     const SessionLoadOptions& options);
}
