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

// Bug hunt #17 — the two SDLC seams a LocalTalk frame actually crosses,
// and what the transmitter and the address search do around a frame.
//
//  1. **WR0 Send Abort left the transmit buffer loaded.** The command means
//     "flush the transmitter", and POM2 flushed the frame and the shift
//     register but not the one-byte buffer behind them: RR0 D2 (Tx Buffer
//     Empty) stayed CLEAR with the aborted frame's next byte still in the
//     slot. `data_write`'s full test on a one-slot FIFO is exactly !TBE, so
//     the first byte of the RETRANSMISSION was discarded and the stale byte
//     was loaded in its place. A LocalTalk frame resent after a collision
//     therefore opened with a byte from the frame that collided.
//
//  2. **`receiveFrame` dropped everything past the second byte, in silence.**
//     The receive FIFO then held two bytes (a 3-slot ring that signals full
//     one slot early; since 2026-09-29 it is MAME master's 3 + 1 ring and
//     holds the chip's three) — and
//     `receiveFrame` pushed the whole frame in with no chance for the driver
//     to drain. The overrun bit landed on the slot the write pointer never
//     left and End Of Frame was marked there too, so NEITHER reached RR1: a
//     3-byte LLAP control frame arrived as two bytes, with no error and no
//     end of frame, and a 603-byte data frame lost 601 of them. The tail is
//     now held and fed as the reader makes room, which is what the wire does.

#include "Scc8530Device.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

using pom2::Scc8530Device;
constexpr int A = Scc8530Device::CHAN_A;

void writeReg(Scc8530Device& s, int ch, int reg, uint8_t v)
{
    if (reg != 0)
        s.controlWrite(ch, static_cast<uint8_t>((reg & 7) | (reg >= 8 ? 0x08 : 0)));
    s.controlWrite(ch, v);
}

/// The Workstation Card's own SDLC setup: WR4 = $20 (SDLC, x1 clock),
/// WR12/13 = 6 for 230400 bit/s off the 3.6864 MHz crystal.
void setupSdlc(Scc8530Device& s)
{
    s.setPclk(Scc8530Device::kDefaultPclk);
    s.setRtxc(A, Scc8530Device::kDefaultPclk);
    writeReg(s, A, 4, 0x20);
    writeReg(s, A, 11, 0x52);
    writeReg(s, A, 12, 0x06);
    writeReg(s, A, 13, 0x00);
    writeReg(s, A, 14, 0x01);
    writeReg(s, A, 3, 0xD9);    // Rx enable, 8 bits, Rx CRC, enter hunt
    writeReg(s, A, 5, 0x69);    // Tx enable, 8 bits, Tx CRC
}

const uint64_t kByteCycles = (8ull * Scc8530Device::kDefaultPclk) / 230400ull;

// ─── 1. Send Abort flushes the transmit buffer ───────────────────────────
void testSendAbortEmptiesTheTransmitBuffer()
{
    Scc8530Device scc;
    setupSdlc(scc);
    std::vector<std::vector<uint8_t>> frames;
    scc.setFrameCallback([&](int, const std::vector<uint8_t>& f) { frames.push_back(f); });

    scc.controlWrite(A, 0xC0);          // Reset Tx Underrun/EOM: arm the close
    scc.dataWrite(A, 0x11);             // -> shift register, TBE set again
    scc.dataWrite(A, 0x22);             // -> the one buffer slot, TBE CLEAR
    assert((scc.peekRr(A, 0) & 0x04) == 0 && "the one-slot buffer is full");

    scc.controlWrite(A, 0x18);          // WR0 Send Abort — the collision path
    assert(scc.txFrameSize(A) == 0 && "the frame in flight is destroyed");
    assert(!scc.txBusy(A) && "the shift register is flushed");
    assert((scc.peekRr(A, 0) & 0x04) != 0 &&
           "Send Abort must leave the transmit buffer EMPTY (RR0 D2)");

    // The driver retransmits. The new frame must be the new bytes.
    scc.controlWrite(A, 0xC0);
    scc.dataWrite(A, 0x33);
    scc.tick(kByteCycles * 6);
    assert(frames.size() == 1);
    assert(frames[0] == (std::vector<uint8_t>{ 0x33 }) &&
           "the retransmission carried a byte from the aborted frame");
    std::printf("  ok: Send Abort empties the transmit buffer, not just the frame\n");
}

