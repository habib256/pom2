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

// The SSI263's snapshot does not say which voice spoke (LIBRETRO-SSI263-STATE).
//
// The snapshot carries the recorded voice's playback cursor, because the
// libretro core restores a state every frame under run-ahead and a rollback
// must replay the same speech. Until 2026-12-22 only the recorded voice moved
// that cursor: the same program, the same inputs, saved a different state
// with `ssi263a.bin` present (the chip-model voice) or with the formant voice,
// so two netplay peers with different `system/pom2` folders disagreed.
// Now every voice walks it (`Ssi263::renderRecorded` with no output).
//
// The same script is run under the three voices, untimed (Cricket / Echo)
// and timed (Sound II / Phasor) and through the x2 squeeze; the snapshot is
// compared after every step. The native voice runs on a made-up parameter
// table installed with its own SHA-256, so no dump is needed. Its own
// process: the table is process-wide and one-shot.
//
// Fails before the fix: the formant and native snapshots keep the cursor
// where the last register write left it (offset 0) while the recorded one
// has walked on.

#include "Sha256.h"
#include "Ssi263.h"
#include "Ssi263Native.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using pom2::Ssi263;
using pom2::Ssi263NativeVoice;

namespace {

int g_failures = 0;
void check(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL: %s\n", what); ++g_failures; }
}

constexpr uint32_t kRate = 44100;
constexpr double   kCps  = 1022727.0 / 44100.0;   // cycles per host sample

using Trace = std::vector<std::vector<uint8_t>>;

std::vector<uint8_t> snap(const Ssi263& chip)
{
    std::vector<uint8_t> o;
    chip.appendSnapshot(o);
    return o;
}

double rms(const std::vector<float>& x)
{
    double s = 0;
    for (float v : x) s += static_cast<double>(v) * v;
    return x.empty() ? 0.0 : std::sqrt(s / static_cast<double>(x.size()));
}

// One script, untimed: the card writes the chip and calls fillAudio.
Trace untimedScript(double* level)
{
    Trace t;
    Ssi263 chip;
    chip.reset();
    std::vector<float> out(700);
    auto render = [&](int buffers, double pacing) {
        for (int b = 0; b < buffers; ++b) {
            std::fill(out.begin(), out.end(), 0.0f);
            chip.fillAudio(out.data(), static_cast<int>(out.size()), kRate, pacing);
            if (level) *level = std::max(*level, rms(out));
            t.push_back(snap(chip));
        }
    };
    chip.write(Ssi263::REG_INFLECT, 0x51);
    chip.write(Ssi263::REG_RATEINF, 0xA8);
    chip.write(Ssi263::REG_FILFREQ, 0xE7);
    chip.write(Ssi263::REG_DURPHON, 0x80 | 0x0E);
    chip.write(Ssi263::REG_CTTRAMP, 0x5C);
    render(6, 1.0);
    chip.write(Ssi263::REG_DURPHON, 0x40 | 0x21);     // another phoneme, another DUR
    render(5, 1.0);
    chip.write(Ssi263::REG_FILFREQ, 0xFF);            // silence: the cursor still runs
    render(3, 1.0);
    chip.write(Ssi263::REG_FILFREQ, 0xE7);
    render(4, 2.0);                                   // x2: the squeeze path
    chip.write(Ssi263::REG_CTTRAMP, 0xDC);            // power-down
    render(2, 1.0);
    chip.write(Ssi263::REG_DURPHON, 0x00 | 0x0E);     // DUR 0: the 5-sample walk
    chip.write(Ssi263::REG_CTTRAMP, 0x5C);            // up again, restart
    render(6, 1.0);
    return t;
}

// The same, timed: every store is also queued at its cycle, and the audio
// side renders through fillAudioTimed with a write landing mid-buffer.
Trace timedScript(double* level)
{
    Trace t;
    Ssi263 chip;
    chip.reset();
    chip.prepareTimedPlayback();
    uint64_t cycle = 1000;
    double   audioCycle = 0.0;
    std::vector<float> out(600);
    auto store = [&](uint8_t reg, uint8_t val) {
        chip.write(reg, val);
        chip.queuePlaybackEvent(reg, val, cycle);
        cycle += 37;
    };
    auto render = [&](int buffers, double pacing) {
        for (int b = 0; b < buffers; ++b) {
            std::fill(out.begin(), out.end(), 0.0f);
            chip.fillAudioTimed(out.data(), static_cast<int>(out.size()), kRate,
                                audioCycle, kCps * pacing, pacing);
            audioCycle += static_cast<double>(out.size()) * kCps * pacing;
            if (level) *level = std::max(*level, rms(out));
            t.push_back(snap(chip));
        }
        cycle = static_cast<uint64_t>(audioCycle) + 4000;   // the next writes land mid-buffer
    };
    store(Ssi263::REG_INFLECT, 0x51);
    store(Ssi263::REG_RATEINF, 0xA8);
    store(Ssi263::REG_FILFREQ, 0xE7);
    store(Ssi263::REG_DURPHON, 0x80 | 0x0E);
    store(Ssi263::REG_CTTRAMP, 0x5C);
    render(6, 1.0);
    store(Ssi263::REG_DURPHON, 0xC0 | 0x21);
    render(5, 1.0);
    store(Ssi263::REG_DURPHON, 0x80 | 0x0E);
    render(4, 2.0);
    store(Ssi263::REG_CTTRAMP, 0xDC);
    render(2, 1.0);
    store(Ssi263::REG_CTTRAMP, 0x5C);
    render(5, 1.0);
    return t;
}

bool cursorMoved(const Trace& t)
{
    // Bytes 18-25 of a snapshot are the cursor's offset (appendSnapshot).
    for (const auto& s : t)
        for (int i = 18; i < 26; ++i)
            if (s[static_cast<size_t>(i)] != 0) return true;
    return false;
}

void compare(const Trace& ref, const Trace& other, const char* what)
{
    check(ref.size() == other.size(), what);
    for (size_t i = 0; i < ref.size() && i < other.size(); ++i) {
        if (ref[i] != other[i]) {
            std::printf("  %s: snapshot %zu differs\n", what, i);
            check(false, what);
            return;
        }
    }
}

}  // namespace

