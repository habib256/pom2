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

// Mockingboard smoke test — pins the four behaviours that any music
// driver running on a real Apple II Mockingboard A/C depends on:
//
//   1. Slot ROM address decode: writes to $Cn0X reach VIA #1, writes to
//      $Cn8X reach VIA #2.
//   2. VIA → AY register addressing. The canonical command sequence
//      LATCH ($Cn00 ← addr ; $Cn02 ← 0x07) → WRITE ($Cn00 ← data ;
//      $Cn02 ← 0x06) → INACTIVE deposits `data` in the addressed AY
//      register. We assert this end-to-end through `slotRomWrite`.
//   3. VIA Timer 1 IRQ generation. Continuous mode plus IER = $C0
//      (T1 enabled) must drive `isIrqAsserted()` true after the first
//      timer underflow, and the IRQ stays asserted until $Cn04 (T1CL)
//      read clears IFR.T1.
//   4. AY synthesis produces a non-silent waveform when a tone period
//      is set and the channel + amplitude are enabled.
//
// Self-contained: doesn't touch Memory or M6502, drives the card's
// SlotPeripheral interface directly. Mirrors the structure of
// `clock_card_smoke_test.cpp`.

#include "ResourcePaths.h"
#include "Mockingboard.h"
#include "Sc01a.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

// Convenience wrappers — the card's slot-ROM API is byte-indexed within
// a 256-byte window, but writers think in $CnXX addresses. The card
// doesn't care which slot it's in (it only sees the low byte), so we
// just feed the offset directly.

void writeVia(MockingboardCard& card, int chip, uint8_t reg, uint8_t v)
{
    const uint8_t base = (chip == 0) ? 0x00 : 0x80;
    card.slotRomWrite(static_cast<uint8_t>(base | (reg & 0x0F)), v);
}

uint8_t readVia(MockingboardCard& card, int chip, uint8_t reg)
{
    const uint8_t base = (chip == 0) ? 0x00 : 0x80;
    return card.slotRomRead(static_cast<uint8_t>(base | (reg & 0x0F)));
}

// AY command codes carried on VIA Port B bits 0..2, per the Sweet
// Microsystems Mockingboard A/C schematic (and AppleWin
// `Mockingboard.cpp:193`):
//   bit 0 = BC1
//   bit 1 = BDIR
//   bit 2 = /RESET (active low) — 1 = chip running
constexpr uint8_t kPbInactive = 0x04;        // {BC1=0, BDIR=0, /RESET=1}
constexpr uint8_t kPbWrite    = 0x06;        // {BC1=0, BDIR=1, /RESET=1}
constexpr uint8_t kPbLatch    = 0x07;        // {BC1=1, BDIR=1, /RESET=1}

// Drive the canonical 6522→AY bus sequence to set AY register `reg` to
// `value` on chip 0 or 1. Mirrors the AppleWin / WozTracker idiom.
void ayWrite(MockingboardCard& card, int chip, uint8_t reg, uint8_t v)
{
    // Configure DDRs once: PA all output, PB lower 3 bits output. (A
    // real driver does this once at init; we do it on every call here
    // so the test functions are self-contained.)
    writeVia(card, chip, 0x03, 0xFF);   // DDRA = $FF
    writeVia(card, chip, 0x02, 0x07);   // DDRB = $07 (PB0..PB2 output)

    // Latch register address.
    writeVia(card, chip, 0x01, reg);          // ORA = reg
    writeVia(card, chip, 0x00, kPbLatch);     // ORB = LATCH
    writeVia(card, chip, 0x00, kPbInactive);  // ORB = INACTIVE
    // Write data.
    writeVia(card, chip, 0x01, v);            // ORA = v
    writeVia(card, chip, 0x00, kPbWrite);     // ORB = WRITE
    writeVia(card, chip, 0x00, kPbInactive);  // ORB = INACTIVE
}

// ─── Test 1: address decoding ────────────────────────────────────────────
void testAddressDecode()
{
    MockingboardCard card(4);
    // Set DDRA = $FF on both VIAs so reads of ORA reflect the latch
    // (with DDR=0, input lines float high and the read is always $FF).
    card.slotRomWrite(0x03, 0xFF);     // VIA1 DDRA = $FF
    card.slotRomWrite(0x83, 0xFF);     // VIA2 DDRA = $FF
    // Write a sentinel to VIA1 ORA; VIA2 ORA must be unaffected.
    card.slotRomWrite(0x01, 0xAA);     // VIA1 ORA
    card.slotRomWrite(0x81, 0x55);     // VIA2 ORA
    assert(card.peekViaRegister(0, 0x01) == 0xAA);
    assert(card.peekViaRegister(1, 0x01) == 0x55);
    // Mirror behaviour: $Cn10 should also decode to VIA1 (low 4 bits =
    // reg, high bit alone selects chip).
    card.slotRomWrite(0x11, 0x33);
    assert(card.peekViaRegister(0, 0x01) == 0x33);
    // $Cn90 mirrors VIA2.
    card.slotRomWrite(0x91, 0x44);
    assert(card.peekViaRegister(1, 0x01) == 0x44);
}

// ─── Test 2: AY register write via VIA control bus ────────────────────────
void testAyRegisterWrite()
{
    MockingboardCard card(4);
    // Drive the standard sequence: AY chip 0, R0 (ch A tone period low) ← $5A.
    ayWrite(card, 0, /*reg=*/0, /*v=*/0x5A);
    assert(card.getAyRegister(0, 0) == 0x5A);

    // R7 (mixer) ← $38 (tone enabled on all 3 chans, noise off).
    ayWrite(card, 0, /*reg=*/7, /*v=*/0x38);
    const auto view = card.inspectAy(0);
    assert(view.seen[7] && view.cpu[7]==0x38 && view.count>=2);
    assert(view.events[view.head-1].reg==7);
    std::vector<uint8_t> before, after;
    card.appendSnapshotState(before);
    for (int i=0; i<10; ++i) (void)card.inspectAy(i&1);
    card.appendSnapshotState(after);
    assert(before==after);
    assert(card.getAyRegister(0, 7) == 0x38);

    // Different chip / different register.
    ayWrite(card, 1, /*reg=*/8, /*v=*/0x0F);     // chan A amplitude max
    assert(card.getAyRegister(1, 8) == 0x0F);

    // Verify the /RESET line zeros the AY: write ORB with PB2=0
    // (/RESET asserted) — a real driver typically pulses PB=$00
    // during init.
    writeVia(card, 0, 0x00, 0x00);    // ORB = 0 → PB2=0 → /RESET asserted
    assert(card.getAyRegister(0, 0) == 0);
    assert(card.getAyRegister(0, 7) == 0);
}

