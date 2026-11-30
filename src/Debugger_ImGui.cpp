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

// Debugger_ImGui — see the header for the design and the locking rule.

#include "Debugger_ImGui.h"
#include "AppleIoNames.h"
#include "SlotBus.h"
#include "SlotPeripheral.h"
#include "BeamPosition.h"
#include "DisasmNavigation.h"
#include "Pom2Theme.h"

#include "BrowserFiles.h"
#include "AcmeReport.h"
#include "Cc65DebugInfo.h"
#include "Disassembler6502.h"
#include "EmulationController.h"
#include "IconsFontAwesome6.h"
#include "M6502.h"
#include "Memory.h"
#include "NativeFileDialog.h"
#include "AtomicFileReplace.h"
#include "ProfileExport.h"
#include "ResourcePaths.h"
#include "SessionMedia.h"

#include "imgui.h"
#include "imgui_internal.h"     // NavWindow: is the Apple II Screen the focused window?
#include "Utf8Path.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <functional>

namespace pom2 {

namespace {

/// A cc65 .dbg names every line and span of a program and its libraries, so
/// it outgrows the 4 MiB a hand-written map is allowed; the CONVERTED map
/// still goes through DebuggerSourceMap's own 4 MiB and 65536-range bounds.
constexpr std::streamoff kCc65DebugFileLimit = 16 * 1024 * 1024;

/// The 6502 status byte, spelled the way a 6502 programmer reads it: an
/// upper-case letter for a set flag, a dash for a clear one. NV-BDIZC.
std::string flagsText(uint8_t p)
{
    static const char* kNames = "NV-BDIZC";
    std::string out(8, '-');
    for (int bit = 7; bit >= 0; --bit) {
        const int i = 7 - bit;
        if (kNames[i] == '-') { out[i] = '-'; continue; }
        out[i] = (p & (1u << bit)) ? kNames[i]
                                   : static_cast<char>(std::tolower(kNames[i]));
    }
    return out;
}

ImVec4 kBreakColour{0.85f, 0.30f, 0.25f, 1.0f};
ImVec4 kPcColour   {0.95f, 0.78f, 0.25f, 1.0f};
ImVec4 kDimColour  {0.55f, 0.55f, 0.60f, 1.0f};
ImVec4 kRunColour  {0.45f, 0.90f, 0.50f, 1.0f};

/// The breakpoint list's height when its header is open.
constexpr float kBreakpointListHeight = 200.0f;
/// The Go to field's width, at the end of the command row.
constexpr float kGotoFieldWidth = 140.0f;

/// Stay on the row while an item `width` wide fits, else start a new one:
/// the panel is often half a window wide.
void sameLineOrWrap(float width)
{
    ImGui::SameLine();
    if (ImGui::GetCursorPosX() + width > ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x)
        ImGui::NewLine();
}

/// The width of a text button or checkbox, for sameLineOrWrap.
float buttonWidth(const char* label)
{
    return ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
}
float checkboxWidth(const char* label)
{
    return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x +
           ImGui::CalcTextSize(label, nullptr, true).x;
}

}  // namespace

void Debugger_ImGui::render(EmulationController& ctrl, bool* open)
{
    // "Show $xxxx in the listing", asked from another window: come forward.
    if (showRequest_) {
        if (open) *open = true;
        ImGui::SetNextWindowFocus();
        showRequest_ = false;
    }
    if (open && !*open) return;

    // Docked by the layout presets (MainWindow::applyDockLayout: the Debug
    // preset puts it on the right, the Screen Inspector on the left). This
    // size only serves a window the user has pulled out to float.
    ImGui::SetNextWindowSize(ImVec2(860, 760), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Debugger", open)) { ImGui::End(); return; }

    // ── One snapshot, one lock, then draw ────────────────────────────────
    // Everything the panel needs is copied out here. The 64 KiB memcpy is the
    // expensive part and it is deliberate: laying out the disassembly under
    // the lock would hold the CPU worker still for the length of a repaint.
    Snapshot snap;
    {
        // lockState(), not a bare stateMutex: this reads the CPU and Memory,
        // and CLAUDE.md's rule is that those are reached through the RAII
        // handle so they cannot be touched without the lock having been taken.
        auto st       = ctrl.lockState();
        M6502& cpu    = st.cpu();
        Memory& mem   = st.memory();
        snap.a        = cpu.getAccumulator();
        snap.x        = cpu.getXRegister();
        snap.y        = cpu.getYRegister();
        snap.p        = cpu.getStatusRegister();
        snap.sp       = cpu.getStackPointer();
        snap.pc       = cpu.getProgramCounter();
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
        snap.memory.assign(0x10000, 0);
        mem.snapshotCpuView(snap.memory.data());
        snap.banks.resize(0x10000);
        for (unsigned a=0; a<0x10000; ++a) snap.banks[a]=mem.debugBank(static_cast<uint16_t>(a));
        snap.cycles     = mem.getCycleCounter();
        snap.videoCycle = mem.videoNow();
        snap.standard   = mem.videoStandard();
        snap.iicClass   = mem.isIIcClass();
        snap.video      = mem.getDisplayState();
        for (int slot = 1; slot <= 7; ++slot) {
            const SlotPeripheral* card = mem.slotBus().peripheral(slot);
            const std::string_view name = card ? card->name() : std::string_view{};
            snap.slotKind[slot] = (name == "Mockingboard" || name == "Phasor") ? 1
                                : name == "Disk II" ? 2 : 0;
        }
    }
    snap.running = ctrl.getMode() == EmulationController::Mode::Running;

    // A stop brings the listing back to the PC, even after the user scrolled
    // away: the wheel is for looking around, and the machine stopping is the
    // event the user was waiting for.
    // "Follow PC" is the user's switch and nothing else writes it: the wheel,
    // Go to and the other ways of looking elsewhere only SUSPEND it
    // (lookingAround_), until the next step, stop, run or Tab. They used to
    // untick the box — one brush of a trackpad and it was off ("Follow PC
    // does not hold", 2026-11-25).
    if (wasRunning_ != snap.running) {
        lookingAround_ = false;
        if (!snap.running) viewAddr_ = snap.pc;
    }
    wasRunning_ = snap.running;
    if (following()) viewAddr_ = snap.pc;
    // "Show $xxxx in the listing", asked while this panel was closed or a
    // hidden tab: applied HERE, after the lines above — which, on the frame
    // the panel comes back, would send the listing to the PC again.
    if (showPending_) {
        showPending_ = false;
        viewAddr_ = cursorAddr_ = showAddr_;
        // The bank asked for (a bank-qualified breakpoint's row), else the
        // one mapped there now: the Source pane and Run To Cursor need one.
        cursorBank_ = showBank_.kind == DebugBank::Any ? snap.banks[showAddr_] : showBank_;
        cursorValid_ = true;
        lookingAround_ = true;
    }

    // F7 steps while the window is open. Handled HERE rather than in
    // MainWindow's global key routing: the shortcut belongs to this panel and
    // should not fire when it is closed. (F8 was step-over until 2026-11-25;
    // it is now the window / kiosk toggle everywhere. Step over is
    // Ctrl+Space, as in AppleWin.)
    handleKeys(ctrl, snap);
    // RootAndChildWindows: the listing and the breakpoint list are CHILD
    // windows, and a click in one makes it the focused window — with a bare
    // IsWindowFocused() the F7 keys died exactly when the panel had focus.
    // Not while a text field is being typed in: Shift+F7 would rewind the
    // machine from the "Go to" box.
    // Nor while the Apple II Screen has the focus: the user is typing to the
    // machine there, and F7 stepped it — Shift+F7 rewound it — from a
    // keystroke meant for the emulated keyboard.
    const ImGuiWindow* focused = ImGui::GetCurrentContext()->NavWindow;
    const bool typingToMachine = !focused ||
        std::strcmp(focused->RootWindow->Name, "Apple II Screen") == 0;
    if (!ImGui::GetIO().WantTextInput && !typingToMachine &&
        (!ImGui::GetIO().WantCaptureKeyboard ||
         ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))) {
        // Shift+F7 steps BACK, Ctrl+F7 runs back. (Not Backspace: it is the
        // key that corrects a value just typed in one of this panel's
        // fields, and it would have rewound the machine.)
        const ImGuiIO& keys = ImGui::GetIO();
        if (ImGui::IsKeyPressed(ImGuiKey_F7, /*repeat=*/keys.KeyShift)) {
            lookingAround_ = false;
            // KeySuper too, on a Mac only: ImGui swaps Ctrl and Cmd there
            // (ConfigMacOSXBehaviors), so the physical Ctrl arrives as Super
            // — and fell through to a plain step, moving the machine FORWARD
            // when it was asked to go back. Elsewhere Super is the Windows key.
            const bool ctrlHeld = keys.KeyCtrl || (keys.ConfigMacOSXBehaviors && keys.KeySuper);
            if (keys.KeyShift)      goBack(ctrl, snap, false);
            else if (ctrlHeld)      goBack(ctrl, snap, true);
            else if (!keys.KeyAlt)                  ctrl.debugStepInstruction();
        }
    }

    // One command row (run state, the verbs, Rec, Run To Cursor, Follow PC,
    // Go to, Keys), then — only when there is one — why the machine stopped.
    drawControls(ctrl, snap);
    drawStopBanner(snap);
    // The refusal is about ONE attempt: gone as soon as the machine moves.
    if (snap.running || snap.cycles != backStatusCycles_) backStatus_.clear();
    if (!backStatus_.empty()) ImGui::TextColored(kBreakColour, "%s", backStatus_.c_str());
    // No separator lines: the listing's own frame is the boundary, and each
    // one cost a line of code on a laptop screen.
    if (headerDetailed_) {
        drawRegisters(snap);
        drawBeamAndCycles(snap);
    } else {
        drawStateRow(snap);
    }
    // The listing is what the panel is FOR: it comes first, across the whole
    // width (an operand's note needs the room) and takes ALL the height the
    // sections under it leave — measured for THIS frame: a folded header is
    // one row, the open breakpoint list its own height, the open tool the
    // height it last drew at. Below about eight lines of code the window
    // scrolls instead of squashing the listing. (It used to reserve six
    // header rows whatever their state, and showed ten lines in a tall panel.)
    // The open states are read as they stood when the frame began: a click
    // below the listing takes effect on the next frame, which is the one
    // sized for it.
    const ImGuiStyle& style = ImGui::GetStyle();
    const float rowH       = ImGui::GetFrameHeightWithSpacing();
    const float lineH      = ImGui::GetTextLineHeightWithSpacing();
    const float listingMin = 10.0f * lineH;          // 8 lines of code + the child's padding
    const int   toolShown  = toolTab_;
    const float avail      = ImGui::GetContentRegionAvail().y;
    float below = rowH;                              // the one tab strip
    float toolH = 0.0f;
    if (toolShown >= 0) {
        // The breakpoint list takes what it drew, up to its cap: three
        // breakpoints should not hold eleven lines of listing.
        const float drawn = toolHeight_[toolShown];
        const float want = toolShown == kBreakpointsTab
                         ? (drawn > 0.0f ? std::min(drawn, kBreakpointListHeight) : kBreakpointListHeight)
                         : drawn > 0.0f ? drawn : 14.0f * lineH;
        toolH = std::min(want, std::max(6.0f * lineH, avail - below - listingMin - style.ItemSpacing.y));
        below += toolH + style.ItemSpacing.y;
    }
    // (A few pixels of slack: the sum above lands exactly on the window's
    // bottom, and a rounding over it would bring a scrollbar.)
    const float mainHeight = std::max(listingMin, avail - below - style.ItemSpacing.y - 2.0f);
    // NoScrollWithMouse + NoScrollbar: the listing is not a scrolled region
    // (it is laid out from viewAddr_ each frame), so the wheel must neither
    // scroll it nor fall through to the Debugger window. drawDisassembly
    // reads the wheel itself and moves viewAddr_ by instructions.
    ImGui::BeginChild("##disasm", ImVec2(0, mainHeight), true,
                      ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoScrollbar);
    {
        ScopedMonoFont mono;
        drawDisassembly(ctrl, snap);
    }
    ImGui::EndChild();

    drawGateEditor(ctrl);
    drawTools(ctrl, snap, toolShown, toolH);

    ImGui::End();
}

// ── The tools under the listing: one tab strip, one open at a time ───────

void Debugger_ImGui::drawTools(EmulationController& ctrl, Snapshot& snap, int shown, float height)
{
    struct Tool { const char* tab; const char* what; };
    // The breakpoint list is the first tab: the listing's gutter sets a
    // breakpoint and a right click sets the others, so the list is for
    // reviewing them and giving them conditions. One list, three kinds — on
    // the PC (BP), on a read (BPMR), on a write (BPMW) — named as AppleWin
    // names them. Values that are only LOOKED at live in the Watch window.
    char bpTab[48];
    std::snprintf(bpTab, sizeof bpTab, "Breakpoints (%zu)###bptab",
                  snap.breakpoints.size() + snap.watchpoints.size());
    const Tool kTools[kToolCount] = {
        {bpTab,      "Breakpoints: the list of them — on the PC (BP), on a read (BPMR),\n"
                     "on a write (BPMW) — with their conditions."},
        {"Assemble", "Assemble: write one instruction into RAM, at the cursor, the PC\n"
                     "or any address (the CPU stopped)."},
        {"Symbols",  "Symbols: YOUR program's labels, from an optional file (AppleWin .sym,\n"
                     "VICE/cc65 labels, cc65 .dbg). The machine's own addresses are\n"
                     "named without one."},
        {"Source",   "Source: the line of your source the PC (or the cursor) is on,\n"
                     "from a .p2map, a cc65 .dbg or an ACME report."},
        {"Profiler", "Profiler and execution history: cycles per address, the last 256\n"
                     "steps, the interrupt load per frame, an instruction trace to a\n"
                     "file, a callgrind export."},
        {"OS calls", "OS calls and traces: ProDOS MLI, SmartPort, Monitor, Pascal BIOS,\n"
                     "Applecorn, CP/M and the Disk II head, each call with its result."},
    };
    // Tabs that are buttons: an ImGui tab bar always has one tab selected,
    // and the tools must be able to be ALL folded (the listing's room). The
    // open one wears the selected tab's colour, focused or not.
    if (ImGui::BeginTabBar("##tools")) {
        for (int i = 0; i < kToolCount; ++i) {
            const bool active = toolTab_ == i;
            if (active) {
                const ImVec4 selected = ImGui::GetStyleColorVec4(ImGuiCol_TabSelected);
                ImGui::PushStyleColor(ImGuiCol_Tab, selected);
                ImGui::PushStyleColor(ImGuiCol_TabDimmed, selected);
            }
            const bool clicked = ImGui::TabItemButton(kTools[i].tab);
            if (active) ImGui::PopStyleColor(2);
            if (clicked) toolTab_ = active ? -1 : i;
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s\n\n%s", kTools[i].what,
                                  active ? "Click to fold it." : "Click to open it under the listing; click again to fold it.");
        }
        ImGui::EndTabBar();
    }
    if (shown < 0 || shown >= kToolCount) return;
    ImGui::BeginChild("##tool", ImVec2(0, height), true);
    switch (shown) {
        case kBreakpointsTab: {
            ScopedMonoFont mono;
            drawBreakpointList(ctrl, snap);
            break;
        }
        case 1: drawAssembler(ctrl, snap); break;
        case 2: drawSymbols(); break;
        case 3: drawSource(ctrl, snap); break;
        case 4: drawProfiler(ctrl, snap); break;
        default: drawOsCalls(ctrl, snap); break;
    }
    // Its own height, for the next frame's layout: what it drew, scrolled
    // or not, and the child's bottom padding.
    toolHeight_[shown] = ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y +
                         ImGui::GetStyle().WindowPadding.y + 1.0f;
    ImGui::EndChild();
}

