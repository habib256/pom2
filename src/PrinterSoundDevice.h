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

// PrinterSoundDevice — mechanical noise of a 9-pin dot-matrix printer: the
// head buzz, the carriage-return sweep and the platen motor.
//
// SYNTHESISED when no recording is loaded or selected. The grains are a port of
// the model in mikedaley/web-a2e's `src/js/printer/printer-sound.js` (MIT,
// Shawn Bullock), which ships no audio assets at all. Since 2026-11-05 the
// recorded bank below is the default whenever it is present
// (`printer_sound_recorded`).
//
// ── …and a RECORDED bank beside it (2026-11-05) ───────────────────────────
//
// This comment said until 2026-11-05 that no free ImageWriter sample set
// exists. One does: Scott Lawrence's recordings of a real ImageWriter II
// (github.com/BleuLlama/ImageWriterIISimulator `Sounds/`, CC BY 4.0), shipped
// unmodified in `roms/printer_samples/` with their attribution. When that
// bank is loaded and selected it replaces the grains:
//
//   * the head is one of three carriage LOOPS — draft, standard, NLQ — kept
//     running while strikes arrive and released when they stop, picked by
//     the quality the printer reports (`printQuality`);
//   * a line feed is one of three platen clacks, taken in turn;
//   * a long feed (a form feed) is one of three page-feed takes, by length;
//   * tearing the sheet off and the power switch have their own takes.
//
// The recordings are of an ImageWriter II and nothing else: on an Epson or a
// daisy wheel they are the wrong machine, and the synthesiser stays the
// honest choice there. Which take goes with which event is this file's
// judgement, not the recordist's — [F], settled by nothing but ears.
//
// ── The model, and why it is grains ───────────────────────────────────────
//
// A dot-matrix impact is a short broadband NOISE click, not a tone. [F] The
// head energy near ~900-1000 Hz with a broad skirt to ~5 kHz is web-a2e's
// figure: the paper it cites for it (Backes et al., USENIX Security 2010)
// measured another printer and puts its features above 20 kHz — see the .cpp.
// Settled by: a spectrum of a recorded ImageWriter II. Every voice here is
// bandpassed noise with a wide Q — using
// an oscillator instead is what makes a printer emulation "sing" rather than
// clack.
//
// One GRAIN is scheduled per printed character (11 ms) or line feed (40 ms),
// and the grains are spaced along the audio timeline rather than all starting
// at the instant the event arrived. That spacing is the whole trick: at print
// rate the grains overlap and fuse into the familiar continuous buzz, while a
// lone character is heard as one tick. Density of print therefore drives the
// texture for free.
//
// ── Adapting a Web Audio design to a pull mixer ───────────────────────────
//
// The reference schedules grains on a `AudioContext` timeline. POM2's mixer
// pulls a mono float buffer from `fillAudioBuffer`, so the timeline becomes an
// audio FRAME COUNTER the audio thread advances and the CPU thread reads when
// it stamps a new grain — exactly the arrangement `FloppySoundDevice`
// documents for its step cadence.
//
// The grain cursor is capped `kMaxAheadSeconds` in front of the clock. A dense
// burst (a full-black screen dump) then simply THINS — grains past the window
// are dropped — instead of the cursor running away and leaving the printer
// silent for seconds afterwards. That cap is load-bearing, not a nicety.

#ifndef POM2_PRINTER_SOUND_DEVICE_H
#define POM2_PRINTER_SOUND_DEVICE_H

#include "AudioSource.h"
#include "PrinterSoundSink.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace pom2 {

