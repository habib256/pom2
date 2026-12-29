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

// Smoke test for Scc8530Device — the MAME port of `z80scc.{h,cpp}`.
//
// The cases are chosen to pin the surface the Apple II Workstation Card
// firmware actually touches (`docs/printer_plan_2.md` § 5.1), plus the
// chip behaviour that is easy to get subtly wrong in a register-file port:
//
//   1. Hardware-reset register values — MAME `z80scc.cpp:502` on top of
//      `z80scc.cpp:1123`.
//   2. The two-step register pointer, including Point High for WR8-WR15,
//      and the fact that the pointer self-clears after one access
//      (z80scc.cpp:1717 / 2334).
//   3. The card firmware's own interrupt-service idiom, read verbatim off
//      the 341-0358-A dump at $EE13: `LDA #$03 / STA $7502 / LDA $7502`
//      reads RR3, and `$10`/`$30` to WR0 are Reset External/Status and
//      Error Reset.
//   4. RR3 is channel A only; channel B returns zero (z80scc.cpp:1508).
//   5. Baud-rate generator arithmetic against the SCC user manual's
//      formula (z80scc.cpp:2789).
//   6. Local loopback: a transmitted byte reappears in the receive FIFO
//      after exactly one frame time, with the FIFO and RR0 bits the
//      manual describes.
//   7. Receive FIFO depth 3 (a 3 + 1 ring, MAME master z80scc.cpp:1062),
//      MAME's overrun handling, and the Error Reset step (z80scc.cpp:2566 /
//      2362 / 1811).
//   8. The interrupt block: MIE gating, IP bits in RR3, vector
//      modification into RR2, and the Reset Highest IUS command.
//   9. Zero Count external interrupt from the BRG timer (z80scc.cpp:1171).
//  10. CTS/DCD/SYNC, the External/Status latch and its release rule, and
//      Auto Enables (z80scc.cpp:2604 / 2641 / 2680 / 793).
//  11. The /RTS, /DTR and /W//REQ pin drivers, including WR14's DTR/REQ
//      repurposing (z80scc.cpp:1352 / 3015).
//  12. WR8 as the transmit buffer, and what a disabled transmitter does.
//  13. Both bus orderings; the ab_dc one is what the card wires at
//      $7500-$7503.
//  14. The interrupt-block fixes MAME master made after the 588eeb33 pin
//      (bug hunt 2026-09-29): per-channel reset of IP/IUS, WR1 withdrawing
//      a source's IP, MIE gating /INT and the acknowledge but not RR3,
//      Zero Count obeying WR1 D0, the special condition obeying the Rx
//      interrupt mode, and a v3 snapshot's 3-slot ring restoring.

#include "Scc8530Device.h"

#include <cassert>
#include <cstring>
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <sys/mman.h>
#include <unistd.h>
#endif
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>

using pom2::Scc8530Device;

namespace {

constexpr int A = Scc8530Device::CHAN_A;
constexpr int B = Scc8530Device::CHAN_B;

/// Write `value` into register `reg` of `ch` the way a 6502 driver does:
/// point the register pointer with one control write, then supply the data
/// with the next one. Registers 8-15 need the Point High command in D3.
void writeReg(Scc8530Device& scc, int ch, uint8_t reg, uint8_t value)
{
    if (reg < 8) {
        scc.controlWrite(ch, reg);
    } else {
        scc.controlWrite(ch, static_cast<uint8_t>(0x08 | (reg & 0x07)));
    }
    scc.controlWrite(ch, value);
}

uint8_t readReg(Scc8530Device& scc, int ch, uint8_t reg)
{
    if (reg < 8) {
        scc.controlWrite(ch, reg);
    } else {
        scc.controlWrite(ch, static_cast<uint8_t>(0x08 | (reg & 0x07)));
    }
    return scc.controlRead(ch);
}

/// A chip a driver has started. [B] Zilog Table 2-7 p. 2-15 leaves Local
/// Loopback SET after a hardware reset, so a receiver ignores RxD until WR14
/// is written; every driver writes it (the 341-0358-A firmware does:
/// scc8530_workstation_firmware). The synthetic cases below feed the RxD pin,
/// so they start from WR14 = 0x20: loopback off, DPLL command left as reset.
struct DrivenScc : Scc8530Device {
    DrivenScc()
    {
        writeReg(*this, A, 14, 0x20);
        writeReg(*this, B, 14, 0x20);
    }
};

/// The SCC user manual's time constant for a given bit rate:
/// TC = clock / (2 * rate * clockMode) - 2.
uint16_t timeConstant(uint32_t pclk, uint32_t rate, uint32_t clockMode)
{
    return static_cast<uint16_t>(pclk / (2 * rate * clockMode) - 2);
}

} // namespace

void testHardwareResetValues()
{
    Scc8530Device scc;

    // z80scc.cpp:1155 — RR0 &= 0xfc then |= 0x44, i.e. Tx Buffer Empty
    // (D2) plus Tx Underrun/EOM (D6).
    assert((scc.peekRr(A, 0) & 0x44) == 0x44);
    // RR1: ALL_SENT plus the two "required reset value" residue bits.
    assert((scc.peekRr(A, 1) & 0x07) == 0x07);
    // RR3 clear on both channels.
    assert(scc.peekRr(A, 3) == 0x00);
    assert(scc.peekRr(B, 3) == 0x00);
    // WR9 hardware reset: (wr9 & 0x3c) | 0xc0 — z80scc.cpp:508.
    assert(scc.peekWr(A, 9) == 0xC0);
    // WR11 = 0x08 and WR14 = 0x20 are hardware-only values that a channel
    // reset does not produce — z80scc.cpp:509-515.
    assert(scc.peekWr(A, 11) == 0x08);
    assert(scc.peekWr(B, 11) == 0x08);
    // [B] Zilog SCC User's Manual (1992) Table 2-7 p. 2-15 and UM010902-0609
    // p. 35 (page images): a HARDWARE reset leaves WR14 = XX110000 — D4,
    // Local Loopback, SET (a channel reset clears it). [B] AMD's Am8530H
    // manual Table 7-3 p. 7-7 reads ..100000; POM2 followed AMD until
    // 2026-12-22 and now follows the designer, as MAME does (`|= 0x30`).
    assert(scc.peekWr(A, 14) == 0x30 &&
           "WR14 D5+D4 (Local Loopback) are SET by a hardware reset (Zilog)");
    assert(scc.peekWr(B, 14) == 0x30);
    assert(scc.peekWr(A, 15) == 0xF8);
    assert(!scc.intAsserted());
    std::printf("  ok: hardware reset values (Zilog Table 2-7: WR14 = 0x30)\n");
}

void testRegisterPointerProtocol()
{
    DrivenScc scc;

    // A control write of a bare register number only moves the pointer.
    scc.controlWrite(A, 4);
    scc.controlWrite(A, 0x44);              // WR4: x16 clock, 1 stop bit
    assert(scc.peekWr(A, 4) == 0x44);

    // The pointer self-clears: the next control write is WR0 again, not WR4.
    scc.controlWrite(A, 0x00);
    assert(scc.peekWr(A, 4) == 0x44);

    // Point High reaches WR8-WR15. WR12 = 0x0A via $08|0x04.
    scc.controlWrite(A, 0x0C);
    scc.controlWrite(A, 0x0A);
    assert(scc.peekWr(A, 12) == 0x0A);

    // ...and a read through the pointer comes back from the right register:
    // RR12 is an image of WR12 (z80scc.cpp:1611).
    assert(readReg(scc, A, 12) == 0x0A);

    // Register 0 needs no pointer write at all.
    const uint8_t rr0 = scc.controlRead(A);
    assert((rr0 & 0x04) != 0);              // Tx Buffer Empty
    std::printf("  ok: register pointer + Point High (z80scc.cpp:1717/2334)\n");
}

void testFirmwareIsrIdiom()
{
    // The 341-0358-A dump's IRQ handler at $EE13 does exactly this:
    //   LDA #$03 / STA $7502 / NOP / NOP / LDA $7502   -> read RR3
    //   LDA #$10 / STA $7500 / LDA #$30 / STA $7500    -> WR0 commands
    // $7502 is channel A control and $7500 channel B control under the
    // card's ab_dc wiring.
    DrivenScc scc;

    // Arm something so RR3 is non-zero: MIE + Rx interrupt on all characters.
    writeReg(scc, A, 9, 0x08);              // WR9 MIE, no reset command
    writeReg(scc, A, 3, 0xC1);              // WR3 Rx enable, 8 bits
    writeReg(scc, A, 1, 0x10);              // WR1 Rx int on all characters
    scc.receiveByte(A, 0x55);

    // RR3 bit 5 = channel A Rx IP.
    scc.writeAbDc(2, 0x03);                 // STA $7502 with #$03
    const uint8_t rr3 = scc.readAbDc(2);    // LDA $7502
    assert((rr3 & 0x20) != 0);
    assert(scc.intAsserted());

    // Channel B's control port answers 0 for RR3 — the register only
    // exists in channel A.
    scc.writeAbDc(0, 0x03);
    assert(scc.readAbDc(0) == 0x00);

    // Drain the character; the Rx IP bit goes away with the FIFO.
    assert(scc.readAbDc(3) == 0x55);        // LDA $7503 = channel A data
    scc.writeAbDc(2, 0x03);
    assert((scc.readAbDc(2) & 0x20) == 0);
    assert(!scc.intAsserted());
    std::printf("  ok: card firmware ISR idiom (RR3 poll + channel-A-only)\n");
}

void testBaudRateGenerator()
{
    DrivenScc scc;
    scc.setPclk(Scc8530Device::kDefaultPclk);   // 3.6864 MHz

    const uint16_t tc = timeConstant(Scc8530Device::kDefaultPclk, 9600, 16);
    assert(tc == 10);

    writeReg(scc, A, 4, 0x44);              // WR4: x16 clock, 1 stop bit
    writeReg(scc, A, 11, 0x50);                         // Rx + Tx clock from BRG
    writeReg(scc, A, 12, static_cast<uint8_t>(tc & 0xFF));
    writeReg(scc, A, 13, static_cast<uint8_t>(tc >> 8));
    writeReg(scc, A, 14, 0x03);                         // BRG source PCLK, enable

    assert(scc.txRate(A) == 9600);
    assert(scc.rxRate(A) == 9600);

    // Disabling the BRG stops both clocks (z80scc.cpp:2288).
    writeReg(scc, A, 14, 0x02);
    assert(scc.txRate(A) == 0);
    std::printf("  ok: BRG time constant 10 -> 9600 baud at 3.6864 MHz x16\n");
}

void testLoopbackTiming()
{
    DrivenScc scc;
    scc.setPclk(Scc8530Device::kDefaultPclk);

    const uint16_t tc = timeConstant(Scc8530Device::kDefaultPclk, 9600, 16);
    writeReg(scc, A, 4, 0x44);      // x16, 1 stop bit, no parity
    writeReg(scc, A, 3, 0xC1);      // Rx enable, 8 bits
    writeReg(scc, A, 11, 0x50);     // Rx + Tx clock from BRG
    writeReg(scc, A, 12, static_cast<uint8_t>(tc & 0xFF));
    writeReg(scc, A, 13, static_cast<uint8_t>(tc >> 8));
    writeReg(scc, A, 14, 0x13);     // local loopback + BRG source PCLK + enable
    writeReg(scc, A, 5, 0x68);      // Tx enable, 8 bits

    std::vector<uint8_t> sent;
    scc.setTxCallback([&](int ch, uint8_t d) { assert(ch == A); sent.push_back(d); });

    scc.dataWrite(A, 0x41);
    assert(scc.txBusy(A));
    // The one-slot transmit buffer emptied into the shift register, so TBE
    // is set again straight away (z80scc.cpp:2519).
    assert((scc.peekRr(A, 0) & 0x04) != 0);
    assert((scc.peekRr(A, 1) & 0x01) == 0);     // ALL SENT cleared

    // A 10-bit frame at 9600 baud is 1041.6 us; one PCLK tick short of it
    // must not complete.
    const uint64_t frameCycles = (10ull * Scc8530Device::kDefaultPclk) / 9600ull;
    scc.tick(frameCycles - 1);
    assert(sent.empty());
    assert(scc.txBusy(A));

    scc.tick(2);
    assert(sent.size() == 1 && sent[0] == 0x41);
    assert(!scc.txBusy(A));
    assert((scc.peekRr(A, 1) & 0x01) != 0);     // ALL SENT

    // Loopback fed it straight back into the receiver.
    assert(scc.rxFifoCount(A) == 1);
    assert((scc.peekRr(A, 0) & 0x01) != 0);     // Rx Character Available
    assert(scc.dataRead(A) == 0x41);
    assert(scc.rxFifoCount(A) == 0);
    assert((scc.peekRr(A, 0) & 0x01) == 0);
    std::printf("  ok: local loopback delivers one byte per frame time\n");
}

