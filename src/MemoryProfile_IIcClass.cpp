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

#include "MemoryProfile_IIcClass.h"

#include "Memory.h"

#include "SmartPortBusPort.h"

#include "IWMDevice.h"
#include "SmartPortHub.h"

#include <algorithm>
#include <cstring>

IIcClassProfile::IIcClassProfile(const uint8_t* payload, std::size_t payloadSize,
                                 const uint8_t* altBank16k,
                                 pom2::IWMDevice* iwm, pom2::SmartPortHub* hub,
                                 bool iwmAuthoritative)
    : iwm_(iwm), hub_(hub), iwmAuthoritative_(iwmAuthoritative)
{
    // [B] Apple IIc Technical Note #7, Existing Versions (Nov. 1988):
    // $FBBF in bank 0 identifies revisions $FF/$00/$03/$04 and Plus $05.
    // [C] apple2cp.rom reads $05 at file offset $3BBF.
    if (payloadSize > 0x3bbf && payload[0x3bbf] == 0x05) {
        isPlus_ = true;
    }
    // Stash bank 1 (upper 16 KB) for the $C028 ROMBANK toggle. Only
    // 32 KB dumps provide it; 16 KB rev-255 //c passes nullptr and the
    // alt-firmware read paths stay inert (hasAltBank_ == false).
    if (altBank16k) {
        std::copy(altBank16k, altBank16k + 0x4000, altFirmware_.begin());
        hasAltBank_ = true;
    }
}

bool IIcClassProfile::romBankToggle()
{
    // [B] Apple IIc Technical Reference Manual (© 1984, 1986; printing of
    // March 1987) App. F pp. 354 and 364 (OCR): "The Apple IIc with 32K of ROM
    // uses $C028 to switch in or out the extra 16K of ROM"; "uses address
    // $C028 to toggle between its two 16K banks". The same rule, page image,
    // Second Edition (© 1989, for the IIc Plus) App. D p. 462: "Apple IIc
    // versions with 32 KB of ROM—including the Apple IIc Plus—use $C028 to
    // switch in or out the extra 16 KB of ROM".
    // Any $C02x does it, [B] by inference: IOU pin 7 RA14 is "derived from
    // Cassette Out signal (CASSO)" (Second Edition Table 11-11 p. 322, page
    // image), and all of $C02X is one CASSO toggle (Sather UtA IIe Table 2.1
    // p. 2-13). [D] MAME `apple2e.cpp:1895-1912` @ mame0289: the same.
    romBank_ = !romBank_;
    // When ROMSWITCH transitions back to bank 0 the MIG state machine
    // resets — page cursor to 0, internal-drive + 3.5"-select cleared
    // (the hub recomputes the active floppy on its next access). RAM
    // contents survive ([D] MAME `apple2e.cpp:1904-1910 @ mame0289`).
    // MAME gates this MIG reset on `m_isiicplus` (do_io:1905-1910 @ mame0289): the MIG
    // gate-array only exists on the //c+. A plain 32 KB //c (rev 0/3/4) has
    // an alt bank but no MIG, so it must not poke MIG/hub state.
    if (isPlus_ && !romBank_) {
        migPage_ = 0;
        // MAME clears the STATE, not just the wire: `m_intdrive = false;
        // m_35sel = false;` are the same variables recalc_active_device()
        // reads. POM2 keeps a private copy of intdrive (it is what
        // appendSnapshotState serialises) next to the hub's, and only the
        // hub's was being cleared here — so after any $C028 →bank-0 edge
        // the profile still claimed "internal 3.5-inch drive selected" while the hub
        // routed to nothing, and the snapshot recorded that stale claim.
        migIntDrive_ = false;
        mig35Sel_    = false;
        if (hub_) {
            hub_->setMigIntDrive(false);
            hub_->setMig35Sel(false);
        }
    }
    return true;
}

