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

#include "AlfMusicCard.h"

#include "M6502.h"

#include <algorithm>

namespace pom2 {

namespace {
constexpr uint8_t kMagic[4] = { 'A', 'L', 'F', '1' };
constexpr uint8_t kVersion  = 1;
constexpr std::size_t kChipBytes = 8 * 2 + 1;               // R0-R7 (u16 LE) + latch
constexpr std::size_t kBlobBytes = 4 + 1 + AlfMusicCard::kChips * kChipBytes;

/// [F] One chip at full volume is 1/4 per channel (MAME's MAX_OUTPUT/4),
/// and each route to a side is 0.5 ([D] a2alfam2 @ mame0289; [B] the
/// schematic's equal side / middle gains).
constexpr float kChannelUnit = 0.25f;
constexpr float kRouteGain   = 0.5f;

uint64_t busNow(const uint64_t* bus) { return bus ? *bus : 0; }
}

AlfMusicCard::AlfMusicCard(int) {}

void AlfMusicCard::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    const uint64_t now = busNow(busCycleCounter()) +
        (cpu_ ? static_cast<uint64_t>(cpu_->getCurrentInstructionCycles()) : 0);
    const uint64_t stamp = timeline_.stamp(now);
    // Every $C0nX write opens the shared 74LS75 latch, whatever the port
    // ([B] schematic): one landing while a chip is still loading changes
    // the byte it loads. [F] what it then loads — counted, not modelled.
    if (busySeen_ && stamp < busyUntil_) ++latchCollisions_;
    const int chip = chipFor(low4);
    if (chip < 0) return;
    busySeen_  = true;
    busyUntil_ = stamp + static_cast<uint64_t>(kLoadClocks / kChipClockPerBusCycle);
    regs_[chip].write(v);
    queue(chip, v, stamp);
}

void AlfMusicCard::queue(int chip, uint8_t data, uint64_t stamp)
{
    Event e;
    e.stamp = stamp;
    e.chip  = static_cast<uint8_t>(chip);
    e.data  = data;
    // A full ring drops its OLDEST byte, and the audio side replays bytes:
    // a lost latch byte sends the next data bytes to the wrong register, and
    // a volume set once stays wrong until a power cycle. So an overflow (no
    // audio callback for ~16 000 writes: an output device gone for a while)
    // re-primes the audio side from the registers, which already hold this
    // write — what the Mockingboard, the Phasor and the SSI263 do on theirs
    // (bug hunt 2026-12-03).
    if (!out_.push(e)) out_.prime(regs_, false);
}

std::size_t AlfMusicCard::queuedWrites() const { return out_.queued(); }

void AlfMusicCard::setCpuClock(double hz)
{
    if (!(hz > 0.0)) return;
    out_.replayHz.store(timeline_.setCpuClock(hz, busNow(busCycleCounter())),
                        std::memory_order_relaxed);
}

void AlfMusicCard::setMachineCpuClock(double hz)
{
    if (!(hz > 0.0)) return;
    out_.replayHz.store(timeline_.setMachineCpuClock(hz, busNow(busCycleCounter())),
                        std::memory_order_relaxed);
}

void AlfMusicCard::setStandardClock(double hz)
{
    if (!(hz > 0.0)) return;
    out_.replayHz.store(timeline_.setStandardClock(hz, busNow(busCycleCounter())),
                        std::memory_order_relaxed);
}

void AlfMusicCard::setVolume(float v)
{
    out_.volume.store(std::clamp(v, 0.0f, 2.0f), std::memory_order_relaxed);
}

void AlfMusicCard::onPowerCycle()
{
    for (auto& r : regs_) r = sn::Registers{};
    busySeen_ = false;
    busyUntil_ = 0;
    out_.prime(regs_, true);
}

void AlfMusicCard::onTimeJump()
{
    timeline_.onTimeJump(busNow(busCycleCounter()));
    busySeen_ = false;
    busyUntil_ = 0;
    out_.prime(regs_, false);
}

void AlfMusicCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    out.insert(out.end(), std::begin(kMagic), std::end(kMagic));
    out.push_back(kVersion);
    for (const auto& r : regs_) {
        for (uint16_t v : r.reg) {
            out.push_back(static_cast<uint8_t>(v & 0xFF));
            out.push_back(static_cast<uint8_t>(v >> 8));
        }
        out.push_back(r.latched);
    }
}

void AlfMusicCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    // All or nothing: a foreign, truncated or out-of-range blob leaves the
    // card exactly as it was (card_snapshot_contract P2/P3).
    if (!data || len < kBlobBytes) return;
    if (!std::equal(std::begin(kMagic), std::end(kMagic), data) || data[4] != kVersion) return;
    sn::Registers next[kChips];
    const uint8_t* p = data + 5;
    for (auto& r : next) {
        for (auto& v : r.reg) { v = static_cast<uint16_t>(p[0] | (p[1] << 8)); p += 2; }
        r.latched = *p++;
        if (!r.valid()) return;
    }
    std::copy(std::begin(next), std::end(next), std::begin(regs_));
    busySeen_ = false;
    busyUntil_ = 0;
    // The registers are restored and the generators keep running, as the
    // AY's do across a restore (Mockingboard.h, invalidateAyTimeline).
    out_.prime(regs_, false);
}

// ── Output stage ─────────────────────────────────────────────────────────

AlfMusicCard::Output::Output()
{
    for (auto& c : chips_) c.powerOn(sn::kSN76489);
    dcL_.setRate(kAudioSampleRate);
    dcR_.setRate(kAudioSampleRate);
}

void AlfMusicCard::Output::setSampleRate(uint32_t hz)
{
    sampleRate_.store(hz ? hz : kAudioSampleRate, std::memory_order_relaxed);
}

bool AlfMusicCard::Output::push(const Event& e)
{
    std::lock_guard<std::mutex> lk(mutex_);
    const bool kept = queue_.push_back(e);
    latest_.store(e.stamp, std::memory_order_relaxed);
    return kept;
}

void AlfMusicCard::Output::prime(const sn::Registers (&regs)[kChips], bool powerOn)
{
    std::lock_guard<std::mutex> lk(mutex_);
    queue_.clear();
    ++gen_;
    for (int i = 0; i < kChips; ++i) primeRegs_[i] = regs[i];
    primePending_ = true;
    primePowerOn_ = primePowerOn_ || powerOn;
    latest_.store(0, std::memory_order_relaxed);
}

std::size_t AlfMusicCard::Output::queued() const
{
    std::lock_guard<std::mutex> lk(mutex_);
    return queue_.size();
}

void AlfMusicCard::Output::fillAudioBuffer(float* output, int frameCount)
{
    // The mixer takes the stereo path; this mono fold (both sides, halved)
    // is for a host that asks for one channel.
    constexpr int kChunk = 256;
    float l[kChunk], r[kChunk];
    for (int done = 0; done < frameCount; ) {
        const int n = std::min(kChunk, frameCount - done);
        fillAudioBufferStereo(l, r, n);
        for (int k = 0; k < n; ++k) output[done + k] = 0.5f * (l[k] + r[k]);
        done += n;
    }
}

