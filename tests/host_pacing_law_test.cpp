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

// The host-pacing law (HostPacing.h; owner's ruling 2026-11-30): under the
// speed menu's factor k, what a source plays IS the x1 output played k times
// faster — k times the pitch AND k times the tempo — for every source; under
// an ACCELERATOR (machine state) nothing moves. And at x1 a card handed both
// clocks renders bit for bit what a card handed one renders.
//
// Each source is driven as the controller drives it: setCpuClock with the
// PACED clock (standard x k x accelerator), setMachineCpuClock with the
// MACHINE clock (standard x accelerator), setStandardClock with the standard.
// A host "frame" renders 882 samples (50 Hz at 44.1 kHz) while the machine
// runs k frames' worth of its cycles, which is what the worker does.

#include "TestTempPath.h"
#include "AlfMusicCard.h"
#include "CassetteDevice.h"
#include "CpuClock.h"
#include "Dac8Audio.h"
#include "EchoPlusCard.h"
#include "EchoPlusTMS5220Card.h"
#include "EmulationController.h"
#include "HostPacing.h"
#include "ImageWriter.h"
#include "M6502.h"
#include "Memory.h"
#include "Mockingboard.h"
#include "Sc01a.h"
#include "Utf8Path.h"
#include "PhasorCard.h"
#include "PorteParoleCard.h"
#include "PrinterSoundDevice.h"
#include "ResourcePaths.h"
#include "SamCard.h"
#include "SlotBus.h"
#include "SpeakerDevice.h"
#include "StockTimeline.h"
#include "SuperSerialCard.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

using pom2::AlfMusicCard;
using pom2::Dac8Audio;
using pom2::PorteParoleCard;
using pom2::SamCard;

namespace {

int failures = 0;
void expect(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}

constexpr uint32_t kSr    = 44100;
constexpr double   kNtsc  = 1022727.0;
constexpr double   kPal   = 1015625.0;     // the PAL bus (CpuClock.h)
constexpr int      kFrame = 882;          // host samples per host frame (50 Hz)
constexpr double   kTol   = 0.02;         // 2 %: zero crossings over ~0.4 s

bool near(double got, double want, double tol = kTol)
{
    return std::fabs(got - want) <= tol * std::fabs(want);
}

// Rising crossings of the midpoint between the signal's extremes, per
// second at kSr.
double zcHz(const std::vector<float>& s)
{
    if (s.size() < 2) return 0.0;
    const auto [lo, hi] = std::minmax_element(s.begin(), s.end());
    const float mid = 0.5f * (*lo + *hi);
    int n = 0;
    for (std::size_t i = 1; i < s.size(); ++i)
        if (s[i - 1] <= mid && s[i] > mid) ++n;
    return n * static_cast<double>(kSr) / static_cast<double>(s.size());
}

// How well `fast` is `slow` compressed by two: the correlation of fast[i]
// with the mean of slow[2i] and slow[2i + 1]. Near 1 when the faster render
// is the slower one played twice as fast; low when it kept its pitch.
double compressedCorrelation(const std::vector<float>& slow, const std::vector<float>& fast)
{
    const std::size_t n = std::min(fast.size(), slow.size() / 2);
    double sxy = 0.0, sxx = 0.0, syy = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double x = fast[i];
        const double y = 0.5 * (double(slow[2 * i]) + double(slow[2 * i + 1]));
        sxy += x * y; sxx += x * x; syy += y * y;
    }
    return (sxx > 0.0 && syy > 0.0) ? sxy / std::sqrt(sxx * syy) : 0.0;
}

std::vector<float> tail(const std::vector<float>& s)
{
    return std::vector<float>(s.begin() + static_cast<std::ptrdiff_t>(s.size() / 2), s.end());
}

// The worker's shape: per host frame the machine runs `cyclesPerFrame`
// CPU cycles (produce), then the device pulls one frame in three buffers.
std::vector<float> runFrames(int frames, double cyclesPerFrame,
                             const std::function<void(int)>& produce,
                             const std::function<void(float*, int)>& render)
{
    std::vector<float> all;
    all.reserve(static_cast<std::size_t>(frames) * kFrame);
    std::vector<float> chunk(kFrame / 3);
    double owed = 0.0;
    for (int f = 0; f < frames; ++f) {
        owed += cyclesPerFrame;
        const int n = static_cast<int>(owed);
        owed -= n;
        produce(n);
        for (int c = 0; c < 3; ++c) {
            render(chunk.data(), static_cast<int>(chunk.size()));
            all.insert(all.end(), chunk.begin(), chunk.end());
        }
    }
    return all;
}

// ── AY cards: the Mockingboard and the Phasor ─────────────────────────────

constexpr uint8_t kPbInactive = 0x04, kPbWrite = 0x06, kPbLatch = 0x07;

void mbAyWrite(MockingboardCard& card, uint8_t reg, uint8_t v)
{
    const auto via = [&](uint8_t r, uint8_t x) { card.slotRomWrite(r, x); };
    via(0x03, 0xFF); via(0x02, 0x07); via(0x01, reg);
    via(0x00, kPbLatch); via(0x00, kPbInactive);
    via(0x01, v); via(0x00, kPbWrite); via(0x00, kPbInactive);
}

void phAyWrite(PhasorCard& card, uint8_t reg, uint8_t v)
{
    // MB-compat mode, VIA 0 at $Cn00, primary chip selected (PB4 low).
    const auto via = [&](uint8_t r, uint8_t x) { card.slotRomWrite(r, x); };
    const uint8_t idle = 0xEC;   // BC1=0 BDIR=0 /RESET=1, primary selected
    via(0x03, 0xFF); via(0x02, 0xFF); via(0x01, reg);
    via(0x00, idle | 0x03); via(0x00, idle);
    via(0x01, v); via(0x00, idle | 0x02); via(0x00, idle);
}

template <class Card>
void setClocks(Card& card, double k, double accel)
{
    card.setStandardClock(kNtsc);
    card.setCpuClock(kNtsc * k * accel);
    card.setMachineCpuClock(kNtsc * accel);
}