void IIcClassProfile::onResetSoftSwitches(bool warm)
{
    // A warm reset (the RESET key) does NOT switch the ROM bank or drop the
    // MIG drive selects — MAME's reset_w leaves m_romswitch / m_intdrive /
    // m_35sel alone, and the ROM proves it: bank 1's RESET vector is a
    // `STA $C028 / JMP $FA62` stub at $C788 (apple2c-32Kv0.rom,
    // apple2cp.rom) that is only reachable if bank 1 is still mapped. That
    // stub's bank-0 toggle then clears the selects (romBankToggle).
    // [B] IIc TechRef 2nd ed. Table 11-15 p. 328 (page image): the MIG's
    // RESET* pin is "System reset or ROM address 14" — the chip is held reset
    // by RESET and whenever bank 0 is mapped, so the selects drop either way;
    // POM2 drops them at the bank-0 edge, which the bank-1 RESET stub reaches
    // at once. [F] Whether HDSEL (pin 19, a latched output) clears under
    // reset: POM2 keeps it. Settled by: a scope on pin 19 across Ctrl-Reset
    // with the 3.5" head 1 selected.
    if (warm) {
        if (extPort_) extPort_->reset();
        return;
    }
    romBank_ = false;
    // The hub's copies of the MIG drive selects are cleared by
    // SmartPortHub::reset(); these private ones must follow, as they do on a
    // bank-0 edge (romBankToggle). They are what the snapshot serialises, so
    // a reset taken with $CE40 / $CC80 set left them stale, and a restore
    // wrote the stale selection back into the hub (bug hunt 2026-09-29).
    migIntDrive_ = false;
    mig35Sel_    = false;
    migHdSel_    = false;
    // A reset mid-transaction leaves the external drive waiting for bytes
    // that will never come; it starts over with the machine.
    if (extPort_) extPort_->reset();
}

bool IIcClassProfile::servesExternalSmartPort()
{
    // The plain 32 KB //c, with a device on its port ([C] 3420033a.256). Its bank-0 $C500 page
    // is the real controller firmware (the Liron's entry code, relocated) and its
    // bank 1 the SmartPort bus code ($C897, 50 polls); with something answering on the bus,
    // that firmware enumerates and boots the drive itself, and the
    // host-served substitute must stay out of its way.
    // …and the //c+ as well: its own firmware probes the rear connector for
    // an intelligent device at boot ([C] apple2cp.rom $F223 in bank 1, the same 50-poll
    // scan), and boots or lists what answers. With a device answering, the
    // real $C500 must run, not the substitute.
    return hasAltBank_ && extPort_ && extPort_->live();
}

// Memory's IWM seam lives with the //c-class code that drives the chip.
void Memory::setIWM(pom2::IWMDevice* iwm)
{
    iwmDevice = iwm;
    if (iicProfile_) iicProfile_->setIwm(iwm);
    // Called from IWMDevice::tick(), under stateMutex like every access.
    if (iwm) iwm->setStockSpan([this](uint64_t from, uint64_t to) {
        return stockCyclesBetween(from, to);
    });
}

bool IIcClassProfile::peekServesExternalSmartPort() const
{
    return hasAltBank_ && extPort_ && extPort_->peekLive();
}

bool IIcClassProfile::iwmRoutedTo35() const
{
    return hub_ && hub_->active35Selected();
}

