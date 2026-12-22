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

// AUDIO-013 — the Mockingboard's music out of POM2, and back in.
//
// The VGM round trip is the acceptance: a real MockingboardCard is driven
// through its 6522s the way a music driver does, the capture is encoded, and
// a VGM READER WRITTEN HERE FROM THE SPECIFICATION (not POM2's encoder run
// backwards) must find the same register writes at the same 44.1 kHz sample
// positions. Then the YM5 frame view, the WAV writer and the capture ring.

#include "FullDisk.h"
#include "AyMusicExport.h"
#include "AyTraceReplay.h"
#include "AudioDevice.h"
#include "M6502.h"
#include "Memory.h"
#include "Mockingboard.h"
#include "WavRecorder.h"

#include <algorithm>
#include <cassert>
#include <cfenv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <tuple>
#include <vector>

namespace aym = pom2::aymusic;
namespace fs = std::filesystem;

namespace {

// ── An independent VGM reader ([B] VGM 1.71 specification) ─────────────────
struct Event { uint64_t sample; int chip; int reg; int val; };
bool operator==(const Event& a, const Event& b)
{
    return std::tie(a.sample, a.chip, a.reg, a.val) == std::tie(b.sample, b.chip, b.reg, b.val);
}

uint32_t le32(const std::vector<uint8_t>& b, std::size_t at)
{
    return static_cast<uint32_t>(b[at]) | static_cast<uint32_t>(b[at + 1]) << 8 |
           static_cast<uint32_t>(b[at + 2]) << 16 | static_cast<uint32_t>(b[at + 3]) << 24;
}

struct Vgm { uint32_t ayClock = 0; bool dual = false; uint32_t totalSamples = 0;
             std::vector<Event> events; uint64_t endSample = 0; };

Vgm readVgm(const std::vector<uint8_t>& b)
{
    Vgm v;
    assert(b.size() >= 0x100);
    assert(b[0] == 'V' && b[1] == 'g' && b[2] == 'm' && b[3] == ' ');
    assert(le32(b, 0x04) + 4 == b.size() && "EOF offset");
    assert(le32(b, 0x08) >= 0x151 && "AY8910 needs VGM 1.51+");
    v.totalSamples = le32(b, 0x18);
    const uint32_t clk = le32(b, 0x74);
    v.ayClock = clk & 0x3FFFFFFF;
    v.dual = (clk & 0x40000000) != 0;
    std::size_t p = 0x34 + le32(b, 0x34);
    uint64_t now = 0;
    for (;;) {
        assert(p < b.size());
        const uint8_t cmd = b[p++];
        if (cmd == 0x66) break;
        if (cmd == 0xA0) {
            const uint8_t aa = b[p], dd = b[p + 1];
            p += 2;
            v.events.push_back({ now, (aa & 0x80) ? 1 : 0, aa & 0x7F, dd });
        } else if (cmd == 0x61) { now += static_cast<uint64_t>(b[p] | b[p + 1] << 8); p += 2; }
        else if (cmd == 0x62) now += 735;
        else if (cmd == 0x63) now += 882;
        else if (cmd >= 0x70 && cmd <= 0x7F) now += static_cast<uint64_t>(cmd & 0x0F) + 1;
        else { std::fprintf(stderr, "unexpected VGM command $%02X\n", cmd); assert(false); }
    }
    assert(p == b.size());
    v.endSample = now;
    return v;
}

// ── Driving the card as a music driver does ────────────────────────────────
// [B] Mockingboard: VIA port A = the AY data bus, port B bits 0-2 = BC1,
// BDIR, /RESET. $07 latch address, $06 write, $04 inactive, $00 reset.
void via(MockingboardCard& c, int chip, uint8_t reg, uint8_t v)
{
    c.slotRomWrite(static_cast<uint8_t>((chip ? 0x80 : 0x00) | reg), v);
}
void ayWrite(MockingboardCard& c, int chip, uint8_t reg, uint8_t val)
{
    via(c, chip, 0x01, reg);  via(c, chip, 0x00, 0x07);  via(c, chip, 0x00, 0x04);
    via(c, chip, 0x01, val);  via(c, chip, 0x00, 0x06);  via(c, chip, 0x00, 0x04);
}
void ayReset(MockingboardCard& c, int chip)
{
    via(c, chip, 0x00, 0x00);  via(c, chip, 0x00, 0x04);
}
void setupVias(MockingboardCard& c)
{
    for (int chip = 0; chip < 2; ++chip) { via(c, chip, 0x03, 0xFF); via(c, chip, 0x02, 0x07); via(c, chip, 0x00, 0x04); }
}

uint64_t expectSample(uint64_t cyclesFromStart, double hz)
{
    return static_cast<uint64_t>(std::floor(static_cast<double>(cyclesFromStart) * 44100.0 / hz));
}

void testInspectorTrace()
{
    MockingboardCard card(4);
    card.setStandardClock(1000000);
    card.setCpuClock(1000000);
    setupVias(card);
    ayWrite(card, 0, 7, 0x3f);
    ayWrite(card, 0, 8, 0x10);
    ayWrite(card, 0, 11, 120);
    ayWrite(card, 0, 13, 8);
    card.startAyCapture(20000);
    card.startInspectorTrace();
    card.advanceCycles(800);
    ayWrite(card, 0, 11, 1);
    card.advanceCycles(800);
    ayWrite(card, 0, 13, 8);
    ayWrite(card, 0, 13, 8);
    aym::Capture trace;
    assert(!card.takeInspectorTrace(false, trace));
    card.advanceCycles(3000000);
    assert(card.takeInspectorTrace(false, trace));
    assert(card.ayCaptureActive());
    assert(trace.endCycle - trace.startCycle == 3000000);
    const auto replay = aym::replayTrace(trace, 0, 48000, false);
    assert(replay.envelopeWrites.size() == 3);
    assert(replay.envelopeWrites[2].reg == 13 && replay.envelopeWrites[1].val == replay.envelopeWrites[2].val);
    const auto& a = replay.voices[0];
    const auto& b = replay.voices[1];
    assert(a.audio.size() == 144000 && a.audio != b.audio);
    // On the 8913 the period reduction misses the match, but the
    // shape writes at 1600 restart both stages. EP=1 takes two ticks.
    // The following window samples the new ramp for the DAC.
    assert(a.envelope[1].cycle == 808 && b.envelope[1].cycle == 1600 + 3 * 8);
    const auto quiet = aym::replayTrace(trace, 1, 44100, true);
    assert(quiet.envelopeWrites.empty() && quiet.voices[0].audio.size() == 132300);
    assert(std::all_of(quiet.voices[0].audio.begin(), quiet.voices[0].audio.end(),
                       [](float x) { return x == 0; }));
    AudioDevice output(AudioDevice::OutputMode::Offline);
    output.setSuspended(true);
    output.setMasterVolume(1);
    output.playInspectorAudio({0.25f, -0.5f}, output.getActualSampleRate());
    float stereo[6]{};
    output.mixSources(stereo, 3);
    assert(stereo[0] == 0.25f && stereo[1] == stereo[0] &&
           stereo[2] == -0.5f && stereo[3] == stereo[2] && stereo[4] == 0);
    output.setMasterMuted(true);
    output.playInspectorAudio({0.8f}, output.getActualSampleRate());
    output.mixSources(stereo, 1);
    assert(stereo[0] == 0 && stereo[1] == 0);
    card.startInspectorTrace();
    card.advanceCycles(800);
    assert(card.takeInspectorTrace(true, trace) && trace.endCycle - trace.startCycle == 800);
}

void testVgmRoundTrip()
{
    MockingboardCard card(4);
    // A PAL machine, set as setVideoStandard sets every card: the CPU and
    // the bus at the standard's clock, so a CPU cycle is a bus tick.
    card.setCpuClock(1015625.0);
    card.setStandardClock(1015625.0);
    setupVias(card);
    ayWrite(card, 0, 7, 0x38);          // before the capture: its initial state
    ayWrite(card, 1, 8, 0x0F);
    card.startAyCapture(20280);

    std::vector<Event> want;
    // Initial state at sample 0: both chips, R0-R13.
    for (int chip = 0; chip < 2; ++chip)
        for (int r = 0; r < 14; ++r)
            want.push_back({ 0, chip, r, card.getAyRegister(chip, r) });
    assert(want[7].val == 0x38 && want[14 + 8].val == 0x0F);

    // A tune: a few writes at irregular gaps, a long silence that needs more
    // than one $61, a gap of exactly 735 and 882 samples' worth, a reset.
    struct Step { uint64_t gap; int chip; int reg; int val; bool reset; };
    const Step steps[] = {
        { 100, 0, 0, 0x5D, false }, { 3, 0, 1, 0x01, false }, { 20000, 1, 2, 0xEF, false },
        { 1, 1, 3, 0x00, false }, { 2000000, 0, 8, 0x0C, false }, { 16929, 0, 13, 0x0E, false },
        { 20313, 1, 13, 0x0E, false }, { 7, 0, 0, 0x00, true }, { 5, 1, 9, 0x0A, false },
    };
    uint64_t t = 0;
    for (const Step& s : steps) {
        card.advanceCycles(static_cast<int>(s.gap));
        t += s.gap;
        const uint64_t at = expectSample(t, 1015625.0);
        if (s.reset) {
            ayReset(card, s.chip);
            for (int r = 0; r < 14; ++r) want.push_back({ at, s.chip, r, 0 });
        } else {
            ayWrite(card, s.chip, static_cast<uint8_t>(s.reg), static_cast<uint8_t>(s.val));
            want.push_back({ at, s.chip, s.reg, s.val });
        }
    }
    card.advanceCycles(5000);
    t += 5000;
    const aym::Capture cap = card.stopAyCapture();
    assert(!card.ayCaptureActive());
    assert(cap.endCycle - cap.startCycle == t);

    const Vgm v = readVgm(aym::encodeVgm(cap));
    assert(v.ayClock == 1015625 && v.dual);
    assert(v.events.size() == want.size());
    for (std::size_t i = 0; i < want.size(); ++i) {
        if (!(v.events[i] == want[i]))
            std::fprintf(stderr, "event %zu: got (%llu,%d,%d,$%02X) want (%llu,%d,%d,$%02X)\n", i,
                         (unsigned long long)v.events[i].sample, v.events[i].chip, v.events[i].reg,
                         v.events[i].val, (unsigned long long)want[i].sample, want[i].chip,
                         want[i].reg, want[i].val);
        assert(v.events[i] == want[i]);
    }
    assert(v.endSample == expectSample(t, 1015625.0));
    assert(v.totalSamples == v.endSample);
    std::printf("  ok: VGM round trip, %zu writes at their 44.1 kHz samples (PAL bus clock)\n",
                want.size());

    // A card that is not recording hands back nothing.
    assert(card.stopAyCapture().writes.empty());
}

// Bug hunt 2026-11-19: a capture going across a snapshot load (time moves
// BACK: the restored blob re-anchors the bus clock) and a card reset. The
// stamps must keep going forward, and the registers the restore and the
// reset put in the chips must appear in the file as writes.
void testCaptureAcrossTimeJumps()
{
    MockingboardCard card(4);
    card.setCpuClock(1022727.0);
    card.setStandardClock(1022727.0);
    setupVias(card);
    ayWrite(card, 0, 8, 0x0A);
    std::vector<uint8_t> blob;
    card.appendSnapshotState(blob);          // R8 = $0A in the blob
    card.advanceCycles(50000);
    card.startAyCapture(17030);
    ayWrite(card, 0, 8, 0x05);
    card.advanceCycles(30000);
    card.loadSnapshotState(blob.data(), blob.size());   // back in time, R8 = $0A again
    card.advanceCycles(10000);
    ayWrite(card, 0, 0, 0x42);
    card.advanceCycles(10000);
    card.onReset();                          // every register to 0
    card.advanceCycles(10000);
    const aym::Capture cap = card.stopAyCapture();
    uint64_t last = 0;
    for (const auto& w : cap.writes) { assert(w.cycle >= last && "stamps never go back"); last = w.cycle; }
    assert(cap.endCycle >= last);
    const Vgm v = readVgm(aym::encodeVgm(cap));
    // The order the machine went through for R8 of chip 0: the initial $05
    // write's predecessor in the header ($0A), the write $05, the restore
    // $0A, the reset 0.
    std::vector<int> r8;
    for (const Event& e : v.events) if (e.chip == 0 && e.reg == 8) r8.push_back(e.val);
    assert((r8 == std::vector<int>{ 0x0A, 0x05, 0x0A, 0x00 }));
    for (std::size_t i = 1; i < v.events.size(); ++i) assert(v.events[i].sample >= v.events[i - 1].sample);
    assert(v.endSample >= v.events.back().sample);
    std::printf("  ok: a capture across a snapshot load and a reset stays in order and follows the chips\n");

    // Round 2: a load that lands AHEAD of the capture's clock (the CPU ran
    // two million cycles the card never synced, as a session from a longer
    // run does) must not open a gap of that size in the file.
    Memory mem;
    M6502 cpu(&mem);
    MockingboardCard card2(4);
    card2.setCpu(&cpu);
    card2.setCpuClock(1022727.0);
    card2.setStandardClock(1022727.0);
    std::vector<uint8_t> blob2;
    card2.appendSnapshotState(blob2);
    card2.startAyCapture(17030);
    for (long ran = 0; ran < 2000000;) ran += cpu.run(4096);   // whatever RAM holds
    card2.loadSnapshotState(blob2.data(), blob2.size());
    const aym::Capture c2 = card2.stopAyCapture();
    assert(c2.endCycle - c2.startCycle < 10000 && "a load ahead opens no gap");
    std::printf("  ok: a snapshot load from a later moment opens no silence\n");
}

void testYm5()
{
    aym::Capture c;
    c.busHz = 1022727.0;
    c.cyclesPerFrame = 17030;
    c.startCycle = 1000;
    c.endCycle = 1000 + 3 * 17030;               // three frames
    c.initial[0][0] = 0x12;  c.initial[0][13] = 0x08;
    c.initial[0][1] = 0xF3;                       // junk in the bits R1 does not hold
    c.initial[0][7] = 0xF8;                       // I/O direction bits set, as some drivers leave them
    c.writes = { { 1000 + 17030 + 5, 0, 0, 0x34 },   // frame 1
                 { 1000 + 17030 + 9, 1, 0, 0x99 },   // the other chip: not in a YM of chip 0
                 { 1000 + 2 * 17030 + 1, 0, 13, 0x0A } };   // frame 2
    const std::vector<uint8_t> y = aym::encodeYm5(c, 0, "T");
    assert(std::string(y.begin(), y.begin() + 12) == "YM5!LeOnArD!");
    auto be32 = [&](std::size_t at) { return static_cast<uint32_t>(y[at]) << 24 | y[at + 1] << 16 | y[at + 2] << 8 | y[at + 3]; };
    assert(be32(12) == 3);                        // frames
    assert(be32(16) == 1);                        // interleaved
    assert(be32(22) == 1022727);                  // master clock
    assert((y[26] << 8 | y[27]) == 60);           // frame rate
    std::size_t p = 34;                           // after loop frame + extra size
    for (int s = 0; s < 3; ++s) { while (y[p]) ++p; ++p; }   // three strings
    const uint8_t* d = &y[p];
    assert(d[0 * 3 + 0] == 0x12 && d[0 * 3 + 1] == 0x34 && d[0 * 3 + 2] == 0x34);   // R0 by frame
    assert(d[1 * 3 + 0] == 0x03);                 // R1 masked to its 4 bits
    // R7: bits 6-7 cleared, as Leonard's YM6 frame table asks ("set all other
    // bits to 0"; bug hunt 2026-12-22).
    assert(d[7 * 3 + 0] == 0x38);
    assert(d[13 * 3 + 0] == 0x08 && d[13 * 3 + 1] == 0xFF && d[13 * 3 + 2] == 0x0A);   // R13
    assert(std::string(y.end() - 4, y.end()) == "End!");
    assert(y.size() == p + 16 * 3 + 4);
    std::printf("  ok: YM5 frames, interleaved, R13 = $FF where unwritten, registers masked\n");
}

void testCaptureFormatLimits()
{
    aym::Capture c;
    c.busHz = 0;
    const bool clock = aym::encodeVgm(c).empty() && aym::encodeYm5(c, 0).empty();
    c.busHz = aym::kVgmRate;
    c.endCycle = uint64_t{UINT32_MAX} + 1;
    const bool vgmDuration = aym::encodeVgm(c).empty();
    c.endCycle = 0;
    c.cyclesPerFrame = 100000;
    const bool lowFrameRate = aym::encodeYm5(c, 0).empty();
    c.cyclesPerFrame = 1;
    c.busHz = 1000000;
    const bool highFrameRate = aym::encodeYm5(c, 0).empty();
    if (!clock) std::fprintf(stderr, "FAIL: missing AY master clock accepted\n");
    if (!vgmDuration) std::fprintf(stderr, "FAIL: VGM duration exceeds its header field\n");
    if (!lowFrameRate || !highFrameRate) std::fprintf(stderr, "FAIL: unrepresentable YM frame rate accepted\n");
    assert(clock && vgmDuration && lowFrameRate && highFrameRate);

    c.busHz = std::numeric_limits<double>::infinity();
    assert(aym::sampleAt(c, 1) == 0 && aym::encodeVgm(c).empty());
    c.busHz = std::numeric_limits<double>::min();
    assert(aym::sampleAt(c, UINT64_MAX) == UINT64_MAX);
    c.busHz = 1000000;
    c.endCycle = uint64_t{UINT32_MAX} + 1;
    assert(aym::encodeYm5(c, 0, "too long").empty());
}

void testCaptureWindow()
{
    aym::Capture c;
    c.busHz = 44100;
    c.cyclesPerFrame = 882;
    c.startCycle = 100;
    c.endCycle = 200;
    c.initial[0][7] = 0x3f;
    c.initial[0][8] = 15;
    c.writes = {{100, 0, 0, 42}, {200, 0, 0, 43}};
    const auto reference = aym::encodeVgm(c);
    const auto decoded = readVgm(reference);
    assert(decoded.events.back() == (Event{100, 0, 0, 43}));
    assert(decoded.events[decoded.events.size() - 2] == (Event{0, 0, 0, 42}));
    const auto cleanAudio = aym::replayTrace(c, 0, 44100, false).voices[0].audio;
    assert(!cleanAudio.empty());
    bool passed = true;
    auto check = [&](bool ok, const char* name) {
        if (!ok) std::fprintf(stderr, "FAIL: %s\n", name);
        passed &= ok;
    };
    c.writes.insert(c.writes.begin(), {99, 0, 8, 0});
    check(aym::encodeVgm(c) == reference, "VGM stale volume write");
    check(aym::replayTrace(c, 0, 44100, false).voices[0].audio == cleanAudio, "stale volume in replay");
    c.writes.front().reg = aym::kResetReg;
    check(aym::encodeVgm(c) == reference, "VGM stale reset");
    check(aym::replayTrace(c, 0, 44100, false).envelopeWrites.empty(), "stale envelope marker");
    c.writes.erase(c.writes.begin());
    c.writes.push_back({201, 0, 8, 0});
    check(aym::encodeVgm(c) == reference, "VGM extends past capture end");
    c.writes.back().cycle = UINT64_MAX;
    check(aym::encodeVgm(c) == reference, "unrelated later event prevents export");
    c.chips = 1;
    check(aym::replayTrace(c, 1, 44100, false).rate == 0, "replay of absent socket");
    check(aym::encodeYm5(c, 1).empty(), "YM export of absent socket");
    c.endCycle = c.startCycle - 1;
    c.writes.clear();
    check(aym::encodeVgm(c).empty(), "reversed VGM capture");
    check(aym::encodeYm5(c, 0).empty(), "reversed YM capture");
    assert(passed);
}

void testYmCaptureEnd()
{
    aym::Capture c;
    c.startCycle = 100;
    c.cyclesPerFrame = 20;
    c.endCycle = 120;
    c.writes = {{120, 0, 0, 42}, {121, 0, 0, 99}};
    const auto atFrameEnd = aym::encodeYm5(c, 0);
    c.endCycle = 118;
    c.writes[0].cycle = 118;
    c.writes[1].cycle = 119;
    const auto atPartialEnd = aym::encodeYm5(c, 0);
    c.startCycle = UINT64_MAX - 21;
    c.endCycle = UINT64_MAX - 2;
    c.cyclesPerFrame = 25;
    c.writes = {{UINT64_MAX - 3, 0, 0, 42}};
    const auto nearCounterEnd = aym::encodeYm5(c, 0);
    const auto keepsLastValue = [](const std::vector<uint8_t>& ym) {
        return ym.size() >= 20 && ym[ym.size() - 20] == 42;
    };
    const bool captureEnd = keepsLastValue(atFrameEnd) && keepsLastValue(atPartialEnd);
    const bool counterEnd = keepsLastValue(nearCounterEnd);
    if (!captureEnd) std::fprintf(stderr, "FAIL: YM frame used writes on the wrong side of capture end\n");
    if (!counterEnd) std::fprintf(stderr, "FAIL: YM lost a write near the cycle counter limit\n");
    assert(captureEnd && counterEnd);
}

void testWav()
{
    const auto run = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir = fs::temp_directory_path() / ("pom2_wav_test_" + std::to_string(run));
    assert(fs::create_directory(dir));
    const fs::path path = dir / "take.wav";
    pom2::WavFileWriter w;
    std::string err;
    assert(w.open(path, 44100, 2, err));
    assert(!w.open(path, 44100, 0, err));
    assert(!w.open(path, UINT32_MAX, 2, err));
    assert(!w.open(path, 0, 1, err));
    assert(w.isOpen());  // bad parameters leave the active take intact
    assert(!fs::exists(path) && "nothing under the real name until close()");
    const float frames[] = { 0.0f, 1.0f, -1.0f, 0.5f, 2.0f, -3.0f };
    w.write(frames, 3);
    assert(w.close(err));
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), {});
    assert(b.size() == 44 + 12);
    assert(std::string(b.begin(), b.begin() + 4) == "RIFF" && le32(b, 4) == 36 + 12);
    assert(std::string(b.begin() + 8, b.begin() + 16) == "WAVEfmt ");
    assert(le32(b, 28) == 176400);             // 44100 stereo frames/sec × 4 bytes
    assert(b[32] == 4 && b[33] == 0);          // nBlockAlign, little endian
    assert(le32(b, 24) == 44100 && le32(b, 40) == 12);
    auto s16 = [&](std::size_t i) { return static_cast<int16_t>(b[44 + 2 * i] | b[45 + 2 * i] << 8); };
    assert(s16(0) == 0 && s16(1) == 32767 && s16(2) == -32767 && s16(3) == 16384);
    assert(s16(4) == 32767 && s16(5) == -32767);   // clamped

    const auto nonfinite = dir / "nonfinite.wav";
    assert(w.open(nonfinite, 44100, 2, err));
    const float special[] = {std::numeric_limits<float>::quiet_NaN(), 0.5f};
    std::feclearexcept(FE_INVALID);
    w.write(special, 1);
    const bool conversionWasValid = std::fetestexcept(FE_INVALID) == 0;
    // A regular file cannot act as the parent of the next recording.
    assert(!w.open(path / "new.wav", 44100, 2, err));
    assert(w.isOpen() && w.close(err));
    assert(conversionWasValid);
    {
        std::ifstream samples(nonfinite, std::ios::binary);
        samples.seekg(44);
        const std::vector<uint8_t> pcm((std::istreambuf_iterator<char>(samples)), {});
        assert(pcm == std::vector<uint8_t>({0, 0, 0, 0x40}));
    }
    fs::remove(nonfinite);

    // Two automatic exports can choose the same timestamp.
    auto collision = path;
    assert(w.open(dir / "provisional.wav", 44100, 2, err));
    w.write(frames, 1);
    assert(w.closeNew(err, collision));
    assert(collision == dir / "take-2.wav");
    assert(fs::file_size(path) == 56 && fs::file_size(collision) == 48);
    fs::remove(collision);

    // A discarded take leaves nothing behind.
    const fs::path gone = dir / "gone.wav";
    fs::remove(gone);
    { pom2::WavFileWriter d; assert(d.open(gone, 44100, 2, err)); d.write(frames, 1); }
    assert(!fs::exists(gone));
    for (const auto& e : fs::directory_iterator(dir))
        assert(e.path().filename() == "take.wav" && "no temporary sibling left behind");
    fs::remove_all(dir);
    std::printf("  ok: WAV header, 16-bit samples clamped, atomic publish, discard\n");
}

