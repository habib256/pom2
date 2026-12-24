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

// AlsCpmCard implementation — see the header for where each rule comes from.

#include "AlsCpmCard.h"

#include "M6502.h"
#include "Memory.h"
#include "SoftCardZ80.h"

#include <cmath>
#include <cstring>
#include <limits>

namespace {
// Snapshot blob: "ALS1", flags (bit0 enabled, bit1 firstBoot, bit2 bank,
// bit3 tick pending), the Z80 register file in SoftCardZ80's layout, the
// next tick's cycle (8 bytes), then the card's 64 KB.
constexpr char kMagic[4] = { 'A', 'L', 'S', '1' };
constexpr double kStockHz = 1'022'727.0;
} // namespace

AlsCpmCard::AlsCpmCard() : z80_(*this)
{
    z80_.reset();
}

// Bank 0 = the SoftCard's window with Z80 A15 inverted (header).
uint16_t AlsCpmCard::xlateBank0(uint16_t a)
{
    return SoftCardZ80::xlate(uint16_t(a ^ 0x8000));
}

void AlsCpmCard::slotRomWrite(uint8_t /*low8*/, uint8_t /*v*/)
{
    if (!enabled_) {
        if (firstZ80Boot_) {
            firstZ80Boot_ = false;
            z80_.reset();
        }
        enabled_ = true;
        if (cpu_)
            cpu_->stop();   // end the 6502's chunk after this STA
    } else {
        enabled_ = false;
    }
}

// The bus RESET (header): the Z80 and the bank latch, not the clock — the
// tick request and the deadline stay, and /INT is re-driven at the next run.
void AlsCpmCard::onReset()
{
    z80_.reset();
    z80_.setIrqLine(tickPending_, kRst30);
    enabled_ = false;
    firstZ80Boot_ = true;
    bank_ = 0;
    busPos_ = 0.0;
    busCarry_ = 0.0;
}

uint8_t AlsCpmCard::z80MemRead(uint16_t addr)
{
    if (!enabled_ || !mem_)
        return 0xFF;
    if (appleWindow(addr)) {
        appleAccess();
        return mem_->memRead(xlateBank0(addr));
    }
    return ram_[addr];
}

uint8_t AlsCpmCard::z80Peek(uint16_t addr)
{
    if (!mem_) return 0xFF;
    return appleWindow(addr) ? mem_->peekCpuView(xlateBank0(addr)) : ram_[addr];
}

void AlsCpmCard::z80MemWrite(uint16_t addr, uint8_t v)
{
    if (!enabled_ || !mem_)
        return;
    if (appleWindow(addr)) {
        appleAccess();
        mem_->memWrite(xlateBank0(addr), v);   // $6n00 here is the toggle
        return;
    }
    ram_[addr] = v;
}

void AlsCpmCard::z80IoWrite(uint16_t /*port*/, uint8_t v)
{
    bank_ = v & 1;
}

// [B] U13 puts /APIRQ on D0 during an I/O read; RP3 pulls D1, D2, D4-D7 up.
// [F] D3 has neither: it floats, taken as 1.
uint8_t AlsCpmCard::z80IoRead(uint16_t /*port*/)
{
    return appleIrq() ? 0xFE : 0xFF;
}

// [B] /INTAK (U28: /M1 OR /IORQ) presets U27 — the tick request is gone,
// in every interrupt mode — and U13 drives D3 low: $F7. An acknowledge the
// Apple's /IRQ caused reads the same byte and clears a pending tick too.
uint8_t AlsCpmCard::z80IntAck(uint8_t /*latched*/)
{
    tickPending_ = false;
    driveInt();
    return kRst30;
}

bool AlsCpmCard::appleIrq() const
{
    return cpu_ && (cpu_->getIrqSourceMask() & 0xFEu) != 0;
}

void AlsCpmCard::driveInt()
{
    z80_.setIrqLine(tickPending_ || appleIrq(), kRst30);
}

// An access to the Apple: the Z80 has reached `pos` bus cycles into this
// instruction (counted from the cycle Memory's counter stands at); the DMA
// cycle starts on the next edge and lasts one bus cycle, against the 3
// T-states the access would have taken on the card. The 6502's in-flight
// count is set to that edge, so devices stamp the access where it lands
// (SoftCardZ80::stampAccess, at this card's clock).
double AlsCpmCard::appleAccess()
{
    const double pos = busPos_ + z80_.busT() * busPerT_ + syncExtra_;
    const double edge = std::ceil(pos);
    syncExtra_ += (edge - pos) + 1.0 - 3.0 * busPerT_;
    if (cpu_) cpu_->setInFlightCycles(static_cast<int>(edge * ratio_));
    return edge;
}

