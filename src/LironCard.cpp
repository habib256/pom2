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

#include "LironCard.h"
#include "ByteIO.h"

#include "DiskImage.h"
#include "FloppySoundSink.h"
#include "Logger.h"
#include "ResourcePaths.h"
#include "TwoImgHeader.h"
#include "Utf8Path.h"

#include <cstdio>
#include <array>
#include <cstring>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <utility>
#include <vector>

namespace pom2 {

namespace {

// The BMOW / Yellowstone dump, whose layout the loader below assumes:
//   0x000-0x0FF  copyright string ("Firmware written by …"), NOT a slot page
//   0x100-0x7FF  seven $Cn00 pages, one per slot 1..7
//   0x800-0xFFF  the $C800-$CFFF expansion half
constexpr std::size_t kRomBytes      = 4096;
constexpr std::size_t kExpansionBase = 2048;
constexpr std::size_t kExpansionSize = 2048;

}  // namespace

LironCard::LironCard(int slot)
    : slot_(slot)
{
    for (int i = 0; i < kDrives; ++i) drives_[i].setImage(&images_[i]);
    for (int i = 0; i < kMaxUnits; ++i) {
        busUnits_[static_cast<std::size_t>(i)].bind(&images_[i], &blocks_[i], this, i);
        bus_.setUnit(i, &busUnits_[static_cast<std::size_t>(i)]);
    }
    bus_.setUnitCount(unitCount_);

    // MAME-shaped callbacks, minus the MIG. `SmartPortHub` does the same job
    // for the //c+; a Liron's chain is simpler, so the card is its own hub.
    iwm_.setPhasesCallback([this](uint8_t p) { onPhases(p); });
    // The crystal's cycles in a CPU span, in both directions: fewer under an
    // accelerator above the stock clock, MORE under one below it (a Zip at
    // $C05D = $84, a FASTChip under 1 MHz). Until 2026-12-22 only the first
    // was converted, and below stock the IWM's 1 s drive-disable delay lasted
    // as long as the CPU was slow. Equal clocks (or one unknown) pass the
    // span through untouched, so the plain machine stays exactly 1:1.
    iwm_.setStockSpan([this](uint64_t from, uint64_t to) -> uint64_t {
        const uint64_t span = to > from ? to - from : 0;
        if (!(cpuHz_ > 0.0) || !(stockHz_ > 0.0) || cpuHz_ == stockHz_) return span;
        return static_cast<uint64_t>(static_cast<double>(span) * stockHz_ / cpuHz_);
    });
    iwm_.setDevselCallback([this](uint8_t d) { onDevsel(d); });
    iwm_.setSel35Callback([](bool) {});   // no MIG, nothing to route

    const std::string path = pom2::findResource("roms/liron.rom");
    if (path.empty()) {
        lastError_ = "roms/liron.rom not found";
        pom2::log().warn("Liron", lastError_ + " — card is inert");
        return;
    }
    std::ifstream f(pom2::fsPath(path), std::ios::binary);
    if (!f) {
        lastError_ = "cannot open " + path;
        pom2::log().warn("Liron", lastError_);
        return;
    }
    // One byte over, so an OVERSIZED file is refused too — the head of a
    // larger file is not the Liron's EPROM. Same gate as
    // SmartPortCard::loadLironRom, which reads this very dump: the two used
    // to disagree, and a padded liron.rom ran here while the SmartPort card
    // ignored it (bug hunt 2026-11-18 round 2).
    rom_.resize(kRomBytes + 1);
    f.read(reinterpret_cast<char*>(rom_.data()),
           static_cast<std::streamsize>(rom_.size()));
    if (static_cast<std::size_t>(f.gcount()) != kRomBytes) {
        lastError_ = path + " is not a 4 KB dump";
        pom2::log().warn("Liron", lastError_);
        rom_.clear();
        return;
    }
    rom_.resize(kRomBytes);
    romLoaded_ = true;
    pom2::log().info("Liron",
        "Loaded real controller ROM (" + path + ") — slot " +
        std::to_string(slot_) + ", firmware-driven IWM");
}

LironCard::~LironCard() { LironCard::rescueUnsavedMedia(); }

void LironCard::rescueUnsavedMedia()
{
    // Same contract as `~DiskIICard`: the card is the last owner of the
    // guest's writes, and `SlotBus` destroys it on every slot rebuild /
    // profile switch as well as at quit. `saveDirty` is a successful no-op
    // when write-back is off or nothing is dirty.
    //
    // LAST RESORT, and normally a no-op: every host path that destroys a card
    // flushes first (`StorageCoordinator::flushAll`, which since bug hunt #2
    // captures here and writes with the machine lock RELEASED), so reaching
    // this with something dirty means either a host that never flushed
    // (headless, tests, a crash-time teardown) or a guest write that landed
    // after the flush. Both are worth an inline 800 KB write — there is no
    // later — but neither is the common case, which is why the profile-switch
    // path no longer pays for it under `stateMutex`.
    // Every bay, not just the `unitCount_` the guest sees: a shrink leaves a
    // bay past the count holding its medium, and this is its last owner.
    for (int bay = 0; bay < kMaxUnits; ++bay) {
        std::string err;
        if (!flushBay(bay, err) && !err.empty()) {
            pom2::log().warn("Liron", "Shutdown flush failed on bay " +
                             std::to_string(bay + 1) + ": " + err);
        }
        // What that save could not put in its file goes to a rescue copy
        // (MediaRescue.h). No-op for a bay that saved, or holds nothing.
        (void)images_[static_cast<std::size_t>(bay)].rescueUnsaved("Liron");
        (void)blocks_[static_cast<std::size_t>(bay)].rescueUnsaved("Liron");
    }
}

void LironCard::setUnitCount(int n)
{
    if (n < 2) n = 2;
    if (n > kMaxUnits) n = kMaxUnits;
    if (n & 1) ++n;                      // ProDOS drives come in pairs
    if (n == unitCount_) return;
    unitCount_ = n;
    // The chain numbers the host assigned still stand for the units that
    // remain; a unit the host never INITed has none and is refused until the
    // next scan (`SmartPortBusDevice::unitFor`), which is the real bus's
    // behaviour for a drive plugged in with the power on.
    bus_.setUnitCount(n);
    bus_.abortTransaction();
}

void LironCard::setFloppySound(FloppySoundSink* fs)
{
    for (auto& d : drives_) d.setFloppySound(fs);
}

// ── The bus ──────────────────────────────────────────────────────────────

bool LironCard::busAddressed() const
{
    // PH1 (CA1) and PH3 (LSTRB) both high, with the port enabled. That is
    // what $C800's scan asserts before polling SENSE, and holding LSTRB high
    // through a status read is something no disk transaction ever does — so
    // it is an unambiguous marker for "talking to the bus, not the disk".
    // PH2 low as well: [D] BMOW's reading of the drives; [B] IIgs Firmware
    // Reference p. 157 has PH2 don't-care (see IIcExternalSmartPort.cpp).
    const uint8_t ph = iwm_.phases();
    return (ph & 0x02) && (ph & 0x08) && !(ph & 0x04) && (iwm_.control() & 0x10);
}

bool LironCard::busLive() const
{
    // A bay changing state is reported to the bus, which keeps the protocol
    // going and refuses only a WRITE whose data would land on a different
    // disk (SmartPortBusDevice::mediaChanged).
    unsigned mask = 0;
    for (int i = 0; i < unitCount_; ++i)
        if (bayLoaded(i)) mask |= 1u << i;
    if (mask != busMediaMask_) {
        const unsigned changed = mask ^ busMediaMask_;
        busMediaMask_ = mask;
        // Not a bus reset, and not an abort either: the host has not re-run
        // its INIT scan, and a drive whose disk leaves is still on the chain
        // and still answers. Aborting broke the handshake and hung the
        // firmware (bug hunt 2026-09-16). Only a WRITE whose data would land
        // on a different disk is refused (SmartPortBusDevice::mediaChanged).
        bus_.mediaChanged(changed);
    }
    // Still on the wire while a transaction is in flight, even with the
    // last disk gone — the drive is still there (see IIcExternalSmartPort).
    return busEnabled_ && (mask != 0 || bus_.active());
}

uint8_t LironCard::deviceSelectRead(uint8_t low4)
{
    if (!romLoaded_) return 0xFF;
    // At the access's bus cycle, not the instruction start (bug hunt
    // 2026-11-07, as Memory's //c+ IWM path): `cycles_` advances per
    // instruction, after it.
    iwm_.tick(cycles_ + busAccessOffset());
    // SEL is sampled on every access rather than only on a devsel edge. The
    // bit is the IWM's drive select ([B] IWM spec rev 19 p. 7, page image);
    // POM2's Sony construct borrows it as the head line (LironCard.h,
    // "Wiring"), which on a Sony is bit 3 of the register address: a stale
    // SEL would answer for the wrong side of the disk.
    if (active_ >= 0) {
        drives_[active_].setSel(iwm_.sel());
        drives_[active_].ssW(iwm_.sel());
    }
    const uint8_t v = iwm_.read(low4);
    // …and AFTER it: an access to $C0nA/$C0nB flips SEL itself, and the
    // drive follows the line at once. Syncing only on the next access left
    // the mechanism on the old head in between — invisible to the guest,
    // but a snapshot taken there restored a different head than it recorded
    // (card_snapshot_contract P1c).
    syncHeadSelect();
    // An odd read drives nothing (IWMDevice::drivesBus): the state bit moved,
    // the bus floats, and the device's reply byte stays unread.
    const bool driven = IWMDevice::drivesBus(low4);
    if (!busLive() || !driven) return driven ? v : openBus();
    // The phase pattern ADDRESSES the device; it does not gate every byte.
    // [C] Liron ROM: the receive raises REQ (PH0, $C982 `LDA $C081,X`) with
    // PH1 + LSTRB still high from $C977 (`JSR $CA05`); only $CA0F drops them,
    // after the exchange. A transaction stays routed from its first byte
    // until the reply is consumed and REQ released, so a phase change
    // mid-packet cannot hand the rest of it to an empty IWM.
    if (!busAddressed() && !bus_.active()) return v;

    switch (iwm_.control() & 0xC0) {
    case 0x00: {
        // Q6/Q7 both low = the data register in read mode: the device's next
        // byte. [C] Liron ROM $C987 `LDA $C08C,X` / BPL: bit 7 means "there is
        // one", so every byte on the wire has it set. $00 while a consumed reply waits for
        // SENSE, $FF for an idle bus so the firmware's receive timeout can
        // fire (see SmartPortBusDevice::readDataRegister).
        return bus_.readDataRegister();
    }
    case 0x80:
        // [C] Liron ROM $C92C: LDA $C08C,X / AND #$40 / BNE $C92C.
        // This drain loop needs bit 6 clear before the next write.
        // Write handshake. Bit 7 = "latch free, send the next byte"; bit 6 is
        // the underrun flag the firmware waits to see CLEAR after its last
        // byte ("has the shifter drained?"). POM2 takes bytes instantly and
        // has nothing in flight, so both answers are "yes, go on" — leaving
        // bit 6 set parks the firmware in the drain loop at $C92C for ever.
        return 0x80;
    case 0x40:
        // Status: bit 7 is SENSE, which on this bus is the device's ACK line
        // rather than a disk's write-protect. See SmartPortBusDevice for the
        // handshake it follows.
        return static_cast<uint8_t>((v & 0x7F) | (bus_.sense() ? 0x80 : 0x00));
    default:
        return v;
    }
}

void LironCard::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    if (!romLoaded_) return;
    iwm_.tick(cycles_ + busAccessOffset());
    if (active_ >= 0) {
        drives_[active_].setSel(iwm_.sel());
        drives_[active_].ssW(iwm_.sel());
    }
    // The access itself moves Q6/Q7, so what makes a write a DATA write is
    // the control register AFTER it — which is how the IWM decides too
    // (controlAccess → dataW). Testing it before missed every byte whose own
    // access completed the Q6+Q7 pair, and that includes the packet's first
    // bytes: [C] Liron ROM $C824-$C826, the sender enters write mode with
    // `LDA #$FF` / `STA $C08F,X`, the first byte on the wire.
    // Decided BEFORE the access, on the state the byte arrives in: the
    // firmware establishes write mode with `STA $C08F,X` carrying the first
    // sync byte, so the state after the access is what tells a data write
    // from a mode write (the IWM's own test), but whether the byte is the
    // BUS's is known before it — PH1 + LSTRB up, or a transaction in flight.
    // Capture keeps it out of the shifter: bus bytes are not flux, and left
    // in they raised "write underrun" on every packet and, with write-back
    // on, ran a track decode per block over garbage (bug hunt 3).
    const bool forBus = busLive() && (busAddressed() || bus_.active());
    iwm_.setBusCapture(forBus);
    iwm_.write(low4, v);
    syncHeadSelect();                 // SEL may have moved — see the read path
    // …and only while the drive is enabled: an odd-offset write with Q6+Q7 is
    // a DATA byte when the device is active and the MODE register otherwise.
    if (forBus && !iwm_.isIdle() &&
        (iwm_.control() & 0xC0) == 0xC0 && (low4 & 1))
        bus_.hostWrote(v);
}