// ─── Test 2b: the AY's mask-programmed chip select (2026-09-17) ──────────
// The 8910's upper address nibble must be 0000: a $1x latch deselects the
// chip, the next data strobe is dropped, and the register latch is kept.
void testAyChipSelectNibble()
{
    MockingboardCard card(4);
    ayWrite(card, 0, /*reg=*/7, /*v=*/0x38);
    ayWrite(card, 0, /*reg=*/0x17, /*v=*/0x3F);   // high nibble 1: not us
    assert(card.getAyRegister(0, 7) == 0x38 && "a $17 latch reached R7");
    ayWrite(card, 0, /*reg=*/7, /*v=*/0x3E);      // selected again
    assert(card.getAyRegister(0, 7) == 0x3E);
}

// ─── Test 3: VIA T1 IRQ generation in continuous mode ────────────────────
void testT1IrqContinuous()
{
    MockingboardCard card(4);
    assert(!card.isIrqAsserted());

    // Set T1 latch to 100 cycles, ACR = $40 (T1 continuous, no PB7),
    // IER = $C0 (set bit 7 + bit 6 = enable T1).
    writeVia(card, 0, 0x06, 100);     // T1LL = 100
    writeVia(card, 0, 0x07, 0);       // T1LH = 0
    writeVia(card, 0, 0x0B, 0x40);    // ACR = continuous
    writeVia(card, 0, 0x05, 0);       // T1CH = 0 (also xfers latch → counter)
    writeVia(card, 0, 0x04, 100);     // T1CL = 100
    writeVia(card, 0, 0x07, 0);       // T1CH must be re-written to actually
    writeVia(card, 0, 0x05, 0);       // start (T1CH write transfers latch).
    writeVia(card, 0, 0x0E, 0xC0);    // IER = enable T1

    // Counter is now ~100. Walk past the underflow.
    card.advanceCycles(150);
    assert(card.isIrqAsserted());
    assert((card.peekViaRegister(0, 0x0D) & 0x40) != 0);  // IFR.T1 set

    // Reading T1CL must clear IFR.T1 and drop the IRQ line.
    (void)readVia(card, 0, 0x04);
    assert((card.peekViaRegister(0, 0x0D) & 0x40) == 0);
    assert(!card.isIrqAsserted());

    // In continuous mode the timer should fire again after another period.
    card.advanceCycles(200);
    assert(card.isIrqAsserted());
}

// A saved VIA timer outside what a 6522 can hold is refused before anything
// changes (bug hunt 2026-12-09): an SDK / libretro state with T1 = 0x80000000
// passed the byte round trip and made the next T1 read overflow.
void testSnapshotTimerBounds()
{
    MockingboardCard a(4);
    writeVia(a, 0, 0x06, 100); writeVia(a, 0, 0x07, 0);
    writeVia(a, 0, 0x05, 0);
    a.advanceCycles(40);
    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);
    MockingboardCard b(4);
    std::vector<uint8_t> before, after;
    b.appendSnapshotState(before);
    std::vector<uint8_t> bad = blob;
    bad[6 + 9] = 0x00; bad[6 + 10] = 0x00; bad[6 + 11] = 0x00; bad[6 + 12] = 0x80;
    b.loadSnapshotState(bad.data(), bad.size());
    b.appendSnapshotState(after);
    assert(after == before && "an out-of-range T1 is refused whole");
    bad = blob;
    bad[6 + 25 + 17] = 0xFF; bad[6 + 25 + 18] = 0xFF; bad[6 + 25 + 19] = 0x01;   // VIA 1's T2
    b.loadSnapshotState(bad.data(), bad.size());
    after.clear(); b.appendSnapshotState(after);
    assert(after == before && "an out-of-range T2 is refused whole");
    b.loadSnapshotState(blob.data(), blob.size());
    after.clear(); b.appendSnapshotState(after);
    assert(after == blob && "an in-range state loads");
}

// ─── Test 4: VIA T1 one-shot fires once and stays low ────────────────────
void testT1IrqOneShot()
{
    MockingboardCard card(4);
    writeVia(card, 0, 0x06, 50);      // T1LL = 50
    writeVia(card, 0, 0x07, 0);       // T1LH = 0
    writeVia(card, 0, 0x0B, 0x00);    // ACR = one-shot
    writeVia(card, 0, 0x05, 0);       // T1CH = 0 → load + start
    writeVia(card, 0, 0x0E, 0xC0);    // IER enable T1

    card.advanceCycles(80);
    assert(card.isIrqAsserted());
    // Clear the flag.
    (void)readVia(card, 0, 0x04);
    assert(!card.isIrqAsserted());
    // One-shot: even after another full period, no fire.
    card.advanceCycles(500);
    assert(!card.isIrqAsserted());
}

// ─── Test 5: AY tone synthesis is non-silent when configured ─────────────
void testAyAudioSynthesis()
{
    MockingboardCard card(4);
    card.setSampleRate(44100);
    card.setVolume(1.0f);
    card.setMuted(false);

    // Configure chip 0, channel A: period 0x100 (~250 Hz), max amplitude,
    // mixer enables tone A only (R7 = 0x3E → tone B/C off, all noise off,
    // tone A on). R7 active-low: bit 0 = 0 enables tone A.
    ayWrite(card, 0, 0,  0x00);    // R0 (period low)
    ayWrite(card, 0, 1,  0x01);    // R1 (period high, 12-bit period = 0x100)
    ayWrite(card, 0, 7,  0x3E);    // R7 mixer
    ayWrite(card, 0, 8,  0x0F);    // R8 channel A amplitude = 15

    // Pull a buffer of audio. Expect a non-silent square-ish waveform.
    constexpr int N = 4096;
    std::vector<float> buf(N);
    AudioSource* src = card.audioSource();
    assert(src);
    src->fillAudioBuffer(buf.data(), N);

    // RMS energy must be appreciably above zero. Silence would give 0.
    double sumSq = 0.0;
    float  vmin = +1e9f, vmax = -1e9f;
    for (float s : buf) {
        sumSq += static_cast<double>(s) * s;
        if (s < vmin) vmin = s;
        if (s > vmax) vmax = s;
    }
    const double rms = std::sqrt(sumSq / N);
    std::printf("  AY ch-A tone @ period $0100: rms=%.4f vmin=%.4f vmax=%.4f\n",
                rms, vmin, vmax);
    // Expect non-trivial energy. The exact value depends on the volume
    // table + the per-sample increment; at amp 15 with one channel
    // active the divide-by-6 in fillAudioBuffer normalises this to
    // ~0.16 mean amplitude.
    assert(rms > 0.05);
    // Mute silences the card — through a 5 ms FADE, not a cut (bug hunt
    // #19). Muting mid-note used to drop the output to zero between two
    // samples: a click at whatever amplitude the note was holding, and one
    // no per-source click counter could attribute. The cost is measured in
    // block RMS, which is blind to the square wave's own edges (they are
    // larger than kClickThreshold by design): the first 64 samples still
    // carry most of the note's energy, and the tail is exact silence.
    card.setMuted(true);
    src->fillAudioBuffer(buf.data(), N);
    double headSq = 0.0;
    for (int i = 0; i < 64; ++i) headSq += static_cast<double>(buf[i]) * buf[i];
    const double headRms = std::sqrt(headSq / 64);
    double tailSq = 0.0;
    for (int i = N / 2; i < N; ++i) tailSq += static_cast<double>(buf[i]) * buf[i];
    assert(tailSq == 0.0 && "the fade must reach exact silence");
    assert(headRms > 0.3 * rms && "a mute is a fade, not a cut");
}