void AlsCpmCard::setCpuClock(double hz)
{
    // Standalone hosts can still supply this hook alone. Once machine time
    // is supplied, the preceding paced setter must not rebase the deadline.
    if (!machineClockSet_) setTickCpuClock(hz);
}

void AlsCpmCard::setMachineCpuClock(double hz)
{
    if (!(hz >= 1e5 && hz <= 1e9)) return;   // setTickCpuClock's range
    machineClockSet_ = true;
    setTickCpuClock(hz);
}

void AlsCpmCard::setTickCpuClock(double hz)
{
    // A clock no machine runs at is refused and the last one kept, as on the
    // other Z80 cards (ApplicardCard::setCpuClock): the tick is 16384 bus
    // cycles = 16384 x hz / stock CPU cycles away, and a 1 Hz clock entry (a
    // damaged recording's) made it fall due on every cycle. The
    // comparisons refuse NaN and infinities.
    if (!(hz >= 1e5 && hz <= 1e9) || hz == cpuHz_) return;
    const double oldHz = cpuHz_ > 0.0 ? cpuHz_ : (stockHz_ > 0.0 ? stockHz_ : kStockHz);
    if (mem_ && nextTick_ != 0) {
        const uint64_t now = mem_->getCycleCounter();
        // The pending edge belongs to the card's own counter on phase 1.
        // Preserve its remaining time when CPU cycles change their duration;
        // an edge already due remains due rather than getting postponed.
        if (nextTick_ > now) {
            const long double remaining = std::ceil(
                static_cast<long double>(nextTick_ - now) * hz / oldHz);
            const uint64_t room = std::numeric_limits<uint64_t>::max() - now;
            nextTick_ = remaining >= static_cast<long double>(room)
                ? std::numeric_limits<uint64_t>::max() : now + static_cast<uint64_t>(remaining);
        }
    }
    cpuHz_ = hz;
}

// [B] 16384 Apple bus cycles (header), in CPU cycles: the accelerator's ratio
// both ways, as dmaRun converts. Below 1 the tick is rarer in CPU cycles.
uint64_t AlsCpmCard::tickPeriod() const
{
    const double stock = stockHz_ > 0.0 ? stockHz_ : kStockHz;
    const double hz = cpuHz_ > 0.0 ? cpuHz_ : stock;
    const uint64_t period = static_cast<uint64_t>(static_cast<double>(kTickDivider) * hz / stock);
    return period > 0 ? period : 1;
}

// A deadline armed by clockTicks is at most one period ahead of the counter,
// plus the one cycle setTickCpuClock's rounding up can add on a clock
// change. Anything further is a deadline from a timeline the machine left.
void AlsCpmCard::onTimeJump()
{
    if (!mem_) { nextTick_ = 0; return; }
    const uint64_t now = mem_->getCycleCounter();
    const uint64_t period = tickPeriod();
    if (nextTick_ > now && nextTick_ - now > period + 1) nextTick_ = 0;
}

// The tick from the emulated clock. While the 6502 has the bus the Z80 does
// not run here, so ticks then collapse into the one request the flip-flop
// holds. The counter is free-running ([B] its reset is grounded): the next
// deadline stays on its grid, a whole number of periods on, never "now +
// a period" (which slipped the phase by the time it was late).
void AlsCpmCard::clockTicks()
{
    if (!mem_) return;
    const uint64_t period = tickPeriod();
    const uint64_t now = mem_->getCycleCounter();
    if (nextTick_ == 0) nextTick_ = now + period;
    if (now >= nextTick_) {
        nextTick_ += ((now - nextTick_) / period + 1) * period;
        tickPending_ = true;
    }
}

int AlsCpmCard::dmaRun(int cycles6502)
{
    beginSlice();
    int spent = 0;
    // Never stop between a DD/FD prefix and its opcode (SoftCardZ80::dmaRun).
    while (spent < cycles6502 && enabled_) spent += runInstruction();
    return spent;
}

// Exactly one instruction (SlotPeripheral::dmaStepOne). At 6 MHz on the
// card's own RAM a NOP is 0.68 of a bus cycle: such a Step advances no whole
// CPU cycle, the fraction staying in busPos_ / busCarry_ as between two
// instructions of a dmaRun. Until 2026-12-04 a Step was dmaRun(1), which ran
// on until a whole cycle had passed — two instructions, or more.
int AlsCpmCard::dmaStepOne()
{
    beginSlice();
    return enabled_ ? runInstruction() : 0;
}

// Inside the current CPU cycle, for Step Back's replay (SlotPeripheral::
// dmaPhase): the accelerated carry, then the place in the bus cycle. Within
// one value of the counter an instruction either stays in its bus cycle
// (busPos_ grows, busCarry_ unchanged) or crosses one without reaching a CPU
// cycle (busCarry_ grows by at least the ratio, >= 0.097, far more than
// busPos_ can lose at a weight of 1e-3).
double AlsCpmCard::dmaPhase() const
{
    return busCarry_ + busPos_ * 1e-3;
}