uint8_t LironCard::slotRomRead(uint8_t low8)
{
    if (!romLoaded_ || slot_ < 1 || slot_ > 7) return 0xFF;
    return rom_[static_cast<std::size_t>(slot_) * 256 + low8];
}

bool LironCard::peekExpansionRom(uint16_t offset, uint8_t& out) const
{
    if (!romLoaded_ || offset >= kExpansionSize) return false;
    out = rom_[kExpansionBase + offset];
    return true;
}

uint8_t LironCard::expansionRomRead(uint16_t offset)
{
    if (!romLoaded_ || offset >= kExpansionSize) return 0xFF;
    return rom_[kExpansionBase + offset];
}

void LironCard::advanceCycles(int cycles)
{
    if (!romLoaded_ || cycles <= 0) return;
    cycles_ += static_cast<uint64_t>(cycles);
    // Same reason EmulationController ticks the //c+'s IWM once a frame: the
    // drive-disable timer has to drain even while the firmware is off doing
    // something else, or the motor never stops.
    iwm_.tick(cycles_);
}

uint8_t LironCard::ImageUnit::driveControl(uint8_t code, size_t count, const std::vector<uint8_t>& wire, uint8_t unit)
{
    if (!img_) return 0x28;
    if (!processor_) {
        auto processor = std::make_unique<UniDiskProcessor>(*img_);
        if (!processor->start()) return 0x21;
        processor_ = std::move(processor);
    }
    // A downloaded routine that strobes EJECT: the bay gives its disk up as
    // for the SmartPort EJECT call, on the UI thread.
    processor_->setEjectHandler([this] {
        if (owner_ && disk()) owner_->requestGuestEject(bay_, img_->mountId());
    });
    bool last = true;
    bool enabled = owner_->busAddressed();
    for (int i = 0; i < owner_->unitCount_; ++i) {
        const auto& other = owner_->busUnits_[i];
        if (!owner_->bus_.bayAssigned(i)) continue;
        if (i > bay_) last = false;
        if (i < bay_ && other.processor_ && !other.processor_->passesEnable()) enabled = false;
    }
    processor_->setBusInputs(last, enabled, (owner_->iwm_.phases() & 1) != 0);
    const auto status = processor_->control(code, count, wire, unit, lastBlock_);
    if (code == 5 && !status) lastBlock_ = UINT32_MAX;
    return status;
}

