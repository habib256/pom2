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

// Cassette hostile-input + I/O-fence regression test (2026-09-09 tape hunt).
//
// Four defects, all found with the SAME waveform driven four ways:
//
//  1. WAVE_FORMAT_EXTENSIBLE ($FFFE) was refused outright. It is what
//     ffmpeg / Audacity / every Windows capture app emit for float32, for
//     more than two channels, and whenever a channel mask is written; the
//     real encoding lives in the first two bytes of the SubFormat GUID.
//
//  2. A `data` header claiming more bytes than the file holds — the shape of
//     BOTH a truncated recording and every WAV streamed to a pipe, whose
//     size field is a placeholder the writer never seeks back to patch — was
//     rejected as "missing format or data chunks" with a perfectly readable
//     waveform sitting right there.
//
//  3. The zero-crossing detector compared against a hard 0. A line-in
//     capture rides on the sound card's DC bias, and once |bias| exceeds the
//     signal amplitude a sign-only comparator finds NO crossings: loadTape
//     returned TRUE with one transition and the tape played silence.
//
//  4. A capture that auto-starts on the first $C020 access came out 180° out
//     of phase with the same waveform captured after REC (armRecording):
//     `recordedInitialLevel` names the level of durations[0], and the
//     auto-start path left it at the PRE-toggle value.
//
//  5. $C020 is fenced off the //c (it is ROMBANK there, and a //c has no
//     cassette port) — but $C060 was not. On a //c that address is the
//     40/80-column switch, and reading it called into the deck: with a tape
//     loaded and PLAY armed it consumed the arm and STARTED the transport.

#include "TestTempPath.h"
#include "TestTimeScale.h"
#include "CassetteDevice.h"
#include "cassettedeck/DeckCounter.h"
#include "M6502.h"
#include "Memory.h"

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;

int failures = 0;
void expect(bool ok, const std::string& what)
{
    if (ok) return;
    std::printf("FAIL: %s\n", what.c_str());
    ++failures;
}

std::string firstExisting(const std::string& rel)
{
    for (const std::string& p : { rel, "../" + rel, "../../" + rel })
        if (fs::exists(p)) return p;
    return {};
}

void u16v(std::vector<uint8_t>& o, uint16_t v)
{
    o.push_back(uint8_t(v)); o.push_back(uint8_t(v >> 8));
}
void u32v(std::vector<uint8_t>& o, uint32_t v)
{
    for (int i = 0; i < 4; ++i) o.push_back(uint8_t(v >> (8 * i)));
}
void tagv(std::vector<uint8_t>& o, const char* t)
{
    for (int i = 0; i < 4; ++i) o.push_back(uint8_t(t[i]));
}

std::string tmpPath(const char* name)
{
    return (pom2test::tempDir() / name).string();
}

std::string writeBlob(const char* name, const std::vector<uint8_t>& w)
{
    const std::string p = tmpPath(name);
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char*>(w.data()), std::streamsize(w.size()));
    return p;
}

// The reference waveform: 40 square half-cycles of 100 samples each. A
// correct decode is 39 sign changes + the flushed tail = 40 transitions
// (the tail flush itself is pinned by cassette_wav_tail).
constexpr int kHalves = 40;
constexpr int kSamplesPerHalf = 100;
constexpr size_t kExpectedTransitions = 40;

// 16-bit mono PCM at 44100, optionally as WAVE_FORMAT_EXTENSIBLE and/or with
// a forced (wrong) `data` size and/or a DC bias in units of full scale.
std::vector<uint8_t> buildWav(bool extensible, int32_t forcedDataSize,
                              float dcOffset, unsigned validBits = 16)
{
    std::vector<uint8_t> data;
    bool lvl = true;
    for (int h = 0; h < kHalves; ++h) {
        const float v = (lvl ? 0.45f : -0.45f) + dcOffset;
        const auto sample = uint16_t(int16_t(v * 32000.0f));
        const auto leftAligned = uint16_t(sample & (0xFFFFu << (16 - validBits)));
        for (int i = 0; i < kSamplesPerHalf; ++i)
            u16v(data, leftAligned);
        lvl = !lvl;
    }
    std::vector<uint8_t> fmt;
    u16v(fmt, extensible ? uint16_t(0xFFFE) : uint16_t(1));
    u16v(fmt, 1);                    // mono
    u32v(fmt, 44100);
    u32v(fmt, 44100 * 2);
    u16v(fmt, 2);                    // block align
    u16v(fmt, 16);                   // bits
    if (extensible) {
        u16v(fmt, 22);               // cbSize
        u16v(fmt, uint16_t(validBits));  // wValidBitsPerSample
        u32v(fmt, 4);                // dwChannelMask (SPEAKER_FRONT_CENTER)
        u16v(fmt, 1); u16v(fmt, 0);  // SubFormat = KSDATAFORMAT_SUBTYPE_PCM
        const uint8_t guid[12] = { 0x00,0x00,0x10,0x00,0x80,0x00,
                                   0x00,0xAA,0x00,0x38,0x9B,0x71 };
        fmt.insert(fmt.end(), guid, guid + 12);
    }
    std::vector<uint8_t> body;
    tagv(body, "fmt "); u32v(body, uint32_t(fmt.size()));
    body.insert(body.end(), fmt.begin(), fmt.end());
    tagv(body, "data");
    u32v(body, forcedDataSize >= 0 ? uint32_t(forcedDataSize)
                                   : uint32_t(data.size()));
    body.insert(body.end(), data.begin(), data.end());

    std::vector<uint8_t> w;
    tagv(w, "RIFF"); u32v(w, uint32_t(4 + body.size())); tagv(w, "WAVE");
    w.insert(w.end(), body.begin(), body.end());
    return w;
}

