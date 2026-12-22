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

// ProgramLoad — see the header.

#include "ProgramLoad.h"

#include "AppleSingle.h"
#include "DebuggerPatch.h"
#include "HostFileTag.h"
#include "M6502.h"
#include "Memory.h"
#include "Utf8Path.h"

#include <cstdio>
#include <filesystem>
#include <fstream>

namespace pom2 {

const char* const kRebuildingRefusal =
    "the machine is being switched to another model: nothing was loaded or "
    "started; retry once the switch is done";
const char* const kRebuildingStartRefusal =
    "the machine began switching to another model after the program was "
    "stored: it was not started (what was already loaded stays in memory "
    "until the switch resets it); retry once the switch is done";

bool readProgramImage(const std::string& path, int explicitAddress,
                      ProgramImage& out, std::string& error, DebugBank bank)
{
    if (bank.kind != DebugBank::Any && !loadableBank(bank)) {
        error = "bank " + bank.text() + " cannot be loaded into (main, auxN, lcN or auxNlcN)";
        return false;
    }
    std::ifstream f(pom2::fsPath(path), std::ios::binary);
    if (!f) { error = "cannot open " + path; return false; }
    // Reject oversized sources before allocating, so an unbounded file (e.g.
    // /dev/zero) or a multi-GB file can't exhaust memory. A 6502 image can be
    // at most 64 KiB; the address+size check below still applies.
    std::vector<std::uint8_t> bytes(0x10001);
    f.read(reinterpret_cast<char*>(bytes.data()),
           static_cast<std::streamsize>(bytes.size()));
    if (f.bad()) { error = "cannot read " + path; return false; }
    bytes.resize(static_cast<std::size_t>(f.gcount()));
    if (bytes.size() > 0x10000) { error = "file exceeds 64 KiB: " + path; return false; }
    if (bytes.empty())          { error = "file is empty: " + path;      return false; }

    long address = explicitAddress;
    // cc65's apple2 output: the program is inside, and so is its address. The
    // wrapper used to be stored as it was and run as a BRK.
    if (applesingle::looksLikeAppleSingle(bytes.data(), bytes.size())) {
        applesingle::File as;
        if (!applesingle::decode(bytes, as, error)) { error = path + ": " + error; return false; }
        if (address < 0 && as.hasProdosInfo) address = static_cast<long>(as.auxType & 0xFFFF);
        bytes = std::move(as.data);
        if (bytes.empty()) { error = "file is empty: " + path; return false; }
    }
    bool fromName = false;
    if (address < 0) {
        // The address the file's own name carries — HostFileTag.h, the ONE
        // convention POM2 spells a type and an aux with on the host side.
        // Not invented here: pom2_dos33 / pom2_prodos `get` and the ProDOS
        // host folder already name a B file this way.
        std::string name = pom2::utf8(pom2::fsPath(path).filename());
        std::uint8_t  type = 0;
        std::uint16_t aux  = 0;
        if (!stripHostFileTag(name, type, aux)) {
            error = path + " carries no address: give it as ADDR:PATH, or name the "
                    "file NAME#06AAAA (ProDOS type BIN, AAAA = the load address in hex)";
            return false;
        }
        if (type != 0x06 && type != 0xFF) {
            char why[160];
            std::snprintf(why, sizeof why,
                          "the #%02X%04X tag names ProDOS type $%02X, whose aux is not a "
                          "load address (only BIN $06 and SYS $FF are)",
                          static_cast<unsigned>(type), static_cast<unsigned>(aux),
                          static_cast<unsigned>(type));
            error = why;
            return false;
        }
        address  = aux;
        fromName = true;
    }
    const std::size_t first = static_cast<std::size_t>(address);
    const std::size_t last  = first + bytes.size();          // exclusive
    if (last > 0x10000) { error = "the program overflows $FFFF"; return false; }
    // ── $C000-$CFFF is the I/O page, not memory ─────────────────────────
    // `--load` used to store every byte through memWrite(), which is the CPU
    // BUS. A span crossing the I/O page therefore EXECUTED soft switches on
    // its way past: `--load 0:image` of a 64 KiB dump flipped RAMRD/RAMWRT/
    // 80STORE/ALTZP, spun up the Disk II motor and stepped its head, and
    // then wrote the rest of the file through whatever memory map it had
    // just built. There is no honest way to "load" a byte into a soft
    // switch, so refuse the span instead of half-doing it.
    if (first < 0xD000 && last > 0xC000) {
        char why[160];
        std::snprintf(why, sizeof(why),
                      "$%04X-$%04X crosses the $C000-$CFFF I/O page (writing there "
                      "executes soft switches, it does not store bytes)",
                      static_cast<unsigned>(first), static_cast<unsigned>(last - 1));
        error = why;
        return false;
    }
    if (bank.kind != DebugBank::Any) {
        const bool lc = bank.kind == DebugBank::Language || bank.kind == DebugBank::AuxLanguage;
        char why[176] = {};
        if (!lc && last > 0xC000)
            std::snprintf(why, sizeof why, "bank %s covers $0000-$BFFF, not $%04X-$%04X",
                          bank.text().c_str(), static_cast<unsigned>(first), static_cast<unsigned>(last - 1));
        else if (lc && first < 0xD000)
            std::snprintf(why, sizeof why, "bank %s covers $D000-$FFFF, not $%04X", bank.text().c_str(),
                          static_cast<unsigned>(first));
        else if (lc && first < 0xE000 && bank.segment != 1 && bank.segment != 2)
            std::snprintf(why, sizeof why, "at $%04X name the $D000 bank: lc1 or lc2 (lc0 is $E000-$FFFF)",
                          static_cast<unsigned>(first));
        if (why[0]) { error = why; return false; }
    }
    out.bytes           = std::move(bytes);
    out.address         = static_cast<std::uint16_t>(address);
    out.addressFromName = fromName;
    out.bank            = bank;
    return true;
}

bool storeProgramImage(EmulationController& emu, const ProgramImage& image,
                       std::string& error)
{
    bool     landed = true;
    uint16_t lostAt = 0;
    {
        auto st = emu.lockState();
        // A profile switch in progress (EmulationController.h,
        // beginMachineRebuild) clears RAM and resets the CPU in its own lock
        // scopes: a store landing between them is half kept, half reset, and
        // the start that follows would be refused anyway. Refuse here, with a
        // reason both callers already report, before a byte is written.
        if (emu.machineRebuilding()) {
            error = kRebuildingRefusal;
            return false;
        }
        // A bank named: the physical cells, all or nothing, whatever the
        // language card or RAMWRT map there now (DebuggerPatch.h). A hand
        // edit like the Assemble tab's patch: the rewind ring goes too, its
        // frames would put the old bytes back under a Step Back.
        if (image.bank.kind != DebugBank::Any) {
            if (!writePhysicalRam(st.memory(), {image.address, image.bank},
                                  image.bytes.data(), image.bytes.size())) {
                error = "this machine has no " + image.bank.text() +
                        " RAM there (aux needs a //e; a RamWorks bank must be the one selected)";
                return false;
            }
            emu.rewind().clear();
            emu.noteChangedByHand();
            return true;
        }
        for (std::size_t i = 0; i < image.bytes.size(); ++i) {
            const uint16_t addr = static_cast<uint16_t>(image.address + i);
            // Below $C000 the store must bypass the bus too — memWrite there
            // routes to aux under 80STORE/RAMWRT, so a load landed in the
            // wrong bank depending on what the guest happened to have set.
            // Above $CFFF the bus write is the right one: it is the language
            // card's own paging, which is what a load at $D000 means.
            if (addr < 0xC000) { st.memory().writeRamUnchecked(addr, image.bytes[i]); continue; }
            st.memory().memWrite(addr, image.bytes[i]);
            // …but the language card powers up reading ROM and WRITE
            // PROTECTED, so every byte of a `--load D000:` evaporated while
            // the log line said "wrote N bytes" — and a following `--run
            // D000` then jumped into Applesoft, or into a BRK storm on a
            // machine with no ROM. Read it back and refuse rather than lie.
            // (A guest that left the LC at $C081 — write RAM, read ROM —
            // trips this too; the answer there is $C083, and a false refusal
            // beats a silent one.)
            if (st.memory().memRead(addr) != image.bytes[i]) {
                landed = false;
                lostAt = addr;
                break;
            }
        }
        // A Step Back must not silently undo this (the AI /mem rule).
        emu.noteChangedByHand();
    }
    if (!landed) {
        char why[176];
        std::snprintf(why, sizeof(why),
                      "the byte at $%04X does not read back — the language card "
                      "is not mapped as readable RAM there (bank it in with $C083 "
                      "before loading)",
                      static_cast<unsigned>(lostAt));
        error = why;
        return false;
    }
    return true;
}

bool startProgramAt(EmulationController& emu, std::uint16_t address)
{
    auto st = emu.lockState();
    // Refused during a rebuild (a profile switch, a slot rebuild): its reset
    // would put the PC back on the reset vector, and a run set here started
    // the worker on a half-built machine. The decision and the mode store are
    // ONE step under the gate's lock (trySetRunning): a bare check first left
    // a window in which the switch began, the store was quietly deferred, and
    // this returned true for a program the switch then reset away. The mode
    // goes first and the PC after it, both under `stateMtx`: the worker runs
    // nothing until the lock is released, so it starts at `address`, and a
    // refusal has changed nothing.
    if (!emu.trySetRunning()) return false;
    st.cpu().setProgramCounter(address);
    st.cpu().setHalted(false);
    emu.noteChangedByHand();
    return true;
}

bool pointProgramAt(EmulationController& emu, std::uint16_t address)
{
    auto st = emu.lockState();
    // As startProgramAt, minus the mode: with no store to make atomic with
    // the check, a rebuild that begins after it is simply a later event, and
    // its reset (which needs `stateMtx`) lands after this PC either way.
    if (emu.machineRebuilding()) return false;
    st.cpu().setProgramCounter(address);
    st.cpu().setHalted(false);
    emu.noteChangedByHand();
    return true;
}

void MachineHold::engage()
{
    if (engaged_) return;
    engaged_    = true;
    decided_    = false;
    // Registered FIRST, under the controller's gate lock: from here a
    // start() — the end of a profile switch or a slot rebuild, before or
    // during this sequence — leaves the worker parked and owes the run to
    // the hold (EmulationController::holdMachine). Read the mode only after:
    // a start that stored Running before the registration is then seen
    // here and stopped below.
    emu_.holdMachine();
    // Running only: a Step burst in flight is cancelled by the park, and
    // resuming it as a free run would be a mode nobody asked for.
    const auto mode = emu_.getMode();
    wasRunning_ = mode == EmulationController::Mode::Running;
    // stop(), not setMode(Stopped): it returns once the worker has PARKED,
    // so not one more instruction runs after this line — setMode alone lets
    // the chunk in flight finish whenever the lock next frees.
    if (mode != EmulationController::Mode::Stopped) emu_.stop();
}

void MachineHold::handOver()
{
    if (!engaged_) return;
    engaged_ = false;
    (void)emu_.releaseMachineHold();   // the sequence set the mode itself
}

void MachineHold::settle(bool running)
{
    engage();
    wasRunning_ = running;
    decided_    = true;
}

bool MachineHold::resume()
{
    if (!engaged_) return false;
    engaged_ = false;
    // A start() owed to the holds (a rebuild that ended while this one was
    // engaged) runs the machine as the rebuild meant to — unless the
    // sequence decided how it ends (settle).
    // Not the last hold: another sequence still needs the worker parked, so
    // this one's run is handed to it (releaseMachineHold) and nothing starts.
    // An explicit "end stopped" (settle(false)) outranks every run, whichever
    // hold is the last let go: it is handed on like a run is, and the last
    // hold honours it unless its own sequence decided otherwise.
    bool last = true, stopDecided = false;
    const bool owed = emu_.releaseMachineHold(wasRunning_, &last,
                                              decided_ && !wasRunning_, &stopDecided);
    if (!last) return false;
    const bool run = decided_ ? wasRunning_ : ((wasRunning_ || owed) && !stopDecided);
    if (run) emu_.setMode(EmulationController::Mode::Running);
    return run;
}

} // namespace pom2