void LironCard::onReset()
{
    iwm_.reset();
    for (auto& d : drives_) d.reset();
    active_ = -1;
    // The exchange in flight goes; the chain NUMBERS stay. RESET does not
    // renumber the drives: the firmware's bus reset is a phase pattern it
    // drives itself before its INIT scan ($C9E5), and the IWM's reset leaves
    // every phase low, which is no such pattern. Clearing them here was
    // harmless while every bay took a number (the "count from 1" fallback
    // gave the same map), but not since an empty bay takes none (2026-12-02):
    // a disk in bay 5 numbered 1, a disk put into bay 0 later, Ctrl-Reset —
    // and ProDOS's next call for unit 1 read and WROTE bay 0's disk.
    // [C] Liron ROM: measured, the firmware sends no INIT after a RESET (it
    //     keeps the count in its screen hole), only the command for the
    //     unit number it already holds (`smartport_liron_parity`).
    // [B] liron.sch (steve-chamberlin/fpga-disk-controller @ 31488767, traced
    //     from a board): the DB-19 J6 has no RESET pin, /RES reaches only IC2
    //     and the IWM; Apple IIc Technical Reference 2nd ed. (1987) Table
    //     11-33 p. 379 (page image), the same port on a //c: no RESET line.
    // [C] Liron ROM $C9E5 (BMOW disasm.asm @ 31488767) — the bus reset is
    //     PH0+PH2 on (LDA $C081,X / LDA $C085,X), held $50 × ~1 ms ("Hard reset for 80 ms", [B]
    //     Apple's listing of the //c's version, IIc Technical Reference Manual, 1987, p. 487), then
    //     off, sent only by the INIT scan $CDED: at boot, on an INIT call, when the screen-hole
    //     signature is lost ($CC1B), after a send nobody acknowledged ($CA72, $CA7D).
    // [B] SmartPort TN #2 (September 1989 collection p. 515): INIT
    //     unit 0 resets the whole chain. IIc TRM pp. 123, 274 separates
    //     warm start from boot and shows the DB-19 pinout (Fig. 11-26).
    // [C] With valid screen holes, the Liron ROM keeps addressing the old
    //     unit until a rescan. smartport_liron_parity checks both disks.
    // [F] Confirm retention on physical drives by logging PH0/PH2 and
    //     reading distinct disks after Ctrl-Reset on a //e with a Liron.
    bus_.abortTransaction();
    iwm_.setBusCapture(false);
    busMediaMask_ = 0;
    retargetIwm();
}

void LironCard::onPowerCycle()
{
    onReset();
    for (auto& drive : drives_) drive.reset(/*newMechanism=*/true);
    bus_.reset();   // the drives power up unnumbered, as at a bus reset
    resetDriveProcessors(true);
}