// ─── 2. a whole SDLC frame survives the 3-byte FIFO ──────────────────────
void testWholeFrameReachesTheDriver()
{
    Scc8530Device scc;
    writeReg(scc, A, 9, 0x08);          // MIE
    writeReg(scc, A, 4, 0x20);          // SDLC
    writeReg(scc, A, 3, 0xD1);          // Rx enable, 8 bits, enter hunt
    writeReg(scc, A, 1, 0x10);          // Rx interrupt on all characters

    // A real LLAP control frame: destination, source, type ($81 = lapENQ).
    // Four bytes (a control frame plus one) so a tail is held back: the
    // FIFO takes the chip's three characters and keeps the fourth pending.
    const uint8_t llap[] = { 0x0B, 0x2A, 0x81, 0x5A };
    scc.receiveFrame(A, llap, sizeof llap);
    assert(scc.rxFifoCount(A) == 3 && "the FIFO takes three and holds the rest");

    // The driver checks RR1 BEFORE each read — it describes the character
    // at the FIFO exit (Zilog manual p. 47) — and the frame ends with its two
    // FCS bytes, End Of Frame on the second (pp. 123-124).
    std::vector<uint8_t> got;
    bool eofOnLast = false;
    for (int guard = 0; guard < 16 && scc.rxFifoCount(A) > 0; ++guard) {
        const bool eof = (scc.peekRr(A, 1) & 0x80) != 0;
        if (eof)
            assert((scc.peekRr(A, 1) & 0x0E) == 0x06 &&
                   "residue: no residue, 8-bit character");
        got.push_back(scc.dataRead(A));
        if (eof) {
            eofOnLast = (got.size() == sizeof llap + 2);
            scc.controlWrite(A, 0x30);          // WR0 Error Reset
        }
    }
    assert(got.size() == sizeof llap + 2 &&
           std::equal(llap, llap + sizeof llap, got.begin()) &&
           "the frame lost bytes on the way to the driver");
    assert(eofOnLast && "End Of Frame never reached RR1 D7");
    assert(scc.rxFifoCount(A) == 0);
    // The frame is drained and its End Of Frame reset: nothing is left to
    // interrupt for. The Special Receive Condition's IP outlived Error Reset
    // and held /INT for good after the first frame (bug hunt 2026-10-23).
    assert(!scc.intAsserted() && "/INT still asserted with the FIFO empty");
    assert((scc.peekRr(A, 3) & 0x20) == 0 && "RR3 still shows A Rx IP");

    // And a frame far past the FIFO: LLAP header + 32 data bytes.
    std::vector<uint8_t> big{ 0x0B, 0x2A, 0x01 };
    for (int i = 0; i < 32; ++i) big.push_back(static_cast<uint8_t>(0xA0 + i));
    scc.receiveFrame(A, big.data(), big.size());
    std::vector<uint8_t> back;
    for (std::size_t guard = 0; guard < big.size() + 8 && scc.rxFifoCount(A) > 0; ++guard) {
        back.push_back(scc.dataRead(A));
        if (scc.peekRr(A, 1) & 0x80) scc.controlWrite(A, 0x30);
    }
    assert(back.size() == big.size() + 2 &&
           std::equal(big.begin(), big.end(), back.begin()) &&
           "a 35-byte SDLC frame did not survive the 3-byte FIFO");
    std::printf("  ok: a whole SDLC frame reaches the driver, End Of Frame included\n");
}

// ─── 3. a bad FCS marks the LAST byte, and only it ───────────────────────
void testBadFcsMarksTheClosingByteOnly()
{
    Scc8530Device scc;
    writeReg(scc, A, 4, 0x20);
    writeReg(scc, A, 3, 0xC1);
    const uint8_t frame[] = { 0x11, 0x22, 0x33, 0x44 };
    scc.receiveFrame(A, frame, sizeof frame, /*crcError=*/true);

    // The closing byte is the SECOND FCS byte. RR1 shows the exit
    // character's status, so the verdict appears once that byte is next —
    // after the first FCS byte has been read — and not before.
    for (std::size_t i = 0; i < sizeof frame + 2; ++i) {
        const uint8_t b = scc.dataRead(A);
        if (i < sizeof frame) assert(b == frame[i]);
        assert(((scc.peekRr(A, 1) & 0x40) != 0) == (i >= sizeof frame) &&
               "the FCS verdict belongs to the closing byte");
    }
    std::printf("  ok: a bad FCS lands on the frame's closing byte\n");
}

