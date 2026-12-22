// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
// Signal-level checks for alias rejection and sample-rate-independent bass.
#include "SpeakerDevice.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {
std::vector<float> render(uint32_t sampleRate, double frequency, int chunk = 256)
{
    SpeakerDevice speaker;
    speaker.setSampleRate(sampleRate);
    // Stay below the catch-up threshold and queue capacity, so this probes
    // reconstruction rather than queue recovery.
    constexpr double seconds = 0.1;
    for (int edge = 0; edge < static_cast<int>(2 * frequency * seconds); ++edge)
        speaker.recordToggle(static_cast<uint64_t>(
            static_cast<double>(edge) * POM2_CPU_CLOCK_HZ / (2 * frequency)));
    std::vector<float> samples(static_cast<size_t>(sampleRate * seconds));
    for (int offset = 0; offset < static_cast<int>(samples.size()); offset += chunk)
        speaker.fillAudioBuffer(samples.data() + offset,
            std::min(chunk, static_cast<int>(samples.size()) - offset));
    return samples;
}

double rms(const std::vector<float>& samples)
{
    double energy = 0;
    for (size_t i = samples.size() / 2; i < samples.size(); ++i) {
        assert(std::isfinite(samples[i]));
        energy += samples[i] * samples[i];
    }
    return std::sqrt(energy / (samples.size() - samples.size() / 2));
}

double amplitudeAt(const std::vector<float>& samples, uint32_t rate, double frequency)
{
    constexpr double tau = 6.283185307179586;
    const std::size_t first = rate / 50;
    const std::size_t end = samples.size() - first;
    double inPhase = 0, quadrature = 0;
    for (std::size_t i = first; i < end; ++i) {
        const double phase = tau * frequency * i / rate;
        inPhase += samples[i] * std::cos(phase);
        quadrature += samples[i] * std::sin(phase);
    }
    return 2 * std::hypot(inPhase, quadrature) / (end - first);
}

void testPwmMusic()
{
    // Same class of signal as Archon: software toggles $C030 with a fast
    // carrier, varying its duty cycle to encode an audible tone.
    constexpr uint32_t rate = 48000;
    constexpr double seconds = 0.1, tone = 500.0;
    constexpr unsigned period = 72;
    constexpr double tau = 6.283185307179586;
    const double carrier = POM2_CPU_CLOCK_HZ / period;
    SpeakerDevice speaker;
    speaker.setSampleRate(rate);
    for (uint64_t cycle = 0; cycle + period < POM2_CPU_CLOCK_HZ * seconds; cycle += period) {
        const auto high = static_cast<uint64_t>(std::lround(period *
            (0.50 + 0.30 * std::sin(tau * tone * cycle / POM2_CPU_CLOCK_HZ))));
        speaker.recordToggle(cycle);
        speaker.recordToggle(cycle + high);
    }
    std::vector<float> samples(static_cast<std::size_t>(rate * seconds));
    for (std::size_t off = 0; off < samples.size(); off += 127)
        speaker.fillAudioBuffer(samples.data() + off,
            static_cast<int>(std::min<std::size_t>(127, samples.size() - off)));
    const double audible = amplitudeAt(samples, rate, tone);
    const double residual = amplitudeAt(samples, rate, carrier);
    std::printf("PWM: %.0f Hz tone %.6f, %.0f Hz carrier %.6f\n", tone, audible, carrier, residual);
    assert(audible > 0.10 && audible < 0.15);
    assert(residual < audible * 0.5);
}

