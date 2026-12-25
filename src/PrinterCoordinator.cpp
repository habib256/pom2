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

#include "PrinterCoordinator.h"

#include "CentronicsPrinter.h"
#include "Ccs7710Card.h"

#include "Block512Backing.h"   // pom2::noteMediaWrite

#include "EmulationController.h"
#include "FujiNetCard.h"
#include "GrapplerCard.h"
#include "GrapplerClassicCard.h"
#include "PrinterCard.h"
#include "PrinterFeedCursor.h"
#include "PrinterMechanism.h"
#include "Settings.h"
#include "SlotBus.h"
#include "SuperSerialCard.h"

#include <algorithm>
#include <utility>

namespace pom2 {
namespace {

template <typename Card>
Card* findFirst(SlotBus& bus)
{
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        if (auto* card = dynamic_cast<Card*>(bus.peripheral(slot)))
            return card;
    }
    return nullptr;
}

std::string sourceName(PrinterCoordinator::SourceKind kind, int slot)
{
    switch (kind) {
        case PrinterCoordinator::SourceKind::PrinterCard:
            return "Printer card slot " + std::to_string(slot);
        case PrinterCoordinator::SourceKind::Grappler:
            return "Grappler+ slot " + std::to_string(slot);
        case PrinterCoordinator::SourceKind::FujiNet:
            return "FujiNet printer slot " + std::to_string(slot);
        case PrinterCoordinator::SourceKind::SuperSerial:
            return "Super Serial slot " + std::to_string(slot);
        case PrinterCoordinator::SourceKind::Parallel:
            return "Parallel card slot " + std::to_string(slot);
        case PrinterCoordinator::SourceKind::Serial6850:
            return "CCS 7710 serial slot " + std::to_string(slot);
        case PrinterCoordinator::SourceKind::None:
            break;
    }
    return {};
}

} // namespace

PrinterCoordinator::PrinterPanelSnapshot
PrinterCoordinator::capturePrinterPanel(EmulationController& controller) const
{
    PrinterPanelSnapshot snapshot;
    PanelCache& cache = panelCache_;
    PrinterCard::SpoolWindow window;
    std::vector<std::uint8_t> fresh;
    std::uint64_t seenEpoch = 0;
    {
        // Under the lock: the bytes that arrived since the last call, and
        // nothing else. An epoch is unique per card and per clear, so it is
        // read first and a stale cache asks for everything.
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        const auto* card = findFirst<PrinterCard>(bus);
        if (!card) { cache = {}; return snapshot; }
        snapshot.plugged = true;
        snapshot.slot = card->getSlot();
        seenEpoch = card->spoolEpoch();
        const std::size_t from = seenEpoch == cache.epoch ? cache.base + cache.raw.size() : 0;
        window = card->drainSpoolWindow(from, fresh);
    }
    // Unlocked: bring the copy up to date and convert only what is new.
    const auto appendText = [&cache](const std::uint8_t* p, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint8_t c = p[i] & 0x7F;        // as PrinterCard::spoolText
            if (c == 0x0D) cache.text.push_back('\n');
            else if (c != 0x00) cache.text.push_back(static_cast<char>(c));
        }
    };
    if (window.epoch != cache.epoch) {
        cache.epoch = window.epoch;
        cache.base = window.base;
        cache.raw.clear();
        cache.text.clear();
    }
    cache.raw.insert(cache.raw.end(), fresh.begin(), fresh.end());
    if (window.base > cache.base) {
        // The card dropped its oldest bytes (spool full): so does the copy,
        // and the text is rebuilt — dropped NULs make its offsets its own.
        const std::size_t gone = std::min(window.base - cache.base, cache.raw.size());
        cache.raw.erase(cache.raw.begin(), cache.raw.begin() + static_cast<std::ptrdiff_t>(gone));
        cache.base = window.base;
        cache.text.clear();
        appendText(cache.raw.data(), cache.raw.size());
    } else {
        appendText(fresh.data(), fresh.size());
    }
    snapshot.bytesWritten = window.total;
    snapshot.spoolTruncated = window.base != 0;
    snapshot.spoolText = cache.text;
    return snapshot;
}

