// Differential checks against MAME a2b6ba2d4be70dabf7ff7a642749dda0c6e70498.
// sound/ay8910.cpp:1113-1147 (envelope; the tone follows the die, toneMatch),
// :1305-1325 (reset), :1356-1393 (selection).
#include "AyPsgSynth.h"
#include "Via6522.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
// [B] 8910 die netlist (lvd2 @ cf8d14db, rtl/ay_model.v:975-1010): count >=
// period clears the count and toggles once, however far past it was. MAME
// (:1073-1084) keeps the remainder and toggles by parity instead.
void toneMatch()
{
    // Every 12-bit old period, dropping to periods with odd/even quotients,
    // period 0, and all three channels at different phases.
    for (int old = 2; old <= 4095; ++old) {
        for (int next : {0, 1, 2, 3, 7, 31, 255, 4095}) {
            pom2::ay::ChipSynthState cs;
            uint8_t r[16] = {};
            int count[3], out[3];
            for (int ch = 0; ch < 3; ++ch) {
                cs.toneCounter[ch] = count[ch] = old - 1 - std::min(ch, old - 1);
                out[ch] = cs.toneOut[ch];
                r[ch*2] = next & 255;
                r[ch*2+1] = (next >> 8) | 0xf0; // inaccessible bits ignored
            }
            for (int tick = 0; tick < 8; ++tick) {
                pom2::ay::stepTick(cs, r);
                for (int ch = 0; ch < 3; ++ch) {
                    if (++count[ch] >= std::max(1, next)) { count[ch] = 0; out[ch] ^= 1; }
                    if (cs.toneCounter[ch] != count[ch] || cs.toneOut[ch] != out[ch]) {
                        std::fprintf(stderr, "tone mismatch old=%d new=%d tick=%d ch=%d\n", old, next, tick, ch);
                        std::abort();
                    }
                }
            }
        }
    }
    // The netlist simulated: 1000 -> 470 at count 950 toggles on the next
    // tick, then every 470. By parity it would wait 460 ticks.
    pom2::ay::ChipSynthState cs;
    uint8_t r[16] = {};
    r[0] = 470 & 255; r[1] = 470 >> 8;
    cs.toneCounter[0] = 950;
    uint8_t last = cs.toneOut[0];
    int edge[3] = {}, n = 0;
    for (int t = 1; n < 3 && t < 2000; ++t) {
        pom2::ay::stepTick(cs, r);
        if (cs.toneOut[0] != last) { last = cs.toneOut[0]; edge[n++] = t; }
    }
    if (edge[0] != 1 || edge[1] != 471 || edge[2] != 941) {
        std::fprintf(stderr, "tone 1000->470: edges %d %d %d, not 1 471 941\n", edge[0], edge[1], edge[2]);
        std::abort();
    }
}

// [B] GI p. 5-21. Check the nonzero periods in input clocks / 8.
// Measure spacing independently of initial phase and noise feedback taps.
void giDividers()
{
    using namespace pom2::ay;
    for (auto voice : {Voicing::Ay8910, Voicing::Ay8913}) {
        for (int period : {1, 2, 15, 255, 256, 257, 4095}) {
            ChipSynthState cs;
            uint8_t r[16] = {};
            for (int ch = 0; ch < 3; ++ch) {
                r[2 * ch] = period & 255;
                r[2 * ch + 1] = 0xf0 | (period >> 8);
            }
            applyEnvShape(cs, r, voice);
            int initial[3] = {cs.toneOut[0], cs.toneOut[1], cs.toneOut[2]};
            for (int tick = 1; tick <= 4 * period; ++tick) {
                integrateChipTicks(cs, r, 1, voice);
                for (int ch = 0; ch < 3; ++ch)
                    assert(cs.toneOut[ch] == (initial[ch] ^ ((tick / period) & 1)));
            }
        }
        for (int period = 1; period <= 31; ++period) {
            ChipSynthState cs;
            uint8_t r[16] = {};
            r[6] = 0xe0 | period;
            applyEnvShape(cs, r, voice);
            for (int tick = 1; tick <= 8 * period; ++tick) {
                const auto before = cs.noiseLfsr;
                integrateChipTicks(cs, r, 1, voice);
                assert((cs.noiseLfsr != before) == (tick % (2 * period) == 0));
            }
        }
    }
}

