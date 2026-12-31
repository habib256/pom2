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

// DisasmListing — the Debugger's disassembly listing, as a piece two windows
// draw: the Debugger (Debugger_ImGui.cpp), whose listing follows the PC, and
// a Memory Viewer's code view (MemoryViewer_ImGui.cpp), which stays where the
// user put it — Grouik's request of 2026-11-30, "a real additional code
// view". One renderer, so both say the same thing about the same bytes:
// the bank-qualified address, the bytes, the mnemonic in the machine's own
// instruction set, the user's label, the operand's name (the user's symbols
// first, then the machine's I/O and ROM names, AppleIoNames.h), the PC line,
// the wheel by instructions. Only the Memory Viewer has the gutter that sets
// and clears a breakpoint (`toggleBreakpoint`); the Debugger draws a dot.
//
// What differs between the two owners is passed in, not decided here: where
// the listing stands and its cursor (`ListingCursor`, one per window), whether
// a scroll is allowed (the Debugger refuses one while it follows a running
// PC), what a click in the gutter does, and the right-click menu.
//
// It reads a COPY of the machine (`ListingFrame`), taken by the owner under
// the state lock; nothing here takes a lock or touches the live machine.

#ifndef POM2_DISASM_LISTING_H
#define POM2_DISASM_LISTING_H

#include "DebugAddress.h"
#include "DisasmNavigation.h"
#include "Opcode6502.h"

#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace pom2 {

/// One frame of the machine, as a listing reads it: pointers into the
/// owner's copy.
struct ListingFrame {
    const uint8_t*   memory = nullptr;   ///< 64 KiB: the CPU's view, or a viewer's bank laid over it
    const DebugBank* banks  = nullptr;   ///< 64 Ki entries: the bank each of those bytes is in
    Cpu6502Set isa = Cpu6502Set::Nmos6502;
    uint16_t pc = 0;
    bool     running = false;
    const std::vector<DebugAddress>* breakpoints = nullptr;   ///< sorted (bankBreakpoints)
    /// What sits in each slot for the I/O names: 0 nothing known, 1 a 6522
    /// sound card, 2 a Disk II. Eight entries.
    const uint8_t* slotKind = nullptr;
    bool iieClass = false;
    bool iicClass = false;
    bool debugger = false;
    /// The PC runs another bank than the one listed at its address (a Memory
    /// Viewer's code view of a bank the CPU does not see): no line is the PC's.
    bool pcElsewhere = false;
    int colourProfile = 0;
    uint8_t x = 0, y = 0, p = 0;
    /// The PC line's instruction WRITES its operand (a store, a read-modify-
    /// write): the bank its write reaches there (Memory::debugBank(target,
    /// true)) and the byte it will replace (Memory::peekCpuWriteTarget). The
    /// owner fills it, stopped; the selected PC line's note then names the
    /// written cell (writeCellNote).
    bool      pcWrites = false;
    DebugBank pcWriteBank{};
    uint8_t   pcWriteReplaced = 0;
    /// What the owner knows about where instructions start (the PC, what
    /// the CPU ran, breakpoints, stated starts, labels: DisasmNavigation.h).
    /// May be null.
    const DisasmEvidence* evidence = nullptr;
};

/// The listing's view of a frame, for the walk (DisasmNavigation.h).
inline DisasmView listingView(const ListingFrame& f) { return {f.memory, f.isa, f.evidence}; }

/// The `aaaa:vv` note at the right of the selected PC line when its
/// instruction writes `addr`. The read view's byte is not the answer then:
/// the note names the cell the write REPLACES —
///   * the same cell the listing reads:   "0300:12" (as for a read);
///   * another one (RAMWRT on with RAMRD off, $C081's read ROM / write
///     language card RAM, a card holding INH for writes): its bank first,
///     in the debugger's bank syntax, "aux0:0300:12", "lc2:D000:4C";
///   * no cell at all (a write-protected language card, ROM): the byte
///     read and "no write", "D000:4C no write".
/// Compared as physical cells (physicalCell): an A15-inverted access names
/// the aux cell it reaches.
inline std::string writeCellNote(uint16_t addr, DebugBank readBank, uint8_t readValue,
                                 DebugBank writeBank, uint8_t replaced)
{
    char text[48];
    if (writeBank.kind == DebugBank::Ignored) {
        std::snprintf(text, sizeof text, "%04X:%02X no write", addr, readValue);
        return text;
    }
    const DebugAddress cell = physicalCell({addr, writeBank});
    if (cell == physicalCell({addr, readBank}) || writeBank.kind == DebugBank::Any) {
        std::snprintf(text, sizeof text, "%04X:%02X", addr, replaced);
        return text;
    }
    std::snprintf(text, sizeof text, "%s:%04X:%02X", cell.bank.text().c_str(), cell.addr, replaced);
    return text;
}