// A steady tone, TP = 64 (998.8 Hz at x1): its pitch, as the host hears it.
template <class Card, class Write>
double ayTonePitch(double k, double accel, Write write)
{
    Memory mem;
    M6502  cpu(&mem);
    Card card(4);
    card.setCpu(&cpu);
    card.setSampleRate(kSr);
    card.setVolume(1.0f);
    card.setMuted(false);
    setClocks(card, k, accel);
    write(card, 0, 64); write(card, 1, 0);
    write(card, 7, 0x3E); write(card, 8, 0x0F);
    AudioSource* src = card.audioSource();
    const auto out = runFrames(40, kNtsc / 50.0 * k * accel,
        [&](int n) { mem.advanceCycles(n); },
        [&](float* b, int n) { src->fillAudioBuffer(b, n); });
    return zcHz(tail(out));
}

// Volume PWM (tones masked, R8 toggled every 1000 bus cycles): the tempo of
// the register writes, as the host hears it.
template <class Card, class Write>
double ayWriteTempo(double k, double accel, Write write)
{
    Memory mem;
    M6502  cpu(&mem);
    Card card(4);
    card.setCpu(&cpu);
    card.setSampleRate(kSr);
    card.setVolume(1.0f);
    card.setMuted(false);
    setClocks(card, k, accel);
    write(card, 7, 0x3F); write(card, 8, 0x00);
    const int half = static_cast<int>(1000 * accel);   // CPU cycles a half period
    int into = 0;
    bool high = false;
    AudioSource* src = card.audioSource();
    const auto out = runFrames(60, kNtsc / 50.0 * k * accel,
        [&](int n) {
            while (n > 0) {
                const int step = std::min(n, half - into);
                mem.advanceCycles(step);
                into += step; n -= step;
                if (into >= half) { into = 0; high = !high; write(card, 8, high ? 0x0F : 0x00); }
            }
        },
        [&](float* b, int n) { src->fillAudioBuffer(b, n); });
    return zcHz(tail(out));
}

void testAyCards()
{
    const auto mb = [](MockingboardCard& c, uint8_t r, uint8_t v) { mbAyWrite(c, r, v); };
    const auto ph = [](PhasorCard& c, uint8_t r, uint8_t v) { phAyWrite(c, r, v); };
    const double tone1 = kNtsc / 8.0 / (2.0 * 64);   // 998.8 Hz
    const double pwm1  = kNtsc / 2000.0;             // 511.4 Hz
    for (double k : {1.0, 2.0, 0.5}) {
        const double mbTone = ayTonePitch<MockingboardCard>(k, 1.0, mb);
        const double phTone = ayTonePitch<PhasorCard>(k, 1.0, ph);
        const double mbPwm  = ayWriteTempo<MockingboardCard>(k, 1.0, mb);
        std::printf("  AY  k=%.1f: MB tone %.1f Hz, Phasor tone %.1f Hz (want %.1f); "
                    "MB write tempo %.1f Hz (want %.1f)\n",
                    k, mbTone, phTone, tone1 * k, mbPwm, pwm1 * k);
        expect(near(mbTone, tone1 * k), "Mockingboard: the AY pitch is k times the x1 pitch");
        expect(near(phTone, tone1 * k), "Phasor: the AY pitch is k times the x1 pitch");
        expect(near(mbPwm, pwm1 * k), "Mockingboard: the register writes play k times as fast");
    }
    // An accelerator is machine state: pitch and tempo stay.
    const double mbAccel = ayTonePitch<MockingboardCard>(1.0, 4.0, mb);
    const double phAccel = ayTonePitch<PhasorCard>(1.0, 4.0, ph);
    const double pwmAccel = ayWriteTempo<MockingboardCard>(1.0, 4.0, mb);
    std::printf("  AY  accelerator x4: MB %.1f Hz, Phasor %.1f Hz, writes %.1f Hz\n",
                mbAccel, phAccel, pwmAccel);
    expect(near(mbAccel, tone1), "Mockingboard: an accelerator keeps the AY pitch");
    expect(near(phAccel, tone1), "Phasor: an accelerator keeps the AY pitch");
    expect(near(pwmAccel, pwm1), "Mockingboard: an accelerator keeps the write tempo");
    // x2 on an accelerated machine: k is the pacing alone.
    expect(near(ayTonePitch<MockingboardCard>(2.0, 4.0, mb), tone1 * 2.0),
           "Mockingboard: x2 on top of an accelerator doubles the pitch");
}

// At x1 both clocks given = one clock given, bit for bit (the path every
// hand-built card and every machine at x1 took before the law).
void testAyX1Identical()
{
    std::vector<float> a(4096), b(4096);
    MockingboardCard one(4), both(4);
    for (MockingboardCard* c : {&one, &both}) {
        c->setSampleRate(kSr); c->setVolume(1.0f); c->setMuted(false);
        c->setStandardClock(kNtsc); c->setCpuClock(kNtsc);
    }
    both.setMachineCpuClock(kNtsc);
    for (MockingboardCard* c : {&one, &both}) {
        mbAyWrite(*c, 0, 37); mbAyWrite(*c, 7, 0x36); mbAyWrite(*c, 8, 0x0C);
        mbAyWrite(*c, 6, 5);
    }
    one.audioSource()->fillAudioBuffer(a.data(), 4096);
    both.audioSource()->fillAudioBuffer(b.data(), 4096);
    expect(a == b, "Mockingboard at x1: two clocks render what one renders");
}