void testReceiveFifoOverrun()
{
    DrivenScc scc;
    writeReg(scc, A, 3, 0xC1);      // Rx enable

    // The NMOS 8530 has a 3-byte receive FIFO. MAME's ring keeps one slot
    // as the full/empty discriminator, so master sizes it 3 + 1
    // (z80scc.cpp:1060-1062): three bytes fit and the FOURTH overruns. The
    // 588eeb33 pin sized the ring 3 and overran on the chip's third byte.
    scc.receiveByte(A, 0x10);
    scc.receiveByte(A, 0x20);
    scc.receiveByte(A, 0x30);
    assert(scc.rxFifoCount(A) == 3);
    assert((scc.peekRr(A, 0) & 0x01) != 0);     // Rx Character Available

    scc.receiveByte(A, 0x40);
    assert(scc.rxFifoCount(A) == 3);            // dropped, not queued

    // The overrunning character overwrites the NEWEST entry, which carries
    // the Overrun flag: "only the character that has been written over is
    // flagged" (Zilog SCC/ESCC User Manual, RR1 D5; MAME master writes the
    // newest slot too). POM2 used to park it in the ring's unused sentinel,
    // where the next write cleared it — an overrun was never reported.
    assert(scc.dataRead(A) == 0x10);
    assert(scc.dataRead(A) == 0x20);
    // RR1 describes the character at the EXIT, before it is read (manual
    // p. 47) — so the flag shows here, ahead of the flagged read.
    assert((scc.peekRr(A, 1) & 0x20) != 0);
    assert(scc.dataRead(A) == 0x40);
    assert((scc.peekRr(A, 1) & 0x20) != 0 && "the overrun reached RR1");
    assert(scc.rxFifoCount(A) == 0);
    assert((scc.peekRr(A, 0) & 0x01) == 0);

    // [B] Zilog SCC User's Manual 1992 p. 8-3: reading an empty FIFO, "you
    // read the last character in the buffer". MAME returns 0.
    assert(scc.dataRead(A) == 0x40 && scc.dataRead(A) == 0x40);
    assert(scc.rxFifoCount(A) == 0 && !(scc.peekRr(A, 0) & 0x01));
    scc.receiveByte(A, 0x50);
    assert(scc.dataRead(A) == 0x50 && scc.dataRead(A) == 0x50);
    std::printf("  ok: 3-deep Rx FIFO; an overrun flags the overwritten character\n");
}

void testErrorResetStepsFifo()
{
    // WR0 Error Reset releases only a character the FIFO is HOLDING — one
    // with a special condition, in "Rx Int on First Character" / "Special
    // Condition only" (Zilog manual, Error Reset and WR1 D4-D3). It used to
    // step the FIFO whenever it was non-empty, throwing away a good,
    // unread character.
    DrivenScc scc;
    writeReg(scc, A, 3, 0xC1);
    scc.receiveByte(A, 0x11);
    scc.receiveByte(A, 0x22);
    assert(scc.rxFifoCount(A) == 2);
    scc.controlWrite(A, 0x30);      // WR0 Error Reset — nothing held
    assert(scc.rxFifoCount(A) == 2 && "Error Reset dropped a good character");
    assert(scc.dataRead(A) == 0x11 && scc.dataRead(A) == 0x22);

    // Special Condition only (WR1 D4-D3 = 11): an overrun character is held
    // after its read, until Error Reset.
    writeReg(scc, A, 1, 0x18);
    for (uint8_t b : { 0x31, 0x32, 0x33, 0x34 }) scc.receiveByte(A, b);
    assert(scc.dataRead(A) == 0x31 && scc.dataRead(A) == 0x32);
    assert(scc.dataRead(A) == 0x34);            // the flagged one
    assert(scc.rxFifoCount(A) == 1 && "mode 11 holds the special character");
    scc.controlWrite(A, 0x30);
    assert(scc.rxFifoCount(A) == 0);
    assert((scc.peekRr(A, 1) & 0x20) == 0 && "Error Reset clears RR1's error bits");
    std::printf("  ok: WR0 Error Reset releases only a held character\n");
}

void testInterruptVectorAndIus()
{
    DrivenScc scc;

    bool line = false;
    scc.setIntCallback([&](bool s) { line = s; });

    writeReg(scc, A, 2, 0x20);
    assert(readReg(scc, A, 2) == 0x20);
    writeReg(scc, B, 2, 0x30);      // both channels program the same vector
    assert(readReg(scc, A, 2) == 0x30);
    writeReg(scc, A, 9, 0x09);      // WR9 MIE + VIS (vector includes status)
    writeReg(scc, A, 3, 0xC1);      // Rx enable
    writeReg(scc, A, 1, 0x10);      // Rx interrupt on all characters

    assert(!line);
    scc.receiveByte(A, 0x7E);
    assert(line);
    assert(scc.intAsserted());

    // Channel A Receive Character Available is status 110 -> V3-V1 = 6,
    // so the modified vector is 0x30 | (6 << 1) = 0x3C. RR2 read from
    // channel B carries the modification (z80scc.cpp:1465).
    assert(scc.peekRr(B, 2) == 0x3C);
    assert(scc.intAck() == 0x3C);

    // The ack set IUS, which blocks lower-priority requests but leaves
    // /INT asserted for this one.
    assert(scc.peekRr(A, 3) == 0x20);

    // Reset Highest IUS is the last act of the service routine.
    scc.controlWrite(A, 0x38);
    assert(scc.intAsserted());      // the character is still in the FIFO
    assert(scc.dataRead(A) == 0x7E);
    assert(!scc.intAsserted());
    assert(!line);

    // With MIE clear nothing may interrupt at all — but the IP bit still
    // lands in RR3 for a polling driver (MAME master z80scc.cpp:750-754).
    writeReg(scc, A, 9, 0x01);
    scc.receiveByte(A, 0x22);
    assert(!scc.intAsserted());
    assert(!line);
    assert(scc.peekRr(A, 3) == 0x20);
    std::printf("  ok: vector modification, IUS, MIE gate\n");
}

void testZeroCountInterrupt()
{
    DrivenScc scc;
    scc.setPclk(Scc8530Device::kDefaultPclk);

    int extInts = 0;
    scc.setIntCallback([&](bool s) { if (s) extInts++; });

    writeReg(scc, A, 9, 0x08);      // MIE
    writeReg(scc, A, 1, 0x01);      // external/status interrupt enable
    writeReg(scc, A, 4, 0x44);      // x16
    writeReg(scc, A, 12, 0x0A);
    writeReg(scc, A, 13, 0x00);
    writeReg(scc, A, 15, 0xFA);     // WR15 with Zero Count armed
    writeReg(scc, A, 14, 0x03);     // BRG source PCLK + enable

    // The Zero Count timer runs at the undivided BRG output:
    // 3686400 / (2 + 10) = 307200 Hz. One tick of PCLK/307200 cycles.
    const uint64_t period = Scc8530Device::kDefaultPclk / 307200ull;
    assert(period == 12);
    scc.tick(period - 1);
    assert(extInts == 0);
    scc.tick(1);
    assert(extInts == 1);
    assert((scc.peekRr(A, 3) & 0x08) != 0);     // channel A Ext/Status IP
    std::printf("  ok: Zero Count fires at the undivided BRG rate\n");
}

void testModemPinsAndExtStatusLatch()
{
    DrivenScc scc;
    writeReg(scc, A, 9, 0x08);      // MIE
    writeReg(scc, A, 1, 0x01);      // external/status interrupts enabled
    writeReg(scc, A, 15, 0xF8);     // DCD, SYNC, CTS, Tx EOM, Break/Abort armed

    // /DCD is active low: dcdW(false) asserts it and sets RR0 D3.
    assert((scc.peekRr(A, 0) & 0x08) == 0);
    scc.dcdW(A, false);
    assert((scc.peekRr(A, 0) & 0x08) != 0);
    assert(scc.intAsserted());
    assert((scc.peekRr(A, 3) & 0x08) != 0);     // channel A Ext/Status IP

    // While the latch is up, RR0 reports the LATCHED state, not the pin:
    // a second change is captured but not shown until the latch is released
    // (z80scc.cpp:1434).
    scc.ctsW(A, false);
    assert((scc.peekRr(A, 0) & 0x20) == 0);     // CTS change hidden by the latch

    // Reset External/Status Interrupt only releases the latch when nothing
    // else has changed meanwhile. CTS moved while the latch was up, so
    // `update_extint` reports work outstanding and the latch STAYS
    // (z80scc.cpp:1178-1188) — but it also advances the latched copy of RR0 to
    // the current pin state ("Update latched value to match current status",
    // z80scc.cpp:1189-1197), which is what makes the CTS change visible and
    // the NEXT reset able to finish.
    scc.controlWrite(A, 0x10);
    assert((scc.peekRr(A, 0) & 0x20) != 0);     // the CTS pin shows through now
    assert((scc.peekRr(A, 3) & 0x08) != 0);     // …but the IP bit is still up
    assert(scc.intAsserted());

    // …and the SECOND Reset Ext/Status DOES release it. That advance is the
    // half POM2 was missing: without the else branch `extint_states` stayed at
    // the pre-change value for ever, so the difference never went away, the
    // Ext/Status IP bit never cleared, and an ISR written as "Reset
    // Ext/Status, re-read RR0, are we done?" — the Workstation Card ROM's, at
    // $EE13 — never left the loop.
    scc.controlWrite(A, 0x10);
    assert((scc.peekRr(A, 3) & 0x08) == 0);     // Ext/Status IP released
    assert(!scc.intAsserted());

    // With a single condition, the same command does release it and clears
    // the Ext/Status IP bit in RR3.
    DrivenScc scc1;
    writeReg(scc1, A, 9, 0x08);
    writeReg(scc1, A, 1, 0x01);
    writeReg(scc1, A, 15, 0xF8);
    scc1.dcdW(A, false);
    assert(scc1.intAsserted());
    assert((scc1.peekRr(A, 3) & 0x08) != 0);
    scc1.controlWrite(A, 0x10);
    assert((scc1.peekRr(A, 3) & 0x08) == 0);
    assert(!scc1.intAsserted());

    // [B] Am8530H/Am85C30 Technical Manual (AMD, 1992) § DCD and § CTS:
    // "if Auto Enables is on and the DCD pin is HIGH the receiver will be
    // disabled; while the DCD pin is LOW the receiver will be enabled. Note,
    // however, that in all modes of operation, the Receiver Enable bit must
    // be set before the DCD pin can be used in this manner." Same wording
    // for CTS and the transmitter. So the pins **gate** the software
    // enables; they do not set them. POM2 used to set WR3 D0 / WR5 D3 from
    // the pin, as MAME did before `c80d0854` — an enable a driver had
    // cleared came back on its own. `parite-z80scc-2026-11-01.md`.
    DrivenScc scc2;
    writeReg(scc2, A, 3, 0x20);     // Auto Enables, Rx DISABLED
    scc2.dcdW(A, false);            // /DCD active
    assert((scc2.peekWr(A, 3) & 0x01) == 0 &&
           "an active /DCD must not set the Rx Enable bit by itself");
    scc2.receiveByte(A, 0x11);
    assert(scc2.rxFifoCount(A) == 0 && "Rx Enable was never set: nothing is received");

    // With Rx Enable set, the pin gates: inactive /DCD closes the receiver,
    // active /DCD opens it, and neither touches WR3.
    writeReg(scc2, A, 3, 0xE1);     // Auto Enables + Rx Enable, 8 bits
    scc2.dcdW(A, true);             // /DCD inactive
    scc2.receiveByte(A, 0x22);
    assert(scc2.rxFifoCount(A) == 0 && "inactive /DCD gates the receiver off");
    scc2.dcdW(A, false);            // /DCD active again
    scc2.receiveByte(A, 0x33);
    assert(scc2.rxFifoCount(A) == 1 && scc2.dataRead(A) == 0x33);
    assert((scc2.peekWr(A, 3) & 0x21) == 0x21 && "the pin never rewrites WR3");

    // Transmitter, same rule: an inactive /CTS holds the character back, and
    // /CTS going active releases it without WR5 ever being rewritten.
    DrivenScc scc2b;
    scc2b.setPclk(Scc8530Device::kDefaultPclk);
    const uint16_t tc2 = timeConstant(Scc8530Device::kDefaultPclk, 9600, 16);
    writeReg(scc2b, A, 4, 0x44);
    writeReg(scc2b, A, 11, 0x50);
    writeReg(scc2b, A, 12, static_cast<uint8_t>(tc2 & 0xFF));
    writeReg(scc2b, A, 13, static_cast<uint8_t>(tc2 >> 8));
    writeReg(scc2b, A, 14, 0x03);   // BRG on, no loopback, no auto echo
    writeReg(scc2b, A, 3, 0x20);    // Auto Enables
    writeReg(scc2b, A, 5, 0x68);    // Tx Enable, 8 bits
    std::vector<uint8_t> out2;
    scc2b.setTxCallback([&](int, uint8_t d) { out2.push_back(d); });
    const uint64_t frame2 = (10ull * Scc8530Device::kDefaultPclk) / 9600ull;

    scc2b.ctsW(A, true);            // /CTS inactive
    scc2b.dataWrite(A, 0x44);
    scc2b.tick(3 * frame2);
    assert(out2.empty() && "an inactive /CTS holds the transmitter under Auto Enables");
    assert((scc2b.peekWr(A, 5) & 0x08) != 0 && "WR5 D3 was set by the driver, not the pin");

    scc2b.ctsW(A, false);           // /CTS active — resume_transmit()
    scc2b.tick(2 * frame2);
    assert(out2.size() == 1 && out2[0] == 0x44 &&
           "/CTS going active releases the held character");

    // /SYNC drives RR0 D4 unless WR11 D7 has claimed the pin for the crystal.
    DrivenScc scc3;
    scc3.syncW(A, false);
    assert((scc3.peekRr(A, 0) & 0x10) != 0);
    writeReg(scc3, B, 11, 0x80);    // crystal on /RTxC-/SYNC for channel B
    scc3.syncW(B, false);
    assert((scc3.peekRr(B, 0) & 0x10) == 0);
    std::printf("  ok: CTS/DCD/SYNC pins, Ext/Status latch, Auto Enables\n");
}

