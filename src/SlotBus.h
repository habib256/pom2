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

// SlotBus — Apple II expansion bus dispatcher. Owns up to 8 SlotPeripheral
// instances (slots 0-7) and decodes the $C080-$CFFF address space:
//
//   $C080-$C0FF   16-byte device-select per slot (slot N = $C080+N*16).
//   $C100-$C7FF   256-byte slot ROM (slots 1-7). An access by a slot whose
//                 card TAKES $C800 (SlotPeripheral::takesC800) also claims
//                 the shared expansion window below.
//   $C800-$CFFE   2 KB expansion ROM, routed to the selected card(s).
//   $CFFF         Special "disable expansion ROM" switch — read or write
//                 releases the claim, so the next $CnXX can take it. The
//                 owner may let go on more than that one address
//                 (SlotPeripheral::releasesC800At): the Super Serial Card
//                 does on all of $CFxx, as its manual says.
//
// **Two of the five cards measured together are both kept; other pairs keep the
// first claimant.**
// [D] MAME `apple2e.cpp:2921-2938` @ mame0289 (`read_slot_rom`) / `:2940-2975`
// (`write_slot_rom`) claim only under `m_slotdevice[slotnum] != nullptr &&
// m_cnxx_slot == CNXX_UNCLAIMED && take_c800()`, and `c800_r` (`:3088-3106`)
// releases at offset $7FF. First-one-wins is a deterministic model.
// [B] Apple II Miscellaneous TN #3 (Nov 1988, Developer CD vol. 2,
// Sep 1989, p. 385) describes a real conflict: the Super Serial Card's
// Pascal entry points can leave another card (e.g. UniDisk 3.5 controller)
// driving $C800 because they skip the $CFFF release. Neither wins that case.
// [C] SSC 341-0065-A, BASIC path at $Cn1B (file offset $71B): STA $CFFF.
// [A] By report, @retro-mike's II+ (MAME PR #15619, INTC8ROM_2p photo,
// mem-15619-7.jpg): SSC in slot 1 and Liron in slot 5 read 20 9B and
// 20 EE separately, 20 8A together in either order. The latter matches
// a bitwise AND for this pair. The nine other pairs show one card's bytes,
// the same in either order: SSC or Liron over Grappler+ over Grappler over
// Videoterm (two bytes, one II+). While the winner lets go, the other answers
// ([F]: separate latches, not on the photo).
// [F] The AND over the rest of the overlapping ROM is an inference.
// Dump both ROMs singly and together on the same board to check it.
//
// **Empty slots read the FLOATING BUS, not $FF.** [D] Every MAME READ
// handler — `read_slot_rom` (`:2937`), `c800_r` (`:3105`), `c080_r`
// (`:2833-2870`, return at `:2869`) @ mame0289 — ends in
// `return read_floatingbus();`. Install the source with `setFloatingBusSource`
// (Memory does, at construction); without one the bus falls back to $FF.
//
// All entry points are called from the CPU thread under
// EmulationController's stateMutex. Plug/unplug/reset must run under the
// same lock so the dispatcher's internal state never races with a CPU
// fetch in flight.

#ifndef POM2_SLOT_BUS_H
#define POM2_SLOT_BUS_H

#include "SlotPeripheral.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace pom2 { class Z80Observer; }

class SlotBus
{
public:
    static constexpr int kSlotCount = 8;

    /// IRQ routing sink. Installed by Memory at `setCpu()` time; the
    /// closure forwards `(slot, asserted)` to `M6502::setIrqLine(slot,
    /// asserted)`. SlotBus stays decoupled from the CPU type — anyone
    /// (e.g. headless tests) can install their own sink. Set to a no-op
    /// or empty function to disconnect.
    using IrqRouter = std::function<void(int slot, bool asserted)>;

    /// NMI routing sink: called once per FALLING EDGE of the wire-OR'd /NMI
    /// line (pin 29). Memory installs a closure calling `M6502::setNMI()`.
    using NmiRouter = std::function<void(int cyclesAgo)>;

    /// Open-bus source for unclaimed reads. Memory installs a closure
    /// returning `Memory::floatingBus()`; tests may leave it unset, in
    /// which case `openBus()` answers $FF (the pre-2026-09-07 constant).
    /// Called only on the SLOW $Cxxx dispatch paths.
    using FloatingBusFn = std::function<uint8_t()>;
    void setFloatingBusSource(FloatingBusFn fn) { floatingBus_ = std::move(fn); }