void testWavRecovery()
{
    const fs::path dir = fs::temp_directory_path() / "pom2_wav_recovery_test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    // An existing directory makes publishing fail on every platform, without
    // relying on permissions (which a privileged test runner may bypass).
    const fs::path target = dir / "take.wav";
    fs::create_directory(target);
    auto kept = [&](int n) {
        return dir / (n == 1 ? "take.kept.wav" : "take.kept-" + std::to_string(n) + ".wav");
    };
    for (int n = 1; n <= 1000; ++n) {
        std::ofstream f(kept(n), std::ios::binary);
        f << "earlier recording " << n;
        assert(f.good());
    }
    pom2::WavFileWriter w;
    std::string err;
    assert(w.open(dir / "provisional.wav", 44100, 2, err));
    const float frames[] = { 0.25f, -0.25f };
    w.write(frames, 1);
    assert(!w.close(err, target));
    for (int n = 1; n <= 1000; ++n) {
        std::ifstream f(kept(n), std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(f)), {});
        assert(bytes == "earlier recording " + std::to_string(n));
    }
    assert(fs::file_size(kept(1001)) == 48);
    assert(err.find(kept(1001).u8string()) != std::string::npos);
    assert(fs::is_directory(target));
    for (const auto& e : fs::directory_iterator(dir))
        assert(e.path().extension() != ".pom2tmp");
    fs::remove_all(dir);
    std::printf("  ok: failed WAV publish preserves earlier recovery takes\n");
}

