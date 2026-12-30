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

// GrapplerCard — Orange Micro Grappler+ parallel printer interface.
//
// What it adds over the synthetic `PrinterCard`
// ---------------------------------------------
// * A real 4 KB ROM dump (markadev/AppleII-RevEng/Orange-Micro-Grappler+).
//   The first 256 B sit at $CnXX (slot ROM); the 4 KB reaches the shared
//   expansion-ROM window at $C800-$CFFF 2 KB at a time (A0 selects the bank),
//   so Grappler-aware
//   software detects the card via its ROM fingerprint.
// * The $C0(8+s)X register decode. [B] Grappler+ Operator's Manual pp. 11-12,
//   "Custom drivers" (text layer): $C080,Y status / output, $C081,Y ROM bank
//   2, $C082,Y reset interrupt, $C084,Y output + interrupt on ACK, a read of
//   $CNxx bank 1; status b7 interrupt, b6-4 printer type, b3 BUSY, b2 paper
//   empty, b1 select, b0 ACK. [A] (by report) The Rev A board as traced by M. Aikens
//   (markadev/AppleII-RevEng @ c98d14e8, page image) agrees gate by gate.
//   [D] MAME `bus/a2bus/grappler.cpp`, `a2bus_grapplerplus_device`, line
//   ranges in the .cpp; test `grappler_card_smoke`. Data
//   latch + strobe on offsets with
//   `!(offset & 3)` ($0/$4/$8/$C — spooled to the host buffer), A0 selects
//   the high 2 KB ROM bank at $C800, A1/A2 disable/enable the ACK IRQ.
//   Status reads return IRQ|DIP|BUSY|PE|SELECT|ACK — the host printer is
//   on line with paper (PE=0, SELECT=1) unless setOnline / setPaperOut /
//   setPrinterConnected say otherwise, and ACKs instantly *unless* its input
//   buffer is full, which `setPrinterBusy` reports back (the firmware
//   spins on the ACK bit, so that is what throttles a printing guest to
//   the mechanism's real speed). Bytes the
//   Grappler firmware emits for its graphic-dump command (^I G)
//   are captured verbatim into the spool exactly as a real Epson-class
//   printer would have seen them. (An earlier revision spooled offset 1
//   only — on real hardware that's the BANK SELECT, so the genuine
//   firmware's `STA $C0n0` output was silently dropped and its status
//   polls read $FF = busy + paper out.)
// * Catalog key `"grappler"`. Defaults to slot 1 (the DOS / ProDOS
//   printer-scan slot).
//
// ROM-gated
// ---------
// Requires `roms/grappler_plus.bin` (4 KB). Without the dump the card
// still plugs but its slot ROM is a tiny stub — only the PR#n
// trampoline + the always-ready data port work; software that fingerprints
// the Grappler ROM (e.g. AppleWorks's "Printer = Grappler+") sees a
// blank card. Unlike the CFFA, which refuses to plug without its ROM.

#ifndef POM2_GRAPPLER_CARD_H
#define POM2_GRAPPLER_CARD_H

#include "SlotPeripheral.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

class GrapplerCard : public SlotPeripheral
{
public:
    static constexpr int    kDefaultSlot = 1;
    static constexpr size_t kRomBytes    = 0x1000;   // 4 KB EPROM
    static constexpr size_t kMaxSpoolBytes = 4u * 1024u * 1024u;

    explicit GrapplerCard(int slot = kDefaultSlot);

    int getSlot() const { return slot_; }

    /// True when the hand-assembled FALLBACK stub did not fit its layout.
    /// A real Grappler+ dump is copied verbatim and cannot trip this.
    bool romLayoutError() const { return romLayoutError_; }

    // ─── ROM loading ─────────────────────────────────────────────────────
    /// Load the 4 KB Grappler+ ROM dump. Must be exactly 4096 bytes.
    /// Without it the card falls back to a minimal synthetic slot ROM
    /// that supports PR#n but lacks the graphics dump entry points.
    bool loadRom(const std::string& path);
    /// The same dump from memory (a session carries it): exactly 4096 bytes.
    bool installRom(const std::vector<uint8_t>& bytes);
    bool isRomLoaded() const { return romLoaded_; }
    const std::array<uint8_t, kRomBytes>& rom() const { return rom_; }
    const std::string& romSource() const { return romSource_; }
    /// A byte strobed while the printer could not take it (offline, out of
    /// paper, no printer), still waiting for its /ACK. A session refuses to
    /// capture one: delivering it is host output (setOnline).
    bool holdsUnacceptedByte() const { return pendingByte_; }