// The same square wave as integer PCM of any width (CASSETTE-002: 24- and
// 32-bit were refused).
std::vector<uint8_t> buildWavPcm(int bits)
{
    const int bytes = bits / 8;
    std::vector<uint8_t> data;
    bool lvl = true;
    for (int h = 0; h < kHalves; ++h) {
        const double v = lvl ? 0.45 : -0.45;
        const int64_t q = int64_t(v * double((int64_t(1) << (bits - 1)) - 1));
        for (int i = 0; i < kSamplesPerHalf; ++i)
            for (int b = 0; b < bytes; ++b) data.push_back(uint8_t(uint64_t(q) >> (8 * b)));
        lvl = !lvl;
    }
    std::vector<uint8_t> body;
    tagv(body, "fmt "); u32v(body, 16);
    u16v(body, 1); u16v(body, 1); u32v(body, 44100);
    u32v(body, uint32_t(44100 * bytes)); u16v(body, uint16_t(bytes)); u16v(body, uint16_t(bits));
    tagv(body, "data"); u32v(body, uint32_t(data.size()));
    body.insert(body.end(), data.begin(), data.end());
    std::vector<uint8_t> w;
    tagv(w, "RIFF"); u32v(w, uint32_t(4 + body.size())); tagv(w, "WAVE");
    w.insert(w.end(), body.begin(), body.end());
    return w;
}

size_t loadCount(const std::string& path, std::string& err)
{
    CassetteDevice c;
    if (!c.loadTape(path)) { err = c.getLastError(); return 0; }
    err.clear();
    return c.getLoadedTransitionCount();
}

// ── 1 + 2 + 3: the WAV loader ────────────────────────────────────────────
void testWavVariants()
{
    std::string err;

    const size_t ref = loadCount(writeBlob("pom2_ch_ref.wav",
                                           buildWav(false, -1, 0.0f)), err);
    expect(ref == kExpectedTransitions,
           "reference 16-bit mono WAV: " + std::to_string(ref) +
           " transitions (expected 40) " + err);

    const size_t ext = loadCount(writeBlob("pom2_ch_ext.wav",
                                           buildWav(true, -1, 0.0f)), err);
    expect(ext == kExpectedTransitions,
           "WAVE_FORMAT_EXTENSIBLE refused or mis-decoded (" +
           std::to_string(ext) + " transitions): " + err);

    const size_t twelve = loadCount(writeBlob("pom2_ch_ext12.wav",
                                              buildWav(true, -1, 0.0f, 12)), err);
    expect(twelve == ref, "12 valid bits in a 16-bit container: " + err);

    // A writer that streamed to a pipe leaves the placeholder size behind.
    const size_t stream = loadCount(
        writeBlob("pom2_ch_stream.wav", buildWav(false, 0x7FFFFFFF, 0.0f)), err);
    expect(stream == kExpectedTransitions,
           "streamed/placeholder `data` size refused (" +
           std::to_string(stream) + " transitions): " + err);

    // A recording cut short must yield the transitions it DOES hold, not an
    // error blaming a data chunk that is plainly present.
    {
        auto w = buildWav(false, -1, 0.0f);
        w.resize(w.size() * 7 / 10);        // 70 % of the samples survive
        const size_t trunc = loadCount(writeBlob("pom2_ch_trunc.wav", w), err);
        expect(trunc >= 25 && trunc <= 29,
               "truncated WAV: " + std::to_string(trunc) +
               " transitions (expected ~28) " + err);
    }

    for (int bits : {24, 32}) {
        const std::string name = "pom2_ch_pcm" + std::to_string(bits) + ".wav";
        const size_t n = loadCount(writeBlob(name.c_str(), buildWavPcm(bits)), err);
        expect(n == kExpectedTransitions,
               std::to_string(bits) + "-bit PCM WAV: " + std::to_string(n) +
               " transitions (expected 40) " + err);
    }

    // DC bias larger than the signal amplitude: every sample is positive, so
    // a sign-only comparator sees one flat segment.
    const size_t dc = loadCount(writeBlob("pom2_ch_dc.wav",
                                          buildWav(false, -1, 0.50f)), err);
    expect(dc == kExpectedTransitions,
           "DC-biased WAV decoded as " + std::to_string(dc) +
           " transitions (expected 40) " + err);
}

