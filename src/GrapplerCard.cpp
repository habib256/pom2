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

// GrapplerCard — see header for ROM layout + protocol notes.

#include "GrapplerCard.h"
#include "HostIoEpoch.h"
#include "Block512Backing.h"   // pom2::noteMediaWrite
#include "PascalPrinterRom.h"
#include "SlotRomAsm.h"

#include "Logger.h"
#include "Utf8Path.h"

#include <algorithm>
#include <fstream>
#include <initializer_list>
#include <iterator>

GrapplerCard::GrapplerCard(int slot) : slot_(slot)
{
    buildStubRom();
}

bool GrapplerCard::loadRom(const std::string& path)
{
    std::ifstream f(pom2::fsPath(path), std::ios::binary);
    if (!f) {
        pom2::log().warn("Grappler", "Cannot open Grappler+ ROM: " + path);
        return false;
    }
    std::vector<uint8_t> bytes(kRomBytes + 1);
    f.read(reinterpret_cast<char*>(bytes.data()),
           static_cast<std::streamsize>(bytes.size()));
    bytes.resize(static_cast<size_t>(f.gcount()));
    if (bytes.size() != kRomBytes) {
        pom2::log().warn("Grappler",
            "Grappler+ ROM " + path + " has unexpected size " +
            std::to_string(bytes.size()) +
            " B (expected 4096) — using stub ROM");
        return false;
    }
    (void)installRom(bytes);
    romSource_ = path;
    pom2::log().debug("Grappler", "Loaded Grappler+ ROM: " + path);
    return true;
}

bool GrapplerCard::installRom(const std::vector<uint8_t>& bytes)
{
    if (bytes.size() != kRomBytes) return false;
    std::copy(bytes.begin(), bytes.end(), rom_.begin());
    romLoaded_ = true;
    return true;
}

const char* GrapplerCard::printerTypeName(PrinterType t)
{
    switch (t) {
        case PrinterType::Epson:          return "Epson series";
        case PrinterType::CItoh8510:      return "NEC 8023 / C. Itoh 8510 / DMP 85";
        case PrinterType::StarGemini:     return "Star Gemini";
        case PrinterType::Anadex:         return "Anadex";
        case PrinterType::Okidata:        return "Okidata 82A/83A/92/93/84";
        case PrinterType::AppleDotMatrix: return "Apple Dot Matrix / ImageWriter";
        case PrinterType::Okidata84:      return "Okidata 84 (no Step II graphics)";
        case PrinterType::LetterQuality:  return "Letter Quality / Transparent";
        default:                          return "(invalid)";
    }
}

uint8_t GrapplerCard::deviceSelectRead(uint8_t /*low4*/)
{
    // [D] MAME grappler.cpp:699-708 @ mame0289, `a2bus_grapplerplus_device::read_c0nx`:
    // every device-select offset returns the same status byte —
    //   bit 7 IRQ pending · bits 6-4 DIP switches · bit 3 BUSY ·
    //   bit 2 PE (paper empty) · bit 1 SELECT · bit 0 ACK latch.
    // PE and SELECT follow setOnline / setPaperOut / setPrinterConnected
    // (lineBits; by default on line with paper: PE=0,
    // SELECT=1); bits 6-4 report the S1 printer-type switches, which
    // default to 101 = Apple Dot Matrix, not MAME's 000 = Epson (see
    // `PrinterType` — POM2's printer IS an ImageWriter). The live lines
    // are BUSY and the ACK latch, both driven by the host-side printer
    // through
    // `setPrinterBusy`: a printer whose input buffer is full has not
    // acknowledged the byte yet, so the latch reads back clear.
    //
    // [C] grappler_plus.bin (4 KB dump), low $C800 bank — that bit, not
    // BUSY, is what the genuine firmware's output routine spins on:
    //     $CD89  JSR $CDE1      ; read $C08n status
    //     $CD8C  AND #$02       ; SELECT? no → beep, wait for it ($CDB5)
    //     $CD93  AND #$01       ; ACK latch
    //     $CD95  BEQ $CD89      ; spin until the printer acknowledges
    // so holding it clear is what makes a printing guest wait for the
    // paper instead of blasting a page into a host queue.
    //
    // The previous $FF read decoded for real firmware as "busy AND out
    // of paper" — the worst possible value for that poll.
    // BUSY as the printer's mechanism stands at THIS instruction, never as
    // of the CPU slice's end (MachineTimeDevice.h, `pacing_invisible`).
    syncHostPrinter(-1);
    const bool acked = ackEffective();
    if (acked != irqAsserted_ && !irqDisable_) updateIrq();
    return static_cast<uint8_t>((irqAsserted_ ? 0x80 : 0x00) |
                                ((static_cast<uint8_t>(printerType()) & 0x07)
                                     << 4) |
                                lineBits() |
                                (acked ? 0x01 : 0x00));
}

