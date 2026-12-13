// POM2 — GPL-3.0-or-later
// Included by debugger_test.cpp.
#include <cassert>
#include <cstdint>
#include <memory>
#include <vector>

static void testInstructionPreview()
{
    using namespace pom2;
    auto scratch = std::make_unique<Memory>();
    std::vector<uint8_t> bytes(65536);
    std::vector<DebugBank> banks(65536, DebugBank{DebugBank::Main});
    InstructionInput in{Cpu6502Set::Nmos6502, 0x8fd, 0x7f, 1, 0, 0xff, 0x20};
    const auto run = [&] {
        return previewInstruction(*scratch, in, bytes.data(), banks.data(), {0x4100, banks[0x4100]});
    };
    bytes[0x8fd] = 0xd0; bytes[0x8fe] = 2;  // BNE across a page
    assert(run().cycles == 4 && run().pc == 0x901);
    in.p |= 2;
    assert(run().cycles == 2 && run().pc == 0x8ff);
    bytes[0x8fd] = 0xbd; bytes[0x8fe] = 0xff; bytes[0x8ff] = 0x40;
    bytes[0x4100] = 0x81;
    const auto load = run();
    assert(load.cycles == 5 && load.a == 0x81 && (load.p & 0x80));
    bytes[0x8fd] = 0x9d;
    const auto store = run();
    assert(store.store && store.value == in.a && store.cycles == 5 && bytes[0x4100] == 0x81);
    bytes[0x8fd] = 0xee; bytes[0x8fe] = 0; bytes[0x8ff] = 0x41;
    assert(run().value == 0x82 && bytes[0x4100] == 0x81);
    banks[0x4100].kind = DebugBank::Io;
    assert(run().io && !scratch->foreignBus());
    in.isa = Cpu6502Set::Ncr65C02;
    bytes[0x8fd] = 0x0f;
    assert(run().cycles == 1 && run().pc == 0x8fe);
}

void testWatchpointResumeKeepsNextBreakpoint()
{
    for (bool write : {false, true}) {
        EmulationController stepper;
        {
            auto state = stepper.lockState();
            state.cpu().setProgramCounter(0x800);
            state.memory().memWrite(0x800, write ? 0x85 : 0xa5);
            state.memory().memWrite(0x801, 0x40);
            stepper.debugger().setWatchpoint(0x40, write ? pom2::Debugger::Write : pom2::Debugger::Read);
            stepper.syncDebugHook();
        }
        stepper.debugStepInstruction();
        stepper.tickFrame();
        assert(stepper.debuggerStops() == 1);
    }
    EmulationController ctrl;
    {
        auto st = ctrl.lockState();
        st.memory().memWrite(0x0800, 0x85); st.memory().memWrite(0x0801, 0x40);
        st.memory().memWrite(0x0802, 0xEA);
        st.cpu().setProgramCounter(0x0800);
        ctrl.debugger().setWatchpoint(0x40, pom2::Debugger::Write);
        ctrl.debugger().addBreakpoint(0x0802);
        ctrl.syncDebugHook();
    }
    ctrl.setMode(EmulationController::Mode::Running);
    ctrl.tickFrame();
    assert(ctrl.debugger().lastHit().reason == pom2::Debugger::Reason::WatchWrite);
    { auto st = ctrl.lockState(); ctrl.debugResume(); }
    ctrl.setMode(EmulationController::Mode::Running);
    ctrl.tickFrame();
    assert(ctrl.debugger().lastHit().reason == pom2::Debugger::Reason::Breakpoint);
    assert(ctrl.debugger().lastHit().pc == 0x0802);
}
