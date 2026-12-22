// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// adt_audio_codec — the cassette signal of the ADTPro Server's audio
// transport (adtpro/AdtAudioCodec.h), with no machine and no sound card:
//   * the encoder's half-cycles against the Monitor's format, value by value;
//   * bytes -> half-cycles -> bytes, and -> samples -> bytes at 44.1 and
//     48 kHz;
//   * the decoder against what a real line does to the signal: a DC offset,
//     an amplitude that changes, the other polarity, noise, a tape that runs
//     fast or slow, a low-pass (a cable, a cheap input);
//   * a signal built the way ADTPro's own server builds it ([D] ADTPro 2.1.0
//     `transport/audio/BytesToWav.java` @ 3580637b: whole samples per
//     half-cycle at 44.1 kHz, one 2200 Hz period as the sync bit), which the
//     decoder must read too — a recording made for ADTPro is the same tape;
//   * the WAV container, both ways.
// The Monitor ROM itself reading and writing this signal: `adt_cassette`.

#include "adtpro/AdtAudioCodec.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

using namespace pom2::adtaudio;
using Bytes = std::vector<uint8_t>;

namespace {

int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++g_fail; } } while (0)

Bytes pattern(std::size_t n, unsigned seed)
{
    Bytes b(n);
    uint32_t x = seed * 2654435761u + 1;
    for (auto& v : b) { x = x * 1664525u + 1013904223u; v = static_cast<uint8_t>(x >> 24); }
    return b;
}

// A deterministic noise source in [-1, 1].
struct Noise {
    uint32_t x = 12345;
    float next() { x = x * 1664525u + 1013904223u; return static_cast<float>(static_cast<int32_t>(x)) / 2147483648.0f; }
};

std::vector<Packet> decodeSamples(const std::vector<float>& s, uint32_t rate)
{
    SampleSlicer slicer(rate);
    HalfCycleDecoder d;
    // In uneven pieces, as a device delivers them.
    for (std::size_t at = 0; at < s.size();) {
        const std::size_t n = std::min<std::size_t>(s.size() - at, 1 + (at * 7) % 733);
        slicer.push(s.data() + at, n, d);
        at += n;
    }
    d.silence();
    std::vector<Packet> out;
    Packet p;
    while (d.take(p)) out.push_back(p);
    return out;
}

bool oneGood(const std::vector<Packet>& got, const Bytes& want)
{
    return got.size() == 1 && got[0].checksumOk && got[0].bytes == want;
}

// The signal as ADTPro's server renders it: `rate / (2 * f)` whole samples
// per half-cycle, a full-scale square (BytesToWav.onePeriod; its fractional
// "remainder" correction is left out — it adds a sample now and then).
std::vector<float> adtproRender(const Bytes& data, int leader)
{
    std::vector<float> out(2000, 0.0f);
    const auto period = [&out](int hz) {
        const int n = 44100 / (2 * hz);
        out.insert(out.end(), static_cast<std::size_t>(n), 0.99f);
        out.insert(out.end(), static_cast<std::size_t>(n), -0.99f);
    };
    const auto byteOut = [&period](uint8_t b) {
        for (int bit = 7; bit >= 0; --bit) period(((b >> bit) & 1) ? 1000 : 2000);
    };
    for (int i = 0; i < leader; ++i) period(770);
    period(2200);
    uint8_t sum = 0xFF;
    for (uint8_t b : data) { sum ^= b; byteOut(b); }
    byteOut(sum);
    period(200);
    out.insert(out.end(), 15000, 0.0f);
    return out;
}

} // namespace

