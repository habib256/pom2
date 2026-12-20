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

// sam_megaaudio — the MEGA Audio's four-DAC S.A.M. (SamCard::Variant::
// MegaAudio, catalog `megaaudio_sam`; SamCard.h for the evidence and its
// grades):
//   1. the decode: $C0n0-$C0n3 are four DACs, $C0n4-$C0nF mirror them by
//      A0-A1 ([F]), the original S.A.M. is one DAC everywhere ([D] MAME);
//   2. four independent voices, stamped by the CPU through the bus;
//   3. a program written for a real S.A.M. still sounds — on DAC 0 for
//      $C0n0, on the mirror for any other $C0nX;
//   4. the output: DACs 0 + 2 left, 1 + 3 right (the Drum8 author's
//      account of the card), each at the S.A.M.'s level; the original
//      S.A.M. stays a centred mono source; the four replay over ONE
//      cursor, so a cycle written to both sides lands on one output sample
//      whichever DAC started first, and after a time jump (4b);
//   5. the four latches through a snapshot (strict: a foreign, truncated or
//      other-variant blob changes nothing) — the original S.A.M. keeps its
//      empty, audio-only blob;
//   6. a session: kind 17 with identity {1}, byte-identical recapture after
//      a load into a fresh machine, the two machines continuing identically,
//      malformed records refused with the machine untouched.

#include "Block512Backing.h"
#include "EmulationController.h"
#include "M6502.h"
#include "Memory.h"
#include "SamCard.h"
#include "SessionArchive.h"
#include "SessionMachine.h"
#include "SessionSnapshot.h"
#include "SlotBus.h"
#include "SystemProfile.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using pom2::Dac8Audio;
using pom2::SamCard;
using Variant = pom2::SamCard::Variant;

