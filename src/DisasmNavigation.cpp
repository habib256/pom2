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

#include "DisasmNavigation.h"

#include "Disassembler6502.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace pom2 {

namespace {

// The NMOS opcodes no data sheet lists that programs do use, because they
// behave the same on every part (SLO RLA SRE RRA SAX LAX DCP ISC, ANC ALR
// ARR AXS and SBC #): a demo's LAX is code. [E] masswerk.at's 6502
// instruction set marks unstable only ANE (XAA), LXA (LAX #), SHA, SHX, SHY and
// TAS; LAS ($BB), which it does not mark, is left out as a caution. A listing
// heuristic: a wrong entry costs a line of the display, nothing the CPU does.
bool stableUndocumented(uint8_t op)
{
    switch (op & 0x1F) {
        case 0x03: case 0x07: case 0x0F: case 0x13: case 0x17: case 0x1B: case 0x1F:
            return op != 0x9B && op != 0x9F && op != 0x93 && op != 0xBB;   // the unstable ones
        default: break;
    }
    return op == 0x0B || op == 0x2B || op == 0x4B || op == 0x6B || op == 0xCB || op == 0xEB;
}

// Real code's instructions: not a KIL or another NMOS opcode outside the list
// above, not a 65C02 reserved NOP (real code writes $EA), not BRK — a run of
// zeros, the commonest data there is, decodes as BRK pairs. [F] A heuristic,
// measured on the ROMs (DisasmNavigation.h).
bool plausible(uint8_t op, Cpu6502Set set)
{
    if (op == 0x00) return false;
    const char* mnemonic = describeOpcode6502(op, set).mnemonic;
    if (std::strcmp(mnemonic, "???") == 0) return set == Cpu6502Set::Nmos6502 && stableUndocumented(op);
    return op == 0xEA || std::strcmp(mnemonic, "NOP") != 0;
}

// The vote's window (disasmPrevious, step 3): sixteen bytes, five to sixteen
// instructions.
constexpr int kVoteWindow = 16;
// Going down, a line whose own run of plausible instructions is shorter than
// kResyncCheck (data, most likely) is cut where a run of kResyncRun starts
// inside it (disasmWalkLength) — or at a label inside it.
constexpr int kResyncCheck = 3;
constexpr int kResyncRun   = 8;
// The run that must end one to three bytes short of an address for those
// bytes to be read as data (disasmPrevious, step 2).
constexpr int kDataRun = 8;
// A walk keeps this many lines at most (some 3 KiB of code: a few screens
// either side of the anchor).
constexpr std::size_t kWalkMaxLines = 1024;

int plausibleRun(const DisasmView& view, uint16_t addr, int cap)
{
    int n = 0;
    while (n < cap && plausible(view.mem[addr], view.set)) {
        ++n;
        addr = static_cast<uint16_t>(addr + disasmOpcodeLength(view.mem, addr, view.set));
    }
    return n;
}

// Every start up to kRunWindow bytes before `target`, decoded forward:
// lands[d] = the distance of the last line before `target` on the chain
// starting d bytes back (0: it does not land on `target`); clean[d] = every
// line of that chain is a plausible whole instruction that covers no label.
// A line is cut at a Known start (disasmLineLength), and a start inside a
// Known instruction (its operand) begins no chain.
struct Chains {
    std::array<uint8_t, kRunWindow + 1> lands{};
    std::array<bool, kRunWindow + 1> clean{};
};

Chains chainsTo(const DisasmView& view, uint16_t target)
{
    constexpr int W = kRunWindow;
    // ev[d]: what is known about target - d (d = 0: target itself; up to two
    // bytes past the window, for the instruction a start may sit inside).
    std::array<StartEvidence, W + 3> ev{};
    if (view.evidence)
        for (int d = 0; d < W + 3; ++d) ev[d] = view.at(static_cast<uint16_t>(target - d));
    Chains c;
    for (int d = 1; d <= W; ++d) {
        const uint16_t p = static_cast<uint16_t>(target - d);
        bool inside = false;
        for (int j = 1; j <= 2; ++j)
            if (ev[d + j] == StartEvidence::Known &&
                disasmOpcodeLength(view.mem, static_cast<uint16_t>(p - j), view.set) > j) inside = true;
        if (inside) continue;
        int len = disasmOpcodeLength(view.mem, p, view.set);
        bool cut = false, coversLabel = false;
        if (ev[d] != StartEvidence::Known)
            for (int i = 1; i < len && d - i >= 0; ++i)
                if (ev[d - i] == StartEvidence::Known) { len = i; cut = true; break; }
        for (int i = 1; i < len && d - i >= 1; ++i)
            if (ev[d - i] == StartEvidence::Label) coversLabel = true;
        const bool ok = !cut && !coversLabel && plausible(view.mem[p], view.set);
        if (len == d) {
            c.lands[d] = static_cast<uint8_t>(d);
            c.clean[d] = ok;
        } else if (len < d && c.lands[d - len]) {
            c.lands[d] = c.lands[d - len];
            c.clean[d] = ok && c.clean[d - len];
        }
    }
    return c;
}

// The farthest start (in bytes back, 0: none) whose clean chain lands on
// `target`.
int longestRun(const Chains& c)
{
    for (int d = kRunWindow; d >= 1; --d)
        if (c.lands[d] && c.clean[d]) return d;
    return 0;
}

} // namespace

