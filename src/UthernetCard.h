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

// UthernetCard — a2RetroSystems **Uthernet I** (catalog key `uthernet`).
// A CS8900A Ethernet MAC on a card, wired so its 16 I/O registers land
// directly in the slot's $C0nX device-select window.
//
// Port of [D] MAME `src/devices/bus/a2bus/uthernet.cpp` @ mame0289 (BSD-3, R. Belmont),
// which is itself a ~60-line shim over `machine/cs8900a.cpp`. POM2 keeps
// the same split: Cs8900aDevice is the chip, this file is the card.
//
// Address decode ([D] `uthernet.cpp:49-55` @ mame0289)
// -------------------------------------
//   $C0nX (16 bytes) → cs8900a read/write with the low nibble verbatim.
//   No slot ROM. No expansion ROM. Nothing else on the card.
//
// The Uthernet I really is that simple: the CS8900A has an on-chip boot
// PROM interface but a2RetroSystems left it unpopulated, so the card is
// invisible to ProDOS and every driver has to be loaded from disk. That
// is why `slotRomRead` stays at the SlotPeripheral default (the floating bus)
// — presenting a signature here would be wrong, and would make ProDOS
// probe a device that does not exist.
//
// Software that drives it
// -----------------------
//   * **IP65** — the 6502 TCP/IP stack (telnet65, wget65, IRC65).
//   * **Contiki 2.x** for the Apple II — web browser, telnet, IRC client.
//   * **ADTPro** over Ethernet.
// All of these carry their own TCP/IP stack and speak raw frames, so the
// card needs a `NetworkBackend` that can move Ethernet — in practice
// `SlirpNetworkBackend`. With no backend the card still probes and
// initialises correctly, it just never sees traffic.
//
// MAC address: the card stores NONE. [B] IET8900 "IP Dragon" data sheet
// rev PB1 p. 2 — the module carrying the CS8900A ties EEDI to GND and
// leaves EECS / EESK / EEDO unconnected, so there is no EEPROM, and [B]
// CS8900A DS271F4 § 4.6.2 p. 71 makes the Individual Address undefined
// after every reset until the driver writes one. [C] The drivers do: IP65
// `reset:` writes it every time, and the Uthernet User Guide sets
// Contiki's MAC as a software setting. POM2 seeds a locally-administered
// default (`kDefaultMac`), or the address set through `setMacAddress`, at
// construction and at every power cycle — an [F] stand-in for "undefined".
// (This paragraph used to say the card held a MAC in a serial EEPROM;
// nothing backed that.)

#ifndef POM2_UTHERNET_CARD_H
#define POM2_UTHERNET_CARD_H

#include "Cs8900aDevice.h"
#include "NetworkBackend.h"
#include "SlotPeripheral.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string_view>

namespace pom2 {

class UthernetCard final : public SlotPeripheral
{
public:
    /// No host worker to join (the backend is polled on the CPU thread), so
    /// a session may replace the card, as Slot Config's rebuild does under
    /// the lock (sessions, kind 42).
    bool sessionReplacementReady() const override { return true; }
    /// Locally-administered default MAC (the 0x02 in the first octet says
    /// "not globally unique"), with 'U1' baked in so it is recognisable in
    /// a packet capture.
    static constexpr std::array<uint8_t, 6> kDefaultMac =
        { 0x02, 0x55, 0x31, 0x00, 0x00, 0x01 };

    /// How often the card services the host transport, in CPU cycles.
    /// ~2048 cycles ≈ 500 Hz at 1.023 MHz — far below any Ethernet
    /// deadline, and cheap enough to sit in advanceCycles unconditionally.
    static constexpr int kPollIntervalCycles = 2048;

    explicit UthernetCard(int slot);

    std::string_view name() const override { return "Uthernet I"; }
    /// Frames already taken from the host and not yet read by the guest are
    /// dropped when the chip's state is reloaded: no Step Back while some
    /// wait (SlotPeripheral.h).
    bool holdsHostConnection() const override { return chip_.queuedFrames() != 0; }

    uint8_t deviceSelectRead (uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;

    /// The bus RESET: a full chip reset, the IA kept. Whether slot pin 31
    /// reaches the chip at all is [F] — sources at the definition.
    void onReset() override;
    /// Power off and on: the configured address back in the IA (the card
    /// has no EEPROM to remember a guest's), then onReset().
    void onPowerCycle() override;
    void advanceCycles(int cycles) override;

    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// The CS8900A's registers and PacketPage as a replay must arrive on
    /// them, less what the host feeds unasked (Cs8900aDevice::appendReplayWitness).
    void appendReplayWitness(std::vector<uint8_t>& out) const override
    {
        chip_.appendReplayWitness(out);
    }
    /// Session form (kind 42, SessionCardsNet.cpp): the chip's session
    /// state, then the host-service poll phase (u16, < kPollIntervalCycles).
    void appendSessionState(std::vector<uint8_t>& out) const;
    bool loadSessionState(const uint8_t* data, std::size_t len);

    int getSlot() const { return slot_; }

    /// Adopt a host transport. Passing nullptr detaches (card keeps
    /// working, sees no traffic).
    void setBackend(std::unique_ptr<NetworkBackend> backend);
    NetworkBackend* backend() const { return backend_.get(); }

    /// Chip access for the status panel and the pinned tests.
    Cs8900aDevice&       chip()       { return chip_; }
    const Cs8900aDevice& chip() const { return chip_; }

    /// The host-side address (UI or default): programmed now, and put back
    /// at every power cycle. A guest that writes the IA overrides it only
    /// until the next power loss.
    void setMacAddress(const std::array<uint8_t, 6>& mac);
    const std::array<uint8_t, 6>& configuredMacAddress() const { return configuredMac_; }

private:
    int                             slot_;
    std::array<uint8_t, 6>          configuredMac_ = kDefaultMac;
    Cs8900aDevice                   chip_;
    std::unique_ptr<NetworkBackend> backend_;
    int                             cyclesSincePoll_ = 0;
};

} // namespace pom2

#endif // POM2_UTHERNET_CARD_H