bool PrinterCoordinator::clearPrinterPanelSpool(
    EmulationController& controller, int slot)
{
    auto state = controller.lockState();
    auto& bus = state.memory().slotBus();
    auto* card = dynamic_cast<PrinterCard*>(bus.peripheral(slot));
    if (!card) return false;
    card->clearSpool();
    // Rewind the drain cursor HERE, under the same lock, rather than leave
    // prepareDrain to infer the clear from a shorter spool next frame: a
    // guest that spooled at least `consumed_` new bytes in between hid the
    // clear, and the first `consumed_` bytes of the next printout were
    // skipped (bug hunt 2026-10-23).
    if (source_.address == reinterpret_cast<std::uintptr_t>(card)) consumed_ = 0;
    return true;
}

PrinterCoordinator::HostSnapshot
PrinterCoordinator::captureHost(EmulationController& controller) const
{
    HostSnapshot snapshot;
    auto state = controller.lockState();
    auto& bus = state.memory().slotBus();

    auto* printer = findFirst<PrinterCard>(bus);
    auto* grappler = findFirst<GrapplerCard>(bus);
    FujiNetCard* fujiNet = nullptr;
    int parallelSlot = -1;
    int serial6850Slot = -1;
    std::vector<SuperSerialCard*> serialTaps;
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        auto* peripheral = bus.peripheral(slot);
        if (parallelSlot < 0 && peripheral && peripheral->centronicsPrinter())
            parallelSlot = slot;
        if (serial6850Slot < 0 && dynamic_cast<Ccs7710Card*>(peripheral))
            serial6850Slot = slot;
        if (!fujiNet) {
            if (auto* card = dynamic_cast<FujiNetCard*>(peripheral);
                card && card->hasPrinterUnit()) {
                fujiNet = card;
            }
        }
        if (auto* card = dynamic_cast<SuperSerialCard*>(peripheral);
            card && card->printerTap()) {
            serialTaps.push_back(card);
        }
    }

    if (printer) {
        snapshot.printerCardSlot = printer->getSlot();
        snapshot.source = SourceKind::PrinterCard;
        snapshot.sourceSlot = printer->getSlot();
    } else if (grappler) {
        snapshot.source = SourceKind::Grappler;
        snapshot.sourceSlot = grappler->getSlot();
    } else if (parallelSlot > 0) {
        snapshot.source = SourceKind::Parallel;
        snapshot.sourceSlot = parallelSlot;
    } else if (fujiNet) {
        snapshot.source = SourceKind::FujiNet;
        snapshot.sourceSlot = fujiNet->getSlot();
    } else if (serial6850Slot > 0) {
        snapshot.source = SourceKind::Serial6850;
        snapshot.sourceSlot = serial6850Slot;
    } else if (!serialTaps.empty()) {
        snapshot.source = SourceKind::SuperSerial;
        snapshot.sourceSlot = serialTaps.front()->getSlot();
    }

    if (grappler) {
        snapshot.grapplerPlugged = true;
        snapshot.grapplerSlot = grappler->getSlot();
        snapshot.grapplerRomLoaded = grappler->isRomLoaded();
        snapshot.grapplerBusy = grappler->printerBusy();
        snapshot.grapplerPrinterType =
            static_cast<int>(grappler->printerType());
        snapshot.grapplerMsbSoftwareControl =
            grappler->msbSoftwareControl();
    }

    auto ignore = [&](SourceKind kind, int slot) {
        if (kind != snapshot.source || slot != snapshot.sourceSlot)
            snapshot.ignoredSources.push_back(sourceName(kind, slot));
    };
    if (printer) ignore(SourceKind::PrinterCard, printer->getSlot());
    if (grappler) ignore(SourceKind::Grappler, grappler->getSlot());
    if (parallelSlot > 0) ignore(SourceKind::Parallel, parallelSlot);
    if (fujiNet) ignore(SourceKind::FujiNet, fujiNet->getSlot());
    if (serial6850Slot > 0) ignore(SourceKind::Serial6850, serial6850Slot);
    for (auto* card : serialTaps)
        ignore(SourceKind::SuperSerial, card->getSlot());

    return snapshot;
}