// ── 6: tape hiss is not a signal (bug hunt 2026-11-07) ──────────────────
// A bare sign comparator made every wobble of a real rip's hiss a transition
// (~17 k/s), so a minute of quiet spent the 1 M-transition budget and the
// tape was refused. The Schmitt band ignores noise that never leaves it.
void testHissIsNotTransitions()
{
    std::vector<float> v;
    uint32_t seed = 0x2545F491u;
    auto hiss = [&](int n) {
        for (int i = 0; i < n; ++i) {
            seed = seed * 1664525u + 1013904223u;
            v.push_back((float(seed >> 8) / float(1u << 24) * 2.0f - 1.0f) * 0.015f);
        }
    };
    hiss(22050);                                        // 0.5 s of pre-roll hiss
    bool lvl = true;
    for (int h = 0; h < kHalves; ++h, lvl = !lvl)
        for (int i = 0; i < kSamplesPerHalf; ++i) v.push_back(lvl ? 0.45f : -0.45f);
    hiss(22050);                                        // and 0.5 s after it
    std::vector<uint8_t> data;
    for (float x : v) u16v(data, uint16_t(int16_t(x * 32000.0f)));
    std::vector<uint8_t> body;
    tagv(body, "fmt "); u32v(body, 16);
    u16v(body, 1); u16v(body, 1); u32v(body, 44100); u32v(body, 44100 * 2);
    u16v(body, 2); u16v(body, 16);
    tagv(body, "data"); u32v(body, uint32_t(data.size()));
    body.insert(body.end(), data.begin(), data.end());
    std::vector<uint8_t> w;
    tagv(w, "RIFF"); u32v(w, uint32_t(4 + body.size())); tagv(w, "WAVE");
    w.insert(w.end(), body.begin(), body.end());
    std::string err;
    const size_t n = loadCount(writeBlob("pom2_ch_hiss.wav", w), err);
    expect(n == kExpectedTransitions,
           "hiss around a clean signal decoded as " + std::to_string(n) +
           " transitions (expected 40) " + err);
}

// ── 4: recording polarity ────────────────────────────────────────────────
struct Aci { bool initialLevel = false; std::vector<uint32_t> durations; };

Aci readAci(const std::string& path)
{
    Aci a;
    std::ifstream f(path, std::ios::binary);
    uint8_t h[16]{};
    f.read(reinterpret_cast<char*>(h), 16);
    a.initialLevel = h[9] != 0;
    const uint32_t n = uint32_t(h[12] | (h[13] << 8) | (h[14] << 16) |
                                (uint32_t(h[15]) << 24));
    for (uint32_t i = 0; i < n; ++i) {
        uint8_t d[4]{};
        if (!f.read(reinterpret_cast<char*>(d), 4)) break;
        a.durations.push_back(uint32_t(d[0] | (d[1] << 8) | (d[2] << 16) |
                                       (uint32_t(d[3]) << 24)));
    }
    return a;
}

// The line starts LOW, goes HIGH at cycle 1000, and alternates every 500.
void driveWaveform(CassetteDevice& c)
{
    c.advanceCycles(1000);
    for (int i = 0; i < 4; ++i) { c.toggleOutput(); c.advanceCycles(500); }
}

