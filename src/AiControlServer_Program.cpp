// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// AI control server — the cross-development route:
//
//   POST /program/load   {"path":"PART5#066000"}                 store it
//                        {"path":"part5.bin","addr":24576}       at an address
//                        {..., "session":"part4.pom2session"}    restore first
//                        {..., "run":24576}                      then jump
//                        {"path":"part.bin","addr":53248,"bank":"lc2"}
//                                    into that bank's RAM whatever is mapped
//                                    (docs/debugger-banks.md: main, auxN,
//                                    lcN, auxNlcN; ProgramImage::bank)
//                        {..., "mount":{"slot":6,"drive":0,"path":"demo.dsk"}}
//                                    swap that drive's disk after the restore
//
// `mount` has /disk's shape: slot 1-7, drive 0-based (0 = drive 1). It runs
// between the session restore and the store, through the same owner-thread
// mount as `--session-load s --mount s6d1:demo.dsk` (SessionFiles.h).
//
// The command line's `--session-load s --load a:f --run a` for a POM2 that is
// already open: the assembler's post-build step calls it, and the window, the
// panels and the debugger's breakpoints stay where they are. The three steps
// existed as /session/load, /mem and /cpu; what they could not give is the
// machine standing still between them (ProgramLoad.h has the measurement of
// what ran in the gap), nor a file read by path, nor the language card.
//
// Same perimeter as every route: the token / Host fence ahead of the
// dispatch, and both paths through the working-directory fence.

#include "AiControlJson.h"
#include "AiControlServer.h"
#include "Pom2Build.h"

#if POM2_HAS_SOCKETS

#include "EmulationController.h"
#include "Logger.h"
#include "ProgramLoad.h"
#include "SessionFiles.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pom2 {

using namespace aijson;

namespace {

/// The value of `key` when it is an object: its text into `object`, and the
/// body with that value replaced by `null` into `rest`. AiControlJson reads
/// FLAT objects — a key scan walks into a nested one, so the request's own
/// "path" could be found inside "mount" — hence the top level is read from
/// `rest`. Absent key: true, `object` empty. Not an object: false.
bool takeObjectField(const std::string& body, const std::string& key,
                     std::string& object, std::string& rest)
{
    object.clear();
    rest = body;
    const size_t at = jsonFindValueAt(body, key);
    if (at == std::string::npos) return true;
    size_t i = at;
    while (i < body.size() && std::isspace(static_cast<unsigned char>(body[i]))) ++i;
    if (i >= body.size() || body[i] != '{') return false;
    int depth = 0;
    bool inString = false;
    for (size_t j = i; j < body.size(); ++j) {
        const char c = body[j];
        if (inString) {
            if (c == '\\') ++j;
            else if (c == '"') inString = false;
            continue;
        }
        if (c == '"') inString = true;
        else if (c == '{') ++depth;
        else if (c == '}' && --depth == 0) {
            object = body.substr(i, j - i + 1);
            rest   = body.substr(0, i) + "null" + body.substr(j + 1);
            return true;
        }
    }
    return false;
}

}  // namespace

