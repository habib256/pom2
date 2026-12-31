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

// Debugger_ImGui — the window you interrogate a running Apple II from.
//
// Registers, a disassembly that follows the PC, a breakpoint menu,
// and the verbs that matter — Run/Stop, Step, Step Over, Step Out, Step Back,
// Run Back as icons, then Run To Cursor — on ONE command row that opens with
// the run state and ends with Go to. The listing takes every line the
// sections under it leave.
// The stop banner says WHY the machine is stopped, because "it stopped" and
// "it stopped because you asked it to break at $C600" are different facts and
// only one of them is useful.
//
// Everything lives here. `MainWindow` owns the object and calls `render()`;
// it holds no debugger state and makes no debugger decisions, which is the
// rule the file-size ratchet (tools/check_file_sizes.sh) exists to keep.
//
// ── Locking ──────────────────────────────────────────────────────────────
// The panel runs on the UI thread and every emulator read or write it makes
// goes through `stateMutex` — the debugger's bitmaps are consulted by the CPU
// worker inside that same lock (Debugger.h § Threading). The snapshot pattern
// is the one the rest of POM2's panels use: take a VALUE copy of everything
// under the lock, release it, then draw. Holding it across ImGui calls would
// freeze the machine for the length of a repaint.

#ifndef POM2_DEBUGGER_IMGUI_H
#define POM2_DEBUGGER_IMGUI_H

#include "Debugger.h"
#include "DebugAddressMenu.h"
#include "DisasmListing.h"
#include "Memory.h"
#include "DebuggerMemoryRow.h"
#include "DebuggerSymbols.h"
#include "DebuggerSourceMap.h"
#include "DebuggerWatchFrame.h"
#include "SymbolStops.h"
#include "SessionDebugger.h"
#include "InstructionTrace.h"
#include "Opcode6502.h"
#include "CpuClock.h"

#include <cstdint>
#include <map>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class EmulationController;

namespace pom2 {

/// A request to bring a window forward that only an OPEN window honours: a
/// user pause (F3, the toolbar, Machine ▸ Pause, the palette) focuses the
/// Debugger when its panel is open — so Space steps instead of reaching the
/// guest — and never opens it: pausing a game must not pop a debugger.
/// Spent by the next frame's take(), open or not.
struct FocusIfOpen {
    bool pending = false;
    void request() { pending = true; }
    bool take(const bool* open)
    {
        const bool focus = pending && (!open || *open);
        pending = false;
        return focus;
    }
};

class Debugger_ImGui
{
public:
    /// A user pause: see FocusIfOpen. Taken at the next render().
    void focusOnUserPause() { pauseFocus_.request(); }
    /// Break on BRK lives in the Debugger (its CPU hook decides it); these
    /// take the lock, set or read it and re-sync the hook. MainWindow keeps
    /// it as `debugger_break_on_brk`. The caller must NOT hold the lock.
    void setBreakOnBrk(EmulationController& ctrl, bool on);
    bool breakOnBrk(EmulationController& ctrl) const;
    /// Draw the window. `open` is the caller's visibility flag, wired to the
    /// window's close button in the usual ImGui way; when false this returns
    /// immediately having taken no lock.
    void render(EmulationController& ctrl, bool* open);
    /// Take an instruction trace in progress off the machine and close its
    /// file. At teardown, as the heatmap's detach: the Debugger must not
    /// keep a pointer to a trace this panel is about to free.
    void detachTrace(EmulationController& ctrl);

    /// The Watch window (Debugger_ImGui_Watch.cpp): addresses and the values
    /// they hold, live. It never stops the machine — a stop on an access is
    /// a memory breakpoint. Call it every frame, open or not: "Watch $xxxx"
    /// in a menu elsewhere opens it through `open`.
    void renderWatch(EmulationController& ctrl, bool* open);
    /// The watch list as one settings value (`debugger_watch_list`).
    std::string watchListText() const { return watches_.text(); }
    void setWatchListText(std::string_view text) { watches_.parse(text); watchRefs_ = {}; }
    /// The state rows above the listing: TWO rows (registers, beam, cycles
    /// since the mark; then the video switches) or the five detailed ones
    /// (settings key `debugger_header_detailed`). Two by default: the listing is what
    /// the panel is for, and every row above it is a line of code not shown.
    bool headerDetailed() const { return headerDetailed_; }
    int colourProfile() const { return colourProfile_; }
    void setColourProfile(int n) { colourProfile_ = n >= 0 && n < 4 ? n : 0; }
    void setHeaderDetailed(bool on) { headerDetailed_ = on; }