    /// Watch every card Z80, present and future (the OS-call trace). Null
    /// detaches.
    void setZ80Observer(pom2::Z80Observer* o);
    /// Hang a card-trace sink on every card, and on any plugged later
    /// (CardTraceSink.h); null takes it off.
    void setCardTrace(pom2::CardTraceSink* sink);

    SlotBus() = default;
    /// Deliberately does NOT call onUnplug(), unlike unplug() and clear().
    /// The bus is a member of Memory, and its owners (EmulationController,
    /// Pom2Core) declare Memory BEFORE the M6502, so the CPU is already gone
    /// when this runs: TranswarpCard::onUnplug would call
    /// setCmosSubstitute() on it, Saturn / Premium SoftCard would write into
    /// a Memory being destroyed. Nothing an onUnplug() does outlives the
    /// machine; a card's media commit lives in its destructor (CLAUDE.md).
    /// Checked 2026-11-07 against the bug hunt's "the one teardown path that
    /// skips onUnplug()".
    ~SlotBus() = default;

    SlotBus(const SlotBus&) = delete;
    SlotBus& operator=(const SlotBus&) = delete;

    /// Insert a card into `slot` (0-7). Replaces and unplugs whatever was
    /// there. Calls `onPlug()` on the new card. Pass `nullptr` to clear
    /// (equivalent to `unplug`).
    void plug(int slot, std::unique_ptr<SlotPeripheral> card);

    /// Remove the card from `slot`, calling `onUnplug()` first. Returns
    /// the unique_ptr so the caller can hold on to it if needed (most
    /// callers just discard it). If the unplugged slot was driving the
    /// expansion ROM, the active expansion slot is cleared.
    std::unique_ptr<SlotPeripheral> unplug(int slot);

    /// Non-owning peek — useful for the UI to display "what's plugged".
    SlotPeripheral* peripheral(int slot) const {
        return (slot >= 0 && slot < kSlotCount) ? slots[slot].get() : nullptr;
    }
    bool isPlugged(int slot) const {
        return slot >= 0 && slot < kSlotCount && slots[slot] != nullptr;
    }