void LironCard::resetDriveProcessors(bool powerCycle)
{
    // [B] IIc Technical Reference 2nd ed. p. 230 (OCR), SmartPort Init:
    // "causing a hardware reset of all devices". Without it, a 65C02 that a
    // downloaded routine had stopped (STP) answered $27 until the card was
    // unplugged. A bus reset keeps the drive's RAM, a downloaded routine
    // included, and moves no head (UniDiskProcessor::busReset).
    for (auto& unit : busUnits_) {
        if (!powerCycle && (!unit.processor_ || unit.processor_->busReset())) continue;
        unit.processor_.reset();
        unit.lastBlock_ = UINT32_MAX;
    }
}

// ── Snapshot / rewind ────────────────────────────────────────────────────
// The IWM's registers and state machine, and the bus transaction in flight.
//
// The Sony MECHANISMS are carried too, as an optional tail (2026-09-06).
// The old note here said they had nothing to resume because the bus
// responder bypasses them — true for a SmartPort session, but with the
// responder off POM2 runs bays 0-1 as Sony mechanisms (its own construct: the
// real firmware has no Sony sector reader), and there the restored IWM walked cells at a
// head position, side and motor state left over from the abandoned future
// (I/O ERROR until the firmware recalibrated). Only the mechanism travels:
// the MEDIA is never captured, the controller clears the rewind ring on a
// 3.5" write instead. Tail is length-prefixed per bay, so a blob without it
// (older build) still loads.

namespace {
constexpr uint8_t kLironBlobMagic[4] = { 'L', 'I', 'R', '2' };
}

void LironCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    uint16_t driveMask = 0;
    for (int i = 0; i < kMaxUnits; ++i)
        // Only a drive running its own 65C02 needs the longer record: marked
        // on the last block alone, every session became LIR3 after one read,
        // and 1.3.2 refuses that magic.
        if (busUnits_[i].processor_) driveMask |= uint16_t(1u << i);
    out.insert(out.end(), kLironBlobMagic, kLironBlobMagic + 4);
    if (driveMask) out.back() = '3';
    std::vector<uint8_t> iwm;
    iwm_.appendSnapshotState(iwm);
    for (int k = 0; k < 4; ++k) out.push_back(static_cast<uint8_t>(iwm.size() >> (8 * k)));
    out.insert(out.end(), iwm.begin(), iwm.end());
    bus_.appendSnapshotState(out);
    out.push_back(static_cast<uint8_t>(active_ + 1));   // -1 → 0
    out.push_back(static_cast<uint8_t>(busMediaMask_));
    for (int d = 0; d < kDrives; ++d) {
        std::vector<uint8_t> mech;
        // The disk's angle (the record's optional tail) only while the bays
        // ARE these mechanisms. With the bus responder on, the chain is
        // intelligent drives and the mechanisms only see the firmware's bus
        // patterns — its presence probe (PH1 + LSTRB) strobes MotorOn into
        // them at every boot scan, and the IWM's walker then seeds an anchor
        // on a disk mounted later — so the tail was written for the default
        // configuration, and 1.3.0, which re-captures this record and
        // compares it byte for byte (SessionCardsCpu.cpp, comparablePart),
        // refused the session. Without it, a restore re-seeds the angle from
        // the IWM's attach cycle, as every restore did before 2026-12-02.
        drives_[static_cast<std::size_t>(d)].appendSnapshotState(mech, /*withAngle=*/!busEnabled_);
        for (int k = 0; k < 4; ++k)
            out.push_back(static_cast<uint8_t>(mech.size() >> (8 * k)));
        out.insert(out.end(), mech.begin(), mech.end());
    }
    // Last tail: the card's OWN emuCycles counter. It is the only clock the
    // IWM ever sees (`iwm_.tick(cycles_)` on every access and every
    // advanceCycles), and it used to survive a rewind untouched: the FSM's
    // `now_` went back with the blob while the card clock stayed in the
    // future, so the very next access handed `sync()` the whole rewind depth
    // to close. The plausibility gate then snapped the timeline forward and
    // threw away the head position this blob exists to preserve — measured at
    // 9.1 ms of a 20 ms PAL frame, under `stateMutex`, for a 10 s scrub.
    for (int k = 0; k < 8; ++k)
        out.push_back(static_cast<uint8_t>(cycles_ >> (8 * k)));
    // Last tail (2026-09-11): the whole media mask. The byte above holds
    // bays 0-7 only, and a chain of fourteen restored from it would see
    // bays 8-13 "change" at the first access and abort the transaction the
    // blob exists to resume.
    for (int k = 0; k < 4; ++k)
        out.push_back(static_cast<uint8_t>(busMediaMask_ >> (8 * k)));
    if (driveMask) {
        byteio::putU16(out, driveMask);
        for (int i = 0; i < kMaxUnits; ++i) {
            if (!(driveMask & (1u << i))) continue;
            const auto& unit = busUnits_[i];
            byteio::putU32(out, unit.lastBlock_);
            std::vector<uint8_t> state;
            if (unit.processor_) unit.processor_->appendState(state);
            byteio::putU32(out, uint32_t(state.size()));
            out.insert(out.end(), state.begin(), state.end());
        }
    }
}

void LironCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    // LIR2 requires the mechanism/clock/media tails. LIR1 predates those
    // tails and accepts their known historical boundaries. Versioning is
    // necessary: a truncated new blob must not masquerade as an old one.
    if (!data || len < 8 || std::memcmp(data, "LIR", 3) != 0) return;
    const bool legacy = data[3] == '1';
    const bool withProcessors = data[3] == '3';
    if (!legacy && !withProcessors && data[3] != '2') return;
    std::size_t i = 4;
    const auto read32 = [&]() {
        uint32_t v = 0;
        for (int k = 0; k < 4; ++k) v |= static_cast<uint32_t>(data[i++]) << (8 * k);
        return v;
    };
    const std::size_t iwmLen = read32();
    if (iwmLen > len - i || (!legacy && iwmLen == 0)) return;
    if (iwmLen && !iwm_.loadSnapshotState(data + i, iwmLen, /*commit=*/false)) return;
    i += iwmLen;
    const std::size_t busOffset = i;
    SmartPortBusDevice busProbe;
    const std::size_t busLen = busProbe.loadSnapshotState(data + i, len - i);
    if (!busLen || busLen > len - i) return;
    i += busLen;
    if (len - i < 2) return;
    const int act = static_cast<int>(data[i++]) - 1;
    unsigned mediaMask = data[i++];
    std::array<std::size_t, kDrives> mechOffset{}, mechLength{};
    // All boundaries are checked before onReset, IWM callbacks, or any
    // drive/cache mutation. Probes have no attached media or host wiring.
    const bool mechanisms = i < len;
    if (!legacy && !mechanisms) return;
    if (mechanisms) {
        Sony35Drive mechanismProbe;
        for (int d = 0; d < kDrives; ++d) {
            if (len - i < 4) return;
            mechLength[d] = read32();
            if (mechLength[d] > len - i) return;
            mechOffset[d] = i;
            if (mechLength[d] &&
                !mechanismProbe.loadSnapshotState(data + i, mechLength[d])) return;
            i += mechLength[d];
        }
    }
    const bool hasClock = len - i >= 8;
    if ((!legacy && len - i < 12) || (len != i && !hasClock)) return;
    uint64_t clock = cycles_;
    if (hasClock) {
        clock = 0;
        for (int k = 0; k < 8; ++k) clock |= static_cast<uint64_t>(data[i++]) << (8 * k);
    }
    if (len - i >= 4) mediaMask = read32();
    else if (len != i) return;

    std::array<uint32_t, kMaxUnits> lastBlocks;
    lastBlocks.fill(UINT32_MAX);
    std::array<std::unique_ptr<UniDiskProcessor>, kMaxUnits> processors;
    if (withProcessors) {
        if (len-i < 2) return;
        const unsigned mask = data[i] | unsigned(data[i+1]) << 8;
        i += 2;
        if (!mask || (mask >> kMaxUnits)) return;
        for (int bay = 0; bay < kMaxUnits; ++bay) {
            if (!(mask & (1u << bay))) continue;
            if (len-i < 8) return;
            lastBlocks[bay] = read32();
            const auto n = read32();
            if (n > len-i || (lastBlocks[bay] != UINT32_MAX && lastBlocks[bay] >= 2880)) return;
            if (n) {
                processors[bay] = std::make_unique<UniDiskProcessor>(images_[bay]);
                if (!processors[bay]->restoreState(data+i, n, busUnits_[bay].processor_.get())) return;
                i += n;
            }
        }
        if (i != len) return;
    }
    onReset();
    for (int bay = 0; bay < kMaxUnits; ++bay) {
        busUnits_[bay].lastBlock_ = lastBlocks[bay];
        busUnits_[bay].processor_ = std::move(processors[bay]);
    }
    // From here on, re-pointing the IWM at a drive is part of the restore,
    // not a wiring event (IWMDevice::setRestoring). Cleared on every exit.
    struct RestoreScope {
        IWMDevice& iwm;
        explicit RestoreScope(IWMDevice& i) : iwm(i) { iwm.setRestoring(true); }
        ~RestoreScope() { iwm.setRestoring(false); }
    } restoreScope(iwm_);
    if (iwmLen) (void)iwm_.loadSnapshotState(data + 8, iwmLen);
    (void)bus_.loadSnapshotState(data + busOffset, busLen);
    active_ = (act >= 0 && act < kDrives) ? act : -1;
    busMediaMask_ = mediaMask;
    for (int d = 0; d < kDrives; ++d)
        if (mechLength[d]) (void)drives_[d].loadSnapshotState(data + mechOffset[d], mechLength[d]);
    // Old LIR1 predates the card-clock tail. Its nested IWM already stores
    // the same CPU-cycle anchor; derive it rather than keeping live time and
    // handing the next tick the entire abandoned rewind depth.
    cycles_ = hasClock ? clock : iwm_.emuCycles();
    retargetIwm();
}

// ── The chain ────────────────────────────────────────────────────────────

void LironCard::onDevsel(uint8_t devsel)
{
    // SEL is HEAD SELECT for the Sony construct, so the enable lines must not pick a
    // mechanism: both land on bay 0.
    //
    // [C] Liron ROM: every packet selects drive 2 ($C80B `LDA $C08B,X`) and
    // names its unit in the header ($C837). The //c+'s hub maps devsel to
    // the drive through its MIG; a Liron has no MIG, and mapping devsel the same way here
    // was one of two bugs the real firmware exposed. Drive selection on this
    // card is the DAISY CHAIN: the second mechanism is never addressed by an
    // enable line at all. Each bay is bound to a bus unit in the constructor
    // and answers by the SmartPort unit number the host's INIT gave it — the
    // bays holding a disk, numbered 1, 2, 3… in bay order (`ImageUnit::
    // joinsChainAtInit`); bay N is unit N+1 only when every bay before it
    // holds a disk.
    const int want = (devsel != 0) ? 0 : -1;
    if (want == active_) return;
    active_ = want;
    retargetIwm();
}

void LironCard::setStandardClock(double hz)
{
    for (auto& d : drives_) d.setStandardClock(hz);
    if (hz > 0.0) stockHz_ = hz;
}

void LironCard::syncHeadSelect()
{
    if (active_ < 0) return;
    drives_[active_].setSel(iwm_.sel());
    drives_[active_].ssW(iwm_.sel());
}

void LironCard::retargetIwm()
{
    // Unlike the //c+ hub there is no 5.25" path to protect here, so the
    // deselected case really does clear the IWM's floppy: a Liron with no
    // drive enabled must read as an empty spindle, not as whatever was
    // under the head last time.
    iwm_.setSony35(active_ >= 0 ? &drives_[active_] : nullptr);
    if (active_ >= 0) {
        drives_[active_].setSel(iwm_.sel());
        drives_[active_].ssW(iwm_.sel());
    }
}

