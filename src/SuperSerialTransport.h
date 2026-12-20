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

// SuperSerialTransport — the host side of the Super Serial Card's bridge.
//
// The card owns the ACIA registers, the RX/TX rings, the telnet parser and
// the emulated line rate. A transport owns whatever carries bytes to and from
// a peer — a loopback TCP listener and its worker thread in the production
// case — and reaches the card only through the hooks on SuperSerialCard
// marked "Transport hooks".
//
// The split exists so the card can be driven with no socket and no thread:
// a fake transport calls the same hooks directly.

#ifndef POM2_SUPER_SERIAL_TRANSPORT_H
#define POM2_SUPER_SERIAL_TRANSPORT_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {

/// A peer that is part of the MACHINE rather than the world outside it —
/// POM2's own ADTPro server, VSDrive included (adtpro/AdtMachineTransport.cpp). The host-pacing law
/// (HostPacing.h): its byte timing is something the guest sees, so it runs
/// on the machine's time. The card hands it each byte the instant the byte's
/// last bit leaves the 6551 at the programmed rate, counted in the MACHINE's
/// CPU cycles on the CPU thread, and sends its answers back down the line at
/// that rate (SuperSerialCard::advanceCycles). A telnet or serial peer is the
/// real world and keeps its own time (drainTransportTx).
class SerialMachinePeer
{
public:
    virtual ~SerialMachinePeer() = default;
    /// One byte from the guest; answers appended to `replies`. CPU thread,
    /// the card's buffer lock held: memory work only, no file I/O.
    virtual void receiveFromGuest(uint8_t byte, std::vector<uint8_t>& replies) = 0;
    /// What the peer sends on its own — an answer its worker finished, the
    /// Speediboot loader typed at its pace: at most `room` bytes appended to
    /// `out`. `seconds` is the MACHINE time since the last call (the pauses
    /// are the guest's). CPU thread, the card's buffer lock held: memory work
    /// only.
    virtual void pollToGuest(std::vector<uint8_t>& out, std::size_t room, double seconds)
    {
        (void)out; (void)room; (void)seconds;
    }
    /// Answers the peer holds and has not handed over yet: the card's
    /// back-pressure counts them with its own queue (a peer whose answers
    /// wait in its outbox would otherwise be fed requests without bound).
    virtual std::size_t pendingToGuest() const { return 0; }
    /// The peer's worker is doing host work (a file) for a request whose
    /// answer will follow: SlotPeripheral::awaitsHostWork.
    virtual bool hostWorkInFlight() const { return false; }
};

class AdtEngine;

class SuperSerialTransport
{
public:
    virtual ~SuperSerialTransport() = default;

    /// Begin carrying bytes on `port`. Returns false when the endpoint could
    /// not be acquired (a bind failure, say); the card stays usable, it just
    /// has nothing on the far end.
    virtual bool start(uint16_t port) = 0;

    /// Stop, and do not return until the transport's own threads are joined.
    /// Must be safe to call when nothing is running.
    virtual void stop() = 0;

    virtual bool isListening() const = 0;
    virtual uint16_t port() const = 0;
    virtual bool isHayes() const { return false; }
    virtual std::string hayesHost() const { return {}; }
    virtual bool isVsDrive() const { return false; }
    virtual std::string vsDrivePath(int) const { return {}; }
    virtual bool vsDriveReadOnly(int) const { return false; }
    /// POM2's ADTPro server on this card (adtpro/AdtMachineTransport.h), for
    /// the ADTPro Server window: its status, its Speediboot. Null otherwise.
    virtual AdtEngine* adtEngine() { return nullptr; }
    /// The folder that server serves.
    virtual std::string adtFolder() const { return {}; }
};

} // namespace pom2

#endif // POM2_SUPER_SERIAL_TRANSPORT_H