// ─── Test 5b: envelope restarts on a same-value R13 write ────────────────
void testEnvelopeRetriggerOnSameShape()
{
    MockingboardCard card(4);
    card.setSampleRate(44100);
    card.setVolume(1.0f);
    card.setMuted(false);

    // Channel A amplitude = envelope mode (R8 bit4); disable tone+noise so
    // the channel emits only the envelope level. The Mockingboard output is
    // AC-coupled (DC blocked, like the real card's output cap), so a steady
    // level is inaudible — what shows up is the ramp TRANSIENT. Shape 0
    // (\___): ramp 15→0 once, then HOLD at 0. Fast period so the ramp
    // completes well inside one 4096-sample buffer.
    ayWrite(card, 0, 7,  0x3F);    // R7: all tone + noise disabled
    ayWrite(card, 0, 8,  0x10);    // R8: chan A use-envelope
    ayWrite(card, 0, 11, 0x01);    // R11: envelope period low
    ayWrite(card, 0, 12, 0x00);    // R12: envelope period high
    ayWrite(card, 0, 13, 0x00);    // R13: shape 0

    AudioSource* src = card.audioSource();
    constexpr int N = 4096;
    std::vector<float> buf(N);

    auto rms = [&](int from, int to) {
        double s = 0; for (int i = from; i < to; ++i) s += double(buf[i]) * buf[i];
        return std::sqrt(s / (to - from));
    };

    // Buffer 1: envelope ramps down (a transient) then holds at 0 (silence).
    src->fillAudioBuffer(buf.data(), N);
    const double buf1Head = rms(0, N / 4);
    assert(buf1Head > 0.002);            // initial ramp produced a transient
    assert(rms(3 * N / 4, N) < 0.0005);  // then held at 0 (DC → silence)

    // Re-write R13 with the SAME shape value. A real AY-3-8910 restarts the
    // envelope on ANY R13 write; the bug only restarted on a changed value
    // (so buffer 2 would stay held at 0).
    ayWrite(card, 0, 13, 0x00);

    // Buffer 2: the retrigger must reproduce the initial ramp transient.
    src->fillAudioBuffer(buf.data(), N);
    const double buf2Head = rms(0, N / 4);
    assert(buf2Head > 0.5 * buf1Head);   // retriggered (bug → ~0)

    std::printf("  ok: envelope retriggers on same-value R13 write\n");
}

// ─── Test 6: Reset clears VIA + AY state ─────────────────────────────────
void testReset()
{
    MockingboardCard card(4);
    ayWrite(card, 0, 8, 0x0F);
    assert(card.getAyRegister(0, 8) == 0x0F);

    writeVia(card, 0, 0x06, 100);
    writeVia(card, 0, 0x07, 0);
    writeVia(card, 0, 0x0B, 0x40);
    writeVia(card, 0, 0x05, 0);
    writeVia(card, 0, 0x0E, 0xC0);
    card.advanceCycles(200);
    assert(card.isIrqAsserted());

    card.onReset();
    assert(!card.isIrqAsserted());
    assert(card.getAyRegister(0, 8) == 0);
    assert(card.peekViaRegister(0, 0x0E) == 0x80);  // IER reads as ier|0x80
}

}  // namespace

// ─── Test 5c: AY tone counter produces the correct fundamental ──────────
void testAyToneFrequency()
{
    // Pins the AY tone COUNTER math touched by the float→integer refactor
    // (3f42efc; MAME parity ay8910.cpp:998-1015). A tone toggles every
    // `period` tone-ticks, the tick rate is CPU_CLOCK/8
    // (≈127.84 kHz), so the square-wave fundamental is
    // (CPU_CLOCK/8) / (2*period). Render an audible period and measure the
    // fundamental by counting upward mean-crossings — a broken counter (wrong
    // divisor, drift, off-by-one) shifts the frequency well outside tolerance.
    MockingboardCard card(4);
    card.setSampleRate(44100);
    card.setVolume(1.0f);
    card.setMuted(false);

    constexpr int period = 64;                  // 12-bit R0/R1 period
    ayWrite(card, 0, 0, period & 0xFF);         // R0 period low
    ayWrite(card, 0, 1, (period >> 8) & 0x0F);  // R1 period high
    ayWrite(card, 0, 7, 0x3E);                  // R7 mixer: tone A only
    ayWrite(card, 0, 8, 0x0F);                  // R8 chan-A amplitude = 15

    constexpr int N = 16384;
    std::vector<float> buf(N);
    AudioSource* src = card.audioSource();
    assert(src);
    src->fillAudioBuffer(buf.data(), N);

    double mean = 0.0;
    for (float s : buf) mean += s;
    mean /= N;
    int cycles = 0;                             // one upward mean-crossing per period
    for (int i = 1; i < N; ++i)
        if (buf[i - 1] <= mean && buf[i] > mean) ++cycles;

    const double sr       = 44100.0;
    const double measured = cycles * sr / N;
    // Tone tick rate = POM2_CPU_CLOCK_HZ(1022727)/8; fundamental = /(2*period).
    const double expected = (1022727.0 / 8.0) / (2.0 * period);   // ≈ 998.8 Hz
    std::printf("  AY tone period %d: measured=%.1f Hz expected=%.1f Hz (%d cyc)\n",
                period, measured, expected, cycles);
    assert(measured > expected * 0.94 && measured < expected * 1.06);
}

