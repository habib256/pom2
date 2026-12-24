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

// The cassette stream decoder follows the host sample rate — bug hunt #19.
//
// A stream-mode tape is decoded by miniaudio into the rate the decoder was
// OPENED with (`ma_decoder_config_init(..., audioOutputSampleRate)` in
// `loadAudioStream`). `setAudioOutputSampleRate` only assigned the field, so
// once a decoder was open the rate was baked in: every later change — and
// AudioDevice issues one through `RateAware::setSampleRate` whenever it
// negotiates the device's real rate, which on this machine is 48000 against
// the 44100 default — left the decoder converting to the OLD rate while all
// the cassette's timing used the NEW one.
//
// The audible result is a tape that plays at the wrong speed: 44100/48000 =
// 8.8 % slow, which drags the 770 Hz / 2 kHz half-cycles a guest LOAD
// measures straight out of their windows. An I/O ERROR on a tape that is
// fine.
//
// The invariant that catches it needs no ear: a tape is a fixed number of
// SECONDS. Changing the host rate must not change how long the tape is.

#include "TestTempPath.h"
#include "CassetteDevice.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;

void putU16(std::vector<uint8_t>& o, uint16_t v) {
    o.push_back(uint8_t(v)); o.push_back(uint8_t(v >> 8));
}
void putU32(std::vector<uint8_t>& o, uint32_t v) {
    for (int i = 0; i < 4; ++i) o.push_back(uint8_t(v >> (8 * i)));
}

// 16-bit mono PCM at 44100 Hz, one second by default. The square wave
// makes the next sample after a speed change independently predictable.
std::string writeWav(const fs::path& path, uint32_t frames = 44100)
{
    constexpr uint32_t rate = 44100;
    std::vector<int16_t> samples(frames);
    for (uint32_t i = 0; i < frames; ++i)
        samples[i] = ((i / 22) % 2) ? 16000 : -16000;

    const uint32_t dataSize = static_cast<uint32_t>(samples.size() * 2);
    std::vector<uint8_t> w;
    w.insert(w.end(), {'R','I','F','F'}); putU32(w, 36 + dataSize);
    w.insert(w.end(), {'W','A','V','E'});
    w.insert(w.end(), {'f','m','t',' '}); putU32(w, 16);
    putU16(w, 1);             // PCM
    putU16(w, 1);             // mono
    putU32(w, rate);
    putU32(w, rate * 2);      // byte rate
    putU16(w, 2);             // block align
    putU16(w, 16);            // bits/sample
    w.insert(w.end(), {'d','a','t','a'}); putU32(w, dataSize);
    for (int16_t s : samples) putU16(w, static_cast<uint16_t>(s));

    std::ofstream f(path, std::ios::binary);
    assert(f && "open temp WAV");
    f.write(reinterpret_cast<const char*>(w.data()),
            static_cast<std::streamsize>(w.size()));
    return path.string();
}

int g_failures = 0;
void check(bool ok, const char* what)
{
    if (ok) { std::printf("  ok: %s\n", what); return; }
    std::printf("FAIL: %s\n", what);
    ++g_failures;
}

