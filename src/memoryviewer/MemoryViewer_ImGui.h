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

// MemoryViewer_ImGui — ONE Memory Viewer window's body. Up to eight are open
// at once (DebugCoordinator owns them; MemoryViewerPolicy.h says why eight).
//
// Two views of the same place (Grouik's request, 2026-11-30):
//
//   * HEX — a fixed-pitch grid: the bank-qualified address (`main:$7E82`,
//     `aux0:`, `lc1:`, `rom0:`, `slot6:` — the Debugger's names), the bytes,
//     and the Apple II text the bytes are (normal, inverse, flashing,
//     MouseText). 8 / 16 / 32 bytes a row or "fit the window"; the CPU's
//     view or one physical bank; the wheel moves it by lines; a drag selects
//     a range; a double-click follows the 16-bit word there, with back and
//     forward; a byte is typed over in place (the CPU's view only).
//   * CODE — the Debugger's own listing (DisasmListing.h), the same lines,
//     gutter and menu, but it stays where it was put while the Debugger's
//     follows the PC: look at a routine here while stepping there. With a
//     physical bank chosen, that bank's bytes stand over the CPU's view
//     (`composeCode`): code sitting in aux or in the other $D000 bank is read
//     without switching it in, and every line names its bank.
//
// ── Locking ──────────────────────────────────────────────────────────────
// The window never touches the machine. DebugCoordinator copies what every
// open viewer needs ONCE per frame under the state lock
// (`captureMemoryViewerFrame` + the CPU registers and breakpoints), releases
// it, and each viewer draws from that copy. What a viewer asks of the
// machine — a byte typed in, a breakpoint, run to here — is queued
// (`takeRequest`, `flushPendingWrites`) and applied by the coordinator once
// every viewer has drawn, each action taking the lock itself.
//
// ── I/O space ────────────────────────────────────────────────────────────
// $C000-$C0FF is shown as "--": a read of a soft switch is an ACTION (it
// flips paging, clears the keyboard strobe, steps a drive), so the viewer
// never reads it; hovering one names the switch instead (AppleIoNames.h).
// $C100-$CFFF shows what Memory::peekCpuView can say without an action —
// the internal ROM, a card that answers its own side-effect-free peek, else
// the flat mirror — exactly what the Debugger's listing shows there.

#ifndef POM2_MEMORY_VIEWER_IMGUI_H
#define POM2_MEMORY_VIEWER_IMGUI_H

#include "DebugAddress.h"
#include "DebugAddressMenu.h"
#include "DisasmListing.h"
#include "MemoryViewerPolicy.h"
#include "Opcode6502.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

struct ImFont;

/// Everything the open viewers read in one frame, copied under ONE lock.
struct MemoryViewerFrame {
    bool valid = false;
    std::vector<uint8_t> cpu;                    ///< 64 KiB, Memory::snapshotCpuView
    std::array<pom2::DebugBank, 256> pageBanks{};///< Memory::debugBank of each page
    /// 64 Ki entries, pageBanks spread to every byte — only when a code view
    /// is open (the listing names each line's bank).
    std::vector<pom2::DebugBank> banks;
    /// One physical bank a viewer shows: its bytes, and which of them could
    /// be read without an action (a slot ROM's card may not say).
    struct Physical {
        pom2::DebugBank source;
        std::vector<uint8_t> bytes, known;
    };
    std::vector<Physical> physical;
    // The machine, as the listing and the follow options read it.
    uint16_t pc = 0;
    uint8_t  sp = 0;
    pom2::Cpu6502Set isa = pom2::Cpu6502Set::Nmos6502;
    bool     running = false;
    uint64_t cycles = 0;
    std::vector<pom2::DebugAddress> breakpoints, disabledBreakpoints;   ///< sorted; the second: those switched off
    uint8_t  slotKind[8] = {};
    bool     iicClass = false;
    bool     iie = false;
    bool     altChar = false;
    uint32_t auxBanks = 1;                       ///< RamWorks banks installed (1 = stock aux)
    std::array<bool, 8> slotHasCard{};           ///< for the bank combo's slot ROMs

