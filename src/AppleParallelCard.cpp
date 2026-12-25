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

#include "AppleParallelCard.h"

#include <algorithm>

AppleParallelCard::AppleParallelCard(int slot) : slot_(slot)
{
    // A held byte that finally prints is the /ACK edge the latch waits for.
    printer_.setAckHandler([this] { setAckLatch(); });
    onReset();
}

bool AppleParallelCard::loadProm(const std::vector<uint8_t>& bytes)
{
    if (bytes.size() != kPromBytes) return false;
    std::copy(bytes.begin(), bytes.end(), prom_.begin());
    promLoaded_ = true;
    return true;
}

uint8_t AppleParallelCard::deviceSelectRead(uint8_t low4)
{
    // The printer's lines (and a byte its BUSY held, which releasing it
    // prints and /ACKs) as they stand at THIS instruction, never as of the
    // CPU slice's end (MachineTimeDevice.h).
    syncHostPrinter(-1);
    // [B] Apple PIC manual (1982) p. 36 (schematic, page image), decoder 6B:
    // no R/W on n3-n7. [D] MAME a2pic.cpp:210-239 @ mame0289 answers $00 elsewhere.
    switch (low4 & 0x07) {
        case 3:   // [B] p. 36 + Table 1-4 p. 7 (page images): DI5 = pin 12 PE,
                  // DI6 = 13 SELECT, DI3 = 32 /FAULT; the others are pulled up.
            return static_cast<uint8_t>(0x97 |
                                        (printer_.peLine()     ? 0x20 : 0) |
                                        (printer_.selectLine() ? 0x40 : 0) |
                                        (printer_.faultLine()  ? 0x08 : 0));
        case 4:
            // [B] Apple PIC p. 36, 5B pins 3/11 drive D7/D0. Table A-6
            // says D6 for ACK, but 5B connects to D0. SW5 ON passes /ACK.
            return static_cast<uint8_t>((ackLatch_ ? 0x80 : 0) |
                                        (openBus() & 0x7E) | 0x01);
        case 6:
            irqEnable_ = true;
            updateIrq();
            break;
        case 7:
            resetMode();
            break;
        default:
            break;
    }
    return openBus();
}

void AppleParallelCard::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    // [C] Apple 341-0057 PROM +$CE and +$1C4 both execute STA $C080,Y
    // to send a character. This verifies the data-port offset for each firmware.
    // a2pic.cpp:241-281 @ mame0289 supplies the other register behavior.
    switch (low4 & 0x07) {
        case 0:
            dataLatch_ = v;
            if (!autostrobeDisable_) strobe(v);
            break;
        case 2:
            strobe(dataLatch_);
            break;
        case 6:
            irqEnable_ = true;
            updateIrq();
            break;
        case 7:
            resetMode();
            break;
        default:
            break;
    }
}

uint8_t AppleParallelCard::slotRomRead(uint8_t low8)
{
    // [B] p. 36 (page image), jumper X2: PROM A6 = NAND(A6, NAND(A7, latch
    // clear)). Table A-5 p. 22 prints the swap for an idle latch.
    uint8_t off = low8;
    if (!(off & 0x40) || ((off & 0x80) && !ackLatch_))
        off = static_cast<uint8_t>(off | 0x40);
    else
        off = static_cast<uint8_t>(off & 0xBF);
    autostrobeDisable_ = false;                  // [B] p. 36: /IO SEL sets 2A, read or write
    return promLoaded_ ? prom_[firmwareBase_ | off] : openBus();
}

bool AppleParallelCard::peekSlotRom(uint8_t low8, uint8_t& out) const
{
    if (!promLoaded_) return false;
    uint8_t off = low8;
    if (!(off & 0x40) || ((off & 0x80) && !ackLatch_))
        off = static_cast<uint8_t>(off | 0x40);
    else
        off = static_cast<uint8_t>(off & 0xBF);
    out = prom_[firmwareBase_ | off];
    return true;
}

void AppleParallelCard::slotRomWrite(uint8_t /*low8*/, uint8_t /*v*/)
{
    autostrobeDisable_ = false;                  // [B] p. 36: /IO SEL sets 2A, read or write
}

void AppleParallelCard::onReset()
{
    // [B] p. 36 (page image): RESET and n7 share one gate (4B, 3B). The PROM
    // half is SW6 itself, live on the card; POM2 and MAME sample it here.
    firmwareBase_ = sw6ParallelPrinter_ ? 0x100 : 0x000;
    autostrobeDisable_ = true;
    printer_.dropPending();
    resetMode();
}

void AppleParallelCard::resetMode()
{
    autostrobeDisable_ = true;
    irqEnable_ = false;
    setAckLatch();
    updateIrq();
}

void AppleParallelCard::strobe(uint8_t byte)
{
    // The strobe clears the latch; a printer that takes the byte pulses /ACK
    // right away (no strobe timer here), one that cannot leaves it clear.
    clearAckLatch();
    const bool took = printer_.strobe(byte);
    if (took) setAckLatch();
    syncHostPrinter(took ? 1 : 0);   // the byte reaches the mechanism now (MachineTimeDevice.h)
}

void AppleParallelCard::setAckLatch()
{
    ackLatch_ = true;
    updateIrq();
}

void AppleParallelCard::clearAckLatch()
{
    ackLatch_ = false;
    updateIrq();
}

void AppleParallelCard::updateIrq()
{
    // [B] Apple PIC manual p. 4 (page image) — SW7, interrupts, "is normally
    // left OFF". POM2 does not expose it, so the line never rises. Kept so the
    // IRQ state machine reads like MAME's if the switch is ever wired.
    assertIrq(false);
}

void AppleParallelCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    out.push_back('P'); out.push_back('I'); out.push_back('C'); out.push_back(1);
    out.push_back(dataLatch_);
    out.push_back(autostrobeDisable_ ? 1 : 0);
    out.push_back(ackLatch_ ? 1 : 0);
    out.push_back(irqEnable_ ? 1 : 0);
    out.push_back(static_cast<uint8_t>(firmwareBase_ >> 8));
    // Tail (2026-09-29): the byte the printer is holding, with its flag.
    out.push_back(printer_.hasPending() ? 1 : 0);
    out.push_back(printer_.pendingByte());
}

void AppleParallelCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    if (!data || len < 9 || data[0] != 'P' || data[1] != 'I' || data[2] != 'C' ||
        data[3] != 1)
        return;
    dataLatch_ = data[4];
    autostrobeDisable_ = data[5] != 0;
    ackLatch_ = data[6] != 0;
    irqEnable_ = data[7] != 0;
    firmwareBase_ = (data[8] & 1) ? 0x100 : 0x000;
    if (len >= 11) printer_.restorePending(data[9] != 0, data[10]);
    else           printer_.dropPending();  // older blob: nothing was held
    updateIrq();
}
