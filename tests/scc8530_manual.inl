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