// The disk fills in mid-take: what reached it is the start of the take, saved
// as a WAV that says its own length.
void testWavOnAFullDisk()
{
    if (!pom2test::FullDisk::available) return;
    const fs::path dir = fs::temp_directory_path() / "pom2_wav_full_disk_test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    pom2::WavFileWriter w;
    std::string err;
    assert(w.open(dir / "provisional.wav", 44100, 2, err));
    {
        pom2test::FullDisk full(200000);
        const std::vector<float> second(2 * 44100, 0.25f);
        for (int i = 0; i < 4; ++i) w.write(second.data(), 44100);
        assert(!w.close(err, dir / "take.wav"));
    }
    assert(err.find("first 1 s") != std::string::npos && err.find("take.wav") != std::string::npos);
    const auto size = fs::file_size(dir / "take.wav");
    assert(size > 44 + 4 * 44100 && size <= 200000 && (size - 44) % 4 == 0);
    std::ifstream f(dir / "take.wav", std::ios::binary);
    unsigned char h[44];
    f.read(reinterpret_cast<char*>(h), 44);
    const auto data = h[40] | h[41] << 8 | h[42] << 16 | h[43] << 24;
    assert(static_cast<uintmax_t>(data) == size - 44);
    f.close();
    fs::remove_all(dir);
    std::printf("  ok: a full disk keeps the start of the take\n");
}