void AlsCpmCard::beginSlice()
{
    if (cpu_) cpu_->clearInFlightCycles();
    const double stock = stockHz_ > 0.0 ? stockHz_ : kStockHz;
    // Bus cycles → CPU cycles, both ways (SoftCardZ80::dmaRun): until
    // 2026-12-04 clamped at 1, so a FASTChip set below 1 MHz slowed the Z80.
    ratio_ = (cpuHz_ > 0.0 && stockHz_ > 0.0) ? cpuHz_ / stockHz_ : 1.0;
    busPerT_ = stock / kZ80Hz;
}

// One Z80 instruction — a DD/FD prefix with its opcode — and the CPU cycles it
// advanced the bus.
int AlsCpmCard::runInstruction()
{
    int spent = 0;
    // At most kMaxPrefixRun prefixes run in one call: a sea of $DD/$FD (a
    // runaway fill, hostile code) never reaches an opcode, and the loop held
    // stateMutex for good (bug hunt 2026-12-09). A prefix left pending across
    // the call is legal state: the Z80 resumes it, and the session saves it.
    constexpr int kMaxPrefixRun = 16;
    int prefixes = 0;
    do {
        clockTicks();
        // /INT follows the tick and the Apple's /IRQ, sampled before each
        // instruction; the acknowledge cycle clears the tick (z80IntAck).
        driveInt();
        syncExtra_ = 0.0;
        const bool stretched = bank_ == 1;   // the bank the opcode is fetched from
        double t = z80_.step();
        if (stretched) t += z80_.opcodeFetches() * kM1StretchT;
        const double bus = busPos_ + t * busPerT_ + syncExtra_;
        int whole = static_cast<int>(bus);
        busPos_ = bus - whole;
        if (ratio_ != 1.0) {
            const double a = whole * ratio_ + busCarry_;
            whole = static_cast<int>(a);
            busCarry_ = a - whole;
        }
        // As SoftCardZ80::runInstruction: the advance is presented the way
        // the 6502's own step presents it (in-flight == the cycles handed
        // out), or the cards' per-step sync lands one Z80 instruction in the
        // past.
        if (whole > 0) {
            if (cpu_) cpu_->setInFlightCycles(whole);
            if (mem_) mem_->advanceCycles(whole);
            spent += whole;
        }
        if (cpu_) cpu_->clearInFlightCycles();
    } while (z80_.getState().pendingPrefix && enabled_ && ++prefixes < kMaxPrefixRun);
    return spent;
}

void AlsCpmCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    const pom2::Z80::State& s = z80_.getState();
    out.insert(out.end(), kMagic, kMagic + 4);
    out.push_back(uint8_t((enabled_ ? 1 : 0) | (firstZ80Boot_ ? 2 : 0)
                          | (bank_ ? 4 : 0) | (tickPending_ ? 8 : 0)));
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
    for (int i = 0; i < 8; ++i) out.push_back(uint8_t(nextTick_ >> (8 * i)));
    out.insert(out.end(), ram_.begin(), ram_.end());
}

void AlsCpmCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    constexpr std::size_t kLen = 4 + 1 + 22 + 10 + 8 + 0x10000;
    if (len < kLen || std::memcmp(data, kMagic, 4) != 0)
        return;
    busPos_ = busCarry_ = 0.0;   // the Z80's bus phase: not in the blob (ApplicardCard's note)
    const uint8_t* p = data + 4;
    const uint8_t flags = *p++;
    enabled_      = (flags & 1) != 0;
    firstZ80Boot_ = (flags & 2) != 0;
    bank_         = (flags & 4) ? 1 : 0;
    tickPending_  = (flags & 8) != 0;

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
    nextTick_ = 0;
    for (int i = 0; i < 8; ++i) nextTick_ |= uint64_t(p[i]) << (8 * i);
    p += 8;
    std::memcpy(ram_.data(), p, ram_.size());
}

void AlsCpmCard::appendReplayPacing(std::vector<uint8_t>& out) const
{
    pom2::putReplayPacing(out, kMagic, { pom2::pacingBits(busPos_), pom2::pacingBits(busCarry_) });
}

void AlsCpmCard::loadReplayPacing(const uint8_t* data, std::size_t len)
{
    uint64_t words[2] = {};
    if (!pom2::getReplayPacing(data, len, kMagic, words, 2)) return;
    const double pos = pom2::pacingValue(words[0]), carry = pom2::pacingValue(words[1]);
    // Both are fractions of a cycle, as dmaRun leaves them.
    if (!(pos >= 0.0 && pos < 1.0 && carry >= 0.0 && carry < 1.0)) return;
    busPos_ = pos;
    busCarry_ = carry;
}