int disasmOpcodeLength(const uint8_t* mem, uint16_t addr, Cpu6502Set set)
{
    switch (describeOpcode6502(mem[addr], set).mode) {
        case AM_IMP: case AM_ACC:
            return 1;
        case AM_ABS: case AM_ABX: case AM_ABY: case AM_IND: case AM_IAX: case AM_ZPR:
            return 3;
        default:
            return 2;
    }
}

int disasmLineLength(const DisasmView& view, uint16_t addr, bool* data)
{
    const int len = disasmOpcodeLength(view.mem, addr, view.set);
    if (data) *data = false;
    if (len > 1 && view.evidence && view.at(addr) != StartEvidence::Known)
        for (int i = 1; i < len; ++i)
            if (view.at(static_cast<uint16_t>(addr + i)) == StartEvidence::Known) {
                if (data) *data = true;
                return i;
            }
    return len;
}

int disasmWalkLength(const DisasmView& view, uint16_t addr, bool* data)
{
    bool cut = false;
    const int len = disasmLineLength(view, addr, &cut);
    if (data) *data = cut;
    if (cut || len == 1 || view.at(addr) != StartEvidence::None) return len;
    if (plausibleRun(view, addr, kResyncCheck) >= kResyncCheck) return len;
    // Data, most likely: the next instruction starts at a label inside the
    // line, or where a long run of plausible instructions does.
    for (int i = 1; i < len; ++i)
        if (view.at(static_cast<uint16_t>(addr + i)) == StartEvidence::Label ||
            plausibleRun(view, static_cast<uint16_t>(addr + i), kResyncRun) >= kResyncRun) {
            if (data) *data = true;
            return i;
        }
    return len;
}

uint16_t disasmNext(const DisasmView& view, uint16_t addr)
{
    return static_cast<uint16_t>(addr + disasmLineLength(view, addr));
}

uint16_t disasmNext(const uint8_t* mem, uint16_t addr, Cpu6502Set set)
{
    return disasmNext(DisasmView{mem, set, nullptr}, addr);
}

uint16_t disasmPrevious(const DisasmView& view, uint16_t addr)
{
    const Chains c = chainsTo(view, addr);
    const auto back = [&](int k) { return static_cast<uint16_t>(addr - k); };
    // 1: the longest consistent run.
    const int run = longestRun(c);
    if (run > 3) return back(c.lands[run]);
    // 2: it is one instruction at most. If `addr` does not start code itself
    // (scrolling up out of a table into the code before it), a longer run
    // that ENDS one to three bytes short of `addr` is the better reading:
    // those bytes are data.
    if (plausibleRun(view, addr, kResyncCheck) < kResyncCheck) {
        int shortBy = 0, longest = run;
        for (int k = 1; k <= 3; ++k) {
            // Not over a Known start: it may begin those bytes only when its
            // instruction ends at `addr`, and none lies inside them.
            const bool known = view.at(back(k)) == StartEvidence::Known;
            if (known && disasmOpcodeLength(view.mem, back(k), view.set) != k) break;
            const int reach = longestRun(chainsTo(view, back(k)));
            if (reach >= kDataRun && reach + k > longest) { longest = reach + k; shortBy = k; }
            if (known) break;
        }
        if (shortBy) return back(shortBy);
    }
    if (run) return back(c.lands[run]);
    // 3: the vote of every chain that lands; else the byte before, as data.
    std::array<int, 4> votes{};
    for (int d = 1; d <= kVoteWindow; ++d)
        if (c.lands[d] && c.lands[d] <= 3) ++votes[c.lands[d]];
    int best = 0;
    for (int k = 1; k <= 3; ++k)
        if (votes[static_cast<std::size_t>(k)] > votes[static_cast<std::size_t>(best)]) best = k;
    return back(best == 0 ? 1 : best);
}