// [B] GI p. 5-21, R7 and octal R10–R12. Isolate each channel, including
// the case where both sources are disabled and fixed amplitude is audible.
void giMixer()
{
    using namespace pom2::ay;
    for (int ch = 0; ch < 3; ++ch)
    for (int mask = 0; mask < 64; ++mask)
    for (int pins = 0; pins < 16; ++pins) {
        ChipSynthState cs;
        uint8_t r[16] = {};
        r[7] = mask | 0xc0;
        cs.noiseOut = pins >> 3;
        for (int i = 0; i < 3; ++i) cs.toneOut[i] = (pins >> i) & 1;
        const int disabled = ((mask >> ch) & 1) + 2 * ((mask >> (3 + ch)) & 1);
        const bool tone = cs.toneOut[ch], noise = cs.noiseOut;
        const bool audible[] = {tone && noise, noise, tone, true};
        for (int amplitude = 0; amplitude < 16; ++amplitude) {
            r[8 + ch] = 0xe0 | amplitude;
            assert(chipLevel(cs, r) == kVolumeTable[audible[disabled] ? amplitude : 0]);
        }
    }
}

// [B] GI AY-3-8910/12/13, pp. 5-21–22, Figs. 1–3. Each letter is a
// complete 16-step cycle. Compare through the mixer, without decoding
// Continue/Attack/Alternate/Hold or inspecting the generator's counters.
void giEnvelopeCurves()
{
    using namespace pom2::ay;
    struct Curve { int first, last; const char* cycles; };
    constexpr Curve curves[] = {
        {0, 3, "D000"}, {4, 7, "U000"}, {8, 8, "DDDD"}, {9, 9, "D000"},
        {10, 10, "DUDU"}, {11, 11, "DFFF"}, {12, 12, "UUUU"},
        {13, 13, "UFFF"}, {14, 14, "UDUD"}, {15, 15, "U000"}
    };
    for (auto voice : {Voicing::Ay8910, Voicing::Ay8913})
    for (int channel = 0; channel < 3; ++channel)
    for (int period : {1, 3, 257})
    for (const auto& curve : curves)
    for (int shape = curve.first; shape <= curve.last; ++shape) {
        ChipSynthState cs;
        uint8_t r[16] = {};
        r[7] = 0x3f; // envelope alone, as in Fig. 3
        r[8 + channel] = 0x1f; // envelope mode overrides fixed volume 15
        r[11] = period & 255;
        r[12] = period >> 8;
        r[13] = 0xf0 | shape; // upper nibble unused
        // Align the 8913's pending output stage (separate timing evidence
        // in AyPsgSynth.h). GI gives the period, not this initial phase.
        if (voice == Voicing::Ay8913) integrateChipTicks(cs, r, 1, voice);
        for (int step = 0; step < 64; ++step) {
            const char cycle = curve.cycles[step / 16];
            const int pos = step % 16;
            const int index = cycle == 'D' ? 15 - pos : cycle == 'U' ? pos :
                              cycle == 'F' ? 15 : 0;
            // 256 * EP clocks per cycle / 16 levels / 8 clocks per tick.
            for (int tick = 0; tick < 2 * period; ++tick) {
                const float level = integrateChipTicks(cs, r, 1, voice);
                if (level != kVolumeTable[index]) {
                    std::fprintf(stderr, "GI AY%d channel %d EP %d shape %X step %d tick %d"
                                 " expected level %d, got %g\n",
                                 voice == Voicing::Ay8913 ? 8913 : 8910, channel,
                                 period, shape, step, tick, index, level);
                    std::abort();
                }
            }
        }
    }
}