    /// Do what a DebugAddressMenu item asked. Takes `stateMutex` itself:
    /// the caller must NOT hold it (the Memory viewer draws its menu under
    /// the lock and hands the pick over afterwards).
    /// `requester`: the title of the window the menu was in ("Memory
    /// viewer"). "Watch $xxxx" opens the Watch window, and where that is a
    /// tab of the requester's dock node it would take the tab: the focus is
    /// handed back to the requester.
    void applyAddressAction(EmulationController& ctrl, DebugAddressAction action, uint16_t addr,
                            const char* requester = nullptr, DebugBank watchBank = {});
    /// Put the listing on `addr` in `bank` and bring the Debugger forward —
    /// asked from another window (the Memory Heatmap, which knows the bank).
    void showAddressInListing(uint16_t addr, DebugBank bank) { showInListing(addr, bank); }
    /// The label the loaded symbols give `addr` in `bank` ("" when none).
    std::string symbolLabel(uint16_t addr, DebugBank bank = {}) const
    { return symbols_.label(addr, bank); }
    /// A label, an address or "bank:$addr", as the listing's Go to reads it.
    bool resolveLocation(std::string_view text, DebugAddress& out) const
    { return symbols_.resolveLocation(text, out); }
    /// Load a symbol file — the Symbols tab's button, and `--symbols` from
    /// the command line. File I/O, no lock: UI thread only. False when the
    /// file cannot be read or parsed; the reason is `symbolStatus()`.
    bool loadSymbolFile(const std::string& path);
    /// Load a source map — a .p2map, a cc65 .dbg or an ACME report — the
    /// Source tab's button, and `--source-map`. Same rules; load the symbols
    /// first when an ACME `!pseudopc` names a label.
    bool loadSourceMapFile(const std::string& path);
    /// The program was assembled again and is about to be started: read its
    /// symbol files again and move the breakpoints to their labels' new
    /// addresses, removing those that have none (SymbolStops.h). Nothing moves
    /// and nothing is removed without symbols, or when a file cannot be read.
    /// Returns what the user should know, or "". The caller must NOT hold the lock.
    std::string followRebuiltProgram(EmulationController& ctrl);
    const std::string& symbolStatus() const { return symbolStatus_; }
    const std::string& sourceStatus() const { return sourceStatus_; }