void testRtsDtrAndWreqPins()
{
    DrivenScc scc;
    std::vector<std::pair<int, bool>> rts, dtr, wreq;
    scc.setRtsCallback([&](int c, bool st) { rts.emplace_back(c, st); });
    scc.setDtrCallback([&](int c, bool st) { dtr.emplace_back(c, st); });
    scc.setWreqCallback([&](int c, bool st) { wreq.emplace_back(c, st); });

    // WR5 D1 sets /RTS low, D7 sets /DTR low — both inverted on the pin.
    writeReg(scc, A, 5, 0x82);
    assert(!rts.empty() && rts.back().first == A && rts.back().second == false);
    assert(!dtr.empty() && dtr.back().second == false);

    writeReg(scc, A, 5, 0x00);
    assert(rts.back().second == true);
    assert(dtr.back().second == true);

    // WR14 D2 repurposes /DTR as the DMA request pin, which then follows
    // Tx Buffer Empty instead of WR5 D7 (z80scc.cpp:3015).
    writeReg(scc, A, 14, 0x34);
    dtr.clear();
    writeReg(scc, A, 1, 0x00);
    assert(!dtr.empty() && dtr.back().second == false);   // TBE set -> /DTR low

    // WR1 D7|D6 arm /W//REQ as a request line on the transmitter.
    writeReg(scc, A, 5, 0x08);      // Tx enable
    wreq.clear();
    writeReg(scc, A, 1, 0xC0);
    assert(!wreq.empty() && wreq.back().second == false);
    std::printf("  ok: /RTS, /DTR and /W//REQ pin drivers\n");
}

void testWr8IsTheTransmitBuffer()
{
    // WR8 is the transmit buffer: writing it through the register pointer
    // is the same as writing the data port (z80scc.cpp:2007).
    DrivenScc scc;
    scc.setPclk(Scc8530Device::kDefaultPclk);
    const uint16_t tc = timeConstant(Scc8530Device::kDefaultPclk, 9600, 16);
    writeReg(scc, A, 4, 0x44);
    writeReg(scc, A, 3, 0xC1);
    writeReg(scc, A, 11, 0x50);
    writeReg(scc, A, 12, static_cast<uint8_t>(tc & 0xFF));
    writeReg(scc, A, 13, 0x00);
    writeReg(scc, A, 14, 0x03);
    writeReg(scc, A, 5, 0x68);

    std::vector<uint8_t> sent;
    scc.setTxCallback([&](int, uint8_t d) { sent.push_back(d); });

    writeReg(scc, A, 8, 0x5A);
    assert(scc.txBusy(A));
    scc.tick(10ull * Scc8530Device::kDefaultPclk / 9600ull);
    assert(sent.size() == 1 && sent[0] == 0x5A);

    // A byte written with the transmitter disabled sits in the buffer and
    // clears TBE; nothing leaves the chip.
    writeReg(scc, A, 5, 0x60);      // Tx disable
    sent.clear();
    scc.dataWrite(A, 0x11);
    assert((scc.peekRr(A, 0) & 0x04) == 0);     // TBE clear: buffer full
    scc.tick(100000);
    assert(sent.empty());
    std::printf("  ok: WR8 is the transmit buffer; a disabled Tx holds it\n");
}

void testBusOrderings()
{
    // ab_dc (Workstation Card): 0 = B ctl, 1 = B data, 2 = A ctl, 3 = A data.
    DrivenScc scc;
    writeReg(scc, A, 3, 0xC1);
    writeReg(scc, B, 3, 0xC1);
    scc.receiveByte(A, 0xAA);
    scc.receiveByte(B, 0xBB);
    assert(scc.readAbDc(3) == 0xAA);
    assert(scc.readAbDc(1) == 0xBB);

    // dc_ab: 0 = B ctl, 1 = A ctl, 2 = B data, 3 = A data.
    DrivenScc scc2;
    writeReg(scc2, A, 3, 0xC1);
    writeReg(scc2, B, 3, 0xC1);
    scc2.receiveByte(A, 0xAA);
    scc2.receiveByte(B, 0xBB);
    assert(scc2.readDcAb(3) == 0xAA);
    assert(scc2.readDcAb(2) == 0xBB);
    std::printf("  ok: ab_dc and dc_ab pin orderings (z80scc.cpp:903/946)\n");
}

void testWr9Resets()
{
    DrivenScc scc;
    writeReg(scc, A, 4, 0x44);
    writeReg(scc, B, 4, 0x44);

    // Channel B reset leaves channel A alone (z80scc.cpp:2024). WR4 on a
    // reset is XXXXX1XX — only D2 is forced (Zilog manual, "Register reset
    // value" table, p. 35); POM2 used to write $04 over the whole register.
    writeReg(scc, A, 4, 0x40);
    writeReg(scc, B, 4, 0x40);
    writeReg(scc, A, 9, 0x40);
    assert(scc.peekWr(B, 4) == 0x44);   // D2 forced, the rest kept
    assert(scc.peekWr(A, 4) == 0x40);   // channel A untouched

    // Force Hardware Reset restores the device-wide values and takes the
    // MIE / Status-High / DLC bits from the command byte itself; NV and VIS
    // (D1/D0) are KEPT — WR9 resets to 110000xx — so $C9 keeps VIS.
    writeReg(scc, A, 4, 0x40);
    writeReg(scc, A, 9, 0xC9);          // hardware reset + MIE + VIS
    assert(scc.peekWr(A, 4) == 0x44);
    assert(scc.peekWr(A, 11) == 0x08);
    assert((scc.peekWr(A, 9) & 0x08) != 0);
    assert((scc.peekWr(A, 9) & 0x01) != 0 && "a hardware reset cleared VIS");
    std::printf("  ok: WR9 channel and hardware reset commands\n");
}

void testSdlcFraming()
{
    // SDLC is the one part of this device that is NOT a MAME port — MAME
    // logs "SDLC - not implemented" — so it gets pinned harder, from the
    // Zilog manual's own description of how a frame opens and closes.
    DrivenScc scc;
    scc.setPclk(Scc8530Device::kDefaultPclk);
    scc.setRtxc(A, Scc8530Device::kDefaultPclk);

    // What the Workstation Card's firmware actually programs: WR4 = $20 is
    // SDLC with the x1 clock, WR12/13 = 6 gives 230400 from a 3.6864 MHz
    // crystal, WR11 = $F2 takes the receive clock from the DPLL.
    writeReg(scc, A, 4, 0x20);
    assert(scc.sdlcMode(A));
    assert(!scc.sdlcMode(B));
    writeReg(scc, A, 11, 0x52);     // Rx from BRG (the DPLL is not modelled)
    writeReg(scc, A, 12, 0x06);
    writeReg(scc, A, 13, 0x00);
    writeReg(scc, A, 14, 0x01);     // BRG on, source /RTxC
    assert(scc.txRate(A) == 230400);
    writeReg(scc, A, 3, 0xC9);      // Rx enable, 8 bits, Rx CRC enable
    writeReg(scc, A, 5, 0x69);      // Tx enable, 8 bits, Tx CRC enable

    std::vector<std::vector<uint8_t>> frames;
    scc.setFrameCallback([&](int ch, const std::vector<uint8_t>& f) {
        assert(ch == A); frames.push_back(f);
    });
    // Bytes must NOT come out one at a time in a framed mode.
    scc.setTxCallback([](int, uint8_t) { assert(false && "SDLC emits frames"); });

    // A byte on an SDLC line is exactly 8 bit times at 230400 with the x1
    // clock — no start bit and no stop bit, unlike the async path.
    const uint64_t byteCycles = (8ull * Scc8530Device::kDefaultPclk) / 230400ull;
    scc.dataWrite(A, 0x00);
    scc.tick(byteCycles - 1);
    assert(scc.txBusy(A) && "one tick short of a byte time");
    scc.tick(1);
    assert(!scc.txBusy(A) && "an SDLC byte is 8 bit times exactly");
    scc.controlWrite(A, 0x18);      // abort the probe frame
    assert(scc.txFrameSize(A) == 0);

    // [B] Zilog SCC User's Manual 1992 p. 4-20: WR4 D0 appends a parity bit to
    // every character here too, though SDLC does not normally use it.
    writeReg(scc, A, 4, 0x21);
    scc.dataWrite(A, 0x00);
    scc.tick(byteCycles);
    assert(scc.txBusy(A) && "the parity bit is still on the line");
    scc.tick(byteCycles / 8);
    assert(!scc.txBusy(A) && "nine bit times with parity");
    scc.controlWrite(A, 0x18);
    writeReg(scc, A, 4, 0x20);
    assert(scc.txFrameSize(A) == 0);

    // A driver loads the first byte, then clears the Tx Underrun/EOM latch
    // so the underrun at the END of the frame means End Of Message, then
    // feeds the rest one byte per Tx Buffer Empty.
    scc.dataWrite(A, 0xAA);
    scc.controlWrite(A, 0xC0);      // Reset Tx Underrun/EOM — arms the close
    assert((scc.peekRr(A, 0) & 0x40) == 0);

    for (uint8_t b : { 0xBB, 0xCC }) {
        // The one-slot buffer has to drain first; writing early is discarded
        // by the chip, which is exactly what a real driver must avoid.
        while (!(scc.peekRr(A, 0) & 0x04)) scc.tick(1);
        scc.dataWrite(A, b);
    }
    scc.tick(byteCycles * 4);       // let it underrun

    assert(frames.size() == 1);
    assert(frames[0] == (std::vector<uint8_t>{0xAA, 0xBB, 0xCC}));
    assert((scc.peekRr(A, 0) & 0x40) != 0 && "Tx Underrun/EOM should be set");
    assert(scc.txFrameSize(A) == 0);
    std::printf("  ok: SDLC frame closes on the armed transmit underrun\n");

    // Send Abort destroys the frame in flight rather than delivering it.
    // The abort has to land while a byte is still in the shift register:
    // once the transmitter underruns with the latch armed, the frame is
    // already gone — which is itself the behaviour a one-byte frame relies
    // on.
    frames.clear();
    scc.controlWrite(A, 0xC0);
    scc.dataWrite(A, 0x11);
    scc.dataWrite(A, 0x22);         // the one-slot buffer, filled behind it
    scc.tick(byteCycles);           // $11 shifted out, $22 now in flight
    assert(scc.txFrameSize(A) == 1);
    assert(scc.txBusy(A));
    scc.controlWrite(A, 0x18);      // WR0 Send Abort
    assert(scc.txFrameSize(A) == 0);
    assert(!scc.txBusy(A));
    scc.tick(byteCycles * 4);
    assert(frames.empty());
    std::printf("  ok: Send Abort destroys the frame in flight\n");

    // A driver that never lets the transmitter underrun must not grow POM2's
    // heap without bound. The chip buffers nothing — its bytes are already on
    // the wire — but this seam delivers a frame whole, so the buffer needs a
    // ceiling, and the ceiling is past any legal LocalTalk frame (3-byte LLAP
    // header + 600 data bytes). Reaching it aborts the frame the way WR0's
    // Send Abort does, rather than delivering a frame nothing could have sent.
    frames.clear();
    scc.controlWrite(A, 0xC0);          // arm the close, then never allow it
    for (std::size_t i = 0; i < Scc8530Device::kMaxTxFrameBytes + 64; ++i) {
        while (!(scc.peekRr(A, 0) & 0x04)) scc.tick(1);
        scc.dataWrite(A, static_cast<uint8_t>(i & 0xFF));
        assert(scc.txFrameSize(A) <= Scc8530Device::kMaxTxFrameBytes);
    }
    for (const auto& f : frames)
        assert(f.size() <= Scc8530Device::kMaxTxFrameBytes);
    assert((scc.peekRr(A, 0) & 0x40) != 0 &&
           "the abort sets Tx Underrun/EOM, as Send Abort does");
    // Clean up before the next case: drain the byte still in the shift
    // register (and the one behind it) so the transmit buffer is free again,
    // then abort whatever frame those bytes opened.
    scc.tick(byteCycles * 4);
    scc.controlWrite(A, 0x18);
    assert(scc.txFrameSize(A) == 0);
    std::printf("  ok: an unending SDLC frame is capped, not grown for ever\n");

    // And a one-byte frame is legal: the underrun comes the moment the byte
    // leaves the shift register, the frame two bytes of CRC later.
    frames.clear();
    scc.controlWrite(A, 0xC0);
    scc.dataWrite(A, 0x5A);
    scc.tick(byteCycles);
    assert(frames.empty() && (scc.peekRr(A, 0) & 0x40) != 0);
    scc.tick(byteCycles * 2);
    assert(frames.size() == 1 && frames[0] == (std::vector<uint8_t>{0x5A}));
    std::printf("  ok: a one-byte SDLC frame closes on its own underrun\n");
}

