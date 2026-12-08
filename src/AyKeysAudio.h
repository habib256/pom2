// POM2 — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#pragma once

#include "AudioSource.h"
#include "aykeys/AyKeysEngine.h"

#include <algorithm>

/// The AY Keyboard's audio source: a native stereo source (a two-chip tune
/// sits left / right as on a Mockingboard), rendered by the engine.
class AyKeysAudio final : public AudioSource, public RateAware
{
public:
    aykeys::AyKeysEngine& engine() { return engine_; }

    void fillAudioBuffer(float* output, int frameCount) override;
    bool fillAudioBufferStereo(float* left, float* right, int frameCount) override;
    bool playsWhileCpuStopped() const override { return true; }
    void setSampleRate(uint32_t hz) override { engine_.setSampleRate(hz); }

private:
    aykeys::AyKeysEngine engine_;
};

inline void AyKeysAudio::fillAudioBuffer(float* output, int frameCount)
{
    // The mono path (a mixer that does not take the stereo one): render in
    // stack-sized pieces and fold, so the audio thread never allocates.
    constexpr int kChunk = 256;
    float l[kChunk], r[kChunk];
    for (int done = 0; done < frameCount;) {
        const int n = std::min(kChunk, frameCount - done);
        engine_.render(l, r, n);
        for (int i = 0; i < n; ++i) output[done + i] = 0.5f * (l[i] + r[i]);
        done += n;
    }
}

inline bool AyKeysAudio::fillAudioBufferStereo(float* left, float* right, int frameCount)
{
    engine_.render(left, right, frameCount);
    return true;
}