// Paper is irreversible output. Bump the rewind ring's "effects that cannot
// be undone" epoch whenever bytes actually reach the ImageWriter, so the ring
// clears and a later scrub can never span a print.
//
// Resetting `consumed_` on a restore — the other candidate fix — would be
// exactly backwards here: the card spools are deliberately NOT rewound (they
// are append-only output logs; see GrapplerCard.h), so a cursor reset would
// REPRINT the whole spool rather than avoid a duplicate. What the cursor
// cannot defend against is the guest replaying the print after a rewind and
// appending the same bytes a second time; only refusing to rewind across the
// print does, and that is what this is.
//
// The coordinator is the single funnel where bytes stop being a card's buffer
// and start being paper. It is no longer the only bump, though: the spool
// appends bump too (CentronicsPrinter, GrapplerCard, PrinterCard, the SSC tap,
// FujiNet), because between the guest's write and the next UI-frame drain a
// held F6 began its scrub with the epoch unchanged, rewound past the bytes,
// and the drain then printed them while the guest sent them again (bug hunt
// 2026-10-27). This one stays as the belt to those braces.
void PrinterCoordinator::notePrinted(const FeedBatch& batch)
{
    if (!batch.bytes.empty()) pom2::noteMediaWrite();
}

void PrinterCoordinator::prepareDrain(SourceIdentity identity,
                                      std::size_t total, std::size_t fresh)
{
    // Cable handover adopts, never reprints backlog — except the bytes the
    // access being served just spooled (drainLocked's justSpooled); a spool
    // the panel cleared starts again at 0. The rule is PrinterFeedCursor.h's.
    consumed_ = printerFeedCursorOf(source_, consumed_, identity, total, fresh);
}

PrinterCoordinator::PrinterCoordinator() = default;

PrinterCoordinator::~PrinterCoordinator()
{
    detachPrinter();
}

void PrinterCoordinator::attachPrinter(ImageWriter& printer, EmulationController& controller)
{
    detachPrinter();
    mechanism_ = std::make_unique<PrinterMechanism>(printer, *this);
    mechanismHost_ = &controller;
    controller.setMachineTimeDevice(mechanism_.get());
}

void PrinterCoordinator::detachPrinter()
{
    if (mechanismHost_) mechanismHost_->setMachineTimeDevice(nullptr);
    mechanismHost_ = nullptr;
}

PrinterCoordinator::FeedBatch
PrinterCoordinator::drainImageWriter(EmulationController& controller)
{
    auto state = controller.lockState();
    return drainLocked(state.memory().slotBus());
}