// ─── 4. the held tail round-trips through a snapshot ─────────────────────
void testPendingTailRoundTrips()
{
    Scc8530Device scc;
    writeReg(scc, A, 4, 0x20);
    writeReg(scc, A, 3, 0xC1);
    const uint8_t frame[] = { 0x0B, 0x2A, 0x81, 0x5A, 0xC3 };
    scc.receiveFrame(A, frame, sizeof frame);
    assert(scc.rxFifoCount(A) == 3);

    std::vector<uint8_t> blob;
    scc.appendSnapshot(blob);

    Scc8530Device other;
    writeReg(other, A, 4, 0x20);
    writeReg(other, A, 3, 0xC1);
    assert(other.restoreSnapshot(blob.data(), blob.size()));

    std::vector<uint8_t> back;
    for (std::size_t guard = 0; guard < 16 && other.rxFifoCount(A) > 0; ++guard) {
        back.push_back(other.dataRead(A));
        if (other.peekRr(A, 1) & 0x80) other.controlWrite(A, 0x30);
    }
    assert(back.size() == sizeof frame + 2 &&
           std::equal(frame, frame + sizeof frame, back.begin()) &&
           "the frame still arriving was lost across the snapshot");
    // A blob truncated inside the new tail must be refused whole.
    assert(!other.restoreSnapshot(blob.data(), blob.size() - 1));
    std::printf("  ok: a frame still arriving survives a rewind\n");
}

/// [B] Zilog 1992 p. 5-8 and 00-2057-03 p. 7-6 (page images), WR3 D1 in SDLC:
/// "only the four most significant bits of WR6 must match the receiver address".
void testSdlcAddressRange()
{
    const auto takes = [](uint8_t wr3, uint8_t address) {
        Scc8530Device scc;
        writeReg(scc, A, 4, 0x20);
        writeReg(scc, A, 6, 0x40);
        writeReg(scc, A, 3, wr3);
        const uint8_t frame[] = { address, 0x01, 0x81 };
        scc.receiveFrame(A, frame, sizeof frame);
        return scc.rxFifoCount(A) > 0;
    };
    assert(takes(0xC7, 0x4A) && takes(0xC7, 0x40) && takes(0xC7, 0xFF));
    assert(!takes(0xC7, 0x5A));
    assert(takes(0xC5, 0x40) && !takes(0xC5, 0x4A));         // one address
    assert(takes(0xC3, 0x5A) && "no address search: D1 is ignored");
    std::printf("  ok: SDLC address range (WR3 D1)\n");
}

/// [B] Zilog 1992 p. 5-3 and 00-2057-03 p. 7-2 (page images): "If the
/// transmitter is disabled, this command does not reset the latch."
void testEomResetNeedsTheTransmitter()
{
    Scc8530Device scc;
    writeReg(scc, A, 4, 0x20);
    writeReg(scc, A, 5, 0x60);
    writeReg(scc, A, 15, 0x00);             // RR0 live
    scc.controlWrite(A, 0xC0);
    assert(scc.peekRr(A, 0) & 0x40);
    writeReg(scc, A, 5, 0x68);
    scc.controlWrite(A, 0xC0);
    assert(!(scc.peekRr(A, 0) & 0x40));
    std::printf("  ok: Reset Tx Underrun/EOM needs the transmitter enabled\n");
}

