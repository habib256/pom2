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

#include "AdtServer.h"

#include "SerialPort.h"
#include "VsDriveProtocol.h"

#include <chrono>
#include <thread>
#include <vector>

namespace pom2 {

bool AdtServer::serve(const Config& config, const std::atomic<bool>& stop,
                      std::string& error, const Log& log)
{
    if (config.volumes[0].empty() && config.volumes[1].empty()) {
        error = "no volume to serve";
        return false;
    }
    VsDriveProtocol protocol;
    if (!protocol.open(config.volumes, config.readOnly, error)) return false;

    SerialPort port;
    if (!port.open(config.port, config.baud)) {
        error = port.lastError();
        return false;
    }
    if (log) log("serving on " + config.port + " at " + std::to_string(config.baud) + " baud");

    // Short reads: the stop flag and the stale-request rule are looked at
    // between them. A VSDrive write request is 518 bytes; the buffer holds
    // several.
    constexpr int kSliceMs = 50;
    std::vector<uint8_t> replies;
    uint8_t buf[2048];
    using Clock = std::chrono::steady_clock;
    auto lastByte = Clock::now();
    bool inRequest = false;
    while (!stop.load(std::memory_order_relaxed)) {
        const auto asked = Clock::now();
        const int n = port.readSome(buf, sizeof buf, kSliceMs);
        if (n < 0) {
            error = "the serial device went away: " + port.lastError();
            return false;
        }
        if (n == 0) {
            // Silence is TIME, not loop turns: readSome can come back at once
            // with nothing (EINTR, a read of 0), and counting turns then
            // dropped a request still arriving — and spun a core.
            const auto now = Clock::now();
            if (now - asked < std::chrono::milliseconds(kSliceMs / 2))
                std::this_thread::sleep_for(std::chrono::milliseconds(kSliceMs / 2));
            if (inRequest && now - lastByte >= std::chrono::milliseconds(kStaleRequestMs)) {
                // Half a request and then nothing: forget it (see the header).
                protocol.resetPacket();
                inRequest = false;
                counters_.dropped.fetch_add(1, std::memory_order_relaxed);
                if (log) log("an unfinished request was dropped after a second of silence");
            }
            continue;
        }
        lastByte = Clock::now();
        counters_.bytesIn.fetch_add(static_cast<uint64_t>(n), std::memory_order_relaxed);
        // Fed one byte at a time: each reply goes out before the next request
        // is read, as the client expects.
        for (int i = 0; i < n; ++i) {
            replies.clear();
            protocol.feed(buf + i, 1, replies);
            inRequest = protocol.midPacket();
            if (replies.empty()) continue;      // mid-request, or line noise skipped
            counters_.requests.fetch_add(1, std::memory_order_relaxed);
            // A write of a block at 300 baud is 17 s of wire time: the bound
            // is on a peer that stopped listening, not on a slow one.
            if (!port.writeAll(replies.data(), replies.size(), 30000, &stop)) {
                if (stop.load(std::memory_order_relaxed)) return true;
                error = "the serial device stopped taking data: " + port.lastError();
                return false;
            }
            counters_.bytesOut.fetch_add(replies.size(), std::memory_order_relaxed);
        }
    }
    return true;
}

} // namespace pom2