void envelopeParity()
{
    for (int shape = 0; shape < 16; ++shape) {
        for (int ep : {0, 1, 2, 17, 65535}) {
            pom2::ay::ChipSynthState cs;
            uint8_t r[16] = {};
            r[11] = ep & 255; r[12] = ep >> 8; r[13] = shape;
            pom2::ay::applyEnvShape(cs, r);
            int step = 15, attack = (shape & 4) ? 15 : 0;
            int hold = (shape & 8) ? (shape & 1) : 1;
            int alternate = (shape & 8) ? (shape & 2) : attack;
            unsigned count = 0;
            bool holding = false;
            // [B] 8910 die: EP 0 = EP 1. MAME steps twice as fast at 0.
            const int period = std::max(1, ep) * 2;
            const int ticks = period * 40;
            for (int t = 0; t < ticks; ++t) {
                if (!holding && ++count >= unsigned(period)) {
                    count = 0;
                    if (--step < 0) {
                        if (hold) {
                            if (alternate) attack ^= 15;
                            holding = true; step = 0;
                        } else {
                            if (alternate && (step & 16)) attack ^= 15;
                            step &= 15;
                        }
                    }
                }
                pom2::ay::stepTick(cs, r);
                assert(cs.envCounter == count && cs.envStep == step);
                assert(cs.envAttack == attack && bool(cs.envHolding) == holding);
            }
            // Same-value R13 restarts the ramp and its period counter: [B]
            // the 8910 die, and the 8913's. MAME leaves the counter running
            // (AyPsgSynth.h applyEnvShape).
            cs.envCounter = 1;
            cs.envRetrigger = true;
            pom2::ay::applyEnvShape(cs, r);
            assert(cs.envStep == 15 && !cs.envHolding && cs.envCounter == 0);
        }
    }
}

void resetSelection()
{
    pom2::Ay3_8910 ay;
    for (int pass = 0; pass < 2; ++pass) {
        // Reset clears m_active: data writes ignored, reads high impedance.
        assert(ay.applyControl(0x55, 6) == pom2::Ay3_8910::NoChange);
        assert(ay.regs[0] == 0);
        assert(ay.applyControl(0, 5) == pom2::Ay3_8910::Read && ay.busOut == 0xff);
        ay.applyControl(0, 7);
        assert(ay.applyControl(0x55, 6) == pom2::Ay3_8910::Wrote);
        assert(ay.regs[0] == 0x55);
        ay.applyControl(0, 0); // assert /RESET
    }
    // [A] mb-audit issue #38: an 8910 and an 8912 answer $00 there, and still
    // take no write.
    for (auto chip : { pom2::Ay3_8910::Chip::Ay8910, pom2::Ay3_8910::Chip::Ay8912 }) {
        pom2::Ay3_8910 old;
        old.chip = chip;
        assert(old.applyControl(0x55, 6) == pom2::Ay3_8910::NoChange && old.regs[0] == 0);
        assert(old.applyControl(0, 5) == pom2::Ay3_8910::Read && old.busOut == 0x00);
    }
}

