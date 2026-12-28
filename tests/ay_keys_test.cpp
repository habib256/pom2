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
// (AyMusicExport) — the reader must give back what the writer put in —
// except the minimal YM5 / YM3 / VGM headers of the clock tests, laid out
// by hand from the format tables (AyTimeline.h, AyRegisterStream.h cite them)
// so each source clock is read from exactly the field the format puts it in.
//
// The PT3 expectations are worked out by hand from the format's rules (the
// header of Pt3Player.h names whose) and the note table in Pt3Tables.cpp.

#include "AyMusicExport.h"
#include "AyKeysAudio.h"
#include "AudioMix.h"
#include "aykeys/AyKeysEngine.h"
#include "aykeys/AyKeysVoice.h"
#include "aykeys/AyRegisterStream.h"
#include "aykeys/AyTimeText.h"
#include "aykeys/AyTuneLoader.h"
#include "aykeys/ElectricDuet.h"
#include "aykeys/Mb1Player.h"
#include "aykeys/LhaArchive.h"
#include "aykeys/Pt3Player.h"
#include "aykeys/Pt3Tables.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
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
    // Table 4 is Vortex Tracker's NATURAL scale, whatever the version
    // ([D] zxtune vortex.cpp:415-416 @ 736bf600; [C] Vortex Tracker II
    // trfuncs.pas:566-575 @ 5be961f6: note 0 = 2880); a number past 4 is no
    // table and plays as table 0 (zxtune protracker3_compiled.cpp:337-344).
    // Until 2026-12-22 table 4 played as table 0 too.
    for (uint8_t table : { uint8_t{4}, uint8_t{5} }) {
        Pt3Parts p;
        p.table = table;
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
        assert(tone(r, 0) == (table == 4 ? 2880 : 0xC22));
        AyTimeline t;
        assert(renderPt3(m.data(), m.size(), t, err));
        const bool noted = std::any_of(t.notes.begin(), t.notes.end(),
            [](const std::string& n) { return n.find("note table") != std::string::npos; });
        assert(noted == (table == 5));
    }
    assert(pt3::notePeriod(4, 3, 95) == 12 && pt3::notePeriod(4, 9, 57) == 108);
    std::printf("  PT3 3.3 / 3.4 note tables, Vortex Tracker's NATURAL table 4\n");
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

    // TurboSound, two-module form: the second module is the second chip.
    std::vector<uint8_t> ts = m;
    ts.insert(ts.end(), m.begin(), m.end());
    const uint8_t footer[16] = { 'P', 'T', '3', '!', static_cast<uint8_t>(m.size() & 0xFF),
                                 static_cast<uint8_t>(m.size() >> 8), 'P', 'T', '3', '!',
                                 static_cast<uint8_t>(m.size() & 0xFF), static_cast<uint8_t>(m.size() >> 8),
                                 '0', '2', 'T', 'S' };
    ts.insert(ts.end(), footer, footer + 16);
    assert(renderPt3(ts.data(), ts.size(), t, err));
    assert(!t.notes.empty() && t.notes.back().find("TurboSound") != std::string::npos);
    assert(t.chips == 2);
    std::size_t events[2] = {};
    for (const auto& e : t.events) ++events[e.chip];
    assert(events[0] == full.events.size() && events[1] == events[0]);   // the same module twice
    // A damaged second module: the first still plays, on one chip, and says so.
    std::vector<uint8_t> half = ts;
    putLe16(half, m.size() + 0x67, 0xFFF0);          // its pattern table, past the end
    assert(renderPt3(half.data(), half.size(), t, err));
    assert(t.chips == 1 && t.events.size() == full.events.size());
    assert(!t.notes.empty() && t.notes.back().find("not played") != std::string::npos);
    std::printf("  PT3 truncation, corruption, TurboSound\n");
}

// TurboSound, six-channel form (Vortex Tracker 3.7+): one module whose mode
// byte is not $20. The second chip plays pattern (mode-1) - n where the first
// plays n.
void testPt3SixChannels()
{
    Pt3Parts p;
    p.version = '7';
    p.a = { 0x50 + 48, 0x00 };
    p.b = { 0x50 + 24 };
    p.c = { 0x50 + 36 };
    p.samples = { {}, kSampleTone };
    p.ornaments = { kOrnFlat };
    std::vector<uint8_t> m = makePt3(p);
    // A second pattern, notes an octave up, in a table of its own.
    const std::size_t old = static_cast<std::size_t>(m[0x67] | (m[0x68] << 8)), table = m.size();
    m.resize(table + 12, 0);
    for (std::size_t i = 0; i < 6; ++i) m[table + i] = m[old + i];
    const uint8_t up[3][2] = { { 0x50 + 60, 0x00 }, { 0x50 + 36, 0x00 }, { 0x50 + 48, 0x00 } };
    for (std::size_t i = 0; i < 3; ++i) {
        putLe16(m, table + 6 + 2 * i, m.size());
        m.insert(m.end(), up[i], up[i] + 2);
    }
    putLe16(m, 0x67, table);
    m[0x62] = 2;                                   // two patterns: 0 pairs with 1

    AyTimeline t;
    std::string err;
    assert(renderPt3(m.data(), m.size(), t, err));
    assert(t.chips == 2);
    int period[2] = { -1, -1 };
    for (const auto& e : t.events) if (e.tick == 0 && e.reg < 2) {
        if (period[e.chip] < 0) period[e.chip] = 0;
        period[e.chip] |= e.val << (8 * e.reg);
    }
    assert(period[0] == pt3::notePeriod(0, 7, 48));
    assert(period[1] == pt3::notePeriod(0, 7, 60));
    // Before 3.7 that byte is no mode: A2FC's generated modules leave it at 0.
    m[0x0D] = '6';
    assert(renderPt3(m.data(), m.size(), t, err) && t.chips == 1);
    std::printf("  PT3 six channels\n");
}

// ── MB1 and Electric Duet ──────────────────────────────────────────────

std::map<int, int> registersAt(const AyTimeline& t, uint32_t tick, int chip)
{
    std::map<int, int> r;
    for (const auto& e : t.events) if (e.tick <= tick && e.chip == chip) r[e.reg] = e.val;
    return r;
}

void testMb1()
{
    const std::vector<uint8_t> tune = {
        'M', 'B', '1', 0, 0, 0, 0, 0,
        0xA0, 13, 0xA3, 9,          // volumes: voice 0, voice 3 (the second chip)
        0x80, 33, 0x83, 0, 60,      // A4 on voice 0, C2 on voice 3, 60 ticks
        0x90, 0xB1, 7, 10,          // voice 0 off, noise 7 on voice 1, 10 ticks
        0xE0 };
    AyTimeline t;
    std::string err;
    assert(looksLikeMb1(tune.data(), tune.size()));
    assert(detectTune(tune.data(), tune.size()) == TuneFormat::Mb1);
    assert(loadTune(tune, t, err));
    assert(t.format == "MB1" && t.chips == 2 && t.tickRate == 50 && t.lengthTicks == 70);
    auto r = registersAt(t, 59, 0);
    assert((r[0] | r[1] << 8) == 145 && r[8] == 13 && (r[7] & 9) == 8);   // tone A, no noise
    auto second = registersAt(t, 59, 1);
    assert((second[0] | second[1] << 8) == 977 && second[8] == 9);
    r = registersAt(t, 65, 0);
    assert(r[8] == 0 && r[6] == 7 && r[9] == 12 && (r[7] & 0x12) == 0x02);   // noise B, no tone
    // The song fades in: silent at first.
    assert(registersAt(t, 0, 0)[8] < 13);

    // Every truncation, a value out of range, a wait of 0, data after the end.
    for (std::size_t n = 0; n < tune.size(); ++n)
        assert(!renderMb1(tune.data(), n, t, err));
    for (const auto& [at, value] : { std::pair<std::size_t, int>{ 9, 16 }, { 13, 60 }, { 16, 0 }, { 12, 0xC0 }, { 12, 0x86 } }) {
        auto bad = tune;
        bad[at] = static_cast<uint8_t>(value);
        assert(!renderMb1(bad.data(), bad.size(), t, err) && !err.empty());
    }
    auto longer = tune;
    longer.push_back(0);
    assert(!renderMb1(longer.data(), longer.size(), t, err));
    std::printf("  MB1\n");
}

