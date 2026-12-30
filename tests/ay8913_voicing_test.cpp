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

// The AY-3-8913 voicing (AUDIO-014, AyPsgSynth.h `Voicing`).
//
// 1. The 8910 path is the code that was there before, tick for tick: a
//    generator-state hash over a long register stream, recorded from the
//    tree at d5875c51 (before the voicing existed), must not move.
// 2. The 8913's counters fire on EQUALITY: a period lowered below the
//    running count holds the output for exactly the wrap, for a tone
//    (12 bits) and for the envelope (16 bits + the /2 prescaler).
// 3. After a /RESET the 8913's tone counters run in lock-step, so two notes
//    written at different moments line up ([A] tomcw, AppleWin #1330).
// 4. What it does NOT change: a period RAISED (same as the 8910), the
//    socket type and the amplitude of a held channel.
// 5. The volume table against the measured voltages.

#include "Ay3_8910.h"
#include "AyPsgSynth.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

int g_fail = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,     \
                         #cond);                                             \
            ++g_fail;                                                        \
        }                                                                    \
    } while (0)

using pom2::ay::ChipSynthState;
using pom2::ay::Voicing;

void step(ChipSynthState& cs, const uint8_t* r, Voicing v)
{
    if (v == Voicing::Ay8913) pom2::ay::stepTickImpl<true>(cs, r);
    else                      pom2::ay::stepTick(cs, r);
}

// The 8910 identity script: a deterministic register stream over ~3 M base
// ticks that crosses every path of the tick model — tone periods raised and
// lowered under the running count (incl. 0 and 1), noise periods, every
// envelope shape and period (incl. EP 0 and 1), same-value R13 retriggers,
// mixer and amplitude changes, /RESET. The hash covers the generator state
// after every tick, so it pins the model exactly, not a float render.
uint64_t identityScript(Voicing v)
{
    ChipSynthState cs;
    uint8_t r[16] = {};
    uint32_t seed = 0x8913u;
    auto rnd = [&seed]() { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](uint64_t x) { h ^= x; h *= 1099511628211ull; };
    for (int burst = 0; burst < 3000; ++burst) {
        const int writes = 1 + static_cast<int>(rnd() % 4);
        for (int w = 0; w < writes; ++w) {
            const uint32_t k = rnd() % 100;
            if (k < 2) {                                   // /RESET
                std::memset(r, 0, 14);
                cs.resetGenerators();
            } else {
                const int reg = static_cast<int>(rnd() % 14);
                uint8_t val = static_cast<uint8_t>(rnd());
                if (reg == 1 || reg == 3 || reg == 5) val &= (k & 1) ? 0x0F : 0x01;
                if (reg == 12) val &= (k & 1) ? 0x00 : 0x03;
                if (reg == 11 && (k % 7) == 0) val = 0;    // EP 0 and 1
                if (reg == 11 && (k % 7) == 1) val = 1;
                r[reg] = val;
                if (reg == 13) cs.envRetrigger = true;
            }
        }
        pom2::ay::applyEnvShape(cs, r, v);
        const int ticks = 1 + static_cast<int>(rnd() % 2000);
        for (int t = 0; t < ticks; ++t) {
            step(cs, r, v);
            mix(cs.toneOut[0] | cs.toneOut[1] << 1 | cs.toneOut[2] << 2 | cs.noiseOut << 3 |
                static_cast<uint64_t>(cs.envStep & 0x1F) << 8 |
                static_cast<uint64_t>(cs.envAttack) << 16 |
                static_cast<uint64_t>(cs.envHolding) << 24);
            mix(cs.toneCounter[0] | static_cast<uint64_t>(cs.toneCounter[1]) << 16 |
                static_cast<uint64_t>(cs.toneCounter[2]) << 32);
            mix(cs.envCounter ^ static_cast<uint64_t>(cs.noiseLfsr) << 32);
        }
    }
    return h;
}

