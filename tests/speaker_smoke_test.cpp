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

// Smoke test for SpeakerDevice 1-bit synthesis. Pins the high-level
// behaviour without trying to assert exact sample values (the LP +
// DC-block filters interact non-trivially):
//
//   1. No events  → output is silence (filter settles to 0 within
//                   the buffer length thanks to the DC blocker)
//   2. Toggles at ~1 kHz → buffer has both positive and negative samples
//                          (the square wave is being reconstructed)
//   3. reset() empties the queue and zeroes filter state
//   4. Mute squashes output regardless of incoming events
//   7. Isolated accesses click one time in two on a II / //e, every time on
//      the plain two-level output kept for the //c

#include "SpeakerDevice.h"
#include "CpuClock.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {

constexpr uint32_t kSampleRate = 44100;
constexpr int      kFrameCount = 1024;     // ~23 ms at 44.1 kHz

// Fill `dst` with audio samples; convenience for the cases below.
void runOneBuffer(SpeakerDevice& s, std::vector<float>& dst) {
    dst.assign(kFrameCount, 999.0f);   // sentinel
    s.fillAudioBuffer(dst.data(), kFrameCount);
}

// Drive a square-wave-style toggle pattern at `freqHz` for `seconds`,
// pushing each toggle as a CPU-cycle timestamp starting at `startCycle`.
void driveToggles(SpeakerDevice& s, double freqHz, double seconds,
                  uint64_t startCycle) {
    const double cyclesPerHalfPeriod = POM2_CPU_CLOCK_HZ / (2.0 * freqHz);
    const int totalEdges = static_cast<int>(2.0 * freqHz * seconds);
    for (int i = 0; i < totalEdges; ++i) {
        const uint64_t t = startCycle +
            static_cast<uint64_t>(i * cyclesPerHalfPeriod);
        s.recordToggle(t);
    }
}

} // namespace

