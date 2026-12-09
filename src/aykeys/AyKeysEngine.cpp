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

// AyKeysEngine — see the header for the thread contract.

#include "aykeys/AyKeysEngine.h"

#include "aykeys/AyKeysVoice.h"

#include <algorithm>

namespace aykeys {

namespace {
/// The Mockingboard card's gain ramp (Mockingboard.cpp kGainRampSeconds).
constexpr float kRampSeconds = 0.005f;
}  // namespace

AyKeysEngine::AyKeysEngine()
{
    for (auto& chip : stRegs_)
        for (auto& r : chip) r.store(0, std::memory_order_relaxed);
    // The keyboard's chip starts with every tone and noise gate OFF (R7 all
    // ones), so the first note's mixer write is the only one that opens one.
    regs_[2][7] = 0xFF;
    publish(2);
}

// ── UI thread ───────────────────────────────────────────────────────────

bool AyKeysEngine::loadTune(std::unique_ptr<AyTimeline> tune)
{
    Command c;
    c.op   = Op::Load;
    c.gen  = ++nextGen_;
    c.tune = tune.get();
    if (!ring_.push(c)) return false;
    seekPoints_.clear();
    RegisterImage image{};
    if (tune) {
        for (std::size_t i = 0; i < tune->events.size(); ++i) {
            const auto& e = tune->events[i];
            if (e.chip < 2 && e.reg < 14) image[e.chip][e.reg] = e.val;
            if ((i + 1) % kSeekStride == 0) seekPoints_.push_back(image);
        }
    }
    owned_.emplace_back(c.gen, std::move(tune));
    return true;
}

void AyKeysEngine::play()  { Command c; c.op = Op::Play;  ring_.push(c); }
void AyKeysEngine::pause() { Command c; c.op = Op::Pause; ring_.push(c); }
void AyKeysEngine::stop()  { Command c; c.op = Op::Stop;  ring_.push(c); }

bool AyKeysEngine::seek(uint32_t tick)
{
    const auto* t = tune();
    if (!t || !t->tickRate) return false;
    Command c;
    c.op = Op::Seek;
    c.tick = std::min(tick, t->lengthTicks);
    const auto& events = t->events;
    const auto after = std::upper_bound(events.begin(), events.end(), c.tick,
        [](uint32_t pos, const AyEvent& e) { return pos < e.tick; });
    c.nextEvent = static_cast<std::size_t>(after - events.begin());
    const auto block = c.nextEvent / kSeekStride;
    if (block) c.registers = seekPoints_[block - 1];
    for (auto i = block * kSeekStride; i < c.nextEvent; ++i) {
        const auto& e = events[i];
        if (e.chip < 2 && e.reg < 14) c.registers[e.chip][e.reg] = e.val;
    }
    return ring_.push(c);
}

void AyKeysEngine::setLoop(bool loop)
{
    Command c; c.op = Op::Loop; c.a = loop ? 1 : 0; ring_.push(c);
}

void AyKeysEngine::setVoicing(pom2::ay::Voicing v)
{
    Command c; c.op = Op::Voicing; c.a = static_cast<uint8_t>(v); ring_.push(c);
}

void AyKeysEngine::setClock(double chipClockHz, bool rescaleTune)
{
    Command c; c.op = Op::Clock; c.d = chipClockHz; c.a = rescaleTune ? 1 : 0; ring_.push(c);
}

void AyKeysEngine::keyWrite(uint8_t reg, uint8_t val)
{
    Command c; c.op = Op::KeyWrite; c.a = reg; c.b = val; ring_.push(c);
}

void AyKeysEngine::collectGarbage()
{
    // Everything older than the generation the audio thread has taken up is
    // out of its reach (see the header). Keep the newest regardless.
    const uint32_t ack = ackGen_.load(std::memory_order_acquire);
    while (owned_.size() > 1 && owned_.front().first < ack) owned_.erase(owned_.begin());
}

AyKeysEngine::Status AyKeysEngine::status() const
{
    Status s;
    s.playing = stPlaying_.load(std::memory_order_relaxed);
    s.ended   = stEnded_.load(std::memory_order_relaxed);
    s.tick    = stTick_.load(std::memory_order_relaxed);
    s.gen     = ackGen_.load(std::memory_order_relaxed);
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 14; ++r) s.regs[c][r] = stRegs_[c][r].load(std::memory_order_relaxed);
    return s;
}

