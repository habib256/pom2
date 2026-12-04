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

// AdtServer — POM2 as the HOST of a real Apple II: the VSDrive block
// protocol (VsDriveProtocol.h, the one POM2 serves to its own emulated
// Super Serial Card) on a real serial port (SerialPort.h). The Apple runs a
// VSDrive driver and sees the host's .po / .hdv images as two ProDOS drives.
// Step 1 of docs/adt_server_plan.md.
//
// One concern: the loop between a port and the protocol. It owns no thread
// — `pom2_adt` runs serve() in main, a window will run it on a
// `pom2::guardedThread` — and it never touches the emulated machine.
//
// NOT verified on real hardware (docs/adt_server_plan.md § 4): the test
// drives it through a pseudo-terminal, which proves the plumbing and says
// nothing about a cable, a baud rate or an adapter's handshake lines.

#ifndef POM2_ADT_SERVER_H
#define POM2_ADT_SERVER_H

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace pom2 {

class AdtServer
{
public:
    struct Config {
        std::string                port;               ///< SerialPort::open's path
        int                        baud = 115200;
        std::array<std::string, 2> volumes;            ///< "" = no volume on that drive
        std::array<bool, 2>        readOnly{false, false};
    };

    /// What the server has done so far; read from any thread.
    struct Counters {
        std::atomic<uint64_t> bytesIn{0}, bytesOut{0};
        std::atomic<uint64_t> requests{0};             ///< complete requests answered
        std::atomic<uint64_t> dropped{0};              ///< half-sent requests abandoned
    };

    /// A request left half-sent is dropped after this much silence, so that
    /// the next one is not swallowed as its tail (a cable pulled, the Apple
    /// reset in the middle of a block). [F] One second is a judgement: a
    /// VSDrive client sends its 5 or 518 bytes back to back, and at 300 baud
    /// a byte is 33 ms.
    static constexpr int kStaleRequestMs = 1000;

    /// One line per event worth telling the user (opened, a port error).
    using Log = std::function<void(const std::string&)>;

    /// Serve until `stop` is set or the port goes away. Returns false with
    /// `error` filled when the volumes or the port cannot be opened, or when
    /// the device disappears; true on a clean stop.
    bool serve(const Config& config, const std::atomic<bool>& stop,
               std::string& error, const Log& log = {});

    const Counters& counters() const { return counters_; }

private:
    Counters counters_;
};

} // namespace pom2

#endif // POM2_ADT_SERVER_H