// ── Symbols: the built-in names, and YOUR program's from an optional file ─

void Debugger_ImGui::drawSymbols()
{
    {
        ImGui::Checkbox("Name the machine's own addresses in the listing", &ioNames_);
        ImGui::TextWrapped("Built in, no file needed: soft switches, language card, monitor ROM entry points, "
                           "ProDOS MLI, vectors, Mockingboard and Disk II registers. A symbol file adds YOUR "
                           "program's labels, and its names win.");
        ImGui::SetNextItemWidth(420);
        ImGui::InputText("File##symbols", symbolPath_, sizeof(symbolPath_));
        ImGui::SameLine();
        if (nativeFileDialogAvailable()) {
            if (ImGui::Button("Browse##symbols")) {
                std::string picked;
                if (nativeFileDialog(false, "Load debugger symbols", "sym,lbl,txt,dbg", "", "", picked) == FileDialogResult::Selected) {
                    if (picked.size() < sizeof(symbolPath_))
                        std::snprintf(symbolPath_, sizeof(symbolPath_), "%s", picked.c_str());
                    else symbolStatus_ = "The selected path is too long.";
                }
            }
            ImGui::SameLine();
        }
        if (ImGui::Button("Load symbols")) (void)loadSymbolFile(symbolPath_);
        ImGui::TextWrapped("AppleWin .sym, VICE/cc65 labels, cc65 .dbg (labels) and NAME = $address. Bank-qualified symbols are supported (entry = aux1:$0800). Use labels in the breakpoint field.");
        ImGui::TextWrapped("%s", symbolStatus_.c_str());
    }
}

bool Debugger_ImGui::loadSymbolFile(const std::string& path)
{
    // The tab shows what was loaded, whoever asked (the button or the CLI).
    if (path.size() < sizeof(symbolPath_))
        std::snprintf(symbolPath_, sizeof(symbolPath_), "%s", path.c_str());
    // File I/O stays outside stateMutex. Bound allocation before read.
    std::ifstream input(std::filesystem::u8path(path), std::ios::binary | std::ios::ate);
    const auto size = input ? input.tellg() : std::streampos{-1};
    const bool cc65 = cc65dbg::isDebugFilePath(path);
    if (size < 0 || size > (cc65 ? kCc65DebugFileLimit : 4 * 1024 * 1024)) {
        symbolStatus_ = cc65 ? "Cannot read cc65 debug file (maximum 16 MiB)."
                             : "Cannot read symbol file (maximum 4 MiB).";
        return false;
    }
    std::string text(static_cast<size_t>(size), '\0');
    input.seekg(0);
    if (!text.empty()) input.read(text.data(), static_cast<std::streamsize>(text.size()));
    cc65dbg::Conversion converted;
    if (!input) { symbolStatus_ = "Symbol file read failed."; return false; }
    if (cc65 && !cc65dbg::toSymbols(text, converted, symbolStatus_)) return false;
    if (!symbols_.load(cc65 ? converted.text : text, symbolStatus_)) return false;
    symbolStatus_ = std::to_string(symbols_.size()) + " symbols loaded";
    if (cc65) symbolStatus_ += " from cc65 debug info (" +
        std::to_string(converted.skipped) + " skipped)";
    symbolStatus_ += ".";
    loadedSymbolsPath_ = path;
    return true;
}

SessionDebuggerUi Debugger_ImGui::sessionUi(bool withPaths) const
{
    SessionDebuggerUi ui;
    ui.watchList = watches_.text();
    ui.hasMark   = cycleMark_ != 0;
    ui.cycleMark = cycleMark_;
    if (withPaths) {
        // Absolute, as the disk paths are: the session may be opened from
        // another working directory.
        const auto absolute = [](const std::string& p) {
            if (p.empty()) return std::string();
            std::error_code ec;
            const auto a = std::filesystem::absolute(std::filesystem::u8path(p), ec);
            return ec ? std::string() : a.lexically_normal().u8string();
        };
        if (symbols_.size()) ui.symbolsPath = absolute(loadedSymbolsPath_);
        if (sourceMap_.size()) ui.sourceMapPath = absolute(loadedSourceMapPath_);
    }
    return ui;
}