uint16_t disasmPrevious(const uint8_t* mem, uint16_t addr, Cpu6502Set set)
{
    return disasmPrevious(DisasmView{mem, set, nullptr}, addr);
}

uint16_t disasmStep(const DisasmView& view, uint16_t addr, int count)
{
    for (; count > 0; --count) addr = disasmNext(view, addr);
    for (; count < 0; ++count) addr = disasmPrevious(view, addr);
    return addr;
}

uint16_t disasmStep(const uint8_t* mem, uint16_t addr, int count, Cpu6502Set set)
{
    return disasmStep(DisasmView{mem, set, nullptr}, addr, count);
}

// ── DisasmWalk ───────────────────────────────────────────────────────────

int DisasmWalk::find(uint16_t addr) const
{
    for (std::size_t i = 0; i < starts_.size(); ++i)
        if (starts_[i] == addr) return static_cast<int>(i);
    return -1;
}

void DisasmWalk::rebuild(uint16_t addr)
{
    starts_.assign(1, addr);
    data_.assign(1, false);
    anchor_ = 0;
}

void DisasmWalk::anchorAt(const DisasmView& view, uint16_t addr, bool readAgain)
{
    const int found = find(addr);
    if (found < 0) { rebuild(addr); return; }
    const auto i = static_cast<std::size_t>(found);
    // Where the anchor already is: a scroll left it there (its cut lines
    // stay, or the way back would differ), or nothing changed.
    if (i == anchor_ && !readAgain) return;
    anchor_ = i;
    if (data_[i]) rewalkFrom(view, i, /*whole=*/false);
}

void DisasmWalk::disassembleAt(const DisasmView& view, uint16_t addr)
{
    int i = find(addr);
    if (i < 0) { rebuild(addr); i = 0; }
    rewalkFrom(view, static_cast<std::size_t>(i), /*whole=*/true);
}

// Line i decoded again (`whole`: over a Known start too), then the lines
// after it, until one ends where a kept line begins: the rest is untouched.
void DisasmWalk::rewalkFrom(const DisasmView& view, std::size_t i, bool whole)
{
    const uint16_t base = starts_[i];
    const auto offset = [&](std::size_t n) { return static_cast<uint16_t>(starts_[n] - base); };
    const uint16_t anchorOffset = anchor_ > i ? offset(anchor_) : uint16_t{0};
    bool cut = false;
    int at = whole ? disasmOpcodeLength(view.mem, base, view.set)
                   : disasmLineLength(view, base, &cut);
    data_[i] = cut;
    std::vector<uint16_t> starts;      // the new lines after line i
    std::vector<bool> data;
    std::size_t j = i + 1;
    for (;;) {
        while (j < starts_.size() && offset(j) < at) ++j;
        if (j == starts_.size() || offset(j) == at) break;
        const auto addr = static_cast<uint16_t>(base + at);
        bool lineCut = false;
        at += disasmWalkLength(view, addr, &lineCut);
        starts.push_back(addr);
        data.push_back(lineCut);
    }
    if (j == starts_.size()) {         // past the kept lines: the end of the last
        starts.push_back(static_cast<uint16_t>(base + at));
        data.push_back(false);
    }
    const auto from = static_cast<std::ptrdiff_t>(i) + 1, to = static_cast<std::ptrdiff_t>(j);
    starts_.erase(starts_.begin() + from, starts_.begin() + to);
    data_.erase(data_.begin() + from, data_.begin() + to);
    starts_.insert(starts_.begin() + from, starts.begin(), starts.end());
    data_.insert(data_.begin() + from, data.begin(), data.end());
    if (anchor_ > i) {
        anchor_ = i;
        while (anchor_ + 1 < starts_.size() && offset(anchor_ + 1) <= anchorOffset) ++anchor_;
    }
}

