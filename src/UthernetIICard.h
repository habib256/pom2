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

// UthernetIICard — a2RetroSystems **Uthernet II** (catalog key
// `uthernet2`). A WIZnet W5100 wired to the slot bus through the chip's
// indirect ("PPP over 4 registers") interface.
//
// MAME has no Uthernet II device (@ mame0289), so the reference is [D] AppleWin's
// `source/Uthernet2.cpp` + `source/W5100.h` @ d3c98bae (GPL-2.0+, Andrea Odetti),
// cross-checked against the Uthernet II manual (2018-11-17). The chip
// itself is W5100Device; this file is only the bus glue.
//
// Address decode ([D] AppleWin `Uthernet2.cpp:1411-1472` @ d3c98bae, `W5100.h:5-11` @ d3c98bae)
// ----------------------------------------------------------
// Only A0 and A1 reach the card, so the four registers repeat four times
// across the 16-byte $C0nX window. The canonical addresses are the
// $C0n4-$C0n7 group:
//
//   $C0n4  MODE     RW  W5100 mode register (bit 0 = indirect mode, bit 1
//                       = address auto-increment, bit 7 = soft reset)
//   $C0n5  ADDR_HI  RW  high byte of the 15-bit indirect address
//   $C0n6  ADDR_LO  RW  low byte
//   $C0n7  DATA     RW  the byte at that address; auto-increments when
//                       MODE bit 1 is set
//
// The last three exist only with MODE bit 0 set: see directBus().
//
// Because only two address lines are decoded, $C0n0 aliases MODE, $C0n1
// aliases ADDR_HI and so on. That is real hardware behaviour and some
// drivers rely on it, so the mask is applied rather than the range.
//
// No slot ROM: like the Uthernet I, the card has no boot PROM, so
// `slotRomRead` keeps the SlotPeripheral default (the floating bus). Every driver is
// loaded from disk.
//
// What runs on it
// ---------------
// Anything written for the W5100's hardware TCP: **A2Stream**, **Contiki
// with the W5100 driver**, the Uthernet II builds of **IP65** (telnet65,
// irc65, wget65), **ADTPro**, and the various IRC/Gopher/HTTP clients in
// the modern Apple II scene. Because TCP and UDP run on host sockets,
// none of this needs libslirp or elevated privileges.

#ifndef POM2_UTHERNET_II_CARD_H
#define POM2_UTHERNET_II_CARD_H

#include "NetworkBackend.h"
#include "SlotPeripheral.h"
#include "W5100Device.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string_view>

namespace pom2 {

class UthernetIICard final : public SlotPeripheral
{
public:
    /// No host worker to join: the resolver's and the NAT's lookups run on
    /// detached threads, the backend is polled on the CPU thread, and closing
    /// the host sockets is what Slot Config's rebuild already does under the
    /// lock. So a session may replace the card (sessions, kind 43).
    bool sessionReplacementReady() const override { return true; }
    /// [D] AppleWin `W5100.h:6` @ d3c98bae — only A0/A1 are decoded; [B]
    /// Uthernet II manual p. 47 schematic (only A0/A1 buffered; page image).
    static constexpr uint8_t kRegisterMask = 0x03;
    /// MR's IND bit is clear, as after every reset: the four ports are chip
    /// addresses $0000-$0003 (MR, GAR0-GAR2) and the address and data ports
    /// do not exist. [B] W5100 data sheet v1.2.8 § 6.1 p. 60 (page image):
    /// direct mode decodes the whole address bus; Uthernet II manual p. 48
    /// (page image) grounds ADDR2-14, and p. 11 (text) says IND "must always
    /// be set". Inferred from the three, not read on a card. [D] The same in
    /// sbabcoc/Uthernet2 W5100.java busRead @ e03f9f5; AppleWin
    /// Uthernet2.cpp ignores IND. [C] IP65, Contiki, ADTPro, A2osX and the
    /// card maker's demo/tcp.s all set it before touching another port.
    bool directBus() const { return (chip_.modeRegister() & kW5100MrInd) == 0; }
    static constexpr uint8_t kRegMode    = 0x04 & kRegisterMask;   // 0
    static constexpr uint8_t kRegAddrHi  = 0x05 & kRegisterMask;   // 1
    static constexpr uint8_t kRegAddrLo  = 0x06 & kRegisterMask;   // 2
    static constexpr uint8_t kRegData    = 0x07 & kRegisterMask;   // 3

