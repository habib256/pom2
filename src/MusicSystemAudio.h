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

// MusicSystemAudio — the output stage of the Mountain Computer MusicSystem
// (MountainMusicSystem.h): the two summed channels, one stereo frame every 32
// slot-bus cycles, replayed on the audio thread at their stamps.
//
//  * [B] MusicSystem Operating Manual p. IX-10: each channel is the sum of
//    eight oscillators, then a filter against aliasing, then the buffer the
//    overall volume controls. Appendix F gives "the practical limitation of
//    the board" as 13 kHz.
//  * [F] The filter's order and shape: the two schematics are off line (dead
//    links at applefritter.com, 2026-12-30). A photo of card 1 (Apple II
//    Documentation Project) shows four TL072 dual op-amps at the output edge,
//    room for a steeper filter than this one. Taken as a second-order
//    Butterworth at 13 kHz. Settled by: either schematic, or a sweep of a
//    sine table recorded from a card.
//  * [F] The absolute level. Eight oscillators at full amplitude and volume
//    are 1.0 here, so no program can clip the channel.
//
// The cursor rules are Dac8Audio's: trail the producer by a tenth of a
// second, snap when the producer jumped.

#ifndef POM2_MUSIC_SYSTEM_AUDIO_H
#define POM2_MUSIC_SYSTEM_AUDIO_H

#include "AudioSource.h"
#include "AyEventRing.h"
#include "AyPsgSynth.h"
#include "CpuClock.h"

#include <atomic>
#include <cstdint>
#include <mutex>

namespace pom2 {

class MusicSystemAudio : public AudioSource, public RateAware
{
public:
    static constexpr double kFilterHz = 13000.0;

    void fillAudioBuffer(float* output, int frameCount) override;
    bool fillAudioBufferStereo(float* left, float* right, int frameCount) override;
    void setSampleRate(uint32_t hz) override;

    /// CPU side: both channels hold `left` / `right` from bus cycle `stamp`.
    void push(uint64_t stamp, float left, float right);
    /// The stream is discontinuous (a restore, power): drop what is queued.
    void restart();
    /// Bus cycles per HOST second (the standard's clock times the pacing).
    void setReplayHz(double hz);

    void  setVolume(float v) { volume_.store(v, std::memory_order_relaxed); }
    float getVolume() const  { return volume_.load(std::memory_order_relaxed); }
    void  setMuted(bool m)   { muted_.store(m, std::memory_order_relaxed); }
    bool  isMuted() const    { return muted_.load(std::memory_order_relaxed); }
    /// Tests: the bare steps, with neither the filter nor the DC blocker.
    void  setFiltered(bool on) { filtered_.store(on, std::memory_order_relaxed); }

private:
    struct Frame {
        uint64_t stamp = 0;
        float    left  = 0.0f;
        float    right = 0.0f;
    };
    /// One second of frames is 31 960; the lead is a tenth of that.
    static constexpr std::size_t kMaxFrames = 16384;
    static constexpr double      kLeadSecs  = 0.10;

    struct LowPass {   // RBJ second-order section, Q = 1/sqrt(2)
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        double z1[2] = {}, z2[2] = {};
        void  setRate(double sampleRate);
        float process(int channel, double in);
        void  clear();
    };

    mutable std::mutex    mutex_;
    AyEventRing<Frame>    queue_{kMaxFrames};      // guarded by mutex_
    uint32_t              gen_ = 0;                // guarded by mutex_
    std::atomic<uint64_t> latest_{0};
    std::atomic<double>   replayHz_{static_cast<double>(POM2_CPU_CLOCK_HZ)};
    std::atomic<uint32_t> sampleRate_{kAudioSampleRate};
    std::atomic<float>    volume_{1.0f};
    std::atomic<bool>     muted_{false};
    std::atomic<bool>     filtered_{true};

    // Audio thread only.
    AyEventRing<Frame> pending_{2 * kMaxFrames};
    uint32_t           seenGen_  = 0;
    uint32_t           rateSet_  = 0;
    uint64_t           cursor_   = 0;
    double             frac_     = 0.0;
    bool               anchored_ = false;
    float              heldL_ = 0.0f, heldR_ = 0.0f;
    LowPass            lowPass_;
    ay::DcBlocker      dcL_, dcR_;
};

} // namespace pom2

#endif // POM2_MUSIC_SYSTEM_AUDIO_H