// At least `before` lines before the anchor and `after` lines after it, plus
// the start of the line after the last (its end).
void DisasmWalk::extend(const DisasmView& view, int before, int after)
{
    if (starts_.empty()) return;
    while (anchor_ < static_cast<std::size_t>(std::max(0, before))) {
        const uint16_t first = starts_.front();
        const uint16_t q = disasmPrevious(view, first);
        const int diff = static_cast<uint16_t>(first - q);
        starts_.push_front(q);
        data_.push_front(disasmOpcodeLength(view.mem, q, view.set) != diff);
        ++anchor_;
    }
    while (starts_.size() - anchor_ < static_cast<std::size_t>(std::max(0, after)) + 1) {
        bool cut = false;
        const uint16_t last = starts_.back();
        // The anchor is where the owner put it: drawn whole. The lines after
        // it resynchronise on code after data (disasmWalkLength).
        const int len = starts_.size() - 1 == anchor_ ? disasmLineLength(view, last, &cut)
                                                      : disasmWalkLength(view, last, &cut);
        data_.back() = cut;
        starts_.push_back(static_cast<uint16_t>(last + len));
        data_.push_back(false);
    }
}

// Line i still ends where line i + 1 begins. A line walked as data (a cut,
// or the byte before when nothing landed) keeps its bytes, whatever they
// decode to now; an instruction must still be that long.
bool DisasmWalk::holds(const DisasmView& view, std::size_t i) const
{
    if (data_[i]) return true;
    const int diff = static_cast<uint16_t>(starts_[i + 1] - starts_[i]);
    return disasmOpcodeLength(view.mem, starts_[i], view.set) == diff;
}

// Input runs before layout. Validate the lines to be crossed against
// this frame's bytes before choosing the new anchor.
void DisasmWalk::refresh(const DisasmView& view, int above, int below)
{
    extend(view, above, below);
    // Bytes changed under a line since it was walked (a program rewriting
    // itself, a bank switched in): walk again from that line outward, the
    // anchor and the other side kept.
    for (std::size_t i = anchor_; i < anchor_ + static_cast<std::size_t>(below); ++i)
        if (!holds(view, i)) {
            starts_.resize(i + 1);
            data_.resize(i + 1);
            extend(view, above, below);
        }
    for (std::size_t n = 0; n < static_cast<std::size_t>(above); ++n) {
        const std::size_t i = anchor_ - 1 - n;
        if (!holds(view, i)) {
            starts_.erase(starts_.begin(), starts_.begin() + static_cast<std::ptrdiff_t>(i) + 1);
            data_.erase(data_.begin(), data_.begin() + static_cast<std::ptrdiff_t>(i) + 1);
            anchor_ -= i + 1;
            extend(view, above, below);
            n = static_cast<std::size_t>(-1);      // look again from the anchor up
        }
    }
}

void DisasmWalk::scroll(const DisasmView& view, int count)
{
    // A single input event cannot usefully cross more than a full
    // address space of one-byte instructions. Bound the temporary walk
    // before allocating it or negating the count.
    if (starts_.empty() || count == 0 || count < -65536 || count > 65536) return;
    if (count < 0) {
        refresh(view, -count, 0);
        anchor_ -= static_cast<std::size_t>(-count);
    } else {
        refresh(view, 0, count);
        anchor_ += static_cast<std::size_t>(count);
    }
    trim();
}

uint16_t DisasmWalk::neighbour(const DisasmView& view, uint16_t addr, int dir)
{
    const int i = find(addr);
    if (i >= 0) {
        const auto line = static_cast<std::size_t>(i);
        if (dir > 0 && line + 1 < starts_.size() && holds(view, line)) return starts_[line + 1];
        if (dir < 0 && line && holds(view, line - 1)) return starts_[line - 1];
    }
    return disasmStep(view, addr, dir);
}

