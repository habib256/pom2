// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AdtMachineTransport — POM2's ADTPro server (AdtEngine.h) for the Apple II
// INSIDE POM2: a transport of its Super Serial Card (or a //c serial port,
// the same card), part of the machine and paced by it (SerialMachinePeer).

#ifndef POM2_ADT_MACHINE_TRANSPORT_H
#define POM2_ADT_MACHINE_TRANSPORT_H

#include "SuperSerialTransport.h"
#include "adtpro/AdtEngine.h"

#include <array>
#include <memory>
#include <string>

class SuperSerialCard;

namespace pom2 {

/// The server for `card`, its volumes claimed (AdtVolumeClaim.h: one image,
/// one writer) and read, its worker started; null with `error` when a volume
/// is already in use or cannot be opened (an empty config is accepted: the
/// caller checks). Claims lock files and reads volumes: never under
/// `stateMutex`.
/// A failed call leaves the card's current transport untouched.
std::unique_ptr<SuperSerialTransport> makeAdtTransport(
    SuperSerialCard& card, const AdtEngine::Config& config, std::string& error);

/// VSDrive volumes alone (no folder, no Speediboot): the older entry point,
/// kept for the callers that serve only volumes.
std::unique_ptr<SuperSerialTransport> makeVsDriveTransport(
    SuperSerialCard& card, const std::array<std::string, 2>& paths,
    std::string& error, const std::array<bool, 2>& readOnly = {});

} // namespace pom2

#endif // POM2_ADT_MACHINE_TRANSPORT_H
