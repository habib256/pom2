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

#include "SpeakerDevice.h"
#include "ByteIO.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

SpeakerDevice::SpeakerDevice()
{
    buildSincKernel();
    // Up front, so the audio thread does not allocate: 2048 toggles is a 6 ms
    // buffer at 340 kHz, far past any real click loop. Growth stays legal.
    windowEvents_.reserve(2048);
}

void SpeakerDevice::appendSdkState(std::vector<uint8_t>& out) const
{
    using namespace pom2::byteio;
    std::lock_guard<std::mutex> lock(eventMutex);
    const auto putDouble = [&](double value) {
        uint64_t bits;
        static_assert(sizeof(bits) == sizeof(value));
        std::memcpy(&bits, &value, sizeof(bits));
        putU64(out, bits);
    };
    putU64(out, audioCpuCursor);
    putU64(out, latestEventCycle.load(std::memory_order_relaxed));
    putU64(out, stampBaseCycle_);
    putDouble(stampBaseStock_);
    putDouble(stampRatio_);
    putDouble(subSampleAccum);
    putDouble(dcPrevX);
    putDouble(dcPrevY);
    putU8(out, static_cast<uint8_t>(composedIdx));
    putU8(out, (currentLevel ? 1 : 0) | (resetPending_.load() ? 2 : 0) |
               (stampIdentity_ ? 4 : 0));
    for (double value : composedVolume) putDouble(value);
    putU32(out, static_cast<uint32_t>(events.size()));
    for (size_t i = 0; i < events.size(); ++i) putU64(out, events.at(i));
    // The amplifier's state, absent until the speaker has been driven (and
    // from states written before 2026-12-25): a fresh hold.
    if (driveAge_ > 0.0) { putDouble(driveAge_); putDouble(lowTime_); }
}

bool SpeakerDevice::loadSdkState(const uint8_t* data, std::size_t size, bool apply)
{
    pom2::byteio::Reader r(data, size);
    if (!data || !r.has(8 * (8 + kFilterLength) + 2 + 4)) return false;
    const auto getDouble = [&] {
        const uint64_t bits = r.u64();
        double value;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    };
    const auto cursor = r.u64(), latest = r.u64(), baseCycle = r.u64();
    const auto baseStock = getDouble(), ratio = getDouble(), accumulator = getDouble();
    const auto dcX = getDouble(), dcY = getDouble();
    const auto index = r.u8(), flags = r.u8();
    if (!(baseStock >= 0 && baseStock < 0x1p62 && ratio > 0 && ratio <= 64 &&
          accumulator >= 0 && accumulator <= 1 &&
          std::abs(dcX) <= 4 && std::abs(dcY) <= 4) ||
        index >= kFilterLength || flags > 7 || cursor >= (uint64_t{1} << 62) ||
        latest >= (uint64_t{1} << 62) || baseCycle >= (uint64_t{1} << 62)) return false;
    std::array<double, kFilterLength> history{};
    for (auto& value : history) {
        value = getDouble();
        if (!(value >= 0 && value <= 1.000001)) return false;
    }
    const auto count = r.u32();
    if (count > kMaxEvents) return false;
    const size_t tail = size - r.pos;
    const bool hasDrive = tail == 8 * size_t(count) + 16;
    if (!hasDrive && tail != 8 * size_t(count)) return false;
    const auto eventsStart = r.pos;
    uint64_t previous = 0;
    for (size_t i = 0; i < count; ++i) {
        const auto stamp = r.u64();
        if (stamp < previous || stamp > latest) return false;
        previous = stamp;
    }
    double driveAge = 0.0, lowTime = 0.0;
    if (hasDrive) {
        driveAge = getDouble();
        lowTime = getDouble();
        if (!(driveAge >= 0 && driveAge <= kHoldCycles + kRelaxCycles &&
              lowTime >= 0 && lowTime < 0x1p62)) return false;
    }
    if (!apply) return true;

    std::lock_guard<std::mutex> lock(eventMutex);
    pom2::EventRing<uint64_t> restored;
    r.pos = eventsStart;
    for (size_t i = 0; i < count; ++i) restored.push_back(r.u64());
    events = std::move(restored);
    ++queueGen_;
    audioCpuCursor = cursor;
    latestEventCycle.store(latest, std::memory_order_relaxed);
    stampBaseCycle_ = baseCycle;
    stampBaseStock_ = baseStock;
    stampRatio_ = ratio;
    subSampleAccum = accumulator;
    dcPrevX = dcX;
    dcPrevY = dcY;
    composedIdx = index;
    composedVolume = history;
    currentLevel = (flags & 1) != 0;
    driveAge_ = driveAge;
    lowTime_ = lowTime;
    resetPending_.store((flags & 2) != 0, std::memory_order_relaxed);
    stampIdentity_ = (flags & 4) != 0;
    return true;
}