// Slow motion at 0.1 %: everything ten octaves down — inaudible is right, but
// the output stays finite and bounded and holds no DC (the blocker is in
// host time).
void testAySlowMotion()
{
    MockingboardCard card(4);
    card.setSampleRate(kSr); card.setVolume(1.0f); card.setMuted(false);
    const double k = 20.0 / 20280.0;   // 0.1 % of a PAL frame, as slowSpeedBudget rounds it
    setClocks(card, k, 1.0);
    mbAyWrite(card, 0, 64); mbAyWrite(card, 7, 0x3E); mbAyWrite(card, 8, 0x0F);
    std::vector<float> out(kSr);
    for (std::size_t at = 0; at < out.size(); at += kSr / 4)
        card.audioSource()->fillAudioBuffer(out.data() + at, static_cast<int>(kSr / 4));
    bool finite = true;
    double peak = 0.0;
    for (float v : out) { finite = finite && std::isfinite(v); peak = std::max(peak, std::fabs(double(v))); }
    double mean = 0.0;
    for (std::size_t i = out.size() / 2; i < out.size(); ++i) mean += out[i];
    mean /= static_cast<double>(out.size() / 2);
    std::printf("  AY  slow motion 0.1 %%: peak %.3f, late mean %.4f\n", peak, mean);
    expect(finite && peak < 1.5, "slow motion: finite and bounded");
    expect(std::fabs(mean) < 0.05, "slow motion: no level stuck on (the DC blocker is host time)");
}

// ── The speaker (already the law; pinned beside the others) ───────────────

double speakerPitch(double k, double accel)
{
    SpeakerDevice spk;
    spk.setSampleRate(kSr);
    // The controller's call: the paced clock, and the paced STOCK clock.
    spk.setCpuClockAt(0, kNtsc * k * accel, kNtsc * k);
    const int half = static_cast<int>(500 * accel);
    uint64_t now = 0;
    int into = 0;
    const auto out = runFrames(40, kNtsc / 50.0 * k * accel,
        [&](int n) {
            while (n > 0) {
                const int step = std::min(n, half - into);
                now += static_cast<uint64_t>(step); into += step; n -= step;
                if (into >= half) { into = 0; spk.recordToggle(now); }
            }
        },
        [&](float* b, int n) { spk.fillAudioBuffer(b, n); });
    return zcHz(tail(out));
}

void testSpeaker()
{
    const double f1 = kNtsc / 1000.0;   // a toggle every 500 cycles
    for (double k : {1.0, 2.0, 0.5}) {
        const double f = speakerPitch(k, 1.0);
        std::printf("  SPK k=%.1f: %.1f Hz (want %.1f)\n", k, f, f1 * k);
        expect(near(f, f1 * k), "speaker: k times the x1 pitch");
    }
    expect(near(speakerPitch(1.0, 4.0), f1), "speaker: an accelerator keeps the pitch");
}

// ── S.A.M. (a DAC) and A.L.F. (three SN76489s): the stock timeline ────────

double samPitch(double k, double accel)
{
    uint64_t now = 0;
    SlotBus bus;
    bus.setCycleCounterRef(&now);
    auto owned = std::make_unique<SamCard>(4);
    SamCard* sam = owned.get();
    bus.plug(4, std::move(owned));
    sam->setSampleRate(kSr);
    sam->dac().setDcBlock(false);
    setClocks(*sam, k, accel);
    const int half = static_cast<int>(400 * accel);
    int into = 0;
    bool high = false;
    const auto out = runFrames(40, kNtsc / 50.0 * k * accel,
        [&](int n) {
            while (n > 0) {
                const int step = std::min(n, half - into);
                now += static_cast<uint64_t>(step); into += step; n -= step;
                if (into >= half) { into = 0; high = !high; sam->deviceSelectWrite(0, high ? 0xFF : 0x00); }
            }
        },
        [&](float* b, int n) { sam->dac().fillAudioBuffer(b, n); });
    return zcHz(tail(out));
}

double alfPitch(double k, double accel)
{
    AlfMusicCard card(4);
    card.setSampleRate(kSr);
    card.setDcBlock(false);
    setClocks(card, k, accel);
    for (int chip = 0; chip < 3; ++chip)
        for (int b : {0x9F, 0xBF, 0xDF, 0xFF, 0xE7})
            card.deviceSelectWrite(static_cast<uint8_t>(chip), static_cast<uint8_t>(b));   // silence
    // Tone 1 of the left chip, divider 100 (639.2 Hz at x1), full volume.
    constexpr int kDivider = 100;
    card.deviceSelectWrite(0, static_cast<uint8_t>(0x80 | (kDivider & 0x0F)));
    card.deviceSelectWrite(0, static_cast<uint8_t>((kDivider >> 4) & 0x3F));
    card.deviceSelectWrite(0, 0x90);
    std::vector<float> l(kSr), r(kSr);
    card.render(l.data(), r.data(), static_cast<int>(l.size()));
    return zcHz(tail(l));
}

void testStockTimelineCards()
{
    const double sam1 = kNtsc / 800.0;               // a write every 400 cycles
    const double alf1 = 2.0 * kNtsc / (32.0 * 100);  // 639.2 Hz
    for (double k : {1.0, 2.0, 0.5}) {
        const double s = samPitch(k, 1.0), a = alfPitch(k, 1.0);
        std::printf("  DAC k=%.1f: S.A.M. %.1f Hz (want %.1f), A.L.F. %.1f Hz (want %.1f)\n",
                    k, s, sam1 * k, a, alf1 * k);
        expect(near(s, sam1 * k), "S.A.M.: k times the x1 pitch");
        expect(near(a, alf1 * k), "A.L.F.: k times the x1 pitch");
    }
    expect(near(samPitch(1.0, 3.5), sam1), "S.A.M.: an accelerator keeps the pitch");
    expect(near(alfPitch(1.0, 3.5), alf1), "A.L.F.: an accelerator keeps the pitch");
}

