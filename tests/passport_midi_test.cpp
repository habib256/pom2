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

// passport_midi — the Passport MIDI card and its host side, against the
// numbers their sources print:
//   * MC6840 ([B] Motorola data sheet): N+1 clocks to a 16-bit Time Out,
//     Figure 10's dual 8-bit example (L = 4, M = 3 -> 20 clocks), the ÷8
//     prescaler, the RS-RT flag rule, CR10 and CRX4;
//   * MC6850 ([B] data sheet): the double-buffered transmitter — TDRE back
//     at once, the next character one frame later — and the word formats;
//   * the card on a real bus under a real 6502 (decode, the OR'd IRQ that
//     MAME's a2midi drops, three bytes 320 ticks apart);
//   * the MIDI 1.0 stream rules (running status, real-time inside a
//     message, SysEx) and the Standard MIDI File bytes, exact.

#include "TestTempPath.h"
#include "M6502.h"
#include "Mc6840Ptm.h"
#include "Mc6850Acia.h"
#include "Memory.h"
#include "MidiFileWriter.h"
#include "MidiMessageAssembler.h"
#include "MidiOutputCoordinator.h"
#include "PassportMidiCard.h"
#include "SlotBus.h"
#include "SlotCardFactory.h"
#include "SlotConfigurationCoordinator.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

using pom2::Mc6840Ptm;
using pom2::Mc6850Acia;

