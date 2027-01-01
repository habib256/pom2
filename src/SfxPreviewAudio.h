// POM2 — GPL-3.0-or-later
// SfxPreviewAudio — the audio source the beeper SFX editor is heard through
// (Pom2SfxHost.h): a square wave built from (CPU cycles, level) pulses.
#ifndef POM2_SFX_PREVIEW_AUDIO_H
#define POM2_SFX_PREVIEW_AUDIO_H

#include "AudioSource.h"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

/// The preview's audio source: pulses in, mono samples out.
class SfxPreviewAudio final : public AudioSource, public RateAware
{
public:
    /// Replace whatever is playing with `pulses` ((CPU cycles, level) pairs)
    /// played at `cpuClockHz`.
    void play(const std::vector<std::pair<uint32_t, bool>>& pulses, double cpuClockHz)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        segments_.clear();
        next_ = 0;
        if (cpuClockHz <= 0.0) return;
        const double samplesPerCycle = sampleRate_ / cpuClockHz;
        for (const auto& pulse : pulses)
            if (pulse.first) segments_.emplace_back(pulse.first * samplesPerCycle, pulse.second);
    }

    void stop()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        segments_.clear();
        next_ = 0;
    }

    void setSampleRate(uint32_t hz) override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (hz) sampleRate_ = static_cast<double>(hz);
    }

    /// A tool, not a device of the machine: heard while the CPU is stopped.
    bool playsWhileCpuStopped() const override { return true; }

    void fillAudioBuffer(float* output, int frameCount) override
    {
        // try_lock: the audio callback never waits on the UI thread. A missed
        // buffer (the UI is queueing a sound right now) is 6 ms of the
        // previous level easing to silence.
        std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
        for (int i = 0; i < frameCount; ++i) {
            if (lock.owns_lock()) {
                // A finished half-cycle hands the part of a sample it overran
                // to the next one; dropped, every edge would fall on a whole
                // sample and a high cue play up to four semitones flat.
                while (next_ < segments_.size() && segments_[next_].first <= 0.0) {
                    const double owed = segments_[next_].first;
                    if (++next_ < segments_.size()) segments_[next_].first += owed;
                }
                if (next_ < segments_.size()) {
                    segments_[next_].first -= 1.0;
                    // A square wave: no easing between its edges.
                    output[i] = level_ = segments_[next_].second ? kAmplitude : -kAmplitude;
                    continue;
                }
            }
            level_ -= level_ * 0.02f;      // idle: ease to zero, no click at the end
            output[i] = level_;
        }
    }

private:
    // The speaker's level in the mix, a little under the real beeper's so a
    // preview over a running game does not jump out.
    static constexpr float kAmplitude = 0.20f;

    std::mutex mutex_;                               // UI thread ⇄ audio callback
    // (samples left, level), walked by `next_`: the callback frees nothing.
    std::vector<std::pair<double, bool>> segments_;
    std::size_t next_ = 0;
    double sampleRate_ = 44100.0;
    float  level_ = 0.0f;
};

#endif // POM2_SFX_PREVIEW_AUDIO_H
