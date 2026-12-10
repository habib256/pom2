// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AdtAudioBootstrap — what ADTPro sends down the cassette port to an Apple II
// that has nothing: a file the Monitor reads with `start.endR`, then runs.
// The files are ADTPro 2.1.0's own (`adtpro/` in a package, README there).
//
// [D] ADTPro 2.1.0 `CommsThread.requestSend` :3786-3804 and
//     `AudioTransport.getInstructions` :337-382 @ 3580637b, with
//     `resources/messagesOrig.properties` :146-165: ProDOS is `PD.raw`, read
//     at $2000 (8192) and started with 2003G; a client — `adtproaud.raw`
//     [B] 2003G is also the author's instruction: messagesOrig.properties
//     :147 @ v_2_1_0 = 31227fe4 (since 8a57376c, 2016-11-12, "use address
//     2003 instead of 2000") and bootstrapaudio.apt:182 @ 3580637b. The
//     2.1.0 tag's bootstrapaudio.apt:182 still says 2000G: stale there —
//     PD.raw starts 4C 8E 20 / 4C 8B 20 / 4C 88 20, three entries, so 2000G
//     and 2003G are not the same jump. Keep 2003G.
//     (cassette), `adtpro.raw` (serial), `adtproeth.raw` (Ethernet) — is read
//     at $0800 (2048) and started with 800G, once ProDOS runs. The last
//     address is start + size - 1.
// ADTPro also sends DOS 3.3 ("EsDOS") and the DOS ADT client this way; POM2
// does not: it serves the ADTPro 2.x client only (AdtEngine.h).

#ifndef POM2_ADT_AUDIO_BOOTSTRAP_H
#define POM2_ADT_AUDIO_BOOTSTRAP_H

#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {

enum class AdtAudioBoot { ProDOS, AudioClient, SerialClient, EthernetClient };

struct AdtAudioBootFile {
    std::string          title;       ///< "ProDOS", "the ADTPro cassette client", …
    std::string          fileName;    ///< "PD.raw"
    uint16_t             load = 0;    ///< where the Monitor reads it
    uint16_t             run = 0;     ///< what `G` starts
    std::vector<uint8_t> bytes;

    /// The Monitor line that reads it: "2000.62E7R".
    std::string readCommand() const;
    /// The Monitor line that starts it: "2003G".
    std::string runCommand() const;
    /// How long its tape lasts, leader included, in seconds.
    double seconds(int leaderCycles) const;
};

/// The file for `which`, from the ADTPro folder POM2 found; false with
/// `error` when the folder or the file is missing.
bool loadAdtAudioBootFile(AdtAudioBoot which, AdtAudioBootFile& out, std::string& error);
/// The same from a given folder (`pom2_adt --bootstrap DIR`, tests).
bool loadAdtAudioBootFileFrom(const std::string& dir, AdtAudioBoot which, AdtAudioBootFile& out,
                              std::string& error);

} // namespace pom2

#endif // POM2_ADT_AUDIO_BOOTSTRAP_H