/// [B] Zilog 1992 § 2.4.8.1 p. 2-25 (page image): "When the last bit of the CRC
/// has cleared the Transmit Shift Register … the NMOS/CMOS version sets the
/// TxIP and TBE bit", after the Reset Tx Int the same page asks for at the end
/// of a frame; 00-2057-03 p. 7-20 (page image): TBE is "reset while CRC is
/// sent". A snapshot taken inside the CRC keeps it.
void testInterruptAfterTheCrc()
{
    for (const bool acknowledged : { true, false }) {
        Scc8530Device scc;
        setupSdlc(scc);
        writeReg(scc, A, 1, 0x02);              // Tx interrupt
        writeReg(scc, A, 9, 0x08);              // MIE
        int frames = 0;
        scc.setFrameCallback([&](int, const std::vector<uint8_t>&) { ++frames; });
        scc.dataWrite(A, 0x11);
        scc.controlWrite(A, 0xC0);
        if (acknowledged) scc.controlWrite(A, 0x28);        // Reset Tx Int Pending
        assert(scc.intAsserted() == !acknowledged);
        scc.tick(kByteCycles);                               // the byte has left
        assert(frames == 0 && !(scc.peekRr(A, 0) & 0x04) && (scc.peekRr(A, 0) & 0x40));
        assert(scc.intAsserted() == !acknowledged);
        scc.tick(2 * kByteCycles - 1);
        assert(!(scc.peekRr(A, 0) & 0x04) && scc.txBusy(A));

        std::vector<uint8_t> blob;
        scc.appendSnapshot(blob);
        assert(blob[4] == 5);
        Scc8530Device other;
        other.setRtxc(A, Scc8530Device::kDefaultPclk);
        int otherFrames = 0;
        other.setFrameCallback([&](int, const std::vector<uint8_t>& f) {
            otherFrames += f == std::vector<uint8_t>{ 0x11 };
        });
        assert(!other.restoreSnapshot(blob.data(), blob.size() - 1));
        assert(other.restoreSnapshot(blob.data(), blob.size()));
        for (Scc8530Device* s : { &scc, &other }) {
            s->tick(1);
            assert((s->peekRr(A, 0) & 0x04) && !s->txBusy(A));
            assert(s->intAsserted() && s->peekRr(A, 3) == 0x10);
        }
        assert(frames == 1 && otherFrames == 1 && "delivered once its CRC is out");
        // Outside a CRC the blob is the v4 one, byte for byte in size.
        blob.clear();
        scc.appendSnapshot(blob);
        assert(blob[4] == 4);
        // The next frame starts from that interrupt.
        scc.dataWrite(A, 0x22);
        scc.controlWrite(A, 0xC0);
        scc.tick(3 * kByteCycles);
        assert(frames == 2);
        // An abort inside the CRC frees the transmitter.
        scc.dataWrite(A, 0x33);
        scc.controlWrite(A, 0xC0);
        scc.tick(kByteCycles);
        scc.controlWrite(A, 0x18);
        assert(!scc.txBusy(A) && (scc.peekRr(A, 0) & 0x04));
        scc.tick(4 * kByteCycles);
        assert(frames == 2 && "and the frame is lost with it");
    }
    std::printf("  ok: the transmit interrupt that follows a frame's CRC\n");
}

/// [B] Zilog 1992 § 2.4.8.3 p. 2-27 (page image), NMOS/CMOS: "the data has
/// higher priority over CRC data; writing data before this interrupt would
/// terminate the packet illegally. In this case, the CRC byte(s) are replaced
/// with a Flag or Sync pattern, followed by the data written." The first frame
/// is the spoiled one; the next keeps its first byte.
void testDataWrittenDuringTheCrc()
{
    for (const uint64_t into : { uint64_t{0}, kByteCycles, 2 * kByteCycles - 1 }) {
        Scc8530Device scc;
        setupSdlc(scc);
        std::vector<std::vector<uint8_t>> frames;
        scc.setFrameCallback([&](int, const std::vector<uint8_t>& f) { frames.push_back(f); });
        scc.dataWrite(A, 0x11);
        scc.controlWrite(A, 0xC0);
        scc.tick(kByteCycles + into);
        assert((scc.peekRr(A, 0) & 0x44) == 0x40 && "inside the CRC");
        for (uint8_t b : { 0xA1, 0xA2, 0xA3 }) {
            scc.dataWrite(A, b);
            scc.controlWrite(A, 0xC0);
            assert(scc.txBusy(A) && (b != 0xA1 || (scc.peekRr(A, 0) & 0x04)));
            std::vector<uint8_t> blob;
            scc.appendSnapshot(blob);
            assert(blob[4] == 4 && "no CRC is being sent any more");
            if (b != 0xA3) scc.tick(kByteCycles - 1);
        }
        scc.tick(8 * kByteCycles);
        assert(frames.size() == 1 && (frames[0] == std::vector<uint8_t>{ 0xA1, 0xA2, 0xA3 }));
    }
    std::printf("  ok: a byte written during the CRC opens the next frame\n");
}