void transportBoundaries(const fs::path& wav)
{
    const auto path = wav.string();
    const auto oneFrame = writeWav(wav.string() + ".short.wav", 1);
    std::vector<float> audio(44100);
    const auto mount = [&](CassetteDevice& deck) {
        deck.setAudioOutputSampleRate(44100);
        if (!deck.loadAudioStream(path)) {
            check(false, "mount the test stream");
            return false;
        }
        deck.playTape();
        return true;
    };
    const auto atFrame = [](const CassetteDevice& deck, double frame) {
        return std::fabs(deck.getPlaybackPositionSeconds() * 44100 - frame) < 0.01;
    };

    {
        CassetteDevice deck;
        if (!mount(deck)) return;
        deck.setHostPacing(2);
        deck.fillAudioBuffer(audio.data(), 4000);
        check(atFrame(deck, 8000), "the cursor excludes buffered read-ahead");
        deck.setHostPacing(1);
        deck.fillAudioBuffer(audio.data(), 44);
        bool continuous = true;
        for (int i = 0; i < 44; ++i) {
            const float expected = (((8000 + i) / 22) % 2 ? 1 : -1) * (16000.0f / 32768.0f) * 0.71f;
            continuous &= std::fabs(audio[i] - expected) < 0.001f;
        }
        check(continuous, "returning to normal speed keeps the next audible frame");
    }
    {
        CassetteDevice deck;
        deck.setAudioOutputSampleRate(44100);
        check(deck.loadAudioStream(oneFrame), "mount a one-frame stream");
        deck.playTape();
        deck.setHostPacing(0.5);
        deck.fillAudioBuffer(audio.data(), 1);
        const bool halfPlayed = deck.isPlaybackActive() && atFrame(deck, 0.5);
        deck.fillAudioBuffer(audio.data(), 1);
        check(halfPlayed && !deck.isPlaybackActive() && atFrame(deck, 1),
              "slow playback renders the terminal frame for its full duration");
    }
    {
        CassetteDevice deck;
        if (!mount(deck)) return;
        deck.fillAudioBuffer(audio.data(), 44100);
        check(!deck.isPlaybackActive() && atFrame(deck, 44100),
              "an exact-size final callback stops playback");
        deck.setAudioOutputSampleRate(48000);
        check(std::fabs(deck.getPlaybackPositionSeconds() - 1.0) < 0.0001,
              "changing the sample rate at EOF preserves the end position");
    }
    {
        CassetteDevice deck;
        if (!mount(deck)) return;
        deck.seekRelativeSeconds(0.25);
        deck.seekRelativeSeconds(std::numeric_limits<double>::quiet_NaN());
        const bool stayed = atFrame(deck, 11025);
        deck.seekRelativeSeconds(std::numeric_limits<double>::max());
        const bool reachedEnd = atFrame(deck, 44099);
        deck.seekRelativeSeconds(-std::numeric_limits<double>::max());
        check(reachedEnd && stayed && atFrame(deck, 0), "relative seeks clamp large offsets and ignore NaN");
    }
    {
        CassetteDevice deck;
        if (!mount(deck)) return;
        deck.fillAudioBuffer(audio.data(), 200);
        const bool failed = !deck.loadAudioStream(path + ".missing");
        deck.fillAudioBuffer(audio.data(), 100);
        check(failed && deck.hasLoadedTape() && deck.getLoadedTapePath() == path &&
                  deck.isPlaybackActive() && atFrame(deck, 300),
              "a failed replacement preserves the playing tape and its position");
    }
    {
        CassetteDevice deck;
        check(deck.commitDecodedTape({{100, 100}, true, "program.aci", "program tape"}),
              "mount the program tape fixture");
        deck.playTape();
        deck.readTapeInput();
        deck.advanceCycles(105);
        deck.rewindTape();
        check(deck.loadAudioStream(path) && !deck.isRewinding() && deck.getLoadInfo().empty() &&
                  deck.readTapeInput() == 0x80,
              "a new audio stream clears the old tape transport and description");
    }
#ifndef _WIN32
    {
        const fs::path moved = wav.string() + ".moved";
        const auto moveSource = writeWav(wav.string() + ".rename.wav");
        CassetteDevice deck;
        deck.setAudioOutputSampleRate(44100);
        check(deck.loadAudioStream(moveSource), "mount the stream before renaming its file");
        deck.playTape();
        deck.fillAudioBuffer(audio.data(), 200);
        fs::rename(moveSource, moved);
        deck.setAudioOutputSampleRate(48000);
        deck.fillAudioBuffer(audio.data(), 480);
        check(deck.hasLoadedTape() && deck.isPlaybackActive() && atFrame(deck, 641),
              "a failed rate renegotiation leaves the original decoder usable");
        fs::rename(moved, moveSource);
        deck.setAudioOutputSampleRate(48000);
        check(deck.getLoadedTransitionCount() == 48000 && deck.isPlaybackActive() &&
                  std::fabs(deck.getPlaybackPositionSeconds() - 641.0 / 44100) < 1.0 / 48000,
              "rate negotiation can retry once the source returns");
        fs::remove(moveSource);
    }
#endif
    {
        CassetteDevice deck;
        deck.toggleOutput(); // the recording's very first HIGH half-cycle
        deck.advanceCycles(120);
        deck.resetCpuSide();
        deck.advanceCycles(200);
        deck.toggleOutput();
        const auto recording = deck.copyRecording();
        check(recording.initialLevel && recording.durations == std::vector<uint32_t>{120, 200},
              "hard reset records the falling edge even during the first pulse");
    }
    fs::remove(oneFrame);
}

}  // namespace

int main()
{
    const fs::path wav =
        pom2test::tempDir() / "pom2_cassette_stream_rate.wav";
    writeWav(wav);

    CassetteDevice tape;
    tape.setAudioAvailable(true);
    tape.setAudioOutputSampleRate(44100);
    if (!tape.loadAudioStream(wav.string())) {
        std::printf("SKIP cassette_stream_rate: miniaudio cannot decode the "
                    "generated WAV (%s)\n", tape.getLastError().c_str());
        std::error_code ec; fs::remove(wav, ec);
        return 77;
    }

    const double lengthAt44 = tape.getPlaybackTotalSeconds();
    check(std::fabs(lengthAt44 - 1.0) < 0.01,
          "a one-second tape reads as one second at 44100");
    check(tape.getLoadedTransitionCount() == 44100,
          "…which is 44100 frames at 44100 Hz");

    // The device negotiates its real rate. On this machine that is 48000.
    tape.setAudioOutputSampleRate(48000);

    const double lengthAt48 = tape.getPlaybackTotalSeconds();
    std::printf("  tape length: %.4f s at 44100, %.4f s at 48000\n",
                lengthAt44, lengthAt48);
    // THE defect. Without the reopen the frame count stays 44100 while the
    // divisor becomes 48000, so the tape claims to be 0.919 s long and plays
    // 8.8 % fast.
    check(std::fabs(lengthAt48 - 1.0) < 0.01,
          "changing the host rate does not change how long the tape is");
    check(tape.getLoadedTransitionCount() == 48000,
          "the decoder was reopened AT the new rate (48000 frames)");

    // The reopen goes through the mount path, which disarms the deck; a rate
    // change is not a mount, so the loaded tape must still be there.
    check(tape.isAudioStreamMode() && tape.hasLoadedTape(),
          "the tape is still loaded after the reopen");
    check(tape.getLoadedTapePath() == wav.string(),
          "…and it is still the same tape");

    // A rate that changes nothing must not churn the decoder either.
    tape.setAudioOutputSampleRate(48000);
    check(tape.getLoadedTransitionCount() == 48000,
          "setting the same rate again is a no-op");

    transportBoundaries(wav);
    std::error_code ec; fs::remove(wav, ec);
    if (g_failures) return 1;
    std::puts("cassette_stream_rate OK");
    return 0;
}
