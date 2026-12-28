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

// LironCard — Apple's UniDisk 3.5 interface card (the "Liron"), running its
// OWN firmware over a real IWM. Not the 1991 "Apple II 3.5 Disk Controller
// Card" (catalog `superdrive`), which is another card.
// [B] Apple II UniDisk 3.5 Owner's Manual (1984) p. 3: "For installation on
//     an Apple IIe or an Apple II Plus, you need the UniDisk 3.5 interface
//     card … The interface card supports a maximum of two UniDisk 3.5
//     drives"; "any Apple II computer that has at least 64 kilobytes of
//     RAM". p. 8: on a IIe "your second drive must also be a UniDisk 3.5".
// [B] Apple II Technical Notes, UniDisk 3.5 #3 (Nov. 1988): "the UniDisk 3.5
//     interface for the Apple ][+ and IIe"; #2: the ][, ][+ and unenhanced
//     IIe Autostart ROMs do not boot it ($Cn07 = $00) — PR#n does.
// [C] `roms/liron.rom` (SHA-1 fa94ecc2aa23f336f7da9e18bc8f4a6cfbb4ea60,
//     the same bytes as the apple2.org.za mirror's "Apple 3.5 Floppy Disk
//     Drive Interface Card ROM"): every path traced from $Cn00, $Cn0A,
//     $Cn0D, $CnFF and the $C800 bank is NMOS 6502 code, no 65C02 opcode —
//     which is why the card is offered on a ][ and a ][+.
// [C] Apple II Reference Manual (1978) Monitor listing (archive.org
//     Apple_II_Redbook, OCR) and roms/apple2o.rom's bytes agree: on the old
//     Monitor $FABA is an instruction boundary, XJSR's `JSR PCADJ2`
//     ($FAB9 18 CLC / $FABA 20 54 F9) — the STEP/TRACE JSR simulator, not a
//     boot scan. Its "continue the boot scan" exit `JMP $FABA` ($CEA1) is
//     the Autostart ROM's SLOOP only on an Autostart Monitor.
// [F] What that exit does on an original ][ (it would run XJSR on the
//     trace-mode PC $3A/$3B). Guarded by $00 = 0 and $01 = $07F8, so
//     probably reached only from an Autostart scan. Settled by: a Liron
//     boot with no disk on POM2's Apple ][ profile.
// The Apple part number of the board is not established here.
//
// POM2 already had a card called SmartPortCard on this hardware's name, and
// the two are not rivals: that one answers ProDOS's block calls from the
// host with an invented streaming port, borrowing only the Liron dump's
// identity bytes. It works, it needs no bit-cell emulation, and it is the
// right thing for a user who wants a 3.5" volume on a //e. This is the other
// half — the card as silicon:
//
//   * the real 4 KB EPROM (`roms/liron.rom`, the BMOW/Yellowstone dump)
//     executing on the 6502, both its $Cn00 page and its $C800 half;
//   * a real `IWMDevice` behind $C0nX, which the firmware drives itself;
//   * on the other end of the port, an intelligent drive: the SmartPort bus
//     responder (`SmartPortBusDevice`), which answers as a UniDisk 3.5.
//
// Nothing is served from the host: ProDOS boots because the firmware sent
// its SmartPort packets through the IWM and read the replies. The firmware
// speaks ONLY that bus — it has no Sony sector reader ([C] no address-field
// search, no `CMP #$D5` / `#$96` / `#$AD`, anywhere in the dump; the //c
// Plus ROM, which does drive Sony mechanisms, has them), so a real Liron
// cannot run the plain Apple 3.5 Drive: [B] Apple 3.5 Drive Owner's Guide
// (1986) p. vii lists the Apple IIGS and Macintoshes only.
//
// **Wiring.** A Liron has no MIG and no SEL wire: [B-third-party] liron.sch
// (steve-chamberlin/fpga-disk-controller @ 31488767, a drawing traced from a
// board, fallible: it also leaves the IWM's A3 on no net) labels DB-19 pin 16
// "NC2(SEL)" and pin 9 "NC1(EN2)", and the IWM's /ENBL2 goes nowhere — so the
// firmware's drive-2 select ($C80B `LDA $C08B,X`) leaves both enables
// inactive during bus traffic. POM2's Sony construct behind bays 0-1 borrows
// the IWM's drive-select bit as head select (`Sony35Drive::ssW`; bit 3 of the
// register address, `regSelect()` = `{ HDSEL, CA2, CA1, CA0 }`); on the //c+
// `SmartPortHub` takes it from the MIG's $CE40/$CE60 reads instead. A POM2
// convention, not a Liron wire.
//
// The two `Sony35Drive` mechanisms behind bays 0-1 are a POM2 construct, not
// a Liron feature: they see the phase lines only with the bus responder off
// (`setBusResponderEnabled(false)`, which no menu offers — a restored session
// and a test reach it), and the firmware never reads a sector from them.
//
// The UniDisk 3.5's drive-side 65C02 runs only for CONTROL $05-$07
// (`UniDiskProcessor`, with roms/unidisk.bin). POM2 answers the rest of its
// PROTOCOL (`SmartPortBusDevice`), which is all the controller firmware talks to.