// A take reaches the most a RIFF header can name (4 GiB; lowered here to a
// few frames): the rest is dropped, the file holds exactly what its header
// says, and close() says the limit was reached. It used to keep writing past
// the header and report a normal save (bug hunt 2026-12-22).
void testWavSizeLimit()
{
    const auto run = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir = fs::temp_directory_path() / ("pom2_wav_limit_" + std::to_string(run));
    assert(fs::create_directory(dir));
    pom2::WavFileWriter w(400);               // 100 stereo frames of 16 bits
    std::string err;
    assert(w.open(dir / "provisional.wav", 44100, 2, err));
    const std::vector<float> chunk(2 * 64, 0.25f);
    w.write(chunk.data(), 64);
    assert(!w.reachedLimit() && w.framesWritten() == 64);
    w.write(chunk.data(), 64);               // 28 frames past the limit
    w.write(chunk.data(), 64);
    assert(w.reachedLimit() && w.framesWritten() == 100);
    assert(!w.close(err, dir / "take.wav"));
    assert(err.find("limit") != std::string::npos && err.find("take.wav") != std::string::npos);
    const auto size = fs::file_size(dir / "take.wav");
    assert(size == 44 + 400);
    std::ifstream f(dir / "take.wav", std::ios::binary);
    std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), {});
    assert(le32(b, 4) == 36 + 400 && le32(b, 40) == 400);
    // A new take on the same writer starts below the limit again.
    assert(w.open(dir / "again.wav", 44100, 2, err) && !w.reachedLimit());
    w.discard();
    f.close();
    fs::remove_all(dir);
    std::printf("  ok: a take at the WAV size limit stops there and says so\n");
}

