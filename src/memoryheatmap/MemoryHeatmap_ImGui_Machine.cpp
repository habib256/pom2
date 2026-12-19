// SPDX-License-Identifier: GPL-3.0-or-later
// Memory Heatmap's POM2-specific recording, snapshots and debugger actions.
// Keep drawing, GPU work and clipboard operations outside the machine lock.
#include "MemoryHeatmap_ImGui.h"
#include "CpuClock.h"
#include "Debugger.h"
#include "EmulationController.h"
#include "M6502.h"
#include "Memory.h"
#include "SlotPeripheral.h"

#include <algorithm>
#include <map>
#include <utility>

namespace pom2 {

void MemoryHeatmap_ImGui::attach(EmulationController& ctrl)
{
    if (!heat_) {
        const Memory* mem = nullptr;
        const M6502* cpu = nullptr;
        {
            auto st = ctrl.lockState();
            mem = &st.memory();
            cpu = &st.cpu();
        }
        // Built (~8 MB zeroed) with the lock released; the objects it points
        // at live as long as the controller.
        heat_ = std::make_unique<MemoryHeatmap>(*mem, *cpu);
        fitPending_ = true;
    } else if (!attached_) {
        // Shown again after a suspend: what the map holds stopped there.
        // Detached, nothing else touches it, so this needs no lock.
        heat_->clear();
    }
    if (!attached_) {
        ctrl.setHeatSink(heat_.get());   // takes the lock itself
        attached_ = true;
    }
}

void MemoryHeatmap_ImGui::suspend(EmulationController& ctrl)
{
    if (!attached_) return;
    // Every access was diverted to the slow path (~3.5x the CPU's cost) for
    // a window that draws nothing.
    ctrl.setHeatSink(nullptr);           // takes the lock itself
    attached_ = false;
}

void MemoryHeatmap_ImGui::capture(EmulationController& ctrl, std::vector<Column>& retired)
{
    const bool frozen = frozen_ != nullptr;
    auto st = ctrl.lockState();
    const Memory& mem = st.memory();
    if (wantClear_) heat_->clear();
    if (wantMonitorReset_) heat_->resetCycleMonitor();
    wantClear_ = wantMonitorReset_ = false;
    machine_.iie = mem.isIIE();
    machine_.iicClass = mem.isIIcClass();
    machine_.auxBanks = std::max<int>(1, static_cast<int>(mem.ramWorksBanks()));
    machine_.cpuAuxSlot = mem.ramWorksBank();
    const VideoTiming& timing = pom2VideoTiming(mem.videoStandard());
    machine_.frameCycles = timing.cyclesPerFrame;
    machine_.clockHz = timing.cpuClockHz;
    opt_.style.frameCycles = machine_.frameCycles;
    for (int b = 0; b < HeatData::kMaxAuxBanks; ++b)
        machine_.auxTouched[static_cast<std::size_t>(b)] = heat_->hasPlane(HeatData::auxPlane(b));
    for (int slot = 1; slot <= 7; ++slot) {
        const SlotPeripheral* card = mem.slotBus().peripheral(slot);
        machine_.slotCard[static_cast<std::size_t>(slot)] = card ? std::string(card->name()) : std::string();
    }
    if (!frozen) {
        machine_.now = heat_->now();
        machine_.irq = heat_->interruptLoad().frames();
        machine_.irqSummary = heat_->interruptLoad().summary();
        machine_.monitor = heat_->cycleMonitor();
        // The zero page and stack the CPU addresses now (ALTZP, and the
        // cells a Premium SoftCard //e's A15 flip takes them to), for the
        // magnified grids — MemoryHeatmap::cellNow, as the rails ask it.
        const HeatData::Cell zp = MemoryHeatmap::cellNow(mem, 0x0000);
        const HeatData::Cell stack = MemoryHeatmap::cellNow(mem, 0x0100);
        machine_.zpPlane = zp.plane < 0 ? HeatData::kMain : zp.plane;
        machine_.zpPhys = zp.plane < 0 ? uint16_t{0x0000} : zp.phys;
        machine_.stackPhys = stack.plane < 0 ? uint16_t{0x0100} : stack.phys;
        machine_.sp = st.cpu().getStackPointer();
    }
    const std::vector<int> planes = wantedPlanes();
    for (std::size_t i = planes.size(); i < columns_.size(); ++i)
        retired.push_back(std::move(columns_[i]));
    columns_.resize(planes.size());
    const HeatData& source = frozen ? static_cast<const HeatData&>(*frozen_)
                                    : static_cast<const HeatData&>(*heat_);
    // One plane's copy: its record, and its bytes up to `valuesEnd` (a
    // page source needs only the zero page and the stack).
    auto copyColumn = [&](Column& c, int plane, uint32_t valuesEnd) {
        const bool moved = c.plane != plane || c.values.empty();
        c.plane = plane;
        // Frozen, the picture stays — unless the column now shows another
        // plane or the mode asks for the other half of the record.
        if (frozen && !moved && c.copy.counts == opt_.style.cumulative) return;
        const uint32_t lo = static_cast<uint32_t>(heatview::firstRow(c.plane)) << 8;
        source.copyPlane(c.plane, opt_.style.cumulative, lo, 0xFFFF, c.copy);
        if (frozen && !moved) return;    // the values and rails stay frozen
        c.values.resize(0x10000);
        if (c.plane == HeatData::kMain) {
            for (uint32_t p = 0; p < valuesEnd; ++p)
                c.values[p] = mem.lcPhysicalPeek(static_cast<uint16_t>(p));
        } else if (c.plane == HeatData::kRom) {
            // No read of the I/O page: a soft switch would answer it.
            std::fill(c.values.begin(), c.values.begin() + 0xC100, uint8_t{0});
            for (uint32_t a = 0xC100; a < std::min<uint32_t>(0xD000, valuesEnd); ++a)
                c.values[a] = mem.peekCpuView(static_cast<uint16_t>(a));
            for (uint32_t a = 0xD000; a < valuesEnd; ++a)
                c.values[a] = mem.romPeek(static_cast<uint16_t>(a));
        } else {
            const auto slot = static_cast<uint8_t>(c.plane - HeatData::kAux0);
            // The aux RAM the 6502's plain accesses and the 80-column
            // screen read: a Premium SoftCard's DRAM under the text page
            // (reached only flipped, through $8400) is not this plane's.
            for (uint32_t p = 0; p < valuesEnd; ++p)
                c.values[p] = mem.auxPhysicalPeek(slot, static_cast<uint16_t>(p), /*cardCells=*/false);
        }
        c.rails = {};
    };
    for (std::size_t i = 0; i < planes.size(); ++i) copyColumn(columns_[i], planes[i], 0x10000);
    // The planes the shown pages need that no column shows (pagePlanes
    // reads columns_ and machine_, both set above).
    const std::vector<int> sources = pagePlanes();
    pageCols_.resize(sources.size());
    const uint32_t pagesEnd = std::max<uint32_t>(machine_.zpPhys, machine_.stackPhys) + 0x100u;
    for (std::size_t i = 0; i < sources.size(); ++i)
        copyColumn(pageCols_[i], sources[i], std::max<uint32_t>(0x200, pagesEnd));
    // The rails (AppleWin FT's bars): where each CPU page reads and
    // writes NOW, filed under the physical row it reaches; and the
    // pages the video shows. [D] FT @ 52ddd021 samples one address per
    // region ($0000, $0200, $0400, $2000, $4000, $C000, $D000, $E000);
    // POM2 asks Memory::debugBank for every page, which agrees with FT
    // region by region and is exact where a region is split.
    if (!frozen) {
        for (Column& c : columns_) c.rails = {};
        auto mark = [&](uint16_t addr, bool write) {
            const HeatData::Cell cell = MemoryHeatmap::cellNow(mem, addr, write);
            for (Column& c : columns_)
                if (c.plane == cell.plane)
                    c.rails.bank[cell.phys >> 8] |= write ? heatview::RailWrite
                                                         : heatview::RailRead;
        };
        for (int page = 0; page < 256; ++page) {
            mark(static_cast<uint16_t>(page << 8), false);
            mark(static_cast<uint16_t>(page << 8), true);
        }
        const Memory::DisplayState d = mem.getDisplayState();
        heatview::VideoSwitches v;
        v.text = d.textMode; v.mixed = d.mixedMode; v.page2 = d.page2; v.hires = d.hiRes;
        v.col80 = d.eightyCol; v.dhgr = d.dhgr; v.store80 = d.eightyStore;
        heatview::Rails mainShown, auxShown;
        heatview::markShown(v, machine_.iie, mainShown, auxShown);
        for (Column& c : columns_) {
            if (c.plane == HeatData::kMain) c.rails.shown = mainShown.shown;
            if (c.plane == HeatData::auxPlane(0)) c.rails.shown = auxShown.shown;
        }
    }
}

HeatData::ByteInfo MemoryHeatmap_ImGui::infoOf(EmulationController& ctrl, int plane, uint16_t phys)
{
    if (frozen_) return frozen_->byteInfo(plane, phys);
    if (!heat_) return {};
    auto st = ctrl.lockState();
    return heat_->byteInfo(plane, phys);
}

int MemoryHeatmap_ImGui::updateWatchpoints(EmulationController& ctrl, int plane, uint16_t lo,
                                            uint16_t hi, int access)
{
    int armed = 0;
    {
        auto st = ctrl.lockState();
        Debugger& dbg = ctrl.debugger();
        std::map<DebugAddress, int> have;
        for (const Debugger::Watch& w : dbg.watchpoints()) have[{w.addr, w.bank}] = w.access;
        for (uint32_t p = lo; p <= hi; ++p) {
            const DebugAddress at = HeatData::cpuAddress(plane, static_cast<uint16_t>(p));
            const auto it = have.find(at);
            const int now = it == have.end() ? 0 : it->second;
            const int want = access ? (now | access) : 0;
            const bool wasOff = access && dbg.enable(at, true);   // it may be there, switched off
            if (want == now) { armed += wasOff; continue; }
            dbg.setWatchpoint(at.addr, static_cast<Debugger::Access>(want), at.bank);
            ++armed;
        }
        ctrl.syncDebugHook();
    }
    return armed;
}

void MemoryHeatmap_ImGui::setPcBreakpoint(EmulationController& ctrl, const DebugAddress& at)
{
    auto st = ctrl.lockState();
    if (at.bank.kind == DebugBank::Any) ctrl.debugger().addBreakpoint(at.addr);
    else ctrl.debugger().addBreakpoint(at.addr, at.bank);
    ctrl.debugger().enable(at, false);
    ctrl.syncDebugHook();
}

void MemoryHeatmap_ImGui::refreshRange(EmulationController& ctrl)
{
    rangeSummary_ = {};
    const auto collect = [&](const HeatData& src) {
        if (const HeatData::PlaneData* d = src.plane(selPlane_))
            for (uint32_t a = rangeLo_; a <= rangeHi_; ++a)
                for (int k = 0; k < HeatData::kKinds; ++k) {
                    const auto ki = static_cast<std::size_t>(k);
                    if (d->stamp[ki][a]) ++rangeSummary_.touched[k];
                    rangeSummary_.total[k] += d->count[ki][a];
                }
    };
    if (frozen_) collect(*frozen_);
    else {
        auto st = ctrl.lockState();
        collect(*heat_);
    }
}

void MemoryHeatmap_ImGui::refreshHot(EmulationController& ctrl)
{
    hot_.clear();
    const auto collect = [&](const HeatData& src) {
        for (const Column& c : columns_) {
            auto top = heatview::hottest(src, c.plane, hotKind_, 12);
            hot_.insert(hot_.end(), top.begin(), top.end());
        }
    };
    if (frozen_) collect(*frozen_);
    else {
        auto st = ctrl.lockState();
        collect(*heat_);
    }
    std::sort(hot_.begin(), hot_.end(), [](const heatview::Hot& a, const heatview::Hot& b) {
        return a.count > b.count;
    });
    if (hot_.size() > 12) hot_.resize(12);
}

void MemoryHeatmap_ImGui::copyPlanes(EmulationController& ctrl, HeatData& out, const std::vector<int>& planes)
{
    auto st = ctrl.lockState();
    heat_->copyPlanesInto(out, planes);
}

HeatData::Cell MemoryHeatmap_ImGui::resolveCell(EmulationController& ctrl, const DebugAddress& at)
{
    if (at.bank.kind != DebugBank::Any) return HeatData::locate(at.addr, at.bank);
    auto st = ctrl.lockState();
    return MemoryHeatmap::cellNow(st.memory(), at.addr);
}
} // namespace pom2