// After a sound, a constant level: the DC blocker's state must reach exactly
// zero. Its rounded recursion used to settle into a limit cycle in the
// subnormal range (a state of ~5e-322 for ever), and every x86 operation on
// a subnormal costs ~100 cycles (bug hunt 2026-12-22). Producer and consumer
// advance together, as on the desktop, so no catch-up purge is involved.
void testDcBlockerTailFlushed()
{
    constexpr uint32_t rate = 48000;
    constexpr int chunk = 256;
    constexpr double burstSec = 1.0, totalSec = 61.0, freq = 1000.0;
    SpeakerDevice speaker;
    speaker.setSampleRate(rate);
    const int edges = static_cast<int>(2 * freq * burstSec) + 1;   // odd: ends HIGH
    int next = 0;
    std::vector<float> out(chunk);
    std::size_t subnormal = 0;
    const auto total = static_cast<std::size_t>(rate * totalSec);
    for (std::size_t done = 0; done < total; done += chunk) {
        // Queue the toggles due within the next 50 ms of emulated time.
        const double horizon = (static_cast<double>(done) / rate + 0.05) * POM2_CPU_CLOCK_HZ;
        while (next < edges) {
            const double at = next * POM2_CPU_CLOCK_HZ / (2 * freq);
            if (at >= horizon) break;
            speaker.recordToggle(static_cast<uint64_t>(at));
            ++next;
        }
        speaker.fillAudioBuffer(out.data(), chunk);
        for (float s : out)
            if (std::fpclassify(s) == FP_SUBNORMAL) ++subnormal;
    }
    // appendSdkState: cursor, latest, base cycle, base stock, ratio,
    // accumulator, dcPrevX, dcPrevY — eight little-endian 64-bit words.
    std::vector<uint8_t> state;
    speaker.appendSdkState(state);
    uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) bits |= static_cast<uint64_t>(state[56 + i]) << (8 * i);
    double dcY = 0;
    std::memcpy(&dcY, &bits, sizeof dcY);
    std::printf("DC blocker after 60 s of a constant level: state %g, %zu subnormal samples\n",
                dcY, subnormal);
    assert(next == edges);
    assert(dcY == 0.0 && "the DC blocker's state stayed in the subnormal range");
    assert(subnormal == 0 && "an output sample was subnormal");
}
}

int main()
{
    testPwmMusic();
    testDcBlockerTailFlushed();
    for (uint32_t rate : {44100u, 48000u, 96000u}) {
        const double tone = rms(render(rate, 1000));
        // A square wave above host Nyquist must not fold into a loud audible
        // tone. Use an integer CPU half-period to separate reconstruction
        // artifacts from timing quantisation in the program producing edges.
        const double halfPeriod = std::floor(POM2_CPU_CLOCK_HZ / (1.25 * rate));
        const double alias = rms(render(rate, POM2_CPU_CLOCK_HZ / (2.0 * halfPeriod)));
        std::printf("%u Hz: tone %.6f, ultrasonic alias %.6f (%.2f dB)\n",
                    rate, tone, alias, 20 * std::log10(alias / tone));
        assert(tone > 0.17 && tone < 0.23);
        assert(alias / tone < 0.002);
    }

    const double bass = rms(render(44100, 80));
    for (uint32_t rate : {48000u, 96000u}) {
        const double actual = rms(render(rate, 80));
        std::printf("%u Hz: bass %.6f (44.1 kHz reference %.6f)\n",
                    rate, actual, bass);
        assert(std::abs(actual / bass - 1) < 0.02);
    }

    // Callback size must not introduce clicks or change the signal.
    const auto small = render(48000, 4300, 17);
    const auto large = render(48000, 4300, 1024);
    assert(small.size() == large.size());
    for (size_t i = 0; i < small.size(); ++i)
        assert(std::abs(small[i] - large[i]) < 1e-6f);
    // An accelerator's clock change between MAKING the sound and PLAYING it
    // (a //c+ Zip slow window opening on the speaker access): toggles made
    // at 4 MHz must still play at the pitch they were made at. Stamped in
    // CPU cycles and converted with the clock in force at playback, this
    // 1 kHz tone came out at 250 Hz (bug hunt 2026-10-23).
    {
        SpeakerDevice speaker;
        speaker.setSampleRate(48000);
        const double stock = POM2_CPU_CLOCK_HZ, fast = 4.0 * POM2_CPU_CLOCK_HZ;
        speaker.setCpuClockAt(0, fast, stock);
        constexpr double seconds = 0.08, freq = 1000.0;
        uint64_t cycle = 0;
        for (int edge = 0; edge < static_cast<int>(2 * freq * seconds); ++edge) {
            cycle = static_cast<uint64_t>(edge * fast / (2 * freq));
            speaker.recordToggle(cycle);
        }
        speaker.setCpuClockAt(cycle, stock, stock);   // the slow window opens
        std::vector<float> out(static_cast<size_t>(48000 * seconds));
        for (size_t off = 0; off < out.size(); off += 256)
            speaker.fillAudioBuffer(out.data() + off,
                static_cast<int>(std::min<size_t>(256, out.size() - off)));
        int rising = 0;
        for (size_t i = out.size() / 4 + 1; i < out.size() * 3 / 4; ++i)
            if (out[i - 1] < 0.0f && out[i] >= 0.0f) ++rising;
        const double measured = rising / (seconds / 2);
        std::printf("tone made at 4 MHz, played after a slow-down: %.0f Hz\n", measured);
        assert(std::abs(measured / freq - 1.0) < 0.1 &&
               "a clock change between making and playing shifted the pitch");
    }
    std::puts("Speaker audio quality: OK");
}