int main()
{
    std::printf("ssi263_voice_state\n");
    // A made-up table that voices phoneme $0E (the row ssi263_native and
    // ssi263_rom_refresh use), not the chip's; gated by its own SHA-256.
    std::vector<uint8_t> image(Ssi263NativeVoice::kImageBytes, 0);
    const uint8_t row[8] = {0xF0, 0x31, 0x0E, 0xB0, 0x00, 0xF0, 0x00, 0x00};
    std::memcpy(&image[8 * 0x0E], row, sizeof(row));
    const std::string sha = pom2::sha256Hex(image.data(), image.size());
    std::string why;
    check(Ssi263NativeVoice::installParameterRom(image.data(), image.size(), &why, sha.c_str()),
          "the made-up parameter table installs");

    const Ssi263::Voice voices[] = {Ssi263::Voice::Recorded, Ssi263::Voice::Formant,
                                    Ssi263::Voice::Native};
    const char* names[] = {"recorded", "formant", "native"};
    Trace untimed[3], timed[3];
    for (int v = 0; v < 3; ++v) {
        Ssi263::setVoice(voices[v]);
        check(Ssi263::effectiveVoice() == voices[v], "the voice is the one asked for");
        double lu = 0.0, lt = 0.0;
        untimed[v] = untimedScript(&lu);
        timed[v]   = timedScript(&lt);
        if (!(lu > 1e-3 && lt > 1e-3)) {
            std::printf("  %s voice made no sound (%.5f / %.5f)\n", names[v], lu, lt);
            check(false, "every voice speaks in the script");
        }
    }
    Ssi263::setVoice(Ssi263::Voice::Recorded);
    check(cursorMoved(untimed[0]) && cursorMoved(timed[0]),
          "the recorded cursor moves in the script (the comparison is not vacuous)");
    compare(untimed[0], untimed[1], "untimed: formant snapshot = recorded snapshot");
    compare(untimed[0], untimed[2], "untimed: native snapshot = recorded snapshot");
    compare(timed[0], timed[1], "timed: formant snapshot = recorded snapshot");
    compare(timed[0], timed[2], "timed: native snapshot = recorded snapshot");
    if (g_failures == 0)
        std::printf("  ok: the snapshot is the same bytes under the three voices, "
                    "untimed, timed and at x2\nPASS\n");
    return g_failures == 0 ? 0 : 1;
}