namespace {
int failures = 0;
void expect(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}
bool near(float a, float b) { return std::fabs(a - b) < 1e-5f; }

using Blob = std::vector<uint8_t>;
Blob blob(const SamCard& c) { Blob b; c.appendSnapshotState(b); return b; }

// ── 1. Decode ─────────────────────────────────────────────────────────────
void testDecode()
{
    SamCard mega(1, Variant::MegaAudio), plain(1);
    expect(mega.dacCount() == 4 && plain.dacCount() == 1, "four DACs vs one");
    for (uint8_t a = 0; a < 16; ++a) {
        expect(mega.dacFor(a) == (a & 3), "MEGA Audio: $C0nX drives DAC X & 3");
        expect(plain.dacFor(a) == 0, "S.A.M.: every $C0nX is the one DAC");
    }
    expect(std::string(mega.name()) != std::string(plain.name()), "the two are named apart");
}

// ── 2. Four independent voices, through the bus ──────────────────────────
void testFourVoices()
{
    constexpr int kSlot = 1;                     // $C090-$C09F, as the guide's example
    Memory mem;
    M6502 cpu(&mem);
    cpu.hardReset();
    auto card = std::make_unique<SamCard>(kSlot, Variant::MegaAudio);
    card->setCpu(&cpu);
    SamCard* sam = card.get();
    mem.slotBus().plug(kSlot, std::move(card));
    // $0300: LDA #$11 STA $C090  LDA #$22 STA $C091  LDA #$33 STA $C092
    //        LDA #$44 STA $C093  JMP *
    const uint8_t prog[] = { 0xA9, 0x11, 0x8D, 0x90, 0xC0, 0xA9, 0x22, 0x8D, 0x91, 0xC0,
                             0xA9, 0x33, 0x8D, 0x92, 0xC0, 0xA9, 0x44, 0x8D, 0x93, 0xC0,
                             0x4C, 0x14, 0x03 };
    for (uint16_t i = 0; i < sizeof prog; ++i) mem.memWrite(0x0300 + i, prog[i]);
    cpu.setProgramCounter(0x0300);
    cpu.run(40);
    const uint8_t want[4] = { 0x11, 0x22, 0x33, 0x44 };
    for (int i = 0; i < 4; ++i) {
        expect(sam->code(i) == want[i], "each DAC latched its own store");
        expect(sam->dac(i).lastCode() == want[i], "each Dac8Audio got its own write");
        expect(sam->dac(i).queuedWrites() == 1, "one write per DAC, none crossed over");
    }
    // A store to $C097 is DAC 3 again (the mirror); the others are untouched.
    mem.memWrite(0xC097, 0x77);
    expect(sam->code(3) == 0x77 && sam->code(0) == 0x11, "$C0n7 reaches DAC 3 only");
}

// ── 3 + 4. A S.A.M. program, the sum, the placement ──────────────────────
void testOutput()
{
    SamCard plain(4), mega(4, Variant::MegaAudio);
    expect(plain.audioSource() == &plain.dac(0), "the original's source is its one DAC");
    expect(near(plain.audioSource()->pan.load(), 0.0f), "the original S.A.M. is centred");

    // Offline: 10 stock cycles per output sample, DC blockers off.
    mega.setSampleRate(44100);
    mega.setStandardClock(441000.0);
    mega.setCpuClock(441000.0);
    for (int i = 0; i < 4; ++i) mega.dac(i).setDcBlock(false);
    // A one-DAC program that only knows $C0n0 ... and one that wrote $C0nF.
    mega.deviceSelectWrite(0x0, 0xFF);           // DAC 0: left
    mega.deviceSelectWrite(0xF, 0xC0);           // the mirror: DAC 3, right
    std::vector<float> l(64), r(64), mono(8);
    expect(mega.audioSource()->fillAudioBufferStereo(l.data(), r.data(), 64),
           "the four-DAC card is a native-stereo source");
    const float idle = Dac8Audio::levelFor(0x00);
    const float wantL = Dac8Audio::levelFor(0xFF) + idle;  // DACs 0 + 2
    const float wantR = Dac8Audio::levelFor(0xC0) + idle;  // DACs 1 + 3
    expect(near(l[63], wantL), "left = DAC 0 + DAC 2, each at the S.A.M.'s level");
    expect(near(r[63], wantR), "right = DAC 1 + DAC 3 (Drum8's L/R/L/R)");
    mega.setVolume(0.5f);
    mega.audioSource()->fillAudioBufferStereo(l.data(), r.data(), 8);
    expect(near(l[7], 0.5f * wantL) && near(r[7], 0.5f * wantR), "the card volume scales both sides");
    mega.audioSource()->fillAudioBuffer(mono.data(), 8);
    expect(near(mono[7], 0.5f * (wantL + wantR)), "the mono path mixes all four");
    mega.setMuted(true);
    mega.audioSource()->fillAudioBufferStereo(l.data(), r.data(), 8);
    expect(l[7] == 0.0f && r[7] == 0.0f, "mute silences all four");
    expect(mega.isMuted() && near(mega.getVolume(), 0.5f), "volume and mute read back");
}

// ── 4b. One replay position for the four DACs ───────────────────────────
// Each DAC anchored its own cursor on its own first write, so a DAC started
// later than another replayed the same bus cycle up to a frame apart from
// it (bug hunt 2026-12-17: -19 ms measured in a harness). Now the card has
// one cursor: a step written to DAC 0 (left) and DAC 1 (right) on the same
// cycle reaches the same output sample, whichever DAC started first, and
// again after a time jump.
int stepSample(const std::vector<float>& v, float threshold)
{
    for (std::size_t k = 0; k < v.size(); ++k)
        if (v[k] > threshold) return static_cast<int>(k);
    return -1;
}

void testOneReplayPosition()
{
    SamCard mega(4, Variant::MegaAudio);
    mega.setSampleRate(44100);
    mega.setStandardClock(441000.0);
    mega.setCpuClock(441000.0);                   // 10 cycles a sample, lead 44 100 cycles
    for (int i = 0; i < 4; ++i) mega.dac(i).setDcBlock(false);
    // Both sides idle: DAC 0 + DAC 2 = -1.0, DAC 1 + DAC 3 = -1.0. DAC 0 up
    // to $FF lifts its side to about 0; the step is past -0.5.
    const float threshold = -0.5f;
    for (int round = 0; round < 2; ++round) {
        const uint64_t base = round == 0 ? 100000 : 1000000;
        if (round == 1) mega.onTimeJump();         // rewind, Step Back, a load
        std::vector<float> left, right;
        std::vector<float> l(256), r(256);
        const auto play = [&](int callbacks) {
            for (int c = 0; c < callbacks; ++c) {
                mega.audioSource()->fillAudioBufferStereo(l.data(), r.data(), 256);
                left.insert(left.end(), l.begin(), l.end());
                right.insert(right.end(), r.begin(), r.end());
            }
        };
        mega.dac(0).write(base, 0x00);                // DAC 0 starts ...
        play(1);
        mega.dac(1).write(base + 20000, 0x00);        // ... DAC 1 two bursts later
        play(1);
        mega.dac(0).write(base + 40000, 0xFF);        // the same cycle on both sides
        mega.dac(1).write(base + 40000, 0xFF);
        play(40);
        const int atL = stepSample(left, threshold), atR = stepSample(right, threshold);
        expect(atL > 0 && atL == atR, round == 0
            ? "one bus cycle, one output sample on both sides (DAC 1 started later)"
            : "the same after a time jump");
        expect(left == right, "the two sides are the same samples");
        mega.dac(0).write(base + 50000, 0x00);
        mega.dac(1).write(base + 50000, 0x00);
        play(10);
    }
}

// ── 5. Snapshot ───────────────────────────────────────────────────────────
void testSnapshot()
{
    SamCard a(4, Variant::MegaAudio);
    const uint8_t codes[4] = { 0x80, 0x01, 0xFE, 0x5A };
    for (uint8_t i = 0; i < 4; ++i) a.deviceSelectWrite(i, codes[i]);
    const Blob ba = blob(a);
    expect(ba.size() == 9 && ba[0] == 'S' && ba[3] == '4' && ba[4] == 1, "SAM4 v1 + four latches");
    SamCard b(4, Variant::MegaAudio);
    b.loadSnapshotState(ba.data(), ba.size());
    for (int i = 0; i < 4; ++i) {
        expect(b.code(i) == codes[i], "the latches come back");
        expect(b.dac(i).lastCode() == codes[i], "... and the DACs hold them");
        expect(b.dac(i).queuedWrites() == 0, "... with no write queued for them");
    }
    expect(blob(b) == ba, "byte-identical recapture");
    // Strict: nothing a bad blob holds reaches the card.
    SamCard c(4, Variant::MegaAudio);
    c.deviceSelectWrite(2, 0x33);
    const Blob before = blob(c);
    for (size_t n = 0; n < ba.size(); ++n) {
        c.loadSnapshotState(ba.data(), n);
        expect(blob(c) == before, "a truncated blob changes nothing");
    }
    Blob foreign = ba; foreign[3] = '5';
    c.loadSnapshotState(foreign.data(), foreign.size());
    expect(blob(c) == before, "a foreign magic changes nothing");
    foreign = ba; foreign[4] = 2;
    c.loadSnapshotState(foreign.data(), foreign.size());
    expect(blob(c) == before, "an unknown version changes nothing");
    // The original S.A.M.: its audio-only contract, unchanged.
    SamCard plain(4);
    plain.deviceSelectWrite(0, 0x99);
    expect(blob(plain).empty(), "the original S.A.M. writes no snapshot state");
    plain.loadSnapshotState(ba.data(), ba.size());
    expect(plain.code(0) == 0x99, "... and takes none from a MEGA Audio blob");
    // A time jump re-holds the latches (no step to $00).
    b.onTimeJump();
    for (int i = 0; i < 4; ++i) expect(b.dac(i).lastCode() == codes[i], "onTimeJump holds the latch");
}

// ── 6. Session ────────────────────────────────────────────────────────────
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
    return bytes;
}

