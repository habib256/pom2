// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "DiskInspectorPane.h"
#include <functional>
#include <vector>

namespace pom2::inspector {
enum class Kind : uint8_t { Floppy525, Floppy35, Blocks };

/// One drive as the window draws it this frame, read under the lock.
struct DriveView {
    int id = -1;
    Kind kind = Kind::Floppy525;
    std::string label, path;
    bool loaded = false;
    bool hasRawFlux = false;
    uint64_t mountId = 0;
    int pos = 0;              // the head: quarter-track (5.25") or track * 2 + side (3.5")
    float turn = -1.f;        // its angle in turns; < 0: not drawn
    bool estimated = false;   // 5.25": the angle comes from the nibble cursor
    bool spinning = false, writing = false;
    bool headKnown = false;   // there is a head to draw
    bool derived = false;     // 3.5": the head stands for the last block served
    uint32_t headAt = 0;      // …and when it was served (shown while fresh)
    uint32_t blockCount = 0;
    int sides = 1;
    int interleave = 4;
    /// What "Drive in use" follows: the stamp (beam's clock) of the last
    /// read or write (0 = none), and whether the device is being accessed
    /// right now (a Disk II or Sony drive spinning with a disk in it).
    uint32_t lastAccess = 0;
    bool active = false;
    /// On the beam's clock, whatever the device stamps on (the Disk II card
    /// stamps on its own; gather moves its marks across).
    HeadTrail::View trail;
};

struct Host {
    // Capture only under the host lock. The window digests the scans afterwards.
    std::function<std::vector<DriveView>(DiskInspectorPane&, bool angles, uint32_t& now)> gather;
    std::function<void()> stopObserving;
    std::function<void(DiskInspectorPane&, const DriveView&)> readSurface, readTiming;
    double clockScale = 1.0;
    diskview::Rgb read, write;
};
}
