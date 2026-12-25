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

#include "GrapplerClassicCard.h"

#include <algorithm>

GrapplerClassicCard::GrapplerClassicCard(int slot) : slot_(slot)
{
    // A held byte that finally prints: /ACK low clears the latch
    // ([B] schematic p. 17, page image: /ACK is U3's R input, pin 14).
    printer_.setAckHandler([this] { ackLatch_ = false; });
}

bool GrapplerClassicCard::loadRom(const std::vector<uint8_t>& bytes)
{
    if (bytes.size() != kRomBytes) return false;
    std::copy(bytes.begin(), bytes.end(), rom_.begin());
    romLoaded_ = true;
    return true;
}

uint8_t GrapplerClassicCard::deviceSelectRead(uint8_t low4)
{
    // [B] schematic p. 17 (page image): the A1 and A2 gates (U2) see /DEV, not R/W, so reads strobe too.
    if (low4 & 0x02)      setStrobe(false);
    else if (low4 & 0x04) setStrobe(true);
    if (low4 & 0x01) {
        syncHostPrinter(-1);   // the lines at THIS instruction (MachineTimeDevice.h)
        // [B] Orange Interface schematic p. 17: U8 drives D0–D3 only.
        return static_cast<uint8_t>((openBus() & 0xF0) |
                                    (printer_.busyLine()   ? 0x08 : 0) |
                                    (printer_.peLine()     ? 0x04 : 0) |
                                    (printer_.selectLine() ? 0x02 : 0) |
                                    (ackLatch_ ? 0x01 : 0));
    }
    return openBus();
}

void GrapplerClassicCard::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    // [B] schematic p. 17 (page image): U7 latches when /DEV, A0 and a write meet (U2, U1).
    if (low4 & 0x01) dataLatch_ = v;
    if (low4 & 0x02)      setStrobe(false);
    else if (low4 & 0x04) setStrobe(true);
}

void GrapplerClassicCard::setStrobe(bool level)
{
    // [B] schematic p. 17 (page image): /STB low sets the latch (U3 pin 15, "waiting")
    // while /ACK is idle. The printer takes the byte on the rising edge; taking it
    // is its /ACK pulse, which clears the latch.
    if (strobe_ && !level) ackLatch_ = true;
    if (!strobe_ && level) {
        const bool took = printer_.strobe(dataLatch_);
        if (took) ackLatch_ = false;
        syncHostPrinter(took ? 1 : 0);   // the byte reaches the mechanism now (MachineTimeDevice.h)
    }
    strobe_ = level;
}

uint8_t GrapplerClassicCard::slotRomRead(uint8_t low8)
{
    // [C] Grappler EPS-1, +$20A and +$70A: LDA #$C2 / #$C7. Both
    // pages store their slot in $07F8, read $CFFF and jump to $C829.
    if (!romLoaded_) return openBus();
    return rom_[(static_cast<std::size_t>(slot_ & 7) << 8) | low8];
}

uint8_t GrapplerClassicCard::expansionRomRead(uint16_t offset)
{
    return romLoaded_ ? rom_[offset & 0x7FF] : 0xFF;   // [D] MAME grappler.cpp:123-126 @ mame0289
}

void GrapplerClassicCard::onReset()
{
    setStrobe(true);                                  // [B] schematic p. 17 (page image): /RES sets the strobe latch
    printer_.dropPending();
}

void GrapplerClassicCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    out.push_back('G'); out.push_back('P'); out.push_back('C'); out.push_back(1);
    out.push_back(dataLatch_);
    out.push_back(strobe_ ? 1 : 0);
    out.push_back(ackLatch_ ? 1 : 0);
    // Tail (2026-09-29): the byte the printer is holding, with its flag.
    out.push_back(printer_.hasPending() ? 1 : 0);
    out.push_back(printer_.pendingByte());
}

void GrapplerClassicCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    if (!data || len < 7 || data[0] != 'G' || data[1] != 'P' || data[2] != 'C' ||
        data[3] != 1)
        return;
    dataLatch_ = data[4];
    strobe_ = data[5] != 0;
    ackLatch_ = data[6] != 0;
    if (len >= 9) printer_.restorePending(data[7] != 0, data[8]);
    else          printer_.dropPending();   // older blob: nothing was held
}
