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

// Super Serial Card ACIA smoke test — pins the 6551-shaped command /
// control / status / data behaviour against MAME `mos6551.cpp` as the
// source of truth. The TCP bridge / worker thread are out of scope here
// (no socket spinup); we drive the card via deviceSelectRead/Write the
// way the 6502 would, and inject "bytes from the wire" via the
// `deliverRxBytes` test-only entry point.
//
// What this gates (one assertion per item from TODO §1):
//
//   * Echo mode (REM, cmd bit 4) — MAME `mos6551.cpp:309, 584-594`.
//     Setting REM=1 with DTR asserted should loop each received byte
//     back into the TX queue. OVERRUN suppresses echo (real silicon
//     idles MARK).
//   * read_rdr clears errors + RDRF — MAME `mos6551.cpp:231-236`.
//     A sticky SR_OVERRUN bit must clear on the next $C0n8 read. RDRF
//     follows rxBuf.empty() so it clears as the queue drains.
//   * DTR side-effects — MAME `mos6551.cpp:290-292, 317-321`. cmd bit 0
//     == 0 (DTR de-asserted) disables RX/TX IRQ, drops a CTS-held TDR byte,
//     and blocks new TDR writes from queueing; bytes already accepted stay.
//   * DCD/DSR transitions raise IRQ — MAME `mos6551.cpp:443-461`.
//     onConnectionEdge raises IRQ_DCD|IRQ_DSR only when DTR is asserted;
//     plain status read confirms DCD+DSR bits track the connection
//     state.
//   * Overrun tracking — MAME `mos6551.cpp:542-543`. Filling rxBuf past
//     its bound sets SR_OVERRUN; the next status read sees it; read_rdr
//     clears it.
//   * Control reg baud — MAME `mos6551.cpp:271-285` + the SSC 1.8432 MHz
//     xtal. Writing index 14 ($0E) into ctl[3:0] should yield 9600 baud
//     = 960 bytes/sec; index 0 is "16x ext clk", treated as
//     unconstrained.
//   * Programmed reset (write to $C0n9) preserves parity bits 5-7 in
//     cmdReg — MAME `mos6551.cpp:264-270`.

#include "Keyboard.h"
#include "SlotBus.h"
#include "SlotPeripheral.h"
#include "SuperSerialCard.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string_view>
#include <thread>
#include <vector>

