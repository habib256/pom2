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

// alf_music_card — the A.L.F. Apple Music II / MC1 (AlfMusicCard.h, whose
// header grades every fact), with hand-written register sequences only:
//   1. decode: $C0n0 left, $C0n1 right, $C0n2 middle, $C0n3-$C0n7 no chip,
//      A3 not decoded ($C0n8-$C0nF mirror); a read is the floating bus;
//   2. the SN76489 write protocol and its edge cases (Sn76489.h);
//   3. pitch: f = 2 x bus / (32 D) — Q3, an octave above MAME — on NTSC and
//      PAL, unchanged under an accelerator;
//   4. the attenuator, 2 dB a step, measured on the rendered output;
//   5. the noise register bit for bit against the SN76489's (15 bits, taps
//      0 and 1 into bit 14), periodic and white, its rates and its restart;
//   6. stereo routing: left chip left, right chip right, middle both;
//   7. power-on (full volume, as ALF's manual warns), RESET leaving the
//      chips alone, ALF's own init loop silencing them;
//   8. READY: never a stall, but a write inside a chip's 16-cycle load is
//      counted — and ALF's 18-cycle spacing is too short under a TransWarp;
//   9. snapshot: strict, byte-identical;
//  10. session: kind 45, recapture, continuation, malformed records refused.

#include "AlfMusicCard.h"
#include "Block512Backing.h"
#include "EmulationController.h"
#include "M6502.h"
#include "Memory.h"
#include "SessionArchive.h"
#include "SessionMachine.h"
#include "SessionSnapshot.h"
#include "SlotBus.h"
#include "Sn76489Synth.h"
#include "SystemProfile.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using pom2::AlfMusicCard;
namespace sn = pom2::sn;