void testRecordingPolarity()
{
    CassetteDevice autoDeck;                  // capture auto-starts on $C020
    driveWaveform(autoDeck);
    const std::string ap = tmpPath("pom2_ch_auto.aci");
    expect(autoDeck.saveTape(ap), "auto-start capture did not save");
    const Aci autoAci = readAci(ap);

    CassetteDevice armedDeck;                 // REC pressed first
    armedDeck.armRecording();
    driveWaveform(armedDeck);
    const std::string rp = tmpPath("pom2_ch_armed.aci");
    expect(armedDeck.saveTape(rp), "REC-armed capture did not save");
    const Aci armedAci = readAci(rp);

    expect(armedAci.durations.size() == 4 && armedAci.durations[0] == 1000,
           "REC-armed capture lost the pre-toggle segment");
    expect(!armedAci.initialLevel,
           "REC-armed capture: the line is LOW before the first toggle");
    expect(autoAci.durations.size() == 3,
           "auto-started capture: expected 3 durations, got " +
           std::to_string(autoAci.durations.size()));

    // The two decks saw the SAME waveform. The auto-started file simply
    // starts one segment later, so segment i there must describe the same
    // physical level as segment i+1 of the armed file.
    for (size_t i = 0; i < autoAci.durations.size(); ++i) {
        const bool autoLevel  = autoAci.initialLevel  != ((i & 1u) != 0);
        const bool armedLevel = armedAci.initialLevel != (((i + 1) & 1u) != 0);
        expect(autoLevel == armedLevel,
               "auto-started capture is inverted at segment " +
               std::to_string(i));
        expect(autoAci.durations[i] == armedAci.durations[i + 1],
               "capture durations diverge at segment " + std::to_string(i));
    }
    // Belt and braces: the first recorded segment IS the high half-cycle.
    expect(autoAci.initialLevel,
           "auto-started capture: durations[0] is the HIGH half-cycle the "
           "first $C020 toggle established");
}

// A PAL deck counts the PAL crystal's cycles, a tape file the NTSC-nominal
// timebase: a capture is saved in the file's (bug hunt 2026-12-09: a PAL
// SAVE exported 0.69 % fast). 500 PAL cycles = 503.5 file cycles.
void testPalCaptureTimebase()
{
    CassetteDevice pal;
    pal.setStandardClock(1015625.0);
    driveWaveform(pal);
    const std::string path = tmpPath("pom2_ch_pal.aci");
    expect(pal.saveTape(path), "PAL capture did not save");
    const Aci aci = readAci(path);
    expect(aci.durations.size() == 3 && aci.durations[0] == 503,
           "a PAL capture is stored in the file timebase (want 503, got " +
           (aci.durations.empty() ? std::string("none") : std::to_string(aci.durations[0])) + ")");
    CassetteDevice ntsc;                      // the NTSC deck is 1:1
    driveWaveform(ntsc);
    const std::string p2 = tmpPath("pom2_ch_ntsc.aci");
    expect(ntsc.saveTape(p2) && readAci(p2).durations[0] == 500, "NTSC stays 1:1");
}

// ── 6: the recording follows a rewind (CASSETTE-002, option B) ──────────
// A rewind used to keep the abandoned future's half of a SAVE on the tape
// and append the new one after it. Mark A sits 300 cycles into a silence
// after two durations; the abandoned future adds 1000 and 4000.
void testRecordingFollowsRewind()
{
    CassetteDevice deck;
    deck.armRecording();
    deck.advanceCycles(1000); deck.toggleOutput();          // 1000
    deck.advanceCycles(2000); deck.toggleOutput();          // 2000
    deck.advanceCycles(300);
    const uint64_t markA = deck.recordMark();
    deck.advanceCycles(700);  deck.toggleOutput();          // 1000 (abandoned)
    deck.advanceCycles(4000); deck.toggleOutput();          // 4000 (abandoned)
    deck.advanceCycles(100);
    const uint64_t markB = deck.recordMark();
    expect(deck.getRecordedTransitionCount() == 4, "four durations before the rewind");

    // Scrub back to A, forward to B, back to A: nothing is lost mid-scrub.
    deck.resetForTimeJump(); deck.rewindRecordingTo(markA);
    expect(deck.getRecordedTransitionCount() == 2, "rewind to A cuts the tape to A");
    deck.resetForTimeJump(); deck.rewindRecordingTo(markB);
    expect(deck.getRecordedTransitionCount() == 4, "scrub forward to B puts it back");
    deck.resetForTimeJump(); deck.rewindRecordingTo(markA);

    // Resume from A: the next edge, 500 cycles on, closes a duration that
    // counts the 300 the frame was already into — and drops the redo.
    deck.advanceCycles(500); deck.toggleOutput();           // 300 + 500
    deck.resetForTimeJump(); deck.rewindRecordingTo(markB);
    expect(deck.getRecordedTransitionCount() == 3,
           "after a new edge the abandoned future cannot come back");

    const std::string path = tmpPath("pom2_ch_rewind.aci");
    expect(deck.saveTape(path), "rewound recording did not save");
    const Aci aci = readAci(path);
    expect(aci.durations == std::vector<uint32_t>({1000, 2000, 800}),
           "rewound recording: expected {1000, 2000, 800}");
}

