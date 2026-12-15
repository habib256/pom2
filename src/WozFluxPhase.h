// POM2 Apple II Emulator — GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace pom2::wozphase {

// Optional WOZ chunk, indexed by quarter track. Each little-endian uint32
// gives the angular position of that flux stream's seam in 125 ns ticks.
// Standard FLUX streams close on a transition, which need not be at the
// capture's index. Keep the stream intact and store that distance separately.
inline constexpr char kChunkId[] = "P2PH";
inline constexpr std::size_t kSize = 160 * 4;
inline constexpr uint32_t kUnknown = UINT32_MAX;

inline uint32_t read(const uint8_t* p)
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

inline std::size_t find(const std::vector<uint8_t>& woz)
{
    for (std::size_t pos = 12; pos <= woz.size() && woz.size() - pos >= 8;) {
        const auto size = read(woz.data() + pos + 4);
        if (size > woz.size() - pos - 8) break;
        if (size == kSize && std::memcmp(woz.data() + pos, kChunkId, 4) == 0) return pos + 8;
        pos += std::size_t{8} + size;
    }
    return 0;
}

} // namespace pom2::wozphase