PrinterCoordinator::FeedBatch PrinterCoordinator::drainLocked(SlotBus& bus, int justSpooled)
{
    // Which cards let an Epson see bit 7 (FeedBatch::eighthBit). Applesoft sets it
    // on every character, so a card that passed it raw would print italics.
    //  - Grappler+, Grappler 1981: [C] $CDA2 / $CBEB clear it, unless the program
    //    sent CTRL-I H. [B] 1981 manual pp. 3-5: "Eighth Bit = Off" after PR#n.
    //    POM2's own stand-in ROM does not clear it, hence the ROM test.
    //  - Apple Parallel Interface Card: [B] its manual p. 7, Table 1-4 (page
    //    image): on an MX-80 the wire of bit 7 "may require grounding".
    //  - Epson's APL card: [B] its manual p. 9 (page image), jumper P4 grounds D8.
    //  - [F] a serial card or FujiNet into an Epson: kept masked. Settled by the
    //    manual of Epson's serial board as set for an Apple II.
    FeedBatch batch;
    const std::size_t fresh = justSpooled > 0 ? static_cast<std::size_t>(justSpooled) : 0;

    if (auto* card = findFirst<PrinterCard>(bus)) {
        batch.source = SourceKind::PrinterCard;
        batch.sourceSlot = card->getSlot();
        prepareDrain({batch.source, reinterpret_cast<std::uintptr_t>(card)},
                     card->bytesWritten(), fresh);
        consumed_ = card->drainSpoolFrom(consumed_, batch.bytes);
        notePrinted(batch);
        return batch;
    }
    if (auto* card = findFirst<GrapplerCard>(bus)) {
        batch.source = SourceKind::Grappler;
        batch.sourceSlot = card->getSlot();
        batch.eighthBit = card->isRomLoaded();
        prepareDrain({batch.source, reinterpret_cast<std::uintptr_t>(card)},
                     card->bytesWritten(), fresh);
        consumed_ = card->drainSpoolFrom(consumed_, batch.bytes);
        notePrinted(batch);
        return batch;
    }
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        auto* peripheral = bus.peripheral(slot);
        auto* printer = peripheral ? peripheral->centronicsPrinter() : nullptr;
        if (!printer) continue;
        batch.source = SourceKind::Parallel;
        batch.sourceSlot = slot;
        const auto* classic = dynamic_cast<const GrapplerClassicCard*>(peripheral);
        batch.eighthBit = classic && classic->romLoaded();
        prepareDrain({batch.source, reinterpret_cast<std::uintptr_t>(printer)},
                     printer->bytesWritten(), fresh);
        consumed_ = printer->drainSpoolFrom(consumed_, batch.bytes);
        notePrinted(batch);
        return batch;
    }
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        auto* card = dynamic_cast<FujiNetCard*>(bus.peripheral(slot));
        if (!card || !card->hasPrinterUnit()) continue;
        batch.source = SourceKind::FujiNet;
        batch.sourceSlot = slot;
        prepareDrain({batch.source, reinterpret_cast<std::uintptr_t>(card)},
                     card->bytesWritten(), fresh);
        consumed_ = card->drainSpoolFrom(consumed_, batch.bytes);
        notePrinted(batch);
        return batch;
    }
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        auto* card = dynamic_cast<Ccs7710Card*>(bus.peripheral(slot));
        if (!card) continue;
        batch.source = SourceKind::Serial6850;
        batch.sourceSlot = slot;
        prepareDrain({batch.source, reinterpret_cast<std::uintptr_t>(card)},
                     card->bytesWritten(), fresh);
        consumed_ = card->drainSpoolFrom(consumed_, batch.bytes);
        notePrinted(batch);
        return batch;
    }
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        auto* card = dynamic_cast<SuperSerialCard*>(bus.peripheral(slot));
        if (!card || !card->printerTap()) continue;
        batch.source = SourceKind::SuperSerial;
        batch.sourceSlot = slot;
        prepareDrain({batch.source, reinterpret_cast<std::uintptr_t>(card)},
                     card->printerSpoolBytes(), fresh);
        consumed_ = card->drainPrinterSpoolFrom(consumed_, batch.bytes);
        notePrinted(batch);
        return batch;
    }

    source_ = {};
    consumed_ = 0;
    return batch;
}

bool PrinterCoordinator::setGrapplerPrinterType(
    EmulationController& controller, int value)
{
    if (value < 0 || value > 7) return false;
    auto state = controller.lockState();
    auto& bus = state.memory().slotBus();
    auto* card = findFirst<GrapplerCard>(bus);
    if (!card) return false;
    card->setPrinterType(static_cast<GrapplerCard::PrinterType>(value));
    return true;
}

PrinterCoordinator::BusyUpdate PrinterCoordinator::setGrapplerBusy(
    EmulationController& controller, bool busy)
{
    auto state = controller.lockState();
    return setBusyLocked(state.memory().slotBus(), busy);
}