    /// The bytes of `source` and, for a physical one, which are known
    /// (null for the CPU's view: all are). Null bytes when not captured.
    const uint8_t* bytesFor(const pom2::DebugBank& source, const uint8_t** known) const;
};

class MemoryViewer_ImGui
{
public:
    MemoryViewer_ImGui() = default;

    /// What the viewer reads from the Debugger: its labels, Go to's parser.
    struct Context {
        pom2::ListingLabel label;
        std::function<bool(std::string_view, pom2::DebugAddress&)> resolve;
        bool ioNames = true;
        ImFont* mono = nullptr;
    };

    /// The window's contents (the caller owns Begin / End). Draws from
    /// `frame` only; takes no lock and calls no write sink.
    void render(const MemoryViewerFrame& frame, const Context& context);
    /// The window was not drawn this frame (closed, or a tab behind
    /// another): "changed" starts over when it comes back.
    void notShown();

    /// Apply the bytes typed in during render(), in order, through the
    /// write callback — with the state lock RELEASED (the callback takes
    /// it, and it is non-recursive).
    void flushPendingWrites();
    using WriteCallback = std::function<int(uint16_t, uint8_t, pom2::DebugBank&)>;
    /// A negative result refuses the edit. The bank is set on the first write
    /// and must match on undo and redo. The sink stores `value` at `addr` as the CPU would (under the lock)
    /// and returns the byte it replaced, read at the WRITE target — the
    /// undo record is built from that, never from the read view (RAMRD vs
    /// RAMWRT under 80STORE).
    void setWriteCallback(WriteCallback cb) { writeCallback_ = std::move(cb); }

    /// Put the view on `address` (the history keeps where it was).
    void navigateToAddress(int address);
    /// The cell `location` names, in the bank that holds it; an unqualified
    /// address is one the CPU sees, so in the CPU view (navigateToAddress
    /// keeps the bank chosen).
    void show(pom2::DebugAddress location);

    /// The byte under the cursor (the moving end of the selection); false
    /// when nothing is selected.
    bool cursor(uint16_t& at) const { at = sel_.end; return sel_.active; }

    /// The bytes the hex grid showed last frame (the memory maps draw it).
    struct ViewportRange { int startAddress; int endAddress; };
    ViewportRange getViewportRange() const;

    /// What the viewer asks of the machine or of another window, once its
    /// frame is drawn (the coordinator applies it, lock released).
    struct Request {
        enum class Kind : uint8_t {
            None,
            Address,            ///< a DebugAddressMenu pick: `action` at `addr`
            NewViewer,          ///< show `addr` in a new Memory Viewer
            ToggleBreakpoint,   ///< the code view's gutter: `addr` in `bank`
            RunToHere,
            SetPc,
        };
        Kind kind = Kind::None;
        pom2::DebugAddressAction action = pom2::DebugAddressAction::None;
        uint16_t addr = 0;
        pom2::DebugBank bank{};
        bool isBp = false, wildcard = false;
    };
    bool takeRequest(Request& out);
    void newViewerUnavailable();

    /// What is kept across launches (MemoryViewerPolicy.h, `memory_viewer_state`).
    const pom2::memview::ViewerSettings& settings() const { return set_; }
    void setSettings(const pom2::memview::ViewerSettings& s);
    void setMode(pom2::memview::Mode mode);
    /// The source the coordinator must capture for this viewer.
    pom2::DebugBank source() const { return set_.source; }
    bool wantsCode() const { return set_.mode == pom2::memview::Mode::Code; }

private:
    pom2::memview::ViewerSettings set_;
    WriteCallback writeCallback_;
    std::vector<Request> requests_;