namespace {

// Slot $C0nX addresses for slot 2 (the SSC's conventional slot).
constexpr uint8_t kRdrAddr     = 0x8;   // $C0A8
constexpr uint8_t kStatusAddr  = 0x9;   // $C0A9
constexpr uint8_t kCommandAddr = 0xA;   // $C0AA
constexpr uint8_t kControlAddr = 0xB;   // $C0AB

// 6551 SR_* bits (mirror SuperSerialCard.h private constants).
constexpr uint8_t SR_PARITY_ERROR  = 0x01;
constexpr uint8_t SR_FRAMING_ERROR = 0x02;
constexpr uint8_t SR_OVERRUN       = 0x04;
constexpr uint8_t SR_RDRF          = 0x08;
constexpr uint8_t SR_TDRE          = 0x10;
constexpr uint8_t SR_DCD           = 0x20;
constexpr uint8_t SR_DSR           = 0x40;
constexpr uint8_t SR_IRQ           = 0x80;

void testDtrAndCommandDecode()
{
    SuperSerialCard ssc(2);

    // After construction the command register is zero → DTR=0 (de-asserted),
    // RX IRQ disabled (gated by !dtrAsserted_), echo off.
    assert(!ssc.dtrAsserted());
    assert(!ssc.rxIrqEnabled());
    assert(!ssc.echoMode());

    // Set DTR=1, RX IRQ enable bit 1=0, echo bit 4=0 → cmd=$01.
    ssc.deviceSelectWrite(kCommandAddr, 0x01);
    assert(ssc.dtrAsserted());
    assert(ssc.rxIrqEnabled());
    assert(!ssc.echoMode());

    // Set echo (bit 4) → cmd=$11.
    ssc.deviceSelectWrite(kCommandAddr, 0x11);
    assert(ssc.echoMode());

    // Mask the RX IRQ (bit 1=1) → cmd=$13. rxIrqEnable_ should go off.
    ssc.deviceSelectWrite(kCommandAddr, 0x13);
    assert(!ssc.rxIrqEnabled());
    assert(ssc.dtrAsserted());
    assert(ssc.echoMode());

    // De-assert DTR → all IRQs disabled.
    ssc.deviceSelectWrite(kCommandAddr, 0x10);
    assert(!ssc.dtrAsserted());
    assert(!ssc.rxIrqEnabled());

    std::printf("  ok: command decode (DTR / RX IRQ / echo)\n");
}

void testTdrWhileDtrDeasserted()
{
    SuperSerialCard ssc(2);
    // DTR de-asserted (cmd bit 0 = 0): writes to TDR should be dropped.
    ssc.deviceSelectWrite(kCommandAddr, 0x00);
    ssc.deviceSelectWrite(kRdrAddr, 'A');
    ssc.deviceSelectWrite(kRdrAddr, 'B');
    assert(ssc.txQueueDepth() == 0);

    // Assert DTR → TDR writes now queue.
    ssc.deviceSelectWrite(kCommandAddr, 0x01);
    ssc.deviceSelectWrite(kRdrAddr, 'X');
    assert(ssc.txQueueDepth() == 1);

    // De-assert DTR after the write. TDRE read 1 at once, so the byte left
    // the 6551 as far as the guest knows: it is on the wire, and closing the
    // port must not take it back (A2osX closes right after its last byte).
    ssc.deviceSelectWrite(kCommandAddr, 0x00);
    assert(ssc.txQueueDepth() == 1);

    std::printf("  ok: DTR side-effects on TDR\n");
}

void testClosingPortDiscardsParkedTdr()
{
    for (const bool programmedReset : {false, true}) {
        for (const bool reopenBeforeCts : {false, true}) {
            SuperSerialCard card(2);
            card.setPrinterTap(true);
            card.setCable(SuperSerialCard::Cable::NullModem);
            card.setInputLinesForTest(true, true, false);   // a device holding CTS off
            card.deviceSelectWrite(kCommandAddr, 0x01);
            card.deviceSelectWrite(kRdrAddr, 'X'); // parked behind inactive CTS
            assert(card.bytesTx() == 0);
            if (programmedReset) card.deviceSelectWrite(kStatusAddr, 0);
            else card.deviceSelectWrite(kCommandAddr, 0);
            assert(!card.dtrAsserted());
            if (reopenBeforeCts) card.deviceSelectWrite(kCommandAddr, 0x01);
            card.clearInputLinesForTest();              // CTS back
            assert(card.txQueueDepth() == 0 && "closing the port left an old byte in TDR");
            assert(card.bytesTx() == 0);
            std::vector<uint8_t> spool;
            card.drainPrinterSpoolFrom(0, spool);
            assert(spool.empty());
            if (!reopenBeforeCts) card.deviceSelectWrite(kCommandAddr, 0x01);
            card.deviceSelectWrite(kRdrAddr, 'Y');
            assert(card.txQueueDepth() == 1 && card.bytesTx() == 1);
            card.drainPrinterSpoolFrom(0, spool);
            assert((spool == std::vector<uint8_t>{'Y'}));
        }
    }
    std::printf("  ok: closing/resetting the port discards a CTS-held byte\n");
}

void testEchoLoopback()
{
    SuperSerialCard ssc(2);
    // Echo on (cmd $11), DTR asserted, RX IRQ enable bit clear.
    ssc.deviceSelectWrite(kCommandAddr, 0x11);
    const uint8_t payload[] = { 'H', 'i', '!' };
    ssc.deliverRxBytes(payload, sizeof(payload));
    // rxBuf and txBuf both hold the 3-byte payload.
    assert(ssc.rxQueueDepth() == 3);
    assert(ssc.txQueueDepth() == 3);

    // Drain rxBuf via $C0n8 — bytes come out in FIFO order.
    assert(ssc.deviceSelectRead(kRdrAddr) == 'H');
    assert(ssc.deviceSelectRead(kRdrAddr) == 'i');
    assert(ssc.deviceSelectRead(kRdrAddr) == '!');
    assert(ssc.rxQueueDepth() == 0);

    // Echo off → next batch lands only in rxBuf.
    ssc.deviceSelectWrite(kCommandAddr, 0x01);  // DTR on, echo off
    const uint8_t solo[] = { 'Z' };
    ssc.deliverRxBytes(solo, 1);
    assert(ssc.rxQueueDepth() == 1);
    assert(ssc.txQueueDepth() == 3);            // unchanged from previous run

    std::printf("  ok: echo mode loopback\n");
}

// Echo is the TRANSMITTER running, and the transmitter needs DTR.
//
// MAME parks TxD at MARK whenever DTR is de-asserted (`mos6551.cpp:317-321`)
// and the echo path in `:584-594` transmits through that same gate. POM2's own
// TDR write already honours it, so a card with DTR down dropped bytes the
// guest wrote while happily echoing bytes the peer sent — the transmitter
// running with its enable off.
void testEchoRequiresDtr()
{
    SuperSerialCard ssc(2);
    // Echo bit 4 set, DTR bit 0 CLEAR: $10.
    ssc.deviceSelectWrite(kCommandAddr, 0x10);
    assert(ssc.echoMode());
    assert(!ssc.dtrAsserted());

    const uint8_t payload[] = { 'n', 'o' };
    ssc.deliverRxBytes(payload, sizeof(payload));
    assert(ssc.rxQueueDepth() == 2);      // the guest still receives them
    assert(ssc.txQueueDepth() == 0);      // nothing is transmitted back

    // Assert DTR and the echo works again.
    ssc.deviceSelectWrite(kCommandAddr, 0x11);
    ssc.deliverRxBytes(payload, sizeof(payload));
    assert(ssc.txQueueDepth() == 2);

    std::printf("  ok: echo requires DTR\n");
}

// Word length and parity on RECEIVE.
//
// A host TCP stream has no wire parity, but the CHIP still frames what it is
// handed: with 7 data bits programmed, the eighth bit IS the parity bit — the
// receiver strips it and compares it against cmd[7:6]/cmd[5] (MAME
// `mos6551.cpp:310-315`). That is the whole of a 7E1 link, which is what
// period terminal software configures for a BBS, and none of it was modelled:
// the parity bit reached RDR as data and SR_PARITY_ERROR could never be set.
void testSevenBitWordAndParityError()
{
    SuperSerialCard ssc(2);
    // Control: 7 data bits (ctl[6:5] = 01 → $20) at 9600 (index $0E).
    ssc.deviceSelectWrite(kControlAddr, 0x2E);
    // Command: DTR on, parity enabled (bit 5), EVEN parity (cmd[7:6] = 01).
    ssc.deviceSelectWrite(kCommandAddr, 0x61);

    // 'A' = $41, two set bits → even parity bit is 0. Correct frame.
    const uint8_t good[] = { 0x41 };
    ssc.deliverRxBytes(good, 1);
    assert((ssc.deviceSelectRead(kStatusAddr) & SR_PARITY_ERROR) == 0);
    // The data reaching RDR is seven bits wide.
    assert(ssc.deviceSelectRead(kRdrAddr) == 0x41);

    // The same character with the parity bit wrongly set: $C1.
    const uint8_t bad[] = { 0xC1 };
    ssc.deliverRxBytes(bad, 1);
    assert((ssc.deviceSelectRead(kStatusAddr) & SR_PARITY_ERROR) != 0);
    // …and the parity bit is still stripped off the data.
    assert(ssc.deviceSelectRead(kRdrAddr) == 0x41);
    // Reading RDR clears the sticky error, MAME `mos6551.cpp:231-236`.
    assert((ssc.deviceSelectRead(kStatusAddr) & SR_PARITY_ERROR) == 0);

    // With parity DISABLED the eighth bit is data again and no error is
    // raised — 8-bit-clean transfers must not sprout parity errors.
    SuperSerialCard raw(2);
    raw.deviceSelectWrite(kControlAddr, 0x0E);   // 8 data bits
    raw.deviceSelectWrite(kCommandAddr, 0x01);   // DTR on, PME off
    const uint8_t binary[] = { 0xC1 };
    raw.deliverRxBytes(binary, 1);
    assert((raw.deviceSelectRead(kStatusAddr) & SR_PARITY_ERROR) == 0);
    assert(raw.deviceSelectRead(kRdrAddr) == 0xC1);

    // MARK and SPACE parity transmit a fixed bit and do NOT check it (6551
    // datasheet, PMC table: "parity check disabled"). Checking them flagged
    // every byte of a 7M1 link (bug hunt 2026-10-23).
    for (const uint8_t cmd : { uint8_t{0xA1}, uint8_t{0xE1} }) {   // mark, space
        SuperSerialCard m(2);
        m.deviceSelectWrite(kControlAddr, 0x2E);                  // 7 bits
        m.deviceSelectWrite(kCommandAddr, cmd);
        const uint8_t either[] = { 0x41, 0xC1 };
        for (uint8_t b : either) {
            m.deliverRxBytes(&b, 1);
            assert((m.deviceSelectRead(kStatusAddr) & SR_PARITY_ERROR) == 0 &&
                   "mark/space parity was checked");
            assert(m.deviceSelectRead(kRdrAddr) == 0x41);
        }
    }

    std::printf("  ok: 7-bit receive mask + parity error\n");
}

// The DIP banks at $C0n1/$C0n2, and the switch that is NOT one of them.
//
// MAME `a2ssc.cpp` puts baud rate in DSW1 bits 7-4 and Data Bits in DSW2
// bit 5, and keeps the SW2-6 interrupt switch in a THIRD port (DSWX) that the
// IRQ gate reads and the guest cannot. POM2 had DSW1 = $A8, whose baud nibble
// is 2400 rather than the 19200 its comment claimed, and spent DSW2 bit 5 on
// the interrupt switch — so toggling interrupts in the panel rewrote the word
// length a driver reads back from the card.
void testDipSwitchLayout()
{
    SuperSerialCard ssc(2);

    // $C0n1 returns DSW1, $C0n2 returns DSW2, $C0n0 returns both AND-ed,
    // $C0n3 returns $FF (nothing selected).
    const uint8_t dsw1 = ssc.deviceSelectRead(0x1);
    const uint8_t dsw2 = ssc.deviceSelectRead(0x2);
    assert(ssc.deviceSelectRead(0x0) == (dsw1 & dsw2));
    assert(ssc.deviceSelectRead(0x3) == 0xFF);

    // Baud rate lives in bits 7-4; $F0 is the top of the 50-19200 ladder.
    assert((dsw1 & 0xF0) == 0xF0);

    // The interrupt switch is on by default and moving it leaves BOTH
    // memory-mapped banks untouched.
    assert(ssc.irqDipEnabled());
    ssc.setIrqDipEnabled(false);
    assert(!ssc.irqDipEnabled());
    assert(ssc.deviceSelectRead(0x1) == dsw1);
    assert(ssc.deviceSelectRead(0x2) == dsw2);
    ssc.setIrqDipEnabled(true);
    assert(ssc.irqDipEnabled());

    std::printf("  ok: DIP layout follows a2ssc, IRQ switch is not in it\n");
}

void testOverrunAndRdrClear()
{
    SuperSerialCard ssc(2);
    ssc.deviceSelectWrite(kCommandAddr, 0x01);  // DTR on, RX IRQ enabled

    // Push more than the 4 K ring can hold: SR_OVERRUN latches and the LATER
    // bytes are lost ([B] SSC manual 1981 p. 116, page image: "subsequent
    // characters are lost").
    std::vector<uint8_t> blast(5000, 0xAA);
    blast[0] = 0x5C;
    blast[4095] = 0x5D;
    ssc.deliverRxBytes(blast.data(), blast.size());
    assert(ssc.rxQueueDepth() == 4096);
    assert((ssc.statusErrorBits() & SR_OVERRUN) != 0);

    // Status read shows OVERRUN, RDRF, DCD/DSR (no client → off), TDRE.
    // It also clears the IRQ source mask (MAME `mos6551.cpp:244-248`).
    const uint8_t st = ssc.deviceSelectRead(kStatusAddr);
    assert(st & SR_TDRE);
    assert(st & SR_RDRF);
    assert(st & SR_OVERRUN);
    // ACTIVE-LOW pins: bits SET means "line inactive" (no carrier / not
    // ready) — MAME mos6551 device_reset sets both, AppleWin returns
    // ST_DSR|ST_DCD when nothing is attached. POM2 had this inverted
    // until 2026-07-29.
    assert((st & (SR_DCD | SR_DSR)) == (SR_DCD | SR_DSR));   // no client
    // No SR_IRQ flagged here — status read just consumed it and the
    // returned byte snapshots the *current* status (MAME returns the
    // pre-clear status, but POM2's order-of-evaluation is symmetric
    // since irqState_ != 0 was true at the time the byte was computed).
    assert(ssc.irqState() == 0);                // cleared by status read

    // RDR read clears SR_OVERRUN per MAME `mos6551.cpp:231-236`.
    assert(ssc.deviceSelectRead(kRdrAddr) == 0x5C && "the oldest byte is kept");
    assert((ssc.statusErrorBits() & SR_OVERRUN) == 0);
    uint8_t last = 0;
    while (ssc.rxQueueDepth() > 0) last = ssc.deviceSelectRead(kRdrAddr);
    assert(last == 0x5D && "the bytes past the ring are the ones lost");

    std::printf("  ok: overrun set on overflow, cleared on RDR read\n");
}

void testProgrammedResetPreservesParity()
{
    SuperSerialCard ssc(2);
    // Set parity = even, echo = 1, RX IRQ enable = 1, DTR = 1 → cmd $7B.
    ssc.deviceSelectWrite(kCommandAddr, 0x7B);
    assert(ssc.echoMode());
    assert(ssc.dtrAsserted());

    // Programmed reset (any write to $C0n9). MAME clears the low 5 bits
    // (DTR/IRQ-en/tx-ctl/echo) but preserves parity bits 5-7.
    ssc.deviceSelectWrite(kStatusAddr, 0x00);
    // DTR de-asserted (bit 0 cleared), echo cleared (bit 4 cleared).
    assert(!ssc.dtrAsserted());
    assert(!ssc.echoMode());
    // The cmd register value should retain bits 5-7 (parity = 011) but
    // have its low 5 bits zeroed.
    // 0x7B = 0111 1011 → reset to 0110 0000 = 0x60.
    // We read the value back via the device select read.
    const uint8_t cmd = ssc.deviceSelectRead(kCommandAddr);
    assert(cmd == 0x60);

    std::printf("  ok: programmed reset preserves parity bits\n");
}

// [B] Synertek SY6551, 1983 Data Book p. 3-184 Fig. 8, and Rockwell R6551 (Jan
// 1981) p. 3 (page images): a programmed reset leaves status bit 7 unchanged,
// so a pending line interrupt waits for the status read. [D] MAME
// mos6551.cpp:316-323 @ mame0289 drops it.
void testProgrammedResetKeepsLineInterrupt()
{
    for (const bool builtIn : {false, true}) {
        SuperSerialCard ssc(2);
        ssc.setBuiltInPort(builtIn);
        ssc.setCable(SuperSerialCard::Cable::NullModem);
        ssc.deviceSelectWrite(kCommandAddr, 0x09);   // DTR on, IRD clear
        (void)ssc.deviceSelectRead(kStatusAddr);
        ssc.advanceCycles(1);
        assert(!ssc.slotIrqAsserted());
        ssc.setCable(SuperSerialCard::Cable::Modem);            // no call: DCD drops
        (void)ssc.deviceSelectRead(kStatusAddr);
        assert(!(ssc.deviceSelectRead(kStatusAddr) & 0x80));
        ssc.forceModemCarrier(true);                            // AT&C0 is an edge too
        assert(ssc.deviceSelectRead(kStatusAddr) & 0x80);
        ssc.setCable(SuperSerialCard::Cable::PrinterOffline);   // DCD drops
        ssc.advanceCycles(1);
        assert(ssc.slotIrqAsserted());
        ssc.deviceSelectWrite(kStatusAddr, 0x00);    // programmed reset
        ssc.advanceCycles(1);
        assert(ssc.slotIrqAsserted() && "still pending after a programmed reset");
        assert((ssc.deviceSelectRead(kStatusAddr) & 0x80) != 0);
        assert(!ssc.slotIrqAsserted() && "the status read clears it");
    }
    std::printf("  ok: programmed reset leaves a pending DCD/DSR interrupt\n");
}

void testControlRegBaud()
{
    SuperSerialCard ssc(2);
    // Index 0 = "16 times external clock" (SSC manual, Table A-7), and on
    // this card the 16x clock is the 1.8432 MHz crystal: 115,200 baud. It is
    // what ADTPro programs ($10) for its fastest setting. POM2 used to pace
    // nothing at all here.
    ssc.deviceSelectWrite(kControlAddr, 0x10);
    assert(std::abs(ssc.bytesPerSecond() - 11520.0) < 1e-6);
    ssc.deviceSelectWrite(kControlAddr, 0x00);
    assert(std::abs(ssc.bytesPerSecond() - 11520.0) < 1e-6);

    // Index 14 = 9600 baud. 1.8432 MHz / (12 * 16) = 9600 / 10 = 960 bps.
    ssc.deviceSelectWrite(kControlAddr, 0x0E);
    assert(std::abs(ssc.bytesPerSecond() - 960.0) < 1e-6);

    // Index 15 = 19200 baud = 1920 bps.
    ssc.deviceSelectWrite(kControlAddr, 0x0F);
    assert(std::abs(ssc.bytesPerSecond() - 1920.0) < 1e-6);

    // Index 6 = 300 baud = 30 bps.
    ssc.deviceSelectWrite(kControlAddr, 0x06);
    assert(std::abs(ssc.bytesPerSecond() - 30.0) < 1e-6);

    // Read-back of control reg returns the byte we wrote.
    assert(ssc.deviceSelectRead(kControlAddr) == 0x06);

    // The character time is the whole frame the guest programmed, not a
    // fixed 10 bits (bug hunt 2026-12-17); the parity bit counts when the
    // command register's PME is on.
    // Stop bits (control bit 7 = SBN), bug hunt 2026-12-22. Read as PAGE
    // IMAGES:
    // [B] MOS 6551 data sheet, Fig. 6 "Control Register Format", p. 7:
    //     "0 = 1 Stop Bit / 1 = 2 Stop Bits / 1 Stop Bit if Word Length = 8
    //     Bits and Parity* / 1½ Stop Bits if Word Length = 5 Bits and No
    //     Parity", "*This allows for 9-bit transmission (8 data bits plus
    //     parity)".
    // [B] Rockwell R6551 data sheet (Jan 1981), p. 2, R6551 Control
    //     Register: "1 = 2 Stop Bits / = 1½ Stop Bits (For WL = 5 and No
    //     Parity) / = 1 Stop Bit (For WL = 8 and Parity)".
    // The W65C51N sheet (WDC, March 18 2024) p. 12 says "1½ stop bits if the
    // word length is 5 and 2 stop bits in all other configurations", but
    // that part has no parity at all (p. 8): it cannot decide the parity
    // cases. Until 2026-12-22 POM2 read the WDC sentence (12 bits at 8 +
    // parity + SBN).
    ssc.deviceSelectWrite(kControlAddr, 0x9E);          // 9600, 8 data, 2 stop
    assert(std::abs(ssc.bytesPerSecond() - 9600.0 / 11.0) < 1e-6);
    ssc.deviceSelectWrite(kControlAddr, 0x6E);          // 9600, 5 data, 1 stop
    assert(std::abs(ssc.bytesPerSecond() - 9600.0 / 7.0) < 1e-6);
    ssc.deviceSelectWrite(kControlAddr, 0xEE);          // 9600, 5 data, 1.5 stop
    assert(std::abs(ssc.bytesPerSecond() - 9600.0 / 7.5) < 1e-6);
    ssc.deviceSelectWrite(kControlAddr, 0x9E);
    ssc.deviceSelectWrite(kCommandAddr, 0x21);          // 8 + odd parity + 1 stop: 11 bits
    assert(std::abs(ssc.bytesPerSecond() - 9600.0 / 11.0) < 1e-6);
    ssc.deviceSelectWrite(kControlAddr, 0xEE);          // 5 + parity + 2 stop: 9 bits
    assert(std::abs(ssc.bytesPerSecond() - 9600.0 / 9.0) < 1e-6);
    ssc.deviceSelectWrite(kControlAddr, 0xAE);          // 7 + parity + 2 stop: 11 bits
    assert(std::abs(ssc.bytesPerSecond() - 9600.0 / 11.0) < 1e-6);
    ssc.deviceSelectWrite(kControlAddr, 0x6E);          // 5 + parity + 1 stop: 8 bits
    assert(std::abs(ssc.bytesPerSecond() - 9600.0 / 8.0) < 1e-6);
    ssc.deviceSelectWrite(kControlAddr, 0x1E);          // 8 + parity, SBN off: 11 bits
    assert(std::abs(ssc.bytesPerSecond() - 9600.0 / 11.0) < 1e-6);
    ssc.deviceSelectWrite(kControlAddr, 0x9E);
    ssc.deviceSelectWrite(kCommandAddr, 0x01);          // parity off again: 8N2
    assert(std::abs(ssc.bytesPerSecond() - 9600.0 / 11.0) < 1e-6);
    ssc.deviceSelectWrite(kControlAddr, 0xEE);          // 5N1.5 again
    assert(std::abs(ssc.bytesPerSecond() - 9600.0 / 7.5) < 1e-6);
    ssc.deviceSelectWrite(kControlAddr, 0x06);

    std::printf("  ok: control reg baud-rate decode\n");
}

void testRxIrqGatedByCommand()
{
    SuperSerialCard ssc(2);

    // Case 1: cmd $01 — DTR on, RX IRQ enable bit 1 = 0. deliverRxBytes
    // should raise IRQ_RDRF.
    ssc.deviceSelectWrite(kCommandAddr, 0x01);
    const uint8_t b1[] = { 'a' };
    ssc.deliverRxBytes(b1, 1);
    assert(ssc.irqState() & 0x04);              // IRQ_RDRF

    // Status read clears all sources.
    ssc.deviceSelectRead(kStatusAddr);
    assert(ssc.irqState() == 0);

    // Case 2: cmd $03 — DTR on, RX IRQ disabled (bit 1 = 1). No IRQ.
    ssc.deviceSelectWrite(kCommandAddr, 0x03);
    ssc.deliverRxBytes(b1, 1);
    assert((ssc.irqState() & 0x04) == 0);

    // ...and arming it with that byte still in the ring raises it.
    ssc.deviceSelectWrite(kCommandAddr, 0x01);
    assert(ssc.irqState() & 0x04);

    // A //c port's DTR is RTS*: low in echo mode ($11), high at $01.
    SuperSerialCard port(2);
    port.setBuiltInPort(true);
    port.deviceSelectWrite(kCommandAddr, 0x09);
    const auto drops = port.dtrDrops();
    port.deviceSelectWrite(kCommandAddr, 0x11);
    assert(port.dtrDrops() == drops);
    port.deviceSelectWrite(kCommandAddr, 0x01);
    assert(port.dtrDrops() == drops + 1);

    // Case 3: cmd $00 — DTR off, RX IRQ also off via DTR gate.
    ssc.deviceSelectWrite(kCommandAddr, 0x00);
    ssc.deliverRxBytes(b1, 1);
    assert((ssc.irqState() & 0x04) == 0);

    // A read of RDR alone does not release the line: only the status read
    // does (MAME `mos6551.cpp` read_rdr / read_status; MEMORY-004). With
    // more bytes queued, the RDR read re-arms for the next one.
    ssc.deviceSelectWrite(kCommandAddr, 0x01);
    while (ssc.rxQueueDepth()) (void)ssc.deviceSelectRead(kRdrAddr);   // the cases above
    (void)ssc.deviceSelectRead(kStatusAddr);
    const uint8_t one[] = { 'x' };
    ssc.deliverRxBytes(one, 1);
    assert(ssc.irqState() & 0x04);
    (void)ssc.deviceSelectRead(kRdrAddr);              // the only byte
    assert((ssc.irqState() & 0x04) && "RDR read keeps the IRQ");
    (void)ssc.deviceSelectRead(kStatusAddr);
    assert(ssc.irqState() == 0 && "status read releases it");
    // Two queued: the ISR's status read releases, its RDR read re-arms.
    const uint8_t two[] = { 'y', 'z' };
    ssc.deliverRxBytes(two, 2);
    (void)ssc.deviceSelectRead(kStatusAddr);
    assert(ssc.irqState() == 0);
    (void)ssc.deviceSelectRead(kRdrAddr);              // 'y'
    assert((ssc.irqState() & 0x04) && "a byte left: the next interrupt is due");

    std::printf("  ok: RX IRQ gated by cmd bit 1 + DTR\n");
}

void testCommandRegWriteClearsPendingRxIrq()
{
    // MAME `mos6551.cpp:293-296`: when the new command value disables the
    // RX IRQ enable, any pending IRQ_RDRF source is cleared and the line
    // re-evaluated.
    SuperSerialCard ssc(2);
    ssc.deviceSelectWrite(kCommandAddr, 0x01);  // DTR on, RX IRQ on
    const uint8_t b[] = { 'q' };
    ssc.deliverRxBytes(b, 1);
    assert(ssc.irqState() & 0x04);

    // Disable RX IRQ (bit 1 = 1) — pending RDRF source should go away.
    ssc.deviceSelectWrite(kCommandAddr, 0x03);
    assert((ssc.irqState() & 0x04) == 0);

    std::printf("  ok: cmd write clears pending IRQ when enable goes off\n");
}

void testTelnetLineEndingNormalisation()
{
    // SuperSerialCard::normalizeLineEndings — telnet RX line-ending fixup.
    // RFC 854: a bare carriage return is transmitted as CR NUL, ENTER as
    // CR LF. The Apple II expects CR alone. Regression pinned here: the
    // NUL in CR NUL LF used to reset prevCR before being dropped, leaking
    // a spurious second CR (CR NUL LF → CR CR instead of CR).
    auto norm = [](std::vector<uint8_t> in) {
        bool prevCR = false;
        const size_t m =
            SuperSerialCard::normalizeLineEndings(in.data(), in.size(), prevCR);
        in.resize(m);
        return in;
    };
    assert((norm({0x0D, 0x00})       == std::vector<uint8_t>{0x0D}));        // CR NUL → CR
    assert((norm({0x0D, 0x00, 0x0A}) == std::vector<uint8_t>{0x0D}));        // CR NUL LF → CR (the bug)
    assert((norm({0x0D, 0x0A})       == std::vector<uint8_t>{0x0D}));        // CR LF → CR
    assert((norm({0x0A})             == std::vector<uint8_t>{0x0D}));        // bare LF → CR
    assert(norm({0x00}).empty());                                           // lone NUL dropped
    assert((norm({'H','i',0x0D,0x00,0x0A,'!'})
                == std::vector<uint8_t>{'H','i',0x0D,'!'}));                 // embedded, passthrough

    // Regression: CR LF split across two recv() chunks. The caller-owned
    // prevCR state must span the seam — a per-call local turned the LF at
    // the head of chunk 2 into a SECOND CR (one spurious ENTER roughly
    // every 128 pasted lines through the 256-byte scratch reads).
    {
        bool prevCR = false;
        std::vector<uint8_t> c1{'A', 0x0D};
        std::vector<uint8_t> c2{0x0A, 'B'};
        c1.resize(SuperSerialCard::normalizeLineEndings(c1.data(), c1.size(), prevCR));
        c2.resize(SuperSerialCard::normalizeLineEndings(c2.data(), c2.size(), prevCR));
        assert((c1 == std::vector<uint8_t>{'A', 0x0D}));
        assert((c2 == std::vector<uint8_t>{'B'}));   // LF swallowed across the seam
    }
    // Same seam with the RFC 854 CR NUL LF spelling: CR ends chunk 1,
    // NUL LF opens chunk 2.
    {
        bool prevCR = false;
        std::vector<uint8_t> c1{0x0D};
        std::vector<uint8_t> c2{0x00, 0x0A};
        c1.resize(SuperSerialCard::normalizeLineEndings(c1.data(), c1.size(), prevCR));
        c2.resize(SuperSerialCard::normalizeLineEndings(c2.data(), c2.size(), prevCR));
        assert((c1 == std::vector<uint8_t>{0x0D}));
        assert(c2.empty());
    }
    std::printf("  ok: telnet CR/NUL/LF normalisation\n");
}

// RFC 856 BINARY, once AGREED, switches the NVT line-ending rules off for
// that direction. POM2 answered DO/WILL BINARY (since 2026-09-07) and kept
// translating — NULs eaten, LF → CR, CR LF collapsed — so the 8-bit-clean
// transfers the TDR path exists for (XMODEM, ADTPro) were corrupted.
void testTelnetBinaryHonoured()
{
    SuperSerialCard ssc(2);
    ssc.resetTelnet();
    auto rx = [&](std::vector<uint8_t> in) {
        const size_t m = ssc.processTransportTextRx(in.data(), in.size());
        in.resize(m);
        return in;
    };
    // Without negotiation: NVT rules apply (NUL dropped, LF → CR, CR LF → CR).
    assert((rx({0x01, 0x00, 0x0A, 0x0D, 0x00, 0x0D, 0x0A, 0xFF, 0xFF, 0x7E}) ==
            std::vector<uint8_t>{0x01, 0x0D, 0x0D, 0x0D, 0xFF, 0x7E}));
    // The peer negotiates BINARY both ways; we agree.
    ssc.resetTelnet();
    assert(rx({0xFF, 0xFD, 0x00, 0xFF, 0xFB, 0x00}).empty());
    // From here the payload is byte-exact except the IAC IAC un-doubling.
    assert((rx({0x01, 0x00, 0x0A, 0x0D, 0x00, 0x0D, 0x0A, 0xFF, 0xFF, 0x7E}) ==
            std::vector<uint8_t>{0x01, 0x00, 0x0A, 0x0D, 0x00, 0x0D, 0x0A, 0xFF, 0x7E}));
    std::printf("  telnet BINARY honoured after negotiation OK\n");
}

// Bug hunt #8: BINARY never turned back off. The "never answer a refusal we
// already agree with" guard returned BEFORE the state update, so a DONT /
// WONT BINARY from the peer after the option had been enabled left both
// flags set for the life of the connection: the guest's CR went out bare
// instead of CR NUL, and every ENTER from the terminal reached the guest as
// CR followed by a spurious LF. RFC 1143 §7 also requires the WONT / DONT
// answer for a refusal that actually changes state.
void testTelnetBinaryTurnsBackOff()
{
    SuperSerialCard ssc(2);
    ssc.resetTelnet();
    ssc.deviceSelectWrite(kCommandAddr, 0x01);   // DTR on
    auto rx = [&](std::vector<uint8_t> in) {
        const size_t m = ssc.processTransportTextRx(in.data(), in.size());
        in.resize(m);
        return in;
    };
    auto guestCr = [&]() {
        std::vector<uint8_t> out;
        (void)ssc.drainTransportTx(out);         // flush whatever is queued
        out.clear();
        ssc.deviceSelectWrite(kRdrAddr, 0x0D);   // guest transmits CR
        (void)ssc.drainTransportTx(out);
        return out;
    };

    // Peer: DO BINARY (we WILL) and WILL BINARY (we DO).
    assert(rx({0xFF, 0xFD, 0x00, 0xFF, 0xFB, 0x00}).empty());
    (void)ssc.pendingTelnetReply();
    assert((guestCr() == std::vector<uint8_t>{0x0D}) && "BINARY: bare CR");

    // Peer turns our direction off: DONT BINARY → we answer WONT and go back
    // to NVT CR NUL.
    assert(rx({0xFF, 0xFE, 0x00}).empty());
    assert((ssc.pendingTelnetReply() == std::vector<uint8_t>{0xFF, 0xFC, 0x00}) &&
           "no IAC WONT BINARY answer to DONT BINARY");
    assert((guestCr() == std::vector<uint8_t>{0x0D, 0x00}) &&
           "NVT CR NUL not restored after DONT BINARY");

    // Peer turns its direction off: WONT BINARY → we answer DONT and the RX
    // side collapses CR LF again.
    assert(rx({0xFF, 0xFC, 0x00}).empty());
    assert((ssc.pendingTelnetReply() == std::vector<uint8_t>{0xFF, 0xFE, 0x00}) &&
           "no IAC DONT BINARY answer to WONT BINARY");
    assert((rx({'A', 0x0D, 0x0A, 'B'}) == std::vector<uint8_t>{'A', 0x0D, 'B'}) &&
           "NVT CR LF collapse not restored after WONT BINARY");

    // Control: a cold refusal of an option that is already off stays silent
    // (the option loop RFC 854 warns about).
    ssc.resetTelnet();
    assert(rx({0xFF, 0xFE, 0x00, 0xFF, 0xFC, 0x00}).empty());
    assert(ssc.pendingTelnetReply().empty());
    std::printf("  ok: telnet BINARY turns back off (WONT/DONT answered)\n");
}

void testTelnetIacFsm()
{
    // processTelnetRx — persistent IAC state machine. Pins: variable-length
    // IAC SB … IAC SE subnegotiation fully swallowed (R6-#1, the NAWS leak),
    // 3-byte WILL/WONT/DO/DONT swallowed, IAC IAC → literal 0xFF, and an IAC
    // sequence SPLIT across recv() chunks parsed correctly (R6-#2).
    SuperSerialCard ssc(2);
    auto filter = [&](std::vector<uint8_t> in) {
        const size_t m = ssc.processTelnetRx(in.data(), in.size());
        in.resize(m);
        return in;
    };
    ssc.resetTelnet();
    assert((filter({0xFF,0xFA,0x1F,0x00,0x50,0x00,0x18,0xFF,0xF0,'A'})   // IAC SB NAWS … IAC SE
                == std::vector<uint8_t>{'A'}));
    ssc.resetTelnet();
    assert((filter({0xFF,0xFB,0x01,'X'}) == std::vector<uint8_t>{'X'}));  // WILL ECHO (3-byte)
    ssc.resetTelnet();
    assert((filter({'A',0xFF,0xFF,'B'}) == std::vector<uint8_t>{'A',0xFF,'B'})); // IAC IAC → 0xFF
    // Split across two chunks — the trailing IAC must be remembered.
    ssc.resetTelnet();
    auto c1 = filter({'A', 0xFF});           // 'A', then a dangling IAC
    auto c2 = filter({0xFB, 0x01, 'B'});     // …WILL ECHO completes, then 'B'
    c1.insert(c1.end(), c2.begin(), c2.end());
    assert((c1 == std::vector<uint8_t>{'A','B'}));
    std::printf("  ok: telnet IAC FSM (SB / WILL / IAC-IAC / split chunk)\n");
}

void testTelnetTxEscaping()
{
    // appendTelnetTxEscaped — RFC 854 conformance on the OUTBOUND leg
    // (applied by the TX drain in telnet text mode; raw mode bypasses):
    //   * data $FF doubles to IAC IAC, otherwise the peer parses it as the
    //     start of a command sequence;
    //   * a bare CR (the Apple II newline) transmits as CR NUL.
    auto esc = [](std::vector<uint8_t> in) {
        std::vector<uint8_t> out;
        for (uint8_t b : in) SuperSerialCard::appendTelnetTxEscaped(out, b);
        return out;
    };
    assert((esc({0xFF})           == std::vector<uint8_t>{0xFF, 0xFF}));
    assert((esc({0xFF, 0xFF})     == std::vector<uint8_t>{0xFF, 0xFF, 0xFF, 0xFF}));
    assert((esc({0x0D})           == std::vector<uint8_t>{0x0D, 0x00}));
    assert((esc({'H', 'i', 0x0D}) == std::vector<uint8_t>{'H', 'i', 0x0D, 0x00}));
    assert((esc({0x0A})           == std::vector<uint8_t>{0x0A}));      // LF untouched
    assert((esc({'A', 'Z', 0x00}) == std::vector<uint8_t>{'A', 'Z', 0x00}));
    std::printf("  ok: telnet TX escaping (IAC IAC / CR NUL)\n");
}

void testStatusReadDcdDsr()
{
    SuperSerialCard ssc(2);
    // No client connected → DCD + DSR bits SET (active-low pins idle high).
    const uint8_t s1 = ssc.deviceSelectRead(kStatusAddr);
    assert((s1 & (SR_DCD | SR_DSR)) == (SR_DCD | SR_DSR));
    // TDRE always set in POM2 (TCP buffers TX).
    assert(s1 & SR_TDRE);

    std::printf("  ok: status DCD/DSR mirror connection state\n");
}

// [B] R6551 p. 2-114 and W65C51N p. 10: both levels at the first
// interrupt survive until STATUS. A change meanwhile can interrupt again.
void testLineStatusHeldUntilRead()
{
    SuperSerialCard ssc(2);
    ssc.setInputLinesForTest(true, true, true);
    ssc.deviceSelectWrite(kCommandAddr, 0x09);
    ssc.setInputLinesForTest(false, true, true);    // DCD drops
    ssc.setInputLinesForTest(true, false, false);   // DCD back, DSR and CTS drop
    std::vector<uint8_t> snap;
    ssc.appendSnapshotState(snap);
    for (const bool restore : {false, true}) {
        if (restore) ssc.loadSnapshotState(snap.data(), snap.size());
        assert(ssc.deviceSelectRead(kStatusAddr) == (SR_IRQ | SR_DCD));  // CTS is live
        assert(ssc.slotIrqAsserted());
        assert(ssc.deviceSelectRead(kStatusAddr) == (SR_IRQ | SR_DSR));
        assert(!ssc.slotIrqAsserted());
        assert(ssc.deviceSelectRead(kStatusAddr) == SR_DSR);
    }
    // A real transport callback pair between two polls, no pin overrides.
    SuperSerialCard peer(2);
    peer.deviceSelectWrite(kCommandAddr, 0x09);
    peer.onTransportConnected();
    peer.onTransportDisconnected();
    assert(peer.deviceSelectRead(kStatusAddr) == (SR_IRQ | SR_TDRE));
    assert(peer.deviceSelectRead(kStatusAddr) == (SR_IRQ | SR_TDRE | SR_DCD | SR_DSR));
    assert(peer.deviceSelectRead(kStatusAddr) == (SR_TDRE | SR_DCD | SR_DSR));

    // This is a pair of latched levels, not a queue of transitions.
    peer.onTransportConnected();
    peer.onTransportDisconnected();
    peer.onTransportConnected();
    assert(peer.deviceSelectRead(kStatusAddr) == (SR_IRQ | SR_TDRE));
    assert(peer.deviceSelectRead(kStatusAddr) == SR_TDRE);
    std::printf("  ok: DCD and DSR held through STATUS, CTS stays live\n");
}

// The cable's modem lines. Default = the modem: with DTR asserted, a peer
// edge toggles DCD/DSR and interrupts (MAME parity). Tied = a null-modem /
// USB-serial cable: no bit moves, no interrupt — A2 File Cmd's VDrive
// driver (command $0B, no interrupt handler) died of ProDOS's "RESTART
// SYSTEM - $01" when its host closed the socket.
void testTiedModemLinesSilenceThePeerEdge()
{
    {
        // [B] WDC W65C51N datasheet p. 10 (a CMOS part): a DCD/DSR edge interrupts "unless
        // bit 1 of the Command Register (IRD) is set to a 1 to disable IRQB".
        // Command $09 leaves IRD clear, so the edge DOES interrupt.
        SuperSerialCard ssc(2);
        ssc.deviceSelectWrite(kCommandAddr, 0x09);   // DTR on, IRD clear
        ssc.onTransportConnected();
        (void)ssc.deviceSelectRead(kStatusAddr);     // the connect edge, seen
        ssc.onTransportDisconnected();
        assert((ssc.irqState() & 0x03) != 0 && "a modem drop interrupts when IRD is clear");
        const uint8_t s = ssc.deviceSelectRead(kStatusAddr);
        assert((s & (SR_DCD | SR_DSR)) == (SR_DCD | SR_DSR));
    }
    {
        // The counter-proof: command $0B sets IRD, so the same edge raises
        // NOTHING. Until 2026-11-01 this asserted the opposite, MAME's
        // `if (!m_dtr)` — which, with SW2-6 on, killed ProDOS under every
        // polling driver, $0B being what the Apple 341-0065-A firmware, the
        // //c ROM and A2 File Cmd's VDrive all write. [B] Synertek's SY6551
        // (the SSC's part) and Rockwell's NMOS R6551 agree with MAME: this pins POM2's choice for
        // the SLOT card (DEV § Super Serial Card, "Tied modem lines").
        SuperSerialCard ssc(2);
        ssc.deviceSelectWrite(kCommandAddr, 0x0B);   // DTR on, IRD SET
        ssc.onTransportConnected();
        (void)ssc.deviceSelectRead(kStatusAddr);
        ssc.onTransportDisconnected();
        assert((ssc.irqState() & 0x03) == 0 &&
               "IRD=1 disables the DCD/DSR interrupt (W65C51N p. 10)");
    }
    // A //c's built-in port: DTR alone ([B] Synertek SY6551, Apple IIc TRM
    // App. E's $0F; [C] the //c ROM 0). Both edges, by the peer and by the
    // cable; and nothing with DTR off.
    for (const uint8_t command : {0x0B, 0x0F, 0x02}) {
        const bool dtr = command & 1;
        SuperSerialCard port(2);
        port.setBuiltInPort(true);
        port.deviceSelectWrite(kCommandAddr, command);
        port.onTransportConnected();
        assert(((port.irqState() & 0x03) != 0) == dtr && "//c port: a carrier edge follows DTR");
        (void)port.deviceSelectRead(kStatusAddr);
        assert((port.irqState() & 0x03) == 0 && "the status read acknowledges it");
        port.onTransportDisconnected();
        assert(((port.irqState() & 0x03) != 0) == dtr);
        (void)port.deviceSelectRead(kStatusAddr);
        port.setCable(SuperSerialCard::Cable::NullModem);
        (void)port.deviceSelectRead(kStatusAddr);
        port.setCable(SuperSerialCard::Cable::PrinterOffline);     // DCD drops
        assert(((port.irqState() & 0x01) != 0) == dtr && "//c port: a cable edge follows DTR");
    }
    {
        SuperSerialCard ssc(2);
        ssc.setModemLinesTied(true);
        ssc.deviceSelectWrite(kCommandAddr, 0x0B);
        ssc.onTransportConnected();
        (void)ssc.deviceSelectRead(kStatusAddr);
        assert(ssc.irqState() == 0);
        ssc.onTransportDisconnected();
        assert(ssc.irqState() == 0 && "a tied cable must raise no DCD/DSR interrupt");
        const uint8_t s = ssc.deviceSelectRead(kStatusAddr);
        assert((s & (SR_DCD | SR_DSR)) == 0 && "tied lines read active with no peer");
    }
    std::printf("  ok: tied modem lines: a peer edge moves no bit and raises no IRQ\n");
}

}  // namespace

