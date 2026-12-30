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

#include "SuperSerialCard.h"

#include <atomic>
#include <mutex>
#include <string_view>

namespace {
struct CableName { SuperSerialCard::Cable cable; const char* key; };
constexpr CableName kCableNames[] = {
    { SuperSerialCard::Cable::Auto,           "auto" },
    { SuperSerialCard::Cable::Nothing,        "none" },
    { SuperSerialCard::Cable::PrinterReady,   "printer" },
    { SuperSerialCard::Cable::PrinterOffline, "printer-offline" },
    { SuperSerialCard::Cable::Modem,          "modem" },
    { SuperSerialCard::Cable::NullModem,      "null-modem" },
};
}  // namespace

const char* SuperSerialCard::cableKey(Cable c)
{
    for (const auto& n : kCableNames)
        if (n.cable == c) return n.key;
    return "auto";
}

bool SuperSerialCard::parseCableKey(std::string_view key, Cable& out)
{
    for (const auto& n : kCableNames) {
        if (key == n.key) { out = n.cable; return true; }
    }
    return false;
}

void SuperSerialCard::setInputLinesForTest(bool dcd, bool dsr, bool cts)
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    const InputLines before = inputLinesLocked();
    linesForTest_ = { dcd, dsr, cts };
    linesForTestSet_ = true;
    applyInputLineChangeLocked(before, inputLinesLocked());
}

void SuperSerialCard::clearInputLinesForTest()
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    const InputLines before = inputLinesLocked();
    linesForTestSet_ = false;
    applyInputLineChangeLocked(before, inputLinesLocked());
}

SuperSerialCard::InputLines SuperSerialCard::inputLinesLocked() const
{
    if (linesForTestSet_) return linesForTest_;
    // A //c PORT. [B] Apple schematic 050-0093-A sheet 4/5 (page image,
    // archive.org Schematic_Diagram_of_the_Apple_IIc), and Apple IIc Technical
    // Reference, Second Edition, pp. 410 and 415 (page images; the later //c and
    // the Plus), the same on all three: CTS* grounded; DCD* = connector pin 5
    // through an MC1489, 15K to +12V on its input; DSR* = EXTINT* on port 1
    // (3.3K to +5V: idle high, inactive) and KSTRB on port 2; DTR* on no pin, the
    // connector's "DTR" being RTS*. So, as on the SSC below, +12V in is DCD*
    // low: with NOTHING plugged DCD reads ACTIVE. [C] On the 16K //c ROM PR#2
    // then returns; with DCD inactive it waits for ever at $C1C2.
    // [D] MAME and AppleWin report it inactive.
    // Port 2's DSR idles active: [C] ADTPro's Speediboot loader (grub2.dmp
    // @ 2.1.0, $73F6-$7405: LDA $C0A9 / AND #$50 / CMP #$10 / BNE) sends only
    // while it is. A key press makes it inactive until the status is read
    // (keyStrobe).
    if (builtInPort_) {
        bool dcd = true;
        switch (cable_) {
            case Cable::PrinterOffline: dcd = false; break;
            case Cable::Modem:          dcd = connected.load() || forcedCarrier_; break;
            case Cable::PrinterReady:   dcd = printerDtr_; break;   // setPrinterDtr
            case Cable::Nothing:
            case Cable::NullModem:      break;
            case Cable::Auto:
                // A host line that waits for a caller is a modem without
                // carrier; a tapped ImageWriter answers with its own DTR.
                if (connected || modemLinesTied_.load(std::memory_order_relaxed)) break;
                dcd = printerTap_ ? printerDtr_ : !listening.load();
                break;
        }
        return { dcd, slot == 2 && !dsrHeld_, true };
    }
    switch (cable_) {
        // [B] SSC manual (1981) p. 48, "Data Input and Output": "Three of
        // the received handshake lines (Clear To Send, Data Carrier Detect,
        // and Data Set Ready) have 15K ohm pullup resistors so the SSC will
        // work with devices that do not assert those signals." Schematic
        // 050-0045-A sheet 2, read at 600 dpi: R6, R2 and R5 (15K) to +12 V
        // on MC1489 (7A) inputs 1, 4 and 13, card-side of the jumper block
        // (R2 sits on the 1489 side of SW1-7, so it pulls with SW1-7 OFF
        // too). The step from there is electrical, not quoted: +12 V is
        // RS-232 ON, the 1489 inverts, the 6551 sees /CTS /DCD /DSR LOW =
        // ACTIVE. So with NOTHING plugged the card believes a ready device
        // is there, and the Apple firmware's $CAF5 wait falls through.
        // [D] MAME plugs an empty rs232_port (lines inactive) and AppleWin
        // reports DCD/DSR inactive with no TCP client; POM2 copied that and
        // hung PR#n in communications mode. A real SSC prints into the
        // void and returns. `docs/audits/parite-a2ssc-2026-11-01.md`, 1.
        case Cable::Nothing:        return { true,  true,  true  };
        case Cable::PrinterReady:   return { printerDtr_, printerDtr_, true };  // setPrinterDtr
        case Cable::PrinterOffline: return { false, false, true  };
        case Cable::Modem:          return { connected.load() || forcedCarrier_, true, true };
        case Cable::NullModem:      return { true,  true,  true  };
        case Cable::Auto:           break;
    }
    bool up = deviceAttached() ||
              modemLinesTied_.load(std::memory_order_relaxed);
    // An ImageWriter on the tap holds its lines with its own DTR
    // (setPrinterDtr) — not when a telnet peer or tied lines answer instead.
    if (printerTap_ && !printerDtr_ && !connected &&
        !modemLinesTied_.load(std::memory_order_relaxed))
        up = false;
    return { up, up, true };
}