void LironCard::onPhases(uint8_t phases)
{
    if (busLive()) {
        // An intelligent drive on the chain: the phase lines are the bus's
        // control lines, not a stepper's. [C] Liron ROM: PH0 is REQ ($C81F);
        // PH0 + PH2 high with PH1 + PH3 LOW ($C9E5) is the bus reset before an
        // INIT scan — the exact pattern the drives decode (BMOW, "4th
        // Quarter Fumble", 2021), not any state with PH0 and PH2 high.
        if ((phases & 0x0F) == 0x05) { bus_.busReset(); resetDriveProcessors(false); }
        bus_.reqChanged((phases & 0x01) != 0);
        return;
    }
    // Every drive on the chain, selected or not, sees CA0-CA2: they are wired
    // straight through to the connector, and the firmware sets the register
    // address up BEFORE it enables the drive (forwarding only to the active
    // drive left every sense read answering for register 0). But only the
    // ENABLED drive takes an LSTRB command: [B] Apple 699-0452-A 800K ERS
    // sheet 16 § 3.1 (page image), "For any communication with the drive,
    // the /ENBL line must be low". A strobe meant for one bay used to step,
    // start or eject the other too. (These mechanisms are a POM2 construct:
    // a real Liron runs only the SmartPort bus; liron.sch leaves SEL and EN2
    // unwired — DEV § SmartPort 3.5" stack.)
    for (int i = 0; i < kDrives; ++i) {
        auto& d = drives_[static_cast<std::size_t>(i)];
        d.setSel(iwm_.sel());
        d.seekPhaseW(phases, iwm_.emuCycles(), i == active_);
    }
}

// ── Media bays ───────────────────────────────────────────────────────────

namespace {
/// Is this file a 3.5" disk rather than a hard disk? The file decides, not a
/// type selector: a `.woz` is flux, while `.hdv` always names a hard disk
/// even when its payload has the same 800K size as a 3.5-inch floppy.
/// A 2IMG declares its payload size in the header; its file size may include
/// an arbitrarily long trailer. Other images past 1 MiB are hard disks.
bool looksLike35(const std::string& path)
{
    std::string ext = pom2::utf8(pom2::fsPath(path).extension());
    for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".hdv") return false;
    // A .woz goes to the 3.5" loader WHATEVER it says it is: "not 3.5" here
    // means "a hard disk", and a 5.25" capture read as raw blocks would be
    // worse. Disk35Image refuses it by its INFO disk type, with the message
    // that says where it belongs (it did not until 2026-12-03).
    if (ext == ".woz" || ext == ".moof") return true;
    if (ext == ".2mg" || ext == ".2img") return classifyDiskForSlot(path) == DiskSlotClass::Sony35;
    std::error_code ec;
    const auto size = std::filesystem::file_size(pom2::fsPath(path), ec);
    return !ec && size <= 1024u * 1024u;
}

/// `looksLike35` on what phase 1 read, so phase 2 asks the file system
/// nothing: the extension, a 2IMG header's payload length, the size read.
/// -1: a 2IMG whose header does not hold — left to `mountBay`.
int looksLike35Read(const std::string& path, const std::vector<uint8_t>& bytes)
{
    std::string ext = pom2::utf8(pom2::fsPath(path).extension());
    for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".hdv") return 0;
    if (ext == ".woz" || ext == ".moof") return 1;   // the loader sorts a 5.25" WOZ out (looksLike35)
    if (ext == ".2mg" || ext == ".2img") {
        if (bytes.size() < 64 || std::memcmp(bytes.data(), "2IMG", 4) != 0) return -1;
        const std::uint64_t off = bytes[24] | (bytes[25] << 8) | (bytes[26] << 16) |
                                  (static_cast<std::uint64_t>(bytes[27]) << 24);
        const std::uint64_t len = pom2::twoImgDataLength(bytes.data());
        if (off < 52 || len == 0 || off > bytes.size() || off + len > bytes.size()) return -1;
        return len == 819200 || len == 409600 || len == 1474560;   // classifyDiskForSlot
    }
    return bytes.size() <= 1024u * 1024u;
}
}  // namespace

// The 3.5" that just loaded into bay `b` retires the hard disk that was
// there; shared by `mountBay` and `adoptBay`.
bool LironCard::retireBlockFor35(std::size_t b, std::string& errOut)
{
    Block512Backing& blk = blocks_[b];
    if (!blk.isLoaded()) return true;
    if (blk.hasUnsavedChanges() && blk.isWriteBackEnabled() &&
        !blk.isMediumLocked() && !blk.saveDirty()) {
        errOut = "unsaved changes on unit " + std::to_string(b) +
                 " could not be written: " + blk.lastError();
        images_[b].eject();
        // The 3.5" just loaded told the drive and the bus a disk arrived;
        // tell them it left again, or the Sony's DSKCHG latch reads "disk
        // in place" over an empty bay (bug hunt 2026-12-17).
        busUnits_[b].mediaChanged();
        if (b < static_cast<std::size_t>(kDrives)) drives_[b].notifyMediaChange();
        return false;
    }
    blk.eject();
    return true;
}