void testRawModeFlag()
{
    // Raw-mode (`ssc_raw_mode`, 3f42efc) gates the inbound telnet pipeline:
    // when ON the TCP worker skips BOTH processTelnetRx (IAC strip) AND
    // normalizeLineEndings (CR/NUL/LF fixup) — SuperSerialCard.cpp:256-261.
    // Those two transforms are pinned by testTelnetIacFsm +
    // testTelnetLineEndingNormalisation; here we pin the FLAG contract. The
    // default MUST be off so stock telnet clients get line-ending
    // normalisation without opting in — defaulting it on would silently
    // corrupt CR handling for every connection.
    SuperSerialCard ssc(2);
    assert(!ssc.rawMode());            // default: telnet processing ON
    ssc.setRawMode(true);
    assert(ssc.rawMode());
    ssc.setRawMode(false);
    assert(!ssc.rawMode());
    std::printf("  ok: raw-mode flag default-off + toggle\n");
}

void testPascalIdBlock()
{
    // Apple II Pascal 1.1 firmware protocol. Pascal recognises the card by the
    // ID bytes, then dispatches through the four entry OFFSETS at $Cn0D-$Cn10
    // (low byte of each routine in the $Cn page). Layout matches the real SSC
    // ROM (6502disassembly.com/a2-rom/SSC). Before this the SSC published the
    // ID bytes but no entry table → Pascal jumped into NOP fill.
    SuperSerialCard ssc(2);

    // The page is hand-assembled and every region declares where it ends
    // (SlotRomAsm.h). The entry table below is exactly the reason it has to:
    // $Cn0D-$Cn10 are the LOW BYTES of four routines, so a routine that
    // outgrew its region and pushed its neighbour down would leave Pascal
    // dispatching into the middle of an instruction — the SmartPort failure,
    // with a Pascal interpreter instead of ProDOS on the receiving end.
    assert(!ssc.romLayoutError());

    assert(ssc.slotRomRead(0x05) == 0x38);     // Pascal 1.1 sig 1
    assert(ssc.slotRomRead(0x07) == 0x18);     // Pascal 1.1 sig 2
    assert(ssc.slotRomRead(0x0B) == 0x01);     // generic Pascal 1.1 signature
    assert(ssc.slotRomRead(0x0C) == 0x31);     // device signature (comms, class 3)

    const uint8_t pinit  = ssc.slotRomRead(0x0D);
    const uint8_t pread  = ssc.slotRomRead(0x0E);
    const uint8_t pwrite = ssc.slotRomRead(0x0F);
    const uint8_t pstat  = ssc.slotRomRead(0x10);
    // Moved 2026-10-24 when `dispatch` grew the real firmware's KSW test
    // (CARDS-012); the routines follow, and the table with them.
    assert(pinit == 0x60 && pread == 0x68 && pwrite == 0x78 && pstat == 0x88);

    // Each offset must point at real code, not NOP ($EA) fill.
    assert(ssc.slotRomRead(pinit)  == 0xA9);   // PINIT   : LDA #$0B
    assert(ssc.slotRomRead(pread)  == 0xAD);   // PREAD   : LDA $C0n9
    assert(ssc.slotRomRead(pwrite) == 0x48);   // PWRITE  : PHA
    assert(ssc.slotRomRead(pstat)  == 0x4A);   // PSTATUS : LSR A

    // PSTATUS is the one routine with branch targets computed BY HAND against
    // its own internal offsets — `BCS $Cn93` and `JMP $Cn95`. Nothing else in
    // the ROM would notice if those two labels drifted, so they are checked
    // where they land: the input mask at $Cn93 and the shared CMP at $Cn95.
    assert(ssc.slotRomRead(0x8C) == 0xB0 && ssc.slotRomRead(0x8D) == 0x05);
    assert(ssc.slotRomRead(0x90) == 0x4C && ssc.slotRomRead(0x91) == 0x95);
    assert(ssc.slotRomRead(0x93) == 0x29 && ssc.slotRomRead(0x94) == 0x08);
    assert(ssc.slotRomRead(0x95) == 0xC9 && ssc.slotRomRead(0x96) == 0x01);

    // The PR#n / IN#n binds publish $CnB0 and $CnE0 as the character-in/out
    // vectors. Same question, same answer: both must be code, not fill.
    assert(ssc.slotRomRead(0xB0) == 0x48);     // output : PHA
    assert(ssc.slotRomRead(0xE0) == 0xAD);     // input  : LDA $C0n9

    std::printf("  ok: Pascal 1.1 ID block + entry table\n");
}