void testIdentity()
{
    // The default sound of every Mockingboard, Phasor and Echo+: moving it is
    // a decision. It was 0xed27c532ae982dfc, the generators of d5875c51 from
    // before the voicing, until 2026-12-14: the owner chose the dies over MAME
    // for the envelope (any R13 write restarts its period, EP 0 = EP 1).
    // 0xebd7754186c60139 until 2026-12-25: a tone match clears the count and
    // toggles once, as on the die, not by MAME's remainder and parity.
    // 0x7f19a5a32aeab9b9 until 2026-12-30: the tone outputs start high, as on the die.
    constexpr uint64_t k8910 = 0x9a5cae1d84e357d7ull;
    const uint64_t h8910 = identityScript(Voicing::Ay8910);
    if (h8910 != k8910)
        std::fprintf(stderr, "8910 hash 0x%016llx\n", static_cast<unsigned long long>(h8910));
    CHECK(h8910 == k8910);
    // The 8913 model itself, pinned so a change to it is a decision.
    constexpr uint64_t k8913 = 0x79f532d2a1311b9aull;
    const uint64_t h8913 = identityScript(Voicing::Ay8913);
    if (h8913 != k8913)
        std::fprintf(stderr, "8913 hash 0x%016llx\n", static_cast<unsigned long long>(h8913));
    CHECK(h8913 == k8913);
    CHECK(h8913 != h8910);
    std::printf("  ok: both tick models are the pinned ones\n");
}

/// Ticks until channel A's output next changes (cap: `limit`).
int ticksToToggle(ChipSynthState& cs, const uint8_t* r, Voicing v, int limit)
{
    pom2::ay::applyEnvShape(cs, r, v);
    const uint8_t was = cs.toneOut[0];
    for (int t = 1; t <= limit; ++t) {
        step(cs, r, v);
        if (cs.toneOut[0] != was) return t;
    }
    return -1;
}

void testToneLoweredBelowCount()
{
    for (Voicing v : { Voicing::Ay8910, Voicing::Ay8913 }) {
        ChipSynthState cs;
        uint8_t r[16] = {};
        r[0] = 0xE9; r[1] = 0x01;                       // 489, Cybernoid's first note
        // Free-running from the reset, the 8913's counter meets 489 at once;
        // settle both on the note.
        while (ticksToToggle(cs, r, v, 5000) != 489) {}
        for (int t = 0; t < 300; ++t) step(cs, r, v);   // count is now 300
        CHECK(cs.toneCounter[0] == 300);
        r[0] = 0xCD; r[1] = 0x00;                       // 205 < 300
        const int gap = ticksToToggle(cs, r, v, 10000);
        if (v == Voicing::Ay8910) {
            CHECK(gap == 1);                            // >= fires at once
        } else {
            CHECK(gap == 4096 - 300 + 205);             // the long way round
            CHECK(ticksToToggle(cs, r, v, 10000) == 205);   // then the new note
        }
    }
    std::printf("  ok: a tone period lowered below the count — 8910 at once, 8913 after the wrap\n");
}

void testToneRaisedIsTheSame()
{
    for (Voicing v : { Voicing::Ay8910, Voicing::Ay8913 }) {
        ChipSynthState cs;
        uint8_t r[16] = {};
        r[0] = 0xCD;
        while (ticksToToggle(cs, r, v, 5000) != 205) {}
        for (int t = 0; t < 100; ++t) step(cs, r, v);
        r[0] = 0xE9; r[1] = 0x01;                       // 489 > 100
        CHECK(ticksToToggle(cs, r, v, 10000) == 489 - 100);
    }
    std::printf("  ok: a period raised above the count behaves the same on both parts\n");
}

void testPeriodZero()
{
    ChipSynthState a, b;
    uint8_t r[16] = {};
    CHECK(ticksToToggle(a, r, Voicing::Ay8910, 10) == 1);       // 0 behaves as 1
    CHECK(ticksToToggle(b, r, Voicing::Ay8913, 10000) == 4096); // met at the wrap
    std::printf("  ok: period 0 — 8910 every tick, 8913 at each 4096-tick wrap\n");
}

void testAlignmentAfterReset()
{
    // mb-audit's tone test, as tomcw describes it (#1330): every channel at
    // $400, written one after the other ~262 cycles (~33 ticks) apart.
    for (Voicing v : { Voicing::Ay8910, Voicing::Ay8913 }) {
        ChipSynthState cs;
        uint8_t r[16] = {};
        for (int t = 0; t < 900; ++t) step(cs, r, v);
        r[1] = 0x04;                                    // A
        for (int t = 0; t < 33; ++t) step(cs, r, v);
        r[3] = 0x04;                                    // B, 33 ticks later
        for (int t = 0; t < 33; ++t) step(cs, r, v);
        r[5] = 0x04;                                    // C
        int edgesA = 0, together = 0;
        for (int t = 0; t < 40000; ++t) {
            const uint8_t a0 = cs.toneOut[0], b0 = cs.toneOut[1], c0 = cs.toneOut[2];
            step(cs, r, v);
            const bool ea = cs.toneOut[0] != a0, eb = cs.toneOut[1] != b0,
                       ec = cs.toneOut[2] != c0;
            if (ea && t >= 8192) { ++edgesA; if (eb && ec) ++together; }
        }
        CHECK(edgesA > 10);
        if (v == Voicing::Ay8913) CHECK(together == edgesA);   // phase-aligned
        else                      CHECK(together == 0);        // offset by the writes
    }
    std::printf("  ok: after /RESET the 8913's notes line up whatever the write times\n");
}