class PrinterSoundDevice : public AudioSource, public RateAware,
                           public PrinterSoundSink
{
public:
    PrinterSoundDevice();
    ~PrinterSoundDevice() override = default;

    // ── AudioSource / RateAware ───────────────────────────────────────────
    void setSampleRate(uint32_t hz) override;
    void fillAudioBuffer(float* output, int frameCount) override;

    void  setVolume(float v);
    float volume() const { return volume_.load(std::memory_order_relaxed); }
    void  setMuted(bool m) { muted_.store(m, std::memory_order_relaxed); }
    bool  muted() const { return muted_.load(std::memory_order_relaxed); }

    // ── PrinterSoundSink (the CPU thread: PrinterMechanism.h) ────────────
    void strike(int pins) override;
    void carriageReturn(double inches) override;
    void paperFeed(double inches) override;
    void power(bool on) override;
    void printQuality(int tier) override;
    void tearOff() override;
    /// The speed menu's pacing k (PrinterSoundSink.h, HostPacing.h).
    void setHostPacing(double k) override;
    double hostPacing() const { return pacing_.load(std::memory_order_relaxed); }

    /// Scott Lawrence's ImageWriter II recordings, from `dir` (typically
    /// `roms/printer_samples`). True when the three carriage loops and at
    /// least one line-feed take decoded; the other takes are optional and a
    /// missing one is simply silent.
    bool loadRecordedBank(const std::string& dir);
    bool recordedReady() const { return recReady_.load(std::memory_order_acquire); }
    /// Play the recorded bank instead of the grains. The Virtual ][ loop,
    /// when it is selected, still wins — it is the user's explicit choice.
    void setRecorded(bool on);
    bool recorded() const { return useRecorded_.load(std::memory_order_acquire); }
    /// One-shot takes currently sounding (line feed, page feed, tear, power).
    int activeShots() const;

    /// Virtual ][ "Matrix Printer" recording. When `setSampled` is on and
    /// the file decoded, strikes / feeds / returns keep this loop running
    /// instead of scheduling grains. The recording is commercial and lives
    /// only in the local `roms/virtual_ii_sons/` tree.
    bool loadSample(const std::string& wavPath);
    static bool canDecodeSample(const std::string& wavPath);
    bool sampleReady() const { return loopReady_.load(std::memory_order_acquire); }
    void setSampled(bool on);
    bool sampled() const { return useLoop_.load(std::memory_order_acquire); }

    /// Grains currently scheduled or sounding. Exposed for the test, which
    /// has no ears — it is how "a burst thins instead of running away" is
    /// asserted.
    int activeGrains() const;

private:
    /// Direct-form-I biquad. Two per grain (bandpass then highpass), which is
    /// what turns white noise into an impact rather than a hiss.
    /// In DOUBLE: under slow motion a grain is designed at the paced render
    /// rate (4.8e7 Hz at 0.1 %), and at that f/fs rounding a1/a2 to float
    /// put a pole outside the unit circle — the carriage-return high-pass
    /// ran away to inf, and the bus clamp turned that into +1.0 on every
    /// source for the rest of the grain (bug hunt 2026-12-03).
    struct Biquad {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        void  bandpass(double f0, double q, double fs);
        void  highpass(double f0, double fs);
        float run(float xin)
        {
            const double x = xin;
            const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = x;
            y2 = y1; y1 = y;
            return static_cast<float>(y);
        }
    };

    struct Grain {
        uint64_t start = 0;      ///< audio frame it begins on
        uint64_t end   = 0;      ///< and ends on
        Biquad   bp, hp;
        float    peak  = 0.0f;
        float    env   = 0.0f;
        float    attackStep = 0.0f;
        float    decayK = 0.0f;
        /// Explicit phase, NOT `env < peak`. Every grain shape here has an
        /// attack step larger than one decay step, so inferring the phase from
        /// the envelope made it oscillate two frames below the peak forever:
        /// each decay step was undone by the next attack step, and the grain
        /// became a flat-top burst hard-cut at `end` instead of the documented
        /// exponential decay.
        bool     attacking = true;
        bool     active = false;
    };

    /// Ceiling on simultaneous voices. Past this a new grain is dropped —
    /// the same thinning the cursor cap produces, from the other direction.
    static constexpr int kMaxGrains = 48;

    void  schedule(double durSeconds, double freqHz, double q, double hpHz,
                   double peak, double spacingSeconds, double jitterHz);
    void  armLoop(double seconds);
    void  mixLoop(const std::vector<float>& loop, uint32_t loopRate,
                  float* output, int frameCount, uint64_t base, float vol);
    float noise();

    // ── Recorded bank ─────────────────────────────────────────────────────
    struct Take {
        std::vector<float> data;
        uint32_t           rate = 44100;
    };
    static constexpr int kQualities = 3;   ///< 0 standard, 1 draft, 2 NLQ
    static constexpr int kPowerUps  = 6;
    Take recLoop_[kQualities];
    Take recLineFeed_[3];
    Take recPageFeed_[3];                  ///< short, medium, long
    Take recTear_[5];
    Take recPowerSwitch_;
    Take recPowerUp_[kPowerUps];
    std::atomic<bool> recReady_{false};
    std::atomic<bool> useRecorded_{false};
    std::atomic<int>  quality_{1};         ///< draft, the power-on default

    /// A one-shot take being played. Triggered by the printer (the mechanism
    /// on the CPU thread, the panel's buttons) and mixed on the audio thread,
    /// both under `mtx_`.
    struct Shot {
        const Take* take = nullptr;
        double      pos  = 0.0;
        float       gain = 0.0f;
    };
    static constexpr int kMaxShots = 4;
    Shot     shots_[kMaxShots];
    unsigned lineFeedTurn_ = 0, tearTurn_ = 0, powerUpTurn_ = 0;
    uint64_t lastClackFrame_ = 0;
    bool     anyClack_ = false;
    /// Start `take` (if it decoded) on a free voice; the oldest is replaced
    /// when all are busy. Caller holds `mtx_`.
    void fire(const Take& take, float gain);
    void mixShots(float* output, int frameCount, float vol);
    bool recordedActive() const
    {
        return useRecorded_.load(std::memory_order_acquire) &&
               recReady_.load(std::memory_order_acquire) &&
               !useLoop_.load(std::memory_order_acquire);
    }

    std::vector<float> loop_;
    uint32_t           loopRate_ = 44100;
    double             loopPos_  = 0.0;   ///< audio thread only
    float              loopEnv_  = 0.0f;  ///< audio thread only: fade in/out gain
    std::atomic<bool>     loopReady_{false};
    std::atomic<bool>     useLoop_{false};
    std::atomic<uint64_t> loopUntil_{0};

    uint32_t sampleRate_ = 44100;
    /// k, and the rate every timing in here renders at: sampleRate_ / k.
    std::atomic<double> pacing_{1.0};
    uint32_t renderRate() const;

    mutable std::mutex mtx_;          ///< guards the pool and the cursor
    Grain    grains_[kMaxGrains];
    uint64_t nextGrainFrame_ = 0;     ///< the scheduling cursor
    bool     powered_        = true;

    /// Advanced by the audio thread, read by the CPU thread
    /// (PrinterMechanism) when it stamps a
    /// grain. Same pattern as FloppySoundDevice's audioFrameCounter_.
    std::atomic<uint64_t> frameCounter_{0};

    /// Used by BOTH threads — grain jitter when scheduling, and the noise
    /// source when filling — but every use is inside `mtx_`, which is what
    /// makes that safe. Do not "optimise" the lock out of fillAudioBuffer
    /// without giving the audio thread its own generator.
    uint32_t rng_ = 0x1234567u;

    std::atomic<float> volume_{0.35f};
    std::atomic<bool>  muted_{false};
};

} // namespace pom2

#endif // POM2_PRINTER_SOUND_DEVICE_H
