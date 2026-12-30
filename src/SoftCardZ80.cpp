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

// SoftCardZ80 implementation. [D] MAME reference:
// src/devices/bus/a2bus/a2softcard.cpp @ mame0289 (f34f0250), 176 lines.

#include "SoftCardZ80.h"

#include "M6502.h"
#include "Memory.h"

#include <cstring>

namespace {
// Snapshot blob layout (little-endian, packed by hand so the format is
// stable across compilers/platforms — no struct memcpy):
//   "SFZ2" magic, then flags byte (bit0 enabled, bit1 firstBoot,
//   bit2 tCarry), then the Z80 register file. Older/foreign magics are
//   ignored on load (the slot may hold a different card than at save).
constexpr char kMagic[4] = { 'S', 'F', 'Z', '2' };  // v2: + Z80 pendingPrefix
} // namespace

SoftCardZ80::SoftCardZ80() : z80_(*this)
{
    z80_.reset();
}

// [D] MAME a2softcard.cpp:86-107 @ mame0289 `write_cnxx` — any $CnXX write flips bus
// ownership. Grant side: release the Z80's WAIT line + raise slot DMA
// (here: enabled_=true and halt the 6502 at its next instruction
// boundary); the FIRST grant after a reset also resets the Z80 so CP/M's
// loader finds it at PC=$0000. Release side: assert WAIT + lower DMA —
// the Z80 keeps its full state and resumes in place on the next grant.
void SoftCardZ80::slotRomWrite(uint8_t /*low8*/, uint8_t /*v*/)
{
    if (!enabled_) {
        if (firstZ80Boot_) {
            firstZ80Boot_ = false;
            z80_.reset();
        }
        enabled_ = true;
        tCarry_ = 1;        // the grant's fixed phase (header)
        // Halt the 6502 after the instruction performing this write —
        // M6502::run re-arms `running` on its next call, so this only
        // ends the in-flight chunk (same trick as WAI/STP).
        if (cpu_)
            cpu_->stop();
    } else {
        enabled_ = false;   // WAIT line: Z80 freezes, state preserved
    }
}

// [B] Rev E schematic (page image): /RES (pin 31), synchronised to phase 1 by U6,
// drives the Z80's /RESET (pin 26) and clears the toggle U5.
// [D] MAME a2softcard.cpp:80-84 @ mame0289 `reset_from_bus`: z80 reset + device_reset
// (disarm, re-latch FirstZ80Boot, assert WAIT).
void SoftCardZ80::onReset()
{
    z80_.reset();
    enabled_ = false;
    firstZ80Boot_ = true;
    tCarry_ = 0;
}

// [B] Microsoft SoftCard "Software and Hardware Details", p. 2-32, the
// translator table with S1-1 off (page image read).
// MAME a2softcard.cpp:109-176 @ mame0289 dma_r/dma_w — six windows, identical math
// for reads and writes. Every window is a whole 4 KB page, so the mapping is
// one base per Z80 page; this table is that if-chain, flattened (ARCH-007):
//   Z80 $0000-$AFFF → 6502 $1000-$BFFF   (+$1000)
//   Z80 $B000-$DFFF → 6502 $D000-$FFFF   (LC $D000/$E000/$F000, or ROM)
//   Z80 $E000-$EFFF → 6502 $C000-$CFFF   (I/O space)
//   Z80 $F000-$FFFF → 6502 $0000-$0FFF   (zero page and up)
uint16_t SoftCardZ80::xlate(uint16_t a)
{
    static constexpr uint16_t kPageBase[16] = {
        0x1000, 0x2000, 0x3000, 0x4000, 0x5000, 0x6000, 0x7000, 0x8000,
        0x9000, 0xA000, 0xB000, 0xD000, 0xE000, 0xF000, 0xC000, 0x0000,
    };
    return uint16_t(kPageBase[a >> 12] | (a & 0x0FFF));
}

uint8_t SoftCardZ80::z80MemRead(uint16_t addr)
{
    // MAME gates on m_bEnabled (dma_r returns $FF when WAITed); we only
    // step the Z80 while enabled, but keep the guard for parity — the
    // toggle can land mid-instruction and the tail accesses of that
    // instruction still hit the bus on real hardware... where the WAIT
    // line stops the clock first. Returning open-bus matches MAME.
    if (!enabled_ || !mem_)
        return 0xFF;
    const int t = busT();
    endHold(t);
    const uint16_t a = xlate(addr);
    const uint8_t v = busRead(a, t);
    if (isIo(a)) hold(a, (t | 1) + 2);   // an opcode fetch drops it (endHold)
    return v;
}