MediaBayInfo LironCard::bayInfo(int bay) const
{
    MediaBayInfo info;
    if (bay < 0 || bay >= kMaxUnits) return info;
    const auto b = static_cast<std::size_t>(bay);
    const Block512Backing& blk = blocks_[b];
    if (blk.isLoaded()) {
        info.kindLabel         = "ProDOS HDV";
        info.path              = blk.path();
        if (!blk.divertedFrom().empty()) info.divertedTo = blk.path();
        info.divertedFrom      = blk.divertedFrom();
        info.hostFolder        = blk.hostFolder();
        info.folderSync        = blk.folderSync();
        info.lastError         = blk.lastError();
        info.blockCount        = static_cast<uint32_t>(blk.blockCount());
        info.loaded            = true;
        info.busy              = blk.isBusy();
        info.writeProtected    = blk.isWriteProtected();
        info.fileWriteProtected = blk.isWriteProtected();
        info.writeBackEnabled  = blk.isWriteBackEnabled();
        info.hasUnsavedChanges = blk.hasUnsavedChanges();
        info.unsavedBlocks     = blk.dirtyBlockCount();
        info.supportsWriteBack = blk.canWriteBack();
        info.persistenceState  = blk.persistenceState();
        info.persistenceError  = blk.persistenceError();
        info.mountId           = blk.mountId();
        return info;
    }
    const Disk35Image& img = images_[b];
    info.kindLabel         = !img.isLoaded() ? "UniDisk intelligent or SmartPort HD"
        : img.blockCount() == Disk35Image::kBlockCount400 ? "UniDisk 3.5 (intelligent SmartPort, 400K)"
        : img.blockCount() == Disk35Image::kBlockCount    ? "UniDisk 3.5 (intelligent SmartPort, 800K)"
        :                                                   "UniDisk 3.5 (intelligent SmartPort)";
    info.path              = img.path();
    if (img.persistedPath() != img.path()) info.divertedTo = img.persistedPath();
    info.lastError         = img.lastError().empty() ? blk.lastError() : img.lastError();
    info.blockCount        = img.isLoaded() ? img.blockCount() : 0;
    info.loaded            = img.isLoaded();
    info.acceptsSony35OrHdv = !img.isLoaded();
    info.mountId           = img.mountId();
    info.writeProtected    = img.isWriteProtected();
    info.fileWriteProtected = img.isFileWriteProtected();
    info.writeBackEnabled  = img.isWriteBackEnabled();
    info.hasUnsavedChanges = img.hasUnsavedChanges();
    info.supportsWriteBack = true;
    if (img.isLoaded()) {
        const auto p = img.persistence();
        info.persistenceState = p.state;
        info.persistenceError = p.error;
    }
    return info;
}

bool LironCard::dropBay(int bay)
{
    const auto b = static_cast<std::size_t>(bay);
    Block512Backing& blk = blocks_[b];
    if (blk.isLoaded()) {
        // Same save-on-eject policy as ProDOSHardDiskCard::ejectDrive, and
        // `isMediumLocked()` for the same reason: a notch flipped on the
        // mounted image must not drop blocks the guest already wrote.
        if (blk.hasUnsavedChanges() && blk.isWriteBackEnabled() &&
            !blk.isMediumLocked() && !blk.saveDirty())
            return false;
        blk.eject();
    }
    Disk35Image& img = images_[b];
    if (img.isLoaded()) {
        // Refuse the eject when the save fails, exactly as every sibling does
        // (`DiskIICard::ejectDisk`, `SmartPort35Unit::eject`,
        // `EmulationController::eject35`): `Disk35Image::eject()` drops
        // `blocks_`, which is the ONLY copy of everything the guest wrote since
        // the mount. Keeping the medium mounted and dirty lets the user fix
        // the cause and retry — or turn write-back off, which makes
        // `saveDirty` a successful no-op.
        if (img.hasUnsavedChanges() && img.isWriteBackEnabled() &&
            !img.isMediumLocked() && !img.saveDirty())
            return false;
        img.eject();
    }
    busUnits_[b].mediaChanged();
    if (bay < kDrives) drives_[b].notifyMediaChange();
    return true;
}

bool LironCard::mountBay(int bay, const std::string& path, std::string& errOut)
{
    // Only a bay the chain carries: a medium past `unitCount_` would sit
    // where the guest cannot see it and the host panels do not look.
    if (bay < 0 || bay >= unitCount_) { errOut = "no such bay"; return false; }
    const auto b = static_cast<std::size_t>(bay);
    Disk35Image&     img = images_[b];
    Block512Backing& blk = blocks_[b];
    // LOAD FIRST, then retire the other kind: a file that turns out not to
    // mount must leave the bay's disk where it was. Each loader flushes an
    // outgoing medium of its own kind itself (`saveDirty` first).
    bool as35 = false;
    if (looksLike35(path)) {
        if (img.loadFile(path)) {
            as35 = true;
            // The drive has to be told, or its cached bit-cell stream still
            // holds the previous disk — and the firmware's media-change probe
            // never fires.
            busUnits_[b].mediaChanged();
            if (bay < kDrives) drives_[b].notifyMediaChange();
        } else {
            // Small but not an 800K 3.5" (a 140K or 400K ProDOS volume, say):
            // a block device takes any whole number of blocks.
            errOut = img.lastError();
            std::string ext = pom2::utf8(pom2::fsPath(path).extension());
            for (char& c : ext)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (ext == ".moof" || ext == ".woz") return false;
        }
    }
    if (!as35) {
        const bool hadHard = blk.isLoaded();
        if (!blk.loadImage(path)) {
            if (!blk.lastError().empty()) errOut = blk.lastError();
            return false;
        }
        // The 3.5" that was in the bay leaves now that its successor loaded.
        if (img.isLoaded()) {
            if (img.hasUnsavedChanges() && img.isWriteBackEnabled() &&
                !img.isMediumLocked() && !img.saveDirty()) {
                if (!hadHard) blk.eject();
                errOut = "unsaved changes on unit " + std::to_string(bay) +
                         " could not be written: " + img.lastError();
                return false;
            }
            img.eject();
            busUnits_[b].mediaChanged();
            if (bay < kDrives) drives_[b].notifyMediaChange();
        }
    } else if (!retireBlockFor35(b, errOut)) {
        return false;   // …and the hard disk that was there, likewise
    }
    errOut.clear();
    return true;
}

