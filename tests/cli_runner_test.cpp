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

// CliRunner — the Phase-C deferred-action runner against a live machine.
//
// The sibling cli_kiosk_test.cpp pins the PARSER. This one pins what the
// parsed plan then does, which is where two hunt-#4 defects lived:
//
//   #9  `--load` stored every byte through memWrite() — the CPU BUS. A span
//       crossing $C000-$CFFF therefore EXECUTED soft switches on its way
//       past instead of storing bytes: RAMRD/RAMWRT/80STORE/ALTZP flipped,
//       the Disk II motor spun up, and the remainder of the file was then
//       written through whatever memory map the file's own bytes had just
//       built. Below $C000 it also routed to AUX whenever the guest happened
//       to have RAMWRT set.
//
//   #23 `runDeferredActions` never short-circuited, though CliDispatcher.h
//       promises it does. A failed `--load` followed by `--run` jumped the
//       CPU into zero RAM and left the window showing a "running" Apple II.

#include "CliDispatcher.h"
#include "CpuClock.h"
#include "Debugger.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "EmulationController.h"
#include "Logger.h"
#include "MediaAutosave.h"
#include "M6502.h"
#include "Memory.h"
#include "ProgramLoad.h"
#include "SystemProfile.h"
#include "TestTempPath.h"
#include "TestTimeScale.h"
#include "Utf8Path.h"

#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace fs = std::filesystem;