void Debugger_ImGui::applySessionUi(const SessionDebuggerUi& ui, bool replace,
                                    std::vector<std::string>& notes)
{
    if (replace) {
        setWatchListText(ui.watchList);
        cycleMark_ = ui.hasMark ? ui.cycleMark : 0;
    }
    // Re-read, never embedded: the assembler rewrote these at its last build.
    const auto symbolsFrom = [&](const std::string& path) {
        if (path.empty() || pinnedSymbols_ || (symbols_.size() && !replace)) return;
        if (hostPathShapeHere(path) != HostPathShape::Native) {
            notes.push_back("symbols: " + path + " is not a path on this computer"); return;
        }
        std::error_code ec;
        if (!std::filesystem::is_regular_file(std::filesystem::u8path(path), ec)) {
            notes.push_back("symbols: " + path + " is missing; none loaded"); return;
        }
        if (!loadSymbolFile(path)) notes.push_back("symbols: " + symbolStatus_);
    };
    const auto sourceMapFrom = [&](const std::string& path) {
        if (path.empty() || pinnedSourceMap_ || (sourceMap_.size() && !replace)) return;
        if (hostPathShapeHere(path) != HostPathShape::Native) {
            notes.push_back("source map: " + path + " is not a path on this computer"); return;
        }
        std::error_code ec;
        if (!std::filesystem::is_regular_file(std::filesystem::u8path(path), ec)) {
            notes.push_back("source map: " + path + " is missing; none loaded"); return;
        }
        if (!loadSourceMapFile(path)) notes.push_back("source map: " + sourceStatus_);
    };
    symbolsFrom(ui.symbolsPath);       // first: an ACME !pseudopc may name a label
    sourceMapFrom(ui.sourceMapPath);
}

// ── Profiler and execution history ──────────────────────────────────────

void Debugger_ImGui::drawProfiler(EmulationController& ctrl, Snapshot& snap)
{
    {
        if (ImGui::Checkbox("Profile CPU steps", &snap.profiling)) {
            auto st = ctrl.lockState();
            ctrl.debugger().setProfiling(snap.profiling);
            ctrl.syncDebugHook();
        }
        ImGui::SameLine();
        if (ImGui::Checkbox("Keep last 256 steps", &snap.historyEnabled)) {
            auto st = ctrl.lockState();
            ctrl.debugger().setHistoryEnabled(snap.historyEnabled);
            ctrl.syncDebugHook();
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear measurements")) {
            auto st = ctrl.lockState();
            ctrl.debugger().clearMeasurements();
        }
        ImGui::TextWrapped("Cycles include IRQ/NMI entry steps. History shows registers after each step. Reset and rewind clear measurements.");
        drawTraceAndExport(ctrl);
        // Interrupt load per video frame (InterruptLoad.h): how much of each
        // frame the IRQ/NMI handlers took, e.g. a Mockingboard player.
        if (snap.profiling || !snap.interruptLoad.empty()) {
            const auto& s = snap.interruptSummary;
            if (s.frames)
                ImGui::Text("Interrupt load per frame: last %.1f %%  mean %.1f %%  peak %.1f %%  (%u entries last frame, %zu frames)",
                            100.0 * s.last, 100.0 * s.mean, 100.0 * s.peak,
                            snap.interruptEntriesLast, s.frames);
            else
                ImGui::TextUnformatted("Interrupt load per frame: waiting for the first complete frame");
            if (!snap.interruptLoad.empty())
                ImGui::PlotHistogram("##irqload", snap.interruptLoad.data(),
                                     static_cast<int>(snap.interruptLoad.size()), 0,
                                     "IRQ/NMI share of each frame, 0-100 %", 0.0f, 100.0f,
                                     ImVec2(-1.0f, 60.0f));
        }
        ImGui::BeginChild("##measurements", ImVec2(0, 140), true);
        {
        ScopedMonoFont mono;
        if (ImGui::BeginTable("##profile", 4)) {
            ImGui::TableSetupColumn("Address"); ImGui::TableSetupColumn("Symbol");
            ImGui::TableSetupColumn("Visits"); ImGui::TableSetupColumn("Cycles");
            ImGui::TableHeadersRow();
            for (const auto& entry : snap.profile) {
                ImGui::TableNextRow(); ImGui::TableNextColumn();
                ImGui::TextUnformatted(DebugAddress{entry.pc,entry.bank}.text().c_str()); ImGui::TableNextColumn();
                ImGui::TextUnformatted(symbols_.label(entry.pc,entry.bank).c_str()); ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(entry.visits)); ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(entry.cycles));
            }
            ImGui::EndTable();
        }
        for (const auto& entry : snap.history)
            ImGui::Text("%s -> $%04X A:%02X X:%02X Y:%02X P:%02X SP:%02X (%d cycles)",
                DebugAddress{entry.pc,entry.bank}.text().c_str(), entry.nextPc, entry.a, entry.x, entry.y, entry.p, entry.sp, entry.cycles);
        }
        ImGui::EndChild();
    }
}

// ── ProDOS MLI / SmartPort / Pascal BIOS / CP/M BDOS calls ───────────────

void Debugger_ImGui::drawOsCalls(EmulationController& ctrl, Snapshot& snap)
{
    pom2::OsTraceKinds& k = snap.trace;
    bool changed = ImGui::Checkbox("ProDOS MLI", &k.mli);
    ImGui::SameLine();
    changed |= ImGui::Checkbox("SmartPort", &k.smartPort);
    ImGui::SameLine();
    changed |= ImGui::Checkbox("Disk II head", &k.disk);
    ImGui::SameLine();
    changed |= ImGui::Checkbox("Monitor", &k.monitor);
    changed |= ImGui::Checkbox("Pascal BIOS", &k.pascalBios);
    ImGui::SameLine();
    changed |= ImGui::Checkbox("Applecorn MOS", &k.applecorn);
    ImGui::SameLine();
    changed |= ImGui::Checkbox("CP/M-65", &k.cpm65);
    ImGui::SameLine();
    changed |= ImGui::Checkbox("CP/M BDOS (card Z80)", &k.bdos);
    if (changed) {
        auto st = ctrl.lockState();
        ctrl.setOsCallTrace(k);
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear##oscalls")) {
        auto st = ctrl.lockState();
        ctrl.debugger().osCalls().clear();
    }
    ImGui::SameLine();
    if (ImGui::Button("Copy##oscalls")) {
        std::string all;
        for (const auto& l : osLines_) all += l + "\n";
        ImGui::SetClipboardText(all.c_str());
    }
    ImGui::TextWrapped("Each call with its result, at its caller's address (Pascal: the BIOS entry only — it returns through the p-machine). The 6502 traces run the CPU on its debugged loop while one is on.");
    ImGui::BeginChild("##oscalls", ImVec2(0, 160), true, ImGuiWindowFlags_HorizontalScrollbar);
    {
        ScopedMonoFont mono;
        ImGuiListClipper clip;
        clip.Begin(static_cast<int>(osLines_.size()));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
                ImGui::TextUnformatted(osLines_[static_cast<std::size_t>(i)].c_str());
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f) ImGui::SetScrollHereY(1.0f);
    }
    ImGui::EndChild();
}

// ── Why are we stopped? ──────────────────────────────────────────────────

void Debugger_ImGui::drawStopBanner(const Snapshot& snap)
{
    if (snap.halted) {
        ImGui::TextColored(kBreakColour,
            "CPU halted (a JAM opcode on a 6502; STP or WAI on a 65C02) - a reset clears it.");
        return;
    }
    // Idle: "Running" / "Stopped" is the command row's first word, and costs
    // no line of its own.
    if (!snap.hit.valid()) return;
    char msg[160];
    switch (snap.hit.reason) {
        case Debugger::Reason::Breakpoint:
            std::snprintf(msg, sizeof(msg),
                          "Stopped: breakpoint at $%04X.", snap.hit.pc);
            break;
        case Debugger::Reason::StepOver:
        case Debugger::Reason::StepOut:
            std::snprintf(msg, sizeof(msg),
                          "Stopped: returned from the call to $%04X.",
                          snap.hit.pc);
            break;
        case Debugger::Reason::RunToCursor:
            std::snprintf(msg, sizeof(msg),
                          "Stopped: reached $%04X.", snap.hit.pc);
            break;
        case Debugger::Reason::StepBack:
            std::snprintf(msg, sizeof(msg),
                          "Stepped back: one instruction earlier, at $%04X.", snap.hit.pc);
            break;
        case Debugger::Reason::RunBackStart:
            std::snprintf(msg, sizeof(msg),
                          "Ran back: no breakpoint in the history - this is its oldest point.");
            break;
        case Debugger::Reason::RunBackPaused:
            std::snprintf(msg, sizeof(msg),
                          "Ran back: no breakpoint met so far - Run Back again to go further.");
            break;
        case Debugger::Reason::RunToBeam:
            std::snprintf(msg, sizeof(msg),
                          "Stopped: the beam reached the position asked for.");
            break;
        case Debugger::Reason::WatchRead:
        case Debugger::Reason::WatchWrite:
            // Two addresses, and both matter: WHAT was written, and WHO wrote
            // it. The machine's PC is neither — it is the instruction after
            // the store, because the access cannot be un-done.
            // A DMA card's processor (SoftCard Z80) held the bus: the parked
            // 6502's PC is not the one that made the access.
            if (snap.hit.busMaster)
                std::snprintf(msg, sizeof(msg),
                              "Stopped: $%04X was %s ($%02X) by the card processor holding the bus (DMA).",
                              snap.hit.addr,
                              snap.hit.reason == Debugger::Reason::WatchWrite ? "written" : "read",
                              snap.hit.value);
            else
                std::snprintf(msg, sizeof(msg),
                              "Stopped: $%04X was %s ($%02X) by the instruction at $%04X.",
                              snap.hit.addr,
                              snap.hit.reason == Debugger::Reason::WatchWrite
                                  ? "written" : "read",
                              snap.hit.value, snap.hit.pc);
            break;
        default:
            std::snprintf(msg, sizeof(msg), "Stopped.");
            break;
    }
    ImGui::TextColored(kPcColour, "%s", msg);
    // Then, on the same line while it fits: the bank the PC was in, the
    // bank of the access for a memory breakpoint, and where the beam was —
    // at the instruction's first cycle for a stop on the PC, at the cycle of
    // the ACCESS for a memory breakpoint, which is the figure a program
    // racing the beam is after.
    const bool access = snap.hit.reason == Debugger::Reason::WatchRead ||
                        snap.hit.reason == Debugger::Reason::WatchWrite;
    const auto more = [](const char* text) {
        sameLineOrWrap(ImGui::CalcTextSize(text).x);
        ImGui::TextColored(kDimColour, "%s", text);
    };
    char part[96];
    std::snprintf(part, sizeof part, "bank %s", snap.hit.pcBank.text().c_str());
    more(part);
    if (access) {
        std::snprintf(part, sizeof part, "access bank %s", snap.hit.bank.text().c_str());
        more(part);
    }
    const BeamPosition at = beamPositionAt(snap.hit.videoCycle, snap.standard);
    std::snprintf(part, sizeof part, "%s V %d  H %d%s", access ? "access at" : "beam at",
                  at.line, at.h, at.vbl ? " (VBL)" : at.hbl ? " (HBL)" : "");
    more(part);
}