    /// This window's half of a session (SessionDebugger.h): the Watch list,
    /// the cycle mark, and — `withPaths`, the privacy choice — the paths of
    /// the symbol file and source map loaded. UI thread.
    SessionDebuggerUi sessionUi(bool withPaths) const;
    /// Whether the window holds work a session load must not take away.
    bool sessionUiHoldsState() const { return !watches_.text().empty(); }
    /// `replace`: the Watch list and the mark become the session's. The files
    /// are re-read FRESH from the recorded paths when the window has none
    /// loaded (or `replace`) — never over a file named on the command line.
    /// Each file it could not read is said in `notes`.
    void applySessionUi(const SessionDebuggerUi& ui, bool replace, std::vector<std::string>& notes);
    /// `--symbols` / `--source-map`: a session's files never replace these.
    void pinCommandLineFiles(bool symbols, bool sourceMap)
    { pinnedSymbols_ = pinnedSymbols_ || symbols; pinnedSourceMap_ = pinnedSourceMap_ || sourceMap; }
    /// The "Save state here" button (stopped): MainWindow takes the request
    /// and saves a new state file (QuickSlots.h).
    bool takeSaveStateRequest() { const bool r = saveStateRequested_; saveStateRequested_ = false; return r; }
    /// "Show $xxxx in the Memory Viewer" picked in a menu here: MainWindow
    /// takes it and hands it to the viewers (DebugCoordinator).
    bool takeMemoryViewerRequest(uint16_t& addr)
    {
        if (!memViewerRequest_) return false;
        memViewerRequest_ = false;
        addr = memViewerAddr_;
        return true;
    }

private:
    /// A value snapshot of everything the panel draws, taken under the lock
    /// in one go. Nothing below is a pointer into live emulator state — that
    /// was the 2026-08-02 disk-path race, and it applies here for the same
    /// reason (see tests/disk_path_snapshot_test.cpp).
    struct Snapshot {
        uint8_t  a = 0, x = 0, y = 0, p = 0, sp = 0;
        uint16_t pc = 0;
        /// The core's instruction set (`M6502::instructionSet()`), NCR
        /// included — the listing and the assembler decode this.
        Cpu6502Set isa   = Cpu6502Set::Nmos6502;
        bool     running = false;
        bool     romPatched = false;
        bool     lcVisible = false;
        bool     halted  = false;
        /// Step Back / Run Back: possible now, and when not, why (a static
        /// string of EmulationController::debugCanStepBack).
        bool        canGoBack = false;
        const char* whyNoBack = nullptr;
        bool        recording = false;     ///< the rewind ring is recording
        bool        scrubbing = false;     ///< ...and the Rewind panel is scrubbing it
        Debugger::Hit hit{};
        std::vector<DebugAddress> breakpoints;
        std::vector<DebugBank> banks;
        DebugBank pcBank;
        MemoryRow memoryRow;       ///< the Memory row: banks read and written
        DebugAddress destination;
        uint8_t beforeWrite = 0;
        bool pcWrites = false;     ///< the PC's instruction writes `destination`
        std::vector<Debugger::Watch> watchpoints;
        std::map<DebugAddress, Debugger::Condition> conditions;
        Debugger::GateMap bpGates, wpGates;      ///< gates and pass counts
        bool profiling = false, historyEnabled = false;
        bool breakOnBrk = false;               ///< Debugger::breakOnBrk
        std::vector<Debugger::ProfileEntry> profile;
        std::vector<Debugger::TraceEntry> history;
        /// Interrupt share of each completed video frame, oldest first, in
        /// percent (the histogram's input), and its summary.
        std::vector<float> interruptLoad;
        InterruptLoad::Summary interruptSummary;
        uint32_t interruptEntriesLast = 0;
        pom2::OsTraceKinds trace;
        /// 64 KiB of main RAM, copied so the disassembly can be laid out
        /// after the lock is released.
        std::vector<uint8_t> memory;
        /// CPU cycles since power-on (`Memory::getCycleCounter`) — the
        /// cycle counter's clock — and the BEAM's clock (`videoNow`), which
        /// an accelerator leaves at the stock rate, for the H/V readout.
        uint64_t cycles = 0;
        uint64_t videoCycle = 0;
        VideoStandard standard = VideoStandard::NTSC;
        /// For the listing's built-in I/O names (AppleIoNames.h): what sits
        /// in each slot (0 nothing known, 1 a 6522 sound card, 2 a Disk II),
        /// and whether this is a //c-class machine.
        Memory::DisplayState video;      ///< the live video switches
        uint8_t slotKind[8] = {};
        bool iieClass = false;
        bool iicClass = false;
        uint8_t auxBank = 0;             ///< the RamWorks bank the CPU has selected
    };
    void captureSnapshot(EmulationController& ctrl, Snapshot& snap);
    void applyGate(EmulationController& ctrl);

    /// The listing's view of the snapshot (DisasmListing.h), and the
    /// switch that names the machine's own addresses in its operand notes.
    ListingFrame listingFrame(const Snapshot& snap) const;
    bool ioNames_ = true;

    void drawControls(EmulationController& ctrl, const Snapshot& snap);
    void drawRegisters(const Snapshot& snap);
    void drawDisassembly(EmulationController& ctrl, const Snapshot& snap);
    void drawBreakpointList(EmulationController& ctrl, const Snapshot& snap);
    /// The breakpoint whose "when" the popup is editing: a PC breakpoint
    /// (`memory` false) or a memory one. Working copies, written on Apply.
    struct GateEdit {
        bool memory = false, request = false;
        DebugAddress at;
        int access = Debugger::Write;
        bool conditionOn = false, expressionOn = false;
        char expression[513]{};
        std::string error;
        Debugger::Condition condition;
        Debugger::Gate gate;
        uint64_t passes = 0;
    };
    GateEdit edit_;
    void openGateEditor(const Snapshot& snap, bool memory, DebugAddress at);
    void drawGateEditor(EmulationController& ctrl);
    /// The address an instruction's operand names (absolute or zero page),
    /// false for immediates, branches and implied.
    static bool operandAddress(const Snapshot& snap, uint16_t addr, int len,
                               const std::string& mnemonic, uint16_t& out);
    void drawLineMenu(EmulationController& ctrl, const Snapshot& snap, uint16_t addr,
                      int len, const std::string& mnemonic, bool isBp, bool wildcard);
    void showInListing(uint16_t addr, DebugBank bank = {});
    bool showRequest_ = false;         ///< open and focus the panel next frame
    bool showPending_ = false;         ///< ...and put the listing on showAddr_
    uint16_t showAddr_ = 0;
    DebugBank showBank_{};
    bool watchWasOpen_ = false;        ///< the Watch window was drawn last frame
    void goBack(EmulationController& ctrl, const Snapshot& snap, bool toBreakpoint);
    std::string backStatus_;           ///< why the last Step Back / Run Back failed
    uint64_t    backStatusCycles_ = 0; ///< ...and where the machine stood then
    /// Window to hand the focus (and so its tab) back to after "Watch
    /// $xxxx" opened the Watch window, and for how many frames more.
    std::string returnFocusTo_;
    int         returnFocusFrames_ = 0;