int main()
{
    // ── The format, value by value ─────────────────────────────────────
    {
        const Bytes data{0xA5, 0x00};
        const std::vector<double> h = encodeHalfCycles(data.data(), data.size(), 3);
        // 3 leader cycles, the sync bit, 3 bytes of 16 half-cycles, the tail.
        CHECK(h.size() == 6 + 2 + 48 + 1);
        for (int i = 0; i < 6; ++i) CHECK(h[static_cast<std::size_t>(i)] == 650e-6);
        CHECK(h[6] == 200e-6 && h[7] == 250e-6);
        // $A5 = 1010 0101, MSB first: a '1' is two 500 usec half-cycles.
        const double want[8] = {500e-6, 250e-6, 500e-6, 250e-6, 250e-6, 500e-6, 250e-6, 500e-6};
        for (int bit = 0; bit < 8; ++bit) {
            CHECK(h[static_cast<std::size_t>(8 + bit * 2)] == want[bit]);
            CHECK(h[static_cast<std::size_t>(9 + bit * 2)] == want[bit]);
        }
        // The checksum: $FF ^ $A5 ^ $00 = $5A = 0101 1010.
        CHECK(checksum(data.data(), data.size()) == 0x5A);
        CHECK(h[8 + 32] == 250e-6 && h[8 + 34] == 500e-6);
        CHECK(checksum(nullptr, 0) == 0xFF);
        // Machine cycles: no drift over a long leader.
        const std::vector<uint32_t> c = toMachineCycles(encodeHalfCycles(data.data(), 2, 7000), 1020484.0);
        double total = 0;
        for (uint32_t v : c) total += v;
        double exact = 0;
        for (double v : encodeHalfCycles(data.data(), 2, 7000)) exact += v * 1020484.0;
        CHECK(std::fabs(total - exact) < 1.0);
        CHECK(c[0] == 663);   // 650 usec at 1 020 484 Hz
    }

    // ── bytes -> half-cycles -> bytes ──────────────────────────────────
    for (std::size_t n : {std::size_t(1), std::size_t(9), std::size_t(1200)}) {
        const Bytes data = pattern(n, static_cast<unsigned>(n));
        HalfCycleDecoder d;
        for (double h : encodeHalfCycles(data.data(), data.size())) d.push(h);
        Packet p;
        CHECK(d.take(p) && p.checksumOk && p.bytes == data);   // the tail ended it
        CHECK(!d.take(p));
    }
    {
        // A leader with no sync bit (the Apple's "delay" while it reads) is
        // no packet; a damaged byte is a packet with a bad checksum.
        HalfCycleDecoder d;
        for (int i = 0; i < 600; ++i) d.push(650e-6);
        d.silence();
        Packet p;
        CHECK(!d.take(p));
        const Bytes data = pattern(40, 4);
        std::vector<double> h = encodeHalfCycles(data.data(), data.size());
        const std::size_t b10 = 2 * kPacketLeaderCycles + 2 + 16 * 10;   // byte 10's first bit
        h[b10] = h[b10 + 1] = 500e-6 + 250e-6 - h[b10];
        for (double v : h) d.push(v);
        CHECK(d.take(p) && !p.checksumOk && p.bytes.size() == data.size());
        // Too short a leader: not taken for one.
        HalfCycleDecoder e;
        for (double v : encodeHalfCycles(data.data(), data.size(), 8)) e.push(v);
        e.silence();
        CHECK(!e.take(p));
    }

    // ── through samples, clean ─────────────────────────────────────────
    const Bytes data = pattern(600, 7);
    for (uint32_t rate : {44100u, 48000u, 22050u, 96000u}) {
        std::vector<float> s;
        renderSamples(encodeHalfCycles(data.data(), data.size()), rate, 0.8f, s);
        CHECK(oneGood(decodeSamples(s, rate), data));
    }

    // ── through samples, as a real line delivers them ──────────────────
    for (uint32_t rate : {44100u, 48000u}) {
        std::vector<float> clean;
        renderSamples(encodeHalfCycles(data.data(), data.size()), rate, 0.5f, clean);
        {   // the other polarity, and a DC offset
            std::vector<float> s = clean;
            for (float& v : s) v = -v + 0.3f;
            CHECK(oneGood(decodeSamples(s, rate), data));
        }
        {   // an amplitude that swings between 15 % and 100 %, slowly
            std::vector<float> s = clean;
            for (std::size_t i = 0; i < s.size(); ++i)
                s[i] *= 0.575f + 0.425f * std::sin(static_cast<float>(i) / static_cast<float>(rate) * 6.0f);
            CHECK(oneGood(decodeSamples(s, rate), data));
        }
        {   // a quiet signal (-30 dB) with noise 20 dB under it
            std::vector<float> s = clean;
            Noise noise;
            for (float& v : s) v = v * 0.06f + noise.next() * 0.003f;
            CHECK(oneGood(decodeSamples(s, rate), data));
        }
        {   // noise 14 dB under a full signal, and hum
            std::vector<float> s = clean;
            Noise noise;
            for (std::size_t i = 0; i < s.size(); ++i)
                s[i] += noise.next() * 0.1f +
                        0.1f * std::sin(static_cast<float>(i) / static_cast<float>(rate) * 6.2831853f * 50.0f);
            CHECK(oneGood(decodeSamples(s, rate), data));
        }
        {   // a low-pass at about 4 kHz: rounded edges
            std::vector<float> s = clean;
            const float a = 1.0f - std::exp(-6.2831853f * 4000.0f / static_cast<float>(rate));
            float y = 0.0f;
            for (float& v : s) { y += a * (v - y); v = y; }
            CHECK(oneGood(decodeSamples(s, rate), data));
        }
        {   // an AC-coupled input: a high-pass at 300 Hz droops every half-cycle
            std::vector<float> s = clean;
            const float a = 1.0f / (1.0f + 6.2831853f * 300.0f / static_cast<float>(rate));
            float x1 = 0.0f, y = 0.0f;
            for (float& v : s) { y = a * (y + v - x1); x1 = v; v = y; }
            CHECK(oneGood(decodeSamples(s, rate), data));
        }
        // A tape (or a clock) 4 % fast, 4 % slow, 10 % fast.
        for (double speed : {0.96, 1.04, 0.90}) {
            std::vector<double> h = encodeHalfCycles(data.data(), data.size());
            for (double& v : h) v *= speed;
            std::vector<float> s;
            renderSamples(h, rate, 0.5f, s);
            CHECK(oneGood(decodeSamples(s, rate), data));
        }
        {   // a duty cycle pushed to 60/40 (a comparator off centre)
            std::vector<double> h = encodeHalfCycles(data.data(), data.size());
            for (std::size_t i = 0; i + 1 < h.size(); i += 2) {
                const double shift = 0.1 * (h[i] + h[i + 1]) / 2;
                h[i] += shift;
                h[i + 1] -= shift;
            }
            std::vector<float> s;
            renderSamples(h, rate, 0.5f, s);
            CHECK(oneGood(decodeSamples(s, rate), data));
        }
    }

    // ── two transmissions on one recording, silence and a click between ─
    {
        const Bytes a = pattern(5, 1), b = pattern(300, 2);
        std::vector<float> s;
        renderSamples(encodeHalfCycles(a.data(), a.size()), 44100, 0.7f, s);
        s.insert(s.end(), 300, 0.9f);     // a click
        s.insert(s.end(), 8000, 0.0f);
        renderSamples(encodeHalfCycles(b.data(), b.size()), 44100, 0.7f, s);
        const std::vector<Packet> got = decodeSamples(s, 44100);
        CHECK(got.size() == 2 && got[0].bytes == a && got[1].bytes == b && got[0].checksumOk && got[1].checksumOk);
    }

    // ── ADTPro's own rendering of the tape ─────────────────────────────
    {
        const Bytes d2 = pattern(700, 11);
        CHECK(oneGood(decodeSamples(adtproRender(d2, 300), 44100), d2));
        CHECK(oneGood(decodeSamples(adtproRender(Bytes{0x06}, 300), 44100), Bytes{0x06}));
    }

    // ── the level meter ────────────────────────────────────────────────
    {
        std::vector<float> s;
        renderSamples(encodeHalfCycles(data.data(), 50, 2000), 44100, 0.5f, s, 0.0, 0.0);
        SampleSlicer slicer(44100);
        HalfCycleDecoder d;
        slicer.push(s.data(), 30000, d);
        CHECK(slicer.level() > 0.4f && slicer.level() < 0.75f);
        CHECK(d.leaderSeen() >= HalfCycleDecoder::kMinLeader);
        const std::vector<float> quiet(44100, 0.0f);
        slicer.push(quiet.data(), quiet.size(), d);
        CHECK(slicer.level() < 0.001f);
        CHECK(d.leaderSeen() == 0);
    }

    // ── the WAV container ──────────────────────────────────────────────
    {
        std::vector<float> s;
        renderSamples(encodeHalfCycles(data.data(), data.size()), 48000, 0.8f, s);
        const Bytes wav = wavFile(s, 48000);
        CHECK(wav.size() == 44 + s.size() * 2);
        CHECK(std::string(wav.begin(), wav.begin() + 4) == "RIFF" && wav[22] == 1 && wav[34] == 16);
        std::vector<float> back;
        uint32_t rate = 0;
        const char* why = "";
        CHECK(parseWav(wav, back, rate, why) && rate == 48000 && back.size() == s.size());
        CHECK(oneGood(decodeSamples(back, rate), data));
        // 8-bit unsigned stereo, an odd chunk before the data.
        Bytes w8{'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E',
                 'L', 'I', 'S', 'T', 3, 0, 0, 0, 1, 2, 3, 0,
                 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0, 0x44, 0xAC, 0, 0, 0x88, 0x58, 1, 0, 2, 0, 8, 0,
                 'd', 'a', 't', 'a', 0, 0, 0, 0};
        const uint32_t bytes = static_cast<uint32_t>(s.size() * 2);
        w8[w8.size() - 4] = static_cast<uint8_t>(bytes);
        w8[w8.size() - 3] = static_cast<uint8_t>(bytes >> 8);
        w8[w8.size() - 2] = static_cast<uint8_t>(bytes >> 16);
        w8[w8.size() - 1] = static_cast<uint8_t>(bytes >> 24);
        for (float v : s) {
            const auto u = static_cast<uint8_t>(std::lround(v * 100.0f) + 128);
            w8.push_back(u);
            w8.push_back(u);
        }
        CHECK(parseWav(w8, back, rate, why) && rate == 44100 && back.size() == s.size());
        CHECK(!parseWav(Bytes{'R', 'I', 'F', 'X'}, back, rate, why));
        Bytes compressed = wav;
        compressed[20] = 0x55;   // MP3 in a WAV
        CHECK(!parseWav(compressed, back, rate, why));
        // A chunk that claims more than the file holds ends the walk. On a
        // 32-bit size_t (the browser build) its end, 20 + $FFFFFFF8 + 0,
        // wrapped to 12 — the same chunk again, for ever. A 64-bit host
        // cannot show the hang: there the walk simply ran off the end.
        const Bytes junk{'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E',
                         'J', 'U', 'N', 'K', 0xF8, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0};
        why = "";
        CHECK(!parseWav(junk, back, rate, why));
        CHECK(std::string(why) == "the WAV file has no sound data");
    }

    if (g_fail) { std::fprintf(stderr, "%d check(s) failed\n", g_fail); return 1; }
    std::printf("adt_audio_codec: OK\n");
    return 0;
}