#ifndef POM2_LIRON_CARD_H
#define POM2_LIRON_CARD_H

#include "Disk35Image.h"
#include "UniDiskProcessor.h"
#include "IWMDevice.h"
#include "MountableMediaCard.h"
#include "SlotPeripheral.h"
#include "SmartPortBusDevice.h"
#include "Sony35Drive.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

class FloppySoundSink;

namespace pom2 {

class LironCard : public SlotPeripheral, public MountableMediaCard
{
public:
    static constexpr int kDefaultSlot = 5;
    /// Sony mechanisms behind the IWM — a POM2 construct, reached only with
    /// the bus responder off (`setBusResponderEnabled`). The real firmware
    /// has no Sony sector reader (see the header), so nothing boots there.
    static constexpr int kDrives      = 2;
    /// Units on the SmartPort BUS, the path the firmware actually boots
    /// from: up to FOURTEEN (2026-09-11) — the most ProDOS 8 can list. The
    /// firmware's INIT scan numbers sixteen without complaint; ProDOS 8 2.4
    /// fills its 14-entry device table and stops (`liron_chain`).
    static constexpr int kMaxUnits    = 14;
    static_assert(kMaxUnits <= SmartPortBusDevice::kMaxUnits,
                  "the bus responder must carry the whole chain");
    /// The whole chain by default: a fresh Liron answers for every unit it
    /// can carry. A count saved under `media_slotN_bays` still wins; 2 is one
    /// click away in the media panel for a ProDOS older than 2.4, which does
    /// not remap units 3+ anyway.
    static constexpr int kDefaultUnits = kMaxUnits;

    explicit LironCard(int slot = kDefaultSlot);

    /// Flushes both bays' write-back, like `~DiskIICard`. A card is destroyed
    /// by `SlotBus::plug`/`unplug` on every slot rebuild and profile switch,
    /// and by the machine teardown at quit; without this the medium's dirty
    /// blocks died with the object and the remount read the untouched file
    /// back, reverting everything the guest had written since the mount.
    ~LironCard() override;
    void rescueUnsavedMedia() override;

    // ── SlotPeripheral ───────────────────────────────────────────────────
    std::string_view name() const override { return "UniDisk 3.5 interface card (Liron)"; }