void SpeakerDevice::buildSincKernel()
{
    // Low-pass at output sample rate / 4 on the oversampled grid. A
    // rectangularly truncated sinc has large sidelobes: fast click trains
    // leak through and fold into audible tones at the final decimation.
    // Blackman's window suppresses those sidelobes without adding taps or
    // work to the callback. Normalise the signed sum for unity passband gain.
    constexpr double kPi = 3.14159265358979323846;
    constexpr double kStep = kPi / (2.0 * kRateMultiplier);
    ampSum = 0.0;
    double x = (0.5 - kFilterLength / 2.0) * kStep;
    for (int i = 0; i < kFilterLength; ++i, x += kStep) {
        const double phase = 2.0 * kPi * i / (kFilterLength - 1);
        const double window = 0.42 - 0.5 * std::cos(phase)
                                      + 0.08 * std::cos(2.0 * phase);
        const double v = ((std::abs(x) < 1e-12) ? 1.0 : std::sin(x) / x) * window;
        ampl[i] = v;
        ampSum += v;
    }
    if (ampSum == 0.0) ampSum = 1.0;
}

double SpeakerDevice::toStockLocked(uint64_t cycle) const
{
    if (stampIdentity_) return static_cast<double>(cycle);
    const double s = stampBaseStock_ +
        (static_cast<double>(cycle) - static_cast<double>(stampBaseCycle_)) * stampRatio_;
    return s > 0.0 ? s : 0.0;
}

void SpeakerDevice::recordToggle(uint64_t rawCycle)
{
    std::lock_guard<std::mutex> lk(eventMutex);
    // In stock time (setCpuClockAt): the cycle itself while no accelerator
    // ever changed the clock.
    const uint64_t cpuCycle = stampIdentity_ ? rawCycle
        : static_cast<uint64_t>(toStockLocked(rawCycle) + 0.5);
    events.push_back(cpuCycle);
    // Each event is a parity flip, not an absolute level: dropping an odd
    // count would invert every later sample, so drop in PAIRS.
    if (events.size() > kMaxEvents) {
        size_t excess = events.size() - kMaxEvents;
        if (excess & 1u) ++excess;
        while (excess-- > 0 && !events.empty()) events.pop_front();
    }
    latestEventCycle.store(cpuCycle, std::memory_order_relaxed);
}

void SpeakerDevice::reset()
{
    // Only the shared queue, under eventMutex. The integrator fields
    // (audioCpuCursor, composedVolume, …) belong to the audio thread: their
    // wipe is deferred to it through resetPending_.
    {
        std::lock_guard<std::mutex> lk(eventMutex);
        events.clear();
        // A fillAudioBuffer between its drain lock and its push-back lock
        // must discard its leftovers, not refill the queue.
        ++queueGen_;
        latestEventCycle.store(0, std::memory_order_relaxed);
        producerNow_.store(0, std::memory_order_relaxed);
    }
    resetPending_.store(true, std::memory_order_release);
}

void SpeakerDevice::setSampleRate(uint32_t hz)
{
    if (hz == 0) hz = kAudioSampleRate;
    outputSampleRate.store(hz, std::memory_order_relaxed);
    // The kernel depends on kRateMultiplier only: no rebuild.
}

