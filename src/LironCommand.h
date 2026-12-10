// POM2 Apple II Emulator
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>

namespace pom2 {

// [C] Apple Liron ROM $CDE3: low seven bits of each standard command's
// table entry. The controller checks this count only for calls to unit 0.
inline constexpr std::array<uint8_t, 10> kLironParameterCounts{3, 3, 3, 1, 3, 1, 1, 1, 3, 3};

} // namespace pom2
