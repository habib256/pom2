// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "DiskCommander_ImGui.h"

#include <cstdint>
#include <string>
#include <vector>

namespace pom2::commander {

/// Asks where, writes a new file (an existing one is never replaced) and reads
/// it back. `message` says what happened; nothing when the user cancelled.
bool exportBytes(const DiskCommanderHost& services, const std::string& name, const std::vector<uint8_t>& bytes,
                 std::string& message);
/// A hexadecimal field of `size` digits; true when it changed.
bool hexInput(const char* label, int& value, int size = 4);

} // namespace pom2::commander