uint8_t GrapplerCard::lineBits() const
{
    // No printer: [D] MAME ctronics.cpp:56-73 @ mame0289 — an empty
    // centronics port pulls every input up.
    if (!printerConnected()) return 0x08 | 0x04 | 0x02;
    const bool out = paperOut();
    // [B] Epson FX manual, Table K-1: BUSY "goes HIGH ... 3) When Off-Line",
    // and Table K-2 (OFF-LINE -> ERROR low, BUSY high, no ACKNLG). BUSY is
    // therefore raised by being off line, not only by being busy or out of
    // paper — otherwise a driver following Epson's own note 4 ("transfer
    // only ... when the level of the BUSY signal is LOW") decides an
    // off-line printer is ready, sends the byte and waits forever for an
    // /ACK that never comes. The repo already had it right one file over:
    // `CentronicsPrinter::busyLine` (the Grappler 1981 and the PIC) reads
    // `!connected || busy || paperOut || !online`, so the same
    // `--printer-port N:online=off` gave two different BUSY levels
    // depending on which card was plugged.
    // `docs/audits/parite-grappler-2026-11-01.md`. The Grappler+ 3.1
    // firmware is unaffected: it tests SELECT at $CD8C, never BUSY.
    return static_cast<uint8_t>(((printerBusy() || out || !online()) ? 0x08 : 0x00) |
                                (out ? 0x04 : 0x00) |
                                (online() ? 0x02 : 0x00));
}

void GrapplerCard::spoolByte(uint8_t latched)
{
    // A Step Back replay prints nothing: counted, the byte gives the replay
    // up (printed output is irreversible), and an exact replay never prints
    // one — the original run's printing emptied the ring (HostIoEpoch.h).
    if (pom2::HostReplayMute::active()) { pom2::noteMediaWrite(); return; }
    std::lock_guard<std::mutex> lk(bufferMtx_);
    if (spool_.size() == kMaxSpoolBytes) {
        spool_.pop_front();
        ++spoolBase_;
    }
    spool_.push_back(latched);
    ++spoolTotal_;
    pom2::noteMediaWrite();   // printed output is irreversible: bump at the leaf (see PrinterCoordinator::notePrinted)
}

void GrapplerCard::releasePending()
{
    if (!pendingByte_ || !printerAccepts()) return;
    pendingByte_ = false;
    spoolByte(pendingValue_);
    ackLatch_ = true;     // the /ACK pulse the byte was waiting for
    updateIrq();
    syncHostPrinter(1);   // the byte reaches the mechanism now (MachineTimeDevice.h)
}

void GrapplerCard::setOnline(bool online)
{
    online_.store(online, std::memory_order_relaxed);
    releasePending();
}

void GrapplerCard::setPaperOut(bool out)
{
    paperOut_.store(out, std::memory_order_relaxed);
    releasePending();
}

void GrapplerCard::setPrinterConnected(bool connected)
{
    connected_.store(connected, std::memory_order_relaxed);
    releasePending();
}