void testPrinterTapSpool()
{
    // Printer tap (//c printer port → host ImageWriter). Contract mirrors
    // PrinterCard::drainSpoolFrom: bytes accepted for transmit (past the
    // DTR gate) land in a host-visible spool; drain-from returns the total
    // size; a `from` past the end (spool cleared behind the caller) hands
    // back everything so the consumer resynchronises.
    SuperSerialCard ssc(1);
    assert(!ssc.printerTap());                 // default off at card level
    ssc.setPrinterTap(true);

    // DTR de-asserted: the transmitter drops the byte, so the tap must
    // not see it either (the tap sits on the accepted-TX stream, it is
    // not a bus wiretap).
    ssc.deviceSelectWrite(kRdrAddr, 'X');
    assert(ssc.printerSpoolBytes() == 0);

    ssc.deviceSelectWrite(kCommandAddr, 0x0B); // DTR on (firmware init value)
    const char* msg = "HELLO";
    for (const char* p = msg; *p; ++p)
        ssc.deviceSelectWrite(kRdrAddr, static_cast<uint8_t>(*p));
    assert(ssc.printerSpoolBytes() == 5);

    std::vector<uint8_t> got;
    size_t total = ssc.drainPrinterSpoolFrom(0, got);
    assert(total == 5);
    assert((got == std::vector<uint8_t>{'H','E','L','L','O'}));

    // Incremental drain from the previous total.
    ssc.deviceSelectWrite(kRdrAddr, '!');
    got.clear();
    total = ssc.drainPrinterSpoolFrom(total, got);
    assert(total == 6);
    assert((got == std::vector<uint8_t>{'!'}));

    // Clear + stale `from` → resync from the top.
    ssc.clearPrinterSpool();
    ssc.deviceSelectWrite(kRdrAddr, 'A');
    got.clear();
    total = ssc.drainPrinterSpoolFrom(6, got);
    assert(total == 1 && got.size() == 1 && got[0] == 'A');

    // Tap off → bytes still transmit (txQueue) but stop spooling.
    ssc.setPrinterTap(false);
    ssc.deviceSelectWrite(kRdrAddr, 'B');
    assert(ssc.printerSpoolBytes() == 1);

    std::printf("  ok: printer tap spool (DTR gate / drain-from / resync)\n");
}