// IN, 4 T: two phase 2s. The byte is the one latched before T3's falling edge
// (U15 follows phase 0): the first when the cycle starts on an even T-state,
// the second on an odd one.
uint8_t SoftCardZ80::z80IoRead(uint16_t port)
{
    if (!enabled_ || !mem_)
        return 0xFF;
    int t = busT();
    endHold(t);
    const uint16_t a = xlate(port);
    if ((t & 1) && isIo(a)) (void)busRead(a, t);
    if (t & 1) t += 2;
    const uint8_t v = busRead(a, t);
    if (isIo(a)) hold(a, (t | 1) + 2);
    return v;
}

// The 6502 space without the access stamp or an I/O side effect.
uint8_t SoftCardZ80::z80Peek(uint16_t addr)
{
    return mem_ ? mem_->peekCpuView(xlate(addr)) : 0xFF;
}

// On an odd T-state /WR is not down yet in the first phase 2: the Apple sees
// a read, then the write one cycle later.
void SoftCardZ80::z80MemWrite(uint16_t addr, uint8_t v)
{
    if (!enabled_ || !mem_)
        return;
    int t = busT();
    endHold(t);
    const uint16_t a = xlate(addr);
    if (t & 1) {
        if (isIo(a)) (void)busRead(a, t);
        t += 2;
    }
    stampAt(t);
    mem_->memWrite(a, v);
    if (isIo(a)) hold(a, (t | 1) + 2);
}

// OUT: /WR is down from T2 to T3, so on an even T-state both phase 2s write.
void SoftCardZ80::z80IoWrite(uint16_t port, uint8_t v)
{
    const int t = busT();
    z80MemWrite(port, v);
    const uint16_t a = xlate(port);
    if ((t & 1) || !enabled_ || !mem_ || !isIo(a))
        return;
    stampAt(t + 2);
    mem_->memWrite(a, v);
    hold(a, t + 5);
}

uint8_t SoftCardZ80::busRead(uint16_t a, int t)
{
    stampAt(t);
    return mem_->memRead(a);
}

// A refresh follows an opcode fetch and gives the bus to the 6502: no repeat.
void SoftCardZ80::endHold(int untilT)
{
    if (heldNext_ < 0) return;
    if (z80_.opcodeFetches() == heldM1_)
        for (int t = heldNext_; t < untilT && enabled_; t += 2)
            (void)busRead(heldAddr_, t);
    heldNext_ = -1;
}

// The Z80 runs on the 6502's bus, two T-states to a 6502 cycle ([B] manual
// p. 2-30: 2.041 MHz). Every device stamps an access with Memory's
// counter + the 6502's in-flight cycles; the counter stands at the start
// of this Z80 instruction, so the in-flight part is where the access falls
// inside it (Z80::busT, plus the odd half-cycle carried in), scaled like
// dmaRun's advance. It used to be 0: every access of an instruction at its
// first cycle — a DEC (IX+d) on a 6522 counter read 9 cycles early.
void SoftCardZ80::stampAt(int t)
{
    if (cpu_) cpu_->setInFlightCycles(static_cast<int>(t * 0.5 * busRatio_));
}

// Run the Z80 for (up to) a 6502-cycle budget slice. 2 Z80 T-states =
// 1 Apple bus cycle (2× the bus clock), converted to CPU cycles at the
// accelerator's ratio; the count feeds Memory::advanceCycles per
// instruction so cycle-stamped consumers (video event log, Disk II LSS,
// speaker queue) see the same emuCycles stream the 6502 would have
// produced. Returns the 6502 cycles actually consumed: it may overshoot by
// the instruction in progress (the opcode after a DD/FD prefix included),
// the contract of M6502::run. Exits early when the Z80 writes the toggle
// window and hands the bus back.
int SoftCardZ80::dmaRun(int cycles6502)
{
    beginSlice();
    int spent = 0;
    // A slice never ends between a DD/FD prefix and its opcode: the prefix is
    // a step() of its own (Z80.h, State::pendingPrefix), and a debugger Step
    // stopped there, with the Z80 half-way through an instruction (bug hunt
    // 2026-12-04) — except after 16 prefixes in a row, which only a prefix
    // sea produces (runInstruction).
    while (spent < cycles6502 && enabled_) spent += runInstruction();
    return spent;
}