// An accelerator change moves both clocks by its factor in two calls
// (setCpuClock, then setMachineCpuClock). Between them k must not move: it
// paired the new paced clock with the old machine one, and the audio thread
// rendered a buffer at k = 4 (bug hunt 2026-12-09). k now moves only with
// the machine clock's call, which completes the pair.
void testPacingMovesWithThePair()
{
    pom2::StockTimeline t;
    t.setStandardClock(kNtsc, 0);
    t.setCpuClock(kNtsc, 0);
    t.setMachineCpuClock(kNtsc, 0);
    const double x1 = t.replayHz();
    expect(near(t.setCpuClock(4.0 * kNtsc, 100), x1),
           "a Zip at x4: half-way through the pair, the replay rate has not moved");
    expect(near(t.setMachineCpuClock(4.0 * kNtsc, 100), x1),
           "…and the completed pair is k = 1: the rate is the stock clock's");
    expect(near(t.setCpuClock(8.0 * kNtsc, 200), x1) &&
           near(t.setMachineCpuClock(4.0 * kNtsc, 200), 2.0 * x1),
           "the speed menu at x2 under the Zip: k = 2 once the pair is complete");
}

// ── The speech chips: x2 renders what x1 renders, compressed by two ───────

// The SSI263 card: the SSI263's recorded voice, untimed path. At x2 the voice
// plays every native frame once where x1 holds each twice: sample i of x2 IS
// sample 2i of x1. At x0.5, sample 2i of x0.5 is sample i of x1.
void testEchoSsi263()
{
    EchoPlusCard x1(4), x2(4), half(4);
    const std::array<std::pair<EchoPlusCard*, double>, 3> cards{{{&x1, 1.0}, {&x2, 2.0}, {&half, 0.5}}};
    for (const auto& [c, k] : cards) {
        c->setSampleRate(kSr);
        c->setVolume(1.0f);
        c->setStandardClock(kNtsc);
        c->setCpuClock(kNtsc * k);
        c->setMachineCpuClock(kNtsc);
        c->slotRomWrite(0x4, 0xE0);   // FILFREQ (not the $FF silence)
        c->slotRomWrite(0x3, 0x0F);   // CTL low, amplitude 15
        c->slotRomWrite(0x2, 0xF0);   // rate 15
        c->slotRomWrite(0x0, 0xC1);   // mode 11, phoneme 1
    }
    std::vector<float> a(8192), b(4096), c(16384);
    x1.audioSource()->fillAudioBuffer(a.data(), static_cast<int>(a.size()));
    x2.audioSource()->fillAudioBuffer(b.data(), static_cast<int>(b.size()));
    half.audioSource()->fillAudioBuffer(c.data(), static_cast<int>(c.size()));
    double rms = 0.0;
    for (float v : a) rms += double(v) * v;
    expect(rms > 1e-6, "Echo: the phoneme sounds");
    bool compressed = true, stretched = true;
    for (std::size_t i = 0; i < b.size(); ++i)
        compressed = compressed && std::fabs(b[i] - a[2 * i]) < 1e-6f;
    for (std::size_t i = 0; i < a.size(); ++i)
        stretched = stretched && std::fabs(c[2 * i] - a[i]) < 1e-6f;
    expect(compressed, "Echo SSI263: x2 is the x1 voice compressed by two (pitch and pace)");
    expect(stretched, "Echo SSI263: x0.5 is the x1 voice stretched by two");
    // And x1 with two clocks is x1 with one.
    EchoPlusCard one(4);
    one.setSampleRate(kSr); one.setVolume(1.0f); one.setStandardClock(kNtsc); one.setCpuClock(kNtsc);
    one.slotRomWrite(0x4, 0xE0); one.slotRomWrite(0x3, 0x0F); one.slotRomWrite(0x2, 0xF0);
    one.slotRomWrite(0x0, 0xC1);
    std::vector<float> d(8192);
    one.audioSource()->fillAudioBuffer(d.data(), static_cast<int>(d.size()));
    expect(d == a, "Echo SSI263 at x1: two clocks render what one renders");
}

// Porte Parole: the MEA8000 counts the machine's time, its host samples are
// rendered at the host rate over k. Two cards fed the same machine time:
// the x2 one makes half the samples, with as many waveform cycles in them.
void testPorteParole()
{
    constexpr uint8_t kB1 = 0xAA, kB2 = (5 << 5) | 17, kB3 = (25 << 3) | 7;
    const auto b4 = [](int fd, int pi) { return static_cast<uint8_t>(0x80 | (fd << 5) | (pi & 0x1F)); };
    PorteParoleCard x1(4), x2(4);
    x1.setCpuClock(kNtsc); x1.setMachineCpuClock(kNtsc);
    x2.setCpuClock(2.0 * kNtsc); x2.setMachineCpuClock(kNtsc);
    std::vector<float> a, b;
    const auto drain = [&]() {
        auto pa = x1.drainSamples(x1.queuedSamples());
        auto pb = x2.drainSamples(x2.queuedSamples());
        a.insert(a.end(), pa.begin(), pa.end());
        b.insert(b.end(), pb.begin(), pb.end());
    };
    for (PorteParoleCard* c : {&x1, &x2}) { c->setSampleRate(kSr); c->deviceSelectWrite(0, 55); }
    // Twelve frames of a held vowel, fed as the chip asks (REQ), the same
    // machine cycles for both cards.
    for (int f = 0; f < 12; ++f)
        for (uint8_t v : {kB1, kB2, kB3, b4(1, 0)}) {
            for (int guard = 0; guard < 200000 && !(x1.deviceSelectRead(0) & 0x80); guard += 2) {
                x1.advanceCycles(2); x2.advanceCycles(2); drain();
            }
            x1.deviceSelectWrite(0, v); x2.deviceSelectWrite(0, v);
        }
    for (int i = 0; i < 2000; ++i) { x1.advanceCycles(50); x2.advanceCycles(50); drain(); }
    double energy = 0.0;
    for (float v : a) energy += double(v) * v;
    const double corr = compressedCorrelation(a, b);
    std::printf("  PP  x1: %zu samples; x2: %zu samples; x2 against x1 compressed: r = %.3f\n",
                a.size(), b.size(), corr);
    expect(!a.empty() && energy > 1e-3, "Porte Parole: the voice sounds");
    expect(near(static_cast<double>(b.size()), a.size() / 2.0, 0.01),
           "Porte Parole: x2 makes half the host samples (twice the pace)");
    expect(corr > 0.9, "Porte Parole: ... and they are the x1 voice compressed (twice the pitch)");
    expect(x1.chipSnapshot().state() == x2.chipSnapshot().state(),
           "Porte Parole: the chip itself is where it is at x1");

    // Slow motion at 0.1 % with nothing draining (the disk turbo's million
    // cycles a tick): one 48 kHz step spans ~900 host samples. A full queue
    // takes nothing more, so two cards that both filled it mid-vowel hold
    // the same samples however far one of them runs on.
    PorteParoleCard full(4), more(4);
    for (PorteParoleCard* c : {&full, &more}) {
        c->setCpuClock(0.001 * kNtsc); c->setMachineCpuClock(kNtsc);
        c->setSampleRate(kSr); c->deviceSelectWrite(0, 55);
        for (int f = 0; f < 3; ++f)
            for (uint8_t v : {kB1, kB2, kB3, b4(1, 0)}) {
                for (int guard = 0; guard < 200000 && !(c->deviceSelectRead(0) & 0x80); guard += 2)
                    c->advanceCycles(2);
                c->deviceSelectWrite(0, v);
            }
        (void)c->drainSamples(c->queuedSamples());           // the vowel is sounding
        for (int i = 0; i < 250; ++i) c->advanceCycles(4);  // ~43 000 host samples
    }
    for (int i = 0; i < 750; ++i) more.advanceCycles(4);     // 3 ms of the vowel more
    const auto fq = full.drainSamples(full.queuedSamples());
    const auto mq = more.drainSamples(more.queuedSamples());
    double sounding = 0.0;
    for (float v : fq) sounding += double(v) * v;
    expect(sounding > 1e-6, "Porte Parole: the vowel fills the queue at 0.1 %");
    expect(fq == mq, "Porte Parole: a full queue renders nothing more at 0.1 % slow motion");
}

