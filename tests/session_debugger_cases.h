// POM2 — GPL-3.0-or-later
// Included by session_machine_test.cpp.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

// ── The debugger's working state in a session (SessionDebugger.h) ──────────
bool sameBreakpoints(const SessionDebuggerRecord& a, const SessionDebuggerRecord& b)
{
    if (a.breakpoints.size() != b.breakpoints.size() || a.watchpoints.size() != b.watchpoints.size())
        return false;
    const auto sameGate = [](const Debugger::Gate& x, const Debugger::Gate& y) {
        return x.beam == y.beam && x.vMin == y.vMin && x.vMax == y.vMax && x.hMin == y.hMin &&
               x.hMax == y.hMax && x.valueOn == y.valueOn && x.valueCompare == y.valueCompare &&
               x.value == y.value && x.ignore == y.ignore && x.disabled == y.disabled;
    };
    for (std::size_t i = 0; i < a.breakpoints.size(); ++i) {
        const auto& x = a.breakpoints[i]; const auto& y = b.breakpoints[i];
        if (!(x.at == y.at) || x.hasCondition != y.hasCondition || x.hasGate != y.hasGate) return false;
        if (x.hasCondition && (x.condition.reg != y.condition.reg || x.condition.compare != y.condition.compare ||
                               x.condition.value != y.condition.value || x.condition.mask != y.condition.mask))
            return false;
        if (bool(x.condition.expression)!=bool(y.condition.expression)) return false;
        if (x.condition.expression && x.condition.expression->resolved()!=y.condition.expression->resolved())
            return false;
        if (x.hasGate && !sameGate(x.gate, y.gate)) return false;
    }
    for (std::size_t i = 0; i < a.watchpoints.size(); ++i) {
        const auto& x = a.watchpoints[i]; const auto& y = b.watchpoints[i];
        if (!(x.at == y.at) || x.access != y.access || x.hasGate != y.hasGate) return false;
        if (x.hasGate && !sameGate(x.gate, y.gate)) return false;
    }
    return true;
}

SessionDebuggerRecord breakpointsOf(EmulationController& c)
{
    SessionDebuggerRecord r;
    auto state = c.lockState();
    (void)state;
    captureSessionDebugger(c.debugger(), r);
    return r;
}

