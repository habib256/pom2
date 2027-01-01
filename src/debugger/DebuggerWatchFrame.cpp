// POM2 — GPL-3.0-or-later
#include "DebuggerWatchFrame.h"
#include "EmulationController.h"
#include "Memory.h"

namespace pom2::debugger {
WatchFrame captureWatches(EmulationController& ctrl, const std::vector<WatchEntry>& entries)
{
    WatchFrame frame;
    frame.values.resize(entries.size());
    {
        auto st = ctrl.lockState();
        const Memory& mem = st.memory();
        frame.cycles = mem.getCycleCounter();
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const DebugAddress& at = entries[i].at;
            // A word is a zero-page pointer (DebuggerWatchList.h): ($FF),Y
            // takes its high byte from $00, not $0100 — the 6502's zero-page
            // wrap, as the Memory Viewer's followTarget reads it.
            const uint16_t hiAddr = at.addr == 0x00FF ? uint16_t{0x0000}
                                                      : static_cast<uint16_t>(at.addr + 1);
            const bool word = entries[i].format == WatchEntry::Format::Word;
            frame.values[i].lo = mem.peekCpuView(at.addr);
            // For every entry, not only a word: the references keep `hi`, and
            // a row switched from byte to word would show as changed against
            // a high byte never read (peekCpuView has no side effect).
            frame.values[i].hi = mem.peekCpuView(hiAddr);
            // Both bytes of a word must be in the bank asked for, or the
            // value shown is not that bank's word. Compared as the cells
            // they are (physicalCell): under a Premium SoftCard //e's A15
            // flip the CPU address reaches another cell than it names.
            const auto reaches = [&](uint16_t a) {
                return physicalCell({a, mem.debugBank(a)}) == physicalCell({a, at.bank});
            };
            frame.values[i].mapped = at.bank.kind == DebugBank::Any ||
                            (reaches(at.addr) && (!word || reaches(hiAddr)));
        }
        frame.running = ctrl.getMode() == EmulationController::Mode::Running;
    }
    return frame;
}
} // namespace pom2::debugger