    // ─── Per-slot access log ────────────────────────────────────────────
    /// One bus access the CPU made to a slot: its $C0nX device-select
    /// registers, its $CnXX ROM page, or the $C800-$CFFF window while that
    /// slot owns it (a $CFFF release is logged against the owner it
    /// releases). `value` is what the card returned on a read, what the CPU
    /// wrote on a write. `cycle` comes from the installed cycle source —
    /// Memory's counter, i.e. the cycle of the instruction, not of its bus
    /// cycle within it.
    struct SlotAccess {
        uint64_t cycle;
        uint16_t addr;
        uint8_t  value;
        bool     write;
    };
    using CycleSourceFn = std::function<uint64_t()>;
    void setCycleSource(CycleSourceFn fn) { cycleSource_ = std::move(fn); }
    /// The CPU cycle of the bus access being made now (Memory::accessCycle,
    /// the instruction's start plus its in-flight cycles); falls back to the
    /// cycle source. For a card whose own clock must sample at the access.
    void setAccessCycleSource(CycleSourceFn fn) { accessCycle_ = std::move(fn); }
    uint64_t accessCycle() const
    {
        return accessCycle_ ? accessCycle_() : cycleSource_ ? cycleSource_() : 0;
    }
    /// The same access on the BEAM's clock (Memory::videoAccessCycle: the
    /// crystal's, which an accelerator does not speed up). For a card that
    /// places a register write on the picture (the VidHD's $C022 / $C034
    /// followed along the beam). 0 on a standalone bus.
    void setVideoAccessCycleSource(CycleSourceFn fn) { videoAccessCycle_ = std::move(fn); }
    uint64_t videoAccessCycle() const { return videoAccessCycle_ ? videoAccessCycle_() : 0; }
    /// The host printer's mechanism, in the machine's time
    /// (MachineTimeDevice.h): a printer card calls `syncPrinter` from inside
    /// the access that strobed a byte, so the byte reaches the mechanism at
    /// that emulated instant whatever the host's pacing (the BUSY line it
    /// may raise is something the guest reads). Installed by
    /// EmulationController::setMachineTimeDevice; empty = nothing happens.
    /// `newBytes`: how many bytes this access just put in the card's spool
    /// (the first drain of a new source adopts what came before, never
    /// these); -1 for a status READ, which only matters with the handshake.
    using PrinterSyncFn = std::function<void(int newBytes)>;
    void setPrinterSync(PrinterSyncFn fn) { printerSync_ = std::move(fn); }
    void syncPrinter(int newBytes) const { if (printerSync_) printerSync_(newBytes); }
    /// The CPU cycle at which the beam next enters VBL, strictly after
    /// `cpuNow` — on the crystal's clock, so an accelerator stretches it
    /// (Memory::videoCycleAt). 0 when no Memory is behind the bus. Once a
    /// frame, not per instruction.
    using VblEdgeFn = std::function<uint64_t(uint64_t cpuNow)>;
    void setVblEdgeSource(VblEdgeFn fn) { vblEdge_ = std::move(fn); }
    uint64_t nextVblCpuCycle(uint64_t cpuNow) const { return vblEdge_ ? vblEdge_(cpuNow) : 0; }
    /// The same counter as a raw pointer, for a card that reads it on its
    /// `advanceCycles` path (`SlotPeripheral::busCycleCounter`) where a
    /// `std::function` call per instruction would cost. Memory installs it
    /// next to the cycle source; a standalone bus leaves it null.
    void setCycleCounterRef(const uint64_t* p) { cycleCounterRef_ = p; }
    const uint64_t* cycleCounterRef() const { return cycleCounterRef_; }
    /// Memory's auxiliary 64 KB (the CPU's selected bank), for a card that
    /// observes it (`SlotPeripheral::busAuxRam`). Null on a standalone bus.
    void setAuxRamRef(const uint8_t* p) { auxRamRef_ = p; }
    const uint8_t* auxRamRef() const { return auxRamRef_; }
    /// The keyboard's count of key strobes, for the //c's port 2
    /// (`SlotPeripheral::busKeyStrobes`). Null on a standalone bus.
    void setKeyStrobeRef(const std::atomic<uint32_t>* p) { keyStrobeRef_ = p; }
    const std::atomic<uint32_t>* keyStrobeRef() const { return keyStrobeRef_; }
    /// Start (or restart, clearing it) logging `slot`, keeping at most
    /// `capacity` entries; past it the oldest go and `accessLogDropped`
    /// counts them. Logging costs one mask test per slot access when off.
    void enableAccessLog(int slot, std::size_t capacity = 65536);
    void disableAccessLog(int slot);
    bool accessLogEnabled(int slot) const
    {
        return slot >= 1 && slot < kSlotCount && (accessLogMask_ >> slot) & 1u;
    }
    /// Hand over the entries logged so far and empty the log (it keeps
    /// running). Slot out of range or never enabled: an empty vector.
    std::vector<SlotAccess> takeAccessLog(int slot);
    std::uint64_t accessLogDropped(int slot) const;

    /// CPU-side dispatch (called by Memory::memRead / memWrite).
    uint8_t deviceSelectRead (uint16_t addr);   // $C080-$C0FF
    void    deviceSelectWrite(uint16_t addr, uint8_t v);
    uint8_t slotRomRead      (uint16_t addr);   // $C100-$C7FF
    void    slotRomWrite     (uint16_t addr, uint8_t v); // for cards
                                                  // (e.g. Mockingboard) that
                                                  // decode MMIO inside the
                                                  // slot ROM window
    uint8_t expansionRomRead (uint16_t addr);   // $C800-$CFFF (CFFF disables)
    void    expansionRomWrite(uint16_t addr, uint8_t v);

    /// $CFFF read/write semantics: clears the active expansion slot.
    /// Exposed so callers (e.g. the Memory dispatcher) can short-circuit
    /// without going through the regular expansionRomRead path.
    void deactivateExpansion() { activeExpansionSlot = otherExpansionSlot_ = -1; }
    uint64_t cardGeneration(int slot) const { return generations_.at(slot); }
    int  getActiveExpansionSlot() const { return activeExpansionSlot; }
    int  otherExpansionSlot() const { return otherExpansionSlot_; }
    bool peekExpansionRom(uint16_t offset, uint8_t& out) const;

    /// Snapshot / rewind restore of the $C800 window owner (Memory's MEX
    /// blob carries it — it is the slot-side partner of `intC8Rom`). `slot`
    /// is 1..7, or anything else for "unclaimed". Validated on the way in:
    /// a blob naming an empty slot, or a card that does not drive /IOSTB,
    /// restores as unclaimed rather than pointing `expansionRomRead` at a
    /// card that cannot serve the window.
    void restoreExpansionOwner(int slot, int other = -1) {
        otherExpansionSlot_ = -1;
        activeExpansionSlot =
            (slot >= 1 && slot <= 7 && slots[static_cast<size_t>(slot)] &&
             slots[static_cast<size_t>(slot)]->takesC800())
                ? slot : -1;
        if (activeExpansionSlot >= 1 && other >= 1 && other <= 7 &&
            slots[other] && slots[other]->takesC800())
            claimExpansion(other);
    }

