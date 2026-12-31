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

// Credit: the memory heatmap is fenarinarsa's (Cyril Lambin) — the tool he
// wrote into French Touch's AppleWin, https://github.com/Fr3nchT0uch/AppleWin
// (branch `extended_debugger`, read at commit 52ddd021; GPL, as AppleWin).
// POM2's is a REWRITE made from reading that source, not a copy of it: what
// is kept as he draws it, and where POM2 differs, is tabled in DEV.md
// § Memory heatmap and in MemoryHeatmap.h.

#include "MemoryHeatmap.h"

#include "M6502.h"
#include "Memory.h"
#include "Opcode6502.h"

#include <algorithm>
#include <limits>
#include <atomic>
#include <cstdio>

namespace pom2 {

namespace {

int instructionLength(AddrMode m)
{
    switch (m) {
    case AM_IMP: case AM_ACC:
        return 1;
    case AM_ABS: case AM_ABX: case AM_ABY: case AM_IND: case AM_IAX: case AM_ZPR:
        return 3;
    default:
        return 2;
    }
}

/// A language-card access at `addr` ($D000-$FFFF) in `segment` (0 = the
/// $E000-$FFFF RAM, 1 / 2 = the $D000 bank), as a physical offset in the
/// lcPhysical layout: bank 1 of $D000 lives at $C000-$CFFF.
int lcPhysical(uint16_t addr, uint8_t segment)
{
    if (addr < 0xD000) return -1;
    if (addr >= 0xE000) return addr;
    return segment == 1 ? addr - 0x1000 : addr;
}

constexpr std::size_t kSize = 0x10000;

}  // namespace

// ── HeatData ───────────────────────────────────────────────────────────────

HeatData::PlaneData::PlaneData()
{
    for (auto& v : stamp) v.assign(kSize, 0);
    for (auto& v : count) v.assign(kSize, 0);
    for (auto* v : {&readPc, &writePc, &readPcBank, &writePcBank, &readBank, &writeBank})
        v->assign(kSize, 0);
}

HeatData::HeatData(const HeatData& o) : irq_(o.irq_), monitor_(o.monitor_)
{
    for (std::size_t i = 0; i < planes_.size(); ++i)
        if (o.planes_[i]) planes_[i] = std::make_unique<PlaneData>(*o.planes_[i]);
}

HeatData& HeatData::operator=(const HeatData& o)
{
    if (this == &o) return *this;
    for (std::size_t i = 0; i < planes_.size(); ++i)
        planes_[i] = o.planes_[i] ? std::make_unique<PlaneData>(*o.planes_[i]) : nullptr;
    irq_ = o.irq_;
    monitor_ = o.monitor_;
    return *this;
}

HeatData::Cell HeatData::locate(uint16_t addr, DebugBank bank)
{
    using B = DebugBank;
    switch (bank.kind) {
    case B::Main:
    case B::Flat:            // a flat bus (test harness): by address
        return addr < 0xC000 ? Cell{kMain, addr} : Cell{kRom, addr};
    case B::Language: {
        const int p = lcPhysical(addr, bank.segment);
        return p < 0 ? Cell{} : Cell{kMain, static_cast<uint16_t>(p)};
    }
    case B::Aux:
        if (addr >= 0xC000 || bank.index >= kMaxAuxBanks) return {};
        return {auxPlane(bank.index), addr};
    case B::AuxLanguage: {
        const int p = lcPhysical(addr, bank.segment);
        if (p < 0 || bank.index >= kMaxAuxBanks) return {};
        return {auxPlane(bank.index), static_cast<uint16_t>(p)};
    }
    case B::Rom:
    case B::Slot:
    case B::Io:
        return addr >= 0xC000 ? Cell{kRom, addr} : Cell{};
    case B::Ignored:
        // A write the machine drops (the language card write-protected, a
        // card holding INH): still an access the program made, and the stray
        // write this map exists to show. Filed where the CPU aimed it, as
        // the dropped writes to $C100-$CFFF already are.
        return addr >= 0xC000 ? Cell{kRom, addr} : Cell{};
    case B::AuxA15: {
        // A Premium SoftCard //e's flipped aux access: the cell it reaches
        // (DebugAddress.h), an aux RAM or aux language card one — never
        // AuxA15 again, so this does not recurse further.
        const DebugAddress cell = physicalCell({addr, bank});
        return cell.bank.kind == B::AuxA15 ? Cell{} : locate(cell.addr, cell.bank);
    }
    case B::Mixed: case B::Any:
        return {};
    }
    return {};
}

DebugAddress HeatData::cpuAddress(int plane, uint16_t phys)
{
    using B = DebugBank;
    if (plane == kRom) return {phys, {}};
    const bool aux = isAux(plane);
    const auto index = static_cast<uint8_t>(aux ? plane - kAux0 : 0);
    if (phys < 0xC000) return {phys, aux ? B{B::Aux, index} : B{B::Main}};
    uint8_t segment = 0;
    uint16_t addr = phys;
    if (phys < 0xD000) { segment = 1; addr = static_cast<uint16_t>(phys + 0x1000); }
    else if (phys < 0xE000) segment = 2;
    return {addr, aux ? B{B::AuxLanguage, index, segment} : B{B::Language, 0, segment}};
}

void HeatData::clear()
{
    for (std::size_t i = 0; i < planes_.size(); ++i) {
        auto& p = planes_[i];
        if (!p) continue;
        // A RamWorks bank's plane goes: it comes back on its next access.
        if (static_cast<int>(i) > kAux0) { p.reset(); continue; }
        for (auto& v : p->stamp) std::fill(v.begin(), v.end(), 0u);
        for (auto& v : p->count) std::fill(v.begin(), v.end(), 0u);
        for (auto* v : {&p->readPc, &p->writePc, &p->readPcBank, &p->writePcBank,
                        &p->readBank, &p->writeBank})
            std::fill(v->begin(), v->end(), uint16_t{0});
    }
    irq_.reset();
    monitor_.reset();
}

void HeatData::copyPlanesInto(HeatData& out, const std::vector<int>& planes) const
{
    for (int plane : planes) {
        if (plane < 0 || plane >= kPlanes) continue;
        const auto i = static_cast<std::size_t>(plane);
        if (!planes_[i]) { out.planes_[i].reset(); continue; }   // nothing recorded there
        // Vector copy-assignment of an equal size reuses out's storage.
        if (out.planes_[i]) *out.planes_[i] = *planes_[i];
        else out.planes_[i] = std::make_unique<PlaneData>(*planes_[i]);
    }
    out.irq_ = irq_;
    out.monitor_ = monitor_;
}

HeatData::PlaneData& HeatData::planeForWrite(int plane)
{
    auto& p = planes_[static_cast<std::size_t>(plane)];
    if (!p) p = std::make_unique<PlaneData>();
    return *p;
}

HeatData::ByteInfo HeatData::byteInfo(int plane, uint16_t phys) const
{
    ByteInfo b;
    const PlaneData* d = this->plane(plane);
    if (!d) return b;
    for (int k = 0; k < kKinds; ++k) {
        b.stamp[static_cast<std::size_t>(k)] = d->stamp[static_cast<std::size_t>(k)][phys];
        b.count[static_cast<std::size_t>(k)] = d->count[static_cast<std::size_t>(k)][phys];
    }
    b.readPc = d->readPc[phys];
    b.writePc = d->writePc[phys];
    b.readPcBank = unpackBank(d->readPcBank[phys]);
    b.writePcBank = unpackBank(d->writePcBank[phys]);
    b.readBank = unpackBank(d->readBank[phys]);
    b.writeBank = unpackBank(d->writeBank[phys]);
    return b;
}

void HeatData::copyPlane(int plane, bool counts, uint32_t lo, uint32_t hi,
                         PlaneCopy& out) const
{
    out.counts = counts;
    hi = std::min<uint32_t>(hi, 0xFFFF);
    const PlaneData* d = this->plane(plane);
    for (int k = 0; k < kKinds; ++k) {
        auto& dst = out.v[static_cast<std::size_t>(k)];
        dst.resize(kSize);
        if (lo > hi) continue;
        if (!d) {
            std::fill(dst.begin() + lo, dst.begin() + hi + 1, 0u);
            continue;
        }
        const auto& src = counts ? d->count[static_cast<std::size_t>(k)]
                                 : d->stamp[static_cast<std::size_t>(k)];
        std::copy(src.begin() + lo, src.begin() + hi + 1, dst.begin() + lo);
    }
}

// ── MemoryHeatmap ──────────────────────────────────────────────────────────

MemoryHeatmap::MemoryHeatmap(const Memory& mem, const M6502& cpu)
    : mem_(mem), cpu_(cpu)
{
    // The three planes every machine draws, allocated now (the window builds
    // this with the lock released); RamWorks banks on their first access.
    planeForWrite(kMain);
    planeForWrite(kRom);
    planeForWrite(kAux0);
}

std::string HeatData::codeDataCsv(int planeIndex) const
{
    std::string result="address,reads,writes,exec,dma,flags\n";
    const auto* d=plane(planeIndex);
    if (!d) return result;
    for (unsigned i=0;i<65536;++i) {
        char flags[5]{};
        int n=0;
        for (int k=0;k<kKinds;++k)
            if (d->count[k][i]) flags[n++]="RWXD"[k];
        if (!n) continue;
        char line[96];
        std::snprintf(line,sizeof line,"$%04X,%u,%u,%u,%u,%s\n",i,
            unsigned(d->count[Read][i]),unsigned(d->count[Write][i]),
            unsigned(d->count[Exec][i]),unsigned(d->count[Dma][i]),flags);
        result+=line;
    }
    return result;
}

// Each checkpoint owns the values from BEFORE the frame. Exchanging them
// with live cells makes the same delta work in either direction.
void MemoryHeatmap::exchange(std::vector<Change>& changes)
{
    for (auto& ch: changes) {
        auto& d=planeForWrite(ch.cell.plane);
        const auto i=ch.cell.phys;
        auto& b=ch.saved;
        for (int k=0;k<kKinds;++k) {
            std::swap(d.count[k][i],b.count[k]);
            std::swap(d.stamp[k][i],b.stamp[k]);
        }
        std::swap(d.readPc[i],b.readPc);
        std::swap(d.writePc[i],b.writePc);
        auto swapBank=[](uint16_t& packed,DebugBank& bank) {
            const auto temp=packBank(bank);
            bank=unpackBank(packed);
            packed=temp;
        };
        swapBank(d.readPcBank[i],b.readPcBank);
        swapBank(d.writePcBank[i],b.writePcBank);
        swapBank(d.readBank[i],b.readBank);
        swapBank(d.writeBank[i],b.writeBank);
    }
}

void MemoryHeatmap::forgetHistory()
{
    parked_.reset();
    history_.clear();
    pending_.clear();
    for (auto& plane:dirty_) plane.clear();
    bytes_=cursor_=seeking_=0;
}

uint64_t MemoryHeatmap::heatCheckpoint()
{
    if (HeatReplayMute::active()) return 0;
    if (parked_) forgetHistory();
    static std::atomic<uint64_t> nextId{1};
    while (!history_.empty() && cursor_+1<history_.size()) {
        bytes_-=history_.back().bytes();
        history_.pop_back();
    }
    for (auto& change:pending_) dirty_[change.cell.plane][change.cell.phys]=0;
    history_.push_back({nextId.fetch_add(1),std::move(pending_),irq_,monitor_});
    pending_.clear();
    bytes_+=history_.back().bytes();
    while (history_.size()>1 && bytes_>32*1024*1024) {
        bytes_-=history_.front().bytes();
        history_.pop_front();
    }
    cursor_=history_.size()-1;
    return history_.back().id;
}

void MemoryHeatmap::beginHeatSeek(uint64_t id)
{
    if (!HeatReplayMute::active()) seeking_=id ? id : UINT64_MAX;
}

void MemoryHeatmap::endHeatSeek(bool ok)
{
    if (!seeking_) return;
    auto target=std::lower_bound(history_.begin(),history_.end(),seeking_,
        [](const Checkpoint& cp,uint64_t id){ return cp.id<id; });
    if (!ok) { clear(); return; }
    const bool found=target!=history_.end() && target->id==seeking_;
    seeking_=0;
    if (!found) {
        // A scrub before recording began must not lose frames still ahead.
        if (!parked_ && !history_.empty())
            parked_=std::make_unique<HeatData>(std::move(static_cast<HeatData&>(*this)));
        HeatData::clear();
        lastCpu_=0;
        execPending_=busMaster_=false;
        codeLen_=0;
        return;
    }
    if (parked_) {
        HeatData::operator=(std::move(*parked_));
        parked_.reset();
    }
    exchange(pending_);
    for (auto& change:pending_) dirty_[change.cell.plane][change.cell.phys]=0;
    pending_.clear();
    const auto index=size_t(target-history_.begin());
    while (cursor_>index) exchange(history_[cursor_--].changes);
    while (cursor_<index) exchange(history_[++cursor_].changes);
    irq_=target->irq;
    monitor_=target->monitor;
    lastCpu_=mem_.getCycleCounter();
    execPending_=busMaster_=false;
    codeLen_=0;
}

void MemoryHeatmap::clear()
{
    forgetHistory();
    HeatData::clear();
    lastCpu_ = 0;
    execPending_ = false;
}

uint32_t MemoryHeatmap::now() const
{
    // The beam's clock, not the 6502's: an accelerator runs more CPU cycles
    // a frame (the //c+'s Zip, four), and the fade and every "frames ago"
    // count video frames (Style::frameCycles), as Debugger::frameOfRetired
    // does. Monotonic across a speed change (Memory re-anchors it).
    return static_cast<uint32_t>(mem_.videoNow() >> kStampShift) + 1u;
}

void MemoryHeatmap::followClock()
{
    // The 6502's counter, not the beam's clock the stamps use: only a restore
    // moves it back (a landed Step Back is one, muted), and one instruction
    // back is at least 2 of its cycles at any speed. Under an accelerator
    // several CPU cycles share one beam cycle (four on the //c+'s Zip), so a
    // stepped NOP undone could leave the beam where it was and its re-run
    // was counted twice. Not by stamp either: 2-7 cycles back is inside one
    // 256-cycle stamp nearly every time.
    const uint64_t c = mem_.getCycleCounter();
    if (parked_) forgetHistory();   // the machine resumed outside the recorded interval
    if (c < lastCpu_) clear();
    lastCpu_ = c;
}

void MemoryHeatmap::noteHeatMachineRestored()
{
    // A Step Back or Run Back restores frames while it replays, and its
    // abandon path restores the present: none of that starts a new timeline
    // (a landing goes back, and followClock sees it). Any other restore does,
    // forward as well as back.
    if (HeatReplayMute::active() || seeking_) return;
    clear();
}

HeatData::Cell MemoryHeatmap::cellNow(const Memory& mem, uint16_t addr, bool write)
{
    return locate(addr, mem.debugBank(addr, write));
}

void MemoryHeatmap::noteCell(Kind kind, Cell c)
{
    PlaneData& d = planeForWrite(c.plane);
    const auto k = static_cast<std::size_t>(kind);
    if (!history_.empty()) {
        auto& flags=dirty_[c.plane];
        if (flags.empty()) flags.resize(65536);
        if (!flags[c.phys]) {
            if (pending_.size()>=131072) forgetHistory();
            else {
                flags[c.phys]=1;
                pending_.push_back({c,byteInfo(c.plane,c.phys)});
            }
        }
    }
    d.stamp[k][c.phys] = now();
    uint32_t& n = d.count[k][c.phys];
    if (n != std::numeric_limits<uint32_t>::max()) ++n;
}

void MemoryHeatmap::note(Kind kind, uint16_t addr, DebugBank bank)
{
    // The bank was taken before the access, the Premium SoftCard //e's A15
    // flip included (AuxA15): locate() files it at the cell it reached.
    const Cell c = locate(addr, bank);
    if (c.plane < 0) return;
    noteCell(kind, c);
    PlaneData& d = planeForWrite(c.plane);
    if (kind == Read) {
        d.readPc[c.phys] = pc_;
        d.readPcBank[c.phys] = pcBank_;
        d.readBank[c.phys] = packBank(bank);
    } else if (kind == Write) {
        d.writePc[c.phys] = pc_;
        d.writePcBank[c.phys] = pcBank_;
        d.writeBank[c.phys] = packBank(bank);
    }
}

void MemoryHeatmap::noteHeatRead(uint16_t addr, DebugBank bank)
{
    if (HeatReplayMute::active()) return;   // history re-executed: not a run
    followClock();
    if (busMaster_) { note(Dma, addr, bank); return; }
    // The running instruction's own opcode and operand fetches are its
    // execution (noteHeatExec), not data reads.
    if (static_cast<uint16_t>(addr - codeLo_) < codeLen_) return;
    note(Read, addr, bank);
}

void MemoryHeatmap::noteHeatWrite(uint16_t addr, DebugBank bank)
{
    // French Touch's monitoring marks: observed, never acted on (the machine
    // drops the write). Stamped at the write's own bus cycle — the in-flight
    // instruction's elapsed cycles included — so two marks made by the same
    // kind of store differ by exactly the cycles between them.
    // A clock that went back clears everything first, the monitor included.
    // A replayed mark is not one the program made now: muted with the rest.
    if (HeatReplayMute::active()) return;
    followClock();
    note(busMaster_ ? Dma : Write, addr, bank);
    if (CycleMonitor::isMark(addr) && !busMaster_)
        monitor_.mark(addr, mem_.accessCycle(), mem_.videoAccessCycle());
}

void MemoryHeatmap::noteHeatExec(uint16_t pc, DebugBank bank)
{
    if (HeatReplayMute::active()) return;
    // First: an offer left pending from before a landed Step Back belongs
    // to the undone future, and the clear drops it.
    followClock();
    // An offer nobody retired nor interrupted: a hook that reports no
    // retirement (pom2_bench's) — the instruction ran.
    if (execPending_) commitExec();
    pc_ = pc;
    pcBank_ = packBank(bank);
    const uint8_t op = mem_.peekCpuView(pc);
    const int len = instructionLength(describeOpcode6502(op, cpu_.instructionSet()).mode);
    // The fetch filter is set now, before the instruction's own fetches.
    codeLo_ = pc;
    codeLen_ = static_cast<uint8_t>(len);
    execBank_ = bank;
    execLen_ = codeLen_;
    execPending_ = true;   // `bank` holds the A15 flip as it was offered
}

void MemoryHeatmap::commitExec()
{
    execPending_ = false;
    const uint16_t pc = pc_;
    const DebugBank bank = execBank_;
    for (int i = 0; i < execLen_; ++i) {
        const Cell c = locate(static_cast<uint16_t>(pc + i), bank);
        if (c.plane >= 0) noteCell(Exec, c);
    }
}

void MemoryHeatmap::noteHeatRetired(uint8_t spAfter, int cycles, uint64_t frame)
{
    if (HeatReplayMute::active()) return;
    // An instruction with no data access (a stepped NOP) still meets a
    // clock that went back before its cycles are charged.
    followClock();
    if (execPending_) commitExec();     // the offered instruction ran
    irq_.stepped(spAfter, cycles, frame);
}

void MemoryHeatmap::noteHeatInterrupt(uint8_t spAfter, int cycles, uint64_t frame)
{
    if (HeatReplayMute::active()) return;
    followClock();
    // The interrupt was taken in place of the offered instruction: it did
    // not run, and is offered again after the RTI.
    execPending_ = false;
    irq_.entered(spAfter, cycles, frame);
}

void MemoryHeatmap::noteHeatAuxCard(uint8_t auxSlot, uint16_t phys)
{
    // The card advances on the thread that replays history: muted with it.
    if (HeatReplayMute::active() || auxSlot >= kMaxAuxBanks) return;
    followClock();
    noteCell(Dma, Cell{auxPlane(auxSlot), phys});
}

}  // namespace pom2
