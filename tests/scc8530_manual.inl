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

// Zilog 00-2057-03. Page numbers below count PDF pages in z8530.pdf.
namespace {
void checkShortSync()
{
    // pp. 51, 57, 62, 83. One through five data bits, including SDLC.
    const uint8_t encoded[] = {0xF1, 0xE2, 0xC5, 0x8A, 0x15};
    for (int mode : {0, 0x10, 0x20, 0x30}) {
        for (unsigned n = 1; n <= 5; ++n) {
            DrivenScc s;
            s.setRtxc(A, 9600);
            writeReg(s, A, 4, mode);
            writeReg(s, A, 11, 0);
            writeReg(s, A, 5, 8);
            int sent = -1;
            s.setTxCallback([&](int, uint8_t d) { sent = d; });
            s.dataWrite(A, encoded[n - 1]);
            s.tick(384 * n - 1);
            assert(s.txBusy(A));
            s.tick(1);
            assert(!s.txBusy(A));
            if (mode != 0x20) assert(sent == int(encoded[n - 1] & ((1u << n) - 1)));
        }
    }
}

// Zilog §§5.1.1–2. Build the isolated TxD stream one sample at a time.
void checkIndependentWidths()
{
    const uint8_t rx[] = {1, 0x81, 0x41, 0xC1};
    const uint8_t tx[] = {8, 8, 8, 8, 8, 0x48, 0x28, 0x68};
    const uint8_t tag[] = {0xF0, 0xE0, 0xC0, 0x80, 0, 0, 0, 0};
    for (unsigned n = 1; n <= 8; ++n)
    for (unsigned m = 5; m <= 8; ++m)
    for (unsigned mode : {0, 1, 3})
    for (unsigned pattern : {0, 1, 0x55, 0xAA, 0xFF}) {
        DrivenScc s;
        s.setRtxc(A, 9600);
        writeReg(s, A, 4, 4 | mode);
        writeReg(s, A, 3, rx[m - 5]);
        writeReg(s, A, 5, tx[n - 1]);
        writeReg(s, A, 11, 0);
        writeReg(s, A, 14, 0x10);
        const unsigned payload = pattern & ((1u << n) - 1);
        s.dataWrite(A, payload | tag[n - 1]);
        s.tick(384);
        std::vector<uint8_t> saved;
        s.appendSnapshot(saved);
        DrivenScc copy;
        copy.setRtxc(A, 9600);
        assert(copy.restoreSnapshot(saved.data(), saved.size()));
        bool wire[10];
        bool parity = mode == 1;
        for (unsigned i = 0; i < 10; ++i) {
            wire[i] = i < n ? ((payload >> i) & 1) : (i == n && mode ? parity : true);
            if (i < n) parity ^= wire[i];
        }
        unsigned want = 0xFF;
        parity = mode == 1;
        const unsigned stop = m + (mode != 0);
        for (unsigned i = 0; i < stop; ++i) {
            if (!wire[i]) want &= ~(1u << i);
            parity ^= wire[i];
        }
        const unsigned error = (mode && parity ? 16 : 0) | (wire[stop] ? 0 : 64);
        for (DrivenScc* d : {&s, &copy}) {
            d->tick(384 * 16);
            assert(d->rxFifoCount(A) == 1);
            assert((readReg(*d, A, 1) & 0x50) == error);
            assert(d->dataRead(A) == want);
            assert((readReg(*d, A, 1) & 0x50) == (error & 16));
        }
    }
}

void checkWidthRestore()
{
    DrivenScc s;
    for (int channel : {A, B}) {
        s.setRtxc(channel, 9600);
        writeReg(s, channel, 4, 7);
        writeReg(s, channel, 3, 0xC1);
        writeReg(s, channel, 5, channel == A ? 8 : 0x68);
        writeReg(s, channel, 11, 0);
        writeReg(s, channel, 14, 0x10);
        s.dataWrite(channel, channel == A ? 0xF0 : 0x80);
    }
    s.tick(384);
    writeReg(s, A, 5, 0x68);
    writeReg(s, B, 5, 8);
    std::vector<uint8_t> saved;
    s.appendSnapshot(saved);
    DrivenScc copy;
    copy.setRtxc(A, 9600);
    copy.setRtxc(B, 9600);
    assert(copy.restoreSnapshot(saved.data(), saved.size()));
    for (DrivenScc* d : {&s, &copy}) {
        d->tick(384 * 16);
        assert(d->dataRead(A) == 0xFC); // One zero, even parity zero, idle.
        assert(d->dataRead(B) == 0x80); // Still eight bits, despite new WR5.
    }
}

void checkLoopParity()
{
    // pp. 50–51, 92 (WR14). The host sees payload only.
    for (unsigned k = 0; k < 3; ++k) {
        const unsigned width = 5 + k;
        const uint8_t rx[] = {1, 0x81, 0x41}, tx[] = {8, 0x48, 0x28};
        for (int even : {0, 1}) {
            DrivenScc s;
            s.setRtxc(A, 9600);
            writeReg(s, A, 4, 5 | (even << 1));
            writeReg(s, A, 3, rx[k]);
            writeReg(s, A, 5, tx[k]);
            writeReg(s, A, 11, 0);
            writeReg(s, A, 14, 0x10);
            int sent = -1;
            s.setTxCallback([&](int, uint8_t d) { sent = d; });
            for (int data = 0; data < (1 << width); ++data) {
                s.dataWrite(A, data);
                s.tick(384 * (width + 3));
                unsigned parity = !even;
                for (int n = data; n; n &= n - 1) parity ^= 1;
                const uint8_t want = uint8_t(data | (parity << width) | (0xFFu << (width + 1)));
                assert(sent == data && s.rxFifoCount(A) == 1);
                assert(!(readReg(s, A, 1) & 0x10));
                assert(s.dataRead(A) == want);
            }
        }
    }
}

void checkSampledFrames()
{
    for (unsigned mode : {0, 8, 16, 24})
    for (unsigned stop : {4, 8, 12})
    for (unsigned flags : {0, 16, 64, 80}) {
        DrivenScc s;
        writeReg(s, A, 4, 0x40 | stop | 3); // ×16 allows 1½ stops.
        writeReg(s, A, 3, 0xC1);
        writeReg(s, A, 1, mode | 4);
        // 8E, bit 8 is parity, bit 9 the only checked stop sample.
        s.receiveAsyncFrame(A, 1 | (flags & 16 ? 0 : 256) | (flags & 64 ? 0 : 512));
        assert((readReg(s, A, 1) & 0x50) == flags);
        if (flags && mode) {
            // Before the read: nothing in mode 24, the ordinary receive in
            // mode 8, the special vector in mode 16 (1986 p. 4-5, 1992 p. 2-24).
            assert(bool(readReg(s, A, 3) & 32) == (mode != 24));
            if (mode != 24) assert((readReg(s, B, 2) & 14) == (mode == 8 ? 12 : 14));
        }
        if (!mode || (mode == 24 && !flags)) assert(!(readReg(s, A, 3) & 32));
        assert(s.dataRead(A) == 1);
        const bool held = flags && (mode == 8 || mode == 24);
        assert(s.rxFifoCount(A) == int(held));
        if (held) assert((readReg(s, A, 3) & 32) && (readReg(s, B, 2) & 14) == 14);
        if (!held) assert((readReg(s, A, 1) & 0x50) == (flags & 16));
        writeReg(s, A, 0, 0x30);
        assert(!s.rxFifoCount(A) && !(readReg(s, A, 1) & 0x50));
    }
    DrivenScc s;
    writeReg(s, A, 4, 7);
    writeReg(s, A, 3, 0xC1);
    writeReg(s, A, 1, 0x1C);
    s.receiveByte(A, 1); // No ninth bit supplied, no inferred parity error.
    s.receiveAsyncFrame(A, 0x102);
    s.receiveAsyncFrame(A, 0x203);
    assert(!(readReg(s, A, 3) & 32));
    assert(s.dataRead(A) == 1);
    assert(!(readReg(s, A, 3) & 32)); // the bad one is at the head, unread
    std::vector<uint8_t> saved;
    s.appendSnapshot(saved);
    DrivenScc copy;
    assert(copy.restoreSnapshot(saved.data(), saved.size()));
    assert((readReg(copy, A, 1) & 0x50) == 64);
    assert(copy.dataRead(A) == 2);
    assert(readReg(copy, A, 3) & 32);
    writeReg(copy, A, 0, 0x30);
    assert(!(readReg(copy, A, 1) & 0x50));
    assert(!(readReg(copy, A, 3) & 32));
    assert(copy.dataRead(A) == 3);
}

void checkWireParity()
{
    // pp. 50, 95–96. 7E1, with parity a special receive condition.
    DrivenScc s;
    writeReg(s, A, 4, 0x47);
    writeReg(s, A, 3, 0x41);
    writeReg(s, A, 1, 0x14);
    s.receiveByte(A, 0x81);
    s.receiveByte(A, 0x01);
    assert(!(readReg(s, A, 1) & 0x10));
    assert(s.dataRead(A) == 0x81);
    assert(readReg(s, A, 1) & 0x10);
    assert((readReg(s, B, 2) & 14) == 14);
    std::vector<uint8_t> saved;
    s.appendSnapshot(saved);
    DrivenScc copy;
    assert(copy.restoreSnapshot(saved.data(), saved.size()));
    assert(copy.peekRr(B, 2) == readReg(s, B, 2));
    assert(copy.dataRead(A) == 1 && (copy.peekRr(A, 1) & 0x10));
    assert(s.dataRead(A) == 1);
    s.receiveByte(A, 0x03);
    assert(readReg(s, A, 1) & 0x10);
    s.controlWrite(A, 0x30);
    assert(!(readReg(s, A, 1) & 0x10));
    assert(s.dataRead(A) == 3);
    for (int i = 0; i < 6; ++i) {
        s.receiveByte(A, 0x81);
        assert(!(readReg(s, A, 1) & 0x10));
        assert(s.dataRead(A) == 0x81);
    }
}

void checkCrystalSync()
{
    // p. 51. The async /SYNC input is unavailable with the crystal selected.
    DrivenScc s;
    writeReg(s, A, 4, 0x44);
    writeReg(s, A, 11, 0);
    s.syncW(A, false);
    assert(readReg(s, A, 0) & 0x10);
    writeReg(s, A, 11, 0x80);
    assert(!(readReg(s, A, 0) & 0x10));
    writeReg(s, A, 4, 0x20);
    writeReg(s, A, 3, 0xD1);
    assert(readReg(s, A, 0) & 0x10); // SDLC hunt remains visible
}

void checkVectorReadback()
{
    // Table 7-4 and p. 96. RR2B status is independent of VIS and MIE.
    for (int high : {0, 1}) {
        DrivenScc s;
        writeReg(s, A, 2, 0x81);
        writeReg(s, A, 9, high << 4);
        for (int channel : {B, A}) {
            const int idle = high ? 0xE1 : 0x87;
            assert(s.peekRr(B, 2) == idle);
            assert(readReg(s, B, 2) == idle);
            writeReg(s, channel, 3, 0xC1);
            writeReg(s, channel, 1, 0x10);
            s.receiveByte(channel, 0x52);
            const int rx = channel == A ? (high ? 0xB1 : 0x8D) : (high ? 0xA1 : 0x85);
            assert(s.peekRr(B, 2) == rx && readReg(s, B, 2) == rx);
            assert(readReg(s, A, 2) == 0x81);
            assert(s.dataRead(channel) == 0x52);
        }
    }
}

void checkPendingChannels()
{
    // p. 96. RR3A holds both channels even with MIE clear.
    DrivenScc s;
    writeReg(s, A, 9, 0);
    for (int channel : {A, B}) {
        writeReg(s, channel, 3, 0xC1);
        writeReg(s, channel, 1, 0x10);
        s.receiveByte(channel, 0x52);
    }
    assert(readReg(s, B, 3) == 0 && readReg(s, A, 3) == 0x24);
    assert(!s.intAsserted());
    (void)s.dataRead(A);
    assert(readReg(s, A, 3) == 4);
    (void)s.dataRead(B);
    assert(readReg(s, A, 3) == 0);
}

// WR0, p. 7-2: a disabled transmitter preserves the EOM latch even
// when the interrupt presents a cleared copy of D6.
void checkDisabledEom()
{
    for (int channel : {A, B})
    for (int enable = 0; enable < 8; ++enable) {
        DrivenScc s;
        writeReg(s, channel, 4, 0x20);
        writeReg(s, channel, 5, 0x60);
        writeReg(s, channel, 15, enable & 1 ? 0x40 : 0);
        writeReg(s, channel, 1, enable & 2 ? 1 : 0);
        writeReg(s, A, 9, enable & 4 ? 8 : 0);
        s.controlWrite(channel, 0xC0);
        const bool pending = (enable & 3) == 3;
        assert(readReg(s, A, 3) == (pending ? (channel == A ? 8 : 1) : 0));
        assert(s.intAsserted() == (enable == 7));
        // The latch needs WR15's bit only, WR1 D0 gates the IP (1992 p. 2-29).
        assert(bool(readReg(s, channel, 0) & 64) == !(enable & 1));
        // Release both status copies and check the actual latch.
        s.controlWrite(channel, 0x10);
        s.controlWrite(channel, 0x10);
        assert(readReg(s, channel, 0) & 64);
        assert(!readReg(s, A, 3));
        writeReg(s, channel, 5, 0x68);
        s.controlWrite(channel, 0xC0);
        assert(!(readReg(s, channel, 0) & 64) && !readReg(s, A, 3));
    }

    DrivenScc s;
    writeReg(s, A, 4, 0x20);
    writeReg(s, A, 15, 0x60);
    writeReg(s, A, 1, 1);
    s.ctsW(A, false);
    assert(readReg(s, A, 3) == 8);
    s.controlWrite(A, 0xC0); // Pending CTS keeps its original copy.
    assert(readReg(s, A, 0) & 64);
    s.controlWrite(A, 0xD0); // Reset External/Status in the same command.
    assert(readReg(s, A, 3) == 8 && !(readReg(s, A, 0) & 64));
}

void checkExternalEnables()
{
    // pp. 97–98, Fig. 7-25.
    DrivenScc s;
    for (int i = 0; i < 256; ++i) {
        writeReg(s, A, 15, i);
        assert(readReg(s, A, 15) == (i & 0xFA));
        assert(s.peekRr(A, 15) == (i & 0xFA));
    }
}

// §6.1 does not specify pulses during a switch. Check the stable
// selection AFTER the old shifter empties, including a pending BRG write.
void checkClockAfterSwitch()
{
    DrivenScc s;
    s.setRtxc(A, 9600);
    writeReg(s, A, 4, 4);
    writeReg(s, A, 11, 0x50);
    writeReg(s, A, 12, 94);
    writeReg(s, A, 13, 0);
    writeReg(s, A, 14, 3);
    writeReg(s, A, 5, 0x68);
    assert(s.txRate(A) == 19200);
    s.dataWrite(A, 1);
    s.tick(192);
    writeReg(s, A, 12, 46); // BRG now produces 38400.
    writeReg(s, A, 11, 0);  // Select /RTxC instead.
    std::vector<uint8_t> saved;
    s.appendSnapshot(saved);
    DrivenScc copy;
    copy.setRtxc(A, 9600);
    assert(copy.restoreSnapshot(saved.data(), saved.size()));
    for (DrivenScc* d : {&s, &copy}) {
        d->tick(384 * 16);
        assert(!d->txBusy(A) && d->txRate(A) == 9600);
        d->dataWrite(A, 2);
        d->tick(3839);
        assert(d->txBusy(A));
        d->tick(1);
        assert(!d->txBusy(A));
        writeReg(*d, A, 5, 0x60);
        writeReg(*d, A, 14, 2);
        writeReg(*d, A, 11, 0x50);
        writeReg(*d, A, 14, 3);
        writeReg(*d, A, 5, 0x68);
        assert(d->txRate(A) == 38400);
    }
}

void checkBaudTable()
{
    // p. 67, Table 6-2. Both PCLK and /RTxC.
    for (int source : {1, 3}) {
        DrivenScc s;
        if (source == 1) s.setRtxc(A, 2457600);
        else s.setPclk(2457600);
        writeReg(s, A, 4, 0x44);
        writeReg(s, A, 11, 0x50);
        unsigned rate = 38400;
        for (int tc : {0, 2, 6, 14, 30, 62, 126, 254, 510}) {
            writeReg(s, A, 14, 0);
            writeReg(s, A, 12, tc & 255);
            writeReg(s, A, 13, tc >> 8);
            writeReg(s, A, 14, source);
            // Table 6-2 halves the expected rate on each row.
            assert(s.rxRate(A) == rate && s.txRate(A) == rate);
            assert(readReg(s, A, 12) == (tc & 255) && readReg(s, A, 13) == (tc >> 8));
            rate /= 2;
        }
    }
}

void checkSharedPointer()
{
    // p. 31. Direct data accesses leave the common pointer alone.
    DrivenScc s;
    writeReg(s, B, 12, 0x59);
    writeReg(s, A, 3, 0xC1);
    s.receiveByte(A, 0x25);
    s.controlWrite(A, 12);
    assert(s.dataRead(A) == 0x25);
    s.dataWrite(B, 0x42);
    assert(s.controlRead(B) == 0x59);
    assert(s.controlRead(B) == s.peekRr(B, 0));
    s.controlWrite(B, 13);
    s.controlWrite(A, 0x76);
    assert(readReg(s, A, 13) == 0x76);
}

void checkAsyncResidue()
{
    // p. 96. RR1 D3:D1 stay at 011 in asynchronous operation.
    DrivenScc s;
    for (int format = 0; format < 256; ++format) {
        if (!(format & 0x0C)) continue; // synchronous
        writeReg(s, A, 4, format);
        writeReg(s, A, 3, 0xC1);
        s.receiveByte(A, 0xFF);
        assert((readReg(s, A, 1) & 14) == 6);
        assert(s.dataRead(A) == 0xFF);
        assert((readReg(s, A, 1) & 14) == 6);
    }
}
} // namespace