// ── The command row ──────────────────────────────────────────────────────
// ONE row, wrapping only when the panel is too narrow: the run state, the
// six verbs as icons (each tooltip names it and its key), Rec, Run To
// Cursor, Follow PC, then Go to and the keys' help (drawNavigation). It
// used to take three rows and a line of its own for an idle "Stopped.".

void Debugger_ImGui::drawControls(EmulationController& ctrl, const Snapshot& snap)
{
    // The run state opens the row, in a slot as wide as its longest word, so
    // the buttons after it never move when it changes. WHY the machine
    // stopped, when there is a reason, is the line under the row.
    {
        const char* word = snap.halted ? "Halted" : snap.running ? "Running" : "Stopped";
        const ImVec4& colour = snap.halted ? kBreakColour
                             : snap.running ? kRunColour
                             : snap.hit.valid() ? kPcColour : kDimColour;
        float slot = 0.0f;
        for (const char* w : {"Running", "Stopped", "Halted"})
            slot = std::max(slot, ImGui::CalcTextSize(w).x);
        const float x0 = ImGui::GetCursorPosX();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(colour, "%s", word);
        ImGui::SameLine(x0 + slot + ImGui::GetStyle().ItemSpacing.x * 2.0f);
    }
    const float iconW = std::round(ImGui::GetFrameHeight() * 1.5f);
    const auto tip = [](const char* text) {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", text);
    };
    // Run and Stop are one button in two states: the machine is either going
    // or it is not, and a pair of buttons where one is always dead reads as
    // broken. Same reasoning as a media transport.
    if (snap.running) {
        if (ImGui::Button(ICON_FA_PAUSE "##runstop", ImVec2(iconW, 0)))
            ctrl.setMode(EmulationController::Mode::Stopped);
        tip("Stop the machine where it is (no key here; the toolbar's Pause does the same)");
    } else {
        if (ImGui::Button(ICON_FA_PLAY "##runstop", ImVec2(iconW, 0))) {
            {
                auto st = ctrl.lockState();
                ctrl.debugResume();
            }
            ctrl.setMode(EmulationController::Mode::Running);
        }
        tip("Run from the PC, until a breakpoint or Stop\n(no key here; the toolbar's Play does the same)");
    }
    sameLineOrWrap(iconW);
    if (ImGui::Button(ICON_FA_FORWARD_STEP "##step", ImVec2(iconW, 0))) {
        lookingAround_ = false; ctrl.debugStepInstruction();
    }
    tip("Step: execute one instruction (Space, F7)");
    sameLineOrWrap(iconW);
    if (ImGui::Button(ICON_FA_ARROW_ROTATE_RIGHT "##stepover", ImVec2(iconW, 0))) {
        lookingAround_ = false; ctrl.debugStepOver();
    }
    tip("Step Over: run a JSR to completion; otherwise a plain step (Ctrl+Space)");
    sameLineOrWrap(iconW);
    if (ImGui::Button(ICON_FA_RIGHT_FROM_BRACKET "##stepout", ImVec2(iconW, 0))) {
        lookingAround_ = false; ctrl.debugStepOut();
    }
    tip("Step Out: run until the current routine returns (Shift+Space)");
    // Backwards, through the rewind ring. Greyed when there is no way back:
    // the rewind is not recording, its history ends here, or the machine is
    // running — the tooltip says which.
    const auto backward = [&](const char* label, const char* what) {
        sameLineOrWrap(iconW);
        ImGui::BeginDisabled(!snap.canGoBack);
        const bool pressed = ImGui::Button(label, ImVec2(iconW, 0));
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            if (snap.canGoBack) ImGui::SetTooltip("%s", what);
            else ImGui::SetTooltip("%s\n\n%s", what, snap.whyNoBack ? snap.whyNoBack : "");
        }
        return pressed && snap.canGoBack;
    };
    if (backward(ICON_FA_BACKWARD_STEP "##stepback",
                 "Step Back: go back one instruction (Shift+F7).\n"
                 "Restores the rewind's previous frame and re-executes up to the\n"
                 "instruction before this one. Not across a key, a mouse movement\n"
                 "or bytes from outside that reached the machine while it ran.")) {
        goBack(ctrl, snap, false);
    }
    if (backward(ICON_FA_BACKWARD "##runback",
                 "Run Back: go back to the previous breakpoint (Ctrl+F7): the latest\n"
                 "point, before this one, where a breakpoint on the PC or on memory\n"
                 "would have stopped - with its conditions, not its \"ignore N\".\n"
                 "With none in the history: its oldest point.")) {
        goBack(ctrl, snap, true);
    }
    // The switch the two buttons depend on, where they are. Off by default,
    // like the Rewind panel's Record it is the same switch as (owner's
    // ruling, 2026-11-27): recording costs memory and a capture per frame,
    // and is the user's to turn on.
    sameLineOrWrap(checkboxWidth("Rec"));
    // Not during a Rewind-panel scrub: that panel ends its scrub before it
    // stops recording, and switching from here would leave the machine on
    // a scrubbed frame of a ring that is gone.
    bool recording = snap.recording;
    ImGui::BeginDisabled(snap.scrubbing);
    if (ImGui::Checkbox("Rec", &recording)) {
        auto st = ctrl.lockState();         // enabling clears the ring the worker captures into
        ctrl.rewind().setEnabled(recording);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Record the machine's history (the Rewind panel's Record).\n"
                          "Step Back and Run Back need it: tick it, then run. It keeps\n"
                          "about 30 s, a few megabytes on a stock machine.");
    sameLineOrWrap(buttonWidth("Run To Cursor"));
    ImGui::BeginDisabled(!cursorValid_);
    if (ImGui::Button("Run To Cursor"))
        ctrl.debugRunToCursor(cursorAddr_, cursorBank_);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", cursorValid_ ? "Run until the PC reaches the selected line (Ctrl+Down)"
                                             : "Click a line in the disassembly first (then Ctrl+Down)");
    // Stopped where a part has just loaded is exactly when the state is worth
    // keeping: a new session file, with these breakpoints (QuickSlots.h).
    sameLineOrWrap(buttonWidth("Save state here"));
    ImGui::BeginDisabled(snap.running);
    if (ImGui::Button("Save state here")) saveStateRequested_ = true;
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Save the machine as it stands, with the debugger's breakpoints\n"
                          "and watches, to a new session file named by the time\n"
                          "(beside the session you loaded last). Ctrl+Alt+Shift+0 does the same.");
    sameLineOrWrap(checkboxWidth("Follow PC"));
    // Following suspended by a scroll or a Go to: the box shows a dash, and
    // the note says so where the row has room for it AND for the rest of
    // the row — appearing on a wheel turn, it must not wrap the row and
    // move the listing under the pointer.
    const bool suspended = followPc_ && lookingAround_;
    if (suspended) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
    if (ImGui::Checkbox("Follow PC", &followPc_)) lookingAround_ = false;
    if (suspended) ImGui::PopItemFlag();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", suspended
            ? "Following the PC is suspended while you look elsewhere:\n"
              "Tab, a step, a stop or Run brings the listing back to the PC."
            : "Keep the listing on the PC as the machine runs and steps.");
    if (suspended) {
        const char* note = "(looking elsewhere: Tab = back to PC)";
        const ImGuiStyle& style = ImGui::GetStyle();
        const float rest = style.ItemSpacing.x * 4.0f + ImGui::CalcTextSize(note).x + kGotoFieldWidth +
                           buttonWidth("Go to") + ImGui::CalcTextSize("unknown address or label").x;
        const float boxEnd = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x;
        if (boxEnd + rest <= ImGui::GetWindowWidth() - style.WindowPadding.x) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", note);
        }
    }
    drawNavigation(snap);
}

// Step Back / Run Back, and what to say when the machine refused.
void Debugger_ImGui::goBack(EmulationController& ctrl, const Snapshot& snap, bool toBreakpoint)
{
    if (!snap.canGoBack) {
        // By key there is no greyed button under the pointer to say why.
        backStatus_ = std::string("Cannot go back: ") + (snap.whyNoBack ? snap.whyNoBack : "no history.");
        for (char& c : backStatus_) if (c == '\n') c = ' ';
        backStatusCycles_ = snap.cycles;
        return;
    }
    lookingAround_ = false;
    const bool went = toBreakpoint ? ctrl.debugRunBack() : ctrl.debugStepBack();
    // False covers several things — the history ended in the meantime, or a
    // replay was given up — so the line says what is true of all of them.
    backStatus_ = went ? std::string()
        : "Could not go back: the machine is as it was (the buttons' tooltip, or the log, says why).";
    backStatusCycles_ = snap.cycles;
}