// Sound/Speech I: the Votrax SC-01A renders on its own 720 kHz clock, one
// sample per 18 of them; the host hears those samples at k times their rate,
// like every other source, and at the same pitch on an NTSC and a PAL
// machine. Needs the phoneme ROM (roms/sc01a.bin).
std::vector<float> sc01aRender(double k, double standard, int frames, bool& loaded)
{
    MockingboardCard card(4, MockingboardCard::Variant::SoundI);
    loaded = card.loadSc01a(pom2::findResource("roms/sc01a.bin"));
    if (!loaded) return {};
    card.setSampleRate(kSr);
    card.setVolume(1.0f);
    card.setMuted(false);
    card.setStandardClock(standard);
    card.setCpuClock(standard * k);
    card.setMachineCpuClock(standard);
    card.slotRomWrite(0x02, 0xFF);   // DDRB: the phone lines are outputs
    card.slotRomWrite(0x0C, 0xA0);   // PCR: CB2 pulse output, the strobe
    card.slotRomWrite(0x00, 0x24);   // ORB: phone AH, inflection 0
    AudioSource* src = card.audioSource();
    return runFrames(frames, standard / 50.0 * k,
        [&](int n) { card.advanceCycles(n); },
        [&](float* b, int n) { src->fillAudioBuffer(b, n); });
}

// The longest run of samples that are exactly zero: the speech ring run dry.
int longestSilence(const std::vector<float>& s)
{
    int best = 0, run = 0;
    for (float v : s) { run = v == 0.0f ? run + 1 : 0; best = std::max(best, run); }
    return best;
}

void testSc01a()
{
    bool loaded = false;
    const auto x1 = sc01aRender(1.0, kNtsc, 40, loaded);
    if (!loaded) { std::printf("  SC-01A: roms/sc01a.bin absent, skipped\n"); return; }
    const auto x2 = sc01aRender(2.0, kNtsc, 40, loaded);
    const auto pal = sc01aRender(1.0, kPal, 40, loaded);
    const double corr = compressedCorrelation(x1, x2);
    std::printf("  SC-01A: x2 vs x1 compressed correlation %.3f; zcHz x1 %.1f x2 %.1f; "
                "longest silence NTSC %d PAL %d samples\n",
                corr, zcHz(tail(x1)), zcHz(tail(x2)), longestSilence(tail(x1)),
                longestSilence(tail(pal)));
    // The chip alone, drained at 720 kHz: the pitch both cards must make.
    pom2::Sc01a chip;
    expect(chip.load(pom2::fsPath(pom2::findResource("roms/sc01a.bin"))), "SC-01A ROM");
    chip.write(0x24);
    std::vector<float> alone;
    for (int i = 0; i < 100; ++i) {
        float b[480]{};
        chip.advance(int(480 * 720000.0 / kSr));
        chip.mix(b, 480, 720000.0 / kSr, 0.0);
        alone.insert(alone.end(), b, b + 480);
    }
    const double own = zcHz(tail(alone));
    std::printf("  SC-01A alone %.1f Hz, PAL card %.1f\n", own, zcHz(tail(pal)));
    expect(near(zcHz(tail(x1)), own, 0.02) && near(zcHz(tail(pal)), own, 0.02),
           "Sound/Speech I: the voice of a 720 kHz chip on NTSC and PAL");
    expect(corr > 0.9, "Sound/Speech I: x2 is the x1 voice compressed by two (pitch and pace)");
    expect(longestSilence(tail(x1)) < 4, "Sound/Speech I: the vowel sounds without gaps (NTSC)");
    expect(longestSilence(tail(pal)) < 4, "Sound/Speech I: the vowel sounds without gaps (PAL)");
}