bool IIcClassProfile::ioReadIWM(uint16_t addr, uint64_t cyc, uint8_t& out)
{
    // Plain //c: the external SmartPort port answers its own traffic and
    // nothing else (see IIcExternalSmartPort). The machine's shared IWM
    // stays untouched here — `iic_diskii_no_iwm_conflict` pins why.
    if (hasAltBank_ && !isPlus_ && extPort_)
        return extPort_->read(static_cast<uint8_t>(addr & 0xF), cyc, out);
    // $C0E0-$C0EF on-board IWM ([D] MAME wires A2BUS_IWM at sl6 for 32 KB
    // //c-class — see `apple2e.cpp:5333-5357 @ mame0289` + `:6396-6410 @ mame0289`). The
    // slot-6 DiskIICard still observes the access for motor sound /
    // turbo / head tracking; the **value** returned to the CPU is the
    // IWM's when authoritative.
    //
    // **//c+ ONLY.** MAME wires its IWM as *the* slot-6 controller,
    // replacing the Disk II. POM2 does not: the DiskIICard stays
    // authoritative for 5.25" (see iwmAuthoritative_), so mirroring here
    // adds a *second* controller on the same soft switches without
    // supplying the data path — and the IWM's phase/motor handling then
    // fights the DiskIICard's over one drive. On a plain //c that
    // corrupts the head position and DOS 3.3 RWTS falls into endless
    // seek/retry storms ($B948-$B956, head oscillating track N<->0):
    // Print Shop could not save its setup or load its print overlay, so
    // printing silently produced nothing. The IWM is only needed where
    // it actually owns a drive — the //c+ MIG / Sony 3.5" path — hence
    // the isPlus_ gate. Pinned by `iic_diskii_no_iwm_conflict`.
    if (!hasAltBank_ || !iwm_ || !isPlus_) return false;
    iwm_->tick(cyc);
    const uint8_t v = iwm_->read(static_cast<uint8_t>(addr & 0xF));
    // The IWM's value is returned ONLY while the hub routes to a 3.5"
    // Sony drive — the one device this IWM actually owns. For everything
    // else (5.25" selected, or nothing selected during the firmware's
    // boot drive-scan) the DiskIICard LSS answers: the 2026-07 bug hunt
    // showed the IWM's bit-cell walker mis-frames DOS 3.3 RWTS reads
    // enough that a SAVE on the //c+ ended in I/O ERROR (write-verify
    // re-reads through the walker), while the full boot + write
    // round-trip is clean through the LSS. This is POM2's split of
    // MAME's single-controller model (apple2e.cpp recalc_active_device
    // hands m_cur_floppy to ONE iwm): each drive class keeps the
    // controller that owns it.
    // The rear connector's SmartPort device, on the //c+'s own IWM: while
    // the firmware addresses the bus (or a transaction is in flight) the
    // port answers with the Sony-select path off; Sony sense probes must
    // not be answered by the intelligent device on the same connector.
    if (extPort_) extPort_->setUpstreamSonyEnabled(hub_ && hub_->active35Selected());
    if (extPort_ && !mig35Sel_ && extPort_->sharedAfterRead(*iwm_, static_cast<uint8_t>(addr & 0xF), v, out)) return true;
    if (iwmAuthoritative_ && hub_ && hub_->active35Selected()) {
        out = v;
        return true;
    }
    // Shadow: IWM state advanced (the firmware's status probes and the
    // MIG handshake still see a live chip), but the byte returned to the
    // CPU comes from the slot-6 DiskIICard LSS path (caller falls
    // through).
    return false;
}

bool IIcClassProfile::ioWriteIWM(uint16_t addr, uint8_t value, uint64_t cyc)
{
    if (hasAltBank_ && !isPlus_ && extPort_)
        return extPort_->write(static_cast<uint8_t>(addr & 0xF), value, cyc);
    // //c+ only — see the rationale in ioReadIWM above.
    if (!hasAltBank_ || !iwm_ || !isPlus_) return false;
    iwm_->tick(cyc);
    if (extPort_) extPort_->setUpstreamSonyEnabled(hub_ && hub_->active35Selected());
    const bool forBus = extPort_ && !mig35Sel_ && extPort_->sharedWantsWrite(*iwm_);
    iwm_->setBusCapture(forBus);
    iwm_->write(static_cast<uint8_t>(addr & 0xF), value);
    if (extPort_) extPort_->sharedAfterWrite(*iwm_, static_cast<uint8_t>(addr & 0xF),
                                             value, forBus);
    return forBus || (iwmAuthoritative_ && hub_ && hub_->active35Selected());
}

