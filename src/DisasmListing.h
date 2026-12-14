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
#include "Opcode6502.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace pom2 {

/// One frame of the machine, as a listing reads it: pointers into the
/// owner's copy.
struct ListingFrame {
    const uint8_t*   memory = nullptr;   ///< 64 KiB, the CPU's view (snapshotCpuView)
    const DebugBank* banks  = nullptr;   ///< 64 Ki entries, Memory::debugBank of each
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
    int colourProfile = 0;
    uint8_t x = 0, y = 0, p = 0;
};

/// Where a listing stands, and its cursor. One per window that draws one.
struct ListingCursor {
    /// The anchor: centred in the debugger.
    uint16_t  viewAddr = 0;
    /// A scroll / Go to moved the view away from what the owner follows.
    bool      lookingAround = false;
    uint16_t  cursorAddr = 0;            ///< the line last clicked
    DebugBank cursorBank{};
    bool      cursorValid = false;
    /// Fractional wheel travel (trackpads send fractions of a notch).
    float     wheelAccum = 0.0f;
    /// Addresses of the lines drawn last frame (cursor keys stay among them).
    std::vector<uint16_t> listed;
};

/// The label a symbol table gives an address in a bank ("" when none).
using ListingLabel = std::function<std::string(uint16_t, DebugBank)>;

/// "PAGE2 on (page 2)" for the three-byte instruction at `addr`: the
/// operand's label first, else (with `ioNames`) the machine's own name.
std::string listingOperandNote(const ListingFrame& frame, const ListingLabel& label, bool ioNames,
                               uint16_t addr, int len);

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
    /// Inside the line's right-click popup (already open): its items.
    std::function<void(uint16_t addr, int len, const std::string& mnemonic,
                       bool isBp, bool wildcard)> lineMenu;
};

/// Draw the lines into the current window (the owner's child window, with
/// the mono font pushed): as many as fit, around
/// `cursor.viewAddr`. Reads the wheel over the window and Page Up / Down
/// while it has the focus.
void drawListing(const ListingFrame& frame, ListingCursor& cursor, const ListingLabel& label,
                 bool ioNames, const ListingHooks& hooks);

} // namespace pom2

#endif // POM2_DISASM_LISTING_H
