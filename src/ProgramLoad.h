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

// ProgramLoad — put a freshly assembled program into a machine from outside
// it: read the file, find its address, store it in RAM, start it, and keep
// the machine still while all of that happens.
//
// Two callers, one set of rules: the command line (`--load`, `--run`,
// CliRunner.cpp) and the AI control server (`POST /program/load`,
// AiControlServer_Program.cpp). The store rules below were learned one bug at
// a time in CliRunner and copied by hand into `/mem`; a third copy is how
// they would drift, so they live here.
//
// The hold is the part that was missing everywhere. A cross-development loop
// restores a session saved at "part 5 is loaded" and writes the new part 5
// over it — and the CPU worker kept running between the two. Measured with
// `--cpu-max` on the build of 2026-11-29: the restored code ran for
// hundreds of iterations before `--load` landed, three runs out of three,
// and once it was caught mid-way (the restored code still running after the
// restore). At normal speed 0 runs out of 5 showed it; disk turbo, engaged
// while a drive spins, pushes the worker towards --cpu-max. Nothing
// the guest did in that window — a soft switch, a zero-page pointer, a write
// into the area being loaded — was undone by the load.

#ifndef POM2_PROGRAM_LOAD_H
#define POM2_PROGRAM_LOAD_H

#include "DebugAddress.h"
#include "EmulationController.h"

#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {

/// A program file read and placed, not yet stored.
struct ProgramImage {
    std::vector<std::uint8_t> bytes;
    std::uint16_t address = 0;
    /// True when the address came from the file name's `#TTAAAA` tag.
    bool addressFromName = false;
    /// A bank named by the caller (`--load lc2:D000:file`, POST
    /// /program/load's "bank"): the bytes go to that bank's physical cells
    /// whatever is mapped (DebuggerPatch.h physicalRamCell). Any: the
    /// mapping rules of storeProgramImage, unchanged.
    DebugBank bank{};
};

/// Read `path` — a raw binary, at most 64 KiB. `explicitAddress` >= 0 is
/// where it goes; -1 takes the address from the name's `#06AAAA` tag
/// (HostFileTag.h — the project's one convention, CiderPress's; the tag
/// ends the name: `PART5#066000`, `DEMO.BIN#060800`). Only a BIN ($06) or
/// SYS ($FF) tag is an address: a TXT's aux is a record length. Refuses a
/// span that crosses `$C000-$CFFF` or runs past `$FFFF`, before anything is
/// touched. No lock taken.
///
/// `bank` (docs/debugger-banks.md): main or auxN keep the span below $C000;
/// lcN or auxNlcN put it at $D000-$FFFF, a span from $D000 needing bank 1 or
/// 2 there ($E000-$FFFF is the card's shared 8 KB whichever is named). Any
/// other bank is refused here, before anything is touched.
bool readProgramImage(const std::string& path, int explicitAddress,
                      ProgramImage& out, std::string& error, DebugBank bank = {});

/// The refusal storeProgramImage reports while a profile switch rebuilds the
/// machine (EmulationController::machineRebuilding).
extern const char* const kRebuildingRefusal;
/// `/mem?bank=aux` where the machine has no aux RAM: physicalRamCell's rule
/// (DebuggerPatch.h) — a ][ / ][+, or a RamWorks bank that is not installed.
inline constexpr const char* kNoAuxRefusal =
    "this machine has no aux RAM there (aux needs a //e, and the selected "
    "RamWorks bank must be installed)";
/// The refusal a start (startProgramAt, pointProgramAt) reports when the
/// rebuild began AFTER the program was stored: unlike kRebuildingRefusal,
/// it does not say nothing was loaded — the bytes are in memory, and so is
/// anything restored or mounted before them.
extern const char* const kRebuildingStartRefusal;