    // ── Hex view ─────────────────────────────────────────────────────────
    uint16_t top_ = 0;                 ///< first byte of the first row drawn
    int      rowsShown_ = 16, bprShown_ = 16;
    bool     userMoved_ = false;       ///< a scroll suspends "follow" until a stop / run
    bool     wasRunning_ = false;
    float    wheelAccum_ = 0.0f;
    pom2::memview::Selection sel_;
    bool     dragging_ = false;
    pom2::memview::History history_;
    pom2::memview::ChangeTracker changes_;
    pom2::memview::Comparison comparison_;
    pom2::DebugBank trackedSource_{};
    // The inline editor (a byte typed over).
    int      editAddr_ = -1;
    int      editDigit_ = -1;          ///< first hex digit, if typed
    struct EditRecord { uint16_t address; uint8_t oldValue; uint8_t newValue; pom2::DebugBank bank; };
    std::vector<EditRecord> undo_, redo_;
    struct PendingWrite { uint16_t address; uint8_t value; bool record; bool redo = false; };
    std::vector<PendingWrite> pendingWrites_;
    // Go to, search.
    char     gotoBuf_[64] = {};
    bool     gotoFailed_ = false;
    char     searchBuf_[128] = {};
    bool     searchText_ = false;
    bool     searchMatched_ = false;
    uint16_t searchAddress_ = 0;
    std::string status_;
    int      popupAddr_ = -1;

    // ── Code view ────────────────────────────────────────────────────────
    pom2::ListingCursor listing_;
    /// Where instructions are known to start, this frame (DisasmNavigation.h):
    /// the PC, the PC breakpoints and the stated starts in the bank listed
    /// (sorted), then the labels.
    std::vector<uint16_t> knownStarts_;
    pom2::ListingLabel evidenceLabel_;
    const pom2::DebugBank* evidenceBanks_ = nullptr;
    pom2::DisasmEvidence evidence_;
    /// What the code view decodes: the CPU's view, or the chosen bank over it.
    std::vector<uint8_t> codeBytes_;
    std::vector<pom2::DebugBank> codeBanks_;
    bool pcElsewhere_ = false;         ///< the PC's bank is not the one listed there
    /// Fill the two above; false until the bank chosen has been captured.
    bool composeCode(const MemoryViewerFrame& f);
    void noteKnownStarts(const MemoryViewerFrame& f, const Context& ctx);
    pom2::DisasmView codeView(const MemoryViewerFrame& f) const { return {codeBytes_.data(), f.isa, &evidence_}; }
    /// Where the view was below $C000 and above, for chooseSource().
    uint16_t lowPlace_ = 0x0000, highPlace_ = 0xD000;
    uint8_t  auxIndex_ = 0;            ///< the RamWorks bank last shown (Aux, ALTZP)

    void drawToolbar(const MemoryViewerFrame& f, const Context& ctx);
    void drawComparison(const MemoryViewerFrame& f);
    void drawHex(const MemoryViewerFrame& f, const Context& ctx);
    void drawCode(const MemoryViewerFrame& f, const Context& ctx);
    void drawStatus(const MemoryViewerFrame& f);
    void hexKeys();
    void codeKeys(const MemoryViewerFrame& f);
    void byteMenu(const MemoryViewerFrame& f, const uint8_t* bytes, const uint8_t* known, uint16_t addr);
    void go(uint16_t addr);            ///< move there, keeping where it was
    void goTo(pom2::DebugAddress location);
    void applyLocation(pom2::DebugAddress location);
    void chooseSource(pom2::DebugBank source);   ///< another bank, at a place it has
    void swapSource(pom2::DebugBank source);     ///< another bank, nothing moves
    void goToMachine(const MemoryViewerFrame& f, uint16_t addr);
    uint16_t shown() const;            ///< the cursor if on screen, else the view
    void noteAuxIndex();
    void back();
    void forward();
    uint16_t here() const;             ///< the cursor, on screen or not
    void search(const MemoryViewerFrame& frame, bool backwards);
    void stageEdit(uint16_t address, uint8_t value);
    void undo();
    void redo();
    void address(pom2::DebugAddressAction action, uint16_t addr, pom2::DebugBank bank = {});
    void requestNewViewer(uint16_t addr);
};

#endif // POM2_MEMORY_VIEWER_IMGUI_H