// Exactly one instruction (SlotPeripheral::dmaStepOne). Under a FASTChip
// slower than the Apple it can advance no whole CPU cycle; the fraction stays
// in tCarry_ / busCarry_, as between two instructions of a dmaRun.
int SoftCardZ80::dmaStepOne()
{
    beginSlice();
    return enabled_ ? runInstruction() : 0;
}

// Inside the current CPU cycle, for Step Back's replay (SlotPeripheral::
// dmaPhase): the accelerated carry, then the odd T-state. Within one value of
// the counter, an instruction raises busCarry_ by at least 2 bus cycles x the
// ratio (>= 0.19, the slowest clock taken being 1e5 Hz), more than the 1e-3
// the odd T-state weighs; at a ratio of 1 every instruction moves the counter.
double SoftCardZ80::dmaPhase() const
{
    return busCarry_ + (tCarry_ ? 1e-3 : 0.0);
}

void SoftCardZ80::beginSlice()
{
    // The 6502 is parked mid-instruction (the STA that granted the bus), and
    // its in-flight cycle count is what getCycleCountNow() /
    // getCurrentInstructionCycles() add to every bus timestamp. Left at that
    // STA's 4, every Z80 access to a VIA, the Disk II or the floating bus
    // was stamped up to 7 cycles off the Z80's own position. [D] MAME's
    // dma_r/dma_w run on the Z80 timeline (a2softcard.cpp:109-176 @ mame0289).
    if (cpu_) cpu_->clearInFlightCycles();
    // Bus cycles → the CPU-cycle timebase every stamp uses. Identity with no
    // accelerator; under a 4x Zip the Z80 used to run 4x fast, CP/M's timing
    // loops with it. Both ways: below 1 under a FASTChip set slower than the
    // Apple (0.2-0.9 MHz), where the clamp at 1 this had until 2026-12-04
    // slowed the bus-clocked Z80 down with the 6502 ([B] SoftCardZ80.h: the
    // Z80 is phase-locked to the Apple's clocks). cpuHz_ is the MACHINE
    // clock (setMachineCpuClock comes after the paced one), so host pacing
    // never reaches this ratio.
    busRatio_ = (cpuHz_ > 0.0 && stockHz_ > 0.0) ? cpuHz_ / stockHz_ : 1.0;
}

// One Z80 instruction — a DD/FD prefix with its opcode — and the CPU cycles it
// advanced the bus.
int SoftCardZ80::runInstruction()
{
    int spent = 0;
    // At most kMaxPrefixRun prefixes run in one call: a sea of $DD/$FD (a
    // runaway fill, hostile code) never reaches an opcode, and the loop held
    // stateMutex for good (bug hunt 2026-12-09). A prefix left pending across
    // the call is legal state: the Z80 resumes it, and the session saves it.
    constexpr int kMaxPrefixRun = 16;
    int prefixes = 0;
    do {
        int t = z80_.step() + tCarry_;
        endHold(t);
        tCarry_ = t & 1;
        int c = t >> 1;
        if (busRatio_ != 1.0) {
            const double a = c * busRatio_ + busCarry_;
            c = static_cast<int>(a);
            busCarry_ = a - c;
        }
        // The cards' per-step sync reads "now" as cycleCounter + the CPU's
        // in-flight cycles MINUS the cycles it is handed (Mockingboard,
        // Phasor, Echo+, Porte Parole) — the 6502's own step leaves them
        // equal. With the in-flight count at 0 here, that put every card one
        // Z80 instruction in the past while CP/M held the bus (bug hunt
        // 2026-12-03). Present the advance as the 6502 does, then clear: the
        // counter now covers it.
        if (c > 0) {
            if (cpu_) cpu_->setInFlightCycles(c);
            if (mem_)
                mem_->advanceCycles(c);
            spent += c;
        }
        if (cpu_) cpu_->clearInFlightCycles();
    } while (z80_.getState().pendingPrefix && enabled_ && ++prefixes < kMaxPrefixRun);
    return spent;
}