// Sound II variant — SSI263 at $Cn40..$Cn4F, A/!R wired to VIA1.CA1.
//
// Pins:
//   (1) AC variant has no SSI263 (snapshotSsi263 → false).
//   (2) SoundII variant has SSI263 + snapshotSsi263 succeeds.
//   (3) Writes to $40..$44 reach the SSI263 (verify via the snapshot
//       after a phoneme write).
//   (4) Writes to $50+ still hit VIA1 (mirror-decode unchanged for
//       the rest of the slot ROM page).
//   (5) After a phoneme runs to completion via advanceCycles, VIA1's
//       IFR.CA1 latches (PCR.0 = 0 default = negative-edge active,
//       matching the SSI263 A/!R-inverted-into-CA1 wiring).
//   (6) Slot IRQ asserts once the host enables IER.CA1.
void testSoundIIVariantSSI263()
{
    // AC variant: no SSI263.
    {
        MockingboardCard ac(4);
        assert(ac.getVariant() == MockingboardCard::Variant::AC);
        assert(!ac.hasSsi263());
        MockingboardCard::Ssi263Snap snap;
        assert(!ac.snapshotSsi263(&snap));
    }

    // Sound II variant: SSI263 present at $40..$44.
    MockingboardCard mb(4, MockingboardCard::Variant::SoundII);
    assert(mb.getVariant() == MockingboardCard::Variant::SoundII);
    assert(mb.hasSsi263());

    // SSI263 register decode: write $03 (CTTRAMP) with CTL=0, amp=15,
    // then $00 (DURPHON) to start a phoneme. The snapshot must reflect.
    mb.slotRomWrite(0x43, 0x0F);          // CTTRAMP: CTL=0, amp=15
    mb.slotRomWrite(0x42, 0xF0);          // RATEINF: rate=15 (fast)
    mb.slotRomWrite(0x40, 0xC1);          // DURPHON: mode=11, phon=1
    MockingboardCard::Ssi263Snap snap;
    assert(mb.snapshotSsi263(&snap));
    assert(snap.regs[0] == 0xC1);
    assert(snap.regs[2] == 0xF0);
    assert(snap.regs[3] == 0x0F);
    assert(snap.currentPhoneme == 1);
    assert(!snap.powerDown);
    assert(snap.phonemeRemainingCycles > 0);
    assert(snap.phonemeWriteCount == 1);

    // A VIA1 mirror with A6 CLEAR is the VIA alone ($10-$3F; low4 = 0 →
    // ORB). Anything with A6 set is also the speech chip — see below.
    mb.slotRomWrite(0x12, 0xFF);          // VIA1 DDRB = $FF
    mb.slotRomWrite(0x10, 0xA5);          // VIA1 ORB = $A5 (via mirror)
    // ORB readback observes the latched output.
    assert(mb.peekViaRegister(0, 0x00) == 0xA5);

    // The speech chip select is ONE ADDRESS BIT, A6 (AppleWin: "SSI263 at
    // $Cn4x-Cn7x, $CnCx-CnFx"), and the write also lands in the VIA the
    // address selects — $CnC3 is speech register 3 AND VIA2's DDRA.
    mb.slotRomWrite(0xC3, 0x0E);          // CTTRAMP through the $CnCx window
    assert(mb.snapshotSsi263(&snap) && snap.regs[3] == 0x0E);
    assert(mb.peekViaRegister(1, 0x03) == 0x0E && "…and VIA2's DDRA too");

    // After advanceCycles past the phoneme duration, A/!R fires and
    // latches IFR.CA1 in the SECOND 6522 — AppleWin: "SSI263's IRQ (A/!R)
    // is routed via the 2nd 6522's CA1 input (at $Cn80)", its code handing
    // the primary chip to sub-unit 1 ("2nd 6522 is used for 1st speech
    // chip"). POM2 latched it in VIA1 until 2026-09-12, so a stock driver
    // enabling IER.CA1 at $Cn8E and servicing $Cn8D never saw the
    // phoneme-done interrupt. (PCR.0 = 0 at reset = negative-edge active.)
    // IER.CA1 stays disabled so the slot IRQ is still released.
    mb.slotRomWrite(0x40, 0xC1);                           // restart the phoneme
    mb.snapshotSsi263(&snap);
    mb.advanceCycles(snap.phonemeRemainingCycles + 100);
    assert((mb.peekViaRegister(1, 0x0D) & 0x02) != 0);     // VIA2 IFR.CA1 set
    assert((mb.peekViaRegister(0, 0x0D) & 0x02) == 0 &&
           "the phoneme-done edge must not land in VIA1");
    assert(!mb.isIrqAsserted());

    // Enable IER.CA1 on VIA2 (write $82 = "set" bit 7 + CA1 bit 1). Drive
    // another phoneme so a fresh A/!R edge fires and the slot IRQ
    // line goes high.
    mb.slotRomWrite(0x8D, 0xFF);                           // clear all IFR bits
    mb.slotRomWrite(0x8E, 0x82);                           // IER set CA1
    mb.slotRomWrite(0x40, 0xC2);                           // restart phoneme
    mb.snapshotSsi263(&snap);
    mb.advanceCycles(snap.phonemeRemainingCycles + 100);
    assert(mb.isIrqAsserted());

    std::printf("Sound II variant ...... OK\n");
}