SuperSerialCard::InputLines SuperSerialCard::inputLines() const
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    return inputLinesLocked();
}

SuperSerialCard::Cable SuperSerialCard::cable() const
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    return cable_;
}

void SuperSerialCard::forceModemCarrier(bool high)
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    if (forcedCarrier_ == high) return;
    const InputLines before = inputLinesLocked();
    forcedCarrier_ = high;
    applyInputLineChangeLocked(before, inputLinesLocked());
}

void SuperSerialCard::setCable(Cable c)
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    const InputLines before = inputLinesLocked();
    cable_ = c;
    applyInputLineChangeLocked(before, inputLinesLocked());
}

void SuperSerialCard::onPlug()
{
    keyStrobes_ = busKeyStrobes();
    if (keyStrobes_) keyStrobesSeen_ = keyStrobes_->load(std::memory_order_acquire);
}

// The //c's keyboard interrupt. [B] 2nd ed. TRM Fig. 11-24 p. 351 and Fig. 11-26
// p. 355 (page images): the AY-3600-PRO's own strobe, a short pulse per key press,
// independent of the latched $C00x bit 7. [B] IIc TRM figs. 11-16/17
// pp. 254-255 and App. E pp. 339-340 (page images): no auto-repeat IRQ.
// The trailing edge interrupts too. The ACIA status read exposes it.
// [C] The type-ahead of the 16K, 32K and //c Plus ROMs lives on it.
// The pulse lasts one clock of the encoder: [B] Sather, UtA IIe pp. 7-12, 7-15 (page
// images), about 20 us on a //e. [F] The //c's own clock (C46, R6), and what the status
// shows of a pulse with DTR off (here: nothing). Settled by: a scope on pin 17 of the port 2 6551, a poll of $C0A9.
void SuperSerialCard::keyStrobe()
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    if (!builtInPort_ || slot != 2 || !dtrAsserted_) return;
    dsrHeld_ = true;
    raiseIrqSource(IRQ_DSR);
}

void SuperSerialCard::applyInputLineChangeLocked(InputLines before, InputLines after)
{
    // When a DCD or DSR change interrupts: connectionEdgeSourcesLocked.
    uint8_t edges = 0;
    if (before.dcd != after.dcd) edges |= IRQ_DCD;
    if (before.dsr != after.dsr) edges |= IRQ_DSR;
    if (edges && lineEdgeInterruptsLocked()) raiseIrqSource(edges);
    // CTS back: the byte parked in TDR goes out now.
    if (after.cts && tdrHeld_) {
        tdrHeld_ = false;
        transmitByte(tdrHeldByte_);
    }
}
