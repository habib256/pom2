// POM2 — GPL-3.0-or-later
#include "SessionFiles.h"
#include "AtomicFileReplace.h"
#include "EmulationController.h"
#include "SessionSnapshot.h"
#include "SessionMachine.h"
#include "SessionLoadQueue.h"
#include "QuickSlots.h"
#include "RewindBuffer.h"
#include "SnapshotIO.h"
#include "Memory.h"
#include "Utf8Path.h"

#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <utility>

namespace pom2 {
namespace {
// The rule (SessionDebugger.h): replace when asked, or when the running
// debugger holds nothing — otherwise keep it, and say so.
// The files the record names, screened before the Debugger window sees them
// (it re-reads them from disk): a share or an automount never, on any load
// (SessionMedia.h, HostPathShape::Network — a session is data anyone can
// hand over, and on Windows merely probing "\\host\x" sends the user's
// NTLM credentials); then the caller's gate (the HTTP path fence). A refused
// path is dropped — the window then keeps what it has — and named in a note.
// EVERY shape but a native absolute path is refused here, from the recorded
// text, before the gate: a relative "../../net/host/x" is not a network
// SPELLING, and a gate that canonicalises would stat it (and dial out); and
// a relative path is what a save never records. This is the only screen:
// the window (Debugger_ImGui::applySessionUi) takes the gate's canonical
// form as it comes, which under a working directory on a share reads as a
// share itself.
void screenSessionDebuggerFiles(SessionDebuggerUi& ui, const SessionLoadOptions& options,
                                std::vector<std::string>& notes)
{
    const auto screen = [&](std::string& path, const char* what) {
        if (path.empty()) return;
        const std::string recorded = path;
        // With a gate, the text only: the gate (the HTTP fence) walks the
        // path's links itself and answers in the same words for every path
        // outside it, which a walk run first would not.
        const std::string unfollowed = options.recordedPathGate ? unfollowedHostPathTextReason(path)
                                                                : unfollowedHostPathReason(path);
        if (!unfollowed.empty()) {
            notes.push_back(std::string(what) + ": " + recorded + " " + unfollowed);
            path.clear();
            return;
        }
        std::string why;
        if (options.recordedPathGate && !options.recordedPathGate(path, why)) {
            notes.push_back(std::string(what) + ": " + recorded + " " +
                            (why.empty() ? std::string("was refused") : why) + "; none loaded");
            path.clear();
        }
    };
    screen(ui.symbolsPath, "symbols");
    screen(ui.sourceMapPath, "source map");
}
void restoreSessionDebugger(EmulationController& ctrl, SessionDebuggerRecord record,
                            DebuggerRestore mode, const SessionLoadOptions& options)
{
    std::vector<std::string>* notes = options.notes;
    std::vector<std::string> screened;
    screenSessionDebuggerFiles(record.ui, options, screened);
    auto queue = ctrl.sessionLoadQueue();
    bool engineHolds = false, windowHolds = false;
    { auto state = ctrl.lockState(); (void)state; engineHolds = debuggerHoldsBreakpoints(ctrl.debugger()); }
    std::string ignored;
    if (queue) (void)queue->debuggerUiHoldsState(windowHolds, ignored);
    const bool replace = mode == DebuggerRestore::Replace || (!engineHolds && !windowHolds);
    if (replace) {
        auto state = ctrl.lockState();
        applySessionDebuggerBreakpoints(ctrl.debugger(), state.cpu(), record);
        ctrl.syncDebugHook();
    }
    std::vector<std::string> windowNotes;
    if (queue) (void)queue->applyDebuggerUi(record.ui, replace, windowNotes, ignored);
    if (!notes) return;
    const std::string counts = std::to_string(record.breakpoints.size()) + " breakpoint(s), " +
                               std::to_string(record.watchpoints.size()) + " watchpoint(s)";
    if (replace)
        notes->push_back("debugger restored from the session: " + counts);
    else
        notes->push_back("the debugger kept its own breakpoints and watches; the session's " + counts +
                         " were not applied (replace them with --session-replace-debugger)");
    notes->insert(notes->end(), screened.begin(), screened.end());
    notes->insert(notes->end(), windowNotes.begin(), windowNotes.end());
}
bool controllerDevicesSupported(EmulationController& ctrl, bool iic, std::string& error)
{
    if (!iic) for (int drive = 0; drive < 3; ++drive)
        if (ctrl.disk35(drive).isLoaded()) {
            error = "onboard 3.5-inch session media require a //c-class profile";
            return false;
        }
    return true;
}
}
bool saveSessionFile(EmulationController& ctrl, const std::string& path, std::string& error,
                     bool recordPaths)
{
    SessionSaveOptions options;
    options.recordPaths = recordPaths;
    return saveSessionFile(ctrl, path, error, options);
}
bool saveSessionFile(EmulationController& ctrl, const std::string& path, std::string& error,
                     const SessionSaveOptions& options)
{
    const bool recordPaths = options.recordPaths;
    for (unsigned char c : path)
        if (c < 32 || c == 127) { error = "session path contains a control byte"; return false; }
    // Check the canonical destination, not a symlink's reassuring suffix.
    std::error_code ec;
    // UTF-8 everywhere POM2 makes one (a picker, the command line through
    // Utf8Args, JSON). fsPath, not u8path: a picker's name holding a lone
    // surrogate comes back from pom2::utf8 as bytes u8path throws on (MSVC).
    const auto target = std::filesystem::weakly_canonical(pom2::fsPath(path), ec);
    if (ec || target.extension() != ".pom2session") {
        error = "session path must resolve to a .pom2session file"; return false;
    }
    SessionArchive captured;
    std::vector<SessionHostPath> hostPaths;
    SessionDebuggerRecord debugger;
    bool stopped = false;
    {
        auto state = ctrl.lockState();
        if (!controllerDevicesSupported(ctrl, state.memory().isIIcClass(), error) ||
            !captureSession(captured, state.cpu(), state.memory(), ctrl.machineId(), error) ||
            !ctrl.cassette().appendSessionState(captured.cassette, error)) return false;
        if (recordPaths) collectSessionHostPaths(ctrl, state.memory(), hostPaths);
        if (options.debugger) {
            captureSessionDebugger(ctrl.debugger(), debugger);
            stopped = options.stopped.value_or(ctrl.getMode() != EmulationController::Mode::Running);
        }
    }
    // Unlocked: the paths are made absolute and checked against the disk.
    if (recordPaths) appendSessionHostPaths(captured.core, std::move(hostPaths));
    if (options.debugger) {
        // The Debugger window's half, on its own thread; none without a window.
        if (auto queue = ctrl.sessionLoadQueue()) {
            std::string ignored;
            (void)queue->captureDebuggerUi(recordPaths, debugger.ui, ignored);
        }
        appendSessionDebugger(captured.core, debugger);
        appendSessionRunState(captured.core, stopped);
    }
    std::vector<uint8_t> bytes;
    if (!encodeSessionArchive(captured, bytes, error)) return false;
    if (!writeFileAtomic(target, bytes.data(), bytes.size(), ec)) {
        error = "session write failed: " + ec.message(); return false;
    }
    return true;
}
bool loadSessionFile(EmulationController& ctrl, const std::string& path, std::string& error,
                     std::vector<SessionHostPath>* recorded)
{
    SessionLoadOptions options;
    options.recordedPaths = recorded;
    return loadSessionFile(ctrl, path, error, options);
}
bool loadSessionFile(EmulationController& ctrl, const std::string& path, std::string& error,
                     const SessionLoadOptions& options)
{
    std::vector<uint8_t> bytes;
    SessionArchive prepared;
    if (!readSnapshotFileBytes(path, bytes, error) || !decodeSessionArchive(bytes, prepared, error)) return false;
    // The optional records are validated on every file load, used or not: a
    // malformed one refuses the session before any state is replaced.
    std::vector<SessionHostPath> hostPaths;
    if (!readSessionHostPaths(prepared.core, hostPaths, error)) return false;
    bool haveDebugger = false;
    SessionDebuggerRecord debugger;
    if (!readSessionDebugger(prepared.core, haveDebugger, debugger, error)) return false;
    SessionRunState runState = SessionRunState::NotRecorded;
    if (!readSessionRunState(prepared.core, runState, error)) return false;
    // Saved stopped: the worker parks BEFORE the machine is replaced, so the
    // restored one stands at its saved PC without having run an instruction.
    // (stop() blocks until parked; no lock is held here.)
    // A refused load gives the machine back as it was found.
    const EmulationController::Mode before = ctrl.getMode();
    const bool parked = runState == SessionRunState::Stopped && before != EmulationController::Mode::Stopped;
    if (parked) ctrl.stop();
    auto queue = ctrl.sessionLoadQueue();
    if (!(queue ? queue->load(prepared, error) : reconstructSession(ctrl, prepared, error))) {
        if (parked && before == EmulationController::Mode::Running)
            ctrl.setMode(EmulationController::Mode::Running);
        return false;
    }
    if (options.recordedPaths) *options.recordedPaths = std::move(hostPaths);
    if (options.anchorQuickSlots) QuickSlots::anchorOn(path);
    if (haveDebugger && options.debugger != DebuggerRestore::Keep)
        restoreSessionDebugger(ctrl, std::move(debugger), options.debugger, options);
    else if (haveDebugger && options.notes)
        options.notes->push_back("the debugger was kept as it is (the session's breakpoints were not applied)");
    if (options.runState) *options.runState = runState;
    else if (runState == SessionRunState::Running) ctrl.setMode(EmulationController::Mode::Running);
    return true;
}
}

void EmulationController::setSessionLoadQueue(std::shared_ptr<pom2::SessionLoadQueue> queue)
{
    std::lock_guard<std::mutex> lock(sessionQueueMutex_); sessionQueue_ = std::move(queue);
}
std::shared_ptr<pom2::SessionLoadQueue> EmulationController::sessionLoadQueue()
{
    std::lock_guard<std::mutex> lock(sessionQueueMutex_); return sessionQueue_;
}