int main()
{
    std::vector<float> buf;

    // ── Case 1: silence ──────────────────────────────────────────────────
    {
        SpeakerDevice spk;
        spk.setSampleRate(kSampleRate);
        runOneBuffer(spk, buf);
        // Filter starts at 0; without events, the LP target is the current
        // level which is 0 → output stays at 0. Looser bound than 0.0f to
        // tolerate filter ringing if anyone re-tunes the cutoffs.
        for (int i = 0; i < kFrameCount; ++i) {
            assert(std::fabs(buf[i]) < 0.05f);
        }
    }

    // ── Case 2: ~1 kHz toggles → audible square wave ────────────────────
    {
        SpeakerDevice spk;
        spk.setSampleRate(kSampleRate);
        // Pre-warm the filter by running one silent buffer at cycle 0.
        runOneBuffer(spk, buf);
        // Drive ~50 ms of 1 kHz toggles starting at the current cursor
        // position (which is now ≈ kFrameCount * cyclesPerSample).
        const uint64_t startCycle =
            static_cast<uint64_t>(kFrameCount * POM2_CPU_CLOCK_HZ / kSampleRate);
        driveToggles(spk, 1000.0, 0.05, startCycle);

        // Render enough buffers to consume those toggles (~50 ms ≈ 2 buffers).
        std::vector<float> all;
        for (int b = 0; b < 3; ++b) {
            runOneBuffer(spk, buf);
            all.insert(all.end(), buf.begin(), buf.end());
        }

        // Should see significant amplitude swing — at least one sample
        // above +0.05 AND at least one below -0.05.
        bool sawPos = false, sawNeg = false;
        for (float v : all) {
            if (v >  0.05f) sawPos = true;
            if (v < -0.05f) sawNeg = true;
        }
        assert(sawPos && sawNeg);
    }

    // ── Case 3: reset() clears state ────────────────────────────────────
    {
        SpeakerDevice spk;
        spk.setSampleRate(kSampleRate);
        for (int i = 0; i < 100; ++i) spk.recordToggle(i * 100);
        assert(spk.getQueuedEventCount() > 0);
        spk.reset();
        assert(spk.getQueuedEventCount() == 0);
        runOneBuffer(spk, buf);
        for (int i = 0; i < kFrameCount; ++i) {
            assert(std::fabs(buf[i]) < 0.05f);
        }
    }

    // ── Case 4: muted output ────────────────────────────────────────────
    {
        SpeakerDevice spk;
        spk.setSampleRate(kSampleRate);
        spk.setMuted(true);
        driveToggles(spk, 1000.0, 0.05, 0);
        runOneBuffer(spk, buf);
        for (int i = 0; i < kFrameCount; ++i) {
            assert(buf[i] == 0.0f);
        }
    }

    // ── Case 5: pause/resume — consumer-ahead re-anchor ─────────────────
    // The audio callback keeps running while the machine is paused
    // (Mode::Stopped parks the worker but nothing stops the ma_device), so
    // the reconstruction cursor keeps consuming cycles while the CPU cycle
    // counter freezes. On resume every toggle is stamped far behind the
    // cursor; without the backward re-anchor in fillAudioBuffer the stale
    // purge ate the whole resumed stream (a net parity flip per buffer) and
    // speaker audio stayed clicks/silence for the rest of the session.
    {
        SpeakerDevice spk;
        spk.setSampleRate(kSampleRate);

        // A short burst before the pause, fully consumed.
        driveToggles(spk, 1000.0, 0.02, 0);
        runOneBuffer(spk, buf);
        runOneBuffer(spk, buf);

        // ~2 s pause: ~86 silent callbacks advance the cursor ~2M cycles
        // while the producer's clock is frozen.
        for (int b = 0; b < 86; ++b) runOneBuffer(spk, buf);

        // Resume: the producer continues from its FROZEN cycle counter.
        const uint64_t resumeCycle =
            static_cast<uint64_t>(0.03 * POM2_CPU_CLOCK_HZ);
        driveToggles(spk, 1000.0, 0.10, resumeCycle);

        // the 100 ms re-anchor lead + 100 ms of tone ≈ 0.2 s → give it
        // 12 buffers (~280 ms) and require a real square-wave swing.
        bool sawPos = false, sawNeg = false;
        for (int b = 0; b < 12; ++b) {
            runOneBuffer(spk, buf);
            for (float v : buf) {
                if (v >  0.05f) sawPos = true;
                if (v < -0.05f) sawNeg = true;
            }
        }
        assert(sawPos && sawNeg &&
               "resumed toggles were purged as stale after a pause");
    }

    // ── Case 6: a short worker stall — producer-behind re-anchor ─────────
    // A host hiccup of 100-300 ms parks the CPU worker while the audio
    // callback keeps consuming; `workerLoop` then RESYNCS (it does not catch
    // up once more than 100 ms late), so the cursor stays ahead of the
    // producer's present by less than the 0.2 s the gross consumer-ahead
    // re-anchor (case 5) needs. Every new toggle landed behind the cursor
    // and the stale purge ate it, and since producer and consumer advance
    // at the same rate the speaker stayed silent until a reset (bug hunt
    // 2026-10-06). Steady-state here is produced frame by frame, like the
    // real machine, so the cursor starts with no lead at all — the shape of
    // a first launch, where coldBoot() and start() run back to back.
    {
        SpeakerDevice spk;
        spk.setSampleRate(kSampleRate);
        const double cyclesPerBuffer =
            kFrameCount * POM2_CPU_CLOCK_HZ / static_cast<double>(kSampleRate);
        const double halfPeriod = POM2_CPU_CLOCK_HZ / 2000.0;   // 1 kHz
        double producer = 0.0, nextToggle = 0.0;
        auto produceOneBuffer = [&] {
            const double end = producer + cyclesPerBuffer;
            for (; nextToggle < end; nextToggle += halfPeriod)
                spk.recordToggle(static_cast<uint64_t>(nextToggle));
            producer = end;
        };
        auto swings = [&] {
            bool pos = false, neg = false;
            for (float v : buf) { if (v > 0.05f) pos = true; if (v < -0.05f) neg = true; }
            return pos && neg;
        };

        for (int b = 0; b < 40; ++b) { produceOneBuffer(); runOneBuffer(spk, buf); }
        assert(swings() && "steady tone not reconstructed before the stall");

        // ~140 ms stall: six callbacks consume with the producer frozen.
        for (int b = 0; b < 6; ++b) runOneBuffer(spk, buf);

        // Resume from the frozen producer clock. Allow a few buffers for
        // the re-anchor and the filter to settle, then require the tone to
        // be back AND to stay back.
        for (int b = 0; b < 8; ++b) { produceOneBuffer(); runOneBuffer(spk, buf); }
        int audible = 0;
        for (int b = 0; b < 20; ++b) {
            produceOneBuffer(); runOneBuffer(spk, buf);
            if (swings()) ++audible;
        }
        std::printf("Speaker smoke: case 6 — %d/20 buffers audible after a "
                    "140 ms stall\n", audible);
        assert(audible >= 18 &&
               "speaker stayed silent after a sub-0.2 s worker stall");
    }

    // ── Case 7: the amplifier lets go after a rising edge ───────────────
    // [A] Kennaway, KansasFest 2022 slides 11-12, scope on a //e: held about
    // 30 ms, relaxed about 100 ms after the access, and the next access then
    // "Does not click". [B] the same capacitor-coupled MPSA13 on a II+.
    {
        // Peak heard after each of four accesses 300 ms apart.
        auto peaks = [](bool transistor) {
            SpeakerDevice spk;
            spk.setSampleRate(kSampleRate);
            spk.setTransistorDrive(transistor);
            std::vector<float> one(1);
            const double perSample = POM2_CPU_CLOCK_HZ / static_cast<double>(kSampleRate);
            const int gap = kSampleRate * 3 / 10;
            const int at = kSampleRate / 100;
            std::vector<float> out(4, 0.0f);
            for (int k = 0; k < 4; ++k)
                for (int i = 0; i < gap; ++i) {
                    if (i == 0)
                        spk.recordToggle(static_cast<uint64_t>((k * gap + at) * perSample));
                    spk.fillAudioBuffer(one.data(), 1);
                    out[k] = std::max(out[k], std::fabs(one[0]));
                }
            return out;
        };
        const auto ii = peaks(true), iic = peaks(false);
        std::printf("Speaker smoke: case 7 — transistor %.3f %.3f %.3f %.3f, "
                    "two-level %.3f %.3f %.3f %.3f\n",
                    ii[0], ii[1], ii[2], ii[3], iic[0], iic[1], iic[2], iic[3]);
        assert(ii[0] > 0.3f && ii[2] > 0.3f && "a rising edge must click");
        assert(ii[1] < 0.02f && ii[3] < 0.02f && "a late falling edge must be silent");
        for (float p : iic) assert(p > 0.3f && "the //c output clicks both ways");
    }

    // Case 8: 50-cycle pulses every 2000 cycles sound in either polarity, which no
    // program can choose. The low half recharges the driver's capacitor (computed
    // from Apple's drawing; it was 29 dB down one time in two, 2026-12-30).
    {
        float level[2] = {};
        for (int phase = 0; phase < 2; ++phase) {
            SpeakerDevice s;
            uint64_t c = 1000;
            if (phase) s.recordToggle(c);
            c += 100;
            double sum = 0.0;
            for (int block = 0; block < 60; ++block) {
                for (int k = 0; k < 10; ++k, c += 2000) { s.recordToggle(c); s.recordToggle(c + 50); }
                float out[863];
                s.fillAudioBuffer(out, 863);
                if (block >= 40) for (float v : out) sum += double(v) * v;
            }
            level[phase] = static_cast<float>(std::sqrt(sum));
        }
        std::printf("Speaker smoke: case 8 — narrow pulses %.3f / %.3f\n", level[0], level[1]);
        assert(level[1] > level[0] * 0.5f && "one polarity of a narrow pulse must not vanish");
    }

    std::printf("Speaker smoke: OK (silence, square synth, reset, mute, "
                "pause/resume, short stall)\n");
    return 0;
}