PrinterCoordinator::BusyUpdate PrinterCoordinator::setBusyLocked(SlotBus& bus, bool busy)
{
    BusyUpdate result;

    // The Apple Parallel Interface and the 1981 Grappler model BUSY on their
    // CentronicsPrinter, and only the Grappler+ used to hear this: those two
    // never waited on the ImageWriter, their jobs queued without bound, and
    // past kHardBacklog the printer dropped input (bug hunt 2026-09-29).
    // Driven on EDGES of this value only, so a BUSY the user set by hand
    // through PrinterPortControl is not cleared on every frame.
    CentronicsPrinter* parallel = nullptr;
    if (!findFirst<PrinterCard>(bus) && !findFirst<GrapplerCard>(bus)) {
        for (int slot = 1; slot < SlotBus::kSlotCount && !parallel; ++slot) {
            auto* peripheral = bus.peripheral(slot);
            parallel = peripheral ? peripheral->centronicsPrinter() : nullptr;
        }
    }
    const auto target = reinterpret_cast<std::uintptr_t>(parallel);
    if (target != busyTarget_) {
        busyTarget_ = target;
        busyDriven_ = false;           // a new printer starts not held by us
    }
    if (parallel && busy != busyDriven_) {
        parallel->setBusy(busy);
        busyDriven_ = busy;
    }

    auto* card = findFirst<GrapplerCard>(bus);
    if (!card) {                       // unplugged: forget its address
        grapplerTarget_ = 0;
        grapplerDriven_ = false;
        return result;
    }
    result.grapplerPlugged = true;
    // Edges of this value only, as above: written by level, a BUSY set by
    // hand (`--printer-port 1:busy=on`, POST /printer-port) lasted one frame
    // on the one card that had no such guard (bug hunt 2026-11-18).
    const auto grappler = reinterpret_cast<std::uintptr_t>(card);
    if (grappler != grapplerTarget_) {
        grapplerTarget_ = grappler;
        grapplerDriven_ = false;       // a fresh card comes up not busy
    }
    result.changed = busy != grapplerDriven_;
    if (result.changed) {
        card->setPrinterBusy(busy);
        grapplerDriven_ = busy;
    }
    return result;
}

void PrinterCoordinator::persistGrappler(
    Settings& settings, EmulationController& controller) const
{
    const auto snapshot = captureHost(controller);
    if (!snapshot.grapplerPlugged) return;
    settings.setInt("grappler_printer_type", snapshot.grapplerPrinterType);
    settings.setBool("grappler_msb_software",
                     snapshot.grapplerMsbSoftwareControl);
}

void PrinterCoordinator::resetFeedCursor() noexcept
{
    source_ = {};
    consumed_ = 0;
    serialTarget_ = 0;       // an address the rebuild may hand to a new card
    serialSlot_ = -1;
    serialDtrDriven_ = true;
    // The BUSY edge targets too: a card at a freed address must get BUSY.
    busyTarget_ = grapplerTarget_ = 0;
    busyDriven_ = grapplerDriven_ = false;
}

void PrinterCoordinator::serialLinkLocked(SlotBus& bus, int slot, bool dtr,
                                          const std::vector<std::uint8_t>& toHost)
{
    SuperSerialCard* card = nullptr;
    if (slot > 0 && slot < SlotBus::kSlotCount)
        card = dynamic_cast<SuperSerialCard*>(bus.peripheral(slot));
    const auto id = reinterpret_cast<std::uintptr_t>(card);
    if (id != serialTarget_) {
        // The cable left that card: its lines go back to idle, if it is
        // still the card it was (an unplugged one's address means nothing).
        if (serialTarget_ != 0 && serialSlot_ > 0 && serialSlot_ < SlotBus::kSlotCount) {
            auto* old = dynamic_cast<SuperSerialCard*>(bus.peripheral(serialSlot_));
            if (old && reinterpret_cast<std::uintptr_t>(old) == serialTarget_)
                old->setPrinterDtr(true);
        }
        serialTarget_ = id;
        serialSlot_ = slot;
        serialDtrDriven_ = true;
    }
    if (!card) return;
    if (dtr != serialDtrDriven_) {
        card->setPrinterDtr(dtr);
        serialDtrDriven_ = dtr;
    }
    if (!toHost.empty()) card->queuePrinterReply(toHost.data(), toHost.size());
}

} // namespace pom2
