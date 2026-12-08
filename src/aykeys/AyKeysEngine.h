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

// AyKeysEngine — the AY Keyboard's sound: three PRIVATE AY-3-8910s (two for
// a tune, one for the keyboard) synthesised by POM2's own audio-thread core,
// AyPsgSynth.h — the code the Mockingboard card renders through, so a note
// here sounds exactly as it does there — and a player that walks a tune's
// AyTimeline in AUDIO SAMPLES.
//
// It touches no emulated machine: it works with no card plugged, on a //c,
// with the machine paused, in the browser. AyPsgSynth.h is the one POM2
// header it includes; it is self-contained (Ay3_8910.h and ByteIO.h behind
// it, the standard library behind those).
//
// ─── Time ────────────────────────────────────────────────────────────────
//
// Not emulated time. A tune advances by the audio device's samples: event
// k plays at sample floor((tick_k - passStart) * rate / tickRate), computed
// from the absolute tick every time, so nothing accumulates and nothing
// drifts, whatever the emulator's speed (or whether it runs at all).
//
// ─── Threads: what crosses, and how ──────────────────────────────────────
//
//   UI thread -> audio thread: COMMANDS, through a single-producer /
//     single-consumer ring of plain structs (acquire/release on its two
//     indices; no lock, no allocation on the audio side). The audio thread
//     drains it at the top of every buffer. Every UI-side method below must
//     be called from ONE thread (the UI's) — that is the "single producer".
//   UI thread -> audio thread: TUNES. A tune is an immutable AyTimeline the
//     UI thread built and OWNS. The command carries a raw pointer and a
//     generation number; the audio thread only reads through it. The UI
//     frees a tune only after the audio thread has acknowledged a LATER
//     generation (`ackGen_`, release/acquire) — commands are drained in
//     order, so from then on the audio thread can no longer reach it. A tune
//     is therefore never freed on the audio thread, nor under its feet.
//   audio thread -> UI thread: STATUS, as relaxed atomics, one per value:
//     playing / ended flags, the tick reached, and the 3 x 14 registers each
//     chip holds. A UI frame may read the registers of two adjacent tune
//     frames mixed (no snapshot lock): display only, and gone the next frame.
//   any thread -> audio thread: the device rate (`setSampleRate`), one
//     atomic, read at the top of each buffer.
// Nothing else is shared. The synth state (counters, envelope, DC filters)
// is the audio thread's alone.

#ifndef AYKEYS_AY_KEYS_ENGINE_H
#define AYKEYS_AY_KEYS_ENGINE_H

#include "AyPsgSynth.h"
#include "aykeys/AyTimeline.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace aykeys {

/// Lock-free single-producer / single-consumer ring of trivially copyable
/// values. One slot stays empty to tell full from empty.
template <typename T, std::size_t N>
class SpscRing {
public:
    bool push(const T& v)
    {
        const std::size_t h = head_.load(std::memory_order_relaxed);
        const std::size_t next = (h + 1) % N;
        if (next == tail_.load(std::memory_order_acquire)) return false;   // full
        buf_[h] = v;
        head_.store(next, std::memory_order_release);
        return true;
    }
    bool pop(T& v)
    {
        const std::size_t t = tail_.load(std::memory_order_relaxed);
        if (t == head_.load(std::memory_order_acquire)) return false;      // empty
        v = buf_[t];
        tail_.store((t + 1) % N, std::memory_order_release);
        return true;
    }

private:
    std::array<T, N> buf_{};
    std::atomic<std::size_t> head_{0};
    std::atomic<std::size_t> tail_{0};
};

class AyKeysEngine {
public:
    enum class Chip { TuneA = 0, TuneB = 1, Keys = 2 };

    /// What the UI reads back each frame.
    struct Status {
        bool     playing = false;
        bool     ended   = false;      // ran to the end with loop off
        uint32_t tick    = 0;          // position in the tune's ticks
        uint32_t gen     = 0;          // which loaded tune the above is about
        uint8_t  regs[3][14] = {};     // as each chip receives them
    };

    AyKeysEngine();