// Sound II SSI263 audio render — the card's AudioSrc must mix
// Ssi263::fillAudio() into its output (same pattern as
// EchoPlusCard::AudioSrc). Pre-fix, fillAudioBuffer synthesised only the
// two AYs and Sound II speech was silent despite the register/IRQ
// emulation being complete and the phoneme PCM blob being linked in.
void testSoundIISpeechAudio()
{
    MockingboardCard mb(4, MockingboardCard::Variant::SoundII);
    mb.setSampleRate(44100);
    mb.setVolume(1.0f);
    mb.setMuted(false);
    mb.slotRomWrite(0x44, 0x80);          // leave power-on filter silence

    // Trigger a phoneme: power up with amp=15, slow rate, phoneme $05.
    mb.slotRomWrite(0x43, 0x0F);          // CTTRAMP: CTL=0, amp=15
    mb.slotRomWrite(0x42, 0x00);          // RATEINF: rate=0 (slow)
    mb.slotRomWrite(0x40, 0x80 | 0x05);   // DURPHON: mode=10, phoneme $05

    constexpr int N = 4096;
    std::vector<float> buf(N, 0.0f);
    AudioSource* src = mb.audioSource();
    assert(src);
    src->fillAudioBuffer(buf.data(), N);

    double sumSq = 0.0;
    for (float s : buf) sumSq += static_cast<double>(s) * s;
    const double rms = std::sqrt(sumSq / N);
    std::printf("  Sound II speech rms=%.4f (AYs silent, SSI263 speaking)\n",
                rms);
    assert(rms > 0.005 &&
           "Sound II AudioSrc must mix SSI263 speech into its output");

    // Mute still silences everything, speech included — through the same
    // 5 ms fade as the PSG side (bug hunt #19), so the tail is exact
    // silence and the head still carries the utterance.
    mb.setMuted(true);
    src->fillAudioBuffer(buf.data(), N);
    double headSq = 0.0;
    for (int i = 0; i < 64; ++i) headSq += static_cast<double>(buf[i]) * buf[i];
    double tailSq = 0.0;
    for (int i = N / 2; i < N; ++i) tailSq += static_cast<double>(buf[i]) * buf[i];
    assert(tailSq == 0.0 && "the fade must reach exact silence");
    assert(std::sqrt(headSq / 64) > 0.3 * rms && "a mute is a fade, not a cut");

    // Control: the same writes on a vanilla AC card (no SSI263) keep the
    // output silent — the $40-$4F window is VIA territory there and no AY
    // strobe sequence ran.
    MockingboardCard ac(4, MockingboardCard::Variant::AC);
    ac.setSampleRate(44100);
    ac.setVolume(1.0f);
    ac.setMuted(false);
    ac.slotRomWrite(0x43, 0x0F);
    ac.slotRomWrite(0x42, 0x00);
    ac.slotRomWrite(0x40, 0x80 | 0x05);
    std::fill(buf.begin(), buf.end(), 1.0f);
    ac.audioSource()->fillAudioBuffer(buf.data(), N);
    sumSq = 0.0;
    for (float s : buf) sumSq += static_cast<double>(s) * s;
    assert(sumSq == 0.0);
}

// ─── AY data bus = port-A PINS, not the output latch ─────────────────────
//
// A port-A bit whose DDRA says "input" is undriven; the pull-ups take it
// HIGH. MAME's `via6522_device::output_pa()` hands its PA handler
// `(m_out_a & m_ddr_a) | ~m_ddr_a`, and `a2bus_ayboard_device` gives the
// chip exactly that byte. POM2 built the bus as `portAOut & ddrA`, so every
// undriven bit reached the AY as 0.
//
// The sequence below is the one that makes the difference visible: latch a
// register address with DDRA = $FF, then RELEASE port A (DDRA = $00 — what a
// driver does to read the chip back) and strobe. Pre-fix the card delivered
// $00; a 6522 delivers $FF.
void testAyBusUndrivenBitsFloatHigh()
{
    MockingboardCard card(4);
    writeVia(card, 0, 0x03, 0xFF);            // DDRA = $FF (all output)
    writeVia(card, 0, 0x02, 0x07);            // DDRB = PB0..PB2 out
    writeVia(card, 0, 0x01, 0x07);            // ORA = AY register 7 (mixer)
    writeVia(card, 0, 0x00, kPbLatch);
    writeVia(card, 0, 0x00, kPbInactive);

    // Release port A, then WRITE. The AY must see $FF on the bus.
    writeVia(card, 0, 0x03, 0x00);            // DDRA = $00 (all input)
    writeVia(card, 0, 0x00, kPbWrite);
    writeVia(card, 0, 0x00, kPbInactive);

    const uint8_t r7 = card.getAyRegister(0, 7);
    if (r7 != 0xFF) {
        std::fprintf(stderr,
            "AY bus: undriven port-A bits delivered $%02X, expected $FF "
            "(MAME output_pa = (out & ddr) | ~ddr)\n", r7);
        std::abort();
    }

    // Partially-driven port A: DDRA = $0F drives the low nibble from the
    // ORA latch and floats the high nibble high, so the byte on the bus is
    // $F_ where the latch says $0_.
    MockingboardCard mixed(4);
    writeVia(mixed, 0, 0x02, 0x07);
    writeVia(mixed, 0, 0x03, 0xFF);           // DDRA = all output
    writeVia(mixed, 0, 0x01, 0x07);           // latch AY register 7
    writeVia(mixed, 0, 0x00, kPbLatch);
    writeVia(mixed, 0, 0x00, kPbInactive);
    writeVia(mixed, 0, 0x03, 0x0F);           // DDRA = low nibble only
    writeVia(mixed, 0, 0x01, 0x0A);           // latch holds $0A
    writeVia(mixed, 0, 0x00, kPbWrite);       // bus = $FA (pre-fix: $0A)
    writeVia(mixed, 0, 0x00, kPbInactive);
    assert(mixed.getAyRegister(0, 7) == 0xFA);
}

// ─── Undriven PB2 (/RESET) floats HIGH ───────────────────────────────────
//
// The port-A twin of this lives in testAyBusUndrivenBitsFloatHigh; port B
// was still composed as `portBOut & ddrB`, and PB2 is the AY's /RESET. A
// driver that drives only BC1+BDIR (DDRB = $03) and leaves /RESET to the
// board's pull-up therefore reset the chip on EVERY strobe: no register
// store ever landed and the card was silent for the session. MAME's
// `output_pb()` = `(m_out_b & m_ddr_b) | ~m_ddr_b`.
void testUndrivenResetPinFloatsHigh()
{
    MockingboardCard card(4);
    writeVia(card, 0, 0x03, 0xFF);            // DDRA = $FF
    writeVia(card, 0, 0x02, 0x03);            // DDRB = $03: BC1 + BDIR only
    writeVia(card, 0, 0x01, 0x08);            // ORA = reg 8 (channel A volume)
    writeVia(card, 0, 0x00, kPbLatch & 0x03); // LATCH (PB2 undriven)
    writeVia(card, 0, 0x00, 0x00);            // INACTIVE
    writeVia(card, 0, 0x01, 0x0F);            // ORA = $0F
    writeVia(card, 0, 0x00, kPbWrite & 0x03); // WRITE
    writeVia(card, 0, 0x00, 0x00);            // INACTIVE
    assert(card.getAyRegister(0, 8) == 0x0F &&
           "undriven /RESET must float high, not wipe the AY on every strobe");
    assert(card.getAyWriteCount(0) == 1);
}

