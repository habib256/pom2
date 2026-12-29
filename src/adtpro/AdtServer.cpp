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

#include "adtpro/AdtServer.h"

#include "SerialPort.h"
#include "Utf8Path.h"

#include <chrono>
#include <thread>
#include <vector>

namespace pom2 {

bool AdtServer::claim(const Config& config, std::string& error)
{
    return claim_.claim(config.volumes, config.servedBy, error);
}

void AdtServer::releaseClaims()
{
    claim_.release();
}

bool AdtServer::serve(const Config& config, const std::atomic<bool>& stop,
                      std::string& error, const Log& log)
{
    if (config.folder.empty() && config.volumes[0].empty() && config.volumes[1].empty()) {
        error = "nothing to serve: choose a folder or a VSDrive volume";
        return false;
    }
    // The claims last exactly as long as this call: every return lets go.
    struct Unclaim {
        AdtServer& server;
        ~Unclaim() { server.releaseClaims(); }
    } unclaim{*this};
    if (!claim_.holds(config.volumes) && !claim(config, error)) return false;

    AdtEngine::Config engineConfig;
    engineConfig.folder = config.folder;
    engineConfig.volumes = config.volumes;
    engineConfig.readOnly = config.readOnly;
    engineConfig.bootstrap = config.bootstrap;
    engineConfig.peerIsEmulated = false;      // a REAL Apple II: no rewind to fence
    if (!engine_.open(engineConfig, error, log)) return false;
    // Every VSDrive write already answered is committed before serve()
    // returns (AdtEngine::close).
    struct Close {
        AdtEngine& engine;
        ~Close() { engine.close(); }
    } close{engine_};

    SerialPort port;
    if (!port.open(config.port, config.baud)) {
        error = port.lastError();
        return false;
    }
    // The line up (see the header). A pseudo-terminal has no modem lines:
    // the calls then fail, harmlessly.
    port.setDtr(true);
    port.setRts(true);
    if (config.hardwareFlow && !port.setHardwareFlow(true)) {
        error = "RTS/CTS handshaking refused: " + port.lastError();
        return false;
    }
    if (log)
        log("serving on " + config.port + " at " + std::to_string(config.baud) + " baud" +
            (config.hardwareFlow ? ", RTS/CTS handshaking" : ""));

    using Clock = std::chrono::steady_clock;
    auto last = Clock::now();
    int speed = config.baud;
    std::vector<uint8_t> out;
    uint8_t buf[2048];
    while (!stop.load(std::memory_order_relaxed)) {
        const int n = port.readSome(buf, sizeof buf, kReadSliceMs);
        if (n < 0) {
            error = "the serial device went away: " + port.lastError();
            return false;
        }
        if (n > 0) engine_.feed(buf, static_cast<std::size_t>(n));
        // Read here, between feed() and take(): a stall before the read is
        // then in the interval that brought the bytes (AdtEngine::take).
        const auto now = Clock::now();
        const double seconds = std::chrono::duration<double>(now - last).count();
        last = now;

        out.clear();
        engine_.take(out, sizeof buf, seconds);

        // The loader at the bootstrap speed, the rest at the run speed.
        // Decided AFTER take(): a loader started from another thread between
        // an earlier look and take() had its first line written at the run
        // speed (bug hunt 2026-12-08). loaderSending() stays true through
        // the loader's last pause, so its last line is covered too.
        const bool loader = engine_.loaderSending();
        const int want = loader ? config.bootBaud : config.baud;
        if (want != speed) {
            // What was written leaves at the old speed — unless the line has
            // stopped taking it (RTS/CTS on and the Apple not listening):
            // drain() then gives up and drops it instead of waiting forever,
            // which used to freeze Stop, and the window with it.
            if (!port.drain(kDrainStallMs, &stop) && !stop.load(std::memory_order_relaxed) && log)
                log("the Apple II stopped taking data before the speed change: " + port.lastError());
            if (stop.load(std::memory_order_relaxed)) return true;
            if (!loader) port.discardInput();   // ADTPro: flushReceiveBuffer, then full speed
            if (!port.setBaud(want)) {
                error = "could not set " + std::to_string(want) + " baud: " + port.lastError();
                return false;
            }
            // [D] ADTPro raises both lines again at every speed change
            // (jSSC's 4-argument setParams passes RTS and DTR true,
            // SerialPort.java:168-177 @ 4b3c5326, called by
            // SerialTransport.java setSlowSpeed/setFullSpeed @ 3580637b).
            // On Win32 the DCB setBaud writes back still says "disabled"
            // for both. [C] Microsoft's reference serial driver, source:
            // Windows-driver-samples serial/serial/modmflow.c :244-246
            // (DTR), :359-361 (RTS) @ bc620750: the reference
            // serial driver touches a line only when its MODE changes, so
            // the same "disabled" leaves it where EscapeCommFunction put
            // it. [F] vendor USB drivers (closed); settled by: a line
            // monitor on an FTDI and a Prolific adapter across a
            // SetCommState.
            port.setDtr(true);
            if (!config.hardwareFlow) port.setRts(true);
            speed = want;
            if (log) log(std::to_string(want) + " baud" + (loader ? " for the Speediboot loader" : ""));
        }

        if (out.empty()) continue;
        // A packet at 300 baud is many seconds of wire time: the bound is on
        // a peer that stopped listening, not on a slow one.
        if (!port.writeAll(out.data(), out.size(), 30000, &stop)) {
            if (stop.load(std::memory_order_relaxed)) return true;
            error = "the serial device stopped taking data: " + port.lastError();
            return false;
        }
    }
    return true;
}

bool AdtServer::serveOn(const Config& config, AdtLink& link, const std::atomic<bool>& stop,
                        std::string& error, const Log& log)
{
    if (config.folder.empty() && config.volumes[0].empty() && config.volumes[1].empty()) {
        error = "nothing to serve: choose a folder or a VSDrive volume";
        return false;
    }
    // The same order as serve(): claims, engine, then the link; every return
    // lets go of all three.
    struct Unclaim {
        AdtServer& server;
        ~Unclaim() { server.releaseClaims(); }
    } unclaim{*this};
    if (!claim_.holds(config.volumes) && !claim(config, error)) return false;

    AdtEngine::Config engineConfig;
    engineConfig.folder = config.folder;
    engineConfig.volumes = config.volumes;
    engineConfig.readOnly = config.readOnly;
    engineConfig.bootstrap = config.bootstrap;
    engineConfig.peerIsEmulated = false;      // a REAL Apple II: no rewind to fence
    // The Ethernet link; also true for the audio one, whose client has no
    // nibble copy ([C] audmain.asm:51 @ 3580637b, a stub).
    engineConfig.datagrams = true;
    if (!engine_.open(engineConfig, error, log)) return false;
    struct Close {
        AdtEngine& engine;
        AdtLink&   link;
        ~Close() { link.close(); engine.close(); }
    } close{engine_, link};

    if (!link.open(error, log)) return false;
    using Clock = std::chrono::steady_clock;
    auto last = Clock::now();
    while (!stop.load(std::memory_order_relaxed)) {
        const auto now = Clock::now();
        const double seconds = std::chrono::duration<double>(now - last).count();
        last = now;
        if (!link.pump(engine_, seconds, stop, error)) return false;
    }
    return true;
}

bool AdtServer::startLoader(std::string& error)
{
    if (!engine_.isOpen()) {
        error = "The server is not running.";
        return false;
    }
    return engine_.startLoader(error);
}

} // namespace pom2
