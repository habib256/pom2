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

// DisasmNavigation — moving through a 6502 listing one line at a time.
//
// Forward is exact: an instruction's length is in its opcode. Backward is not:
// 6502 code is variable length (1-3 bytes) and the bytes before an address do
// not say where their instruction began. Every start up to kRunWindow bytes
// back is decoded forward, and the chains that land exactly on the address
// are weighed (disasmPrevious):
//   1. the LONGEST CONSISTENT RUN: the farthest start whose chain holds only
//      instructions real code uses (no BRK, KIL, unstable NMOS opcode or
//      65C02 reserved NOP) and covers no label of the user's symbols;
//   2. when that run is a single instruction and the address does not start
//      code itself (scrolling up out of a table), a long run that ends one to
//      three bytes short of it: those bytes are shown as data;
//   3. failing both, the vote of every chain that lands (the only rule until
//      2026-12-16), and failing even that, the byte before, shown as data.
// What is KNOWN wins over the guess (`StartEvidence::Known`: the PC, what the
// CPU ran — the Debugger's history and profile —, a PC breakpoint, a start the
// user stated): no line
// WALKED covers a Known start (the line before it is cut to `.BYTE`, both
// ways), and none starts inside a Known instruction. The lines a DisasmWalk
// keeps are re-checked for their length only (holds): a Known start added or
// removed under them shows once they are walked anew. A label is a softer fact (a
// self-modifying program's labels name operand bytes): chains that cover one
// lose, and going down only a line that looks like data is cut at one.
//
// The listing (DisasmWalk) keeps the lines it has drawn: a scroll moves along
// them instead of guessing again, so up N then down N comes back to the same
// lines whatever the guess was. Going down out of data, a line that is not
// code (its own run is under three instructions) is cut where a run of eight
// starts inside it (disasmWalkLength). Bytes that change under the lines (a
// program rewriting itself, a bank switched in) are seen at each layout: the
// walk is redone from the first line that no longer ends where the next one
// begins, outward from the anchor, which never moves.
//
// A line kept as data is read again in two cases. The owner puts the anchor
// on it (Go to, the PC, a followed operand): it is an instruction unless it
// covers a Known start. Or the user says so ("Disassemble from here", an
// instruction just assembled there): it is one, whatever is Known. Only the
// lines up to the next one that still fits change (disassembleAt). Before
// 2026-12-31 a `.BYTE` drawn above a Go to landing on an operand stayed one
// until the walk was left, even once an instruction was assembled there.
//
// Measured on the three ROMs a fresh tree fetches, with a recursive descent
// from each ROM's entry points as the truth (`disasm_navigation`; the
// 2026-12-16 report "the listing shifts by one byte while scrolling", no
// address given): the vote stepped back onto an operand byte at 25 / 28 / 27
// of 4 744 / 4 145 / 4 027 true instruction starts of the //e enhanced / //e
// / ][+ ROM, and a random walk of wheel and page moves from true starts drew
// 1.1-1.5 % of its lines from the middle of an instruction, 3-4 % of its moves
// not coming back to the same lines; now 3 / 2 / 1 steps, 0.01-0.06 % of the
// lines (code entered from data, where nothing is known), every move
// reversible, and none at all when every true start is Known. [F] All of it
// is a heuristic over bytes: on data it is a guess and says nothing more.
//
// Pure and lock-free: it reads a 64 KiB copy (the debugger's snapshot), never
// the live machine. Pinned by `disasm_navigation`.

#ifndef POM2_DISASM_NAVIGATION_H
#define POM2_DISASM_NAVIGATION_H

#include "Opcode6502.h"

#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