bool AlfMusicCard::Output::fillAudioBufferStereo(float* left, float* right, int frameCount)
{
    if (frameCount <= 0) return true;
    uint64_t latest = 0;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (primePending_) {
            for (int i = 0; i < kChips; ++i) {
                if (primePowerOn_) chips_[i].powerOn(sn::kSN76489);
                chips_[i].adoptRegisters(primeRegs_[i]);
            }
            primePending_ = false;
            primePowerOn_ = false;
            anchored_ = false;
            cursor_ = 0;
            frac_ = 0.0;
        }
        if (gen_ != seenGen_) { pending_.clear(); seenGen_ = gen_; }
        // Make room by PLAYING the oldest bytes into the chips (state kept,
        // timing lost), as the AY cards do: the ring drops its oldest entry
        // when full, and a dropped latch byte sent the data bytes after it
        // to the wrong register on this side only (speed menu at x4 and
        // above, a write every ~15 cycles; bug hunt 2026-12-19).
        if (const std::size_t room = pending_.capacity() - pending_.size(); queue_.size() > room) {
            for (std::size_t drop = queue_.size() - room; drop && !pending_.empty(); --drop) {
                chips_[pending_.front().chip].write(pending_.front().data);
                pending_.pop_front();
            }
        }
        pending_.appendAndClear(queue_);
        latest = latest_.load(std::memory_order_relaxed);
    }

    const uint32_t sr  = sampleRate_.load(std::memory_order_relaxed);
    const double   hz  = replayHz.load(std::memory_order_relaxed);
    const double   cps = hz / static_cast<double>(sr);        // stock cycles per sample
    const uint64_t lead = static_cast<uint64_t>(kLeadSecs * hz);
    // Chip ticks (clock/16) per stock cycle: Q3 = 2 x phase 0.
    constexpr double kTicksPerCycle = kChipClockPerBusCycle / 16.0;
    const float ticksPerSample = static_cast<float>(cps * kTicksPerCycle);
    const float invTicks = ticksPerSample > 0.0f ? 1.0f / ticksPerSample : 0.0f;
    dcL_.setRate(sr);
    dcR_.setRate(sr);

    // Dac8Audio's cursor rules: trail the producer by kLeadSecs, snap
    // forward when it runs more than two leads ahead (a resume), snap back
    // when every queued stamp is behind (a stall the worker resynced).
    if (!pending_.empty()) {
        if (!anchored_ || latest > cursor_ + 2 * lead || latest < cursor_) {
            const uint64_t base = (latest > cursor_ + 2 * lead) ? latest : pending_.front().stamp;
            cursor_ = base > lead ? base - lead : 0;
            frac_ = 0.0;
            anchored_ = true;
        }
    }
    // Bytes already behind the cursor still set their registers.
    while (!pending_.empty() && pending_.front().stamp < cursor_) {
        chips_[pending_.front().chip].write(pending_.front().data);
        pending_.pop_front();
    }

    const float vol = muted.load(std::memory_order_relaxed)
                          ? 0.0f : volume.load(std::memory_order_relaxed);
    const bool dc = dcBlock.load(std::memory_order_relaxed);
    for (int i = 0; i < frameCount; ++i) {
        const double spanEnd = frac_ + cps;                   // relative to cursor_
        float acc[kChips] = { 0.0f, 0.0f, 0.0f };
        double pos = frac_;
        while (!pending_.empty() &&
               static_cast<double>(pending_.front().stamp - cursor_) < spanEnd) {
            const double at = std::max(pos, static_cast<double>(pending_.front().stamp - cursor_));
            const float ticks = static_cast<float>((at - pos) * kTicksPerCycle);
            for (int c = 0; c < kChips; ++c) acc[c] += chips_[c].integrate(ticks);
            chips_[pending_.front().chip].write(pending_.front().data);
            pending_.pop_front();
            pos = at;
        }
        const float rest = static_cast<float>((spanEnd - pos) * kTicksPerCycle);
        for (int c = 0; c < kChips; ++c) acc[c] = (acc[c] + chips_[c].integrate(rest)) * invTicks;
        const float middle = kRouteGain * acc[Middle];
        float l = kChannelUnit * (kRouteGain * acc[Left]  + middle);
        float r = kChannelUnit * (kRouteGain * acc[Right] + middle);
        if (dc) { l = dcL_.process(l); r = dcR_.process(r); }
        left[i]  = l * vol;
        right[i] = r * vol;
        const uint64_t whole = static_cast<uint64_t>(spanEnd);
        cursor_ += whole;
        frac_ = spanEnd - static_cast<double>(whole);
    }
    return true;
}

} // namespace pom2