bool IIcClassProfile::internalRomRead(uint16_t addr, uint8_t floatBus, uint8_t& out)
{
    // //c+ MIG window ($CC00/$CE00) when bank 1 (ROMSWITCH) is active —
    // [D] MAME `apple2e.cpp:3198-3203 c800_b2_int_r` @ mame0289, gated `m_isiicplus &&
    // m_romswitch`. Plain //c rev-0/3/4 also has a bank 1 (alt firmware)
    // but NO MIG — its reads must return ROM bytes (D-2-2).
    if (isPlus_ && romBank_) {
        if (addr >= 0xCC00 && addr <= 0xCCFF) {
            out = migRead(static_cast<uint16_t>(addr - 0xCC00), floatBus);
            return true;
        }
        if (addr >= 0xCE00 && addr <= 0xCEFF) {
            out = migRead(static_cast<uint16_t>(addr - 0xCC00), floatBus);
            return true;
        }
    }
    // Bank-1 alt firmware bytes (plain //c rev-0/3/4 AND //c+ outside the
    // MIG windows). Bank 0 → caller returns its internal I/O ROM.
    if (hasAltBank_ && romBank_) {
        out = altFirmware_[addr - 0xC000];
        return true;
    }
    return false;
}

bool IIcClassProfile::internalRomWrite(uint16_t addr, uint8_t value)
{
    // //c+ MIG window writes ([D] MAME `apple2e.cpp:3238-3241 @ mame0289`, gated
    // `m_isiicplus && m_romswitch`): drive enable/disable, IWM reset,
    // MIG RAM cache. Plain //c bank-1 writes fall through and are
    // absorbed by the caller (ROM is read-only on real silicon).
    if (isPlus_ && romBank_) {
        if (addr >= 0xCC00 && addr <= 0xCCFF) {
            migWrite(static_cast<uint16_t>(addr - 0xCC00), value);
            return true;
        }
        if (addr >= 0xCE00 && addr <= 0xCEFF) {
            migWrite(static_cast<uint16_t>(addr - 0xCC00), value);
            return true;
        }
    }
    return false;
}

bool IIcClassProfile::languageCardRomRead(uint16_t addr, uint8_t& out)
{
    // //c ROMBANK alt firmware overrides motherboard ROM at $D000-$FFFF.
    // The LC RAM path is unaffected ([D] MAME apple2e.cpp:1764-1778 @ mame0289).
    if (hasAltBank_ && romBank_) {
        out = altFirmware_[addr - 0xC000];
        return true;
    }
    return false;
}

uint8_t IIcClassProfile::migRead(uint16_t migOffset, uint8_t floatBus)
{
    // Port of [D] MAME `apple2e.cpp:617-660 apple2e_state::mig_r` @ mame0289
    // (the RAM index additionally masked to the array).
    // [B] IIc TechRef 2nd ed. Tables 11-15 p. 328 and 11-24 p. 346 (page
    // images): a 2 KB RAM whose A0-A4 are the system's and whose A5-A10 come
    // from the MIG, so 64 pages of 32 bytes. The step and the reset of the
    // page are not in the manual: [D], and [C] below.
    // [C] IIc Plus alternate ROM $EE68 reads $CEA0 once, then $CE20 62 times.
    // Side-effects on read are part of the MIG contract — the firmware
    // walks the MIG RAM page cursor and flips 3.5" head select through
    // them.
    // [F] $CCC0 on a READ: the ROM does `LDA $CCC0` for a unit other than 1
    // ([C] $E9D4, $EEC4), where unit 1 gets `STA $CC80`: it expects a read to
    // release the internal drive as a write does. POM2 and MAME act on the
    // write only. The MIG does get R/W ([B] Fig. 11-58 sheet 5 p. 416, page
    // image, pin 9), and $CE40 / $CE60 do one thing read and another written,
    // so it could go either way; M.G.'s MIG notes (2018-08-01) infer
    // "write only" from the ROM too, with no test of the read.
    // The dispatcher ($E411) and $E6A9 call $E4F2 first, which
    // writes $CCC0, so nothing was seen to depend on the read. Settled by:
    // STA $CC80, LDA $CCC0 in bank 1 on a real //c+, then the INTEN* pin (16).
    // The composed index is masked (not just the page cursor) so migRam_
    // can never be indexed past its end however migPage_ was set.
    if (migOffset >= 0x200 && migOffset < 0x220) {
        return migRam_[(migPage_ + (migOffset & 0x1F)) & 0x7FF];
    }
    if (migOffset >= 0x220 && migOffset < 0x240) {
        const uint8_t rv = migRam_[(migPage_ + (migOffset & 0x1F)) & 0x7FF];
        migPage_ = static_cast<uint16_t>((migPage_ + 0x20) & 0x7FF);
        return rv;
    }
    if (migOffset >= 0x240 && migOffset < 0x260) {
        migHdSel_ = false;       // 3.5" head 0
        if (hub_) hub_->setMigHdSel(false);
    }
    if (migOffset >= 0x260 && migOffset < 0x280) {
        migHdSel_ = true;        // 3.5" head 1
        if (hub_) hub_->setMigHdSel(true);
    }
    if (migOffset >= 0x2A0 && migOffset < 0x2C0) {   // a 32-byte block: see migWrite
        migPage_ = 0;
    }
    return floatBus;
}