    // ── Watch window ─────────────────────────────────────────────────────
    DebuggerWatchList watches_;
    char watchEntry_[256] = {0};
    int  watchFormat_ = 0;
    bool watchOpenRequest_ = false;
    int  keepBehindFrames_ = 0;   // Watch opened by request stays behind its dock node's shown tab
    std::string watchStatus_;
    /// What the entries held: at the previous UI frame (a running machine's
    /// changes), at the stop before this one and at this one (what a run or
    /// a step changed). Emptied whenever the list changes.
    using WatchSeen = debugger::WatchValue;
    struct WatchRefs {
        std::vector<WatchSeen> frame, before, stopped;
        uint64_t stopCycles = 0;
    };
    WatchRefs watchRefs_;
    /// Why the machine stopped, on a line under the command row — only when
    /// there is a reason to give (an idle "Stopped" is the row's first word).
    void drawStopBanner(const Snapshot& snap);
    void drawSource(EmulationController& ctrl, const Snapshot& snap);
    void drawAssembler(EmulationController& ctrl, const Snapshot& snap, bool local = false);
    void drawSymbols(const Snapshot& snap);
    void rebuildSymbols();
    void pollSymbols();
    bool reloadSymbolLayer(const std::string& path);
    void observeStops(EmulationController& ctrl);
    SymbolStops symbolStops_;          ///< the label each breakpoint follows
    void drawAnalysis(const Snapshot& snap);
    std::unique_ptr<Memory> previewMemory_;
    struct StopValues {
        uint64_t cycles = 0;
        uint16_t pc = 0;
        uint8_t a = 0, x = 0, y = 0, sp = 0, p = 0;
        std::vector<uint8_t> bytes;
        std::vector<DebugBank> banks;
    } previous_;
    unsigned changes_ = 0;
    uint8_t flagChanges_ = 0;
    double highlightUntil_ = 0;
    std::string memoryChanges_;
    int colourProfile_ = 0;
    bool focusPending_ = false;
    FocusIfOpen pauseFocus_;
    void drawProfiler(EmulationController& ctrl, Snapshot& snap);

    /// Everything under the listing shares ONE tab strip — the breakpoint
    /// list first, then the rarely used tools (Assemble, Symbols, Source,
    /// Profiler, OS calls): at most one is open, none by default, and
    /// clicking the open one folds it. One row under the listing, where the
    /// breakpoints' own header used to take a second. `shown` is the tab as
    /// it stood when the frame began — the listing was sized for it, so a
    /// click takes effect on the next frame instead of overflowing this one.
    enum { kToolCount = 6, kBreakpointsTab = 0, kAssembleTab = 1 };
    bool  headerDetailed_ = false;
    void drawStateRow(const Snapshot& snap);
    void trackLastRun(const Snapshot& snap);
    int   toolTab_ = -1;                     ///< the open tool, -1 none
    float toolHeight_[kToolCount] = {};      ///< each one's content, measured as last drawn
    void drawTools(EmulationController& ctrl, Snapshot& snap, int shown, float height);

    /// The OS-call trace, re-copied only when it has grown.
    std::vector<std::string> osLines_;
    uint64_t osEmitted_ = ~uint64_t(0);
    void drawOsCalls(EmulationController& ctrl, Snapshot& snap);