    /// Locally-administered default MAC, with 'U2' in the third octet so
    /// it is recognisable next to the Uthernet I's in a capture.
    static constexpr std::array<uint8_t, 6> kDefaultMac =
        { 0x02, 0x55, 0x32, 0x00, 0x00, 0x01 };

    /// Cycle budget between host-socket servicing passes. ~2048 cycles
    /// ≈ 500 Hz at 1.023 MHz: fast enough that a non-blocking connect is
    /// promoted to ESTABLISHED within ~2 ms of the handshake completing,
    /// cheap enough to leave unconditional in advanceCycles.
    static constexpr int kPollIntervalCycles = 2048;

    explicit UthernetIICard(int slot);

    std::string_view name() const override { return "Uthernet II"; }
    /// The W5100's sockets are host sockets, closed when its state is
    /// reloaded: no Step Back while one is open (SlotPeripheral.h).
    bool holdsHostConnection() const override { return chip_.anyHostSocketOpen(); }

    uint8_t deviceSelectRead (uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;

    void onReset() override;
    void onPowerCycle() override;
    /// A card restored detached (a session load) comes onto the bus with the
    /// /IRQ level its registers give; attachToBus starts every card released.
    void onPlug() override { updateIrq(); }
    void advanceCycles(int cycles) override;

    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// The W5100's guest-written registers and TX buffer, as a replay must
    /// arrive on them; never what the host fills (W5100Device.h).
    void appendReplayWitness(std::vector<uint8_t>& out) const override;
    /// Session form (kind 43, SessionCardsNet.cpp): the chip's session
    /// state, then the host-service poll phase (u16, < kPollIntervalCycles).
    void appendSessionState(std::vector<uint8_t>& out) const;
    bool loadSessionState(const uint8_t* data, std::size_t len);

    int getSlot() const { return slot_; }

    /// Adopt a host transport for the raw modes. TCP/UDP do not use it.
    void setBackend(std::unique_ptr<NetworkBackend> backend);
    NetworkBackend* backend() const { return backend_.get(); }

    W5100Device&       chip()       { return chip_; }
    const W5100Device& chip() const { return chip_; }

    /// Seed SHAR (the chip's source hardware address). Drivers normally
    /// program their own; this just means a freshly plugged card is not
    /// sitting at 00:00:00:00:00:00.
    void setMacAddress(const std::array<uint8_t, 6>& mac);

private:
    void resetChip(bool powerCycle);
    /// The slot's /IRQ follows the W5100's /INT through IC3, a 1G07 buffer
    /// ([B] Uthernet II manual, schematic printed pp. 47-48, PDF 50-51, page
    /// image: W5100 pin 56 /INT → INT_W → 1G07 → INT → connector /IRQ), a
    /// level: (IR & IMR) != 0 (W5100Device::interruptAsserted). Re-read after
    /// every access and every service pass, the only moments IR or IMR move.
    /// A guest that arms IMR with no handler hangs on an unclaimed interrupt,
    /// as on the real card; ip65, Contiki and A2osX never write IMR.
    void updateIrq() { assertIrq(chip_.interruptAsserted()); }
    int                             slot_;
    W5100Device                     chip_;
    std::unique_ptr<NetworkBackend> backend_;
    int                             cyclesSincePoll_ = 0;
};

} // namespace pom2

#endif // POM2_UTHERNET_II_CARD_H