    /// CPU pacing — forwarded from Memory::advanceCycles().
    void advanceCycles(int cycles);
    /// True when at least one card is plugged — lets Memory::advanceCycles()
    /// skip the out-of-line fan-out call on an empty bus (the
    /// pom2_bench banner shape, and a ][+ with nothing plugged).
    bool hasActiveCards() const { return activeCount_ > 0; }

    /// The card currently claiming DMA bus mastery (SoftCard Z80), or
    /// nullptr when the 6502 owns the bus — consulted by
    /// EmulationController before each CPU budget slice.
    ///
    /// Lowest slot wins, as on the board. [B] Sather, *Understanding the
    /// Apple II* (1983) p. 4-14 (page image): DMA OUT (pin 24) of slot n is
    /// wired to DMA IN (pin 27) of slot n+1, slot 0's DMA IN and slot 7's
    /// DMA OUT open — "Slot 0 has the highest priority and Slot 7 has the
    /// lowest"; [B] Sather, *Understanding the Apple IIe* (1985) p. 4-14,
    /// the same from slot 1 (Fig. 7.6); [B] Apple IIe Technical Reference
    /// Manual (1985) p. 194 (page image), first sentence: "the output from
    /// each connector goes to the input of the next higher numbered one".
    /// Dissent: the same manual's p. 147 (interrupt chain) and p. 194's next
    /// sentence give slot 7 the priority; Sather read the schematic, so POM2
    /// follows him (settled by the //e motherboard schematic). The chain is
    /// honoured only by cards that gate on DMA IN; [D] MAME
    /// `a2bus.cpp:265-268` @ mame0289 (`set_dma_line`) forwards the line
    /// with no arbitration.
    SlotPeripheral* dmaClaimant() const {
        for (const auto& c : slots)
            if (c && c->dmaActive()) return c.get();
        return nullptr;
    }

    /// The CPU clock multiplier imposed by a plugged ACCELERATOR, or 1.0
    /// when nothing is accelerating. Lowest slot, like `dmaClaimant()`; for
    /// an accelerator this is POM2's choice ([D] MAME handles accelerators
    /// at the motherboard level, `m_accel_*` in apple2e.cpp @ mame0289, not
    /// as slot arbitration). Read (through
    /// Memory::cpuSpeedMultiplier) at the start of every CPU slice by
    /// EmulationController.
    double cpuSpeedMultiplier() const {
        for (const auto& c : slots) {
            if (!c) continue;
            const double m = c->cpuSpeedMultiplier();
            if (m > 0.0 && m != 1.0) return m;
        }
        return 1.0;
    }

    /// The plugged accelerator that wants to SNOOP the bus, or nullptr.
    /// Cached at plug time rather than scanned, because the snoop sites
    /// (`Memory::softSwitchAccess` and the slot windows below) are on the
    /// path every $C0xx access takes — a null pointer test there is free,
    /// an eight-slot virtual scan would not be.
    SlotPeripheral* busSnooper() const { return busSnooper_; }
    /// True while an accelerator CARD runs the machine in place of the
    /// socket CPU (`SlotPeripheral::holdsHostCpu`). One pointer test on an
    /// ordinary machine: it rides the snooper cache instead of scanning.
    bool acceleratorHoldsCpu() const { return busSnooper_ && busSnooper_->holdsHostCpu(); }

    /// The accelerator multiplier the cards' clocks were last fanned out at
    /// (EmulationController::applyClockLocked; 1 after setVideoStandard). A
    /// session records it, and a load puts the cards back on it before any
    /// of them takes its record (SessionSnapshot.h, `SessionClock`). In no
    /// snapshot: it is the controller's, and follows the controller.
    void   setCardClockMultiplier(double m) { cardClockMultiplier_ = m; }
    double cardClockMultiplier() const { return cardClockMultiplier_; }

    /// The card claiming `page` ($Cn00) of a //c-class machine's window
    /// from its INTERNAL EXPANSION CONNECTOR, or nullptr. See
    /// `SlotPeripheral::iicRomWindowPage` — the Mockingboard 4c is the
    /// case: it answers at $C400-$C4FF wherever POM2 holds it, because a
    /// //c has no slots for it to sit in.
    SlotPeripheral* peripheralForIicRomPage(int page) const
    {
        if (page < 1 || page > 7) return nullptr;
        for (const auto& s : slots)
            if (s && s->iicRomWindowPage() == page) return s.get();
        return nullptr;
    }

