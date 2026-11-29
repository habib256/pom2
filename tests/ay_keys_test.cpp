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

// The AY Keyboard's non-UI half (src/aykeys/): the PT3 player, the VGM and
// YM readers, the pitch arithmetic and the audio engine's timing. No ROM, no
// audio device, nothing copyrighted: every PT3 module here is built byte by
// byte below, and every VGM / YM is made by POM2's own writer
// (AyMusicExport) — the reader must give back what the writer put in.
//
// The PT3 expectations are worked out by hand from the format's rules (the
// header of Pt3Player.h names whose) and the note table in Pt3Tables.cpp.

#include "AyMusicExport.h"
#include "aykeys/AyKeysEngine.h"
#include "aykeys/AyKeysVoice.h"
#include "aykeys/AyRegisterStream.h"
#include "aykeys/AyTuneLoader.h"
#include "aykeys/Pt3Player.h"
#include "aykeys/Pt3Tables.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace aykeys;
namespace aym = pom2::aymusic;

namespace {

// ── A PT3 module, built from its parts ─────────────────────────────────

struct Pt3Parts {
    char version = '5';
    uint8_t table = 0, tempo = 3;
    std::vector<uint8_t> a, b, c;                    // channel pattern data
    std::vector<std::vector<uint8_t>> samples;       // index = sample number
    std::vector<std::vector<uint8_t>> ornaments;     // index = ornament number
};

void putLe16(std::vector<uint8_t>& m, std::size_t at, std::size_t v)
{
    m[at] = static_cast<uint8_t>(v & 0xFF);
    m[at + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}

std::vector<uint8_t> makePt3(const Pt3Parts& p)
{
    std::vector<uint8_t> m(0xC9, 0);
    auto text = [&](std::size_t at, const char* s, std::size_t width) {
        for (std::size_t i = 0; i < width; ++i) m[at + i] = ' ';
        std::memcpy(&m[at], s, std::strlen(s));
    };
    text(0x00, "ProTracker 3.", 13);
    m[0x0D] = static_cast<uint8_t>(p.version);
    text(0x0E, " compilation of ", 16);
    text(0x1E, "POM2 TEST", 32);
    text(0x3E, " by ", 4);
    text(0x42, "POM2", 32);
    m[0x62] = 0x20;                    // one AY
    m[0x63] = p.table;
    m[0x64] = p.tempo;
    m[0x65] = 1;                       // one position
    m[0x66] = 0;                       // loop to it
    m.push_back(0x00);                 // position 0 = pattern 0 (x3)
    m.push_back(0xFF);
    const std::size_t patTable = m.size();
    putLe16(m, 0x67, patTable);
    m.resize(m.size() + 6, 0);
    const std::vector<uint8_t>* ch[3] = { &p.a, &p.b, &p.c };
    for (int i = 0; i < 3; ++i) {
        putLe16(m, patTable + 2u * static_cast<std::size_t>(i), m.size());
        m.insert(m.end(), ch[i]->begin(), ch[i]->end());
    }
    for (std::size_t i = 0; i < p.samples.size(); ++i) {
        if (p.samples[i].empty()) continue;
        putLe16(m, 0x69 + 2 * i, m.size());
        m.insert(m.end(), p.samples[i].begin(), p.samples[i].end());
    }
    for (std::size_t i = 0; i < p.ornaments.size(); ++i) {
        if (p.ornaments[i].empty()) continue;
        putLe16(m, 0xA9 + 2 * i, m.size());
        m.insert(m.end(), p.ornaments[i].begin(), p.ornaments[i].end());
    }
    return m;
}

// Sample 1: one line, tone on, noise masked, amplitude 15, envelope allowed.
const std::vector<uint8_t> kSampleTone  = { 0, 1, 0x00, 0x8F, 0x00, 0x00 };
// Sample 2: one line, tone masked, noise on, amplitude 15.
const std::vector<uint8_t> kSampleNoise = { 0, 1, 0x00, 0x1F, 0x00, 0x00 };
const std::vector<uint8_t> kOrnFlat     = { 0, 1, 0 };
const std::vector<uint8_t> kOrnOctave   = { 0, 2, 0, 12 };   // note, note+12, ...

uint16_t pt34(int note) { return pt3::notePeriod(0, 5, note); }

void frame(Pt3Player& p, uint8_t r[14], bool& r13) { p.nextFrame(r, r13); assert(!p.corrupt()); }
int tone(const uint8_t r[14], int ch) { return r[ch * 2] | (r[ch * 2 + 1] << 8); }

// Three channels, one line each, tempo 3: an ornament, a volume + noise
// base + noise sample, an envelope. Then channel A meets $00 and the song
// loops.
std::vector<uint8_t> mixedModule()
{
    Pt3Parts p;
    p.a = { 0x41, 0x50 + 48, 0x00 };                  // ornament 1, note 48; end
    p.b = { 0xC8, 0xD2, 0x25, 0x50 + 24 };            // vol 8, sample 2, noise 5, note 24
    p.c = { 0xB9, 0x01, 0x23, 0x50 + 36 };            // env shape 8, period $0123, note 36
    p.samples = { {}, kSampleTone, kSampleNoise };
    p.ornaments = { kOrnFlat, kOrnOctave };
    return makePt3(p);
}

void testPt3Frames()
{
    const std::vector<uint8_t> m = mixedModule();
    Pt3Player p;
    std::string err;
    assert(p.load(m.data(), m.size(), err));
    assert(p.header().version == 5 && p.header().title == "POM2 TEST" && p.header().author == "POM2");
    assert(!p.header().turboSoundMode && !p.header().turboSoundFooter);

    uint8_t r[14];
    bool r13 = false;
    // Frame 0: every line read.
    frame(p, r, r13);
    assert(tone(r, 0) == pt34(48));                   // ornament step 0
    assert(tone(r, 1) == pt34(24));
    assert(tone(r, 2) == pt34(36));
    assert(r[8] == 0x0F);                             // volume 15 x amplitude 15
    assert(r[9] == pt3::volume(5, 8, 15) && r[9] == 8);
    assert(r[10] == 0x1F);                            // 15 + envelope bit
    assert(r[6] == 5);                                // noise base 5, offset 0
    // Mixer, active low: A tone, B noise, C tone; A and C noise and B tone off.
    assert(r[7] == 0x2A);
    assert(r[11] == 0x23 && r[12] == 0x01);
    assert(r13 && r[13] == 8);
    assert(!p.wrapped());
    // Frame 1: the ornament's second step; the envelope is not restarted.
    frame(p, r, r13);
    assert(tone(r, 0) == pt34(60));
    assert(!r13);
    // Frame 2: the ornament loops.
    frame(p, r, r13);
    assert(tone(r, 0) == pt34(48));
    // Frame 3: channel A reads $00: the position list is done, play loops.
    frame(p, r, r13);
    assert(p.wrapped() && p.loopFrame() == 0);

    // The same as a timeline: three frames, a loop to frame 0.
    AyTimeline t;
    assert(renderPt3(m.data(), m.size(), t, err));
    assert(t.lengthTicks == 3 && t.hasLoop && t.loopTick == 0 && t.loopEvent == 0);
    assert(t.tickRate == 50 && t.clockHz == kSpectrumClockHz && t.chips == 1);
    int r13Writes = 0;
    for (const AyEvent& e : t.events) if (e.reg == 13) ++r13Writes;
    assert(r13Writes == 1);
    std::printf("  PT3 frames: ornament, volume, noise, envelope, mixer, loop\n");
}

// The version digit picks the note table: 3.3 and 3.4 differ by one in
// note 0 of the ProTracker table ($C21 / $C22).
void testPt3VersionTables()
{
    for (char v : { '3', '5' }) {
        Pt3Parts p;
        p.version = v;
        p.a = { 0x50, 0x00 };
        p.b = { 0xD0 };
        p.c = { 0xD0 };
        p.samples = { {}, kSampleTone };
        p.ornaments = { kOrnFlat };
        const std::vector<uint8_t> m = makePt3(p);
        Pt3Player pl;
        std::string err;
        assert(pl.load(m.data(), m.size(), err));
        uint8_t r[14];
        bool r13;
        frame(pl, r, r13);
        assert(tone(r, 0) == (v == '3' ? 0xC21 : 0xC22));
    }
    std::printf("  PT3 3.3 / 3.4 note tables\n");
}

void testPt3Glissando()
{
    Pt3Parts p;
    p.version = '7';
    p.a = { 0x01, 0x50 + 48, 0x01, 0x10, 0x00, 0x00 };  // gliss: delay 1, step +16
    p.b = { 0xD0 };
    p.c = { 0xD0 };
    p.samples = { {}, kSampleTone };
    p.ornaments = { kOrnFlat };
    const std::vector<uint8_t> m = makePt3(p);
    Pt3Player pl;
    std::string err;
    assert(pl.load(m.data(), m.size(), err));
    uint8_t r[14];
    bool r13;
    for (int f = 0; f < 3; ++f) {
        frame(pl, r, r13);
        assert(tone(r, 0) == pt3::notePeriod(0, 7, 48) + 16 * f);
    }
    std::printf("  PT3 glissando\n");
}

// Portamento from note 48 to note 36, step 32 a frame: the tone climbs from
// period(48) until the slide passes period(36) - period(48), then sits on
// note 36 exactly.
void testPt3Portamento()
{
    Pt3Parts p;
    p.version = '6';
    p.a = { 0x50 + 48,                                    // line 0
            0xB1, 0x10, 0x02, 0x50 + 36, 0x01, 0x00, 0x00, 0x20, 0x00,   // line 1
            0x00 };
    p.b = { 0xB1, 0x40, 0xD0 };
    p.c = { 0xB1, 0x40, 0xD0 };
    p.samples = { {}, kSampleTone };
    p.ornaments = { kOrnFlat };
    const std::vector<uint8_t> m = makePt3(p);
    Pt3Player pl;
    std::string err;
    assert(pl.load(m.data(), m.size(), err));
    const int from = pt34(48), to = pt34(36);
    assert(to - from == 194);                     // the arithmetic below relies on it
    uint8_t r[14];
    bool r13;
    for (int f = 0; f < 3; ++f) { frame(pl, r, r13); assert(tone(r, 0) == from); }
    for (int k = 0; k < 7; ++k) { frame(pl, r, r13); assert(tone(r, 0) == from + 32 * k); }
    frame(pl, r, r13);
    assert(tone(r, 0) == to);
    std::printf("  PT3 portamento\n");
}

// ── Three rules a reference port got wrong (Pt3Player.h, 2026-11-29) ───

// Ivan Roshin's VolTableCreator — the Spectrum player's Z80 routine, as
// pt3_lib_init.s (dos33fsprogs @ aa67034e, 0BSD) transcribes it to 6502 —
// re-run here instruction for instruction, carry flag included. It is how
// the player BUILDS its volume tables, so it settles any single cell.
void roshinVolumeTable(bool v35, uint8_t out[256])
{
    unsigned d = 0, a = 0, x = 0x2A, y = 0x11;            // ldy #$11, ldx #$2A (ROL)
    if (!v35) { y = 0x10; a = y; x = 0xEA; }               // 3.3/3.4: dey, tya, NOP
    const unsigned l = y;
    unsigned e = a;
    const bool rol = x == 0x2A;
    unsigned idx = 16, c = 16, carry = 0;
    std::vector<unsigned> stack;
    for (;;) {                                             // vol_outer
        unsigned s = l + e;                 e = s & 0xFF; carry = s >> 8;   // clc; adc
        s = d + carry;                      d = s & 0xFF; carry = s >> 8;
        s = 0xFF + carry;                   a = (s & 0xFF) ^ 0xFF; carry = s >> 8;
        unsigned h = a;
        stack.push_back(a);
        do {                                               // vol_inner
            a = stack.back();
            if (rol) { s = (a << 1) | carry; a = s & 0xFF; carry = s >> 8; }
            s = h + carry;                  carry = s >> 8;
            out[idx++] = static_cast<uint8_t>(s & 0xFF);
            a = stack.back(); stack.pop_back();
            s = a + e + carry;              stack.push_back(s & 0xFF); carry = s >> 8;
            s = h + d + carry;              h = s & 0xFF; carry = s >> 8;
            c = (c + 1) & 0xFF;
        } while (c & 0x0F);
        stack.pop_back();
        if (e == 0x77) ++e;
        if (c == 0) break;
    }
    for (int i = 0; i < 16; ++i) out[i] = 0;              // row 0: "skip first row, all zeros"
}

void testPt3VolumeTables()
{
    for (bool v35 : { false, true }) {
        uint8_t gen[256];
        roshinVolumeTable(v35, gen);
        const int version = v35 ? 5 : 4;
        for (int v = 0; v < 16; ++v)
            for (int amp = 0; amp < 16; ++amp)
                assert(pt3::volume(version, v, amp) == gen[v * 16 + amp]);
    }
    // The cell Volutar's port has as 11.
    assert(pt3::volume(4, 12, 13) == 10 && pt3::volume(3, 12, 13) == 10);

    // In play: a 3.4 module, volume 12 ($CC), a sample at amplitude 13.
    Pt3Parts p;
    p.version = '4';
    p.a = { 0xCC, 0x50 + 48, 0x00 };
    p.b = { 0xD0 };
    p.c = { 0xD0 };
    p.samples = { {}, { 0, 1, 0x00, 0x8D, 0x00, 0x00 } };
    p.ornaments = { kOrnFlat };
    const std::vector<uint8_t> m = makePt3(p);
    Pt3Player pl;
    std::string err;
    assert(pl.load(m.data(), m.size(), err));
    uint8_t r[14];
    bool r13;
    frame(pl, r, r13);
    assert(r[8] == 10);
    std::printf("  PT3 volume tables = Roshin's generator, cell [12][13] = 10\n");
}

// A noise-masked sample line adds its offset AND the channel's envelope
// slide to the envelope period: j = slide + offset (Bulba's Pascal), signed.
void testPt3EnvelopeOffsetSlide()
{
    // Line 0: offset +4, kept (b1 bit 5); line 1: offset 0, not kept. Both
    // noise-masked (b1 bit 7), amplitude 15.
    const std::vector<uint8_t> keepFour = { 0, 2, 0x08, 0xAF, 0x00, 0x00, 0x00, 0x8F, 0x00, 0x00 };
    // One line: offset -2 (5-bit field 11110 in b0 bits 1-5), not kept.
    const std::vector<uint8_t> minusTwo = { 0, 1, 0x3C, 0x8F, 0x00, 0x00 };
    auto run = [&](const std::vector<uint8_t>& sample, const std::vector<int>& want) {
        Pt3Parts p;
        p.tempo = 6;
        p.a = { 0xB9, 0x01, 0x00, 0x50 + 48, 0x00 };   // envelope on, base $0100; note
        p.b = { 0xD0 };
        p.c = { 0xD0 };
        p.samples = { {}, sample };
        p.ornaments = { kOrnFlat };
        const std::vector<uint8_t> m = makePt3(p);
        Pt3Player pl;
        std::string err;
        assert(pl.load(m.data(), m.size(), err));
        for (int w : want) {
            uint8_t r[14];
            bool r13;
            frame(pl, r, r13);
            assert((r[11] | r[12] << 8) == w);
        }
    };
    // 4 (slide 4) / 0+4 / 4+4 (slide 8) / 0+8: the slide is summed, never
    // masked — `(b0>>1) & 0x0f + slide` would give 4, 0, 4, 0.
    run(keepFour, { 0x104, 0x104, 0x108, 0x108 });
    run(minusTwo, { 0x0FE, 0x0FE });
    std::printf("  PT3 envelope offset + slide, signed\n");
}

// Every load starts from a fresh player: a vibrato running at the end of one
// module must not switch a channel on in the next.
void testPt3FreshLoad()
{
    Pt3Parts v;
    v.a = { 0x50 + 48, 0x00 };
    v.b = { 0x05, 0x50 + 24, 0x0A, 0x01 };              // vibrato on 10 / off 1
    v.c = { 0xD0 };
    v.samples = { {}, kSampleTone };
    v.ornaments = { kOrnFlat };
    Pt3Parts q = v;
    q.b = { 0xD0 };                                     // channel B never plays
    const std::vector<uint8_t> mv = makePt3(v), mq = makePt3(q);

    Pt3Player pl;
    std::string err;
    uint8_t r[14];
    bool r13;
    assert(pl.load(mv.data(), mv.size(), err));
    for (int f = 0; f < 25; ++f) frame(pl, r, r13);     // mid-vibrato
    assert(pl.load(mq.data(), mq.size(), err));
    for (int f = 0; f < 40; ++f) {
        frame(pl, r, r13);
        assert(r[9] == 0 && r[2] == 0 && r[3] == 0);
    }
    std::printf("  PT3 a second load in the same player starts clean\n");
}

void testPt3Refusals()
{
    const std::vector<uint8_t> m = mixedModule();
    AyTimeline full, t;
    std::string err;
    assert(renderPt3(m.data(), m.size(), full, err));

    // Every truncation: refused, or (if it cut nothing the song reads) the
    // same tune — and never a read past the end (Pt3Player reads through a
    // bounds-checked accessor; the sanitiser builds would catch one).
    for (std::size_t n = 0; n < m.size(); ++n) {
        std::vector<uint8_t> cut(m.begin(), m.begin() + static_cast<long>(n));
        const bool ok = renderPt3(cut.data(), cut.size(), t, err);
        if (ok) assert(t.events.size() == full.events.size());
    }
    // The last byte is an ornament step the song plays: cutting it refuses.
    {
        std::vector<uint8_t> cut(m.begin(), m.end() - 1);
        assert(!renderPt3(cut.data(), cut.size(), t, err));
        assert(err.find("truncated") != std::string::npos);
    }
    // Corrupt bytes anywhere: a bounded result or a refusal, never a hang.
    uint32_t seed = 12345;
    for (int i = 0; i < 400; ++i) {
        std::vector<uint8_t> bad = m;
        for (int k = 0; k < 3; ++k) {
            seed = seed * 1664525u + 1013904223u;
            bad[(seed >> 8) % bad.size()] = static_cast<uint8_t>(seed >> 24);
        }
        renderPt3(bad.data(), bad.size(), t, err, 3000);
    }
    // Not a PT3 at all.
    const uint8_t junk[300] = {};
    assert(!renderPt3(junk, sizeof junk, t, err));

    // TurboSound, two-module form: detected and named, first module played.
    std::vector<uint8_t> ts = m;
    ts.insert(ts.end(), m.begin(), m.end());
    const uint8_t footer[16] = { 'P', 'T', '3', '!', static_cast<uint8_t>(m.size() & 0xFF),
                                 static_cast<uint8_t>(m.size() >> 8), 'P', 'T', '3', '!',
                                 static_cast<uint8_t>(m.size() & 0xFF), static_cast<uint8_t>(m.size() >> 8),
                                 '0', '2', 'T', 'S' };
    ts.insert(ts.end(), footer, footer + 16);
    assert(renderPt3(ts.data(), ts.size(), t, err));
    assert(!t.notes.empty() && t.notes.back().find("TurboSound") != std::string::npos);
    std::printf("  PT3 truncation, corruption, TurboSound\n");
}

// ── Pitch ──────────────────────────────────────────────────────────────

void testPitch()
{
    // [B] f = clock / (16 TP): A4 = 440 Hz.
    assert(periodForNote(kNoteA4, kSpectrumClockHz) == 252);      // 251.9
    assert(periodForNote(kNoteA4, 1022727.0) == 145);             // 145.3, NTSC bus
    assert(periodForNote(kNoteA4, 1015625.0) == 144);             // 144.3, PAL bus
    assert(std::fabs(noteForPeriod(252, kSpectrumClockHz) - kNoteA4) < 0.02);
    assert(std::fabs(noteForPeriod(145, 1022727.0) - kNoteA4) < 0.05);
    assert(periodForNote(0, 1022727.0) == 3909);                  // C0, in range
    assert(periodForNote(0, kSpectrumClockHz) == 4095);           // 6779: clamped
    // Rescaling a Spectrum tune for a Mockingboard.
    assert(rescalePeriod(252, kSpectrumClockHz, 1022727.0, 4095) == 145);
    assert(rescalePeriod(31, kSpectrumClockHz, 1022727.0, 31) == 18);   // 5-bit noise
    assert(rescalePeriod(1, kSpectrumClockHz, 1022727.0, 31) == 1);     // the floor
    assert(rescalePeriod(0, kSpectrumClockHz, 1022727.0, 4095) == 0);
    // The keyboard: a note-on opens only its channel's gates.
    Instrument inst;
    inst.channel = 1;
    uint8_t regs[14] = {};
    regs[7] = 0xFF;
    assert(!noteOnRegisters(inst, kNoteA4, 1022727.0, regs));
    assert((regs[2] | regs[3] << 8) == 145 && regs[9] == inst.volume);
    assert(regs[7] == (0xFF & ~0x02));
    inst.envelope = true;
    assert(noteOnRegisters(inst, kNoteA4, 1022727.0, regs) && regs[9] == 0x10);
    std::printf("  pitch: note <-> period at both clocks, rescaling, note-on\n");
}

// ── VGM and YM back from POM2's own writer ─────────────────────────────

aym::Capture makeCapture()
{
    aym::Capture c;
    c.busHz = 1022727.0;
    c.cyclesPerFrame = 17030;
    c.chips = 2;
    c.startCycle = 5000;
    c.endCycle = c.startCycle + 17030 * 5 + 100;
    for (int r = 0; r < 14; ++r) { c.initial[0][r] = static_cast<uint8_t>(r * 3); c.initial[1][r] = static_cast<uint8_t>(0x40 + r); }
    c.initial[0][7] = 0x38;
    const uint64_t s = c.startCycle;
    c.writes = {
        { s + 10,          0, 0, 0x55 },
        { s + 10,          1, 8, 0x0F },
        { s + 17030 + 1,   0, 13, 0x0A },        // envelope write, frame 1
        { s + 17030 + 900, 0, 1, 0x03 },
        { s + 2 * 17030,   0, 13, 0x0A },        // same value again, frame 2
        { s + 3 * 17030,   0, aym::kResetReg, 0 },
        { s + 3 * 17030 + 5, 0, 8, 0x1F },
        { s + 4 * 17030 + 7, 1, 2, 0x99 },
    };
    return c;
}

void testVgmRoundTrip()
{
    const aym::Capture c = makeCapture();
    const std::vector<uint8_t> vgm = aym::encodeVgm(c);
    AyTimeline t;
    std::string err;
    assert(readVgm(vgm.data(), vgm.size(), t, err));
    assert(t.chips == 2 && t.clockHz == 1022727.0 && t.tickRate == 44100);

    std::vector<AyEvent> want;
    for (uint8_t chip = 0; chip < 2; ++chip)
        for (uint8_t r = 0; r < 14; ++r) want.push_back({ 0, chip, r, c.initial[chip][r] });
    for (const aym::Write& w : c.writes) {
        const uint32_t at = static_cast<uint32_t>(aym::sampleAt(c, w.cycle));
        if (w.reg == aym::kResetReg)
            for (uint8_t r = 0; r < 14; ++r) want.push_back({ at, w.chip, r, 0 });
        else
            want.push_back({ at, w.chip, w.reg, w.val });
    }
    assert(t.events.size() == want.size());
    for (std::size_t i = 0; i < want.size(); ++i) {
        assert(t.events[i].tick == want[i].tick && t.events[i].chip == want[i].chip);
        assert(t.events[i].reg == want[i].reg && t.events[i].val == want[i].val);
    }
    assert(t.lengthTicks == aym::sampleAt(c, c.endCycle) && !t.hasLoop);

    // The 8913 flag reads back as the part's name.
    aym::Capture c13 = c;
    c13.ay8913 = true;
    const std::vector<uint8_t> v13 = aym::encodeVgm(c13);
    assert(readVgm(v13.data(), v13.size(), t, err) && t.format.find("8913") != std::string::npos);

    // Every truncation is refused (the header's EOF offset says how much is
    // missing), and so are corrupt commands; nothing reads past the end.
    for (std::size_t n = 0; n < vgm.size(); ++n)
        assert(!readVgm(vgm.data(), n, t, err));
    uint32_t seed = 777;
    for (int i = 0; i < 2000; ++i) {
        std::vector<uint8_t> bad = vgm;
        seed = seed * 1664525u + 1013904223u;
        bad[(seed >> 8) % bad.size()] = static_cast<uint8_t>(seed >> 24);
        readVgm(bad.data(), bad.size(), t, err);
    }
    std::printf("  VGM: POM2's capture back, write for write; truncation refused\n");
}

void testYmRoundTrip()
{
    const aym::Capture c = makeCapture();
    const std::vector<uint8_t> ym = aym::encodeYm5(c, 0, "round trip");
    AyTimeline t;
    std::string err;
    assert(readYm(ym.data(), ym.size(), t, err));
    assert(t.format == "YM5" && t.title == "round trip" && t.chips == 1);
    assert(t.clockHz == 1022727.0 && t.tickRate == 60);       // round(1022727 / 17030)

    // The frames by an independent replay of the capture: chip 0's state at
    // each frame's end, and whether R13 was written in it.
    const uint32_t frames = 6;                                // ceil(span / 17030)
    assert(t.lengthTicks == frames);
    uint8_t live[14];
    for (int r = 0; r < 14; ++r) live[r] = c.initial[0][r];
    static const uint8_t mask[14] = { 0xFF, 0x0F, 0xFF, 0x0F, 0xFF, 0x0F, 0x1F, 0xFF,
                                      0x1F, 0x1F, 0x1F, 0xFF, 0xFF, 0x0F };
    uint8_t got[14] = {};
    std::size_t w = 0, e = 0;
    for (uint32_t f = 0; f < frames; ++f) {
        bool envWritten = f == 0;
        const uint64_t frameEnd = c.startCycle + (f + 1) * 17030ull;
        for (; w < c.writes.size() && c.writes[w].cycle < frameEnd; ++w) {
            const aym::Write& x = c.writes[w];
            if (x.chip != 0) continue;
            if (x.reg == aym::kResetReg) { for (auto& v : live) v = 0; envWritten = true; }
            else { live[x.reg] = x.val; if (x.reg == 13) envWritten = true; }
        }
        bool r13 = false;
        for (; e < t.events.size() && t.events[e].tick == f; ++e) {
            got[t.events[e].reg] = t.events[e].val;
            if (t.events[e].reg == 13) r13 = true;
        }
        for (int r = 0; r < 13; ++r) assert(got[r] == (live[r] & mask[r]));
        assert(r13 == envWritten);
        if (r13) assert(got[13] == (live[13] & 0x0F));
    }
    assert(t.hasLoop && t.loopTick == 0);

    // Truncation: refused down to the frame data; only the trailing "End!"
    // may go. Corruption: never a read past the end.
    for (std::size_t n = 0; n + 4 < ym.size(); ++n)
        assert(!readYm(ym.data(), n, t, err));
    uint32_t seed = 4242;
    for (int i = 0; i < 2000; ++i) {
        std::vector<uint8_t> bad = ym;
        seed = seed * 1664525u + 1013904223u;
        bad[(seed >> 8) % std::min<std::size_t>(bad.size(), 64)] = static_cast<uint8_t>(seed >> 24);
        readYm(bad.data(), bad.size(), t, err);
    }

    // The wrappers the loader refuses by name.
    std::vector<uint8_t> lha = { 0x20, 0x00, '-', 'l', 'h', '5', '-', 0, 0, 0, 0 };
    assert(!loadTune(lha, t, err) && err.find("LHA") != std::string::npos);
    std::vector<uint8_t> gz = { 0x1F, 0x8B, 8, 0, 0, 0, 0, 0 };
    assert(!loadTune(gz, t, err) && err.find("gzip") != std::string::npos);
    // ...and the right reader for each signature.
    assert(loadTune(ym, t, err) && t.format == "YM5");
    const std::vector<uint8_t> vgm = aym::encodeVgm(c);
    assert(loadTune(vgm, t, err) && t.format.rfind("VGM", 0) == 0);
    const std::vector<uint8_t> pt3 = mixedModule();
    assert(loadTune(pt3, t, err) && t.format == "ProTracker 3.5");
    // A dropped file goes to the AY Keyboard by its name, any case.
    assert(isTuneFileName("song.PT3") && isTuneFileName("/a/b.vgz") && isTuneFileName("x.ym"));
    assert(isTuneFileName("dir.d/tune.vgm"));
    assert(!isTuneFileName("game.dsk") && !isTuneFileName("noext") && !isTuneFileName("v1.pt3/readme"));
    std::printf("  YM5: POM2's capture back, frame for frame; LHA / gzip named\n");
}

// ── The engine's clock: audio samples, no drift ────────────────────────

void render(AyKeysEngine& e, int n)
{
    std::vector<float> l(static_cast<std::size_t>(n)), r(static_cast<std::size_t>(n));
    e.render(l.data(), r.data(), n);
    for (int i = 0; i < n; ++i) assert(std::isfinite(l[static_cast<std::size_t>(i)]));
}

void testEngineTiming()
{
    auto t = std::make_unique<AyTimeline>();
    t->tickRate = 50;
    t->clockHz = kSpectrumClockHz;
    t->events = { { 0, 0, 8, 5 }, { 1, 0, 8, 6 }, { 2, 0, 8, 7 } };
    t->lengthTicks = 3;
    t->hasLoop = true;
    t->loopTick = 0;
    t->loopEvent = 0;

    AyKeysEngine e;
    e.setSampleRate(48000);                       // 960 samples a 50 Hz frame
    assert(e.loadTune(std::move(t)));
    e.play();
    render(e, 1);
    assert(e.status().playing && e.status().regs[0][8] == 5);
    render(e, 959);                               // samples 1..959: still frame 0
    assert(e.status().regs[0][8] == 5);
    render(e, 1);                                 // sample 960: frame 1
    assert(e.status().regs[0][8] == 6);
    render(e, 960);                               // through sample 1920: frame 2
    assert(e.status().regs[0][8] == 7);
    render(e, 959);                               // up to sample 2879
    assert(e.status().regs[0][8] == 7);
    render(e, 1);                                 // sample 2880: the loop, on time
    assert(e.status().regs[0][8] == 5);
    // A hundred loops later the frames still fall on 960-sample boundaries.
    render(e, 2880 * 100);
    assert(e.status().regs[0][8] == 5);
    render(e, 959);
    assert(e.status().regs[0][8] == 5);
    render(e, 1);
    assert(e.status().regs[0][8] == 6);

    // Loop off: it ends, and says so.
    e.setLoop(false);
    render(e, 2880);
    assert(!e.status().playing && e.status().ended);

    // A new tune: the old one is freed only once the audio side took it up.
    auto t2 = std::make_unique<AyTimeline>(*e.tune());
    assert(e.loadTune(std::move(t2)));
    e.collectGarbage();                           // not drained yet: both kept
    assert(e.tuneGen() == 2);
    render(e, 1);
    e.collectGarbage();
    assert(e.status().gen == 2);

    // The keyboard's chip: a store shows up as the chip's register.
    e.keyWrite(8, 0x0C);
    render(e, 1);
    assert(e.status().regs[2][8] == 0x0C);

    // "As on a Mockingboard": the tune's periods re-expressed for the chip.
    auto t3 = std::make_unique<AyTimeline>();
    t3->tickRate = 50;
    t3->clockHz = kSpectrumClockHz;
    t3->events = { { 0, 0, 0, 252 & 0xFF }, { 0, 0, 1, 0 }, { 0, 0, 6, 31 } };
    t3->lengthTicks = 1;
    assert(e.loadTune(std::move(t3)));
    e.setClock(1022727.0, true);
    e.play();
    render(e, 1);
    assert(e.status().regs[0][0] == 145 && e.status().regs[0][6] == 18);
    e.setClock(kSpectrumClockHz, false);
    render(e, 1);
    assert(e.status().regs[0][0] == 252 && e.status().regs[0][6] == 31);
    std::printf("  engine: sample-counted frames, loop on time, handover, rescale\n");
}

}  // namespace

int main()
{
    std::printf("ay_keys:\n");
    testPt3Frames();
    testPt3VersionTables();
    testPt3Glissando();
    testPt3Portamento();
    testPt3VolumeTables();
    testPt3EnvelopeOffsetSlide();
    testPt3FreshLoad();
    testPt3Refusals();
    testPitch();
    testVgmRoundTrip();
    testYmRoundTrip();
    testEngineTiming();
    std::printf("ay_keys: all passed\n");
    return 0;
}