namespace pom2 {

/// How sure the listing is that an instruction starts at an address.
enum class StartEvidence : uint8_t {
    None  = 0,
    Label = 1,   ///< a label of the user's symbols
    Known = 2,   ///< the PC, an instruction the CPU ran, a PC breakpoint, a stated start
};
/// The owner's answer for one address (null: nothing is known).
using DisasmEvidence = std::function<StartEvidence(uint16_t)>;

/// What a walk through the listing reads: the bytes, the instruction set,
/// and what is known about where instructions start.
struct DisasmView {
    const uint8_t* mem = nullptr;               ///< 64 KiB
    Cpu6502Set set = Cpu6502Set::Nmos6502;
    const DisasmEvidence* evidence = nullptr;   ///< may be null
    StartEvidence at(uint16_t addr) const
    {
        return evidence && *evidence ? (*evidence)(addr) : StartEvidence::None;
    }
};

/// Bytes the step back looks through for the longest consistent run.
inline constexpr int kRunWindow = 32;

/// The opcode's own length (1-3), whatever is known.
int disasmOpcodeLength(const uint8_t* mem, uint16_t addr, Cpu6502Set set);
/// The length of the LINE at `addr`: the instruction's, unless it would cover
/// a Known start (and is not one itself) — then up to it, and `data` is set.
int disasmLineLength(const DisasmView& view, uint16_t addr, bool* data = nullptr);

/// The length of the line at `addr` as a walk going DOWN draws it: the line
/// length, except that a line which is not known to start an instruction,
/// whose own instructions turn implausible at once, is cut where a run of
/// plausible instructions starts inside it — the code after a table or a
/// string, which the forward decode would otherwise enter in the middle.
int disasmWalkLength(const DisasmView& view, uint16_t addr, bool* data = nullptr);

/// Address of the line after the one at `addr`.
uint16_t disasmNext(const DisasmView& view, uint16_t addr);
uint16_t disasmNext(const uint8_t* mem64k, uint16_t addr, Cpu6502Set set);

/// Most likely start of the line that ENDS at `addr` (the rules above).
/// Falls back to `addr - 1` when no chain lands on `addr`.
uint16_t disasmPrevious(const DisasmView& view, uint16_t addr);
uint16_t disasmPrevious(const uint8_t* mem64k, uint16_t addr, Cpu6502Set set);

/// `count` lines forward (count > 0) or backward (count < 0).
uint16_t disasmStep(const DisasmView& view, uint16_t addr, int count);
uint16_t disasmStep(const uint8_t* mem64k, uint16_t addr, int count,
                    Cpu6502Set set);

/// One line of the listing: where it starts, how many bytes it shows, and
/// whether they are shown as data (`.BYTE`) rather than an instruction.
struct DisasmLine {
    uint16_t addr = 0;
    uint8_t  length = 1;
    bool     data = false;
};

/// The lines a listing has drawn, kept between frames (header). One per
/// window that draws a listing (ListingCursor holds it).
class DisasmWalk {
public:
    /// Put the anchor on `addr`: the lines already walked are kept when
    /// `addr` is one of them, else the walk starts again from `addr`. A line
    /// kept as data the anchor is newly put on is read again (header).
    /// `readAgain`: so is one it already stands on (a Go to there, not a scroll).
    void anchorAt(const DisasmView& view, uint16_t addr, bool readAgain = false);
    /// An instruction starts at `addr`, the user says: its line is that whole
    /// instruction, and the lines after it are walked again up to the next
    /// one already kept. An anchor inside the new lines moves up to the line
    /// that holds it.
    void disassembleAt(const DisasmView& view, uint16_t addr);
    uint16_t anchor() const { return starts_.empty() ? 0 : starts_[anchor_]; }
    /// Move the anchor `count` lines (negative = up), through the lines
    /// already walked first.
    void scroll(const DisasmView& view, int count);
    /// The line `dir` (+1 / -1) lines from `addr`: the walk's neighbour when
    /// `addr` is one of its lines, else disasmStep.
    uint16_t neighbour(const DisasmView& view, uint16_t addr, int dir);
    /// `rows` lines, `above` of them before the anchor. Lines whose bytes
    /// changed since they were walked are walked again first.
    void layout(const DisasmView& view, int above, int rows, std::vector<DisasmLine>& out);

private:
    void rebuild(uint16_t addr);
    void rewalkFrom(const DisasmView& view, std::size_t i, bool whole);
    void extend(const DisasmView& view, int before, int after);
    bool holds(const DisasmView& view, std::size_t i) const;
    int  find(uint16_t addr) const;
    void trim();
    std::deque<uint16_t> starts_;   ///< line starts, in listing order
    std::deque<bool>     data_;     ///< the line was walked as data (a cut)
    std::size_t          anchor_ = 0;
};

/// Where "follow the operand" goes from the instruction at `addr` (the
/// listing's Right arrow, the Debugger's and a Memory Viewer's): a
/// three-byte instruction's absolute operand, a branch's target, a
/// Rockwell / WDC BBR / BBS's target. False for anything else (immediate,
/// zero page, implied).
bool disasmFollowTarget(const uint8_t* mem64k, uint16_t addr, Cpu6502Set set,
                        uint16_t& target);

/// Read a return target from the current CPU view of stack page $01.
uint16_t disasmReturnTarget(const uint8_t* mem, uint8_t sp, bool interruptReturn);

bool effectiveOperand(const uint8_t* mem, uint16_t pc, Cpu6502Set isa,
                      uint8_t x, uint8_t y, uint16_t& target);

} // namespace pom2

#endif // POM2_DISASM_NAVIGATION_H