    /// $C0nX — the IWM, all sixteen registers, no interception. The
    /// firmware's mode/status/handshake dance is its own business.
    uint8_t deviceSelectRead (uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;

    /// $Cn00 — the dump's per-slot page. The EPROM carries seven of them
    /// (offsets 0x100..0x7FF, slots 1-7) that differ only in their slot
    /// constants — `LDX #$n`, `LDX #$Cn` and the absolute $C0(8+n)x addresses
    /// of the page's own byte reader ([C] roms/liron.rom) — so the firmware
    /// needs no self-modifying code. Offset 0x000 is a copyright string, not
    /// a page.
    uint8_t slotRomRead(uint8_t low8) override;
    /// The page has no side effect: the debugger and the SmartPort trace
    /// read it through peekCpuView.
    bool peekSlotRom(uint8_t low8, uint8_t& out) const override
    {
        out = (!romLoaded_ || slot_ < 1 || slot_ > 7)
            ? 0xFF : rom_[static_cast<std::size_t>(slot_) * 256 + low8];
        return true;
    }

    /// $C800-$CFFF — the upper 2 KB of the dump, where the SmartPort bus
    /// send/receive routines (their own 7-bit group encoding, not Sony GCR)
    /// and the dispatcher live.
    uint8_t expansionRomRead(uint16_t offset) override;
    bool    peekExpansionRom(uint16_t offset, uint8_t& out) const override;   // no side effect
    /// The upper 2 KB of the Liron EPROM IS the /IOSTB window, so the card
    /// takes it — [D] MAME `a2bus.h:136` @ mame0289 `take_c800()` defaults to false and
    /// only a card with an expansion ROM overrides it (`a2ssc.cpp:50 @ mame0289` etc.).
    bool takesC800() const override { return true; }
    C800Driver c800Driver() const override { return C800Driver::Liron; }
    /// The enable latch lets go on $CFFE as well as $CFFF, and RESET clears
    /// it.
    /// [B] The Liron's schematic as reverse-engineered from a board
    ///     (steve-chamberlin/fpga-disk-controller, `liron.sch`) — a third
    ///     party's reading of the card, not Apple's drawing: /HISTROBE is a
    ///     74LS30 over IOSTROBE, A5..A10 and the AND of A1..A4 (A0 is not
    ///     decoded), and the latch's clear is a 74LS20 over /HISTROBE and
    ///     /RES.
    /// [C] The EPROM agrees on the width: $CFFE and $CFFF are both $FF.
    /// [F] The RESET half rests on that one schematic. Settled by: a
    ///     continuity check from pin 31 to IC2 on a real card.
    bool releasesC800At(uint16_t offset) const override { return offset >= 0x7FE; }
    bool releasesC800OnReset() const override { return true; }
    uint8_t releasingRead(uint16_t) override { return openBus(); }   // SlotPeripheral.h

    void advanceCycles(int cycles) override;
    /// The Apple's RESET line: the IWM and the bus exchange in flight go, the
    /// chain NUMBERS stay (see the .cpp). A power cycle forgets them too.
    void onReset() override;
    void onPowerCycle() override;
    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;

    // ── MountableMediaCard ───────────────────────────────────────────────
    // One bay per unit on the daisy chain: 2 to 14 of them (`setUnitCount`).
    // [B] Apple supports two UniDisk 3.5 per interface card (UniDisk 3.5
    // Owner's Manual, 1984, p. 3); more units is a modern-device extension
    // (SmartPort hard-disk emulators), which the firmware's INIT scan
    // numbers without complaint (`liron_chain`).
    // A unit is whatever disk is put in it (2026-09-11): a 3.5" 800K image
    // (`Disk35Image` — the UniDisk 3.5 the chain was built for, and the only
    // kind POM2's Sony construct behind bays 0-1 could take) or a ProDOS hard-disk
    // image up to 32 MiB (`Block512Backing` — a SmartPort hard disk on the
    // same bus, which is all a block device is to this firmware). No type
    // select: the FILE decides — a `.woz`, or anything that loads as an 800K
    // 3.5" image, is a 3.5"; everything else is a hard disk. Hard disks take
    // the two-phase mount, eject and the background autosave; 3.5" bays keep
    // the one-phase mount and the two-phase whole-file flush they had.
    int          bayCount() const override { return unitCount_; }
    std::vector<int> bayCountChoices() const override
    { return { 2, 4, 6, 8, 10, 12, 14 }; }
    void         setBayCount(int n) override { setUnitCount(n); }
    MediaBayInfo bayInfo(int bay) const override;
    uint64_t bayMediaIdentity(int bay) const override
    {
        if (bay < 0 || bay >= kMaxUnits) return 0;
        return busUnits_[static_cast<std::size_t>(bay)].loadedIdentity();
    }
    bool         mountBay(int bay, const std::string& path,
                          std::string& errOut) override;
    /// Two-phase mount, phase 2 — a hard disk or a 3.5", decided as
    /// `mountBay` decides, from phase 1's bytes. Declined with an empty
    /// error (the caller falls back to `mountBay`) for a small image that
    /// is no 3.5" and a 2IMG whose header does not hold.
    bool         adoptBay(int bay, Block512Backing::PreparedImage&& prepared,
                          std::string& errOut) override;
    bool         ejectBay(int bay) override;
    /// Two-phase eject — hard disks only (3.5" bays decline: empty error).
    bool         prepareEjectBay(int bay, Block512Backing::PendingWriteBack& out,
                                 std::string& errOut) override;
    void         restoreBayDirty(int bay,
                                 const std::vector<uint32_t>& indices) override;
    bool         flushBay(int bay, std::string& errOut) override;
    /// Two-phase flush — 3.5" bays (800 KB whole-file images), and `flushAll`
    /// runs under the machine lock. A hard disk declines (empty error) and is
    /// flushed inline, its dirty blocks only, as every block card's is — and
    /// the background autosave has normally committed them already.
    bool         prepareFlushBay(int bay, PendingBayFlush& out,
                                 std::string& errOut) override;
    void         restoreFlushBayDirty(int bay, uint64_t lineage) override;
    void         noteFlushBayDiversion(int bay, uint64_t lineage,
                                        const std::string& path) override;
    /// Forwarded to every mechanism (Sony35Drive::setStandardClock).
    void         setStandardClock(double hz) override;
    /// The IWM's drive-disable delay (~1 s of the 7M crystal) is real time:
    /// under a Zip or TransWarp the card's private IWM counted it in
    /// accelerated cycles and dropped the drive ~4x early, as the //c+ IWM
    /// did before Memory::stockCyclesBetween (IWMDevice::setStockSpan); and
    /// under a speed BELOW stock it held the drive too long, until the
    /// conversion went both ways (2026-12-22).
    /// Menu pacing advances the whole machine and must not change this
    /// ratio. The machine notification follows setCpuClock before ticking.
    void         setCpuClock(double hz) override { if (hz > 0.0) cpuHz_ = hz; }
    void         setMachineCpuClock(double hz) override { setCpuClock(hz); }
    void         setBayWriteBack(int bay, bool on) override;
    void         setBayHostWriteProtected(int bay, bool on) override;

    /// The hard-disk bays, index = bay, for the background autosave
    /// (`EmulationController::pollBlockWriteBacks`). A 3.5" bay's entry is an
    /// unloaded backing, which the executor skips.
    std::vector<Block512Backing*> blockBackings() override;
    /// The 3.5" bays, same indexing; an empty image is skipped by the poll.
    std::vector<AutosavedMedium*> autosavedMedia() override
    {
        std::vector<AutosavedMedium*> out;
        for (auto& img : images_) out.push_back(&img);
        return out;
    }

    /// True once the EPROM was found and loaded. Without it the card is
    /// inert — there is no synthetic fallback here on purpose: a synthesised
    /// ROM would be a different card, and POM2 already has that card
    /// (`SmartPortCard`).
    bool romLoaded() const { return romLoaded_; }

    /// How many units the firmware's INIT scan finds on the chain — 2 to 14
    /// (odd counts round up: ProDOS drives come in pairs), exactly
    /// `SmartPortCard::setUnitCount`'s rule. The guest sees a change at its
    /// next INIT, i.e. the next boot; ProDOS 8 2.4+ remaps units 3+ onto
    /// slots with no disk device of their own. Configuration, not state: the
    /// snapshot does not carry it, as the SmartPort card's does not.
    ///
    /// Shrinking does not eject: a bay past the new count keeps its medium,
    /// unseen by the guest but still flushed by the destructor. The host
    /// (`StorageCoordinator::setMediaBayCount`) refuses to shrink over a
    /// loaded bay, so that state is only reachable by hand.
    void setUnitCount(int n);
    int  unitCount() const { return unitCount_; }
    const std::string& lastError() const { return lastError_; }

    /// The byte-level SmartPort **bus** responder (`SmartPortBusDevice`).
    ///
    /// ON by default: with it, the real firmware finds an intelligent device
    /// on its port, enumerates it, and boots from it — which is what a Liron
    /// with a UniDisk 3.5 attached does. It only answers while a bay holds
    /// media; an empty chain is silence on the wire, the scan reports $28
    /// and a //c-class autostart falls through to its internal drive. Off,
    /// the card is a Liron with nothing plugged in, and POM2's Sony models
    /// behind the IWM see the phase lines instead — a construct the real
    /// firmware never reads a sector from (`POM2_TRACE_SMARTPORT_BUS=1`
    /// prints every byte in both directions either way).
    void setBusResponderEnabled(bool on) { busEnabled_ = on; }
    bool busResponderEnabled() const { return busEnabled_; }

    /// How far the last bus exchange got, for tests and diagnostics.
    using BusProgress = SmartPortBusDevice::Progress;
    BusProgress busProgress() const { return bus_.progress(); }
    /// The bay the host's chain number `n` reaches as the last INIT numbered
    /// it, or -1 — "unit n" as the guest sees it, for tests and diagnostics.
    int busBayForChainNumber(uint8_t n) const { return bus_.bayForChainNumber(n); }

    /// What the BUS unit answers when the guest asks "can I write?" — the
    /// value `SmartPortBusDevice` gates WRITE and FORMAT on, which is NOT the
    /// same question as `bayInfo(bay).writeProtected` (that one reports the
    /// medium's own flag, straight from the backing). The two diverged once
    /// already: the hard-disk bay answered the raw flag while the 3.5" bay
    /// folded in the write-back opt-in, so with write-back off a guest SAVE to
    /// a hard disk was acknowledged and then discarded at eject — a write the
    /// guest was told had succeeded (TODO.md R1). Exposed so that contract can
    /// be asserted directly: the bus device itself is private, and a pin
    /// written through `bayInfo()` would stay green while the bug lived.
    bool busUnitWriteProtected(int bay) const
    {
        if (bay < 0 || bay >= kMaxUnits) return true;
        return busUnits_[static_cast<std::size_t>(bay)].writeProtected();
    }

    /// Mechanical sound sink, shared with the rest of the 3.5" stack.
    void setFloppySound(FloppySoundSink* fs);

    int slot() const { return slot_; }

    // Diagnostics for tests and the inspector.
    const IWMDevice&   iwm()      const { return iwm_; }
    const Sony35Drive& drive(int i) const { return drives_[i]; }

    // ── Session (defined in SessionCardsCpu.cpp) ─────────────────────────
    /// The 4 KB dump from memory, for a card a session rebuilds with no
    /// roms/ folder. False (card unchanged) unless exactly 4096 bytes.
    bool installRom(const std::vector<uint8_t>& bytes);
    const std::vector<uint8_t>& rom() const { return rom_; }
    Disk35Image&           sessionImage(int bay)        { return images_[static_cast<std::size_t>(bay)]; }
    const Disk35Image&     sessionImage(int bay) const  { return images_[static_cast<std::size_t>(bay)]; }
    Block512Backing&       sessionBlocks(int bay)       { return blocks_[static_cast<std::size_t>(bay)]; }
    const Block512Backing& sessionBlocks(int bay) const { return blocks_[static_cast<std::size_t>(bay)]; }
    Sony35Drive&           sessionDrive(int i)          { return drives_[static_cast<std::size_t>(i)]; }
    const Sony35Drive&     sessionDrive(int i) const    { return drives_[static_cast<std::size_t>(i)]; }
    /// The LIR2 rewind blob with the pending WRITE's medium written as the
    /// bay that holds it (1-14; 0 none; all ones = a medium that has left),
    /// not as its process-local mount id — a session's media get new ids.
    void appendSessionRuntime(std::vector<uint8_t>& out) const;
    /// The reverse, once the bays hold the session's media: false when the
    /// marker names an empty bay or is no marker at all.
    bool loadSessionRuntime(const std::vector<uint8_t>& runtime);
    /// Which empty bays still answer as a UniDisk 3.5 (bit = bay), the type
    /// a STATUS on an empty bay reports from its last medium.
    uint16_t sessionUnidiskMask() const;
    void     setSessionUnidiskMask(uint16_t mask);

private:
    int  slot_       = kDefaultSlot;
    bool romLoaded_  = false;
    std::string lastError_;
    std::vector<uint8_t> rom_;          // the 4 KB dump, verbatim

    IWMDevice                          iwm_;
    std::array<Disk35Image, kMaxUnits> images_;   // a bay's 3.5" medium…
    std::array<Block512Backing, kMaxUnits> blocks_; // …or its hard disk; never both
    std::array<Sony35Drive, kDrives>   drives_;   // bays 0-1 only
    int                                unitCount_ = kDefaultUnits;

    // ── The SmartPort bus ────────────────────────────────────────────────
    // [C] Liron ROM $CDED, $CA05: the device scan talks to no disk. It drives PH1 and
    // LSTRB high, then exchanges BYTES through the IWM's data register with
    // an intelligent device (a UniDisk 3.5 carries its own 65C02). The UniDisk CPU
    // executes downloaded routines. SmartPortBusDevice handles packets, at the byte level, which is the same seam
    // `SmartPortCard` already uses one layer up (docs/lle_vs_hle.md). This
    // card owns the IWM registers, so it is the one that decides which
    // accesses are the bus's: PH1 + LSTRB high with the port enabled is what
    // the scan asserts and no disk transaction ever does, and a transaction
    // once begun stays routed until its reply is consumed.
    /// One unit on the bus: the bay's 3.5" image or its hard disk, whichever
    /// is loaded (the card keeps them exclusive).
    class ImageUnit final : public SmartPortBusUnit {
    public:
        void bind(Disk35Image* img, Block512Backing* blk,
                  LironCard* owner, int bay)
        { img_ = img; blk_ = blk; owner_ = owner; bay_ = bay; }
        uint8_t driveControl(uint8_t code, size_t count, const std::vector<uint8_t>& wire, uint8_t unit) override;
        void driveStatus(uint8_t* result) const override {
            if (processor_) processor_->status(result);
        }
        void callAccepted() override { if (processor_) processor_->clearCallStatus(); }
        void driveReset() override { if (processor_) processor_->resetHooks(); }
        /// A UniDisk's EJECT: the card's owner takes the 3.5" out.
        void requestEject() override
        {
            if (owner_ && disk()) owner_->requestGuestEject(bay_, img_->mountId());
        }
        /// The bay's mount identity, as loaded — not as the guest sees it.
        uint64_t loadedIdentity() const
        {
            if (img_ && img_->isLoaded()) return img_->mountId();
            return (blk_ && blk_->isLoaded()) ? blk_->mountId() : 0;
        }
        bool hasMedia() const override { return disk() || hard(); }
        /// An EMPTY bay is no drive (2026-12-02): it takes no chain number
        /// at INIT, and the drives behind it are numbered on without a hole
        /// — the rule `SmartPortCard::ensureChain` applies to a bay with no
        /// unit, here with the medium as the only sign of a drive (this card
        /// has no type selector: the file decides). A bay emptied AFTER the
        /// INIT keeps its number and answers "offline" until the next bus
        /// reset (`present()` stays true); a bay filled after it waits for
        /// that reset, as a drive plugged into a live chain does.
        bool joinsChainAtInit() const override { return hasMedia(); }
        uint64_t mediaIdentity() const override
        {
            if (disk()) return img_->mountId();
            return hard() ? blk_->mountId() : 0;
        }
        /// An empty bay has no blocks. Answering the 800K geometry with no
        /// media let a STATUS on an empty unit report a 1600-block volume the
        /// firmware could then try to read — every sibling unit
        /// (`SmartPort35Unit`, `SmartPortHdvUnit`) gates this on the medium.
        uint32_t blockCount() const override
        {
            // The disk's own size: a 400K raw .po is 800 blocks and a 1.44M
            // MOOF 2880. The 800K constant made STATUS report 1600 for every
            // disk, so a formatter laid a 1600-block volume on an 800-block
            // one and blocks past the end failed as I/O errors, not $2D
            // (bug hunt 2026-10-23). SmartPort35Unit already did this.
            if (disk()) return img_->blockCount();
            return hard() ? static_cast<uint32_t>(blk_->blockCount()) : 0u;
        }
        /// One rule for both bays of this card (TODO.md R1, settled
        /// 2026-09-07): physically write-protected OR no write-back opt-in.
        /// The 3.5" bay already answered that way — `Disk35Image::
        /// isWriteProtected` folds in `!writeBackEnabled_` — while the
        /// hard-disk bay asked `Block512Backing::isWriteProtected`, which is
        /// the medium flag alone (`wpHeader_ || hostReadOnly_`). So two bays
        /// of ONE card gave opposite answers to the same toggle, and the
        /// hard-disk one was the dangerous direction: the bus replied "write
        /// accepted", the blocks went dirty, and `dropBay`/`flushBay` then
        /// discarded them because write-back was off — a guest SAVE reported
        /// as successful that never reached the user's file. `SmartPortHdvUnit`
        /// was aligned when R1 was settled; the Liron's hard-disk bay is newer
        /// code (chains of eight) and was written against the raw flag.
        bool writeProtected() const override
        {
            if (disk()) return img_->isBlockWriteProtected();
            if (!hard()) return true;
            return blk_->isWriteProtected() || !blk_->isWriteBackEnabled();
        }
        bool readBlock(uint32_t b, uint8_t out[512]) override
        {
            if (disk()) {
                if (!img_->readBlock(b, out)) return false;
                lastBlock_ = b;
                return true;
            }
            return hard() && blk_->readBlock(b, out);
        }
        bool writeBlock(uint32_t b, const uint8_t in[512]) override
        {
            if (disk()) {
                if (!img_->writeBlock(b, in)) return false;
                lastBlock_ = b;
                return true;
            }
            return hard() && blk_->writeBlock(b, in);
        }
        /// A Liron bay holds either a 3.5" or an HDV. Empty, it is still
        /// whichever it was last — default UniDisk, because that is the
        /// drive on this controller until an HDV is put in.
        bool isUnidisk35() const override
        {
            if (disk()) { lastUnidisk_ = true;  return true;  }
            if (hard()) { lastUnidisk_ = false; return false; }
            return lastUnidisk_;
        }
        /// The remembered type alone, for a session (no medium consulted).
        bool lastWasUnidisk() const { return lastUnidisk_; }
        void setLastWasUnidisk(bool v) { lastUnidisk_ = v; }
    private:
        // A disk the guest ejected is out of the drive from its side until
        // the UI thread takes it out (MountableMediaCard::requestGuestEject).
        bool disk() const
        {
            return img_ && img_->isLoaded() &&
                   !(owner_ && owner_->guestDoorArmed(bay_) &&
                     owner_->guestDoorOpen(bay_, img_->mountId()));
        }
        bool hard() const { return blk_ && blk_->isLoaded(); }
        friend class LironCard;
        std::unique_ptr<UniDiskProcessor> processor_;
        uint32_t lastBlock_ = UINT32_MAX;
        void mediaChanged() {
            lastBlock_ = UINT32_MAX;
            if (processor_) processor_->mediaChanged();
        }
        Disk35Image*     img_ = nullptr;
        Block512Backing* blk_ = nullptr;
        LironCard* owner_ = nullptr;
        int              bay_ = 0;
        mutable bool     lastUnidisk_ = true;
    };
    bool busEnabled_ = true;
    mutable SmartPortBusDevice   bus_;
    mutable unsigned             busMediaMask_ = 0;   // which bays held media last look
    std::array<ImageUnit, kMaxUnits> busUnits_;

    /// Enabled, and a bay holds media — the device is on the port.
    bool busLive() const;
    bool bayLoaded(int bay) const
    {
        const auto b = static_cast<std::size_t>(bay);
        return images_[b].isLoaded() || blocks_[b].isLoaded();
    }
    /// Save and drop whichever medium `bay` holds; false (medium kept) when
    /// the save fails, like every sibling eject.
    bool dropBay(int bay);
    bool retireBlockFor35(std::size_t bay, std::string& errOut);
    /// PH1 + LSTRB high with the port enabled: the host is addressing the
    /// bus, not a drive.
    bool busAddressed() const;

    /// Which drive the IWM's devsel currently points at, or -1 for none.
    /// The Liron's port is a daisy chain: devsel 1 is the first drive, 2 the
    /// second, and 0 means the IWM has dropped both (motor-off drain).
    int      active_ = -1;
    uint64_t cycles_ = 0;
    double   cpuHz_   = 0.0;   // 0 = never given: no accelerator
    double   stockHz_ = 0.0;

    void onPhases(uint8_t phases);
    void resetDriveProcessors(bool powerCycle);
    void onDevsel(uint8_t devsel);
    void retargetIwm();
    /// Point the enabled mechanism's head at the IWM's SEL line.
    void syncHeadSelect();
};

}  // namespace pom2

#endif  // POM2_LIRON_CARD_H
