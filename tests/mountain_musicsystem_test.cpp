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

// The Mountain Computer MusicSystem (MountainMusicSystem.h grades every
// fact), with hand-written register sequences only: no disk, no ROM.
//   1. the register table of the manual's p. IX-17, all sixteen oscillators;
//   2. DMA on by two references within 100 us, by one indexed store, off by
//      one, off by RESET;
//   3. the 6502 at half speed while it is on, the interrupts still on time;
//   4. pitch, stereo side, the pointer moved after the fetch, $00 as $01;
//   5. the random number, and its rest while the DMA is off;
//   6. the interrupt: every 8192 bus cycles, no acknowledge, none lost;
//   7. snapshot and session, the pair and either card alone.

#include "MountainMusicSystem.h"
#include "MusicSystemAudio.h"

#include "EmulationController.h"
#include "M6502.h"
#include "Memory.h"
#include "SessionArchive.h"
#include "SessionMachine.h"
#include "SessionSnapshot.h"
#include "SlotBus.h"
#include "SystemProfile.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using pom2::MusicSystemCard1;
using pom2::MusicSystemCard2;

namespace {
int failures = 0;
void expect(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}

constexpr double kNtsc = 1022727.0;
constexpr double kPal  = 1015625.0;
constexpr uint32_t kRate = 44100;

// Card 1 in slot 4, card 2 in slot 5.
constexpr uint16_t kIrqOff = 0xC0C0, kIrqOn = 0xC0C1, kVolume = 0xC400;
constexpr uint16_t kDmaOff = 0xC0D0, kDmaOn = 0xC0D1, kOsc = 0xC500;

MusicSystemCard1* plugPair(Memory& m)
{
    auto one = std::make_unique<MusicSystemCard1>();
    auto two = std::make_unique<MusicSystemCard2>();
    MusicSystemCard1* card = one.get();
    one->setMemory(&m);
    two->setMemory(&m);
    one->setSampleRate(kRate);
    m.slotBus().plug(4, std::move(one));
    m.slotBus().plug(5, std::move(two));
    return card;
}

void start(Memory& m) { m.memWrite(kDmaOn, 0); m.memWrite(kDmaOn, 0); }

void setOsc(Memory& m, int i, uint8_t page, uint8_t amplitude, uint16_t frequency)
{
    m.memWrite(static_cast<uint16_t>(kOsc + 0x20 + 2 * i), page);
    m.memWrite(static_cast<uint16_t>(kOsc + 0x21 + 2 * i), amplitude);
    m.memWrite(static_cast<uint16_t>(kOsc + 2 * i), static_cast<uint8_t>(frequency >> 8));
    m.memWrite(static_cast<uint16_t>(kOsc + (i ? 2 * i - 1 : 0x1F)), static_cast<uint8_t>(frequency));
}

void sinePage(Memory& m, uint8_t page)
{
    for (int i = 0; i < 256; ++i)
        m.memWrite(static_cast<uint16_t>(page * 256 + i),
                   static_cast<uint8_t>(std::lround(128 + 127 * std::sin(i * 2 * 3.14159265358979 / 256))));
}

// ── 1 ─────────────────────────────────────────────────────────────────────
void testRegisterTable()
{
    // [B] Manual p. IX-17, page image, column by column.
    struct Row { uint8_t amp, table, high, low; };
    constexpr Row kTable[16] = {
        { 0x21, 0x20, 0x00, 0x1F }, { 0x23, 0x22, 0x02, 0x01 }, { 0x25, 0x24, 0x04, 0x03 },
        { 0x27, 0x26, 0x06, 0x05 }, { 0x29, 0x28, 0x08, 0x07 }, { 0x2B, 0x2A, 0x0A, 0x09 },
        { 0x2D, 0x2C, 0x0C, 0x0B }, { 0x2F, 0x2E, 0x0E, 0x0D }, { 0x31, 0x30, 0x10, 0x0F },
        { 0x33, 0x32, 0x12, 0x11 }, { 0x35, 0x34, 0x14, 0x13 }, { 0x37, 0x36, 0x16, 0x15 },
        { 0x39, 0x38, 0x18, 0x17 }, { 0x3B, 0x3A, 0x1A, 0x19 }, { 0x3D, 0x3C, 0x1C, 0x1B },
        { 0x3F, 0x3E, 0x1E, 0x1D },
    };
    Memory m;
    const auto* card = plugPair(m);
    for (int i = 0; i < 16; ++i) {
        m.memWrite(static_cast<uint16_t>(kOsc + kTable[i].amp),   static_cast<uint8_t>(0x10 + i));
        m.memWrite(static_cast<uint16_t>(kOsc + kTable[i].table), static_cast<uint8_t>(0x40 + i));
        m.memWrite(static_cast<uint16_t>(kOsc + kTable[i].high),  static_cast<uint8_t>(0x70 + i));
        m.memWrite(static_cast<uint16_t>(kOsc + kTable[i].low),   static_cast<uint8_t>(0xA0 + i));
    }
    for (int i = 0; i < 16; ++i) {
        const auto& o = card->oscillator(i);
        expect(o.amplitude == 0x10 + i && o.page == 0x40 + i &&
               o.frequency == (((0x70 + i) << 8) | (0xA0 + i)), "the register table, p. IX-17");
    }
    m.memWrite(kVolume, 0xC8);
    expect(card->overallVolume() == 0xC8, "$C(S)00 write is the overall volume");
}

// ── 2 ─────────────────────────────────────────────────────────────────────
void testEnable()
{
    Memory m;
    auto* card = plugPair(m);
    m.memWrite(kDmaOn, 0);
    expect(!card->dmaOn(), "one write does not start the card");
    m.advanceCycles(90);
    m.memWrite(kDmaOn, 0);
    expect(card->dmaOn(), "a second one 88 us later does");
    expect(card->cpuSpeedMultiplier() == 0.5, "the 6502 has every other cycle");
    m.memWrite(kDmaOff, 0);
    expect(!card->dmaOn() && card->cpuSpeedMultiplier() == 1.0, "one write stops it");
    m.memWrite(kDmaOn, 0);
    m.advanceCycles(110);
    m.memWrite(kDmaOn, 0);
    expect(!card->dmaOn(), "107 us apart is too late");
    m.advanceCycles(5);
    m.memWrite(kDmaOn, 0);
    expect(card->dmaOn(), "but the late one was a first");
    m.slotBus().reset();
    expect(!card->dmaOn(), "RESET stops it");

    // [B] p. IX-17: one indexed store is enough, by the 6502's phantom read.
    M6502 cpu(&m);
    m.setCpu(&cpu);
    const uint8_t program[] = { 0xA2, 0x01, 0x9D, 0xD0, 0xC0, 0xEA };   // LDX #1 / STA $C0D0,X
    for (std::size_t i = 0; i < sizeof program; ++i)
        m.memWrite(static_cast<uint16_t>(0x300 + i), program[i]);
    cpu.setProgramCounter(0x300);
    cpu.step();
    cpu.step();
    expect(card->dmaOn(), "one STA $C0D0,X starts it");

    m.slotBus().unplug(5);
    expect(!card->dmaOn(), "no DMA without card 2");
    start(m);
    expect(!card->dmaOn(), "card 1 alone cannot start");
}

// ── 3 and 6: on the machine, where the speed is applied ──────────────────
std::unique_ptr<EmulationController> machine(pom2::SystemProfile profile)
{
    auto c = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    const auto& cfg = pom2::profileConfig(profile);
    c->setMachineId(pom2::snapshotMachineId(profile));
    c->cpu().setCpuMode(cfg.defaultCpu);
    c->memory().setIIEMode(cfg.iieMode);
    c->setVideoStandard(cfg.videoStandard);
    return c;
}

void run(EmulationController& c, int frames)
{
    c.setMode(EmulationController::Mode::Running);
    for (int i = 0; i < frames; ++i) c.tickFrame();
    c.setMode(EmulationController::Mode::Stopped);
}

void testHalfSpeedAndInterrupts()
{
    auto c = machine(pom2::SystemProfile::AppleIIPlus);
    Memory& m = c->memory();
    auto* card = plugPair(m);
    c->setVideoStandard(pom2::profileConfig(pom2::SystemProfile::AppleIIPlus).videoStandard);
    // CLI / loop: INC $10 / BNE loop / INC $11 / JMP loop. The handler counts
    // and returns, touching no card address, as alphaPlus's does. It is
    // reached as on every Apple II, through the Monitor's $FA40 ([C] Autostart
    // ROM: STA $45 / PLA / PHA / ASL x3 / BMI / JMP ($03FE)): 30 cycles that
    // no handler can save, so none returns inside the 32-cycle pulse.
    std::vector<uint8_t> rom(0x3000, 0xEA);
    const uint8_t monitor[] = { 0x85, 0x45, 0x68, 0x48, 0x0A, 0x0A, 0x0A, 0x30, 0x03, 0x6C, 0xFE, 0x03 };
    std::copy(std::begin(monitor), std::end(monitor), rom.begin() + 0x2A40);   // $FA40
    rom[0x2FFE] = 0x40; rom[0x2FFF] = 0xFA;
    const uint8_t handler[] = { 0xE6, 0x20, 0xD0, 0x02, 0xE6, 0x21, 0xA5, 0x45, 0x40 };
    for (std::size_t i = 0; i < sizeof handler; ++i)
        m.memWrite(static_cast<uint16_t>(0x380 + i), handler[i]);
    m.memWrite(0x3FE, 0x80); m.memWrite(0x3FF, 0x03);
    expect(m.loadRomBytes(rom.data(), rom.size(), 0xD000), "the handler is in ROM");
    const uint8_t loop[] = { 0x58, 0xE6, 0x10, 0xD0, 0xFC, 0xE6, 0x11, 0x4C, 0x01, 0x03 };
    for (std::size_t i = 0; i < sizeof loop; ++i)
        m.memWrite(static_cast<uint16_t>(0x300 + i), loop[i]);
    (void)m.memRead(kIrqOn);

    constexpr int kFrames = 120;
    const double busCycles = 17030.0 * kFrames;
    for (const bool dma : { false, true }) {
        if (dma) start(m); else m.memWrite(kDmaOff, 0);
        run(*c, 1);
        m.memWrite(0x20, 0); m.memWrite(0x21, 0);
        c->cpu().setProgramCounter(0x300);
        const uint64_t before = m.getCycleCounter();
        run(*c, kFrames);
        const double ran = static_cast<double>(m.getCycleCounter() - before);
        const int ticks = m.data()[0x20] | (m.data()[0x21] << 8);
        std::printf("  DMA %s: %.0f CPU cycles for %.0f bus cycles, %d interrupts\n",
                    dma ? "on " : "off", ran, busCycles, ticks);
        expect(std::fabs(ran - busCycles * (dma ? 0.5 : 1.0)) < 400.0,
               dma ? "the DMA takes every other cycle" : "full speed without it");
        expect(std::abs(ticks - static_cast<int>(busCycles / 8192.0)) <= 1,
               "an interrupt every 8192 bus cycles, each taken once");
    }
    (void)m.memRead(kIrqOff);
    expect(!card->interruptsOn() && !card->slotIrqAsserted(), "a read of $C0(S+8)0 stops them");
}

// ── 4 ─────────────────────────────────────────────────────────────────────
struct Tone { double hz = 0, peakL = 0, peakR = 0; };

Tone play(int osc, double standard, double accelerator, double pacing, uint8_t volume = 0xFF)
{
    Memory m;
    auto* card = plugPair(m);
    card->audio().setFiltered(false);
    card->setStandardClock(standard);
    // The DMA's own half speed is part of the machine clock, as on a machine.
    const double machineHz = standard * accelerator * 0.5;
    card->setCpuClock(machineHz * pacing);
    card->setMachineCpuClock(machineHz);
    sinePage(m, 0x80);
    m.memWrite(kVolume, volume);
    for (int i = 0; i < 16; ++i) setOsc(m, i, 0x80, i == osc ? 0xFF : 0x00, 0x0400);
    start(m);
    std::vector<float> l, r;
    for (int k = 0; k < 100; ++k) {   // a hundredth of a second at a time
        m.advanceCycles(static_cast<int>(machineHz * pacing / 100));
        std::vector<float> a(kRate / 100), b(kRate / 100);
        card->audio().fillAudioBufferStereo(a.data(), b.data(), static_cast<int>(a.size()));
        l.insert(l.end(), a.begin(), a.end());
        r.insert(r.end(), b.begin(), b.end());
    }
    Tone t;
    int crossings = 0;
    const std::vector<float>& side = (osc & 1) ? r : l;
    const std::size_t from = l.size() / 2;
    for (std::size_t i = from; i < l.size(); ++i) {
        t.peakL = std::max(t.peakL, std::fabs(double(l[i])));
        t.peakR = std::max(t.peakR, std::fabs(double(r[i])));
        if (side[i - 1] < 0.0f && side[i] >= 0.0f) ++crossings;
    }
    t.hz = crossings * double(kRate) / double(l.size() - from);
    return t;
}

void testPitchAndSides()
{
    // 4.0 entries a scan, 256 entries a period: standard / 32 * 4 / 256.
    const auto want = [](double standard) { return standard / 32.0 * 4.0 / 256.0; };
    struct Case { double standard, accelerator, pacing; const char* what; };
    const Case cases[] = {
        { kNtsc, 1.0, 1.0, "NTSC" }, { kPal, 1.0, 1.0, "PAL" },
        { kNtsc, 3.5, 1.0, "an accelerator does not move the pitch" },
        { kNtsc, 1.0, 2.0, "the speed menu at x2 is an octave up" },
    };
    for (const Case& c : cases) {
        const Tone t = play(0, c.standard, c.accelerator, c.pacing);
        const double hz = want(c.standard) * c.pacing;
        std::printf("  %-42s %.1f Hz (want %.1f)\n", c.what, t.hz, hz);
        expect(std::fabs(t.hz - hz) <= 2.5, c.what);
    }
    const Tone left = play(0, kNtsc, 1.0, 1.0), right = play(1, kNtsc, 1.0, 1.0);
    expect(left.peakL > 0.1 && left.peakR < 1e-6, "oscillator 0 is on the left");
    expect(right.peakR > 0.1 && right.peakL < 1e-6, "oscillator 1 is on the right");
    expect(std::fabs(left.peakL - 0.125) < 0.004, "one oscillator of eight at full: 1/8");
    const Tone half = play(0, kNtsc, 1.0, 1.0, 0x80);
    expect(std::fabs(half.peakL / left.peakL - 128.0 / 255.0) < 0.02, "the overall volume scales");
}

void testFetchOrderAndZero()
{
    Memory m;
    auto* card = plugPair(m);
    card->audio().setFiltered(false);
    // Entry 0 is $00, the rest $80: only the first scan is not silence.
    for (int i = 0; i < 256; ++i) m.memWrite(static_cast<uint16_t>(0x8000 + i), i ? 0x80 : 0x00);
    m.memWrite(kVolume, 0xFF);
    for (int i = 0; i < 16; ++i) setOsc(m, i, 0x80, 0xFF, 0x0100);
    start(m);
    m.advanceCycles(31);
    expect(card->oscillator(15).pointer == 0 && card->oscillator(14).pointer == 0x0100,
           "fifteen fetches in 31 cycles, two cycles each");
    m.advanceCycles(1);
    expect(card->oscillator(15).pointer == 0x0100, "the sixteenth ends the scan at 32");
    m.advanceCycles(32 * 300);
    std::vector<float> l(kRate / 5), r(kRate / 5);
    card->audio().fillAudioBufferStereo(l.data(), r.data(), static_cast<int>(l.size()));
    float low = 0.0f, high = 0.0f;
    for (float v : l) { low = std::min(low, v); high = std::max(high, v); }
    expect(low < -0.9f && low >= -1.0001f && high <= 0.0f,
           "entry 0 is played first, and $00 is the negative peak, as $01");
}

// ── 5 ─────────────────────────────────────────────────────────────────────
void testRandomNumber()
{
    Memory m;
    plugPair(m);
    for (int i = 0; i < 16; ++i) setOsc(m, i, 0x80, 0, static_cast<uint16_t>(0x0100 * (i + 1)));
    const uint8_t still = m.memRead(kVolume);
    m.advanceCycles(1000);
    expect(m.memRead(kVolume) == still, "it does not change while the DMA is off");
    start(m);
    int seen[32] = {}, distinct = 0;
    for (int i = 0; i < 2000; ++i) {
        m.advanceCycles(7);
        const uint8_t v = m.memRead(kVolume);
        expect((v & 0xE0) == 0, "no light, and a value under 128 is the number itself");
        if (!seen[v & 0x1F]++) ++distinct;
    }
    expect(distinct == 32, "all 32 values come up");
}

// ── 7 ─────────────────────────────────────────────────────────────────────
using pom2::SessionArchive;
using Blob = std::vector<uint8_t>;

Blob capture(EmulationController& c, SessionArchive* keep = nullptr)
{
    SessionArchive s;
    std::string e;
    {
        auto state = c.lockState();
        if (!pom2::captureSession(s, state.cpu(), state.memory(), c.machineId(), e)) {
            std::printf("FAIL: capture: %s\n", e.c_str()); ++failures;
        }
    }
    Blob bytes;
    if (!pom2::encodeSessionArchive(s, bytes, e)) { std::printf("FAIL: encode: %s\n", e.c_str()); ++failures; }
    if (keep) *keep = s;
    return bytes;
}

void testSession()
{
    constexpr auto profile = pom2::SystemProfile::AppleIIePAL;
    auto source = machine(profile);
    Memory& m = source->memory();
    plugPair(m);
    source->setVideoStandard(pom2::profileConfig(profile).videoStandard);
    sinePage(m, 0x80);
    m.memWrite(kVolume, 0xC0);
    for (int i = 0; i < 16; ++i) setOsc(m, i, 0x80, static_cast<uint8_t>(16 * i + 15), static_cast<uint16_t>(0x0123 * (i + 1)));
    (void)m.memRead(kIrqOn);
    start(m);
    m.advanceCycles(20011);        // mid-scan
    SessionArchive saved;
    const Blob before = capture(*source, &saved);
    using Card = SessionArchive::Card;
    expect(uint8_t(Card::MusicSystem1) == 47 && uint8_t(Card::MusicSystem2) == 48, "kinds 47 and 48");
    expect(saved.slots[4].kind == Card::MusicSystem1 && saved.slots[5].kind == Card::MusicSystem2 &&
           saved.slots[5].state.empty(), "the state is card 1's");

    auto target = machine(pom2::SystemProfile::AppleIIPlus);
    std::string e;
    expect(pom2::reconstructSession(*target, saved, e), "the session loads");
    expect(capture(*target) == before, "byte-identical recapture");
    for (Memory* side : { &m, &target->memory() }) {
        side->memWrite(static_cast<uint16_t>(kOsc + 0x21), 0x55);   // through the cable
        side->advanceCycles(5003);
    }
    expect(capture(*target) == capture(*source), "the two continue identically");

    auto bad = saved;
    bad.slots[4].state.pop_back();
    e.clear();
    expect(!pom2::reconstructSession(*target, bad, e) && !e.empty(), "a truncated state is refused");
    bad = saved;
    bad.slots[5].state.push_back(0);
    e.clear();
    expect(!pom2::reconstructSession(*target, bad, e) && !e.empty(), "card 2 carries no state");
}

// A host pacing of 16 must not silence the card: the replay's lead outgrew its ring
// (bug hunt 2026-12-30). Stamps near 0 hide it, the first anchor being clamped there.
void testHighPacing()
{
    for (const double pacing : { 1.0, 16.0 }) {
        pom2::MusicSystemAudio audio;
        audio.setSampleRate(48000);
        const double bus = 1020484.0 * pacing;
        audio.setReplayHz(bus);
        uint64_t stamp = 1ull << 30;
        double due = static_cast<double>(stamp), energy = 0.0;
        int n = 0;
        for (int frame = 0; frame < 90; ++frame) {
            for (due += bus / 60.0; static_cast<double>(stamp) + 32.0 <= due; ) {
                stamp += 32;
                const float v = 0.5f * static_cast<float>(std::sin(6.283185307 * 300.0 * static_cast<double>(stamp) / 1020484.0));
                audio.push(stamp, v, v);
            }
            float left[800], right[800];
            audio.fillAudioBufferStereo(left, right, 800);
            if (frame > 30) for (const float x : left) { energy += double(x) * x; ++n; }
        }
        expect(std::sqrt(energy / n) > 0.3, "the card sounds at x1 and x16");
    }
}

} // namespace

int main()
{
    testRegisterTable();
    testEnable();
    testHalfSpeedAndInterrupts();
    testPitchAndSides();
    testFetchOrderAndZero();
    testRandomNumber();
    testSession();
    testHighPacing();
    if (failures) { std::printf("%d failure(s)\n", failures); return 1; }
    std::puts("mountain_musicsystem OK");
    return 0;
}