    /// System soft-switch broadcast — fan-out to every plugged card's
    /// onVideoSoftSwitch(). Used by Memory::softSwitchAccess() for the
    /// switches that aren't in the per-slot device-select range but that
    /// video cards (Le Chat Mauve, Video-7) still need to observe:
    /// $C00C/$C00D (80COL) and $C05E/$C05F (AN3).
    void broadcastVideoSwitch(uint16_t addr);
    /// Same fan-out for a WRITE, carrying the data byte (the Eve's CPREG).
    void broadcastVideoSwitchWrite(uint16_t addr, uint8_t value);

    /// Install (or replace) the IRQ router. Pass an empty function to
    /// disconnect — any subsequent `assertIrq()` from a card becomes a
    /// no-op until a new sink is installed.
    void setIrqRouter(IrqRouter sink) { irqRouter = std::move(sink); }

    /// Called by `SlotPeripheral::assertIrq` to forward an edge to the
    /// CPU. Public so the friend access on SlotPeripheral resolves
    /// cleanly; cards shouldn't call this directly — use `assertIrq()`
    /// in their base class instead.
    void forwardSlotIrq(int slot, bool asserted) {
        if (irqRouter) irqRouter(slot, asserted);
    }

    /// Install (or replace) the NMI router; an empty function disconnects.
    void setNmiRouter(NmiRouter sink) { nmiRouter = std::move(sink); }

    /// Called by `SlotPeripheral::assertNmi` / `restoreNmiLevel`. Keeps the
    /// wire-OR of the slots pulling /NMI and fires the router on the line's
    /// falling edge only — when the first card pulls it, and `edge` says the
    /// pull is an event, not a restored level.
    void forwardSlotNmi(int slot, bool asserted, bool edge, int cyclesAgo = 0) {
        if (slot < 0 || slot >= kSlotCount) return;
        const bool wasLow = nmiMask_ != 0;
        const auto bit = static_cast<uint8_t>(1u << slot);
        nmiMask_ = asserted ? static_cast<uint8_t>(nmiMask_ | bit)
                            : static_cast<uint8_t>(nmiMask_ & ~bit);
        if (edge && !wasLow && nmiMask_ != 0 && nmiRouter) nmiRouter(cyclesAgo);
    }

    /// The /NMI line is low (some slot is pulling it).
    bool nmiLineLow() const { return nmiMask_ != 0; }

    /// Apple II RESET line — calls onReset() on every plugged card.
    /// A cold boot passes true to dispatch onPowerCycle() instead.
    /// A power cycle clears activeExpansionSlot. RESET clears it only when
    /// the owner says its latch is reset by RESET (releasesC800OnReset —
    /// the Super Serial Card, the Liron); the default, RESET keeps it, is
    /// Apple's recommended latch ([B] Apple II Reference Manual 1979, p. 85,
    /// Fig. 8, page image).
    void reset(bool powerCycle = false);
    /// POM2's F12: RESET, then every card's onHardReset.
    void hardReset() { reset(); for (auto& s : slots) if (s) s->onHardReset(); }
    /// Tell every card the machine's IWM was reset (onIwmReset).
    void iwmReset() { for (auto& s : slots) if (s) s->onIwmReset(); }

    /// Unplug every card. Each is given an `onUnplug()` callback first.
    /// `activeExpansionSlot` is also cleared. Used by MainWindow's
    /// "restart emulation" path when the Slot Configuration panel
    /// applies a new mapping — no reason to keep a card whose slot or
    /// presence is about to change.
    void clear();

private:
    /// So a plugged card can reach `openBus()` through
    /// `SlotPeripheral::openBus()` — the MAME `get_open_bus()` tail (@ a2b6ba2d) several
    /// a2bus cards end their `read_c0nx` switch on. Nothing else in the
    /// private section is exposed by this.
    friend class SlotPeripheral;

    std::array<uint64_t, kSlotCount> generations_{};
    std::array<std::unique_ptr<SlotPeripheral>, kSlotCount> slots{};

