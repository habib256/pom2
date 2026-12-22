// POM2 — GPL-3.0-or-later
#include "ProgramLoad.h"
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

#include <algorithm>
#include <cctype>
#include <cstdint>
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
    for (auto& file : ui.extraSymbols) screen(file.path, "symbols");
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
std::filesystem::path sessionTarget(const std::string& path, bool replace, std::string& error)
{
    for (unsigned char c : path)
        if (c < 32 || c == 127) { error = "session path contains a control byte"; return {}; }
    // A replacement follows existing links, checking the target's suffix.
    // A new file keeps the requested final component, so a link there
    // counts as an occupied name.
    std::error_code ec;
    const auto requested = pom2::fsPath(path);
    const auto target = replace
        ? std::filesystem::weakly_canonical(requested, ec)
        : std::filesystem::weakly_canonical(requested.parent_path(), ec) / requested.filename();
    auto suffix = pom2::utf8(target.extension());
    std::transform(suffix.begin(), suffix.end(), suffix.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (ec || suffix != ".pom2session") {
        error = "session path must resolve to a .pom2session file"; return {};
    }
    return target;
}

bool captureSessionBytes(EmulationController& ctrl, std::vector<uint8_t>& bytes,
                         std::string& error, const SessionSaveOptions& options)
{
    const bool recordPaths = options.recordPaths;
    SessionArchive captured;
    std::vector<SessionHostPath> hostPaths;
    SessionDebuggerRecord debugger;
    bool stopped = false;
    {
        auto state = ctrl.lockState();
        // Between two steps of a rebuild the bus is empty, or its cards have
        // no media yet: that would replace a good file.
        if (ctrl.machineRebuilding()) { error = kRebuildingRefusal; return false; }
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
    return encodeSessionArchive(captured, bytes, error);
}

bool publishSessionFile(const std::filesystem::path& target,
                        const std::vector<uint8_t>& bytes, std::string& error,
                        bool replace, bool& nameTaken)
{
    auto occupied = [&target] {
        std::error_code probe;
        return std::filesystem::exists(std::filesystem::symlink_status(target, probe));
    };
    std::error_code ec;
    nameTaken = !replace && occupied();
    if (!nameTaken) {
        if (writeFileAtomic(target, bytes.data(), bytes.size(), ec, replace)) return true;
        nameTaken = !replace && (ec == std::errc::file_exists || occupied());
    }
    error = nameTaken ? "a file already exists at the session path"
                      : "session write failed: " + ec.message();
    return false;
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
                     const SessionSaveOptions& options, bool* nameTaken, bool* captureRefused)
{
    if (nameTaken) *nameTaken = false;
    if (captureRefused) *captureRefused = false;
    const auto target = sessionTarget(path, options.replaceExisting, error);
    if (target.empty()) return false;
    std::vector<uint8_t> bytes;
    if (!captureSessionBytes(ctrl, bytes, error, options)) {
        if (captureRefused) *captureRefused = true;
        return false;
    }
    bool occupied = false;
    const bool saved = publishSessionFile(target, bytes, error, options.replaceExisting, occupied);
    if (nameTaken) *nameTaken = occupied;
    return saved;
}

bool saveNewSessionFile(EmulationController& ctrl, const std::filesystem::path& preferred,
                        std::filesystem::path& saved, std::string& error,
                        const SessionSaveOptions& options)
{
    saved.clear();
    const auto target = sessionTarget(pom2::utf8(preferred), /*replace=*/false, error);
    if (target.empty()) return false;
    std::vector<uint8_t> bytes;
    if (!captureSessionBytes(ctrl, bytes, error, options)) return false;
    const auto stem = pom2::utf8(target.stem());
    for (uint64_t number = 1; number != 0; ++number) {
        const auto candidate = number == 1 ? target : target.parent_path() /
            pom2::fsPath(stem + "-" + std::to_string(number) + ".pom2session");
        bool occupied = false;
        if (publishSessionFile(candidate, bytes, error, /*replace=*/false, occupied)) {
            saved = candidate;
            error.clear();
            return true;
        }
        if (!occupied) return false;
    }
    error = "no unused filename for the session";
    return false;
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
    // A DEBUGGER record to apply: the machine is held from before the swap
    // until its breakpoints are in, then given back as it was. Without the
    // hold the restored program ran at least one chunk — over HTTP a whole
    // UI frame, the time debuggerUiHoldsState waits for the window — with no
    // breakpoint of its own, or with the OLD program's still armed (bug hunt
    // 2026-12-22, round 3). A hold rather than stop(): a rebuild's start()
    // then leaves the worker parked and owes the run to the hold.
    const bool applyDebugger = haveDebugger && options.debugger != DebuggerRestore::Keep;
    MachineHold debuggerHold(ctrl);
    if (applyDebugger && !parked) debuggerHold.engage();
    auto queue = ctrl.sessionLoadQueue();
    if (!(queue ? queue->load(prepared, error) : reconstructSession(ctrl, prepared, error))) {
        if (parked && before == EmulationController::Mode::Running)
            ctrl.setMode(EmulationController::Mode::Running);
        return false;   // the hold, if any, gives the mode back as it found it
    }
    if (options.recordedPaths) *options.recordedPaths = std::move(hostPaths);
    if (options.anchorQuickSlots) QuickSlots::anchorOn(path);
    if (applyDebugger)
        restoreSessionDebugger(ctrl, std::move(debugger), options.debugger, options);
    else if (haveDebugger && options.notes)
        options.notes->push_back("the debugger was kept as it is (the session's breakpoints were not applied)");
    (void)debuggerHold.resume();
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