void testRomPrInEntriesInitAcia()
{
    // The PR#n output path ($Cn30, `prOut`, which the CSW bind falls into)
    // and the IN#n bind ($Cn50) must program the
    // ACIA command register (cmd=$0B: DTR on, RX IRQ off) before hooking
    // CSW/KSW — the real SSC ROM initialises the 6551 from its DIP
    // switches on first entry (6502disassembly.com/a2-rom/SSC). Without
    // it, `PR#n : PRINT` writes the TDR with DTR de-asserted and every
    // byte is dropped (MAME `mos6551.cpp:317-321`).
    SuperSerialCard ssc(2);
    const uint8_t cmdRegAddr = 0x80 + 2 * 16 + 0xA;   // $C0AA low byte
    for (uint8_t base : { uint8_t{0x30}, uint8_t{0x50} }) {
        assert(ssc.slotRomRead(base + 0) == 0xA9);        // LDA #$0B
        assert(ssc.slotRomRead(base + 1) == 0x0B);
        assert(ssc.slotRomRead(base + 2) == 0x8D);        // STA $C0nA
        assert(ssc.slotRomRead(base + 3) == cmdRegAddr);
        assert(ssc.slotRomRead(base + 4) == 0xC0);
    }
    // $Cn00 is both hooks (PR#n sets CSW, IN#n sets KSW to $Cn00): it
    // jumps to the dispatcher, not straight to the PR# bind.
    assert(ssc.slotRomRead(0x00) == 0x4C);                // JMP dispatch
    assert(ssc.slotRomRead(0x01) == 0x11 && ssc.slotRomRead(0x02) == 0xC2);
    // The IN#n bind ends in JMP cin and must not overrun PINIT at $Cn60.
    assert(ssc.slotRomRead(0x5D) == 0x4C);                // JMP cin
    assert(ssc.slotRomRead(0x5E) == 0xE0 && ssc.slotRomRead(0x5F) == 0xC2);
    assert(ssc.slotRomRead(0x60) == 0xA9);                // PINIT intact
    std::printf("  ok: PR#/IN# ROM entries init the ACIA (cmd=$0B)\n");
}