// AppleWin SetSpeechIRQ gates VIA2.CA1 on SSI enableInts, independently
// of the pollable D7 status. With SSI IRQ enabled, IER alone decides
// whether the VIA request becomes a CPU IRQ (or is polled through IFR).
void testSsiModeGatesCa1()
{
    MockingboardCard mb(4, MockingboardCard::Variant::SoundII);
    mb.slotRomWrite(0x40, 0x05);              // request IRQ-disabled mode
    mb.slotRomWrite(0x43, 0x0F);              // CTTRAMP: CTL=0, amp=15
    mb.slotRomWrite(0x42, 0xF0);              // RATEINF: rate=15 (fast)
    mb.slotRomWrite(0x40, 0x05);              // start fresh phoneme
    mb.slotRomWrite(0x8E, 0x82);              // VIA2 IER.CA1 enabled
    MockingboardCard::Ssi263Snap snap;
    assert(mb.snapshotSsi263(&snap));
    mb.advanceCycles(snap.phonemeRemainingCycles);
    assert(mb.snapshotSsi263(&snap));
    assert(snap.aRequest && !snap.irqEnabled);
    assert((mb.peekViaRegister(1, 0x0D) & 0x02) == 0);
    assert(!mb.isIrqAsserted());

    mb.slotRomWrite(0x43, 0x8F);
    mb.slotRomWrite(0x40, 0xC5);
    mb.slotRomWrite(0x43, 0x0F);              // latch IRQ-enabled mode
    assert(mb.snapshotSsi263(&snap));
    mb.advanceCycles(snap.phonemeRemainingCycles);
    assert((mb.peekViaRegister(1, 0x0D) & 0x02) != 0);
    assert(mb.isIrqAsserted());
    // Clearing VIA IFR alone cannot acknowledge the SSI's held request.
    mb.slotRomWrite(0x8D, 0x02);
    assert(!mb.isIrqAsserted());
    assert(mb.snapshotSsi263(&snap));
    mb.advanceCycles(snap.phonemeRemainingCycles);
    assert(!mb.isIrqAsserted());
    // Acknowledge SSI through INFLECT, then the next repeat requests again.
    mb.slotRomWrite(0x41, 0x00);
    assert(mb.snapshotSsi263(&snap));
    mb.advanceCycles(snap.phonemeRemainingCycles);
    assert(mb.isIrqAsserted());
}

// An accelerator speeds the 6502, not the slot bus's phase 0. The AYs'
// pin-22 CLOCK and the two 6522s run from phase 0 (MAME clocks both from
// the a2bus), so a TransWarp at 3.5x must leave the pitch and the VIA
// timer's REAL-TIME period alone. Before the fix `applyAcceleratorClock`'s
// `setCpuClock(3.5x)` re-clocked both: every note 3.5x sharp, T1-paced
// music 3.5x fast. `setStandardClock` is the phase-0 clock the controller
// hands every card; `setCpuClock` still drives the replay cursor and the
// SSI263's phoneme countdown (a real-time length, counted in CPU cycles).
double measureAyToneHz(double cpuHz, double standardHz)
{
    MockingboardCard card(4);
    card.setSampleRate(44100);
    card.setVolume(1.0f);
    card.setMuted(false);
    card.setStandardClock(standardHz);
    card.setCpuClock(cpuHz);
    constexpr int period = 100;
    ayWrite(card, 0, 0, period & 0xFF);
    ayWrite(card, 0, 1, (period >> 8) & 0x0F);
    ayWrite(card, 0, 7, 0x3E);                  // tone A only
    ayWrite(card, 0, 8, 0x0F);
    constexpr int N = 16384;
    std::vector<float> buf(N);
    card.audioSource()->fillAudioBuffer(buf.data(), N);
    double mean = 0.0;
    for (float s : buf) mean += s;
    mean /= N;
    int crossings = 0;
    for (int i = 1; i < N; ++i)
        if (buf[i - 1] <= mean && buf[i] > mean) ++crossings;
    return crossings * 44100.0 / N;
}

void testAcceleratorKeepsBusClock()
{
    const double base = 1022727.0;
    const double accel = base * 3.5;            // TransWarp

    // (1) AY pitch follows phase 0, not the accelerated CPU clock.
    const double stock  = measureAyToneHz(base, base);
    const double tw     = measureAyToneHz(accel, base);
    const double doubled = measureAyToneHz(base, base * 2.0);
    std::printf("  AY tone period 100: %.1f Hz stock, %.1f Hz under 3.5x, "
                "%.1f Hz with a 2x bus clock\n", stock, tw, doubled);
    assert(stock > 600.0 && stock < 680.0);     // 1022727/8/200 = 639 Hz
    assert(std::fabs(tw / stock - 1.0) < 0.03 &&
           "an accelerator must not raise the AY pitch");
    assert(doubled / stock > 1.9 && doubled / stock < 2.1 &&
           "the AY clock must follow setStandardClock (PAL retune)");

    // (2) VIA T1: 3500 accelerated CPU cycles are 1000 phase-0 ticks —
    // in odd-sized slices, so the fractional carry is what gets it exact.
    auto t1 = [](MockingboardCard& c) -> uint16_t {
        return static_cast<uint16_t>(c.peekViaRegister(0, 0x04) |
                                     (c.peekViaRegister(0, 0x05) << 8));
    };
    MockingboardCard card(4);
    card.setStandardClock(base);
    card.setCpuClock(accel);
    writeVia(card, 0, 0x06, 0x00);              // T1LL
    writeVia(card, 0, 0x07, 0x20);              // T1LH -> latch $2000
    writeVia(card, 0, 0x0B, 0x40);              // ACR = continuous
    writeVia(card, 0, 0x05, 0x20);              // T1CH: load + arm
    const uint16_t before = t1(card);
    for (int i = 0; i < 500; ++i) card.advanceCycles(7);   // 3500 CPU cycles
    const int elapsed = before - t1(card);
    std::printf("  VIA T1 under 3.5x: %d ticks over 3500 CPU cycles\n", elapsed);
    assert(elapsed == 1000);

    // Without an accelerator the VIA stays one tick per CPU cycle.
    MockingboardCard plain(4);
    plain.setStandardClock(base);
    plain.setCpuClock(base);
    writeVia(plain, 0, 0x06, 0x00);
    writeVia(plain, 0, 0x07, 0x20);
    writeVia(plain, 0, 0x0B, 0x40);
    writeVia(plain, 0, 0x05, 0x20);
    const uint16_t plainBefore = t1(plain);
    plain.advanceCycles(3500);
    assert(plainBefore - t1(plain) == 3500);

    // (3) SSI263 phoneme: the same milliseconds, so 3.5x the CPU cycles.
    auto phonemeCycles = [](double cpuHz) {
        MockingboardCard mb(4, MockingboardCard::Variant::SoundII);
        mb.setStandardClock(1022727.0);
        mb.setCpuClock(cpuHz);
        mb.slotRomWrite(0x43, 0x0F);            // CTTRAMP: CTL=0, amp=15
        mb.slotRomWrite(0x42, 0x00);            // RATEINF: rate 0 (slow)
        mb.slotRomWrite(0x40, 0x01);            // DURPHON: mode 00, phon 1
        MockingboardCard::Ssi263Snap snap;
        assert(mb.snapshotSsi263(&snap));
        return snap.phonemeRemainingCycles;
    };
    const int ssiStock = phonemeCycles(base);
    const int ssiTw    = phonemeCycles(accel);
    std::printf("  SSI263 phoneme: %d CPU cycles stock, %d under 3.5x\n",
                ssiStock, ssiTw);
    assert(ssiStock > 0);
    assert(std::fabs(static_cast<double>(ssiTw) / ssiStock - 3.5) < 0.01);
}