void SpeakerDevice::setCpuClock(double hz)
{
    if (!(hz > 0.0)) return;
    cpuClockHz_.store(hz, std::memory_order_relaxed);
    // A standard change (profile load): stamps are plain cycles again.
    std::lock_guard<std::mutex> lk(eventMutex);
    stampIdentity_ = true;
    stampRatio_ = 1.0;
    stampBaseCycle_ = 0;
    stampBaseStock_ = 0.0;
}

void SpeakerDevice::rebaseStamps(uint64_t cycle)
{
    // Without this, a restore to a LOWER counter after an accelerator had run
    // maps every toggle below zero, clamped to stamp 0: a garbled 1/16th of
    // the tone until the counter climbs back (half an hour after ten minutes
    // at 4x).
    std::lock_guard<std::mutex> lk(eventMutex);
    stampBaseCycle_ = cycle;
    stampBaseStock_ = static_cast<double>(cycle);
    stampIdentity_  = stampRatio_ == 1.0;
}

void SpeakerDevice::setCpuClockAt(uint64_t cycle, double hz, double stockHz)
{
    if (!(hz > 0.0) || !(stockHz > 0.0)) return;
    cpuClockHz_.store(stockHz, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lk(eventMutex);
    const double base = toStockLocked(cycle);
    stampBaseCycle_ = cycle;
    stampBaseStock_ = base;
    stampRatio_     = stockHz / hz;
    stampIdentity_  = stampRatio_ == 1.0 && base == static_cast<double>(cycle);
}

void SpeakerDevice::setRealtimeLead(double seconds)
{
    if (!(seconds > 0.0)) return;
    leadSecs_.store(std::min(seconds, 1.0), std::memory_order_relaxed);
    realtimeLead_.store(true, std::memory_order_relaxed);
}

void SpeakerDevice::noteProducerNow(uint64_t rawCycle)
{
    // Nothing to keep for a host that never asked for the upkeep (the SDK).
    if (!realtimeLead_.load(std::memory_order_relaxed)) return;
    std::lock_guard<std::mutex> lk(eventMutex);
    producerNow_.store(stampIdentity_ ? rawCycle
                                      : static_cast<uint64_t>(toStockLocked(rawCycle) + 0.5),
                       std::memory_order_relaxed);
}

void SpeakerDevice::setVolume(float v)
{
    if (v < 0.0f) v = 0.0f;
    if (v > 2.0f) v = 2.0f;
    volume.store(v, std::memory_order_relaxed);
}

size_t SpeakerDevice::getQueuedEventCount() const
{
    std::lock_guard<std::mutex> lk(eventMutex);
    return events.size();
}

uint32_t SpeakerDevice::queueGeneration() const
{
    std::lock_guard<std::mutex> lk(eventMutex);
    return queueGen_;
}

uint64_t SpeakerDevice::staleDropCount() const
{
    std::lock_guard<std::mutex> lk(eventMutex);
    return staleDrops_;
}

void SpeakerDevice::flipLevel()
{
    currentLevel = !currentLevel;
    // The base current is exp(-age / RC); a low half recharges the capacitor through
    // the same RC. Do not scale the age itself: a short low half would get next to
    // nothing back, a narrow-pulse tone 30 dB down in one polarity of two.
    if (currentLevel)
        driveAge_ = -kRecoverCycles * std::log1p(-(1.0 - std::exp(-driveAge_ / kRecoverCycles))
                                                 * std::exp(-lowTime_ / kRecoverCycles));
    else
        lowTime_ = 0.0;
}

// Integral of the output over the next `cycles` of the current half. While the
// hold lasts it is the plain square wave, to the last bit.
double SpeakerDevice::levelArea(double cycles, bool transistor)
{
    if (!currentLevel) { lowTime_ += cycles; return 0.0; }
    if (!transistor) return cycles;
    const double from = driveAge_;
    const double to   = from + cycles;
    driveAge_ = std::min(to, kHoldCycles + kRelaxCycles);
    if (to <= kHoldCycles) return cycles;
    // Past the hold the level falls in a straight line over kRelaxCycles.
    const auto ramp = [](double age) {
        const double x = std::clamp(age - kHoldCycles, 0.0, kRelaxCycles);
        return x - x * x / (2.0 * kRelaxCycles);
    };
    // Never below zero by a rounding: a saved window must stay in [0, 1].
    return std::max(0.0, kHoldCycles - from) + std::max(0.0, ramp(to) - ramp(from));
}

void SpeakerDevice::fillAudioBuffer(float* output, int frameCount)
{
    if (frameCount <= 0) return;

    // A deferred reset(): the integrator fields stay single-writer.
    if (resetPending_.exchange(false, std::memory_order_acquire)) {
        audioCpuCursor = 0;
        lastToggleCycle_ = 0;
        subSampleAccum = 0.0;
        currentLevel   = false;
        driveAge_ = lowTime_ = 0.0;
        composedVolume.fill(0.0);
        composedIdx    = 0;
        dcPrevX = dcPrevY = 0.0;
    }

    const uint32_t sr = outputSampleRate.load(std::memory_order_relaxed);
    if (sr == 0) { std::fill_n(output, frameCount, 0.0f); return; }

    // Emulated CPU clock, NTSC or PAL (1.0156 MHz): the WRONG standard starves
    // the reconstructor (audio consumes more cycles/sec of toggles than the
    // CPU produces): periodic snap-forward glitches on continuous music.
    const double cpuClockHz = cpuClockHz_.load(std::memory_order_relaxed);

    // ~5.33 CPU cycles per sub-sample at 1.0227 MHz and 48 kHz. `double`, so
    // no fractional drift accumulates.
    const double cyclesPerSubSample =
        cpuClockHz /
        (static_cast<double>(sr) * static_cast<double>(kRateMultiplier));

    // The replay lead, in cycles (setRealtimeLead; 0.10 s by default).
    const double   leadSecs   = leadSecs_.load(std::memory_order_relaxed);
    const bool     realtime   = realtimeLead_.load(std::memory_order_relaxed);
    const uint64_t leadCycles = static_cast<uint64_t>(leadSecs * cpuClockHz);

    // Catch-up: snap forward if the producer ran ahead, rather than play a
    // backlog after a pause+resume. The threshold is the lead plus at least as
    // much again (2 x 0.10 s by default); with a real-time host at least
    // 0.25 s more, so lowering the lead does not purge a sound playing with
    // the old, larger one (it is trimmed at the next silence, below).
    const uint64_t latest = latestEventCycle.load(std::memory_order_relaxed);
    // (The default form stays one expression, rounded once.)
    const uint64_t catchUpCycles = realtime
        ? leadCycles + static_cast<uint64_t>(std::max(leadSecs, kSnapMarginSecs) * cpuClockHz)
        : static_cast<uint64_t>(2.0 * leadSecs * cpuClockHz);
    if (latest > audioCpuCursor + catchUpCycles) {
        const uint64_t snapTo = latest - leadCycles;
        std::lock_guard<std::mutex> lk(eventMutex);
        // Parity rule (recordToggle): an odd count dropped flips the level, or
        // every later sample is inverted. The same in the two purges below.
        size_t dropped = 0;
        while (!events.empty() && events.front() < snapTo) {
            events.pop_front();
            ++dropped;
        }
        if (dropped & 1u) flipLevel();
        droppedToggles_.fetch_add(dropped, std::memory_order_relaxed);
        cursorMoves_.fetch_add(1, std::memory_order_relaxed);
        audioCpuCursor = snapTo;
        subSampleAccum = 0.0;
    }

    // Events that could fire inside this buffer's window. A MEMBER, not a
    // local: the realtime callback must not malloc/free per buffer.
    std::vector<uint64_t>& windowEvents = windowEvents_;
    windowEvents.clear();
    uint32_t genAtDrain = 0;
    {
        std::lock_guard<std::mutex> lk(eventMutex);
        genAtDrain = queueGen_;
        // Self-heal a front stamped in the FUTURE of the producer's own
        // high-water mark: the consumer is strictly front-ordered, so one such
        // stamp silences every live toggle behind it until the cursor reaches
        // it (~50 s of silence for a stamp a minute ahead). Unreachable in a
        // healthy stream (recordToggle publishes `latestEventCycle` for every
        // event it queues); a reset() racing the push-back
        // (also fenced by `queueGen_` below) or a rewind that rolls the CPU
        // clock back under a full queue produces it. Same parity rule.
        size_t futureDropped = 0;
        while (!events.empty() && events.front() > latest + catchUpCycles) {
            events.pop_front();
            ++futureDropped;
        }
        if (futureDropped & 1u) flipLevel();
        staleDrops_ += futureDropped;
        droppedToggles_.fetch_add(futureDropped, std::memory_order_relaxed);
        // Consumer-ahead re-anchor, the mirror of the forward catch-up: a
        // cursor left AHEAD of the producer by a time jump (rewind, snapshot
        // load) or a resynced worker stall would have the stale purge eat
        // every new toggle (a net parity flip per ~6 ms buffer), leaving
        // clicks or silence. (Not a pause: the mixer
        // does not call this source then, AudioDevice::setSuspended.) The
        // catchUpCycles threshold leaves rounding-stale events (a few cycles)
        // to the cheap purge.
        //
        // The second test is for a worker stall of 100-300 ms (host hiccup,
        // swap, a long WASM frame) that workerLoop RESYNCS rather than catches up: the cursor is then ahead by LESS
        // than catchUpCycles, and with both sides advancing at the same rate
        // the speaker would stay silent until a reset (the Mockingboard's
        // `caughtUp` re-anchor is the same idea). When even the NEWEST toggle
        // is behind the cursor everything queued would be purged anyway, so
        // re-anchoring loses nothing; a rounding straggler with a live stream
        // behind it does not trip this.
        if (!events.empty()
            && (events.front() + catchUpCycles < audioCpuCursor
                || latest < audioCpuCursor)) {
            audioCpuCursor =
                (events.front() > leadCycles) ? events.front() - leadCycles : 0;
            subSampleAccum = 0.0;
            cursorMoves_.fetch_add(1, std::memory_order_relaxed);
        }
        // A real-time host adds the lead's UPKEEP (setRealtimeLead). The
        // lead is the CPU's NOW minus the cursor (noteProducerNow), never a
        // toggle's distance, which in a rest says how short the rest was.
        // Under half its target (resynced worker stalls) or over one and a
        // half times it (the start-up lead, lowered later), the cursor is set
        // back to the target — but only in a SILENCE: no toggle played for
        // kIdleSecs and none due before the cursor's new place. A healthy lead
        // trips neither bound: the cursor free-runs.
        const uint64_t now = producerNow_.load(std::memory_order_relaxed);
        if (realtime && now > audioCpuCursor
            && audioCpuCursor > lastToggleCycle_
                + static_cast<uint64_t>(kIdleSecs * cpuClockHz)) {
            const uint64_t lead = now - audioCpuCursor;
            if (lead < leadCycles / 2 || lead > leadCycles + leadCycles / 2) {
                uint64_t to = now > leadCycles ? now - leadCycles : 0;
                // Never past a toggle that is waiting: it would be purged.
                if (!events.empty() && to > events.front()) to = events.front();
                // Forward only through silence already behind the last
                // toggle played; backward is always silence.
                if (to > audioCpuCursor || events.empty() || events.front() > audioCpuCursor) {
                    audioCpuCursor = to;
                    subSampleAccum = 0.0;
                    cursorMoves_.fetch_add(1, std::memory_order_relaxed);
                }
            }
        }
        const uint64_t windowEndApprox = audioCpuCursor +
            static_cast<uint64_t>(frameCount * cyclesPerSubSample *
                                  kRateMultiplier) + 2;
        // Stale-event purge (stamps behind the cursor), same parity rule.
        size_t dropped = 0;
        while (!events.empty() && events.front() < audioCpuCursor) {
            events.pop_front();
            ++dropped;
        }
        if (dropped & 1u) flipLevel();
        droppedToggles_.fetch_add(dropped, std::memory_order_relaxed);
        while (!events.empty() && events.front() <= windowEndApprox) {
            windowEvents.push_back(events.front());
            events.pop_front();
        }
    }

    const float vol     = volume.load(std::memory_order_relaxed);
    const bool  isMuted = muted.load(std::memory_order_relaxed);
    // The 44.1 kHz DC-block decay, kept in seconds: a fixed 0.995 pole would
    // thin the bass on 96 kHz devices.
    const double dcPole = std::pow(0.995, 44100.0 / sr);
    const bool transistor = transistorDrive_.load(std::memory_order_relaxed);
    size_t evIdx = 0;

    // Emit one output sample after kRateMultiplier complete sub-samples.
    auto emitSample = [&]() -> float {
        // Convolve the 64-sample ring with the sinc kernel, oldest (c=0) to
        // newest (c=63) — [D] MAME spkrdev.cpp:382-398 @ mame0289 (get_filtered_volume).
        // MAME divides by the sum of |ampl| over a rectangular sinc; POM2's
        // Blackman window and signed-sum normalisation are its own
        // (buildSincKernel).
        double filtered = 0.0;
        int i = (composedIdx + 1) & (kFilterLength - 1);
        for (int c = 0; c < kFilterLength; ++c) {
            filtered += composedVolume[i] * ampl[c];
            i = (i + 1) & (kFilterLength - 1);
        }
        filtered /= ampSum;
        // DC blocker with a sample-rate-independent time constant.
        const double tempX = filtered;
        filtered = tempX - dcPrevX + dcPole * dcPrevY;
        // Flush the tail: the rounded recursion locks into a zero-input
        // limit cycle in the subnormal range and never reaches 0, and every
        // x86 operation on a subnormal costs ~100 cycles.
        if (std::fabs(filtered) < 1e-30) filtered = 0.0;
        dcPrevX = tempX;
        dcPrevY = filtered;
        return isMuted ? 0.0f :
            static_cast<float>(filtered * kSquareAmp * vol);
    };

    for (int i = 0; i < frameCount; ++i) {
        for (int sub = 0; sub < kRateMultiplier; ++sub) {
            // Keep the fractional boundary: every convolution slot must hold
            // exactly one complete sub-sample, or a still-open slot modulates
            // the signal into audible alias tones.
            const double end = subSampleAccum + cyclesPerSubSample;
            const uint64_t wholeCycles = static_cast<uint64_t>(end);
            const uint64_t deadline = audioCpuCursor + wholeCycles;
            double position = subSampleAccum;
            double area = 0.0;
            while (evIdx < windowEvents.size()
                   && windowEvents[evIdx] <= deadline) {
                const double edge = std::max(position,
                    windowEvents[evIdx] > audioCpuCursor
                        ? static_cast<double>(windowEvents[evIdx] - audioCpuCursor)
                        : 0.0);
                area += levelArea(edge - position, transistor);
                position = edge;
                flipLevel();
                lastToggleCycle_ = windowEvents[evIdx];
                ++evIdx;
            }
            area += levelArea(end - position, transistor);
            composedIdx = (composedIdx + 1) & (kFilterLength - 1);
            composedVolume[composedIdx] = area / cyclesPerSubSample;
            audioCpuCursor = deadline;
            subSampleAccum = end - static_cast<double>(wholeCycles);
        }
        output[i] = emitSample();
    }

    // Push back any events whose timestamps fell beyond the actual cursor
    // (rare, possible at buffer-end rounding). Keeps ordering best-effort.
    if (evIdx < windowEvents.size()) {
        std::lock_guard<std::mutex> lk(eventMutex);
        // A reset() since the drain lock above bumped the generation: drop our
        // leftovers. After a cold boot the cycle counter restarts near 0, so
        // pre-reset stamps would sit in the far future at the FRONT of a
        // front-ordered consumer — permanent silence, not a glitch.
        if (queueGen_ != genAtDrain) {
            staleDrops_ += windowEvents.size() - evIdx;
            droppedToggles_.fetch_add(windowEvents.size() - evIdx, std::memory_order_relaxed);
            return;
        }
        // Reverse-iterate: push_front of ascending k would reverse the tail,
        // and the consumer relies on front() being the earliest toggle.
        for (size_t k = windowEvents.size(); k-- > evIdx; ) {
            events.push_front(windowEvents[k]);
        }
    }
}