// ── Bug-hunt pins (2026-09-06) ───────────────────────────────────────────

// The transmit interrupt must actually fire.
//
// `txIrqEnable` was computed from cmd[3:2] and then thrown away with a
// `(void)` — the comment said TDRE is pinned high so the interrupt "never
// fires anyway", which has it exactly backwards: TDRE pinned high means the
// transmitter is empty the instant a byte is accepted, so the interrupt is
// due immediately. A driver programmed with command $05 (DTR on, RX IRQ on,
// TX IRQ on) writes one byte, sleeps for the ISR to ask for the next, and
// never wakes. MAME `mos6551.cpp:293-307`.
void testTxIrq()
{
    SuperSerialCard ssc(2);

    // cmd $01: DTR on, cmd[3:2] == 00 → TX IRQ NOT enabled.
    ssc.deviceSelectWrite(kCommandAddr, 0x01);
    (void)ssc.deviceSelectRead(kStatusAddr);        // clear whatever is pending
    ssc.deviceSelectWrite(kRdrAddr, 'A');
    assert((ssc.irqState() & 0x08) == 0);           // IRQ_TDRE

    // cmd $05: DTR on, cmd[3:2] == 01 → TX IRQ enabled. Arming it while the
    // transmitter is already empty raises the interrupt at once, which is the
    // first one a "enable, then wait for the ISR" driver depends on.
    ssc.deviceSelectWrite(kCommandAddr, 0x05);
    assert(ssc.irqState() & 0x08);
    assert(ssc.deviceSelectRead(kStatusAddr) & SR_IRQ);
    assert(ssc.irqState() == 0);                    // status read acknowledges

    // ...and every accepted byte raises it again.
    ssc.deviceSelectWrite(kRdrAddr, 'B');
    assert(ssc.irqState() & 0x08);

    // Disabling it clears the pending source (MAME `mos6551.cpp:293-307`).
    ssc.deviceSelectWrite(kCommandAddr, 0x01);
    assert((ssc.irqState() & 0x08) == 0);

    // DTR gates it, like every other source.
    ssc.deviceSelectWrite(kCommandAddr, 0x04);      // TX IRQ bits, DTR off
    ssc.deviceSelectWrite(kRdrAddr, 'C');
    assert((ssc.irqState() & 0x08) == 0);

    std::printf("  ok: TX IRQ raised on TDR accept and on arming\n");
}

// Telnet option requests must be ANSWERED, not merely swallowed.
//
// RFC 854 §"Telnet Options": a party that will not enable an option must
// refuse it — WONT to a WILL, DONT to a DO. Silence is not legal and not
// inert: a stock `telnet` client sends its opening burst, waits, gets
// nothing, and settles into LINE MODE with local echo, so the Apple II sees
// a whole line at a time and the user sees every character twice.
void testTelnetOptionNegotiation()
{
    SuperSerialCard ssc(2);
    auto feed = [&](std::vector<uint8_t> in) {
        (void)ssc.processTelnetRx(in.data(), in.size());
        return ssc.pendingTelnetReply();
    };

    // BINARY (0) and SGA (3) are the two that make this an 8-bit,
    // character-at-a-time pipe — accept both, in either direction.
    ssc.resetTelnet();
    assert((feed({0xFF, 0xFD, 0x00}) ==                  // DO BINARY
            std::vector<uint8_t>{0xFF, 0xFB, 0x00}));    // → WILL BINARY
    ssc.resetTelnet();
    assert((feed({0xFF, 0xFB, 0x03}) ==                  // WILL SGA
            std::vector<uint8_t>{0xFF, 0xFD, 0x03}));    // → DO SGA

    // Anything else is refused, and refusing is still an answer.
    ssc.resetTelnet();
    assert((feed({0xFF, 0xFD, 0x18}) ==                  // DO TERMINAL-TYPE
            std::vector<uint8_t>{0xFF, 0xFC, 0x18}));    // → WONT
    ssc.resetTelnet();
    assert((feed({0xFF, 0xFB, 0x01}) ==                  // WILL ECHO
            std::vector<uint8_t>{0xFF, 0xFE, 0x01}));    // → DONT

    // A refusal we already agree with gets NO answer — echoing DONT at a
    // DONT is the option loop RFC 854 warns about.
    ssc.resetTelnet();
    assert(feed({0xFF, 0xFE, 0x18}).empty());            // DONT TERMINAL-TYPE
    ssc.resetTelnet();
    assert(feed({0xFF, 0xFC, 0x01}).empty());            // WONT ECHO

    // Split across chunks: the command byte is remembered.
    ssc.resetTelnet();
    (void)feed({'A', 0xFF});
    assert((feed({0xFD, 0x03}) ==                        // …DO SGA completes
            std::vector<uint8_t>{0xFF, 0xFB, 0x03}));    // → WILL SGA

    // The answer leaves through the TX drain VERBATIM — it is protocol, not
    // guest data, so the IAC must NOT be doubled the way appendTelnetTxEscaped
    // doubles a data $FF.
    std::vector<uint8_t> out;
    (void)ssc.drainTransportTx(out);
    assert((out == std::vector<uint8_t>{0xFF, 0xFB, 0x03}));
    assert(ssc.pendingTelnetReply().empty());            // queue drained once

    std::printf("  ok: telnet option negotiation answered (RFC 854)\n");
}

void testTelnetDuplicateNegotiation()
{
    for (const uint8_t option : {uint8_t{0}, uint8_t{3}}) {
        for (const uint8_t enable : {uint8_t{0xFD}, uint8_t{0xFB}}) {
            SuperSerialCard card(2);
            auto feed = [&](uint8_t command) {
                uint8_t wire[]{0xFF, command, option};
                assert(card.processTelnetRx(wire, sizeof wire) == 0);
                std::vector<uint8_t> reply;
                card.drainTransportTx(reply);
                return reply;
            };
            const uint8_t answer = enable == 0xFD ? 0xFB : 0xFD;
            const uint8_t disable = enable == 0xFD ? 0xFE : 0xFC;
            const uint8_t disabledAnswer = enable == 0xFD ? 0xFC : 0xFE;
            assert((feed(enable) == std::vector<uint8_t>{0xFF, answer, option}));
            assert(feed(enable).empty() && "duplicate enable must not start an ACK loop");
            // The other direction is independent, even for the same option.
            assert((feed(answer) == std::vector<uint8_t>{0xFF, enable, option}));
            assert(feed(answer).empty());
            assert((feed(disable) == std::vector<uint8_t>{0xFF, disabledAnswer, option}));
            assert(feed(disable).empty());
            assert((feed(enable) == std::vector<uint8_t>{0xFF, answer, option}));
            card.resetTelnet();
            assert((feed(enable) == std::vector<uint8_t>{0xFF, answer, option}));
        }
    }
    SuperSerialCard saturated(2);
    for (int i = 0; i < 85; ++i) {
        uint8_t unsupported[]{0xFF, 0xFD, 0x18};
        saturated.processTelnetRx(unsupported, sizeof unsupported);
    }
    uint8_t binary[]{0xFF, 0xFD, 0};
    saturated.processTelnetRx(binary, sizeof binary); // answer cannot fit yet
    std::vector<uint8_t> replies;
    saturated.drainTransportTx(replies);
    assert(replies.size() == 255);
    saturated.processTelnetRx(binary, sizeof binary);
    replies.clear();
    saturated.drainTransportTx(replies);
    assert((replies == std::vector<uint8_t>{0xFF, 0xFB, 0}));
    std::printf("  ok: telnet duplicates are silent, genuine option changes acknowledged\n");
}

// A snapshot is a FILE. `statusErrors_` is the STICKY-ERROR half of the
// status register and nothing else: the other bits are computed at read time
// and OR'd with it, so a blob carrying $FF pinned DCD and DSR high for the
// session — a carrier-aware driver reads "NO CARRIER" with a live peer
// attached and no register write can clear it.
void testSnapshotStatusErrorsAreMasked()
{
    SuperSerialCard ssc(2);
    std::vector<uint8_t> blob;
    ssc.appendSnapshotState(blob);
    assert(blob.size() >= 14);

    // Byte 6 is statusErrors_ (magic 4 + cmdReg + ctlReg), byte 13 irqState_.
    blob[6]  = 0xFF;
    blob[13] = 0xFF;
    ssc.loadSnapshotState(blob.data(), blob.size());

    assert(ssc.statusErrorBits() ==
           (SR_PARITY_ERROR | SR_FRAMING_ERROR | SR_OVERRUN));
    assert((ssc.statusErrorBits() & (SR_DCD | SR_DSR | SR_RDRF | SR_TDRE)) == 0);
    assert(ssc.irqState() == 0x0F);   // the four defined sources, nothing else

    std::printf("  ok: snapshot restore masks statusErrors_ / irqState_\n");

    // The RDR latch travels (2026-09-17): a re-read with an empty ring
    // returns the restored byte, not the live session's.
    SuperSerialCard a(2), b(2);
    std::vector<uint8_t> latchBlob;
    a.appendSnapshotState(latchBlob);
    assert(latchBlob.size() == 17);   // + the parked TDR pair (2026-09-29)
    latchBlob[14] = 0x5A;
    b.loadSnapshotState(latchBlob.data(), latchBlob.size());
    assert(b.deviceSelectRead(kRdrAddr) == 0x5A);
    std::printf("  ok: snapshot restore carries the RDR latch\n");
}

// ── Bug-hunt pins (2026-09-29) ───────────────────────────────────────────