void testSoundI()
{
    MockingboardCard mb(4,MockingboardCard::Variant::SoundI);
    const char* rom = std::getenv("POM2_TEST_SC01A");
    if (rom) assert(mb.loadSc01a(rom));
    mb.slotRomWrite(2,255);
    mb.slotRomWrite(12,0xb0); // pulse CB2, rising CB1
    mb.slotRomWrite(14,0x90);
    mb.slotRomWrite(0,0);
    // Chip clocks, on the chip's own 720 kHz (Sc01a.h).
    const int duration=int(std::ceil((rom ? 44426 : 73)*double(POM2_CPU_CLOCK_HZ)/720000));
    mb.advanceCycles(duration-1);
    assert(!(mb.slotRomRead(13)&0x10));
    mb.advanceCycles(1);
    assert((mb.slotRomRead(13)&0x90)==0x90);
    mb.slotRomRead(0);
    assert(!(mb.slotRomRead(13)&0x10));
    if (rom) {
        float samples[2048]{};
        mb.audioSource()->fillAudioBuffer(samples,2048);
        double energy=0;
        for (auto sample : samples) energy+=sample*sample;
        assert(energy>1e-8 && std::isfinite(energy));
    }
}

// The SC-01A's noise is high-passed before the vocal tract ([B] US 4,433,210);
// the circuit's peak is at 2858 Hz, 0.385. MAME's coefficients gave a flat one.
void testNoiseShaper()
{
    pom2::Sc01a chip;
    const double peak = chip.noiseShaperGain(2858);
    assert(std::fabs(peak - 0.385) < 0.01);
    assert(chip.noiseShaperGain(300) < peak / 4 && chip.noiseShaperGain(10000) < peak / 2);
}

// CB2 handshake mode (PCR 7-5 = 100): CB2 stays low until the phone ends, so a
// store meanwhile makes no strobe ([B] W65C22 § 2.4). In pulse mode (101) every
// store strobes, and the phone starts again.
void testSoundIHandshake()
{
    const char* rom = std::getenv("POM2_TEST_SC01A");
    const auto ended = [](MockingboardCard& mb) { return (mb.slotRomRead(13) & 0x10) != 0; };
    const auto length = [&](uint8_t pcr, long again, long& after) {
        MockingboardCard mb(4, MockingboardCard::Variant::SoundI);
        if (rom) assert(mb.loadSc01a(rom));
        mb.slotRomWrite(2, 255);
        mb.slotRomWrite(12, pcr);
        mb.slotRomWrite(0, 0);
        long cycles = 0;
        while (!ended(mb) && cycles < 1000000) {
            mb.advanceCycles(1);
            if (++cycles == again) mb.slotRomWrite(0, 0);
        }
        mb.slotRomWrite(0, 0);                   // the phone is over: this one strobes
        assert(!ended(mb));
        for (after = 0; !ended(mb) && after < 1000000; ++after) mb.advanceCycles(1);
        return cycles;
    };
    long next = 0;
    const long phone = length(0x90, 0, next);
    assert(phone > 60 && phone < 1000000 && std::labs(next - phone) <= 2);
    // A store at every moment of the phone (its last clock alone can restart it
    // without the ROM, whose phones last one clock after the strobe's 72).
    long longest = 0;
    for (long at = 1; at < phone; at += phone < 1000 ? 1 : phone / 10) {
        assert(length(0x90, at, next) == phone && std::labs(next - phone) <= 2);
        longest = std::max(longest, length(0xb0, at, next));
    }
    assert(longest > phone * 3 / 2);
}

// The SC-01A's phoneme length is machine time: the same on an NTSC and a PAL
// bus and under an accelerator. [B] Votrax data sheet p. 3 Table 1: EH3 59 ms.
void testSoundIOwnClock()
{
    const char* rom = std::getenv("POM2_TEST_SC01A");
    for (double bus : {1022727.0, 1015625.0})
        for (double accel : {1.0, 3.5}) {
            MockingboardCard mb(4,MockingboardCard::Variant::SoundI);
            if (rom) assert(mb.loadSc01a(rom));
            mb.setStandardClock(bus);
            mb.setCpuClock(bus*accel);
            mb.slotRomWrite(2,255);
            mb.slotRomWrite(12,0xb0);
            mb.slotRomWrite(0,0);
            long cycles=0;
            while (!(mb.slotRomRead(13)&0x10) && cycles<1000000) { mb.advanceCycles(1); ++cycles; }
            const double want=(rom ? 44426 : 73)/720000.0, got=cycles/(bus*accel);
            std::printf("  SC-01A, bus %.0f x%.1f: %.3f ms (want %.3f)\n",bus,accel,got*1e3,want*1e3);
            assert(std::fabs(got-want)<3.0/bus);
        }
}

// [B] Votrax SC-01 data sheet (1980) p. 3 Table 1 (page image): the printed
// duration in ms of phones $00-$3F. The largest gap measured is 6.0 ms (AW).
void testSc01aDurationTable()
{
    const char* env = std::getenv("POM2_TEST_SC01A");
    const std::string found = env ? env : pom2::findResource("roms/sc01a.bin");
    if (found.empty()) { std::printf("  SC-01A duration table: skipped, no roms/sc01a.bin\n"); return; }
    const char* rom = found.c_str();
    static constexpr int kMs[64] = {
         59, 71,121, 47, 47, 71,103, 90, 71, 55, 80,121,103, 80, 71, 71,
         71,121, 71,146,121,146,103,185,103, 80, 47, 71, 71,103, 55, 90,
        185, 65, 80, 47,250,103,185,185,185,103, 71, 90,185, 80,185,103,
         90, 71,103,185, 80,121, 59, 90, 80, 71,146,185,121,250,185, 47};
    pom2::Sc01a chip;
    assert(chip.load(rom));
    for (int phone = 0; phone < 64; ++phone) {
        chip.reset();
        chip.write(uint8_t(phone));
        while (chip.advancingCommit()) chip.advance(1);
        assert(std::fabs(chip.remaining / 720.0 - kMs[phone]) < 7.0);
    }
}