/// Store `image` (takes `stateMutex`). Below `$C000` it lands in MAIN RAM
/// whatever the guest's RAMWRT / 80STORE say — never through the CPU bus,
/// which would route it to aux. Above `$CFFF` it goes through the language
/// card's own paging, as a `$D000` load means, and every byte must read
/// back: an LC that is ROM or write-protected there is a refusal, not a
/// silent no-op. With a bank (ProgramImage::bank) every byte goes to that
/// bank's physical cell instead — no bus cycle, so a write-protected card or
/// the other $D000 bank mapped does not stop it; refused, nothing written,
/// when the machine has no such cell (aux on a ][+, a RamWorks bank not
/// selected) — and the rewind ring is cleared, as the Assemble tab's patch
/// does. Marks the machine as changed by hand. Refused, nothing
/// written, while a profile switch is rebuilding the machine
/// (`kRebuildingRefusal`).
bool storeProgramImage(EmulationController& emu, const ProgramImage& image,
                       std::string& error);

/// Point the CPU at `address` and let it run: the PC and nothing else — A,
/// X, Y, P, SP and the stack keep what the machine holds, as a JMP from the
/// guest's own loader would — plus a WAI/STP halt cleared, since "run from
/// here" cannot mean "stay halted". Sets the controller Running. False —
/// nothing changed — while a profile switch is rebuilding the machine: its
/// reset would undo the PC (report `kRebuildingStartRefusal` when
/// something was stored before it, `kRebuildingRefusal` otherwise).
bool startProgramAt(EmulationController& emu, std::uint16_t address);

/// The same PC (and halt cleared) WITHOUT running: the machine stays as it
/// is, stopped at `address` before its first instruction — `--run ADDR
/// --stop`, `POST /program/load` with `"stopped": true`. False, as
/// startProgramAt, during a profile switch.
bool pointProgramAt(EmulationController& emu, std::uint16_t address);

/// Keeps the CPU worker parked across a scripted sequence — a session or
/// snapshot load, then a program store, then a start — so the machine
/// executes nothing in between. `engage()` parks it (once; a machine
/// already stopped stays as it is), and keeps it parked against the start()
/// that ends a profile switch or a slot rebuild. A start hands control over
/// (`handOver()`: the start set the mode). Otherwise the hold puts the
/// machine back the way it found it, at `resume()` or at destruction —
/// a failed sequence included.
class MachineHold {
public:
    explicit MachineHold(EmulationController& emu) : emu_(emu) {}
    ~MachineHold() { resume(); }
    MachineHold(const MachineHold&) = delete;
    MachineHold& operator=(const MachineHold&) = delete;

    /// Park the worker (blocks until it has parked; never call it with
    /// `stateMutex` held). Idempotent.
    void engage();
    /// Restart the machine if it was running when engaged — or if a profile
    /// switch or slot rebuild ended while it was engaged: the rebuild's own
    /// start() left the worker parked for the hold and owes it the run
    /// (EmulationController::holdMachine). During a rebuild the restart is
    /// deferred by the controller's rebuild gate and left to the rebuild
    /// (EmulationController::beginMachineRebuild). True when it asked for
    /// the run — what a reply must report, rather than the mode read just
    /// after, which a deferred run has not changed yet.
    /// When ANOTHER hold is still engaged, nothing starts: this hold's run is
    /// handed to the last one let go (EmulationController::
    /// releaseMachineHold), and false is returned though the machine may run
    /// later. A Boot pressed under a hold owes it the run too (runAfterBoot).
    /// settle(false) — an explicit "end stopped" — outranks every run owed,
    /// whichever hold is let go last; handOver() discards an owed run (its
    /// sequence set the mode itself).
    bool resume();
    /// The sequence decided the mode itself (a start, a step): forget it.
    void handOver();
    /// The sequence decided how it ENDS, still held until then: running or
    /// stopped at resume() / destruction, whatever the machine was doing
    /// when it was engaged or a rebuild owed it. A session's recorded run
    /// state, `--stop`.
    void settle(bool running);
    bool engaged() const { return engaged_; }
    /// The mode resume() will give back (meaningful while engaged), not
    /// counting a run a rebuild may still owe the hold at its release.
    bool resumesRunning() const { return wasRunning_; }

private:
    EmulationController& emu_;
    bool engaged_    = false;
    bool wasRunning_ = false;
    bool decided_    = false;   ///< settle() chose the end: an owed run is not taken
};

} // namespace pom2

#endif // POM2_PROGRAM_LOAD_H