// Echo+: the AYs (rendered on the CPU thread) and the TMS5220.
void testEchoPlusTms()
{
    EchoPlusTMS5220Card x1, x2;
    x1.setStandardClock(kNtsc); x1.setCpuClock(kNtsc); x1.setMachineCpuClock(kNtsc);
    x2.setStandardClock(kNtsc); x2.setCpuClock(2.0 * kNtsc); x2.setMachineCpuClock(kNtsc);
    for (EchoPlusTMS5220Card* c : {&x1, &x2}) {
        c->slotRomWrite(3, 0xFF); c->slotRomWrite(2, 0xFF);   // DDRA / DDRB
        const auto ay = [&](uint8_t reg, uint8_t v) {
            c->slotRomWrite(0, 8 | 4); c->slotRomWrite(1, reg);
            c->slotRomWrite(0, 8 | 7); c->slotRomWrite(0, 8 | 4);
            c->slotRomWrite(1, v); c->slotRomWrite(0, 8 | 6); c->slotRomWrite(0, 8 | 4);
        };
        ay(0, 64); ay(1, 0); ay(7, 0x3E); ay(8, 15);
    }
    // The same machine time for both; each host side pulls what it made
    // (x1: 441 samples per 10 227 cycles, x2: half as many).
    std::vector<float> a, b;
    std::vector<float> l(441), r(441);
    for (int i = 0; i < 40; ++i) {
        x1.advanceCycles(10227); x2.advanceCycles(10227);
        x1.audioSource()->fillAudioBufferStereo(l.data(), r.data(), 440);
        a.insert(a.end(), l.begin(), l.begin() + 440);
        x2.audioSource()->fillAudioBufferStereo(l.data(), r.data(), 220);
        b.insert(b.end(), l.begin(), l.begin() + 220);
    }
    const double fa = zcHz(tail(a)), fb = zcHz(tail(b));
    std::printf("  E+  AY tone: x1 %.1f Hz, x2 %.1f Hz\n", fa, fb);
    expect(near(fb, 2.0 * fa), "Echo+: the AY pitch doubles at x2, as its tempo does");

    // Slow motion at 1 % (2026-12-01): the paced clock, 10 227 Hz, was under
    // the card's 100 kHz floor and refused, k stayed 1, and the card made
    // x1-pitch fragments. Tone period 1 (63.9 kHz at x1) must come out at
    // 1 % of it: 64 times the x1 tone above (period 64) times 0.01.
    EchoPlusTMS5220Card slow;
    slow.setStandardClock(kNtsc); slow.setCpuClock(0.01 * kNtsc); slow.setMachineCpuClock(kNtsc);
    slow.slotRomWrite(3, 0xFF); slow.slotRomWrite(2, 0xFF);
    const auto ay = [&](uint8_t reg, uint8_t v) {
        slow.slotRomWrite(0, 8 | 4); slow.slotRomWrite(1, reg);
        slow.slotRomWrite(0, 8 | 7); slow.slotRomWrite(0, 8 | 4);
        slow.slotRomWrite(1, v); slow.slotRomWrite(0, 8 | 6); slow.slotRomWrite(0, 8 | 4);
    };
    ay(0, 1); ay(1, 0); ay(7, 0x3E); ay(8, 15);
    std::vector<float> s;
    for (int i = 0; i < 400; ++i) {           // 102 machine cycles: ~439.8 host samples at 1 %
        slow.advanceCycles(102);
        slow.audioSource()->fillAudioBufferStereo(l.data(), r.data(), 439);
        s.insert(s.end(), l.begin(), l.begin() + 439);
    }
    const double fs = zcHz(tail(s));
    std::printf("  E+  AY tone at 1 %% slow motion, period 1: %.1f Hz (want %.1f)\n", fs, fa * 64 * 0.01);
    expect(near(fs, fa * 64 * 0.01), "Echo+: 1 % slow motion reaches the card (k = 0.01, not refused)");

    // Slow motion at 0.1 % under the disk turbo: a million cycles a tick, at
    // ~43 host samples a cycle, and nothing drains in between. A full queue
    // takes nothing more, so two cards that both filled it hold the same
    // samples however far one of them runs on (rendering on pushed the
    // oldest out: tens of millions of samples a tick under the machine lock).
    EchoPlusTMS5220Card full, more;
    for (EchoPlusTMS5220Card* c : {&full, &more}) {
        c->setStandardClock(kNtsc); c->setCpuClock(0.001 * kNtsc); c->setMachineCpuClock(kNtsc);
        c->slotRomWrite(3, 0xFF); c->slotRomWrite(2, 0xFF);
        const auto w = [&](uint8_t reg, uint8_t v) {
            c->slotRomWrite(0, 8 | 4); c->slotRomWrite(1, reg);
            c->slotRomWrite(0, 8 | 7); c->slotRomWrite(0, 8 | 4);
            c->slotRomWrite(1, v); c->slotRomWrite(0, 8 | 6); c->slotRomWrite(0, 8 | 4);
        };
        w(0, 1); w(1, 0); w(7, 0x3E); w(8, 15);
        for (int i = 0; i < 100; ++i) c->advanceCycles(4);   // ~17 000 host samples
    }
    for (int i = 0; i < 2500; ++i) more.advanceCycles(4);    // ~430 000 more
    std::vector<float> fl(8192), fr(8192), ml(8192), mr(8192);
    full.audioSource()->fillAudioBufferStereo(fl.data(), fr.data(), 8192);
    more.audioSource()->fillAudioBufferStereo(ml.data(), mr.data(), 8192);
    expect(std::any_of(fl.begin(), fl.end(), [](float v) { return std::abs(v) > 0.01f; }),
           "Echo+: the tone fills the queue at 0.1 %");
    expect(fl == ml && fr == mr, "Echo+: a full queue renders nothing more at 0.1 % slow motion");
}

// A budget near one frame is host pacing like any other: the machine clock
// the cards are handed stays the crystal's (times the accelerator), so a
// 6522 or the platter never drifts off the beam. Until 2026-12-02 a budget
// within 1 % of a frame (an AI /speed of 17 100, a headless run's short last
// slice) handed them the PACED clock instead, 0.4 % off at 17 100.
void testBudgetNearX1KeepsTheMachineClock()
{
    EmulationController c(AudioDevice::OutputMode::Offline);
    const double stock = static_cast<double>(POM2_TIMING_NTSC.cpuClockHz);
    for (int budget : {17100, 17000, 16900, 34060, 8515}) {
        c.setCyclesPerFrame(budget);
        expect(c.machineClockHzAt(1.0) == stock,
               "a budget near x1 leaves the machine clock on the crystal");
        expect(c.machineClockHzAt(4.0) == stock * 4.0,
               "... times the accelerator");
    }
    // At exactly x1 the paced and machine clocks are one number: k is 1.
    c.setCyclesPerFrame(POM2_TIMING_NTSC.cyclesPerFrame);
    expect(c.machineClockHzAt(1.0) == stock, "x1: the machine clock is the crystal's");
}

