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

#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {

/// A peer that is part of the MACHINE rather than the world outside it —
/// POM2's own VSDrive server (VsDriveTransport.cpp). The host-pacing law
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
};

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
    virtual bool isVsDrive() const { return false; }
    virtual std::string vsDrivePath(int) const { return {}; }
    virtual bool vsDriveReadOnly(int) const { return false; }
};

} // namespace pom2

#endif // POM2_SUPER_SERIAL_TRANSPORT_H