    /// The listing (DisasmListing.h, shared with the Memory Viewer's code
    /// view): its origin, which follows the PC unless the user has scrolled
    /// away (`lookingAround` — following suspended by a scroll / Go to), and
    /// its cursor, the address last clicked — the target of Run To Cursor.
    ListingCursor listing_;
    /// What the listing knows about where instructions start, this frame
    /// (DisasmNavigation.h): the PC, the history's and the profile's entries,
    /// the PC breakpoints and the stated starts mapped now (sorted), then the
    /// labels of the symbols. Built from the snapshot, so nothing is spent
    /// while the panel is closed.
    std::vector<uint16_t> knownStarts_;
    const DebugBank* evidenceBanks_ = nullptr;
    DisasmEvidence evidence_;
    void noteKnownStarts(const Snapshot& snap);
    DisasmView listingView(const Snapshot& snap) const { return {snap.memory.data(), snap.isa, &evidence_}; }
    uint64_t seenStops_ = 0;
    uint64_t cursorCycles_ = 0;
    bool selectPc_ = true;
    std::vector<uint16_t> operandHistory_;
    bool      followPc_    = true;     ///< the checkbox; only the user writes it
    bool      following() const { return followPc_ && !listing_.lookingAround; }
    /// The machine was running at the previous frame: a stop then brings the
    /// view back to the PC even after the user scrolled away.
    bool      wasRunning_  = false;
    /// "Go to" box: a hex address, or a label from the loaded symbols.
    char      gotoEntry_[64] = {0};
    void drawNavigation(const Snapshot& snap);
    /// AppleWin's debugger keys, while this window has the focus.
    void handleKeys(EmulationController& ctrl, const Snapshot& snap);
    /// Scroll the listing by `instructions` (negative = up) and stop
    /// following the PC.
    void scrollView(const Snapshot& snap, int instructions);

    bool      gotoFailed_  = false;

    /// The resettable cycle counter: cycles counted from `cycleMark_`.
    uint64_t  cycleMark_ = 0;
    /// Cycles of the last run or step: the counter where the machine last
    /// stood still, and how far it moved before standing still again —
    /// "break at A, Run, break at B" reads B - A with no click.
    uint64_t  stopCycles_   = 0;
    uint64_t  lastRunCycles_ = 0;
    bool      haveStop_ = false, haveLastRun_ = false;
    void drawBeamAndCycles(const Snapshot& snap);
    /// Address typed into the "add breakpoint" box, as text so a half-typed
    /// value does not jump the view.
    char      bpEntry_[256]  = {0};
    /// Kind the "add" row creates: 0 = BP (on the PC), else Debugger::Access
    /// (1 BPMR, 2 BPMW, 3 both).
    int       bpKind_ = 0;
    std::string bpStatus_;
    char symbolPath_[1024] = {};
    DebuggerSymbols symbols_;
    DebuggerSourceMap sourceMap_;
    char sourceMapPath_[1024] = {};
    std::string sourceStatus_, sourceRoot_, sourceFile_;
    std::vector<std::string> sourceLines_;
    bool sourceLoaded_ = false;
    /// An ACME report carries each listed line's text (file → line → text,
    /// AcmeReport.h): shown when the source file is not on disk.
    std::map<std::string, std::map<unsigned, std::string>> sourceReportText_;
    bool sourceFromReport_ = false;
    std::string symbolStatus_;
    /// The files the tables were last loaded from (for a session), and
    /// whether the command line named them.
    struct SymbolLayer {
        std::string path;
        DebuggerSymbols table;
        bool enabled = true;
        std::filesystem::file_time_type stamp{};
        unsigned conflicts = 0;
    };
    std::vector<SymbolLayer> layers_;
    bool autoReload_ = false;
    double nextPoll_ = 0;
    char symbolFilter_[96]{};
    std::vector<uint16_t> references_;
    std::string loadedSourceMapPath_;
    bool pinnedSymbols_ = false, pinnedSourceMap_ = false, saveStateRequested_ = false;
    bool memViewerRequest_ = false;
    uint16_t memViewerAddr_ = 0;
    /// UI-017: the instruction trace this panel attached (null = none) and
    /// what the last trace / callgrind export said.
    std::unique_ptr<InstructionTrace> trace_;
    std::string traceStatus_;
    void drawTraceAndExport(EmulationController& ctrl);
    /// Detach the trace (under the lock), then close its file (without it).
    void attachTrace(EmulationController& ctrl, std::unique_ptr<InstructionTrace> trace);
    bool closeTrace(EmulationController& ctrl);
    bool allowRomPatch_ = false;
    int  assemblyTarget_ = 0;      ///< 0 as mapped, 1 main, 2 aux, 3 LC bank 1, 4 LC bank 2
    bool focusInstruction_ = false, openLineAssembly_ = false;
    char assemblyAddress_[8] = {"0300"};
    /// Just assembled there (-1: nothing): the next frame, which has the new
    /// bytes, puts the listing on that instruction.
    int  assembledAt_ = -1;
    char assemblySource_[128] = {"LDA #$00"};
    std::string assemblyStatus_;
};

} // namespace pom2

#endif // POM2_DEBUGGER_IMGUI_H