void SoftCardZ80::appendSnapshotState(std::vector<uint8_t>& out) const
{
    const pom2::Z80::State& s = z80_.getState();
    out.insert(out.end(), kMagic, kMagic + 4);
    out.push_back(uint8_t((enabled_ ? 1 : 0) | (firstZ80Boot_ ? 2 : 0)
                          | (tCarry_ ? 4 : 0)));
    const uint8_t regs8[] = {
        s.a, s.f, s.b, s.c, s.d, s.e, s.h, s.l,
        s.a2, s.f2, s.b2, s.c2, s.d2, s.e2, s.h2, s.l2,
        s.i, s.r, s.im,
        uint8_t((s.iff1 ? 1 : 0) | (s.iff2 ? 2 : 0) | (s.halted ? 4 : 0)
                | (s.afterEi ? 8 : 0) | (s.nmiPending ? 16 : 0)
                | (s.irqLine ? 32 : 0) | (s.afterLdAIr ? 64 : 0)
                | (s.qClearShows() ? 128 : 0)),
        s.irqData, s.pendingPrefix,
    };
    out.insert(out.end(), regs8, regs8 + sizeof(regs8));
    for (uint16_t w : { s.ix, s.iy, s.sp, s.pc, s.wz }) {
        out.push_back(uint8_t(w));
        out.push_back(uint8_t(w >> 8));
    }
}

void SoftCardZ80::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    // 4 magic + 1 flags + 22 regs/flag bytes + 5×2 words = 37 bytes.
    constexpr std::size_t kLen = 4 + 1 + 22 + 10;
    if (len < kLen || std::memcmp(data, kMagic, 4) != 0)
        return;   // foreign or older blob — keep current state
    busCarry_ = 0.0;   // accelerated-cycle carry: not in the blob (ApplicardCard's note)
    const uint8_t* p = data + 4;
    const uint8_t flags = *p++;
    enabled_      = (flags & 1) != 0;
    firstZ80Boot_ = (flags & 2) != 0;
    tCarry_       = (flags & 4) ? 1 : 0;

    pom2::Z80::State s;
    s.a = p[0];  s.f = p[1];  s.b = p[2];  s.c = p[3];
    s.d = p[4];  s.e = p[5];  s.h = p[6];  s.l = p[7];
    s.a2 = p[8]; s.f2 = p[9]; s.b2 = p[10]; s.c2 = p[11];
    s.d2 = p[12]; s.e2 = p[13]; s.h2 = p[14]; s.l2 = p[15];
    s.i = p[16]; s.r = p[17]; s.im = p[18];
    const uint8_t misc = p[19];
    s.iff1       = (misc & 1) != 0;
    s.iff2       = (misc & 2) != 0;
    s.halted     = (misc & 4) != 0;
    s.afterEi    = (misc & 8) != 0;
    s.nmiPending = (misc & 16) != 0;
    s.irqLine    = (misc & 32) != 0;
    s.afterLdAIr = (misc & 64) != 0;   // 0 in a blob older than 2026-12-17
    s.lastOp     = (misc & 128) ? s.kWroteNoF : s.kWroteF;
                                       // 0 in a blob older than 2026-12-24
    s.irqData = p[20];
    s.pendingPrefix = p[21];
    p += 22;
    uint16_t* words[] = { &s.ix, &s.iy, &s.sp, &s.pc, &s.wz };
    for (uint16_t* w : words) {
        *w = uint16_t(p[0] | (p[1] << 8));
        p += 2;
    }
    z80_.setState(s);
}

void SoftCardZ80::appendReplayPacing(std::vector<uint8_t>& out) const
{
    pom2::putReplayPacing(out, kMagic, { pom2::pacingBits(busCarry_) });
}

void SoftCardZ80::loadReplayPacing(const uint8_t* data, std::size_t len)
{
    uint64_t carry = 0;
    if (!pom2::getReplayPacing(data, len, kMagic, &carry, 1)) return;
    const double v = pom2::pacingValue(carry);
    if (v >= 0.0 && v < 1.0) busCarry_ = v;    // a fraction, as dmaRun leaves it
}