void IIcClassProfile::migWrite(uint16_t migOffset, uint8_t value)
{
    // MAME mig_w, with external-select polarity checked against the //c+ ROM.
    // Each control is a 32-byte block: [B] Apple IIc Technical Reference 2nd
    // ed. Table 11-15 p. 328 (page image) gives the MIG address pins A5, A6,
    // A7, A9, A10 and A11 only — no A0-A4 (and no A8: [F] read as a typo,
    // POM2 decodes $CCxx and $CExx only; settled by probing $CF00-$CF1F in
    // bank 1 on a real //c+). [D] KEGS moremem.c mig_read/mig_write @
    // d8f405ca decode `loc & 0xfe0`; MAME apple2e.cpp:666/719 @ mame0289 tests
    // single bytes, as POM2 did until 2026-12-22. In those two blocks the shipped ROM uses only the
    // first byte.
    if (migOffset >= 0x40 && migOffset < 0x60) {
        // IWM reset ([D] MAME `apple2e.cpp:666-669 @ mame0289`). The //c+ alt firmware
        // writes here on every boot; without it stale mode/control/whd
        // state leaks into the fresh IWM probe sequence (E-5-4).
        if (iwm_) iwm_->reset();
        return;
    }
    if (migOffset >= 0x80 && migOffset < 0xA0) {
        migIntDrive_ = true;
        if (hub_) hub_->setMigIntDrive(true);
        return;
    }
    if (migOffset >= 0xC0 && migOffset < 0xE0) {
        migIntDrive_ = false;
        if (hub_) hub_->setMigIntDrive(false);
        return;
    }
    if (migOffset >= 0x200 && migOffset < 0x220) {
        migRam_[(migPage_ + (migOffset & 0x1F)) & 0x7FF] = value;
        return;
    }
    if (migOffset >= 0x220 && migOffset < 0x240) {
        migRam_[(migPage_ + (migOffset & 0x1F)) & 0x7FF] = value;
        migPage_ = static_cast<uint16_t>((migPage_ + 0x20) & 0x7FF);
        return;
    }
    // [C] //c+ ROM bank 1: STA $CE40 selects the external 3.5" ($E503, $E63F); STA $CE60 releases
    // it: for the internal 3.5" ($E4F8), between two probes ($E636), for the 5.25" ($F54C).
    // [B] IIc Technical Reference 2nd ed. Table 11-15 p. 328 (page image):
    // pin 18 3.5 DRIVE* is active low.
    // [D] KEGS-universal moremem.c mig_write @ d8f405ca agrees ($CE40 "Set 3.5
    // signal on db19"); MAME apple2e.cpp:704-716 @ mame0289 has the levels
    // reversed, and copying it kept the real firmware from finding any Sony
    // on the rear port. ROMBANK's reset still deselects 3.5" for DOS RWTS.
    if (migOffset >= 0x240 && migOffset < 0x260) {         // select Apple 3.5"
        mig35Sel_ = true;
        if (hub_) hub_->setMig35Sel(true);
        return;
    }
    if (migOffset >= 0x260 && migOffset < 0x280) {         // select Apple 5.25"
        mig35Sel_ = false;
        if (hub_) hub_->setMig35Sel(false);
        return;
    }
    if (migOffset >= 0x2A0 && migOffset < 0x2C0) {
        migPage_ = 0;
        return;
    }
    // Other offsets: NOP.
}

