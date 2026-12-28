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

#include "MountainMusicSystem.h"

#include "HostPacing.h"
#include "Memory.h"
#include "SlotBus.h"

#include <algorithm>

namespace pom2 {

namespace {
constexpr uint8_t     kMagic[4] = { 'M', 'C', 'M', 'S' };
constexpr uint8_t     kVersion  = 1;
constexpr std::size_t kBlobBytes = 4 + 1 + 6 * MusicSystemCard1::kOscillators
                                 + 4 + 3 * 2 + 1 + 2 * 4;

// Eight oscillators at full amplitude and overall volume: 1.0 a channel.
constexpr float kChannelUnit = 1.0f / (8.0f * 127.0f * 255.0f * 255.0f);

void put16(std::vector<uint8_t>& out, unsigned v)
{
    out.push_back(static_cast<uint8_t>(v));
    out.push_back(static_cast<uint8_t>(v >> 8));
}
uint16_t get16(const uint8_t*& p)
{
    const auto v = static_cast<uint16_t>(p[0] | (p[1] << 8));
    p += 2;
    return v;
}
} // namespace

// ── Card 1: $C0n0 / $C0n1, $Cn00 ────────────────────────────────────────

uint8_t MusicSystemCard1::deviceSelectRead(uint8_t low4)
{
    if (low4 <= 1) {
        irqOn_ = low4 == 1;
        updateIrq();
    }
    return openBus();   // [F] whether the card drives the bus here
}

uint8_t MusicSystemCard1::slotRomRead(uint8_t) { return random_; }

bool MusicSystemCard1::peekSlotRom(uint8_t, uint8_t& out) const
{
    out = random_;
    return true;
}

void MusicSystemCard1::slotRomWrite(uint8_t low8, uint8_t v)
{
    if (low8 == 0) volume_ = v;
}

// ── The digital card's side ─────────────────────────────────────────────

void MusicSystemCard1::digitalReference(uint8_t low4)
{
    if (low4 == 0) { stopDma(); return; }
    if (low4 != 1 || dmaOn_) return;
    if (armLeft_ > 0) {
        armLeft_ = 0;
        dmaOn_ = true;
        fetchPhase_ = scan_ = 0;
        sum_[0] = sum_[1] = 0;
        if (memory_) memory_->requestSliceEnd();   // half speed from this instruction
        return;
    }
    armLeft_ = static_cast<int>(kArmMicros * clock_.busHz() / 1.0e6);
}

void MusicSystemCard1::stopDma()
{
    armLeft_ = 0;
    if (!dmaOn_) return;
    dmaOn_ = false;
    audio_.push(busNow_, 0.0f, 0.0f);   // [F] what the DACs hold; the output is AC
    if (memory_) memory_->requestSliceEnd();
}

void MusicSystemCard1::writeOscillator(uint8_t low8, uint8_t v)
{
    if (low8 >= 0x40) return;           // [F] no mirror documented
    if (low8 >= 0x20) {
        Oscillator& o = osc_[(low8 - 0x20) >> 1];
        ((low8 & 1) ? o.amplitude : o.page) = v;
        return;
    }
    // The fraction of oscillator i sits just below its integer part, so
    // oscillator 0's is at the top of the block, $1F (p. IX-17).
    if (low8 & 1) {
        Oscillator& o = osc_[((low8 + 1) >> 1) & 0x0F];
        o.frequency = static_cast<uint16_t>((o.frequency & 0xFF00) | v);
    } else {
        Oscillator& o = osc_[low8 >> 1];
        o.frequency = static_cast<uint16_t>((o.frequency & 0x00FF) | (v << 8));
    }
}

// ── Time ────────────────────────────────────────────────────────────────

void MusicSystemCard1::advanceCycles(int cycles)
{
    if (cycles <= 0) return;
    const int n = static_cast<int>(clock_.busTicks(static_cast<uint64_t>(cycles)));
    if (armLeft_ > 0) armLeft_ = std::max(0, armLeft_ - n);
    irqPhase_ = (irqPhase_ + n) % kIrqPeriodCycles;
    if (irqOn_) updateIrq();
    busNow_ += static_cast<uint64_t>(n);
    if (!dmaOn_) return;
    fetchPhase_ += n;
    while (fetchPhase_ >= kFetchCycles) {
        fetchPhase_ -= kFetchCycles;
        fetch(busNow_ - static_cast<uint64_t>(fetchPhase_));
    }
}

void MusicSystemCard1::fetch(uint64_t stamp)
{
    Oscillator& o = osc_[static_cast<std::size_t>(scan_)];
    const auto address = static_cast<uint16_t>((o.page << 8) | (o.pointer >> 8));
    const uint8_t byte = memory_ ? memory_->peekCpuView(address) : uint8_t{0x80};
    random_ = address & 0x1F;
    o.pointer = static_cast<uint16_t>(o.pointer + o.frequency);
    sum_[scan_ & 1] += (std::max<int>(byte, 1) - 0x80) * o.amplitude;
    if (++scan_ < kOscillators) return;
    scan_ = 0;
    const float unit = kChannelUnit * static_cast<float>(volume_);
    audio_.push(stamp, static_cast<float>(sum_[0]) * unit, static_cast<float>(sum_[1]) * unit);
    sum_[0] = sum_[1] = 0;
}

void MusicSystemCard1::publishRate()
{
    // Bus cycles per host second: the crystal times the speed menu's pacing,
    // never an accelerator nor this card's own half speed.
    const double k = machineHz_ > 0.0 ? hostPacing(pacedHz_, machineHz_) : 1.0;
    audio_.setReplayHz(clock_.busHz() * k);
}

void MusicSystemCard1::setCpuClock(double hz)
{
    if (!(hz > 0.0)) return;
    pacedHz_ = hz;
    // k moves with the machine clock's call, which completes the pair
    // (StockTimeline.h); until one was given, this is the only clock.
    if (!(machineHz_ > 0.0)) { clock_.setCpuClock(hz); publishRate(); }
}

void MusicSystemCard1::setMachineCpuClock(double hz)
{
    if (!(hz > 0.0)) return;
    machineHz_ = hz;
    clock_.setCpuClock(hz);
    publishRate();
}

void MusicSystemCard1::setStandardClock(double hz)
{
    if (!(hz > 0.0)) return;
    clock_.setBusClock(hz);
    publishRate();
}

// ── Reset, power, snapshot ──────────────────────────────────────────────

void MusicSystemCard1::onReset()
{
    stopDma();
    irqOn_ = false;
    updateIrq();
}

void MusicSystemCard1::onPowerCycle()
{
    onReset();
    osc_ = {};
    volume_ = random_ = 0;
    irqPhase_ = fetchPhase_ = scan_ = 0;
    sum_[0] = sum_[1] = 0;
    audio_.restart();
}

void MusicSystemCard1::appendSnapshotState(std::vector<uint8_t>& out) const
{
    out.insert(out.end(), std::begin(kMagic), std::end(kMagic));
    out.push_back(kVersion);
    for (const Oscillator& o : osc_) {
        put16(out, o.frequency);
        put16(out, o.pointer);
        out.push_back(o.page);
        out.push_back(o.amplitude);
    }
    out.push_back(volume_);
    out.push_back(random_);
    out.push_back(dmaOn_ ? 1 : 0);
    out.push_back(irqOn_ ? 1 : 0);
    put16(out, static_cast<unsigned>(armLeft_));
    put16(out, static_cast<unsigned>(irqPhase_));
    put16(out, static_cast<unsigned>(fetchPhase_));
    out.push_back(static_cast<uint8_t>(scan_));
    for (const int32_t s : sum_) {
        put16(out, static_cast<uint32_t>(s) & 0xFFFF);
        put16(out, static_cast<uint32_t>(s) >> 16);
    }
}

void MusicSystemCard1::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    // All or nothing: a foreign, truncated or out-of-range blob leaves the
    // card as it was (card_snapshot_contract).
    if (!data || len < kBlobBytes) return;
    if (!std::equal(std::begin(kMagic), std::end(kMagic), data) || data[4] != kVersion) return;
    const uint8_t* p = data + 5;
    std::array<Oscillator, kOscillators> osc{};
    for (Oscillator& o : osc) {
        o.frequency = get16(p);
        o.pointer   = get16(p);
        o.page      = *p++;
        o.amplitude = *p++;
    }
    const uint8_t volume = *p++, random = *p++, dma = *p++, irq = *p++;
    const int arm = get16(p), irqPhase = get16(p), fetchPhase = get16(p);
    const int scan = *p++;
    int32_t sums[2];
    for (int32_t& s : sums) {
        const uint32_t low = get16(p);
        s = static_cast<int32_t>(low | (static_cast<uint32_t>(get16(p)) << 16));
    }
    constexpr int32_t kMostSum = 8 * 127 * 255;
    if (random > 0x1F || dma > 1 || irq > 1 || arm > kArmMicros * 2 || irqPhase >= kIrqPeriodCycles ||
        fetchPhase >= kFetchCycles || scan >= kOscillators ||
        sums[0] < -kMostSum || sums[0] > kMostSum ||
        sums[1] < -kMostSum || sums[1] > kMostSum)
        return;
    osc_ = osc;
    volume_ = volume;
    random_ = random;
    dmaOn_ = dma != 0;
    irqOn_ = irq != 0;
    armLeft_ = arm;
    irqPhase_ = irqPhase;
    fetchPhase_ = fetchPhase;
    scan_ = scan;
    sum_[0] = sums[0];
    sum_[1] = sums[1];
    audio_.restart();
    updateIrq();
}

// ── Card 2: the register file at the other end of the cable ─────────────

MusicSystemCard1* MusicSystemCard2::partner() const
{
    if (!memory_ || busSlot() < 2) return nullptr;
    return dynamic_cast<MusicSystemCard1*>(memory_->slotBus().peripheral(busSlot() - 1));
}

uint8_t MusicSystemCard2::deviceSelectRead(uint8_t low4)
{
    if (auto* card = partner()) card->digitalReference(low4);
    return openBus();
}

void MusicSystemCard2::deviceSelectWrite(uint8_t low4, uint8_t)
{
    if (auto* card = partner()) card->digitalReference(low4);
}

void MusicSystemCard2::slotRomWrite(uint8_t low8, uint8_t v)
{
    if (auto* card = partner()) card->writeOscillator(low8, v);
}

void MusicSystemCard2::onUnplug()
{
    if (auto* card = partner()) card->stopDma();
}

} // namespace pom2
