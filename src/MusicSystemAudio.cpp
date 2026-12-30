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

#include "MusicSystemAudio.h"

#include <algorithm>
#include <cmath>

namespace pom2 {

void MusicSystemAudio::LowPass::setRate(double sampleRate)
{
    const double pi = 3.14159265358979323846;
    const double f  = std::min(kFilterHz, 0.45 * sampleRate);
    const double w  = 2.0 * pi * f / sampleRate;
    const double alpha = std::sin(w) / std::sqrt(2.0);   // Q = 1/sqrt(2)
    const double a0 = 1.0 + alpha;
    b0 = (1.0 - std::cos(w)) * 0.5 / a0;
    b1 = 2.0 * b0;
    b2 = b0;
    a1 = -2.0 * std::cos(w) / a0;
    a2 = (1.0 - alpha) / a0;
}

float MusicSystemAudio::LowPass::process(int c, double in)
{
    const double out = b0 * in + z1[c];
    z1[c] = b1 * in - a1 * out + z2[c];
    z2[c] = b2 * in - a2 * out;
    return static_cast<float>(out);
}

void MusicSystemAudio::LowPass::clear()
{
    z1[0] = z1[1] = z2[0] = z2[1] = 0.0;
}

void MusicSystemAudio::setSampleRate(uint32_t hz)
{
    if (hz > 0) sampleRate_.store(hz, std::memory_order_relaxed);
}

void MusicSystemAudio::setReplayHz(double hz)
{
    if (hz > 0.0) replayHz_.store(hz, std::memory_order_relaxed);
}

void MusicSystemAudio::push(uint64_t stamp, float left, float right)
{
    std::lock_guard<std::mutex> lk(mutex_);
    queue_.push_back({stamp, left, right});
    latest_.store(stamp, std::memory_order_relaxed);
}

void MusicSystemAudio::restart()
{
    std::lock_guard<std::mutex> lk(mutex_);
    queue_.clear();
    ++gen_;
}

bool MusicSystemAudio::fillAudioBufferStereo(float* left, float* right, int frameCount)
{
    const uint32_t sr     = sampleRate_.load(std::memory_order_relaxed);
    const double   hz     = replayHz_.load(std::memory_order_relaxed);
    const double   cps    = hz / static_cast<double>(sr);        // bus cycles a sample
    // Bounded by what the ring holds: above x10 pacing a tenth of a host second is
    // more frames than that, and the output stood still (bug hunt 2026-12-30).
    const uint64_t lead   = static_cast<uint64_t>(std::min(kLeadSecs * hz, 0.75 * kMaxFrames * 32.0));
    uint64_t latest = 0;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (seenGen_ != gen_) {
            seenGen_ = gen_;
            pending_.clear();
            anchored_ = false;
            heldL_ = heldR_ = 0.0f;
            lowPass_.clear();
        }
        pending_.appendAndClear(queue_);
        latest = latest_.load(std::memory_order_relaxed);
    }
    if (rateSet_ != sr) {
        rateSet_ = sr;
        lowPass_.setRate(static_cast<double>(sr));
        dcL_.setRate(sr);
        dcR_.setRate(sr);
    }

    if (!pending_.empty() &&
        (!anchored_ || latest > cursor_ + 2 * lead || latest < cursor_)) {
        const uint64_t base = (latest > cursor_ + 2 * lead) ? latest : pending_.front().stamp;
        cursor_ = base > lead ? base - lead : 0;
        frac_ = 0.0;
        anchored_ = true;
    }
    while (!pending_.empty() && pending_.front().stamp < cursor_) {
        heldL_ = pending_.front().left;
        heldR_ = pending_.front().right;
        pending_.pop_front();
    }

    const float vol = muted_.load(std::memory_order_relaxed)
                          ? 0.0f : volume_.load(std::memory_order_relaxed);
    const bool filtered = filtered_.load(std::memory_order_relaxed);
    for (int i = 0; i < frameCount; ++i) {
        // The mean of the held steps over the sample: a box, so a step that
        // falls inside a sample is not rounded to its edge.
        const double end = frac_ + cps;
        double pos = frac_, sumL = 0.0, sumR = 0.0;
        while (!pending_.empty() &&
               static_cast<double>(pending_.front().stamp - cursor_) < end) {
            const double at = std::max(pos, static_cast<double>(pending_.front().stamp - cursor_));
            sumL += heldL_ * (at - pos);
            sumR += heldR_ * (at - pos);
            heldL_ = pending_.front().left;
            heldR_ = pending_.front().right;
            pending_.pop_front();
            pos = at;
        }
        double l = (sumL + heldL_ * (end - pos)) / cps;
        double r = (sumR + heldR_ * (end - pos)) / cps;
        if (filtered) {
            l = dcL_.process(lowPass_.process(0, l));
            r = dcR_.process(lowPass_.process(1, r));
        }
        left[i]  = static_cast<float>(l) * vol;
        right[i] = static_cast<float>(r) * vol;
        const uint64_t whole = static_cast<uint64_t>(end);
        cursor_ += whole;
        frac_ = end - static_cast<double>(whole);
    }
    return true;
}

void MusicSystemAudio::fillAudioBuffer(float* output, int frameCount)
{
    constexpr int kChunk = 256;
    float l[kChunk], r[kChunk];
    for (int done = 0; done < frameCount; ) {
        const int n = std::min(kChunk, frameCount - done);
        fillAudioBufferStereo(l, r, n);
        for (int k = 0; k < n; ++k) output[done + k] = 0.5f * (l[k] + r[k]);
        done += n;
    }
}

} // namespace pom2
