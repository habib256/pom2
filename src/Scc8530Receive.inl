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

/// [D] MAME `z80scc_channel::receive_data` (z80scc.cpp:2559 @ mame0289).
void Scc8530Device::receiveData(int index, uint16_t samples, bool complete)
{
    uint8_t data = static_cast<uint8_t>(samples);
    Channel& c = ch_[index];

    // [B] Zilog 1992 p. 5-7, 00-2057-03 p. 7-5 (page images): "Unused bits in
    // the Received Data Register (RR8) are set to 1 in asynchronous modes";
    // p. 5-9: under 8 bits the parity bit comes with the character.
    uint8_t error = 0;
    if (c.wr4 & WR4_STOP_BITS_MASK) {
        const int width = rxWordLength(index);
        const int used = width + ((c.wr4 & WR4_PARITY_ENABLE) ? 1 : 0);
        if (used > width && (width < 8 || complete) &&
            ((samples & (1u << width)) != parityBit(data, width, c.wr4)))
            error = RR1_PARITY_ERROR;
        // Zilog §5.1.1: only the first stop bit is checked, even with two selected.
        if (complete && !(samples & (1u << used)))
            error |= RR1_CRC_FRAMING_ERROR;
        data |= static_cast<uint8_t>(0xFFu << used);
    }

    if (c.rxFifoWp + 1 == c.rxFifoRp ||
        ((c.rxFifoWp + 1 == Channel::kRxFifoSz) && (c.rxFifoRp == 0))) {
        // Overrun: the FOURTH unread character ([B] Zilog 00-2057-03 p. 2-2, DEV
        // § SCC) overwrites the NEWEST entry, which then carries the flag ([B] Zilog 1992 p. 5-23, page
        // image, RR1 D5: "Only the character that has been written over is flagged").
        const int newest = (c.rxFifoWp ? c.rxFifoWp : Channel::kRxFifoSz) - 1;
        c.rxError[newest] = static_cast<uint8_t>(error | RR1_RX_OVERRUN_ERROR);
        c.rxData[newest] = data;
        c.rxEof[newest] = false;
    } else {
        c.rxError[c.rxFifoWp] = error;
        c.rxData[c.rxFifoWp] = data;
        c.rxEof[c.rxFifoWp] = false;
        c.rxFifoWp++;
        if (c.rxFifoWp >= Channel::kRxFifoSz)
            c.rxFifoWp = 0;
    }

    c.rr0 |= RR0_RX_CHAR_AVAILABLE;
    checkDmaRequest(index);
    checkReceiveInterrupt(index);
}

/// [D] MAME `z80scc_channel::rcv_callback` + `rcv_complete`
/// (z80scc.cpp:1285 / 1302 @ mame0289): the receiver only shifts while it is allowed to.
void Scc8530Device::receiveByte(int channel, uint8_t data)
{
    receiveByteFrom(channel & 1, data, /*loopback=*/false);
}

void Scc8530Device::receiveAsyncFrame(int channel, uint16_t samples)
{
    if (ch_[channel & 1].wr4 & WR4_STOP_BITS_MASK)
        receiveByteFrom(channel & 1, samples, false, true);
}

void Scc8530Device::receiveByteFrom(int index, uint16_t samples, bool loopback, bool complete)
{
    const Channel& c = ch_[index];
    // [D] MAME `write_rx`, z80scc.cpp:3013-3017 @ `ee22203c`: in Local Loopback
    // the external RxD pin must not disturb the internal path. In Auto Echo the
    // external line IS the source, and the only one.
    // [B] Zilog 00-2057-03 § 7.1.15 p. 7-17 (WR14 D4): TX data "routed back to
    // the receiver, as well as to the TxD pin"; § 6 p. 6-8, and the 1992
    // manual p. 2-39: both bits set = Auto Echo.
    const bool localLoop =
        (c.wr14 & (WR14_AUTO_ECHO | WR14_LOCAL_LOOPBACK)) == WR14_LOCAL_LOOPBACK;
    if (loopback != localLoop)
        return;
    if (!receiveAllowed(index))
        return;     // MAME logs "Received data bit but receiver is disabled"
    // [B] WR14 D4 routes TxD back to RxD including generated parity.
    // Sample an isolated character. Stop and subsequent idle are marks.
    if (loopback && (c.wr4 & WR4_STOP_BITS_MASK)) {
        const int width = c.txWidth;
        const bool parity = c.wr4 & WR4_PARITY_ENABLE;
        if (parity) samples |= parityBit(static_cast<uint8_t>(samples), width, c.wr4);
        samples |= static_cast<uint16_t>(0xFFFFu << (width + parity));
        complete = true;
    }
    receiveData(index, samples, complete);
}

/// [D] MAME `z80scc_channel::check_receive_interrupt` (z80scc.cpp:3031 @ mame0289).
void Scc8530Device::checkReceiveInterrupt(int index)
{
    Channel& c = ch_[index];
    if (!(c.rr0 & RR0_RX_CHAR_AVAILABLE))
        return;

    // A bad character still in the FIFO is no special interrupt yet: [B] Zilog
    // 1992 p. 2-24 (page image), "generated after the character is read from the
    // FIFO, not when the special condition is first detected"; 1986 p. 4-5 (page
    // image) for modes 01 and 11. `dataRead` raises it. In mode 10 the ordinary
    // interrupt carries the special vector (pendingSource).
    switch (c.wr1 & WR1_RX_INT_MODE_MASK) {
    case WR1_RX_INT_FIRST:
        if (c.rxFirst) {
            triggerInterrupt(index, INT_RECEIVE);
            c.rxFirst = 0;
        }
        break;
    case WR1_RX_INT_ALL:
        triggerInterrupt(index, INT_RECEIVE);
        break;
    default:
        break;
    }
}