// [A] mb-audit issue #22 (Tom Charlesworth), measured on real chips with the
// sequence mb-audit uses to identify the part — R7=$FF, R14=$55, R15=$69, read
// back: AY-3-8913 → 3F 0E 0F (ReactiveMicro Mockingboard, both Phasor AYs);
// AY-3-8910 (MB-K) and AY38912A/P (from a Mockingboard 4c) → FF 55 69, and
// FF FF for both ports once set as INPUTS ([B] GI datasheet p. 5-19, "internal
// pull-ups"). AUDIO-010 pinned the opposite here on 2026-10-24 — "the stored
// byte, input or output, matching MAME" — a grade-D alignment against a
// grade-A measurement; mb-audit then flagged every POM2 AY as an 8910.
// `docs/audits/parite-ay8910-2026-11-01.md`.
void portReadBack()
{
    using Chip = pom2::Ay3_8910::Chip;
    auto store = [](pom2::Ay3_8910& ay, uint8_t reg, uint8_t v) {
        ay.applyControl(reg, 7);       // latch (BDIR|BC1, /RESET high)
        ay.applyControl(v, 6);         // write (BDIR)
    };
    auto load = [](pom2::Ay3_8910& ay, uint8_t reg) {
        ay.applyControl(reg, 7);
        assert(ay.applyControl(0, 5) == pom2::Ay3_8910::Read);   // read (BC1)
        return ay.busOut;
    };
    {   // The default is the 8913, which every POM2 slot card carries.
        pom2::Ay3_8910 ay;
        assert(ay.chip == Chip::Ay8913);
        store(ay, 7, 0xFF); store(ay, 14, 0x55); store(ay, 15, 0x69);
        assert(load(ay, 7)  == 0x3F && "8913: R7 has no port-direction bits");
        assert(load(ay, 14) == 0x0E && "8913: R14 reads $0E, there is no port");
        assert(load(ay, 15) == 0x0F && "8913: R15 reads $0F");
    }
    for (Chip c : { Chip::Ay8910, Chip::Ay8912 }) {
        pom2::Ay3_8910 ay; ay.chip = c;
        store(ay, 7, 0xFF); store(ay, 14, 0x55); store(ay, 15, 0x69);
        assert(load(ay, 7) == 0xFF);
        assert(load(ay, 14) == 0x55 && load(ay, 15) == 0x69 && "outputs read the latch");
        store(ay, 7, 0x3F);                 // both ports as inputs
        assert(load(ay, 14) == 0xFF && load(ay, 15) == 0xFF && "inputs read the pull-ups");
        store(ay, 7, 0x38);                 // a music driver's usual R7
        assert(load(ay, 14) == 0xFF && "still an input: $FF, not the stored $55");
        store(ay, 7, 0x40);                 // port A out, port B in
        assert(load(ay, 14) == 0x55 && load(ay, 15) == 0xFF);
        // /RESET clears ALL sixteen registers, the port latches included:
        // [B] GI 1982 Data Catalog p. 5-19 "will reset all registers to
        // "0""; [B] 8910 die netlist (lvd2 @ cf8d14db). [D] MAME keeps
        // R14/R15 — not followed (Ay3_8910::reset).
        store(ay, 15, 0x69);
        ay.applyControl(0, 0);              // PB2 low: /RESET
        assert(ay.regs[7] == 0 && ay.regs[14] == 0 && ay.regs[15] == 0);
        store(ay, 7, 0xC0);                 // both ports out, nothing rewritten
        assert(load(ay, 14) == 0x00 && load(ay, 15) == 0x00 && "reset cleared the port latches");
    }
}

// The one place this file pins a DIVERGENCE from MAME. [B] R6522: an ORB
// store of the byte already there moves no pin, so nothing downstream can
// see it; [D] MAME 6522via.cpp:847-853 @ a2b6ba2d dispatches it anyway and
// its ayboard re-strobes the AY — AMONT FAUX (Via6522.h, audit
// parite-queue-audio 2026-11-01). A pin edge still reports.
void repeatedPortB()
{
    pom2::Via6522 via;
    via.write(2, 7);
    assert((via.write(0, 6) & 1) && "pins moved");
    assert(!(via.write(0, 6) & 1) && "a same-value store moves no pin");
    via.write(2, 0);
    assert(!(via.write(0, 6) & 1)); // no outputs: nothing moves
}
}
int main(int argc, char** argv)
{
    const char* which = argc > 1 ? argv[1] : "all";
    if (!std::strcmp(which, "all") || !std::strcmp(which, "tone")) toneMatch();
    if (!std::strcmp(which, "all") || !std::strcmp(which, "envelope")) envelopeParity();
    if (!std::strcmp(which, "all") || !std::strcmp(which, "gi")) {
        giDividers();
        giMixer();
        giEnvelopeCurves();
    }
    if (!std::strcmp(which, "all") || !std::strcmp(which, "reset")) resetSelection();
    if (!std::strcmp(which, "all") || !std::strcmp(which, "bus")) repeatedPortB();
    if (!std::strcmp(which, "all") || !std::strcmp(which, "ports")) portReadBack();
    std::puts("AY checks OK");
}