// ── 5: the //c must not reach the deck through $C060 ─────────────────────
void testIicC060IsNotTheDeck()
{
    const std::string rom = firstExisting("roms/apple2c-32Kv0.rom");
    if (rom.empty()) {
        std::printf("  (//c $C060 fence SKIPPED — no //c ROM)\n");
        return;
    }
    // A one-transition tape is enough: what is pinned is that the deck does
    // not MOVE, not what it would have played.
    CassetteDevice rec;
    rec.armRecording();
    for (int i = 0; i < 8; ++i) { rec.advanceCycles(500); rec.toggleOutput(); }
    const std::string tape = tmpPath("pom2_ch_iic.aci");
    expect(rec.saveTape(tape), "could not build the //c probe tape");

    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    mem.clearRam();
    mem.setIIEMode(true);
    expect(mem.loadAppleIIRom(rom.c_str(), /*pickLower16KFor32K=*/true) != 0,
           "//c ROM did not load");
    mem.resetSoftSwitches();
    CassetteDevice deck;
    deck.setAudioAvailable(false);
    mem.setCassetteDevice(&deck);

    // What $C060 IS on a //c: the 80/40 switch, bit 7 = 1 in the 40-column
    // position ([B] Apple IIc Technical Reference, Table 4-1).
    expect(!mem.isIIcPlus(), "the probe ROM is a plain //c");
    mem.setIic40ColumnSwitch(false);
    expect((mem.memRead(0xC060) & 0x80) == 0, "//c 80 position: $C060 bit 7 clear");
    mem.setIic40ColumnSwitch(true);
    expect((mem.memRead(0xC060) & 0x80) != 0, "//c 40 position: $C060 bit 7 set");
    mem.setIic40ColumnSwitch(false);

    // $C02x is ROMBANK on a //c and must not record.
    deck.armRecording();
    for (int i = 0; i < 4; ++i) { mem.advanceCycles(100); (void)mem.memRead(0xC020); }
    expect(deck.getRecordedTransitionCount() == 0,
           "//c $C02x reached the cassette OUTPUT flip-flop");

    expect(deck.loadTape(tape), "//c probe tape did not load");
    deck.playTape();
    expect(deck.isPlaybackArmed() && !deck.isPlaybackActive(),
           "PLAY should arm, not start, a program tape");
    (void)mem.memRead(0xC060);
    (void)mem.memRead(0xC068);
    expect(deck.isPlaybackArmed() && !deck.isPlaybackActive(),
           "//c $C060/$C068 started the cassette transport — that address is "
           "the 40/80-column switch on a //c, not a comparator");

    // …and on a II+ it still IS the comparator: the fence must be //c-only.
    const std::string iip = firstExisting("roms/apple2p.rom");
    if (!iip.empty()) {
        Memory m2;
        M6502 c2(&m2);
        m2.setCpu(&c2);
        m2.clearRam();
        expect(m2.loadAppleIIRom(iip.c_str()) != 0, "II+ ROM did not load");
        CassetteDevice d2;
        d2.setAudioAvailable(false);
        m2.setCassetteDevice(&d2);
        expect(d2.loadTape(tape), "II+ probe tape did not load");
        d2.playTape();
        (void)m2.memRead(0xC060);
        expect(d2.isPlaybackActive(),
               "II+ $C060 no longer starts the transport (fence too wide)");
    }
}

// ── 6: a WRITE to $C060-$C06F never reads the comparator ─────────────────
// The comparator reaches D7 through the read decode only: MAME maps the ][+
// $C060-$C067 (mirror 8) `.nopw()` (apple2.cpp:657), and the //e c000_w sends
// $C060/$C068 to do_io, whose only case is the IIgs STATE `break`
// (apple2e.cpp:2039). POM2 ran the read for stores too, and
// CassetteDevice::readTapeInput is what starts an armed PLAY — so `STA $C068`
// (the STATE register ProDOS touches) started the tape before the LOAD.
void testWritesDoNotReachTheComparator()
{
    CassetteDevice rec;
    rec.armRecording();
    for (int i = 0; i < 8; ++i) { rec.advanceCycles(500); rec.toggleOutput(); }
    const std::string tape = tmpPath("pom2_ch_write.aci");
    expect(rec.saveTape(tape), "could not build the write-fence tape");

    for (int iie = 0; iie < 2; ++iie) {
        const char* who = iie ? "//e" : "][+";
        Memory mem;
        mem.setIIEMode(iie != 0);
        CassetteDevice deck;
        deck.setAudioAvailable(false);
        mem.setCassetteDevice(&deck);
        expect(deck.loadTape(tape), "write-fence tape did not load");
        deck.playTape();
        for (uint16_t a = 0xC060; a <= 0xC06F; ++a) mem.memWrite(a, 0x00);
        expect(deck.isPlaybackArmed() && !deck.isPlaybackActive(),
               std::string(who) + ": a WRITE to $C060-$C06F started the cassette transport");
        // Negative control: the READ still is the comparator.
        (void)mem.memRead(0xC068);
        expect(deck.isPlaybackActive(),
               std::string(who) + ": a READ of $C068 no longer starts the transport");
    }
}

