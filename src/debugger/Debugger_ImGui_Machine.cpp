// POM2 — GPL-3.0-or-later
#include "Debugger_ImGui.h"
#include "DebuggerInstruction.h"
#include "DisasmNavigation.h"
#include "EmulationController.h"
#include "M6502.h"
#include "SlotBus.h"
#include "SlotPeripheral.h"

namespace pom2 {

void Debugger_ImGui::captureSnapshot(EmulationController& ctrl, Snapshot& snap)
{
    // Allocate the two large buffers before parking the CPU worker.
    snap.memory.resize(0x10000);
    snap.banks.resize(0x10000);
    auto st       = ctrl.lockState();
    M6502& cpu    = st.cpu();
    Memory& mem   = st.memory();
    snap.a        = cpu.getAccumulator();
    snap.x        = cpu.getXRegister();
    snap.y        = cpu.getYRegister();
    snap.p        = cpu.getStatusRegister();
    snap.sp       = cpu.getStackPointer();
    snap.pc       = cpu.getProgramCounter();
    snap.romPatched = mem.hasDebugRomPatches();
    snap.lcVisible = mem.canPatchLanguageCard();
    snap.isa      = cpu.instructionSet();
    snap.halted   = cpu.isHalted();
    snap.hit      = ctrl.debugger().lastHit();
    snap.canGoBack = ctrl.debugCanStepBack(&snap.whyNoBack);
    snap.recording = ctrl.rewind().enabled();
    snap.scrubbing = ctrl.rewindScrubbing();
    snap.breakpoints = ctrl.debugger().bankBreakpoints();
    snap.pcBank = mem.debugBank(snap.pc);
    snap.watchpoints = ctrl.debugger().watchpoints();
    for (const auto& c : ctrl.debugger().conditions()) snap.conditions[{c.first,{}}]=c.second;
    for (const auto& c : ctrl.debugger().bankConditions()) snap.conditions[c.first]=c.second;
    snap.bpGates = ctrl.debugger().breakpointGates();
    snap.wpGates = ctrl.debugger().watchGates();
    snap.profiling = ctrl.debugger().profiling();
    snap.historyEnabled = ctrl.debugger().historyEnabled();
    snap.breakOnBrk = ctrl.debugger().breakOnBrk();
    snap.profile = ctrl.debugger().profile();
    snap.history = ctrl.debugger().history();
    {
        const InterruptLoad& load = ctrl.debugger().interruptLoad();
        const auto frames = load.frames();
        snap.interruptLoad.reserve(frames.size());
        for (const auto& f : frames)
            snap.interruptLoad.push_back(static_cast<float>(100.0 * f.share()));
        snap.interruptSummary = load.summary();
        snap.interruptEntriesLast = frames.empty() ? 0 : frames.back().entries;
    }
    const pom2::OsCallTrace& os = ctrl.debugger().osCalls();
    snap.trace = os.kinds();
    if (os.emitted() != osEmitted_) {
        osEmitted_ = os.emitted();
        osLines_.assign(os.lines().begin(), os.lines().end());
    }
    // The PAGED view, not mem.data(). The flat mirror is main-bank only,
    // so on a //e running out of aux, out of a RamWorks bank or out of
    // language-card RAM the panel disassembled bytes the CPU never
    // fetches — and every breakpoint the user then set from that listing
    // landed at a non-instruction boundary. snapshotCpuView() resolves the
    // paging without touching a soft switch (Memory.h).
    mem.snapshotCpuView(snap.memory.data());
    uint16_t target;
    if (effectiveOperand(snap.memory.data(), snap.pc, snap.isa, snap.x, snap.y, target)) {
        snap.destination = {target, mem.debugBank(target, true)};
        snap.beforeWrite = mem.peekCpuWriteTarget(target);
    }
    for (unsigned a=0; a<0x10000; ++a) snap.banks[a]=mem.debugBank(static_cast<uint16_t>(a));
    snap.memoryRow  = readMemoryRow(mem);
    snap.cycles     = mem.getCycleCounter();
    snap.videoCycle = mem.videoNow();
    snap.standard   = mem.videoStandard();
    snap.iieClass   = mem.isIIE();
    snap.iicClass   = mem.isIIcClass();
    snap.auxBank    = mem.ramWorksBanks() > 1 ? mem.ramWorksBank() : 0;
    snap.video      = mem.getDisplayState();
    for (int slot = 1; slot <= 7; ++slot) {
        const SlotPeripheral* card = mem.slotBus().peripheral(slot);
        const std::string_view name = card ? card->name() : std::string_view{};
        snap.slotKind[slot] = (name == "Mockingboard" || name == "Phasor") ? 1
                            : name == "Disk II" ? 2 : 0;
    }
    snap.running = ctrl.getMode() == EmulationController::Mode::Running;
}

void Debugger_ImGui::setBreakOnBrk(EmulationController& ctrl, bool on)
{
    auto st = ctrl.lockState();
    ctrl.debugger().setBreakOnBrk(on);
    ctrl.syncDebugHook();
}

bool Debugger_ImGui::breakOnBrk(EmulationController& ctrl) const
{
    auto st = ctrl.lockState();
    return ctrl.debugger().breakOnBrk();
}

void Debugger_ImGui::applyGate(EmulationController& ctrl)
{
    auto st = ctrl.lockState();
    Debugger& dbg = ctrl.debugger();
    // An 8-bit register never holds more than $FF: "A == 100" typed for
    // a hundred would be a breakpoint that can never stop.
    // Clamped, not masked: "$100" must not turn into "$00".
    if (edit_.condition.reg != Debugger::Register::PC && edit_.condition.value > 0xFF)
        edit_.condition.value = 0xFF;
    if (edit_.memory) {
        // Access first: it re-creates the entry; then its gate.
        dbg.setWatchpoint(edit_.at.addr, static_cast<Debugger::Access>(edit_.access), edit_.at.bank);
        dbg.setWatchGate(edit_.at, edit_.gate);
    } else {
        dbg.setCondition(edit_.at, edit_.conditionOn || edit_.expressionOn, edit_.condition, st.cpu());
        dbg.setBreakpointGate(edit_.at, edit_.gate);
    }
    ctrl.syncDebugHook();
}

void Debugger_ImGui::applyAddressAction(EmulationController& ctrl, DebugAddressAction action,
                                        uint16_t addr, const char* requester,
                                        DebugBank watchBank)
{
    // `watchBank` is the byte's own PHYSICAL bank when the asker knows it (a
    // Memory Viewer showing aux0, the Memory Heatmap), else "any". Every
    // kind of breakpoint honours it, as the heatmap's own armRange does:
    // "Break when $2000 is written" asked on aux0:$2000 armed *:$2000, which
    // stops on main RAM's $2000 too.
    const bool banked = watchBank.kind != DebugBank::Any;
    const auto arm = [&](int access) {
        auto st = ctrl.lockState();
        Debugger& dbg = ctrl.debugger();
        if (banked) {
            // What an every-bank watchpoint already stops on is covered: a
            // qualified copy beside it would stop on every such pass whatever
            // that one's gate says. Only the rest is ADDED to the one at this
            // very bank (setWatchpoint keeps its gate).
            const int covered = access & dbg.watchpointAt(addr), missing = access & ~covered;
            const bool wasOff = covered && dbg.enable({addr, {}}, true);
            if (!missing) {
                bpStatus_ = wasOff ? "A breakpoint in every bank watches that access: it was off, it is on again."
                                   : "A breakpoint in every bank already watches that access: kept as it is.";
                return;
            }
            int already = 0;
            const DebugAddress cell = physicalCell({addr, watchBank});   // as the list keeps it
            for (const Debugger::Watch& w : dbg.watchpoints())
                if (DebugAddress{w.addr, w.bank} == cell) already = w.access;
            dbg.setWatchpoint(addr, static_cast<Debugger::Access>(already | missing), watchBank);
            dbg.enable(cell, true);
        } else {
            const int already = dbg.watchpointAt(addr);
            dbg.setWatchpoint(addr, static_cast<Debugger::Access>(already | access));
            dbg.enable({addr, {}}, true);
        }
        bpStatus_.clear();
        ctrl.syncDebugHook();
    };
    const auto watch = [&](WatchEntry::Format format) {
        // `watchBank` is the byte's own bank when the asker knows it (the
        // Memory Heatmap): AUX $2000 watched as *:$2000 showed main RAM.
        if (watches_.add({{addr, watchBank}, format})) watchRefs_ = {};
        watchOpenRequest_ = true;
        // The Watch window appears; the window the user asked from keeps
        // its tab (three frames: a new tab is selected the frame after it
        // appears, and the dock node follows the focus one frame later).
        returnFocusTo_ = requester ? requester : "";
        returnFocusFrames_ = returnFocusTo_.empty() ? 0 : 3;
    };
    switch (action) {
        case DebugAddressAction::BreakAtPc: {
            auto st = ctrl.lockState();
            // In the bank the asker shows, or in every bank when it knows
            // none. Not over one that is there: adding at the same address
            // and bank drops that breakpoint's condition
            // (Debugger::addBreakpoint), and a second breakpoint covering the
            // same pass — an every-bank one beside a qualified one, either
            // way round — stops on every pass whatever its condition and gate
            // say. Unqualified, "the same bank" is the one mapped there now;
            // one qualified for ANOTHER bank does not cover this address, and
            // the breakpoint asked for is then added.
            const DebugBank covers = banked ? watchBank : st.memory().debugBank(addr);
            const DebugAddress cell = physicalCell({addr, covers});   // as the list keeps it
            bool there = false, wasOff = false;
            for (const DebugAddress& b : ctrl.debugger().bankBreakpoints()) {
                if (!(b.bank.kind == DebugBank::Any ? b.addr == addr : b == cell)) continue;
                there = true;
                wasOff |= ctrl.debugger().enable(b, false);
            }
            if (there) bpStatus_ = wasOff ? "The breakpoint there was off: it is on again, condition and gate kept."
                                          : "A breakpoint is already there: kept as it is, condition and gate included.";
            else { ctrl.debugger().addBreakpoint(addr, watchBank); bpStatus_.clear(); }   // Any: every bank
            ctrl.syncDebugHook();
            break;
        }
        case DebugAddressAction::BreakOnRead:   arm(Debugger::Read);  break;
        case DebugAddressAction::BreakOnWrite:  arm(Debugger::Write); break;
        case DebugAddressAction::BreakOnAccess: arm(Debugger::ReadWrite); break;
        case DebugAddressAction::Watch:         watch(WatchEntry::Format::Byte); break;
        case DebugAddressAction::WatchWord:     watch(WatchEntry::Format::Word); break;
        case DebugAddressAction::ShowInListing: showInListing(addr); break;
        case DebugAddressAction::ShowInMemoryViewer:   // MainWindow hands it to the viewers
            memViewerRequest_ = true;
            memViewerAddr_ = addr;
            break;
        case DebugAddressAction::None:          break;
    }
}

void Debugger_ImGui::attachTrace(EmulationController& ctrl, std::unique_ptr<InstructionTrace> trace)
{
    // Open and close files without holding the CPU lock. The debugger
    // borrows the sink only while the panel owns it.
    auto st = ctrl.lockState();
    trace->attach(st.cpu(), st.memory());
    trace_.swap(trace);
    ctrl.debugger().setInstructionTrace(trace_.get());
    ctrl.syncDebugHook();
}

bool Debugger_ImGui::closeTrace(EmulationController& ctrl)
{
    if (!trace_) return true;
    {
        auto st = ctrl.lockState();
        ctrl.debugger().setInstructionTrace(nullptr);
        ctrl.syncDebugHook();
    }
    const bool ok = trace_->close();   // file I/O, with the lock released
    trace_.reset();
    return ok;
}

void Debugger_ImGui::detachTrace(EmulationController& ctrl)
{
    (void)closeTrace(ctrl);
}

} // namespace pom2
