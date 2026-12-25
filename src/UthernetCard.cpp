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

// UthernetCard — see the header. Port of [D] MAME
// `src/devices/bus/a2bus/uthernet.cpp` @ mame0289 (BSD-3, R. Belmont).

#include "UthernetCard.h"
#include "HostIoEpoch.h"

#include <cstring>

namespace pom2 {
namespace {

/// 'UTH1' — every card must tag its snapshot blob so a slot that holds a
/// different card after a rewind ignores it (SlotPeripheral.h contract).
constexpr uint32_t kSnapMagic   = 0x31485455;
constexpr uint16_t kSnapVersion = 1;

} // namespace

UthernetCard::UthernetCard(int slot)
    : slot_(slot)
{
    chip_.setMacAddress(configuredMac_);
}

void UthernetCard::setMacAddress(const std::array<uint8_t, 6>& mac)
{
    configuredMac_ = mac;
    chip_.setMacAddress(mac);
}

void UthernetCard::setBackend(std::unique_ptr<NetworkBackend> backend)
{
    backend_ = std::move(backend);
    chip_.setBackend(backend_.get());
}

// [D] MAME `uthernet.cpp:49-53 @ mame0289` — read_c0nx / write_c0nx forward the offset
// straight through; the CS8900A does all the decoding.

uint8_t UthernetCard::deviceSelectRead(uint8_t low4)
{
    return chip_.read(low4);
}

void UthernetCard::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    chip_.write(low4, v);
}

// The bus RESET (audit docs/audits/reset-wiring-2026-11-29.md § 3).
//
// [B] IET8900 "IP Dragon" data sheet rev PB1 (2004-06-16) p. 2: the
//     module's J1 pin 6 goes straight to CS8900A pin 75 RESET, which is
//     active HIGH; [B] CS8900A data sheet DS271F4 § 3.3.1.1 p. 19: a RESET
//     high for 400 ns resets "all circuitry and registers".
// [F] Whether the Uthernet's carrier wires slot pin 31 (active LOW) to J1.6
//     at all is undocumented — it would need an inverter, and the 74LS04 on
//     the carrier is the only candidate ([E], an inference from the parts
//     list, not a trace). [D] MAME uthernet.cpp:55 @ mame0289 assumes yes
//     (`reset_from_bus() { m_netinf->reset(); }`); [D] AppleWin
//     Uthernet1.cpp:1033-1039 @ 0aee064a assumes no (it touches the chip
//     only on a power cycle). POM2 keeps the full chip reset it has always
//     done. Settled by: continuity on a real card (edge pin 31 → a 74LS04
//     input, that gate's output → J1.6), or in software — write RxCTL
//     ($0104) ≠ $0005, press Ctrl-Reset, read it back: $0005 means the
//     reset reached the chip (docs/measurement_disk_plan.md § 1).
// No driver found depends on the choice: [C] IP65 drivers/cs8900a.s
//     @ 25a9c5aa `reset:` issues its own SelfCTL reset and rewrites the
//     Individual Address every time.
void UthernetCard::onReset()
{
    // The IA is NOT re-stamped here: the chip model keeps the last address
    // across a reset ([F], see Cs8900aDevice::reset). Re-stamping kDefaultMac
    // on every Ctrl-Reset silently reverted a guest-programmed address
    // (bug hunt 2026-07-28).
    chip_.reset();
    if (backend_) backend_->nicReset();
    cyclesSincePoll_ = 0;
}

// Power off and on. [B] IET8900 PB1 p. 2: EEDI tied to GND, EECS / EESK /
// EEDO unconnected — the module has NO EEPROM, so [B] DS271F4 § 4.6.2
// p. 71 applies: "after a reset this register [the IA] is undefined, and
// the driver must write an address to this register." Nothing on the card
// stores an address across a power loss, so a guest-programmed IA must not
// survive one (until 2026-11-29 it did: the default onPowerCycle was
// onReset). [F] "Undefined" is modelled as the configured address — the
// UI's, or kDefaultMac — the same stand-in the card starts with.
void UthernetCard::onPowerCycle()
{
    chip_.setMacAddress(configuredMac_);
    onReset();
}

void UthernetCard::advanceCycles(int cycles)
{
    // A Step Back replay must not poll the network: what it pumped in, the
    // restore after it would drop for good (HostIoEpoch.h). The cadence
    // counter is host plumbing, not machine state.
    if (!backend_ || pom2::HostReplayMute::active()) return;

    cyclesSincePoll_ += cycles;
    if (cyclesSincePoll_ < kPollIntervalCycles) return;
    cyclesSincePoll_ = 0;

    // Order matters: pump the transport first so anything that arrived
    // since the last tick is available, then move it into the chip's
    // inbound queue where a RxEvent read can pick it up.
    backend_->poll();
    chip_.pumpBackend();
}

void UthernetCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    out.push_back(static_cast<uint8_t>(kSnapMagic & 0xFF));
    out.push_back(static_cast<uint8_t>((kSnapMagic >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((kSnapMagic >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((kSnapMagic >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>(kSnapVersion & 0xFF));
    out.push_back(static_cast<uint8_t>((kSnapVersion >> 8) & 0xFF));

    // The host transport itself is NOT snapshotted — live sockets and
    // slirp's NAT table are host state that has moved on by the time a
    // rewind replays. Only the chip comes back.
    chip_.appendSnapshotState(out);
}

void UthernetCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    if (len < 6) return;
    const uint32_t magic = static_cast<uint32_t>(data[0]) |
                           (static_cast<uint32_t>(data[1]) << 8) |
                           (static_cast<uint32_t>(data[2]) << 16) |
                           (static_cast<uint32_t>(data[3]) << 24);
    const uint16_t version = static_cast<uint16_t>(data[4] | (data[5] << 8));
    if (magic != kSnapMagic || version != kSnapVersion) return;

    chip_.loadSnapshotState(data + 6, len - 6);
    chip_.setBackend(backend_.get());
}

} // namespace pom2