// ── Registers ────────────────────────────────────────────────────────────

namespace {
// Every header row starts with the same 8-character label, so the values of
// CPU / Video / Memory / Beam / Cycles line up in one column. A row is a run
// of tokens: one that does not fit the panel's width continues on the next
// line, under the values and not under the label — the Debugger is often
// docked in half a window, and a row cut at the edge is a row unread.
float g_rowIndent = 0.0f;

void rowLabel(const char* label)
{
    ImGui::TextColored(kDimColour, "%-8s", label);
    ImGui::SameLine(0.0f, 0.0f);
    g_rowIndent = ImGui::GetCursorPosX();
}
// Make room for an item `width` wide: stay on the row, or wrap under it.
void flowTo(float width)
{
    const float right = ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x;
    if (ImGui::GetCursorPosX() + width > right && ImGui::GetCursorPosX() > g_rowIndent + 1.0f) {
        ImGui::NewLine();
        ImGui::SetCursorPosX(g_rowIndent);
    }
}
void token(const ImVec4& colour, const char* fmt, ...) IM_FMTARGS(2);
void token(const ImVec4& colour, const char* fmt, ...)
{
    char text[96];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    flowTo(ImGui::CalcTextSize(text).x);
    ImGui::TextColored(colour, "%s", text);
    ImGui::SameLine(0.0f, 0.0f);
}
void endRow() { ImGui::NewLine(); }

const ImVec4 kValue(0.92f, 0.92f, 0.92f, 1.0f);
const ImVec4 kOn(0.45f, 0.90f, 0.50f, 1.0f);
const ImVec4 kNote(0.95f, 0.85f, 0.35f, 1.0f);
}  // namespace

void Debugger_ImGui::drawRegisters(const Snapshot& snap)
{
    ScopedMonoFont mono;
    rowLabel("CPU");
    token(kValue, "PC $%04X  ", snap.pc);
    token(kValue, "A $%02X  ", snap.a);
    token(kValue, "X $%02X  ", snap.x);
    token(kValue, "Y $%02X  ", snap.y);
    token(kValue, "SP $%02X  ", snap.sp);
    token(kValue, "P $%02X [%s]  ", snap.p, flagsText(snap.p).c_str());
    token(kDimColour, "%s",
          snap.isa == Cpu6502Set::Ncr65C02      ? "65C02 (NCR)" :
          snap.isa == Cpu6502Set::Superset65C02 ? "65C02 (Rockwell/WDC)" : "6502 (NMOS)");
    endRow();

    // The video switches as they stand NOW (the live latches, not a frame):
    // bright = on. Every name keeps its width, so the row does not move
    // when the program flips one.
    const Memory::DisplayState& v = snap.video;
    rowLabel("Video");
    token(kOn, "%-9s", v.textMode ? "TEXT" : "GRAPHICS");
    token(v.textMode ? kDimColour : kOn, "%-6s", v.hiRes ? "HIRES" : "LORES");
    token(kOn, "%-6s", v.page2 ? "PAGE2" : "PAGE1");
    token(v.mixedMode ? kOn : kDimColour, "MIXED ");
    token(v.eightyCol ? kOn : kDimColour, "80COL ");
    token(v.dhgr ? kOn : kDimColour, "DHGR ");
    token(v.eightyStore ? kOn : kDimColour, "80STORE ");
    token(v.altChar ? kOn : kDimColour, "ALTCHAR");
    endRow();

    // What the CPU reads where: the bank mapped at each region. Anything
    // but plain main RAM or ROM is paging at work, and stands out.
    rowLabel("Memory");
    const auto region = [&](const char* name, uint16_t at) {
        const DebugBank bank = snap.banks[at];
        const bool plain = bank.kind == DebugBank::Main || bank.kind == DebugBank::Rom ||
                           bank.kind == DebugBank::Io;
        token(plain ? kDimColour : kNote, "%s %-5s", name, bank.text().c_str());
    };
    region("ZP", 0x0000);
    region("$0200", 0x0200);
    region("$0400", 0x0400);
    region("$2000", 0x2000);
    region("$C300", 0xC300);
    region("$D000", 0xD000);
    region("$E000", 0xE000);
    endRow();
}

// ── Beam position and cycle counter ─────────────────────────────────────
// French Touch's request (2026-11-25): where the beam is at instant T, and a
// counter to read the cycles spent between two points of the code.

void Debugger_ImGui::trackLastRun(const Snapshot& snap)
{
    // The last run or step. Measured only while stopped: the counter where
    // the machine stands is compared with where it stood the previous time.
    // A counter that went BACK (rewind, snapshot load, cold boot) starts the
    // measure over rather than printing a wrapped 64-bit number.
    if (!snap.running) {
        if (haveStop_ && snap.cycles > stopCycles_) {
            lastRunCycles_ = snap.cycles - stopCycles_;
            haveLastRun_ = true;
        } else if (haveStop_ && snap.cycles < stopCycles_) {
            haveLastRun_ = false;
        }
        stopCycles_ = snap.cycles;
        haveStop_ = true;
    }
}

// ── The state in TWO rows (the default) ──────────────────────────────────
// Registers, the beam and the cycles since the mark, then the video switches
// (owner, 2026-11-29: they stay visible). The banks and the rest are a hover
// away, and "more" brings the five detailed rows back. Grouik (French Touch), 2026-11-29: "the more
// code is visible, the better" — on a laptop each row here is a line of
// listing.

void Debugger_ImGui::drawStateRow(const Snapshot& snap)
{
    trackLastRun(snap);
    ScopedMonoFont mono;
    const BeamPosition b = beamPositionAt(snap.videoCycle, snap.standard);
    const ImVec4 beamColour = (b.vbl || b.hbl) ? kNote : kOn;
    g_rowIndent = ImGui::GetCursorPosX();
    ImGui::BeginGroup();
    token(kValue, "PC $%04X ", snap.pc);
    token(kValue, "A $%02X ", snap.a);
    token(kValue, "X $%02X ", snap.x);
    token(kValue, "Y $%02X ", snap.y);
    token(kValue, "SP $%02X ", snap.sp);
    token(kValue, "%s  ", flagsText(snap.p).c_str());
    token(beamColour, "V %3d ", b.line);
    token(beamColour, "H %2d  ", b.h);
    if (snap.cycles < cycleMark_) token(kValue, "mark --  ");
    else token(kValue, "mark +%llu  ", static_cast<unsigned long long>(snap.cycles - cycleMark_));
    ImGui::EndGroup();
    if (ImGui::IsItemHovered()) {
        const Memory::DisplayState& v = snap.video;
        const auto bank = [&](uint16_t at) { return snap.banks[at].text(); };
        char last[40];
        if (haveLastRun_) std::snprintf(last, sizeof last, "%llu", static_cast<unsigned long long>(lastRunCycles_));
        else              std::snprintf(last, sizeof last, "--");
        ImGui::SetTooltip(
            "CPU     P $%02X  %s\n"
            "Video   %s %s %s%s%s%s%s%s\n"
            "Memory  ZP %s  $0200 %s  $0400 %s  $2000 %s  $C300 %s  $D000 %s  $E000 %s\n"
            "Beam    V %d ($%03X)  H %d ($%02X)  %s  cycle %u of the %s frame\n"
            "Cycles  last run or step %s  total %llu\n\n"
            "V = line in the frame, H = cycle in the 65-cycle line (0-24 horizontal\n"
            "blanking), numbered like AppleWin's v: and h:. Green while the beam\n"
            "draws, yellow in blanking. \"more\" shows these rows above the listing.",
            snap.p,
            snap.isa == Cpu6502Set::Ncr65C02      ? "65C02 (NCR)" :
            snap.isa == Cpu6502Set::Superset65C02 ? "65C02 (Rockwell/WDC)" : "6502 (NMOS)",
            v.textMode ? "TEXT" : "GRAPHICS", v.hiRes ? "HIRES" : "LORES", v.page2 ? "PAGE2" : "PAGE1",
            v.mixedMode ? " MIXED" : "", v.eightyCol ? " 80COL" : "", v.dhgr ? " DHGR" : "",
            v.eightyStore ? " 80STORE" : "", v.altChar ? " ALTCHAR" : "",
            bank(0x0000).c_str(), bank(0x0200).c_str(), bank(0x0400).c_str(), bank(0x2000).c_str(),
            bank(0xC300).c_str(), bank(0xD000).c_str(), bank(0xE000).c_str(),
            b.line, b.line, b.h, b.h,
            b.vbl ? "vertical blanking" : b.hbl ? "horizontal blanking" : "drawing",
            b.frameCycle, snap.standard == VideoStandard::PAL ? "PAL" : "NTSC",
            last, static_cast<unsigned long long>(snap.cycles));
    }
    ImGui::SameLine(0.0f, 0.0f);
    flowTo(ImGui::CalcTextSize("Reset").x + ImGui::CalcTextSize("more").x + 28.0f);
    if (ImGui::SmallButton("Reset##mark")) cycleMark_ = snap.cycles;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Reset the cycle mark: stop at the start of the code to time,\n"
                          "Reset, then run to its end and read \"mark +N\".");
    ImGui::SameLine();
    if (ImGui::SmallButton("more##state")) headerDetailed_ = true;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Show the five detailed rows: CPU, Video, Memory, Beam, Cycles.");

    // The video switches stay in sight: mode and page changes are what a
    // beam-synchronised program is about. Bright = on; every name keeps its
    // width, so the row does not move when the program flips one.
    const Memory::DisplayState& v = snap.video;
    // (No NewLine: "more" ended the row above; one here left a blank line.)
    g_rowIndent = ImGui::GetCursorPosX();
    token(kOn, "%-9s", v.textMode ? "TEXT" : "GRAPHICS");
    token(v.textMode ? kDimColour : kOn, "%-6s", v.hiRes ? "HIRES" : "LORES");
    token(kOn, "%-6s", v.page2 ? "PAGE2" : "PAGE1");
    token(v.mixedMode ? kOn : kDimColour, "MIXED ");
    token(v.eightyCol ? kOn : kDimColour, "80COL ");
    token(v.dhgr ? kOn : kDimColour, "DHGR ");
    token(v.eightyStore ? kOn : kDimColour, "80STORE ");
    token(v.altChar ? kOn : kDimColour, "ALTCHAR");
    endRow();
}