void testSdlcReceive()
{
    DrivenScc scc;
    writeReg(scc, A, 9, 0x08);      // MIE
    writeReg(scc, A, 4, 0x20);      // SDLC
    // Enter Hunt (WR3 D4) is how a driver arms the receiver for the next
    // opening flag — the Workstation Card's firmware writes WR3 = $DD, which
    // carries exactly that bit.
    writeReg(scc, A, 3, 0xD1);      // Rx enable, 8 bits, enter hunt
    writeReg(scc, A, 1, 0x10);      // Rx interrupt on all characters
    assert((scc.peekRr(A, 0) & 0x10) != 0 && "Enter Hunt sets Sync/Hunt");

    const uint8_t frame[] = { 0x21, 0x01, 0x81 };
    // The abort that ends the frame sets it again, once the frame is in: Zilog
    // 1992 pp. 2-31, 4-27, 5-7 against p. 5-22 (Scc8530Device::pumpRxPending).
    scc.receiveFrame(A, frame, 2);          // a two-byte frame
    assert((scc.peekRr(A, 0) & 0x10) == 0 && "the opening flag clears hunt");
    // Data, then the two FCS bytes (Zilog manual pp. 123-124): four bytes
    // through a 3-deep FIFO, the last one waiting for room.
    assert(scc.rxFifoCount(A) == 3);

    assert(scc.dataRead(A) == 0x21);
    assert((scc.peekRr(A, 1) & 0x80) == 0 && "not the end yet");
    assert(scc.dataRead(A) == 0x01);
    const uint8_t fcs1 = scc.dataRead(A);
    assert((scc.peekRr(A, 0) & 0x10) != 0 && "the frame's abort sets hunt");
    // RR1 describes the EXIT character before it is read: the second FCS
    // byte, with End Of Frame and the no-residue code.
    assert((scc.peekRr(A, 1) & 0x80) != 0 && "End Of Frame, ahead of the read");
    assert((scc.peekRr(A, 1) & 0x0E) == 0x06 && "residue: no residue, 8 bits");
    const uint8_t fcs2 = scc.dataRead(A);
    {
        // A valid FCS: the CRC over data + FCS is the CCITT residue $F0B8.
        uint16_t crc = 0xFFFF;
        for (uint8_t b : { uint8_t(0x21), uint8_t(0x01), fcs1, fcs2 }) {
            crc ^= b;
            for (int k = 0; k < 8; ++k) crc = uint16_t((crc >> 1) ^ ((crc & 1) ? 0x8408 : 0));
        }
        assert(crc == 0xF0B8 && "the FCS bytes are the line's CRC-CCITT");
    }
    // "Rx Int on All Characters" (WR1 D4-D3 = 10) does not HOLD a special
    // condition (Zilog manual, WR1 / Error Reset); RR1 keeps End Of Frame
    // until Error Reset.
    assert(scc.rxFifoCount(A) == 0 && "mode 10 does not hold the character");
    assert((scc.peekRr(A, 1) & 0x80) != 0);
    scc.controlWrite(A, 0x30);              // WR0 Error Reset
    assert((scc.peekRr(A, 1) & 0x80) == 0);

    // "Special Condition only" (11) HOLDS it until Error Reset.
    writeReg(scc, A, 1, 0x18);
    scc.receiveFrame(A, frame, 2);
    for (int k = 0; k < 4; ++k) (void)scc.dataRead(A);
    assert(scc.rxFifoCount(A) == 1 && "mode 11 holds the special character");
    scc.controlWrite(A, 0x30);
    assert(scc.rxFifoCount(A) == 0);
    std::printf("  ok: SDLC frames carry their FCS; End Of Frame is held in 01/11 only\n");

    // A frame received with a bad FCS raises the CRC error bit — on the
    // frame's last character, the second FCS byte.
    DrivenScc bad;
    writeReg(bad, A, 4, 0x20);
    writeReg(bad, A, 3, 0xC1);
    const uint8_t one[] = { 0x55 };
    bad.receiveFrame(A, one, 1, /*crcError=*/true);
    assert(bad.dataRead(A) == 0x55);
    assert((bad.peekRr(A, 1) & 0x40) == 0 && "the error is on the frame's END");
    (void)bad.dataRead(A);
    assert((bad.peekRr(A, 1) & 0x40) != 0 && "CRC/framing error");
    std::printf("  ok: a bad FCS reaches RR1\n");

    // Address search: only WR6 or the $FF broadcast opens the receiver.
    DrivenScc addr;
    writeReg(addr, A, 4, 0x20);
    writeReg(addr, A, 6, 0x42);             // this node's SDLC address
    writeReg(addr, A, 3, 0xD5);             // Rx enable + address search + hunt
    const uint8_t other[]  = { 0x99, 0x01 };
    const uint8_t mine[]   = { 0x42, 0x02 };
    const uint8_t bcast[]  = { 0xFF, 0x03 };
    addr.receiveFrame(A, other, 2);
    assert(addr.rxFifoCount(A) == 0 && "a frame for another node is ignored");
    assert((addr.peekRr(A, 0) & 0x10) != 0 && "and it stays in hunt");
    addr.receiveFrame(A, mine, 2);
    assert(addr.rxFifoCount(A) == 3);       // 2 data + FCS, 3-deep
    assert(addr.dataRead(A) == 0x42);
    for (int k = 0; k < 3; ++k) (void)addr.dataRead(A);   // the rest + FCS
    addr.controlWrite(A, 0x30);
    addr.receiveFrame(A, bcast, 2);
    assert(addr.rxFifoCount(A) == 3);
    std::printf("  ok: SDLC address search accepts WR6 and the broadcast\n");

    // Outside SDLC, and with the receiver off, frames are not accepted.
    DrivenScc async;
    writeReg(async, A, 4, 0x44);            // async
    writeReg(async, A, 3, 0xC1);
    async.receiveFrame(A, one, 1);
    assert(async.rxFifoCount(A) == 0);
    DrivenScc off;
    writeReg(off, A, 4, 0x20);
    off.receiveFrame(A, one, 1);
    assert(off.rxFifoCount(A) == 0);
    std::printf("  ok: frames need SDLC and an enabled receiver\n");

    // The return to hunt interrupts like the other edge, with WR15 D4 set.
    DrivenScc edge;
    writeReg(edge, A, 9, 0x08);
    writeReg(edge, A, 4, 0x20);
    writeReg(edge, A, 3, 0xD1);             // enter hunt, before WR15 arms it
    writeReg(edge, A, 15, 0x10);
    writeReg(edge, A, 1, 0x01);             // Ext/Status interrupts
    edge.receiveFrame(A, frame, 2);         // the opening flag: hunt 1 -> 0
    assert((edge.peekRr(A, 3) & 0x08) != 0);
    edge.controlWrite(A, 0x10);             // Reset Ext/Status
    assert((edge.peekRr(A, 3) & 0x08) == 0);
    (void)edge.dataRead(A);                 // room for the last byte, then the abort
    assert((edge.peekRr(A, 3) & 0x08) != 0 && "the abort's hunt edge interrupts");
}

// Bug hunt #8: one bad-FCS frame poisoned a receive-FIFO slot for the rest
// of the session. `receiveFrame` OR'd RR1_CRC_FRAMING_ERROR into the slot
// and nothing ever cleared it — not the next character, not Error Reset —
// so on the Workstation Card's 3-deep FIFO every third clean byte after one
// corrupt LocalTalk frame reported a CRC error and re-locked the FIFO.
void testSdlcCrcErrorDoesNotPoisonTheSlot()
{
    DrivenScc scc;
    writeReg(scc, A, 4, 0x20);
    writeReg(scc, A, 3, 0xC1);
    const uint8_t one[] = { 0xAA };
    scc.receiveFrame(A, one, 1, /*crcError=*/true);
    assert(scc.dataRead(A) == 0xAA);
    (void)scc.dataRead(A);                  // FCS 1
    assert((scc.peekRr(A, 1) & 0x40) != 0 && "the bad frame reports CRC");
    (void)scc.dataRead(A);                  // FCS 2, End Of Frame
    scc.controlWrite(A, 0x30);              // WR0 Error Reset
    assert(scc.rxFifoCount(A) == 0);

    for (uint8_t b : { uint8_t{0x11}, uint8_t{0x22}, uint8_t{0x33}, uint8_t{0x44} }) {
        scc.receiveByte(A, b);
        assert(scc.dataRead(A) == b);
        if ((scc.peekRr(A, 1) & 0x40) != 0 || scc.rxFifoCount(A) != 0) {
            std::printf("  clean byte $%02X reports RR1=$%02X fifo=%d: the slot "
                        "kept the CRC error of a frame long gone\n",
                        b, scc.peekRr(A, 1), scc.rxFifoCount(A));
            assert(false && "a bad FCS poisoned the FIFO slot");
        }
    }
    std::printf("  ok: a bad FCS does not outlive its own character\n");
}