void GrapplerCard::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    // [B] Grappler+ manual p. 23 (schematic, page image; U3C, U4C, U1A-U1C),
    // [D] MAME grappler.cpp:547-575, 711-744 @ mame0289:
    //   !(offset & 3)  → latch data + strobe (offsets $0/$4/$8/$C)
    //   A0 set         → select the high 2 KB ROM bank at $C800
    //   A1 set         → disable the ACK IRQ (and release a pending one)
    //   A2 set (¬A1)   → enable the ACK IRQ
    // Not modelled: the 7-clock /STROBE pulse timer (grappler.cpp:795-808 @ mame0289,
    // 839-849 @ mame0289) — the synthetic printer consumes the byte at latch time, so
    // the strobe edge has no observer; and MAME's ack-input gate on
    // clearing the latch (grappler.cpp:558-570 @ mame0289) — with an instant printer
    // /ACK is never held asserted across a data write.
    // The previous decode spooled offset 1 ONLY — on real hardware that's
    // the bank select, so the genuine firmware's `STA $C0n0` printed into
    // the void. The synthetic printer consumes the byte and ACKs
    // instantly, so the ACK latch is re-set on the spot.
    if (!(low4 & 0x03)) {
        {
            // [D] MAME `data_latched` (grappler.cpp:795-808 @ mame0289): S1:1 ON drops
            // bit 7 at the latch.
            const uint8_t latched = dipMsb_ ? v : static_cast<uint8_t>(v & 0x7F);
            if (printerAccepts()) {
                spoolByte(latched);
                // At this emulated instant: the mechanism may raise BUSY, and
                // the firmware's very next status read must see it whatever
                // the host's pacing (MachineTimeDevice.h).
                syncHostPrinter(1);
            } else {
                // Offline, out of paper or no printer: no /ACK. [D] MAME's data
                // write clears the latch (grappler.cpp:558-570 @ mame0289); the byte
                // waits for the printer (setOnline).
                pendingByte_ = true;
                pendingValue_ = latched;
                ackLatch_ = false;
                updateIrq();
            }
        }
        // The printer acknowledges as soon as it has room for the byte —
        // instantly unless the host-side ImageWriter reported a full
        // input buffer (`ackEffective`), in which case the firmware's
        // poll loop spins until it drains.
        if (!pendingByte_) {
            ackLatch_ = true;
            updateIrq();
        }
    }
    if (low4 & 0x01) romBankHigh_ = true;
    if (low4 & 0x02) {
        irqDisable_ = true;
        updateIrq();
    } else if (low4 & 0x04) {
        irqDisable_ = false;
        updateIrq();
    }
}

uint8_t GrapplerCard::slotRomRead(uint8_t low8)
{
    if (romLoaded_) {
        // [B] Grappler+ manual p. 23 (schematic, page image; U2D, U3B, U1D, U7D),
        // [D] MAME grappler.cpp:578-583 @ mame0289: any $CnXX read resets the
        // ROM bank to 0, and while the ACK latch is CLEAR, address bit 6 is
        // forced low for $Cn80-$CnFF fetches — the firmware senses ACK
        // through ROM reads (`m_rom[(!ack && BIT(offset,7)) ? offset&0xBF
        // : offset]`). With the instant-ACK printer the latch is almost
        // always set, but the wiring is kept faithful.
        romBankHigh_ = false;
        const uint8_t idx = (!ackEffective() && (low8 & 0x80))
                                ? static_cast<uint8_t>(low8 & 0xBF)
                                : low8;
        return rom_[idx];
    }
    return stubRom_[low8];
}

uint8_t GrapplerCard::expansionRomRead(uint16_t offset)
{
    // The 4 KB Grappler EPROM appears in the shared $C800-$CFFF window
    // 2 KB at a time; A0 device-select writes choose the high bank and
    // any $CnXX read drops back to the low one ([D] MAME `read_c800`
    // grappler.cpp:123-126 / `set_rom_bank` :160-165 @ mame0289). Stock
    // PR# / status entry points live in the low
    // bank; the graphics-dump code spills into the high one.
    if (!romLoaded_) return 0xFF;
    return rom_[(offset & 0x7FF) | (romBankHigh_ ? 0x800u : 0x000u)];
}

