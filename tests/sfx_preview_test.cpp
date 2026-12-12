// POM2 — GPL-3.0-or-later
// sfx_preview — the beeper editor's preview source (SfxPreviewAudio.h): it sounds
// while the CPU is stopped, and its pitch is the one the routine will make.

#include "AudioMix.h"
#include "SfxPreviewAudio.h"

#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <utility>
#include <vector>

int main()
{
    // Whole-sample edges made a 137-cycle half period last up to a fifth too
    // long: the part of a sample a half-cycle overran is owed to the next.
    for (const uint32_t rate : {44100u, 48000u})
        for (const uint32_t cycles : {33u, 97u, 137u, 331u}) {
            SfxPreviewAudio audio;
            audio.setSampleRate(rate);
            std::vector<std::pair<uint32_t, bool>> pulses;
            for (int i = 0; i < 400; ++i) pulses.emplace_back(cycles, i % 2 == 0);
            const double clock = 1015625.0;
            audio.play(pulses, clock);
            int samples = 0;
            for (float one = 0.0f;; ++samples) {
                audio.fillAudioBuffer(&one, 1);
                if (std::fabs(one) < 0.2f) break;       // easing to silence: the cue is over
            }
            const double expected = 400.0 * cycles * rate / clock;
            if (std::fabs(samples - expected) > 1.5) {
                std::printf("FAIL %u Hz, %u cycles: %d samples, %.1f expected\n",
                            rate, cycles, samples, expected);
                return 1;
            }
        }

    // The mixer with the machine stopped.
    SfxPreviewAudio audio;
    audio.setSampleRate(48000);
    audio.play({{100000, true}}, 1015625.0);
    pom2::MixBusState bus;
    pom2::MixParams params;
    params.sampleRate = 48000;
    params.suspended = true;
    float stereo[512] = {};
    float peak = 0.0f;
    for (int i = 0; i < 8; ++i) {
        pom2::mixSourcesInto(stereo, 256, std::vector<AudioSource*>{&audio}, params, bus);
        for (const float v : stereo) peak = std::max(peak, std::fabs(v));
    }
    assert(peak > 0.01f && "the preview sounds while the CPU is stopped");
    std::puts("sfx_preview: OK");
    return 0;
}