// Bug hunt #8 (ASan): `restoreSnapshot` took one up-front budget of
// 2 x kPerChannel that reserved nothing for either channel's variable-length
// SDLC frame, so a blob whose channel-A frame ran to the last byte let
// channel B read its whole fixed part off the end of the buffer before the
// frame-length check could refuse it. Reached from any truncated .p2s or
// rewind blob through WorkstationCard::loadSnapshotState. The blob is placed
// against a PROT_NONE guard page so the over-read is a crash, not a silent
// read, on every POSIX runner.
void testSnapshotShortBlobIsRefused()
{
    DrivenScc scc;
    std::vector<uint8_t> blob;
    scc.appendSnapshot(blob);
    // Header 5 + global 15 + channel A's fixed part, whose last two bytes are
    // its frame length; the frame runs to the end of the blob, so channel B
    // has nothing left.
    // (81 since the v4 receive ring: 3 x 4 FIFO bytes where v3 had 3 x 3.)
    const size_t lenAt = 5 + 15 + 81;
    assert(blob.size() > lenAt + 2);
    const size_t frameLen = blob.size() - (lenAt + 2);
    blob[lenAt]     = static_cast<uint8_t>(frameLen & 0xFF);
    blob[lenAt + 1] = static_cast<uint8_t>(frameLen >> 8);

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    const long pageL = sysconf(_SC_PAGESIZE);
    const size_t page = pageL > 0 ? static_cast<size_t>(pageL) : 4096;
    void* region = mmap(nullptr, 2 * page, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(region != MAP_FAILED);
    assert(mprotect(static_cast<uint8_t*>(region) + page, page, PROT_NONE) == 0);
    uint8_t* at = static_cast<uint8_t*>(region) + page - blob.size();
    std::memcpy(at, blob.data(), blob.size());
    DrivenScc victim;
    assert(!victim.restoreSnapshot(at, blob.size()) &&
           "a blob with no room for channel B was accepted");
    munmap(region, 2 * page);
#else
    DrivenScc victim;
    assert(!victim.restoreSnapshot(blob.data(), blob.size()));
#endif
    std::printf("  ok: a short snapshot blob is refused without reading past it\n");
}

void testSnapshotRoundTrip()
{
    DrivenScc scc;
    scc.setPclk(Scc8530Device::kDefaultPclk);
    scc.setRtxc(A, Scc8530Device::kDefaultPclk);

    const uint16_t tc = timeConstant(Scc8530Device::kDefaultPclk, 9600, 16);
    writeReg(scc, A, 4, 0x44);
    writeReg(scc, A, 3, 0xC1);
    writeReg(scc, A, 11, 0x50);
    writeReg(scc, A, 12, static_cast<uint8_t>(tc & 0xFF));
    writeReg(scc, A, 13, 0x00);
    // BRG only. Local loopback used to be set here incidentally; it cannot
    // be, because `receiveByte` below is the EXTERNAL pin and local loopback
    // ignores it ([B] AMD Am8530H manual: "in Local Loopback Mode ... RxD is
    // ignored"). Nothing in this test is about loopback — it only needs a
    // populated FIFO and a running BRG.
    writeReg(scc, A, 14, 0x03);
    writeReg(scc, A, 5, 0x68);
    writeReg(scc, A, 9, 0x09);      // MIE + VIS
    writeReg(scc, A, 2, 0x30);
    writeReg(scc, A, 1, 0x10);
    scc.receiveByte(A, 0x33);       // something in the FIFO and an IP bit
    scc.dataWrite(A, 0x44);         // and a byte in the shift register

    std::vector<uint8_t> blob;
    scc.appendSnapshot(blob);
    assert(!blob.empty());

    const uint8_t  rr3  = scc.peekRr(A, 3);
    const uint32_t rate = scc.txRate(A);
    const bool     intL = scc.intAsserted();
    assert(rate == 9600 && rr3 != 0 && intL);

    scc.reset();
    assert(scc.txRate(A) != rate);
    assert(scc.rxFifoCount(A) == 0);

    bool line = intL;
    scc.setIntCallback([&](bool st) { line = st; });
    assert(scc.restoreSnapshot(blob.data(), blob.size()));
    assert(scc.txRate(A) == rate);
    assert(scc.peekRr(A, 3) == rr3);
    assert(scc.rxFifoCount(A) == 1);
    assert(scc.txBusy(A));
    assert(scc.intAsserted() == intL);
    assert(line == intL && "restore must republish the /INT line");
    assert(scc.dataRead(A) == 0x33);

    // Foreign, short and truncated blobs change nothing.
    std::vector<uint8_t> foreign(blob.size(), 0x5A);
    assert(!scc.restoreSnapshot(foreign.data(), foreign.size()));
    assert(!scc.restoreSnapshot(blob.data(), 4));
    assert(!scc.restoreSnapshot(blob.data(), blob.size() - 1));
    assert(scc.txRate(A) == rate);
    std::printf("  ok: snapshot round-trips and rejects foreign blobs\n");
}


// ─── 14. MAME master's interrupt-block fixes (bug hunt 2026-09-29) ───────

namespace {

/// Leave channel `ch` with a Transmit Buffer Empty interrupt pending: Tx
/// interrupts on, transmitter on, one byte loaded straight into the shift
/// register so the buffer is empty again and TBE raises the IP.
void armTxIp(Scc8530Device& scc, int ch)
{
    writeReg(scc, ch, 4, 0x44);     // x16 clock, 1 stop bit
    writeReg(scc, ch, 5, 0x68);     // Tx enable, 8 bits
    writeReg(scc, ch, 11, 0x50);    // Tx/Rx clocks from the BRG
    writeReg(scc, ch, 12, 0x00);
    writeReg(scc, ch, 13, 0x00);
    writeReg(scc, ch, 14, 0x03);    // BRG from PCLK, enabled
    writeReg(scc, ch, 1, 0x02);     // Tx interrupt enable
    scc.dataWrite(ch, 0x55);
}

} // namespace

// F1. WR9's channel reset "resets all IPs and IUSs and disables all
// interrupts in that channel" — its own, not the other one's. The pin ran
// a device-wide wipe from channel A's reset only: Channel A Reset dropped
// channel B's request, and Channel B Reset left its own /INT asserted.
// MAME master `reset_interrupts(int index)`, z80scc.cpp:671-684 / 1176.
void testChannelResetClearsOnlyItsOwnInterrupts()
{
    {
        DrivenScc scc;
        writeReg(scc, A, 9, 0x08);      // MIE
        armTxIp(scc, B);
        assert(scc.intAsserted());
        assert(scc.peekRr(A, 3) == 0x02);   // channel B Tx IP
        writeReg(scc, A, 9, 0x48);      // Channel B Reset, MIE kept
        assert(!scc.intAsserted() && "channel B reset left its /INT asserted");
        assert(scc.peekRr(A, 3) == 0x00);
    }
    {
        DrivenScc scc;
        writeReg(scc, A, 9, 0x08);
        armTxIp(scc, A);
        armTxIp(scc, B);
        assert(scc.peekRr(A, 3) == 0x12);   // A Tx + B Tx
        writeReg(scc, A, 9, 0x88);      // Channel A Reset, MIE kept
        assert(scc.peekRr(A, 3) == 0x02 && "channel A reset wiped channel B's IP");
        assert(scc.intAsserted());
        // The acknowledge now serves channel B's request.
        assert(scc.intAck() >= 0);
    }
    {
        // IUS too: an in-service channel B interrupt survives channel A's
        // reset and still blocks the LOWER-priority sources behind it until
        // its own Reset Highest IUS. The Zilog order is Rx > Tx > Ext/Status
        // per channel (manual p. 36), so Rx B in service blocks Tx B.
        DrivenScc scc;
        writeReg(scc, A, 9, 0x08);
        writeReg(scc, B, 3, 0xC1);
        writeReg(scc, B, 1, 0x10);      // Rx on all chars
        scc.receiveByte(B, 0x99);
        assert(scc.intAck() >= 0);      // channel B Rx now in service
        assert(!scc.intAsserted());
        writeReg(scc, A, 9, 0x88);      // Channel A Reset
        armTxIp(scc, B);                // Tx B: lower than the Rx B in service
        writeReg(scc, B, 1, 0x12);
        assert(!scc.intAsserted() && "channel A's reset dropped channel B's IUS");
        scc.controlWrite(B, 0x38);      // Reset Highest IUS
        assert(scc.intAsserted() && "channel B Tx is served once the IUS clears");
    }
    std::printf("  ok: a WR9 channel reset clears only that channel's IP/IUS\n");
}

// F2. "If the corresponding IE bit is not set, the IP for that source of
// interrupt will never be set": clearing an enable in WR1 withdraws the
// request; the latched conditions come back with the enable. MAME master
// `do_sccreg_wr1`, z80scc.cpp:1913-1932.
void testWr1DisableWithdrawsPendingIp()
{
    DrivenScc scc;
    writeReg(scc, A, 9, 0x08);
    armTxIp(scc, B);
    assert(scc.intAsserted());
    writeReg(scc, B, 1, 0x00);
    assert(!scc.intAsserted() && "Tx IE off left the request pending");
    assert(scc.peekRr(A, 3) == 0x00);

    // Receive: withdrawn with the mode, back while a character waits.
    writeReg(scc, A, 3, 0xC1);
    writeReg(scc, A, 1, 0x10);
    scc.receiveByte(A, 0x42);
    assert(scc.peekRr(A, 3) == 0x20 && scc.intAsserted());
    writeReg(scc, A, 1, 0x00);
    assert(scc.peekRr(A, 3) == 0x00 && !scc.intAsserted());
    writeReg(scc, A, 1, 0x10);
    assert(scc.peekRr(A, 3) == 0x20 && scc.intAsserted());
    assert(scc.dataRead(A) == 0x42);
    assert(!scc.intAsserted());

    // External/status: withdrawn with D0, re-raised from the held latch.
    writeReg(scc, A, 15, 0x08);     // DCD
    writeReg(scc, A, 1, 0x01);
    scc.dcdW(A, false);
    assert(scc.peekRr(A, 3) == 0x08);
    writeReg(scc, A, 1, 0x00);
    assert(scc.peekRr(A, 3) == 0x00 && !scc.intAsserted());
    writeReg(scc, A, 1, 0x01);
    assert(scc.peekRr(A, 3) == 0x08 && scc.intAsserted() &&
           "the latched ext/status condition comes back with its enable");
    std::printf("  ok: WR1 turning a source off withdraws its IP\n");
}

// F3. MIE gates the REQUEST and the acknowledge, not the IP bits — Zilog's
// documented polling mode reads them in RR3 with MIE clear. And clearing
// MIE drops a /INT already asserted. MAME master z80scc.cpp:579-583,
// 605-606, 750-754, 2087-2089.
void testMieGatesLineNotPending()
{
    DrivenScc scc;
    bool line = false;
    scc.setIntCallback([&](bool s) { line = s; });
    writeReg(scc, A, 9, 0x08);
    armTxIp(scc, B);
    assert(line && scc.intAsserted());

    writeReg(scc, A, 9, 0x00);      // MIE off
    assert(!line && !scc.intAsserted() && "clearing MIE left /INT asserted");
    assert(scc.peekRr(A, 3) == 0x02 && "the IP stays pollable");
    assert(scc.intAck() == -1 && "no acknowledge with MIE clear");

    writeReg(scc, A, 9, 0x08);      // MIE back on
    assert(line && scc.intAsserted() && "no IUS was set by the refused ack");

    // Polling from reset: MIE never set, IP bits still appear.
    DrivenScc poll;
    writeReg(poll, A, 3, 0xC1);
    writeReg(poll, A, 1, 0x10);
    poll.receiveByte(A, 0x41);
    assert(poll.peekRr(A, 3) == 0x20 && "RR3 must show the IP in polled mode");
    assert(!poll.intAsserted());
    assert(poll.dataRead(A) == 0x41);
    assert(poll.peekRr(A, 3) == 0x00);
    std::printf("  ok: MIE gates /INT and the ack, RR3 still polls\n");
}

// F4. The BRG Zero Count is an external/status source like the others:
// WR1 D0 must be set for it to raise an IP. MAME master `brg_tick`,
// z80scc.cpp:1183-1188.
void testZeroCountObeysWr1ExtEnable()
{
    DrivenScc scc;
    writeReg(scc, A, 9, 0x08);
    writeReg(scc, A, 12, 10);
    writeReg(scc, A, 13, 0);
    writeReg(scc, A, 15, 0x02);     // Zero Count IE
    writeReg(scc, A, 14, 0x03);
    scc.tick(1000);
    assert(!scc.intAsserted() && scc.peekRr(A, 3) == 0x00 &&
           "Zero Count interrupted with WR1 D0 clear");
    writeReg(scc, A, 1, 0x01);
    scc.tick(1000);
    assert(scc.intAsserted() && scc.peekRr(A, 3) == 0x08);
    std::printf("  ok: Zero Count needs WR1's ext/status enable\n");
}

// The Special Receive Condition still locks the FIFO with receive
// interrupts disabled, but raises no interrupt. MAME master `data_read`,
// z80scc.cpp:2424-2428.
void testSpecialConditionObeysRxIntMode()
{
    DrivenScc scc;
    writeReg(scc, A, 9, 0x08);
    writeReg(scc, A, 4, 0x20);      // SDLC: End Of Frame is a special condition
    writeReg(scc, A, 3, 0xC1);
    const uint8_t one[] = { 0x7E };
    scc.receiveFrame(A, one, 1);
    assert(scc.dataRead(A) == 0x7E);
    (void)scc.dataRead(A);                  // FCS 1
    (void)scc.dataRead(A);                  // FCS 2 — End Of Frame
    assert((scc.peekRr(A, 1) & 0x80) != 0);
    // Polled mode (WR1 D4-D3 = 00) does not HOLD the character either — only
    // modes 01 and 11 do (Zilog manual, WR1 / Error Reset).
    assert(scc.rxFifoCount(A) == 0 && "polled mode does not hold the character");
    assert(!scc.intAsserted() && scc.peekRr(A, 3) == 0x00 &&
           "a special condition interrupted with Rx interrupts disabled");
    std::printf("  ok: the special condition obeys WR1's Rx interrupt mode\n");
}

// The receive ring grew from 3 to 4 slots, and the snapshot to v4. A v3
// blob — a 3-slot ring whose read pointer may sit anywhere — restores with
// its characters in the same read order.
void testSnapshotV3FifoRestores()
{
    DrivenScc src;
    std::vector<uint8_t> blob;
    src.appendSnapshot(blob);
    // 4 magic + 1 version + 3 + 6 + 6 device bytes; per channel (empty SDLC
    // buffers) 17 registers + 3 x 4 FIFO + 2 pointers + 3 + 6 + 2 + 16 + 1
    // + 2 + 8 + 4 + 8 + 2 + 1 + 2 = 86 bytes.
    constexpr std::size_t kHead = 20, kChan = 86, kFifo = 17;
    assert(blob.size() == kHead + 2 * kChan);
    assert(blob[4] == 4);
    // Down-convert: drop the fourth slot of data, error and EOF in each
    // channel, highest offset first.
    for (int ch = 1; ch >= 0; --ch) {
        const std::size_t f = kHead + static_cast<std::size_t>(ch) * kChan + kFifo;
        blob.erase(blob.begin() + static_cast<long>(f + 11));
        blob.erase(blob.begin() + static_cast<long>(f + 7));
        blob.erase(blob.begin() + static_cast<long>(f + 3));
    }
    blob[4] = 3;
    // Channel A's 3-slot ring: rp = 2, wp = 1, so the read order is slot 2
    // then slot 0; slot 1 is the parked write slot.
    const std::size_t fa = kHead + kFifo;
    blob[fa + 0] = 0xB2;
    blob[fa + 1] = 0xCC;
    blob[fa + 2] = 0xA1;
    blob[fa + 9]  = 2;      // rp
    blob[fa + 10] = 1;      // wp

    DrivenScc dst;
    assert(dst.restoreSnapshot(blob.data(), blob.size()));
    assert(dst.rxFifoCount(A) == 2);
    assert(dst.dataRead(A) == 0xA1);
    assert(dst.dataRead(A) == 0xB2);
    assert(dst.rxFifoCount(A) == 0);
    std::printf("  ok: a v3 snapshot's 3-slot receive ring restores in order\n");
}

// Rx Overrun and Parity Error are LATCHED once their character is read
// (Zilog SCC/ESCC User Manual, RR1 D5: "when that character is read, the
// Error condition is latched until reset by the Error Reset command"; D4 the
// same; D6 CRC/Framing is not latched). MAME — and POM2 — wiped both on the
// NEXT data read, so a polled driver that checks RR1 once per block never saw
// an overrun. The latch does not HOLD a later clean character; its vector is
// testSpecialReceiveVector's.
void testOverrunLatchedUntilErrorReset()
{
    for (const uint8_t wr1 : { uint8_t(0x00), uint8_t(0x10) }) {   // polled, all chars
        DrivenScc scc;
        writeReg(scc, A, 3, 0xC1);
        writeReg(scc, A, 1, wr1);
        for (uint8_t b : { 0x10, 0x20, 0x30, 0x40 }) scc.receiveByte(A, b);
        assert(scc.dataRead(A) == 0x10 && scc.dataRead(A) == 0x20);
        assert(scc.dataRead(A) == 0x40);                 // the flagged one
        assert(scc.rxFifoCount(A) == 0 && "modes 00/10 never hold");
        scc.receiveByte(A, 0x50);
        assert(scc.dataRead(A) == 0x50);
        assert(scc.rxFifoCount(A) == 0 && "a clean character after the latch is not held");
        assert((scc.peekRr(A, 1) & 0x20) != 0 && "the overrun stays latched");
        scc.controlWrite(A, 0x30);                       // WR0 Error Reset
        assert((scc.peekRr(A, 1) & 0x20) == 0 && "Error Reset clears the latch");
    }
    std::printf("  ok: RR1 overrun latched until Error Reset\n");
}


/// [D] MAME z80scc.cpp:1982-1986 @ master (commit `17842be9`, 2026-10-12).
/// A WR5 write that changes only RTS, DTR or Send Break must NOT reset the
/// transmit shift register: those three drive output pins. The pinned
/// revision reset it on every WR5 write, so a driver toggling RTS or DTR
/// mid-character dropped that character, never saw TBE come back, and hung
/// — and the Workstation Card ROM toggles DTR by WR5 for flow control
/// (`$E200-$E238`) and rewrites RTS alone (`$DD6D`).
/// `docs/audits/parite-z80scc-2026-11-01.md`, constat 1.
void testWr5PinOnlyChangeKeepsTransmitting()
{
    for (const bool touchPinsMidChar : { false, true }) {
        DrivenScc scc;
        scc.setPclk(Scc8530Device::kDefaultPclk);

        const uint16_t tc = timeConstant(Scc8530Device::kDefaultPclk, 9600, 16);
        writeReg(scc, A, 4, 0x44);      // x16, 1 stop bit, no parity
        writeReg(scc, A, 11, 0x50);     // Rx + Tx clock from BRG
        writeReg(scc, A, 12, static_cast<uint8_t>(tc & 0xFF));
        writeReg(scc, A, 13, static_cast<uint8_t>(tc >> 8));
        writeReg(scc, A, 14, 0x03);     // BRG source PCLK + enable
        writeReg(scc, A, 5, 0x68);      // Tx enable, 8 bits, RTS low

        std::vector<uint8_t> sent;
        scc.setTxCallback([&](int ch, uint8_t d) { assert(ch == A); sent.push_back(d); });

        const uint64_t frameCycles = (10ull * Scc8530Device::kDefaultPclk) / 9600ull;
        scc.dataWrite(A, 0x41);         // into the shift register
        scc.dataWrite(A, 0x42);         // into the one-slot buffer
        scc.tick(frameCycles / 2);      // mid-character

        if (touchPinsMidChar)
            writeReg(scc, A, 5, 0x6A);  // RTS only ($68 -> $6A)

        scc.tick(3 * frameCycles);
        assert(sent.size() == 2 &&
               "a WR5 write confined to RTS must not abort the character in flight");
        assert(sent[0] == 0x41 && sent[1] == 0x42);
        assert((scc.peekRr(A, 0) & 0x04) != 0 && "TBE must come back");
        assert((scc.peekRr(A, 1) & 0x01) != 0 && "ALL SENT must rise");
    }

    // Nor does a change OUTSIDE those three pins: the character in the
    // shifter is completed. [B] Zilog SCC User's Manual 1992 p. 5-10 (page
    // image, Tx Enable) and p. 4-21. Until 2026-12-23 this case asserted the
    // opposite, MAME's safe_transmit_register_reset(), which the manual
    // contradicts.
    {
        DrivenScc scc;
        scc.setPclk(Scc8530Device::kDefaultPclk);
        const uint16_t tc = timeConstant(Scc8530Device::kDefaultPclk, 9600, 16);
        writeReg(scc, A, 4, 0x44);
        writeReg(scc, A, 11, 0x50);
        writeReg(scc, A, 12, static_cast<uint8_t>(tc & 0xFF));
        writeReg(scc, A, 13, static_cast<uint8_t>(tc >> 8));
        writeReg(scc, A, 14, 0x03);
        writeReg(scc, A, 5, 0x68);

        std::vector<uint8_t> sent;
        scc.setTxCallback([&](int, uint8_t d) { sent.push_back(d); });
        const uint64_t frameCycles = (10ull * Scc8530Device::kDefaultPclk) / 9600ull;
        scc.dataWrite(A, 0x41);
        scc.tick(frameCycles / 2);
        writeReg(scc, A, 5, 0x60);      // Tx Enable cleared, not a pin
        scc.tick(3 * frameCycles);
        assert(sent.size() == 1 && sent[0] == 0x41 &&
               "clearing Tx Enable must let the character in flight finish");
        assert((scc.peekRr(A, 1) & 0x01) != 0 && "ALL SENT must rise");
    }
    std::printf("  ok: WR5 RTS/DTR/Break-only change keeps the transmitter running\n");
}

/// The transmit shift register runs on: what WR4, WR5, WR14 or a break does
/// in mid-character acts on the NEXT one. [B] Zilog SCC User's Manual 1992
/// pp. 5-10 and 5-21. Every case lost a character or stalled the
/// transmitter until 2026-12-23.
void testCharacterInFlightCompletes()
{
    constexpr uint32_t kPclk = Scc8530Device::kDefaultPclk;
    const uint64_t frame = (10ull * kPclk) / 9600ull;
    struct Rig {
        DrivenScc scc;
        std::vector<uint8_t> sent;
        Rig()
        {
            scc.setPclk(kPclk);
            scc.setRtxc(A, kPclk);
            program();
            scc.setTxCallback([this](int, uint8_t d) { sent.push_back(d); });
        }
        void program(uint8_t wr14 = 0x03)
        {
            const uint16_t tc = timeConstant(kPclk, 9600, 16);
            writeReg(scc, A, 4, 0x44);
            writeReg(scc, A, 11, 0x50);
            writeReg(scc, A, 12, static_cast<uint8_t>(tc & 0xFF));
            writeReg(scc, A, 13, static_cast<uint8_t>(tc >> 8));
            writeReg(scc, A, 14, wr14);
            writeReg(scc, A, 5, 0x68);      // Tx enable, 8 bits
        }
    };
    using Bytes = std::vector<uint8_t>;

    {   // Tx Enable cleared: the waiting byte is held, not lost.
        Rig g;
        g.scc.dataWrite(A, 0xC1);
        g.scc.dataWrite(A, 0xC2);
        g.scc.tick(frame / 2);
        writeReg(g.scc, A, 5, 0x60);
        g.scc.tick(5 * frame);
        assert(g.sent == Bytes{0xC1});
        writeReg(g.scc, A, 5, 0x68);
        g.scc.tick(5 * frame);
        assert((g.sent == Bytes{0xC1, 0xC2}));
    }
    {   // 8 -> 7 bits: the first at its own length, the next at the new one.
        Rig g;
        g.scc.dataWrite(A, 0xC1);
        g.scc.dataWrite(A, 0xC2);
        g.scc.tick(frame / 2);
        writeReg(g.scc, A, 5, 0x28);
        g.scc.tick(5 * frame);
        assert((g.sent == Bytes{0xC1, 0x42}));
    }
    {   // WR4 to two stop bits with a second byte waiting: it hung for good.
        Rig g;
        g.scc.dataWrite(A, 0xC1);
        g.scc.dataWrite(A, 0xC2);
        g.scc.tick(frame / 2);
        writeReg(g.scc, A, 4, 0x4C);
        g.scc.tick(5 * frame);
        assert((g.sent == Bytes{0xC1, 0xC2}));
        assert((g.scc.peekRr(A, 0) & 0x04) && (g.scc.peekRr(A, 1) & 0x01));
    }
    {   // Send Break: the character is lost on the line, but the shifter
        // empties and the transmitter comes back.
        Rig g;
        g.scc.dataWrite(A, 0xC1);
        g.scc.tick(frame / 2);
        writeReg(g.scc, A, 5, 0x78);
        g.scc.tick(5 * frame);
        assert(g.sent.empty());
        assert((g.scc.peekRr(A, 0) & 0x04) && (g.scc.peekRr(A, 1) & 0x01));
        writeReg(g.scc, A, 5, 0x68);
        g.scc.dataWrite(A, 0xC3);
        g.scc.tick(5 * frame);
        assert(g.sent == Bytes{0xC3});
    }
    {   // The BRG off across a character's end, then on. [D] The same stall
        // was fixed upstream in MAME `9238ecee96` (2026-11-17).
        Rig g;
        g.scc.dataWrite(A, 0xC1);
        g.scc.dataWrite(A, 0xC2);
        g.scc.tick(frame / 2);
        writeReg(g.scc, A, 14, 0x02);
        g.scc.tick(frame);
        writeReg(g.scc, A, 14, 0x03);
        g.scc.tick(5 * frame);
        assert((g.sent == Bytes{0xC1, 0xC2}));
    }
    {   // A channel reset drops a baud-rate change still waiting: armed, it
        // stopped the transmitter one character later.
        Rig g;
        g.scc.dataWrite(A, 0xC1);
        g.scc.tick(frame / 2);
        writeReg(g.scc, A, 14, 0x02);       // deferred to the character's end
        writeReg(g.scc, A, 9, 0x80);        // Channel Reset A
        g.program(0x02);
        writeReg(g.scc, A, 11, 0x00);       // both clocks from /RTxC
        g.scc.dataWrite(A, 0xC3);
        g.scc.tick(5 * frame);
        g.scc.dataWrite(A, 0xC4);
        g.scc.tick(5 * frame);
        assert((g.sent == Bytes{0xC3, 0xC4}));
    }
    {   // Auto Echo with Local Loopback is Auto Echo: the transmitter does
        // not reach the receiver ([B] 1992 p. 2-39).
        Rig g;
        writeReg(g.scc, A, 3, 0xC1);
        writeReg(g.scc, A, 14, 0x1B);
        g.scc.dataWrite(A, 0x33);
        g.scc.tick(5 * frame);
        assert(g.scc.rxFifoCount(A) == 0);
    }
    std::printf("  ok: the character in the shifter always completes\n");
}

/// SDLC: Tx Enable cleared in mid-frame ends that frame, undelivered, and
/// sets RR0 D6; the next one starts clean. RR0 D6's 0-to-1 edge interrupts,
/// Send Abort's included. [B] Zilog 1992 p. 5-21.
void testSdlcTxDisableAndUnderrunInterrupt()
{
    DrivenScc scc;
    scc.setPclk(Scc8530Device::kDefaultPclk);
    scc.setRtxc(A, Scc8530Device::kDefaultPclk);
    writeReg(scc, A, 4, 0x20);
    writeReg(scc, A, 11, 0x52);
    writeReg(scc, A, 12, 0x06);
    writeReg(scc, A, 13, 0x00);
    writeReg(scc, A, 14, 0x01);
    writeReg(scc, A, 5, 0x69);
    std::vector<std::vector<uint8_t>> frames;
    scc.setFrameCallback([&](int, const std::vector<uint8_t>& f) { frames.push_back(f); });
    const uint64_t byteCycles = (8ull * Scc8530Device::kDefaultPclk) / 230400ull;

    scc.dataWrite(A, 0x01);
    scc.controlWrite(A, 0xC0);
    scc.dataWrite(A, 0x02);
    scc.tick(byteCycles + byteCycles / 2);  // $01 out, $02 in flight
    assert(scc.txFrameSize(A) == 1);
    writeReg(scc, A, 5, 0x61);
    assert((scc.peekRr(A, 0) & 0x40) && "a disabled transmitter sets RR0 D6");
    scc.tick(4 * byteCycles);
    writeReg(scc, A, 5, 0x69);
    scc.dataWrite(A, 0x09);
    scc.controlWrite(A, 0xC0);
    scc.tick(4 * byteCycles);
    assert(frames.size() == 1 && frames[0] == std::vector<uint8_t>{0x09});

    writeReg(scc, A, 15, 0x40);             // Tx Underrun/EOM IE
    writeReg(scc, A, 9, 0x08);              // MIE
    writeReg(scc, A, 1, 0x01);              // Ext/Status enable
    scc.controlWrite(A, 0x10);
    scc.controlWrite(A, 0x10);
    assert(!scc.intAsserted());
    scc.dataWrite(A, 0x11);
    scc.controlWrite(A, 0xC0);
    scc.controlWrite(A, 0x18);              // Send Abort: 0 -> 1
    assert(scc.intAsserted() && scc.peekRr(A, 3) == 0x08);
    scc.controlWrite(A, 0x10);              // Reset Ext/Status
    assert(!scc.intAsserted());
    scc.controlWrite(A, 0x18);              // already 1: no edge
    assert(!scc.intAsserted());

    // /DCD under Auto Enables closes the receiver to frames as to bytes.
    const uint8_t frame[] = {0xFF, 0x01};
    writeReg(scc, A, 3, 0xE9);              // Rx enable + Auto Enables
    scc.dcdW(A, true);
    scc.receiveFrame(A, frame, sizeof frame);
    assert(scc.rxFifoCount(A) == 0);
    scc.dcdW(A, false);
    scc.receiveFrame(A, frame, sizeof frame);
    assert(scc.rxFifoCount(A) > 0);
    std::printf("  ok: SDLC transmitter disable, RR0 D6 edges, /DCD and frames\n");
}

/// [B] Zilog SCC User's Manual 1992 p. 5-24 (page image), RR1 D0: "This bit is
/// always set in synchronous and SDLC modes" — with a character in the shifter
/// too. Back in asynchronous mode it follows the transmitter again. /RTS is
/// then a simple output, Auto Enables or not (pp. 4-11 and 4-22, OCR); only
/// asynchronous mode holds it until the transmitter is empty (p. 4-5).
void testAllSentIsAlwaysSetInSyncModes()
{
    const uint64_t byteCycles = (8ull * Scc8530Device::kDefaultPclk) / 230400ull;
    auto start = [&](DrivenScc& scc, uint8_t wr4) {
        scc.setPclk(Scc8530Device::kDefaultPclk);
        writeReg(scc, A, 4, wr4);
        writeReg(scc, A, 11, 0x52);
        writeReg(scc, A, 12, 0x06);
        writeReg(scc, A, 13, 0x00);
        writeReg(scc, A, 14, 0x03);
        writeReg(scc, A, 3, 0x20);              // Auto Enables
        scc.ctsW(A, false);                     // /CTS low: the transmitter may run
        writeReg(scc, A, 5, 0x6A);              // Tx enable, 8 bits, RTS
    };
    for (const uint8_t wr4 : {0x00, 0x10, 0x20}) {     // monosync, bisync, SDLC
        DrivenScc scc;
        start(scc, wr4);
        bool rtsPin = false;
        scc.setRtsCallback([&](int, bool level) { rtsPin = level; });
        scc.dataWrite(A, 0x01);
        assert(scc.txBusy(A) && (scc.peekRr(A, 1) & 1));
        scc.controlWrite(A, 0xC0);              // Reset Tx Underrun/EOM
        assert(scc.peekRr(A, 1) & 1);
        scc.controlWrite(A, 0x01);
        assert((scc.controlRead(A) & 1) && "All Sent on the bus");
        writeReg(scc, A, 5, 0x68);              // RTS off in mid-character
        assert(rtsPin && "/RTS follows WR5 at once");
        writeReg(scc, A, 4, 0x04);              // asynchronous, x1 clock
        assert(scc.txBusy(A) && !(scc.peekRr(A, 1) & 1));
        scc.tick(4 * byteCycles);
        assert(scc.peekRr(A, 1) & 1);
    }
    {   // An idle channel leaves SDLC with nothing to send.
        DrivenScc scc;
        start(scc, 0x20);
        scc.controlWrite(A, 0xC0);
        writeReg(scc, A, 4, 0x04);
        assert((scc.peekRr(A, 1) & 1) && "All Sent lost by a command");
    }
    {   // Asynchronous: the bit and /RTS wait for the character's end.
        DrivenScc scc;
        start(scc, 0x04);
        bool rtsPin = false;
        scc.setRtsCallback([&](int, bool level) { rtsPin = level; });
        scc.dataWrite(A, 0x01);
        assert(!(scc.peekRr(A, 1) & 1));
        writeReg(scc, A, 5, 0x68);
        assert(!rtsPin);
        scc.tick(4 * byteCycles);
        assert(rtsPin && (scc.peekRr(A, 1) & 1));
    }
    std::printf("  ok: All Sent is always 1 in the synchronous modes\n");
}

/// [B] Zilog 1992 p. 2-39 (page image, Fig. 2-33): in Auto Echo "the output of
/// the transmitter does not connect to anything". The transmitter still runs:
/// buffer, All Sent and RR0 D6 move as usual, with no byte and no frame out.
void testAutoEchoDisconnectsTheTransmitter()
{
    const uint64_t byteCycles = (10ull * Scc8530Device::kDefaultPclk) / 230400ull;
    for (const bool sdlc : {false, true}) {
        DrivenScc scc;
        scc.setPclk(Scc8530Device::kDefaultPclk);
        std::vector<uint8_t> sent;
        scc.setTxCallback([&](int, uint8_t d) { sent.push_back(d); });
        scc.setFrameCallback([&](int, const std::vector<uint8_t>& f) { sent.insert(sent.end(), f.begin(), f.end()); });
        writeReg(scc, A, 4, sdlc ? 0x20 : 0x04);
        writeReg(scc, A, 11, 0x52);
        writeReg(scc, A, 12, 0x06);
        writeReg(scc, A, 13, 0x00);
        writeReg(scc, A, 5, sdlc ? 0x69 : 0x68);       // an SDLC frame needs its CRC
        auto send = [&](uint8_t wr14, uint8_t byte) {
            writeReg(scc, A, 14, wr14);
            scc.dataWrite(A, byte);
            scc.controlWrite(A, 0xC0);
            scc.tick(4 * byteCycles);
            assert(!scc.txBusy(A) && (scc.peekRr(A, 0) & 0x04) && (scc.peekRr(A, 1) & 1));
            assert(!sdlc || (scc.peekRr(A, 0) & 0x40));
        };
        send(0x0B, 0x5A);                       // Auto Echo
        send(0x1B, 0x5B);                       // with Local Loopback
        assert(sent.empty() && scc.rxFifoCount(A) == 0 && "Auto Echo let the transmitter out");
        send(0x03, 0x5C);
        assert(sent == std::vector<uint8_t>{0x5C});
    }
    std::printf("  ok: Auto Echo disconnects the transmitter\n");
}

/// The acknowledge returns the vector of the source it puts in service, not
/// of the last one to arrive. [B] Zilog 1992 p. 5-14 (WR9 D0) and p. 2-21.
void testIntAckVectorIsTheHighestSources()
{
    DrivenScc scc;
    scc.setPclk(Scc8530Device::kDefaultPclk);
    writeReg(scc, A, 2, 0x30);
    writeReg(scc, A, 9, 0x09);              // MIE + VIS
    for (int ch : {A, B}) {
        writeReg(scc, ch, 3, 0xC1);
        writeReg(scc, ch, 1, 0x10);
    }
    scc.receiveByte(A, 0x01);
    scc.receiveByte(B, 0x02);               // later, lower
    assert(scc.intAck() == 0x3C && "channel A Rx: V3-V1 = 110");
    assert(scc.intAck() == -1 && "a source in service hides the lower ones");
    scc.dataRead(A);
    scc.controlWrite(A, 0x38);              // Reset Highest IUS
    assert(scc.intAck() == 0x34 && "then channel B Rx: 010");
    scc.dataRead(B);
    scc.controlWrite(A, 0x38);
    writeReg(scc, A, 9, 0x08);              // VIS clear: the vector as written
    scc.receiveByte(A, 0x03);
    assert(scc.intAck() == 0x30);
    std::printf("  ok: the acknowledge names the highest-priority source\n");
}

/// [D] MAME z80scc.cpp:1882-1883 @ master (commit `2071f9aa`, 2026-10-12,
/// "Interrupt on the first character once that mode is selected").
/// Entering Rx-Int-on-First-Character mode arms that first character; the
/// WR0 $20 command only RE-arms it after each message.
/// `docs/audits/parite-z80scc-2026-11-01.md`, constat 2.
void testWr1FirstCharModeArmsItself()
{
    DrivenScc scc;
    scc.setPclk(Scc8530Device::kDefaultPclk);

    const uint16_t tc = timeConstant(Scc8530Device::kDefaultPclk, 9600, 16);
    writeReg(scc, A, 4, 0x44);
    writeReg(scc, A, 3, 0xC1);      // Rx enable, 8 bits
    writeReg(scc, A, 11, 0x50);
    writeReg(scc, A, 12, static_cast<uint8_t>(tc & 0xFF));
    writeReg(scc, A, 13, static_cast<uint8_t>(tc >> 8));
    writeReg(scc, A, 14, 0x13);     // local loopback + BRG
    writeReg(scc, A, 5, 0x68);
    writeReg(scc, A, 9, 0x08);      // MIE
    writeReg(scc, A, 1, 0x08);      // Rx Int on First Character — no WR0 $20

    const uint64_t frameCycles = (10ull * Scc8530Device::kDefaultPclk) / 9600ull;
    scc.dataWrite(A, 0x5A);
    scc.tick(2 * frameCycles);

    assert(scc.rxFifoCount(A) == 1 && "the character arrived");
    assert(scc.intAsserted() &&
           "selecting mode 01 must arm the first character, with no WR0 $20");
    assert(scc.peekRr(A, 3) == 0x20 && "RR3 shows the channel-A Rx request");

    // Re-selecting the SAME mode must not re-arm: only a transition does.
    scc.dataRead(A);
    writeReg(scc, A, 1, 0x08);
    assert(!scc.intAsserted() && "writing the same mode again is not a transition");
    std::printf("  ok: WR1 mode 01 arms its own first character\n");
}


/// [B] Am8530H/Am85C30 Technical Manual (AMD, 1992), Auto Echo and Local
/// Loopback: "in Local Loopback Mode the internal transmit data is tied to
/// the internal receive data and **RxD is ignored** (except to be echoed out
/// through TxD). The CTS and DCD inputs are also ignored as transmit and
/// receive enables." Upstream enforces it in `write_rx` since `ee22203c`;
/// POM2 accepted an external byte straight into the FIFO
/// (`docs/audits/parite-z80scc-2026-11-01.md`). Auto Echo is the exception —
/// there the external line IS the source.
void testLocalLoopbackIgnoresTheExternalPin()
{
    DrivenScc scc;
    scc.setPclk(Scc8530Device::kDefaultPclk);
    const uint16_t tc = timeConstant(Scc8530Device::kDefaultPclk, 9600, 16);
    writeReg(scc, A, 4, 0x44);
    writeReg(scc, A, 3, 0xC1);      // Rx enable, 8 bits
    writeReg(scc, A, 11, 0x50);
    writeReg(scc, A, 12, static_cast<uint8_t>(tc & 0xFF));
    writeReg(scc, A, 13, static_cast<uint8_t>(tc >> 8));
    writeReg(scc, A, 5, 0x68);

    // No loopback yet: the external pin feeds the receiver.
    writeReg(scc, A, 14, 0x03);
    scc.receiveByte(A, 0x11);
    assert(scc.rxFifoCount(A) == 1 && scc.dataRead(A) == 0x11);

    // Local loopback on: the external pin is ignored...
    writeReg(scc, A, 14, 0x13);
    scc.receiveByte(A, 0x22);
    assert(scc.rxFifoCount(A) == 0 &&
           "local loopback ignores RxD; the external byte must be dropped");

    // ...while the internal path still delivers the transmitter's own byte.
    const uint64_t frameCycles = (10ull * Scc8530Device::kDefaultPclk) / 9600ull;
    scc.dataWrite(A, 0x33);
    scc.tick(2 * frameCycles);
    assert(scc.rxFifoCount(A) == 1 && scc.dataRead(A) == 0x33 &&
           "the internal transmit-to-receive path is unaffected");

    // Auto Echo (D3) alongside loopback: the external line is the source
    // again, so the byte gets through.
    writeReg(scc, A, 14, 0x1B);
    scc.receiveByte(A, 0x44);
    assert(scc.rxFifoCount(A) == 1 && scc.dataRead(A) == 0x44 &&
           "Auto Echo takes its data from the external pin");
    std::printf("  ok: local loopback ignores the external RxD pin\n");
}

// [B] Zilog SCC manual 00-2057-03 § 7.1.6: the transmit length is WR5 D6-D5,
// not WR3's receive length, and unused data bits do not reach the line.
// POM2 followed MAME's single receive-length frame for both directions
// (provenance-P1a-guess-arbitrary-2026-11-06, finding 1).
void testTransmitUsesWr5WordLength()
{
    DrivenScc scc;
    scc.setPclk(Scc8530Device::kDefaultPclk);

    const uint16_t tc = timeConstant(Scc8530Device::kDefaultPclk, 9600, 16);
    writeReg(scc, A, 4, 0x44);      // x16, 1 stop bit, no parity
    writeReg(scc, A, 3, 0xC1);      // Rx enable, Rx 8 bits
    writeReg(scc, A, 11, 0x50);     // Rx + Tx clock from BRG
    writeReg(scc, A, 12, static_cast<uint8_t>(tc & 0xFF));
    writeReg(scc, A, 13, static_cast<uint8_t>(tc >> 8));
    writeReg(scc, A, 14, 0x03);     // BRG source PCLK + enable, no loopback
    writeReg(scc, A, 5, 0x28);      // Tx enable, Tx 7 bits

    std::vector<uint8_t> sent;
    scc.setTxCallback([&](int, uint8_t d) { sent.push_back(d); });

    scc.dataWrite(A, 0xC1);
    // 1 start + 7 data + 1 stop = 9 bit times, not the receive-sized 10.
    const uint64_t frameCycles = (9ull * Scc8530Device::kDefaultPclk) / 9600ull;
    scc.tick(frameCycles - 1);
    assert(sent.empty());
    scc.tick(2);
    assert(sent.size() == 1);
    assert(sent[0] == 0x41);        // bit 7 is not one of the 7 data bits
    writeReg(scc, A, 5, 0x08);      // Tx enable, five bits or fewer
    const uint8_t encoded[] = {0xF1, 0xE2, 0xC5, 0x8A, 0x15};
    for (unsigned bits = 1; bits <= 5; ++bits) {
        sent.clear();
        const uint8_t data = encoded[bits - 1];
        scc.dataWrite(A, data);
        const uint64_t cycles = (bits + 2ull) * Scc8530Device::kDefaultPclk / 9600;
        scc.tick(cycles - 2);
        assert(sent.empty());
        scc.tick(2);
        assert(sent.size() == 1 && sent.front() == (data & ((1u << bits) - 1)));
    }
    std::printf("  ok: the transmitter frames and masks with WR5's length\n");
}

// Zilog SCC Technical Manual 00-2057-03 § 2.3.2 p. 2-5: "Start and stop
// bits are not required in synchronous modes. All bits are used to transmit
// data." A monosync byte is its data bits (plus parity if enabled), no more.
void testSyncModesHaveNoStartBit()
{
    DrivenScc scc;
    scc.setPclk(Scc8530Device::kDefaultPclk);

    const uint16_t tc = timeConstant(Scc8530Device::kDefaultPclk, 9600, 1);
    writeReg(scc, A, 4, 0x00);      // x1, sync modes enable, monosync, no parity
    writeReg(scc, A, 3, 0xC0);      // Rx 8 bits, receiver off
    writeReg(scc, A, 11, 0x50);     // Rx + Tx clock from BRG
    writeReg(scc, A, 12, static_cast<uint8_t>(tc & 0xFF));
    writeReg(scc, A, 13, static_cast<uint8_t>(tc >> 8));
    writeReg(scc, A, 14, 0x03);     // BRG source PCLK + enable
    writeReg(scc, A, 5, 0x68);      // Tx enable, Tx 8 bits
    assert(!scc.sdlcMode(A));
    const uint64_t rate = scc.txRate(A);
    assert(rate > 0);

    std::vector<uint8_t> sent;
    scc.setTxCallback([&](int, uint8_t d) { sent.push_back(d); });

    // 8 data bits = 8 bit times; MAME's start bit made it 9.
    const uint64_t byteCycles = (8ull * Scc8530Device::kDefaultPclk) / rate;
    scc.dataWrite(A, 0x96);
    scc.tick(byteCycles - 2);
    assert(sent.empty() && scc.txBusy(A));
    scc.tick(4);
    assert(sent.size() == 1 && sent[0] == 0x96 && "a monosync byte is 8 bit times");

    // Parity stays: 8 data + 1 parity = 9 bit times.
    sent.clear();
    writeReg(scc, A, 4, 0x01);      // x1, sync modes, parity enable
    const uint64_t parityCycles = (9ull * Scc8530Device::kDefaultPclk) / rate;
    scc.dataWrite(A, 0x69);
    scc.tick(parityCycles - 2);
    assert(sent.empty());
    scc.tick(4);
    assert(sent.size() == 1 && "a monosync byte with parity is 9 bit times");
    std::printf("  ok: synchronous modes send no start or stop bit\n");
}

/// [B] Zilog SCC User's Manual 1992 p. 5-23 (page image) and 00-2057-03
/// p. 7-20 (page image), RR1 D5: "a Special Receive Condition vector is
/// returned, caused by the overrun characters and all subsequent characters
/// received until the Error Reset command is issued"; D4 the same for parity
/// when WR1 D2 is set. 1992 p. 2-23: in mode 10 the vector says so BEFORE the
/// character is read.
void testSpecialReceiveVector()
{
    DrivenScc scc;
    writeReg(scc, A, 3, 0xC1);
    writeReg(scc, A, 4, 0x44);
    writeReg(scc, A, 1, 0x10);                  // Rx Int on All Characters
    writeReg(scc, A, 9, 0x08);                  // MIE
    const auto status = [&] { return (readReg(scc, B, 2) >> 1) & 7; };
    for (uint8_t b : { 0x10, 0x20, 0x30, 0x40 }) scc.receiveByte(A, b);
    assert(status() == 6 && scc.dataRead(A) == 0x10);
    assert(status() == 6 && scc.dataRead(A) == 0x20);
    assert(status() == 7 && "the overrun character, not read yet");
    assert(scc.dataRead(A) == 0x40 && scc.rxFifoCount(A) == 0);
    scc.receiveByte(A, 0x50);
    assert(status() == 7 && "and a clean one while the overrun is latched");
    scc.controlWrite(A, 0x30);                  // Error Reset
    assert(scc.rxFifoCount(A) == 1 && status() == 6);
    // The acknowledge cycle returns the same status (WR9 VIS).
    assert(scc.dataRead(A) == 0x50);
    for (uint8_t b : { 1, 2, 3, 4 }) scc.receiveByte(A, b);
    (void)scc.dataRead(A); (void)scc.dataRead(A);
    writeReg(scc, A, 9, 0x09);
    assert(((scc.intAck() >> 1) & 7) == 7);
    // End Of Frame is special too, on the frame's last byte alone.
    DrivenScc sdlc;
    writeReg(sdlc, A, 4, 0x20);
    writeReg(sdlc, A, 3, 0xC1);
    writeReg(sdlc, A, 1, 0x10);
    const uint8_t one[] = { 0x7E };
    sdlc.receiveFrame(A, one, 1);
    for (int want : { 6, 6, 7 }) {
        assert(((readReg(sdlc, B, 2) >> 1) & 7) == want);
        (void)sdlc.dataRead(A);
    }
    std::printf("  ok: RR2B reports a Special Receive Condition before the read\n");
}

/// [B] Zilog 1992 p. 5-7 and 00-2057-03 p. 7-5 (page images): "Unused bits in
/// the Received Data Register (RR8) are set to 1 in asynchronous modes. In
/// Synchronous and SDLC modes, the SCC merely transfers an 8-bit section".
void testUnusedReceiveBitsReadOne()
{
    const uint8_t wr3[4]  = { 0x01, 0x41, 0x81, 0xC1 };      // 5, 7, 6, 8 bits
    const uint8_t want[4] = { 0xF5, 0x95, 0xD5, 0x15 };
    const uint8_t par[4]  = { 0xD5, 0x15, 0x95, 0x15 };      // one more bit: parity
    for (int i = 0; i < 4; ++i) {
        DrivenScc scc;
        writeReg(scc, A, 3, wr3[i]);
        writeReg(scc, A, 4, 0x44);
        scc.receiveByte(A, 0x15);
        assert(scc.dataRead(A) == want[i]);
        writeReg(scc, A, 4, 0x45);
        scc.receiveByte(A, 0x15);
        assert(scc.dataRead(A) == par[i]);
        writeReg(scc, A, 4, 0x00);                           // monosync
        scc.receiveByte(A, 0x15);
        assert(scc.dataRead(A) == 0x15);
    }
    std::printf("  ok: unused receive bits read 1 in asynchronous modes\n");
}

#include "scc8530_manual.inl"

int main()
{
    checkShortSync();
    checkIndependentWidths();
    checkWidthRestore();
    checkSampledFrames();
    checkDisabledEom();
    checkLoopParity();
    checkWireParity();
    checkCrystalSync();
    checkVectorReadback();
    checkPendingChannels();
    checkExternalEnables();
    checkBaudTable();
    checkClockAfterSwitch();
    checkSharedPointer();
    checkAsyncResidue();
    testHardwareResetValues();
    testRegisterPointerProtocol();
    testFirmwareIsrIdiom();
    testBaudRateGenerator();
    testLoopbackTiming();
    testReceiveFifoOverrun();
    testOverrunLatchedUntilErrorReset();
    testErrorResetStepsFifo();
    testInterruptVectorAndIus();
    testZeroCountInterrupt();
    testModemPinsAndExtStatusLatch();
    testRtsDtrAndWreqPins();
    testWr8IsTheTransmitBuffer();
    testBusOrderings();
    testWr9Resets();
    testSdlcFraming();
    testSdlcReceive();
    testSnapshotShortBlobIsRefused();
    testSdlcCrcErrorDoesNotPoisonTheSlot();
    testSnapshotRoundTrip();
    testChannelResetClearsOnlyItsOwnInterrupts();
    testWr1DisableWithdrawsPendingIp();
    testMieGatesLineNotPending();
    testZeroCountObeysWr1ExtEnable();
    testSpecialConditionObeysRxIntMode();
    testSnapshotV3FifoRestores();
    testWr5PinOnlyChangeKeepsTransmitting();
    testCharacterInFlightCompletes();
    testSdlcTxDisableAndUnderrunInterrupt();
    testAllSentIsAlwaysSetInSyncModes();
    testAutoEchoDisconnectsTheTransmitter();
    testIntAckVectorIsTheHighestSources();
    testWr1FirstCharModeArmsItself();
    testTransmitUsesWr5WordLength();
    testLocalLoopbackIgnoresTheExternalPin();
    testSyncModesHaveNoStartBit();
    testSpecialReceiveVector();
    testUnusedReceiveBitsReadOne();
    std::printf("OK scc8530_smoke\n");
    return 0;
}