void testElectricDuet()
{
    // Duration, then the two periods; 1 changes the voices' timbre; 0 ends.
    const std::vector<uint8_t> song = { 1, 8, 8, 100, 96, 192, 50, 0, 128, 0, 0, 0 };
    AyTimeline t;
    std::string err;
    assert(looksLikeElectricDuet(song.data(), song.size()));
    // Its bytes say nothing: only the name makes it a tune.
    assert(!loadTune(song, t, err));
    assert(!loadTune(song, t, err, {}, "SONG.BIN"));
    assert(loadTune(song, t, err, {}, "SONG.ED"));
    assert(t.chips == 1 && t.lengthTicks > 0 && !t.notes.empty());
    assert(isElectricDuetName("x.ed") && isElectricDuetName("JESU.JOY#d5d0e7") && !isElectricDuetName("ed"));
    auto r = registersAt(t, 0, 0);
    assert((r[0] | r[1] << 8) == 73 * 96 / 16 && (r[2] | r[3] << 8) == 73 * 192 / 16);
    r = registersAt(t, t.lengthTicks - 1, 0);
    assert(r[8] == 0 && (r[2] | r[3] << 8) == 73 * 128 / 16);       // voice 1 rests
    for (std::size_t n = 0; n < song.size(); ++n)
        assert(!looksLikeElectricDuet(song.data(), n));
    auto tail = song;
    tail.push_back(5);
    assert(!looksLikeElectricDuet(tail.data(), tail.size()));
    std::printf("  Electric Duet\n");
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

    // Write for write, folded as the reader folds: writes to one register
    // on one sample are one event, at the first's place with the last's
    // value (the chip holds that value when the sample is rendered).
    std::vector<AyEvent> want;
    const auto add = [&want](AyEvent e) {
        for (std::size_t i = want.size(); i-- > 0 && want[i].tick == e.tick;)
            if (want[i].chip == e.chip && want[i].reg == e.reg) { want[i].val = e.val; return; }
        want.push_back(e);
    };
    for (uint8_t chip = 0; chip < 2; ++chip)
        for (uint8_t r = 0; r < 14; ++r) add({ 0, chip, r, c.initial[chip][r] });
    for (const aym::Write& w : c.writes) {
        const uint32_t at = static_cast<uint32_t>(aym::sampleAt(c, w.cycle));
        if (w.reg == aym::kResetReg)
            for (uint8_t r = 0; r < 14; ++r) add({ at, w.chip, r, 0 });
        else
            add({ at, w.chip, w.reg, w.val });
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
    std::printf("  VGM: POM2's capture back, write for write (one a register a sample); truncation refused\n");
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
    // R7 as the YM writer leaves it: six mixer bits ([B] Leonard's YM6 frame
    // table, AyMusicExport.cpp kRegMask).
    static const uint8_t mask[14] = { 0xFF, 0x0F, 0xFF, 0x0F, 0xFF, 0x0F, 0x1F, 0x3F,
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

void testKeyboardAcrossCpuStop()
{
    struct GuestSource : AudioSource {
        int buffers = 0;
        void fillAudioBuffer(float*, int) override { ++buffers; }
    } guest;
    AyKeysAudio keyboard;
    keyboard.setSampleRate(48000);
    auto& engine = keyboard.engine();
    auto tune = std::make_unique<AyTimeline>();
    tune->lengthTicks = 100;
    tune->tickRate = 50;
    tune->events = {{0, 0, 0, 100}, {0, 0, 7, 0x3e}, {0, 0, 8, 15}};
    assert(engine.loadTune(std::move(tune)));
    engine.play();

    pom2::MixBusState bus;
    pom2::MixParams params;
    params.sampleRate = 48000;
    float stereo[1920];
    const std::vector<AudioSource*> sources{&guest, &keyboard};
    auto mix = [&] { pom2::mixSourcesInto(stereo, 960, sources, params, bus); };
    auto audible = [&] {
        return std::any_of(std::begin(stereo), std::end(stereo),
                           [](float value) { return std::fabs(value) > 0.001f; });
    };
    mix();
    const auto runningTick = engine.status().tick;
    params.suspended = true;
    mix();
    assert(audible() && engine.status().tick > runningTick && guest.buffers == 1);

    // Transport commands and live keys must also work when starting in Stop.
    engine.stop();
    engine.keyWrite(0, 75);
    engine.keyWrite(7, 0x3e);
    engine.keyWrite(8, 15);
    mix();
    mix();
    assert(!engine.status().playing && audible() && engine.status().regs[2][8] == 15);
    engine.keyWrite(8, 0);
    engine.play();
    mix();
    assert(engine.status().playing && engine.status().regs[2][8] == 0 && guest.buffers == 1);
    params.suspended = false;
    const auto stoppedTick = engine.status().tick;
    mix();
    assert(engine.status().tick > stoppedTick && audible() && guest.buffers == 2);
}

void testSeekTransport()
{
    AyKeysEngine engine;
    assert(!engine.seek(10));
    auto tune = std::make_unique<AyTimeline>();
    tune->chips = 2;
    tune->tickRate = 50;
    tune->lengthTicks = 3000;
    tune->hasLoop = true;
    tune->loopTick = 0;
    tune->events.push_back({0, 1, 8, 12});
    for (uint32_t t = 0; t < 2200; ++t)
        tune->events.push_back({t, 0, 0, static_cast<uint8_t>(t)});
    tune->events.push_back({2199, 0, 0, 42});
    assert(engine.loadTune(std::move(tune)));
    engine.setSampleRate(48000);
    engine.keyWrite(8, 9);
    assert(engine.seek(2250));
    render(engine, 960);
    auto st = engine.status();
    assert(!st.playing && st.tick == 2250 && st.regs[0][0] == 42 &&
           st.regs[1][8] == 12 && st.regs[2][8] == 9);
    engine.play();
    assert(engine.seek(1022));  // exact checkpoint after the two initial writes
    render(engine, 961);
    st = engine.status();
    assert(st.playing && st.tick == 1023 && st.regs[0][0] == 255);
    assert(engine.seek(2999));
    render(engine, 961);
    assert(engine.status().playing && engine.status().tick == 0);
    assert(engine.seek(4000));
    render(engine, 1);
    st = engine.status();
    assert(st.ended && !st.playing && st.tick == 3000);
    assert(engine.seek(5));
    engine.play();
    render(engine, 1);
    assert(engine.status().tick == 5 && engine.status().regs[0][0] == 5);
    engine.stop();
    render(engine, 1);
    assert(engine.status().tick == 0 && !engine.status().playing);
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

// ── Source clock per file, target clock per choice, rescale in between ──

void putBe32(std::vector<uint8_t>& m, uint32_t v)
{
    for (int s = 24; s >= 0; s -= 8) m.push_back(static_cast<uint8_t>((v >> s) & 0xFF));
}

void putBe16(std::vector<uint8_t>& m, uint16_t v)
{
    m.push_back(static_cast<uint8_t>(v >> 8));
    m.push_back(static_cast<uint8_t>(v & 0xFF));
}

void putLe32At(std::vector<uint8_t>& m, std::size_t at, uint32_t v)
{
    for (int i = 0; i < 4; ++i) m[at + static_cast<std::size_t>(i)] = static_cast<uint8_t>((v >> (8 * i)) & 0xFF);
}

void testRegisterFileBoundaries()
{
    AyTimeline t;
    std::string error;
    const auto ym = aym::encodeYm5(makeCapture(), 0, std::string("A\0B", 3));
    const bool title = readYm(ym.data(), ym.size(), t, error) && t.title == "A B" &&
                       t.author == "POM2" && t.comment == "Mockingboard AY 1";

    const std::string signature = "YM3b";
    std::vector<uint8_t> ym3b(signature.begin(), signature.end());
    ym3b.resize(4 + 13 + 4, 0); // one register missing, followed by the loop footer
    const bool footer = !readYm(ym3b.data(), ym3b.size(), t, error);

    auto vgm = aym::encodeVgm(makeCapture());
    assert(!vgm.empty() && vgm.back() == 0x66);
    vgm.pop_back(); // the importer supports tunes missing the stop command
    const auto tag = vgm.size();
    vgm.insert(vgm.end(), {'G', 'd', '3', ' ', 0, 1, 0, 0, 0, 0, 0, 0});
    vgm.insert(vgm.end(), {'T', 0, 0, 0}); // title, followed by six empty strings
    vgm.resize(vgm.size() + 12, 0);
    putLe32At(vgm, 0x04, static_cast<uint32_t>(vgm.size() - 4));
    putLe32At(vgm, 0x14, static_cast<uint32_t>(tag - 0x14));
    putLe32At(vgm, tag + 8, 16);
    const bool tagBoundary = readVgm(vgm.data(), vgm.size(), t, error) && t.title == "T";
    vgm.insert(vgm.begin() + static_cast<std::ptrdiff_t>(tag), 0x66);
    putLe32At(vgm, 0x04, static_cast<uint32_t>(vgm.size() - 4));
    putLe32At(vgm, 0x14, static_cast<uint32_t>(tag + 1 - 0x14));
    putLe32At(vgm, tag + 1 + 8, 2); // the tag ends before the title terminator
    const bool tagLength = readVgm(vgm.data(), vgm.size(), t, error) && t.title.empty();
    if (!title) std::fprintf(stderr, "FAIL: an embedded NUL shifts the YM metadata and frames\n");
    if (!footer) std::fprintf(stderr, "FAIL: the YM3b loop footer was read as frame data\n");
    if (!tagBoundary || !tagLength) std::fprintf(stderr, "FAIL: VGM did not honor GD3 boundaries\n");
    assert(title && footer && tagBoundary && tagLength);
}

/// A one-frame YM5, header laid out as Leonard's table has it (offset 22 =
/// the chip clock, 26 = the player rate), uncompressed, interleaved.
std::vector<uint8_t> makeYm5(uint32_t clockHz, uint16_t rate)
{
    const char* head = "YM5!LeOnArD!";
    std::vector<uint8_t> m(head, head + 12);
    putBe32(m, 1);                   // 12: frames
    putBe32(m, 1);                   // 16: attributes, interleaved
    putBe16(m, 0);                   // 20: digidrums
    putBe32(m, clockHz);             // 22: clock
    putBe16(m, rate);                // 26: player rate
    putBe32(m, 0);                   // 28: loop frame
    putBe16(m, 0);                   // 32: extra data size
    m.push_back(0); m.push_back(0); m.push_back(0);   // title, author, comment
    const uint8_t frame[16] = { 252, 0, 0, 0, 0, 0, 0, 0x3E, 15, 0, 0, 0, 0, 0xFF, 0, 0 };
    m.insert(m.end(), frame, frame + 16);
    const char* end = "End!";
    m.insert(m.end(), end, end + 4);
    return m;
}

/// A minimal VGM 1.71: the AY clock field ($74), chip type ($78) and flags
/// ($79) as given, one AY write, end of data.
std::vector<uint8_t> makeVgm(uint32_t rawClock, uint8_t type, uint8_t flags)
{
    std::vector<uint8_t> v(0x100, 0);
    v[0] = 'V'; v[1] = 'g'; v[2] = 'm'; v[3] = ' ';
    putLe32At(v, 0x08, 0x171);
    putLe32At(v, 0x34, 0x100 - 0x34);
    putLe32At(v, 0x74, rawClock);
    v[0x78] = type;
    v[0x79] = flags;
    for (uint8_t b : { uint8_t{0xA0}, uint8_t{0x00}, uint8_t{0xFC}, uint8_t{0x66} }) v.push_back(b);
    putLe32At(v, 0x04, static_cast<uint32_t>(v.size() - 4));
    return v;
}

void testTuneImportAndEndPosition()
{
    int failures = 0;
    auto check = [&](bool ok, const char* name) {
        if (!ok) { std::fprintf(stderr, "FAIL: %s\n", name); ++failures; }
    };
    AyTimeline t;
    std::string err;
    for (const std::string id : {"YM2!", "YM3!", "YM3b"}) {
        std::vector<uint8_t> file(id.begin(), id.end());
        file.resize(4 + 27 + (id == "YM3b" ? 4 : 0));
        check(!loadTune(file, t, err), id.c_str());
    }
    {
        // YM2! (Mad Max): R11, R12 and R13 are written only when R13 != $FF
        // ([B] ST-Sound YmMusic.cpp:404-430 @ a27c2933); in a frame without
        // an R13 write, R12 is a digi-drum's timer divisor and must not reach
        // the envelope period (bug hunt 2026-12-17).
        std::vector<uint8_t> file = {'Y', 'M', '2', '!'};
        uint8_t regs[14][2] = {};                   // [register][frame], interleaved
        regs[11][0] = 0x10; regs[12][0] = 0x34; regs[13][0] = 0x08;
        regs[11][1] = 0x20; regs[12][1] = 0x56; regs[13][1] = 0xFF;
        for (auto& r : regs) file.insert(file.end(), r, r + 2);
        bool ok = loadTune(file, t, err);
        int r11 = -1, r12 = -1, r13 = -1, late = 0;
        for (const AyEvent& e : t.events) {
            if (e.tick == 0 && e.reg == 11) r11 = e.val;
            if (e.tick == 0 && e.reg == 12) r12 = e.val;
            if (e.tick == 0 && e.reg == 13) r13 = e.val;
            if (e.tick == 1 && (e.reg == 11 || e.reg == 12 || e.reg == 13)) ++late;
        }
        check(ok && r11 == 0x10 && r12 == 0 && r13 == 10 && late == 0, "YM2! R11/R12 only with R13");
    }
    for (const std::string& title : {std::string(u8"Démo"), std::string("D\xe9mo")}) {
        auto file = makeYm5(2000000, 50);
        file.insert(file.begin() + 34, title.begin(), title.end());
        check(loadTune(file, t, err) && t.title == u8"Démo",
              title.size() == 5 ? "UTF-8 YM title" : "legacy YM title");
    }

    auto tagged = [&](int field, const std::u16string& text) {
        auto file = makeVgm(2000000, 0, 0);
        const auto start = file.size();
        file.insert(file.end(), {'G','d','3',' ', 0,1,0,0, 0,0,0,0});
        for (int i = 0; i < 11; ++i) {
            if (i == field) for (char16_t ch : text) {
                file.push_back(static_cast<uint8_t>(ch));
                file.push_back(static_cast<uint8_t>(ch >> 8));
            }
            file.insert(file.end(), {0,0});
        }
        putLe32At(file, start + 8, static_cast<uint32_t>(file.size() - start - 12));
        putLe32At(file, 0x14, static_cast<uint32_t>(start - 0x14));
        putLe32At(file, 0x04, static_cast<uint32_t>(file.size() - 4));
        return loadTune(file, t, err);
    };
    check(tagged(0, u"Écho") && t.title == u8"Écho", "GD3 accented title");
    check(tagged(0, u"\U0001f3b5") && t.title == u8"\U0001f3b5", "GD3 surrogate pair");
    check(tagged(1, u"音") && t.title == u8"音", "GD3 Japanese title only");
    check(tagged(7, u"山") && t.author == u8"山", "GD3 Japanese author only");

    AyKeysEngine engine;
    auto tune = std::make_unique<AyTimeline>();
    tune->tickRate = 60;
    tune->lengthTicks = 1;
    engine.setSampleRate(22050); // 367.5 samples per tick
    assert(engine.loadTune(std::move(tune)));
    engine.play();
    render(engine, 500);
    check(engine.status().ended && engine.status().tick == 1, "end at fractional sample");
    assert(!failures);
}

void testClockSources()
{
    AyTimeline t;
    std::string err;
    // YM5: the header's clock, whatever machine it names; an unknown value
    // is kept exactly, with no machine name.
    struct { uint32_t hz; const char* name; } ym5[] = {
        { 2000000, "Atari ST" }, { 1773400, "ZX Spectrum 128" }, { 1000000, "Amstrad CPC" },
        { 1022727, "Apple II bus, NTSC" }, { 1234567, "" },
    };
    for (const auto& c : ym5) {
        const std::vector<uint8_t> f = makeYm5(c.hz, 50);
        assert(readYm(f.data(), f.size(), t, err));
        assert(t.clockHz == c.hz && t.clockSource == ClockSource::Header && t.clockName == c.name);
        assert(t.tickRate == 50 && t.clockOrigin.find("offset 22") != std::string::npos);
    }
    // YM3 and YM3b: no clock field, the Atari ST's by convention, 50 Hz.
    for (const char* id : { "YM3!", "YM3b" }) {
        std::vector<uint8_t> f(id, id + 4);
        f.resize(4 + 14 + (id[3] == 'b' ? 4 : 0), 0);
        assert(readYm(f.data(), f.size(), t, err));
        assert(t.clockHz == kAtariStClockHz && t.clockSource == ClockSource::Convention);
        assert(t.clockName == "Atari ST" && t.tickRate == 50);
        assert(t.clockOrigin.find("no clock") != std::string::npos);
    }
    // VGM: $74, the dual-chip bit masked off; the YM2149's pin-26 divider
    // halves it, and only for a YM2149-family chip type.
    {
        const std::vector<uint8_t> f = makeVgm(2000000u | 0x40000000u, 0x00, 0x01);
        assert(readVgm(f.data(), f.size(), t, err));
        assert(t.clockHz == 2000000.0 && t.chips == 2 && t.clockSource == ClockSource::Header);
        assert(t.clockName == "Atari ST" && t.clockOrigin.find("$74") != std::string::npos);
    }
    {
        const std::vector<uint8_t> f = makeVgm(4000000, 0x10, 0x11);
        assert(readVgm(f.data(), f.size(), t, err));
        assert(t.clockHz == 2000000.0 && t.clockOrigin.find("pin 26") != std::string::npos);
    }
    {
        const std::vector<uint8_t> f = makeVgm(4000000, 0x00, 0x10);   // an AY8910 has no pin 26
        assert(readVgm(f.data(), f.size(), t, err));
        assert(t.clockHz == 4000000.0 && t.clockName.empty());
    }
    // PT3: no clock in the file, a Spectrum assumed.
    const std::vector<uint8_t> m = mixedModule();
    assert(renderPt3(m.data(), m.size(), t, err));
    assert(t.clockHz == kSpectrumClockHz && t.clockSource == ClockSource::Convention);
    assert(t.clockName == "ZX Spectrum 128" && t.clockOrigin.find("PT3") != std::string::npos);
    std::printf("  clocks: YM5 / VGM from the header, YM3 / PT3 by convention\n");
}

// Hostile tunes (bug hunt 2026-12-09). A header clock of 4.29 GHz made the
// audio thread step every chip tick per sample on the "As written" target,
// thirty times slower than real time; and N writes on one tick with a
// one-sample loop made it apply all N on every sample. Both are refused or
// folded at load, where the audio thread never sees them.
void testHostileTunes()
{
    AyTimeline t;
    std::string err;
    {
        const std::vector<uint8_t> f = makeYm5(0xFFFFFFFFu, 50);
        assert(!readYm(f.data(), f.size(), t, err) && err.find("4294967295") != std::string::npos);
    }
    {
        const std::vector<uint8_t> f = makeVgm(0x3FFFFFFFu, 0, 0);
        assert(!readVgm(f.data(), f.size(), t, err) && err.find("1073741823") != std::string::npos);
    }
    {
        const std::vector<uint8_t> f = makeYm5(static_cast<uint32_t>(kMaxAyClockHz), 50);
        assert(readYm(f.data(), f.size(), t, err));     // the bound itself loads
    }
    // 10 000 writes to R8 and one to R0 on tick 0, a wait of one sample, the
    // end; the loop on the first command.
    std::vector<uint8_t> v(0x100, 0);
    v[0] = 'V'; v[1] = 'g'; v[2] = 'm'; v[3] = ' ';
    putLe32At(v, 0x08, 0x171);
    putLe32At(v, 0x34, 0x100 - 0x34);
    putLe32At(v, 0x74, 2000000);
    putLe32At(v, 0x1C, 0x100 - 0x1C);
    for (int i = 0; i < 10000; ++i) {
        for (uint8_t b : { uint8_t{0xA0}, uint8_t{0x08}, static_cast<uint8_t>(i & 0x0F) }) v.push_back(b);
        if (i == 5000) for (uint8_t b : { uint8_t{0xA0}, uint8_t{0x00}, uint8_t{0x55} }) v.push_back(b);
    }
    v.push_back(0x70);                                   // wait one sample
    for (uint8_t b : { uint8_t{0xA0}, uint8_t{0x08}, uint8_t{0x01} }) v.push_back(b);   // tick 1
    v.push_back(0x66);
    putLe32At(v, 0x04, static_cast<uint32_t>(v.size() - 4));
    assert(readVgm(v.data(), v.size(), t, err));
    assert(t.hasLoop && t.loopEvent == 0 && t.loopTick == 0);
    assert(t.events.size() == 3);                        // R8 and R0 at tick 0, R8 at tick 1
    assert(t.events[0].tick == 0 && t.events[0].reg == 8 && t.events[0].val == (9999 & 0x0F));
    assert(t.events[1].tick == 0 && t.events[1].reg == 0 && t.events[1].val == 0x55);
    assert(t.events[2].tick == 1 && t.events[2].reg == 8 && t.events[2].val == 0x01);
    {
        // A header total ($18) past the stream's own waits: the stream's sum
        // is the length, so the loop is reached at the $66 as VGMPlay reaches
        // it ([D] vgmplay-legacy VGMPlay.c:4873-4905 @ 8262c685). Trusting
        // the header gave 27 h of silence before the loop (bug hunt
        // 2026-12-22).
        std::vector<uint8_t> h(0x100, 0);
        h[0] = 'V'; h[1] = 'g'; h[2] = 'm'; h[3] = ' ';
        putLe32At(h, 0x08, 0x171);
        putLe32At(h, 0x34, 0x100 - 0x34);
        putLe32At(h, 0x74, 1773400);
        putLe32At(h, 0x18, 0xFFFFFFFFu);
        putLe32At(h, 0x1C, 0x100 - 0x1C);
        for (uint8_t b : std::initializer_list<uint8_t>{ 0xA0, 0x08, 0x0F, 0x62, 0xA0, 0x08, 0x00, 0x62, 0x66 })
            h.push_back(b);
        putLe32At(h, 0x04, static_cast<uint32_t>(h.size() - 4));
        assert(readVgm(h.data(), h.size(), t, err));
        assert(t.lengthTicks == 2 * 735 && t.hasLoop && t.loopTick == 0);
        assert(std::any_of(t.notes.begin(), t.notes.end(),
            [](const std::string& n) { return n.find("header's length") != std::string::npos; }));
    }
    std::printf("  hostile tunes: absurd clocks refused, one write a register a tick, header length\n");
}

void testRescaleMatrix()
{
    // The four targets, in the buttons' order, the Mockingboard first and by
    // default (the tool's purpose: hear a tune as an Apple II would play it).
    assert(kDefaultChipTarget == ChipTarget::Mockingboard && kChipTargetCount == 4);
    assert(static_cast<int>(ChipTarget::Mockingboard) == 0 && static_cast<int>(ChipTarget::AtariSt) == 1);
    assert(static_cast<int>(ChipTarget::Spectrum) == 2 && static_cast<int>(ChipTarget::AsWritten) == 3);
    assert(targetClockHz(ChipTarget::Spectrum, 1022727.0) == kSpectrumClockHz);
    assert(targetClockHz(ChipTarget::AtariSt, 1022727.0) == kAtariStClockHz);
    assert(targetClockHz(ChipTarget::Mockingboard, 1015625.0) == 1015625.0);
    // "As written" is the tune's own clock, whatever it is; with no tune the
    // piano falls back to the Mockingboard's, and is in tune there.
    assert(targetClockHz(ChipTarget::AsWritten, 1022727.0, 1234567.0) == 1234567.0);
    assert(targetClockHz(ChipTarget::AsWritten, 1015625.0, kAmstradCpcClockHz) == kAmstradCpcClockHz);
    assert(targetClockHz(ChipTarget::AsWritten, 1022727.0) == 1022727.0);
    assert(periodForNote(kNoteA4, targetClockHz(ChipTarget::AsWritten, 1022727.0)) == 145);
    assert(periodForNote(kNoteA4, targetClockHz(kDefaultChipTarget, 1022727.0)) == 145);

    // A4 = 440 Hz written for each source clock, rescaled to each target:
    // within one period step of the exact period, and a few cents of 440.
    const double clocks[] = { kSpectrumClockHz, kAtariStClockHz, 1022727.0, 1015625.0, kAmstradCpcClockHz };
    for (double from : clocks)
        for (double to : clocks) {
            const int p = periodForNote(kNoteA4, from);
            const int q = rescalePeriod(p, from, to, 4095);
            const double exact = to / (16.0 * 440.0);
            assert(std::fabs(q - exact) <= 1.0);
            assert(std::fabs(1200.0 * std::log2(to / (16.0 * q) / 440.0)) < 10.0);
            if (from == to) assert(q == p);
        }

    // Identity is bit-exact: equal clocks pass every byte, the bits a period
    // does not use included, for each of the three targets.
    uint8_t in[14], out[14];
    uint32_t seed = 99;
    for (double clock : { kSpectrumClockHz, kAtariStClockHz, 1022727.0 })
        for (int k = 0; k < 200; ++k) {
            for (auto& b : in) { seed = seed * 1664525u + 1013904223u; b = static_cast<uint8_t>(seed >> 24); }
            rescaleRegisters(in, clock, clock, out);
            assert(std::memcmp(in, out, 14) == 0);
        }

    // The clamps. Tone 12 bits, noise 5 bits, envelope 16 bits; a non-zero
    // period never becomes 0; 0 stays 0.
    const double mb = 1022727.0;
    assert(rescalePeriod(4000, mb, kAtariStClockHz, 4095) == 4095);       // 7822: ceiling
    assert(rescalePeriod(20, mb, kAtariStClockHz, 31) == 31);             // 39: ceiling
    assert(rescalePeriod(65535, mb, kAtariStClockHz, 65535) == 65535);
    assert(rescalePeriod(1, kAtariStClockHz, mb, 4095) == 1);             // 0.51: floor
    assert(rescalePeriod(1, kAtariStClockHz, mb, 31) == 1);
    assert(rescalePeriod(1, kAtariStClockHz, mb, 65535) == 1);
    assert(rescalePeriod(0, kAtariStClockHz, mb, 4095) == 0);
    // Through rescaleRegisters: the bits above a period's width ride along.
    const uint8_t hi[14] = { 0xFF, 0xFF, 0x01, 0x00, 0x00, 0x00, 0xFF, 0x38, 0, 0, 0, 0xFF, 0xFF, 0x0E };
    rescaleRegisters(hi, mb, kAtariStClockHz, out);
    assert(out[0] == 0xFF && out[1] == 0xFF);                             // $FFF x1.96: 4095
    assert(out[2] == 2 && out[3] == 0x00);                                // 1 -> 1.96 -> 2
    assert(out[4] == 0 && out[5] == 0);                                   // 0 stays 0
    assert(out[6] == 0xFF);                                               // 31 -> 31, bits 5-7 kept
    assert(out[11] == 0xFF && out[12] == 0xFF && out[7] == 0x38 && out[13] == 0x0E);

    // The piano is in tune on every target: each key whose period fits the
    // 12 bits comes back as the same note, A4 within a few cents.
    for (double clock : { kSpectrumClockHz, kAtariStClockHz, 1022727.0, 1015625.0 }) {
        for (int n = 0; n < kNoteCount; ++n) {
            if (clock / (16.0 * noteFrequency(n)) > 4095.0) continue;     // below the chip's range
            assert(std::lround(noteForPeriod(periodForNote(n, clock), clock)) == n);
        }
        assert(std::fabs(noteForPeriod(periodForNote(kNoteA4, clock), clock) - kNoteA4) < 0.05);
    }

    // The engine: a tune on its own clock plays byte for byte; on another
    // target its periods are rescaled, the unused bits kept.
    auto tune = std::make_unique<AyTimeline>();
    tune->tickRate = 50;
    tune->clockHz = kAtariStClockHz;
    tune->clockSource = ClockSource::Header;
    tune->events = { { 0, 0, 0, 0x1C }, { 0, 0, 1, 0xF3 }, { 0, 0, 6, 0xFF },
                     { 0, 0, 11, 0x34 }, { 0, 0, 12, 0x12 } };
    tune->lengthTicks = 1;
    AyKeysEngine e;
    e.setSampleRate(48000);
    assert(e.loadTune(std::move(tune)));
    e.setClock(kAtariStClockHz, true);
    e.play();
    render(e, 1);
    AyKeysEngine::Status st = e.status();
    assert(st.regs[0][0] == 0x1C && st.regs[0][1] == 0xF3 && st.regs[0][6] == 0xFF);
    assert(st.regs[0][11] == 0x34 && st.regs[0][12] == 0x12);
    e.setClock(mb, true);                                     // Atari ST -> Mockingboard
    render(e, 1);
    st = e.status();
    assert((st.regs[0][0] | (st.regs[0][1] & 0x0F) << 8) == 407);         // $31C x0.5114
    assert((st.regs[0][1] & 0xF0) == 0xF0);
    assert(st.regs[0][6] == (0xE0 | 16));                                 // 31 x0.5114
    assert((st.regs[0][11] | st.regs[0][12] << 8) == 2383);               // $1234 x0.5114
    e.setClock(kAtariStClockHz, true);                        // back: as written again
    render(e, 1);
    st = e.status();
    assert(st.regs[0][0] == 0x1C && st.regs[0][1] == 0xF3 && st.regs[0][6] == 0xFF);

    // "As written" on a clock no button names: the chips take the tune's
    // clock and every byte passes untouched.
    auto odd = std::make_unique<AyTimeline>();
    odd->tickRate = 50;
    odd->clockHz = 1234567.0;
    odd->events = { { 0, 0, 0, 0xAB }, { 0, 0, 1, 0xFE }, { 0, 0, 6, 0x7F }, { 0, 0, 11, 0x01 }, { 0, 0, 12, 0x80 } };
    odd->lengthTicks = 1;
    AyKeysEngine e2;
    e2.setSampleRate(44100);
    assert(e2.loadTune(std::move(odd)));
    e2.setClock(targetClockHz(ChipTarget::AsWritten, mb, e2.tune()->clockHz), true);
    e2.play();
    render(e2, 1);
    st = e2.status();
    assert(st.regs[0][0] == 0xAB && st.regs[0][1] == 0xFE && st.regs[0][6] == 0x7F);
    assert(st.regs[0][11] == 0x01 && st.regs[0][12] == 0x80);
    std::printf("  rescale: A4 on 5 x 5 clocks, identity bit-exact, clamps, piano in tune, as written\n");
}

// ── A tiny -lh5- ENCODER, for fixtures only ─────────────────────────────
// It takes the tokens it is given (no match search) and writes them as the
// format says (LhaArchive.h names the rules): every table either a single
// symbol (count 0) or a complete canonical code, "balanced" (lengths L-1
// and L) or "skewed" (1, 2, 3, ... k-1, k-1: long lengths, the unary path).

namespace lhafix {

struct Tok {
    int lit = -1;            // 0-255: a literal; -1: a match
    int len = 0, dist = 0;   // match length 3-256, distance 1-8192
};

struct Bits {
    std::vector<uint8_t> b;
    long n = 0;
    void put(unsigned v, int count)
    {
        for (int i = count - 1; i >= 0; --i) {
            if (n % 8 == 0) b.push_back(0);
            if ((v >> i) & 1u) b.back() = static_cast<uint8_t>(b.back() | (0x80u >> (n % 8)));
            ++n;
        }
    }
};

/// A complete prefix code over the symbols `used` marks (2 or more).
std::vector<uint8_t> codeLengths(const std::vector<bool>& used, bool skew)
{
    std::vector<int> syms;
    for (std::size_t i = 0; i < used.size(); ++i)
        if (used[i]) syms.push_back(static_cast<int>(i));
    const int k = static_cast<int>(syms.size());
    std::vector<uint8_t> len(used.size(), 0);
    if (skew && k <= 17) {
        for (int i = 0; i < k; ++i) len[static_cast<std::size_t>(syms[static_cast<std::size_t>(i)])] =
            static_cast<uint8_t>(i + 1 < k ? i + 1 : k - 1);
        return len;
    }
    int l = 0;
    while ((1 << l) < k) ++l;
    const int shortOnes = (1 << l) - k;                    // these get l-1 bits
    for (int i = 0; i < k; ++i)
        len[static_cast<std::size_t>(syms[static_cast<std::size_t>(i)])] = static_cast<uint8_t>(i < shortOnes ? l - 1 : l);
    return len;
}

/// Canonical codes for `len`: shortest first, then by symbol (as ar002).
std::vector<unsigned> canonical(const std::vector<uint8_t>& len)
{
    unsigned count[18] = {}, next[18] = {};
    for (uint8_t l : len) ++count[l];
    count[0] = 0;
    unsigned code = 0;
    for (int l = 1; l <= 16; ++l) { code = (code + count[l - 1]) << 1; next[l] = code; }
    std::vector<unsigned> c(len.size(), 0);
    for (std::size_t i = 0; i < len.size(); ++i)
        if (len[i]) c[i] = next[len[i]]++;
    return c;
}

struct Table {
    bool single = false;
    int sym = 0;
    std::vector<uint8_t> len;
    std::vector<unsigned> code;
    void build(const std::vector<bool>& used, bool skew, int fallback = 0)
    {
        int k = 0, last = fallback;
        for (std::size_t i = 0; i < used.size(); ++i)
            if (used[i]) { ++k; last = static_cast<int>(i); }
        single = k <= 1;
        sym = last;
        if (!single) { len = codeLengths(used, skew); code = canonical(len); }
    }
    void put(Bits& w, int s) const
    {
        if (!single) w.put(code[static_cast<std::size_t>(s)], len[static_cast<std::size_t>(s)]);
    }
};

/// The temp / position table header (ar002 read_pt_len's input).
void writePt(Bits& w, const Table& t, int nbit, int special)
{
    if (t.single) { w.put(0, nbit); w.put(static_cast<unsigned>(t.sym), nbit); return; }
    int n = static_cast<int>(t.len.size());
    while (n > 0 && t.len[static_cast<std::size_t>(n - 1)] == 0) --n;
    w.put(static_cast<unsigned>(n), nbit);
    for (int i = 0; i < n;) {
        const int l = t.len[static_cast<std::size_t>(i)];
        if (l < 7) w.put(static_cast<unsigned>(l), 3);
        else { w.put(7, 3); for (int k = 7; k < l; ++k) w.put(1, 1); w.put(0, 1); }
        ++i;
        if (i == special) {
            int z = 0;
            while (z < 3 && i + z < n && t.len[static_cast<std::size_t>(i + z)] == 0) ++z;
            w.put(static_cast<unsigned>(z), 2);
            i += z;
        }
    }
}

int positionSymbol(int dist, unsigned& extra, int& extraBits)
{
    const unsigned v = static_cast<unsigned>(dist - 1);
    int j = 0;
    while ((v >> j) != 0) ++j;                             // bit length of v
    extraBits = j > 1 ? j - 1 : 0;
    extra = j > 1 ? v - (1u << (j - 1)) : 0;
    return j;
}

/// One block: its tables, then its tokens.
void writeBlock(Bits& w, const std::vector<Tok>& toks, bool skew)
{
    std::vector<bool> cUsed(510, false), pUsed(14, false);
    for (const Tok& t : toks) {
        if (t.lit >= 0) { cUsed[static_cast<std::size_t>(t.lit)] = true; continue; }
        cUsed[static_cast<std::size_t>(t.len + 253)] = true;
        unsigned e; int eb;
        pUsed[static_cast<std::size_t>(positionSymbol(t.dist, e, eb))] = true;
    }
    Table c, p, tt;
    c.build(cUsed, false);
    p.build(pUsed, skew);
    // The code-length list as temp-table symbols: 0 / 1+4 bits / 2+9 bits
    // for runs of unused codes, length+2 otherwise.
    struct TSym { int s; unsigned extra; int bits; };
    std::vector<TSym> tl;
    int n = 0;
    if (!c.single) {
        n = 510;
        while (n > 0 && c.len[static_cast<std::size_t>(n - 1)] == 0) --n;
        for (int i = 0; i < n;) {
            if (c.len[static_cast<std::size_t>(i)]) { tl.push_back({ c.len[static_cast<std::size_t>(i)] + 2, 0, 0 }); ++i; continue; }
            int run = 0;
            while (i + run < n && c.len[static_cast<std::size_t>(i + run)] == 0) ++run;
            i += run;
            while (run > 0) {
                if (run >= 20) { const int r = run > 531 ? 531 : run; tl.push_back({ 2, static_cast<unsigned>(r - 20), 9 }); run -= r; }
                else if (run >= 3) { const int r = run > 18 ? 18 : run; tl.push_back({ 1, static_cast<unsigned>(r - 3), 4 }); run -= r; }
                else { tl.push_back({ 0, 0, 0 }); --run; }
            }
        }
    }
    std::vector<bool> tUsed(19, false);
    for (const TSym& s : tl) tUsed[static_cast<std::size_t>(s.s)] = true;
    tt.build(tUsed, skew);

    w.put(static_cast<unsigned>(toks.size()), 16);
    writePt(w, tt, 5, 3);
    if (c.single) { w.put(0, 9); w.put(static_cast<unsigned>(c.sym), 9); }
    else {
        w.put(static_cast<unsigned>(n), 9);
        for (const TSym& s : tl) { tt.put(w, s.s); if (s.bits) w.put(s.extra, s.bits); }
    }
    writePt(w, p, 4, -1);
    for (const Tok& t : toks) {
        if (t.lit >= 0) { c.put(w, t.lit); continue; }
        c.put(w, t.len + 253);
        unsigned e; int eb;
        p.put(w, positionSymbol(t.dist, e, eb));
        if (eb) w.put(e, eb);
    }
}

/// What the tokens decode to (history before the start reads as spaces,
/// as LhaArchive.h says).
std::vector<uint8_t> expand(const std::vector<std::vector<Tok>>& blocks)
{
    std::vector<uint8_t> out;
    for (const auto& blk : blocks)
        for (const Tok& t : blk) {
            if (t.lit >= 0) { out.push_back(static_cast<uint8_t>(t.lit)); continue; }
            for (int k = 0; k < t.len; ++k) {
                const long src = static_cast<long>(out.size()) - t.dist;
                out.push_back(src >= 0 ? out[static_cast<std::size_t>(src)] : uint8_t{0x20});
            }
        }
    return out;
}

void le16(std::vector<uint8_t>& v, unsigned x) { v.push_back(x & 0xFF); v.push_back((x >> 8) & 0xFF); }
void le32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back((x >> (8 * i)) & 0xFF); }

/// A one-member archive at header `level` (0, 1 or 2). Level 1 and 2 carry
/// a filename extended header ($01).
std::vector<uint8_t> archive(const char* method, const std::vector<uint8_t>& packed,
                             const std::vector<uint8_t>& original, int level, const std::string& name = "TUNE.YM")
{
    const uint16_t crc = aykeys::lha::crc16(original.data(), original.size());
    std::vector<uint8_t> h;
    if (level == 2) {
        std::vector<uint8_t> ext = { 0x01 };                // filename header: type, name, next size
        ext.insert(ext.end(), name.begin(), name.end());
        le16(ext, 0);
        h.resize(2);                                        // total size, patched below
        h.insert(h.end(), method, method + 5);
        le32(h, static_cast<uint32_t>(packed.size()));
        le32(h, static_cast<uint32_t>(original.size()));
        le32(h, 0x5F000000u);                               // Unix time
        h.push_back(0x20);
        h.push_back(2);
        le16(h, crc);
        h.push_back('U');
        le16(h, static_cast<unsigned>(ext.size()));
        h.insert(h.end(), ext.begin(), ext.end());
        h[0] = static_cast<uint8_t>(h.size() & 0xFF);
        h[1] = static_cast<uint8_t>(h.size() >> 8);
    } else {
        std::vector<uint8_t> base;                          // from offset 2
        base.insert(base.end(), method, method + 5);
        std::vector<uint8_t> ext;
        if (level == 1) {
            ext = { 0x01 };
            ext.insert(ext.end(), name.begin(), name.end());
            le16(ext, 0);
        }
        le32(base, static_cast<uint32_t>(packed.size() + ext.size()));   // level 1: skip size
        le32(base, static_cast<uint32_t>(original.size()));
        le32(base, 0x5A215A21u);                           // DOS time
        base.push_back(level == 1 ? 0x20 : 0x00);
        base.push_back(static_cast<uint8_t>(level));
        const std::string nm = level == 1 ? std::string() : name;
        base.push_back(static_cast<uint8_t>(nm.size()));
        base.insert(base.end(), nm.begin(), nm.end());
        le16(base, crc);
        if (level == 1) { base.push_back('U'); le16(base, static_cast<unsigned>(ext.size())); }
        unsigned sum = 0;
        for (uint8_t x : base) sum += x;
        h.push_back(static_cast<uint8_t>(base.size()));
        h.push_back(static_cast<uint8_t>(sum & 0xFF));
        h.insert(h.end(), base.begin(), base.end());
        h.insert(h.end(), ext.begin(), ext.end());
    }
    h.insert(h.end(), packed.begin(), packed.end());
    h.push_back(0);                                         // end of archive
    return h;
}

struct Fixture {
    std::string what;
    std::vector<uint8_t> original, file;
};

std::vector<uint8_t> pack(const std::vector<std::vector<Tok>>& blocks, bool skew)
{
    Bits w;
    for (const auto& blk : blocks) writeBlock(w, blk, skew);
    return w.b;
}

std::vector<Tok> literals(const std::string& s)
{
    std::vector<Tok> v;
    for (unsigned char ch : s) { Tok t; t.lit = ch; v.push_back(t); }
    return v;
}

Tok match(int len, int dist) { Tok t; t.len = len; t.dist = dist; return t; }

/// The fixtures: each feature of the format once, at least.
std::vector<Fixture> fixtures()
{
    std::vector<Fixture> f;
    auto add = [&](const std::string& what, const std::vector<std::vector<Tok>>& blocks, bool skew, int level) {
        Fixture x;
        x.what = what;
        x.original = expand(blocks);
        x.file = archive("-lh5-", pack(blocks, skew), x.original, level);
        f.push_back(x);
    };
    // Literals only: several codes, no position table in use (single).
    add("literals", { literals("YM3! literal-only block, POM2") }, false, 0);
    // Matches: one overlapping its own output (distance 3, length 60).
    {
        std::vector<Tok> b = literals("abc");
        b.push_back(match(60, 3));
        b.push_back(match(4, 7));
        for (Tok t : literals("xyz")) b.push_back(t);
        b.push_back(match(10, 33));
        add("overlapping matches", { b }, false, 0);
    }
    // Two blocks, different tables; skewed lengths (the unary path).
    {
        std::vector<Tok> a = literals("first block, its own tables ");
        a.push_back(match(5, 6));
        std::vector<Tok> b = literals("SECOND BLOCK");
        b.push_back(match(12, 12));
        b.push_back(match(3, 1));
        for (int d : { 1, 2, 3, 4, 8, 16, 32, 50, 200, 1000, 5000 }) b.push_back(match(3, d));
        add("two blocks, skewed tables", { a, b }, true, 1);
    }
    // A single-symbol code table (and temp / position tables single too).
    add("single-symbol tables", { std::vector<Tok>(1000, literals("Z")[0]) }, false, 0);
    // Every byte once: 256 codes of 8 bits, so the temp table is single.
    {
        std::vector<Tok> b;
        for (int i = 0; i < 256; ++i) { Tok t; t.lit = i; b.push_back(t); }
        add("every byte, temp table single", { b }, false, 2);
    }
    // The longest match at the longest distance, over 8 KB of literals.
    {
        std::vector<Tok> b;
        uint32_t s = 7;
        for (int i = 0; i < 8192; ++i) { s = s * 1103515245u + 12345u; Tok t; t.lit = static_cast<int>((s >> 16) & 0xFF); b.push_back(t); }
        b.push_back(match(256, 8192));
        b.push_back(match(256, 1));
        add("256 bytes from 8192 back", { b }, false, 0);
    }
    // A match reaching before the start reads spaces.
    {
        std::vector<Tok> b = { match(5, 1) };
        for (Tok t : literals("<- spaces")) b.push_back(t);
        add("history before the start", { b }, false, 0);
    }
    // Stored (-lh0-).
    {
        Fixture x;
        x.what = "stored -lh0-";
        const std::string s = "YM3!stored, not packed";
        x.original.assign(s.begin(), s.end());
        x.file = archive("-lh0-", x.original, x.original, 0);
        f.push_back(x);
    }
    return f;
}

}  // namespace lhafix

void testLhaArchive()
{
    using namespace aykeys::lha;
    // [B] CRC-16/ARC's check value (poly $A001 reflected, initial 0).
    const uint8_t check[] = { '1', '2', '3', '4', '5', '6', '7', '8', '9' };
    assert(crc16(check, sizeof check) == 0xBB3D);

    // Every fixture unpacks to what its tokens say. (Each was also checked
    // with lhasa 0.6.0 when this test was written: identical.)
    const std::vector<lhafix::Fixture> fx = lhafix::fixtures();
    std::vector<uint8_t> out;
    Member m;
    std::string err;
    for (const lhafix::Fixture& f : fx) {
        const bool ok = unpack(f.file.data(), f.file.size(), out, m, err);
        if (!ok) std::printf("    %s: %s\n", f.what.c_str(), err.c_str());
        assert(ok && out == f.original);
        assert(m.originalSize == f.original.size());
    }
    assert(fx.size() == 8);
    // Header levels as built: 0, 0, 1, 0, 2, 0, 0, 0 (the stored one is 0).
    assert(readHeader(fx[2].file.data(), fx[2].file.size(), m, err) && m.level == 1 && m.method == "-lh5-");
    assert(readHeader(fx[4].file.data(), fx[4].file.size(), m, err) && m.level == 2);
    assert(readHeader(fx[0].file.data(), fx[0].file.size(), m, err) && m.level == 0 && m.name == "TUNE.YM");

    // A YM inside: unpacked transparently by the loader, and said so.
    const std::vector<uint8_t> ym = makeYm5(2000000, 50);
    std::vector<lhafix::Tok> toks;
    for (uint8_t b : ym) { lhafix::Tok t; t.lit = b; toks.push_back(t); }
    toks.push_back(lhafix::match(40, static_cast<int>(ym.size())));     // the file again, partly
    const std::vector<uint8_t> ymBody = lhafix::expand({ toks });
    const std::vector<uint8_t> packedYm = lhafix::archive("-lh5-", lhafix::pack({ toks }, false), ymBody, 0);
    AyTimeline t;
    assert(loadTune(packedYm, t, err));
    assert(t.format == "YM5" && t.clockHz == 2000000.0 && t.clockSource == ClockSource::Header);
    assert(t.clockOrigin.find("LHA-packed (lh5)") != std::string::npos);
    std::vector<uint8_t> ym3(4 + 14, 0);
    std::memcpy(ym3.data(), "YM3!", 4);
    assert(loadTune(lhafix::archive("-lh0-", ym3, ym3, 2), t, err));
    assert(t.format == "YM3" && t.clockOrigin.find("LHA-packed (lh0)") != std::string::npos);

    // Negative controls. Each is refused, and says why.
    auto refused = [&](const std::vector<uint8_t>& f, const char* why, std::size_t cap = kMaxOriginalBytes) {
        const bool ok = unpack(f.data(), f.size(), out, m, err, cap);
        if (ok || err.find(why) == std::string::npos) std::printf("    expected \"%s\", got \"%s\"\n", why, err.c_str());
        assert(!ok && err.find(why) != std::string::npos && out.empty());
    };
    {   // the header checksum
        std::vector<uint8_t> f = fx[0].file;
        f[1] ^= 0x5A;
        refused(f, "checksum");
    }
    {   // the member's CRC-16: one stored byte changed
        std::vector<uint8_t> f = fx[7].file;
        assert(readHeader(f.data(), f.size(), m, err));
        f[m.dataOffset + 3] ^= 0x01;
        refused(f, "CRC");
    }
    // Methods other than -lh5- / -lh0-, named.
    refused(lhafix::archive("-lh6-", lhafix::pack({ lhafix::literals("x") }, false), { 'x' }, 0), "-lh6-");
    refused(lhafix::archive("-lh7-", lhafix::pack({ lhafix::literals("x") }, false), { 'x' }, 1), "-lh7-");
    refused(lhafix::archive("-lzs-", { 'x' }, { 'x' }, 0), "-lzs-");
    // The original size past the cap (here a cap of 1000 bytes).
    refused(fx[5].file, "cap", 1000);
    {   // a header that claims 9 MiB: refused before anything is allocated
        std::vector<uint8_t> f = fx[0].file;
        const uint32_t big = 9u * 1024u * 1024u;
        for (int i = 0; i < 4; ++i) f[11 + static_cast<std::size_t>(i)] = static_cast<uint8_t>(big >> (8 * i));
        unsigned sum = 0;
        for (std::size_t i = 2; i < static_cast<std::size_t>(f[0]) + 2; ++i) sum += f[i];
        f[1] = static_cast<uint8_t>(sum & 0xFF);
        refused(f, "cap");
    }
    // Truncated: the file cut inside the data, and a stream that runs out
    // before the original size although the header agrees with it.
    {
        std::vector<uint8_t> f(fx[5].file.begin(), fx[5].file.begin() + 200);
        refused(f, "truncated");
        std::vector<lhafix::Tok> many;
        for (int i = 0; i < 4000; ++i) { lhafix::Tok tk; tk.lit = (i * 7) & 0xFF; many.push_back(tk); }
        std::vector<uint8_t> half = lhafix::pack({ many }, false);
        const std::vector<uint8_t> whole = lhafix::expand({ many });
        half.resize(half.size() / 2);
        refused(lhafix::archive("-lh5-", half, whole, 0), "truncated -lh5- stream");
    }
    // Every truncation of a real archive is refused (all but its end mark).
    for (std::size_t n = 0; n + 1 < fx[2].file.size(); ++n)
        assert(!unpack(fx[2].file.data(), n, out, m, err));
    {   // a table that is not a prefix code: one code of length 1
        lhafix::Bits w;
        w.put(1, 16);          // one symbol in the block
        w.put(1, 5);           // temp table: one length...
        w.put(1, 3);           // ...of 1 bit: half a code
        w.put(0, 32);
        refused(lhafix::archive("-lh5-", w.b, { 0 }, 0), "prefix code");
    }
    {   // two members: an archive, not one tune
        std::vector<uint8_t> f(fx[0].file.begin(), fx[0].file.end() - 1);   // no end mark
        f.insert(f.end(), fx[1].file.begin(), fx[1].file.end());
        refused(f, "several");
    }
    {   // header level 3
        std::vector<uint8_t> f = fx[0].file;
        f[20] = 3;
        refused(f, "level 3");
    }
    std::printf("  LHA: lh5 / lh0, header levels 0-2, %zu fixtures, CRC, cap, truncation, methods named\n",
                fx.size());
}

// The position the window shows: tenths are rounded before the minutes are
// split off (59.96 s was "0:60.0").
void testTimeText()
{
    assert(timeText(0.0) == "0:00.0");
    assert(timeText(-1.0) == "0:00.0");
    assert(timeText(9.04) == "0:09.0");
    assert(timeText(59.94) == "0:59.9");
    assert(timeText(59.96) == "1:00.0");
    assert(timeText(119.97) == "2:00.0");
    assert(timeText(3725.5) == "62:05.5");
}

}  // namespace

int main()
{
    std::printf("ay_keys:\n");
    testHostileTunes();
    testPt3Frames();
    testPt3VersionTables();
    testPt3Glissando();
    testPt3Portamento();
    testPt3VolumeTables();
    testPt3EnvelopeOffsetSlide();
    testPt3FreshLoad();
    testPt3Refusals();
    testPt3SixChannels();
    testMb1();
    testElectricDuet();
    testPitch();
    testVgmRoundTrip();
    testYmRoundTrip();
    testRegisterFileBoundaries();
    testEngineTiming();
    testSeekTransport();
    testKeyboardAcrossCpuStop();
    testTuneImportAndEndPosition();
    testClockSources();
    testRescaleMatrix();
    testLhaArchive();
    testTimeText();
    std::printf("ay_keys: all passed\n");
    return 0;
}