    /// Compact list of the cards actually plugged, so the per-instruction
    /// `advanceCycles` fan-out does not walk eight `unique_ptr` slots to find
    /// the one or two that exist.
    ///
    /// A Callgrind profile (2026-07-30) measured `SlotBus::advanceCycles` at
    /// 65 host instructions per EMULATED instruction with a single Disk II
    /// plugged — 15.7 % of the whole emulation core, nearly all of it the
    /// eight-way scan and its `unique_ptr` dereferences (which showed up
    /// separately as another 1.9 % under `unique_ptr.h`).
    ///
    /// These are RAW, NON-OWNING pointers into `slots`, so they dangle the
    /// instant a card is destroyed. Every mutation of `slots` must therefore
    /// call `rebuildActiveCache()` — there are exactly three (`plug`,
    /// `unplug`, `clear`), `slots` is private, and no accessor hands out a way
    /// to reseat a slot from outside. `advanceCycles` asserts the cache matches
    /// in debug builds so a future fourth mutation point fails loudly rather
    /// than silently skipping a card or following a freed pointer.
    ///
    /// Safe without extra locking: mutations happen under `stateMutex` (the
    /// worker is additionally stopped across `applyProfile`), which is the same
    /// lock the CPU worker holds around `runCpuSlice` → `advanceCycles`.
    std::array<SlotPeripheral*, kSlotCount> activeCards_{};
    int activeCount_ = 0;
    // Set by rebuildActiveCache() — the lowest-slot card whose snoopsBus()
    // is true. Null on every ordinary machine, which is what keeps the
    // snoop sites free.
    SlotPeripheral* busSnooper_ = nullptr;
    void rebuildActiveCache();

    /// -1 = CNXX_UNCLAIMED. Claimed by the FIRST slot whose $CnXX window is
    /// touched **and whose card returns true from `takesC800()`** ([D] MAME
    /// `a2bus.h:136` @ mame0289 `take_c800()`, default false); released by $CFFF (or the
    /// owner's wider decode, releasesC800At), by a power cycle or a RESET the
    /// owner's latch obeys (reset()), and by plug()/unplug()/clear() of the
    /// holder. MAME `apple2e.cpp:214` @ mame0289 (`CNXX_UNCLAIMED`) +
    /// `:2928-2932`. Two different measured cards (C800Driver) keep both enables until
    /// each card's own release decode fires.
    int activeExpansionSlot = -1;
    int otherExpansionSlot_ = -1;
    void claimExpansion(int slot);
    /// The byte two selected cards leave on the bus.
    uint8_t contend(int slotA, uint8_t a, int slotB, uint8_t b, uint16_t offset) const;
    void releaseExpansionSlot(int slot);
    /// IRQ routing sink (see `IrqRouter`). Optional — left empty in
    /// tests that don't care, or before Memory wires the CPU.
    IrqRouter irqRouter;
    /// NMI routing sink (see `NmiRouter`) and the slots pulling /NMI.
    NmiRouter nmiRouter;
    uint8_t   nmiMask_ = 0;
    /// Open-bus source (see `FloatingBusFn`). Optional.
    FloatingBusFn floatingBus_;
    pom2::Z80Observer* z80Observer_ = nullptr;
    pom2::CardTraceSink* cardTrace_ = nullptr;

    /// MAME's `read_floatingbus()` tail — what an unclaimed $Cxxx read
    /// puts on the data bus.
    uint8_t openBus() const { return floatingBus_ ? floatingBus_() : uint8_t{0xFF}; }

    // Access log state. `accessLogMask_` bit N = slot N is logged; the only
    // thing the dispatch paths test when nothing is logged.
    uint8_t accessLogMask_ = 0;
    struct AccessLog {
        std::deque<SlotAccess> entries;
        std::size_t   capacity = 0;
        std::uint64_t dropped = 0;
    };
    std::array<AccessLog, kSlotCount> accessLogs_{};
    CycleSourceFn cycleSource_;
    PrinterSyncFn printerSync_;
    VblEdgeFn vblEdge_;
    CycleSourceFn   accessCycle_;
    CycleSourceFn   videoAccessCycle_;
    const uint64_t* cycleCounterRef_ = nullptr;
    const uint8_t*  auxRamRef_ = nullptr;
    const std::atomic<uint32_t>* keyStrobeRef_ = nullptr;
    double          cardClockMultiplier_ = 1.0;
    void logAccess(int slot, uint16_t addr, uint8_t value, bool write)
    {
        if ((accessLogMask_ >> slot) & 1u) recordAccess(slot, addr, value, write);
    }
    void recordAccess(int slot, uint16_t addr, uint8_t value, bool write);
};

#endif // POM2_SLOT_BUS_H
