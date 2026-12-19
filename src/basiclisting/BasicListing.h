// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ApplesoftListing.h"
#include <functional>
#include <string>

namespace pom2 {
struct BasicListing {
    std::string text;
    const char* dialect = "";
    applesoft::ListReport report;
};
// Read main RAM through the host's side-effect-free accessor.
BasicListing readBasicListing(const std::function<uint8_t(uint16_t)>& peek);
}