    // ── UI thread ───────────────────────────────────────────────────────
    /// Replace the tune (nullptr: none). Playback stops at the start. False
    /// when the command ring is full (no audio callback is draining it).
    bool loadTune(std::unique_ptr<AyTimeline> tune);
    /// The tune last handed to loadTune (what the UI shows), or nullptr.
    const AyTimeline* tune() const { return owned_.empty() ? nullptr : owned_.back().second.get(); }
    uint32_t tuneGen() const { return owned_.empty() ? 0 : owned_.back().first; }

    void play();
    void pause();
    void stop();                       // back to the start, silent
    bool seek(uint32_t tick);           // keep playing or paused at the new position
    void setLoop(bool loop);
    void setVoicing(pom2::ay::Voicing v);
    /// The clock the three chips run at (the window's target: Spectrum,
    /// Atari ST or Mockingboard). With `rescaleTune`, the tune's tone, noise
    /// and envelope periods are re-expressed from its own clock to this one
    /// (AyKeysVoice.h, "Rescaling between clocks") — and passed through byte
    /// for byte when the two are equal; without, the registers are played as
    /// written whatever the clock (the pitch then follows the chip's clock).
    void setClock(double chipClockHz, bool rescaleTune);
    /// A store to the keyboard's chip. R13 restarts the envelope.
    void keyWrite(uint8_t reg, uint8_t val);
    /// Free the tunes the audio thread has let go of. Call once a UI frame.
    void collectGarbage();
    Status status() const;

    // ── any thread ──────────────────────────────────────────────────────
    void setSampleRate(uint32_t hz);

    // ── audio thread ────────────────────────────────────────────────────
    /// Render `frames` stereo samples. Tune chip A goes left and B right when
    /// the tune has two (a Mockingboard's AY1 / AY2 wiring, AyPsgSynth.h
    /// DcBlocker); a one-chip tune and the keyboard sit in the centre.
    void render(float* left, float* right, int frames);

    /// The pre-mix gain the Mockingboard card applies by default
    /// (Mockingboard.cpp, `volume { 0.35f }`), so both play at one level.
    static constexpr float kOutputGain = 0.35f;

private:
    enum class Op : uint8_t { Load, Play, Pause, Stop, Seek, Loop, Voicing, Clock, KeyWrite };
    using RegisterImage = std::array<std::array<uint8_t, 16>, 2>;
    static constexpr std::size_t kSeekStride = 1024;
    struct Command {
        Op       op = Op::Play;
        uint8_t  a = 0, b = 0;
        uint32_t gen = 0;
        double   d = 0.0;
        const AyTimeline* tune = nullptr;
        uint32_t tick = 0;
        std::size_t nextEvent = 0;
        RegisterImage registers{};
    };

    // audio thread
    void drain();
    void startOver();
    void applyTuneWrite(int chip, uint8_t reg, uint8_t val);
    void rescaleChip(int chip);
    void publish(int chip);

    SpscRing<Command, 1024> ring_;

    // UI thread
    std::vector<std::pair<uint32_t, std::unique_ptr<AyTimeline>>> owned_;
    uint32_t nextGen_ = 0;
    std::vector<RegisterImage> seekPoints_;  // registers after each kSeekStride writes

    // audio -> UI
    std::atomic<uint32_t> ackGen_{0};
    std::atomic<bool>     stPlaying_{false};
    std::atomic<bool>     stEnded_{false};
    std::atomic<uint32_t> stTick_{0};
    std::atomic<uint8_t>  stRegs_[3][14];

    // any -> audio
    std::atomic<uint32_t> pendingRate_{44100};

    // audio thread only
    const AyTimeline* tune_ = nullptr;
    uint32_t tuneGen_ = 0;
    bool     playing_ = false;
    bool     loop_    = true;
    uint64_t sampleInPass_ = 0;
    uint32_t passStartTick_ = 0;
    std::size_t nextEvent_ = 0;
    uint32_t rate_ = 44100;
    double   chipClock_ = kSpectrumClockHz;
    bool     rescale_ = false;
    pom2::ay::Voicing voicing_ = pom2::ay::Voicing::Ay8910;
    uint8_t  written_[2][16] = {};      // the tune's registers as written
    uint8_t  regs_[3][16]   = {};       // as the chips receive them
    pom2::ay::ChipSynthState synth_[3];
    pom2::ay::DcBlocker dcL_, dcR_;
    float    tuneGain_ = 0.0f;          // 5 ms ramp: no click on play/pause
};

}  // namespace aykeys

#endif  // AYKEYS_AY_KEYS_ENGINE_H