bool LironCard::adoptBay(int bay, Block512Backing::PreparedImage&& prepared,
                         std::string& errOut)
{
    errOut.clear();
    if (bay < 0 || bay >= unitCount_) { errOut = "no such bay"; return false; }
    const auto b = static_cast<std::size_t>(bay);
    const int as35 = looksLike35Read(prepared.path, prepared.bytes);
    if (as35 < 0) return false;   // declined, EMPTY error: the caller's mountBay
    if (as35 > 0) {
        // `mountBay`'s 3.5" branch on phase 1's bytes and its claim on the
        // file (MediaFileLock.h): nothing read, nothing claimed under the lock.
        Disk35Image& img = images_[b];
        const std::string path = prepared.path;
        if (!img.loadPrepared(std::move(prepared.bytes), path, !prepared.hostWritable,
                              &prepared.hold)) {
            std::string ext = pom2::utf8(pom2::fsPath(path).extension());
            for (char& c : ext)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            // A flux image that is no 3.5" is refused, as `mountBay` refuses
            // it; a small one that is no 3.5" is a block device, which
            // `mountBay` mounts — declined with an empty error.
            if (ext == ".moof" || ext == ".woz") errOut = img.lastError();
            return false;
        }
        busUnits_[b].mediaChanged();
        if (bay < kDrives) drives_[b].notifyMediaChange();
        return retireBlockFor35(b, errOut);
    }
    // ADOPT FIRST, then retire the 3.5", as `mountBay`: an image the store
    // refuses must leave the bay's disk where it was.
    Disk35Image&     img = images_[b];
    Block512Backing& blk = blocks_[b];
    const bool hadHard = blk.isLoaded();
    if (!blk.adoptImage(std::move(prepared))) {
        errOut = blk.lastError().empty() ? std::string("image could not be adopted")
                                         : blk.lastError();
        return false;
    }
    if (img.isLoaded()) {
        if (img.hasUnsavedChanges() && img.isWriteBackEnabled() &&
            !img.isMediumLocked() && !img.saveDirty()) {
            if (!hadHard) blk.eject();
            errOut = "unsaved changes on unit " + std::to_string(bay) +
                     " could not be written: " + img.lastError();
            return false;
        }
        img.eject();
        busUnits_[b].mediaChanged();
        if (bay < kDrives) drives_[b].notifyMediaChange();
    }
    return true;
}

bool LironCard::ejectBay(int bay)
{
    if (bay < 0 || bay >= kMaxUnits) return false;
    return dropBay(bay);
}

bool LironCard::prepareEjectBay(int bay, Block512Backing::PendingWriteBack& out,
                                std::string& errOut)
{
    errOut.clear();
    if (bay < 0 || bay >= kMaxUnits) return false;
    Block512Backing& blk = blocks_[static_cast<std::size_t>(bay)];
    if (!blk.isLoaded()) return false;   // a 3.5" (or nothing): one-phase
    if (blk.hasUnsavedChanges() && blk.isWriteBackEnabled() && !blk.isMediumLocked())
        out = blk.takeDetachWriteBack(std::move(out.dirtyBytes));   // phase 0's buffer
    return true;
}

void LironCard::restoreBayDirty(int bay, const std::vector<uint32_t>& indices)
{
    if (bay < 0 || bay >= kMaxUnits) return;
    blocks_[static_cast<std::size_t>(bay)].restoreDirty(indices);
}

bool LironCard::prepareFlushBay(int bay, PendingBayFlush& out,
                                std::string& errOut)
{
    errOut.clear();
    out = PendingBayFlush{};
    if (bay < 0 || bay >= kMaxUnits) { errOut = "no such bay"; return false; }
    // A hard disk flushes its dirty blocks inline (empty error → fallback).
    if (blocks_[static_cast<std::size_t>(bay)].isLoaded()) return false;
    Disk35Image& img = images_[static_cast<std::size_t>(bay)];
    // The move half of "move out": `takeWriteBack` serialises the whole file
    // and retires the dirty flag under the caller's lock, atomically with the
    // capture. Nothing dirty (or write-back off) is a successful no-op with
    // `valid == false`, exactly as `flushBay` returning true is.
    Disk35Image::PendingWriteBack pending = img.takeWriteBack();
    if (!pending.error.empty()) {
        errOut = pending.error;
        img.restoreDirtyFor(pending.lineage);
        return false;
    }
    out.valid = pending.valid;
    out.seq   = pending.seq;
    out.lineage = pending.lineage;
    out.path  = std::move(pending.path);
    out.bytes = std::move(pending.bytes);
    out.bitstream = std::move(pending.bitstream);
    out.mounted = pending.mounted;
    return true;
}

void LironCard::restoreFlushBayDirty(int bay, uint64_t lineage)
{
    if (bay < 0 || bay >= kMaxUnits) return;
    (void)images_[static_cast<std::size_t>(bay)].restoreDirtyFor(lineage);
}

void LironCard::noteFlushBayDiversion(int bay, uint64_t lineage,
                                      const std::string& path)
{
    if (bay < 0 || bay >= kMaxUnits) return;
    images_[static_cast<std::size_t>(bay)].noteDiversionFor(lineage, path);
}

bool LironCard::flushBay(int bay, std::string& errOut)
{
    errOut.clear();
    if (bay < 0 || bay >= kMaxUnits) { errOut = "no such bay"; return false; }
    Block512Backing& blk = blocks_[static_cast<std::size_t>(bay)];
    if (blk.isLoaded()) {
        if (!blk.hasUnsavedChanges() || blk.saveDirty()) return true;
        errOut = blk.lastError().empty() ? std::string("write-back failed") : blk.lastError();
        return false;
    }
    Disk35Image& img = images_[static_cast<std::size_t>(bay)];
    if (!img.isLoaded() || !img.hasUnsavedChanges()) return true;
    if (!img.saveDirty()) {
        errOut = img.lastError();
        if (errOut.empty()) errOut = "3.5-inch write-back failed";
        return false;
    }
    return true;
}

void LironCard::setBayWriteBack(int bay, bool on)
{
    if (bay < 0 || bay >= kMaxUnits) return;
    // Both kinds: the restore sets the opt-in before it knows what the file
    // will turn out to be.
    images_[static_cast<std::size_t>(bay)].setWriteBackEnabled(on);
    blocks_[static_cast<std::size_t>(bay)].setWriteBackEnabled(on);
}

void LironCard::setBayHostWriteProtected(int bay, bool on)
{
    if (bay < 0 || bay >= kMaxUnits) return;
    const auto b = static_cast<std::size_t>(bay);
    if (images_[b].isLoaded()) images_[b].setHostWriteProtected(on);
    if (blocks_[b].isLoaded()) blocks_[b].setHostWriteProtected(on);
}

std::vector<Block512Backing*> LironCard::blockBackings()
{
    std::vector<Block512Backing*> out;
    out.reserve(kMaxUnits);
    for (auto& b : blocks_) out.push_back(&b);
    return out;
}

}  // namespace pom2
