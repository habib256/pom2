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

#include "MediaAutosave.h"   // mediaFileIsMounted, mediaFileHeldByDrive, heldMediaSideFiles
#include "SerialPort.h"
#include "Utf8Path.h"
#include "VsDriveProtocol.h"

#include <chrono>
#include <filesystem>
#include <system_error>
#include <thread>
#include <vector>

namespace pom2 {

namespace {

/// One FILE, whatever the spelling (as `pom2::sameImageFile` reads it, which
/// lives in MediaMount.cpp — a file this target does not link).
bool sameFile(const std::string& a, const std::string& b)
{
    std::error_code ec;
    if (std::filesystem::equivalent(pom2::fsPath(a), pom2::fsPath(b), ec) && !ec) return true;
    return mediaPathKey(a) == mediaPathKey(b);
}

/// A drive of THIS process holds `path`, or saves into it beside its image
/// (a diverted mount's `.guest-…` copy, a refused save's `.recovered.woz`).
/// The table only, no lock file: true after the server's own claim only
/// when a drive has it too.
bool inADriveHere(const std::string& path)
{
    if (mediaFileHeldByDrive(path)) return true;
    for (const std::string& side : heldMediaSideFiles())
        if (sameFile(side, path)) return true;
    return false;
}

} // namespace

bool AdtServer::claim(const Config& config, std::string& error)
{
    releaseClaims();
    const auto& v = config.volumes;
    if (!v[0].empty() && !v[1].empty() && sameFile(v[0], v[1])) {
        error = v[0] + " is on both drives: one image, one drive.";
        return false;
    }
    // Before the claim: everything POM2 knows of, here and in another POM2
    // process on this computer (its lock files).
    for (const std::string& path : v) {
        if (path.empty()) continue;
        if (inADriveHere(path)) {
            error = path + " is mounted in the emulator: eject it there first.";
            return false;
        }
        if (std::string by; mediaFileServed(path, &by)) {
            error = path + " is already served by " + by + ".";
            return false;
        }
        if (mediaFileIsMounted(path)) {
            error = path + " is in use by another POM2 on this computer (in a drive, or "
                           "served by its Real hardware window or pom2_adt): free it there first.";
            return false;
        }
    }
    for (std::size_t d = 0; d < v.size(); ++d) claims_[d].hold(v[d], config.servedBy);
    // After it: a mount of this process that passed its check before the
    // claim, and took its own claim since, is in the table now.
    for (const std::string& path : v) {
        if (path.empty() || !inADriveHere(path)) continue;
        releaseClaims();
        error = path + " is mounted in the emulator: eject it there first.";
        return false;
    }
    claimedFor_ = v;
    claimed_ = true;
    return true;
}

void AdtServer::releaseClaims()
{
    for (auto& c : claims_) c.release();
    claimedFor_ = {};
    claimed_ = false;
}

bool AdtServer::serve(const Config& config, const std::atomic<bool>& stop,
                      std::string& error, const Log& log)
{
    if (config.volumes[0].empty() && config.volumes[1].empty()) {
        error = "no volume to serve";
        return false;
    }
    // The claims last exactly as long as this call: every return lets go.
    struct Unclaim {
        AdtServer& server;
        ~Unclaim() { server.releaseClaims(); }
    } unclaim{*this};
    if ((!claimed_ || claimedFor_ != config.volumes) && !claim(config, error)) return false;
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
