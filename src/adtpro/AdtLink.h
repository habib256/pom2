// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AdtLink — what carries the ADTPro Server's bytes to a REAL Apple II when it
// is not a serial cable: a UDP socket (AdtUdpLink.h) or the host's sound card
// (AdtAudioLink.h). AdtServer::serveOn runs the engine over one; the serial
// path keeps its own loop (AdtServer::serve), untouched.
//
// One concern: the contract between the server's loop and a transport.

#ifndef POM2_ADT_LINK_H
#define POM2_ADT_LINK_H

#include "adtpro/AdtEngine.h"

#include <atomic>
#include <string>

namespace pom2 {

class AdtLink
{
public:
    virtual ~AdtLink() = default;

    /// Take the socket or the devices. On the server's thread, before the
    /// first pump. False with `error`.
    virtual bool open(std::string& error, const AdtEngine::Log& log) = 0;
    /// One slice of work: hand what arrived from the Apple to the engine
    /// (`feed`), send what the engine has for it (`take`, told `seconds`, the
    /// host time since the last call). Waits a few milliseconds at most when
    /// there is nothing to do, so the caller's stop flag is looked at often
    /// and the thread never spins. False with `error` when the link is lost.
    virtual bool pump(AdtEngine& engine, double seconds, const std::atomic<bool>& stop,
                      std::string& error) = 0;
    /// Let go of the socket or the devices. Safe when not open.
    virtual void close() = 0;
};

} // namespace pom2

#endif // POM2_ADT_LINK_H
