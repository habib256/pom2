// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pom2::trackstar {

// Convert TrackStore nibble bytes into a WOZ bitstream. TrackStore contains
// no original timing, so the resulting bit cells use nominal Disk II timing.
bool toWoz(const std::vector<uint8_t>& image, std::vector<uint8_t>& woz,
           std::string& note, std::string& error, bool recoverUnanalysed = false);

}