void Debugger_ImGui::drawBeamAndCycles(const Snapshot& snap)
{
    trackLastRun(snap);
    ScopedMonoFont mono;
    const BeamPosition b = beamPositionAt(snap.videoCycle, snap.standard);
    // Green while the beam draws, yellow in blanking — AppleWin's colours.
    const ImVec4 beamColour = (b.vbl || b.hbl) ? kNote : kOn;
    rowLabel("Beam");
    token(beamColour, "V %3d ($%03X)  ", b.line, b.line);
    token(beamColour, "H %2d ($%02X)  ", b.h, b.h);
    if (b.vbl)      token(beamColour, "vertical blanking  ");
    else if (b.hbl) token(beamColour, "horizontal blanking  ");
    else            token(beamColour, "on byte %d  ", b.column);
    token(kDimColour, "cycle %u of the %s frame", b.frameCycle,
          snap.standard == VideoStandard::PAL ? "PAL" : "NTSC");
    endRow();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("V = line in the frame (0-191 visible, then vertical blanking).\n"
                          "H = cycle in the 65-cycle line (0-24 horizontal blanking,\n"
                          "25-64 the 40 bytes of the line).\n"
                          "Numbered like AppleWin's v: and h: (its default, not its \"real\" H).");

    const bool wentBack = snap.cycles < cycleMark_;
    rowLabel("Cycles");
    if (wentBack) token(kValue, "since mark --  ");
    else          token(kValue, "since mark %llu ", static_cast<unsigned long long>(snap.cycles - cycleMark_));
    flowTo(ImGui::CalcTextSize("Reset mark").x + 12.0f);
    if (ImGui::SmallButton("Reset mark")) cycleMark_ = snap.cycles;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Count from here: stop at the start of the code to time,\n"
                          "Reset mark, then run to its end.");
    ImGui::SameLine(0.0f, 0.0f);
    if (haveLastRun_) token(kValue, "  last run or step %llu", static_cast<unsigned long long>(lastRunCycles_));
    else              token(kDimColour, "  last run or step --");
    token(kDimColour, "  total %llu  ", static_cast<unsigned long long>(snap.cycles));
    flowTo(ImGui::CalcTextSize("less").x + 12.0f);
    if (ImGui::SmallButton("less##state")) headerDetailed_ = false;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Fold these rows into one, and give their lines to the listing.");
    endRow();
}

// ── Navigation: wheel, Page Up/Down, Go to ──────────────────────────────

void Debugger_ImGui::scrollView(const Snapshot& snap, int instructions)
{
    if (snap.memory.size() < 0x10000 || instructions == 0) return;
    // Running and following: the listing is pinned to a moving PC, and a
    // stray wheel event must not freeze it. Untick the box to look around.
    if (snap.running && following()) return;
    lookingAround_ = true;
    viewAddr_ = disasmStep(snap.memory.data(), viewAddr_, instructions, snap.isa);
}

// The end of the command row (drawControls): the field and its button keep
// together when the row wraps.
void Debugger_ImGui::drawNavigation(const Snapshot& snap)
{
    const float fieldW = kGotoFieldWidth;
    sameLineOrWrap(fieldW + ImGui::GetStyle().ItemSpacing.x + buttonWidth("Go to"));
    ImGui::SetNextItemWidth(fieldW);
    const bool entered = ImGui::InputTextWithHint("##goto", "$C600 or label", gotoEntry_,
                                                  sizeof(gotoEntry_),
                                                  ImGuiInputTextFlags_EnterReturnsTrue);
    if (ImGui::IsItemHovered() && !ImGui::IsItemActive())
        ImGui::SetTooltip("Go to: a hex address, a label of your symbols, or bank:$addr.\n"
                          "Enter or the Go to button puts the listing there.");
    ImGui::SameLine();
    if ((ImGui::Button("Go to") || entered) && gotoEntry_[0]) {
        DebugAddress location;
        gotoFailed_ = !symbols_.resolveLocation(gotoEntry_, location);
        if (!gotoFailed_) {
            viewAddr_    = location.addr;
            lookingAround_ = true;
            cursorAddr_  = location.addr;
            cursorBank_  = location.bank.kind == DebugBank::Any ? snap.banks[location.addr]
                                                                : location.bank;
            cursorValid_ = true;
        }
    }
    // (Beam view lives in the Screen Inspector only: it is a way of showing
    // the picture, and a second box here drove the same switch.)
    const char* failed = "unknown address or label";
    sameLineOrWrap(ImGui::CalcTextSize(gotoFailed_ ? failed : "Keys (?)").x);
    if (gotoFailed_) ImGui::TextColored(kBreakColour, "%s", failed);
    else {
        ImGui::TextColored(kDimColour, "Keys (?)");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("AppleWin's keys, while this panel has the focus\n"
                              "(Ctrl is Ctrl or Cmd on a Mac):\n"
                              "  Space, F7        step\n"
                              "  Ctrl+Space       step over\n"
                              "  Shift+Space      step out\n"
                              "  Shift+F7         step BACK (needs the rewind recording)\n"
                              "  Ctrl+F7          run back to the previous breakpoint\n"
                              "  Up / Down        move the cursor (Shift: by one byte)\n"
                              "  Page Up / Down   a screenful; the wheel scrolls too\n"
                              "  Ctrl+Down        run to the cursor\n"
                              "  Right            follow the operand's target\n"
                              "  Ctrl+Right       set PC to the cursor\n"
                              "  Shift+Left       jump to the caller\n"
                              "  Tab              back to the PC\n"
                              "Right-click a line: break here, break when its operand is\n"
                              "read or written, watch it, run to here.\n"
                              "Click the Apple II screen to type into the machine again.");
    }
}

// ── Keyboard, with AppleWin's reflexes ──────────────────────────────────
// [D] AppleWin @ 7fd7fd7c, Debug.cpp DebuggerProcessKey: Space = trace,
// Ctrl+Space = step over, Shift+Space = step out; Up / Down move the cursor,
// with Shift by one byte; Ctrl+Down = run until the cursor; Page Up / Down;
// Right = follow the operand's target, Ctrl+Right = set PC to the cursor,
// Shift+Right and Tab = back to the PC; Shift+Left = jump to the caller.
// Only while this window has the focus, and the keys are then kept from the
// Apple II (in AppleWin the debugger owns the keyboard too).

void Debugger_ImGui::handleKeys(EmulationController& ctrl, const Snapshot& snap)
{
    if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) return;
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextFrameWantCaptureKeyboard(true);
    if (io.WantTextInput || snap.memory.size() < 0x10000) return;
    const uint8_t* mem = snap.memory.data();
    const auto moveCursor = [&](uint16_t to) {
        cursorAddr_ = to; cursorBank_ = snap.banks[to]; cursorValid_ = true;
    };
    const auto show = [&](uint16_t to) { viewAddr_ = to; lookingAround_ = true; moveCursor(to); };
    const uint16_t cursor = cursorValid_ ? cursorAddr_ : snap.pc;
    // On macOS ImGui swaps Ctrl and Cmd: the physical Ctrl arrives as Super.
    // Only there — elsewhere Super is the Windows key, and Win+Down must not
    // run to the cursor.
    const bool ctrlKey = io.KeyCtrl || (io.ConfigMacOSXBehaviors && io.KeySuper);

    if (ImGui::IsKeyPressed(ImGuiKey_Space, /*repeat=*/true)) {
        lookingAround_ = false;
        if (io.KeyShift)     ctrl.debugStepOut();
        else if (ctrlKey)    ctrl.debugStepOver();
        else                 ctrl.debugStepInstruction();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Tab, false)) { lookingAround_ = false; moveCursor(snap.pc); }

    const bool up = ImGui::IsKeyPressed(ImGuiKey_UpArrow), down = ImGui::IsKeyPressed(ImGuiKey_DownArrow);
    if (down && ctrlKey) {
        if (cursorValid_) ctrl.debugRunToCursor(cursorAddr_, cursorBank_);
    } else if (up || down) {
        const int dir = down ? 1 : -1;
        if (io.KeyShift) {            // one BYTE: resynchronise a listing by hand
            viewAddr_ = static_cast<uint16_t>(viewAddr_ + dir);
            lookingAround_ = true;
        } else {
            const uint16_t to = disasmStep(mem, cursor, dir, snap.isa);
            moveCursor(to);
            // Keep the cursor on screen: scroll when it leaves the lines drawn.
            if (std::find(listed_.begin(), listed_.end(), to) == listed_.end())
                scrollView(snap, dir);
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, false)) {
        if (ctrlKey) {
            if (cursorValid_ && !snap.running) {
                auto st = ctrl.lockState();
                st.cpu().setProgramCounter(cursorAddr_);
                ctrl.noteChangedByHand();
            }
        } else if (io.KeyShift || io.KeyAlt) {
            lookingAround_ = false; moveCursor(snap.pc);
        } else {
            // The operand's target: an absolute address, or a branch's.
            int len = 1;
            (void)disassemble6502(mem, cursor, len, snap.isa);
            const uint8_t op = mem[cursor];
            const uint8_t b1 = mem[(cursor + 1) & 0xFFFF], b2 = mem[(cursor + 2) & 0xFFFF];
            const bool branch = (op & 0x1F) == 0x10 ||
                                (op == 0x80 && snap.isa != Cpu6502Set::Nmos6502);
            if (len == 3 && (op & 0x0F) == 0x0F && snap.isa == Cpu6502Set::Superset65C02)
                show(static_cast<uint16_t>(cursor + 3 + static_cast<int8_t>(b2)));   // BBR / BBS
            else if (len == 3)
                show(static_cast<uint16_t>(b1 | (b2 << 8)));
            else if (len == 2 && branch)
                show(static_cast<uint16_t>(cursor + 2 + static_cast<int8_t>(b1)));
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false) && io.KeyShift) {
        // The caller: the return address on top of the stack, plus one.
        const uint16_t lo = mem[0x0100 + ((snap.sp + 1) & 0xFF)];
        const uint16_t hi = mem[0x0100 + ((snap.sp + 2) & 0xFF)];
        show(static_cast<uint16_t>((lo | (hi << 8)) + 1));
    }
}

