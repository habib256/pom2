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

// SpSerialTransport — SP-over-SLIP across a serial line.
//
// The FujiNet spec allows it: SP-over-SLIP "can be used on any medium
// providing a transparent, duplex, lossless byte stream. Examples are a TCP
// connection or a USB CDC-ACM connection."
// [B] FujiNet's lib/devrelay/README.md at 3e27b25 documents DEV_RELAY_SLIP
// for PC builds only. In fujinet_pc.cmake at a42569f the serial peer is
// FujiNet-PC built with SLIP_PROTOCOL=COM,
// which opens the first USB serial port ITSELF as the device side
// (lib/bus/iwm/connector_com.cpp) — so it needs a crossed serial link to
// POM2 — and drops a frame split across two reads (COMConnection.cpp clears
// its buffer after each split). The AppleWin fork has the same COMConnection.
//
// How this differs from TCP:
//   * No connection establishment: OPENING THE DEVICE *is* the connect event,
//     and waiting for a peer is waiting for the device node (hot-plug).
//   * The peer may still be booting when the port opens: a board enumerates
//     its USB endpoint before its firmware answers SmartPort. The session
//     layer retries the device sweep, so a successful open already reports
//     "peer acquired", without waiting for traffic.
//   * Opening it wrong REBOOTS the hardware (the ESP32 auto-reset circuit
//     hangs off DTR/RTS): SerialPort.h trap 1, where the defence lives.

#include "SpTransport.h"

#include "Logger.h"

#include <utility>

namespace pom2 {

SpSerialTransport::SpSerialTransport(std::string path, int baud)
    : baud_(baud), path_(std::move(path))
{}

SpSerialTransport::~SpSerialTransport() { dropPeer(); }

void SpSerialTransport::setPath(std::string path)
{
    std::lock_guard<std::mutex> lk(statusMtx_);
    path_ = std::move(path);
}

bool SpSerialTransport::isOpen() const
{
    // No lock: the UI thread asks this every frame with stateMutex held, and
    // mtx_ can be held for a whole read timeout.
    return open_.load();
}

bool SpSerialTransport::pollForPeer(int timeoutMs)
{
    if (stopping_.load()) return false;
    if (open_.load()) return false;            // already have our peer

    // An empty path means "auto": the single candidate, or stay idle rather
    // than guess — opening the wrong device would drive DTR/RTS at whatever
    // else is plugged in.
    std::string target;
    {
        std::lock_guard<std::mutex> lk(statusMtx_);
        target = path_;
    }
    if (target.empty()) {
        const auto candidates = SerialPort::enumerate();
        if (candidates.size() == 1) {
            target = candidates[0].path;
        } else {
            std::lock_guard<std::mutex> lk(statusMtx_);
            lastError_ = candidates.empty()
                             ? "no serial device found"
                             : "several serial devices found — pick one";
            return false;
        }
    }

    const int baud = baud_.load();
    std::lock_guard<std::mutex> lk(mtx_);
    if (stopping_.load() || port_.isOpen()) return false;
    if (!port_.open(target, baud)) {
        // Not logged: the worker polls a couple of times a second and an unplugged
        // board is the normal idle state. The panel shows lastError().
        std::lock_guard<std::mutex> st(statusMtx_);
        lastError_ = port_.lastError();
        return false;
    }
    if (stopping_.load()) {
        port_.close();
        return false;
    }

    {
        std::lock_guard<std::mutex> st(statusMtx_);
        openPath_ = target;
        lastError_.clear();
    }
    open_.store(true);
    log().info("FujiNet", "SP-over-SLIP serial port opened: " + target +
                              " @ " + std::to_string(baud));
    (void)timeoutMs;   // nothing to wait ON — the open either works or not
    return true;
}

bool SpSerialTransport::writeAll(const uint8_t* p, std::size_t n)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (!port_.isOpen()) return false;
    // The stop latch goes down too: shutdown() has to land inside a write in
    // flight, not after it.
    if (port_.writeAll(p, n, writeDeadlineMs_.load(), &stopping_)) return true;
    std::lock_guard<std::mutex> st(statusMtx_);
    lastError_ = port_.lastError();
    return false;
}

int SpSerialTransport::readSome(uint8_t* p, std::size_t n, int timeoutMs)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (!port_.isOpen()) return -1;

    // Sliced, and the stop latch re-read on every slice: a serial line has no
    // socket for shutdown() to wake a parked reader with, so it can only set
    // `stopping_`. Unsliced, `SpOverSlipLink::stop()` would block for the
    // caller's whole budget, up to 5 s (the panel's maximum timeout). Cost:
    // one extra poll() per 25 ms of idle wait.
    constexpr int kSliceMs = 25;
    int left = timeoutMs > 0 ? timeoutMs : 0;
    for (;;) {
        if (stopping_.load()) return -1;         // the owner asked us to stop
        const int slice = (left > kSliceMs) ? kSliceMs : (left > 0 ? left : 1);
        const int r = port_.readSome(p, n, slice);
        if (r != 0) {
            if (r < 0) {
                std::lock_guard<std::mutex> st(statusMtx_);
                lastError_ = port_.lastError();
            }
            return r;
        }
        if (left <= slice) return 0;             // the caller's budget is spent
        left -= slice;
    }
}

bool SpSerialTransport::checkPeerAlive()
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (!port_.isHealthy()) {
        std::lock_guard<std::mutex> st(statusMtx_);
        lastError_ = port_.lastError();
        return false;
    }
    return true;
}

void SpSerialTransport::dropPeer()
{
    std::string closed;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (!port_.isOpen()) return;
        port_.close();
        open_.store(false);
        std::lock_guard<std::mutex> st(statusMtx_);
        closed = openPath_;
        openPath_.clear();
    }
    log().info("FujiNet", "SP-over-SLIP serial port closed: " + closed);
}

void SpSerialTransport::shutdown()
{
    // pollForPeer never parks in a long wait here, so there is nothing to
    // interrupt: the latch stops a racing poll from reopening the port, and a
    // read in flight within one slice (readSome). Atomic rather than mtx_-guarded:
    // shutdown() must stay callable while readSome holds mtx_ for its whole
    // timeout.
    stopping_.store(true);
}

std::string SpSerialTransport::describe() const
{
    // statusMtx_ only, never the I/O mutex: see SpTransport.h (the third
    // thread).
    std::lock_guard<std::mutex> lk(statusMtx_);
    if (open_.load())
        return openPath_ + " @ " + std::to_string(baud_.load());
    if (!path_.empty())  return "waiting for " + path_;
    return "waiting for a serial device";
}

} // namespace pom2