void GrapplerCard::onReset()
{
    // [D] MAME `a2bus_grapplerplus_device_base::reset_from_bus`
    // (grappler.cpp:536-539 @ mame0289) sets only the ACK latch back to its inactive
    // (set) level; `a2bus_grapplerplus_device::device_reset`
    // (grappler.cpp:777-787 @ mame0289) disables the IRQ flip-flop and releases the
    // line. Neither touches the ROM bank — the U2D bank flip-flop is not
    // wired to bus RESET, so a reset mid-graphics-dump leaves the high
    // $C800 bank selected until the next $CnXX fetch drops it (an earlier
    // POM2 revision cleared it here, a silent divergence).
    ackLatch_    = true;
    irqDisable_  = true;
    pendingByte_ = false;   // a reset abandons the strobe no printer took
    updateIrq();
}

void GrapplerCard::slotRomWrite(uint8_t /*low8*/, uint8_t /*v*/)
{
    // [B] Grappler+ manual p. 23 (schematic, page image): /IO SEL alone resets
    // the bank latch U2D, no R/W in the decode, so a write to the $CnXX window
    // (a bus conflict: the EPROM drives too) drops to the low 2 KB as a read
    // does. [D] MAME `write_cnxx` (grappler.cpp:586-591 @ mame0289): the same.
    romBankHigh_ = false;
}

void GrapplerCard::updateIrq()
{
    // [B] Grappler+ manual p. 23 (schematic, page image): the IRQ is no
    // flip-flop but a gate, U3D = ACK latch (U2C) AND NOT the disable latch
    // (U2A, set by A1 or /RST, reset by A2), wired to Q1 (/IRQ) and to
    // status bit 7. POM2 derives the same level.
    // [D] MAME moves an `m_irq` on each edge (grappler.cpp:715-743, 777-787,
    // 811-831 @ mame0289); its value is always `ack_latch && !irq_disable`,
    // so bit 7 and the slot line are identical.
    // A byte still sitting in a full printer buffer hasn't been acked, so
    // it can't raise the interrupt either (`ackEffective`).
    const bool want = ackEffective() && !irqDisable_;
    irqAsserted_ = want;
    // Published against the LINE the bus holds for this card, not against
    // `irqAsserted_`: unplugging releases the line (SlotPeripheral::
    // detachFromBus) but cannot clear this flip-flop, so a card moved from
    // one bus to another — a session reconstruct restores the card on a
    // candidate machine, then moves it to the live one — kept `true` here,
    // the re-derive saw no change, and the IRQ it owed was never raised
    // (session_cards, 2026-11-29). assertIrq is idempotent.
    if (want != slotIrqAsserted()) assertIrq(want);
}

std::vector<uint8_t> GrapplerCard::spoolBytes() const
{
    std::lock_guard<std::mutex> lk(bufferMtx_);
    return {spool_.begin(), spool_.end()};
}

std::string GrapplerCard::spoolText() const
{
    std::lock_guard<std::mutex> lk(bufferMtx_);
    std::string out;
    out.reserve(spool_.size());
    for (uint8_t b : spool_) {
        const uint8_t c = b & 0x7F;
        if (c == 0x0D) out.push_back('\n');
        else if (c == 0x00) continue;
        else                out.push_back(static_cast<char>(c));
    }
    return out;
}

size_t GrapplerCard::drainSpoolFrom(size_t from, std::vector<uint8_t>& out) const
{
    std::lock_guard<std::mutex> lk(bufferMtx_);
    // Absolute cursors survive front eviction; a cursor beyond the new total
    // denotes clearSpool() and resynchronises from the retained front.
    const size_t absolute = (from > spoolTotal_) ? spoolBase_
                                                 : std::max(from, spoolBase_);
    const size_t start = absolute - spoolBase_;
    out.insert(out.end(), spool_.begin() + static_cast<std::ptrdiff_t>(start),
               spool_.end());
    return spoolTotal_;
}