void AiControlServer::handleProgramLoad(socket_t fd, const Request& req)
{
    if (req.method != "POST") { sendJsonError(fd, 405, "POST only", "POST"); return; }
    if (!ctrl_)               { sendJsonError(fd, 503, "no controller"); return; }

    // Every field validated before anything is read or parked.
    std::string mountBody, top;
    if (!takeObjectField(req.body, "mount", mountBody, top)) {
        sendJsonError(fd, 400, "mount must be an object {\"slot\":N,\"drive\":N,\"path\":\"...\"}");
        return;
    }
    const std::string path    = jsonGetString(top, "path");
    const std::string session = jsonGetString(top, "session");
    if (path.empty()) { sendJsonError(fd, 400, "missing \"path\""); return; }
    bool reopen = false;
    if (!jsonOptionalBoolOk(top, "reopen_disks", reopen)) {
        sendJsonError(fd, 400, "reopen_disks must be true or false"); return;
    }
    if (reopen && session.empty()) {
        sendJsonError(fd, 400, "reopen_disks needs the \"session\" it reopens"); return;
    }
    DebuggerRestore debugger = DebuggerRestore::Auto;
    if (!parseDebuggerRestore(top, debugger)) {
        sendJsonError(fd, 400, "debugger must be \"auto\", \"keep\" or \"replace\""); return;
    }
    // "stopped": how the load ENDS — true: stopped (at "run" when given,
    // before its first instruction, else at the session's PC); false:
    // running. Absent: "run" runs, else the session's recorded run state,
    // else the machine as it was. The CLI's --stop.
    bool stopped = false;
    const bool stoppedGiven = jsonFindValueAt(top, "stopped") != std::string::npos;
    if (!jsonOptionalBoolOk(top, "stopped", stopped)) {
        sendJsonError(fd, 400, "stopped must be true or false"); return;
    }
    long addr = -1, run = -1;
    if (!jsonOptionalIntOk(top, "addr", addr) || addr < -1 || addr > 0xFFFF) {
        sendJsonError(fd, 400, "addr must be an integer 0..65535"); return;
    }
    if (!jsonOptionalIntOk(top, "run", run) || run < -1 || run > 0xFFFF) {
        sendJsonError(fd, 400, "run must be an integer 0..65535"); return;
    }
    // "bank": the debugger's bank syntax, a string. Absent: the mapping
    // rules of storeProgramImage, as before.
    DebugBank bank{};
    if (jsonFindValueAt(top, "bank") != std::string::npos) {
        const std::string text = jsonGetString(top, "bank");
        if (!DebugBank::parse(text, bank) || bank.kind == DebugBank::Any) {
            sendJsonError(fd, 400, "bank must be main, auxN, lcN or auxNlcN (received \"" + text + "\")");
            return;
        }
    }
    long mountSlot = -1, mountDrive = 0;
    std::optional<std::string> safeMount;
    if (!mountBody.empty()) {
        if (!jsonOptionalIntOk(mountBody, "slot", mountSlot) || mountSlot < 1 || mountSlot > 7) {
            sendJsonError(fd, 400, "mount.slot must be 1..7"); return;
        }
        if (!jsonOptionalIntOk(mountBody, "drive", mountDrive) || mountDrive < 0 || mountDrive > 13) {
            sendJsonError(fd, 400, "mount.drive must be 0..13 (0 = drive 1, as /disk)"); return;
        }
        const std::string mountPath = jsonGetString(mountBody, "path");
        if (mountPath.empty()) { sendJsonError(fd, 400, "missing mount.path"); return; }
        safeMount = fencedPath(mountPath, /*mustExist=*/true);
        if (!safeMount) {
            sendJsonError(fd, 403, "mount.path rejected: must name a file in the working directory (not "
                                   "$HOME or above), the user data folder or the install's disks (received \"" + mountPath + "\")");
            return;
        }
    }
    const auto safe = fencedPath(path, /*mustExist=*/true);
    if (!safe) {
        sendJsonError(fd, 403, "path rejected: must name a file in the working directory (not "
                               "$HOME or above), the user data folder or the install's disks (received \"" + path + "\")");
        return;
    }
    std::optional<std::string> safeSession;
    if (!session.empty()) {
        safeSession = fencedPath(session, /*mustExist=*/true);
        if (!safeSession) {
            sendJsonError(fd, 403, "session rejected: must name a file in the working directory (not "
                                   "$HOME or above), the user data folder or the install's disks (received \"" + session + "\")");
            return;
        }
    }
    // The file is read before the machine is touched: a bad path, a missing
    // tag or a span across the I/O page is a 400 with nothing changed.
    ProgramImage image;
    std::string error;
    if (!readProgramImage(*safe, static_cast<int>(addr), image, error, bank)) {
        sendJsonError(fd, 400, error); return;
    }

    // From here the CPU stands still until the jump, or until this scope
    // ends: a failure puts the machine back the way it was found.
    MachineHold hold(*ctrl_);
    hold.engage();
    std::vector<SessionHostPath> recorded;
    std::vector<std::string> notes;
    SessionLoadOptions load;
    load.recordedPaths = &recorded;
    load.debugger = debugger;
    load.notes = &notes;
    load.anchorQuickSlots = true;
    SessionRunState saved = SessionRunState::NotRecorded;
    load.runState = &saved;
    load.recordedPathGate = &AiControlServer::fenceRecordedPath;   // the debugger's files
    if (safeSession && !loadSessionFile(*ctrl_, *safeSession, error, load)) {
        sendJsonError(fd, 400, "session: " + error); return;
    }
    // The recorded source disks back in their drives — all but the one
    // "mount" names, which wins.
    std::string reopened;
    if (reopen) {
        std::vector<std::pair<int, int>> explicitDrives;
        if (safeMount) explicitDrives.emplace_back(static_cast<int>(mountSlot), static_cast<int>(mountDrive));
        reopened = "," + reopenRecordedDisks(recorded, explicitDrives);
    }
    if (safeMount && !mountSessionDrive(*ctrl_, static_cast<int>(mountSlot),
                                        static_cast<int>(mountDrive), *safeMount, error)) {
        sendJsonError(fd, 400, "mount: " + error); return;
    }
    if (!storeProgramImage(*ctrl_, image, error)) { sendJsonError(fd, 400, error); return; }
    // From here the program IS in memory: a start refused because a rebuild
    // began after the store says so, rather than "nothing was loaded".
    bool runAsked = false;
    if (run >= 0 && !(stoppedGiven && stopped)) {
        // False while a profile switch rebuilds the machine: its reset
        // would undo the PC, so nothing was started and the reply says so.
        if (!startProgramAt(*ctrl_, static_cast<uint16_t>(run))) {
            hold.resume();
            sendJsonError(fd, 400, kRebuildingStartRefusal); return;
        }
        hold.handOver();
    } else {
        if (run >= 0 && !pointProgramAt(*ctrl_, static_cast<uint16_t>(run))) {
            hold.resume();
            sendJsonError(fd, 400, kRebuildingStartRefusal); return;
        }
        if (stoppedGiven) hold.settle(!stopped);
        else if (saved != SessionRunState::NotRecorded) hold.settle(saved == SessionRunState::Running);
        // A run the hold asks for during a rebuild is deferred to the
        // rebuild's end: the mode read now would still say stopped.
        runAsked = hold.resume();
    }
    const bool endsStopped = !runAsked && ctrl_->getMode() != EmulationController::Mode::Running;
    char body[160];
    std::snprintf(body, sizeof body,
                  "{\"addr\":%u,\"len\":%zu,\"session\":%s,\"mount\":%s,\"run\":%ld,\"stopped\":%s",
                  static_cast<unsigned>(image.address), image.bytes.size(),
                  safeSession ? "true" : "false", safeMount ? "true" : "false", run,
                  endsStopped ? "true" : "false");
    const std::string bankField = bank.kind == DebugBank::Any ? std::string()
                                : ",\"bank\":\"" + bank.text() + "\"";
    sendJsonOk(fd, std::string(body) + bankField + reopened + "," + notesJson(notes) + "}");
}