// The Super Serial Card's idle transmit interrupt keeps the guest's baud
// under the speed menu: one character time is counted in MACHINE cycles.
void testSscIdleInterruptKeepsTheGuestBaud()
{
    SuperSerialCard ssc(2);
    ssc.setCpuClock(2.0 * kNtsc);          // x2: the paced clock first...
    ssc.setMachineCpuClock(kNtsc);         // ...then the machine's
    ssc.deviceSelectWrite(0xB, 0x1E);      // 9600 baud, 8N1
    ssc.deviceSelectWrite(0xA, 0x05);      // DTR on, TIC = 01
    (void)ssc.deviceSelectRead(0x9);       // the driver acknowledges the first
    ssc.advanceCycles(200);
    expect(ssc.irqState() == 0, "SSC: quiet well inside one character time");
    ssc.advanceCycles(1200);               // ~1065 machine cycles a character
    expect(ssc.irqState() != 0, "SSC: at x2 a character still lasts ~1065 machine cycles");
}

// The mechanism runs on the MACHINE's time (PrinterMechanism.h, 2026-11-30),
// advanced by beam cycles from wherever the host's pacing cut the CPU's
// slices — and the guest polls the BUSY line it drives. So advancing must be
// associative: by a then b is by a+b, exactly, whatever the cut. And
// `cyclesUntilNextUnit` must name the cycle the buffer can next shrink, so the
// CPU's slice can end there.
void testPrinterMechanismIsAssociative()
{
    auto job = [] {
        std::vector<uint8_t> j;
        for (int i = 0; i < 3000; ++i) j.push_back(static_cast<uint8_t>(i % 80 == 79 ? 0x0D : 'A' + i % 26));
        const uint8_t tail[] = { 0x1B, 'V', '0', '4', '0', '0', 0xFF, 0x0C };
        j.insert(j.end(), tail, tail + sizeof tail);
        return j;
    }();
    auto make = [&] {
        auto iw = std::make_unique<pom2::ImageWriter>(72, pom2::ImageWriter::PaperSize::Letter);
        iw->setSpeed(pom2::ImageWriter::Speed::Draft);
        iw->setTimebase(1015625.0);                    // a PAL machine's crystal
        iw->queueBytes(job.data(), job.size());
        return iw;
    };
    auto one = make(), many = make(), odd = make();
    const uint64_t total = 6ull * 1015625ull;          // 6 s of machine time
    one->advance(total);
    for (uint64_t done = 0; done < total; done += 20280) many->advance(std::min<uint64_t>(20280, total - done));
    uint64_t done = 0, step = 1;
    while (done < total) {                             // irregular cuts, 1 to ~1M cycles
        const uint64_t n = std::min(total - done, step);
        odd->advance(n);
        done += n;
        step = (step * 7 + 13) % 1000003 + 1;
    }
    expect(one->bytesReceived() == many->bytesReceived(), "printer: the mechanism's time is associative");
    expect(one->bytesReceived() == odd->bytesReceived(), "printer: the mechanism's time is associative");
    expect(one->pendingBytes() == many->pendingBytes() && one->pendingBytes() == odd->pendingBytes(), "printer: the mechanism's time is associative");
    expect(one->completedPageCount() == odd->completedPageCount(), "printer: the mechanism's time is associative");
    expect(one->bytesReceived() > 1000 && one->bytesReceived() < 2000, "printer: the mechanism's time is associative");   // 250 cps of machine time

    // The next unit's cycle: advancing just short of it takes nothing, and
    // to it takes exactly one more.
    auto iw = make();
    iw->advance(1);                                    // the first unit is affordable after its own time
    const uint64_t before = iw->bytesReceived();
    const uint64_t ahead = iw->cyclesUntilNextUnit();
    expect(ahead != pom2::ImageWriter::kNoUnit && ahead > 1, "printer: the mechanism's time is associative");
    iw->advance(ahead - 1);
    expect(iw->bytesReceived() == before, "printer: the mechanism's time is associative");
    iw->advance(1);
    expect(iw->bytesReceived() == before + 1, "printer: the mechanism's time is associative");
    pom2::ImageWriter idle(72, pom2::ImageWriter::PaperSize::Letter);
    expect(idle.cyclesUntilNextUnit() == pom2::ImageWriter::kNoUnit, "printer: the mechanism's time is associative");
}

// The printer's noise (PrinterSoundDevice, 2026-11-30): its mechanism runs
// on the machine's time (PrinterMechanism.h), and what one hears at x2 is the
// x1 printer played twice as fast — a strike's grain lasts half as long.
std::size_t grainLength(double k)
{
    pom2::PrinterSoundDevice dev;
    dev.setSampleRate(kSr);
    dev.setVolume(1.0f);
    dev.setHostPacing(k);
    dev.strike(9);
    std::vector<float> out(8820, 0.0f);
    dev.fillAudioBuffer(out.data(), static_cast<int>(out.size()));
    std::size_t last = 0;
    for (std::size_t i = 0; i < out.size(); ++i)
        if (std::fabs(out[i]) > 1e-4f) last = i;
    return last;
}