// ─────────────────────────────────────────────────────────────────────────
// Snapshot / rewind — MIG gate array (//c+ only)
// ─────────────────────────────────────────────────────────────────────────

namespace {
constexpr uint8_t kMigBlobMagic[4] = { 'M', 'I', 'G', '1' };
constexpr size_t  kMigBlobBytes    = 4 + 2 + 0x800;   // magic + page + RAM
// Optional v1.1 tail: romBank_ + migIntDrive_ + migHdSel_. Old blobs end
// at kMigBlobBytes and keep the live values for these three.
constexpr size_t  kMigBlobTail     = 3;
// v1.3 tail, after the external port's section: the external-3.5" select
// (2026-09-17). Self-identifying, so an older blob just keeps the live value.
constexpr uint8_t kSel35Magic[3]   = { 'S', '3', '5' };
}  // namespace

void IIcClassProfile::appendSnapshotState(std::vector<uint8_t>& out) const
{
    out.insert(out.end(), kMigBlobMagic, kMigBlobMagic + 4);
    out.push_back(static_cast<uint8_t>(migPage_));
    out.push_back(static_cast<uint8_t>(migPage_ >> 8));
    out.insert(out.end(), migRam_.begin(), migRam_.end());
    // romBank_ is the highest-impact field here: the //c+ alt firmware
    // runs from bank 1 during MIG/3.5" work, and a rewind across a $C028
    // toggle restored a PC captured under one bank while the ROM reader
    // served the other — wrong 16 KB of firmware at $C100-$FFFF.
    out.push_back(romBank_     ? 1 : 0);
    out.push_back(migIntDrive_ ? 1 : 0);
    out.push_back(migHdSel_    ? 1 : 0);
    // v1.2 tail: the external SmartPort port — its private IWM (plain //c)
    // and the bus transaction in flight. Self-identifying, so a blob
    // without it (or a machine without a port) is the v1.1 layout.
    if (extPort_) extPort_->appendSnapshotState(out);
    // v1.3: the external-3.5" select. Without it a rewind across a bank-0
    // return (which clears it) routed hub devsel 1 to the 5.25" drive in
    // the middle of an external 3.5" read.
    out.insert(out.end(), kSel35Magic, kSel35Magic + 3);
    out.push_back(mig35Sel_ ? 1 : 0);
}

size_t IIcClassProfile::validateSnapshotState(const uint8_t* data, size_t n) const
{
    if (!data || n < kMigBlobBytes || std::memcmp(data, kMigBlobMagic, 4)) return 0;
    if (n == kMigBlobBytes) return kMigBlobBytes;
    if (n < kMigBlobBytes + kMigBlobTail) return 0; // torn ROMBANK/routing tail
    size_t used = kMigBlobBytes + kMigBlobTail;
    if (extPort_ && n > used) {
        if (n - used < 3 && std::memcmp(data + used, "XSP", n - used) == 0)
            return 0; // torn external-port tag
        const size_t port = extPort_->validateSnapshotState(data + used, n - used);
        if (port > n - used) return 0;
        if (port == 0 && n - used >= 3 && data[used] == 'X' &&
            data[used + 1] == 'S' && data[used + 2] == 'P') return 0;
        used += port;
    }
    if (n > used && n - used < 4 &&
        std::memcmp(data + used, kSel35Magic, n - used) == 0)
        return 0; // recognized S35 tail without its complete select byte
    if (n - used >= 4 && std::memcmp(data + used, kSel35Magic, 3) == 0)
        used += 4;
    return used;
}