// ── 7: the deck's counter follows the tape, not the frame time ──────────
// The counter and reels added each UI frame's seconds while PLAY was down:
// they turned with the machine paused and at x1 under the speed menu's x4
// (bug hunt 2026-12-22). They now read the tape position, which moves on the
// machine's cycles only.
void testDeckCounterFollowsTheTape()
{
    namespace dc = pom2::deckcounter;
    const double hz = CassetteDevice::tapeFileTimebaseHz();
    CassetteDevice deck;
    CassetteDevice::DecodedTape tape;
    tape.durations.assign(10, 1000);
    tape.path = "counter.aci";
    expect(deck.commitDecodedTape(std::move(tape)), "counter tape mounts");
    deck.playTape();
    deck.readTapeInput();                       // the first READ starts it
    deck.advanceCycles(2500);
    expect(std::fabs(deck.tapePositionSeconds() - 2500 / hz) < 1e-9,
           "position = the cycles played, the half under way included");
    deck.setPlaybackPaused(true);
    deck.advanceCycles(5000);
    expect(std::fabs(deck.tapePositionSeconds() - 2500 / hz) < 1e-9,
           "a paused tape does not move, and neither does its counter");
    deck.setPlaybackPaused(false);
    // x4 pacing: the tape counts machine cycles; four times as many pass per
    // host second, and the counter shows exactly that.
    deck.setHostPacing(4.0);
    deck.setCpuClock(4.0 * hz);
    deck.advanceCycles(2000);
    expect(std::fabs(deck.tapePositionSeconds() - 4500 / hz) < 1e-9,
           "the position is in machine time at any pacing");
    const double beforeRew = deck.tapePositionSeconds();
    deck.rewindTape();
    deck.advanceCycles(100);                    // 20x: 2000 cycles of tape
    expect(deck.tapePositionSeconds() < beforeRew, "a rewind winds the counter back");

    CassetteDevice rec;
    rec.armRecording();
    rec.advanceCycles(700); rec.toggleOutput();
    rec.advanceCycles(300);
    expect(std::fabs(rec.recordedSeconds() - 1000 / hz) < 1e-9,
           "recorded seconds count the half under way");
    rec.clearRecordedTape();
    expect(rec.recordedSeconds() == 0.0, "a cleared capture is at 000");

    expect(dc::display(0.0, 0.0) == 0 && dc::display(1.49, 0.0) == 0 &&
           dc::display(1.5, 0.0) == 1, "one tick every 1.5 s of tape");
    expect(dc::display(1500.0, 0.0) == 0, "999 wraps to 000");
    expect(dc::display(-0.1, 0.0) == 999, "rewound past the mark: 999");
    expect(dc::display(25.0, 10.0) == 10, "counted from the reset mark");
    expect(dc::reelTurn(1.0, 2.0) > 0.0f && dc::reelTurn(2.0, 1.0) < 0.0f &&
           dc::reelTurn(3.0, 3.0) == 0.0f, "reels turn with the tape, back on a rewind");
    expect(dc::reelTurn(0.0, 1000.0) <= 3.1416f, "a jump turns them half a turn at most");
}

// ── 8: STOP then PLAY carries on from where the tape stopped ──────────────
// PLAY restarted the program tape from its start (`resetPlaybackState`), so
// the second program of a multi-program tape could be reached only with
// PAUSE (bug hunt 2026-12-22). A deck's PLAY engages where the tape stands.
// The input must also keep its phase across the stop: STOP zeroed the
// countdown of the half-cycle under the head, and a resumed tape would have
// played the rest inverted; a REW let go part-way left it inverted too.
namespace stopplay {
const std::vector<uint32_t> kDurations{700, 1300, 900, 1100, 5000, 800, 600, 1000, 750, 1250};

void mount(CassetteDevice& deck)
{
    CassetteDevice::DecodedTape tape;
    tape.durations = kDurations;
    tape.path = "stopplay.aci";
    expect(deck.commitDecodedTape(std::move(tape)), "stop/play tape mounts");
}

// The comparator every `step` cycles from where the deck stands to the end.
std::vector<uint8_t> sample(CassetteDevice& deck, uint32_t step)
{
    std::vector<uint8_t> out;
    while (deck.isPlaybackActive()) {
        out.push_back(deck.readTapeInput());
        deck.advanceCycles(step);
    }
    return out;
}
}  // namespace stopplay