void testRing()
{
    constexpr uint32_t rate = 44100;
    pom2::AudioCaptureRing ring(3, rate);
    float in[20];
    for (int i = 0; i < 10; ++i) {
        in[2 * i] = static_cast<float>(i + 1) / 16.0f;
        in[2 * i + 1] = -in[2 * i];
    }
    ring.push(in, 2, rate);
    ring.push(in + 4, 2, rate);        // room for one: the fourth frame is dropped
    assert(ring.droppedFrames() == 1);
    const fs::path path = fs::temp_directory_path() / "pom2_ring_test.wav";
    pom2::WavFileWriter w;
    std::string err;
    assert(w.open(path, rate, 2, err));
    assert(ring.drainTo(w) == 3);
    ring.push(in + 8, 2, rate);
    assert(ring.drainTo(w) == 2);
    ring.push(in + 12, 3, rate);       // wraps across both the backing array and the cursor period
    assert(ring.drainTo(w) == 3);
    ring.push(in + 18, 1, rate);
    assert(!ring.sampleRateChanged());
    ring.push(in, 1, 48000);
    ring.push(in, 1, rate);            // a quick return to the original rate still ends the take
    assert(ring.sampleRateChanged());
    assert(ring.drainTo(w) == 1);
    assert(ring.drainTo(w) == 0 && ring.droppedFrames() == 1);
    assert(w.close(err));
    {
        std::ifstream f(path, std::ios::binary);
        const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), {});
        const int expected[] = {0, 1, 2, 4, 5, 6, 7, 8, 9};
        assert(bytes.size() == 44 + 4 * std::size(expected));
        for (std::size_t i = 0; i < std::size(expected); ++i) {
            const auto left = static_cast<int16_t>(bytes[44 + 4 * i] | bytes[45 + 4 * i] << 8);
            const auto right = static_cast<int16_t>(bytes[46 + 4 * i] | bytes[47 + 4 * i] << 8);
            assert(left == std::lround(32767.0f * in[2 * expected[i]]) && right == -left);
        }
    }
    fs::remove(path);
    std::printf("  ok: capture ring preserves PCM across wrap and stops at a rate change\n");

    AudioDevice audio(AudioDevice::OutputMode::Offline);
    pom2::AudioCaptureRing mismatched(3, audio.getActualSampleRate() + 1);
    audio.setCaptureRing(&mismatched);
    float output[2]{};
    audio.mixSources(output, 1);
    audio.setCaptureRing(nullptr);
    assert(mismatched.sampleRateChanged() && mismatched.drainTo(w) == 0);
}

} // namespace

