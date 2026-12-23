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

// CliRunner.cpp — Phase-C deferred-action runner. Split out of
// CliDispatcher.cpp (2026-05-23) so the *parser* (`parseCli`) stays free of
// any EmulationController dependency and can be unit-tested without linking
// the whole emulation core. This TU is the only half that touches the live
// machine, so it carries the EmulationController include.

#include "CliDispatcher.h"

#include "AtomicFileReplace.h"
#include "EmulationController.h"
#include "Debugger.h"
#include "MachineSnapshot.h"
#include "ProgramLoad.h"
#include "SessionFiles.h"
#include "SnapshotIO.h"
#include "SystemProfile.h"
#include "Keyboard.h"
#include "Logger.h"
#include "PrinterPortControl.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace pom2 {
namespace {

/// Read a file and feed it through Memory::pasteText, which normalises
/// line-endings (\r\n / \r / \n → CR) and drains one byte per $C000 read
/// that finds the strobe clear (Keyboard::readLatch), a line at a time
/// after each pasted Return (MemoryPaste.cpp). Capped at Memory::kPasteMaxChars.
bool runPasteFile(const std::string& path, EmulationController& emu)
{
    std::ifstream f(pom2::fsPath(path));
    if (!f) {
        pom2::log().error("CLI", "--paste cannot open " + path);
        return false;
    }
    // Read at most the paste-queue cap so a huge/unbounded source (e.g.
    // /dev/zero) can't exhaust memory before pasteText() applies its cap —
    // pasteText discards anything beyond Memory::kPasteMaxChars anyway.
    static constexpr size_t kMaxPaste = 4096;  // == Memory::kPasteMaxChars
    char buf[kMaxPaste];
    f.read(buf, sizeof(buf));
    std::string content(buf, static_cast<size_t>(f.gcount()));
    const bool truncated = f.peek() != std::char_traits<char>::eof();
    if (truncated) pom2::trimUtf8Tail(content);   // never half a character
    // Unlocked on purpose: pasteText takes `Keyboard::mtx_` (Keyboard.cpp,
    // Keyboard::pasteText), not the state lock. Every other access here goes through
    // `emu.lockState()`.
    const size_t queued = emu.memory().pasteText(content);
    pom2::log().info("CLI", "--paste queued " + std::to_string(queued) +
                            " chars from " + path +
                            (truncated || emu.memory().lastPasteFull() ? " (truncated)" : ""));
    return true;
}

// `--load [addr:]file` — the rules live in ProgramLoad (shared with the AI
// server's POST /program/load); this arm only reports. addressI is -1 when
// the command line gave no address: the file name's #06AAAA tag gives it.
bool runLoad(const CliAction& a, EmulationController& emu)
{
    ProgramImage image;
    std::string error;
    if (!readProgramImage(a.pathS, a.addressI, image, error, a.bank) ||
        !storeProgramImage(emu, image, error)) {
        pom2::log().error("CLI", "--load refused: " + error);
        return false;
    }
    char buf[160];
    std::snprintf(buf, sizeof(buf), "--load wrote %zu bytes at %s%s$%04X%s (from %s)",
                  image.bytes.size(), a.bank.kind == pom2::DebugBank::Any ? "" : a.bank.text().c_str(),
                  a.bank.kind == pom2::DebugBank::Any ? "" : ":", static_cast<unsigned>(image.address),
                  image.addressFromName ? ", the address its name carries" : "",
                  a.pathS.c_str());
    pom2::log().info("CLI", buf);
    return true;
}

} // namespace