// Ctrl-Reset leaves the phone going; removing power does not.
void testSoundIReset()
{
    MockingboardCard mb(4,MockingboardCard::Variant::SoundI);
    const auto phone=[&] {
        std::vector<uint8_t> s;
        mb.appendSnapshotState(s);
        return int(s.at(6+2*pom2::Via6522::kSnapshotBytes+2*pom2::Ay3_8910::kSnapshotBytes));
    };
    mb.slotRomWrite(2,255);
    mb.slotRomWrite(12,0xb0);
    mb.slotRomWrite(0,0x24);
    mb.advanceCycles(1000);
    mb.onReset();
    assert(phone()==0x24);
    mb.onPowerCycle();
    assert(phone()==63);
}

// One AY-3-8910, on the second 6522; the first 6522's port A floats high.
void testSoundIOneAy()
{
    MockingboardCard mb(4,MockingboardCard::Variant::SoundI);
    const auto r7=[&](MockingboardCard& card,int via) {
        const auto w=[&](int reg,int v) { card.slotRomWrite(uint8_t(via+reg),uint8_t(v)); };
        w(3,255); w(2,255); w(0,4); w(1,7); w(0,7); w(0,4); w(1,0xFE); w(0,6); w(0,4);
        w(3,0); w(0,5);
        const int v=card.slotRomRead(uint8_t(via+1));
        w(0,4);
        return v;
    };
    assert(r7(mb,0)==0xFF);
    assert(r7(mb,0x80)==0xFE);           // an 8913 would read $3E
    assert(mb.getAyCommandCount(0,3)==0);

    // A 1.3.3 blob: six bytes of speech state, registers in the first AY.
    std::vector<uint8_t> blob, back;
    MockingboardCard two(4);
    r7(two,0); r7(two,0x80);
    two.appendSnapshotState(blob);
    blob[4]=3;
    const size_t ay0=6+2*pom2::Via6522::kSnapshotBytes, sc=ay0+2*pom2::Ay3_8910::kSnapshotBytes;
    blob[ay0]=0x40; blob[ay0+8]=15;      // a full-level tone on it
    for (int b : {0x24,0,0x00,0x10,0,0}) blob.push_back(uint8_t(b));
    mb.loadSnapshotState(blob.data(),blob.size());
    mb.appendSnapshotState(back);
    assert(back==blob);                  // a session requires it, byte for byte
    assert(back[ay0+7]==0xFE && back[sc]==0x24);
    float quiet[512];
    mb.audioSource()->fillAudioBuffer(quiet,512);
    for (float v : quiet) assert(v==0.0f);   // that first AY is not heard
    // And with a remainder: the next blob restores to itself.
    mb.advanceCycles(101);
    back.clear(); mb.appendSnapshotState(back);
    assert(back.size()==blob.size()+4);
    MockingboardCard other(4,MockingboardCard::Variant::SoundI);
    other.loadSnapshotState(back.data(),back.size());
    std::vector<uint8_t> again; other.appendSnapshotState(again);
    assert(again==back);
}

// [B] SC-01 data sheet p. 4: I1/I2 set the pitch at once. ORB written with no
// CB2 strobe must change the voice, and only its pitch bits may.
void testSoundIInflectionNeedsNoStrobe()
{
    const char* env = std::getenv("POM2_TEST_SC01A");
    const std::string rom = env ? env : pom2::findResource("roms/sc01a.bin");
    if (rom.empty()) { std::printf("  SC-01A inflection: skipped, no roms/sc01a.bin\n"); return; }
    auto speak = [&](int orb) {
        MockingboardCard mb(4,MockingboardCard::Variant::SoundI);
        assert(mb.loadSc01a(rom));
        mb.slotRomWrite(2,255);
        mb.slotRomWrite(12,0xb0);
        mb.slotRomWrite(0,0x24);               // AH, inflection 0
        mb.advanceCycles(2000);
        mb.slotRomWrite(12,0x00);              // CB2 is an input: no strobe
        if (orb >= 0) mb.slotRomWrite(0,uint8_t(orb));
        mb.advanceCycles(100000);
        std::vector<float> out(4096);
        mb.audioSource()->fillAudioBuffer(out.data(),int(out.size()));
        return out;
    };
    const auto still = speak(-1);
    assert(speak(0x03) == still);              // P0-P5 wait for a strobe
    assert(speak(0xE4) != still);              // I1/I2 do not
}

int main()
{
    testSoundI();
    testSoundIInflectionNeedsNoStrobe();
    testSoundIOwnClock();
    testSc01aDurationTable();
    testSoundIReset();
    testNoiseShaper();          std::printf("SC-01A, noise shaping filter .......... OK\n");
    testSoundIHandshake();      std::printf("Sound/Speech I, handshake mode ........ OK\n");
    testSoundIOneAy();          std::printf("Sound/Speech I ........ OK\n");
    testAddressDecode();        std::printf("address decode ........ OK\n");
    testSnapshotTimerBounds();  std::printf("snapshot timer bounds . OK\n");
    testAcceleratorKeepsBusClock();
                                std::printf("accelerator vs phase 0  OK\n");
    testUndrivenResetPinFloatsHigh();
                                std::printf("PB2 /RESET floats high  OK\n");
    testSsiModeGatesCa1();        std::printf("SSI IRQ mode -> CA1 ... OK\n");
    testAyBusUndrivenBitsFloatHigh();
                                std::printf("AY bus float-high ..... OK\n");
    testAyRegisterWrite();      std::printf("AY register write ..... OK\n");
    testAyChipSelectNibble();   std::printf("AY chip-select nibble .. OK\n");
    testT1IrqContinuous();      std::printf("T1 IRQ continuous ..... OK\n");
    testT1IrqOneShot();         std::printf("T1 IRQ one-shot ....... OK\n");
    testAyAudioSynthesis();     std::printf("AY audio synthesis .... OK\n");
    testAyToneFrequency();      std::printf("AY tone frequency ..... OK\n");
    testEnvelopeRetriggerOnSameShape();
                                std::printf("envelope retrigger .... OK\n");
    testReset();                std::printf("reset ................. OK\n");
    testSoundIIVariantSSI263();
    testSoundIISpeechAudio();   std::printf("Sound II speech audio . OK\n");
    std::printf("Mockingboard smoke test passed.\n");
    return 0;
}
