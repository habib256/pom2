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

// PrinterCoordinator owns the host printer cable policy. SlotBus owns every
// interface card; this class resolves them under the machine lock, copies the
// values a frame needs and drains exactly one source according to the physical
// priority. No SlotBus-owned pointer escapes a call.

#ifndef POM2_PRINTER_COORDINATOR_H
#define POM2_PRINTER_COORDINATOR_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class EmulationController;
class SlotBus;

namespace pom2 {

class Settings;
class ImageWriter;
class PrinterMechanism;

class PrinterCoordinator
{
public:
    PrinterCoordinator();
    ~PrinterCoordinator();
    PrinterCoordinator(const PrinterCoordinator&) = delete;
    PrinterCoordinator& operator=(const PrinterCoordinator&) = delete;

    /// The printer at the far end of the cable, on the MACHINE's time
    /// (PrinterMechanism.h): made here and hung on `controller`, which then
    /// advances it from the CPU thread. Everything that touches `printer`
    /// afterwards holds `mechanism()->lock()`. `detachPrinter` unhangs it
    /// (the object stays, for the UI's last reads); the destructor does too.
    void attachPrinter(ImageWriter& printer, EmulationController& controller);
    void detachPrinter();
    PrinterMechanism* mechanism() const { return mechanism_.get(); }

    enum class SourceKind : std::uint8_t {
        None,
        PrinterCard,
        Grappler,
        FujiNet,
        SuperSerial,
        /// Any card whose printer is a CentronicsPrinter: the Apple Parallel
        /// Interface, the 1981 Grappler.
        Parallel,
        /// A CCS 7710 (6850 serial): what it sends is the printer's input,
        /// as the SoftCard II CP/M uses a type 3 card in slot 1.
        Serial6850,
    };

    struct PrinterPanelSnapshot {
        bool plugged = false;
        int slot = -1;
        std::size_t bytesWritten = 0;
        bool spoolTruncated = false;
        std::string spoolText;
    };

    struct HostSnapshot {
        SourceKind source = SourceKind::None;
        int sourceSlot = -1;
        std::vector<std::string> ignoredSources;

        bool grapplerPlugged = false;
        int grapplerSlot = -1;
        bool grapplerRomLoaded = false;
        bool grapplerBusy = false;
        int grapplerPrinterType = -1;
        bool grapplerMsbSoftwareControl = false;

        bool printerCardPlugged() const noexcept
        {
            return source == SourceKind::PrinterCard || printerCardSlot >= 0;
        }

        int printerCardSlot = -1;
    };

    struct FeedBatch {
        SourceKind source = SourceKind::None;
        int sourceSlot = -1;
        std::vector<std::uint8_t> bytes;
        /// Bit 7 reaches the printer, and the card's firmware clears it in text
        /// unless asked: the two Grapplers with their ROM. See drainLocked.
        bool eighthBit = false;

        bool haveSource() const noexcept { return source != SourceKind::None; }
    };

    struct BusyUpdate {
        bool grapplerPlugged = false;
        bool changed = false;
    };

    /// UI thread only: it keeps the panel's copy of the spool between calls
    /// (panelCache_), so the machine lock is held for the bytes that arrived
    /// since the last frame and not for the whole spool.
    PrinterPanelSnapshot capturePrinterPanel(
        EmulationController& controller) const;
    bool clearPrinterPanelSpool(EmulationController& controller, int slot);

    HostSnapshot captureHost(EmulationController& controller) const;
    FeedBatch drainImageWriter(EmulationController& controller);

    bool setGrapplerPrinterType(EmulationController& controller, int value);
    /// Host back-pressure onto the parallel cable: the Grappler+'s BUSY, and
    /// the Parallel source's CentronicsPrinter (PIC, 1981 Grappler) on edges.
    BusyUpdate setGrapplerBusy(EmulationController& controller, bool busy);
    /// The two above with the machine lock ALREADY held by the caller — the
    /// printer's mechanism, which runs on the CPU thread inside a slice or a
    /// card's strobe (PrinterMechanism.h). Same state, same rules: every
    /// caller holds `stateMutex`, which is what serialises them.
    /// `justSpooled`: bytes the access being served just put in the spool.
    /// The first drain of a new source adopts what it held BEFORE them as old
    /// backlog (never reprinted, as at a cable handover) and prints them —
    /// so whether that first drain comes at the strobe or earlier, at a
    /// slice's end, the paper and the BUSY it drives are the same
    /// (`pacing_invisible`'s adversarial cuts, 2026-11-30).
    FeedBatch drainLocked(SlotBus& bus, int justSpooled = 0);
    BusyUpdate setBusyLocked(SlotBus& bus, bool busy);
    /// The serial cable's way back (ImageWriterSerialLink.h): the Super
    /// Serial Card / //c port at `slot` gets the printer's DTR (on edges)
    /// and the characters in `toHost`; `slot` < 1 means no serial source,
    /// and a card that stopped being the source is released (DTR ready).
    /// Machine lock held, as for the two above.
    void serialLinkLocked(SlotBus& bus, int slot, bool dtr,
                          const std::vector<std::uint8_t>& toHost);
    void persistGrappler(Settings& settings,
                         EmulationController& controller) const;

    /// Slot rebuilds can reuse an allocator address for a replacement card.
    /// Explicitly invalidate the handover identity before SlotBus::clear().
    void resetFeedCursor() noexcept;

private:
    struct SourceIdentity {
        SourceKind kind = SourceKind::None;
        std::uintptr_t address = 0;

        bool operator==(const SourceIdentity& rhs) const noexcept
        {
            return kind == rhs.kind && address == rhs.address;
        }
        bool operator!=(const SourceIdentity& rhs) const noexcept
        {
            return !(*this == rhs);
        }
    };

    void prepareDrain(SourceIdentity identity, std::size_t total, std::size_t fresh = 0);
    /// Declare the batch irreversible so the rewind ring drops its history
    /// (see the .cpp for why a cursor reset would be the wrong fix).
    static void notePrinted(const FeedBatch& batch);

    std::unique_ptr<PrinterMechanism> mechanism_;
    EmulationController* mechanismHost_ = nullptr;
    SourceIdentity source_;
    std::size_t consumed_ = 0;
    /// setGrapplerBusy's hold on a Centronics (Parallel-source) printer: which
    /// one, and the BUSY value it last drove there.
    std::uintptr_t busyTarget_ = 0;
    bool           busyDriven_ = false;
    std::uintptr_t grapplerTarget_ = 0;       // the same pair for a Grappler+
    bool           grapplerDriven_ = false;
    std::uintptr_t serialTarget_ = 0;         // serialLinkLocked's card…
    int            serialSlot_ = -1;          // …where it was…
    bool           serialDtrDriven_ = true;   // …and the DTR it last got

private:
    /// The Printer panel's own copy of the synthetic card's spool: the raw
    /// bytes still retained, and their text form. Rebuilding the text from
    /// the card every frame converted up to 4 MiB under `stateMutex`, 60
    /// times a second, for as long as the panel was open (bug hunt
    /// 2026-11-18).
    struct PanelCache {
        std::uint64_t epoch = 0;
        std::size_t base = 0;            // absolute index of raw.front()
        std::vector<std::uint8_t> raw;
        std::string text;
    };
    mutable PanelCache panelCache_;
};

} // namespace pom2

#endif // POM2_PRINTER_COORDINATOR_H