// ── Disassembly, with a clickable breakpoint gutter ─────────────────────

void Debugger_ImGui::drawDisassembly(EmulationController& ctrl, const Snapshot& snap)
{
    if (snap.memory.size() < 0x10000) {
        ImGui::TextDisabled("memory not attached");
        return;
    }

    const int rows = std::max(8, static_cast<int>(
        ImGui::GetContentRegionAvail().y / ImGui::GetTextLineHeightWithSpacing()) - 1);

    // The wheel moves the listing by instructions (three a notch, as a text
    // editor scrolls three lines); Page Up / Page Down by a screenful. Ctrl +
    // wheel is left alone: it is POM2's interface zoom.
    const ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsWindowHovered() && io.MouseWheel != 0.0f && !io.KeyCtrl) {
        wheelAccum_ -= io.MouseWheel * 3.0f;
        const int whole = static_cast<int>(wheelAccum_);   // toward zero
        if (whole != 0) {
            wheelAccum_ -= static_cast<float>(whole);
            scrollView(snap, whole);
        }
    }
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !io.WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) scrollView(snap, rows - 4);
        if (ImGui::IsKeyPressed(ImGuiKey_PageUp))   scrollView(snap, -(rows - 4));
    }

    // Start three instructions above the anchor so the user sees where the
    // machine came from, not just where it is. Walking back through variable-
    // length code is a vote (DisasmNavigation.h): exact on real code, a guess
    // on data.
    uint16_t addr = disasmStep(snap.memory.data(), viewAddr_, -3, snap.isa);
    listed_.clear();

    for (int i = 0; i < rows; ++i) {
        int len = 1;
        const std::string mnem =
            disassemble6502(snap.memory.data(), addr, len, snap.isa);
        listed_.push_back(addr);
        const bool isPc = (addr == snap.pc);
        const DebugAddress location{addr,snap.banks[addr]};
        const bool wildcard = std::binary_search(snap.breakpoints.begin(),snap.breakpoints.end(),DebugAddress{addr,{}});
        const bool isBp = wildcard || std::binary_search(snap.breakpoints.begin(),snap.breakpoints.end(),location);

        // The gutter IS the control: clicking it toggles the breakpoint, the
        // way every debugger since Turbo Pascal has worked. A separate "add
        // breakpoint" dialog for the common case would be a worse tool.
        ImGui::PushID(static_cast<int>(addr));
        const char* mark = isBp ? "*" : " ";
        if (ImGui::SmallButton(mark)) {
            auto st = ctrl.lockState();
            if (isBp) ctrl.debugger().removeBreakpoint(addr,wildcard ? DebugBank{} : location.bank);
            else ctrl.debugger().addBreakpoint(addr,location.bank);
            ctrl.syncDebugHook();          // touches the CPU — hence lockState
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(isBp ? "Remove breakpoint at $%04X"
                                   : "Break at $%04X (right-click the line for more)", addr);
        ImGui::PopID();
        ImGui::SameLine();

        char bytes[12] = {0};
        for (int b = 0; b < len && b < 3; ++b)
            std::snprintf(bytes + b * 3, sizeof(bytes) - static_cast<std::size_t>(b) * 3,
                          "%02X ", snap.memory[(addr + b) & 0xFFFF]);

        // address  bytes  mnemonic   [own label]   ; what the operand is
        char line[192];
        const std::string label = symbols_.label(addr,location.bank);
        const std::string note  = operandNote(snap, addr, len);
        std::snprintf(line, sizeof(line), "%-11s %-9s %-12s %s%s%s%s", location.text().c_str(), bytes,
                      mnem.c_str(), label.c_str(), label.empty() || note.empty() ? "" : "  ",
                      note.empty() ? "" : "; ", note.c_str());

        if (isPc)      ImGui::PushStyleColor(ImGuiCol_Text, kPcColour);
        else if (isBp) ImGui::PushStyleColor(ImGuiCol_Text, kBreakColour);
        if (ImGui::Selectable(line, cursorValid_ && addr == cursorAddr_)) {
            cursorAddr_  = addr;
            cursorBank_ = location.bank;
            cursorValid_ = true;
        }
        if (isPc || isBp) ImGui::PopStyleColor();
        // Right click: the breakpoints and the watch this line can give.
        // (After the colour is popped: the menu is not the line's colour.)
        ImGui::PushID(static_cast<int>(addr) + 0x10000);
        if (ImGui::BeginPopupContextItem("##line")) {
            cursorAddr_ = addr; cursorBank_ = location.bank; cursorValid_ = true;
            // Hold the listing still under the menu: following a running PC
            // would take this line, and the menu with it, off the list.
            lookingAround_ = true;
            drawLineMenu(ctrl, snap, addr, len, mnem, isBp, wildcard);
            ImGui::EndPopup();
        }
        ImGui::PopID();

        addr = static_cast<uint16_t>(addr + len);
    }
}

// ── What the operand is ─────────────────────────────────────────────────

std::string Debugger_ImGui::operandNote(const Snapshot& snap, uint16_t addr, int len) const
{
    if (len != 3) return {};
    const uint8_t op = snap.memory[addr];
    // BBR / BBS are zero page + relative: no absolute operand.
    if ((op & 0x0F) == 0x0F && snap.isa == Cpu6502Set::Superset65C02) return {};
    const uint16_t target = static_cast<uint16_t>(snap.memory[(addr + 1) & 0xFFFF] |
                                                  (snap.memory[(addr + 2) & 0xFFFF] << 8));
    // The program's own name for it first: a symbol file is its vocabulary.
    std::string own = symbols_.label(target, snap.banks[target]);
    if (!own.empty() || !ioNames_) return own;
    if (const char* rom = monitorEntryName(target)) return rom;
    if (target < 0xC000 || target > 0xC7FF) return {};
    if (target < 0xC090) {
        const char* name = motherboardIoName(target, snap.iicClass);
        return name ? name : std::string{};
    }
    char text[64];
    if (target < 0xC100) {                       // $C0nX: slot n-8's switches
        const int slot = ((target >> 4) & 0x0F) - 8;
        if (snap.slotKind[slot] != 2) return {};
        std::snprintf(text, sizeof text, "Disk II slot %d: %s", slot, diskIISwitchName(target & 0x0F));
        return text;
    }
    const int slot = (target >> 8) & 0x07;        // $Cn00-$CnFF: slot n's page
    if (snap.slotKind[slot] != 1) return {};
    std::snprintf(text, sizeof text, "Mockingboard slot %d: VIA %d %s", slot,
                  (target & 0x80) ? 2 : 1, via6522RegisterName(target & 0x0F));
    return text;
}

bool Debugger_ImGui::loadSourceMapFile(const std::string& path)
{
    if (path.size() < sizeof(sourceMapPath_))
        std::snprintf(sourceMapPath_, sizeof(sourceMapPath_), "%s", path.c_str());
    // A cc65 .dbg or an ACME report (acme -r) is converted to .p2map
    // text and fed to the same importer (Cc65DebugInfo.h, AcmeReport.h);
    // the paths they name are relative to the directory the tool ran
    // in, normally the file's own. Told apart by their content (the
    // report's "; ******** Source:" banner, the .dbg's version record),
    // the .dbg also by its extension. Read up to the larger bound: a
    // plain map still meets the importer's own 4 MiB.
    std::string text;
    {
        std::ifstream file(std::filesystem::u8path(path), std::ios::binary | std::ios::ate);
        const auto size = file ? file.tellg() : std::streampos{-1};
        if (size < 0 || size > kCc65DebugFileLimit) {
            sourceStatus_ = "Cannot read the map file (maximum 16 MiB).";
            return false;
        }
        text.assign(static_cast<size_t>(size), '\0');
        file.seekg(0);
        if (!text.empty()) file.read(text.data(), static_cast<std::streamsize>(text.size()));
        if (!file) { sourceStatus_ = "Cannot read the map file (maximum 16 MiB)."; return false; }
    }
    cc65dbg::Conversion converted;
    acme::Conversion report;
    const bool isAcme=acme::looksLikeReport(text);
    const bool cc65=!isAcme && (cc65dbg::isDebugFilePath(path) ||
                                text.compare(0,14,"version\tmajor=")==0);
    // A !pseudopc address may name a label: the ones loaded in Symbols.
    auto label = [this](std::string_view name, long long& value) {
        uint16_t addr=0, literal=0;
        if (!symbols_.resolve(name,addr)) return false;
        // resolve() also reads bare hex: "BEEF" must be a loaded name.
        if (DebuggerSymbols::address(name,literal) && symbols_.label(addr)!=name) return false;
        value=addr; return true;
    };
    if (cc65 && !cc65dbg::toSourceMap(text,converted,sourceStatus_)) return false;
    if (isAcme && !acme::toSourceMap(text,report,sourceStatus_,{},label)) return false;
    if (!sourceMap_.load(cc65 ? converted.text : isAcme ? report.text : text,sourceStatus_)) return false;
    sourceRoot_=std::filesystem::u8path(path).parent_path().u8string();
    sourceStatus_=std::to_string(sourceMap_.size())+" source ranges loaded"+
        (cc65 ? " from cc65 debug info." : isAcme ? " from an ACME report." : ".");
    if (report.unresolved)
        sourceStatus_+=" "+std::to_string(report.unresolved)+" line(s) in !pseudopc blocks"
            " left out: their address names a label. Load the label file (acme -l) in"
            " Symbols, then load the report again.";
    if (report.skipped)
        sourceStatus_+=" "+std::to_string(report.skipped)+" line(s) not fully mapped"
            " (past $FFFF, or on bytes an earlier line maps).";
    sourceReportText_=std::move(report.sourceText);
    sourceFile_.clear(); sourceLoaded_=false;
    loadedSourceMapPath_ = path;
    return true;
}