/// The instructions the user stated ("Disassemble from here", one assembled):
/// Known starts for the owner's evidence, so a Go to elsewhere and back finds
/// them read right. For the session only. One counts while its bank is the one
/// listed there and its opcode is still the byte stated.
class StatedStarts {
public:
    static constexpr std::size_t kMax = 256;   ///< then the oldest is forgotten
    /// An instruction starts at `addr`: a start stated before that overlaps it
    /// is withdrawn, the later word being the right one.
    void add(const DisasmView& view, const DebugBank* banks, uint16_t addr);
    /// Add them to the owner's `known` starts, which overlap none of them
    /// afterwards: an old run or a breakpoint inside gives way to the user's
    /// word. The PC (`pc`, -1: not in this view) does not: the CPU is there.
    void applyTo(const DisasmView& view, const DebugBank* banks, int pc, std::vector<uint16_t>& known) const;
private:
    struct Start { DebugAddress cell; uint16_t addr = 0; uint8_t opcode = 0, length = 1; };
    std::vector<Start> starts_;
};

/// Where a listing stands, and its cursor. One per window that draws one.
struct ListingCursor {
    /// The anchor: centred in the debugger. The owner may set it anywhere;
    /// the walk below keeps its lines when it is one of them.
    uint16_t  viewAddr = 0;
    /// The lines walked so far (DisasmNavigation.h): a scroll moves along
    /// them, so the lines above the anchor do not change under the wheel.
    DisasmWalk walk;
    /// A scroll / Go to moved the view away from what the owner follows.
    bool      lookingAround = false;
    /// The owner put viewAddr there (goTo): a line kept as data is read again,
    /// even the one the anchor stands on. Never set by a scroll.
    bool      readAgain = false;
    StatedStarts stated;
    uint16_t  cursorAddr = 0;            ///< the line last clicked
    DebugBank cursorBank{};
    bool      cursorValid = false;
    /// Fractional wheel travel (trackpads send fractions of a notch).
    float     wheelAccum = 0.0f;
    /// Addresses of the lines drawn last frame (cursor keys stay among them).
    std::vector<uint16_t> listed;
    /// The view on `addr`: a Go to, a followed operand, the PC.
    void goTo(uint16_t addr) { viewAddr = addr; readAgain = true; }
    /// The walk at viewAddr, before it is moved or drawn.
    void place(const DisasmView& view)
    {
        walk.anchorAt(view, viewAddr, readAgain);
        readAgain = false;
    }
    /// Move the anchor `lines` lines along the walk (the wheel, Page Up /
    /// Down, a cursor key leaving the lines drawn).
    void scrollLines(const DisasmView& view, int lines)
    {
        place(view);
        walk.scroll(view, lines);
        viewAddr = walk.anchor();
    }
    /// "Disassemble from here": an instruction starts at `addr`
    /// (DisasmWalk::disassembleAt).
    void disassembleAt(const DisasmView& view, const DebugBank* banks, uint16_t addr)
    {
        stated.add(view, banks, addr);
        place(view);
        walk.disassembleAt(view, addr);
        viewAddr = walk.anchor();
        lookingAround = true;
    }
    /// The line `dir` lines from `addr` (the cursor keys).
    uint16_t neighbour(const DisasmView& view, uint16_t addr, int dir)
    {
        return walk.neighbour(view, addr, dir);
    }
};

/// The label a symbol table gives an address in a bank ("" when none).
using ListingLabel = std::function<std::string(uint16_t, DebugBank)>;

/// "PAGE2 on (page 2)" for the three-byte instruction at `addr`: the
/// operand's label first, else (with `ioNames`) the machine's own name.
std::string listingOperandNote(const ListingFrame& frame, const ListingLabel& label, bool ioNames,
                               uint16_t addr, int len);

/// The address the operand of the instruction at `addr` names (its zero
/// page byte, or its absolute address) — what listingOperandNote labels.
/// False for an immediate, a branch, a BRK or an implied instruction.
bool listingOperandTarget(const ListingFrame& frame, uint16_t addr, int len, uint16_t& out);

/// What the owner decides.
struct ListingHooks {
    /// Move the listing by `instructions` (negative = up): the wheel and
    /// Page Up / Page Down ask for it; the owner applies its own rule.
    std::function<void(int instructions)> scroll;
    /// Follow a double-clicked instruction's operand. Shift requests a new window.
    std::function<void(uint16_t target, bool newWindow)> followOperand;
    /// A click in the gutter (the owner takes the lock).
    std::function<void(uint16_t addr, DebugBank bank, bool isBp, bool wildcard)> toggleBreakpoint;
    /// Whether the breakpoint at that address is switched off.
    std::function<bool(DebugAddress)> disabled;
    /// Inside the line's right-click popup (already open), under the listing's
    /// own "Disassemble from here": the owner's items.
    std::function<void(uint16_t addr, int len, const std::string& mnemonic,
                       bool isBp, bool wildcard)> lineMenu;
    /// The other names the symbols give a cell, beside the label shown
    /// (DebuggerSymbols::aliases): a tooltip over the label and the
    /// operand's name lists them.
    std::function<std::vector<std::string>(uint16_t addr, DebugBank bank)> aliases;
};

/// Draw the lines into the current window (the owner's child window, with
/// the mono font pushed): as many as fit, around
/// `cursor.viewAddr`. Reads the wheel over the window and Page Up / Down
/// while it has the focus.
void drawListing(const ListingFrame& frame, ListingCursor& cursor, const ListingLabel& label,
                 bool ioNames, const ListingHooks& hooks);

} // namespace pom2

#endif // POM2_DISASM_LISTING_H