// A byte parked in TDR behind a de-asserted CTS travels with the snapshot.
// It was not saved: the restored card kept the LIVE value, so a snapshot
// taken while a byte waited came back with TDRE=1 and the byte gone.
// These three park a byte behind an inactive CTS. No cable in the set does
// that any more — an empty SSC connector reads all three lines ACTIVE through
// its pull-ups (manual p. 48) — so the device driving CTS OFF is the test seam.
void testSnapshotKeepsParkedTdr()
{
    SuperSerialCard live(2);
    live.deviceSelectWrite(kCommandAddr, 0x0B);        // DTR on
    live.setCable(SuperSerialCard::Cable::NullModem);
    live.setInputLinesForTest(true, true, false);   // a device holding CTS off
    live.deviceSelectWrite(kRdrAddr, 'Z');
    assert((live.deviceSelectRead(kStatusAddr) & SR_TDRE) == 0);
    std::vector<uint8_t> blob;
    live.appendSnapshotState(blob);

    SuperSerialCard restored(2);
    restored.setCable(SuperSerialCard::Cable::NullModem);
    restored.setInputLinesForTest(true, true, false);   // a device holding CTS off
    restored.loadSnapshotState(blob.data(), blob.size());
    assert((restored.deviceSelectRead(kStatusAddr) & SR_TDRE) == 0);
    const auto before = restored.bytesTx();
    restored.clearInputLinesForTest();                      // CTS returns
    assert(restored.bytesTx() == before + 1);

    // An older blob (no tail) restores with nothing parked.
    SuperSerialCard parked(2);
    parked.deviceSelectWrite(kCommandAddr, 0x0B);
    parked.setCable(SuperSerialCard::Cable::NullModem);
    parked.setInputLinesForTest(true, true, false);   // a device holding CTS off
    parked.deviceSelectWrite(kRdrAddr, 'Y');
    parked.loadSnapshotState(blob.data(), blob.size() - 2);
    const auto sent = parked.bytesTx();
    parked.clearInputLinesForTest();                     // CTS returns
    assert(parked.bytesTx() == sent);                    // 'Y' did not survive
    std::printf("  ok: snapshot keeps a byte parked behind CTS\n");
}

// The TX pacing credit is capped at a short burst of line time. It was capped
// at kBufCap — the ring's own size — so after an idle pause one drain put the
// whole ring on the wire at once.
void testTxPacingBurstIsShort()
{
    SuperSerialCard ssc(2);
    ssc.setRawMode(true);
    ssc.setModemLinesTied(true);
    ssc.deviceSelectWrite(kControlAddr, 0x1F);         // 19200 baud
    ssc.deviceSelectWrite(kCommandAddr, 0x0B);
    std::vector<uint8_t> out;
    (void)ssc.drainTransportTx(out);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 2000; ++i) ssc.deviceSelectWrite(kRdrAddr, 'A');
    out.clear();
    const size_t n = ssc.drainTransportTx(out);
    // 300 ms at 1920 B/s is 576 bytes of credit; 50 ms of it is 96. The writes
    // themselves earn credit while they run — nothing on a plain build, but
    // a sanitizer build spends real milliseconds in the loop (test quality
    // #3), so the bound grows by what that time is worth at 1920 B/s.
    const double loopSec = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - t0).count();
    assert(n > 0 && n <= 120 + static_cast<size_t>(loopSec * 1920.0));
    std::printf("  ok: TX pacing after a pause bursts %zu bytes, not the ring\n", n);
}

// Ctrl-Reset is not the end of the line. TDRE read 1 the moment each byte was
// written, so the host ring holds bytes the guest was told had LEFT the chip;
// a 6551 losing RESET stops its transmitter and loses at most the shift
// register (the same reading as the DTR path, 2026-10-23). onReset cleared the
// ring: at 1200 baud a LIST followed by Ctrl-Reset lost its last ~3 s. Power
// off is different — the line goes dead — and onPowerCycle clears it.
void testResetKeepsTransmitRing()
{
    SuperSerialCard ssc(2);
    ssc.deviceSelectWrite(kCommandAddr, 0x0B);   // DTR on
    ssc.deviceSelectWrite(kRdrAddr, 'H');
    ssc.deviceSelectWrite(kRdrAddr, 'I');
    const uint8_t in[] = { 'z' };
    ssc.deliverRxBytes(in, 1);
    assert(ssc.txQueueDepth() == 2);

    ssc.onReset();
    assert(ssc.txQueueDepth() == 2 && "a reset discarded bytes already sent");
    assert(!ssc.dtrAsserted());
    assert(ssc.rxQueueDepth() == 0);

    ssc.onPowerCycle();
    assert(ssc.txQueueDepth() == 0 && "power-off keeps a dead line's ring");
    std::printf("  ok: reset keeps the TX ring, power-off clears it\n");
}


/// [B] Rockwell R6551, 1987 databook p. 2-119 (page image), "Transmit Data
/// Register Not Loaded by Processor", figure 7: "IRQ interrupts continue to occur
/// at the same rate as previously, except no data is transmitted" — caption:
/// "interrupts continue at character rate, even though no data is
/// transmitted". POM2 raised TDRE once on arming and once per byte written,
/// so an interrupt-driven driver whose queue ran dry, and that left the
/// transmit interrupt armed, was never woken again and its transmission
/// stalled until some other interrupt happened.
/// `docs/audits/parite-mos6551-2026-11-01.md`, constat 2.
void testEmptyTransmitRegisterKeepsInterrupting()
{
    SuperSerialCard ssc(2);
    ssc.setCpuClock(1022727.0);
    ssc.deviceSelectWrite(kControlAddr, 0x1E);   // 9600 baud, 8N1
    ssc.deviceSelectWrite(kCommandAddr, 0x05);   // DTR on, IRD clear, TIC=01

    // Arming raises the first one; the driver takes it and acknowledges.
    assert(ssc.irqState() != 0 && "arming raises the first transmit interrupt");
    (void)ssc.deviceSelectRead(kStatusAddr);   // the driver acknowledges
    assert(ssc.irqState() == 0);

    // 960 characters/s at 1.0227 MHz is ~1065 cycles per character.
    ssc.advanceCycles(200);
    assert(ssc.irqState() == 0 && "well inside one character time: still quiet");

    ssc.advanceCycles(1200);
    assert(ssc.irqState() != 0 &&
           "an empty transmit register re-interrupts at character rate");

    // And it keeps doing so, acknowledgement after acknowledgement.
    (void)ssc.deviceSelectRead(kStatusAddr);
    ssc.advanceCycles(1200);
    assert(ssc.irqState() != 0 && "and again, every character time");

    // With the transmit interrupt disarmed (TIC=00) nothing repeats.
    SuperSerialCard quiet(2);
    quiet.setCpuClock(1022727.0);
    quiet.deviceSelectWrite(kControlAddr, 0x1E);
    quiet.deviceSelectWrite(kCommandAddr, 0x01);  // DTR on, TIC=00
    (void)quiet.deviceSelectRead(kStatusAddr);
    quiet.advanceCycles(10000);
    assert(quiet.irqState() == 0 && "a disarmed transmit interrupt stays silent");
    std::printf("  ok: an empty TDR keeps interrupting at character rate\n");
}


/// [B] SSC manual p. 47: "While address lines A2 and A3 select the chip, A0
/// and A1 select the actual register" — schematic 050-0045-A, CS0 on A3 and
/// /CS1 on A2 — so an SSC's 6551 answers at $C0n8-$C0nB only; $C0nC-$C0nF
/// select nothing. MAME mirrors them on A3 alone and POM2 copied it, which
/// was not inert: a read of $C0nC popped a byte, $C0nD acknowledged the IRQ,
/// a write to $C0nC transmitted. A //c port is different (GLU without A2,
/// //c TRM Table 11-10): its mirror stands. And a //c has no DIP switches,
/// so $C0n0-$C0n7 decode nothing there. `parite-a2ssc-2026-11-01.md`, 2-3.
void testSscDecodesA2AndA3()
{
    SuperSerialCard ssc(2);
    ssc.setCable(SuperSerialCard::Cable::NullModem);
    ssc.deviceSelectWrite(kCommandAddr, 0x09);          // DTR on, IRD clear
    ssc.deviceSelectWrite(0xC, 'Z');
    assert(ssc.bytesTx() == 0 && "SSC: a write to $C0nC selects no chip");
    ssc.deviceSelectWrite(kRdrAddr, 'Y');
    assert(ssc.bytesTx() == 1 && "control: $C0n8 is the data register");

    ssc.setCable(SuperSerialCard::Cable::PrinterOffline);  // DCD/DSR edge → IRQ
    assert(ssc.irqState() != 0);
    (void)ssc.deviceSelectRead(0xD);
    assert(ssc.irqState() != 0 && "SSC: reading $C0nD is not a status read, it acknowledges nothing");
    (void)ssc.deviceSelectRead(kStatusAddr);
    assert(ssc.irqState() == 0 && "control: $C0n9 acknowledges");

    assert(ssc.deviceSelectRead(0x1) != 0xFF && "SSC: $C0n1 reads DSW1");

    // DEVSEL alone turns the LS245 on, onto a pulled-up bus ([B] schematic
    // 050-0045-A, page image): $FF, whatever the floating bus holds.
    SlotBus bus;
    bus.setFloatingBusSource([] { return uint8_t{0xA0}; });
    bus.plug(2, std::make_unique<SuperSerialCard>(2));
    for (uint16_t a = 0xC0AC; a <= 0xC0AF; ++a) assert(bus.deviceSelectRead(a) == 0xFF);

    SuperSerialCard port(1);
    port.setBuiltInPort(true);
    port.setCable(SuperSerialCard::Cable::NullModem);
    port.deviceSelectWrite(kCommandAddr, 0x09);
    port.deviceSelectWrite(0xC, 'Z');
    assert(port.bytesTx() == 1 && "//c port: the ACIA mirrors at $C0nC (GLU has no A2)");
    assert(port.deviceSelectRead(0x1) == 0xFF && "//c port: no DIP switches, open bus");
    std::printf("  ok: SSC decodes A2 and A3; a //c port mirrors and has no DIP\n");
}

// [B] SSC manual, Table 4-5 and Table A-7: bit 0 of DIPSW2 is the CTS pin,
// "true when 0". It is a line, not a switch.
void testDipSwitch2CarriesCts()
{
    SuperSerialCard ssc(2);
    // Nothing on the connector: the card's own pull-ups hold CTS true.
    assert((ssc.deviceSelectRead(0x2) & 0x01) == 0);

    ssc.setInputLinesForTest(true, true, false);            // CTS drops
    assert((ssc.deviceSelectRead(0x2) & 0x01) == 1);
    assert((ssc.deviceSelectRead(0x0) & 0x01) == (ssc.deviceSelectRead(0x1) & 0x01) &&
           "$C0n0 is both banks ANDed, CTS bit included");
    ssc.setInputLinesForTest(true, true, true);             // and comes back
    assert((ssc.deviceSelectRead(0x2) & 0x01) == 0);

    // A saved switch value cannot pin the line either way, and the other
    // seven bits are untouched by it.
    ssc.setDipSwitches(0xFC, 0x53);
    assert(ssc.dipSwitch2() == 0x52);
    assert(ssc.deviceSelectRead(0x2) == 0x52);
    ssc.setInputLinesForTest(true, true, false);
    assert(ssc.deviceSelectRead(0x2) == 0x53);
    ssc.setDipSwitches(0xFC, 0x52);
    assert(ssc.deviceSelectRead(0x2) == 0x53 && "still the pin, not the setting");

    // A //c port has no switch buffers at all: nothing to read CTS from.
    SuperSerialCard port(1);
    port.setBuiltInPort(true);
    port.setInputLinesForTest(true, true, false);
    assert(port.deviceSelectRead(0x2) == 0xFF);
    std::printf("  ok: $C0n2 bit 0 is the CTS pin, true when 0\n");
}