// Source files are read on the UI thread, after the machine snapshot lock.
void Debugger_ImGui::drawSource(EmulationController& ctrl, const Snapshot& snap)
{
    ImGui::SetNextItemWidth(420);
    ImGui::InputText("Map file", sourceMapPath_, sizeof(sourceMapPath_));
    ImGui::SameLine();
    if (nativeFileDialogAvailable() && ImGui::Button("Browse##source")) {
        std::string picked;
        if (nativeFileDialog(false,"Load source map","p2map,dbg,txt,lst,rep","","",picked)==FileDialogResult::Selected) {
            if (picked.size()<sizeof(sourceMapPath_))
                std::snprintf(sourceMapPath_,sizeof(sourceMapPath_),"%s",picked.c_str());
            else sourceStatus_="The selected path is too long.";
        }
    }
    auto readBounded = [](const std::filesystem::path& path, std::string& text,
                          std::streamoff limit=4*1024*1024) {
        std::ifstream file(path,std::ios::binary|std::ios::ate);
        const auto size=file ? file.tellg() : std::streampos{-1};
        if (size<0 || size>limit) return false;
        std::string value(static_cast<size_t>(size),'\0');
        file.seekg(0);
        if (!value.empty()) file.read(value.data(),static_cast<std::streamsize>(value.size()));
        if (!file) return false;
        text=std::move(value); return true;
    };
    if (ImGui::Button("Load source map")) (void)loadSourceMapFile(sourceMapPath_);
    ImGui::TextWrapped("A .p2map, a cc65 .dbg (ld65 --dbgfile, assembled with -g) or an ACME report (acme -r). Map rows: aux0:$0800-$0802 \"src/main.s\" 42. Paths are relative to the map. Ranges use inclusive hexadecimal addresses; lines start at 1.");
    ImGui::TextWrapped("%s",sourceStatus_.c_str());
    const DebugAddress location{following() || !cursorValid_ ? snap.pc : cursorAddr_,
        following() || !cursorValid_ ? snap.pcBank : cursorBank_};
    const auto* entry=sourceMap_.lookup(location);
    if (!entry) { ImGui::TextDisabled("No source mapping for %s",location.text().c_str()); return; }
    ImGui::Text("%s -> %s:%u",location.text().c_str(),entry->file.c_str(),entry->line);
    if (ImGui::Button("Break at source line")) {
        auto st=ctrl.lockState();
        // Not over one that is there: adding again drops its condition.
        bool there=false;
        for (const DebugAddress& b : ctrl.debugger().bankBreakpoints()) there |= b==entry->start;
        if (!there) ctrl.debugger().addBreakpoint(entry->start.addr,entry->start.bank);
        ctrl.syncDebugHook();
    }
    const auto path=(std::filesystem::u8path(sourceRoot_)/std::filesystem::u8path(entry->file)).lexically_normal();
    auto loadSource = [&] {
        std::string text;
        sourceLoaded_=readBounded(path,text);
        sourceLines_.clear();
        sourceFromReport_=false;
        if (!sourceLoaded_) {
            // Not on disk: the text an ACME report listed, when it did.
            const auto listed=sourceReportText_.find(entry->file);
            if (listed==sourceReportText_.end() || listed->second.empty()) return;
            sourceLines_.resize(listed->second.rbegin()->first);
            for (const auto& [number,line] : listed->second) sourceLines_[number-1]=line;
            sourceLoaded_=sourceFromReport_=true;
            return;
        }
        std::istringstream input(text); std::string line;
        while (std::getline(input,line)) sourceLines_.push_back(std::move(line));
    };
    if (sourceFile_!=path.u8string()) {
        sourceFile_=path.u8string();
        loadSource();
    }
    ImGui::SameLine();
    if (ImGui::Button("Reload source")) loadSource();
    if (sourceFromReport_) { ImGui::SameLine(); ImGui::TextDisabled("(file not found: the report's text)"); }
    if (!sourceLoaded_) { ImGui::TextDisabled("Cannot read source (maximum 4 MiB)."); return; }
    ImGui::BeginChild("##sourceLines",ImVec2(0,125),true,ImGuiWindowFlags_HorizontalScrollbar);
    {
        ScopedMonoFont mono;
        const unsigned first=entry->line > 4 ? entry->line-4 : 1;
        const unsigned last=std::min(entry->line+4,static_cast<unsigned>(sourceLines_.size()));
        for (unsigned number=first; number<=last; ++number) {
            if (number==entry->line) ImGui::PushStyleColor(ImGuiCol_Text,kPcColour);
            ImGui::Text("%c %5u  %s",number==entry->line ? '>' : ' ',number,sourceLines_[number-1].c_str());
            if (number==entry->line) ImGui::PopStyleColor();
        }
        if (sourceLines_.size()<entry->line) ImGui::TextDisabled("Source line is beyond end of file.");
    }
    ImGui::EndChild();
}

}  // namespace pom2

namespace pom2 {

// UI-017: every instruction to a file, and the profiler as a callgrind file.
// Both ask for the name; without a dialog they land in the user data folder.
void Debugger_ImGui::drawTraceAndExport(EmulationController& ctrl)
{
    auto pick = [](const char* title, const char* ext, const char* name) {
#ifdef __EMSCRIPTEN__
        // No save dialog in the browser: a scratch file in memory (not the
        // IndexedDB-backed /persistent), handed over as a download.
        (void)title; (void)ext;
        return (std::filesystem::path("/tmp") / name).u8string();
#else
        std::string path;
        const auto r = nativeFileDialogAvailable()
            ? nativeFileDialog(true, title, ext, "", name, path) : FileDialogResult::Unavailable;
        if (r == FileDialogResult::Cancelled) return std::string();
        if (r == FileDialogResult::Unavailable) path = (userDataDir() / pom2::fsPath(name)).u8string();
        return path;
#endif
    };
#ifndef __EMSCRIPTEN__
    // Not in the browser: ~50 MB an emulated second, in the page's memory,
    // with nowhere to stream it (bug hunt 2026-11-19).
    if (!trace_ || !trace_->isOpen()) {
        if (ImGui::Button("Trace to file...")) {
            const std::string path = pick("Save instruction trace", "txt", "pom2-trace.txt");
            if (!path.empty()) {
                auto t = std::make_unique<InstructionTrace>();
                t->setSymbols(symbols_);
                std::string why;
                // The file is created BEFORE the machine lock is taken: no
                // file I/O under stateMutex (CLAUDE.md); the trace is then
                // attached to the machine under the lock.
                if (t->openFile(std::filesystem::u8path(path), "", why)) {
                    auto st = ctrl.lockState();
                    t->attach(st.cpu(), st.memory());
                    trace_ = std::move(t);
                    ctrl.debugger().setInstructionTrace(trace_.get());
                    ctrl.syncDebugHook();
                    traceStatus_ = "tracing to " + path;
                } else {
                    traceStatus_ = why;
                }
            }
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Every executed instruction, one line each: PC, physical bank,\n"
                              "bytes, disassembly, the registers going in, cycles.\n"
                              "Large: about 50 bytes per instruction, 50 MB per emulated second.");
    } else {
        ImGui::TextColored(ImVec4(0.9f, 0.3f, 0.3f, 1.0f), "TRACE");
        ImGui::SameLine();
        ImGui::Text("%llu lines", static_cast<unsigned long long>(trace_->lines()));
        if (trace_->stopped()) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.2f, 1.0f), "(stopped: %s)",
                               trace_->stopReason().c_str());
        }
        ImGui::SameLine();
        if (ImGui::Button("Stop trace")) {
            {
                auto st = ctrl.lockState();
                ctrl.debugger().setInstructionTrace(nullptr);
                ctrl.syncDebugHook();
            }
            const auto lines = trace_->lines();
            traceStatus_ = trace_->close()
                ? std::to_string(lines) + " lines written"
                : "the trace could not be written in full (disk full?)";
            trace_.reset();
        }
    }
    ImGui::SameLine();
#endif
    if (ImGui::Button("Export callgrind...")) {
        std::vector<Debugger::ProfileEntry> profile;
        {
            auto st = ctrl.lockState();
            profile = ctrl.debugger().profile(SIZE_MAX);
        }
        if (profile.empty()) {
            traceStatus_ = "nothing profiled yet: tick \"Profile CPU steps\" and run";
        } else {
            const std::string path = pick("Export profile (callgrind)", "callgrind", "callgrind.out.pom2");
            if (!path.empty()) {
                const std::string text = callgrindProfile(profile, symbols_.size() ? &symbols_ : nullptr, "POM2");
                std::error_code ec;
                traceStatus_ = writeFileAtomic(std::filesystem::u8path(path), text.data(), text.size(), ec)
                    ? "profile saved to " + path + " (open it in KCachegrind)"
                    : "cannot write " + path + ": " + ec.message();
#ifdef __EMSCRIPTEN__
                if (!ec) {
                    std::string err;
                    traceStatus_ = downloadBrowserFile(path, "callgrind.out.pom2", err)
                        ? "profile downloaded (callgrind.out.pom2)" : "download failed: " + err;
                    std::filesystem::remove(std::filesystem::u8path(path), ec);
                }
#endif
            }
        }
    }
    if (!traceStatus_.empty()) ImGui::TextWrapped("%s", traceStatus_.c_str());
}

} // namespace pom2