void debuggerTravelsWithTheSession()
{
    std::puts("the debugger's breakpoints and watches in a session");
    const auto id = snapshotMachineId(SystemProfile::AppleIIPlus);
    auto source = std::make_unique<EmulationController>();
    source->setMachineId(id);
    {
        auto state = source->lockState();
        Debugger& d = source->debugger();
        // Every physical bank qualifier docs/debugger-banks.md names.
        d.addBreakpoint(0x6000);
        Debugger::Condition complex;
        std::string compileError;
        assert(complex.compile("X == 7 && [$2100 + Y] != 0",compileError));
        d.addConditionalBreakpoint(0x6100,complex,state.cpu(),DebugBank{DebugBank::Aux, 1, 0});
        d.addBreakpoint(0xD000, DebugBank{DebugBank::Language, 0, 2});
        d.addBreakpoint(0xD100, DebugBank{DebugBank::AuxLanguage, 3, 1});
        d.addBreakpoint(0xF800, DebugBank{DebugBank::Rom, 1, 0});
        d.addBreakpoint(0xC600, DebugBank{DebugBank::Slot, 6, 0});
        Debugger::Condition c; c.reg = Debugger::Register::A; c.compare = Debugger::Compare::GreaterEqual;
        c.value = 0x42; c.mask = 0xF0;
        d.addConditionalBreakpoint(0x6200, c, state.cpu(), DebugBank{DebugBank::Main, 0, 0});
        Debugger::Gate g; g.beam = true; g.vMin = 10; g.vMax = 200; g.hMin = 5; g.hMax = 60; g.ignore = 3;
        d.setBreakpointGate(DebugAddress{0x6000, {}}, g);
        d.setWatchpoint(0x0300, Debugger::Write);
        d.setWatchpoint(0x0400, Debugger::ReadWrite, DebugBank{DebugBank::Aux, 0, 0});
        Debugger::Gate w; w.valueOn = true; w.valueCompare = Debugger::Compare::NotEqual; w.value = 7;
        d.setWatchGate(DebugAddress{0x0300, {}}, w);
        d.setDisabled({0x0300, {}}, true, true);
        d.setDisabled({0x6000, {}}, false, true);
        source->syncDebugHook();
    }
    const auto saved = breakpointsOf(*source);
    assert(saved.breakpoints.size() == 7 && saved.watchpoints.size() == 2);
    const std::string bundle = pom2test::tempPath("pom2-debugger.pom2session");
    std::string error;
    SessionSaveOptions save; save.debugger = true;
    assert(saveSessionFile(*source, bundle, error, save));

    // A fresh debugger takes the session's, exactly.
    {
        auto target = std::make_unique<EmulationController>();
        target->setMachineId(id);
        std::vector<std::string> notes;
        SessionLoadOptions load; load.notes = &notes;
        assert(loadSessionFile(*target, bundle, error, load));
        assert(sameBreakpoints(breakpointsOf(*target), saved) && "every qualifier, condition and gate");
        assert(!notes.empty() && notes[0].find("restored") != std::string::npos);
    }
    // An occupied one is KEPT, and the load says so (the default never
    // destroys work); asked, it is replaced; told to keep, untouched.
    {
        auto target = std::make_unique<EmulationController>();
        target->setMachineId(id);
        { auto state = target->lockState(); (void)state; target->debugger().addBreakpoint(0x1234); }
        std::vector<std::string> notes;
        SessionLoadOptions load; load.notes = &notes;
        assert(loadSessionFile(*target, bundle, error, load));
        const auto mine = breakpointsOf(*target);
        assert(mine.breakpoints.size() == 1 && mine.breakpoints[0].at.addr == 0x1234 &&
               mine.watchpoints.empty() && "the running debugger's own stops survive");
        assert(!notes.empty() && notes[0].find("kept") != std::string::npos);
        load.debugger = DebuggerRestore::Replace;
        assert(loadSessionFile(*target, bundle, error, load));
        assert(sameBreakpoints(breakpointsOf(*target), saved));
    }
    {
        auto target = std::make_unique<EmulationController>();
        target->setMachineId(id);
        SessionLoadOptions load; load.debugger = DebuggerRestore::Keep;
        assert(loadSessionFile(*target, bundle, error, load));
        assert(breakpointsOf(*target).breakpoints.empty() && "--session-keep-debugger: never touched");
    }
    // An older reader skips the section: the machine restores as before.
    {
        std::vector<uint8_t> bytes; SessionArchive archive;
        assert(readSnapshotFileBytes(bundle, bytes, error) && decodeSessionArchive(bytes, archive, error));
        bool present = false; SessionDebuggerRecord record;
        assert(readSessionDebugger(archive.core, present, record, error) && present);
        // What v1.3.2 meets: version 1, and no flag it refuses. The switched-off
        // ones are in DEBUGEXT, which it skips (2026-12-14).
        {
            std::vector<uint8_t> known, extra; bool found = false;
            assert(findSessionCoreSection(archive.core, kSessionDebuggerSection, 1 << 20, known, found, error) && found);
            assert(known[0] == 1 && known[1] == 7 && known[3 + 5] == 2 && "$6000's flags: its gate, not \"disabled\"");
            assert(findSessionCoreSection(archive.core, "DEBUGEXT", 1 << 20, extra, found, error) && found);
            assert((extra == std::vector<uint8_t>{1, 1, 0, 0, 0, 1, 0, 1, 0, 1, 0}) && "$0300 is the second watchpoint listed");
            for (const std::vector<uint8_t>& wrong : {std::vector<uint8_t>{1, 1, 0, 7, 0, 0, 0, 1, 0},   // no 8th breakpoint
                                                      std::vector<uint8_t>{1, 2, 0, 0, 0, 0, 0, 0, 0, 1, 0},   // twice the same
                                                      std::vector<uint8_t>{1, 0, 0, 0, 0, 2, 0},
                                                      std::vector<uint8_t>{1, 0, 0, 0, 0, 1, 0, 9},
                                                      std::vector<uint8_t>{}}) {
                SessionArchive forged = capture(*source);
                appendSessionCoreSection(forged.core, kSessionDebuggerSection, known);
                appendSessionCoreSection(forged.core, "DEBUGEXT", wrong);
                bool there = false; SessionDebuggerRecord ignored;
                assert(!readSessionDebugger(forged.core, there, ignored, error) && !there);
            }
            // A later version of it is not guessed: the rest still loads.
            SessionArchive later = capture(*source);
            appendSessionCoreSection(later.core, kSessionDebuggerSection, known);
            appendSessionCoreSection(later.core, "DEBUGEXT", {2, 99});
            bool there = false; SessionDebuggerRecord kept;
            assert(readSessionDebugger(later.core, there, kept, error) && there && kept.breakpoints.size() == 7);
            SessionArchive future = capture(*source);
            appendSessionCoreSection(future.core, kSessionDebuggerSection, known);
            appendSessionCoreSection(future.core, "DEBUGEXP", {2, 99});
            assert(readSessionDebugger(future.core, there, kept, error) && there);
            assert(kept.breakpoints.size() == 7 && kept.watchpoints.size() == 2);
            SessionArchive truncated = capture(*source);
            appendSessionCoreSection(truncated.core, kSessionDebuggerSection, known);
            appendSessionCoreSection(truncated.core, "DEBUGEXP", {1, 99});
            assert(!readSessionDebugger(truncated.core, there, kept, error) && !there);
            // And the flag as the builds of 13 and 14 December wrote it.
            known[3 + 5] = 6;
            SessionArchive development = capture(*source);
            appendSessionCoreSection(development.core, kSessionDebuggerSection, known);
            assert(readSessionDebugger(development.core, there, kept, error) && kept.breakpoints[0].gate.disabled);
        }
        auto target = std::make_unique<EmulationController>();
        target->setMachineId(id);
        auto state = target->lockState();
        assert(restoreSession(archive, state.cpu(), state.memory(), id, error));
        // A malformed record refuses the whole session, nothing replaced.
        SessionArchive forged = capture(*source);
        appendSessionCoreSection(forged.core, kSessionDebuggerSection, {1, 1, 0, 0x60, 99, 0, 0, 0});
        std::vector<uint8_t> encoded;
        assert(encodeSessionArchive(forged, encoded, error));
        std::ofstream(bundle, std::ios::binary | std::ios::trunc)
            .write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
    }
    {
        auto target = std::make_unique<EmulationController>();
        target->setMachineId(id);
        { auto state = target->lockState(); state.cpu().setProgramCounter(0x4321); }
        assert(!loadSessionFile(*target, bundle, error) && error.find("debugger") != std::string::npos);
        auto state = target->lockState();
        assert(state.cpu().getProgramCounter() == 0x4321);
    }
    {
        SessionDebuggerRecord files, opened;
        files.ui.symbolsPath = "/tmp/game.sym";
        files.ui.symbolsEnabled = false;
        files.ui.extraSymbols = {{"/tmp/player.sym", true}, {"/tmp/music.sym", false}};
        SessionArchive layered = capture(*source);
        appendSessionDebugger(layered.core, files);
        bool present = false;
        assert(readSessionDebugger(layered.core, present, opened, error) && present);
        assert(!opened.ui.symbolsEnabled && opened.ui.extraSymbols.size() == 2);
        assert(opened.ui.extraSymbols[0].enabled && !opened.ui.extraSymbols[1].enabled);
        assert(opened.ui.extraSymbols[1].path == "/tmp/music.sym");
    }
    // Two 32 KiB ranges would crowd out the disabled plain watch at $0300.
    // Its DEBUGEXT index must follow it when the writer gives it priority.
    {
        SessionDebuggerRecord full, opened;
        for (unsigned i = 0; i < 65536; ++i) {
            auto wp = saved.watchpoints.front();
            wp.at = DebugAddress{static_cast<uint16_t>(i % 32768),
                                 {DebugBank::Aux, static_cast<uint8_t>(i / 32768), 0}};
            full.watchpoints.push_back(wp);
        }
        full.watchpoints.push_back(saved.watchpoints.back());
        SessionArchive crowded = capture(*source);
        appendSessionDebugger(crowded.core, full);
        bool present = false;
        assert(readSessionDebugger(crowded.core, present, opened, error) && present);
        assert(opened.watchpoints.size() == 65535);
        assert(opened.watchpoints.front().at == saved.watchpoints.back().at);
        assert(opened.watchpoints.front().gate.disabled);
        assert(opened.watchpoints.back().at == full.watchpoints[65533].at);
    }
    // Kind 10 (aux0a15) as the first build that knew the Premium SoftCard
    // //e's A15 flip wrote it, for a typed address no flipped access has:
    // the session loads, that entry left out, a reachable one filed under
    // its cell. The Debugger refuses such an address and the writer never
    // puts kind 10 down.
    {
        const std::vector<uint8_t> payload{
            1,                                          // version
            3, 0,                                       // three breakpoints
            0x23, 0xD1, 10, 0, 0, 1, 0, 0, 5, 0, 0xFF, 0xFF,   // aux0a15:$D123, A == 5: no cell
            0x23, 0x01, 10, 0, 0, 0,                    // aux0a15:$0123 = aux0:$8123
            0x00, 0x60, 1, 0, 0, 0,                     // main:$6000
            1, 0,                                       // one watchpoint
            0x80, 0xC0, 10, 0, 1, 2, 2,                 // aux0a15lc1:$C080, BPMW + gate: no cell
            0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
            0, 0, 0, 0,                                 // no Watch text
            0, 0, 0, 0, 0, 0, 0, 0, 0,                  // no mark
            0, 0, 0, 0};                                // no symbol file, no source map
        SessionArchive old = capture(*source);
        appendSessionCoreSection(old.core, kSessionDebuggerSection, payload);
        bool present = false; SessionDebuggerRecord record;
        assert(readSessionDebugger(old.core, present, record, error) && present);
        assert(record.breakpoints.size() == 2 && record.watchpoints.empty());
        assert((record.breakpoints[0].at == DebugAddress{0x8123, {DebugBank::Aux, 0, 0}}) &&
               !record.breakpoints[0].hasCondition);
        assert((record.breakpoints[1].at == DebugAddress{0x6000, {DebugBank::Main, 0, 0}}));
        std::vector<uint8_t> encoded;
        assert(encodeSessionArchive(old, encoded, error));
        std::ofstream(bundle, std::ios::binary | std::ios::trunc)
            .write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
        auto target = std::make_unique<EmulationController>();
        target->setMachineId(id);
        assert(loadSessionFile(*target, bundle, error) && "an unreachable aux0a15 entry is skipped, not fatal");
        const auto restored = breakpointsOf(*target);
        assert(restored.breakpoints.size() == 2 && restored.watchpoints.empty());

        // Written now: never kind 10, whatever the record holds.
        SessionDebuggerRecord written;
        SessionDebuggerRecord::Breakpoint unreachable, flipped;
        unreachable.at = DebugAddress{0xD123, {DebugBank::AuxA15, 0, 0}};
        flipped.at = DebugAddress{0x0123, {DebugBank::AuxA15, 0, 0}};
        written.breakpoints = {unreachable, flipped};
        SessionArchive fresh = capture(*source);
        appendSessionDebugger(fresh.core, written);
        SessionDebuggerRecord back;
        assert(readSessionDebugger(fresh.core, present, back, error) && present && back.breakpoints.size() == 1);
        assert((back.breakpoints[0].at == DebugAddress{0x8123, {DebugBank::Aux, 0, 0}}));
        std::vector<uint8_t> section; bool found = false;
        assert(findSessionCoreSection(fresh.core, kSessionDebuggerSection, 1 << 20, section, found, error) && found);
        assert(section.size() > 5 && section[5] == uint8_t(DebugBank::Aux) && "the kind byte a reader meets");

        // A typed aux0a15:$D123 is refused by the Debugger: the save of a
        // machine whose user tried it holds nothing that a load refuses.
        auto typed = std::make_unique<EmulationController>();
        typed->setMachineId(id);
        {
            auto state = typed->lockState();
            Debugger& d = typed->debugger();
            assert(!d.addBreakpoint(0xD123, DebugBank{DebugBank::AuxA15, 0, 0}));
            assert(!d.setWatchpoint(0xC080, Debugger::Read, DebugBank{DebugBank::AuxA15, 0, 0}));
            assert(d.addBreakpoint(0x0123, DebugBank{DebugBank::AuxA15, 0, 0}));
        }
        SessionSaveOptions keep; keep.debugger = true;
        assert(saveSessionFile(*typed, bundle, error, keep));
        auto again = std::make_unique<EmulationController>();
        again->setMachineId(id);
        assert(loadSessionFile(*again, bundle, error));
        const auto reread = breakpointsOf(*again);
        assert(reread.breakpoints.size() == 1 &&
               (reread.breakpoints[0].at == DebugAddress{0x8123, {DebugBank::Aux, 0, 0}}));
    }
    // A machine with no breakpoints writes no DEBUGGER section (the run
    // state, RUNSTATE, is a section of its own: runStateTravelsWithTheSession).
    {
        auto plain = std::make_unique<EmulationController>();
        plain->setMachineId(id);
        assert(saveSessionFile(*plain, bundle, error, save));
        std::vector<uint8_t> bytes; SessionArchive archive;
        assert(readSnapshotFileBytes(bundle, bytes, error) && decodeSessionArchive(bytes, archive, error));
        bool present = true; SessionDebuggerRecord record;
        assert(readSessionDebugger(archive.core, present, record, error) && !present);
    }
    // The machine is HELD from before the swap until the session's
    // breakpoints are in: a running worker once ran the restored program for
    // a chunk — over HTTP a whole UI frame, while debuggerUiHoldsState
    // waited for the window — with none of them, or with the old program's
    // still armed (bug hunt 2026-12-22, round 3). Then given back: saved
    // running comes back running; with no RUNSTATE, the mode it had.
    {
        source->setMode(EmulationController::Mode::Running);   // no worker: the mode alone
        assert(saveSessionFile(*source, bundle, error, save));
        source->setMode(EmulationController::Mode::Stopped);
        const std::string older = pom2test::tempPath("pom2-debugger-norunstate.pom2session");
        {
            SessionArchive noRunState = capture(*source);
            appendSessionDebugger(noRunState.core, saved);
            std::vector<uint8_t> encoded;
            assert(encodeSessionArchive(noRunState, encoded, error));
            std::ofstream(older, std::ios::binary | std::ios::trunc)
                .write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
        }
        for (const std::string& file : {bundle, older}) {
            for (const auto start : {EmulationController::Mode::Running, EmulationController::Mode::Stopped}) {
                auto target = std::make_unique<EmulationController>();
                target->setMachineId(id);
                target->setMode(start);
                auto swapMode = EmulationController::Mode::Running, uiMode = swapMode;
                auto queue = std::make_shared<SessionLoadQueue>([&](const SessionArchive& s, std::string& e) {
                    swapMode = target->getMode();
                    return reconstructSession(*target, s, e);
                });
                SessionLoadQueue::DebuggerUi ui;
                ui.holdsState = [&] { uiMode = target->getMode(); return false; };
                queue->setDebuggerUi(ui);
                target->setSessionLoadQueue(queue);
                assert(loadSessionFile(*target, file, error));
                assert(swapMode == EmulationController::Mode::Stopped && "held before the swap");
                assert(uiMode == EmulationController::Mode::Stopped && "still held while the window is asked");
                assert(sameBreakpoints(breakpointsOf(*target), saved));
                const auto expected = file == bundle ? EmulationController::Mode::Running : start;
                assert(target->getMode() == expected && "given back as saved, or as it was");
                target->setSessionLoadQueue(nullptr);
            }
        }
        // Told to keep the debugger: nothing to apply, nothing held.
        {
            auto target = std::make_unique<EmulationController>();
            target->setMachineId(id);
            target->setMode(EmulationController::Mode::Running);
            auto swapMode = EmulationController::Mode::Stopped;
            auto queue = std::make_shared<SessionLoadQueue>([&](const SessionArchive& s, std::string& e) {
                swapMode = target->getMode();
                return reconstructSession(*target, s, e);
            });
            target->setSessionLoadQueue(queue);
            SessionLoadOptions keep; keep.debugger = DebuggerRestore::Keep;
            assert(loadSessionFile(*target, older, error, keep));
            assert(swapMode == EmulationController::Mode::Running);
            target->setSessionLoadQueue(nullptr);
        }
        std::filesystem::remove(older);
    }
    std::filesystem::remove(bundle);
}