void testEnvelopeLoweredBelowCount()
{
    for (Voicing v : { Voicing::Ay8910, Voicing::Ay8913 }) {
        ChipSynthState cs;
        uint8_t r[16] = {};
        r[11] = 0x40;                                   // EP 64 = 128 ticks a step
        r[13] = 0x08;                                   // sawtooth down, repeating
        cs.envRetrigger = true;
        pom2::ay::applyEnvShape(cs, r, v);
        // Settle on a step edge, then run 100 ticks into the next step.
        int guard = 0;
        while (cs.envCounter != 0 && ++guard < 200000) step(cs, r, v);
        int s = cs.envStep;
        while (cs.envStep == s) step(cs, r, v);
        for (int t = 0; t < 100; ++t) step(cs, r, v);
        CHECK(cs.envCounter == (v == Voicing::Ay8913 ? 0x10000u + 37 : 100u));
        r[11] = 0x10;                                   // EP 16: below both running counts
        s = cs.envStep;
        int held = 0;
        while (cs.envStep == s && held < 200000) { step(cs, r, v); ++held; }
        if (v == Voicing::Ay8910) CHECK(held == 1);
        else                      CHECK(held == 65536 - 37 + 16 + 1);
    }
    std::printf("  ok: an envelope period lowered below the count — 8913 frozen for the wrap\n");
}

// frozen-signal, die 90-32120 001, functional reference.
// Test time in clock/8 units, independent of host audio sample rate.
void testMeasured8913()
{
    using namespace pom2::ay;
    constexpr auto v = Voicing::Ay8913;
    uint8_t r[16] = {};
    ChipSynthState cs;
    auto ticks = [&](int n) {
        while (n-- > 0) step(cs, r, v);
    };
    for (int period : {0, 1, 31}) {
        cs.resetGenerators();
        r[6] = static_cast<uint8_t>(period);
        applyEnvShape(cs, r, v);
        CHECK(cs.toneOut[0] && cs.toneOut[1] && cs.toneOut[2]);
        CHECK(cs.noiseOut == 0 && cs.noiseLfsr == 0);
        const int interval = period ? 2 * period : 64;
        for (auto expected : {0x10000u, 0x18000u, 0x1c000u}) {
            const auto prior = cs.noiseLfsr;
            ticks(interval-1);
            CHECK(cs.noiseLfsr == prior);
            ticks(1);
            CHECK(cs.noiseLfsr == expected);
        }
        ticks(14 * interval - 1);
        CHECK(cs.noiseOut == 0);
        ticks(1);
        CHECK(cs.noiseOut == 1);
        if (period == 31) {
            // FNV-1a of the 131566 numeric bits, starting with the
            // first high, in frozen-signal VHDL/tests/vectors/
            // channel-a-noise-bits-through-first-repeat.txt.
            uint64_t hash = 14695981039346656037ull;
            for (int n = 17; n < 17 + 131566; ++n) {
                if (n == 131071) CHECK(cs.noiseLfsr == 0);
                hash = (hash ^ cs.noiseOut) * 1099511628211ull;
                ticks(interval);
            }
            CHECK(hash == 0xcc52beefebd774b3ull);
        }
    }
    for (int period : {0, 1, 16}) {
        r[11] = static_cast<uint8_t>(period);
        r[13] = 0x0c;
        // Two period matches followed by the DAC sampling window.
        const int delay = (period ? 2 * period : 131072) + 1;
        cs.resetGenerators();
        integrateChipTicks(cs, r, float(delay - 1), v);
        CHECK(cs.envStep == 15 && cs.envPending);
        cs.envRetrigger = true;
        integrateChipTicks(cs, r, float(delay - 1), v);
        CHECK(cs.envStep == 15 && cs.envPending);
        ticks(1);
        CHECK(cs.envStep == 14);
    }
    // A live period change after the first match preserves the divider.
    r[11] = 16;
    ticks(19);
    r[11] = 6;
    ticks(2);
    CHECK(cs.envStep == 14);
    ticks(1);
    CHECK(cs.envStep == 13);

    for (int reg : {14, 15}) {
        pom2::Ay3_8910 ay;
        ay.applyControl(uint8_t(reg), 7);
        ay.applyControl(0x55, 6);
        ay.applyControl(0xaa, 4);
        ay.applyControl(0, 5);
        CHECK(ay.busOut == 0x55);
        ay.applyControl(uint8_t(reg), 7);
        ay.applyControl(0, 5);
        CHECK(ay.busOut == reg);
    }
}