namespace {

int failures = 0;
void check(bool cond, const char* what)
{
    if (cond) std::printf("[ OK ] %s\n", what);
    else    { std::printf("FAIL: %s\n", what); ++failures; }
}

fs::path writeBlob(const char* name, const std::vector<uint8_t>& bytes)
{
    const auto p = pom2test::tempDir() / name;
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    return p;
}

pom2::CliAction loadAction(int addr, const fs::path& p)
{
    pom2::CliAction a{};
    a.kind = pom2::CliAction::Kind::Load;
    a.addressI = addr;
    a.pathS = p.string();
    return a;
}

// ── #9: a --load spanning the I/O page must be refused, not executed ────
void testLoadRefusesTheIoPage()
{
    EmulationController ctrl;
    // 64 KiB of $A9 — a byte that, written to $C001/$C003/$C005…, is simply
    // "any write", which is all a soft switch needs.
    const auto blob = writeBlob("pom2_cli_load_full.bin",
                                std::vector<uint8_t>(0x10000, 0xA9));

    // Sanity: the machine starts with the IIe paging switches clear.
    {
        auto st = ctrl.lockState();
        st.memory().setIIEMode(true);
        st.memory().resetSoftSwitches();
        check((st.memory().memRead(0xC013) & 0x80) == 0,
              "RAMRD starts clear");
        check((st.memory().memRead(0xC018) & 0x80) == 0,
              "80STORE starts clear");
    }

    std::vector<pom2::CliAction> acts{loadAction(0x0000, blob)};
    pom2::runDeferredActions(acts, ctrl);

    auto st = ctrl.lockState();
    check((st.memory().memRead(0xC013) & 0x80) == 0,
          "--load across $C000 does not set RAMRD");
    check((st.memory().memRead(0xC018) & 0x80) == 0,
          "--load across $C000 does not set 80STORE");
    // The whole span is refused, so nothing at all landed.
    check(st.memory().peekMainRam(0x0800) == 0x00,
          "and the refused --load stores nothing");

    std::error_code ec;
    fs::remove(blob, ec);
}

// ── #9 (second leg): a --load below $C000 lands in MAIN, not aux ────────
void testLoadBypassesAuxPaging()
{
    EmulationController ctrl;
    {
        auto st = ctrl.lockState();
        st.memory().setIIEMode(true);
        st.memory().resetSoftSwitches();
        // The guest happens to be writing to aux: RAMWRT on.
        st.memory().memWrite(0xC005, 0x00);   // SETRAMWRT
    }
    const auto blob = writeBlob("pom2_cli_load_small.bin",
                                std::vector<uint8_t>{0xDE, 0xAD, 0xBE, 0xEF});
    std::vector<pom2::CliAction> acts{loadAction(0x0800, blob)};
    pom2::runDeferredActions(acts, ctrl);
    {
        auto st = ctrl.lockState();
        check(st.memory().peekMainRam(0x0800) == 0xDE &&
              st.memory().peekMainRam(0x0803) == 0xEF,
              "--load lands in MAIN RAM regardless of RAMWRT");
    }
    std::error_code ec;
    fs::remove(blob, ec);
}

// ── #23: a failed action stops the ones after it ────────────────────────
void testFirstFailureShortCircuits()
{
    EmulationController ctrl;
    {
        auto st = ctrl.lockState();
        st.cpu().setProgramCounter(0x1234);
    }
    std::vector<pom2::CliAction> acts;
    acts.push_back(loadAction(0x2000,
                              pom2test::tempDir() / "pom2_no_such_file.bin"));
    pom2::CliAction run{};
    run.kind = pom2::CliAction::Kind::Run;
    run.addressI = 0x2000;
    acts.push_back(run);

    pom2::runDeferredActions(acts, ctrl);

    auto st = ctrl.lockState();
    check(st.cpu().getProgramCounter() == 0x1234,
          "--run after a failed --load never jumps");
    check(ctrl.getMode() != EmulationController::Mode::Running,
          "and the machine is not started into zero RAM");
}

// `--load D000:` on a language card that powers up reading ROM and write
// protected stored nothing, logged "wrote N bytes", and let `--run D000`
// jump into whatever is there. It must refuse (and short-circuit) unless
// the bytes read back; with the LC banked in read/write it succeeds.
void testLoadAboveCfffMustReadBack()
{
    const fs::path blob = pom2test::tempDir() / "pom2_cli_lc.bin";
    {
        std::ofstream f(blob, std::ios::binary | std::ios::trunc);
        const unsigned char b[] = { 0xAA, 0xBB, 0xCC, 0xDD };
        f.write(reinterpret_cast<const char*>(b), sizeof b);
    }
    {
        EmulationController ctrl;
        { auto st = ctrl.lockState(); st.cpu().setProgramCounter(0x1234); }
        std::vector<pom2::CliAction> acts;
        acts.push_back(loadAction(0xD000, blob));
        pom2::CliAction run{};
        run.kind = pom2::CliAction::Kind::Run;
        run.addressI = 0xD000;
        acts.push_back(run);
        pom2::runDeferredActions(acts, ctrl);
        auto st = ctrl.lockState();
        check(st.memory().memRead(0xD000) != 0xAA,
              "the byte did not land — the LC is ROM/write-protected at power-on");
        check(st.cpu().getProgramCounter() == 0x1234,
              "--run after a refused --load D000 never jumps");
    }
    {
        EmulationController ctrl;
        {
            auto st = ctrl.lockState();
            (void)st.memory().memRead(0xC083);        // LC: read RAM, write RAM
            (void)st.memory().memRead(0xC083);
        }
        std::vector<pom2::CliAction> acts;
        acts.push_back(loadAction(0xD000, blob));
        pom2::runDeferredActions(acts, ctrl);
        auto st = ctrl.lockState();
        check(st.memory().memRead(0xD000) == 0xAA && st.memory().memRead(0xD003) == 0xDD,
              "with the LC banked in read/write the same --load lands");
    }
    std::error_code ec;
    fs::remove(blob, ec);
}

// A clean sequence still runs to the end — the short-circuit must not turn
// into "the first action is the only action".
void testHealthySequenceStillRuns()
{
    EmulationController ctrl;
    const auto blob = writeBlob("pom2_cli_load_ok.bin",
                                std::vector<uint8_t>{0xEA, 0xEA, 0xEA});
    std::vector<pom2::CliAction> acts{loadAction(0x0300, blob)};
    pom2::CliAction run{};
    run.kind = pom2::CliAction::Kind::Run;
    run.addressI = 0x0300;
    acts.push_back(run);

    pom2::runDeferredActions(acts, ctrl);
    {
        auto st = ctrl.lockState();
        check(st.memory().peekMainRam(0x0300) == 0xEA, "a good --load lands");
        check(st.cpu().getProgramCounter() == 0x0300,
              "and the --run after it still fires");
    }
    std::error_code ec;
    fs::remove(blob, ec);
}

// ── #6: --save-tape's path resolver (its only pure piece) ───────────────
void testResolveSaveTapePath()
{
    using pom2::CliSaveTapeFormat;
    check(pom2::resolveSaveTapePath("out", CliSaveTapeFormat::NoHint) == "out.aci",
          "--save-tape defaults to .aci");
    check(pom2::resolveSaveTapePath("out", CliSaveTapeFormat::Wav) == "out.wav",
          "--save-tape-format wav appends .wav");
    check(pom2::resolveSaveTapePath("out.WAV", CliSaveTapeFormat::Aci) == "out.WAV",
          "an explicit extension wins over the format hint");
    check(pom2::resolveSaveTapePath("", CliSaveTapeFormat::Wav).empty(),
          "an empty path stays empty");
}

void testSessionActions()
{
    EmulationController ctrl;
    ctrl.setMachineId(pom2::snapshotMachineId(pom2::SystemProfile::AppleIIPlus));
    const std::string path = pom2test::tempPath("pom2-cli-roundtrip.pom2session");
    { auto st = ctrl.lockState(); st.cpu().setProgramCounter(0x2468); }
    pom2::CliAction save{}; save.kind = pom2::CliAction::Kind::SessionSave; save.pathS = path;
    pom2::runDeferredActions({save}, ctrl);
    check(fs::exists(path), "--session-save writes the bundle");
    { auto st = ctrl.lockState(); st.cpu().setProgramCounter(0x1357); }
    pom2::CliAction load{}; load.kind = pom2::CliAction::Kind::SessionLoad; load.pathS = path;
    pom2::runDeferredActions({load}, ctrl);
    { auto st = ctrl.lockState(); check(st.cpu().getProgramCounter() == 0x2468, "--session-load restores the bundle"); }
    load.pathS += ".missing";
    pom2::CliAction run{}; run.kind = pom2::CliAction::Kind::Run; run.addressI = 0x2000;
    pom2::runDeferredActions({load, run}, ctrl);
    { auto st = ctrl.lockState(); check(st.cpu().getProgramCounter() == 0x2468, "failed --session-load stops subsequent actions"); }
    std::error_code ec;
    fs::remove(path, ec);
}

// --trace-brk used to be parsed and then dropped ("not yet wired in M6502")
// although M6502 had the trace all along: the runner must switch it on.
void testTraceBrkEnablesTheCpuTrace()
{
    EmulationController ctrl;
    { auto st = ctrl.lockState(); st.cpu().setDebugBrkTrace(false); }
    pom2::CliAction trace{};
    trace.kind = pom2::CliAction::Kind::TraceBrk;
    pom2::runDeferredActions({trace}, ctrl);
    auto st = ctrl.lockState();
    check(st.cpu().getDebugBrkTrace(), "--trace-brk turns the CPU's BRK trace on");
}

// ── The cross-development gesture: restore, overwrite, jump — held ──────
// `--session-load part4 --load 6000:part5.bin --run 6000`. The worker used to
// run between the three: the restored part kept executing until the new
// bytes landed (measured with --cpu-max: hundreds of iterations, 3 runs out
// of 3). Pinned deterministically by saving a SECOND session inside the held
// sequence: it must be the first one to the instruction — same PC, same
// counter — with only the new program's bytes changed.
void poke(EmulationController& ctrl, uint16_t at, const std::vector<uint8_t>& bytes)
{
    auto st = ctrl.lockState();
    for (std::size_t i = 0; i < bytes.size(); ++i)
        st.memory().writeRamUnchecked(static_cast<uint16_t>(at + i), bytes[i]);
}

// Runs until $0300 holds `want` or the guest has had 4 000 000 cycles (~20
// revolutions of a platter), and returns the byte: a marker that is absent is
// then absent after that much machine time. The wall clock is only a backstop,
// and reaching it is a failure.
uint8_t markerAfterRun(EmulationController& ctrl, uint8_t want)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(60 * pom2test::timeScale());
    uint64_t from = 0;
    { auto st = ctrl.lockState(); from = st.memory().getCycleCounter(); }
    for (;;) {
        uint8_t marker = 0;
        bool ranOut = false;
        {
            auto st = ctrl.lockState();
            marker = st.memory().peekMainRam(0x0300);
            ranOut = st.memory().getCycleCounter() - from > 4000000;
        }
        if (marker == want || ranOut) return marker;
        if (std::chrono::steady_clock::now() >= end) {
            check(false, "the guest had its 4 000 000 cycles before the backstop");
            return marker;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void testSessionLoadRunIsOneGesture()
{
    // Part 4, resident at $6000: LDA #$AA / STA $0300 / INC $0301 / JMP $6005.
    // Part 5, freshly assembled:  LDA #$BB / STA $0300 / INC $0302 / JMP $6005.
    const std::vector<uint8_t> part4{0xA9,0xAA,0x8D,0x00,0x03,0xEE,0x01,0x03,0x4C,0x05,0x60};
    const std::vector<uint8_t> part5{0xA9,0xBB,0x8D,0x00,0x03,0xEE,0x02,0x03,0x4C,0x05,0x60};
    const auto id = pom2::snapshotMachineId(pom2::SystemProfile::AppleIIPlus);
    const std::string first  = pom2test::tempPath("pom2-cli-hold-part4.pom2session");
    const std::string second = pom2test::tempPath("pom2-cli-hold-check.pom2session");
    const auto bin = writeBlob("pom2_cli_hold_part5.bin", part5);
    {
        EmulationController ctrl;
        ctrl.setMachineId(id);
        poke(ctrl, 0x6000, part4);
        poke(ctrl, 0x0300, {0x00, 0x40, 0x00});
        { auto st = ctrl.lockState(); st.cpu().setProgramCounter(0x6000); }
        pom2::CliAction save{}; save.kind = pom2::CliAction::Kind::SessionSave; save.pathS = first;
        pom2::runDeferredActions({save}, ctrl);
        check(fs::exists(first), "part 4's session is saved");
    }
    EmulationController ctrl;
    ctrl.setMachineId(id);
    ctrl.setCyclesPerFrame(POM2_MAX_CYCLES_PER_FRAME);   // a greedy worker, as disk turbo is
    poke(ctrl, 0x6000, part4);
    { auto st = ctrl.lockState(); st.cpu().setProgramCounter(0x6000); }
    ctrl.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    std::vector<pom2::CliAction> acts;
    pom2::CliAction load{}; load.kind = pom2::CliAction::Kind::SessionLoad; load.pathS = first;
    acts.push_back(load);
    acts.push_back(loadAction(0x6000, bin));
    pom2::CliAction save{}; save.kind = pom2::CliAction::Kind::SessionSave; save.pathS = second;
    acts.push_back(save);
    pom2::CliAction run{}; run.kind = pom2::CliAction::Kind::Run; run.addressI = 0x6000;
    acts.push_back(run);
    pom2::runDeferredActions(acts, ctrl);
    check(ctrl.getMode() == EmulationController::Mode::Running, "--run hands the machine back running");
    const bool ran = markerAfterRun(ctrl, 0xBB) == 0xBB;
    ctrl.stop();
    check(ran, "and part 5 runs");

    EmulationController seen;
    seen.setMachineId(id);
    pom2::CliAction reload{}; reload.kind = pom2::CliAction::Kind::SessionLoad; reload.pathS = second;
    pom2::runDeferredActions({reload}, seen);
    {
        auto st = seen.lockState();
        check(st.cpu().getProgramCounter() == 0x6000,
              "between the restore and the jump, not one instruction ran (PC)");
        check(st.memory().peekMainRam(0x0301) == 0x40 && st.memory().peekMainRam(0x0300) == 0x00,
              "nor did part 4's loop (its counter and its marker are the saved ones)");
        check(st.memory().peekMainRam(0x6001) == 0xBB && st.memory().peekMainRam(0x6006) == 0x02,
              "and part 5 sits where part 4 was");
    }
    std::error_code ec;
    fs::remove(first, ec); fs::remove(second, ec); fs::remove(bin, ec);
}

// A sequence that ends without a --run gives the machine back running, and
// one that fails does too: the hold never leaves a machine parked.
void testHoldGivesTheMachineBack()
{
    EmulationController ctrl;
    poke(ctrl, 0x0800, {0x4C, 0x00, 0x08});                // JMP $0800
    { auto st = ctrl.lockState(); st.cpu().setProgramCounter(0x0800); }
    ctrl.start();
    const auto blob = writeBlob("pom2_cli_hold_back.bin", std::vector<uint8_t>{0xEA});
    pom2::runDeferredActions({loadAction(0x0300, blob)}, ctrl);
    check(ctrl.getMode() == EmulationController::Mode::Running,
          "a --load alone leaves a running machine running");
    std::vector<pom2::CliAction> failing{
        loadAction(0x0300, pom2test::tempDir() / "pom2_no_such_part.bin")};
    pom2::CliAction run{}; run.kind = pom2::CliAction::Kind::Run; run.addressI = 0x0300;
    failing.push_back(run);
    pom2::runDeferredActions(failing, ctrl);
    check(ctrl.getMode() == EmulationController::Mode::Running,
          "a failed --load gives the machine back as it was");
    {
        auto st = ctrl.lockState();
        const uint16_t pc = st.cpu().getProgramCounter();
        check(pc >= 0x0800 && pc <= 0x0802, "and its --run never jumped");
    }
    ctrl.stop();
    std::error_code ec;
    fs::remove(blob, ec);
}

// ── --stop, and a session's run state (Grouik, 2026-11-30) ─────────────
// "If I stop at a PC and save the session, does the load resume at that PC?"
// It does now, STOPPED: a session saved stopped comes back stopped, one saved
// running comes back running (the RUNSTATE section, SessionDebugger.h). And
// `--stop` ends any sequence stopped, wherever it is written: with --run, at
// the address before its first instruction, nothing run, no breakpoint left.
void testStopEndsTheSequenceStopped()
{
    // A running machine, spinning at $0800.
    EmulationController ctrl;
    ctrl.setMachineId(pom2::snapshotMachineId(pom2::SystemProfile::AppleIIPlus));
    poke(ctrl, 0x0800, {0x4C, 0x00, 0x08});                // JMP $0800
    { auto st = ctrl.lockState(); st.cpu().setProgramCounter(0x0800); }
    ctrl.start();
    // --stop written FIRST, then --load 0300:... --run 0300.
    const auto blob = writeBlob("pom2_cli_stop.bin", std::vector<uint8_t>{0xEE, 0x10, 0x03, 0x00});
    pom2::CliAction stop{}; stop.kind = pom2::CliAction::Kind::Stop;
    pom2::CliAction run{};  run.kind = pom2::CliAction::Kind::Run; run.addressI = 0x0300;
    const uint64_t stopsBefore = ctrl.debuggerStops();
    pom2::runDeferredActions({stop, loadAction(0x0300, blob), run}, ctrl);
    check(ctrl.getMode() == EmulationController::Mode::Stopped, "--stop leaves the machine stopped");
    // Bug hunt pass 5 (2026-12-17): the Debugger was opened but stayed
    // behind the Disk Library tab; a --stop now counts as a debugger stop,
    // which is what brings the window forward on the PC.
    check(ctrl.debuggerStops() == stopsBefore + 1, "--stop brings the Debugger forward (a counted stop)");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    {
        auto st = ctrl.lockState();
        check(st.cpu().getProgramCounter() == 0x0300, "at the --run address");
        check(st.memory().peekMainRam(0x0310) == 0x00, "before its first instruction (INC $0310 not run)");
        check(!ctrl.debugger().hasBreakpoint(0x0300), "and no breakpoint is left behind");
    }

    // A session saved STOPPED comes back stopped at its PC, on a machine that
    // was running when it was loaded — not one instruction of it run.
    const std::string path = pom2test::tempPath("pom2-cli-stopped.pom2session");
    pom2::CliAction save{}; save.kind = pom2::CliAction::Kind::SessionSave; save.pathS = path;
    pom2::runDeferredActions({save}, ctrl);                // stopped at $0300
    { auto st = ctrl.lockState(); st.cpu().setProgramCounter(0x0800); }
    ctrl.setMode(EmulationController::Mode::Running);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    pom2::CliAction load{}; load.kind = pom2::CliAction::Kind::SessionLoad; load.pathS = path;
    pom2::runDeferredActions({load}, ctrl);
    check(ctrl.getMode() == EmulationController::Mode::Stopped, "a session saved stopped comes back stopped");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    {
        auto st = ctrl.lockState();
        check(st.cpu().getProgramCounter() == 0x0300, "at the saved PC");
        check(st.memory().peekMainRam(0x0310) == 0x00, "with nothing run");
    }

    // A session saved RUNNING comes back running, on a stopped machine.
    poke(ctrl, 0x0300, {0x4C, 0x00, 0x03});                // JMP $0300
    ctrl.setMode(EmulationController::Mode::Running);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    pom2::runDeferredActions({save}, ctrl);                // saved running
    ctrl.stop();
    pom2::runDeferredActions({load}, ctrl);
    check(ctrl.getMode() == EmulationController::Mode::Running, "a session saved running comes back running");
    // ...unless --stop says otherwise.
    pom2::runDeferredActions({load, stop}, ctrl);
    check(ctrl.getMode() == EmulationController::Mode::Stopped, "--stop overrides a session saved running");
    ctrl.setMode(EmulationController::Mode::Running);
    pom2::runDeferredActions({save, stop}, ctrl);
    ctrl.setMode(EmulationController::Mode::Running);
    pom2::runDeferredActions({load}, ctrl);
    check(ctrl.getMode() == EmulationController::Mode::Stopped, "--stop is recorded by --session-save in the same command");
    ctrl.stop();
    std::error_code ec;
    fs::remove(path, ec);
    fs::remove(blob, ec);
}

// `--load PATH` with no address: the name's #06AAAA tag (HostFileTag.h)
// gives it. A name with no tag, or a tag whose type has no load address, is
// refused and stops the sequence.
void testLoadTakesTheAddressFromTheName()
{
    const fs::path dir = pom2test::tempDir() / "pom2_cli_tagged";
    fs::create_directories(dir);
    const fs::path tagged = dir / "PART5#066000";
    const fs::path plain  = dir / "part5.bin";
    const fs::path text   = dir / "NOTES#040010";
    for (const auto& p : {tagged, plain, text}) {
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        f.put(static_cast<char>(0x60));
    }
    EmulationController ctrl;
    pom2::CliAction load{}; load.kind = pom2::CliAction::Kind::Load;
    load.addressI = -1; load.pathS = tagged.string();
    pom2::runDeferredActions({load}, ctrl);
    { auto st = ctrl.lockState(); check(st.memory().peekMainRam(0x6000) == 0x60,
                                        "PART5#066000 lands at $6000"); }
    for (const auto& p : {plain, text}) {
        { auto st = ctrl.lockState(); st.cpu().setProgramCounter(0x1234); }
        load.pathS = p.string();
        pom2::CliAction run{}; run.kind = pom2::CliAction::Kind::Run; run.addressI = 0x6000;
        pom2::runDeferredActions({load, run}, ctrl);
        auto st = ctrl.lockState();
        check(st.cpu().getProgramCounter() == 0x1234,
              "no tag, or a TXT tag, is refused and the --run after it never jumps");
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
}

// `--load lc2:D000:file`, `--load aux0:2000:file`: the bank the debugger's
// syntax names (docs/debugger-banks.md), its physical cells whatever is
// mapped — the language card write-protected and reading ROM, bank 1 or
// RAMWRT off. A plain `--load D000:` keeps its read-back refusal; a Windows
// drive and a URL scheme are not banks.
void testLoadIntoANamedBank()
{
    const fs::path blob = writeBlob("pom2_cli_bank.bin", {0xAA, 0xBB});
    const std::string p = blob.string();
    const auto parse = [](std::vector<std::string> args) {
        args.insert(args.begin(), "POM2");
        std::vector<char*> argv;
        for (auto& a : args) argv.push_back(a.data());
        bool help = false;
        return pom2::parseCli(static_cast<int>(argv.size()), argv.data(), help);
    };
    const auto plan = parse({"--load", "lc2:D000:" + p});
    check(plan && plan->deferredActions.size() == 1 &&
          plan->deferredActions[0].bank == pom2::DebugBank{pom2::DebugBank::Language, 0, 2} &&
          plan->deferredActions[0].addressI == 0xD000,
          "--load lc2:D000:file parses the bank and the address");
    const auto plain = parse({"--load", "D000:" + p});
    check(plain && plain->deferredActions[0].bank.kind == pom2::DebugBank::Any &&
          plain->deferredActions[0].addressI == 0xD000, "--load D000:file has no bank");
    const auto drive = parse({"--load", "C:\\demo\\PART5#066000"});
    check(drive && drive->deferredActions[0].bank.kind == pom2::DebugBank::Any &&
          drive->deferredActions[0].addressI == -1, "a Windows drive letter is no bank");
    check(!parse({"--load", "rom0:D000:" + p}), "--load into ROM is refused");
    check(!parse({"--load", "lc2:"}), "a bank with nothing after it is refused");
    check(!parse({"--load", "http://example.org/x.bin"}), "a URL is no bank (and no address)");

    EmulationController ctrl;
    const auto run = [&](const pom2::DebugBank& bank, int addr) {
        pom2::CliAction a = loadAction(addr, blob);
        a.bank = bank;
        pom2::runDeferredActions({a}, ctrl);
    };
    uint8_t rom = 0;
    {
        auto st = ctrl.lockState();
        (void)st.memory().memRead(0xC082);                  // read ROM, write-protected
        rom = st.memory().memRead(0xD000);
    }
    run({pom2::DebugBank::Language, 0, 2}, 0xD000);
    {
        auto st = ctrl.lockState();
        check(st.memory().lcPhysical(0xD000) == 0xAA && st.memory().lcPhysical(0xD001) == 0xBB,
              "lc2:D000 lands in bank 2 with the card write-protected and ROM read");
        check(st.memory().lcPhysical(0xC000) != 0xAA, "bank 1 untouched");
        check(st.memory().memRead(0xD000) == rom, "the CPU still reads its ROM");
        (void)st.memory().memRead(0xC08B);                  // bank 1 mapped, read/write RAM
        (void)st.memory().memRead(0xC08B);
    }
    run({pom2::DebugBank::Language, 0, 2}, 0xD000 + 0x10);
    {
        auto st = ctrl.lockState();
        check(st.memory().lcPhysical(0xD010) == 0xAA && st.memory().lcPhysical(0xC010) != 0xAA,
              "lc2 with bank 1 mapped: bank 2's cell, not the mapped one");
        st.memory().setIIEMode(true);
        st.cpu().setProgramCounter(0x1234);
    }
    run({pom2::DebugBank::Aux, 0}, 0x2000);
    {
        auto st = ctrl.lockState();
        check(st.memory().auxDataMutable()[0x2000] == 0xAA && st.memory().peekMainRam(0x2000) != 0xAA,
              "aux0:2000 lands in aux with RAMWRT off");
    }
    // Refusals stop the sequence: the --run after them never jumps.
    for (const auto& [bank, addr, why] : std::vector<std::tuple<pom2::DebugBank, int, const char*>>{
             {{pom2::DebugBank::Language, 0, 2}, 0x0300, "lc2 below $D000 is refused"},
             {{pom2::DebugBank::Language, 0, 0}, 0xD000, "lc0 at $D000 is refused"},
             {{pom2::DebugBank::Main}, 0xBFFF, "main across $C000 is refused"},
             {{pom2::DebugBank::Aux, 3}, 0x2000, "a RamWorks bank not selected is refused"}}) {
        pom2::CliAction a = loadAction(addr, blob);
        a.bank = bank;
        pom2::CliAction go{}; go.kind = pom2::CliAction::Kind::Run; go.addressI = 0x0300;
        pom2::runDeferredActions({a, go}, ctrl);
        auto st = ctrl.lockState();
        check(st.cpu().getProgramCounter() == 0x1234, why);
    }
    std::error_code ec;
    fs::remove(blob, ec);
}

// ── `--session-load s --mount s6d1:new.dsk --load … --run …` ──────────────
// The disk a session embeds is the one it was saved with; the megademo's
// author has rebuilt his since. A --mount after the --session-load swaps the
// new image into the RESTORED drive, in order: restore, swap, load, run.
// Proven by the guest itself: its program counts consecutive $96 nibbles off
// the track under the head. A sector of zeros 6-and-2 encodes to 343 of them
// in a row; the rebuilt disk holds no such run. So the program finds the run
// on the session's disk, and never on the swapped one.
std::vector<uint8_t> sectorImage(bool zeros)
{
    std::vector<uint8_t> bytes(DiskImage::kBytesPerImage, 0);
    if (!zeros)
        for (std::size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<uint8_t>(i * 7 + 3);
    return bytes;
}

DiskIICard* plugDiskII(EmulationController& ctrl)
{
    auto card = std::make_unique<DiskIICard>(6);
    card->setIwmHost(false);                 // a //e-style card, no IWM hooks
    DiskIICard* raw = card.get();
    auto st = ctrl.lockState();
    st.memory().slotBus().plug(6, std::move(card));
    raw->setCpu(&st.cpu());
    return raw;
}

void testMountAfterSessionSwapsTheRestoredDrive()
{
    // Motor on, drive 1, read mode; then count $96 nibbles in a row, and at
    // 200 of them INC $0300 and spin.
    const std::vector<uint8_t> program{
        0xAD,0xE9,0xC0, 0xAD,0xEA,0xC0, 0xAD,0xEE,0xC0, 0xAD,0xEC,0xC0, // $6000
        0xA2,0x00,                                                       // $600C LDX #0
        0xAD,0xEC,0xC0, 0x10,0xFB,                                       // $600E LDA $C0EC / BPL
        0xC9,0x96, 0xD0,0x0B,                                            // $6013 CMP #$96 / BNE $6022
        0xE8, 0xE0,0xC8, 0xD0,0xF2,                                      // $6017 INX / CPX #200 / BNE
        0xEE,0x00,0x03, 0x4C,0x1F,0x60,                                  // $601C INC $0300 / JMP *
        0xA2,0x00, 0xF0,0xE8,                                            // $6022 LDX #0 / BEQ $600E
    };
    const auto id = pom2::snapshotMachineId(pom2::SystemProfile::AppleIIPlus);
    const fs::path zeros   = writeBlob("pom2_cli_swap_zeros.dsk", sectorImage(true));
    const fs::path rebuilt = writeBlob("pom2_cli_swap_rebuilt.dsk", sectorImage(false));
    const fs::path bin     = writeBlob("pom2_cli_swap_prog.bin", program);
    const std::string session = pom2test::tempPath("pom2-cli-swap.pom2session");
    {
        EmulationController ctrl;
        ctrl.setMachineId(id);
        DiskIICard* disk = plugDiskII(ctrl);
        check(disk->insertDisk(zeros.string()), "the session's disk mounts");
        poke(ctrl, 0x0300, {0x00});
        pom2::CliAction save{}; save.kind = pom2::CliAction::Kind::SessionSave; save.pathS = session;
        pom2::runDeferredActions({save}, ctrl);
        check(fs::exists(session), "the session embedding it is saved");
    }
    auto play = [&](bool swap, std::string& inDrive) {
        EmulationController ctrl;
        ctrl.setMachineId(id);
        ctrl.setCyclesPerFrame(POM2_MAX_CYCLES_PER_FRAME);
        DiskIICard* disk = plugDiskII(ctrl);
        poke(ctrl, 0x0800, {0x4C, 0x00, 0x08});                 // JMP $0800 meanwhile
        { auto st = ctrl.lockState(); st.cpu().setProgramCounter(0x0800); }
        ctrl.start();
        std::vector<pom2::CliAction> acts;
        pom2::CliAction load{}; load.kind = pom2::CliAction::Kind::SessionLoad; load.pathS = session;
        acts.push_back(load);
        if (swap) {
            pom2::CliAction swapIn{}; swapIn.kind = pom2::CliAction::Kind::Mount;
            swapIn.slotI = 6; swapIn.driveI = 1; swapIn.pathS = rebuilt.string();
            acts.push_back(swapIn);
        }
        acts.push_back(loadAction(0x6000, bin));
        pom2::CliAction run{}; run.kind = pom2::CliAction::Kind::Run; run.addressI = 0x6000;
        acts.push_back(run);
        pom2::runDeferredActions(acts, ctrl);
        const uint8_t marker = markerAfterRun(ctrl, 1);
        ctrl.stop();
        { auto st = ctrl.lockState(); inDrive = disk->getDiskPath(0); }
        return marker;
    };
    std::string inDrive;
    check(play(false, inDrive) == 1, "without --mount the guest reads the session's own disk");
    check(inDrive == "(session disk)", "which is the detached copy the session restored");
    check(play(true, inDrive) == 0, "after --mount it reads the rebuilt disk, under the restored head");
    check(fs::path(inDrive) == rebuilt, "and the drive now holds the rebuilt image file");
    // The detached copy it replaced had no file and got none.
    check(!fs::exists("(session disk)"), "the replaced session disk wrote no file");
    std::ifstream in(rebuilt, std::ios::binary);
    const std::vector<uint8_t> after((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    check(after == sectorImage(false), "and the rebuilt image is byte-for-byte untouched");
    std::error_code ec;
    for (const auto& p : {zeros, rebuilt, bin, fs::path(session)}) fs::remove(p, ec);
}

// ── `--session-load s --session-reopen-disks`: the source file, rebuilt ────
// A session saved with its Disk II reading part4.dsk records that path. The
// assembler rebuilds part4.dsk; the reopen puts the REBUILT file in the drive
// (the guest finds no run of $96, the zero sectors are gone), and as an
// ordinary mount: its baseline is the file as rebuilt, so no external-change
// diversion. A file gone keeps the session's copy and the load still
// succeeds; an explicit --mount for the drive wins; a session saved with
// --session-save-no-paths reopens nothing.
void testReopenDisksPutsTheRebuiltFileBack()
{
    const std::vector<uint8_t> program{
        0xAD,0xE9,0xC0, 0xAD,0xEA,0xC0, 0xAD,0xEE,0xC0, 0xAD,0xEC,0xC0, 0xA2,0x00,
        0xAD,0xEC,0xC0, 0x10,0xFB, 0xC9,0x96, 0xD0,0x0B, 0xE8, 0xE0,0xC8, 0xD0,0xF2,
        0xEE,0x00,0x03, 0x4C,0x1F,0x60, 0xA2,0x00, 0xF0,0xE8,
    };
    const auto id = pom2::snapshotMachineId(pom2::SystemProfile::AppleIIPlus);
    const fs::path source = writeBlob("pom2_cli_reopen_part4.dsk", sectorImage(true));
    const fs::path other  = writeBlob("pom2_cli_reopen_other.dsk", sectorImage(true));
    const fs::path bin    = writeBlob("pom2_cli_reopen_prog.bin", program);
    const std::string withPaths = pom2test::tempPath("pom2-cli-reopen.pom2session");
    const std::string noPaths   = pom2test::tempPath("pom2-cli-reopen-nopaths.pom2session");
    {
        EmulationController ctrl;
        ctrl.setMachineId(id);
        DiskIICard* disk = plugDiskII(ctrl);
        check(disk->insertDisk(source.string()), "part4.dsk mounts from its file");
        poke(ctrl, 0x0300, {0x00});
        pom2::CliAction save{}; save.kind = pom2::CliAction::Kind::SessionSave; save.pathS = withPaths;
        pom2::CliAction bare = save; bare.pathS = noPaths; bare.recordPaths = false;
        pom2::runDeferredActions({save, bare}, ctrl);
    }
    // The assembler rebuilds the disk: the zero sectors are gone.
    writeBlob("pom2_cli_reopen_part4.dsk", sectorImage(false));
    struct Seen { uint8_t marker = 0; std::string path; bool ours = false; std::string state; };
    auto play = [&](const std::string& session, bool reopen, const fs::path* mountOver) {
        EmulationController ctrl;
        ctrl.setMachineId(id);
        ctrl.setCyclesPerFrame(POM2_MAX_CYCLES_PER_FRAME);
        DiskIICard* disk = plugDiskII(ctrl);
        poke(ctrl, 0x0800, {0x4C, 0x00, 0x08});
        { auto st = ctrl.lockState(); st.cpu().setProgramCounter(0x0800); }
        ctrl.start();
        std::vector<pom2::CliAction> acts;
        pom2::CliAction load{}; load.kind = pom2::CliAction::Kind::SessionLoad;
        load.pathS = session; load.reopenDisks = reopen;
        acts.push_back(load);
        if (mountOver) {
            pom2::CliAction swapIn{}; swapIn.kind = pom2::CliAction::Kind::Mount;
            swapIn.slotI = 6; swapIn.driveI = 1; swapIn.pathS = mountOver->string();
            acts.push_back(swapIn);
        }
        acts.push_back(loadAction(0x6000, bin));
        pom2::CliAction run{}; run.kind = pom2::CliAction::Kind::Run; run.addressI = 0x6000;
        acts.push_back(run);
        pom2::runDeferredActions(acts, ctrl);
        Seen seen;
        seen.marker = markerAfterRun(ctrl, 1);
        ctrl.stop();
        auto st = ctrl.lockState();
        const DiskImage& image = disk->driveImage(0);
        seen.path  = disk->getDiskPath(0);
        seen.ours  = image.fileStamp().known && pom2::mediaFileIsOurs(seen.path, image.fileStamp());
        seen.state = image.persistence().state;
        return seen;
    };
    Seen seen = play(withPaths, true, nullptr);
    check(seen.marker == 0, "--session-reopen-disks: the guest reads the rebuilt part4.dsk");
    check(fs::path(seen.path) == fs::absolute(source).lexically_normal(), "from its own file");
    check(seen.ours && seen.state != "diverted",
          "read fresh: the rebuilt file is the baseline, nothing diverted");
    seen = play(withPaths, false, nullptr);
    check(seen.marker == 1 && seen.path == "(session disk)", "without the flag, the session's own copy");
    seen = play(withPaths, true, &other);
    check(fs::path(seen.path) == other && seen.marker == 1, "an explicit --mount for the drive wins");
    seen = play(noPaths, true, nullptr);
    check(seen.path == "(session disk)", "a session saved without paths reopens nothing");
    fs::remove(source);
    seen = play(withPaths, true, nullptr);
    check(seen.path == "(session disk)" && seen.marker == 1,
          "the file gone: the drive keeps the session's copy and the load succeeds");
    // The guard the loop meets while POM2 stays open: the file rewritten
    // under a mounted disk is no longer "ours" — a guest write then goes to
    // a .guest-<time> sibling, never over the rebuilt file.
    writeBlob("pom2_cli_reopen_part4.dsk", sectorImage(false));
    {
        EmulationController ctrl;
        DiskIICard* disk = plugDiskII(ctrl);
        check(disk->insertDisk(source.string()), "mounted");
        std::this_thread::sleep_for(std::chrono::milliseconds(1100));   // a new mtime
        writeBlob("pom2_cli_reopen_part4.dsk", sectorImage(true));
        auto st = ctrl.lockState();
        check(!pom2::mediaFileIsOurs(source.string(), disk->driveImage(0).fileStamp()),
              "rebuilt under a mounted disk: the external-change guard sees it");
    }
    std::error_code ec;
    for (const auto& p : {source, other, bin, fs::path(withPaths), fs::path(noPaths)}) fs::remove(p, ec);
}

void testBreakSetsABreakpoint()
{
    EmulationController ctrl;
    pom2::CliAction brk{}; brk.kind = pom2::CliAction::Kind::Break; brk.addressI = 0x6000;
    pom2::runDeferredActions({brk}, ctrl);
    auto st = ctrl.lockState();
    (void)st;
    check(ctrl.debugger().hasBreakpoint(0x6000), "--break 6000 sets a breakpoint at $6000");
}

void testBreakEnablesOneThatIsOff()
{
    EmulationController ctrl;
    {
        auto st = ctrl.lockState();
        (void)st;
        ctrl.debugger().addBreakpoint(0x6000);           // as a session restores it
        ctrl.debugger().setDisabled({0x6000, {}}, false, true);
    }
    pom2::CliAction brk{}; brk.kind = pom2::CliAction::Kind::Break; brk.addressI = 0x6000;
    pom2::runDeferredActions({brk}, ctrl);
    auto st = ctrl.lockState();
    (void)st;
    check(!ctrl.debugger().breakpointGates().at({0x6000, {}}).gate.disabled,
          "--break over a breakpoint switched off switches it on");
}

// A profile switch that begins between the --load and the --run: the refusal
// must not say "nothing was loaded" — the bytes are in memory. A lone --run
// keeps that text.
void testRunRefusedByARebuildSaysWhatIsLoaded()
{
    struct Tap { EmulationController* ctrl; std::string run; bool raise; };
    const auto sink = [](void* user, pom2::LogLevel, const char*, const char* message) {
        Tap& tap = *static_cast<Tap*>(user);
        const std::string line = message;
        if (tap.raise && line.rfind("--load wrote", 0) == 0) tap.ctrl->beginMachineRebuild();
        if (line.rfind("--run", 0) == 0) tap.run = line;
    };
    const fs::path blob = pom2test::tempDir() / "pom2_cli_rebuild.bin";
    { std::ofstream f(blob, std::ios::binary | std::ios::trunc); f.put(static_cast<char>(0x60)); }
    pom2::CliAction load{}; load.kind = pom2::CliAction::Kind::Load;
    load.addressI = 0x6000; load.pathS = pom2::utf8(blob);
    pom2::CliAction run{}; run.kind = pom2::CliAction::Kind::Run; run.addressI = 0x6000;
    for (const bool withLoad : {true, false}) {
        EmulationController ctrl;
        Tap tap{&ctrl, {}, withLoad};
        if (!withLoad) ctrl.beginMachineRebuild();
        pom2::log().setSink(sink, &tap);
        if (withLoad) pom2::runDeferredActions({load, run}, ctrl);
        else          pom2::runDeferredActions({run}, ctrl);
        pom2::log().setSink(nullptr, nullptr);
        ctrl.endMachineRebuild();
        ctrl.stop();
        check(tap.run == std::string("--run: ") + (withLoad ? pom2::kRebuildingStartRefusal
                                                            : pom2::kRebuildingRefusal),
              withLoad ? "--run refused after a --load says the program is in memory"
                       : "a lone --run refused says nothing was loaded");
    }
    std::error_code ec;
    fs::remove(blob, ec);
}

// `--rewind --play`: no machine time passes between the two, and PLAY releases
// REW, so the tape used to play on from where it stood (bug hunt 2026-12-23).
void testRewindThenPlayStartsAtTheBeginning()
{
    EmulationController ctrl;
    CassetteDevice::DecodedTape tape;
    tape.durations = {5000, 6000, 7000, 8000};
    tape.path = "rewind-play.aci";
    {
        auto st = ctrl.lockState();
        (void)st;
        CassetteDevice& deck = ctrl.cassette();
        check(deck.commitDecodedTape(std::move(tape)), "the tape mounts");
        deck.playTape();
        (void)deck.readTapeInput();
        deck.advanceCycles(12000);
        check(deck.tapePositionSeconds() > 0.0, "the tape has moved");
    }
    pom2::CliAction rewind{};
    rewind.kind = pom2::CliAction::Kind::RewindTape;
    pom2::CliAction play{};
    play.kind = pom2::CliAction::Kind::PlayTape;
    pom2::runDeferredActions({rewind, play}, ctrl);
    auto st = ctrl.lockState();
    (void)st;
    check(ctrl.cassette().isPlaybackArmed(), "--play arms the deck");
    check(ctrl.cassette().tapePositionSeconds() == 0.0,
          "--rewind --play starts at the beginning of the tape");
}

}  // namespace

int main()
{
    testRewindThenPlayStartsAtTheBeginning();
    testLoadRefusesTheIoPage();
    testLoadBypassesAuxPaging();
    testFirstFailureShortCircuits();
    testLoadAboveCfffMustReadBack();
    testHealthySequenceStillRuns();
    testResolveSaveTapePath();
    testSessionActions();
    testTraceBrkEnablesTheCpuTrace();
    testLoadTakesTheAddressFromTheName();
    testLoadIntoANamedBank();
    testBreakSetsABreakpoint();
    testBreakEnablesOneThatIsOff();
    testHoldGivesTheMachineBack();
    {
        EmulationController ctrl;
        ctrl.requestStep(10);
        pom2::CliAction stop{};
        stop.kind = pom2::CliAction::Kind::Stop;
        pom2::runDeferredActions({stop}, ctrl);
        check(ctrl.getMode() == EmulationController::Mode::Stopped,
              "--stop cancels steps already queued before the worker starts");
    }
    testRunRefusedByARebuildSaysWhatIsLoaded();
    testStopEndsTheSequenceStopped();
    testSessionLoadRunIsOneGesture();
    testMountAfterSessionSwapsTheRestoredDrive();
    testReopenDisksPutsTheRebuiltFileBack();

    if (failures) {
        std::printf("cli_runner: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("cli_runner OK\n");
    return 0;
}