namespace {
int failures = 0;
void expect(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}

using Blob = std::vector<uint8_t>;
Blob blob(const AlfMusicCard& c) { Blob b; c.appendSnapshotState(b); return b; }

constexpr double kNtsc = 1022727.0;
constexpr double kPal  = 1015625.0;

// ALF's own initialisation (manual § 7): every attenuator to 15, noise $E7.
void silence(AlfMusicCard& c, int chip)
{
    for (uint8_t b : { 0x9F, 0xBF, 0xDF, 0xFF, 0xE7 })
        c.deviceSelectWrite(static_cast<uint8_t>(chip), b);
}
void silenceAll(AlfMusicCard& c) { for (int i = 0; i < 3; ++i) silence(c, i); }

void tone(AlfMusicCard& c, int chip, int ch, int divider, int atten)
{
    const uint8_t r = static_cast<uint8_t>(ch * 2);
    c.deviceSelectWrite(static_cast<uint8_t>(chip), static_cast<uint8_t>(0x80 | (r << 4) | (divider & 0x0F)));
    c.deviceSelectWrite(static_cast<uint8_t>(chip), static_cast<uint8_t>((divider >> 4) & 0x3F));
    c.deviceSelectWrite(static_cast<uint8_t>(chip), static_cast<uint8_t>(0x90 | (r << 4) | (atten & 0x0F)));
}

struct Render { std::vector<float> l, r; };
Render render(AlfMusicCard& c, int frames)
{
    Render out{ std::vector<float>(size_t(frames)), std::vector<float>(size_t(frames)) };
    c.render(out.l.data(), out.r.data(), frames);
    return out;
}

// Cycles of a square wave: crossings of the midpoint between its extremes.
double frequency(const std::vector<float>& s, double seconds)
{
    const auto [lo, hi] = std::minmax_element(s.begin(), s.end());
    const float mid = 0.5f * (*lo + *hi);
    int crossings = 0;
    for (size_t i = 1; i < s.size(); ++i)
        if ((s[i - 1] < mid) != (s[i] < mid)) ++crossings;
    return crossings / 2.0 / seconds;
}
float peak(const std::vector<float>& s)
{
    float p = 0.0f;
    for (float v : s) p = std::max(p, std::fabs(v));
    return p;
}

std::unique_ptr<AlfMusicCard> offlineCard(double stock, double cpu)
{
    auto c = std::make_unique<AlfMusicCard>(4);
    c->setSampleRate(44100);
    c->setDcBlock(false);
    c->setStandardClock(stock);
    c->setCpuClock(cpu);
    return c;
}

// ── 1. Decode ─────────────────────────────────────────────────────────────
void testDecode()
{
    const int want[16] = { 0, 1, 2, -1, -1, -1, -1, -1, 0, 1, 2, -1, -1, -1, -1, -1 };
    for (uint8_t a = 0; a < 16; ++a)
        expect(AlfMusicCard::chipFor(a) == want[a], "port decode: A0-A2, A3 ignored");
    expect(AlfMusicCard::Left == 0 && AlfMusicCard::Right == 1 && AlfMusicCard::Middle == 2,
           "$C0n0 left, $C0n1 right, $C0n2 middle (schematic + manual; MAME swaps 1 and 2)");

    SlotBus bus;
    int calls = 0;
    bus.setFloatingBusSource([&calls]() { ++calls; return static_cast<uint8_t>(0x30 + calls); });
    auto card = std::make_unique<AlfMusicCard>(2);
    AlfMusicCard* alf = card.get();
    bus.plug(2, std::move(card));
    bus.deviceSelectWrite(0xC0A9, 0x8C);          // $C0n9 = port 1 (right)
    expect(alf->registers(1).reg[0] == 0x0C, "$C0n9 mirrors $C0n1");
    expect(alf->registers(0).reg[0] == 0 && alf->registers(2).reg[0] == 0, "... and only it");
    bus.deviceSelectWrite(0xC0A3, 0x8F);          // the empty fourth position
    bus.deviceSelectWrite(0xC0A6, 0x8F);          // the access socket
    for (int i = 0; i < 3; ++i) expect(alf->registers(i).reg[0] != 0x0F, "$C0n3-$C0n7 reach no chip");
    const int before = calls;
    const uint8_t a = bus.deviceSelectRead(0xC0A0);
    const uint8_t b = bus.deviceSelectRead(0xC0A1);
    expect(calls > before && a != b && a != 0x8C,
           "a read is the floating bus: no driver (MAME's read-back of the latch is not the card)");
}

// ── 2. Write protocol ────────────────────────────────────────────────────
// [B] TI SN76489A Applications Report, Examples 2–4 (pp. 3–6) and
// SN76489AN §§1–7. Exercise the common interface on both synth profiles.
// TI's clock here is a fixture, independent of the actual MC1 bus.
void testTiExamples()
{
    for (auto variant : {sn::kSN76489, sn::kSN76489A}) {
        sn::ChipSynth chip;
        chip.powerOn(variant);
        chip.write(0xA8);
        chip.write(0x13);
        expect(chip.regs.reg[2] == 312, "TI Example 2: tone 2 divider 312");
        // Count complete periods without assuming a power-up phase.
        int last = -1, edges = 0;
        for (int tick = 0; tick < 3 * 624; ++tick) {
            const bool before = chip.output[1];
            chip.stepTick();
            if (before || !chip.output[1]) continue;
            if (last >= 0) expect(tick - last == 624, "TI: 9984 clocks per cycle at n=312");
            last = tick;
            ++edges;
        }
        expect(edges == 3, "TI: three rising edges");
        chip.write(0xD2);
        chip.write(0xF9);
        expect(chip.regs.attenuation(2) == 2 && chip.regs.attenuation(3) == 9,
               "TI Example 4: 4 dB tone 3 and 18 dB noise");
        // Table 1 and Example 4: check the whole mixer, one channel at a time.
        for (int ch = 0; ch < 4; ++ch) {
            for (int c = 0; c < 4; ++c) chip.output[c] = (ch == c);
            for (int code = 0; code < 16; ++code) {
                chip.write(uint8_t(0x90 | (ch << 5) | code));
                const double level = std::fabs(chip.mix());
                if (code == 15) expect(level == 0, "1111 disconnects the channel");
                else expect(std::fabs(20 * std::log10(level) + 2 * code) < 1e-5,
                            "TI: measured attenuation in dB");
            }
        }
        // §3: unequal contributions make omissions and duplicate channels visible.
        for (int ch = 0; ch < 4; ++ch) chip.write(uint8_t(0x90 | (ch << 5) | (3 * ch)));
        for (int mask = 0; mask < 16; ++mask) {
            double sum = 0;
            for (int ch = 0; ch < 4; ++ch) {
                chip.output[ch] = (mask >> ch) & 1;
                if (chip.output[ch]) sum += std::pow(10.0, -0.3 * ch);
            }
            expect(std::fabs(std::fabs(chip.mix()) - sum) < 1e-6, "TI: summed channel outputs");
        }
        // Table 3 prints 00 twice. Example 3 orders the codes 00/01/10.
        // Observe actual shifts rather than querying the reload helper.
        for (int control = 0; control < 8; ++control) {
            chip.powerOn(variant);
            chip.write(0xC5);
            chip.write(0x02); // tone 3 divider 37
            chip.write(uint8_t(0xE0 | control));
            const int clocks[] = {512, 1024, 2048, 32 * 37};
            const int spacing = clocks[control & 3] / 16;
            int previous = -1, shifts = 0;
            for (int tick = 0; tick < 6 * spacing; ++tick) {
                const auto before = chip.rng;
                chip.stepTick();
                if (before == chip.rng) continue;
                if (previous >= 0) expect(tick - previous == spacing, "TI noise shift spacing");
                previous = tick;
                ++shifts;
            }
            expect(shifts == 6, "TI: six noise shifts in six periods");
        }
    }

    // §4 permits repeated high-byte transfers on the same tone address.
    // §6 marks D6 unused. Exercise every nonzero divider on all channels.
    for (int ch = 0; ch < 3; ++ch)
    for (int low = 0; low < 16; ++low) {
        sn::Registers r;
        r.write(uint8_t(0x80 | (ch << 5) | low));
        for (int high = 0; high < 64; ++high) {
            const int divisor = 16 * high + low;
            if (!divisor) continue;
            for (int unused : {0, 0x40}) {
                r.write(uint8_t(unused | high));
                expect(r.period(ch) == divisor && r.latched == 2 * ch,
                       "TI: high-byte sweep preserves address and low nibble");
            }
        }
    }
    for (int control = 0; control < 8; ++control) {
        sn::Registers r;
        r.write(uint8_t(0xE8 | control));
        expect(r.noiseControl() == control, "TI: D3 unused on the noise latch");
    }
}

void testProtocol()
{
    sn::Registers r;
    for (int i = 0; i < 8; ++i) expect(r.reg[i] == 0, "power-on: every register 0 (full volume)");
    r.write(0x8A);
    expect(r.reg[0] == 0x00A && r.latched == 0, "a latch byte sets the low nibble at once");
    r.write(0x3F);
    expect(r.reg[0] == 0x3FA, "a data byte sets a divider's high six bits");
    r.write(0x05);
    expect(r.reg[0] == 0x05A, "a second data byte replaces the high bits, keeps the low");
    expect(r.period(0) == 0x05A, "the counter uses the register");
    sn::Registers z;
    z.write(0x22);
    expect(z.reg[0] == 0x220, "a data byte with no latch goes to R0's high bits (latched = 0)");
    expect(z.period(1) == 0x400, "divider 0 counts 1024");
    sn::Registers v;
    v.write(0x93);
    v.write(0x47);
    expect(v.reg[1] == 0x7, "a data byte to an attenuator sets its four bits");
    expect(v.attenuation(0) == 7, "attenuation reads back");
    sn::Registers n;
    expect(n.write(0xE5) && n.noiseControl() == 5, "a latch to R6 restarts the noise");
    expect(n.write(0x02) && n.noiseControl() == 2, "so does a data byte while R6 is latched");
    expect(!n.write(0x80), "a write elsewhere does not");
    expect(n.valid(), "registers written by the protocol are always in range");
}

// ── 3. Pitch ──────────────────────────────────────────────────────────────
double measuredTone(double stock, double cpu, int divider)
{
    auto c = offlineCard(stock, cpu);
    silenceAll(*c);
    tone(*c, AlfMusicCard::Left, 0, divider, 0);
    const auto out = render(*c, 2 * 44100);
    return frequency(out.l, 2.0);
}

void testPitch()
{
    for (int d : { 1023, 489, 100, 31 }) {
        const double ntsc = measuredTone(kNtsc, kNtsc, d);
        const double pal  = measuredTone(kPal, kPal, d);
        const double fast = measuredTone(kNtsc, 3.5 * kNtsc, d);
        const double wantN = 2.0 * kNtsc / (32.0 * d), wantP = 2.0 * kPal / (32.0 * d);
        std::printf("  D=%4d  NTSC %.2f Hz (want %.2f)  PAL %.2f (want %.2f)  TransWarp %.2f\n",
                    d, ntsc, wantN, pal, wantP, fast);
        expect(std::fabs(ntsc - wantN) < 1.0, "NTSC pitch = 2 x bus / (32 D)");
        expect(std::fabs(pal - wantP) < 1.0, "PAL pitch follows the PAL bus");
        expect(std::fabs(fast - wantN) < 1.0, "an accelerator does not raise the pitch (Q3 is the bus's)");
    }
    // ALF's own number: 63920/D Hz (manual § 7), within the long-cycle [E].
    expect(std::fabs(measuredTone(kNtsc, kNtsc, 100) - 639.20) < 1.0, "63920/D, ALF's formula");
    // C2, the MC1's lowest note (manual § 2), is in range: D = 977.
    expect(std::fabs(measuredTone(kNtsc, kNtsc, 977) - 65.41) < 1.0, "C2 at D = 977");
}

// ── 4. Attenuator ─────────────────────────────────────────────────────────
void testAttenuation()
{
    for (uint8_t a = 0; a < 15; ++a)
        expect(std::fabs(sn::attenuationLevel(a) - std::pow(10.0, -a / 10.0)) < 1e-5, "2 dB a step");
    expect(sn::attenuationLevel(15) == 0.0f, "15 = off");
    float full = 0.0f;
    for (int a : { 0, 1, 4, 7, 14, 15 }) {
        auto c = offlineCard(kNtsc, kNtsc);
        silenceAll(*c);
        tone(*c, AlfMusicCard::Left, 1, 1023, a);
        const float p = peak(render(*c, 44100 / 4).l);
        if (a == 0) full = p;
        const float want = full * sn::attenuationLevel(static_cast<uint8_t>(a));
        expect(std::fabs(p - want) < 1e-4f, "the rendered level follows the attenuator");
    }
    expect(std::fabs(full - 0.25f * 0.5f) < 1e-4f, "one channel at 0 dB = 1/4 x the 0.5 route");
}

// ── 5. Noise, bit for bit ─────────────────────────────────────────────────
// The register as the SMS Power notes describe the TI part, written apart
// from the model: 15 bits seeded 0x4000, out = bit 0 after each shift,
// feedback = bit 0 XOR bit 1 (white) or bit 0 (periodic) into bit 14.
std::vector<int> referenceNoise(bool white, int n)
{
    unsigned reg = 0x4000;
    std::vector<int> out;
    for (int i = 0; i < n; ++i) {
        const unsigned fb = white ? ((reg ^ (reg >> 1)) & 1u) : (reg & 1u);
        reg = (reg >> 1) | (fb << 14);
        out.push_back(int(reg & 1u));
    }
    return out;
}

void testNoise()
{
    for (bool white : { false, true }) {
        sn::ChipSynth chip;
        chip.powerOn(sn::kSN76489);
        chip.write(static_cast<uint8_t>(0xE0 | (white ? 4 : 0)));   // rate N/512
        const auto ref = referenceNoise(white, 40000);
        int mismatches = 0, highs = 0;
        for (int i = 0; i < 40000; ++i) {
            for (int t = 0; t < 32; ++t) chip.stepTick();             // 32 ticks = 512 clocks
            if (chip.output[3] != ref[size_t(i)]) ++mismatches;
            if (i < 32767) highs += chip.output[3];
        }
        expect(mismatches == 0, white ? "white noise = the 15-bit taps-0-1 register, bit for bit"
                                      : "periodic noise = the 15-bit loop, bit for bit");
        if (white) expect(highs == 16384, "white noise: maximal length 32767, 16384 ones");
    }
    // Periodic: one high in fifteen.
    {
        sn::ChipSynth chip;
        chip.powerOn(sn::kSN76489);
        chip.write(0xE0);
        int highs = 0;
        for (int i = 0; i < 15 * 100; ++i) {
            for (int t = 0; t < 32; ++t) chip.stepTick();
            highs += chip.output[3];
        }
        expect(highs == 100, "periodic noise: duty 1/15");
    }
    // Rates: N/512, N/1024, N/2048, then tone 3's output (2 x its divider).
    {
        sn::ChipSynth chip;
        chip.powerOn(sn::kSN76489);
        const int32_t want[3] = { 32, 64, 128 };
        for (uint8_t nf = 0; nf < 3; ++nf) {
            chip.write(static_cast<uint8_t>(0xE4 | nf));
            expect(chip.noisePeriod() == want[nf], "noise rates N/512, N/1024, N/2048");
        }
        chip.write(0xC5); chip.write(0x02);                         // tone 3 divider $25
        chip.write(0xE7);
        expect(chip.noisePeriod() == 2 * 0x25, "NF = 11: shifts with tone 3's output");
    }
    // A write to R6 restarts the sequence.
    {
        sn::ChipSynth a, b;
        a.powerOn(sn::kSN76489); b.powerOn(sn::kSN76489);
        a.write(0xE4); b.write(0xE4);
        for (int t = 0; t < 32 * 777; ++t) a.stepTick();
        a.write(0xE4);
        a.count[3] = b.count[3];
        bool same = true;
        for (int t = 0; t < 32 * 500 && same; ++t) { a.stepTick(); b.stepTick(); same = a.output[3] == b.output[3]; }
        expect(same && a.rng == b.rng, "a write to the noise control clears the shift register");
    }
    // ...and the output follows the cleared register AT ONCE: it is the
    // register's last stage. The block above only compared after a shift,
    // so it never saw the old level left standing until the next one.
    {
        sn::ChipSynth chip;
        chip.powerOn(sn::kSN76489);
        chip.write(0xE4);
        int guard = 0;
        while (chip.output[3] == 0 && guard++ < 32 * 40000) chip.stepTick();
        expect(chip.output[3] == 1, "the white noise reaches a high output");
        chip.write(0xE4);
        expect(chip.output[3] == (chip.rng & 1u) && chip.output[3] == 0,
               "the noise output drops with the cleared register, before any shift");
    }
    // The seeded 1 comes out fourteen shifts after the write (periodic, N/512).
    {
        sn::ChipSynth chip;
        chip.powerOn(sn::kSN76489);
        for (uint8_t b : { 0x9F, 0xBF, 0xDF, 0xF0, 0xE0 }) chip.write(static_cast<uint8_t>(b));
        int t = 0;
        while (chip.output[3] == 0 && t < 32 * 16) { chip.stepTick(); ++t; }
        expect(chip.output[3] == 1 && chip.mix() != 0.0f, "periodic noise reaches its high shift");
        chip.write(0xE0);                                    // same value: still a restart
        expect(chip.output[3] == 0 && chip.mix() == 0.0f,
               "an R6 write drops the noise output at once (the last stage is the output)");
    }
}

// ── 6. Stereo routing ─────────────────────────────────────────────────────
void testStereo()
{
    struct Case { int chip; bool left, right; const char* what; };
    for (const Case& k : { Case{ AlfMusicCard::Left,   true,  false, "port 0 sounds left only" },
                           Case{ AlfMusicCard::Right,  false, true,  "port 1 sounds right only" },
                           Case{ AlfMusicCard::Middle, true,  true,  "port 2 sounds on both sides" } }) {
        auto c = offlineCard(kNtsc, kNtsc);
        silenceAll(*c);
        tone(*c, k.chip, 0, 200, 0);
        const auto out = render(*c, 4410);
        const float pl = peak(out.l), pr = peak(out.r);
        expect((pl > 0.1f) == k.left && (pr > 0.1f) == k.right, k.what);
        if (k.left && k.right) expect(std::fabs(pl - pr) < 1e-6f, "the middle chip at equal gain each side");
    }
    // A side chip and the middle one at the same gain on that side (schematic).
    auto side = offlineCard(kNtsc, kNtsc), middle = offlineCard(kNtsc, kNtsc);
    silenceAll(*side); silenceAll(*middle);
    tone(*side, AlfMusicCard::Left, 0, 200, 0);
    tone(*middle, AlfMusicCard::Middle, 0, 200, 0);
    expect(std::fabs(peak(render(*side, 4410).l) - peak(render(*middle, 4410).l)) < 1e-6f,
           "side and middle chips are equally loud on a side");
}

// ── 7. Power-on, RESET, init ──────────────────────────────────────────────
void testPowerOn()
{
    auto c = offlineCard(kNtsc, kNtsc);
    auto out = render(*c, 4410);
    expect(peak(out.l) > 0.1f && peak(out.r) > 0.1f,
           "power-on: the chips drone at full volume (\"random tones at high volumes\")");
    silenceAll(*c);
    render(*c, 100);
    out = render(*c, 4410);
    expect(peak(out.l) == 0.0f && peak(out.r) == 0.0f, "ALF's init loop silences every voice");
    tone(*c, AlfMusicCard::Middle, 2, 300, 3);
    const Blob playing = blob(*c);
    c->onReset();
    expect(blob(*c) == playing, "Apple RESET does not reach the chips (no reset pin)");
    c->onPowerCycle();
    for (int i = 0; i < 3; ++i)
        for (int r = 0; r < 8; ++r) expect(c->registers(i).reg[r] == 0, "a power cycle: registers 0");
}

// ── 8. READY ──────────────────────────────────────────────────────────────
void testReady()
{
    // [B] TI Applications Report p. 7: 32 input clocks. The shared
    // latch changes even on a write to an unpopulated socket.
    for (uint64_t gap : {15, 16, 17}) {
        uint64_t now = 100;
        SlotBus bus;
        bus.setCycleCounterRef(&now);
        auto slot = std::make_unique<AlfMusicCard>(4);
        auto* p = slot.get();
        bus.plug(4, std::move(slot));
        bus.deviceSelectWrite(0xC0C0, 0x9F);
        now += gap;
        bus.deviceSelectWrite(0xC0C3, 0xBF);
        expect(p->latchCollisions() == (gap < 16), "shared latch load boundary");
    }
    // Writes stamped on the bus: a STA abs takes its 4 cycles, nothing more.
    Memory mem;
    M6502 cpu(&mem);
    cpu.hardReset();
    auto card = std::make_unique<AlfMusicCard>(4);
    card->setCpu(&cpu);
    AlfMusicCard* alf = card.get();
    mem.slotBus().plug(4, std::move(card));
    alf->setStandardClock(kNtsc);
    alf->setCpuClock(kNtsc);
    // $0300: LDA #$9F STA $C0C0 LDA #$BF STA $C0C0 (6 cycles apart) JMP *
    const uint8_t fast[] = { 0xA9, 0x9F, 0x8D, 0xC0, 0xC0, 0xA9, 0xBF, 0x8D, 0xC0, 0xC0, 0x4C, 0x0A, 0x03 };
    for (uint16_t i = 0; i < sizeof fast; ++i) mem.memWrite(0x0300 + i, fast[i]);
    cpu.setProgramCounter(0x0300);
    const uint64_t t0 = mem.getCycleCounter();
    cpu.run(12);
    expect(mem.getCycleCounter() - t0 <= 15, "the 6502 is never stalled (READY is not on RDY)");
    expect(alf->registers(0).reg[3] == 0x0F && alf->registers(0).reg[1] == 0x0F, "both bytes landed");
    expect(alf->latchCollisions() == 1, "a write 6 cycles after another lands inside the 16-cycle load");

    // ALF's spacing, 18 cycles ([C] its driver: STA / 4 x NOP ... / STA).
    auto spaced = [&](double cpuHz) {
        auto c = std::make_unique<AlfMusicCard>(4);
        AlfMusicCard* p = c.get();
        Memory m;
        M6502 k(&m);
        k.hardReset();
        p->setCpu(&k);
        m.slotBus().plug(4, std::move(c));
        p->setStandardClock(kNtsc);
        p->setCpuClock(cpuHz);
        // STA $C0C0 ; 7 x NOP (14) ; STA $C0C0 — 18 cycles store to store.
        const uint8_t prog[] = { 0xA9, 0x9F, 0x8D, 0xC0, 0xC0, 0xEA, 0xEA, 0xEA, 0xEA, 0xEA, 0xEA, 0xEA,
                                 0x8D, 0xC0, 0xC0, 0x4C, 0x0F, 0x03 };
        for (uint16_t i = 0; i < sizeof prog; ++i) m.memWrite(0x0300 + i, prog[i]);
        k.setProgramCounter(0x0300);
        k.run(30);
        return p->latchCollisions();
    };
    expect(spaced(kNtsc) == 0, "ALF's 18-cycle spacing clears the load at 1 MHz");
    expect(spaced(3.5 * kNtsc) == 1, "... and does not at 3.5 MHz: 18 CPU cycles are 5 bus cycles");
}

// ── 9. Snapshot ───────────────────────────────────────────────────────────
void testSnapshot()
{
    AlfMusicCard a(4);
    tone(a, 0, 0, 0x123, 4); tone(a, 1, 2, 0x3FF, 9); tone(a, 2, 1, 7, 15);
    a.deviceSelectWrite(1, 0xE6);
    a.deviceSelectWrite(2, 0xC9);                     // chip 2 left latched on R4
    const Blob ba = blob(a);
    expect(ba.size() == 56 && ba[0] == 'A' && ba[3] == '1' && ba[4] == 1, "ALF1 v1, 3 x 17 bytes");
    AlfMusicCard b(4);
    b.loadSnapshotState(ba.data(), ba.size());
    expect(blob(b) == ba, "byte-identical recapture");
    expect(b.registers(2).latched == 4, "the latched register travels (a data byte may follow)");
    b.deviceSelectWrite(2, 0x11); a.deviceSelectWrite(2, 0x11);
    expect(blob(b) == blob(a), "the restored card takes the next data byte as the original does");

    AlfMusicCard c(4);
    tone(c, 1, 1, 50, 2);
    const Blob before = blob(c);
    for (size_t n = 0; n < ba.size(); ++n) {
        c.loadSnapshotState(ba.data(), n);
        expect(blob(c) == before, "a truncated blob changes nothing");
    }
    Blob bad = ba; bad[5] = 0xFF; bad[6] = 0x07;      // chip 0 R0 = $7FF
    c.loadSnapshotState(bad.data(), bad.size());
    expect(blob(c) == before, "a divider past 10 bits is refused whole");
    bad = ba; bad[5 + 16] = 8;                         // chip 0 latch = 8
    c.loadSnapshotState(bad.data(), bad.size());
    expect(blob(c) == before, "a latch past R7 is refused whole");
    bad = ba; bad[5 + 2] = 0x10;                       // chip 0 R1 = 16
    c.loadSnapshotState(bad.data(), bad.size());
    expect(blob(c) == before, "an attenuator past 4 bits is refused whole");
    bad = ba; bad[0] = 'X';
    c.loadSnapshotState(bad.data(), bad.size());
    expect(blob(c) == before, "a foreign blob changes nothing");
    // A restore re-primes the audio side and drops the abandoned queue.
    expect(a.queuedWrites() > 0, "the original has bytes queued");
    a.loadSnapshotState(ba.data(), ba.size());
    expect(a.queuedWrites() == 0, "a restore drops them: they belong to the timeline left");
}

// ── 10. Session ───────────────────────────────────────────────────────────
using pom2::SessionArchive;
using Card = SessionArchive::Card;

std::unique_ptr<EmulationController> machine(pom2::SystemProfile profile)
{
    auto c = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    const auto& cfg = pom2::profileConfig(profile);
    c->setMachineId(pom2::snapshotMachineId(profile));
    c->setVideoStandard(cfg.videoStandard);
    c->cpu().setCpuMode(cfg.defaultCpu);
    c->memory().setIIEMode(cfg.iieMode);
    return c;
}

SessionArchive capture(EmulationController& c)
{
    SessionArchive s; std::string e; auto state = c.lockState();
    if (!pom2::captureSession(s, state.cpu(), state.memory(), c.machineId(), e)) {
        std::printf("capture: %s\n", e.c_str()); ++failures;
    }
    return s;
}

Blob encode(const SessionArchive& s)
{
    Blob bytes; std::string e;
    if (!pom2::encodeSessionArchive(s, bytes, e)) { std::printf("encode: %s\n", e.c_str()); ++failures; }
    SessionArchive decoded;
    if (!pom2::decodeSessionArchive(bytes, decoded, e)) { std::printf("decode: %s\n", e.c_str()); ++failures; }
    return bytes;
}

void testSession(bool panel)
{
    expect(uint8_t(Card::Alf) == 45, "the A.L.F. is session kind 45");
    expect(SessionArchive::knownKind(45), "kind 45 is one this build decodes");
    constexpr auto profile = pom2::SystemProfile::AppleIIePAL;
    auto source = machine(profile);
    Memory& m = source->memory();
    auto card = std::make_unique<AlfMusicCard>(2);
    if (panel) expect(card->installPanelRom(Blob(2048, 0x60)), "install panel");
    card->setCpu(&source->cpu());
    m.slotBus().plug(2, std::move(card));
    source->setVideoStandard(pom2::profileConfig(profile).videoStandard);
    // A chord on the three chips, then a latch left waiting for its data byte.
    const uint8_t init[] = { 0x8D, 0x1E, 0x90, 0xA2, 0x0F, 0xB4 };
    for (uint16_t port = 0; port < 3; ++port)
        for (uint8_t b : init) { m.memWrite(uint16_t(0xC0A0 + port), uint8_t(b + port)); m.advanceCycles(20); }
    m.memWrite(0xC0A1, 0xC3);
    m.advanceCycles(20000);
    if (panel) m.slotBus().slotRomRead(0xC200);
    const SessionArchive saved = capture(*source);
    expect(saved.slots[2].kind == Card::Alf && saved.slots[2].identity.size() == (panel ? 2048u : 0u), "kind 45, no identity");
    expect(saved.slots[2].state.size() == 56, "its state is the three register files");

    auto target = machine(pom2::SystemProfile::AppleIIPlus);
    std::string e;
    expect(pom2::reconstructSession(*target, saved, e), "the session loads");
    if (panel) expect(target->memory().slotBus().expansionRomRead(0xC800) == 0x60,
                      "selected panel restored");
    expect(encode(capture(*target)) == encode(saved), "byte-identical recapture");
    auto* restored = dynamic_cast<AlfMusicCard*>(target->memory().slotBus().peripheral(2));
    expect(restored != nullptr, "rebuilt as an A.L.F.");
    if (restored) expect(restored->registers(1).latched == 4, "the waiting latch came back");
    // Side by side: the data byte the latch waited for, then more.
    for (Memory* side : { &m, &target->memory() }) {
        side->memWrite(0xC0A1, 0x21);
        side->advanceCycles(30);
        side->memWrite(0xC0AA, 0x9A);                 // port 2 through the A3 mirror
        side->advanceCycles(5000);
    }
    expect(encode(capture(*target)) == encode(capture(*source)), "the two continue identically");

    const Blob before = encode(capture(*target));
    auto refuse = [&](const SessionArchive& bad, const char* what) {
        std::string err;
        if (pom2::reconstructSession(*target, bad, err)) { std::printf("accepted: %s\n", what); ++failures; }
        expect(!err.empty(), what);
        expect(encode(capture(*target)) == before, what);
    };
    auto bad = saved; bad.slots[2].identity = {1};
    refuse(bad, "an A.L.F. with an identity");
    bad = saved; bad.slots[2].state.pop_back();
    refuse(bad, "a truncated A.L.F. state");
    bad = saved; bad.slots[2].state.push_back(0);
    refuse(bad, "an A.L.F. state with a byte appended");
    bad = saved; bad.slots[2].state[6] = 0x04;        // chip 0 R0 high byte: past 10 bits
    refuse(bad, "a divider past 10 bits");
}
} // namespace

int main()
{
    testDecode();
    testProtocol();
    testTiExamples();
    testPitch();
    testAttenuation();
    testNoise();
    testStereo();
    testPowerOn();
    testReady();
    testSnapshot();
    testSession(false);
    testSession(true);
    std::printf("alf_music_card: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