void testStopThenPlayResumes()
{
    using namespace stopplay;
    const double hz = CassetteDevice::tapeFileTimebaseHz();
    constexpr uint32_t kStep = 50;

    CassetteDevice ref;                           // played once, without a stop
    mount(ref);
    ref.playTape();
    (void)ref.readTapeInput();
    const std::vector<uint8_t> whole = sample(ref, kStep);
    const auto from = [&](uint32_t pos) {
        return std::vector<uint8_t>(whole.begin() + static_cast<std::ptrdiff_t>(pos / kStep), whole.end());
    };

    // STOP in the middle of a half-cycle, wait, PLAY: the same samples as the
    // uninterrupted tape from that position on.
    CassetteDevice deck;
    mount(deck);
    deck.playTape();
    expect(deck.tapePositionSeconds() == 0.0, "a freshly loaded tape plays from its start");
    (void)deck.readTapeInput();
    deck.advanceCycles(2550);
    deck.stopTape();
    deck.advanceCycles(3000);                     // stopped: the tape does not move
    expect(std::fabs(deck.tapePositionSeconds() - 2550 / hz) < 1e-9,
           "STOP leaves the head where it was, the half under way included");
    deck.playTape();
    expect(deck.isPlaybackArmed() && !deck.isPlaybackActive(), "PLAY still arms");
    (void)deck.readTapeInput();
    expect(std::fabs(deck.tapePositionSeconds() - 2550 / hz) < 1e-9,
           "PLAY after STOP resumes where the tape stood, not at its start");
    expect(sample(deck, kStep) == from(2550),
           "the resumed tape plays the same levels as one never stopped");

    // REW part-way, STOP, PLAY: from the position REW reached, in phase.
    CassetteDevice rew;
    mount(rew);
    rew.playTape();
    (void)rew.readTapeInput();
    rew.advanceCycles(6050);                      // inside the 5000-cycle gap
    rew.rewindTape();
    rew.advanceCycles(100);                       // REW runs 20x: 2000 cycles of tape
    rew.stopTape();
    expect(std::fabs(rew.tapePositionSeconds() - 4050 / hz) < 1e-9,
           "a REW let go part-way stops the head where the rewind had brought it");
    rew.playTape();
    (void)rew.readTapeInput();
    expect(sample(rew, kStep) == from(4050),
           "after a partial REW the tape plays on in phase");

    // REW pressed again during a REW: the same as pressed once.
    CassetteDevice twice;
    mount(twice);
    twice.playTape();
    (void)twice.readTapeInput();
    twice.advanceCycles(6050);
    twice.rewindTape();
    twice.advanceCycles(100);
    twice.rewindTape();
    twice.stopTape();
    expect(std::fabs(twice.tapePositionSeconds() - 4050 / hz) < 1e-9,
           "a second REW during the first does not move the head");
    twice.playTape();
    (void)twice.readTapeInput();
    expect(sample(twice, kStep) == from(4050),
           "after a REW pressed twice the tape plays on in phase");

    // REW all the way, then PLAY: the start again.
    CassetteDevice full;
    mount(full);
    full.playTape();
    (void)full.readTapeInput();
    full.advanceCycles(3000);
    full.rewindTape();
    full.advanceCycles(1000);
    expect(!full.isRewinding() && full.tapePositionSeconds() == 0.0, "REW reaches the start");
    full.playTape();
    (void)full.readTapeInput();
    expect(sample(full, kStep) == whole, "PLAY after a full REW plays the whole tape");

    // At the end of the tape PLAY moves nothing: REW first, as on a deck.
    full.playTape();
    (void)full.readTapeInput();
    expect(!full.isPlaybackActive(), "PLAY at the end of the tape does not start it again");
}

