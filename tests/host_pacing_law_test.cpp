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

#include "AlfMusicCard.h"
#include "Dac8Audio.h"
#include "EchoPlusCard.h"
#include "EchoPlusTMS5220Card.h"
#include "HostPacing.h"
#include "M6502.h"
#include "Memory.h"
#include "Mockingboard.h"
#include "PhasorCard.h"
#include "PorteParoleCard.h"
#include "SamCard.h"
#include "SlotBus.h"
#include "SpeakerDevice.h"
#include "SuperSerialCard.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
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

// ── The speech chips: x2 renders what x1 renders, compressed by two ───────

// Cricket / Echo: the SSI263's recorded voice, untimed path. At x2 the voice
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
    testEchoSsi263();
    testPorteParole();
    testEchoPlusTms();
    testSscIdleInterruptKeepsTheGuestBaud();
    std::printf("host_pacing_law: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