namespace {
/// A card with an expansion ROM and nothing else: the Apple II convention,
/// to hold against the SSC's.
struct PlainRomCard final : SlotPeripheral {
    std::string_view name() const override { return "plain"; }
    uint8_t deviceSelectRead(uint8_t) override { return 0xFF; }
    void    deviceSelectWrite(uint8_t, uint8_t) override {}
    uint8_t slotRomRead(uint8_t) override { return 0x11; }
    uint8_t expansionRomRead(uint16_t) override { return 0x22; }
    bool    takesC800() const override { return true; }
};
}  // namespace

// [B] SSC manual p. 45: the $C800 latch "is set by an access to the $Csxx
// space, and is reset by access to the $CFxx space or by a reset". POM2 let
// go at $CFFF only, and kept the window across a Ctrl-Reset.
void testC800LatchFollowsTheManual()
{
    SlotBus bus;
    bus.plug(2, std::make_unique<SuperSerialCard>(2));
    bus.plug(5, std::make_unique<PlainRomCard>());

    // The SSC: any address of $CFxx, read or write.
    for (uint16_t release : { uint16_t{0xCF00}, uint16_t{0xCF80}, uint16_t{0xCFFE},
                              uint16_t{0xCFFF} }) {
        (void)bus.slotRomRead(0xC200);
        assert(bus.getActiveExpansionSlot() == 2);
        (void)bus.expansionRomRead(0xCEFF);
        assert(bus.getActiveExpansionSlot() == 2 && "$CExx is ROM, not the release page");
        (void)bus.expansionRomRead(release);
        assert(bus.getActiveExpansionSlot() == -1 && "SSC: a read anywhere in $CFxx lets go");

        (void)bus.slotRomRead(0xC200);
        bus.expansionRomWrite(release, 0x00);
        assert(bus.getActiveExpansionSlot() == -1 && "SSC: so does a write");
    }
    // …and RESET.
    (void)bus.slotRomRead(0xC200);
    assert(bus.getActiveExpansionSlot() == 2);
    bus.reset(false);
    assert(bus.getActiveExpansionSlot() == -1 && "SSC: RESET clears its latch");

    // The convention, on a card that says nothing: $CFFF and only $CFFF,
    // and the claim survives a RESET (unsourced for cards in general — the
    // SSC's rule must not have become everybody's).
    (void)bus.slotRomRead(0xC500);
    assert(bus.getActiveExpansionSlot() == 5);
    (void)bus.expansionRomRead(0xCF00);
    bus.expansionRomWrite(0xCF80, 0x00);
    assert(bus.getActiveExpansionSlot() == 5 && "another card keeps the window at $CF00");
    bus.reset(false);
    assert(bus.getActiveExpansionSlot() == 5);
    assert(bus.expansionRomRead(0xCFFF) == 0x22 && "the releasing read is still the owner's");
    assert(bus.getActiveExpansionSlot() == -1);
    bus.reset(true);
    std::printf("  ok: the SSC lets go of $C800 on all of $CFxx and on RESET; "
                "another card only at $CFFF\n");
}

// Bug hunt 2026-11-17: a restore drives the IRQ line at once. It used to wait
// for the next advanceCycles — after an instruction, while M6502::step samples
// the line before one — so the first instruction after a rewind saw the LIVE
// card's IRQ and could take an interrupt its own timeline never raised.
void testRestoreDrivesIrqLineAtOnce()
{
    SuperSerialCard ssc(2);
    ssc.setIrqDipEnabled(true);
    ssc.deviceSelectWrite(kCommandAddr, 0x0B);    // DTR on, no TX/RX IRQ
    ssc.advanceCycles(1);
    assert(!ssc.slotIrqAsserted());
    std::vector<uint8_t> quiet;
    ssc.appendSnapshotState(quiet);
    ssc.deviceSelectWrite(kCommandAddr, 0x05);    // the live machine arms TX IRQ
    ssc.advanceCycles(1);
    assert(ssc.slotIrqAsserted() && "setup: TDRE with TX IRQ armed raises the line");
    ssc.loadSnapshotState(quiet.data(), quiet.size());
    assert(!ssc.slotIrqAsserted() && "the restored line waited for the next instruction");
    std::printf("  ok: a restore drives the IRQ line at once\n");
}

// The //c's keyboard interrupt, on its port 2 (SuperSerialCard::keyStrobe).
void testIIcKeyStrobe()
{
    constexpr uint8_t DSR = 0x40, IRQ = 0x80, IDLE = 0x10;
    pom2::Keyboard kb;
    SlotBus  bus;
    bus.setKeyStrobeRef(&kb.strobeCount());
    auto owned = std::make_unique<SuperSerialCard>(2);
    SuperSerialCard& port = *owned;
    port.setBuiltInPort(true);
    port.setIrqDipEnabled(true);
    bus.plug(2, std::move(owned));

    // DTR off: nothing at all, a polling program never sees a key.
    kb.queueKey('A');
    port.advanceCycles(1);
    assert(!port.slotIrqAsserted() && port.deviceSelectRead(kStatusAddr) == IDLE);
    kb.clearStrobe();

    // DTR on, IRD set as Apple's recipe has it: the key interrupts and the
    // status names DSR; the read ends the strobe, a change that interrupts
    // once more and shows the idle level.
    port.deviceSelectWrite(kCommandAddr, 0x0F);
    port.advanceCycles(1);
    assert(!port.slotIrqAsserted() && "a key from before DTR is not replayed");
    kb.queueKey('B');
    port.advanceCycles(1);
    assert(port.slotIrqAsserted());
    // [B] IIc TRM pp. 254-255: acknowledging the IOU latch ($C010)
    // cannot acknowledge the edge already caught by the port 2 ACIA.
    assert(kb.latchMirror() & 0x80);
    kb.clearStrobe();
    port.advanceCycles(1);
    assert(!(kb.latchMirror() & 0x80) && port.slotIrqAsserted());
    std::vector<uint8_t> held;
    port.appendSnapshotState(held);
    assert(port.deviceSelectRead(kStatusAddr) == (IRQ | DSR | IDLE));
    assert(port.slotIrqAsserted() && "the end of the strobe is a change too");
    assert(port.deviceSelectRead(kStatusAddr) == (IRQ | IDLE));
    assert(!port.slotIrqAsserted());
    assert(port.deviceSelectRead(kStatusAddr) == IDLE);

    // The held strobe survives a snapshot; a reset and DTR off drop it.
    port.loadSnapshotState(held.data(), held.size());
    assert(port.slotIrqAsserted());
    port.deviceSelectWrite(kCommandAddr, 0x0E);
    assert((port.deviceSelectRead(kStatusAddr) & DSR) == 0);

    // Auto-repeat gives none.
    port.deviceSelectWrite(kCommandAddr, 0x0F);
    (void)port.deviceSelectRead(kStatusAddr);
    (void)port.deviceSelectRead(kStatusAddr);
    kb.clearStrobe();
    kb.setKeyHeld(65, true);
    kb.queueKey('C');
    port.advanceCycles(1);
    assert(port.deviceSelectRead(kStatusAddr) == (IRQ | DSR | IDLE));
    assert(port.deviceSelectRead(kStatusAddr) == (IRQ | IDLE));
    assert(!port.slotIrqAsserted() && (kb.latchMirror() & 0x80));
    kb.clearStrobe();
    kb.stampRepeat(0, 17030, 1);
    kb.serviceRepeat(17 * 17030);
    assert((kb.latchMirror() & 0x80) != 0 && "setup: the held key repeated");
    port.advanceCycles(1);
    assert(!port.slotIrqAsserted() && port.deviceSelectRead(kStatusAddr) == IDLE);

    // A key arrives while the carrier change is still unacknowledged.
    port.setCable(SuperSerialCard::Cable::PrinterOffline);
    port.keyStrobe();
    assert(port.deviceSelectRead(kStatusAddr) == (IRQ | SR_DCD | IDLE));
    assert(port.deviceSelectRead(kStatusAddr) == (IRQ | SR_DCD | DSR | IDLE));
    assert(port.deviceSelectRead(kStatusAddr) == (IRQ | SR_DCD | IDLE));
    assert(!port.slotIrqAsserted());

    // Port 1 and a slot card never hear the keyboard.
    for (const bool builtIn : {true, false}) {
        SuperSerialCard other(builtIn ? 1 : 2);
        other.setBuiltInPort(builtIn);
        other.deviceSelectWrite(kCommandAddr, 0x0F);
        const uint8_t s = other.deviceSelectRead(kStatusAddr);
        other.keyStrobe();
        assert(other.deviceSelectRead(kStatusAddr) == s);
    }
    std::printf("  ok: //c port 2 interrupts on a key press, twice, with DTR on\n");
}

// The connector's DTR is the 6551's on a card, its RTS* on a //c port.
void testConnectorDtrDrops()
{
    for (const bool builtIn : {false, true}) {
        SuperSerialCard ssc(2);
        ssc.setBuiltInPort(builtIn);
        ssc.deviceSelectWrite(kCommandAddr, 0x09);
        const uint32_t start = ssc.dtrDrops();
        ssc.deviceSelectWrite(kCommandAddr, 0x08);          // DTR* high
        assert(ssc.dtrDrops() - start == (builtIn ? 0u : 1u));
        ssc.deviceSelectWrite(kCommandAddr, 0x09);
        ssc.deviceSelectWrite(kCommandAddr, 0x01);          // RTS* high
        assert(ssc.dtrDrops() - start == 1u);
    }
    std::printf("  ok: a //c port hangs up on RTS*, a card on DTR*\n");
}

int main()
{
    testIIcKeyStrobe();
    testConnectorDtrDrops();
    testDtrAndCommandDecode();
    testEmptyTransmitRegisterKeepsInterrupting();
    testSscDecodesA2AndA3();
    testTdrWhileDtrDeasserted();
    testClosingPortDiscardsParkedTdr();
    testEchoLoopback();
    testEchoRequiresDtr();
    testSevenBitWordAndParityError();
    testDipSwitchLayout();
    testDipSwitch2CarriesCts();
    testC800LatchFollowsTheManual();
    testOverrunAndRdrClear();
    testProgrammedResetPreservesParity();
    testProgrammedResetKeepsLineInterrupt();
    testControlRegBaud();
    testRxIrqGatedByCommand();
    testCommandRegWriteClearsPendingRxIrq();
    testTelnetLineEndingNormalisation();
    testTelnetBinaryHonoured();
    testTelnetBinaryTurnsBackOff();
    testTelnetIacFsm();
    testTelnetTxEscaping();
    testStatusReadDcdDsr();
    testLineStatusHeldUntilRead();
    testTiedModemLinesSilenceThePeerEdge();
    testRawModeFlag();
    testPascalIdBlock();
    testPrinterTapSpool();
    testRomPrInEntriesInitAcia();
    testTxIrq();
    testRestoreDrivesIrqLineAtOnce();
    testTelnetOptionNegotiation();
    testTelnetDuplicateNegotiation();
    testSnapshotStatusErrorsAreMasked();
    testSnapshotKeepsParkedTdr();
    testTxPacingBurstIsShort();
    testResetKeepsTransmitRing();
    std::printf("OK ssc_acia_smoke\n");
    return 0;
}