size_t IIcClassProfile::loadSnapshotState(const uint8_t* data, size_t n)
{
    // Identify the blob BEFORE resetting anything: the external port used
    // to be cleared first, so a foreign / absent MIG section tore down a
    // live //c SmartPort transaction as a side effect of a blob that was
    // then rejected two lines later.
    if (data == nullptr || n < kMigBlobBytes) return 0;
    if (std::memcmp(data, kMigBlobMagic, 4) != 0) return 0;
    // A recognized but corrupt nested SmartPort section must not reset the
    // live port or change MIG/ROMBANK before reporting failure.
    if (validateSnapshotState(data, n) == 0) return 0;
    if (extPort_) extPort_->reset();   // re-filled below when the blob has it
    // migRead/migWrite index `migRam_[migPage_ + (offset & 0x1F)]`, so a
    // corrupt page pointer would read past the array. `& 0x7FF` alone is
    // not enough: the index only stays inside a 0x800 array because the
    // live cursor is *32-byte aligned* (starts at 0, only ever advances by
    // 0x20), so the highest legal page is 0x7E0. Re-impose the alignment
    // on the way in rather than trust the blob — a restored 0x7FF would
    // otherwise index up to 0x81E, past migRam_ and over migPage_ /
    // migIntDrive_ / migHdSel_ / iwm_ / hub_.
    migPage_ = static_cast<uint16_t>(
        (static_cast<uint16_t>(data[4]) |
         static_cast<uint16_t>(data[5]) << 8) & 0x7E0);
    std::memcpy(migRam_.data(), data + 6, migRam_.size());
    if (n >= kMigBlobBytes + kMigBlobTail) {
        romBank_     = data[kMigBlobBytes]     != 0;
        migIntDrive_ = data[kMigBlobBytes + 1] != 0;
        migHdSel_    = data[kMigBlobBytes + 2] != 0;
        // …and PUSH them into the hub. SmartPortHub has no snapshot section
        // of its own: it is pure derived state ([D] MAME @ mame0289 saves
        // m_intdrive/m_35sel/m_hdsel, apple2e.cpp:1185-1187). Restoring the
        // profile's copy alone left the two halves disagreeing — the hub
        // kept whatever the live machine had, and because
        // SmartPortHub::setMigIntDrive early-returns on an unchanged value,
        // the guest's next MIG write could never resync it. A //c+ snapshot
        // or rewind taken with the internal 3.5" selected came back with
        // hub.active35() == nullptr and the drive unreachable.
        // Order matters: intdrive first (it re-runs recalcActiveDevice and
        // republishes the active drive), head-select second (MAME does the
        // ss_w at the END of recalc_active_device, apple2e.cpp:780-783 @ mame0289).
        size_t used = kMigBlobBytes + kMigBlobTail;
        if (extPort_ && n > used) {
            const size_t port = extPort_->loadSnapshotState(data + used, n - used);
            // A section that NAMES itself the port ('XSP1'/'XSP2',
            // IIcExternalSmartPort.cpp) but does not parse is a corrupt blob,
            // not an absent one: refuse it, so the file's up-front check
            // rejects the snapshot instead of loading it with a reset port
            // (bug hunt 2026-10-16).
            if (port == 0 && n - used >= 3 && data[used] == 'X' &&
                data[used + 1] == 'S' && data[used + 2] == 'P')
                return 0;
            used += port;
        }
        const bool hasSel35 = n - used >= 4 &&
                              std::memcmp(data + used, kSel35Magic, 3) == 0;
        if (hasSel35) {
            mig35Sel_ = data[used + 3] != 0;
            used += 4;
        }
        // The external-3.5" select goes first: setMigIntDrive re-runs the
        // routing, and it reads sel35_.
        if (hub_) {
            if (hasSel35) hub_->setMig35Sel(mig35Sel_);
            hub_->setMigIntDrive(migIntDrive_);
            hub_->setMigHdSel(migHdSel_);
        }
        return used;
    }
    return kMigBlobBytes;
}