void testPrinterNoise()
{
    const std::size_t x1 = grainLength(1.0), x2 = grainLength(2.0), x05 = grainLength(0.5);
    std::printf("printer grain: x1 %zu frames, x2 %zu, x0.5 %zu\n", x1, x2, x05);
    expect(x1 > 100, "printer: a strike is heard");
    expect(near(static_cast<double>(x2), x1 / 2.0, 0.15), "printer: at x2 a strike lasts half as long");
    expect(near(static_cast<double>(x05), x1 * 2.0, 0.15), "printer: at 50 % it lasts twice as long");
    {
        // Out of slow motion: the next strike is heard at once, not after the
        // minutes the last one had been scheduled for.
        pom2::PrinterSoundDevice slow;
        slow.setSampleRate(kSr);
        slow.setVolume(1.0f);
        slow.setHostPacing(0.001);
        for (int i = 0; i < 20; ++i) slow.strike(9);
        slow.setHostPacing(1.0);
        slow.strike(9);
        std::vector<float> out(kSr / 2, 0.0f);
        slow.fillAudioBuffer(out.data(), static_cast<int>(out.size()));
        expect(std::any_of(out.begin(), out.end(), [](float v) { return std::fabs(v) > 1e-4f; }),
               "printer: a strike after slow motion is heard within half a second");
    }
    pom2::PrinterSoundDevice dev;
    dev.setHostPacing(0.0);
    expect(dev.hostPacing() == 1.0, "printer: an unusable k is 1");
}

// The cassette's AUDIO-FILE deck (DeckMode::AudioStream) follows the pacing
// like every source: at x2 the tape plays twice as fast, pitch included.
void testCassetteDeckPacing()
{
    namespace fs = std::filesystem;
    const fs::path wav = pom2test::tempDir() / "pom2-pacing-deck.wav";
    {
        const uint32_t n = kSr * 2;                       // 2 s of 441 Hz
        std::vector<int16_t> pcm(n);
        for (uint32_t i = 0; i < n; ++i)
            pcm[i] = static_cast<int16_t>(12000.0 * std::sin(2.0 * 3.14159265358979 * 441.0 * i / kSr));
        std::ofstream f(wav, std::ios::binary);
        auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
        auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
        f.write("RIFF", 4); u32(36 + n * 2); f.write("WAVEfmt ", 8);
        u32(16); u16(1); u16(1); u32(kSr); u32(kSr * 2); u16(2); u16(16);
        f.write("data", 4); u32(n * 2);
        f.write(reinterpret_cast<const char*>(pcm.data()), static_cast<std::streamsize>(n * 2));
    }
    auto play = [&](double k, double& seconds) {
        CassetteDevice deck;
        deck.setSampleRate(kSr);
        deck.setHostPacing(k);
        if (!deck.loadAudioStream(wav.string())) return std::vector<float>{};
        deck.playTape();
        std::vector<float> out(kSr / 2, 0.0f);            // half a second of host audio
        deck.fillAudioBuffer(out.data(), static_cast<int>(out.size()));
        seconds = deck.getPlaybackPositionSeconds();
        return std::vector<float>(out.begin() + 4410, out.end());   // past the ramp-in
    };
    double s1 = 0.0, s2 = 0.0;
    const auto a = play(1.0, s1), b = play(2.0, s2);
    expect(!a.empty() && !b.empty(), "deck: the stream loads");
    if (!a.empty() && !b.empty()) {
        std::printf("deck: x1 %.0f Hz after %.3f s of tape, x2 %.0f Hz after %.3f s\n",
                    zcHz(a), s1, zcHz(b), s2);
        expect(near(zcHz(a), 441.0), "deck: x1 plays the tape's pitch");
        expect(near(zcHz(b), 882.0), "deck: x2 plays it an octave up");
        expect(s2 > 1.8 * s1, "deck: x2 runs through twice the tape");
    }
    std::error_code ec;
    fs::remove(wav, ec);
}

// The program tape under an ACCELERATOR keeps the recorder's speed: the deck
// counts the crystal's (beam) cycles, not the CPU's (Memory::
// cassetteAdvanceCycles). A SAVE run at 4x records the pulse the machine's
// time says, not one four times too long.
void testCassetteUnderAccelerator()
{
    Memory mem;
    CassetteDevice deck;
    mem.setCassetteDevice(&deck);
    deck.armRecording();
    (void)deck.toggleOutput();
    mem.setVideoClockRatio(0.25);                         // a 4x accelerator
    for (int i = 0; i < 1000; ++i) mem.advanceCycles(4);  // 4000 CPU cycles
    (void)deck.toggleOutput();
    const auto rec = deck.copyRecording();
    const uint32_t got = rec.durations.empty() ? 0 : rec.durations.back();
    std::printf("tape under 4x: 4000 CPU cycles recorded as %u\n", got);
    expect(got >= 990 && got <= 1010, "tape: under 4x the deck counts the crystal's 1000 cycles");
    mem.setVideoClockRatio(1.0);
    for (int i = 0; i < 1000; ++i) mem.advanceCycles(4);
    (void)deck.toggleOutput();
    const auto rec2 = deck.copyRecording();
    expect(!rec2.durations.empty() && rec2.durations.back() == 4000, "tape: at 1x the CPU's cycles, as before");
}

} // namespace

int main()
{
    std::printf("host_pacing_law\n");
    std::printf("pacedRenderRate x1 %u, x2 %u, x0.5 %u\n", pom2::pacedRenderRate(kSr, 1.0),
                pom2::pacedRenderRate(kSr, 2.0), pom2::pacedRenderRate(kSr, 0.5));
    expect(pom2::pacedRenderRate(kSr, 1.0) == kSr && pom2::hostPacing(kNtsc, kNtsc) == 1.0,
           "k is exactly 1 when the two clocks are one number");
    expect(pom2::hostPacing(kNtsc, 0.0) == 1.0, "k is 1 while the machine clock is unknown");
    testAyCards();
    testAyX1Identical();
    testAySlowMotion();
    testSpeaker();
    testStockTimelineCards();
    testPacingMovesWithThePair();
    testEchoSsi263();
    testPorteParole();
    testEchoPlusTms();
    testSc01a();
    testBudgetNearX1KeepsTheMachineClock();
    testSscIdleInterruptKeepsTheGuestBaud();
    testPrinterMechanismIsAssociative();
    testPrinterNoise();
    testCassetteDeckPacing();
    testCassetteUnderAccelerator();
    std::printf("host_pacing_law: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