// AUDIO-014: the voicing reaches the card's render and the VGM header.
void testAy8913Voicing()
{
    auto render = [](int which) {      // 0: unset (global), 1: 8910, 2: 8913
        MockingboardCard card(4);
        card.setCpuClock(1022727.0);
        card.setStandardClock(1022727.0);
        card.setSampleRate(44100);
        if (which == 1) { card.setAyVoicing(0, pom2::ay::Voicing::Ay8910); card.setAyVoicing(1, pom2::ay::Voicing::Ay8910); }
        if (which == 2) { card.setAyVoicing(0, pom2::ay::Voicing::Ay8913); card.setAyVoicing(1, pom2::ay::Voicing::Ay8913); }
        assert((which == 2) == (card.ayVoicing(1) == pom2::ay::Voicing::Ay8913));
        setupVias(card);
        card.startAyCapture(17030);
        ayWrite(card, 0, 7, 0x3E);
        ayWrite(card, 0, 8, 0x0D);
        // Cybernoid's channel A (tomcw/Cybernoid CybernoidTest2.a): 489 and
        // 205 alternating, all registers rewritten every 20 ms.
        std::vector<float> out, buf(2 * 882);
        AudioSource* src = card.audioSource();
        for (int frame = 0; frame < 40; ++frame) {
            const int p = (frame & 1) ? 0x0CD : 0x1E9;
            ayWrite(card, 0, 1, static_cast<uint8_t>(p >> 8));
            ayWrite(card, 0, 0, static_cast<uint8_t>(p & 0xFF));
            card.advanceCycles(20454);
            src->fillAudioBuffer(buf.data(), 882);
            out.insert(out.end(), buf.begin(), buf.begin() + 882);
        }
        const auto cap = card.stopAyCapture();
        const auto vgm = aym::encodeVgm(cap);
        return std::make_pair(out, vgm[0x78]);
    };
    const auto unset = render(0), ay8910 = render(1), ay8913 = render(2);
    assert(unset.first == ay8910.first && "unset follows the global default, the 8910");
    assert(unset.second == 0x00 && ay8910.second == 0x00);
    assert(ay8913.second == 0x02 && "VGM $78: AYTYPE_AY8913");
    assert(ay8913.first != ay8910.first && "the 8913 holds a lowered period");
    std::printf("  ok: the voicing reaches the card's render; a VGM names the AY-3-8913\n");
}

int main()
{
    std::printf("ay_music_export:\n");
    testInspectorTrace();
    testVgmRoundTrip();
    testCaptureAcrossTimeJumps();
    testYm5();
    testCaptureFormatLimits();
    testCaptureWindow();
    testYmCaptureEnd();
    testWav();
    testWavRecovery();
    testWavOnAFullDisk();
    testWavSizeLimit();
    testRing();
    testAy8913Voicing();
    std::printf("ay_music_export: all passed\n");
    return 0;
}