void runDeferredActions(const std::vector<CliAction>& actions,
                        EmulationController& emu)
{
    // ── The first failure ends the sequence ─────────────────────────────
    // CliDispatcher.h has always said "the first fatal error short-circuits
    // the rest"; nothing implemented it. `--load 2000:missing.bin --run 2000`
    // logged "cannot open" and then jumped the CPU into whatever was at
    // $2000 — on a cold machine, zeroed RAM, i.e. a BRK storm — while the
    // user is looking at a window that shows a running Apple II. Every arm
    // below reports its own outcome; `ok` is what stops the loop.
    //
    // ── And nothing runs between the actions that rebuild the machine ───
    // `--session-load s --load 6000:part5.bin --run 6000` is one gesture,
    // not three: restore, overwrite, jump. The worker used to run between
    // each of them — the restored code went on executing until the new bytes
    // landed, and the half-written code at the old PC until the jump
    // (ProgramLoad.h has the measurement). From the first action that
    // replaces machine state to the --run / --step that hands it back, the
    // machine is held; a sequence that ends (or fails) without one gives it
    // back the way it was.
    MachineHold hold(emu);
    // `--stop` (Grouik, 2026-11-30): the sequence ends STOPPED, wherever the
    // flag is written — so the machine is held from the very first action
    // and a --run only points the PC. Order-free on purpose: written after
    // a --run it would otherwise arrive once the program had already run.
    const bool stopAtEnd = std::any_of(actions.begin(), actions.end(),
        [](const CliAction& act) { return act.kind == CliAction::Kind::Stop; });
    if (stopAtEnd) hold.engage();
    bool stored = false;       // a load or a mount already landed: --run's refusal says so
    bool stepped = false;      // a --step owns the mode: --stop leaves it be
    bool ok = true;
    for (std::size_t index = 0; index < actions.size(); ++index) {
        const CliAction& a = actions[index];
        if (!ok) {
            pom2::log().warn("CLI",
                "skipping the remaining deferred action(s) after a failure");
            break;
        }
        switch (a.kind) {
            case CliAction::Kind::Load:
                hold.engage();
                ok = runLoad(a, emu);
                break;
            case CliAction::Kind::Run: {
                // The PC only — A/X/Y/P/SP and the stack stay the machine's,
                // as a JMP from its own loader would leave them.
                char buf[80];
                // False while a profile switch rebuilds the machine: its
                // reset would undo the PC, so the sequence stops here.
                if (stopAtEnd) {
                    ok = pointProgramAt(emu, static_cast<uint16_t>(a.addressI));
                    std::snprintf(buf, sizeof(buf), "--run: PC = $%04X, held (--stop)", a.addressI);
                } else {
                    ok = startProgramAt(emu, static_cast<uint16_t>(a.addressI));
                    if (ok) hold.handOver();
                    std::snprintf(buf, sizeof(buf), "--run jumped to $%04X", a.addressI);
                }
                if (ok) pom2::log().info("CLI", buf);
                else    pom2::log().warn("CLI", std::string("--run: ") +
                    (stored ? pom2::kRebuildingStartRefusal : pom2::kRebuildingRefusal));
                break;
            }
            case CliAction::Kind::Stop:
                break;     // read before the loop: stopAtEnd
            case CliAction::Kind::Mount: {
                // `--session-load s --mount s6d1:demo.dsk`: the freshly built
                // disk swapped into the restored drive — its head, motor,
                // phases and sequencer as the session left them, only the
                // medium new. On the UI owner, through the drive rack's own
                // mount, like the session load before it.
                hold.engage();
                std::string error;
                const std::string where = a.slotI == 0
                    ? "--35-disk" + std::to_string(a.driveI)
                    : "--mount s" + std::to_string(a.slotI) + "d" + std::to_string(a.driveI);
                if (!mountSessionDrive(emu, a.slotI, a.driveI - 1, a.pathS, error)) {
                    pom2::log().error("CLI", where + " refused: " + error);
                    ok = false;
                } else {
                    pom2::log().info("CLI", where + ": " + a.pathS +
                                            " swapped into the restored drive");
                }
                break;
            }
            case CliAction::Kind::PrinterPort: {
                int slot = 0;
                std::string options, error;
                ok = pom2::parsePrinterPortSpec(a.pathS, slot, options, error);
                if (ok) {
                    auto st = emu.lockState();
                    ok = pom2::applyPrinterPortOptions(st.memory().slotBus(), slot,
                                                       options, error);
                    if (ok) emu.noteChangedByHand();   // guest-readable switches and lines
                }
                if (ok) pom2::log().info("CLI", "--printer-port " + a.pathS);
                else    pom2::log().error("CLI", "--printer-port " + a.pathS + ": " + error);
                break;
            }
            case CliAction::Kind::Break: {
                // Any bank, as the Debugger's breakpoint field without a
                // qualifier. Before a --run to the same address, the machine
                // stops on the program's first instruction.
                auto st = emu.lockState();
                (void)st;   // the debugger's tables are read by the worker under it
                emu.debugger().addBreakpoint(static_cast<uint16_t>(a.addressI));
                emu.debugger().enable({static_cast<uint16_t>(a.addressI), {}}, false);   // a session's may be off
                emu.syncDebugHook();
                char buf[64];
                std::snprintf(buf, sizeof(buf), "--break: breakpoint at $%04X", a.addressI);
                pom2::log().info("CLI", buf);
                break;
            }
            case CliAction::Kind::Paste:
                ok = runPasteFile(a.pathS, emu);
                break;
            case CliAction::Kind::Step: {
                emu.setMode(EmulationController::Mode::Stopped);
                // Queues N steps (counter, not coalesced). Refused while a
                // profile switch or a slot rebuild is under way: no step is
                // taken, so the sequence stops here and the hold keeps the
                // mode — handing it over would leave the machine to the
                // rebuild's restart, running free.
                if (!emu.requestStep(a.countI)) {
                    pom2::log().warn("CLI", "--step: the machine is being switched to another "
                                            "model: no step was taken; retry once the switch is done");
                    ok = false;
                    break;
                }
                hold.handOver();             // the steps own the mode now
                stepped = true;
                pom2::log().info("CLI", "--step requested " + std::to_string(a.countI));
                break;
            }
            case CliAction::Kind::TraceBrk: {
                // Every BRK from here on logs the registers, six stack bytes,
                // the recent control-flow trace and the bus state (M6502::BRK).
                auto st = emu.lockState();
                st.cpu().setDebugBrkTrace(true);
                pom2::log().info("CLI", "--trace-brk: BRK trace enabled");
                break;
            }
            case CliAction::Kind::BeamView: {
                auto st = emu.lockState();
                st.memory().setBeamView(true);
                pom2::log().info("CLI", "--beam-view: the screen shows the frame in progress");
                break;
            }
            case CliAction::Kind::PlayTape: {
                bool loaded = false;
                {
                    auto st = emu.lockState();
                    (void)st;
                    loaded = emu.cassette().hasLoadedTape();
                }
                if (!loaded) {
                    pom2::log().error("CLI", "--play: no tape loaded");
                    ok = false;
                    break;
                }
                emu.playTape();
                pom2::log().info("CLI", "--play: tape rolling");
                break;
            }
            case CliAction::Kind::RecTape:
                emu.armRecording();   // locked wrapper — avoids racing the CPU worker
                pom2::log().info("CLI", "--rec: cassette capture armed");
                break;
            case CliAction::Kind::RewindTape:
                emu.rewindTape();
                {   // no machine time before a following --play: at the start now
                    auto st = emu.lockState();
                    (void)st;
                    emu.cassette().finishRewind();
                }
                pom2::log().info("CLI", "--rewind: tape rewound");
                break;
            case CliAction::Kind::SessionSave: {
                // --session-save records each drive's source path (SessionMedia.h);
                // --session-save-no-paths does not.
                std::string error;
                SessionSaveOptions save;
                save.recordPaths = a.recordPaths;
                save.debugger    = true;      // breakpoints, watches (SessionDebugger.h)
                // Held by this sequence, the machine is stopped only for now:
                // record the mode the sequence gives back, including --stop.
                if (stopAtEnd) save.stopped = true;
                else if (hold.engaged()) save.stopped = !hold.resumesRunning();
                if (!saveSessionFile(emu, a.pathS, error, save)) {
                    pom2::log().error("Session", error); ok = false;
                } else {
                    pom2::log().info("Session", "saved " + a.pathS +
                                     (a.recordPaths ? "" : " (no disk paths recorded)"));
                }
                break;
            }
            case CliAction::Kind::SessionLoad: {
                std::string error;
                hold.engage();
                std::vector<SessionHostPath> recorded;
                std::vector<std::string> notes;
                SessionLoadOptions load;
                load.recordedPaths    = &recorded;
                load.debugger         = a.debuggerMode == 1 ? DebuggerRestore::Keep
                                      : a.debuggerMode == 2 ? DebuggerRestore::Replace
                                                            : DebuggerRestore::Auto;
                load.notes            = &notes;
                load.anchorQuickSlots = true;
                SessionRunState saved = SessionRunState::NotRecorded;
                load.runState         = &saved;
                if (!loadSessionFile(emu, a.pathS, error, load)) {
                    pom2::log().error("Session", error); ok = false;
                    break;
                }
                // Saved stopped comes back stopped, saved running comes back
                // running — at the END of the sequence, still held until then.
                // A --run, --step or --stop later in it decides instead.
                if (saved != SessionRunState::NotRecorded)
                    hold.settle(saved == SessionRunState::Running);
                pom2::log().info("Session", "loaded " + a.pathS +
                    (saved == SessionRunState::Stopped ? " (saved stopped: it stays stopped)" : ""));
                for (const auto& note : notes) pom2::log().info("Session", note);
                if (!a.reopenDisks) break;
                // --session-reopen-disks: the recorded source files back into
                // their drives, as swaps, still held. A drive a later --mount
                // (or --35-diskN) of this sequence names is left to it.
                std::vector<std::pair<int, int>> explicitDrives;
                for (std::size_t later = index + 1; later < actions.size(); ++later) {
                    if (actions[later].kind == CliAction::Kind::SessionLoad) break;
                    if (actions[later].kind == CliAction::Kind::Mount)
                        explicitDrives.emplace_back(actions[later].slotI, actions[later].driveI - 1);
                }
                std::vector<std::string> kept;
                const int reopened = reopenSessionDisks(emu, recorded, explicitDrives, kept);
                for (const auto& note : kept) pom2::log().warn("Session", note);
                pom2::log().info("Session", recorded.empty()
                    ? std::string("--session-reopen-disks: the session records no source disk")
                    : "--session-reopen-disks: " + std::to_string(reopened) + " of " +
                      std::to_string(recorded.size()) + " recorded disk(s) reopened");
                break;
            }
            case CliAction::Kind::SnapshotSave: {
                // Same machinery as the AI server's POST /snapshot/save
                // (AiControlServer::handleSnapshotSave): CPU + 64 KiB RAM
                // + MEX, captured under the state lock. These two actions
                // were parser-accepted and documented in --help but were
                // silent no-ops for a while ("not yet wired").
                //
                // Serialise under the lock, WRITE outside it. The capture is
                // RAM-only and takes microseconds; the file write and its two
                // fsyncs are what would otherwise hold `stateMutex` (30 ms for
                // 4 MB on the measured host), freezing the CPU worker and the
                // window mid-frame.
                std::vector<uint8_t> blob;
                bool captured = false;
                {
                    pom2::SnapshotWriter w(blob, emu.machineId());
                    auto st = emu.lockState();
                    pom2::captureMachineState(w, st.cpu(), st.memory());
                    captured = w.finish();
                }
                if (!captured) {
                    pom2::log().error("CLI",
                        "--snapshot-save: capture failed for " + a.pathS);
                    ok = false;
                    break;
                }
                std::error_code ec;
                if (!pom2::writeFileAtomic(pom2::fsPath(a.pathS), blob.data(), blob.size(),
                                           ec)) {
                    pom2::log().error("CLI",
                        "--snapshot-save: write failed for " + a.pathS +
                        ": " + ec.message());
                    ok = false;
                    break;
                }
                pom2::log().info("CLI", "--snapshot-save: wrote " + a.pathS);
                break;
            }
            case CliAction::Kind::SnapshotLoad: {
                hold.engage();
                // Read the whole file BEFORE taking the lock, then parse from
                // memory. The file-backed reader pulls its bytes lazily from
                // inside restoreMachineState(), so constructing it here and
                // restoring under the lock would still put the disk read
                // (64 KiB MEM + a MEX section capped at 16 MiB) inside the
                // critical section.
                std::vector<uint8_t> blob;
                if (std::string readError;
                    !pom2::readSnapshotFileBytes(a.pathS, blob, readError)) {
                    pom2::log().error("CLI", "--snapshot-load: " + readError);
                    ok = false;
                    break;
                }
                pom2::SnapshotReader r(blob.data(), blob.size());
                if (!r.good()) {
                    pom2::log().error("CLI",
                        "--snapshot-load: cannot read " + a.pathS +
                        ": " + r.error());
                    ok = false;
                    break;
                }
                // Machine identity BEFORE any state is touched. CPU, MEM and
                // MEX all restore unconditionally, so a snapshot taken on
                // another Apple lands PC and 64 KB of RAM against a different
                // ROM and memory map — a freeze or silent wrong execution
                // with no diagnostic. A snapshot file is also the one thing
                // users hand to each other, so the mismatch is not
                // hypothetical. Legacy files (identity 0) still load: they
                // predate the field and refusing them would break every
                // snapshot taken before this build.
                // Read under the lock, and refused while a rebuild runs: a
                // profile switch takes the lock in separate scopes and moves
                // machineId at its end, so a check against the OLD machine
                // passed and the switch's reset then wiped the restore (bug
                // hunt 2026-12-09, the same rule POST /snapshot/load got on
                // 2026-12-08).
                auto st = emu.lockState();
                if (emu.machineRebuilding()) {
                    pom2::log().error("CLI", std::string("--snapshot-load: ") +
                                             pom2::kRebuildingRefusal);
                    ok = false;
                    break;
                }
                const std::uint32_t want = emu.machineId();
                if (want != 0 && r.machineId() != 0 &&
                    r.machineId() != want) {
                    const std::string_view from =
                        pom2::profileNameForMachineId(r.machineId());
                    pom2::log().error("CLI",
                        "--snapshot-load: refused " + a.pathS + " — taken on " +
                        (from.empty() ? std::string("another machine")
                                      : std::string(from)) +
                        ", this session is " +
                        std::string(pom2::profileNameForMachineId(want)));
                    ok = false;
                    break;
                }
                const auto res =
                    pom2::restoreMachineState(r, st.cpu(), st.memory());
                // Backwards cycleCounter jump: flush the speaker (its
                // cursor only snaps forward — audio would stay muted until
                // the counter re-passes it) and drop the stale rewind ring.
                if (!res.ok) {
                    pom2::log().error("CLI", "--snapshot-load: " + res.error);
                    ok = false;
                    break;
                }
                // Successful load abandons the former timeline. A failed one
                // is transactionally rolled back, so preserve audio + rewind.
                // One call for every free-running audio device — the same
                // one the rewind transport and the AI server use.
                emu.noteTimeJump();
                emu.rewind().clear();
                pom2::log().info("CLI",
                    "--snapshot-load: restored " + a.pathS);
                break;
            }
        }
        if (ok && (a.kind == CliAction::Kind::Load || a.kind == CliAction::Kind::Mount ||
                   a.kind == CliAction::Kind::SessionLoad ||
                   a.kind == CliAction::Kind::SnapshotLoad))
            stored = true;
    }
    // --stop: stopped at the end, whatever came before (a failure included:
    // the machine is then held where the failure left it, for inspection).
    // Not over a --step: the queued steps own the mode, and a park would
    // cancel them.
    if (stopAtEnd && !stepped) {
        hold.settle(false);
        uint16_t pc = 0;
        { auto st = emu.lockState(); pc = st.cpu().getProgramCounter(); }
        char buf[64];
        std::snprintf(buf, sizeof(buf), "--stop: stopped at $%04X", pc);
        pom2::log().info("CLI", buf);
        // "Show where": the Debugger comes forward on this PC, as at a
        // breakpoint (main.cpp opened it; opening alone left it behind
        // another tab of its dock).
        emu.announceDebuggerStop();
    }
}

} // namespace pom2
