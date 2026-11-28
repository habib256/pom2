// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ssi263_native — the third SSI 263 voice (Ssi263Native.h): the chip computed
// from its parameter ROM and the SC-02 circuit, ported from AppleWin
// 3f2fe6612d.
//
// Two halves. The first needs no dump: it drives the engine with a table
// POM2 makes up here (one vowel-like row; NOT the chip's), so the data-sheet
// formulas the model is built on — [B] Inflection Frequency = XCK /
// (8 x (4096 - I)) — are pinned in every build, and so is the fallback: no
// ROM, no native voice, the recordings speak. The second half runs the real
// parameter ROM (roms/ssi263a.bin, or $POM2_SSI263_ROM) when it is present
// and SKIPs that half otherwise: the dump is not in the repository, and not
// yet in POM2's firmware archive either (DEV § SSI263, the voices).

#include "Ssi263.h"
#include "Ssi263Native.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using pom2::Ssi263;
using pom2::Ssi263NativeVoice;

namespace {

constexpr double kXck = 1022727.0;   // NTSC phase 0, the cards' XCK

// One made-up row (phoneme $0E), everything else zero. Upper nibble = target,
// low nibble = TPARM bits, laid out as the ROM is (Ssi263Native.h). The
// values are chosen to voice something, not taken from any chip.
std::vector<uint8_t> makeTable()
{
    std::vector<uint8_t> t(Ssi263NativeVoice::kTableBytes, 0);
    const uint8_t row[8] = {0xF0, 0x31, 0x0E, 0xB0, 0x00, 0xF0, 0x00, 0x00};
    std::memcpy(&t[8 * 0x0E], row, sizeof(row));
    return t;
}

// Fundamental by normalised autocorrelation, searched over 50-400 Hz.
double pitchHz(const std::vector<float>& x, double rate)
{
    double mean = 0;
    for (float v : x) mean += v;
    mean /= static_cast<double>(x.size());
    std::vector<double> y(x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = x[i] - mean;
    const int lo = static_cast<int>(rate / 400.0), hi = static_cast<int>(rate / 50.0);
    std::vector<double> r(static_cast<size_t>(hi + 1), -1.0);
    double bestR = -1e30;
    for (int lag = lo; lag <= hi; ++lag) {
        double num = 0, e0 = 0, e1 = 0;
        for (size_t i = 0; i + lag < y.size(); ++i) {
            num += y[i] * y[i + lag];
            e0 += y[i] * y[i];
            e1 += y[i + lag] * y[i + lag];
        }
        r[static_cast<size_t>(lag)] = num / std::sqrt(e0 * e1 + 1e-30);
        bestR = std::max(bestR, r[static_cast<size_t>(lag)]);
    }
    // A periodic signal correlates as well at 2T, 3T...: take the FIRST local
    // peak within 10 % of the best, not the best (an octave error otherwise).
    int best = lo;
    for (int lag = lo + 1; lag < hi; ++lag) {
        const double v = r[static_cast<size_t>(lag)];
        if (v >= 0.9 * bestR && v >= r[static_cast<size_t>(lag - 1)] &&
            v >= r[static_cast<size_t>(lag + 1)]) { best = lag; break; }
    }
    // Parabolic refinement around the peak.
    auto ac = [&](int lag) {
        double num = 0;
        for (size_t i = 0; i + lag < y.size(); ++i) num += y[i] * y[i + lag];
        return num;
    };
    const double a = ac(best - 1), b = ac(best), c = ac(best + 1);
    const double denom = a - 2 * b + c;
    const double shift = denom != 0 ? 0.5 * (a - c) / denom : 0.0;
    return rate / (best + shift);
}

double rms(const float* x, size_t n)
{
    double s = 0;
    for (size_t i = 0; i < n; ++i) s += static_cast<double>(x[i]) * x[i];
    return std::sqrt(s / static_cast<double>(n));
}

// 12-bit inflection → (INFLECT, RATEINF low nibble) per the data sheet's
// Register Input Formats: I11 = R/I bit 3, I10-I3 = INFLECT, I2-I0 = R/I 2-0.
void splitInflection(int i, uint8_t& inflect, uint8_t& rateLow)
{
    inflect = static_cast<uint8_t>((i >> 3) & 0xFF);
    rateLow = static_cast<uint8_t>(((i >> 8) & 0x08) | (i & 0x07));
}

std::vector<float> engineRender(Ssi263NativeVoice& v, int frames, uint32_t rate)
{
    std::vector<float> out(static_cast<size_t>(frames));
    uint64_t phase = 0;
    for (int n = 0; n < frames; ++n) {
        const uint64_t acc = phase + static_cast<uint64_t>(kXck);
        v.advance(static_cast<uint32_t>(acc / rate));
        phase = acc % rate;
        out[static_cast<size_t>(n)] = static_cast<float>(v.sample()) / 32768.0f;
    }
    return out;
}

void testPitchFollowsTheDataSheet()
{
    const auto table = makeTable();
    for (const int target : {100, 200}) {
        const int inflection = 4096 - static_cast<int>(std::lround(kXck / (8.0 * target)));
        uint8_t inf = 0, low = 0;
        splitInflection(inflection, inf, low);
        Ssi263NativeVoice v(table.data());
        v.write(Ssi263::REG_CTTRAMP, 0x80);
        v.write(Ssi263::REG_DURPHON, 0x80 | 0x0E);      // function 10: immediate inflection
        v.write(Ssi263::REG_INFLECT, inf);
        v.write(Ssi263::REG_RATEINF, static_cast<uint8_t>(0xA0 | low));
        v.write(Ssi263::REG_FILFREQ, 0xE7);
        v.write(Ssi263::REG_CTTRAMP, 0x5C);              // CTL H->L: speak
        engineRender(v, 8000, 44100);                    // let the transition settle
        const auto x = engineRender(v, 16384, 44100);
        const double expected = kXck / (8.0 * (4096 - inflection));
        const double got = pitchHz(x, 44100.0);
        std::printf("  pitch: I=%d expected %.2f Hz, got %.2f Hz (rms %.4f)\n",
                    inflection, expected, got, rms(x.data(), x.size()));
        assert(rms(x.data(), x.size()) > 1e-4);
        assert(std::fabs(got - expected) / expected < 0.02);
    }
    std::printf("  ok: the glottal source runs at XCK / (8 x (4096 - I))\n");
}

void testGlideRunsInEveryFunction()
{
    // [D] AppleWin SSI263Synth.cpp @ 3f2fe6612d: the glide counters "run in
    // all function modes", power-down included. The dormancy test that lets
    // POM2 stop clocking a silent chip asked for a settled glide only in
    // function 3, so a slide left running in function 1 or 2 froze where it
    // was, and the next transitioned phone started from there (bug hunt
    // 2026-11-29). Fails before the fix: glideSettled() was true at once.
    const auto table = makeTable();
    Ssi263NativeVoice v(table.data());
    v.write(Ssi263::REG_CTTRAMP, 0x80);
    v.write(Ssi263::REG_INFLECT, 0x10);
    v.write(Ssi263::REG_RATEINF, 0xF0);
    v.write(Ssi263::REG_DURPHON, 0xC0 | 0x0E);           // function 11: transitioned
    v.write(Ssi263::REG_CTTRAMP, 0x5C);                  // CTL H->L: glide seeded at $10
    assert(v.glideSettled());
    v.write(Ssi263::REG_INFLECT, 0xF0);                  // a long slide to $F0
    v.write(Ssi263::REG_CTTRAMP, 0xDC);                  // power down...
    v.write(Ssi263::REG_DURPHON, 0x80 | 0x0E);
    v.write(Ssi263::REG_CTTRAMP, 0x5C);                  // ...function 10 latched
    v.write(Ssi263::REG_CTTRAMP, 0xDC);                  // and down again
    assert(!v.glideSettled());                           // $10 -> $F0 still to run
    for (int i = 0; i < 400 && !v.glideSettled(); ++i) v.advance(100000);
    assert(v.glideSettled());
    std::printf("  ok: the glide runs to its target in every function\n");
}

void testNoTableIsSilence()
{
    Ssi263NativeVoice v(nullptr);   // and no ROM installed in this half
    assert(!v.hasTable());
    v.write(Ssi263::REG_DURPHON, 0x80 | 0x0E);
    v.write(Ssi263::REG_CTTRAMP, 0x5C);
    v.advance(100000);
    assert(v.sample() == 0);
    std::printf("  ok: no parameter table, no sound\n");
}

void testInstallRefusesAnotherImage()
{
    std::vector<uint8_t> image(Ssi263NativeVoice::kImageBytes, 0);
    const auto table = makeTable();
    std::memcpy(image.data(), table.data(), table.size());
    std::string why;
    assert(!Ssi263NativeVoice::installParameterRom(image.data(), image.size(), &why));
    assert(why.find("SHA-256") != std::string::npos);
    assert(!Ssi263NativeVoice::installParameterRom(image.data(), 512, &why));
    assert(Ssi263NativeVoice::parameterTable() == nullptr);
    std::printf("  ok: a 2 KiB image that is not the SSI-263A's is refused\n");
}

void renderChip(Ssi263& chip, std::vector<float>& out, uint32_t rate)
{
    std::fill(out.begin(), out.end(), 0.0f);
    chip.fillAudio(out.data(), static_cast<int>(out.size()), rate);
}

void speak(Ssi263& chip, uint8_t phoneme)
{
    chip.write(Ssi263::REG_INFLECT, 0x51);
    chip.write(Ssi263::REG_RATEINF, 0xA8);
    chip.write(Ssi263::REG_FILFREQ, 0xE7);
    chip.write(Ssi263::REG_DURPHON, static_cast<uint8_t>(0x80 | phoneme));
    chip.write(Ssi263::REG_CTTRAMP, 0x5C);
}

void testWithoutRomTheRecordingsSpeak()
{
    assert(!Ssi263::nativeAvailable());
    assert(Ssi263::voiceFromSetting("") == Ssi263::Voice::Recorded);
    assert(Ssi263::voiceFromSetting("auto") == Ssi263::Voice::Recorded);
    assert(Ssi263::voiceFromSetting("native") == Ssi263::Voice::Native);
    assert(std::string(Ssi263::voiceSettingName(Ssi263::Voice::Native)) == "native");
    std::vector<float> a(4096), b(4096);
    Ssi263::setVoice(Ssi263::Voice::Recorded);
    {
        Ssi263 chip; chip.reset(); speak(chip, 0x0E); renderChip(chip, a, 44100);
    }
    Ssi263::setVoice(Ssi263::Voice::Native);
    assert(Ssi263::effectiveVoice() == Ssi263::Voice::Recorded);
    {
        Ssi263 chip; chip.reset(); speak(chip, 0x0E); renderChip(chip, b, 44100);
    }
    assert(a == b && rms(a.data(), a.size()) > 0.01);
    Ssi263::setVoice(Ssi263::Voice::Recorded);
    std::printf("  ok: \"native\" without the ROM renders the recordings, sample for sample\n");
}

// ─── With the real parameter ROM ─────────────────────────────────────────

std::string romPath()
{
    if (const char* e = std::getenv("POM2_SSI263_ROM")) return e;
    return Ssi263NativeVoice::kRomPath;
}

void testRealRom()
{
    std::string why;
    const std::string path = romPath();
    if (!std::ifstream(path, std::ios::binary)) {
        std::printf("SKIP ssi263_native: %s is not here — the native voice's ROM half "
                    "did not run (the dump is not in the repository)\n", path.c_str());
        return;
    }
    if (!Ssi263NativeVoice::loadParameterRomFile(path, &why)) {
        std::fprintf(stderr, "ssi263_native: %s refused: %s\n", path.c_str(), why.c_str());
        std::abort();
    }
    assert(Ssi263::nativeAvailable());
    assert(Ssi263::voiceFromSetting("") == Ssi263::Voice::Native);
    assert(Ssi263::voiceFromSetting("recorded") == Ssi263::Voice::Recorded);

    const uint32_t rate = 44100;
    // AH ($0E) at AppleWin's surrogate setting: function 10, I = $51/$A8.
    std::vector<float> native(rate / 2), recorded(rate / 2);
    Ssi263::setVoice(Ssi263::Voice::Native);
    {
        Ssi263 chip; chip.reset(); speak(chip, 0x0E);
        renderChip(chip, native, rate);
        // Deterministic: the same writes, the same samples.
        Ssi263 twin; twin.reset(); speak(twin, 0x0E);
        std::vector<float> again(native.size());
        renderChip(twin, again, rate);
        assert(again == native);
        // CTL high: the excitation stops and the tract rings down.
        chip.write(Ssi263::REG_CTTRAMP, 0xDC);
        std::vector<float> down(rate / 2);
        renderChip(chip, down, rate);
        const double tail = rms(down.data() + down.size() / 2, down.size() / 2);
        const double voiced = rms(native.data() + native.size() / 2, native.size() / 2);
        std::printf("  native AH rms %.4f, after CTL=1 %.6f\n", voiced, tail);
        assert(tail < voiced / 30.0);
        // Powered down and settled, the model stops being clocked (POM2 cost
        // policy) — and lowering CTL brings the held vowel back.
        renderChip(chip, down, rate);
        assert(chip.nativeDormant());
        chip.write(Ssi263::REG_CTTRAMP, 0x5C);
        renderChip(chip, down, rate);
        assert(!chip.nativeDormant());
        assert(rms(down.data() + down.size() / 2, down.size() / 2) > voiced / 4.0);
    }
    Ssi263::setVoice(Ssi263::Voice::Recorded);
    {
        Ssi263 chip; chip.reset(); speak(chip, 0x0E);
        renderChip(chip, recorded, rate);
    }
    const double rn = rms(native.data() + native.size() / 2, native.size() / 2);
    const double rr = rms(recorded.data() + recorded.size() / 2, recorded.size() / 2);
    for (float s : native) assert(std::isfinite(s) && std::fabs(s) <= 1.0f);
    const double db = 20.0 * std::log10(rn / rr);
    std::printf("  native vs recorded AH level: %+.1f dB\n", db);
    assert(std::fabs(db) < 6.0);

    // Pitch: function 10 (immediate) follows [B] XCK / (8 x (4096 - I)).
    // I = $A8 bit 3 -> I11 = 1, INFLECT $51 -> I10-I3, $A8 & 7 = 0.
    const int inflection = 0x800 | (0x51 << 3);
    const double expected = kXck / (8.0 * (4096 - inflection));
    const double got = pitchHz(std::vector<float>(native.begin() + native.size() / 2, native.end()),
                               rate);
    std::printf("  native AH pitch %.2f Hz, data sheet %.2f Hz\n", got, expected);
    assert(std::fabs(got - expected) / expected < 0.02);

    // The untimed path (Cricket/Echo) hands the model every store, in order.
    // A driver leaves transitioned inflection (function 11) for immediate
    // (10) with a CTL pulse and raises the pitch, all inside one buffer: the
    // new pitch must sound at once. Until 2026-11-29 the path forwarded only
    // the registers that had CHANGED by the render — CTTRAMP, back to its
    // old value, never reached the model, function 11 stayed latched, and
    // the pitch crawled up the glide instead (bug hunt 2026-11-29).
    {
        Ssi263::setVoice(Ssi263::Voice::Native);
        Ssi263 chip; chip.reset();
        chip.write(Ssi263::REG_INFLECT, 0x51);                 // ~91 Hz
        chip.write(Ssi263::REG_RATEINF, 0xA8);
        chip.write(Ssi263::REG_FILFREQ, 0xE7);
        chip.write(Ssi263::REG_DURPHON, 0xC0 | 0x0E);          // function 11
        chip.write(Ssi263::REG_CTTRAMP, 0x5C);
        std::vector<float> buf(rate / 4);
        renderChip(chip, buf, rate);
        chip.write(Ssi263::REG_CTTRAMP, 0xDC);                 // CTL pulse...
        chip.write(Ssi263::REG_DURPHON, 0x80 | 0x0E);
        chip.write(Ssi263::REG_CTTRAMP, 0x5C);                 // ...function 10
        chip.write(Ssi263::REG_INFLECT, 0xA9);                 // and a higher pitch
        renderChip(chip, buf, rate);
        Ssi263::setVoice(Ssi263::Voice::Recorded);
        const double pulseWant = kXck / (8.0 * (4096 - (0x800 | (0xA9 << 3))));
        const double pulseGot = pitchHz(std::vector<float>(buf.begin() + buf.size() / 2, buf.end()), rate);
        std::printf("  CTL pulse to function 10: pitch %.2f Hz, wanted %.2f Hz\n", pulseGot, pulseWant);
        assert(std::fabs(pulseGot - pulseWant) / pulseWant < 0.02);
        std::printf("  ok: a CTL pulse inside one untimed buffer reaches the model\n");
    }

    // The timed path (Sound II, Phasor) speaks too, at its stamps.
    Ssi263::setVoice(Ssi263::Voice::Native);
    {
        Ssi263 chip; chip.reset();
        chip.prepareTimedPlayback();
        const double cps = kXck / rate;
        const uint8_t seq[][2] = {{1, 0x51}, {2, 0xA8}, {4, 0xE7}, {0, 0x80 | 0x0E}, {3, 0x5C}};
        for (const auto& w : seq) {
            chip.write(w[0], w[1]);
            chip.queuePlaybackEvent(w[0], w[1], 22050);   // half a buffer in
        }
        std::vector<float> buf(rate / 2, 0.0f);
        chip.fillAudioTimed(buf.data(), static_cast<int>(buf.size()), rate, 0.0, cps);
        const size_t edge = static_cast<size_t>(22050 / cps);
        assert(rms(buf.data(), edge - 1) == 0.0);            // nothing before the stamp
        assert(rms(buf.data() + edge, buf.size() - edge) > 1e-3);
    }
    Ssi263::setVoice(Ssi263::Voice::Recorded);
    std::printf("  ok: the SSI-263A parameter ROM speaks (level, pitch, CTL, timed path)\n");
}

}  // namespace

int main()
{
    std::printf("Ssi263 native voice test\n");
    testPitchFollowsTheDataSheet();
    testGlideRunsInEveryFunction();
    testNoTableIsSilence();
    testInstallRefusesAnotherImage();
    testWithoutRomTheRecordingsSpeak();
    testRealRom();
    std::printf("PASS\n");
    return 0;
}