    // ─── SlotPeripheral overrides ────────────────────────────────────────
    std::string_view name() const override { return "Grappler+ (Orange Micro)"; }
    uint8_t deviceSelectRead (uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;
    uint8_t slotRomRead     (uint8_t low8) override;
    // Side-effect-free view for the debugger (bug hunt 2026-11-18: without
    // it the stepper read $00 here and F8 over a call into this ROM ran away).
    bool peekSlotRom(uint8_t low8, uint8_t& out) const override
    {
        // The byte a fetch would get, without dropping the ROM bank.
        if (!romLoaded_) { out = stubRom_[low8]; return true; }
        out = rom_[(!ackEffective() && (low8 & 0x80)) ? (low8 & 0xBF) : low8];
        return true;
    }
    bool peekExpansionRom(uint16_t offset, uint8_t& out) const override
    {
        if (!romLoaded_) return false;
        out = rom_[(offset & 0x7FF) | (romBankHigh_ ? 0x800u : 0x000u)];
        return true;
    }

    /// $CnXX writes are a bus conflict on the real card but still reset
    /// the ROM bank ([B] manual p. 23, schematic: /IO SEL resets U2D, no R/W).
    void    slotRomWrite    (uint8_t low8, uint8_t v) override;
    uint8_t expansionRomRead(uint16_t offset) override;
    /// Only a card that can actually SERVE the shared /IOSTB window may
    /// latch it ([D] MAME a2bus.h:136 take_c800 + apple2e.cpp:2928 @ mame0289). MAME's
    /// Grappler+ (`grappler.cpp:64 @ mame0289`) always has its ROM region, so `true`
    /// is unconditional there; POM2 supports a ROM-LESS Grappler
    /// (SlotCardFactory's documented "PR#n still works" fallback) whose
    /// `expansionRomRead` answers $FF for the whole of $C800-$CFFF, and
    /// claiming first-one-wins with nothing to serve starved the card that
    /// does have an expansion ROM (bug hunt #9).
    bool takesC800() const override { return romLoaded_; }
    C800Driver c800Driver() const override { return C800Driver::GrapplerPlus; }
    /// The enable latch lets go on ALL of $CFF0-$CFFF, and RESET does not
    /// touch it.
    /// [B] Grappler+ Operator's Manual (Orange Micro, 1983), schematic: the
    ///     latch U2B is set by /IO SEL and reset by U8, an 8-input NAND of
    ///     A4..A10 and /IO STB inverted — A0-A3 are not decoded. /RST goes
    ///     to U2A and U2C only.
    /// [C] The EPROM agrees: $CFF0-$CFFF is filler (00 FF FF 00 …) in both
    ///     banks — sixteen bytes the card cannot serve.
    /// [D] MAME `grappler.cpp` @ mame0289 releases on $CFFF alone.
    bool releasesC800At(uint16_t offset) const override { return offset >= 0x7F0; }
    uint8_t releasingRead(uint16_t) override { return 0xFF; }   // SlotPeripheral.h
    void    onReset() override;

    /// Rewind/snapshot hooks — the ROM bank / ACK latch / IRQ-enable
    /// flip-flops are guest-visible state (a rewound guest mid-print may
    /// expect the other $C800 bank or a pending ACK IRQ). The host-side
    /// spool is deliberately NOT rewound (it is an output log, like the
    /// PrinterCard's).
    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// A replay's check (SlotPeripheral.h): the whole blob — the ROM bank,
    /// the IRQ mask and the ACK latch a program reads back, the byte held
    /// for an offline printer. Each moves on the guest's own accesses, or
    /// when a byte is printed, which empties the rewind ring (CLAUDE.md), so
    /// no replay spans that. The printer's busy and paper lines are the
    /// mechanism's, read live, and are not in it.
    void appendReplayWitness(std::vector<uint8_t>& out) const override
    {
        appendSnapshotState(out);
    }

    // ─── Spool access (shared shape with PrinterCard for UI reuse) ───────
    std::vector<uint8_t> spoolBytes() const;
    std::string          spoolText()  const;
    size_t               bytesWritten() const;
    void                 clearSpool();
    /// Streaming variant used by the host-side ImageWriter — see
    /// `PrinterCard::drainSpoolFrom`.
    size_t drainSpoolFrom(size_t from, std::vector<uint8_t>& out) const;

    // ─── S1 DIP block ([D] MAME INPUT_PORTS_START(grapplerplus),
    //      grappler.cpp:498-512 @ mame0289) ─────────────────────────────────────────
    // Bits 2-0 = printer type, read back at status bits 6-4; the firmware
    // branches on it to pick which dialect of control codes it emits for
    // its graphics dump and its style commands. Bit 3 = "Most Significant
    // Bit": Software Control (pass all 8 bits) or Not Transmitted (mask to
    // 7 bits at the latch, MAME `data_latched`).
    // [B] Grappler+ Operator's Manual Rev. 12/83 p. 2 (page image): types 0 to 6
    // as in the enum below. An older printing (p. 1, page image) has 0, 1, 3 and
    // 4 so, "Centronics 739-1" for 2, and no 5 or 6.
    //
    // MAME defaults to 0 (Epson) because it wires the card to a generic
    // centronics printer. POM2's printer is an Apple ImageWriter II, so
    // the factory default here is `AppleDotMatrix` — an Epson-configured
    // Grappler sends Epson escape codes (`ESC K n1 n2` + binary graphics,
    // `ESC W 1` for double width) that an ImageWriter parses as colour
    // selection and stray characters. Same wrong-DIP garbage you'd get on
    // a real desk.
    // [B] Grappler+ User's Guide p. 3, "Grappler DIP switch settings" (page
    // image of the retyped asimov copy): switches 2/3/4 all OFF (7) are
    // "Letter Quality Printers" and "Transparent Mode". [D] MAME
    // grappler.cpp:508 @ mame0289 calls 7 "invalid". The value is stored as
    // its number, never its name.
    enum class PrinterType : uint8_t {
        Epson = 0, CItoh8510 = 1, StarGemini = 2, Anadex = 3,
        Okidata = 4, AppleDotMatrix = 5, Okidata84 = 6, LetterQuality = 7,
    };
    static const char* printerTypeName(PrinterType t);

    /// The panel lets the user flip these switches while the guest runs,
    /// so `dipType_` crosses threads exactly like `busy_` below: written
    /// by the UI thread (ImageWriter panel → `onCardDipChanged`), read by
    /// the CPU thread in `deviceSelectRead`. Atomic for the same reason.
    void        setPrinterType(PrinterType t)
    {
        dipType_.store(t, std::memory_order_relaxed);
    }
    PrinterType printerType() const
    {
        return dipType_.load(std::memory_order_relaxed);
    }

    /// S1:1 — ON (`on` = false here) drops bit 7 of every byte ([B] Grappler+ manual p. 1, page
    /// image). Unlike the printer type this one is only set at plug time, before the card
    /// reaches the bus, so it needs no synchronisation.
    void setMsbSoftwareControl(bool on) { dipMsb_ = on; }
    bool msbSoftwareControl() const { return dipMsb_; }

    // ─── Printer BUSY input (connector pin 11) ───────────────────────────
    /// [D] MAME grappler.cpp:699-708 @ mame0289 (`read_c0nx` → `busy_in()`) reads
    /// BUSY live off the centronics device; POM2's
    /// printer is host-side, so its mechanism (PrinterMechanism, on the CPU
    /// thread through PrinterCoordinator::setBusyLocked) pushes the line whenever the
    /// ImageWriter's input buffer fills. The Grappler firmware polls the
    /// status port before every byte, so this is what makes a guest that
    /// prints a long job actually wait for the paper to move — exactly
    /// like a real Apple II wired to a real printer.
    /// Written under the machine lock (PrinterMechanism on the CPU thread,
    /// PrinterPortControl's `busy=`), read by the CPU thread.
    ///
    /// [D] MAME raises the ACK IRQ on the printer's asynchronous /ACK edge
    /// (`ack_latch_set`, grappler.cpp:811-819 @ mame0289); POM2's equivalent edge is
    /// BUSY clearing while a byte's ACK is latched, so the line is
    /// re-derived on every transition — an IRQ-mode driver parked in WAI
    /// must wake when the printer drains, not only on its next status
    /// read. The caller (PrinterCoordinator::setBusyLocked, or PrinterPortControl) holds the
    /// machine lock, which is what updateIrq's slot-IRQ wiring expects.
    void setPrinterBusy(bool busy)
    {
        const bool prev = busy_.exchange(busy, std::memory_order_relaxed);
        if (prev != busy) updateIrq();
    }
    bool printerBusy() const { return busy_.load(std::memory_order_relaxed); }

    /// The rest of the printer's side of the cable, as the status byte shows
    /// it ([D] MAME `read_c0nx`, grappler.cpp:699-707 @ mame0289 — raw pin levels, no
    /// inversion): bit 3 BUSY, bit 2 PAPER EMPTY, bit 1 SELECT.
    ///
    ///   setOnline(false)       SELECT low: the printer's ON LINE button is
    ///                          off. [C] grappler_plus.bin checks SELECT before every
    ///                          byte ($CD89) and, low, flashes NOT SELECTED on
    ///                          row 10, beeps three times and waits for SELECT
    ///                          with no timeout ($CDB5-$CDD2).
    ///   setPaperOut(true)      PE and BUSY high, no ACK. SELECT is left to
    ///                          setOnline — whether a printer also drops it
    ///                          on paper-out is the printer's business (Epsons
    ///                          reportedly do not). The firmware never reads PE:
    ///                          with SELECT still high it waits in its ACK
    ///                          loop ($CD90), silently.
    ///   setPrinterConnected(false)
    ///                          no printer on the cable: every input is pulled
    ///                          up (BUSY = PE = SELECT = 1, [D] MAME ctronics.cpp:
    ///                          56-73 @ mame0289) and /ACK never pulses.
    ///
    /// A byte strobed while the printer cannot take it is held, unacknowledged,
    /// and delivered — with its ACK — when the printer is ready again, so a
    /// printer switched off and on mid-job loses nothing. (A real printer
    /// ignores a strobe it cannot take; the firmware would then wait for an
    /// ACK that never comes. POM2 chooses the recoverable reading.)
    void setOnline(bool online);
    void setPaperOut(bool out);
    void setPrinterConnected(bool connected);
    bool online() const { return online_.load(std::memory_order_relaxed); }
    bool paperOut() const { return paperOut_.load(std::memory_order_relaxed); }
    bool printerConnected() const
    {
        return connected_.load(std::memory_order_relaxed);
    }
    /// The status byte's line bits (BUSY | PE | SELECT), as read at $C0n0.
    uint8_t lineBits() const;

    /// The ACK latch as the firmware sees it. `ackLatch_` is [D] MAME's flip-flop
    /// (grappler.cpp:558-566, 610-625 @ mame0289: cleared by a data write, set by
    /// the printer's /ACK pulse); a printer with no room in its buffer simply hasn't pulsed
    /// yet, so a busy printer reads back as "not acknowledged".
    /// CPU-thread side of `setPrinterBusy`.
    bool ackEffective() const { return ackLatch_ && !printerBusy(); }

private:
    int slot_;
    std::array<uint8_t, kRomBytes> rom_{};
    std::array<uint8_t, 256>       stubRom_{};      // used until loadRom
    /// Set by buildStubRom() when a region overran its budget. Only the STUB
    /// is hand-assembled; a real roms/ dump is copied verbatim.
    bool                           romLayoutError_ = false;
    bool romLoaded_ = false;
    std::string romSource_;

    mutable std::mutex   bufferMtx_;
    std::deque<uint8_t> spool_;
    size_t spoolBase_ = 0;
    size_t spoolTotal_ = 0;

    // ─── [D] MAME grappler.cpp:479-480, 664-667 @ mame0289: register state ─
    bool romBankHigh_ = false;  // A0 write sets; any $CnXX read clears
    bool ackLatch_    = true;   // reset = 1 (MAME m_ack_latch); instant ACK
    bool irqDisable_  = true;   // A1 disables / A2 enables the ACK IRQ
    bool irqAsserted_ = false;
    std::atomic<bool> busy_{false};   // printer BUSY input (see setPrinterBusy)
    std::atomic<bool> online_{true};      // SELECT (see setOnline)
    std::atomic<bool> paperOut_{false};   // PE
    std::atomic<bool> connected_{true};   // a printer on the cable at all
    /// The byte strobed while the printer could not take it (see setOnline).
    bool    pendingByte_ = false;
    uint8_t pendingValue_ = 0;
    /// Can the printer take a byte right now (ignoring BUSY, which only
    /// delays the ACK)?
    bool printerAccepts() const
    {
        return connected_.load(std::memory_order_relaxed) &&
               online_.load(std::memory_order_relaxed) &&
               !paperOut_.load(std::memory_order_relaxed);
    }
    void spoolByte(uint8_t latched);
    /// Deliver a held byte if the printer is ready again.
    void releasePending();
    std::atomic<PrinterType> dipType_{PrinterType::AppleDotMatrix};  // S1:4,3,2
    bool        dipMsb_  = true;                          // S1:1

    void updateIrq();

    void buildStubRom();
};

#endif // POM2_GRAPPLER_CARD_H
