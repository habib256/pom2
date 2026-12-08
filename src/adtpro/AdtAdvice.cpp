// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "adtpro/AdtAdvice.h"

namespace pom2 {

std::string adtAdviceFor(const std::string& error, AdtCableKind cable, bool machine)
{
    const auto starts = [&](const char* what) { return error.rfind(what, 0) == 0; };
    const auto has = [&](const char* what) { return error.find(what) != std::string::npos; };

    // A restart at launch that failed carries the real error after its
    // own words (MainWindow_DevicePanels.cpp): the advice is that error's.
    if (starts("The ADTPro server saved for")) {
        const std::size_t colon = error.find(" did not start: ");
        if (colon != std::string::npos)
            return adtAdviceFor(error.substr(colon + 16), cable, machine);
    }

    // 1. A file of step 2, or its folder.
    if (starts("Drive ") || starts("Cannot open VSDrive") || starts("Cannot measure VSDrive") ||
        starts("Cannot read VSDrive") || starts("Select at least one"))
        return "Look at that drive's file in step 2: it must exist, and be a ProDOS volume (a .po "
               "or .hdv file, or a .2mg in ProDOS order). Choose another file or clear the drive, "
               "then press Start again.";
    if (starts("The disk folder"))
        return "Choose the disk folder again in step 2 (Browse...), then press Start again.";
    if (has(" is mounted in the emulator: eject"))
        return "Eject that disk from its drive in POM2, then press Start again.";
    if (has(" is on both drives: one image"))
        return "Choose a different file for each of the two drives in step 2.";
    if (has(" is already served by ") || has(" is in use by another POM2"))
        return "Stop the other server or close the other POM2, or choose another file in step 2.";
    if (starts("nothing to serve")) return "Choose a folder in step 2.";
    if (has("not available in the browser") || has("not available in this build"))
        return "Use the desktop version of POM2.";

    // 2. The Apple II inside POM2 changed under the server.
    if (machine) {
        if (starts("That serial port is gone") || starts("The server did not start") ||
            starts("Could not start the ADTPro server"))
            return "The Apple II in POM2 changed. Choose its serial port again in step 1.";
        return "The Apple II in POM2 changed. Look at step 1 again, then press Start.";
    }

    // 3. The cable.
    switch (cable) {
    case AdtCableKind::Serial:
        if (has("went away") || has("stopped taking data"))
            return "The adapter was unplugged or the cable came loose. Plug it back in, click Refresh "
                   "in step 1, then press Start again.";
        if (starts("RTS/CTS"))
            return "This adapter or cable does not do hardware handshaking. Untick it in step 1's "
                   "Advanced settings, then press Start again.";
        if (starts("could not set ") || starts("unsupported baud"))
            return "This adapter refused that speed. Choose another speed in step 1.";
        return "Check that the adapter is plugged in and chosen in step 1, and that no other program "
               "is using it (ADTPro's own server, a terminal program). If it is not in the list, "
               "type its name in step 1's Advanced settings > Port name. Then press Start again.";
    case AdtCableKind::Ethernet:
        if (starts("could not bind") && (has("in use") || has("only one usage")))
            return "Another program on this computer already uses that network port - ADTPro's own "
                   "server, or another POM2. Close it, then press Start again.";
        if (starts("could not bind"))
            return "This computer does not let POM2 use that network port. Put 6502 back in step "
                   "1's Advanced settings > Network port (a port under 1024 needs special rights), "
                   "then press Start again.";
        return "The network port stopped working. Check that this computer is still on the network, "
               "then press Start again.";
    case AdtCableKind::Cassette:
        if (has("went away"))
            return "A sound device was unplugged. Plug it back in, click Refresh in step 1, then "
                   "press Start again.";
        return "Check that the sound devices chosen in step 1 are plugged in (click Refresh "
               "there), and that the system lets POM2 use the microphone. Then press Start again.";
    }
    return {};
}

} // namespace pom2
