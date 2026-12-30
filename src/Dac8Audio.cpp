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

#include "Dac8Audio.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace pom2 {

void Dac8Audio::write(uint64_t cycle, uint8_t code)
{
    lastCode_.store(code, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lk(mutex_);
    events_.emplace_back(cycle, code);
    // Each event is an ABSOLUTE level, so trimming the oldest loses only
    // their (long past) contribution — no parity to preserve.
    while (events_.size() > kMaxEvents) events_.pop_front();
    latest_.store(cycle, std::memory_order_relaxed);
}

void Dac8Audio::reset()
{
    {
        std::lock_guard<std::mutex> lk(mutex_);
        events_.clear();
        ++gen_;
        latest_.store(0, std::memory_order_relaxed);
    }
    resetCode_.store(0x00, std::memory_order_relaxed);
    // Settled, like resetHolding: unsettled, the blocker saw code $00 as a
    // step from 0 and every time jump (rewind, Step Back, quick or session
    // load) popped at half scale, an idle S.A.M. included (2026-12-08).
    resetSettled_.store(true, std::memory_order_relaxed);
    resetPending_.store(true, std::memory_order_release);
}

void Dac8Audio::resetHolding(uint8_t code)
{
    {
        std::lock_guard<std::mutex> lk(mutex_);
        events_.clear();
        ++gen_;
        latest_.store(0, std::memory_order_relaxed);
    }
    lastCode_.store(code, std::memory_order_relaxed);
    resetCode_.store(code, std::memory_order_relaxed);
    resetSettled_.store(true, std::memory_order_relaxed);
    resetPending_.store(true, std::memory_order_release);
}

std::size_t Dac8Audio::queuedWrites() const
{
    std::lock_guard<std::mutex> lk(mutex_);
    return events_.size();
}

void Dac8Audio::setSampleRate(uint32_t hz)
{
    sampleRate_.store(hz ? hz : kAudioSampleRate, std::memory_order_relaxed);
}

void Dac8Audio::setCpuClock(double hz)
{
    if (hz > 0.0) cpuClockHz_.store(hz, std::memory_order_relaxed);
}

void Dac8Audio::setVolume(float v)
{
    volume_.store(std::clamp(v, 0.0f, 2.0f), std::memory_order_relaxed);
}

void Dac8Audio::fillAudioBuffer(float* output, int frameCount)
{
    Dac8Audio* self = this;
    fillTogether(&self, &output, 1, frameCount, clock_);
}

bool Dac8Audio::takeReset()
{
    if (!resetPending_.exchange(false, std::memory_order_acquire)) return false;
    level_ = levelFor(resetCode_.load(std::memory_order_relaxed));
    // Settled: the blocker's input history IS the held level, so it
    // outputs 0 for it at once instead of ringing down from a step.
    dcX_ = resetSettled_.load(std::memory_order_relaxed) ? level_ : 0.0;
    dcY_ = 0.0;
    return true;
}

bool Dac8Audio::queueSpan(uint64_t& front, uint64_t& latest) const
{
    std::lock_guard<std::mutex> lk(mutex_);
    if (events_.empty()) return false;
    front = events_.front().first;
    latest = latest_.load(std::memory_order_relaxed);
    return true;
}

void Dac8Audio::gather(uint64_t cursor, uint64_t end)
{
    window_.clear();
    std::lock_guard<std::mutex> lk(mutex_);
    windowGen_ = gen_;
    // Writes already behind the cursor still set the held level.
    while (!events_.empty() && events_.front().first < cursor) {
        level_ = levelFor(events_.front().second);
        events_.pop_front();
    }
    while (!events_.empty() && events_.front().first <= end) {
        window_.push_back(events_.front());
        events_.pop_front();
    }
}

Dac8Audio::ReplayClock Dac8Audio::render(float* output, int frameCount, ReplayClock clock,
                                         double cps, uint32_t sr)
{
    const float vol    = isMuted() ? 0.0f : volume_.load(std::memory_order_relaxed);
    const bool  dc     = dcBlock_.load(std::memory_order_relaxed);
    const double pole  = std::pow(0.995, 44100.0 / sr);
    std::size_t ev = 0;
    for (int i = 0; i < frameCount; ++i) {
        const double spanEnd = clock.frac + cps;            // relative to clock.cursor
        const uint64_t whole = static_cast<uint64_t>(spanEnd);
        double pos = clock.frac, area = 0.0;
        while (ev < window_.size() &&
               static_cast<double>(window_[ev].first - clock.cursor) < spanEnd) {
            const double at = std::max(pos, static_cast<double>(window_[ev].first - clock.cursor));
            area += level_ * (at - pos);
            pos = at;
            level_ = levelFor(window_[ev].second);
            ++ev;
        }
        area += level_ * (spanEnd - pos);
        double y = area / cps;
        if (dc) {
            const double x = y;
            y = x - dcX_ + pole * dcY_;
            dcX_ = x; dcY_ = y;
        }
        output[i] = static_cast<float>(y) * vol;
        clock.cursor += whole;
        clock.frac = spanEnd - static_cast<double>(whole);
    }

    if (ev < window_.size()) {
        std::lock_guard<std::mutex> lk(mutex_);
        if (windowGen_ == gen_)   // else a reset() in between: those writes are void
            for (std::size_t k = window_.size(); k-- > ev; ) events_.push_front(window_[k]);
    }
    return clock;
}

void Dac8Audio::fillTogether(Dac8Audio* const* dacs, float* const* outputs, int count,
                             int frameCount, ReplayClock& clock)
{
    if (frameCount <= 0 || count <= 0) return;
    for (int i = 0; i < count; ++i)
        if (dacs[i]->takeReset()) clock = ReplayClock{};
    const uint32_t sr = dacs[0]->sampleRate_.load(std::memory_order_relaxed);
    const double   hz = dacs[0]->cpuClockHz_.load(std::memory_order_relaxed);
    const double   cps = hz / static_cast<double>(sr);   // CPU cycles per sample
    const uint64_t lead = static_cast<uint64_t>(
        std::min(kLeadSecs * hz, kMaxEvents * 23 * 0.5));   // or the queue overflows above x12

    // Over every queue: the oldest pending write and the newest stamp.
    bool pending = false;
    uint64_t front = UINT64_MAX, latest = 0;
    for (int i = 0; i < count; ++i) {
        uint64_t f = 0, l = 0;
        if (!dacs[i]->queueSpan(f, l)) continue;
        pending = true;
        front = std::min(front, f);
        latest = std::max(latest, l);
    }
    // First write ever, a producer far ahead (resume), or every queued stamp
    // behind us (a stall the worker resynced): anchor the cursor kLeadSecs
    // behind the oldest pending write.
    if (pending && (!clock.anchored || latest > clock.cursor + 2 * lead || latest < clock.cursor)) {
        const uint64_t base = (latest > clock.cursor + 2 * lead) ? latest : front;
        clock.cursor = base > lead ? base - lead : 0;
        clock.frac = 0.0;
        clock.anchored = true;
    }
    const uint64_t end = clock.cursor + static_cast<uint64_t>(frameCount * cps) + 2;
    ReplayClock next = clock;
    for (int i = 0; i < count; ++i) {
        dacs[i]->gather(clock.cursor, end);
        next = dacs[i]->render(outputs[i], frameCount, clock, cps, sr);
    }
    clock = next;   // the same for every DAC: one cursor, one rate
}

} // namespace pom2