void AyKeysEngine::setSampleRate(uint32_t hz)
{
    if (hz) pendingRate_.store(hz, std::memory_order_relaxed);
}

// ── audio thread ────────────────────────────────────────────────────────

void AyKeysEngine::publish(int chip)
{
    for (int r = 0; r < 14; ++r) stRegs_[chip][r].store(regs_[chip][r], std::memory_order_relaxed);
}

// The tune's registers as the chip receives them: copied, or with the three
// periods re-expressed from the tune's clock to the chip's (AyKeysVoice.h
// rescaleRegisters, which says what that cannot do exactly). When the chip
// runs at the tune's own clock the copy is byte for byte.
void AyKeysEngine::rescaleChip(int chip)
{
    const double from = (rescale_ && tune_) ? tune_->clockHz : chipClock_;
    rescaleRegisters(written_[chip], from, chipClock_, regs_[chip]);
}

void AyKeysEngine::applyTuneWrite(int chip, uint8_t reg, uint8_t val)
{
    written_[chip][reg] = val;
    rescaleChip(chip);
    // Every R13 store restarts the envelope, same value or not: the synth
    // sees a same-value store only through this flag (AyPsgSynth.h
    // applyEnvShape).
    if (reg == 13) synth_[chip].envRetrigger = true;
    publish(chip);
}

void AyKeysEngine::startOver()
{
    sampleInPass_ = 0;
    passStartTick_ = 0;
    nextEvent_ = 0;
    for (int c = 0; c < 2; ++c) {
        for (auto& r : written_[c]) r = 0;
        rescaleChip(c);
        synth_[c].resetGenerators();
        publish(c);
    }
    stTick_.store(0, std::memory_order_relaxed);
}

void AyKeysEngine::drain()
{
    Command c;
    while (ring_.pop(c)) {
        switch (c.op) {
        case Op::Load:
            tune_ = (c.tune && c.tune->tickRate) ? c.tune : nullptr;   // a rate of 0 cannot be timed
            tuneGen_ = c.gen;
            playing_ = false;
            stEnded_.store(false, std::memory_order_relaxed);
            startOver();
            // From here this thread can no longer reach an older tune.
            ackGen_.store(c.gen, std::memory_order_release);
            break;
        case Op::Play:
            if (tune_) {
                if (stEnded_.load(std::memory_order_relaxed)) startOver();
                playing_ = true;
                stEnded_.store(false, std::memory_order_relaxed);
            }
            break;
        case Op::Pause:
            playing_ = false;
            break;
        case Op::Stop:
            playing_ = false;
            stEnded_.store(false, std::memory_order_relaxed);
            startOver();
            break;
        case Op::Seek:
            passStartTick_ = c.tick;
            sampleInPass_ = 0;
            nextEvent_ = c.nextEvent;
            for (int chip = 0; chip < 2; ++chip) {
                std::copy(c.registers[chip].begin(), c.registers[chip].end(), written_[chip]);
                rescaleChip(chip);
                synth_[chip].resetGenerators();
                publish(chip);
            }
            tuneGain_ = 0.0f;
            stEnded_.store(c.tick == tune_->lengthTicks, std::memory_order_relaxed);
            if (c.tick == tune_->lengthTicks) playing_ = false;
            break;
        case Op::Loop:
            loop_ = c.a != 0;
            break;
        case Op::Voicing:
            voicing_ = static_cast<pom2::ay::Voicing>(c.a);
            break;
        case Op::Clock:
            if (c.d > 0.0 && c.d <= kMaxAyClockHz) chipClock_ = c.d;
            rescale_ = c.a != 0;
            rescaleChip(0); rescaleChip(1);
            publish(0); publish(1);
            break;
        case Op::KeyWrite:
            if (c.a < 14) {
                regs_[2][c.a] = c.b;
                if (c.a == 13) synth_[2].envRetrigger = true;
                publish(2);
            }
            break;
        }
    }
    stPlaying_.store(playing_, std::memory_order_relaxed);
}