size_t GrapplerCard::bytesWritten() const
{
    std::lock_guard<std::mutex> lk(bufferMtx_);
    return spoolTotal_;
}

void GrapplerCard::clearSpool()
{
    std::lock_guard<std::mutex> lk(bufferMtx_);
    spool_.clear();
    spoolBase_ = 0;
    spoolTotal_ = 0;
}

void GrapplerCard::buildStubRom()
{
    // Fallback ROM used until the user drops a Grappler+ dump in roms/.
    // Mirrors PrinterCard's PR#n trampoline so DOS/BASIC `PR#1` still
    // works; software that fingerprints the Grappler ROM sees an empty
    // card (matches "no Grappler installed" detection paths). Padding
    // is $EA (NOP) so a sloppy probe walking through doesn't hit garbage.
    stubRom_.fill(0xEA);
    // Data port = $C0(8+s)0 — the MAME-faithful data latch offset
    // (!(offset & 3)). The stub used to print through offset 1, which on
    // the real card (and now in deviceSelectWrite) is the ROM bank select.
    const uint8_t dataLo = static_cast<uint8_t>(0x80 + slot_ * 16);

    pom2::SlotRomAsm a(stubRom_, slot_, "GrapplerCard stub");

    a.region("entry", 0x00, 0x05).jmp("prn");   // $Cn00: skip the Pascal sig

    // Pascal 1.1 autodetect + entry table — same shape as PrinterCard.
    a.region("pascalId", 0x05, 0x0D)
     .poke(0x05, 0x38)      // SEC
     .poke(0x07, 0x18)      // CLC
     .poke(0x0B, 0x01)      // Pascal firmware rev
     .poke(0x0C, pom2::kPascalPrinterClass);   // class 1 = printer
    pom2::assemblePascalPrinterEntries(a, dataLo, 0x40, 0x60);

    // PR#n: install CSWL/CSWH, then print the character that came in A —
    // the first one after PR#n arrives here (PrinterCard.cpp says why).
    a.region("prn", 0x20, 0x31)
     .emit({ 0x48, 0xA9 }).byteOf("cout")
     .emit({ 0x85, 0x36, 0xA9, a.pageHi(), 0x85, 0x37, 0x68 })
     .jmp("cout");

    // Output handler: STA $C0(8+s)0 / RTS.
    a.region("cout", 0x31, 0x40)
     .emit({ 0x8D, dataLo, 0xC0, 0x60 });

    romLayoutError_ = !a.finish();
}

void GrapplerCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    out.push_back('G'); out.push_back('P'); out.push_back(1);
    out.push_back(romBankHigh_ ? 1 : 0);
    out.push_back(ackLatch_    ? 1 : 0);
    out.push_back(irqDisable_  ? 1 : 0);
    // Tail (2026-09-29): the byte held for an offline printer. The ACK latch
    // above waits on it, so without it a rewind across a Ctrl-Reset hung the
    // firmware, and a rewind to before the strobe printed a phantom byte.
    out.push_back(pendingByte_ ? 1 : 0);
    out.push_back(pendingValue_);
}

void GrapplerCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    if (len < 6 || data[0] != 'G' || data[1] != 'P' || data[2] != 1) return;
    romBankHigh_ = data[3] != 0;
    ackLatch_    = data[4] != 0;
    irqDisable_  = data[5] != 0;
    if (len >= 8) {
        pendingByte_  = data[6] != 0;
        pendingValue_ = data[7];
    } else {
        pendingByte_ = false;          // older blob: nothing was held
    }
    updateIrq();   // re-derive the slot IRQ line from the restored state
    releasePending();                  // a printer that accepts now takes it
}
