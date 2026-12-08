// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AdtNibble — what the ADTPro server makes of a nibble capture: the client
// reads a 5.25" track twice over (13 312 bytes, about two revolutions) and
// the server finds where the track repeats, then lays one revolution out as
// a 6 656-byte .nib track.
//
// [D] Ported from ADTPro's server, `src/org/adtpro/NibbleAnalysis.java`,
// `NibbleBufferMap.java`, `NibbleBufferEntry.java` @ ADTPro 3580637b (the
// algorithm and its constants: the gap sequences, the 4-byte bit slip, the
// 4 500-byte shortest track, the weights 1.0 / 0.2 / 0.0). Three places
// differ, deliberately, where the Java does not do what its own comments
// say:
//   * `NibbleBufferEntry.weightedCompareWith` compares `buffer[i]` with
//     `another.buffer[i]` — both the WHOLE capture from index 0, never the
//     two fields — so every field "matches" and only lengths count. Here the
//     two fields are compared from their own starts, as the comment above
//     the Java function describes.
//   * `sameContents` divides two ints for a gap's likelihood
//     (`this.length / another.length`): floor(a/b), so 0 when shorter,
//     else 1/floor(a/b). Here it is the ratio the comment means.
//   * `sameContents` sets likelihood 0, weight 1 for two areas of different
//     types, then its `switch (type)` overwrites both (no return:
//     NibbleBufferEntry.java:71-83). Here the 0 / 1.0 stands, as its
//     comment ("An extremely important deviation!") means.
// So a track's accuracy, and with it the server's "read it again" (ENQ)
// decision, can differ from ADTPro's on the same capture. [F] Which of the
// two gives the better .nib of a protected disk is not measured.

#ifndef POM2_ADT_NIBBLE_H
#define POM2_ADT_NIBBLE_H

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pom2::adt {

inline constexpr std::size_t kNibbleCaptureBytes = 13312;   // 26 blocks: the client's read
inline constexpr std::size_t kNibbleTrackBytes   = 6656;    // one .nib track
inline constexpr std::size_t kNibbleMinTrack     = 4500;    // [D] ADTPro MIN_TRACK_LENGTH

struct NibbleTrack {
    /// 0 when the repeat was not found (the track is then all zeros).
    double accuracy = 0.0;
    /// Bytes of one revolution found in the capture, 0 when none.
    std::size_t foundLength = 0;
    std::vector<uint8_t> track = std::vector<uint8_t>(kNibbleTrackBytes, 0);
};

/// One captured track (normally kNibbleCaptureBytes) into a .nib track.
NibbleTrack analyzeNibbleCapture(const std::vector<uint8_t>& capture);

} // namespace pom2::adt

#endif // POM2_ADT_NIBBLE_H