void AyKeysEngine::render(float* left, float* right, int frames)
{
    const uint32_t newRate = pendingRate_.load(std::memory_order_relaxed);
    if (newRate != rate_ && newRate) {
        // Keep the place in the tune: the same instant at the new rate.
        sampleInPass_ = sampleInPass_ * newRate / rate_;
        rate_ = newRate;
    }
    dcL_.setRate(rate_);
    dcR_.setRate(rate_);
    drain();

    const float ticksPerSample = static_cast<float>(chipClock_ / 8.0 / rate_);
    const float inv = 1.0f / ticksPerSample;
    const float rampStep = 1.0f / (kRampSeconds * static_cast<float>(rate_));
    const bool twoChips = tune_ && tune_->chips == 2;

    for (int i = 0; i < frames; ++i) {
        if (playing_ && tune_) {
            const AyTimeline& t = *tune_;
            // Twice at most: once more after a jump back to the loop, so the
            // loop's first writes land on this very sample, not one late.
            for (int pass = 0; pass < 2; ++pass) {
                // Every write due at or before this sample, from the absolute tick.
                while (nextEvent_ < t.events.size()) {
                    const AyEvent& e = t.events[nextEvent_];
                    const uint64_t at = static_cast<uint64_t>(e.tick - passStartTick_) * rate_ / t.tickRate;
                    if (at > sampleInPass_) break;
                    if (e.chip < 2 && e.reg < 14) applyTuneWrite(e.chip, e.reg, e.val);
                    ++nextEvent_;
                }
                const uint64_t endAt = static_cast<uint64_t>(t.lengthTicks - std::min(t.lengthTicks, passStartTick_)) *
                                       rate_ / t.tickRate;
                if (nextEvent_ < t.events.size() || sampleInPass_ < endAt) break;
                if (loop_ && t.hasLoop && t.loopTick < t.lengthTicks) {
                    passStartTick_ = t.loopTick;     // registers carry over, as a player's would
                    nextEvent_ = t.loopEvent;
                    sampleInPass_ = 0;
                } else {
                    playing_ = false;
                    stEnded_.store(true, std::memory_order_relaxed);
                    break;
                }
            }
            if (playing_) ++sampleInPass_;
        }

        const float target = playing_ ? 1.0f : 0.0f;
        tuneGain_ = tuneGain_ < target ? std::min(target, tuneGain_ + rampStep)
                                       : std::max(target, tuneGain_ - rampStep);
        float a = 0.0f, b = 0.0f;
        if (tuneGain_ > 0.0f) {
            // Paused at gain 0, the generators freeze with the tune: resuming
            // continues the same waveform.
            a = pom2::ay::renderChipSample(synth_[0], regs_[0], ticksPerSample, inv, voicing_) * tuneGain_;
            b = twoChips
                ? pom2::ay::renderChipSample(synth_[1], regs_[1], ticksPerSample, inv, voicing_) * tuneGain_
                : a;
        }
        const float k = pom2::ay::renderChipSample(synth_[2], regs_[2], ticksPerSample, inv, voicing_);
        // One chip at full scale is 3.0 (three channels at volume 15): /3,
        // as the card does, then its DC blocker and its default gain.
        left[i]  = dcL_.process((a + k) * (1.0f / 3.0f)) * kOutputGain;
        right[i] = dcR_.process((b + k) * (1.0f / 3.0f)) * kOutputGain;
    }
    if (tune_ && tune_->tickRate) {
        const uint64_t tick = stEnded_.load(std::memory_order_relaxed) ? tune_->lengthTicks :
                              passStartTick_ + sampleInPass_ * tune_->tickRate / rate_;
        stTick_.store(static_cast<uint32_t>(std::min<uint64_t>(tick, tune_->lengthTicks)),
                      std::memory_order_relaxed);
    }
    stPlaying_.store(playing_, std::memory_order_relaxed);
}

}  // namespace aykeys