// A crafted Ogg Vorbis file whose first codebook declares an entries x
// dimensions product that overflowed stb_vorbis 1.22's `int` multiplicand
// allocation: start_decoder then wrote past the buffer (ASan: heap-buffer-
// overflow WRITE at stb_vorbis.c:3889; a plain build took SIGSEGV). A tape
// may be any .ogg the user opens, routed through miniaudio to the vendored
// stb_vorbis (AudioDevice.cpp). stb_vorbis 1.25 (2026-11-19) caps the
// product and refuses the file. This boots the deck on it and expects a
// clean refusal, bounded in time — on 1.22 the process never returns here.
void testMaliciousOggIsRefused()
{
    // 196 bytes: an Ogg page carrying a valid identification header, then a
    // comment header and a setup header whose lone codebook is "ordered"
    // with 1025 entries of 2^20 dimensions.
    static const char kHex[] =
        "4f67675300020000000000000000010000000000000000000000011e01766f72626973"
        "000000000144ac0000000000000000000000000000b8014f6767530000000000000000"
        "000001000000010000000000000002105d03766f726269730000000000000000010576"
        "6f726269730042435601040000102700000c0000000000000080510000000000000000"
        "0000000000000000000000000000000000000000000000000000000000000000000000"
        "000000000000000000000000000000000000000000";
    std::vector<uint8_t> ogg;
    for (const char* p = kHex; p[0] && p[1]; p += 2) {
        auto nib = [](char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; };
        ogg.push_back(uint8_t(nib(p[0]) * 16 + nib(p[1])));
    }
    char name[80];
    const auto stamp = static_cast<unsigned long long>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    std::snprintf(name, sizeof(name), "pom2_cassette_evil_%llu.ogg", stamp);
    const std::string path = writeBlob(name, ogg);

    CassetteDevice deck;
    const auto t0 = std::chrono::steady_clock::now();
    const bool loaded = deck.loadTape(path);
    const double ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    std::error_code ec;
    fs::remove(path, ec);
    expect(!loaded, "a malformed .ogg tape is refused, not decoded");
    expect(ms < 2000.0 * pom2test::timeScale(), "decoding a malformed .ogg returns promptly");
}

// miniaudio tries every decoder whatever the extension, so WAV bytes named .ogg
// reach its WAV reader. A chunk size below what the reader subtracts wrapped to
// 2^64, and a file seek past the end succeeds: the load looped for billions of
// seeks (CVE-2026-150624; the RF64 case hangs upstream 0.11.26 too).
void testUndersizedWavChunksReturn()
{
    const auto le64 = [](std::vector<uint8_t>& v, uint64_t n) {
        for (int i = 0; i < 8; ++i) v.push_back(uint8_t(n >> (8 * i)));
    };
    const std::vector<uint8_t> guidTail = {0xF3, 0xAC, 0xD3, 0x11, 0x8C, 0xD1,
                                           0x00, 0xC0, 0x4F, 0x8E, 0xDB, 0x8A};
    const auto guid = [&](std::vector<uint8_t>& v, const char* id) {
        for (int i = 0; i < 4; ++i) v.push_back(uint8_t(id[i]));
        v.insert(v.end(), guidTail.begin(), guidTail.end());
    };
    const auto w64 = [&](const char* chunk) {
        std::vector<uint8_t> v = {0x72, 0x69, 0x66, 0x66, 0x2E, 0x91, 0xCF, 0x11,
                                  0xA5, 0xD6, 0x28, 0xDB, 0x04, 0xC1, 0x00, 0x00};
        le64(v, 400);
        guid(v, "wave");
        guid(v, chunk);
        le64(v, 0);   // smaller than the 24-byte chunk header itself
        v.insert(v.end(), 80, 0);
        return v;
    };
    std::vector<uint8_t> rf64;
    for (const char c : {'R', 'F', '6', '4', '\xFF', '\xFF', '\xFF', '\xFF',
                         'W', 'A', 'V', 'E', 'd', 's', '6', '4'})
        rf64.push_back(uint8_t(c));
    rf64.insert(rf64.end(), 84, 0);   // a ds64 chunk of size 0

    const auto stamp = static_cast<unsigned long long>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    int n = 0;
    for (const auto& bytes : {w64("junk"), w64("fmt "), rf64}) {
        char name[80];
        std::snprintf(name, sizeof(name), "pom2_cassette_chunk_%llu_%d.ogg", stamp, n++);
        const std::string path = writeBlob(name, bytes);
        CassetteDevice deck;
        const auto t0 = std::chrono::steady_clock::now();
        const bool loaded = deck.loadTape(path);
        const double ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0).count();
        std::error_code ec;
        fs::remove(path, ec);
        expect(!loaded, "a WAV with an undersized chunk is refused");
        expect(ms < 2000.0 * pom2test::timeScale(), "a WAV with an undersized chunk is refused promptly");
    }
}

}  // namespace

int main()
{
    testWavVariants();
    testMaliciousOggIsRefused();
    testUndersizedWavChunksReturn();
    testHissIsNotTransitions();
    testRecordingPolarity();
    testPalCaptureTimebase();
    testIicC060IsNotTheDeck();
    testWritesDoNotReachTheComparator();
    testRecordingFollowsRewind();
    testDeckCounterFollowsTheTape();
    testStopThenPlayResumes();
    if (failures) {
        std::printf("cassette_hostile FAILED (%d)\n", failures);
        return 1;
    }
    std::printf("cassette_hostile OK\n");
    return 0;
}