void testSession(bool panel)
{
    constexpr auto profile = pom2::SystemProfile::AppleIIePAL;
    auto source = machine(profile);
    Memory& m = source->memory();
    auto card = std::make_unique<SamCard>(1, Variant::MegaAudio);
    if (panel) expect(card->installPanelRom(Blob(2048, 0x60)), "install panel");
    card->setCpu(&source->cpu());
    m.slotBus().plug(1, std::move(card));
    m.slotBus().plug(4, std::make_unique<SamCard>(4));      // and an original one
    source->setVideoStandard(pom2::profileConfig(profile).videoStandard);
    for (uint16_t i = 0; i < 4; ++i) m.memWrite(0xC090 + i, uint8_t(0x40 + 0x21 * i));
    m.memWrite(0xC0C0, 0x7F);
    m.advanceCycles(20000);
    if (panel) m.slotBus().slotRomRead(0xC100);
    const SessionArchive saved = capture(*source);
    expect(saved.slots[1].kind == Card::Sam && (panel ? saved.slots[1].identity.size() == 2049 : saved.slots[1].identity == Blob{1}),
           "the four-DAC S.A.M. is kind 17, identity {1}");
    expect(saved.slots[4].kind == Card::Sam && saved.slots[4].identity.empty() &&
           saved.slots[4].state.empty(), "the original S.A.M. is kind 17 as before, empty");
    expect(saved.slots[1].state.size() == 9, "its state is the four latches");

    auto target = machine(pom2::SystemProfile::AppleIIPlus);
    std::string e;
    expect(pom2::reconstructSession(*target, saved, e), "the session loads");
    if (panel) expect(target->memory().slotBus().expansionRomRead(0xC800) == 0x60,
                      "selected panel restored");
    expect(encode(capture(*target)) == encode(saved), "byte-identical recapture");
    auto* restored = dynamic_cast<SamCard*>(target->memory().slotBus().peripheral(1));
    expect(restored && restored->getVariant() == Variant::MegaAudio, "rebuilt as itself");
    if (restored) {
        for (int i = 0; i < 4; ++i)
            expect(restored->code(i) == uint8_t(0x40 + 0x21 * i), "its latches came back");
    }
    // Side by side: the same stores keep the two machines identical.
    for (Memory* side : { &m, &target->memory() }) {
        side->memWrite(0xC092, 0x10);
        side->memWrite(0xC09D, 0x20);                       // DAC 1 by the mirror
        side->advanceCycles(5000);
    }
    expect(encode(capture(*target)) == encode(capture(*source)), "the two continue identically");

    // Malformed records: refused, the machine untouched.
    const Blob before = encode(capture(*target));
    auto refuse = [&](SessionArchive bad, const char* what) {
        std::string err;
        if (pom2::reconstructSession(*target, bad, err)) { std::printf("accepted: %s\n", what); ++failures; }
        expect(!err.empty(), what);
        expect(encode(capture(*target)) == before, what);
    };
    auto bad = saved; bad.slots[1].identity = {2};
    refuse(bad, "an unknown S.A.M. identity");
    bad = saved; bad.slots[1].state.pop_back();
    refuse(bad, "a truncated four-DAC state");
    bad = saved; bad.slots[1].state[4] = 9;
    refuse(bad, "a four-DAC state of an unknown version");
    bad = saved; bad.slots[4].state = saved.slots[1].state;
    refuse(bad, "four latches offered to an original S.A.M.");
}
} // namespace

int main()
{
    testDecode();
    testFourVoices();
    testOutput();
    testOneReplayPosition();
    testSnapshot();
    testSession(false);
    testSession(true);
    std::printf("sam_megaaudio: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
