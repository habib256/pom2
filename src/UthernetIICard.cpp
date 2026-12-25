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

// UthernetIICard — see the header. Bus glue over W5100Device; reference
// is [D] AppleWin `source/Uthernet2.cpp:1411-1472` @ d3c98bae (GPL-2.0+).

#include "UthernetIICard.h"
#include "HostIoEpoch.h"

namespace pom2 {
namespace {

/// 'UTH2' — snapshot tag (SlotPeripheral.h contract: a slot that holds a
/// different card after a rewind must ignore this blob).
constexpr uint32_t kSnapMagic   = 0x32485455;
constexpr uint16_t kSnapVersion = 1;

} // namespace

UthernetIICard::UthernetIICard(int slot)
    : slot_(slot)
{
    setMacAddress(kDefaultMac);
}

void UthernetIICard::setMacAddress(const std::array<uint8_t, 6>& mac)
{
    // SHAR sits in the common register block; writing it through the
    // normal path also flushes the ARP cache, which is what we want.
    for (int i = 0; i < 6; ++i) {
        chip_.writeValueAt(static_cast<uint16_t>(kW5100Shar0 + i),
                           mac[static_cast<size_t>(i)]);
    }
}

void UthernetIICard::setBackend(std::unique_ptr<NetworkBackend> backend)
{
    backend_ = std::move(backend);
    chip_.setBackend(backend_.get());
}

// [D] AppleWin `Uthernet2.cpp:1439-1456` @ d3c98bae — read path.
uint8_t UthernetIICard::deviceSelectRead(uint8_t low4)
{
    // A session just loaded: its UDP / INIT / LISTEN sockets get their host
    // side now, on the CPU thread, as a guest OPEN would (W5100Device.h).
    if (chip_.sessionReattachPending()) chip_.reattachSessionSockets();
    uint8_t value = 0xFF;
    // IND clear: the direct bus, see directBus().
    if (directBus()) value = chip_.readValueAt(low4 & kRegisterMask);
    else switch (low4 & kRegisterMask) {
    case kRegMode:   value = chip_.modeRegister(); break;
    case kRegAddrHi: value = static_cast<uint8_t>((chip_.dataAddress() >> 8) & 0xFF); break;
    case kRegAddrLo: value = static_cast<uint8_t>(chip_.dataAddress() & 0xFF); break;
    case kRegData:   value = chip_.readData(); break;   // an Sn_RX_RSR read may raise RECV
    default:         break;   // unreachable: the mask is 2 bits
    }
    updateIrq();
    return value;
}

// [D] AppleWin `Uthernet2.cpp:1421-1437` @ d3c98bae — write path.
void UthernetIICard::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    if (chip_.sessionReattachPending()) chip_.reattachSessionSockets();
    if (directBus()) chip_.writeValueAt(low4 & kRegisterMask, v);
    else switch (low4 & kRegisterMask) {
    case kRegMode:   chip_.setModeRegister(v);      break;
    case kRegAddrHi: chip_.setDataAddressHigh(v);   break;
    case kRegAddrLo: chip_.setDataAddressLow(v);    break;
    case kRegData:   chip_.writeData(v);            break;
    default: break;
    }
    updateIrq();   // IMR, an Sn_IR acknowledgement, a command that raises a bit
}

void UthernetIICard::onReset()
{
    // Ctrl-Reset pulls the slot RESET line, and on this card that line goes
    // straight to the chip's /RESET pin. [B] Uthernet II manual, schematic
    // pp. 47-48 (printed; PDF 50-51): the connector's RST pin is on the RESET net, which reaches
    // the W5100's pin 59 /RESET. So Ctrl-Reset is a HARDWARE reset of the
    // chip, and manual p. 10 is explicit about what that means: "After a
    // hardware reset the address pointer is initialized to 0", as against
    // "a software reset does not reset the address pointer".
    //
    // POM2 did keep the pointer from 2026-10-27 to 2026-11-01, citing that
    // same p. 10 — but reading the software-reset half of it, and matching
    // [D] AppleWin @ d3c98bae: CtrlReset (Utilities.cpp:583-606) reaches
    // `Uthernet2::Reset(false)` (CardManager.cpp:286-292), which clears the
    // pointer only on a power cycle (Uthernet2.cpp:1362-1371). The manual is
    // explicit and is the card's own: it wins.
    // `docs/audits/parite-uthernet2-2026-11-01.md`, constat 1.
    //
    // It matters because [B] manual p. 12 lets a driver rewrite only the LOW
    // byte of the address: after a reset it assumes the high byte is $00,
    // and with a stale $04 up there it would write socket-0 registers
    // instead of the common ones.
    resetChip(true);
}