void testSwitchAndEnvelopeLatch()
{
    using namespace pom2::ay;
    ChipSynthState cs;
    uint8_t r[16] = {};
    r[0] = 3;
    r[6] = 1;
    r[11] = 1;
    r[13] = 0x0c;
    // At every live switch, the sound must match a fresh generator
    // programmed with the same registers at the same clock phase.
    for (auto v : {Voicing::Ay8910, Voicing::Ay8913, Voicing::Ay8910, Voicing::Ay8913}) {
        ChipSynthState fresh;
        fresh.tickPhase = cs.tickPhase;
        r[7] = 0x3f;
        r[8] = 0x10;
        const float got = integrateChipTicks(cs, r, 37.25f, v);
        CHECK(got == integrateChipTicks(fresh, r, 37.25f, v));
        CHECK(cs.toneOut[0] == fresh.toneOut[0] && cs.toneCounter[0] == fresh.toneCounter[0]);
        CHECK(cs.noiseLfsr == fresh.noiseLfsr && cs.noisePrescale == fresh.noisePrescale);
        CHECK(cs.envCounter == fresh.envCounter && cs.envPending == fresh.envPending);
    }
    for (int shape : {0x0a, 0x0e}) {
        r[13] = uint8_t(shape);
        cs.resetGenerators();
        const auto level = [&] { return cs.envStep ^ cs.envAttack; };
        const int end = shape == 0x0a ? 0 : 15;
        integrateChipTicks(cs, r, 31, Voicing::Ay8913);
        CHECK(level() == end);
        integrateChipTicks(cs, r, 3, Voicing::Ay8913);
        CHECK(level() == end && cs.envPending);
        uint32_t packed = 0;
        auto save = [&](uint32_t& word) { packed = word; };
        auto load = [&](uint32_t& word) { word = packed; };
        cs.visitEnvelopeTiming(save);
        auto restored = cs;
        restored.envCounter = 0;
        restored.envPending = false;
        restored.activeVoicing = Voicing::Ay8910;
        restored.visitEnvelopeTiming(load);
        integrateChipTicks(restored, r, 1, Voicing::Ay8913);
        CHECK((restored.envStep ^ restored.envAttack) == (end ? 14 : 1));
        // Rewriting the same shape cancels the unsampled output.
        cs.envRetrigger = true;
        integrateChipTicks(cs, r, 1, Voicing::Ay8913);
        CHECK(level() == 15 - end && !cs.envPending);
    }
}

void testHeldNotMuted()
{
    // A channel the 8913 holds HIGH keeps sounding at its amplitude — the
    // spike on each volume change in tomcw's real-hardware Cybernoid trace.
    ChipSynthState cs;
    uint8_t r[16] = {};
    r[7] = 0x3E;                                        // tone A on, noise off
    r[8] = 0x0D;
    r[0] = 0xE9; r[1] = 0x01;
    pom2::ay::applyEnvShape(cs, r, Voicing::Ay8913);
    while (ticksToToggle(cs, r, Voicing::Ay8913, 5000) != 489 || cs.toneOut[0] != 1) {}
    for (int t = 0; t < 300; ++t) step(cs, r, Voicing::Ay8913);
    r[0] = 0xCD; r[1] = 0x00;                           // held for 4001 ticks
    const float acc = pom2::ay::integrateChipTicks(cs, r, 3000.0f, Voicing::Ay8913);
    CHECK(cs.toneOut[0] == 1);
    const float expect = 3000.0f * pom2::ay::kVolumeTable[13];
    CHECK(acc > expect * 0.9999f && acc < expect * 1.0001f);
    std::printf("  ok: a held channel holds its level (not tomcw's mute)\n");
}