/// [B] AMD Am8530H/Am85C30 Technical Manual 1992 §§ 4.8.4, 4.8.6 p. 4-28 (page
/// image): an underrun sends the CRC only with the EOM latch reset, WR5 D0 set
/// and WR10 D2 clear. Otherwise the frame ends in a bare flag or an abort, no
/// receiver takes it, and nothing of it may reach the next frame.
void testUnderrunWithoutACrc()
{
    struct Case { uint8_t wr5, wr10; bool resetEom; };
    for (const Case k : { Case{ 0x69, 0x04, true }, Case{ 0x68, 0x00, true },
                          Case{ 0x69, 0x00, false } }) {
        Scc8530Device scc;
        setupSdlc(scc);
        std::vector<std::vector<uint8_t>> frames;
        scc.setFrameCallback([&](int, const std::vector<uint8_t>& f) { frames.push_back(f); });
        writeReg(scc, A, 5, k.wr5);
        writeReg(scc, A, 10, k.wr10);
        scc.dataWrite(A, 0x11);
        if (k.resetEom) scc.controlWrite(A, 0xC0);
        scc.tick(5 * kByteCycles);
        assert(frames.empty() && scc.txFrameSize(A) == 0 && !scc.txBusy(A));
        assert((scc.peekRr(A, 0) & 0x44) == 0x44 && "underrun latched, buffer free");
        writeReg(scc, A, 5, 0x69);
        writeReg(scc, A, 10, 0x00);
        scc.dataWrite(A, 0x22);
        scc.controlWrite(A, 0xC0);
        scc.tick(5 * kByteCycles);
        assert(frames.size() == 1 && frames[0] == std::vector<uint8_t>{ 0x22 });
    }
    std::printf("  ok: an underrun that sends no CRC delivers no frame\n");
}

/// [B] AMD 1992 § 3.8.1 p. 3-13 (page image): Sync/Hunt interrupts on both edges.
void testEnterHuntInterrupts()
{
    Scc8530Device scc;
    setupSdlc(scc);
    writeReg(scc, A, 15, 0x10);
    scc.controlWrite(A, 0x10);          // Reset Ext/Status twice, as Zilog's own
    scc.controlWrite(A, 0x10);          // set-ups do: the latch may be closed
    writeReg(scc, A, 1, 0x01);
    writeReg(scc, A, 9, 0x08);
    const uint8_t llap[] = { 0x0B, 0x01, 0x81 };
    scc.receiveFrame(A, llap, sizeof llap);
    assert(scc.intAsserted() && !(scc.peekRr(A, 0) & 0x10));
    scc.controlWrite(A, 0x10);          // Reset Ext/Status
    assert(!scc.intAsserted());
    writeReg(scc, A, 3, 0xD9);          // Enter Hunt: 0 -> 1
    assert(scc.intAsserted() && (scc.peekRr(A, 0) & 0x10) && scc.peekRr(A, 3) == 0x08);
    scc.controlWrite(A, 0x10);
    writeReg(scc, A, 3, 0xD9);          // already hunting: no edge
    assert(!scc.intAsserted());
    std::printf("  ok: Enter Hunt interrupts on its edge\n");
}

/// [B] AMD 1992 § 3.8.3 p. 3-14 (text layer): RR0 D1 is live, 1 while the count
/// is zero, 0 with its IE clear; no second interrupt while one is pending.
void testZeroCountStatus()
{
    Scc8530Device scc;
    setupSdlc(scc);                     // BRG on /RTxC = PCLK, constant 6: 8 counts
    writeReg(scc, A, 1, 0x01);
    writeReg(scc, A, 9, 0x08);
    int seen = 0;
    for (int i = 0; i < 80; ++i) { scc.tick(1); seen += (scc.peekRr(A, 0) >> 1) & 1; }
    assert(seen == 0 && "WR15 D1 clear: always 0");
    writeReg(scc, A, 15, 0x02);
    for (int i = 0; i < 80; ++i) { scc.tick(1); seen += (scc.peekRr(A, 0) >> 1) & 1; }
    assert(seen == 10 && "one count in eight");
    assert(scc.intAsserted());
    assert(scc.intAck() >= 0);          // in service
    scc.controlWrite(A, 0x38);          // Reset Highest IUS, latches still closed
    // [B] Zilog 1992 p. 2-29: the IP "remains set as long as" they are closed.
    assert(scc.intAsserted() && "the IP asks again once out of service");
    scc.controlWrite(A, 0x10);
    assert(!scc.intAsserted());
    scc.tick(8);
    assert(scc.intAsserted());
    std::printf("  ok: Zero Count shows in RR0 and waits for Reset Ext/Status\n");
}

