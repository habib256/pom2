// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "SystemProfile.h"
#include <cmath>

namespace pom2 {

// A Zip Chip briefly slows down on slot accesses. Hold the peak for one
// second, then keep the label in place through longer disk operations.
class ToolbarClock {
public:
    struct Label { double hz; bool visible; };

    Label sample(SystemProfile profile, bool accelerator, double hz, double stockHz, double now)
    {
        if (profile != profile_ || accelerator != accelerator_) {
            profile_ = profile;
            accelerator_ = accelerator;
            peak_ = 0;
            visible_ = false;
        }
        if (hz >= peak_ || now >= until_) {
            peak_ = hz;
            until_ = now + 1.0;
        }
        visible_ = peak_ > 0 && (profile == SystemProfile::AppleIIcPlus ||
                   (accelerator && visible_) || std::abs(peak_ - stockHz) > stockHz * 0.02);
        return {peak_, visible_};
    }

private:
    SystemProfile profile_ = SystemProfile::AppleIIPlus;
    bool accelerator_ = false;
    bool visible_ = false;
    double peak_ = 0;
    double until_ = 0;
};
} // namespace pom2