void testReadBackIsTheSocketsNotTheVoicing()
{
    // R7 = $FF, R14 = $55, R15 = $69, then read back — mb-audit #22.
    auto readBack = [](pom2::Ay3_8910::Chip chip, int reg) {
        pom2::Ay3_8910 ay;
        ay.chip = chip;
        auto put = [&](uint8_t rg, uint8_t val) {
            ay.applyControl(rg, 0x07);  ay.applyControl(rg, 0x04);
            ay.applyControl(val, 0x06); ay.applyControl(val, 0x04);
        };
        put(7, 0xFF); put(14, 0x55); put(15, 0x69);
        ay.applyControl(static_cast<uint8_t>(reg), 0x07);
        ay.applyControl(static_cast<uint8_t>(reg), 0x04);
        ay.applyControl(0, 0x05);
        return ay.busOut;
    };
    for (Voicing v : { Voicing::Ay8910, Voicing::Ay8913 }) {
        pom2::ay::setVoicing(v);
        CHECK(pom2::ay::voicing() == v);
        CHECK(readBack(pom2::Ay3_8910::Chip::Ay8913, 7) == 0x3F);
        CHECK(readBack(pom2::Ay3_8910::Chip::Ay8913, 14) == 0x0E);
        CHECK(readBack(pom2::Ay3_8910::Chip::Ay8910, 15) == 0x69);
    }
    pom2::ay::setVoicing(Voicing::Ay8910);
    std::printf("  ok: the read-back follows the socket's part, never the voicing\n");
}

} // namespace

/// Both dies: the first envelope step comes the same delay after an R13 write
/// whatever the period counter had reached, and on the 8910 EP 0 is EP 1.
void testShapeWriteRestartsThePeriod()
{
    const auto firstStep = [](Voicing v, int ep, int before) {
        ChipSynthState cs;
        uint8_t r[16] = {};
        r[11] = static_cast<uint8_t>(ep & 255); r[12] = static_cast<uint8_t>(ep >> 8); r[13] = 0x08;
        pom2::ay::applyEnvShape(cs, r, v);
        for (int t = 0; t < before; ++t) step(cs, r, v);
        cs.envRetrigger = true;                  // the same shape, written again
        pom2::ay::applyEnvShape(cs, r, v);
        for (int t = 1; t < 100000; ++t) { step(cs, r, v); if (cs.envStep != 15) return t; }
        return -1;
    };
    for (Voicing v : { Voicing::Ay8910, Voicing::Ay8913 })
        for (int ep : {2, 16, 400})
            for (int before = 0; before < 64; ++before)
                CHECK(firstStep(v, ep, before) == firstStep(v, ep, 0));
    CHECK(firstStep(Voicing::Ay8910, 16, 7) == 32);          // 256 clocks; the die 252-261
    CHECK(firstStep(Voicing::Ay8910, 0, 5) == firstStep(Voicing::Ay8910, 1, 5));
    CHECK(firstStep(Voicing::Ay8910, 1, 5) == 2);            // 16 clocks
    std::printf("  ok: an R13 write restarts the envelope's period on both chips\n");
}

/// The volume table is Westcott's measurement. [A] M. Westcott, "AY output
/// measurements", comp.sys.sinclair, 2001-12-22 (thread -zCR2kxMryY, text):
/// volts at levels 0-15, on an 8912 (AyPsgSynth.h). Not taken from the header.
/// The table keeps four decimals; one millivolt is 0.0007 of the range.
void testVolumeTableIsTheMeasurement()
{
    static constexpr double kVolts[16] = {
        1.147, 1.162, 1.169, 1.178, 1.192, 1.213, 1.238, 1.299,
        1.336, 1.457, 1.573, 1.707, 1.882, 2.06,  2.32,  2.58 };
    for (int i = 0; i < 16; ++i) {
        const double want = (kVolts[i] - kVolts[0]) / (kVolts[15] - kVolts[0]);
        const double got  = pom2::ay::kVolumeTable[i];
        if (got - want > 0.0002 || want - got > 0.0002)
            std::fprintf(stderr, "level %d: table %.4f, measured %.4f\n", i, got, want);
        CHECK(got - want <= 0.0002 && want - got <= 0.0002);
    }
    std::printf("  ok: the volume table is the measured voltages\n");
}

int main()
{
    std::printf("ay8913_voicing:\n");
    CHECK(pom2::ay::voicing() == Voicing::Ay8910);      // the default
    testVolumeTableIsTheMeasurement();
    testIdentity();
    testShapeWriteRestartsThePeriod();
    testToneLoweredBelowCount();
    testToneRaisedIsTheSame();
    testPeriodZero();
    testAlignmentAfterReset();
    testEnvelopeLoweredBelowCount();
    testMeasured8913();
    testSwitchAndEnvelopeLatch();
    testHeldNotMuted();
    testReadBackIsTheSocketsNotTheVoicing();
    if (g_fail) { std::fprintf(stderr, "%d check(s) failed\n", g_fail); return 1; }
    std::printf("ay8913_voicing: all passed\n");
    return 0;
}
