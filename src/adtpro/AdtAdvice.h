// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AdtAdvice — what to DO about an error the ADTPro Server gave, for the
// window's step 3: advice under the error, never a second diagnosis. Pure
// (no ImGui), so the table is tested (`adt_volumes`).
//
// Keyed on WHAT FAILED, in this order:
//   1. a file or the folder (whatever the cable): the messages of
//      VsDriveProtocol::open, AdtEngine::open and AdtVolumeClaim, known by
//      the words they START with or by a fixed phrase after the path;
//   2. the emulated machine changing under the server;
//   3. the cable in use — and only its own causes: a sound device is never
//      blamed on a serial cable, an adapter never on a network port.
// It used to look for words anywhere in the error ("input", "audio",
// "baud"…), so a file named /Users/x/audio/games.po failing to open sent the
// user to the microphone settings, and a missing volume to the adapter.

#ifndef POM2_ADT_ADVICE_H
#define POM2_ADT_ADVICE_H

#include <string>

namespace pom2 {

enum class AdtCableKind { Serial, Ethernet, Cassette };

/// `machine`: the server was for the Apple II inside POM2.
std::string adtAdviceFor(const std::string& error, AdtCableKind cable, bool machine);

} // namespace pom2

#endif // POM2_ADT_ADVICE_H