bool AiControlServer::parseDebuggerRestore(const std::string& body, DebuggerRestore& out)
{
    if (jsonFindValueAt(body, "debugger") == std::string::npos) return true;
    const std::string v = jsonGetString(body, "debugger");
    if (v == "auto")    { out = DebuggerRestore::Auto;    return true; }
    if (v == "keep")    { out = DebuggerRestore::Keep;    return true; }
    if (v == "replace") { out = DebuggerRestore::Replace; return true; }
    return false;
}

std::string AiControlServer::notesJson(const std::vector<std::string>& notes)
{
    std::string out = "\"notes\":[";
    for (std::size_t i = 0; i < notes.size(); ++i) {
        if (i) out += ",";
        out += "\"" + jsonEscape(notes[i]) + "\"";
    }
    return out + "]";
}

bool AiControlServer::fenceRecordedPath(std::string& path, std::string& why)
{
    if (auto safe = fencedPath(path, /*mustExist=*/true)) { path = *safe; return true; }
    // Only a path INSIDE the fence may be called missing: anything else gets
    // the same words whether it exists or not, or the reply would tell a
    // client which files exist outside the folders it may name.
    why = fencedPath(path, /*mustExist=*/false) ? "is missing" : "is outside the allowed folder";
    return false;
}

std::string AiControlServer::reopenRecordedDisks(const std::vector<SessionHostPath>& recorded,
                                                 const std::vector<std::pair<int, int>>& explicitDrives)
{
    std::vector<std::string> kept;
    // A recorded disk is mounted READ/WRITE: each one passes the fence a
    // path given directly to /disk or "mount" passes. The session file is
    // fenced, but the paths INSIDE it are whatever its author wrote. The
    // shape is judged ONCE, on the text as recorded and before the fence (a
    // share is never probed); what the fence then approves is handed over in
    // its canonical form and NOT screened again — under a working directory
    // or a profile on a share that form reads as a share itself, and
    // reopenSessionDisks would refuse the very disk the fence let through.
    std::vector<SessionHostPath> fenced;
    fenced.reserve(recorded.size());
    for (SessionHostPath entry : recorded) {
        const bool explicitMount = std::find(explicitDrives.begin(), explicitDrives.end(),
            std::make_pair(entry.slot, entry.drive)) != explicitDrives.end();
        if (explicitMount) continue;          // an explicit mount wins; no file call
        const std::string keeps = sessionDriveName(entry.slot, entry.drive) + " kept the session's copy: ";
        // The text only: the fence walks the path itself, and answers in the
        // same words whatever the links of a path outside it do.
        const std::string unfollowed = unfollowedHostPathTextReason(entry.path);
        if (!unfollowed.empty()) { kept.push_back(keeps + entry.path + " " + unfollowed); continue; }
        std::string why;
        if (!fenceRecordedPath(entry.path, why)) { kept.push_back(keeps + entry.path + " " + why); continue; }
        fenced.push_back(std::move(entry));
    }
    const int count = reopenSessionDisks(*ctrl_, fenced, explicitDrives, kept, /*screened=*/true);
    std::string out = "\"reopened\":" + std::to_string(count) + ",\"kept\":[";
    for (std::size_t i = 0; i < kept.size(); ++i) {
        if (i) out += ",";
        out += "\"" + jsonEscape(kept[i]) + "\"";
        log().warn("AICtrl", kept[i]);
    }
    return out + "]";
}

}  // namespace pom2

#endif // POM2_HAS_SOCKETS