/// [B] Zilog 1992 § 2.4.9 and Fig. 2-20 p. 2-29 (page image).
void testExternalLatchWithoutTheMasterEnable()
{
    Scc8530Device scc;
    writeReg(scc, A, 9, 0x08);
    writeReg(scc, A, 15, 0x20);         // CTS IE, WR1 D0 clear
    scc.controlWrite(A, 0x10);
    scc.controlWrite(A, 0x10);
    const int before = scc.peekRr(A, 0) & 0x20;
    scc.ctsW(A, before ? 1 : 0);
    assert((scc.peekRr(A, 0) & 0x20) != before);
    scc.ctsW(A, before ? 0 : 1);
    assert((scc.peekRr(A, 0) & 0x20) != before && "the first change is held");
    assert(!scc.intAsserted() && scc.peekRr(A, 3) == 0);
    scc.controlWrite(A, 0x10);
    scc.controlWrite(A, 0x10);
    assert((scc.peekRr(A, 0) & 0x20) == before);
    std::printf("  ok: the external/status latch needs no master enable\n");
}

/// [B] Zilog 1992 p. 2-25: TxIP needs a full buffer first. 1986 p. 4-5: the
/// first character's IP goes with it, another one waiting or not.
void testInterruptEdges()
{
    Scc8530Device scc;
    setupSdlc(scc);
    writeReg(scc, A, 15, 0x00);
    writeReg(scc, A, 9, 0x08);
    writeReg(scc, A, 1, 0x00);
    scc.dataWrite(A, 0x11);             // straight to the shifter
    writeReg(scc, A, 1, 0x02);
    scc.tick(kByteCycles);
    assert(!scc.intAsserted() && scc.peekRr(A, 3) == 0);

    Scc8530Device rx;
    writeReg(rx, A, 9, 0x08);
    writeReg(rx, A, 4, 0x44);
    writeReg(rx, A, 3, 0xC1);
    writeReg(rx, A, 1, 0x08);           // first character or special condition
    rx.receiveByte(A, 0x41);            // heard with WR14 as reset leaves it
    rx.receiveByte(A, 0x42);
    assert(rx.intAsserted() && rx.dataRead(A) == 0x41);
    assert(!rx.intAsserted() && rx.peekRr(A, 3) == 0);
    assert(rx.dataRead(A) == 0x42);
    std::printf("  ok: transmit and first-character interrupts\n");
}

} // namespace

// The Workstation Card's own way to throw a frame away (341-0358-A $DF49-$DF8B),
// and /DCD closing the receiver under Auto Enables: the FIFO's three bytes are
// all that is left of the frame, and the next one arrives whole.
static void testRejectedFrameIsGone()
{
    using pom2::Scc8530Device;
    for (const bool byDcd : {false, true}) {
        Scc8530Device s;
        const auto wr = [&](int r, uint8_t v) {
            if (r) s.controlWrite(0, uint8_t((r & 7) | (r >= 8 ? 8 : 0)));
            s.controlWrite(0, v);
        };
        const auto drain = [&] {
            int n = 0;
            while (n < 50 && (s.controlRead(0) & 1)) { s.dataRead(0); ++n; }
            return n;
        };
        const uint8_t open = byDcd ? 0xF9 : 0xDD;
        wr(9, 0xC0); wr(4, 0x20); wr(10, 0xA0); wr(6, 0x23); wr(7, 0x7E);
        s.dcdW(0, false);
        wr(3, open);
        std::vector<uint8_t> frame(200, 0x55); frame[0] = 0x23;
        s.receiveFrame(0, frame.data(), frame.size());
        for (int i = 0; i < 3; ++i) s.dataRead(0);
        if (byDcd) s.dcdW(0, true); else wr(3, 0xD0);
        assert(drain() <= 3);
        if (byDcd) s.dcdW(0, false);
        wr(3, open);
        const uint8_t next[3] = {0x23, 0x44, 0x84};
        s.receiveFrame(0, next, 3);
        for (const uint8_t b : next) assert(s.dataRead(0) == b);
    }
}

int main()
{
    testRejectedFrameIsGone();
    testExternalLatchWithoutTheMasterEnable();
    testInterruptEdges();
    testSendAbortEmptiesTheTransmitBuffer();
    testWholeFrameReachesTheDriver();
    testBadFcsMarksTheClosingByteOnly();
    testPendingTailRoundTrips();
    testSdlcAddressRange();
    testEomResetNeedsTheTransmitter();
    testInterruptAfterTheCrc();
    testDataWrittenDuringTheCrc();
    testUnderrunWithoutACrc();
    testEnterHuntInterrupts();
    testZeroCountStatus();
    std::printf("OK scc8530_sdlc_recovery\n");
    return 0;
}
