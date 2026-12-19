// POM2 — GPL-3.0-or-later
#pragma once
#include "DebuggerWatchList.h"

class EmulationController;

namespace pom2::debugger {
struct WatchValue {
    uint8_t lo = 0, hi = 0;
    bool mapped = false;
};

struct WatchFrame {
    std::vector<WatchValue> values;
    uint64_t cycles = 0;
    bool running = false;
};

// Capture all entries from one CPU view, including the clock used to
// distinguish successive stops. The caller must not hold the state lock.
WatchFrame captureWatches(EmulationController& ctrl, const std::vector<WatchEntry>& entries);
} // namespace pom2::debugger