void DisasmWalk::layout(const DisasmView& view, int above, int rows, std::vector<DisasmLine>& out)
{
    out.clear();
    if (starts_.empty() || rows <= 0) return;
    above = std::clamp(above, 0, rows - 1);
    refresh(view, above, rows - above);
    const std::size_t first = anchor_ - static_cast<std::size_t>(above);
    for (std::size_t i = first; i < first + static_cast<std::size_t>(rows); ++i) {
        DisasmLine line;
        line.addr = starts_[i];
        line.length = static_cast<uint8_t>(static_cast<uint16_t>(starts_[i + 1] - starts_[i]));
        line.data = disasmOpcodeLength(view.mem, line.addr, view.set) != line.length;
        out.push_back(line);
    }
    trim();
}

void DisasmWalk::trim()
{
    while (starts_.size() > kWalkMaxLines) {
        if (anchor_ > starts_.size() / 2) {
            starts_.pop_front();
            data_.pop_front();
            --anchor_;
        } else {
            starts_.pop_back();
            data_.pop_back();
        }
    }
}

bool disasmFollowTarget(const uint8_t* mem, uint16_t addr, Cpu6502Set set, uint16_t& target)
{
    const int len = disasmOpcodeLength(mem, addr, set);
    const uint8_t op = mem[addr];
    const uint8_t b1 = mem[static_cast<uint16_t>(addr + 1)];
    const uint8_t b2 = mem[static_cast<uint16_t>(addr + 2)];
    // Bxx: $10 $30 … $F0; BRA ($80) exists from the 65C02 on.
    const bool branch = (op & 0x1F) == 0x10 || (op == 0x80 && set != Cpu6502Set::Nmos6502);
    if (len == 3 && (op & 0x0F) == 0x0F && hasBitOps(set))
        target = static_cast<uint16_t>(addr + 3 + static_cast<int8_t>(b2));   // BBR / BBS
    else if (len == 3)
        target = static_cast<uint16_t>(b1 | (b2 << 8));
    else if (len == 2 && branch)
        target = static_cast<uint16_t>(addr + 2 + static_cast<int8_t>(b1));
    else
        return false;
    return true;
}

uint16_t disasmReturnTarget(const uint8_t* mem, uint8_t sp, bool interruptReturn)
{
    // RTI pulls P before PC. RTS pulls PC and then increments it.
    const uint8_t lowSlot = static_cast<uint8_t>(sp + (interruptReturn ? 2 : 1));
    const uint8_t highSlot = static_cast<uint8_t>(lowSlot + 1);
    const uint16_t address = mem[0x0100 + lowSlot] | (mem[0x0100 + highSlot] << 8);
    return interruptReturn ? address : static_cast<uint16_t>(address + 1);
}

bool effectiveOperand(const uint8_t* mem, uint16_t pc, Cpu6502Set isa,
                      uint8_t x, uint8_t y, uint16_t& target)
{
    const auto mode = describeOpcode6502(mem[pc], isa).mode;
    const uint8_t lo = mem[uint16_t(pc + 1)];
    const uint16_t base = uint16_t(lo | (mem[uint16_t(pc + 2)] << 8));
    switch (mode) {
    case AM_ZP:  target = lo; break;
    case AM_ZPX: target = uint8_t(lo + x); break;
    case AM_ZPY: target = uint8_t(lo + y); break;
    case AM_ABS: target = base; break;
    case AM_ABX: target = uint16_t(base + x); break;
    case AM_ABY: target = uint16_t(base + y); break;
    case AM_IZX: case AM_IZY: case AM_IZP: {
        const uint8_t zp = mode == AM_IZX ? uint8_t(lo + x) : lo;
        const int pointer = mem[zp] | (mem[uint8_t(zp + 1)] << 8);
        target = uint16_t(pointer + (mode == AM_IZY ? y : 0));
        break;
    }
    case AM_IND: case AM_IAX: {
        const uint16_t pointer = mode == AM_IAX ? uint16_t(base + x) : base;
        // NMOS indirect JMP wraps the high-byte fetch within the page.
        const uint16_t next = isa == Cpu6502Set::Nmos6502 && (pointer & 255) == 255
            ? uint16_t(pointer - 255) : uint16_t(pointer + 1);
        target = uint16_t(mem[pointer] | (mem[next] << 8));
        break;
    }
    default: return false;
    }
    return true;
}

} // namespace pom2