namespace {

// Timer 1 programmed through the register map, as a driver does it:
// CR2 bit 0 to reach CR1, the MSB buffer, the LSB with the latch write,
// then CR1 (which releases the CR10 hold).
void programT1(Mc6840Ptm& p, uint16_t latch, uint8_t cr1)
{
    p.write(1, 0x01);                 // CR2: CR20 = 1, RS0 writes CR1
    p.write(2, uint8_t(latch >> 8));  // MSB buffer
    p.write(3, uint8_t(latch));       // timer 1 latches
    p.write(0, cr1);                  // CR1
}

// [B] Motorola MC6840 DS9802R3 pp. 7–10, 12 and Table 8 (PDF 11).
void testPtmTransfers()
{
    Mc6840Ptm p;
    // The three MSB addresses all feed one write buffer. Odd writes
    // choose the destination. Each counter read captures the common LSB.
    p.write(6, 0x12); p.write(3, 0xA1);
    p.write(2, 0x34); p.write(5, 0xB2);
    p.write(4, 0x56); p.write(7, 0xC3);
    assert(p.latch(0) == 0x12A1 && p.latch(1) == 0x34B2 && p.latch(2) == 0x56C3);
    p.write(1, 3); p.write(0, 2);
    assert(p.read(2) == 0x12);
    p.tick(5);
    assert(p.read(7) == 0xA1 && p.read(5) == 0xA1);
    assert(p.read(4) == 0x34 && p.read(3) == 0xAD);
    p.write(0, 3); // CR10 presets all counters without changing latches
    for (int i = 0; i < 3; ++i) assert(p.counter(i) == p.latch(i));
    assert(p.control(1) == 3 && p.clocksToNextTimeOut() == UINT64_MAX);
    p.reset();
    for (int i = 0; i < 3; ++i) assert(p.latch(i) == 0xFFFF && p.counter(i) == 0xFFFF);
}

void testPtmInterruptSequence()
{
    Mc6840Ptm p;
    p.write(0, 2); // CR3 before selecting CR1
    p.write(1, 3);
    p.write(2, 0);
    for (auto rs : {3, 5, 7}) p.write(rs, 3);
    p.write(0, 2);
    p.tick(4);
    assert(p.peekStatus() == 7 && !p.irq());
    p.write(1, 0x43);
    assert(p.peekStatus() == 0x87 && p.irq());
    p.write(0, 0x42);
    assert(p.read(1) == 0x87);
    (void)p.read(3); // buffer read alone cannot acknowledge
    assert(p.peekStatus() == 0x87);
    (void)p.read(4);
    assert(p.peekStatus() == 0x85);
    (void)p.read(2);
    assert(p.peekStatus() == 4 && !p.irq());
    p.tick(4); // T3 already had a pending flag at the previous status read
    (void)p.read(6);
    assert(p.peekStatus() == 0x87); // preserve the new timeout
    p.write(4, 0x12);
    assert(p.peekStatus() == 0x87);
    p.write(5, 0x34);
    assert(p.peekStatus() == 0x85);
}

void testPtmModeWrites()
{
    // Table 8: writing a measurement latch clears the counter enable.
    // Only a gate fall or reset can initialise the measurement counter.
    for (int timer = 0; timer < 3; ++timer)
    for (int mode = 0; mode < 8; ++mode)
    for (int flags : {0, 4, 0x80, 0x84}) {
        Mc6840Ptm p;
        const uint8_t cr = uint8_t(0x42 | (mode << 3) | flags);
        const uint8_t msb = uint8_t(2 + 2 * timer);
        p.write(0, timer == 2 ? cr : 2);
        p.write(1, timer == 1 ? cr | 1 : 3);
        p.write(msb, 1); p.write(msb + 1, 5);
        p.write(0, timer == 0 ? cr : 2);
        p.tick(2);
        const bool measure = mode & 1;
        const uint16_t before = measure ? 0x105 : 0x103;
        assert(p.counter(timer) == before);
        p.write(msb, 2); p.write(msb + 1, 7);
        assert(p.latch(timer) == 0x207);
        assert(p.counter(timer) == ((mode == 0 || mode == 4) ? 0x207 : before));
        if (measure) {
            p.tick(900);
            assert(p.counter(timer) == before && !(p.peekStatus() & (1 << timer)));
            p.write(0, 3);
            assert(p.counter(timer) == 0x207);
        }
    }
}

void testPtmPrescaleContinuation()
{
    for (unsigned phase = 0; phase < 8; ++phase) {
        Mc6840Ptm p;
        p.write(0, 0x43);
        p.write(6, 0); p.write(7, 2);
        p.write(1, 0x0B); p.write(0, 0x0A); // only T3 runs
        p.tick(phase);
        assert(p.clocksToNextTimeOut() == 24 - phase);
        std::vector<uint8_t> saved;
        p.appendState(saved);
        Mc6840Ptm split;
        assert(split.loadState(saved.data(), saved.size()));
        // One large skip must agree with two smaller, representable skips.
        p.tick(UINT64_MAX);
        split.tick(UINT64_MAX - 8);
        split.tick(8);
        assert(p.peekStatus() == 0x84 && p.peekStatus() == split.peekStatus());
        assert(p.counter(2) == split.counter(2));
        assert(p.clocksToNextTimeOut() == split.clocksToNextTimeOut());
    }
}

void testPtm16Bit()
{
    Mc6840Ptm p;
    assert(p.peekStatus() == 0 && (p.control(0) & 1));       // RESET: CR10 held
    assert(p.latch(0) == 0xFFFF && p.latch(2) == 0xFFFF);
    programT1(p, 9, 0x42);            // internal clock, IRQ enabled, continuous
    p.tick(9);
    assert(p.peekStatus() == 0);      // N clocks: the counter is at zero
    p.tick(1);                        // N + 1: Time Out
    assert(p.peekStatus() == 0x81 && p.irq());
    assert(p.counter(0) == 9);        // reloaded from the latch
    (void)p.read(0);                 // RS0 is not a status read (Table 1)
    // RS-RT: a counter read clears the flag only after a status read saw it.
    (void)p.read(2);
    assert(p.peekStatus() == 0x81);
    assert(p.read(1) == 0x81);
    assert(p.read(2) == 0x00 && p.read(3) == 9);              // MSB, then the LSB buffer
    assert(p.peekStatus() == 0 && !p.irq());
    // Cyclic: a skip of 3 periods + 4 clocks lands 4 into the next one.
    p.tick(10 * 3 + 4);
    assert((p.peekStatus() & 1) && p.counter(0) == 5);
    // Write Timer Latches clears its flag (and initialises, CRX4 = 0).
    p.write(2, 0x00); p.write(3, 0x20);
    assert(p.peekStatus() == 0 && p.counter(0) == 0x20);
    assert(p.clocksToNextTimeOut() == 0x21);
    std::printf("  ok: 6840 16-bit: N+1 clocks, RS-RT, latch write clears\n");
}

void testPtmDual8AndPrescaler()
{
    // [B] data sheet Figure 10: MSB = 03 = M, LSB = 04 = L -> (M+1)(L+1) = 20.
    Mc6840Ptm p;
    programT1(p, 0x0304, 0x46);       // dual 8-bit, internal clock, IRQ enabled
    p.tick(19);
    assert(p.peekStatus() == 0);
    p.tick(1);
    assert(p.peekStatus() == 0x81);
    assert(p.counter(0) == 0x0304);
    p.tick(7);                         // LSB 4..0 (5 clocks), reload, MSB 3 -> 2, then 2 more
    assert(p.counter(0) == 0x0202);
    // L = 0 is the 16-bit-like case: M + 1 clocks.
    Mc6840Ptm q;
    programT1(q, 0x0500, 0x46);
    q.tick(5); assert(q.peekStatus() == 0);
    q.tick(1); assert(q.peekStatus() == 0x81);

    // Timer 3 with its ÷8 prescaler: latch 1 -> 2 counts -> 16 E clocks.
    Mc6840Ptm t;
    t.write(1, 0x00);                  // CR2: CR20 = 0, RS0 writes CR3
    t.write(0, 0x43);                  // CR3: ÷8, internal clock, IRQ enabled
    t.write(1, 0x01);                  // now CR1
    t.write(0, 0x00);                  // release the hold
    t.write(6, 0x00); t.write(7, 0x01);
    t.tick(15); assert(t.peekStatus() == 0);
    t.tick(1);  assert(t.peekStatus() == 0x84);
    std::printf("  ok: 6840 dual 8-bit = (L+1)(M+1) (Figure 10), timer 3 / 8\n");
}

void testPtmHoldAndModes()
{
    // [B] MC6840, Single-Shot Timer Mode: the zero-count special
    // case suppresses output pulses, but still times out every clock.
    for (uint8_t mode : {0x62, 0x66}) {
        Mc6840Ptm single;
        programT1(single, 0, mode);
        for (int i = 0; i < 8; ++i) {
            assert(single.clocksToNextTimeOut() == 1 && !single.irq());
            single.tick(1);
            assert(single.read(1) == 0x81);
            (void)single.read(2);
        }
    }
    Mc6840Ptm p;
    programT1(p, 3, 0x42);
    p.tick(2);
    p.write(1, 0x01); p.write(0, 0x43);   // CR10 set: held, preset
    assert(p.counter(0) == 3);
    p.tick(100);
    assert(p.peekStatus() == 0 && p.counter(0) == 3);
    // CRX4 = 1: a latch write does not initialise while running.
    p.write(0, 0x52);
    p.tick(1);
    assert(p.counter(0) == 2);
    p.write(2, 0x00); p.write(3, 0x40);
    assert(p.latch(0) == 0x40 && p.counter(0) == 2);
    // A measurement mode (CRX3 = 1) waits for a gate fall: it stays still.
    Mc6840Ptm m;
    programT1(m, 3, 0x4A);
    m.tick(1000);
    assert(m.peekStatus() == 0 && m.counter(0) == 3);
    // Snapshot round trip.
    std::vector<uint8_t> blob;
    p.appendState(blob);
    Mc6840Ptm r;
    assert(r.loadState(blob.data(), blob.size()));
    std::vector<uint8_t> again;
    r.appendState(again);
    assert(blob == again);
    std::printf("  ok: 6840 CR10 hold, CRX4, measurement modes idle, snapshot\n");
}

void testAciaReceiveSamples()
{
    Mc6850Acia chip;
    chip.receiveSamples(0);
    assert(chip.status() == 0);
    // Motorola Table 1 and pp. 8–9. Count ones over the whole protected
    // word, including its parity sample. The first stop is D8 or D9.
    for (int format = 0; format < 8; ++format) {
        chip.writeControl(uint8_t(0x81 | (format << 2)));
        for (int bits = 0; bits < 1024; ++bits) {
            const int stop = format >= 6 ? 9 : 8;
            int ones = 0;
            for (int i = 0; i < stop; ++i) ones += (bits >> i) & 1;
            const bool pe = (format < 4 || format >= 6) && (ones % 2 != format % 2);
            const bool fe = !(bits & (1 << stop));
            const int expected = 0x83 | (pe ? 0x40 : 0) | (fe ? 0x10 : 0);
            chip.receiveSamples(uint16_t(bits));
            assert(chip.status() == expected);
            assert(chip.readData() == (bits & (format < 4 ? 127 : 255)));
            assert(chip.status() == 2);
        }
    }

    for (int bits : {0, 1, 512, 513}) {
        chip.writeControl(0x19); // 8E1, RX IRQ disabled
        chip.receiveSamples(uint16_t(bits));
        std::vector<uint8_t> saved;
        chip.appendState(saved);
        assert((saved[8] & 0xC0) == ((bits & 1 ? 0x40 : 0) | (bits & 512 ? 0 : 0x80)));
        Mc6850Acia restored;
        assert(restored.loadState(saved.data(), saved.size()));
        assert(restored.status() == chip.status());
        assert(restored.readData() == chip.readData());
        saved[4] = 3;
        if (saved[8] & 0xC0) assert(!restored.loadState(saved.data(), saved.size()));
    }
    chip.writeControl(0x19); // 8E1, RX IRQ disabled
    chip.receiveSamples(1);   // wrong parity, no stop
    assert(chip.status() == 0x53);
    chip.writeControl(0x95); // enable IRQ, change to 8N1 with data pending
    chip.receiveSamples(0x1FF);
    assert(chip.status() == 0xD3);
    std::vector<uint8_t> state;
    chip.appendState(state);
    assert((state[8] & 0xE0) == 0xE0);
    Mc6850Acia copy;
    assert(copy.loadState(state.data(), state.size()));
    assert(copy.status() == 0xD3);
    for (int flags : {0xC0, 0xCC, 0x60}) {
        auto bad = state;
        bad[8] = uint8_t(flags | 0x10);
        assert(!copy.loadState(bad.data(), bad.size()));
        assert(copy.status() == 0xD3);
    }
    assert(copy.readData() == 1);
    assert(copy.status() == 0xA3);
    (void)copy.readData();
    copy.receiveFrame(0xFF);
    copy.receiveSamples(0); // lost frame must not change the first FE
    assert(copy.status() == 0x83);
    assert(copy.readData() == 0xFF);
    chip.writeControl(3);
    chip.writeControl(0x95);
    assert(chip.status() == 2);
    chip.receiveSamples(0);
    chip.receive(0xEA);
    assert(chip.status() == 0x93);
    assert(chip.readData() == 0);
    assert(chip.status() == 0x83);
    assert(chip.readData() == 0xEA);
}

void testAciaTiming()
{
    Mc6850Acia a;
    a.setTiming(2.0);                  // 2 bus ticks a TX clock: ÷16 -> 32-tick bits
    a.powerOn();
    assert(a.status() == 0);           // held in master reset
    a.writeData(0x55);                 // ignored in reset
    std::vector<Mc6850Acia::Sent> out;
    a.writeControl(0x15);              // ÷16, 8N1, no interrupt
    assert(a.status() == 0x02);        // TDRE
    a.writeData(0x90);
    assert(a.status() & 0x02);         // transferred at once: TDRE again
    a.writeData(0x3C);
    assert(!(a.status() & 0x02));      // the second waits in the TDR
    a.tick(319.0, out);
    assert(out.empty());
    a.tick(1.0, out);
    assert(out.size() == 1 && out[0].byte == 0x90 && out[0].at == 320.0 && out[0].framed);
    assert(a.status() & 0x02);         // the second moved into the shift register
    a.tick(320.0, out);
    assert(out.size() == 2 && out[1].byte == 0x3C && out[1].at == 640.0);
    // Transmit interrupt (CR6:5 = 01) while TDRE.
    a.writeControl(0x35);
    assert(a.irq());
    a.writeControl(0x15);
    assert(!a.irq());
    // 7 bits + even parity + 2 stop: 11 bits; parity lands on bit 7.
    out.clear();
    a.writeControl(0x01);
    a.writeData(0x41);                 // two ones: parity 0
    a.tick(a.frameTicks(), out);
    a.writeData(0x43);                 // three ones: parity 1
    a.tick(a.frameTicks(), out);
    assert(a.frameTicks() == 11 * 32.0);
    assert(out.size() == 2 && out[0].byte == 0x41 && out[1].byte == 0xC3);
    // 8 bits + even parity: the parity bit sits where an 8N1 receiver wants
    // its stop bit, so a 0 there is a framing error.
    out.clear();
    a.writeControl(0x19);
    a.writeData(0x01); a.tick(a.frameTicks(), out);   // parity 1: framed
    a.writeData(0x03); a.tick(a.frameTicks(), out);   // parity 0: lost
    assert(out.size() == 2 && out[0].framed && !out[1].framed);
    // Received 7-bit words read with data bit 7 zero ([B] Motorola 1983 8-Bit
    // data book p. 3-500, text layer); 8-bit words whole.
    a.writeControl(0x01);
    a.receive(0xC1);
    assert(a.readData() == 0x41);
    a.writeControl(0x15);
    a.receive(0xC1);
    assert(a.readData() == 0xC1);
    // [B] MC6850 pp. 8–9. OVRN becomes visible only after the valid
    // RDR has been read. The host backlog is separate from the chip.
    a.writeControl(0x95);
    a.receive(0x42);
    for (std::size_t i = 0; i < Mc6850Acia::kMaxQueued; ++i) a.receive(0x90);
    assert((a.status() & 0x21) == 0x01);
    a.receive(0x91);
    a.receive(0x92);
    assert(a.status() == 0x83);
    std::vector<uint8_t> waiting;
    a.appendState(waiting);
    Mc6850Acia restored;
    assert(restored.loadState(waiting.data(), waiting.size()));
    assert(restored.status() == 0x83 && restored.readData() == 0x42);
    assert(restored.status() == 0xA3 && restored.irq());
    std::vector<uint8_t> visible;
    restored.appendState(visible);
    assert((visible[8] & 0x28) == 8);  // original ACI1 visible error flag
    restored.powerOn();
    assert(restored.loadState(visible.data(), visible.size()));
    assert(restored.status() == 0xA3);
    (void)restored.readData();
    assert(restored.status() == 2 && !restored.irq());
    assert(restored.loadState(waiting.data(), waiting.size()));
    restored.writeControl(3);
    restored.writeControl(0x95);
    assert(restored.status() == 2);
    for (uint8_t flags : {0x20, 0x2C}) { // no valid byte, or both loss phases
        auto bad = waiting;
        bad[8] = uint8_t(0x10 | flags);
        assert(!restored.loadState(bad.data(), bad.size()));
        assert(restored.status() == 2);
    }
    assert(a.readData() == 0x42 && a.status() == 0xA3);
    (void)a.readData();
    for (std::size_t i = 0; i < Mc6850Acia::kMaxQueued; ++i)
        assert(a.status() == 0x83 && a.readData() == 0x90);
    assert(a.status() == 2);
    // Removing BREAK with a waiting TDR starts the idle transmitter
    // on POM2's write edge, independently of the next tick size.
    a.writeControl(0x75);
    a.writeData(0x55);
    out.clear();
    a.tick(1000, out);
    assert(out.empty() && !a.shifting());
    for (int step : {1, 10, 100, 320, 500}) {
        auto tx = a;
        out.clear();
        const double release = tx.now();
        tx.writeControl(0x35);
        assert(tx.shifting() && tx.irq());
        for (int elapsed = 0; elapsed < 320; elapsed += step) tx.tick(step, out);
        assert(out.size() == 1 && out[0].byte == 0x55 && out[0].at == release + 320);
    }
    a.writeControl(0x03);
    a.writeControl(0x19);
    // Master reset drops what was waiting.
    a.writeData(0x11); a.writeData(0x22);
    a.writeControl(0x03);
    out.clear();
    a.tick(10000.0, out);
    assert(out.empty() && a.status() == 0);
    std::printf("  ok: 6850 double buffer, frame timing, parity on the wire, reset\n");
}

void testCardOnABus()
{
    // Factory, catalog key, live key.
    auto made = pom2::SlotCardFactory{}.create({"passportmidi", 2});
    assert(made && dynamic_cast<pom2::PassportMidiCard*>(made.card.get()));
    SlotBus bare;
    bare.plug(2, std::move(made.card));
    assert(pom2::SlotConfigurationCoordinator{}.captureLive(bare).keys[2] == "passportmidi");

    // A 6502 sends Note On C4 velocity 100 through slot 2, polling TDRE:
    //   LDA #$03 / STA $C0A8      master reset
    //   LDA #$15 / STA $C0A8      ÷16, 8N1
    //   LDX #0
    // L LDA $C0A8 / AND #2 / BEQ L
    //   LDA T,X / STA $C0A9 / INX / CPX #3 / BNE L
    //   JMP *
    // T .byte $90,$3C,$64
    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    mem.setIIEMode(true);
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    auto owned = std::make_unique<pom2::PassportMidiCard>(2);
    auto* card = owned.get();
    mem.slotBus().plug(2, std::move(owned));
    const uint8_t prog[] = {
        0xA9, 0x03, 0x8D, 0xA8, 0xC0,
        0xA9, 0x15, 0x8D, 0xA8, 0xC0,
        0xA2, 0x00,
        0xAD, 0xA8, 0xC0, 0x29, 0x02, 0xF0, 0xF9,     // $030C: poll TDRE
        0xBD, 0x21, 0x03, 0x8D, 0xA9, 0xC0, 0xE8, 0xE0, 0x03, 0xD0, 0xEE,
        0x4C, 0x1E, 0x03,                             // $031E: JMP *
        0x90, 0x3C, 0x64,                             // $0321
    };
    for (std::size_t i = 0; i < sizeof prog; ++i)
        mem.writeRamUnchecked(uint16_t(0x0300 + i), prog[i]);
    cpu.setProgramCounter(0x0300);
    for (int64_t t = 0; t < 5000;) t += cpu.run(64);
    std::vector<pom2::MidiOutByte> sent;
    card->drainMidiOut(sent);
    assert(sent.size() == 3);
    assert(sent[0].byte == 0x90 && sent[1].byte == 0x3C && sent[2].byte == 0x64);
    // 10 bits of 16 ACIA clocks at phase 0 / 2 = 320 bus ticks: the
    // second and third bytes follow one frame apart (the card stamps each
    // at the instruction that sees it end, so within one instruction).
    const auto gap1 = sent[1].cycle - sent[0].cycle, gap2 = sent[2].cycle - sent[1].cycle;
    assert(gap1 >= 313 && gap1 <= 327 && gap2 >= 313 && gap2 <= 327);

    // The IRQ is the OR of both chips (a2midi's ptm_irq_w loses it).
    card->deviceSelectWrite(8, 0x35);             // ACIA: transmit interrupt on
    assert(cpu.getIrqSourceMask() & (1u << M6502::IRQ_SRC_SLOT2));
    card->deviceSelectWrite(1, 0x01);             // PTM timer 1, 4 clocks, IRQ on
    card->deviceSelectWrite(2, 0x00);
    card->deviceSelectWrite(3, 0x03);
    card->deviceSelectWrite(0, 0x42);
    card->advanceCycles(10);
    assert(card->ptm().irq());
    card->deviceSelectWrite(8, 0x15);             // the ACIA lets go…
    assert(cpu.getIrqSourceMask() & (1u << M6502::IRQ_SRC_SLOT2));   // …the PTM still pulls
    (void)card->deviceSelectRead(1);
    (void)card->deviceSelectRead(2);              // RS-RT clears the timer flag
    assert(!card->ptm().irq());
    assert(!(cpu.getIrqSourceMask() & (1u << M6502::IRQ_SRC_SLOT2)));

    // Ctrl-Reset reaches the PTM, not the ACIA.
    card->onReset();
    assert(card->ptm().control(0) & 1);
    assert(card->acia().control() == 0x15);
    // [B] MH-02 pp. 22, 31-32 and MC6850 p. 8. $13 resets, $11
    // selects 8N2, $15 selects 8N1 without turning off data transfer.
    card->deviceSelectWrite(8, 0x13);
    assert(card->deviceSelectRead(8) == 0);
    card->deviceSelectWrite(8, 0x11);
    assert(card->acia().frameTicks() == 352);
    card->deviceSelectWrite(8, 0x15);
    assert(card->acia().frameTicks() == 320);
    card->receiveMidi(0x55);
    assert(card->deviceSelectRead(8) == 0x03); // RDRF, TDRE, no IRQ
    // [B] MH-02 pp. 20, 24, 28. Timer 3 remains addressable, with
    // one shared MSB latch. Drum SET/CLEAR cannot overwrite its count.
    card->deviceSelectWrite(2, 0x12);
    card->deviceSelectWrite(7, 0x34);
    card->deviceSelectWrite(0xE, 0xFF);
    card->deviceSelectWrite(0xF, 0x00);
    assert(card->ptm().latch(2) == 0x1234);
    assert(card->deviceSelectRead(6) == 0x12 && card->deviceSelectRead(7) == 0x34);
    assert(card->deviceSelectRead(9) == 0x55);
    // A MIDI 8N1 byte presents D7 as parity to a 7E1 receiver.
    card->deviceSelectWrite(8, 0x89);
    card->receiveMidi(0x81);
    assert(card->deviceSelectRead(8) == 0x83);
    assert(card->deviceSelectRead(9) == 1);
    card->receiveMidi(0x01);
    assert(card->deviceSelectRead(8) == 0xC3);
    assert(card->deviceSelectRead(9) == 1);
    assert(card->deviceSelectRead(8) == 2);
    // Two completed wire frames without a read between them. The real
    // MC6850 has only one RDR, even when the host can buffer a burst.
    card->deviceSelectWrite(8, 0x95);
    card->receiveMidi(0x56);
    card->advanceCycles(320);
    card->receiveMidi(0x57);
    assert(card->deviceSelectRead(8) == 0x83);
    assert(card->deviceSelectRead(9) == 0x56);
    assert(card->deviceSelectRead(8) == 0xA3);
    assert(cpu.getIrqSourceMask() & (1u << M6502::IRQ_SRC_SLOT2));
    (void)card->deviceSelectRead(9);
    assert(card->deviceSelectRead(8) == 2);
    assert(!(cpu.getIrqSourceMask() & (1u << M6502::IRQ_SRC_SLOT2)));
    // [F] Current readback only.
    assert(card->deviceSelectRead(0xA) == 0 && card->deviceSelectRead(0xF) == 0);
    std::printf("  ok: card on a bus: a 6502 sends a Note On 320 bus ticks a byte, OR'd IRQ, reset\n");
}

void testAssembler()
{
    pom2::MidiMessageAssembler m;
    std::vector<pom2::MidiMessage> out;
    for (uint8_t b : {0x90, 0x3C, 0x64, 0x3E, 0x64}) m.feed(b, 1, out);   // running status
    assert(out.size() == 2 && out[1].bytes == std::vector<uint8_t>({0x90, 0x3E, 0x64}));
    out.clear();
    for (uint8_t b : {0x80, 0xF8, 0x3C, 0x00}) m.feed(b, 2, out);        // clock inside
    assert(out.size() == 2 && out[0].bytes == std::vector<uint8_t>({0xF8}));
    assert(out[1].bytes == std::vector<uint8_t>({0x80, 0x3C, 0x00}));
    out.clear();
    for (uint8_t b : {0xC0, 0x05, 0x06}) m.feed(b, 3, out);              // 1 data byte
    assert(out.size() == 2 && out[1].bytes == std::vector<uint8_t>({0xC0, 0x06}));
    out.clear();
    for (uint8_t b : {0xF0, 0x41, 0x10, 0xF7}) m.feed(b, 4, out);        // SysEx
    assert(out.size() == 1 && out[0].bytes == std::vector<uint8_t>({0xF0, 0x41, 0x10, 0xF7}));
    out.clear();
    for (uint8_t b : {0xF0, 0x7E, 0x90, 0x40, 0x7F}) m.feed(b, 5, out);  // SysEx cut by a status
    assert(out.size() == 2 && out[0].bytes == std::vector<uint8_t>({0xF0, 0x7E, 0xF7}));
    out.clear();
    for (uint8_t b : {0xF2, 0x10, 0x20, 0x41}) m.feed(b, 6, out);        // common cancels running
    assert(out.size() == 1 && out[0].bytes.size() == 3);
    std::printf("  ok: MIDI 1.0 stream: running status, real-time, SysEx, system common\n");
}

void testMidiFile()
{
    pom2::MidiFileWriter w;
    w.start(1000, 1000.0);                                 // 1000 cycles = 1 s
    w.add({1000, {0x90, 0x3C, 0x64}});
    w.add({1000, {0xF8}});                                  // not stored
    w.add({2000, {0x80, 0x3C, 0x00}});                     // 1 s later = 960 ticks
    w.add({2000, {0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7}});
    const std::vector<uint8_t> want = {
        'M','T','h','d', 0,0,0,6, 0,0, 0,1, 0x01,0xE0,
        'M','T','r','k', 0,0,0,28,
        0x00, 0xFF,0x51,0x03, 0x07,0xA1,0x20,
        0x00, 0x90,0x3C,0x64,
        0x87,0x40, 0x80,0x3C,0x00,
        0x00, 0xF0,0x05, 0x7E,0x7F,0x09,0x01,0xF7,
        0x00, 0xFF,0x2F,0x00,
    };
    assert(w.bytes() == want);
    std::printf("  ok: Standard MIDI File bytes, timed on the emulated clock\n");
}

void testMidiFileRejectsMalformedEvents()
{
    pom2::MidiFileWriter writer;
    writer.start(0, 1000.0);
    const auto emptyFile = writer.bytes();
    for (const pom2::MidiMessage& event : std::vector<pom2::MidiMessage>{
             {1, {0x3C, 0x64}}, {2, {0x90, 0x3C}}, {3, {0xC0, 1, 2}},
             {4, {0x90, 0x3C, 0x80}}, {5, {0xF0}}, {6, {0xF0, 0x7E}},
             {7, {0xF0, 0xF7, 0xF7}},
         })
        writer.add(event);
    assert(writer.events() == 0 && writer.bytes() == emptyFile);
    writer.add({0, {0xC0, 5}});
    writer.add({0, {0xF0, 0xF7}});
    assert(writer.events() == 2);
}

void testMidiTimingAndSizeBoundaries()
{
    pom2::MidiFileWriter writer;
    writer.start(0, 960);
    writer.add({0, {0x90, 60, 64}});
    writer.add({0x0FFFFFFFu + 17, {0x80, 60, 0}});
    const std::vector<uint8_t> tail{0xFF, 0xFF, 0xFF, 0x7F, 0xFF, 0x01, 0,
                                    17, 0x80, 60, 0, 0, 0xFF, 0x2F, 0};
    const auto longTake = writer.bytes();
    const bool longGap = longTake.size() >= tail.size() &&
        std::equal(tail.rbegin(), tail.rend(), longTake.rbegin()) && writer.events() == 2;

    writer.start(0, 3000);
    writer.add({1, {0x90, 60, 64}});
    writer.rebase(1, 100, 3000);
    writer.add({101, {0x90, 61, 64}});
    writer.rebase(101, 200, 3000);
    writer.add({201, {0x80, 60, 0}});
    const auto fractional = writer.bytes();
    const bool precise = fractional.at(29) == 0 && fractional.at(33) == 1 && fractional.at(37) == 0;

    writer.start(0, 960);
    writer.start(0, std::numeric_limits<double>::infinity());
    writer.rebase(3, 10, std::numeric_limits<double>::infinity());
    writer.add({14, {0x90, 60, 64}});
    const bool finiteClock = writer.bytes().at(29) == 7;

    pom2::MidiMessageAssembler assembler;
    std::vector<pom2::MidiMessage> events;
    const std::size_t limit = pom2::MidiMessageAssembler::kMaxSysEx;
    assembler.feed(0xF0, 0, events);
    for (std::size_t i = 0; i < limit - 2; ++i) assembler.feed(1, 1, events);
    assembler.feed(0xF7, 2, events);
    const bool limitAccepted = events.size() == 1 && events.front().bytes.size() == limit;
    events.clear();
    assembler.feed(0xF0, 3, events);
    for (std::size_t i = 0; i < limit - 1; ++i) assembler.feed(1, 4, events);
    assembler.feed(0xF7, 5, events);
    assembler.feed(0xC0, 6, events);
    assembler.feed(8, 7, events);
    const bool overflowDropped = events.size() == 1 && events.back().bytes == std::vector<uint8_t>({0xC0, 8});

    if (!longGap) std::fprintf(stderr, "FAIL: MIDI export shortened a long gap\n");
    if (!precise) std::fprintf(stderr, "FAIL: MIDI rebases rounded away fractional timing\n");
    if (!finiteClock) std::fprintf(stderr, "FAIL: a non-finite MIDI clock froze the track\n");
    if (!limitAccepted || !overflowDropped) std::fprintf(stderr, "FAIL: the SysEx limit omitted the final byte\n");
    assert(longGap && precise && finiteClock && limitAccepted && overflowDropped);
}

void testCoordinatorRecording()
{
    pom2::MidiOutputCoordinator c;          // no port: nothing is played
    c.startRecording();
    // The CPU-cycle stamps are those of a 4x accelerator that slowed down in
    // between; the file is timed by the bus ticks alone (2026-12-01).
    std::vector<pom2::MidiOutByte> frame = {{20000, 0x90, 5000}, {20000, 0x3C, 5000}, {21308, 0x64, 5327}};
    c.feed(frame, true, 1022727.0);
    assert(frame.empty() && c.recording() && c.recordedEvents() == 1);
    std::vector<pom2::MidiOutByte> later = {{1030000, 0x80, 1027727}, {1030000, 0x3C, 1027727},
                                            {1030327, 0x00, 1028054}};
    c.feed(later, true, 1022727.0, 2.0);   // the speed menu's x2 reaches the port, not the file
    const auto path = pom2test::tempDir() / "pom2_passport_midi_test.mid";
    std::string error;
    assert(c.stopRecording(path, error));
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::filesystem::remove(path);
    // 1 022 727 cycles after the first byte's last = 1 s = 960 ticks.
    const std::vector<uint8_t> tail = {0x87, 0x40, 0x80, 0x3C, 0x00, 0x00, 0xFF, 0x2F, 0x00};
    assert(bytes.size() > tail.size() &&
           std::equal(tail.begin(), tail.end(), bytes.end() - std::ptrdiff_t(tail.size())));
    assert(!c.recording());
    c.feed(frame, false, 1022727.0);       // the card went away: no crash, no output
    std::printf("  ok: coordinator records a .mid from the card's stamps\n");
}

// A rewind (a Step Back, a loaded .pom2snap) lands in the middle of another
// message: the note-off after it must not be read under the status byte the
// abandoned future had sent.
void testCoordinatorTimeJump()
{
    pom2::MidiOutputCoordinator c;
    int card = 0;
    c.startRecording();
    std::vector<pom2::MidiOutByte> before = {{0, 0x90, 0}, {0, 0x3C, 0}, {0, 0x40, 0}, {0, 0xB0, 0}, {0, 0x07, 0}};
    c.noteCard(&card, 0, 1000.0, 1);
    c.feed(before, true, 1000.0);
    assert(c.recordedEvents() == 1);
    std::vector<pom2::MidiOutByte> after = {{0, 0x3C, 10}, {0, 0x00, 10}};
    c.noteCard(&card, 10, 1000.0, 2);
    c.feed(after, true, 1000.0);
    assert(c.recordedEvents() == 1 && "no volume change made out of a note-off");
    c.discardRecording();

    pom2::PassportMidiCard real(2);
    const uint32_t jumps = real.timeJumps();
    std::vector<uint8_t> state;
    real.appendSnapshotState(state);
    real.loadSnapshotState(state.data(), state.size());
    assert(real.timeJumps() != jumps);
    std::printf("  ok: a rewind silences the port and drops the half message\n");
}

// Slot Config's Apply or a profile switch rebuilds the card between two
// frames, and the new card counts its ticks from zero. The recording used to
// put every later message on the old card's last tick (a delta of 0) until
// the new count overtook the old one; it now carries on from the instant last
// seen, at the new card's clock.
void testCoordinatorRebuiltCard()
{
    pom2::MidiOutputCoordinator c;
    int cardA = 0, cardB = 0;                // two cards' identities
    std::vector<pom2::MidiOutByte> none;
    c.noteCard(&cardA, 600000, 1000.0);      // 1000 ticks a second, ten minutes in
    c.startRecording();
    std::vector<pom2::MidiOutByte> on = {{0, 0x90, 600000}, {0, 0x3C, 600000}, {0, 0x64, 600000}};
    c.feed(on, true, 1000.0);
    c.noteCard(&cardA, 601000, 1000.0);      // the same card, 1 s later: no break
    c.feed(none, true, 1000.0);
    c.noteCard(&cardB, 500, 1000.0);         // rebuilt: a new card, 0.5 s old
    std::vector<pom2::MidiOutByte> off = {{0, 0x80, 500}, {0, 0x3C, 500}, {0, 0x00, 500}};
    c.feed(off, true, 1000.0);               // 1.5 s after the note-on = 1440 ticks
    c.noteCard(&cardB, 1500, 1000.0);        // 1 s later
    c.feed(none, true, 1000.0);
    // Rebuilt again at the same address (on another clock): its count went back.
    c.noteCard(&cardB, 0, 2000.0);
    std::vector<pom2::MidiOutByte> again = {{0, 0x90, 400}, {0, 0x3E, 400}, {0, 0x40, 400}};
    c.feed(again, true, 2000.0);             // 1 s + 0.2 s after the note-off = 1152 ticks
    assert(c.recordedEvents() == 3);
    const auto path = pom2test::tempDir() / "pom2_passport_midi_rebuilt.mid";
    std::string error;
    assert(c.stopRecording(path, error));
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    f.close();
    std::filesystem::remove(path);
    const std::vector<uint8_t> tail = {0x00, 0x90, 0x3C, 0x64,
                                       0x8B, 0x20, 0x80, 0x3C, 0x00,
                                       0x89, 0x00, 0x90, 0x3E, 0x40,
                                       0x00, 0xFF, 0x2F, 0x00};
    assert(bytes.size() > tail.size() &&
           std::equal(tail.begin(), tail.end(), bytes.end() - std::ptrdiff_t(tail.size())));
    std::printf("  ok: a rebuilt card carries the .mid on from the instant last seen\n");
}

// Quitting with a take running dropped it: the writer keeps the track in
// memory until Stop, and nothing called Stop at quit. MainWindow's teardown
// now saves it through saveRecordingInto, which picks a name of its own and
// never replaces a file.
void testCoordinatorSavesATakeAtQuit()
{
    const auto dir = pom2test::tempDir() /
                     ("pom2_passport_midi_quit_" +
                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    const auto files = [&dir] {
        std::size_t n = 0;
        std::error_code e;
        if (std::filesystem::exists(dir, e))
            for (const auto& entry : std::filesystem::directory_iterator(dir, e)) { (void)entry; ++n; }
        return n;
    };
    pom2::MidiOutputCoordinator c;
    std::filesystem::path written;
    std::string error;

    // Not recording, or armed with nothing played: nothing to keep.
    assert(c.saveRecordingInto(dir, written, error) && written.empty() && files() == 0);
    c.startRecording();
    assert(c.saveRecordingInto(dir, written, error) && written.empty() && files() == 0);
    assert(!c.recording());

    // Two takes in the same second: two files.
    std::filesystem::path first;
    for (int take = 0; take < 2; ++take) {
        c.startRecording();
        std::vector<pom2::MidiOutByte> note = {{0, 0x90, 100}, {0, 0x3C, 100}, {0, 0x64, 100}};
        c.feed(note, true, 1000.0);
        assert(c.recording() && c.recordedEvents() == 1);
        assert(c.saveRecordingInto(dir, written, error));
        assert(!written.empty() && !c.recording());
        assert(written.parent_path() == dir && written.extension() == ".mid");
        assert(written.filename().u8string().rfind("pom2-", 0) == 0);
        std::ifstream f(written, std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        assert(bytes.size() > 14 && bytes[0] == 'M' && bytes[1] == 'T');
        if (take == 0) first = written;
    }
    assert(written != first && files() == 2);
    std::filesystem::remove_all(dir, ec);
    std::printf("  ok: a take still running at quit is saved under a name of its own\n");
}

std::filesystem::path freshTempDir(const char* tag)
{
    const auto dir = pom2test::tempDir() /
                     (std::string(tag) +
                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir);
    return dir;
}

std::string fileText(const std::filesystem::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

void testRecordingTimingBoundaries()
{
    const auto dir = freshTempDir("pom2_passport_midi_timing_");
    const auto path = dir / "transitions.mid";
    pom2::MidiOutputCoordinator c;
    int card = 0;
    c.startRecording();
    c.noteCard(&card, 1000, 1000.0);
    std::vector<pom2::MidiOutByte> bytes = {{0, 0xF8, 1000}};
    c.feed(bytes, true, 1000.0);
    assert(c.recordedEvents() == 0);

    c.noteCard(&card, 2000, 1000.0);
    bytes = {{0, 0x90, 2000}, {0, 0x3C, 2000}, {0, 0x40, 2000}};
    c.feed(bytes, true, 1000.0);
    c.noteCard(&card, 3000, 1000.0);
    c.feed(bytes, true, 1000.0);
    c.noteCard(&card, 5000, 2000.0);  // same card, a different bus clock
    bytes = {{0, 0x80, 5000}, {0, 0x3C, 5000}, {0, 0x00, 5000}};
    c.feed(bytes, true, 2000.0);

    c.feed(bytes, false, 2000.0);
    // The allocator reused the address, and the new card ran for longer
    // than the old one before the next UI poll.
    c.noteCard(&card, 6000, 2000.0);
    bytes = {{0, 0x90, 6000}, {0, 0x3E, 6000}, {0, 0x40, 6000}};
    c.feed(bytes, true, 2000.0);
    assert(c.recordedEvents() == 3);
    std::string error;
    assert(c.stopRecording(path, error));
    const std::string file = fileText(path);
    std::size_t offset = 29;  // 14-byte header, 8-byte track header, 7-byte tempo
    const auto delta = [&] {
        uint32_t ticks = 0;
        uint8_t byte;
        do {
            byte = static_cast<uint8_t>(file.at(offset++));
            ticks = (ticks << 7) | (byte & 0x7Fu);
        } while (byte & 0x80u);
        offset += 3;  // channel message
        return ticks;
    };
    const auto first = delta(), clockChange = delta(), replug = delta();
    std::fprintf(stderr, "MIDI transition deltas: first %u, clock %u, replug %u\n",
                 first, clockChange, replug);
    std::filesystem::remove_all(dir);
    assert(first == 0 && clockChange == 1920 && replug == 2880);
}

// A write that failed (a read-only folder, a full disk) lost the whole take:
// the coordinator had already let go of it, and the button went back to
// "Record .mid" with nothing to retry. It now keeps recording, every event
// kept, so Stop and save can be tried again in another place; the quit path
// likewise tries a second folder.
void testCoordinatorKeepsATakeWhenTheWriteFails()
{
    const auto dir = freshTempDir("pom2_passport_midi_fail_");
    // A path below a regular file cannot be written, whoever runs the test.
    const auto blocker = dir / "plain-file";
    { std::ofstream(blocker) << "x"; }
    const auto nowhere = blocker / "sub" / "take.mid";
    std::string error;

    pom2::MidiOutputCoordinator c;
    c.startRecording();
    std::vector<pom2::MidiOutByte> on = {{0, 0x90, 1000}, {0, 0x3C, 1000}, {0, 0x64, 1000}};
    c.feed(on, true, 1000.0);
    assert(!c.stopRecording(nowhere, error) && !error.empty());
    assert(c.recording() && c.recordedEvents() == 1);
    // Still recording: what the card plays next joins the same take.
    std::vector<pom2::MidiOutByte> off = {{0, 0x80, 2000}, {0, 0x3C, 2000}, {0, 0x00, 2000}};
    c.feed(off, true, 1000.0);
    assert(c.recordedEvents() == 2);
    // The quit path, into a folder that cannot be made: kept too.
    std::filesystem::path written;
    assert(!c.saveRecordingInto(blocker / "sub", written, error) && written.empty());
    assert(c.recording() && c.recordedEvents() == 2);
    // Another place works, and the file holds both notes, 1 s apart.
    const auto good = dir / "take.mid";
    assert(c.stopRecording(good, error) && !c.recording());
    const std::string bytes = fileText(good);
    const std::string tail = {'\x00', '\x90', '\x3C', '\x64', '\x87', '\x40', '\x80', '\x3C', '\x00',
                              '\x00', '\xFF', '\x2F', '\x00'};
    assert(bytes.size() > tail.size() && bytes.compare(bytes.size() - tail.size(), tail.size(), tail) == 0);

    // Armed with nothing played: armed again after a failed write, so the
    // take still starts at the first byte the card sends.
    c.startRecording();
    assert(!c.stopRecording(nowhere, error) && c.recording() && c.recordedEvents() == 0);
    std::vector<pom2::MidiOutByte> again = {{0, 0x90, 5000}, {0, 0x3E, 5000}, {0, 0x40, 5000}};
    c.feed(again, true, 1000.0);
    assert(c.recordedEvents() == 1);
    c.discardRecording();

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::printf("  ok: a .mid write that fails keeps the take, still recording\n");
}

// The quit-time name was picked by looking (exists()) and then written with
// replace: a second POM2 quitting in the same second could replace the first
// one's take, and with every suffix up to -999 taken the loop wrote over
// -999. Each name is now claimed by the write itself.
void testQuitTakeNeverReplacesAFile()
{
    // The writer alone: an existing name is refused and left as it was.
    const auto dir = freshTempDir("pom2_passport_midi_names_");
    const auto taken = dir / "taken.mid";
    { std::ofstream(taken, std::ios::binary) << "someone else's"; }
    pom2::MidiFileWriter w;
    w.start(0, 1000.0);
    w.add({0, {0x90, 0x3C, 0x64}});
    std::string error;
    bool nameTaken = false;
    assert(!w.finish(taken, error, false, &nameTaken) && nameTaken && w.recording());
    assert(fileText(taken) == "someone else's");
    assert(w.finish(dir / "free.mid", error, false, &nameTaken) && !nameTaken && !w.recording());

    // The names of one fixed instant: the first two taken, the take goes to
    // -3; all thousand taken, nothing is written and the take is kept.
    const std::time_t when = 1700000000;
    char stamp[32];
    std::strftime(stamp, sizeof stamp, "pom2-%Y%m%d-%H%M%S", std::localtime(&when));
    const auto name = [&dir, &stamp](int n) {
        return dir / (std::string(stamp) + (n == 1 ? std::string() : "-" + std::to_string(n)) + ".mid");
    };
    for (int n = 1; n <= 2; ++n) std::ofstream(name(n), std::ios::binary) << "keep";
    pom2::MidiOutputCoordinator c;
    std::filesystem::path written;
    const auto play = [&c] {
        c.startRecording();
        std::vector<pom2::MidiOutByte> on = {{0, 0x90, 100}, {0, 0x3C, 100}, {0, 0x64, 100}};
        c.feed(on, true, 1000.0);
        assert(c.recordedEvents() == 1);
    };
    play();
    assert(c.saveRecordingInto(dir, written, error, when) && written == name(3) && !c.recording());
    assert(fileText(name(1)) == "keep" && fileText(name(2)) == "keep");
    for (int n = 3; n <= 1000; ++n) std::ofstream(name(n), std::ios::binary) << "keep";
    play();
    assert(!c.saveRecordingInto(dir, written, error, when) && written.empty() && !error.empty());
    assert(c.recording() && c.recordedEvents() == 1);
    std::size_t names = 0;
    std::error_code e;
    for (const auto& entry : std::filesystem::directory_iterator(dir, e))
        if (entry.path().filename().u8string().rfind(stamp, 0) == 0) {
            assert(fileText(entry.path()) == "keep");
            ++names;
        }
    assert(names == 1000);
    c.discardRecording();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::printf("  ok: the quit-time .mid claims its name, and never writes over a file\n");
}

} // namespace

// ─── A record taken mid-character ────────────────────────────────────────
// The card as a session builds it: its clocks first, then its record, then
// the bus divider's carry (the session's BUSCLOCK section).
void clockCard(pom2::PassportMidiCard& c, double bus, double accel)
{
    c.setStandardClock(bus);
    c.setCpuClock(bus * accel);
    c.setMachineCpuClock(bus * accel);
}

// One CPU cycle of a program that keeps the line busy: it refills the TDR the
// cycle it sees TDRE. Returns the bytes the card handed the host this cycle.
std::size_t stepCard(pom2::PassportMidiCard& c, uint8_t& next, std::vector<pom2::MidiOutByte>& scratch)
{
    if (c.acia().status() & 0x02) c.deviceSelectWrite(9, next++);
    c.advanceCycles(1);
    scratch.clear();
    c.drainMidiOut(scratch);
    return scratch.size();
}

// 2026-11-30. The record held the time left on the character in 1/16 bus
// tick, truncated: a character whose end fell less than 1/16 tick past a
// whole tick ended one tick EARLY after a load — at 500 kHz, the ACIA clock
// until 2026-12-25 (testFractionalRecord). At phase 0 / 2 every frame is a
// whole number of ticks and both forms are exact. Every cycle of the target characters is
// captured, restored into a fresh card and run on against the original:
// TDRE, the IRQ bit and each byte handed to the host must fall on the same
// cycle. The record without the exact times (an older build's) must still
// load and write itself back unchanged.
void testMidCharacterRecord()
{
    struct Line { const char* name; double bus, accel; uint8_t control; int targets[2]; };
    const Line lines[] = {
        { "NTSC ÷16 8N1",       1022727.0, 1.0, 0x35, { 1, 334 } },
        { "NTSC ÷16 8N1, 3.5x", 1022727.0, 3.5, 0x35, { 1, 334 } },
        { "PAL ÷16 8N1",        1015625.0, 1.0, 0x35, { 1, 2 } },
        { "PAL ÷1 8N2",         1015625.0, 1.0, 0x30, { 1, 3 } },
        { "PAL ÷1 8N2, 3.91x",  1015625.0, 4000000.0 / 1015625.0, 0x30, { 1, 3 } },
    };
    constexpr std::size_t kAcia = 4 + 4 + Mc6840Ptm::kStateBytes;   // PMD1, then the PTM's record
    for (const Line& line : lines) {
        struct Capture { std::size_t at; std::vector<uint8_t> blob; double fraction; uint8_t next; int target; };
        struct Trace { uint8_t status; std::size_t sent; };
        std::vector<Capture> captures;
        std::vector<Trace> trace;
        pom2::PassportMidiCard orig(2);
        clockCard(orig, line.bus, line.accel);
        orig.deviceSelectWrite(8, 0x03);
        orig.deviceSelectWrite(8, line.control);   // with the transmit interrupt (CR6:5 = 01)
        uint8_t next = 0x40;
        std::vector<pom2::MidiOutByte> scratch;
        std::size_t sent = 0;
        const int last = line.targets[1] + 1;
        while (sent < std::size_t(last)) {
            for (int target : line.targets)
                if (sent == std::size_t(target - 1) && orig.acia().shifting()) {
                    Capture c{ trace.size(), {}, orig.busClockFraction(), next, target };
                    orig.appendSnapshotState(c.blob);
                    captures.push_back(std::move(c));
                }
            sent += stepCard(orig, next, scratch);
            trace.push_back({ orig.acia().status(), sent });
        }
        int oldEarly[2] = { 0, 0 };
        for (const Capture& c : captures) {
            // The record as written: exact, canonical, on the original's timeline.
            pom2::PassportMidiCard copy(2);
            clockCard(copy, line.bus, line.accel);
            copy.loadSnapshotState(c.blob.data(), c.blob.size());
            copy.setBusClockFraction(c.fraction);
            std::vector<uint8_t> again;
            copy.appendSnapshotState(again);
            assert(again == c.blob);
            assert(copy.acia().shifting());
            // The same record without the exact times: an older build's.
            std::vector<uint8_t> old(c.blob.begin(), c.blob.begin() + std::ptrdiff_t(kAcia + 13));
            old[kAcia + 8] = uint8_t(old[kAcia + 8] & ~0x10);
            pom2::PassportMidiCard legacy(2);
            clockCard(legacy, line.bus, line.accel);
            legacy.loadSnapshotState(old.data(), old.size());
            legacy.setBusClockFraction(c.fraction);
            std::vector<uint8_t> oldAgain;
            legacy.appendSnapshotState(oldAgain);
            assert(oldAgain == old);                 // canonical in its own form
            uint8_t n1 = c.next, n2 = c.next;
            std::size_t s1 = c.at ? trace[c.at - 1].sent : 0, s2 = s1;
            bool legacyEnded = false;
            // On to the end of the character after the target: its start is
            // the target's end, so a tick lost there shows twice.
            const std::size_t stop = std::size_t(c.target) + 1;
            for (std::size_t i = c.at; i < trace.size() && (i == c.at || trace[i - 1].sent < stop); ++i) {
                s1 += stepCard(copy, n1, scratch);
                assert(copy.acia().status() == trace[i].status);
                assert(s1 == trace[i].sent);
                s2 += stepCard(legacy, n2, scratch);
                if (!legacyEnded && s2 > std::size_t(c.target - 1)) {
                    legacyEnded = true;
                    if (trace[i].sent == std::size_t(c.target - 1))
                        ++oldEarly[c.target == line.targets[0] ? 0 : 1];
                }
            }
        }
        assert(oldEarly[0] == 0 && oldEarly[1] == 0);
        std::printf("  ok: 6850 record mid-character, %s: %zu captures restore to the cycle"
                    "\n",
                    line.name, captures.size());
    }
    // The menu's pacing (x2: setCpuClock twice the machine's clock, which
    // follows) leaves a character as many CPU cycles long as at x1.
    for (double bus : { 1022727.0, 1015625.0 }) {
        std::size_t gaps[2] = {};
        for (int paced = 0; paced < 2; ++paced) {
            pom2::PassportMidiCard card(2);
            card.setStandardClock(bus);
            card.setCpuClock(bus * (paced ? 2.0 : 1.0));
            card.setMachineCpuClock(bus);
            card.deviceSelectWrite(8, 0x03);
            card.deviceSelectWrite(8, 0x15);
            uint8_t next = 0;
            std::vector<pom2::MidiOutByte> scratch;
            std::size_t sent = 0, at = 0, first = 0;
            while (sent < 2) {
                const std::size_t got = stepCard(card, next, scratch);
                ++at;
                if (got && sent == 0) first = at;
                sent += got;
            }
            gaps[paced] = at - first;
        }
        assert(gaps[0] == gaps[1] && gaps[0] == 320);
    }
    std::printf("  ok: the speed menu's pacing leaves the MIDI line on machine time\n");
}

// A record taken where a character ends less than 1/16 tick past a whole tick
// (a 500 kHz ACIA clock on an NTSC bus): the exact times keep the end.
void testFractionalRecord()
{
    Mc6850Acia a;
    a.setTiming(1022727.0 / 500000.0);       // 327.27264 ticks a frame
    a.powerOn();
    a.writeControl(0x15);
    std::vector<Mc6850Acia::Sent> out;
    while (out.size() < 333) {
        if (a.status() & 0x02) a.writeData(0x40);
        a.tick(1.0, out);
    }
    std::vector<uint8_t> blob;
    a.appendState(blob);
    Mc6850Acia b;
    b.setTiming(1022727.0 / 500000.0);
    assert(b.loadState(blob.data(), blob.size()));
    std::vector<Mc6850Acia::Sent> restored;
    out.clear();
    while (out.empty()) {
        a.tick(1.0, out);
        b.tick(1.0, restored);
        assert(restored.size() == out.size() && a.status() == b.status());
    }
    assert(out[0].at == restored[0].at);
    std::printf("  ok: 6850 record exact on a fractional frame\n");
}

// 2026-12-01. Every byte was timed by its CPU-cycle stamp at ONE clock (the
// .mid at the machine clock of the recording's start, the live port at the
// one of the frame's drain). Under an accelerator that changes speed inside
// the stream — a Zip Chip slows slot 2 at each $C0A8/$C0A9 access, a
// TransWarp's windows, a FASTChip — a CPU cycle is worth 1/4 of a bus tick
// on one side and a whole one on the other, and no clock converts the
// stream. Back-to-back characters through four such changes: one frame
// (320 bus ticks) apart on the bus-tick stamps every time, while
// the CPU-cycle gaps are four times longer at 4x.
void testBusTickStampsAcrossSpeedChanges()
{
    const double bus = 1022727.0;
    pom2::PassportMidiCard card(2);
    card.setStandardClock(bus);
    card.deviceSelectWrite(8, 0x03);
    card.deviceSelectWrite(8, 0x15);
    std::vector<pom2::MidiOutByte> all, scratch;
    uint8_t next = 0x40;
    for (int phase = 0; phase < 4; ++phase) {
        const double mul = (phase % 2) ? 1.0 : 4.0;
        card.setCpuClock(bus * mul);
        card.setMachineCpuClock(bus * mul);
        const int cycles = int(3.5 * 320.0 * mul);
        for (int i = 0; i < cycles; ++i) {
            stepCard(card, next, scratch);
            all.insert(all.end(), scratch.begin(), scratch.end());
        }
    }
    assert(all.size() >= 12);
    uint64_t longestCpuGap = 0;
    for (std::size_t i = 1; i < all.size(); ++i) {
        const uint64_t g = all[i].busTick - all[i - 1].busTick;
        assert(g >= 319 && g <= 321);
        longestCpuGap = std::max(longestCpuGap, all[i].cycle - all[i - 1].cycle);
    }
    assert(longestCpuGap > 1200);            // ~1280 CPU cycles a character at 4x
    assert(card.busHz() == bus);
    std::printf("  ok: bytes stamped on the bus clock, one frame apart across 4x <-> 1x changes\n");
}

// 2026-12-01. The fan-out hands a card the paced clock, then the machine's
// (EmulationController::applyClockLocked), and this card feeds both to its
// bus divider. With a 2x accelerator (a FASTChip at 2.00 MHz) under 50 %
// slow motion, the paced clock IS the bus clock: the transient ratio 1
// wiped the divider's carried half tick at every chunk, and the 6840 lost a
// tick every other chunk — at that pacing and not at x1.
void testPacedFanOutKeepsTheCarry()
{
    const double bus = 1022727.0;
    pom2::PassportMidiCard x1(2), half(2);
    x1.setStandardClock(bus);
    half.setStandardClock(bus);
    for (int chunk = 0; chunk < 1000; ++chunk) {
        x1.setCpuClock(2.0 * bus);   x1.setMachineCpuClock(2.0 * bus);
        half.setCpuClock(bus);       half.setMachineCpuClock(2.0 * bus);
        x1.advanceCycles(3);
        half.advanceCycles(3);
    }
    assert(x1.busTicks() == 1500 && half.busTicks() == x1.busTicks());
    assert(half.busClockFraction() == x1.busClockFraction());
    // A machine really back at ratio 1 keeps no carry, as before.
    half.setCpuClock(bus); half.setMachineCpuClock(bus);
    assert(half.busClockFraction() == 0.0);
    std::printf("  ok: a paced fan-out through ratio 1 keeps the bus divider's carry\n");
}

int main()
{
    testPtmTransfers();
    testPtmInterruptSequence();
    testPtmModeWrites();
    testPtmPrescaleContinuation();
    testPtm16Bit();
    testPtmDual8AndPrescaler();
    testPtmHoldAndModes();
    testAciaReceiveSamples();
    testAciaTiming();
    testCardOnABus();
    testMidCharacterRecord();
    testFractionalRecord();
    testBusTickStampsAcrossSpeedChanges();
    testPacedFanOutKeepsTheCarry();
    testAssembler();
    testMidiFile();
    testMidiFileRejectsMalformedEvents();
    testMidiTimingAndSizeBoundaries();
    testCoordinatorRecording();
    testCoordinatorRebuiltCard();
    testCoordinatorTimeJump();
    testRecordingTimingBoundaries();
    testCoordinatorSavesATakeAtQuit();
    testCoordinatorKeepsATakeWhenTheWriteFails();
    testQuitTakeNeverReplacesAFile();
    std::printf("passport_midi: all assertions passed\n");
    return 0;
}