void UthernetIICard::onPowerCycle()
{
    resetChip(true);
}

void UthernetIICard::resetChip(bool powerCycle)
{
    chip_.reset(powerCycle);
    if (backend_) backend_->nicReset();   // MACRAW / IPRAW traffic went through it
    setMacAddress(kDefaultMac);
    cyclesSincePoll_ = 0;
    updateIrq();   // IMR and IR are zero after a reset: /IRQ released
}

void UthernetIICard::advanceCycles(int cycles)
{
    if (chip_.sessionReattachPending()) chip_.reattachSessionSockets();
    // A Step Back replay must not poll the network: a raw socket would pull
    // frames off the backend that the restore after it drops for good
    // (HostIoEpoch.h). The cadence counter is host plumbing.
    if (pom2::HostReplayMute::active()) return;
    cyclesSincePoll_ += cycles;
    if (cyclesSincePoll_ < kPollIntervalCycles) return;
    cyclesSincePoll_ = 0;

    // Promotes in-flight connects, drains late DNS answers, pumps the
    // backend and receives for every open socket (NET-2, 2026-11-06); a
    // guest read of SN_RX_RSR pulls as well.
    chip_.poll();
    updateIrq();
}

void UthernetIICard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    out.push_back(static_cast<uint8_t>(kSnapMagic & 0xFF));
    out.push_back(static_cast<uint8_t>((kSnapMagic >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((kSnapMagic >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((kSnapMagic >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>(kSnapVersion & 0xFF));
    out.push_back(static_cast<uint8_t>((kSnapVersion >> 8) & 0xFF));

    chip_.appendSnapshotState(out);
    // An optional tail (an older reader stops before it): Sn_IR. A rewind
    // brings a MACRAW / IPRAW socket back OPEN, and without this it came back
    // with a pending SEND_OK or RECV cleared — a driver waiting on SEND_OK
    // could hang after a scrub (bug hunt 2026-12-20). The session form has
    // always kept it (SessionCardsNet.cpp).
    chip_.appendSocketInterrupts(out);
}

void UthernetIICard::appendReplayWitness(std::vector<uint8_t>& out) const
{
    // The registers, then the 8 KB TX buffer as a digest. While a socket
    // has a host side no replay is made at all (holdsHostConnection).
    chip_.appendReplayWitnessRegisters(out);
    pom2::putReplayWitnessHash(out, chip_.txBufferBytes(), W5100Device::kTxBufferBytes);
}

void UthernetIICard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    if (len < 6) return;
    const uint32_t magic = static_cast<uint32_t>(data[0]) |
                           (static_cast<uint32_t>(data[1]) << 8) |
                           (static_cast<uint32_t>(data[2]) << 16) |
                           (static_cast<uint32_t>(data[3]) << 24);
    const uint16_t version = static_cast<uint16_t>(data[4] | (data[5] << 8));
    if (magic != kSnapMagic || version != kSnapVersion) return;

    chip_.loadSnapshotState(data + 6, len - 6);
    // The Sn_IR tail, when the record has it: the chip's own record has one
    // fixed length (measured once), and the tail follows it.
    static const std::size_t chipBytes = [this] {
        std::vector<uint8_t> probe;
        chip_.appendSnapshotState(probe);
        return probe.size();
    }();
    if (len - 6 >= chipBytes + W5100Device::kSocketCount)
        chip_.restoreRawSocketInterrupts(data + 6 + chipBytes);
    chip_.setBackend(backend_.get());
    updateIrq();   // the level the restored IR and IMR give
}

} // namespace pom2
