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
#include "IIcExternalSmartPort.h"

#include "SlotBus.h"
#include "SlotPeripheral.h"

#include <cstring>
#include <memory>

namespace pom2 {

IIcExternalSmartPort::IIcExternalSmartPort(SlotBus* slots, int slot)
    : slots_(slots), slot_(slot)
{
    // The phase lines are the bus's control lines here: PH0 is REQ, and
    // PH0 + PH2 together is the bus reset the firmware issues before an
    // INIT scan ([C] roms/liron.rom $C9E5; the //c's bank 1 is the same
    // code). Nothing mechanical hangs off this IWM, so nothing else needs
    // the callback.
    regs_.setPhasesCallback([this](uint8_t phases) { syncLines(phases); });
    regs_.setDevselCallback([](uint8_t) {});
    regs_.setSel35Callback([](bool) {});
}

bool IIcExternalSmartPort::bind()
{
    SlotPeripheral* card = slots_ ? slots_->peripheral(slot_) : nullptr;
    const int n = card ? card->smartPortBusUnitCount() : 0;
    for (int i = 0; i < SmartPortBusDevice::kMaxUnits; ++i)
        bus_.setUnit(i, (card && i < n) ? card->smartPortBusUnit(i) : nullptr);
    bus_.setUnitCount(n);
    return n > 0;
}

bool IIcExternalSmartPort::live()
{
    const bool bound = bind();
    // Which units hold media. A change is reported to the bus, which keeps
    // the protocol going — a drive whose disk leaves is still on the chain
    // and answers "offline" — and refuses only a WRITE whose data packet
    // would land on a different disk than the one its command named.
    //
    // It used to abort the transaction on ANY change. That broke the
    // handshake (the firmware waited for an ACK or a reply that never came,
    // and the //c hung for good) and failed a write on one bay because a
    // disk went into the other (bug hunt 2026-09-16). The chain NUMBERS were
    // never dropped here and still are not: the //c+ numbers this chain from
    // 2 and does not re-run its INIT scan after a user-side eject.
    unsigned mask = 0;
    for (int i = 0; i < SmartPortBusDevice::kMaxUnits && i < bus_.unitCount(); ++i)
        if (bus_.unitHasMedia(i)) mask |= 1u << i;
    if (mask != mediaMask_) {
        const unsigned changed = mask ^ mediaMask_;
        mediaMask_ = mask;
        bus_.mediaChanged(changed);
    }
    // A transaction in flight keeps the port on the wire even when the last
    // disk just left: the drive is still there, and going silent mid-frame
    // hands the firmware's ACK and reply polls to the Disk II.
    return enabled_ && bound && (mask != 0 || bus_.active());
}

bool IIcExternalSmartPort::peekLive() const
{
    // live()'s answer from the card as it stands, touching nothing: no
    // rebind, no mediaMask_ update, no mediaChanged() to the bus — and no
    // numbering of the card's chain (the *Peek twins): this is the
    // debugger's peek, and a chain it numbered was guest state a host
    // observer had changed (bug hunt 2026-12-03).
    if (!enabled_) return false;
    const SlotPeripheral* card = slots_ ? slots_->peripheral(slot_) : nullptr;
    const int n = card ? card->smartPortBusUnitCountPeek() : 0;
    if (n <= 0) return false;
    if (bus_.active()) return true;
    for (int i = 0; i < n && i < SmartPortBusDevice::kMaxUnits; ++i)
        if (card->smartPortBusUnitHasMediaPeek(i)) return true;
    return false;
}

bool IIcExternalSmartPort::addressed(uint8_t phases, uint8_t control,
                                     bool rearIsDrive2)
{
    // PH1 (CA1) and PH3 (LSTRB) both high with the port enabled: what the
    // firmware's scan asserts before it polls SENSE, and something no disk
    // transaction ever does.
    //
    // On the plain //c "the port" is DRIVE 2: the rear connector carries the
    // second enable line, and the firmware selects it ($C0EB) before it
    // talks to the bus. Testing the motor bit alone let a 5.25" program on
    // the internal drive that energised PH1+PH3 have its reads answered by
    // the bus responder (bug hunt 2026-09-16). The //c+ routes its rear port
    // through the MIG and addresses the chain with either select, so its
    // shared-IWM path keeps the looser test.
    // [B] Apple IIgs Firmware Reference p. 157 (page image): Enable = PH3 1,
    // PH1 1, PH2 and PH0 don't-care; Reset = PH0 1, PH2 1, PH1 0, PH3 0.
    // [D] BMOW ("4th Quarter Fumble", 2021-08-25, read 2026-12-23) has the drive also
    // requiring PH2 low; POM2 keeps that stricter reading — no host firmware
    // raises PH2 while the bus is enabled ([C] Liron $CA05/$CA0F), so the two
    // cannot be told apart.
    return (phases & 0x02) && (phases & 0x08) && !(phases & 0x04) &&
           (control & 0x10) && (!rearIsDrive2 || (control & 0x20));
}

void IIcExternalSmartPort::syncLines(uint8_t phases)
{
    if (phases == lastPhases_) return;
    lastPhases_ = phases;
    // RESET is PH0 + PH2 high with PH1 and PH3 LOW — the exact pattern:
    // [B] Apple IIgs Firmware Reference p. 157 (page image); the drives decode
    // it so (BMOW, "4th Quarter Fumble", 2021). PH0 + PH2
    // alone also matched Sony register selects with CA1 or LSTRB set, so
    // on the //c+ the internal drive's traffic dropped the external
    // chain's INIT numbering, and chain number 2 then read unit 1's bay
    // (bug hunt 2026-10-23).
    if ((phases & 0x0F) == 0x05) bus_.busReset();
    bus_.reqChanged((phases & 0x01) != 0);
}

bool IIcExternalSmartPort::answer(uint8_t control, uint8_t offset, uint8_t iwmValue,
                                  uint8_t& out)
{
    // An odd read drives nothing (IWMDevice::drivesBus): the claim is the
    // same, so the Disk II stays out of it, but no reply byte is taken —
    // Memory answers the floating bus.
    if (!IWMDevice::drivesBus(offset)) {
        out = iwmValue;
        return (control & 0xC0) != 0xC0;
    }
    switch (control & 0xC0) {
    case 0x00: {
        // Data register, read mode: the device's next byte, $00 for
        // "nothing yet", $FF for an idle bus (SmartPortBusDevice.h says why
        // that last one is the difference between a retry and a hang).
        out = bus_.readDataRegister();
        return true;
    }
    case 0x80:
        // Write handshake: latch free (bit 7), nothing draining (bit 6).
        out = 0x80;
        return true;
    case 0x40:
        // Status: the mode bits from the chip, and SENSE — the device's
        // ACK — in bit 7.
        out = static_cast<uint8_t>((iwmValue & 0x7F) | (bus_.sense() ? 0x80 : 0x00));
        return true;
    default:
        return false;
    }
}

void IIcExternalSmartPort::takeByte(const IWMDevice& iwm, uint8_t offset,
                                    uint8_t value)
{
    // The IWM's own test for a DATA write: Q6 + Q7 set, odd offset, drive
    // enabled — the mode register otherwise.
    if (!iwm.isIdle() && (iwm.control() & 0xC0) == 0xC0 && (offset & 1))
        bus_.hostWrote(value);
}

bool IIcExternalSmartPort::read(uint8_t offset, uint64_t cycles, uint8_t& out)
{
    // Track unconditionally — the control state must be right the moment a
    // device appears — answer only while live.
    regs_.tick(cycles);
    const uint8_t v = regs_.read(static_cast<uint8_t>(offset & 0xF));
    if (!live()) return false;
    if (!addressed(regs_.phases(), regs_.control(), true) && !bus_.active()) return false;
    return answer(regs_.control(), offset, v, out);
}

bool IIcExternalSmartPort::write(uint8_t offset, uint8_t value, uint64_t cycles)
{
    regs_.tick(cycles);
    // Decided BEFORE the access: the byte that establishes write mode
    // (`STA $C0EF,X` with the first sync byte) is itself the first byte
    // of the packet, and the state after it is what the IWM uses to tell a
    // data write from a mode write.
    const bool forBus = live() &&
        (addressed(regs_.phases(), regs_.control(), true) || bus_.active());
    regs_.setBusCapture(forBus);
    regs_.write(static_cast<uint8_t>(offset & 0xF), value);
    if (forBus) takeByte(regs_, offset, value);
    return forBus;
}

bool IIcExternalSmartPort::sharedWantsWrite(const IWMDevice& iwm)
{
    const uint8_t ph = upstreamSony_ ? 0 : iwm.phases();   // see the header
    return live() && (addressed(ph, iwm.control(), false) || bus_.active());
}

void IIcExternalSmartPort::sharedAfterWrite(const IWMDevice& iwm, uint8_t offset,
                                            uint8_t value, bool forBus)
{
    syncLines(upstreamSony_ ? 0 : iwm.phases());
    if (forBus) takeByte(iwm, offset, value);
}

bool IIcExternalSmartPort::sharedAfterRead(const IWMDevice& iwm, uint8_t offset,
                                           uint8_t iwmValue, uint8_t& out)
{
    const uint8_t ph = upstreamSony_ ? 0 : iwm.phases();
    syncLines(ph);
    if (!live()) return false;
    if (!addressed(ph, iwm.control(), false) && !bus_.active()) return false;
    return answer(iwm.control(), offset, iwmValue, out);
}

namespace {
// XSP2 (2026-09-29) carries the media mask as four bytes. XSP1 saved one,
// which held bays 0-7 only: the slot-5 card went to fourteen units, and a
// chain restored from it saw bays 8-13 "change" at the first access and
// refused the WRITE the blob exists to resume — LironCard's 2026-09-11 bug,
// again. XSP1 still loads.
constexpr uint8_t kPortBlobMagic[4]   = { 'X', 'S', 'P', '2' };
constexpr uint8_t kPortBlobMagicV1[4] = { 'X', 'S', 'P', '1' };
void put32(std::vector<uint8_t>& o, std::size_t v)
{
    for (int k = 0; k < 4; ++k) o.push_back(static_cast<uint8_t>(v >> (8 * k)));
}
std::size_t get32(const uint8_t* p)
{
    std::size_t v = 0;
    for (int k = 0; k < 4; ++k) v |= static_cast<std::size_t>(p[k]) << (8 * k);
    return v;
}
}  // namespace

void IIcExternalSmartPort::appendSnapshotState(std::vector<uint8_t>& out) const
{
    // The private IWM's blob is opaque and variable in size, so it travels
    // behind its own length; the bus blob is self-delimiting; then the two
    // line-state bytes the port keeps for itself.
    out.insert(out.end(), kPortBlobMagic, kPortBlobMagic + 4);
    std::vector<uint8_t> iwm;
    regs_.appendSnapshotState(iwm);
    put32(out, iwm.size());
    out.insert(out.end(), iwm.begin(), iwm.end());
    bus_.appendSnapshotState(out);
    out.push_back(lastPhases_);
    for (int k = 0; k < 4; ++k)
        out.push_back(static_cast<uint8_t>(mediaMask_ >> (8 * k)));
}

std::size_t IIcExternalSmartPort::validateSnapshotState(const uint8_t* data, std::size_t n) const
{
    // The port owns no host resources. A detached decoder can use the exact
    // load path without resetting the live IWM, bus transaction or line state.
    // IWM owns a 512 KiB flux buffer: keep it off the browser's 1 MiB stack.
    auto staged = std::make_unique<IIcExternalSmartPort>(nullptr, slot_);
    return staged->applySnapshotState(data, n);
}

std::size_t IIcExternalSmartPort::loadSnapshotState(const uint8_t* data, std::size_t n)
{
    if (validateSnapshotState(data, n) == 0) return 0;
    return applySnapshotState(data, n);
}

std::size_t IIcExternalSmartPort::applySnapshotState(const uint8_t* data, std::size_t n)
{
    // Magic first, reset second: a blob that is not ours must leave the
    // live port exactly as it was (see LironCard::loadSnapshotState).
    if (!data || n < 8) return 0;
    const bool v1 = std::memcmp(data, kPortBlobMagicV1, 4) == 0;
    if (!v1 && std::memcmp(data, kPortBlobMagic, 4) != 0) return 0;
    reset();
    std::size_t i = 4;
    const std::size_t iwmLen = get32(data + i); i += 4;
    if (iwmLen > n - i) return 0;
    if (iwmLen && !regs_.loadSnapshotState(data + i, iwmLen)) { reset(); return 0; }
    i += iwmLen;
    const std::size_t busLen = bus_.loadSnapshotState(data + i, n - i);
    if (busLen == 0) { reset(); return 0; }
    i += busLen;
    const std::size_t maskBytes = v1 ? 1 : 4;
    if (i + 1 + maskBytes > n) { reset(); return 0; }
    lastPhases_ = data[i++];
    mediaMask_  = 0;
    for (std::size_t k = 0; k < maskBytes; ++k)
        mediaMask_ |= static_cast<unsigned>(data[i++]) << (8 * k);
    return i;
}

void IIcExternalSmartPort::reset()
{
    regs_.reset();
    bus_.reset();
    lastPhases_ = 0;
    mediaMask_  = 0;
}

}  // namespace pom2
